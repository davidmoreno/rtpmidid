#include "../src/aseq.hpp"
#include "../src/control_commands.hpp"
#include "../src/control_socket.hpp"
#include "../src/factory.hpp"
#include "../src/json.hpp"
#include "../src/local_alsa_listener.hpp"
#include "../src/local_alsa_multi_listener.hpp"
#include "../src/local_rawmidi_peer.hpp"
#include "../src/midirouter.hpp"
#include "../src/settings.hpp"
#include "../tests/test_case.hpp"
#include "test_utils.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <rtpmidid/mdns_rtpmidi.hpp>
#include <rtpmidid/rtpclient.hpp>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <variant>

using namespace std::chrono_literals;

namespace rtpmididns {
// NOLINTNEXTLINE
settings_t settings;
// NOLINTNEXTLINE
std::shared_ptr<::rtpmidid::mdns_rtpmidi_t> mdns;
// NOLINTNEXTLINE
const char *VERSION = "TEST";
} // namespace rtpmididns

namespace {
using namespace rtpmididns;

api_result_t run_control_command(control_socket_t &control,
                                 const std::string &method,
                                 std::string_view params_json = "{}") {
  return execute_control_call(control, parse_control_call(method, params_json));
}

api_result_t run_safe(control_socket_t &control, const std::string &method,
                      std::string_view params = "{}") {
  try {
    return run_control_command(control, method, params);
  } catch (const std::exception &e) {
    return error_result_t{e.what()};
  }
}

bool is_error(const api_result_t &result) {
  return std::holds_alternative<error_result_t>(result);
}

bool is_ok(const api_result_t &result) {
  if (auto *ok = std::get_if<ok_result_t>(&result))
    return ok->ok;
  if (auto *connect = std::get_if<connect_result_t>(&result))
    return connect->ok.value_or(false);
  if (auto *op = std::get_if<alsa_operation_result_t>(&result))
    return op->ok.value_or(false);
  return false;
}

bool is_already(const api_result_t &result) {
  if (auto *ok = std::get_if<ok_result_t>(&result))
    return ok->already.value_or(false);
  if (auto *connect = std::get_if<connect_result_t>(&result))
    return connect->already.value_or(false);
  return false;
}

std::vector<device_entry_t> list(control_socket_t &control,
                                 const std::string &location) {
  auto result = run_safe(control, "list",
                         FMT::format(R"({{"location":"{}"}})", location));
  auto *entries = std::get_if<std::vector<device_entry_t>>(&result);
  ASSERT_TRUE(entries != nullptr);
  return *entries;
}

device_entry_t find_device(const std::vector<device_entry_t> &entries,
                           const std::string &id) {
  for (const auto &entry : entries) {
    if (entry.id == id)
      return entry;
  }
  return device_entry_t{};
}

const alsa_operation_result_t *as_alsa_operation(const api_result_t &result) {
  return std::get_if<alsa_operation_result_t>(&result);
}

std::optional<alsa_port_t> find_alsa_port(const alsa_list_t &listing,
                                          const std::string &address) {
  for (const auto &client : listing.clients) {
    for (const auto &port : client.ports) {
      if (port.address == address)
        return port;
    }
  }
  return std::nullopt;
}

bool string_list_contains(const std::vector<std::string> &values,
                          const std::string &value) {
  return std::find(values.begin(), values.end(), value) != values.end();
}

void setup_control(std::shared_ptr<midirouter_t> &router,
                   std::shared_ptr<control_socket_t> &control) {
  router = std::make_shared<midirouter_t>();
  control = std::make_shared<control_socket_t>();
  control->router = router;
  control->aseq = nullptr;
  control->mdns = nullptr;
  control->remote_handler = nullptr;
}

std::string control_socket_request(const std::string &socketfile,
                                   const std::string &request) {
  int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0)
    return {};
  struct timeval timeout = {2, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  struct sockaddr_un addr = {};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, socketfile.c_str(), sizeof(addr.sun_path) - 1);
  if (::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) !=
      0) {
    ::close(fd);
    return {};
  }
  const std::string data = request + "\n";
  size_t sent = 0;
  while (sent < data.size()) {
    const auto n =
        ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n <= 0)
      break;
    sent += static_cast<size_t>(n);
  }
  std::string response;
  char buf[4096];
  while (response.find('\n') == std::string::npos) {
    const auto n = ::recv(fd, buf, sizeof(buf), 0);
    if (n <= 0)
      break;
    response.append(buf, static_cast<size_t>(n));
  }
  ::close(fd);
  return response;
}

void pump_poller_until(const std::function<bool()> &condition,
                       std::chrono::milliseconds timeout = 2s) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!condition() && std::chrono::steady_clock::now() < deadline)
    rtpmidid::poller.wait(std::chrono::milliseconds{5});
}
} // namespace

void test_rawmidi_export_unexport() {
  settings.rawmidi.clear();
  settings.connect_to.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-rawmidi.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);

  settings_t::rawmidi_t raw;
  raw.device = "/dev/snd/midiC0D0";
  raw.name = "Test Rawmidi";
  raw.local_udp_port = "0";
  raw.remote_udp_port = "0";
  settings.rawmidi.push_back(raw);

  const std::string id = "rawmidi:/dev/snd/midiC0D0";
  auto before = find_device(list(*control, "local"), id);
  ASSERT_TRUE(before.type == "rawmidi");
  ASSERT_FALSE(before.exported);
  ASSERT_TRUE(before.status == "available");
  ASSERT_EQUAL(before.peer_ids.size(), 0u);

  auto exported =
      run_safe(*control, "device.export", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(exported));
  ASSERT_EQUAL(router->peers.size(), 2u);
  auto after_export = find_device(list(*control, "local"), id);
  ASSERT_TRUE(after_export.exported);
  ASSERT_TRUE(after_export.status == "exported");
  ASSERT_GT(after_export.peer_ids.size(), 0u);
  ASSERT_TRUE(std::holds_alternative<share_info_t>(after_export.share));
  const auto &share = std::get<share_info_t>(after_export.share);
  ASSERT_GT(share.port, 0);
  ASSERT_GT(share.addresses.size(), 0u);

  auto again =
      run_safe(*control, "device.export", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(again));
  ASSERT_TRUE(is_already(again));
  ASSERT_EQUAL(router->peers.size(), 2u);

  auto unexported = run_safe(*control, "device.unexport",
                             FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(unexported));
  ASSERT_EQUAL(router->peers.size(), 0u);
  auto after_unexport = find_device(list(*control, "local"), id);
  ASSERT_FALSE(after_unexport.exported);
  ASSERT_TRUE(after_unexport.status == "available");
  ASSERT_TRUE(std::holds_alternative<std::nullptr_t>(after_unexport.share));

  auto reexported =
      run_safe(*control, "device.export", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(reexported));
  ASSERT_EQUAL(router->peers.size(), 2u);
  run_safe(*control, "device.unexport", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_EQUAL(router->peers.size(), 0u);
  settings.rawmidi.clear();
}

void test_rawmidi_runtime_export_command() {
  settings.rawmidi.clear();
  settings.connect_to.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-runtime.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);

  auto result = run_safe(
      *control, "export.rawmidi",
      R"({"device":"/dev/snd/midiC0D0","name":"Runtime Raw","local_udp_port":"0"})");
  ASSERT_TRUE(is_ok(result));
  const std::string id = "rawmidi:/dev/snd/midiC0D0";
  auto entry = find_device(list(*control, "local"), id);
  ASSERT_TRUE(entry.name == "Runtime Raw");
  ASSERT_TRUE(entry.exported);

  run_safe(*control, "device.unexport", FMT::format(R"({{"id":"{}"}})", id));
  auto available = find_device(list(*control, "local"), id);
  ASSERT_TRUE(available.name == "Runtime Raw");
  ASSERT_FALSE(available.exported);
  settings.rawmidi.clear();
}

void test_alsa_export_unexport_and_internal_rejected() {
  settings.rawmidi.clear();
  settings.connect_to.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-alsa.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);

  std::shared_ptr<aseq_t> internal;
  std::shared_ptr<aseq_t> external;
  try {
    internal = std::make_shared<aseq_t>("rtpmidid-test-devices");
    external = std::make_shared<aseq_t>("DevicesExternal");
  } catch (alsa_connect_exception &exc) {
    ERROR("ALSA CONNECT EXCEPTION: {}", exc.what());
    INFO("Skipping test as ALSA is not available.");
    return;
  }
  control->aseq = internal;
  auto listener = make_local_alsa_multi_listener("Network Export", internal);
  router->add_peer(listener);
  auto *multi = dynamic_cast<local_alsa_multi_listener_t *>(listener.get());
  ASSERT_TRUE(multi != nullptr);

  auto external_port = external->create_port("Devices Keyboard");
  const std::string id =
      FMT::format("alsa-seq:{}:{}", external->client_id, external_port);
  auto before = find_device(list(*control, "local"), id);
  ASSERT_TRUE(before.type == "alsa-seq");
  ASSERT_FALSE(before.exported);

  auto exported =
      run_safe(*control, "device.export", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(exported));
  poller_wait_until([&] {
    return multi->aseqpeers.find(aseq_t::port_t{
               external->client_id, external_port}) != multi->aseqpeers.end();
  });
  ASSERT_EQUAL(multi->aseqpeers.size(), 1u);
  auto after_export = find_device(list(*control, "local"), id);
  ASSERT_TRUE(after_export.exported);
  ASSERT_TRUE(after_export.status == "exported");
  ASSERT_TRUE(std::holds_alternative<share_info_t>(after_export.share));
  const auto &share = std::get<share_info_t>(after_export.share);
  ASSERT_GT(share.port, 0);
  ASSERT_EQUAL(after_export.connections.size(), 0u);

  {
    const auto port = share.port;
    rtpmidid::rtpclient_t client1("Conn1");
    client1.add_server_address("127.0.0.1", std::to_string(port));
    rtpmidid::rtpclient_t client2("Conn2");
    client2.add_server_address("127.0.0.1", std::to_string(port));
    poller_wait_until(
        [&] {
          return client1.peer.status ==
                     rtpmidid::rtppeer_t::status_e::CONNECTED &&
                 client2.peer.status ==
                     rtpmidid::rtppeer_t::status_e::CONNECTED;
        },
        3000ms);
    ASSERT_TRUE(client1.peer.status ==
                rtpmidid::rtppeer_t::status_e::CONNECTED);
    ASSERT_TRUE(client2.peer.status ==
                rtpmidid::rtppeer_t::status_e::CONNECTED);
    auto with_connections = find_device(list(*control, "local"), id);
    ASSERT_EQUAL(with_connections.connections.size(), 2u);
    for (const auto &connection : with_connections.connections) {
      ASSERT_TRUE(connection.latency_ms.has_value());
      ASSERT_TRUE(connection.playout.has_value());
      ASSERT_TRUE(connection.journal.has_value());
      ASSERT_TRUE(connection.rtp_output.has_value());
      ASSERT_TRUE(connection.rtp_input.has_value());
    }
  }

  const std::string internal_id =
      FMT::format("alsa-seq:{}:{}", internal->client_id, 0);
  auto rejected = run_safe(*control, "device.export",
                           FMT::format(R"({{"id":"{}"}})", internal_id));
  ASSERT_TRUE(is_error(rejected));

  auto unexported = run_safe(*control, "device.unexport",
                             FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(unexported));
  poller_wait_until([&] { return multi->aseqpeers.empty(); });
  ASSERT_TRUE(multi->aseqpeers.empty());
  auto after_unexport = find_device(list(*control, "local"), id);
  ASSERT_FALSE(after_unexport.exported);
  ASSERT_TRUE(after_unexport.status == "available");
  ASSERT_TRUE(std::holds_alternative<std::nullptr_t>(after_unexport.share));
  external->disconnect_port(external_port);
  poller_wait_for(20ms);
}

void test_network_import_states_and_disconnect() {
  settings.rawmidi.clear();
  settings.connect_to.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-network.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);

  std::shared_ptr<aseq_t> internal;
  std::shared_ptr<aseq_t> external;
  try {
    internal = std::make_shared<aseq_t>("rtpmidid-test-devices-net");
    external = std::make_shared<aseq_t>("DevicesNetExternal");
  } catch (alsa_connect_exception &exc) {
    ERROR("ALSA CONNECT EXCEPTION: {}", exc.what());
    INFO("Skipping test as ALSA is not available.");
    return;
  }
  control->aseq = internal;
  settings.connect_to.push_back({"127.0.0.1", "5999", "Remote Synth", "0"});

  const std::string id = "connect:127.0.0.1:5999";
  auto discovered = find_device(list(*control, "network"), id);
  ASSERT_TRUE(discovered.status == "discovered");
  ASSERT_TRUE(std::holds_alternative<std::nullptr_t>(discovered.local));
  ASSERT_FALSE(discovered.imported);
  ASSERT_FALSE(discovered.connected);
  auto network_export =
      run_safe(*control, "device.export", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_error(network_export));

  auto imported =
      run_safe(*control, "device.import", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(imported));
  auto available = find_device(list(*control, "network"), id);
  ASSERT_TRUE(available.status == "available");
  ASSERT_TRUE(available.imported);
  ASSERT_FALSE(available.connected);
  ASSERT_EQUAL(available.peer_ids.size(), 1u);
  ASSERT_TRUE(std::holds_alternative<local_device_info_t>(available.local));
  const auto &local_info = std::get<local_device_info_t>(available.local);
  ASSERT_TRUE(local_info.name == "Remote Synth");
  ASSERT_FALSE(local_info.address.empty());
  ASSERT_TRUE(local_info.playout.has_value());
  ASSERT_EQUAL(available.connections.size(), 0u);

  auto unimported = run_safe(*control, "device.unimport",
                             FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(unimported));
  ASSERT_TRUE(find_device(list(*control, "network"), id).status ==
              "discovered");
  auto reimported =
      run_safe(*control, "device.import", FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(reimported));
  available = find_device(list(*control, "network"), id);
  ASSERT_TRUE(available.status == "available");
  ASSERT_EQUAL(available.peer_ids.size(), 1u);

  auto listener_peer = router->get_peer_by_id(available.peer_ids[0]);
  auto *listener = dynamic_cast<local_alsa_listener_t *>(listener_peer.get());
  ASSERT_TRUE(listener != nullptr);
  auto external_port = external->create_port("Net Client");
  const aseq_t::port_t external_address{external->client_id, external_port};
  const aseq_t::port_t listener_address{internal->client_id,
                                        listener->alsaport};
  external->connect(external_address, listener_address);
  poller_wait_until([&] {
    return find_device(list(*control, "network"), id).status == "connected";
  });
  auto connected = find_device(list(*control, "network"), id);
  ASSERT_TRUE(connected.status == "connected");
  ASSERT_TRUE(connected.connected);
  ASSERT_GT(connected.peer_ids.size(), 1u);
  ASSERT_GT(connected.connections.size(), 0u);
  ASSERT_TRUE(connected.connections[0].latency_ms.has_value());
  ASSERT_TRUE(connected.connections[0].playout.has_value());
  ASSERT_TRUE(connected.connections[0].journal.has_value());
  ASSERT_TRUE(std::holds_alternative<local_device_info_t>(connected.local));
  auto connected_local = std::get<local_device_info_t>(connected.local);
  ASSERT_EQUAL(connected_local.alsa_connections.size(), 1u);
  ASSERT_TRUE(connected_local.alsa_connections[0].address ==
              FMT::format("{}:{}", external->client_id, external_port));

  // Disconnecting the ALSA target must keep the imported listener.
  auto alsa_disconnected =
      run_safe(*control, "alsa.disconnect",
               FMT::format(R"({{"from":"{}","to":"{}","bidirectional":true}})",
                           connected_local.address,
                           connected_local.alsa_connections[0].address));
  ASSERT_TRUE(is_ok(alsa_disconnected));
  poller_wait_until([&] {
    return find_device(list(*control, "network"), id).status == "available";
  });
  auto still_imported = find_device(list(*control, "network"), id);
  ASSERT_TRUE(still_imported.status == "available");
  ASSERT_TRUE(still_imported.imported);
  ASSERT_FALSE(still_imported.connected);
  ASSERT_TRUE(
      std::holds_alternative<local_device_info_t>(still_imported.local));
  ASSERT_EQUAL(std::get<local_device_info_t>(still_imported.local)
                   .alsa_connections.size(),
               0u);

  external->connect(external_address, listener_address);
  poller_wait_until([&] {
    return find_device(list(*control, "network"), id).status == "connected";
  });
  ASSERT_TRUE(find_device(list(*control, "network"), id).status == "connected");

  auto disconnected = run_safe(*control, "device.disconnect",
                               FMT::format(R"({{"id":"{}"}})", id));
  ASSERT_TRUE(is_ok(disconnected));
  poller_wait_for(20ms);
  auto after = find_device(list(*control, "network"), id);
  ASSERT_TRUE(after.status == "discovered");
  ASSERT_FALSE(after.imported);
  ASSERT_FALSE(after.connected);
  settings.connect_to.clear();
  external->disconnect_port(external_port);
  poller_wait_for(20ms);
}

void test_connect_by_address() {
  settings.rawmidi.clear();
  settings.connect_to.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-address.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);

  std::shared_ptr<aseq_t> internal;
  try {
    internal = std::make_shared<aseq_t>("rtpmidid-test-devices-addr");
  } catch (alsa_connect_exception &exc) {
    ERROR("ALSA CONNECT EXCEPTION: {}", exc.what());
    INFO("Skipping test as ALSA is not available.");
    return;
  }
  control->aseq = internal;

  auto result =
      run_safe(*control, "connect", R"({"address":"127.0.0.1:5999"})");
  ASSERT_TRUE(is_ok(result));
  auto *connect = std::get_if<connect_result_t>(&result);
  ASSERT_TRUE(connect != nullptr);
  ASSERT_EQUAL(connect->hostname.value_or(""), "127.0.0.1");
  ASSERT_EQUAL(connect->port.value_or(""), "5999");
  auto entry = find_device(list(*control, "network"),
                           "rtpmidi:127.0.0.1:5999:127.0.0.1:5999");
  ASSERT_TRUE(entry.status == "available");
  ASSERT_TRUE(entry.imported);
  ASSERT_TRUE(std::holds_alternative<local_device_info_t>(entry.local));
  const auto &local_info = std::get<local_device_info_t>(entry.local);
  ASSERT_TRUE(local_info.name == "127.0.0.1:5999");
  ASSERT_EQUAL(config_string(entry, "hostname"), "127.0.0.1");
  ASSERT_EQUAL(config_string(entry, "port"), "5999");

  auto default_port =
      run_safe(*control, "connect", R"({"address":"127.0.0.2"})");
  ASSERT_TRUE(is_ok(default_port));
  auto *default_connect = std::get_if<connect_result_t>(&default_port);
  ASSERT_TRUE(default_connect != nullptr);
  ASSERT_EQUAL(default_connect->port.value_or(""), "5004");
  auto default_entry = find_device(list(*control, "network"),
                                   "rtpmidi:127.0.0.2:5004:127.0.0.2");
  ASSERT_TRUE(default_entry.status == "available");

  auto repeated =
      run_safe(*control, "connect", R"({"address":"127.0.0.1:5999"})");
  ASSERT_TRUE(is_ok(repeated));
  ASSERT_TRUE(is_already(repeated));

  auto invalid =
      run_safe(*control, "connect", R"({"address":"127.0.0.1:notaport"})");
  ASSERT_TRUE(is_error(invalid));
}

void test_alsa_list_connect_disconnect() {
  settings.rawmidi.clear();
  settings.connect_to.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-alsa-cmd.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);

  std::shared_ptr<aseq_t> internal;
  std::shared_ptr<aseq_t> external;
  try {
    internal = std::make_shared<aseq_t>("rtpmidid-test-devices-alsa-cmd");
    external = std::make_shared<aseq_t>("DevicesAlsaCmdExternal");
  } catch (alsa_connect_exception &exc) {
    ERROR("ALSA CONNECT EXCEPTION: {}", exc.what());
    INFO("Skipping test as ALSA is not available.");
    return;
  }
  control->aseq = internal;

  auto export_listener =
      make_local_alsa_multi_listener("Network Export", internal);
  router->add_peer(export_listener);
  auto *export_multi =
      dynamic_cast<local_alsa_multi_listener_t *>(export_listener.get());
  ASSERT_TRUE(export_multi != nullptr);

  auto ext_port = external->create_port("Keyboard Out");
  const auto ext_address = FMT::format("{}:{}", external->client_id, ext_port);

  auto connected =
      run_safe(*control, "connect", R"({"address":"127.0.0.1:5999"})");
  ASSERT_TRUE(is_ok(connected));
  local_alsa_listener_t *remote_listener = nullptr;
  router->for_each_peer<local_alsa_listener_t>([&](auto *listener) {
    if (listener->remote_name == "127.0.0.1:5999")
      remote_listener = listener;
  });
  ASSERT_TRUE(remote_listener != nullptr);
  const auto remote_address =
      FMT::format("{}:{}", internal->client_id, remote_listener->alsaport);
  const auto export_address =
      FMT::format("{}:{}", internal->client_id, export_multi->port);

  auto listing_result = run_safe(*control, "alsa.list", "{}");
  auto *listing_ptr = std::get_if<alsa_list_t>(&listing_result);
  ASSERT_TRUE(listing_ptr != nullptr);
  auto &listing = *listing_ptr;
  ASSERT_EQUAL(listing.clients.size() > 0, true);
  auto ext_entry = find_alsa_port(listing, ext_address);
  ASSERT_TRUE(ext_entry.has_value());
  ASSERT_TRUE(ext_entry->capabilities.subs_read);
  ASSERT_TRUE(ext_entry->capabilities.subs_write);
  auto remote_entry = find_alsa_port(listing, remote_address);
  ASSERT_TRUE(remote_entry.has_value());
  ASSERT_TRUE(remote_entry->daemon.value_or(false));
  ASSERT_TRUE(remote_entry->role.value_or("") == "remote_peer");
  ASSERT_TRUE(remote_entry->role_name.value_or("") == "127.0.0.1:5999");
  auto export_entry = find_alsa_port(listing, export_address);
  ASSERT_TRUE(export_entry.has_value());
  ASSERT_TRUE(export_entry->role.value_or("") == "network_export");
  ASSERT_TRUE(export_entry->role_name.value_or("") == "Network Export");

  auto invalid =
      run_safe(*control, "alsa.connect",
               FMT::format(R"({{"from":"bad","to":"{}"}})", remote_address));
  ASSERT_TRUE(is_error(invalid));
  auto self = run_safe(*control, "alsa.connect",
                       FMT::format(R"({{"from":"{}","to":"{}"}})",
                                   remote_address, remote_address));
  ASSERT_TRUE(is_error(self));

  auto result = run_safe(
      *control, "alsa.connect",
      FMT::format(R"({{"from":"{}","to":"{}"}})", ext_address, remote_address));
  ASSERT_TRUE(is_ok(result));
  const auto *op = as_alsa_operation(result);
  ASSERT_TRUE(op != nullptr);
  ASSERT_TRUE(op->results.has_value());
  ASSERT_EQUAL(op->results->size(), 2u);
  ASSERT_TRUE((*op->results)[0].ok.value_or(false));
  ASSERT_TRUE((*op->results)[1].ok.value_or(false));
  ASSERT_TRUE(remote_listener->connection_count > 0);
  ASSERT_TRUE(remote_listener->rtpmidiclientworker_peer_id !=
              MIDIPEER_ID_INVALID);
  ASSERT_TRUE(!remote_listener->local_name.empty());

  auto after_connect_result = run_safe(*control, "alsa.list", "{}");
  auto *after_connect_ptr = std::get_if<alsa_list_t>(&after_connect_result);
  ASSERT_TRUE(after_connect_ptr != nullptr);
  auto remote_after = find_alsa_port(*after_connect_ptr, remote_address);
  ASSERT_TRUE(remote_after.has_value());
  ASSERT_TRUE(string_list_contains(remote_after->connections.to, ext_address));
  ASSERT_TRUE(
      string_list_contains(remote_after->connections.from, ext_address));
  auto ext_after = find_alsa_port(*after_connect_ptr, ext_address);
  ASSERT_TRUE(ext_after.has_value());
  ASSERT_TRUE(string_list_contains(ext_after->connections.to, remote_address));
  ASSERT_TRUE(
      string_list_contains(ext_after->connections.from, remote_address));

  auto repeat = run_safe(
      *control, "alsa.connect",
      FMT::format(R"({{"from":"{}","to":"{}"}})", ext_address, remote_address));
  ASSERT_TRUE(is_ok(repeat));
  const auto *repeat_op = as_alsa_operation(repeat);
  ASSERT_TRUE(repeat_op != nullptr);
  ASSERT_TRUE(repeat_op->results.has_value());
  ASSERT_TRUE((*repeat_op->results)[0].already.value_or(false));
  ASSERT_TRUE((*repeat_op->results)[1].already.value_or(false));

  auto disconnected_result = run_safe(
      *control, "alsa.disconnect",
      FMT::format(R"({{"from":"{}","to":"{}"}})", ext_address, remote_address));
  ASSERT_TRUE(is_ok(disconnected_result));
  const auto *disconnected_op = as_alsa_operation(disconnected_result);
  ASSERT_TRUE(disconnected_op != nullptr);
  ASSERT_TRUE(disconnected_op->results.has_value());
  ASSERT_TRUE((*disconnected_op->results)[0].removed.value_or(false));
  ASSERT_TRUE((*disconnected_op->results)[1].removed.value_or(false));
  ASSERT_EQUAL(remote_listener->connection_count, 0);
  ASSERT_TRUE(remote_listener->rtpmidiclientworker_peer_id ==
              MIDIPEER_ID_INVALID);
  auto after_disconnect_result = run_safe(*control, "alsa.list", "{}");
  auto *after_disconnect_ptr =
      std::get_if<alsa_list_t>(&after_disconnect_result);
  ASSERT_TRUE(after_disconnect_ptr != nullptr);
  auto ext_final = find_alsa_port(*after_disconnect_ptr, ext_address);
  ASSERT_TRUE(ext_final.has_value());
  ASSERT_EQUAL(ext_final->connections.to.size(), 0u);
  ASSERT_EQUAL(ext_final->connections.from.size(), 0u);

  int read_only_port = snd_seq_create_simple_port(
      external->seq, "Read Only",
      SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ, SND_SEQ_TYPE_INET);
  ASSERT_TRUE(read_only_port >= 0);
  const auto read_only_address =
      FMT::format("{}:{}", external->client_id, read_only_port);
  auto partial = run_safe(*control, "alsa.connect",
                          FMT::format(R"({{"from":"{}","to":"{}"}})",
                                      ext_address, read_only_address));
  ASSERT_TRUE(is_ok(partial));
  const auto *partial_op = as_alsa_operation(partial);
  ASSERT_TRUE(partial_op != nullptr);
  ASSERT_TRUE(partial_op->warnings.has_value());
  ASSERT_EQUAL(partial_op->warnings->size(), 1u);
  ASSERT_TRUE(partial_op->results.has_value());
  bool one_ok = ((*partial_op->results)[0].ok.value_or(false) &&
                 (*partial_op->results)[1].error.has_value()) ||
                ((*partial_op->results)[1].ok.value_or(false) &&
                 (*partial_op->results)[0].error.has_value());
  ASSERT_TRUE(one_ok);
  auto partial_disconnect =
      run_safe(*control, "alsa.disconnect",
               FMT::format(R"({{"from":"{}","to":"{}"}})", ext_address,
                           read_only_address));
  ASSERT_TRUE(is_ok(partial_disconnect));
  const auto *partial_disconnect_op = as_alsa_operation(partial_disconnect);
  ASSERT_TRUE(partial_disconnect_op != nullptr);
  ASSERT_TRUE(partial_disconnect_op->results.has_value());
  ASSERT_FALSE((*partial_disconnect_op->results)[0].removed.value_or(true));
  ASSERT_TRUE((*partial_disconnect_op->results)[1].removed.value_or(false));

  auto one_way =
      run_safe(*control, "alsa.connect",
               FMT::format(R"({{"from":"{}","to":"{}","bidirectional":false}})",
                           read_only_address, ext_address));
  ASSERT_TRUE(is_ok(one_way));
  const auto *one_way_op = as_alsa_operation(one_way);
  ASSERT_TRUE(one_way_op != nullptr);
  ASSERT_TRUE(one_way_op->results.has_value());
  ASSERT_EQUAL(one_way_op->results->size(), 1u);
  auto one_way_disconnect =
      run_safe(*control, "alsa.disconnect",
               FMT::format(R"({{"from":"{}","to":"{}","bidirectional":false}})",
                           read_only_address, ext_address));
  ASSERT_TRUE(is_ok(one_way_disconnect));
  const auto *one_way_disconnect_op = as_alsa_operation(one_way_disconnect);
  ASSERT_TRUE(one_way_disconnect_op != nullptr);
  ASSERT_TRUE(one_way_disconnect_op->results.has_value());
  ASSERT_TRUE((*one_way_disconnect_op->results)[0].removed.value_or(false));

  const size_t peers_before = router->peers.size();
  auto export_connect = run_safe(
      *control, "alsa.connect",
      FMT::format(R"({{"from":"{}","to":"{}"}})", ext_address, export_address));
  ASSERT_TRUE(is_ok(export_connect));
  ASSERT_EQUAL(export_multi->aseqpeers.size(), 1u);
  ASSERT_GT(router->peers.size(), peers_before);
  auto export_disconnect = run_safe(
      *control, "alsa.disconnect",
      FMT::format(R"({{"from":"{}","to":"{}"}})", ext_address, export_address));
  ASSERT_TRUE(is_ok(export_disconnect));
  ASSERT_EQUAL(export_multi->aseqpeers.size(), 0u);
  ASSERT_EQUAL(router->peers.size(), peers_before);

  settings.connect_to.clear();
  external->disconnect_port(ext_port);
  poller_wait_for(20ms);
}

void test_malformed_command_params_do_not_crash() {
  settings.rawmidi.clear();
  settings.connect_to.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-malformed.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);

  const std::vector<std::string> bad_payloads = {
      "[]", "{}", "\"x\"", "123", R"({"id":null})", R"({"from":1})",
  };
  for (const auto &payload : bad_payloads) {
    for (const auto &command : control_commands()) {
      try {
        auto result = run_control_command(*control, command.name, payload);
        ASSERT_TRUE(!result.valueless_by_exception());
      } catch (const std::exception &) {
      }
    }
  }
  for (const auto &payload : bad_payloads) {
    ASSERT_TRUE(is_error(run_safe(*control, "router.remove", payload)));
    ASSERT_TRUE(is_error(run_safe(*control, "router.connect", payload)));
    ASSERT_TRUE(is_error(run_safe(*control, "router.disconnect", payload)));
  }

  for (const char *line :
       {"{}", "[]", R"({"method":"router.remove","params":[]})",
        R"({"method":"router.remove","params":{}})",
        R"({"method":"router.connect","params":{}})",
        R"({"method":"router.disconnect","params":{}})"}) {
    std::string response;
    std::atomic<bool> response_done{false};
    std::thread client([&] {
      response = control_socket_request(settings.control_filename, line);
      response_done = true;
    });
    pump_poller_until([&] { return response_done.load(); });
    client.join();
    ASSERT_TRUE(response_done.load());
    ASSERT_TRUE(response.find("\"error\"") != std::string::npos);
  }

  std::shared_ptr<aseq_t> internal;
  try {
    internal = std::make_shared<aseq_t>("rtpmidid-test-devices-malformed");
  } catch (alsa_connect_exception &exc) {
    INFO("Skipping peer-command part as ALSA is not available.");
    return;
  }
  control->aseq = internal;
  auto listener = std::make_shared<local_alsa_listener_t>(
      "Malformed Peer", "127.0.0.1", "5999", internal, "0");
  for (const char *cmd : {"add_endpoint", "remove_endpoint"}) {
    peer_command_params_t params = endpoint_command_params_t{};
    auto result = listener->command(cmd, params);
    ASSERT_TRUE(std::holds_alternative<error_result_t>(result));
  }
  listener.reset();

  bool rawmidi_rejected = false;
  try {
    auto result = run_control_command(
        *control, "router.create",
        R"({"type":"local_rawmidi_t","name":"evil","device":"/tmp/not-a-rawmidi"})");
    rawmidi_rejected = is_error(result);
  } catch (const std::exception &) {
    rawmidi_rejected = true;
  }
  ASSERT_TRUE(rawmidi_rejected);
  rawmidi_rejected = false;
  try {
    auto result = run_control_command(*control, "export.rawmidi",
                                      R"({"device":"/dev/null"})");
    rawmidi_rejected = is_error(result) ||
                       std::holds_alternative<export_error_t>(result) ||
                       !std::holds_alternative<ok_result_t>(result);
  } catch (const std::exception &) {
    rawmidi_rejected = true;
  }
  ASSERT_TRUE(rawmidi_rejected);
}

void test_control_socket_permissions() {
  settings.rawmidi.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-perms.sock";
  settings.control_group = "audio";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);
  struct stat st = {};
  ASSERT_EQUAL(::stat(settings.control_filename.c_str(), &st), 0);
  ASSERT_EQUAL(static_cast<unsigned int>(st.st_mode & 0777), 0660u);
  control.reset();
  ::unlink(settings.control_filename.c_str());
}

/// The control socket owns a worker thread for socket I/O and JSON parsing,
/// but stateful commands must still execute on the poller thread.
void test_control_socket_worker_dispatches_to_poller() {
  settings.rawmidi.clear();
  settings.control_group.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-thread.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);
  const std::string socketfile = settings.control_filename;

  std::atomic<bool> malformed_done{false};
  std::atomic<bool> status_sent{false};
  std::atomic<bool> status_done{false};
  std::string malformed_response;
  std::string status_response;
  std::thread client([&] {
    malformed_response = control_socket_request(socketfile, "{}");
    malformed_done = true;
    status_sent = true;
    status_response = control_socket_request(
        socketfile, R"({"id":7,"method":"status","params":{}})");
    status_done = true;
  });

  // Invalid requests are rejected by the worker without touching the poller.
  auto deadline = std::chrono::steady_clock::now() + 2s;
  while (!malformed_done.load() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(5ms);
  ASSERT_TRUE(malformed_done.load());
  ASSERT_TRUE(malformed_response.find("\"error\"") != std::string::npos);

  // A valid command must wait until the poller thread runs its queue.
  while (!status_sent.load() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(5ms);
  ASSERT_TRUE(status_sent.load());
  std::this_thread::sleep_for(100ms);
  ASSERT_FALSE(status_done.load());

  pump_poller_until([&] { return status_done.load(); });
  client.join();

  ASSERT_TRUE(status_done.load());
  ASSERT_TRUE(status_response.find("\"result\"") != std::string::npos);
  ASSERT_TRUE(status_response.find("\"id\":7") != std::string::npos);
  control.reset();
  ::unlink(socketfile.c_str());
}

/// Destroying the control socket must wake a worker blocked on a poller
/// response instead of deadlocking shutdown.
void test_control_socket_shutdown_unblocks_worker() {
  settings.rawmidi.clear();
  settings.control_group.clear();
  settings.control_filename = "/tmp/rtpmidid-test-devices-shutdown.sock";
  std::shared_ptr<midirouter_t> router;
  std::shared_ptr<control_socket_t> control;
  setup_control(router, control);
  const std::string socketfile = settings.control_filename;

  std::atomic<bool> sent{false};
  std::atomic<bool> done{false};
  std::string response;
  std::thread client([&] {
    sent = true;
    response = control_socket_request(socketfile,
                                      R"({"method":"status","params":{}})");
    done = true;
  });

  auto deadline = std::chrono::steady_clock::now() + 2s;
  while (!sent.load() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(5ms);
  // Give the worker time to accept and block waiting for the poller.
  std::this_thread::sleep_for(100ms);

  const auto start = std::chrono::steady_clock::now();
  control.reset();
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);
  ASSERT_LT(elapsed.count(), 1000);
  client.join();
  ASSERT_TRUE(done.load());
  ASSERT_TRUE(response.find("\"error\"") != std::string::npos);
  ::unlink(socketfile.c_str());
}

int main(int argc, char **argv) {
  test_case_t tests{
      TEST(test_rawmidi_export_unexport),
      TEST(test_rawmidi_runtime_export_command),
      TEST(test_alsa_export_unexport_and_internal_rejected),
      TEST(test_network_import_states_and_disconnect),
      TEST(test_connect_by_address),
      TEST(test_alsa_list_connect_disconnect),
      TEST(test_malformed_command_params_do_not_crash),
      TEST(test_control_socket_permissions),
      TEST(test_control_socket_worker_dispatches_to_poller),
      TEST(test_control_socket_shutdown_unblocks_worker),
  };
  return tests.run(argc, argv) ? 0 : 1;
}

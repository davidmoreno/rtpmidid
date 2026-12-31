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
#include <memory>
#include <rtpmidid/mdns_rtpmidi.hpp>
#include <rtpmidid/rtpclient.hpp>
#include <string>
#include <sys/stat.h>

using namespace std::chrono_literals;

namespace rtpmididns {
using json_t = json::value_t;
// NOLINTNEXTLINE
settings_t settings;
// NOLINTNEXTLINE
std::shared_ptr<::rtpmidid::mdns_rtpmidi_t> mdns;
// NOLINTNEXTLINE
const char *VERSION = "TEST";
} // namespace rtpmididns

namespace {
using namespace rtpmididns;

json_t find_device(const json_t &entries, const std::string &id) {
  if (entries.is_array()) {
    for (const auto &entry : entries) {
      if (entry.value("id", "") == id)
        return entry;
    }
  }
  return json_t::object();
}

json_t list(control_socket_t &control, const std::string &location) {
  return run_control_command(control, "list", json_t{{"location", location}});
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
  ASSERT_TRUE(before.value("type", "") == "rawmidi");
  ASSERT_FALSE(before.value("exported", true));
  ASSERT_TRUE(before.value("status", "") == "available");
  ASSERT_EQUAL(before["peer_ids"].size(), 0u);

  auto exported =
      run_control_command(*control, "device.export", json_t{{"id", id}});
  ASSERT_TRUE(exported.value("ok", false));
  ASSERT_EQUAL(router->peers.size(), 2u);
  auto after_export = find_device(list(*control, "local"), id);
  ASSERT_TRUE(after_export.value("exported", false));
  ASSERT_TRUE(after_export.value("status", "") == "exported");
  ASSERT_GT(after_export["peer_ids"].size(), 0u);
  ASSERT_TRUE(after_export["share"].is_object());
  ASSERT_GT(after_export["share"]["port"].get<int>(), 0);
  ASSERT_GT(after_export["share"]["addresses"].size(), 0u);

  auto again =
      run_control_command(*control, "device.export", json_t{{"id", id}});
  ASSERT_TRUE(again.value("ok", false));
  ASSERT_TRUE(again.value("already", false));
  ASSERT_EQUAL(router->peers.size(), 2u);

  auto unexported =
      run_control_command(*control, "device.unexport", json_t{{"id", id}});
  ASSERT_TRUE(unexported.value("ok", false));
  ASSERT_EQUAL(router->peers.size(), 0u);
  auto after_unexport = find_device(list(*control, "local"), id);
  ASSERT_FALSE(after_unexport.value("exported", true));
  ASSERT_TRUE(after_unexport.value("status", "") == "available");
  ASSERT_TRUE(after_unexport["share"].is_null());

  // Can be exported again from the same configuration.
  auto reexported =
      run_control_command(*control, "device.export", json_t{{"id", id}});
  ASSERT_TRUE(reexported.value("ok", false));
  ASSERT_EQUAL(router->peers.size(), 2u);
  run_control_command(*control, "device.unexport", json_t{{"id", id}});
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

  auto result = run_control_command(*control, "export.rawmidi",
                                    json_t{{"device", "/dev/snd/midiC0D0"},
                                           {"name", "Runtime Raw"},
                                           {"local_udp_port", "0"}});
  ASSERT_TRUE(result.value("ok", false));
  const std::string id = "rawmidi:/dev/snd/midiC0D0";
  auto entry = find_device(list(*control, "local"), id);
  ASSERT_TRUE(entry.value("name", "") == "Runtime Raw");
  ASSERT_TRUE(entry.value("exported", false));

  run_control_command(*control, "device.unexport", json_t{{"id", id}});
  auto available = find_device(list(*control, "local"), id);
  ASSERT_TRUE(available.value("name", "") == "Runtime Raw");
  ASSERT_FALSE(available.value("exported", true));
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
  ASSERT_TRUE(before.value("type", "") == "alsa-seq");
  ASSERT_FALSE(before.value("exported", true));

  auto exported =
      run_control_command(*control, "device.export", json_t{{"id", id}});
  ASSERT_TRUE(exported.value("ok", false));
  poller_wait_until([&] {
    return multi->aseqpeers.find(aseq_t::port_t{
               external->client_id, external_port}) != multi->aseqpeers.end();
  });
  ASSERT_EQUAL(multi->aseqpeers.size(), 1u);
  auto after_export = find_device(list(*control, "local"), id);
  ASSERT_TRUE(after_export.value("exported", false));
  ASSERT_TRUE(after_export.value("status", "") == "exported");
  ASSERT_TRUE(after_export["share"].is_object());
  ASSERT_GT(after_export["share"]["port"].get<int>(), 0);
  ASSERT_EQUAL(after_export["connections"].size(), 0u);

  // Several remote clients on one exported peer produce one connection entry
  // each, with latency/playout/journal info.
  {
    const auto port = after_export["share"]["port"].get<int>();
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
    ASSERT_EQUAL(with_connections["connections"].size(), 2u);
    for (const auto &connection : with_connections["connections"]) {
      ASSERT_TRUE(connection.contains("latency_ms"));
      ASSERT_TRUE(connection.contains("playout"));
      ASSERT_TRUE(connection.contains("journal"));
      ASSERT_TRUE(connection.contains("rtp_output"));
    }
  }

  // The daemon's own Network Export port must not be exportable.
  const std::string internal_id =
      FMT::format("alsa-seq:{}:{}", internal->client_id, 0);
  auto rejected = run_control_command(*control, "device.export",
                                      json_t{{"id", internal_id}});
  ASSERT_TRUE(rejected.contains("error"));

  auto unexported =
      run_control_command(*control, "device.unexport", json_t{{"id", id}});
  ASSERT_TRUE(unexported.value("ok", false));
  poller_wait_until([&] { return multi->aseqpeers.empty(); });
  ASSERT_TRUE(multi->aseqpeers.empty());
  auto after_unexport = find_device(list(*control, "local"), id);
  ASSERT_FALSE(after_unexport.value("exported", true));
  ASSERT_TRUE(after_unexport.value("status", "") == "available");
  ASSERT_TRUE(after_unexport["share"].is_null());
  // Disconnect the external port cleanup.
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
  ASSERT_TRUE(discovered.value("status", "") == "discovered");
  ASSERT_TRUE(discovered["local"].is_null());
  ASSERT_FALSE(discovered.value("imported", true));
  ASSERT_FALSE(discovered.value("connected", true));
  auto network_export =
      run_control_command(*control, "device.export", json_t{{"id", id}});
  ASSERT_TRUE(network_export.contains("error"));

  auto imported =
      run_control_command(*control, "device.import", json_t{{"id", id}});
  ASSERT_TRUE(imported.value("ok", false));
  auto available = find_device(list(*control, "network"), id);
  ASSERT_TRUE(available.value("status", "") == "available");
  ASSERT_TRUE(available.value("imported", false));
  ASSERT_FALSE(available.value("connected", true));
  ASSERT_EQUAL(available["peer_ids"].size(), 1u);
  ASSERT_TRUE(available["local"].is_object());
  ASSERT_TRUE(available["local"].value("name", "") == "Remote Synth");
  ASSERT_TRUE(available["local"]["address"].is_string());
  ASSERT_TRUE(available["local"].contains("playout"));
  ASSERT_EQUAL(available["connections"].size(), 0u);

  // available -> discovered -> available again
  auto unimported =
      run_control_command(*control, "device.unimport", json_t{{"id", id}});
  ASSERT_TRUE(unimported.value("ok", false));
  ASSERT_TRUE(find_device(list(*control, "network"), id).value("status", "") ==
              "discovered");
  auto reimported =
      run_control_command(*control, "device.import", json_t{{"id", id}});
  ASSERT_TRUE(reimported.value("ok", false));
  available = find_device(list(*control, "network"), id);
  ASSERT_TRUE(available.value("status", "") == "available");
  ASSERT_EQUAL(available["peer_ids"].size(), 1u);

  auto listener_peer =
      router->get_peer_by_id(available["peer_ids"][0].get<peer_id_t>());
  auto *listener = dynamic_cast<local_alsa_listener_t *>(listener_peer.get());
  ASSERT_TRUE(listener != nullptr);
  auto external_port = external->create_port("Net Client");
  external->connect(aseq_t::port_t{external->client_id, external_port},
                    aseq_t::port_t{internal->client_id, listener->alsaport});
  poller_wait_until([&] {
    return find_device(list(*control, "network"), id).value("status", "") ==
           "connected";
  });
  auto connected = find_device(list(*control, "network"), id);
  ASSERT_TRUE(connected.value("status", "") == "connected");
  ASSERT_TRUE(connected.value("connected", false));
  ASSERT_GT(connected["peer_ids"].size(), 1u);
  ASSERT_GT(connected["connections"].size(), 0u);
  ASSERT_TRUE(connected["connections"][0].contains("latency_ms"));
  ASSERT_TRUE(connected["connections"][0].contains("playout"));
  ASSERT_TRUE(connected["connections"][0].contains("journal"));

  auto disconnected =
      run_control_command(*control, "device.disconnect", json_t{{"id", id}});
  ASSERT_TRUE(disconnected.value("ok", false));
  poller_wait_for(20ms);
  auto after = find_device(list(*control, "network"), id);
  ASSERT_TRUE(after.value("status", "") == "discovered");
  ASSERT_FALSE(after.value("imported", true));
  ASSERT_FALSE(after.value("connected", true));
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

  auto result = run_control_command(*control, "connect",
                                    json_t{{"address", "127.0.0.1:5999"}});
  ASSERT_TRUE(result.value("ok", false));
  ASSERT_TRUE(result.value("hostname", "") == "127.0.0.1");
  ASSERT_TRUE(result.value("port", "") == "5999");
  auto entry = find_device(list(*control, "network"),
                           "rtpmidi:127.0.0.1:5999:127.0.0.1:5999");
  ASSERT_TRUE(entry.value("status", "") == "available");
  ASSERT_TRUE(entry.value("imported", false));
  ASSERT_TRUE(entry["local"].is_object());
  ASSERT_TRUE(entry["local"].value("name", "") == "127.0.0.1:5999");
  ASSERT_TRUE(entry["config"].value("hostname", "") == "127.0.0.1");
  ASSERT_TRUE(entry["config"].value("port", "") == "5999");

  // Default port is 5004.
  auto default_port = run_control_command(*control, "connect",
                                          json_t{{"address", "127.0.0.2"}});
  ASSERT_TRUE(default_port.value("ok", false));
  ASSERT_TRUE(default_port.value("port", "") == "5004");
  auto default_entry = find_device(list(*control, "network"),
                                   "rtpmidi:127.0.0.2:5004:127.0.0.2");
  ASSERT_TRUE(default_entry.value("status", "") == "available");

  auto repeated = run_control_command(*control, "connect",
                                      json_t{{"address", "127.0.0.1:5999"}});
  ASSERT_TRUE(repeated.value("ok", false));
  ASSERT_TRUE(repeated.value("already", false));

  auto invalid = run_control_command(*control, "connect",
                                     json_t{{"address", "127.0.0.1:notaport"}});
  ASSERT_TRUE(invalid.contains("error"));
}

json_t find_alsa_port(const json_t &listing, const std::string &address) {
  if (!listing.is_object() || !listing["clients"].is_array())
    return json_t::object();
  for (const auto &client : listing["clients"]) {
    if (!client.contains("ports") || !client["ports"].is_array())
      continue;
    for (const auto &port : client["ports"]) {
      if (port.value("address", "") == address)
        return port;
    }
  }
  return json_t::object();
}

bool json_array_contains(const json_t &array, const std::string &value) {
  if (!array.is_array())
    return false;
  for (const auto &item : array) {
    if (item.is_string() && item.get<std::string>() == value)
      return true;
  }
  return false;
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

  auto connected = run_control_command(*control, "connect",
                                       json_t{{"address", "127.0.0.1:5999"}});
  ASSERT_TRUE(connected.value("ok", false));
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

  auto listing = run_control_command(*control, "alsa.list", json_t::object());
  ASSERT_TRUE(listing.contains("clients"));
  ASSERT_TRUE(listing.contains("daemon_client"));
  auto ext_entry = find_alsa_port(listing, ext_address);
  ASSERT_TRUE(ext_entry.is_object());
  ASSERT_TRUE(ext_entry["capabilities"].value("subs_read", false));
  ASSERT_TRUE(ext_entry["capabilities"].value("subs_write", false));
  auto remote_entry = find_alsa_port(listing, remote_address);
  ASSERT_TRUE(remote_entry.is_object());
  ASSERT_TRUE(remote_entry.value("daemon", false));
  ASSERT_TRUE(remote_entry.value("role", "") == "remote_peer");
  ASSERT_TRUE(remote_entry.value("role_name", "") == "127.0.0.1:5999");
  auto export_entry = find_alsa_port(listing, export_address);
  ASSERT_TRUE(export_entry.value("role", "") == "network_export");
  ASSERT_TRUE(export_entry.value("role_name", "") == "Network Export");

  // Invalid and self connections are rejected.
  auto invalid =
      run_control_command(*control, "alsa.connect",
                          json_t{{"from", "bad"}, {"to", remote_address}});
  ASSERT_TRUE(invalid.contains("error"));
  auto self = run_control_command(
      *control, "alsa.connect",
      json_t{{"from", remote_address}, {"to", remote_address}});
  ASSERT_TRUE(self.contains("error"));

  // Bidirectional connection to an imported remote peer starts its RTP client.
  auto result = run_control_command(
      *control, "alsa.connect",
      json_t{{"from", ext_address}, {"to", remote_address}});
  ASSERT_TRUE(result.value("ok", false));
  ASSERT_EQUAL(result["results"].size(), 2u);
  ASSERT_TRUE(result["results"][0].value("ok", false));
  ASSERT_TRUE(result["results"][1].value("ok", false));
  ASSERT_TRUE(remote_listener->connection_count > 0);
  ASSERT_TRUE(remote_listener->rtpmidiclientworker_peer_id !=
              MIDIPEER_ID_INVALID);
  ASSERT_TRUE(!remote_listener->local_name.empty());

  auto after_connect =
      run_control_command(*control, "alsa.list", json_t::object());
  auto remote_after = find_alsa_port(after_connect, remote_address);
  ASSERT_TRUE(remote_after.is_object());
  ASSERT_TRUE(
      json_array_contains(remote_after["connections"]["to"], ext_address));
  ASSERT_TRUE(
      json_array_contains(remote_after["connections"]["from"], ext_address));
  auto ext_after = find_alsa_port(after_connect, ext_address);
  ASSERT_TRUE(
      json_array_contains(ext_after["connections"]["to"], remote_address));
  ASSERT_TRUE(
      json_array_contains(ext_after["connections"]["from"], remote_address));

  // Repeating is idempotent.
  auto repeat = run_control_command(
      *control, "alsa.connect",
      json_t{{"from", ext_address}, {"to", remote_address}});
  ASSERT_TRUE(repeat.value("ok", false));
  ASSERT_TRUE(repeat["results"][0].value("already", false));
  ASSERT_TRUE(repeat["results"][1].value("already", false));

  auto disconnected = run_control_command(
      *control, "alsa.disconnect",
      json_t{{"from", ext_address}, {"to", remote_address}});
  ASSERT_TRUE(disconnected.value("ok", false));
  ASSERT_TRUE(disconnected["results"][0].value("removed", false));
  ASSERT_TRUE(disconnected["results"][1].value("removed", false));
  ASSERT_EQUAL(remote_listener->connection_count, 0);
  ASSERT_TRUE(remote_listener->rtpmidiclientworker_peer_id ==
              MIDIPEER_ID_INVALID);
  auto after_disconnect =
      run_control_command(*control, "alsa.list", json_t::object());
  auto ext_final = find_alsa_port(after_disconnect, ext_address);
  ASSERT_EQUAL(ext_final["connections"]["to"].size(), 0u);
  ASSERT_EQUAL(ext_final["connections"]["from"].size(), 0u);

  // "As much as possible": a port with READ/SUBS_READ can send but cannot
  // receive, so only its outgoing direction is connected.
  int read_only_port = snd_seq_create_simple_port(
      external->seq, "Read Only",
      SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ, SND_SEQ_TYPE_INET);
  ASSERT_TRUE(read_only_port >= 0);
  const auto read_only_address =
      FMT::format("{}:{}", external->client_id, read_only_port);
  auto partial = run_control_command(
      *control, "alsa.connect",
      json_t{{"from", ext_address}, {"to", read_only_address}});
  ASSERT_TRUE(partial.value("ok", false));
  ASSERT_TRUE(partial.contains("warnings"));
  ASSERT_EQUAL(partial["warnings"].size(), 1u);
  bool one_ok = (partial["results"][0].value("ok", false) &&
                 partial["results"][1].contains("error")) ||
                (partial["results"][1].value("ok", false) &&
                 partial["results"][0].contains("error"));
  ASSERT_TRUE(one_ok);
  auto partial_disconnect = run_control_command(
      *control, "alsa.disconnect",
      json_t{{"from", ext_address}, {"to", read_only_address}});
  ASSERT_TRUE(partial_disconnect.value("ok", false));
  ASSERT_FALSE(partial_disconnect["results"][0].value("removed", true));
  ASSERT_TRUE(partial_disconnect["results"][1].value("removed", false));

  // One-way connections are supported with bidirectional=false.
  auto one_way = run_control_command(*control, "alsa.connect",
                                     json_t{{"from", read_only_address},
                                            {"to", ext_address},
                                            {"bidirectional", false}});
  ASSERT_TRUE(one_way.value("ok", false));
  ASSERT_EQUAL(one_way["results"].size(), 1u);
  auto one_way_disconnect =
      run_control_command(*control, "alsa.disconnect",
                          json_t{{"from", read_only_address},
                                 {"to", ext_address},
                                 {"bidirectional", false}});
  ASSERT_TRUE(one_way_disconnect.value("ok", false));
  ASSERT_TRUE(one_way_disconnect["results"][0].value("removed", false));

  // Connecting bidi to the Network Export port creates one RTP listener and
  // disconnecting removes it.
  const size_t peers_before = router->peers.size();
  auto export_connect = run_control_command(
      *control, "alsa.connect",
      json_t{{"from", ext_address}, {"to", export_address}});
  ASSERT_TRUE(export_connect.value("ok", false));
  ASSERT_EQUAL(export_multi->aseqpeers.size(), 1u);
  ASSERT_GT(router->peers.size(), peers_before);
  auto export_disconnect = run_control_command(
      *control, "alsa.disconnect",
      json_t{{"from", ext_address}, {"to", export_address}});
  ASSERT_TRUE(export_disconnect.value("ok", false));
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

  const std::vector<json_t> bad_payloads = {
      json_t::array(), json_t::object(),        json_t("x"),
      json_t(123),     json_t{{"id", nullptr}}, json_t{{"from", 1}},
  };
  for (const auto &payload : bad_payloads) {
    for (const auto &command : control_commands()) {
      // Must return an error/result or throw a handled exception, never abort
      // on missing or malformed keys.
      try {
        auto result = run_control_command(*control, command.name, payload);
        ASSERT_FALSE(result.is_null());
      } catch (const std::exception &) {
        // The HTTP and control-socket dispatchers convert exceptions to 400.
      }
    }
  }
  for (const auto &payload : bad_payloads) {
    auto removed = run_control_command(*control, "router.remove", payload);
    ASSERT_TRUE(removed.is_object());
    auto connected = run_control_command(*control, "router.connect", payload);
    ASSERT_TRUE(connected.is_object());
    auto disconnected =
        run_control_command(*control, "router.disconnect", payload);
    ASSERT_TRUE(disconnected.is_object());
  }

  // Malformed control socket JSON must return an error, not crash.
  for (const char *line :
       {"{}", "[]", R"({"method":"router.remove","params":[]})",
        R"({"method":"router.remove","params":{}})",
        R"({"method":"router.connect","params":{}})",
        R"({"method":"router.disconnect","params":{}})"}) {
    auto response = json_t::parse(control->parse_command(line));
    ASSERT_TRUE(response.is_object());
    const bool has_error =
        response.contains("error") ||
        (response.contains("result") && response["result"].is_object() &&
         response["result"].contains("error"));
    ASSERT_TRUE(has_error);
  }

  // Peer commands with missing arguments must return an error, not crash.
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
    auto result = listener->command(cmd, json_t::object());
    ASSERT_TRUE(result.is_object());
    ASSERT_TRUE(result.contains("error"));
  }
  listener.reset();

  // Rawmidi peers only accept real rawmidi device paths.
  bool rawmidi_rejected = false;
  try {
    run_control_command(*control, "router.create",
                        json_t{{"type", "local_rawmidi_t"},
                               {"name", "evil"},
                               {"device", "/tmp/not-a-rawmidi"}});
  } catch (const std::exception &) {
    rawmidi_rejected = true;
  }
  ASSERT_TRUE(rawmidi_rejected);
  rawmidi_rejected = false;
  try {
    run_control_command(*control, "export.rawmidi",
                        json_t{{"device", "/dev/null"}});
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
  };
  return tests.run(argc, argv) ? 0 : 1;
}

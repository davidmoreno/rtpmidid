#include "control_commands.hpp"

#include "aseq.hpp"
#include "control_socket.hpp"
#include "factory.hpp"
#include "local_alsa_listener.hpp"
#include "local_alsa_multi_listener.hpp"
#include "local_rawmidi_peer.hpp"
#include "midipeer.hpp"
#include "midirouter.hpp"
#include "network_rtpmidi_listener.hpp"
#include "rtpmidiremotehandler.hpp"
#include "settings.hpp"
#include "stringpp.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <optional>
#include <set>
#include <sys/socket.h>

#include <rtpmidid/mdns_rtpmidi.hpp>

namespace rtpmididns {
extern const char *VERSION;

namespace {
std::string maybe_string(const json_t &j, const char *key, const char *def) {
  if (j.is_object()) {
    auto it = j.find(key);
    if (it != j.end()) {
      if (it->is_string())
        return it->get<std::string>();
      if (it->is_number_integer())
        return std::to_string(it->get<int64_t>());
      if (it->is_number_unsigned())
        return std::to_string(it->get<uint64_t>());
      if (it->is_number_float())
        return std::to_string(it->get<double>());
    }
  }
  return def;
}

std::string json_to_string(const json_t &value) {
  if (value.is_string())
    return value.get<std::string>();
  if (value.is_number_integer())
    return std::to_string(value.get<int64_t>());
  if (value.is_number_unsigned())
    return std::to_string(value.get<uint64_t>());
  if (value.is_number_float())
    return std::to_string(value.get<double>());
  return "";
}

std::string config_string(const json_t &entry, const char *key) {
  if (!entry.is_object() || !entry.contains("config") ||
      !entry["config"].is_object())
    return "";
  const auto &config = entry["config"];
  auto it = config.find(key);
  if (it == config.end())
    return "";
  return json_to_string(*it);
}

json_t peer_ids_json(const std::vector<peer_id_t> &ids) {
  json_t result = json_t::array();
  std::set<peer_id_t> seen;
  for (auto id : ids) {
    if (seen.insert(id).second)
      result.push_back(id);
  }
  return result;
}

json_t connection_info(const json_t &peer_info, peer_id_t peer_id,
                       const std::string &peer_type,
                       const std::string &owner_name) {
  json_t connection = peer_info;
  if (!connection.is_object())
    return nullptr;
  connection["peer_id"] = peer_id;
  connection["peer_type"] = peer_type;
  if (!owner_name.empty())
    connection["owner_name"] = owner_name;
  return connection;
}

json_t connections_for_peer_ids(control_socket_t &control,
                                const std::vector<peer_id_t> &peer_ids) {
  json_t connections = json_t::array();
  std::set<peer_id_t> seen;
  for (auto peer_id : peer_ids) {
    if (!seen.insert(peer_id).second)
      continue;
    auto peer = control.router->get_peer_by_id(peer_id);
    if (!peer)
      continue;
    try {
      auto status = peer->status();
      const std::string peer_type = peer->get_type();
      const std::string owner_name = status.value("name", "");
      if (status.contains("peer") && status["peer"].is_object()) {
        connections.push_back(
            connection_info(status["peer"], peer_id, peer_type, owner_name));
      } else if (status.contains("peers") && status["peers"].is_array()) {
        for (const auto &peer_info : status["peers"]) {
          if (peer_info.is_object())
            connections.push_back(
                connection_info(peer_info, peer_id, peer_type, owner_name));
        }
      }
    } catch (const std::exception &) {
    }
  }
  return connections;
}

bool is_internal_alsa_client(const aseq_t *aseq, uint8_t client_id) {
  if (!aseq)
    return false;
  return client_id == aseq->client_id || client_id == 0;
}

bool is_exportable_alsa_client(const aseq_t *aseq, uint8_t client_id,
                               const std::string &client_name,
                               aseq_t::client_type_e client_type) {
  if (!aseq)
    return false;
  if (is_internal_alsa_client(aseq, client_id))
    return false;
  if (client_type == aseq_t::client_type_e::TYPE_SYSTEM)
    return false;
  // Exclude ALSA clients created by rtpmidid itself (including announced
  // RTP-MIDI / mDNS servers and other daemon instances).
  if (client_name.rfind("rtpmidid", 0) == 0 ||
      client_name.rfind("devel", 0) == 0)
    return false;
  return true;
}

bool peer_is_network(const midipeer_t *peer) {
  if (!peer)
    return false;
  const std::string type = peer->get_type();
  return type == "network_rtpmidi_listener_t" ||
         type == "network_rtpmidi_client_t";
}

std::vector<peer_id_t> router_neighbors(const midirouter_t &router,
                                        peer_id_t id) {
  std::vector<peer_id_t> neighbors;
  auto it = router.peers.find(id);
  if (it != router.peers.end()) {
    for (auto to : it->second.send_to) {
      if (to != id)
        neighbors.push_back(to);
    }
  }
  for (const auto &[other_id, data] : router.peers) {
    if (other_id == id)
      continue;
    for (auto to : data.send_to) {
      if (to == id && std::find(neighbors.begin(), neighbors.end(), other_id) ==
                          neighbors.end())
        neighbors.push_back(other_id);
    }
  }
  return neighbors;
}

json_t local_ip_addresses_json() {
  json_t addresses = json_t::array();
  struct ifaddrs *ifaddr = nullptr;
  if (getifaddrs(&ifaddr) == 0) {
    for (auto *ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
        continue;
      if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK))
        continue;
      char buffer[INET_ADDRSTRLEN] = {};
      auto *sin = reinterpret_cast<struct sockaddr_in *>(ifa->ifa_addr);
      if (inet_ntop(AF_INET, &sin->sin_addr, buffer, sizeof(buffer)) == nullptr)
        continue;
      const std::string address = buffer;
      if (std::find(addresses.begin(), addresses.end(), address) ==
          addresses.end())
        addresses.push_back(address);
    }
    freeifaddrs(ifaddr);
  }
  if (addresses.empty())
    addresses.push_back("127.0.0.1");
  return addresses;
}

json_t share_info_for_peer(control_socket_t &control, peer_id_t peer_id) {
  auto peer = control.router->get_peer_by_id(peer_id);
  auto *listener = dynamic_cast<network_rtpmidi_listener_t *>(peer.get());
  if (!listener)
    return nullptr;
  return json_t{{"addresses", local_ip_addresses_json()},
                {"port", listener->server.port()}};
}

struct alsa_export_info_t {
  bool exported = false;
  std::vector<peer_id_t> peer_ids;
  peer_id_t network_peer_id = 0;
};

alsa_export_info_t alsa_export_info(control_socket_t &control, uint8_t client,
                                    uint8_t port) {
  alsa_export_info_t info;
  aseq_t::port_t device{client, port};
  control.router->for_each_peer<local_alsa_multi_listener_t>(
      [&](local_alsa_multi_listener_t *listener) {
        auto found = listener->aseqpeers.find(device);
        if (found == listener->aseqpeers.end())
          return;
        info.exported = true;
        info.peer_ids.push_back(listener->peer_id);
        info.peer_ids.push_back(found->second);
        info.network_peer_id = found->second;
      });
  return info;
}

struct rawmidi_export_info_t {
  bool exported = false;
  std::vector<peer_id_t> peer_ids;
  peer_id_t network_peer_id = 0;
};

rawmidi_export_info_t rawmidi_export_info(control_socket_t &control,
                                          const std::string &device) {
  rawmidi_export_info_t info;
  for (const auto &[id, data] : control.router->peers) {
    auto *raw = dynamic_cast<local_rawmidi_peer_t *>(data.peer.get());
    if (!raw || raw->device != device)
      continue;
    info.exported = true;
    info.peer_ids.push_back(id);
    for (auto neighbor_id : router_neighbors(*control.router, id)) {
      auto neighbor = control.router->get_peer_by_id(neighbor_id);
      if (neighbor && peer_is_network(neighbor.get())) {
        info.peer_ids.push_back(neighbor_id);
        if (info.network_peer_id == 0)
          info.network_peer_id = neighbor_id;
      }
    }
  }
  return info;
}

std::vector<local_alsa_listener_t *> matching_local_alsa_listeners(
    control_socket_t &control, const std::string &name,
    const std::string &hostname, const std::string &port) {
  std::vector<local_alsa_listener_t *> result;
  control.router->for_each_peer<local_alsa_listener_t>(
      [&](local_alsa_listener_t *listener) {
        bool matches = false;
        if (hostname.empty() && port.empty()) {
          matches =
              listener->endpoints.empty() && listener->remote_name == name;
        } else {
          for (const auto &endpoint : listener->endpoints) {
            if (endpoint.hostname == hostname && endpoint.port == port) {
              matches = true;
              break;
            }
          }
        }
        if (matches)
          result.push_back(listener);
      });
  return result;
}

void update_network_entry(control_socket_t &control, json_t &entry) {
  const std::string name = entry.value("name", "");
  const std::string hostname = config_string(entry, "hostname");
  const std::string port = config_string(entry, "port");
  auto listeners = matching_local_alsa_listeners(control, name, hostname, port);
  std::vector<peer_id_t> peer_ids;
  bool connected = false;
  for (auto *listener : listeners) {
    peer_ids.push_back(listener->peer_id);
    auto neighbors = router_neighbors(*control.router, listener->peer_id);
    for (auto neighbor : neighbors) {
      peer_ids.push_back(neighbor);
      connected = true;
    }
  }
  json_t local_info = nullptr;
  for (auto *listener : listeners) {
    if (local_info.is_null() && listener->aseq) {
      local_info = json_t{
          {"type", "alsa-seq"},
          {"name", listener->remote_name},
          {"client", listener->aseq->client_id},
          {"port", listener->alsaport},
          {"address",
           FMT::format("{}:{}", listener->aseq->client_id, listener->alsaport)},
      };
      if (!listener->local_name.empty())
        local_info["connected_name"] = listener->local_name;
      local_info["playout"] = listener->aseq->playout_status();
    }
  }
  entry["imported"] = !listeners.empty();
  entry["connected"] = connected;
  entry["status"] = listeners.empty() ? "discovered"
                                      : (connected ? "connected" : "available");
  entry["peer_ids"] = peer_ids_json(peer_ids);
  entry["local"] = local_info;
  entry["connections"] = connections_for_peer_ids(control, peer_ids);
}

bool network_entry_exists(const std::vector<json_t> &entries,
                          const std::string &name, const std::string &hostname,
                          const std::string &port) {
  for (const auto &entry : entries) {
    if (entry.value("location", "") != "network")
      continue;
    if (entry.value("name", "") != name)
      continue;
    if (config_string(entry, "hostname") == hostname &&
        config_string(entry, "port") == port)
      return true;
  }
  return false;
}

bool lookup_exportable_alsa_port(control_socket_t &control, uint8_t client,
                                 uint8_t port, std::string &joined_name) {
  if (!control.aseq)
    return false;
  bool found = false;
  control.aseq->for_devices([&](uint8_t client_id, const std::string &name,
                                aseq_t::client_type_e client_type) {
    if (found || client_id != client)
      return;
    if (!is_exportable_alsa_client(control.aseq.get(), client_id, name,
                                   client_type))
      return;
    control.aseq->for_ports(client_id,
                            [&](uint8_t port_id, const std::string &port_name) {
                              if (port_id == port) {
                                joined_name = aseq_join_names(name, port_name);
                                found = true;
                              }
                            });
  });
  return found;
}

local_alsa_multi_listener_t *find_export_listener(control_socket_t &control,
                                                  const std::string &name) {
  local_alsa_multi_listener_t *found = nullptr;
  control.router->for_each_peer<local_alsa_multi_listener_t>(
      [&](local_alsa_multi_listener_t *listener) {
        if (found)
          return;
        if (name.empty() || listener->name == name)
          found = listener;
      });
  return found;
}

std::optional<settings_t::rawmidi_t>
find_rawmidi_config(const control_socket_t &control,
                    const std::string &device) {
  for (const auto &raw : settings.rawmidi) {
    if (raw.device == device)
      return raw;
  }
  for (const auto &raw : control.runtime_rawmidi) {
    if (raw.device == device)
      return raw;
  }
  return std::nullopt;
}

void remember_rawmidi_config(control_socket_t &control,
                             const settings_t::rawmidi_t &raw) {
  if (raw.device.empty())
    return;
  for (const auto &existing : settings.rawmidi) {
    if (existing.device == raw.device)
      return;
  }
  for (auto &existing : control.runtime_rawmidi) {
    if (existing.device == raw.device) {
      existing = raw;
      return;
    }
  }
  control.runtime_rawmidi.push_back(raw);
}

json_t list_devices(control_socket_t &control, const json_t &params) {
  const std::string location = params.is_object()
                                   ? params.value("location", "local,network")
                                   : "local,network";
  const std::string type = params.is_object() ? params.value("type", "") : "";
  const bool want_local = location.find("local") != std::string::npos ||
                          location == "all" || location.empty();
  const bool want_network = location.find("network") != std::string::npos ||
                            location == "all" || location.empty();
  auto matches_type = [&](const std::string &candidate) {
    return type.empty() || type.find(candidate) != std::string::npos;
  };

  std::vector<json_t> entries;
  if (want_local && control.aseq)
    control.aseq->for_devices([&](uint8_t client_id,
                                  const std::string &client_name,
                                  aseq_t::client_type_e client_type) {
      if (!is_exportable_alsa_client(control.aseq.get(), client_id, client_name,
                                     client_type))
        return;
      control.aseq->for_ports(client_id, [&](uint8_t port_id,
                                             const std::string &port_name) {
        if (!matches_type("alsa-seq"))
          return;
        auto name = aseq_join_names(client_name, port_name);
        auto export_info = alsa_export_info(control, client_id, port_id);
        auto connections =
            connections_for_peer_ids(control, export_info.peer_ids);
        entries.push_back(
            {{"id", FMT::format("alsa-seq:{}:{}", client_id, port_id)},
             {"name", name},
             {"type", "alsa-seq"},
             {"location", "local"},
             {"config", {{"client", client_id}, {"port", port_id}}},
             {"exported", export_info.exported},
             {"imported", false},
             {"connected", export_info.exported},
             {"status", export_info.exported ? "exported" : "available"},
             {"peer_ids", peer_ids_json(export_info.peer_ids)},
             {"share",
              export_info.exported
                  ? share_info_for_peer(control, export_info.network_peer_id)
                  : json_t(nullptr)},
             {"connections", connections}});
      });
    });

  if (want_local) {
    std::set<std::string> seen_rawmidi;
    auto add_rawmidi = [&](const settings_t::rawmidi_t &raw) {
      if (!matches_type("rawmidi"))
        return;
      if (!seen_rawmidi.insert(raw.device).second)
        return;
      auto export_info = rawmidi_export_info(control, raw.device);
      auto connections =
          connections_for_peer_ids(control, export_info.peer_ids);
      json_t config{{"device", raw.device}};
      if (!raw.name.empty())
        config["name"] = raw.name;
      if (!raw.hostname.empty())
        config["hostname"] = raw.hostname;
      if (!raw.local_udp_port.empty())
        config["local_udp_port"] = raw.local_udp_port;
      if (!raw.remote_udp_port.empty())
        config["remote_udp_port"] = raw.remote_udp_port;
      entries.push_back(
          {{"id", FMT::format("rawmidi:{}", raw.device)},
           {"name", raw.name.empty() ? raw.device : raw.name},
           {"type", "rawmidi"},
           {"location", "local"},
           {"config", config},
           {"exported", export_info.exported},
           {"imported", false},
           {"connected", export_info.exported},
           {"status", export_info.exported ? "exported" : "available"},
           {"peer_ids", peer_ids_json(export_info.peer_ids)},
           {"share",
            export_info.exported
                ? share_info_for_peer(control, export_info.network_peer_id)
                : json_t(nullptr)},
           {"connections", connections}});
    };
    for (const auto &raw : settings.rawmidi)
      add_rawmidi(raw);
    for (const auto &raw : control.runtime_rawmidi)
      add_rawmidi(raw);
  }

  if (want_network && control.mdns) {
    std::set<std::string> seen;
    for (const auto &remote : control.mdns->remote_announcements) {
      if (!matches_type("rtpmidi"))
        continue;
      const auto remote_id = FMT::format("rtpmidi:{}:{}:{}", remote.address,
                                         remote.port, remote.name);
      if (!seen.insert(remote_id).second)
        continue;
      entries.push_back(
          {{"id", remote_id},
           {"name", remote.name},
           {"type", "rtpmidi"},
           {"location", "network"},
           {"config", {{"hostname", remote.address}, {"port", remote.port}}},
           {"exported", false},
           {"imported", false},
           {"connected", false},
           {"status", "discovered"},
           {"peer_ids", json_t::array()}});
    }
  }

  if (want_network && matches_type("rtpmidi")) {
    for (const auto &connect : settings.connect_to) {
      json_t config{{"hostname", connect.hostname}, {"port", connect.port}};
      if (!connect.local_udp_port.empty())
        config["local_udp_port"] = connect.local_udp_port;
      entries.push_back(
          {{"id", FMT::format("connect:{}:{}", connect.hostname, connect.port)},
           {"name", connect.name},
           {"type", "rtpmidi"},
           {"location", "network"},
           {"config", config},
           {"exported", false},
           {"imported", false},
           {"connected", false},
           {"status", "discovered"},
           {"peer_ids", json_t::array()}});
    }
    // Existing local_alsa_listener_t peers can remain after their mDNS
    // announcement disappears or when they were created by `connect`/import.
    // List them too so they can be managed from the API/UI.
    control.router->for_each_peer<local_alsa_listener_t>(
        [&](local_alsa_listener_t *listener) {
          if (listener->endpoints.empty()) {
            if (network_entry_exists(entries, listener->remote_name, "", ""))
              return;
            entries.push_back(
                {{"id", FMT::format("rtpmidi:::{}", listener->remote_name)},
                 {"name", listener->remote_name},
                 {"type", "rtpmidi"},
                 {"location", "network"},
                 {"config", {{"hostname", ""}, {"port", ""}}},
                 {"exported", false},
                 {"imported", false},
                 {"connected", false},
                 {"status", "discovered"},
                 {"peer_ids", json_t::array()}});
            return;
          }
          for (const auto &endpoint : listener->endpoints) {
            if (network_entry_exists(entries, listener->remote_name,
                                     endpoint.hostname, endpoint.port))
              continue;
            entries.push_back(
                {{"id", FMT::format("rtpmidi:{}:{}:{}", endpoint.hostname,
                                    endpoint.port, listener->remote_name)},
                 {"name", listener->remote_name},
                 {"type", "rtpmidi"},
                 {"location", "network"},
                 {"config",
                  {{"hostname", endpoint.hostname}, {"port", endpoint.port}}},
                 {"exported", false},
                 {"imported", false},
                 {"connected", false},
                 {"status", "discovered"},
                 {"peer_ids", json_t::array()}});
          }
        });
  }

  if (want_network) {
    for (auto &entry : entries) {
      if (entry.value("location", "") == "network")
        update_network_entry(control, entry);
    }
  }

  return json_t(entries);
}

json_t mdns_status(const std::shared_ptr<rtpmidid::mdns_rtpmidi_t> &mdns) {
  if (!mdns)
    return json_t{{"status", "Not available"}};

  std::vector<json_t> announcements;
  for (auto &announcement : mdns->announcements)
    announcements.push_back(
        {{"name", announcement.name}, {"port", announcement.port}});

  std::vector<json_t> remote_announcements;
  for (auto &announcement : mdns->remote_announcements)
    remote_announcements.push_back({{"name", announcement.name},
                                    {"hostname", announcement.address},
                                    {"port", announcement.port}});

  return json_t{{"status", "Available"},
                {"announcements", announcements},
                {"remote_announcements", remote_announcements}};
}

std::optional<json_t> find_device_entry(control_socket_t &control,
                                        const std::string &id) {
  auto entries = list_devices(control, json_t{{"location", "local,network"}});
  if (!entries.is_array())
    return std::nullopt;
  for (const auto &entry : entries) {
    if (entry.value("id", "") == id)
      return entry;
  }
  return std::nullopt;
}

json_t device_export(control_socket_t &control, const json_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return json_t{{"error", "Need device id"}};
  const std::string id = params["id"];
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return json_t{{"error", FMT::format("Unknown device '{}'", id)}};
  const auto &entry = *entry_opt;
  const std::string location = entry.value("location", "");
  const std::string type = entry.value("type", "");
  if (location != "local")
    return json_t{{"error", "Only local devices can be exported"}};

  if (type == "alsa-seq") {
    if (!control.aseq)
      return json_t{{"error", "ALSA sequencer unavailable"}};
    uint8_t client = static_cast<uint8_t>(entry["config"].value("client", 0));
    uint8_t port = static_cast<uint8_t>(entry["config"].value("port", 0));
    std::string joined_name;
    if (!lookup_exportable_alsa_port(control, client, port, joined_name))
      return json_t{{"error", "Device cannot be exported"}};
    auto *listener =
        find_export_listener(control, maybe_string(params, "listener", ""));
    if (!listener)
      return json_t{
          {"error", "No export listener configured (check [alsa_announce])"}};
    aseq_t::port_t device_port{client, port};
    if (listener->aseqpeers.find(device_port) != listener->aseqpeers.end())
      return json_t{{"ok", true}, {"already", true}};
    try {
      control.aseq->connect(
          device_port, aseq_t::port_t{control.aseq->client_id, listener->port});
      // ALSA delivers PORT_SUBSCRIBED to the peer client, not to the client
      // that initiated the subscription, so the poller will not see this
      // connection. Register it with the export listener explicitly.
      listener->new_alsa_connection(device_port, joined_name);
    } catch (const std::exception &e) {
      return json_t{{"error", e.what()}};
    }
    return json_t{{"ok", true}};
  }

  if (type == "rawmidi") {
    const std::string device = config_string(entry, "device");
    if (device.empty())
      return json_t{{"error", "Rawmidi device missing"}};
    if (rawmidi_export_info(control, device).exported)
      return json_t{{"ok", true}, {"already", true}};
    settings_t::rawmidi_t raw;
    auto raw_opt = find_rawmidi_config(control, device);
    if (raw_opt) {
      raw = *raw_opt;
    } else {
      raw.device = device;
      raw.name = entry.value("name", "");
      if (raw.name == device)
        raw.name = "";
      raw.hostname = config_string(entry, "hostname");
      raw.local_udp_port = config_string(entry, "local_udp_port");
      raw.remote_udp_port = config_string(entry, "remote_udp_port");
    }
    try {
      create_rawmidi_rtpclient_pair(control.router.get(), raw);
      remember_rawmidi_config(control, raw);
    } catch (const std::exception &e) {
      return json_t{{"error", e.what()}};
    }
    return json_t{{"ok", true}};
  }

  return json_t{{"error", "Device type cannot be exported"}};
}

json_t device_unexport(control_socket_t &control, const json_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return json_t{{"error", "Need device id"}};
  const std::string id = params["id"];
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return json_t{{"error", FMT::format("Unknown device '{}'", id)}};
  const auto &entry = *entry_opt;
  if (entry.value("location", "") != "local")
    return json_t{{"error", "Only local devices can be unexported"}};
  const std::string type = entry.value("type", "");

  if (type == "alsa-seq") {
    if (!control.aseq)
      return json_t{{"error", "ALSA sequencer unavailable"}};
    uint8_t client = static_cast<uint8_t>(entry["config"].value("client", 0));
    uint8_t port = static_cast<uint8_t>(entry["config"].value("port", 0));
    aseq_t::port_t device_port{client, port};
    std::vector<local_alsa_multi_listener_t *> exporters;
    control.router->for_each_peer<local_alsa_multi_listener_t>(
        [&](local_alsa_multi_listener_t *listener) {
          if (listener->aseqpeers.find(device_port) !=
              listener->aseqpeers.end())
            exporters.push_back(listener);
        });
    for (auto *listener : exporters) {
      aseq_t::port_t listener_port{control.aseq->client_id, listener->port};
      control.aseq->disconnect_if_connected(device_port, listener_port);
      control.aseq->disconnect_if_connected(listener_port, device_port);
      // Same ALSA asymmetry as export: the unsubscribe event goes to the peer
      // client, so remove the listener mapping directly.
      listener->remove_alsa_connection(device_port);
    }
    return json_t{{"ok", true}};
  }

  if (type == "rawmidi") {
    const std::string device = config_string(entry, "device");
    std::set<peer_id_t> network_ids;
    std::set<peer_id_t> rawmidi_ids;
    for (const auto &[peer_id, data] : control.router->peers) {
      auto *raw = dynamic_cast<local_rawmidi_peer_t *>(data.peer.get());
      if (!raw || raw->device != device)
        continue;
      rawmidi_ids.insert(peer_id);
      for (auto neighbor_id : router_neighbors(*control.router, peer_id)) {
        auto neighbor = control.router->get_peer_by_id(neighbor_id);
        if (neighbor && peer_is_network(neighbor.get()))
          network_ids.insert(neighbor_id);
      }
    }
    for (auto peer_id : network_ids)
      control.router->remove_peer(peer_id);
    for (auto peer_id : rawmidi_ids)
      control.router->remove_peer(peer_id);
    return json_t{{"ok", true}};
  }

  return json_t{{"error", "Device type cannot be unexported"}};
}

json_t device_import(control_socket_t &control, const json_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return json_t{{"error", "Need device id"}};
  const std::string id = params["id"];
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return json_t{{"error", FMT::format("Unknown device '{}'", id)}};
  const auto &entry = *entry_opt;
  if (entry.value("location", "") != "network")
    return json_t{{"error", "Only network devices can be imported"}};
  const std::string name = entry.value("name", "");
  const std::string hostname = config_string(entry, "hostname");
  const std::string port = config_string(entry, "port");
  if (hostname.empty() || port.empty())
    return json_t{{"error", "Device has no endpoint to connect to"}};
  if (!matching_local_alsa_listeners(control, name, hostname, port).empty())
    return json_t{{"ok", true}, {"already", true}};
  if (!control.aseq)
    return json_t{{"error", "ALSA sequencer unavailable"}};
  std::string local_udp_port = config_string(entry, "local_udp_port");
  if (local_udp_port.empty())
    local_udp_port = "0";
  try {
    auto peer = make_local_alsa_listener(control.router, name, hostname, port,
                                         control.aseq, local_udp_port);
    if (!peer->peer_id)
      control.router->add_peer(peer);
  } catch (const std::exception &e) {
    return json_t{{"error", e.what()}};
  }
  return json_t{{"ok", true}};
}

struct parsed_rtpmidi_address_t {
  std::string hostname;
  std::string port;
};

std::optional<parsed_rtpmidi_address_t>
parse_rtpmidi_address(const std::string &input) {
  const std::string raw = trim_copy(input);
  if (raw.empty())
    return std::nullopt;
  std::string hostname;
  std::string port = "5004";
  if (raw.front() == '[') {
    auto close = raw.find(']');
    if (close == std::string::npos)
      return std::nullopt;
    hostname = raw.substr(1, close - 1);
    if (close + 1 < raw.size()) {
      if (raw[close + 1] != ':')
        return std::nullopt;
      port = raw.substr(close + 2);
    }
  } else {
    auto last_colon = raw.rfind(':');
    if (last_colon != std::string::npos && raw.find(':') == last_colon) {
      hostname = raw.substr(0, last_colon);
      port = raw.substr(last_colon + 1);
    } else {
      hostname = raw;
    }
  }
  if (hostname.empty() || port.empty())
    return std::nullopt;
  for (char c : port) {
    if (!std::isdigit(static_cast<unsigned char>(c)))
      return std::nullopt;
  }
  try {
    size_t consumed = 0;
    const long parsed_port = std::stol(port, &consumed);
    if (consumed != port.size() || parsed_port <= 0 || parsed_port > 65535)
      return std::nullopt;
    port = std::to_string(parsed_port);
  } catch (const std::exception &) {
    return std::nullopt;
  }
  return parsed_rtpmidi_address_t{hostname, port};
}

/// Create (or reuse) the local ALSA listener that imports a remote RTP-MIDI
/// endpoint.
json_t connect_remote_peer(control_socket_t &control, const std::string &name,
                           const std::string &hostname, const std::string &port,
                           const std::string &local_udp_port) {
  if (!control.aseq)
    return json_t{{"error", "ALSA sequencer unavailable"}};
  if (!matching_local_alsa_listeners(control, name, hostname, port).empty())
    return json_t{{"ok", true}, {"already", true}};
  try {
    auto peer = make_local_alsa_listener(control.router, name, hostname, port,
                                         control.aseq, local_udp_port);
    if (!peer->peer_id)
      control.router->add_peer(peer);
  } catch (const std::exception &e) {
    return json_t{{"error", e.what()}};
  }
  return json_t{
      {"ok", true}, {"name", name}, {"hostname", hostname}, {"port", port}};
}

json_t device_remove_network_listener(control_socket_t &control,
                                      const json_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return json_t{{"error", "Need device id"}};
  const std::string id = params["id"];
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return json_t{{"error", FMT::format("Unknown device '{}'", id)}};
  const auto &entry = *entry_opt;
  if (entry.value("location", "") != "network")
    return json_t{{"error", "Only network devices can be disconnected"}};
  const std::string name = entry.value("name", "");
  const std::string hostname = config_string(entry, "hostname");
  const std::string port = config_string(entry, "port");
  auto listeners = matching_local_alsa_listeners(control, name, hostname, port);
  if (listeners.empty())
    return json_t{{"ok", true}, {"already", true}};

  std::vector<std::shared_ptr<midipeer_t>> peers_to_remove;
  for (auto *listener : listeners) {
    auto peer = control.router->get_peer_by_id(listener->peer_id);
    if (peer)
      peers_to_remove.push_back(peer);
  }
  for (auto &peer : peers_to_remove) {
    auto *listener = dynamic_cast<local_alsa_listener_t *>(peer.get());
    if (!listener)
      continue;
    if (listener->rtpmidiclientworker_peer_id != MIDIPEER_ID_INVALID)
      listener->disconnect_from_remote_server();
    listener->connection_count = 0;
    if (control.remote_handler)
      control.remote_handler->forget_peer(peer.get());
    auto peer_id = peer->peer_id;
    control.router->remove_peer(peer_id);
    peer.reset();
  }
  return json_t{{"ok", true}};
}
} // namespace

const std::vector<control_command_t> &control_commands() {
  static const std::vector<control_command_t> commands{
      {"status", "Return status of the daemon",
       [](control_socket_t &control, const json_t &) {
         return json_t{
             {"version", VERSION},
             {"settings",
              {{"alsa_name", settings.alsa_name},
               {"control_filename", settings.control_filename},
               {"web_port", settings.web_port},
               {"web_address", settings.web_address},
               {"playout_strategy",
                rtpmidid::to_string(settings.playout.strategy)},
               {"playout_buffer_ms", settings.playout.fixed_buffer_ms}}},
             {"router", control.router->status()},
             {"mdns", mdns_status(control.mdns)}};
       }},
      {"router.remove", "Remove a peer from the router",
       [](control_socket_t &control, const json_t &params) {
         peer_id_t peer_id = params.is_array() ? params[0].get<peer_id_t>()
                                               : params["id"].get<peer_id_t>();
         control.router->remove_peer(peer_id);
         return json_t{{"ok", true}};
       }},
      {"router.connect", "Connects two peers at the router. Unidirectional.",
       [](control_socket_t &control, const json_t &params) {
         peer_id_t from_peer_id = params["from"];
         peer_id_t to_peer_id = params["to"];
         control.router->connect(from_peer_id, to_peer_id);
         return json_t{{"ok", true}};
       }},
      {"router.disconnect",
       "Disconnects two peers at the router. Unidirectional.",
       [](control_socket_t &control, const json_t &params) {
         peer_id_t from_peer_id = params["from"];
         peer_id_t to_peer_id = params["to"];
         control.router->disconnect(from_peer_id, to_peer_id);
         return json_t{{"ok", true}};
       }},
      {"connect",
       "Import a remote RTP-MIDI peer by IP or IP:port. Params: address "
       "(or single positional string), optional name, local_udp_port.",
       [](control_socket_t &control, const json_t &params) {
         std::string raw_address;
         std::string name;
         std::string local_udp_port = "0";
         if (params.is_string()) {
           raw_address = params.get<std::string>();
         } else if (params.is_array()) {
           if (params.size() != 1 || !params[0].is_string())
             return json_t{{"error", "Need address as IP or IP:port"}};
           raw_address = params[0].get<std::string>();
         } else if (params.is_object()) {
           if (!params.contains("address") || !params["address"].is_string())
             return json_t{{"error", "Need address as IP or IP:port"}};
           raw_address = params["address"].get<std::string>();
           name = maybe_string(params, "name", "");
           local_udp_port = maybe_string(params, "local_udp_port", "0");
         } else {
           return json_t{{"error", "Need address as IP or IP:port"}};
         }
         auto parsed = parse_rtpmidi_address(raw_address);
         if (!parsed)
           return json_t{
               {"error", "Invalid address; use IP, host, or IP:port"}};
         if (name.empty())
           name = trim_copy(raw_address);
         return connect_remote_peer(control, name, parsed->hostname,
                                    parsed->port, local_udp_port);
       }},
      {"router.create", "Create a new peer of the specified type and params",
       [](control_socket_t &control, const json_t &params) {
         std::string type = params.value("type", "");
         if (type == "local_rawmidi_t") {
           auto peer = make_rawmidi_peer(params.value("name", ""),
                                         params.value("device", ""));
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "network_rtpmidi_client_t") {
           auto peer = make_network_rtpmidi_client(
               params.value("name", ""), params.value("hostname", ""),
               maybe_string(params, "port", "5004"));
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "network_rtpmidi_listener_t") {
           auto peer = make_network_rtpmidi_listener(
               params.value("name", ""),
               maybe_string(params, "udp_port", "5004"));
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "local_alsa_peer_t") {
           auto peer =
               make_local_alsa_peer(params.value("name", ""), control.aseq);
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "list")
           return json_t{{"local_rawmidi_t", "name, device"},
                         {"network_rtpmidi_client_t", "name, hostname, port"},
                         {"network_rtpmidi_listener_t", "name, udp_port"},
                         {"local_alsa_peer_t", "name"}};
         return json_t{{"error", "Unknown peer type"}};
       }},
      {"mdns.remove", "Delete a mdns announcement",
       [](control_socket_t &control, const json_t &params) {
         std::string name = params.value("name", "");
         std::string hostname = params.value("hostname", "");
         int32_t port = params.value("port", 0);
         if (control.mdns)
           control.mdns->remove_announcement(name, hostname, port);
         return json_t{{"ok", true}};
       }},
      {"export.rawmidi", "Exports a rawmidi device to ALSA",
       [](control_socket_t &control, const json_t &params) {
         if (!params.is_object() || !params.contains("device"))
           return json_t{{"error", "Need device"},
                         {"params", {{"device", "Path to the device"}}}};
         settings_t::rawmidi_t rawmidi;
         rawmidi.device = params.value("device", "");
         rawmidi.name = maybe_string(params, "name", "");
         rawmidi.local_udp_port = maybe_string(params, "local_udp_port", "0");
         rawmidi.remote_udp_port = maybe_string(params, "remote_udp_port", "0");
         rawmidi.hostname = maybe_string(params, "hostname", "");
         create_rawmidi_rtpclient_pair(control.router.get(), rawmidi);
         remember_rawmidi_config(control, rawmidi);
         return json_t{{"ok", true}};
       }},
      {"device.export", "Export a local device (alsa-seq or rawmidi)",
       [](control_socket_t &control, const json_t &params) {
         return device_export(control, params);
       }},
      {"device.unexport", "Unexport a local device",
       [](control_socket_t &control, const json_t &params) {
         return device_unexport(control, params);
       }},
      {"device.import", "Make a discovered network device available locally",
       [](control_socket_t &control, const json_t &params) {
         return device_import(control, params);
       }},
      {"device.unimport", "Remove an available imported network device",
       [](control_socket_t &control, const json_t &params) {
         return device_remove_network_listener(control, params);
       }},
      {"device.disconnect", "Disconnect and remove an imported network device",
       [](control_socket_t &control, const json_t &params) {
         return device_remove_network_listener(control, params);
       }},
      {"help", "Return help text",
       [](control_socket_t &, const json_t &) {
         std::vector<json_t> res;
         for (const auto &cmd : control_commands())
           res.push_back(
               {{"name", cmd.name}, {"description", cmd.description}});
         return json_t(res);
       }},
      {"list", "List local and network MIDI devices",
       [](control_socket_t &control, const json_t &params) {
         return list_devices(control, params);
       }},
  };
  return commands;
}

json_t run_control_command(control_socket_t &control, const std::string &method,
                           const json_t &params) {
  for (const auto &cmd : control_commands()) {
    if (cmd.name == method)
      return cmd.func(control, params);
  }
  return json_t{{"error", FMT::format("Unknown method '{}'", method)}};
}
} // namespace rtpmididns

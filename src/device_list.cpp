/**
 * Real Time Protocol Music Instrument Digital Interface Daemon
 * Copyright (C) 2019-2026 David Moreno Montero <dmoreno@coralbits.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "device_list.hpp"

#include "aseq.hpp"
#include "control_socket.hpp"
#include "json_helpers.hpp"
#include "local_alsa_listener.hpp"
#include "local_alsa_multi_listener.hpp"
#include "local_rawmidi_peer.hpp"
#include "midipeer.hpp"
#include "midirouter.hpp"
#include "network_rtpmidi_listener.hpp"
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

namespace {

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

} // namespace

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

bool rawmidi_is_exported(control_socket_t &control, const std::string &device) {
  return rawmidi_export_info(control, device).exported;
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

} // namespace rtpmididns

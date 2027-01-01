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
#include <unordered_map>

#include <rtpmidid/mdns_rtpmidi.hpp>

namespace rtpmididns {

namespace {

std::vector<peer_id_t> peer_ids_vector(const std::vector<peer_id_t> &ids) {
  std::vector<peer_id_t> result;
  std::set<peer_id_t> seen;
  for (auto id : ids) {
    if (seen.insert(id).second)
      result.push_back(id);
  }
  return result;
}

peer_status_t connection_info(const rtp_peer_detail_t &detail,
                              peer_id_t peer_id, const std::string &peer_type,
                              const std::string &owner_name) {
  peer_status_t connection;
  connection.latency_ms = detail.latency_ms;
  connection.status = detail.status;
  connection.playout = detail.playout;
  connection.rtp_output = detail.rtp_output;
  connection.rtp_input = detail.rtp_input;
  connection.journal = detail.journal;
  connection.local = detail.local;
  connection.remote = detail.remote;
  connection.peer_id = peer_id;
  connection.peer_type = peer_type;
  if (!owner_name.empty())
    connection.owner_name = owner_name;
  return connection;
}

std::vector<peer_status_t>
connections_for_peer_ids(control_socket_t &control,
                         const std::vector<peer_id_t> &peer_ids) {
  std::vector<peer_status_t> connections;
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
      const std::string owner_name = status.name.value_or("");
      if (status.peer) {
        connections.push_back(
            connection_info(*status.peer, peer_id, peer_type, owner_name));
      } else if (status.peers) {
        for (const auto &peer_info : *status.peers)
          connections.push_back(
              connection_info(peer_info, peer_id, peer_type, owner_name));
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
  if (client_name.rfind("rtpmidid", 0) == 0 ||
      client_name.rfind("devel", 0) == 0)
    return false;
  return true;
}

std::vector<std::string> local_ip_addresses() {
  std::vector<std::string> addresses;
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

std::optional<share_info_t> share_info_for_peer(control_socket_t &control,
                                                peer_id_t peer_id) {
  auto peer = control.router->get_peer_by_id(peer_id);
  auto *listener = dynamic_cast<network_rtpmidi_listener_t *>(peer.get());
  if (!listener)
    return std::nullopt;
  return share_info_t{local_ip_addresses(), listener->server.port()};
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

void set_share(device_entry_t &entry, control_socket_t &control,
               const alsa_export_info_t &export_info) {
  if (export_info.exported) {
    auto share = share_info_for_peer(control, export_info.network_peer_id);
    if (share)
      entry.share = *share;
  }
}

void set_share(device_entry_t &entry, control_socket_t &control,
               const rawmidi_export_info_t &export_info) {
  if (export_info.exported) {
    auto share = share_info_for_peer(control, export_info.network_peer_id);
    if (share)
      entry.share = *share;
  }
}

std::unordered_map<std::string, std::string> alsa_port_names(aseq_t &aseq) {
  std::unordered_map<std::string, std::string> names;
  aseq.for_devices([&](uint8_t client_id, const std::string &client_name,
                       aseq_t::client_type_e) {
    aseq.for_port_infos(client_id, [&](const aseq_t::port_info_t &info) {
      names[FMT::format("{}:{}", client_id, info.port)] =
          aseq_join_names(client_name, info.name);
    });
  });
  return names;
}

void add_listener_alsa_connections(
    local_alsa_listener_t *listener,
    const std::unordered_map<std::string, std::string> &port_names,
    std::vector<local_alsa_connection_info_t> &out,
    std::set<std::string> &seen) {
  if (!listener->aseq)
    return;
  const aseq_t::port_t source{listener->aseq->client_id, listener->alsaport};
  std::set<std::string> addresses;
  listener->aseq->for_connections_directed(
      source, [&](const aseq_t::port_t &other, bool) {
        if (other == source)
          return;
        addresses.insert(FMT::format("{}:{}", other.client, other.port));
      });
  for (const auto &address : addresses) {
    if (!seen.insert(address).second)
      continue;
    local_alsa_connection_info_t connection;
    connection.address = address;
    auto name = port_names.find(address);
    if (name != port_names.end())
      connection.name = name->second;
    out.push_back(std::move(connection));
  }
}

void update_network_entry(control_socket_t &control, device_entry_t &entry) {
  const std::string name = entry.name;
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
  bool have_local = false;
  local_device_info_t info;
  std::unordered_map<std::string, std::string> port_names;
  bool have_port_names = false;
  for (auto *listener : listeners) {
    if (!have_local && listener->aseq) {
      info.type = "alsa-seq";
      info.name = listener->remote_name;
      info.client = listener->aseq->client_id;
      info.port = listener->alsaport;
      info.address =
          FMT::format("{}:{}", listener->aseq->client_id, listener->alsaport);
      if (!listener->local_name.empty())
        info.connected_name = listener->local_name;
      info.playout = listener->aseq->playout_status();
      have_local = true;
    }
    if (listener->aseq && have_local) {
      if (!have_port_names) {
        port_names = alsa_port_names(*listener->aseq);
        have_port_names = true;
      }
      std::set<std::string> seen;
      for (const auto &existing : info.alsa_connections)
        seen.insert(existing.address);
      add_listener_alsa_connections(listener, port_names, info.alsa_connections,
                                    seen);
    }
  }
  if (have_local)
    entry.local = std::move(info);
  entry.imported = !listeners.empty();
  entry.connected = connected;
  entry.status = listeners.empty() ? "discovered"
                                   : (connected ? "connected" : "available");
  entry.peer_ids = peer_ids_vector(peer_ids);
  entry.connections = connections_for_peer_ids(control, peer_ids);
}

bool network_entry_exists(const std::vector<device_entry_t> &entries,
                          const std::string &name, const std::string &hostname,
                          const std::string &port) {
  for (const auto &entry : entries) {
    if (entry.location != "network")
      continue;
    if (entry.name != name)
      continue;
    if (config_string(entry, "hostname") == hostname &&
        config_string(entry, "port") == port)
      return true;
  }
  return false;
}

} // namespace

std::string config_string(const device_entry_t &entry, const char *key) {
  const auto &config = entry.config;
  const std::string k = key;
  if (k == "client")
    return config.client ? std::to_string(*config.client) : "";
  if (k == "port") {
    if (!config.port)
      return "";
    if (auto *integer = std::get_if<int>(&*config.port))
      return std::to_string(*integer);
    if (auto *text = std::get_if<std::string>(&*config.port))
      return *text;
    return "";
  }
  if (k == "device")
    return config.device.value_or("");
  if (k == "name")
    return config.name.value_or("");
  if (k == "hostname")
    return config.hostname.value_or("");
  if (k == "local_udp_port")
    return config.local_udp_port.value_or("");
  if (k == "remote_udp_port")
    return config.remote_udp_port.value_or("");
  return "";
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

std::vector<device_entry_t> list_devices(control_socket_t &control,
                                         const list_params_t &params) {
  const std::string location = params.location.value_or("local,network");
  const std::string type = params.type.value_or("");
  const bool want_local = location.find("local") != std::string::npos ||
                          location == "all" || location.empty();
  const bool want_network = location.find("network") != std::string::npos ||
                            location == "all" || location.empty();
  auto matches_type = [&](const std::string &candidate) {
    return type.empty() || type.find(candidate) != std::string::npos;
  };

  std::vector<device_entry_t> entries;
  if (want_local && control.aseq)
    control.aseq->for_devices([&](uint8_t client_id,
                                  const std::string &client_name,
                                  aseq_t::client_type_e client_type) {
      if (!is_exportable_alsa_client(control.aseq.get(), client_id, client_name,
                                     client_type))
        return;
      control.aseq->for_ports(
          client_id, [&](uint8_t port_id, const std::string &port_name) {
            if (!matches_type("alsa-seq"))
              return;
            auto name = aseq_join_names(client_name, port_name);
            auto export_info = alsa_export_info(control, client_id, port_id);
            device_entry_t entry;
            entry.id = FMT::format("alsa-seq:{}:{}", client_id, port_id);
            entry.name = name;
            entry.type = "alsa-seq";
            entry.location = "local";
            entry.config.client = client_id;
            entry.config.port = static_cast<int>(port_id);
            entry.exported = export_info.exported;
            entry.imported = false;
            entry.connected = export_info.exported;
            entry.status = export_info.exported ? "exported" : "available";
            entry.peer_ids = peer_ids_vector(export_info.peer_ids);
            set_share(entry, control, export_info);
            entry.connections =
                connections_for_peer_ids(control, export_info.peer_ids);
            entries.push_back(std::move(entry));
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
      device_entry_t entry;
      entry.id = FMT::format("rawmidi:{}", raw.device);
      entry.name = raw.name.empty() ? raw.device : raw.name;
      entry.type = "rawmidi";
      entry.location = "local";
      entry.config.device = raw.device;
      if (!raw.name.empty())
        entry.config.name = raw.name;
      if (!raw.hostname.empty())
        entry.config.hostname = raw.hostname;
      if (!raw.local_udp_port.empty())
        entry.config.local_udp_port = raw.local_udp_port;
      if (!raw.remote_udp_port.empty())
        entry.config.remote_udp_port = raw.remote_udp_port;
      entry.exported = export_info.exported;
      entry.imported = false;
      entry.connected = export_info.exported;
      entry.status = export_info.exported ? "exported" : "available";
      entry.peer_ids = peer_ids_vector(export_info.peer_ids);
      set_share(entry, control, export_info);
      entry.connections =
          connections_for_peer_ids(control, export_info.peer_ids);
      entries.push_back(std::move(entry));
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
      device_entry_t entry;
      entry.id = remote_id;
      entry.name = remote.name;
      entry.type = "rtpmidi";
      entry.location = "network";
      entry.config.hostname = remote.address;
      entry.config.port = remote.port;
      entry.exported = false;
      entry.imported = false;
      entry.connected = false;
      entry.status = "discovered";
      entries.push_back(std::move(entry));
    }
  }

  if (want_network && matches_type("rtpmidi")) {
    for (const auto &connect : settings.connect_to) {
      device_entry_t entry;
      entry.id = FMT::format("connect:{}:{}", connect.hostname, connect.port);
      entry.name = connect.name;
      entry.type = "rtpmidi";
      entry.location = "network";
      entry.config.hostname = connect.hostname;
      entry.config.port = connect.port;
      if (!connect.local_udp_port.empty())
        entry.config.local_udp_port = connect.local_udp_port;
      entry.exported = false;
      entry.imported = false;
      entry.connected = false;
      entry.status = "discovered";
      entries.push_back(std::move(entry));
    }
    control.router->for_each_peer<local_alsa_listener_t>(
        [&](local_alsa_listener_t *listener) {
          if (listener->endpoints.empty()) {
            if (network_entry_exists(entries, listener->remote_name, "", ""))
              return;
            device_entry_t entry;
            entry.id = FMT::format("rtpmidi:::{}", listener->remote_name);
            entry.name = listener->remote_name;
            entry.type = "rtpmidi";
            entry.location = "network";
            entry.config.hostname = "";
            entry.config.port = std::string();
            entry.exported = false;
            entry.imported = false;
            entry.connected = false;
            entry.status = "discovered";
            entries.push_back(std::move(entry));
            return;
          }
          for (const auto &endpoint : listener->endpoints) {
            if (network_entry_exists(entries, listener->remote_name,
                                     endpoint.hostname, endpoint.port))
              continue;
            device_entry_t entry;
            entry.id = FMT::format("rtpmidi:{}:{}:{}", endpoint.hostname,
                                   endpoint.port, listener->remote_name);
            entry.name = listener->remote_name;
            entry.type = "rtpmidi";
            entry.location = "network";
            entry.config.hostname = endpoint.hostname;
            entry.config.port = endpoint.port;
            entry.exported = false;
            entry.imported = false;
            entry.connected = false;
            entry.status = "discovered";
            entries.push_back(std::move(entry));
          }
        });
  }

  if (want_network) {
    for (auto &entry : entries) {
      if (entry.location == "network")
        update_network_entry(control, entry);
    }
  }

  return entries;
}

std::optional<device_entry_t> find_device_entry(control_socket_t &control,
                                                const std::string &id) {
  list_params_t params;
  params.location = "local,network";
  auto entries = list_devices(control, params);
  for (const auto &entry : entries) {
    if (entry.id == id)
      return entry;
  }
  return std::nullopt;
}

} // namespace rtpmididns

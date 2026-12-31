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
#include "device_commands.hpp"

#include "control_commands.hpp"

#include "control_socket.hpp"
#include "device_list.hpp"
#include "factory.hpp"
#include "json_helpers.hpp"
#include "local_alsa_listener.hpp"
#include "local_alsa_multi_listener.hpp"
#include "local_rawmidi_peer.hpp"
#include "midipeer.hpp"
#include "midirouter.hpp"
#include "rtpmidiremotehandler.hpp"
#include "settings.hpp"
#include "stringpp.hpp"

#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace rtpmididns {

namespace {

json::value_t error_json(const std::string &message) {
  return json::to_value(error_result_t{message});
}

json::value_t ok_json(bool already = false) {
  ok_result_t result;
  result.ok = true;
  if (already)
    result.already = true;
  return json::to_value(result);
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

} // namespace

json::value_t device_export(control_socket_t &control,
                            const json::value_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return error_json("Need device id");
  const std::string id = params.value("id", "");
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return error_json(FMT::format("Unknown device '{}'", id));
  const auto &entry = *entry_opt;
  const std::string &location = entry.location;
  const std::string &type = entry.type;
  if (location != "local")
    return error_json("Only local devices can be exported");

  if (type == "alsa-seq") {
    if (!control.aseq)
      return error_json("ALSA sequencer unavailable");
    uint8_t client = static_cast<uint8_t>(entry.config.client.value_or(0));
    uint8_t port = 0;
    if (entry.config.port) {
      if (auto *port_number = std::get_if<int>(&*entry.config.port))
        port = static_cast<uint8_t>(*port_number);
    }
    std::string joined_name;
    if (!lookup_exportable_alsa_port(control, client, port, joined_name))
      return error_json("Device cannot be exported");
    auto *listener =
        find_export_listener(control, maybe_string(params, "listener", ""));
    if (!listener)
      return error_json(
          "No export listener configured (check [alsa_announce])");
    aseq_t::port_t device_port{client, port};
    if (listener->aseqpeers.find(device_port) != listener->aseqpeers.end())
      return ok_json(true);
    try {
      control.aseq->connect(
          device_port, aseq_t::port_t{control.aseq->client_id, listener->port});
      // ALSA delivers PORT_SUBSCRIBED to the peer client, not to the client
      // that initiated the subscription, so the poller will not see this
      // connection. Register it with the export listener explicitly.
      listener->new_alsa_connection(device_port, joined_name);
    } catch (const std::exception &e) {
      return error_json(e.what());
    }
    return ok_json();
  }

  if (type == "rawmidi") {
    const std::string device = config_string(entry, "device");
    if (device.empty())
      return error_json("Rawmidi device missing");
    if (rawmidi_is_exported(control, device))
      return ok_json(true);
    settings_t::rawmidi_t raw;
    auto raw_opt = find_rawmidi_config(control, device);
    if (raw_opt) {
      raw = *raw_opt;
    } else {
      raw.device = device;
      raw.name = entry.name;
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
      return error_json(e.what());
    }
    return ok_json();
  }

  return error_json("Device type cannot be exported");
}

json::value_t device_unexport(control_socket_t &control,
                              const json::value_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return error_json("Need device id");
  const std::string id = params.value("id", "");
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return error_json(FMT::format("Unknown device '{}'", id));
  const auto &entry = *entry_opt;
  if (entry.location != "local")
    return error_json("Only local devices can be unexported");
  const std::string &type = entry.type;

  if (type == "alsa-seq") {
    if (!control.aseq)
      return error_json("ALSA sequencer unavailable");
    uint8_t client = static_cast<uint8_t>(entry.config.client.value_or(0));
    uint8_t port = 0;
    if (entry.config.port) {
      if (auto *port_number = std::get_if<int>(&*entry.config.port))
        port = static_cast<uint8_t>(*port_number);
    }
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
    return ok_json();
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
    return ok_json();
  }

  return error_json("Device type cannot be unexported");
}

json::value_t device_import(control_socket_t &control,
                            const json::value_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return error_json("Need device id");
  const std::string id = params.value("id", "");
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return error_json(FMT::format("Unknown device '{}'", id));
  const auto &entry = *entry_opt;
  if (entry.location != "network")
    return error_json("Only network devices can be imported");
  const std::string &name = entry.name;
  const std::string hostname = config_string(entry, "hostname");
  const std::string port = config_string(entry, "port");
  if (hostname.empty() || port.empty())
    return error_json("Device has no endpoint to connect to");
  if (!matching_local_alsa_listeners(control, name, hostname, port).empty())
    return ok_json(true);
  if (!control.aseq)
    return error_json("ALSA sequencer unavailable");
  std::string local_udp_port = config_string(entry, "local_udp_port");
  if (local_udp_port.empty())
    local_udp_port = "0";
  try {
    auto peer = make_local_alsa_listener(control.router, name, hostname, port,
                                         control.aseq, local_udp_port);
    if (!peer->peer_id)
      control.router->add_peer(peer);
  } catch (const std::exception &e) {
    return error_json(e.what());
  }
  return ok_json();
}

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

json::value_t connect_remote_peer(control_socket_t &control,
                                  const std::string &name,
                                  const std::string &hostname,
                                  const std::string &port,
                                  const std::string &local_udp_port) {
  if (!control.aseq)
    return error_json("ALSA sequencer unavailable");
  if (!matching_local_alsa_listeners(control, name, hostname, port).empty())
    return ok_json(true);
  try {
    auto peer = make_local_alsa_listener(control.router, name, hostname, port,
                                         control.aseq, local_udp_port);
    if (!peer->peer_id)
      control.router->add_peer(peer);
  } catch (const std::exception &e) {
    return error_json(e.what());
  }
  connect_result_t result;
  result.ok = true;
  result.name = name;
  result.hostname = hostname;
  result.port = port;
  return json::to_value(result);
}

json::value_t device_remove_network_listener(control_socket_t &control,
                                             const json::value_t &params) {
  if (!params.is_object() || !params.contains("id") ||
      !params["id"].is_string())
    return error_json("Need device id");
  const std::string id = params.value("id", "");
  auto entry_opt = find_device_entry(control, id);
  if (!entry_opt)
    return error_json(FMT::format("Unknown device '{}'", id));
  const auto &entry = *entry_opt;
  if (entry.location != "network")
    return error_json("Only network devices can be disconnected");
  const std::string &name = entry.name;
  const std::string hostname = config_string(entry, "hostname");
  const std::string port = config_string(entry, "port");
  auto listeners = matching_local_alsa_listeners(control, name, hostname, port);
  if (listeners.empty())
    return ok_json(true);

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
  return ok_json();
}

json::value_t export_rawmidi(control_socket_t &control,
                             const json::value_t &params) {
  if (!params.is_object() || !params.contains("device")) {
    export_error_t error;
    error.error = "Need device";
    error.params.device = "Path to the device";
    return json::to_value(error);
  }
  settings_t::rawmidi_t rawmidi;
  rawmidi.device = params.value("device", "");
  rawmidi.name = maybe_string(params, "name", "");
  rawmidi.local_udp_port = maybe_string(params, "local_udp_port", "0");
  rawmidi.remote_udp_port = maybe_string(params, "remote_udp_port", "0");
  rawmidi.hostname = maybe_string(params, "hostname", "");
  create_rawmidi_rtpclient_pair(control.router.get(), rawmidi);
  remember_rawmidi_config(control, rawmidi);
  return ok_json();
}

} // namespace rtpmididns

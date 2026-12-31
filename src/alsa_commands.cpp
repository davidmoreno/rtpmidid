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
#include "alsa_commands.hpp"

#include "control_commands.hpp"

#include "aseq.hpp"
#include "control_socket.hpp"
#include "local_alsa_listener.hpp"
#include "local_alsa_multi_listener.hpp"
#include "local_alsa_peer.hpp"
#include "midirouter.hpp"
#include "stringpp.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rtpmididns {

namespace {

json::value_t error_json(const std::string &message) {
  return json::to_value(error_result_t{message});
}

std::string port_address(const aseq_t::port_t &port) {
  return FMT::format("{}:{}", port.client, port.port);
}

uint16_t port_key(const aseq_t::port_t &port) {
  return static_cast<uint16_t>((static_cast<uint16_t>(port.client) << 8) |
                               port.port);
}

aseq_t::port_t port_from_key(uint16_t key) {
  return aseq_t::port_t{static_cast<uint8_t>(key >> 8),
                        static_cast<uint8_t>(key & 0xFF)};
}

bool parse_component(const std::string &text, uint8_t &out) {
  if (text.empty())
    return false;
  unsigned int value = 0;
  for (char c : text) {
    if (!std::isdigit(static_cast<unsigned char>(c)))
      return false;
    value = value * 10 + static_cast<unsigned int>(c - '0');
    if (value > 255)
      return false;
  }
  out = static_cast<uint8_t>(value);
  return true;
}

std::optional<aseq_t::port_t> parse_port_address(const std::string &input) {
  const auto text = trim_copy(input);
  auto colon = text.find(':');
  if (colon == std::string::npos)
    return std::nullopt;
  if (text.find(':', colon + 1) != std::string::npos)
    return std::nullopt;
  uint8_t client = 0;
  uint8_t port = 0;
  if (!parse_component(text.substr(0, colon), client) ||
      !parse_component(text.substr(colon + 1), port))
    return std::nullopt;
  return aseq_t::port_t{client, port};
}

std::string client_type_string(aseq_t::client_type_e type) {
  switch (type) {
  case aseq_t::client_type_e::TYPE_HARDWARE:
    return "hardware";
  case aseq_t::client_type_e::TYPE_SYSTEM:
    return "system";
  case aseq_t::client_type_e::TYPE_SOFTWARE:
  default:
    return "software";
  }
}

bool json_bool(const json::value_t &params, const char *key,
               bool default_value) {
  if (!params.is_object() || !params.contains(key))
    return default_value;
  const auto &value = params[key];
  if (value.is_boolean())
    return value.get<bool>();
  if (value.is_number_integer())
    return value.get<int64_t>() != 0;
  if (value.is_string()) {
    const auto text = value.get<std::string>();
    return text == "true" || text == "1";
  }
  return default_value;
}

struct daemon_role_t {
  std::string role;
  std::string name;
};

std::unordered_map<uint16_t, daemon_role_t>
daemon_roles(control_socket_t &control) {
  std::unordered_map<uint16_t, daemon_role_t> roles;
  if (!control.aseq)
    return roles;
  const uint8_t client = control.aseq->client_id;
  control.router->for_each_peer<local_alsa_multi_listener_t>(
      [&](local_alsa_multi_listener_t *listener) {
        roles[port_key({client, listener->port})] = {"network_export",
                                                     listener->name};
      });
  control.router->for_each_peer<local_alsa_listener_t>(
      [&](local_alsa_listener_t *listener) {
        roles[port_key({client, listener->alsaport})] = {"remote_peer",
                                                         listener->remote_name};
      });
  control.router->for_each_peer<local_alsa_peer_t>(
      [&](local_alsa_peer_t *peer) {
        roles[port_key({client, peer->port})] = {"remote_client", peer->name};
      });
  return roles;
}

std::string name_for_port(control_socket_t &control,
                          const aseq_t::port_t &port) {
  snd_seq_addr_t addr{port.client, port.port};
  auto name = control.aseq->get_client_name(&addr);
  if (name.empty())
    return port_address(port);
  return name;
}

void add_daemon_notifications(
    uint8_t daemon_client, const aseq_t::port_t &from, const aseq_t::port_t &to,
    std::set<std::pair<uint16_t, uint16_t>> &notifications) {
  if (from.client == daemon_client)
    notifications.insert({port_key(from), port_key(to)});
  if (to.client == daemon_client)
    notifications.insert({port_key(to), port_key(from)});
}

void notify_daemon_subscribed(
    control_socket_t &control,
    const std::set<std::pair<uint16_t, uint16_t>> &notifications) {
  if (!control.aseq)
    return;
  for (const auto &[daemon_key, other_key] : notifications) {
    auto daemon_port = port_from_key(daemon_key);
    auto other = port_from_key(other_key);
    auto it = control.aseq->subscribe_event.find(daemon_port.port);
    if (it != control.aseq->subscribe_event.end())
      it->second(other, name_for_port(control, other));
  }
}

void notify_daemon_unsubscribed(
    control_socket_t &control,
    const std::set<std::pair<uint16_t, uint16_t>> &notifications) {
  if (!control.aseq)
    return;
  for (const auto &[daemon_key, other_key] : notifications) {
    auto daemon_port = port_from_key(daemon_key);
    auto other = port_from_key(other_key);
    auto it = control.aseq->unsubscribe_event.find(daemon_port.port);
    if (it != control.aseq->unsubscribe_event.end())
      it->second(other);
  }
}

struct endpoint_pair_t {
  aseq_t::port_t from;
  aseq_t::port_t to;
};

std::pair<std::optional<endpoint_pair_t>, std::string>
parse_endpoint_pair(const json::value_t &params) {
  if (!params.is_object() || !params.contains("from") ||
      !params["from"].is_string() || !params.contains("to") ||
      !params["to"].is_string())
    return {std::nullopt, "Need 'from' and 'to' as ALSA addresses CLIENT:PORT"};
  auto from = parse_port_address(params["from"].get<std::string>());
  auto to = parse_port_address(params["to"].get<std::string>());
  if (!from || !to)
    return {std::nullopt,
            "Invalid ALSA address; use CLIENT:PORT (for example 24:0)"};
  if (*from == *to)
    return {std::nullopt,
            "Cannot connect or disconnect an ALSA port to itself"};
  return {endpoint_pair_t{*from, *to}, ""};
}

} // namespace

json::value_t alsa_list(control_socket_t &control, const json::value_t &) {
  if (!control.aseq)
    return error_json("ALSA sequencer unavailable");

  auto &aseq = *control.aseq;
  const auto roles = daemon_roles(control);
  alsa_list_t result;
  result.daemon_client = aseq.client_id;

  aseq.for_devices([&](uint8_t client_id, const std::string &client_name,
                       aseq_t::client_type_e client_type) {
    const bool daemon_client = client_id == aseq.client_id;
    alsa_client_t client;
    client.id = client_id;
    client.name = client_name;
    client.type = client_type_string(client_type);
    client.daemon = daemon_client;

    aseq.for_port_infos(client_id, [&](const aseq_t::port_info_t &info) {
      const aseq_t::port_t address{client_id, info.port};
      std::set<std::string> to_addresses;
      std::set<std::string> from_addresses;
      aseq.for_connections_directed(
          address, [&](const aseq_t::port_t &other, bool outgoing) {
            if (outgoing)
              to_addresses.insert(port_address(other));
            else
              from_addresses.insert(port_address(other));
          });

      alsa_port_t port;
      port.id = info.port;
      port.name = info.name;
      port.address = port_address(address);
      port.capabilities.read = (info.capability & SND_SEQ_PORT_CAP_READ) != 0;
      port.capabilities.write = (info.capability & SND_SEQ_PORT_CAP_WRITE) != 0;
      port.capabilities.subs_read =
          (info.capability & SND_SEQ_PORT_CAP_SUBS_READ) != 0;
      port.capabilities.subs_write =
          (info.capability & SND_SEQ_PORT_CAP_SUBS_WRITE) != 0;
      port.connections.to.assign(to_addresses.begin(), to_addresses.end());
      port.connections.from.assign(from_addresses.begin(),
                                   from_addresses.end());

      if (daemon_client) {
        port.daemon = true;
        auto role = roles.find(port_key(address));
        if (role != roles.end()) {
          port.role = role->second.role;
          port.role_name = role->second.name;
        } else {
          port.role = "internal";
          port.role_name = info.name;
        }
      }

      client.ports.push_back(std::move(port));
    });

    result.clients.push_back(std::move(client));
  });

  return json::to_value(result);
}

json::value_t alsa_connect(control_socket_t &control,
                           const json::value_t &params) {
  auto [endpoints, error] = parse_endpoint_pair(params);
  if (!endpoints)
    return error_json(error);
  if (!control.aseq)
    return error_json("ALSA sequencer unavailable");

  const auto source = endpoints->from;
  const auto dest = endpoints->to;
  const bool bidirectional = json_bool(params, "bidirectional", true);

  std::vector<std::pair<aseq_t::port_t, aseq_t::port_t>> directions;
  directions.emplace_back(source, dest);
  if (bidirectional)
    directions.emplace_back(dest, source);

  alsa_operation_result_t result;
  result.from = port_address(source);
  result.to = port_address(dest);
  result.bidirectional = bidirectional;
  std::vector<alsa_operation_item_t> items;
  std::vector<std::string> errors;
  std::set<std::pair<uint16_t, uint16_t>> notifications;
  bool any_ok = false;

  for (const auto &[a, b] : directions) {
    alsa_operation_item_t item;
    item.from = port_address(a);
    item.to = port_address(b);
    try {
      const bool created = control.aseq->subscribe_ports(a, b);
      item.ok = true;
      item.already = !created;
      any_ok = true;
      if (created)
        add_daemon_notifications(control.aseq->client_id, a, b, notifications);
    } catch (const std::exception &e) {
      item.ok = false;
      item.error = e.what();
      errors.push_back(FMT::format("{} -> {}: {}", port_address(a),
                                   port_address(b), e.what()));
    }
    items.push_back(std::move(item));
  }

  notify_daemon_subscribed(control, notifications);

  result.results = std::move(items);
  if (!any_ok) {
    result.ok = false;
    result.error = errors.empty() ? std::string("Could not connect ALSA ports")
                                  : errors.front();
  } else {
    result.ok = true;
    if (!errors.empty())
      result.warnings = errors;
  }
  return json::to_value(result);
}

json::value_t alsa_disconnect(control_socket_t &control,
                              const json::value_t &params) {
  auto [endpoints, error] = parse_endpoint_pair(params);
  if (!endpoints)
    return error_json(error);
  if (!control.aseq)
    return error_json("ALSA sequencer unavailable");

  const auto source = endpoints->from;
  const auto dest = endpoints->to;
  const bool bidirectional = json_bool(params, "bidirectional", true);

  std::vector<std::pair<aseq_t::port_t, aseq_t::port_t>> directions;
  directions.emplace_back(source, dest);
  if (bidirectional)
    directions.emplace_back(dest, source);

  alsa_operation_result_t result;
  result.from = port_address(source);
  result.to = port_address(dest);
  result.bidirectional = bidirectional;
  std::vector<alsa_operation_item_t> items;
  std::vector<std::string> errors;
  std::set<std::pair<uint16_t, uint16_t>> notifications;
  bool any_ok = false;

  for (const auto &[a, b] : directions) {
    alsa_operation_item_t item;
    item.from = port_address(a);
    item.to = port_address(b);
    try {
      const bool removed = control.aseq->unsubscribe_ports(a, b);
      item.ok = true;
      item.removed = removed;
      any_ok = true;
      if (removed)
        add_daemon_notifications(control.aseq->client_id, a, b, notifications);
    } catch (const std::exception &e) {
      item.ok = false;
      item.error = e.what();
      errors.push_back(FMT::format("{} -> {}: {}", port_address(a),
                                   port_address(b), e.what()));
    }
    items.push_back(std::move(item));
  }

  notify_daemon_unsubscribed(control, notifications);

  result.results = std::move(items);
  if (!any_ok) {
    result.ok = false;
    result.error = errors.empty()
                       ? std::string("Could not disconnect ALSA ports")
                       : errors.front();
  } else {
    result.ok = true;
    if (!errors.empty())
      result.warnings = errors;
  }
  return json::to_value(result);
}

} // namespace rtpmididns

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
#pragma once

#include "json.hpp"
#include "midirouter.hpp"
#include "peer_status_models.hpp"
#include <optional>
#include <string>
#include <vector>

namespace rtpmididns {
class control_socket_t;

/// [[json/ro]]
struct list_params_t {
  std::optional<std::string> location;
  std::optional<std::string> type;
};

/// [[json/wo]]
struct device_config_t {
  std::optional<int> client;
  std::optional<std::variant<int, std::string>> port;
  std::optional<std::string> device;
  std::optional<std::string> name;
  std::optional<std::string> hostname;
  std::optional<std::string> local_udp_port;
  std::optional<std::string> remote_udp_port;
};

/// [[json/wo]]
struct share_info_t {
  std::vector<std::string> addresses;
  int port = 0;
};

/// [[json/wo]]
struct local_alsa_connection_info_t {
  std::string address;
  std::optional<std::string> name;
};

/// [[json/wo]]
struct local_device_info_t {
  std::string type;
  std::string name;
  int client = 0;
  int port = 0;
  std::string address;
  std::optional<std::string> connected_name;
  std::optional<playout_status_t> playout;
  std::vector<local_alsa_connection_info_t> alsa_connections;
};

/// [[json/wo]]
struct device_entry_t {
  std::string id;
  std::string name;
  std::string type;
  std::string location;
  device_config_t config;
  bool exported = false;
  bool imported = false;
  bool connected = false;
  std::string status;
  std::vector<uint32_t> peer_ids;
  std::variant<std::nullptr_t, share_info_t> share;
  std::variant<std::nullptr_t, local_device_info_t> local;
  std::vector<peer_status_t> connections;
};

class local_alsa_listener_t;
class local_alsa_multi_listener_t;

/// Read a string field from the typed config of a device list entry.
std::string config_string(const device_entry_t &entry, const char *key);

bool peer_is_network(const midipeer_t *peer);
std::vector<peer_id_t> router_neighbors(const midirouter_t &router,
                                        peer_id_t id);

std::vector<local_alsa_listener_t *> matching_local_alsa_listeners(
    control_socket_t &control, const std::string &name,
    const std::string &hostname, const std::string &port);

bool lookup_exportable_alsa_port(control_socket_t &control, uint8_t client,
                                 uint8_t port, std::string &joined_name);
local_alsa_multi_listener_t *find_export_listener(control_socket_t &control,
                                                  const std::string &name);
bool rawmidi_is_exported(control_socket_t &control, const std::string &device);

std::optional<device_entry_t> find_device_entry(control_socket_t &control,
                                                const std::string &id);

/// Build the local + network device list, optionally filtered by
/// `location` and `type`.
std::vector<device_entry_t> list_devices(control_socket_t &control,
                                         const list_params_t &params);
} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "device_list_json.hpp"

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
#include <optional>
#include <string>
#include <vector>

namespace rtpmididns {
class control_socket_t;
class local_alsa_listener_t;
class local_alsa_multi_listener_t;

/// Read a string field from the "config" object of a device list entry.
std::string config_string(const json_t &entry, const char *key);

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

std::optional<json_t> find_device_entry(control_socket_t &control,
                                        const std::string &id);

/// Build the local + network device list, optionally filtered by
/// `location` and `type`.
json_t list_devices(control_socket_t &control, const json_t &params);
} // namespace rtpmididns

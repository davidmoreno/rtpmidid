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
#include <optional>
#include <string>

namespace rtpmididns {
class control_socket_t;

struct parsed_rtpmidi_address_t {
  std::string hostname;
  std::string port;
};

/// Parse "host", "host:port", or "[ipv6]" / "[ipv6]:port". The default port
/// is 5004; ports must be in 1..65535.
std::optional<parsed_rtpmidi_address_t>
parse_rtpmidi_address(const std::string &input);

/// Export/unexport local devices and import/disconnect network devices.
json_t device_export(control_socket_t &control, const json_t &params);
json_t device_unexport(control_socket_t &control, const json_t &params);
json_t device_import(control_socket_t &control, const json_t &params);
json_t device_remove_network_listener(control_socket_t &control,
                                      const json_t &params);

/// Create (or reuse) the local ALSA listener that imports a remote RTP-MIDI
/// endpoint.
json_t connect_remote_peer(control_socket_t &control, const std::string &name,
                           const std::string &hostname, const std::string &port,
                           const std::string &local_udp_port);

/// Implementation of the `export.rawmidi` command.
json_t export_rawmidi(control_socket_t &control, const json_t &params);
} // namespace rtpmididns

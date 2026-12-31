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
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rtpmididns {
class control_socket_t;

/// [[json]]
struct connect_result_t {
  std::optional<bool> ok;
  std::optional<bool> already;
  std::optional<std::string> name;
  std::optional<std::string> hostname;
  std::optional<std::string> port;
  std::optional<std::string> error;
};

/// [[json]]
struct export_help_t {
  std::optional<std::string> device;
  std::optional<std::string> name;
  std::optional<std::string> local_udp_port;
  std::optional<std::string> remote_udp_port;
  std::optional<std::string> hostname;
};

/// [[json]]
struct export_error_t {
  std::string error;
  export_help_t params;
};

struct parsed_rtpmidi_address_t {
  std::string hostname;
  std::string port;
};

/// Parse "host", "host:port", or "[ipv6]" / "[ipv6]:port". The default port
/// is 5004; ports must be in 1..65535.
std::optional<parsed_rtpmidi_address_t>
parse_rtpmidi_address(const std::string &input);

/// Export/unexport local devices and import/disconnect network devices.
json::value_t device_export(control_socket_t &control,
                            const json::value_t &params);
json::value_t device_unexport(control_socket_t &control,
                              const json::value_t &params);
json::value_t device_import(control_socket_t &control,
                            const json::value_t &params);
json::value_t device_remove_network_listener(control_socket_t &control,
                                             const json::value_t &params);

/// Create (or reuse) the local ALSA listener that imports a remote RTP-MIDI
/// endpoint.
json::value_t connect_remote_peer(control_socket_t &control,
                                  const std::string &name,
                                  const std::string &hostname,
                                  const std::string &port,
                                  const std::string &local_udp_port);

/// Implementation of the `export.rawmidi` command.
json::value_t export_rawmidi(control_socket_t &control,
                             const json::value_t &params);
} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "device_commands_json.hpp"

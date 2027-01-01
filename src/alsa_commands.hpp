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

#include "command_results.hpp"
#include "json.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rtpmididns {
class control_socket_t;

/// [[json/wo]]
struct alsa_capabilities_t {
  bool read = false;
  bool write = false;
  bool subs_read = false;
  bool subs_write = false;
};

/// [[json/wo]]
struct alsa_port_connections_t {
  std::vector<std::string> to;
  std::vector<std::string> from;
};

/// [[json/wo]]
struct alsa_port_t {
  int id = 0;
  std::string name;
  std::string address;
  alsa_capabilities_t capabilities;
  alsa_port_connections_t connections;
  std::optional<bool> daemon;
  std::optional<std::string> role;
  std::optional<std::string> role_name;
};

/// [[json/wo]]
struct alsa_client_t {
  int id = 0;
  std::string name;
  std::string type;
  bool daemon = false;
  std::vector<alsa_port_t> ports;
};

/// [[json/wo]]
struct alsa_list_t {
  int daemon_client = 0;
  std::vector<alsa_client_t> clients;
};

/// [[json/wo]]
struct alsa_operation_item_t {
  std::string from;
  std::string to;
  std::optional<bool> ok;
  std::optional<bool> already;
  std::optional<bool> removed;
  std::optional<std::string> error;
};

/// [[json/wo]]
struct alsa_operation_result_t {
  std::optional<std::string> from;
  std::optional<std::string> to;
  std::optional<bool> bidirectional;
  std::optional<std::vector<alsa_operation_item_t>> results;
  std::optional<bool> ok;
  std::optional<std::string> error;
  std::optional<std::vector<std::string>> warnings;
};

/// [[json/ro]]
struct alsa_endpoint_params_t {
  std::optional<std::string> from;
  std::optional<std::string> to;
  std::optional<std::variant<bool, int64_t, std::string>> bidirectional;
};

using alsa_list_result_t = std::variant<alsa_list_t, error_result_t>;
using alsa_operation_command_result_t =
    std::variant<alsa_operation_result_t, error_result_t>;

/// List ALSA sequencer clients, ports, capabilities and connections, with
/// daemon-owned ports tagged with their role (network export, remote peer...).
alsa_list_result_t alsa_list(control_socket_t &control);

/// Connect two ALSA sequencer ports. By default connects both directions, or
/// as many directions as the ports permit.
alsa_operation_command_result_t
alsa_connect(control_socket_t &control, const alsa_endpoint_params_t &params);

/// Disconnect two ALSA sequencer ports. By default disconnects both directions.
alsa_operation_command_result_t
alsa_disconnect(control_socket_t &control,
                const alsa_endpoint_params_t &params);
} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "alsa_commands_json.hpp"

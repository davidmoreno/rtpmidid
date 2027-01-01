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

#include "alsa_commands.hpp"
#include "command_results.hpp"
#include "device_commands.hpp"
#include "device_list.hpp"
#include "json.hpp"
#include "midipeer.hpp"
#include "peer_status_models.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rtpmididns {
class control_socket_t;

/// [[json/wo]]
struct mdns_announcement_t {
  std::string name;
  int port = 0;
};

/// [[json/wo]]
struct mdns_remote_announcement_t {
  std::string name;
  std::string hostname;
  int port = 0;
};

/// [[json/wo]]
struct mdns_status_t {
  std::string status;
  std::optional<std::vector<mdns_announcement_t>> announcements;
  std::optional<std::vector<mdns_remote_announcement_t>> remote_announcements;
};

/// [[json/wo]]
struct daemon_settings_status_t {
  std::string alsa_name;
  std::string control_filename;
  uint16_t web_port = 0;
  std::string web_address;
  std::string playout_strategy;
  double playout_buffer_ms = 0.0;
};

/// [[json/wo]]
struct daemon_status_t {
  std::string version;
  daemon_settings_status_t settings;
  std::vector<peer_status_t> router;
  mdns_status_t mdns;
};

/// [[json/wo]]
struct router_create_help_t {
  std::string local_rawmidi_t;
  std::string network_rtpmidi_client_t;
  std::string network_rtpmidi_listener_t;
  std::string local_alsa_peer_t;
};

/// [[json/ro]]
struct router_remove_object_params_t {
  std::optional<uint32_t> id;
};

using router_remove_params_t =
    std::variant<std::vector<uint32_t>, router_remove_object_params_t>;

/// [[json/ro]]
struct router_connect_params_t {
  std::optional<uint32_t> from;
  std::optional<uint32_t> to;
};

/// [[json/ro]]
struct connect_object_params_t {
  std::optional<std::string> address;
  std::optional<std::string> name;
  std::optional<std::variant<std::string, int64_t>> local_udp_port;
};

using connect_params_t = std::variant<std::string, std::vector<std::string>,
                                      connect_object_params_t>;

/// [[json/ro]]
struct router_create_params_t {
  std::optional<std::string> type;
  std::optional<std::string> name;
  std::optional<std::string> device;
  std::optional<std::string> hostname;
  std::optional<std::variant<std::string, int64_t>> port;
  std::optional<std::variant<std::string, int64_t>> udp_port;
};

/// [[json/ro]]
struct mdns_remove_params_t {
  std::string name;
  std::string hostname;
  int32_t port = 0;
};

using request_id_t =
    std::variant<std::nullptr_t, bool, int64_t, double, std::string>;

using command_params_t =
    std::variant<std::monostate, router_remove_params_t,
                 router_connect_params_t, connect_params_t,
                 router_create_params_t, mdns_remove_params_t,
                 export_rawmidi_params_t, device_export_params_t,
                 device_id_params_t, list_params_t, alsa_endpoint_params_t>;

using api_result_t =
    std::variant<error_result_t, empty_result_t, ok_result_t, daemon_status_t,
                 connect_result_t, export_error_t, peer_status_t,
                 router_create_help_t, std::vector<help_entry_t>,
                 std::vector<device_entry_t>, alsa_list_t,
                 alsa_operation_result_t>;

enum class control_command_e {
  status,
  router_remove,
  router_connect,
  router_disconnect,
  connect,
  router_create,
  mdns_remove,
  export_rawmidi,
  device_export,
  device_unexport,
  device_import,
  device_unimport,
  device_disconnect,
  help,
  list,
  alsa_list,
  alsa_connect,
  alsa_disconnect,
};

struct control_command_t {
  const char *name;
  /// HTTP method for the REST route: "GET" for read-only commands, "POST"
  /// (or "DELETE") for mutating commands.
  const char *method;
  const char *description;
  control_command_e id;
};

struct typed_control_command_t {
  control_command_e id;
  command_params_t params;
};

struct peer_command_call_t {
  uint32_t peer_id = 0;
  std::string command;
  peer_command_params_t params;
};

using control_call_t =
    std::variant<typed_control_command_t, peer_command_call_t>;

const std::vector<control_command_t> &control_commands();
const control_command_t *find_control_command(std::string_view name);

/// Parse the typed parameters for a command from its raw JSON value.
command_params_t parse_command_params(control_command_e id,
                                      std::string_view params_json);
peer_command_params_t parse_peer_command_params(std::string_view command,
                                                std::string_view params_json);

typed_control_command_t parse_control_command(const control_command_t &command,
                                              std::string_view params_json);

/// Parse a control method (`device.export` or `42.add_endpoint`) and its raw
/// JSON parameters into a typed call. Throws json::exception on unknown methods
/// or malformed parameters.
control_call_t parse_control_call(const std::string &method,
                                  std::string_view params_json);

api_result_t execute_control_command(control_socket_t &control,
                                     const typed_control_command_t &call);
api_result_t execute_control_call(control_socket_t &control,
                                  const control_call_t &call);

/// Convenience wrapper: parse the method+params and execute it.
api_result_t run_control_command(control_socket_t &control,
                                 const std::string &method,
                                 std::string_view params_json = "{}");
} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "control_commands_json.hpp"

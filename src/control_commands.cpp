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
#include "control_commands.hpp"

#include "alsa_commands.hpp"
#include "control_socket.hpp"
#include "device_commands.hpp"
#include "device_list.hpp"
#include "factory.hpp"
#include "json.hpp"
#include "midirouter.hpp"
#include "settings.hpp"
#include "stringpp.hpp"
#include <optional>
#include <type_traits>

#include <rtpmidid/mdns_rtpmidi.hpp>

namespace rtpmididns {
extern const char *VERSION;

namespace {

std::string_view json_or_empty(std::string_view text) {
  return text.empty() ? std::string_view("{}") : text;
}

void validate_json(std::string_view text) {
  if (text.empty())
    return;
  json::Reader reader(text);
  reader.skip_value();
  reader.finish();
}

std::string string_of(const std::variant<std::string, int64_t> &v) {
  if (auto *text = std::get_if<std::string>(&v))
    return *text;
  if (auto *number = std::get_if<int64_t>(&v))
    return std::to_string(*number);
  return "";
}

std::string
string_of(const std::optional<std::variant<std::string, int64_t>> &v,
          const char *def = "") {
  return v ? string_of(*v) : std::string(def);
}

template <typename... Ts>
api_result_t as_api_result(std::variant<Ts...> result) {
  return std::visit(
      [](auto &&value) -> api_result_t { return std::move(value); }, result);
}

template <typename T> const T *params_as(const command_params_t &params) {
  return std::get_if<T>(&params);
}

mdns_status_t
mdns_status(const std::shared_ptr<rtpmidid::mdns_rtpmidi_t> &mdns) {
  mdns_status_t status;
  if (!mdns) {
    status.status = "Not available";
    return status;
  }

  std::vector<mdns_announcement_t> announcements;
  for (auto &announcement : mdns->announcements)
    announcements.push_back({announcement.name, announcement.port});

  std::vector<mdns_remote_announcement_t> remote_announcements;
  for (auto &announcement : mdns->remote_announcements)
    remote_announcements.push_back(
        {announcement.name, announcement.address, announcement.port});

  status.status = "Available";
  status.announcements = std::move(announcements);
  status.remote_announcements = std::move(remote_announcements);
  return status;
}

std::optional<peer_id_t> parse_peer_id(std::string_view text) {
  if (text.empty())
    return std::nullopt;
  uint64_t value = 0;
  for (char c : text) {
    if (c < '0' || c > '9')
      return std::nullopt;
    value = value * 10 + static_cast<uint64_t>(c - '0');
    if (value > std::numeric_limits<uint32_t>::max())
      return std::nullopt;
  }
  return static_cast<peer_id_t>(value);
}

} // namespace

const std::vector<control_command_t> &control_commands() {
  static const std::vector<control_command_t> commands{
      {"status", "GET", "Return status of the daemon",
       control_command_e::status},
      {"router.remove", "POST", "Remove a peer from the router",
       control_command_e::router_remove},
      {"router.connect", "POST",
       "Connects two peers at the router. Unidirectional.",
       control_command_e::router_connect},
      {"router.disconnect", "POST",
       "Disconnects two peers at the router. Unidirectional.",
       control_command_e::router_disconnect},
      {"connect", "POST",
       "Import a remote RTP-MIDI peer by IP or IP:port. Params: address "
       "(or single positional string), optional name, local_udp_port.",
       control_command_e::connect},
      {"router.create", "POST",
       "Create a new peer of the specified type and params",
       control_command_e::router_create},
      {"mdns.remove", "POST", "Delete a mdns announcement",
       control_command_e::mdns_remove},
      {"export.rawmidi", "POST", "Exports a rawmidi device to ALSA",
       control_command_e::export_rawmidi},
      {"device.export", "POST", "Export a local device (alsa-seq or rawmidi)",
       control_command_e::device_export},
      {"device.unexport", "POST", "Unexport a local device",
       control_command_e::device_unexport},
      {"device.import", "POST",
       "Make a discovered network device available locally",
       control_command_e::device_import},
      {"device.unimport", "POST", "Remove an available imported network device",
       control_command_e::device_unimport},
      {"device.disconnect", "POST",
       "Disconnect and remove an imported network device",
       control_command_e::device_disconnect},
      {"help", "GET", "Return help text", control_command_e::help},
      {"list", "GET", "List local and network MIDI devices",
       control_command_e::list},
      {"alsa.list", "GET", "List ALSA sequencer clients, ports and connections",
       control_command_e::alsa_list},
      {"alsa.connect", "POST",
       "Connect two ALSA sequencer ports (from -> to; bidirectional by "
       "default)",
       control_command_e::alsa_connect},
      {"alsa.disconnect", "POST",
       "Disconnect two ALSA sequencer ports (bidirectional by default)",
       control_command_e::alsa_disconnect},
  };
  return commands;
}

const control_command_t *find_control_command(std::string_view name) {
  for (const auto &command : control_commands()) {
    if (name == command.name)
      return &command;
  }
  return nullptr;
}

command_params_t parse_command_params(control_command_e id,
                                      std::string_view params_json) {
  const auto input = json_or_empty(params_json);
  switch (id) {
  case control_command_e::status:
  case control_command_e::help:
  case control_command_e::alsa_list:
    validate_json(params_json);
    return std::monostate{};
  case control_command_e::router_remove:
    return json::parse<router_remove_params_t>(input);
  case control_command_e::router_connect:
  case control_command_e::router_disconnect:
    return json::parse<router_connect_params_t>(input);
  case control_command_e::connect:
    return json::parse<connect_params_t>(input);
  case control_command_e::router_create:
    return json::parse<router_create_params_t>(input);
  case control_command_e::mdns_remove:
    return json::parse<mdns_remove_params_t>(input);
  case control_command_e::export_rawmidi:
    return json::parse<export_rawmidi_params_t>(input);
  case control_command_e::device_export:
    return json::parse<device_export_params_t>(input);
  case control_command_e::device_unexport:
  case control_command_e::device_import:
  case control_command_e::device_unimport:
  case control_command_e::device_disconnect:
    return json::parse<device_id_params_t>(input);
  case control_command_e::list:
    return json::parse<list_params_t>(input);
  case control_command_e::alsa_connect:
  case control_command_e::alsa_disconnect:
    return json::parse<alsa_endpoint_params_t>(input);
  }
  throw json::exception("Unknown command id");
}

peer_command_params_t parse_peer_command_params(std::string_view command,
                                                std::string_view params_json) {
  if (command == "add_endpoint" || command == "remove_endpoint")
    return json::parse<endpoint_command_params_t>(json_or_empty(params_json));
  validate_json(params_json);
  return std::monostate{};
}

typed_control_command_t parse_control_command(const control_command_t &command,
                                              std::string_view params_json) {
  return typed_control_command_t{command.id,
                                 parse_command_params(command.id, params_json)};
}

control_call_t parse_control_call(const std::string &method,
                                  std::string_view params_json) {
  if (const auto *command = find_control_command(method))
    return parse_control_command(*command, params_json);

  const auto dot = method.find('.');
  if (dot != std::string::npos) {
    auto peer_id = parse_peer_id(std::string_view(method).substr(0, dot));
    if (peer_id) {
      const std::string command = method.substr(dot + 1);
      return peer_command_call_t{
          *peer_id, command, parse_peer_command_params(command, params_json)};
    }
  }
  throw json::exception("Unknown method '{}'", method);
}

api_result_t execute_control_command(control_socket_t &control,
                                     const typed_control_command_t &call) {
  const auto &params = call.params;
  switch (call.id) {
  case control_command_e::status: {
    daemon_status_t status;
    status.version = VERSION;
    status.settings.alsa_name = settings.alsa_name;
    status.settings.control_filename = settings.control_filename;
    status.settings.web_port = settings.web_port;
    status.settings.web_address = settings.web_address;
    status.settings.playout_strategy =
        rtpmidid::to_string(settings.playout.strategy);
    status.settings.playout_buffer_ms = settings.playout.fixed_buffer_ms;
    status.router = control.router->status();
    status.mdns = mdns_status(control.mdns);
    return status;
  }
  case control_command_e::router_remove: {
    const auto *remove = params_as<router_remove_params_t>(params);
    if (!remove)
      return error_result_t{"Invalid command parameters"};
    std::optional<peer_id_t> peer_id;
    if (auto *array = std::get_if<std::vector<uint32_t>>(remove)) {
      if (!array->empty())
        peer_id = array->front();
    } else if (auto *object =
                   std::get_if<router_remove_object_params_t>(remove)) {
      peer_id = object->id;
    }
    if (!peer_id)
      return error_result_t{"Need peer id"};
    control.router->remove_peer(*peer_id);
    return ok_result_t{true, std::nullopt};
  }
  case control_command_e::router_connect:
  case control_command_e::router_disconnect: {
    const auto *connect = params_as<router_connect_params_t>(params);
    if (!connect)
      return error_result_t{"Invalid command parameters"};
    if (!connect->from || !connect->to)
      return error_result_t{"Need 'from' and 'to' peer ids"};
    if (call.id == control_command_e::router_connect)
      control.router->connect(*connect->from, *connect->to);
    else
      control.router->disconnect(*connect->from, *connect->to);
    return ok_result_t{true, std::nullopt};
  }
  case control_command_e::connect: {
    const auto *connect = params_as<connect_params_t>(params);
    if (!connect)
      return error_result_t{"Invalid command parameters"};
    std::string raw_address;
    std::string name;
    std::string local_udp_port = "0";
    if (auto *text = std::get_if<std::string>(connect)) {
      raw_address = *text;
    } else if (auto *array = std::get_if<std::vector<std::string>>(connect)) {
      if (array->size() != 1)
        return error_result_t{"Need address as IP or IP:port"};
      raw_address = array->front();
    } else if (auto *object = std::get_if<connect_object_params_t>(connect)) {
      if (!object->address)
        return error_result_t{"Need address as IP or IP:port"};
      raw_address = *object->address;
      name = object->name.value_or("");
      local_udp_port = string_of(object->local_udp_port, "0");
    } else {
      return error_result_t{"Need address as IP or IP:port"};
    }
    auto parsed = parse_rtpmidi_address(raw_address);
    if (!parsed)
      return error_result_t{"Invalid address; use IP, host, or IP:port"};
    if (name.empty())
      name = trim_copy(raw_address);
    return connect_remote_peer(control, name, parsed->hostname, parsed->port,
                               local_udp_port);
  }
  case control_command_e::router_create: {
    const auto *create = params_as<router_create_params_t>(params);
    if (!create)
      return error_result_t{"Invalid command parameters"};
    const std::string type = create->type.value_or("");
    const std::string name = create->name.value_or("");
    const std::string device = create->device.value_or("");
    const std::string hostname = create->hostname.value_or("");
    const std::string port = string_of(create->port, "5004");
    const std::string udp_port = string_of(create->udp_port, "5004");
    if (type == "local_rawmidi_t") {
      auto peer = make_rawmidi_peer(name, device);
      control.router->add_peer(peer);
      return peer->status();
    }
    if (type == "network_rtpmidi_client_t") {
      auto peer = make_network_rtpmidi_client(name, hostname, port);
      control.router->add_peer(peer);
      return peer->status();
    }
    if (type == "network_rtpmidi_listener_t") {
      auto peer = make_network_rtpmidi_listener(name, udp_port);
      control.router->add_peer(peer);
      return peer->status();
    }
    if (type == "local_alsa_peer_t") {
      auto peer = make_local_alsa_peer(name, control.aseq);
      control.router->add_peer(peer);
      return peer->status();
    }
    if (type == "list")
      return router_create_help_t{"name, device", "name, hostname, port",
                                  "name, udp_port", "name"};
    return error_result_t{"Unknown peer type"};
  }
  case control_command_e::mdns_remove: {
    const auto *remove = params_as<mdns_remove_params_t>(params);
    if (!remove)
      return error_result_t{"Invalid command parameters"};
    if (control.mdns)
      control.mdns->remove_announcement(remove->name, remove->hostname,
                                        remove->port);
    return ok_result_t{true, std::nullopt};
  }
  case control_command_e::export_rawmidi: {
    const auto *rawmidi = params_as<export_rawmidi_params_t>(params);
    if (!rawmidi)
      return error_result_t{"Invalid command parameters"};
    return as_api_result(export_rawmidi(control, *rawmidi));
  }
  case control_command_e::device_export: {
    const auto *device = params_as<device_export_params_t>(params);
    if (!device)
      return error_result_t{"Invalid command parameters"};
    return as_api_result(device_export(control, *device));
  }
  case control_command_e::device_unexport: {
    const auto *device = params_as<device_id_params_t>(params);
    if (!device)
      return error_result_t{"Invalid command parameters"};
    return as_api_result(device_unexport(control, *device));
  }
  case control_command_e::device_import: {
    const auto *device = params_as<device_id_params_t>(params);
    if (!device)
      return error_result_t{"Invalid command parameters"};
    return as_api_result(device_import(control, *device));
  }
  case control_command_e::device_unimport:
  case control_command_e::device_disconnect: {
    const auto *device = params_as<device_id_params_t>(params);
    if (!device)
      return error_result_t{"Invalid command parameters"};
    return as_api_result(device_remove_network_listener(control, *device));
  }
  case control_command_e::help: {
    std::vector<help_entry_t> entries;
    for (const auto &command : control_commands())
      entries.push_back({command.name, command.description});
    return entries;
  }
  case control_command_e::list: {
    const auto *list = params_as<list_params_t>(params);
    if (!list)
      return error_result_t{"Invalid command parameters"};
    return list_devices(control, *list);
  }
  case control_command_e::alsa_list:
    return as_api_result(alsa_list(control));
  case control_command_e::alsa_connect: {
    const auto *alsa = params_as<alsa_endpoint_params_t>(params);
    if (!alsa)
      return error_result_t{"Invalid command parameters"};
    return as_api_result(alsa_connect(control, *alsa));
  }
  case control_command_e::alsa_disconnect: {
    const auto *alsa = params_as<alsa_endpoint_params_t>(params);
    if (!alsa)
      return error_result_t{"Invalid command parameters"};
    return as_api_result(alsa_disconnect(control, *alsa));
  }
  }
  return error_result_t{"Unknown command"};
}

api_result_t execute_control_call(control_socket_t &control,
                                  const control_call_t &call) {
  if (const auto *typed = std::get_if<typed_control_command_t>(&call))
    return execute_control_command(control, *typed);
  const auto &peer_call = std::get<peer_command_call_t>(call);
  if (!control.router)
    return error_result_t{"Router unavailable"};
  auto peer = control.router->get_peer_by_id(peer_call.peer_id);
  if (!peer)
    return error_result_t{FMT::format("Unknown peer '{}'", peer_call.peer_id)};
  auto result = peer->command(peer_call.command, peer_call.params);
  return std::visit(
      [](auto &&value) -> api_result_t { return std::move(value); }, result);
}

api_result_t run_control_command(control_socket_t &control,
                                 const std::string &method,
                                 std::string_view params_json) {
  return execute_control_call(control, parse_control_call(method, params_json));
}
} // namespace rtpmididns

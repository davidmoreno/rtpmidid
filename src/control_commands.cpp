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
#include "json_helpers.hpp"
#include "settings.hpp"
#include "stringpp.hpp"
#include <optional>

#include <rtpmidid/mdns_rtpmidi.hpp>

namespace rtpmididns {
extern const char *VERSION;

namespace {
json::value_t error_json(const std::string &message) {
  return json::to_value(error_result_t{message});
}

json::value_t ok_json() {
  return json::to_value(ok_result_t{true, std::nullopt});
}

std::optional<peer_id_t> json_peer_id(const json::value_t &value) {
  if (value.is_number_unsigned())
    return value.get<peer_id_t>();
  if (value.is_number_integer()) {
    const auto number = value.get<int64_t>();
    if (number < 0)
      return std::nullopt;
    return static_cast<peer_id_t>(number);
  }
  return std::nullopt;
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
} // namespace

const std::vector<control_command_t> &control_commands() {
  static const std::vector<control_command_t> commands{
      {"status", "GET", "Return status of the daemon",
       [](control_socket_t &control, const json::value_t &) {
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
         return json::to_value(status);
       }},
      {"router.remove", "POST", "Remove a peer from the router",
       [](control_socket_t &control, const json::value_t &params) {
         std::optional<peer_id_t> peer_id;
         if (params.is_array()) {
           if (!params.empty())
             peer_id = json_peer_id(params.at(0));
         } else if (params.is_object() && params.contains("id")) {
           peer_id = json_peer_id(params.at("id"));
         }
         if (!peer_id)
           return error_json("Need peer id");
         control.router->remove_peer(*peer_id);
         return ok_json();
       }},
      {"router.connect", "POST",
       "Connects two peers at the router. Unidirectional.",
       [](control_socket_t &control, const json::value_t &params) {
         if (!params.is_object() || !params.contains("from") ||
             !params.contains("to"))
           return error_json("Need 'from' and 'to' peer ids");
         auto from_peer_id = json_peer_id(params.at("from"));
         auto to_peer_id = json_peer_id(params.at("to"));
         if (!from_peer_id || !to_peer_id)
           return error_json("Need numeric 'from' and 'to' peer ids");
         control.router->connect(*from_peer_id, *to_peer_id);
         return ok_json();
       }},
      {"router.disconnect", "POST",
       "Disconnects two peers at the router. Unidirectional.",
       [](control_socket_t &control, const json::value_t &params) {
         if (!params.is_object() || !params.contains("from") ||
             !params.contains("to"))
           return error_json("Need 'from' and 'to' peer ids");
         auto from_peer_id = json_peer_id(params.at("from"));
         auto to_peer_id = json_peer_id(params.at("to"));
         if (!from_peer_id || !to_peer_id)
           return error_json("Need numeric 'from' and 'to' peer ids");
         control.router->disconnect(*from_peer_id, *to_peer_id);
         return ok_json();
       }},
      {"connect", "POST",
       "Import a remote RTP-MIDI peer by IP or IP:port. Params: address "
       "(or single positional string), optional name, local_udp_port.",
       [](control_socket_t &control, const json::value_t &params) {
         std::string raw_address;
         std::string name;
         std::string local_udp_port = "0";
         if (params.is_string()) {
           raw_address = params.get<std::string>();
         } else if (params.is_array()) {
           if (params.size() != 1 || !params[0].is_string())
             return error_json("Need address as IP or IP:port");
           raw_address = params[0].get<std::string>();
         } else if (params.is_object()) {
           if (!params.contains("address") || !params["address"].is_string())
             return error_json("Need address as IP or IP:port");
           raw_address = params["address"].get<std::string>();
           name = maybe_string(params, "name", "");
           local_udp_port = maybe_string(params, "local_udp_port", "0");
         } else {
           return error_json("Need address as IP or IP:port");
         }
         auto parsed = parse_rtpmidi_address(raw_address);
         if (!parsed)
           return error_json("Invalid address; use IP, host, or IP:port");
         if (name.empty())
           name = trim_copy(raw_address);
         return connect_remote_peer(control, name, parsed->hostname,
                                    parsed->port, local_udp_port);
       }},
      {"router.create", "POST",
       "Create a new peer of the specified type and params",
       [](control_socket_t &control, const json::value_t &params) {
         std::string type = params.value("type", "");
         if (type == "local_rawmidi_t") {
           auto peer = make_rawmidi_peer(params.value("name", ""),
                                         params.value("device", ""));
           control.router->add_peer(peer);
           return json::to_value(peer->status());
         }
         if (type == "network_rtpmidi_client_t") {
           auto peer = make_network_rtpmidi_client(
               params.value("name", ""), params.value("hostname", ""),
               maybe_string(params, "port", "5004"));
           control.router->add_peer(peer);
           return json::to_value(peer->status());
         }
         if (type == "network_rtpmidi_listener_t") {
           auto peer = make_network_rtpmidi_listener(
               params.value("name", ""),
               maybe_string(params, "udp_port", "5004"));
           control.router->add_peer(peer);
           return json::to_value(peer->status());
         }
         if (type == "local_alsa_peer_t") {
           auto peer =
               make_local_alsa_peer(params.value("name", ""), control.aseq);
           control.router->add_peer(peer);
           return json::to_value(peer->status());
         }
         if (type == "list") {
           router_create_help_t help{"name, device", "name, hostname, port",
                                     "name, udp_port", "name"};
           return json::to_value(help);
         }
         return error_json("Unknown peer type");
       }},
      {"mdns.remove", "POST", "Delete a mdns announcement",
       [](control_socket_t &control, const json::value_t &params) {
         std::string name = params.value("name", "");
         std::string hostname = params.value("hostname", "");
         int32_t port = params.value("port", 0);
         if (control.mdns)
           control.mdns->remove_announcement(name, hostname, port);
         return ok_json();
       }},
      {"export.rawmidi", "POST", "Exports a rawmidi device to ALSA",
       [](control_socket_t &control, const json::value_t &params) {
         return export_rawmidi(control, params);
       }},
      {"device.export", "POST", "Export a local device (alsa-seq or rawmidi)",
       [](control_socket_t &control, const json::value_t &params) {
         return device_export(control, params);
       }},
      {"device.unexport", "POST", "Unexport a local device",
       [](control_socket_t &control, const json::value_t &params) {
         return device_unexport(control, params);
       }},
      {"device.import", "POST",
       "Make a discovered network device available locally",
       [](control_socket_t &control, const json::value_t &params) {
         return device_import(control, params);
       }},
      {"device.unimport", "POST", "Remove an available imported network device",
       [](control_socket_t &control, const json::value_t &params) {
         return device_remove_network_listener(control, params);
       }},
      {"device.disconnect", "POST",
       "Disconnect and remove an imported network device",
       [](control_socket_t &control, const json::value_t &params) {
         return device_remove_network_listener(control, params);
       }},
      {"help", "GET", "Return help text",
       [](control_socket_t &, const json::value_t &) {
         std::vector<help_entry_t> res;
         for (const auto &cmd : control_commands())
           res.push_back({cmd.name, cmd.description});
         return json::to_value(res);
       }},
      {"list", "GET", "List local and network MIDI devices",
       [](control_socket_t &control, const json::value_t &params) {
         return json::to_value(list_devices(control, params));
       }},
      {"alsa.list", "GET", "List ALSA sequencer clients, ports and connections",
       [](control_socket_t &control, const json::value_t &params) {
         return alsa_list(control, params);
       }},
      {"alsa.connect", "POST",
       "Connect two ALSA sequencer ports (from -> to; bidirectional by "
       "default)",
       [](control_socket_t &control, const json::value_t &params) {
         return alsa_connect(control, params);
       }},
      {"alsa.disconnect", "POST",
       "Disconnect two ALSA sequencer ports (bidirectional by default)",
       [](control_socket_t &control, const json::value_t &params) {
         return alsa_disconnect(control, params);
       }},
  };
  return commands;
}

json::value_t run_control_command(control_socket_t &control,
                                  const std::string &method,
                                  const json::value_t &params) {
  for (const auto &cmd : control_commands()) {
    if (cmd.name == method)
      return cmd.func(control, params);
  }
  return error_json(FMT::format("Unknown method '{}'", method));
}
} // namespace rtpmididns

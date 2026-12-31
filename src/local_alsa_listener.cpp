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

#include "local_alsa_listener.hpp"
#include "aseq.hpp"
#include "factory.hpp"
#include "local_alsa_peer.hpp"
#include "mididata.hpp"
#include "rtpmidid/iobytes.hpp"
#include "rtpmidid/rtpclient.hpp"
#include "settings.hpp"
#include <algorithm>
#include <optional>

namespace rtpmididns {
local_alsa_listener_t::local_alsa_listener_t(const std::string &name_,
                                             const std::string &hostname_,
                                             const std::string &port_,
                                             std::shared_ptr<aseq_t> aseq_,
                                             const std::string &local_udp_port)
    : local_udp_port(local_udp_port), remote_name(name_), aseq(aseq_) {

  add_endpoint(hostname_, port_);

  alsaport = aseq->create_port(remote_name);
  subscribe_connection = aseq->subscribe_event[alsaport].connect(
      [this](aseq_t::port_t from, const std::string &name) {
        connection_count++;
        DEBUG("ALSA subscribed event from {} to {}. count {}", from, name,
              connection_count);
        if (connection_count == 1)
          connect_to_remote_server(name);
      });
  unsubscribe_connection =
      aseq->unsubscribe_event[alsaport].connect([this](aseq_t::port_t from) {
        // The connection count is giving me problems as the connection is
        // sending two events, but disconnect only one. I could check  for
        // duplicates but I decided to count again here
        //
        // connection_count--;
        //

        connection_count = 0;
        auto myport = aseq_t::port_t{aseq->client_id, alsaport};
        aseq->for_connections(myport, [&](const aseq_t::port_t &port) {
          DEBUG("Still connected from {} <> {}", myport, port);
          connection_count++;
        });

        DEBUG("ALSA unsubscribed from {} to {}, connection count: {}", from,
              this->remote_name, connection_count);
        if (connection_count <= 0)
          disconnect_from_remote_server();
      });
  alsamidi_connection =
      aseq->midi_event[alsaport].connect([this](snd_seq_event_t *ev) {
        rtpmidid::io_bytes_static<1024> data;
        auto datawriter = rtpmidid::io_bytes_writer(data);
        mididata_decoder.ev_to_mididata_f(
            ev, datawriter, [this](const mididata_t &mididata) {
              router->send_midi(peer_id, mididata);
            });
      });
}

local_alsa_listener_t::~local_alsa_listener_t() {
  if (aseq) {
    aseq->remove_port(alsaport);
  }
  INFO("Remove ALSA port: {}, peer_id: {}", alsaport, peer_id);
  if (router && rtpmidiclientworker_peer_id != MIDIPEER_ID_INVALID) {
    router->remove_peer(rtpmidiclientworker_peer_id);
    rtpmidiclientworker_peer_id = MIDIPEER_ID_INVALID;
  }
}

void local_alsa_listener_t::add_endpoint(const std::string &hostname,
                                         const std::string &port) {
  DEBUG("Added endpoint for alsawaiter: {}, hostname: {}, port: {}",
        remote_name, hostname, port);
  bool exists = false;

  for (auto &endpoint : endpoints) {
    if (endpoint.hostname == hostname && endpoint.port == port) {
      exists = true;
      WARNING("Endpoint {}:{} already exists. May happen if several network "
              "interfaces. Ignoring.",
              hostname, port);
      break;
    }
  }

  if (!exists) {
    if (endpoints.size() >= max_endpoints) {
      WARNING_RATE_LIMIT(30,
                         "Too many endpoints for peer {} ({}), ignoring "
                         "{}:{}",
                         remote_name, endpoints.size(), hostname, port);
      return;
    }
    endpoints.push_back(rtpmidid::rtpclient_t::endpoint_t{hostname, port});
    // A live connection must learn about a new resolved address (for example
    // an mDNS peer that moved) or it would retry the old address forever.
    if (auto client = worker.lock()) {
      client->add_server_address(hostname, port);
    }
  }
}

void local_alsa_listener_t::remove_endpoint(const std::string &hostname,
                                            const std::string &port) {
  auto old_size = endpoints.size();
  endpoints.erase(std::remove_if(endpoints.begin(), endpoints.end(),
                                 [&](const auto &endpoint) {
                                   return endpoint.hostname == hostname &&
                                          endpoint.port == port;
                                 }),
                  endpoints.end());
  if (endpoints.size() == old_size) {
    return;
  }
  if (auto client = worker.lock()) {
    client->remove_server_address(hostname, port);
  }
}

void local_alsa_listener_t::connect_to_remote_server(
    const std::string &portname) {
  if (endpoints.size() == 0) {
    WARNING("Unknown endpoints for this alsa waiter. Dont know where to "
            "connect.");
    connection_count = 0;
    aseq->disconnect_port(alsaport);
    return;
  }

  // External index, in the future if first connection fails, try next
  // and so on. If all fail then real fail.
  local_name = portname;
  auto rtpclient = std::make_shared<rtpmidid::rtpclient_t>(portname);
  worker = rtpclient;
  rtpclient->peer.configure_playout(settings.playout);
  rtpclient->peer.max_sysex_bytes = settings.max_sysex_bytes;

  rtpmidiclientworker_peer_id =
      router->add_peer(make_network_rtpmidi_client(rtpclient));
  router->connect(rtpmidiclientworker_peer_id, peer_id);
  router->connect(peer_id, rtpmidiclientworker_peer_id);

  rtpclient->local_base_port_str = local_udp_port;
  rtpclient->add_server_addresses(endpoints);
}

void local_alsa_listener_t::disconnect_from_remote_server() {
  DEBUG("Disconnect from remote server at {}:{}", hostname, port);
  worker.reset();
  if (rtpmidiclientworker_peer_id != MIDIPEER_ID_INVALID) {
    router->remove_peer(rtpmidiclientworker_peer_id);
    rtpmidiclientworker_peer_id = MIDIPEER_ID_INVALID;
  }
  local_name = "";
}

void local_alsa_listener_t::send_midi(midipeer_id_t from,
                                      const mididata_t &data) {
  (void)from;
  aseq->send_midi_to_subs(alsaport, mididata_encoder, data);
}

peer_status_t local_alsa_listener_t::status() {
  std::vector<listener_endpoint_t> jendpoints;
  for (auto &endpoint : endpoints) {
    jendpoints.push_back({endpoint.hostname, endpoint.port});
  }
  peer_status_t status;
  status.name = FMT::format(
      "{} <-> {}", local_name == "" ? "[WATING]" : local_name, remote_name);
  status.endpoints = std::move(jendpoints);
  status.connection_count = connection_count;
  status.status = connection_count > 0 ? "CONNECTED" : "WAITING";
  status.playout = aseq->playout_status();
  return status;
}

json::value_t local_alsa_listener_t::command(const std::string &cmd,
                                             const json::value_t &data) {
  auto endpoint_args =
      [&]() -> std::optional<std::pair<std::string, std::string>> {
    if (!data.is_object() || !data.contains("hostname") ||
        !data["hostname"].is_string() || !data.contains("port"))
      return std::nullopt;
    const auto &hostname_json = data.at("hostname");
    const auto &port_json = data.at("port");
    std::string hostname = hostname_json.get<std::string>();
    std::string port;
    if (port_json.is_string())
      port = port_json.get<std::string>();
    else if (port_json.is_number())
      port = std::to_string(port_json.get<int>());
    else
      return std::nullopt;
    return std::make_pair(std::move(hostname), std::move(port));
  };
  if (cmd == "add_endpoint") {
    auto args = endpoint_args();
    if (!args) {
      json::value_t result = json::value_t::object();
      result["error"] = "Need hostname and port";
      return result;
    }
    add_endpoint(args->first, args->second);
    return json::value_t("ok");
  }
  if (cmd == "remove_endpoint") {
    auto args = endpoint_args();
    if (!args) {
      json::value_t result = json::value_t::object();
      result["error"] = "Need hostname and port";
      return result;
    }
    std::string hostname = args->first;
    std::string port = args->second;
    auto old_size = endpoints.size();
    remove_endpoint(hostname, port);
    if (endpoints.size() != old_size) {
      DEBUG("Removed endpoint {}:{} from {}", hostname, port, remote_name);
      return json::value_t("ok");
    }
    ERROR("Tried to remove endpoint {}:{} but not found", hostname, port);
    json::value_t result = json::value_t::object();
    result["error"] = "Endpoint not found";
    return result;
  }
  if (cmd == "help") {
    json::value_t result = json::value_t::array();
    json::value_t add = json::value_t::object();
    add["name"] = "add_endpoint";
    add["description"] = "Add an endpoint to connect to";
    result.push_back(add);
    json::value_t remove = json::value_t::object();
    remove["name"] = "remove_endpoint";
    remove["description"] = "Remove an endpoint to connect to";
    result.push_back(remove);
    return result;
  }

  return midipeer_t::command(cmd, data);
}
} // namespace rtpmididns

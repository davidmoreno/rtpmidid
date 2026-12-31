#include "control_commands.hpp"

#include "aseq.hpp"
#include "control_socket.hpp"
#include "factory.hpp"
#include "local_alsa_multi_listener.hpp"
#include "midipeer.hpp"
#include "midirouter.hpp"
#include "settings.hpp"
#include "stringpp.hpp"
#include <set>

#include <rtpmidid/mdns_rtpmidi.hpp>

namespace rtpmididns {
extern const char *VERSION;

namespace {
std::string maybe_string(const json_t &j, const char *key, const char *def) {
  if (j.is_object()) {
    auto it = j.find(key);
    if (it != j.end()) {
      if (it->is_string())
        return it->get<std::string>();
      if (it->is_number_integer())
        return std::to_string(it->get<int64_t>());
      if (it->is_number_unsigned())
        return std::to_string(it->get<uint64_t>());
      if (it->is_number_float())
        return std::to_string(it->get<double>());
    }
  }
  return def;
}

bool is_internal_alsa_client(const aseq_t *aseq, uint8_t client_id) {
  if (!aseq)
    return false;
  return client_id == aseq->client_id || client_id == 0;
}

json_t list_devices(control_socket_t &control, const json_t &params) {
  const std::string location = params.is_object()
                                   ? params.value("location", "local,network")
                                   : "local,network";
  const std::string type = params.is_object() ? params.value("type", "") : "";
  const bool want_local = location.find("local") != std::string::npos ||
                          location == "all" || location.empty();
  const bool want_network = location.find("network") != std::string::npos ||
                            location == "all" || location.empty();
  auto matches_type = [&](const std::string &candidate) {
    return type.empty() || type.find(candidate) != std::string::npos;
  };

  std::vector<json_t> entries;
  if (want_local && control.aseq)
    control.aseq->for_devices([&](uint8_t client_id,
                                  const std::string &client_name,
                                  aseq_t::client_type_e client_type) {
      if (is_internal_alsa_client(control.aseq.get(), client_id))
        return;
      if (client_type == aseq_t::client_type_e::TYPE_SYSTEM)
        return;
      // Exclude ALSA clients created by rtpmidid itself. The active daemon
      // client is filtered by client_id above; this catches other daemon
      // instances and generated child client names.
      if (client_name.rfind("rtpmidid", 0) == 0 ||
          client_name.rfind("devel", 0) == 0)
        return;
      control.aseq->for_ports(
          client_id, [&](uint8_t port_id, const std::string &port_name) {
            // Keep port 0: real clients (Midi Through, synth clients) expose
            // their MIDI ports at port 0; only filter internal client IDs.
            if (!matches_type("alsa-seq"))
              return;
            auto name = aseq_join_names(client_name, port_name);
            bool exported = false;
            for (const auto &[id, connection] : control.router->peers) {
              const auto *listener =
                  dynamic_cast<const local_alsa_multi_listener_t *>(
                      connection.peer.get());
              if (listener && listener->seq && listener->port == port_id &&
                  control.aseq &&
                  listener->seq->client_id == control.aseq->client_id)
                exported = true;
            }
            entries.push_back(
                {{"id", FMT::format("alsa-seq:{}:{}", client_id, port_id)},
                 {"name", name},
                 {"type", "alsa-seq"},
                 {"location", "local"},
                 {"config", {{"client", client_id}, {"port", port_id}}},
                 {"exported", exported},
                 {"imported", false},
                 {"connected", exported},
                 {"status", exported ? "exported" : "available"}});
          });
    });

  if (want_local) {
    for (const auto &raw : settings.rawmidi) {
      if (!matches_type("rawmidi"))
        continue;
      entries.push_back({{"id", FMT::format("rawmidi:{}", raw.device)},
                         {"name", raw.name.empty() ? raw.device : raw.name},
                         {"type", "rawmidi"},
                         {"location", "local"},
                         {"config", {{"device", raw.device}}},
                         {"exported", false},
                         {"imported", false},
                         {"connected", false},
                         {"status", "available"}});
    }
  }

  if (want_network && control.mdns) {
    std::set<std::string> seen;
    for (const auto &remote : control.mdns->remote_announcements) {
      if (!matches_type("rtpmidi"))
        continue;
      const auto remote_id = FMT::format("rtpmidi:{}:{}:{}", remote.address,
                                         remote.port, remote.name);
      if (!seen.insert(remote_id).second)
        continue;
      entries.push_back(
          {{"id", remote_id},
           {"name", remote.name},
           {"type", "rtpmidi"},
           {"location", "network"},
           {"config", {{"hostname", remote.address}, {"port", remote.port}}},
           {"exported", false},
           {"imported", false},
           {"connected", false},
           {"status", "detected"}});
    }
  }

  for (const auto &connect : settings.connect_to) {
    if (!want_network || !matches_type("rtpmidi"))
      continue;
    entries.push_back(
        {{"id", FMT::format("connect:{}:{}", connect.hostname, connect.port)},
         {"name", connect.name},
         {"type", "rtpmidi"},
         {"location", "network"},
         {"config", {{"hostname", connect.hostname}, {"port", connect.port}}},
         {"exported", false},
         {"imported", false},
         {"connected", false},
         {"status", "configured"}});
  }

  return json_t(entries);
}

json_t mdns_status(const std::shared_ptr<rtpmidid::mdns_rtpmidi_t> &mdns) {
  if (!mdns)
    return json_t{{"status", "Not available"}};

  std::vector<json_t> announcements;
  for (auto &announcement : mdns->announcements)
    announcements.push_back(
        {{"name", announcement.name}, {"port", announcement.port}});

  std::vector<json_t> remote_announcements;
  for (auto &announcement : mdns->remote_announcements)
    remote_announcements.push_back({{"name", announcement.name},
                                    {"hostname", announcement.address},
                                    {"port", announcement.port}});

  return json_t{{"status", "Available"},
                {"announcements", announcements},
                {"remote_announcements", remote_announcements}};
}
} // namespace

const std::vector<control_command_t> &control_commands() {
  static const std::vector<control_command_t> commands{
      {"status", "Return status of the daemon",
       [](control_socket_t &control, const json_t &) {
         return json_t{
             {"version", VERSION},
             {"settings",
              {{"alsa_name", settings.alsa_name},
               {"control_filename", settings.control_filename},
               {"web_port", settings.web_port},
               {"web_address", settings.web_address},
               {"playout_strategy",
                rtpmidid::to_string(settings.playout.strategy)},
               {"playout_buffer_ms", settings.playout.fixed_buffer_ms}}},
             {"router", control.router->status()},
             {"mdns", mdns_status(control.mdns)}};
       }},
      {"router.remove", "Remove a peer from the router",
       [](control_socket_t &control, const json_t &params) {
         peer_id_t peer_id = params.is_array() ? params[0].get<peer_id_t>()
                                               : params["id"].get<peer_id_t>();
         control.router->remove_peer(peer_id);
         return json_t{{"ok", true}};
       }},
      {"router.connect", "Connects two peers at the router. Unidirectional.",
       [](control_socket_t &control, const json_t &params) {
         peer_id_t from_peer_id = params["from"];
         peer_id_t to_peer_id = params["to"];
         control.router->connect(from_peer_id, to_peer_id);
         return json_t{{"ok", true}};
       }},
      {"router.disconnect",
       "Disconnects two peers at the router. Unidirectional.",
       [](control_socket_t &control, const json_t &params) {
         peer_id_t from_peer_id = params["from"];
         peer_id_t to_peer_id = params["to"];
         control.router->disconnect(from_peer_id, to_peer_id);
         return json_t{{"ok", true}};
       }},
      {"connect",
       "Connect to a peer. Params: hostname, port, name, hostname, port.",
       [](control_socket_t &control, const json_t &params) {
         std::string name, hostname, port;
         bool error = false;
         if (params.is_array()) {
           switch (params.size()) {
           case 1:
             name = hostname = params[0];
             port = "5004";
             break;
           case 2:
             name = hostname = params[0];
             port = to_string(params[1]);
             break;
           case 3:
             name = params[0];
             hostname = params[1];
             port = to_string(params[2]);
             break;
           default:
             error = true;
           }
         } else if (params.is_object()) {
           name = params.value("name", "");
           hostname = params.value("hostname", name);
           port = maybe_string(params, "port", "5004");
           if (name.empty() || hostname.empty() || port.empty())
             error = true;
         } else {
           error = true;
         }
         if (error)
           return json_t{{"error", "Need name, hostname and port"}};
         control.router->add_peer(make_local_alsa_listener(
             control.router, name, hostname, port, control.aseq, "0"));
         return json_t{{"ok", true}};
       }},
      {"router.create", "Create a new peer of the specified type and params",
       [](control_socket_t &control, const json_t &params) {
         std::string type = params.value("type", "");
         if (type == "local_rawmidi_t") {
           auto peer = make_rawmidi_peer(params.value("name", ""),
                                         params.value("device", ""));
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "network_rtpmidi_client_t") {
           auto peer = make_network_rtpmidi_client(
               params.value("name", ""), params.value("hostname", ""),
               maybe_string(params, "port", "5004"));
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "network_rtpmidi_listener_t") {
           auto peer = make_network_rtpmidi_listener(
               params.value("name", ""),
               maybe_string(params, "udp_port", "5004"));
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "local_alsa_peer_t") {
           auto peer =
               make_local_alsa_peer(params.value("name", ""), control.aseq);
           control.router->add_peer(peer);
           return peer->status();
         }
         if (type == "list")
           return json_t{{"local_rawmidi_t", "name, device"},
                         {"network_rtpmidi_client_t", "name, hostname, port"},
                         {"network_rtpmidi_listener_t", "name, udp_port"},
                         {"local_alsa_peer_t", "name"}};
         return json_t{{"error", "Unknown peer type"}};
       }},
      {"mdns.remove", "Delete a mdns announcement",
       [](control_socket_t &control, const json_t &params) {
         std::string name = params.value("name", "");
         std::string hostname = params.value("hostname", "");
         int32_t port = params.value("port", 0);
         if (control.mdns)
           control.mdns->remove_announcement(name, hostname, port);
         return json_t{{"ok", true}};
       }},
      {"export.rawmidi", "Exports a rawmidi device to ALSA",
       [](control_socket_t &control, const json_t &params) {
         if (!params.is_object() || !params.contains("device"))
           return json_t{{"error", "Need device"},
                         {"params", {{"device", "Path to the device"}}}};
         settings_t::rawmidi_t rawmidi;
         rawmidi.device = params.value("device", "");
         rawmidi.name = maybe_string(params, "name", "");
         rawmidi.local_udp_port = maybe_string(params, "local_udp_port", "0");
         rawmidi.remote_udp_port = maybe_string(params, "remote_udp_port", "0");
         rawmidi.hostname = maybe_string(params, "hostname", "");
         create_rawmidi_rtpclient_pair(control.router.get(), rawmidi);
         return json_t{{"ok", true}};
       }},
      {"help", "Return help text",
       [](control_socket_t &, const json_t &) {
         std::vector<json_t> res;
         for (const auto &cmd : control_commands())
           res.push_back(
               {{"name", cmd.name}, {"description", cmd.description}});
         return json_t(res);
       }},
      {"list", "List local and network MIDI devices",
       [](control_socket_t &control, const json_t &params) {
         return list_devices(control, params);
       }},
  };
  return commands;
}

json_t run_control_command(control_socket_t &control, const std::string &method,
                           const json_t &params) {
  for (const auto &cmd : control_commands()) {
    if (cmd.name == method)
      return cmd.func(control, params);
  }
  return json_t{{"error", FMT::format("Unknown method '{}'", method)}};
}
} // namespace rtpmididns

#pragma once

#include "json.hpp"
#include "peer_status_models.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace rtpmididns {
class control_socket_t;

/// [[json]]
struct mdns_announcement_t {
  std::string name;
  int port = 0;
};

/// [[json]]
struct mdns_remote_announcement_t {
  std::string name;
  std::string hostname;
  int port = 0;
};

/// [[json]]
struct mdns_status_t {
  std::string status;
  std::optional<std::vector<mdns_announcement_t>> announcements;
  std::optional<std::vector<mdns_remote_announcement_t>> remote_announcements;
};

/// [[json]]
struct daemon_settings_status_t {
  std::string alsa_name;
  std::string control_filename;
  uint16_t web_port = 0;
  std::string web_address;
  std::string playout_strategy;
  double playout_buffer_ms = 0.0;
};

/// [[json]]
struct daemon_status_t {
  std::string version;
  daemon_settings_status_t settings;
  std::vector<peer_status_t> router;
  mdns_status_t mdns;
};

/// [[json]]
struct help_entry_t {
  std::string name;
  std::string description;
};

/// [[json]]
struct router_create_help_t {
  std::string local_rawmidi_t;
  std::string network_rtpmidi_client_t;
  std::string network_rtpmidi_listener_t;
  std::string local_alsa_peer_t;
};

/// [[json]]
struct error_result_t {
  std::string error;
};

/// [[json]]
struct ok_result_t {
  bool ok = true;
  std::optional<bool> already;
};

struct control_command_t {
  const char *name;
  /// HTTP method for the REST route: "GET" for read-only commands, "POST"
  /// (or "DELETE") for mutating commands.
  const char *method;
  const char *description;
  std::function<json::value_t(control_socket_t &, const json::value_t &)> func;
};

const std::vector<control_command_t> &control_commands();
json::value_t run_control_command(control_socket_t &control,
                                  const std::string &method,
                                  const json::value_t &params);
} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "control_commands_json.hpp"

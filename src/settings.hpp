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

#include "rtpmidid/logger.hpp"
#include "rtpmidid/playout.hpp"
#include <optional>
#include <regex>

namespace rtpmididns {

struct settings_t {
  std::string alsa_name = "rtpmidid";
  bool alsa_network = true;
  std::string control_filename = "/var/run/rtpmidid/control.sock";
  /// Group that gets read/write access to the control socket. The socket is
  /// mode 0660; the daemon owner always has access, and members of this group
  /// can use the CLI/control protocol.
  std::string control_group = "audio";
  /// HTTP API listen port; 0 disables it. TCP can share the RTP-MIDI port
  /// number, so 5004 is a safe default.
  uint16_t web_port = 5004;
  std::string web_address = "127.0.0.1";
  /// Directory containing the web UI assets (ui/, openapi.yaml,
  /// swagger.html). Default is relative to the current directory so running
  /// from the source tree works; packages set an absolute path in default.ini.
  std::string web_root = "www";
  /// Whether to expose the optional Swagger UI page. OpenAPI remains available
  /// even when disabled. Swagger UI assets are loaded from a CDN.
  bool web_swagger = false;
  struct web_user_t {
    std::string username;
    std::string password;
  };
  /// Basic-auth users. The first entry is the built-in default.
  std::vector<web_user_t> web_users;

  settings_t() {
    // Generated as sha256("rtpmidid:" + password), with nonce "rtpmidid".
    web_users.push_back(
        {"admin",
         "sha256:rtpmidid:"
         "2003fa36687a1cf8f9c0dcca747cf745258d7110c69f6d84383e2f0ef0424f31"});
  }
  rtpmidid::logger_level_t log_level = rtpmidid::logger_level_t::INFO;
  /// Maximum reassembled multi-packet SysEx size (default 4 MiB).
  size_t max_sysex_bytes = 4 * 1024 * 1024;
  /// Maximum number of RTP-MIDI peers accepted by a server / discovered peer
  /// table (default 64).
  size_t max_peers = 64;
  /// Bounded-latency playout configuration (see [playout]).
  rtpmidid::playout_config_t playout;

  // Datas a read from the ini file
  struct rtpmidi_announce_t {
    std::string name;
    std::string port;
  };

  struct rtpmidi_discover_t {
    bool enabled = true;
    std::regex name_positive_regex = std::regex(".*");
    std::regex name_negative_regex = std::regex("^$");
    // Connect to discovered peers through the address avahi resolved, instead
    // of their announced host name. Needed where the announced
    // "<host>.local" cannot be resolved with getaddrinfo(), which is the case
    // without NSS mDNS support (nss-mdns); the MPC has none.
    bool address_from_mdns = false;
  };

  struct alsa_announce_t {
    std::string name;
  };

  struct connect_to_t {
    std::string hostname;
    std::string port;
    std::string name;
    std::string local_udp_port;
  };

  std::vector<rtpmidi_announce_t> rtpmidi_announces;
  rtpmidi_discover_t rtpmidi_discover;
  std::vector<alsa_announce_t> alsa_announces;
  std::vector<connect_to_t> connect_to;

  enum alsa_hw_auto_export_type_e {
    NONE = 0,
    ALL = 7,
    HARDWARE = 1,
    SOFTWARE = 2,
    SYSTEM = 4,
  };

  struct alsa_hw_auto_export_t {
    std::string name_positive;
    std::optional<std::regex> name_positive_regex;
    std::string name_negative;
    std::optional<std::regex> name_negative_regex;
    alsa_hw_auto_export_type_e type = alsa_hw_auto_export_type_e::NONE;
  };

  alsa_hw_auto_export_t alsa_hw_auto_export;

  struct rawmidi_t {
    std::string device;
    std::string name;
    std::string local_udp_port;
    std::string remote_udp_port;
    std::string hostname;
  };

  std::vector<rawmidi_t> rawmidi;
};

extern settings_t settings; // NOLINT
} // namespace rtpmididns

ENUM_FORMATTER_BEGIN(rtpmididns::settings_t::alsa_hw_auto_export_type_e);
ENUM_FORMATTER_ELEMENT(rtpmididns::settings_t::alsa_hw_auto_export_type_e::NONE,
                       "NONE");
ENUM_FORMATTER_ELEMENT(rtpmididns::settings_t::alsa_hw_auto_export_type_e::ALL,
                       "ALL");
ENUM_FORMATTER_ELEMENT(
    rtpmididns::settings_t::alsa_hw_auto_export_type_e::HARDWARE, "HARDWARE");
ENUM_FORMATTER_ELEMENT(
    rtpmididns::settings_t::alsa_hw_auto_export_type_e::SOFTWARE, "SOFTWARE");
ENUM_FORMATTER_ELEMENT(
    rtpmididns::settings_t::alsa_hw_auto_export_type_e::SYSTEM, "SYSTEM");
ENUM_FORMATTER_END();

BASIC_FORMATTER(rtpmididns::settings_t::rawmidi_t, "rawmidi_t[{}, {}]",
                v.device, v.name);
BASIC_FORMATTER(rtpmididns::settings_t::connect_to_t,
                "connect_to_t[{}, {}, {}]", v.hostname, v.port, v.name);
BASIC_FORMATTER(rtpmididns::settings_t::web_user_t, "web_user_t[{}]",
                v.username);
BASIC_FORMATTER(rtpmididns::settings_t::alsa_hw_auto_export_t,
                "alsa_hw_auto_export_t[{}, {}, {}]", v.name_positive,
                v.name_negative, v.type);
BASIC_FORMATTER(rtpmididns::settings_t::rtpmidi_announce_t,
                "rtpmidi_announce_t[{}, {}]", v.name, v.port);
BASIC_FORMATTER(rtpmididns::settings_t::alsa_announce_t, "alsa_announce_t[{}]",
                v.name);
BASIC_FORMATTER(::std::regex, "regex[{}]", "??");
BASIC_FORMATTER(rtpmididns::settings_t::rtpmidi_discover_t,
                "rtpmidi_discover_t[{}, {}, {}]", v.enabled,
                v.name_positive_regex, v.name_negative_regex);

VECTOR_FORMATTER(rtpmididns::settings_t::rtpmidi_announce_t);
VECTOR_FORMATTER(rtpmididns::settings_t::alsa_announce_t);
VECTOR_FORMATTER(rtpmididns::settings_t::connect_to_t);
VECTOR_FORMATTER(rtpmididns::settings_t::web_user_t);

BASIC_FORMATTER(rtpmididns::settings_t,
                "settings_t[{}, {}, {}, {}, {}, {}, {}, {}, {}, {}]",
                v.alsa_name, v.alsa_network, v.control_filename, v.log_level,
                v.playout, v.rtpmidi_announces, v.rtpmidi_discover,
                v.alsa_announces, v.connect_to, v.alsa_hw_auto_export);

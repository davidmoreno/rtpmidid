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

#include "ini.hpp"
#include "settings.hpp"
#include "stringpp.hpp"
#include <cctype>
#include <fstream>
#include <limits>
#include <rtpmidid/exceptions.hpp>
#include <rtpmidid/logger.hpp>
#include <unistd.h>

namespace rtpmididns {

static double parse_ini_double(const std::string &filename, int lineno,
                               const std::string &value) {
  try {
    size_t used = 0;
    double ret = std::stod(value, &used);
    if (used != value.size()) {
      throw std::invalid_argument("trailing characters");
    }
    return ret;
  } catch (const std::exception &) {
    throw rtpmidid::ini_exception(filename, lineno, "Invalid number: {}",
                                  value);
  }
}

static size_t parse_ini_size(const std::string &filename, int lineno,
                             const std::string &value) {
  try {
    size_t used = 0;
    auto number = std::stoull(value, &used);
    std::string suffix = trim_copy(value.substr(used));
    for (auto &c : suffix) {
      c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    size_t multiplier = 1;
    if (suffix.empty() || suffix == "b") {
      multiplier = 1;
    } else if (suffix == "k" || suffix == "kb" || suffix == "kib") {
      multiplier = 1024;
    } else if (suffix == "m" || suffix == "mb" || suffix == "mib") {
      multiplier = 1024 * 1024;
    } else if (suffix == "g" || suffix == "gb" || suffix == "gib") {
      multiplier = 1024 * 1024 * 1024;
    } else {
      throw std::invalid_argument("invalid suffix");
    }
    if (number == 0 ||
        number > std::numeric_limits<size_t>::max() / multiplier) {
      throw std::invalid_argument("out of range");
    }
    return size_t(number) * multiplier;
  } catch (const std::exception &) {
    throw rtpmidid::ini_exception(filename, lineno, "Invalid size: {}", value);
  }
}

static uint16_t parse_ini_port(const std::string &filename, int lineno,
                               const std::string &value) {
  try {
    size_t used = 0;
    auto number = std::stoul(value, &used);
    if (used != value.size() || number > 65535) {
      throw std::invalid_argument("invalid port");
    }
    return static_cast<uint16_t>(number);
  } catch (const std::exception &) {
    throw rtpmidid::ini_exception(filename, lineno, "Invalid port: {}", value);
  }
}

static size_t parse_ini_count(const std::string &filename, int lineno,
                              const std::string &value) {
  try {
    size_t used = 0;
    auto number = std::stoull(value, &used);
    if (used != value.size()) {
      throw std::invalid_argument("trailing characters");
    }
    if (number == 0 || number > std::numeric_limits<size_t>::max()) {
      throw std::invalid_argument("out of range");
    }
    return size_t(number);
  } catch (const std::exception &) {
    throw rtpmidid::ini_exception(filename, lineno, "Invalid count: {}", value);
  }
}

// Loads an INI file and sets the data in the settings_t struct
void load_ini(const std::string &filename) {
  auto fd = std::ifstream(filename);
  if (!fd.is_open()) {
    throw rtpmidid::exception("Cannot open ini file: {}", filename);
  }
  auto reader = IniReader(&settings);

  reader.set_filename(filename);
  std::string line;
  while (std::getline(fd, line)) {
    reader.parse_line(line);
  }
}

void IniReader::set_filename(const std::string &filename) {
  this->filename = filename;
}

void IniReader::parse_line(const std::string &origline) {
  std::string line = origline;
  lineno++;
  // Remove comments
  auto comment_pos = line.find('#');
  if (comment_pos != std::string::npos) {
    line = line.substr(0, comment_pos);
  }
  // Remove spaces at the beginning and end
  line = trim_copy(line);

  // Skip empty lines
  if (line.length() == 0) {
    return;
  }
  // Check if it is a section
  if (line[0] == '[') {
    if (line[line.length() - 1] != ']') {
      throw rtpmidid::exception("Invalid section: {}", line);
    }
    section = line.substr(1, line.length() - 2);

    // sections that are unique, can not be repeated
    if (section == "general") {
      return;
    } else if (section == "alsa_hw_auto_export") {
      return;
    } else if (section == "rtpmidi_discover") {
      return;
    } else if (section == "playout") {
      return;
    } else {
      // Sections that can be repeated
      if (section == "rtpmidi_announce") {
        settings->rtpmidi_announces.emplace_back();
        rtpmidi_announce = settings->rtpmidi_announces.data() +
                           settings->rtpmidi_announces.size() - 1;
      } else if (section == "alsa_announce") {
        settings->alsa_announces.emplace_back();
        alsa_announce = settings->alsa_announces.data() +
                        settings->alsa_announces.size() - 1;
      } else if (section == "connect_to") {
        settings->connect_to.emplace_back();
        connect_to =
            settings->connect_to.data() + settings->connect_to.size() - 1;
      } else if (section == "rawmidi") {
        settings->rawmidi.emplace_back();
        rawmidi = settings->rawmidi.data() + settings->rawmidi.size() - 1;
      } else if (section == "web.user") {
        settings->web_users.emplace_back();
        web_user = settings->web_users.data() + settings->web_users.size() - 1;
      } else {
        throw rtpmidid::exception("Invalid section: {}", section);
      }
    }

    return;
  }
  // Check if it is a key
  auto eq_pos = line.find('=');
  if (eq_pos == std::string::npos) {
    throw rtpmidid::exception("Invalid line: {}", line);
  }
  key = line.substr(0, eq_pos);
  value = line.substr(eq_pos + 1);
  trim(value);
  trim(key);

  // If value has {{hostname}} replace it with the result of the function
  // hostname(null), beware of the double {{ }}
  if (value.find("{{hostname}}") != std::string::npos) {
    char hostname[256];
    gethostname(hostname, std::size(hostname));
    // replace the placeholder. DO NOT USE fmt::format as it will not change
    // both opening brackets, use replace_all
    std::string hostname_str = hostname;
    std::string hostname_placeholder = "{{hostname}}";
    std::string::size_type n = 0;
    while ((n = value.find(hostname_placeholder, n)) != std::string::npos) {
      value.replace(n, hostname_placeholder.size(), hostname_str);
      n += hostname_str.size();
    }
  }

  // Store the value
  if (section == "general") {
    if (key == "alsa_name") {
      settings->alsa_name = value;
    } else if (key == "control") {
      settings->control_filename = value;
    } else if (key == "control_group") {
      settings->control_group = value;
    } else if (key == "web_port") {
      settings->web_port = parse_ini_port(filename, lineno, value);
    } else if (key == "web_address") {
      settings->web_address = value;
    } else if (key == "web_root") {
      settings->web_root = value;
    } else if (key == "web_swagger") {
      settings->web_swagger = value == "true" || value == "1";
    } else if (key == "log_level") {
      settings->log_level = rtpmidid::str_to_log_level(value);
    } else if (key == "max_sysex_bytes") {
      settings->max_sysex_bytes = parse_ini_size(filename, lineno, value);
    } else if (key == "max_peers") {
      settings->max_peers = parse_ini_count(filename, lineno, value);
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "rtpmidi_announce") {
    if (key == "name") {
      rtpmidi_announce->name = value;
    } else if (key == "port") {
      rtpmidi_announce->port = value;
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "rtpmidi_discover") {
    if (key == "enabled") {
      settings->rtpmidi_discover.enabled = value == "true";
    } else if (key == "name_positive_regex") {
      settings->rtpmidi_discover.name_positive_regex = std::regex(value);
    } else if (key == "name_negative_regex") {
      settings->rtpmidi_discover.name_negative_regex = std::regex(value);
    } else if (key == "address_from_mdns") {
      settings->rtpmidi_discover.address_from_mdns = value == "true";
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "alsa_announce") {
    if (key == "name") {
      alsa_announce->name = value;
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "connect_to") {
    if (key == "hostname") {
      connect_to->hostname = value;
    } else if (key == "port") {
      connect_to->port = value;
    } else if (key == "name") {
      connect_to->name = value;
    } else if (key == "local_udp_port") {
      connect_to->local_udp_port = value;
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "alsa_hw_auto_export") {
    if (key == "type") {
      if (value == "none") {
        settings->alsa_hw_auto_export.type =
            settings_t::alsa_hw_auto_export_type_e::NONE;
      } else if (value == "hardware") {
        settings->alsa_hw_auto_export.type =
            settings_t::alsa_hw_auto_export_type_e::HARDWARE;
      } else if (value == "software") {
        settings->alsa_hw_auto_export.type =
            settings_t::alsa_hw_auto_export_type_e::SOFTWARE;
      } else if (value == "system") {
        settings->alsa_hw_auto_export.type =
            settings_t::alsa_hw_auto_export_type_e::SYSTEM;
      } else if (value == "all") {
        settings->alsa_hw_auto_export.type =
            settings_t::alsa_hw_auto_export_type_e::ALL;
      } else {
        throw rtpmidid::ini_exception(filename, lineno, "Invalid value: {}",
                                      value);
      }
    } else if (key == "name_positive_regex") {
      settings->alsa_hw_auto_export.name_positive = value;
      settings->alsa_hw_auto_export.name_positive_regex.emplace(value);
    } else if (key == "name_negative_regex") {
      settings->alsa_hw_auto_export.name_negative = value;
      settings->alsa_hw_auto_export.name_negative_regex.emplace(value);
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "playout") {
    if (key == "strategy") {
      if (!rtpmidid::parse_playout_strategy(value,
                                            settings->playout.strategy)) {
        throw rtpmidid::ini_exception(filename, lineno, "Invalid value: {}",
                                      value);
      }
    } else if (key == "buffer_ms") {
      settings->playout.fixed_buffer_ms =
          parse_ini_double(filename, lineno, value);
    } else if (key == "adaptive_percentile") {
      settings->playout.adaptive_percentile =
          parse_ini_double(filename, lineno, value) / 100.0;
    } else if (key == "adaptive_margin_pct") {
      settings->playout.adaptive_margin_pct =
          parse_ini_double(filename, lineno, value);
    } else if (key == "adaptive_margin_ms") {
      settings->playout.adaptive_margin_ms =
          parse_ini_double(filename, lineno, value);
    } else if (key == "adaptive_min_ms") {
      settings->playout.adaptive_min_ms =
          parse_ini_double(filename, lineno, value);
    } else if (key == "adaptive_max_ms") {
      settings->playout.adaptive_max_ms =
          parse_ini_double(filename, lineno, value);
    } else if (key == "sample_window_ms") {
      settings->playout.sample_window_ms =
          parse_ini_double(filename, lineno, value);
    } else if (key == "offset_window_ms") {
      settings->playout.offset_window_ms =
          parse_ini_double(filename, lineno, value);
    } else if (key == "resync_gap_ms") {
      settings->playout.resync_gap_ms =
          parse_ini_double(filename, lineno, value);
    } else if (key == "slew_ms_per_s") {
      settings->playout.slew_ms_per_s =
          parse_ini_double(filename, lineno, value);
    } else if (key == "late_policy") {
      if (value == "play") {
        settings->playout.late_drop = false;
      } else if (value == "drop") {
        settings->playout.late_drop = true;
      } else {
        throw rtpmidid::ini_exception(filename, lineno, "Invalid value: {}",
                                      value);
      }
    } else if (key == "missed_deadline_tolerance_ms") {
      settings->playout.missed_deadline_tolerance_ms =
          parse_ini_double(filename, lineno, value);
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "rawmidi") {
    if (key == "device") {
      rawmidi->device = value;
    } else if (key == "name") {
      rawmidi->name = value;
    } else if (key == "hostname") {
      rawmidi->hostname = value;
    } else if (key == "remote_udp_port") {
      rawmidi->remote_udp_port = value;
    } else if (key == "local_udp_port") {
      rawmidi->local_udp_port = value;
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else if (section == "web.user") {
    if (key == "username") {
      web_user->username = value;
    } else if (key == "password") {
      if (value.rfind("sha256:", 0) != 0) {
        WARNING("Web user '{}' uses a clear-text password in {}:{}; "
                "use sha256:NONCE:SHACODE instead",
                web_user->username, filename, lineno);
      }
      web_user->password = value;
    } else {
      throw rtpmidid::ini_exception(filename, lineno, "Invalid key: {}", key);
    }
  } else {
    throw rtpmidid::ini_exception(filename, lineno, "Invalid section: {}",
                                  section);
  }
}

} // namespace rtpmididns

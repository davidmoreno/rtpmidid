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
#include <optional>
#include <string>
#include <variant>

namespace rtpmididns {

/// Generic result shapes shared by the control protocol, peer commands and
/// HTTP replies.

/// [[json/wo]]
struct error_result_t {
  std::string error;
};

/// [[json/wo]]
struct ok_result_t {
  bool ok = true;
  std::optional<bool> already;
};

/// [[json/wo]]
struct empty_result_t {};

/// [[json/wo]]
struct help_entry_t {
  std::string name;
  std::string description;
};

using status_result_t = std::variant<ok_result_t, error_result_t>;

} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "command_results_json.hpp"

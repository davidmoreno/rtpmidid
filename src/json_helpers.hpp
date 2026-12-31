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
#include <string>

namespace rtpmididns {
/// Return the scalar at @p key as a string, or @p def when missing or not a
/// scalar.
std::string maybe_string(const json::value_t &j, const char *key,
                         const char *def = "");
/// Convert a JSON scalar to a string; other JSON types become an empty string.
std::string json_to_string(const json::value_t &value);
} // namespace rtpmididns

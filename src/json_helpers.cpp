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
#include "json_helpers.hpp"

namespace rtpmididns {

std::string maybe_string(const json::value_t &j, const char *key,
                         const char *def) {
  if (j.is_object()) {
    if (const auto *found = j.find(key)) {
      if (found->is_string())
        return found->get<std::string>();
      if (found->is_number_integer())
        return std::to_string(found->get<int64_t>());
      if (found->is_number_unsigned())
        return std::to_string(found->get<uint64_t>());
      if (found->is_number_float())
        return std::to_string(found->get<double>());
    }
  }
  return def;
}

std::string json_to_string(const json::value_t &value) {
  if (value.is_string())
    return value.get<std::string>();
  if (value.is_number_integer())
    return std::to_string(value.get<int64_t>());
  if (value.is_number_unsigned())
    return std::to_string(value.get<uint64_t>());
  if (value.is_number_float())
    return std::to_string(value.get<double>());
  return "";
}

} // namespace rtpmididns

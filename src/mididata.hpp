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
#include "rtpmidid/iobytes.hpp"
#include "rtpmidid/time.hpp"
#include <string_view>

namespace rtpmididns {

using rtpmidid::local_time_t;
using rtpmidid::now_local;

class mididata_t : public rtpmidid::io_bytes_reader {
public:
  /// Absolute local deadline on the shared monotonic clock. Always set.
  local_time_t play_at;

  mididata_t(uint8_t *data, uint32_t size, local_time_t play_at_)
      : rtpmidid::io_bytes_reader(data, size), play_at(play_at_) {}

  mididata_t(rtpmidid::io_bytes_writer &writer, local_time_t play_at_)
      : rtpmidid::io_bytes_reader(writer.start, writer.position - writer.start),
        play_at(play_at_) {}

  mididata_t(const rtpmidid::io_bytes_reader &reader, local_time_t play_at_)
      : rtpmidid::io_bytes_reader(
            reader.position,
            static_cast<uint32_t>(reader.end - reader.position)),
        play_at(play_at_) {}

  /// A copy is a view over the same bytes from the current position, and keeps
  /// the same deadline.
  mididata_t(const mididata_t &other)
      : rtpmidid::io_bytes_reader(
            other.position, static_cast<uint32_t>(other.end - other.position)),
        play_at(other.play_at) {}
  mididata_t &operator=(const mididata_t &other) {
    rtpmidid::io_bytes_reader::operator=(other);
    play_at = other.play_at;
    return *this;
  }
};
} // namespace rtpmididns

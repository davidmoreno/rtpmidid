/**
 * Real Time Protocol Music Instrument Digital Interface Daemon
 * Copyright (C) 2019-2026 David Moreno Montero <dmoreno@coralbits.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA
 */

#pragma once
#include <chrono>
#include <cstdint>

namespace rtpmidid {
/// Shared local monotonic clock used by every ingress, router and sink
/// decision. This is CLOCK_MONOTONIC on Linux.
using local_time_t = std::chrono::steady_clock::time_point;

inline local_time_t now_local() { return std::chrono::steady_clock::now(); }

/// RTP-MIDI wire timestamps use 0.1 ms ticks (100 us).
static constexpr int64_t rtp_ticks_per_second = 10000;
static constexpr int64_t rtp_ns_per_tick = 100000;

inline std::chrono::nanoseconds rtp_ticks_to_duration(int64_t ticks) {
  return std::chrono::nanoseconds(ticks * rtp_ns_per_tick);
}

inline int64_t duration_to_rtp_ticks(std::chrono::nanoseconds duration) {
  // Round to nearest tick; callers clamp negative values when needed.
  auto ns = duration.count();
  if (ns >= 0) {
    return (ns + rtp_ns_per_tick / 2) / rtp_ns_per_tick;
  }
  return (ns - rtp_ns_per_tick / 2) / rtp_ns_per_tick;
}

inline double duration_to_ms(std::chrono::nanoseconds duration) {
  return double(duration.count()) / 1.0e6;
}

inline std::chrono::nanoseconds ms_to_duration(double ms) {
  return std::chrono::nanoseconds(int64_t(ms * 1.0e6));
}
} // namespace rtpmidid

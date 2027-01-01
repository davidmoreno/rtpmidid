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
#include "formatterhelper.hpp"
#include "time.hpp"
#include "utils.hpp"
#include <chrono>
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <vector>

namespace rtpmidid {

enum class playout_strategy_e {
  none,
  fixed,
  adaptive_resync,
  adaptive_slew,
  adaptive_both,
};

const char *to_string(playout_strategy_e strategy);
/// Parses `none`, `fixed`, `adaptive-resync`, `adaptive-slew`, `adaptive-both`.
/// Returns false if the value is not a known strategy.
bool parse_playout_strategy(const std::string &value,
                            playout_strategy_e &strategy);

struct playout_config_t {
  playout_strategy_e strategy = playout_strategy_e::none;
  double fixed_buffer_ms = 1000.0;
  double adaptive_percentile = 0.92;
  double adaptive_margin_pct = 10.0;
  double adaptive_margin_ms = 0.0;
  double adaptive_min_ms = 50.0;
  double adaptive_max_ms = 1500.0;
  double sample_window_ms = 10000.0;
  double offset_window_ms = 10000.0;
  double resync_gap_ms = 400.0;
  double slew_ms_per_s = 10.0;
  bool late_drop = false;
  double missed_deadline_tolerance_ms = 1.0;
};

struct playout_stats_t {
  double offset_ms = 0.0;
  double buffer_ms = 0.0;
  double excess_delay_ms = 0.0;
  double excess_delay_p95_ms = 0.0;
  double excess_delay_p99_ms = 0.0;
  double buffer_p95_ms = 0.0;
  double buffer_p99_ms = 0.0;
  double playout_latency_p95_ms = 0.0;
  double playout_latency_p99_ms = 0.0;
  double late_pct = 0.0;
  double max_late_ms = 0.0;
  uint64_t late_events = 0;
  uint64_t dropped_events = 0;
  uint64_t resizes = 0;
  uint64_t resyncs = 0;
  uint64_t events_timed = 0;
  uint64_t events_immediate = 0;
};

struct playout_result_t {
  bool drop = false;
  bool late = false;
  local_time_t play_at{};
  bool monotonic_clamp = false;
};

/// Sliding-window sample buffer with nearest-rank percentiles (same definition
/// as the bounded-latency simulator: idx = ceil(p * n) - 1).
class rolling_samples_t {
public:
  /// Hard cap on retained samples, in addition to the time window. A burst of
  /// packets cannot grow the sliding window without bound.
  static constexpr size_t max_samples = 4096;

private:
  struct sample_t {
    local_time_t at;
    double value_ms;
  };
  double window_ms = 10000.0;
  std::deque<sample_t> samples;

public:
  explicit rolling_samples_t(double window_ms_ = 10000.0)
      : window_ms(window_ms_) {}
  void set_window_ms(double window_ms_) {
    window_ms = window_ms_;
    prune(now_local());
  }
  void add(local_time_t at, double value_ms);
  void prune(local_time_t at);
  void clear() { samples.clear(); }
  size_t size() const { return samples.size(); }
  double percentile_ms(double p) const;
};

/// Per-receiving-stream playout state. Computes absolute local deadlines for
/// incoming RTP-MIDI events; it never owns bytes and never moves an event that
/// was already handed to a sink.
class playout_t {
public:
  /// Hard cap on tracked pending deadlines. Future-timestamped packets from a
  /// malicious peer cannot grow this set without bound.
  static constexpr size_t max_pending_deadlines = 4096;

  playout_t();
  explicit playout_t(const playout_config_t &config_);

  void set_config(const playout_config_t &config_);
  const playout_config_t &config() const { return config_; }
  /// Forget the stream: wire epoch, offset filter, adaptive buffer, frontier,
  /// pending shadow and counters.
  void reset();

  /// Start an RTP packet with its wire timestamp (32 bit, 0.1 ms ticks).
  /// Extends the timestamp into a 64 bit sender clock using signed 32 bit
  /// differences; never compares wrapped 32 bit values directly.
  void start_packet(local_time_t arrival, uint32_t rtp_timestamp);

  /// Compute the deadline of one MIDI command in the current packet.
  /// @param arrival ingress local time captured at parse start.
  /// @param cumulative_delta_ticks command timestamp minus packet RTP
  ///        timestamp (mod 2^32), from the RTP-MIDI MIDI-list delta times.
  /// @param allow_drop false for events that must always play (NoteOff etc.).
  /// @param force_immediate bypass playout queueing (multi-packet SysEx).
  playout_result_t on_event(local_time_t arrival,
                            uint32_t cumulative_delta_ticks,
                            bool allow_drop = true,
                            bool force_immediate = false);

  /// True if any already-dispatched deadline is still in the future.
  bool has_outstanding(local_time_t now);
  size_t pending_deadlines_count(local_time_t now);

  /// Current adaptive/fixed buffer length in milliseconds.
  double buffer_ms() const { return buffer_ms_; }
  bool wire_clock_initialized() const { return wire_initialized_; }
  uint64_t late_events() const { return late_events_; }
  uint64_t dropped_events() const { return dropped_events_; }
  double max_late_ms() const { return max_late_ms_; }

  /// Statistics over the configured sliding window. Non-const: prunes the
  /// sample windows at the last event time.
  playout_stats_t stats();

private:
  struct offset_sample_t {
    local_time_t arrival;
    std::chrono::nanoseconds value;
  };

  playout_config_t config_;
  bool wire_initialized_ = false;
  int64_t wire_ext_ticks_ = 0; // extended sender timestamp (0.1 ms ticks)
  uint32_t last_wire_low_ = 0;
  local_time_t wire_anchor_{};

  int64_t packet_base_ext_ticks_ = 0;
  local_time_t packet_arrival_{};
  bool packet_offset_observed_ = false;
  std::chrono::nanoseconds packet_offset_{0};

  std::deque<offset_sample_t> offset_samples_;
  rolling_samples_t excess_samples_;
  rolling_samples_t latency_samples_;
  rolling_samples_t buffer_samples_;

  double buffer_ms_ = 0.0;
  bool have_last_wire_ticks_ = false;
  int64_t last_wire_ticks_ = 0;
  bool have_last_arrival_ = false;
  local_time_t last_arrival_{};
  bool have_last_emitted_play_at_ = false;
  local_time_t last_emitted_play_at_{};
  bool have_last_emitted_wire_ = false;
  int64_t last_emitted_wire_ticks_ = 0;
  std::multiset<local_time_t> pending_deadlines_;

  local_time_t last_event_time_{};
  bool have_last_event_time_ = false;
  double current_offset_ms_ = 0.0;
  double last_excess_ms_ = 0.0;
  double max_late_ms_ = 0.0;
  uint64_t events_timed_ = 0;
  uint64_t events_immediate_ = 0;
  uint64_t late_events_ = 0;
  uint64_t dropped_events_ = 0;
  uint64_t resizes_ = 0;
  uint64_t resyncs_ = 0;

  struct timing_observation_t {
    local_time_t wire_local;
    std::chrono::nanoseconds offset;
    std::chrono::nanoseconds excess;
  };
  timing_observation_t observe_timing(local_time_t arrival,
                                      int64_t wire_ext_ticks);
  void prune_pending(local_time_t now);
  double with_margin(double excess_ms) const;
  double current_target_ms() const;
  double clamp_buffer(double value) const;
  void record_event(local_time_t arrival, local_time_t play_at);
};
} // namespace rtpmidid

BASIC_FORMATTER(rtpmidid::playout_strategy_e, "{}", rtpmidid::to_string(v));
BASIC_FORMATTER(
    rtpmidid::playout_config_t,
    "playout_config_t[{}, fixed={}ms, adaptive p={} margin={}%+{}ms "
    "range={}..{}ms, samples={}ms, offset={}ms, resyncGap={}ms, "
    "slew={}ms/s, lateDrop={}, tolerance={}ms]",
    rtpmidid::to_string(v.strategy), v.fixed_buffer_ms, v.adaptive_percentile,
    v.adaptive_margin_pct, v.adaptive_margin_ms, v.adaptive_min_ms,
    v.adaptive_max_ms, v.sample_window_ms, v.offset_window_ms, v.resync_gap_ms,
    v.slew_ms_per_s, v.late_drop, v.missed_deadline_tolerance_ms);

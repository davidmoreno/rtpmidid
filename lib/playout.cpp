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

#include <algorithm>
#include <cmath>
#include <rtpmidid/playout.hpp>

using namespace rtpmidid;

const char *rtpmidid::to_string(playout_strategy_e strategy) {
  switch (strategy) {
  case playout_strategy_e::none:
    return "none";
  case playout_strategy_e::fixed:
    return "fixed";
  case playout_strategy_e::adaptive_resync:
    return "adaptive-resync";
  case playout_strategy_e::adaptive_slew:
    return "adaptive-slew";
  case playout_strategy_e::adaptive_both:
    return "adaptive-both";
  }
  return "none";
}

bool rtpmidid::parse_playout_strategy(const std::string &value,
                                      playout_strategy_e &strategy) {
  if (value == "none") {
    strategy = playout_strategy_e::none;
  } else if (value == "fixed") {
    strategy = playout_strategy_e::fixed;
  } else if (value == "adaptive-resync") {
    strategy = playout_strategy_e::adaptive_resync;
  } else if (value == "adaptive-slew") {
    strategy = playout_strategy_e::adaptive_slew;
  } else if (value == "adaptive-both") {
    strategy = playout_strategy_e::adaptive_both;
  } else {
    return false;
  }
  return true;
}

void rolling_samples_t::add(local_time_t at, double value_ms) {
  prune(at);
  samples.push_back({at, value_ms});
  while (samples.size() > max_samples) {
    samples.pop_front();
  }
}

void rolling_samples_t::prune(local_time_t at) {
  const auto cutoff = at - ms_to_duration(window_ms);
  while (!samples.empty() && samples.front().at < cutoff) {
    samples.pop_front();
  }
}

double rolling_samples_t::percentile_ms(double p) const {
  if (samples.empty()) {
    return 0.0;
  }
  std::vector<double> values;
  values.reserve(samples.size());
  for (const auto &sample : samples) {
    values.push_back(sample.value_ms);
  }
  std::sort(values.begin(), values.end());
  p = std::clamp(p, 0.0, 1.0);
  auto idx = size_t(std::ceil(p * double(values.size()))) - 1;
  if (p <= 0.0) {
    idx = 0;
  }
  idx = std::min(idx, values.size() - 1);
  return values[idx];
}

playout_t::playout_t() { set_config(playout_config_t{}); }

playout_t::playout_t(const playout_config_t &config_) { set_config(config_); }

void playout_t::set_config(const playout_config_t &config_) {
  this->config_ = config_;
  excess_samples_.set_window_ms(config_.sample_window_ms);
  latency_samples_.set_window_ms(config_.sample_window_ms);
  buffer_samples_.set_window_ms(config_.sample_window_ms);
  reset();
}

void playout_t::reset() {
  wire_initialized_ = false;
  wire_ext_ticks_ = 0;
  last_wire_low_ = 0;
  wire_anchor_ = local_time_t{};
  packet_base_ext_ticks_ = 0;
  packet_arrival_ = local_time_t{};
  packet_offset_observed_ = false;
  packet_offset_ = std::chrono::nanoseconds(0);
  offset_samples_.clear();
  excess_samples_.clear();
  latency_samples_.clear();
  buffer_samples_.clear();
  have_last_wire_ticks_ = false;
  last_wire_ticks_ = 0;
  have_last_arrival_ = false;
  last_arrival_ = local_time_t{};
  have_last_emitted_play_at_ = false;
  last_emitted_play_at_ = local_time_t{};
  have_last_emitted_wire_ = false;
  last_emitted_wire_ticks_ = 0;
  pending_deadlines_.clear();
  have_last_event_time_ = false;
  last_event_time_ = local_time_t{};
  current_offset_ms_ = 0.0;
  last_excess_ms_ = 0.0;
  max_late_ms_ = 0.0;
  events_timed_ = 0;
  events_immediate_ = 0;
  late_events_ = 0;
  dropped_events_ = 0;
  resizes_ = 0;
  resyncs_ = 0;

  if (config_.strategy == playout_strategy_e::fixed) {
    buffer_ms_ = config_.fixed_buffer_ms;
  } else if (config_.strategy == playout_strategy_e::adaptive_resync ||
             config_.strategy == playout_strategy_e::adaptive_slew ||
             config_.strategy == playout_strategy_e::adaptive_both) {
    buffer_ms_ = config_.adaptive_min_ms;
  } else {
    buffer_ms_ = 0.0;
  }
}

void playout_t::start_packet(local_time_t arrival, uint32_t rtp_timestamp) {
  packet_arrival_ = arrival;
  if (!wire_initialized_) {
    wire_initialized_ = true;
    wire_ext_ticks_ = int64_t(rtp_timestamp);
    last_wire_low_ = rtp_timestamp;
    // Anchor the sender clock to the first observed arrival so the offset
    // estimate and stats stay small on the shared monotonic clock.
    wire_anchor_ = arrival - rtp_ticks_to_duration(wire_ext_ticks_);
  } else {
    const int32_t delta = int32_t(rtp_timestamp - last_wire_low_);
    wire_ext_ticks_ += int64_t(delta);
    last_wire_low_ = rtp_timestamp;
  }
  packet_base_ext_ticks_ = wire_ext_ticks_;
  packet_offset_observed_ = false;
}

playout_t::timing_observation_t
playout_t::observe_timing(local_time_t arrival, int64_t wire_ext_ticks) {
  const local_time_t wire_local =
      wire_anchor_ + rtp_ticks_to_duration(wire_ext_ticks);
  const auto sample = std::chrono::duration_cast<std::chrono::nanoseconds>(
      arrival - wire_local);

  // Sliding-window minimum of (arrival - wire time). Network delay is never
  // negative, so the minimum is the best estimate of the sender->local offset.
  const auto cutoff = arrival - ms_to_duration(config_.offset_window_ms);
  while (!offset_samples_.empty() && offset_samples_.front().arrival < cutoff) {
    offset_samples_.pop_front();
  }
  while (!offset_samples_.empty() && offset_samples_.back().value >= sample) {
    offset_samples_.pop_back();
  }
  while (offset_samples_.size() >= rolling_samples_t::max_samples) {
    offset_samples_.pop_front();
  }
  offset_samples_.push_back({arrival, sample});
  const auto offset = offset_samples_.front().value;
  auto excess =
      std::chrono::duration_cast<std::chrono::nanoseconds>(sample - offset);
  if (excess.count() < 0) {
    excess = std::chrono::nanoseconds(0);
  }
  return {wire_local, offset, excess};
}

void playout_t::prune_pending(local_time_t now) {
  while (!pending_deadlines_.empty() && *pending_deadlines_.begin() <= now) {
    pending_deadlines_.erase(pending_deadlines_.begin());
  }
}

bool playout_t::has_outstanding(local_time_t now) {
  prune_pending(now);
  return !pending_deadlines_.empty();
}

size_t playout_t::pending_deadlines_count(local_time_t now) {
  prune_pending(now);
  return pending_deadlines_.size();
}

double playout_t::with_margin(double excess_ms) const {
  const double value = excess_ms * (1.0 + config_.adaptive_margin_pct / 100.0) +
                       config_.adaptive_margin_ms;
  return std::clamp(value, config_.adaptive_min_ms, config_.adaptive_max_ms);
}

double playout_t::current_target_ms() const {
  return with_margin(
      excess_samples_.percentile_ms(config_.adaptive_percentile));
}

double playout_t::clamp_buffer(double value) const {
  return std::clamp(value, config_.adaptive_min_ms, config_.adaptive_max_ms);
}

void playout_t::record_event(local_time_t arrival, local_time_t play_at) {
  buffer_samples_.add(arrival, buffer_ms_);
  const auto latency =
      std::chrono::duration_cast<std::chrono::nanoseconds>(play_at - arrival);
  latency_samples_.add(arrival, std::max(0.0, duration_to_ms(latency)));
}

playout_result_t playout_t::on_event(local_time_t arrival,
                                     uint32_t cumulative_delta_ticks,
                                     bool allow_drop, bool force_immediate) {
  const int64_t wire_ext =
      packet_base_ext_ticks_ + int64_t(cumulative_delta_ticks);
  // The offset min-filter is a packet-level observation: all commands in one
  // RTP packet share the same arrival, so only the first command (the packet's
  // earliest wire time) contributes a sample. Later in-packet delta times then
  // advance the deadline without pulling the offset estimate down.
  timing_observation_t observation;
  if (!packet_offset_observed_) {
    observation = observe_timing(arrival, wire_ext);
    packet_offset_ = observation.offset;
    packet_offset_observed_ = true;
  } else {
    observation.wire_local = wire_anchor_ + rtp_ticks_to_duration(wire_ext);
    observation.offset = packet_offset_;
    const auto sample = std::chrono::duration_cast<std::chrono::nanoseconds>(
        arrival - observation.wire_local);
    observation.excess = std::chrono::duration_cast<std::chrono::nanoseconds>(
        sample - observation.offset);
    if (observation.excess.count() < 0) {
      observation.excess = std::chrono::nanoseconds(0);
    }
  }

  last_event_time_ = arrival;
  have_last_event_time_ = true;
  current_offset_ms_ = duration_to_ms(observation.offset);
  last_excess_ms_ = duration_to_ms(observation.excess);
  excess_samples_.add(arrival, last_excess_ms_);

  // A multi-packet assembled SysEx bypasses queueing: emit it when the final
  // segment completes. It is still timestamped (at arrival) and counted.
  if (force_immediate) {
    events_immediate_++;
    record_event(arrival, arrival);
    return {false, false, arrival};
  }

  if (config_.strategy == playout_strategy_e::none) {
    events_immediate_++;
    if (!have_last_emitted_play_at_ || arrival > last_emitted_play_at_) {
      last_emitted_play_at_ = arrival;
      have_last_emitted_play_at_ = true;
    }
    if (!have_last_emitted_wire_ || wire_ext > last_emitted_wire_ticks_) {
      last_emitted_wire_ticks_ = wire_ext;
      have_last_emitted_wire_ = true;
    }
    if (!have_last_wire_ticks_ || wire_ext > last_wire_ticks_) {
      last_wire_ticks_ = wire_ext;
      have_last_wire_ticks_ = true;
    }
    last_arrival_ = arrival;
    have_last_arrival_ = true;
    record_event(arrival, arrival);
    return {false, false, arrival};
  }

  const bool first_sender = !have_last_wire_ticks_;
  double gap_ms = 0.0;
  if (!first_sender && wire_ext > last_wire_ticks_) {
    gap_ms = double(wire_ext - last_wire_ticks_) * 0.1;
  }
  if (!have_last_wire_ticks_ || wire_ext > last_wire_ticks_) {
    last_wire_ticks_ = wire_ext;
    have_last_wire_ticks_ = true;
  }

  prune_pending(arrival);
  const bool at_resync = first_sender || (gap_ms >= config_.resync_gap_ms &&
                                          pending_deadlines_.empty());

  const double target = current_target_ms();
  const double need = with_margin(last_excess_ms_);

  auto snap_at_resync = [&]() {
    resyncs_++;
    const double wanted = std::max(target, need);
    if (std::fabs(wanted - buffer_ms_) > 1.0e-9) {
      buffer_ms_ = clamp_buffer(wanted);
      resizes_++;
    }
  };
  auto slew_toward_target = [&]() {
    double dt_ms = 0.0;
    if (have_last_arrival_) {
      const auto dt = std::chrono::duration_cast<std::chrono::nanoseconds>(
          arrival - last_arrival_);
      dt_ms = std::max(0.0, duration_to_ms(dt));
    }
    const double max_step = config_.slew_ms_per_s * dt_ms / 1000.0;
    if (max_step > 0.0) {
      const double delta = std::clamp(target - buffer_ms_, -max_step, max_step);
      if (std::fabs(delta) > 1.0e-6) {
        buffer_ms_ = clamp_buffer(buffer_ms_ + delta);
        resizes_++;
      }
    }
  };

  switch (config_.strategy) {
  case playout_strategy_e::fixed:
    buffer_ms_ = config_.fixed_buffer_ms;
    break;
  case playout_strategy_e::adaptive_resync:
    if (at_resync) {
      snap_at_resync();
    }
    break;
  case playout_strategy_e::adaptive_slew:
    if (at_resync) {
      resyncs_++;
    }
    slew_toward_target();
    break;
  case playout_strategy_e::adaptive_both:
    if (at_resync) {
      snap_at_resync();
    } else {
      slew_toward_target();
    }
    break;
  case playout_strategy_e::none:
    break;
  }

  last_arrival_ = arrival;
  have_last_arrival_ = true;

  const local_time_t candidate =
      observation.wire_local + observation.offset + ms_to_duration(buffer_ms_);

  const bool past = candidate < arrival;
  const bool old =
      have_last_emitted_wire_ && wire_ext < last_emitted_wire_ticks_;
  const bool late = past || old;

  local_time_t play_at = candidate;
  if (late) {
    const double late_by_ms =
        past
            ? std::max(0.0,
                       duration_to_ms(
                           std::chrono::duration_cast<std::chrono::nanoseconds>(
                               arrival - candidate)))
            : 0.0;
    late_events_++;
    max_late_ms_ = std::max(max_late_ms_, late_by_ms);

    if (config_.late_drop && allow_drop) {
      dropped_events_++;
      events_timed_++;
      record_event(arrival, arrival);
      return {true, true, arrival};
    }

    play_at = arrival;
    if (config_.strategy == playout_strategy_e::adaptive_resync ||
        config_.strategy == playout_strategy_e::adaptive_slew ||
        config_.strategy == playout_strategy_e::adaptive_both) {
      const double wanted = clamp_buffer(
          std::max({buffer_ms_ + late_by_ms + config_.adaptive_margin_ms,
                    target, need}));
      if (std::fabs(wanted - buffer_ms_) > 1.0e-9) {
        buffer_ms_ = wanted;
        resizes_++;
      }
    }
  }

  // Per-stream monotonicity: never hand a sink a deadline earlier than one
  // already dispatched for this stream.
  bool monotonic_clamp = false;
  if (have_last_emitted_play_at_ && play_at < last_emitted_play_at_) {
    play_at = last_emitted_play_at_;
    monotonic_clamp = true;
  }
  last_emitted_play_at_ = play_at;
  have_last_emitted_play_at_ = true;
  if (!have_last_emitted_wire_ || wire_ext > last_emitted_wire_ticks_) {
    last_emitted_wire_ticks_ = wire_ext;
    have_last_emitted_wire_ = true;
  }

  if (pending_deadlines_.size() < max_pending_deadlines) {
    pending_deadlines_.insert(play_at);
  }
  events_timed_++;
  record_event(arrival, play_at);
  return {false, late, play_at, monotonic_clamp};
}

playout_stats_t playout_t::stats() {
  if (have_last_event_time_) {
    excess_samples_.prune(last_event_time_);
    latency_samples_.prune(last_event_time_);
    buffer_samples_.prune(last_event_time_);
  }
  playout_stats_t stats;
  stats.offset_ms = current_offset_ms_;
  stats.buffer_ms = buffer_ms_;
  stats.excess_delay_ms = last_excess_ms_;
  stats.excess_delay_p95_ms = excess_samples_.percentile_ms(0.95);
  stats.excess_delay_p99_ms = excess_samples_.percentile_ms(0.99);
  stats.buffer_p95_ms = buffer_samples_.percentile_ms(0.95);
  stats.buffer_p99_ms = buffer_samples_.percentile_ms(0.99);
  stats.playout_latency_p95_ms = latency_samples_.percentile_ms(0.95);
  stats.playout_latency_p99_ms = latency_samples_.percentile_ms(0.99);
  stats.late_events = late_events_;
  const auto total = events_timed_ + events_immediate_;
  stats.late_pct = total ? (100.0 * double(late_events_) / double(total)) : 0.0;
  stats.max_late_ms = max_late_ms_;
  stats.dropped_events = dropped_events_;
  stats.resizes = resizes_;
  stats.resyncs = resyncs_;
  stats.events_timed = events_timed_;
  stats.events_immediate = events_immediate_;
  return stats;
}

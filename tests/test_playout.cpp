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

// Bounded-latency playout receiver core: wire-timestamp extension, min-offset
// estimate, fixed/adaptive buffers, late policy, per-stream monotonicity and
// statistics.

#include "./test_case.hpp"
#include <cmath>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/playout.hpp>

using namespace rtpmidid;

using ms_t = std::chrono::milliseconds;

static local_time_t at_ms(double ms) {
  return local_time_t{} +
         std::chrono::nanoseconds(int64_t(std::llround(ms * 1.0e6)));
}

static double ms_between(local_time_t a, local_time_t b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

static void assert_near(double got, double expected, double tolerance = 0.01) {
  if (std::fabs(got - expected) > tolerance) {
    ERROR("assert_near failed: got {} expected {}", got, expected);
    throw test_exception(__FILE__, __LINE__, "assert_near failed");
  }
}

/// Wire timestamps wrap every ~4.97 days and must be extended with signed
/// 32-bit differences, never raw comparisons.
void test_wire_timestamp_wrap_and_offset() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 100.0;
  playout_t playout(cfg);

  const auto base = at_ms(1000.0);
  const uint32_t ts0 = 0xFFFFFF00;
  const uint32_t ts1 = 0x00000100; // 512 ticks = 51.2 ms later

  playout.start_packet(base, ts0);
  auto r0 = playout.on_event(base, 0);
  assert_near(ms_between(base, r0.play_at), 100.0);

  const auto arrival1 = base + std::chrono::nanoseconds(int64_t(51.2 * 1e6));
  playout.start_packet(arrival1, ts1);
  auto r1 = playout.on_event(arrival1, 0);
  assert_near(ms_between(arrival1, r1.play_at), 100.0);
  assert_near(ms_between(r0.play_at, r1.play_at), 51.2);

  // An out-of-order older packet still maps to the right extended timestamp
  // and is coalesced at the already-dispatched pending deadline.
  const auto arrival_old = base + ms_t(40);
  const uint32_t ts_old = 0xFFFFFF80; // between ts0 and ts1
  playout.start_packet(arrival_old, ts_old);
  auto rold = playout.on_event(arrival_old, 0);
  ASSERT_TRUE(rold.play_at == r1.play_at);

  auto stats = playout.stats();
  ASSERT_EQUAL(stats.late_events, 1);
}

/// Fixed buffer: jitter and excess delay do not change the spacing between
/// non-late events; the buffer is on top of the min-offset estimate.
void test_fixed_buffer_preserves_spacing() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 200.0;
  playout_t playout(cfg);

  const auto base = at_ms(500.0);
  struct ev_t {
    double send_ms;
    double delay_ms;
  };
  // Arrival order preserved (delays are smaller than the 125 ms spacing) and
  // the first event has the minimum delay so offset min does not move.
  const ev_t events[] = {
      {0.0, 5.0},
      {125.0, 30.0},
      {250.0, 5.0},
      {375.0, 20.0},
  };

  std::vector<local_time_t> plays;
  for (const auto &ev : events) {
    const auto arrival = base + std::chrono::nanoseconds(
                                    int64_t((ev.send_ms + ev.delay_ms) * 1e6));
    const uint32_t ts = uint32_t(int64_t(ev.send_ms * 10.0));
    playout.start_packet(arrival, ts);
    auto result = playout.on_event(arrival, 0);
    ASSERT_FALSE(result.drop);
    plays.push_back(result.play_at);
  }

  ASSERT_EQUAL(plays.size(), 4u);
  for (size_t i = 1; i < plays.size(); i++) {
    assert_near(ms_between(plays[i - 1], plays[i]), 125.0);
  }
  ASSERT_EQUAL(playout.stats().late_events, 0u);
}

/// Late event: plays immediately (arrival), increments the counter and records
/// the lateness.
void test_late_event_plays_now_and_counts() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 50.0;
  playout_t playout(cfg);

  const auto base = at_ms(100.0);
  playout.start_packet(base + ms_t(5), 0);
  auto r0 = playout.on_event(base + ms_t(5), 0);
  assert_near(ms_between(base, r0.play_at), 55.0);

  // Sent 125 ms later, arrives 175 ms late: candidate was 5+125+50=180 ms.
  const auto arrival1 = base + ms_t(300);
  playout.start_packet(arrival1, 1250);
  auto r1 = playout.on_event(arrival1, 0);
  ASSERT_FALSE(r1.drop);
  ASSERT_TRUE(r1.late);
  ASSERT_TRUE(r1.play_at == arrival1);

  auto stats = playout.stats();
  ASSERT_EQUAL(stats.late_events, 1u);
  assert_near(stats.max_late_ms, 120.0);
}

/// Adaptive-resync: the target can rise during a phrase, but the buffer only
/// changes at a silence with no outstanding future deadline.
void test_adaptive_resync_only_at_silence() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::adaptive_resync;
  cfg.adaptive_min_ms = 50.0;
  cfg.adaptive_max_ms = 1500.0;
  cfg.adaptive_percentile = 0.92;
  cfg.adaptive_margin_pct = 10.0;
  cfg.resync_gap_ms = 400.0;
  playout_t playout(cfg);

  const auto base = at_ms(200.0);
  auto send_event = [&](double send_ms, double delay_ms) {
    const auto arrival =
        base + std::chrono::nanoseconds(int64_t((send_ms + delay_ms) * 1e6));
    const uint32_t ts = uint32_t(int64_t(send_ms * 10.0));
    playout.start_packet(arrival, ts);
    return playout.on_event(arrival, 0);
  };

  auto r0 = send_event(0.0, 0.0);
  assert_near(ms_between(base, r0.play_at), 50.0);
  ASSERT_EQUAL(playout.buffer_ms(), 50.0);

  send_event(125.0, 48.0);
  send_event(250.0, 48.0);
  // 48 ms excess -> target 52.8 ms, but no resync inside the phrase.
  assert_near(playout.buffer_ms(), 50.0);
  ASSERT_EQUAL(playout.stats().resizes, 0u);

  // Silence > 400 ms and the previous deadlines have passed: resync snaps.
  send_event(800.0, 48.0);
  assert_near(playout.buffer_ms(), 52.8);
  auto stats = playout.stats();
  ASSERT_EQUAL(stats.resizes, 1u);
  ASSERT_EQUAL(stats.resyncs, 2u); // first event + after the silence
}

/// Adaptive-slew changes the buffer gradually, bounded by slewMsPerSec.
void test_adaptive_slew_is_rate_limited() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::adaptive_slew;
  cfg.adaptive_min_ms = 50.0;
  cfg.adaptive_max_ms = 1500.0;
  cfg.adaptive_percentile = 0.92;
  cfg.adaptive_margin_pct = 10.0;
  cfg.slew_ms_per_s = 10.0;
  playout_t playout(cfg);

  const auto base = at_ms(300.0);
  auto send_event = [&](double send_ms, double delay_ms) {
    const auto arrival =
        base + std::chrono::nanoseconds(int64_t((send_ms + delay_ms) * 1e6));
    const uint32_t ts = uint32_t(int64_t(send_ms * 10.0));
    playout.start_packet(arrival, ts);
    return playout.on_event(arrival, 0);
  };

  send_event(0.0, 0.0);
  ASSERT_EQUAL(playout.buffer_ms(), 50.0);

  // dt = 173 ms, max step = 10 * 0.173 = 1.73 ms.
  send_event(125.0, 48.0);
  assert_near(playout.buffer_ms(), 51.73, 0.02);
  ASSERT_GT(playout.stats().resizes, 0u);

  // Next event only moves by at most 1.25 ms and never overshoots 52.8 ms.
  send_event(250.0, 48.0);
  ASSERT_LTE(playout.buffer_ms(), 52.8 + 0.01);
  ASSERT_GT(playout.buffer_ms(), 51.73);
}

/// Per-stream monotonicity: an out-of-order event older than the emitted
/// frontier is clamped to the already-dispatched deadline instead of jumping
/// ahead of it.
void test_per_stream_monotonic_clamp() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 1000.0;
  playout_t playout(cfg);

  const auto base = at_ms(400.0);
  playout.start_packet(base, 0);
  auto r0 = playout.on_event(base, 0);

  const auto arrival1 = base + ms_t(210);
  playout.start_packet(arrival1, 2000); // 200 ms after send 0
  auto r1 = playout.on_event(arrival1, 0);
  assert_near(ms_between(r0.play_at, r1.play_at), 200.0);

  // Timestamp 100 ms arrives later than the 200 ms packet.
  const auto arrival2 = base + ms_t(250);
  playout.start_packet(arrival2, 1000);
  auto r2 = playout.on_event(arrival2, 0);
  ASSERT_TRUE(r2.play_at == r1.play_at);
  ASSERT_TRUE(r2.monotonic_clamp);
  ASSERT_EQUAL(playout.stats().late_events, 1u);
}

/// Strategy none: play at arrival, still timestamped and measured.
void test_none_strategy_is_immediate_but_measured() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::none;
  playout_t playout(cfg);

  const auto base = at_ms(700.0);
  playout.start_packet(base, 0);
  auto r0 = playout.on_event(base, 0);
  ASSERT_TRUE(r0.play_at == base);
  ASSERT_FALSE(r0.drop);

  // 20 ms excess delay is still observed.
  const auto arrival1 = base + ms_t(120);
  playout.start_packet(arrival1, 1000); // send time 100 ms
  auto r1 = playout.on_event(arrival1, 0);
  ASSERT_TRUE(r1.play_at == arrival1);

  auto stats = playout.stats();
  ASSERT_EQUAL(stats.events_immediate, 2u);
  ASSERT_EQUAL(stats.events_timed, 0u);
  assert_near(stats.excess_delay_ms, 20.0);
}

/// Late policy drop: allowed events are dropped, while must-play events
/// (NoteOff etc. passed as allow_drop=false) still play.
void test_late_drop_respects_allow_drop() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 50.0;
  cfg.late_drop = true;
  playout_t playout(cfg);

  const auto base = at_ms(800.0);
  playout.start_packet(base, 0);
  playout.on_event(base, 0);

  const auto arrival1 = base + ms_t(300);
  playout.start_packet(arrival1, 1250);
  auto dropped = playout.on_event(arrival1, 0, true);
  ASSERT_TRUE(dropped.drop);

  const auto arrival2 = base + ms_t(400);
  playout.start_packet(arrival2, 2500);
  auto kept = playout.on_event(arrival2, 0, false);
  ASSERT_FALSE(kept.drop);
  ASSERT_TRUE(kept.play_at == arrival2);

  auto stats = playout.stats();
  ASSERT_EQUAL(stats.late_events, 2u);
  ASSERT_EQUAL(stats.dropped_events, 1u);
}

/// Percentiles use the sliding window and nearest-rank definition.
void test_stats_percentiles() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 1000.0;
  cfg.sample_window_ms = 10000.0;
  playout_t playout(cfg);

  const auto base = at_ms(900.0);
  const double delays[] = {0.0, 10.0, 20.0, 30.0, 40.0};
  for (int i = 0; i < 5; i++) {
    const auto arrival =
        base + std::chrono::nanoseconds(int64_t((i * 100.0 + delays[i]) * 1e6));
    playout.start_packet(arrival, uint32_t(i * 1000));
    playout.on_event(arrival, 0);
  }

  auto stats = playout.stats();
  ASSERT_EQUAL(stats.late_events, 0u);
  assert_near(stats.excess_delay_ms, 40.0);
  assert_near(stats.excess_delay_p95_ms, 40.0);
  assert_near(stats.excess_delay_p99_ms, 40.0);
  assert_near(stats.buffer_ms, 1000.0);
  assert_near(stats.buffer_p95_ms, 1000.0);
  assert_near(stats.buffer_p99_ms, 1000.0);
  assert_near(stats.playout_latency_p95_ms, 1000.0);
  assert_near(stats.playout_latency_p99_ms, 1000.0);
}

/// The offset min-filter forgets old samples after offsetWindowMs.
void test_offset_window_expiry() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 100.0;
  cfg.offset_window_ms = 1000.0;
  playout_t playout(cfg);

  const auto base = at_ms(1000.0);
  playout.start_packet(base, 0);
  playout.on_event(base, 0); // anchor sample 0 at t=1000

  // Wire time 200 ms, arrives 90 ms early relative to the anchor estimate:
  // offset becomes -90 ms.
  const auto arrival1 = base + ms_t(110);
  playout.start_packet(arrival1, 2000); // 200 ms after timestamp 0
  auto r1 = playout.on_event(arrival1, 0);
  assert_near(ms_between(base, r1.play_at), 210.0);

  // Much later, the old minimum leaves the 1 s window.
  const auto arrival2 = base + ms_t(2000);
  playout.start_packet(arrival2, 4000); // wire time 400 ms
  auto r2 = playout.on_event(arrival2, 0);
  assert_near(ms_between(base, r2.play_at), 2100.0);
  assert_near(playout.stats().offset_ms, 1600.0);
}

/// Shared local monotonic clock and exact 0.1 ms tick conversion.
void test_shared_local_clock_and_ticks() {
  const auto a = now_local();
  const auto b = now_local();
  ASSERT_TRUE(b >= a);
  ASSERT_TRUE(b - a < std::chrono::seconds(1));
  ASSERT_EQUAL(duration_to_rtp_ticks(std::chrono::milliseconds(100)), 1000);
  ASSERT_EQUAL(rtp_ticks_to_duration(1000),
               std::chrono::nanoseconds(std::chrono::milliseconds(100)));
}

/// Combined adaptive-both: snap to target at resync silences, slew between
/// them (unlike adaptive-resync, which holds the buffer inside a phrase).
void test_adaptive_both_snaps_at_silence_and_slews_between() {
  playout_config_t cfg;
  cfg.strategy = playout_strategy_e::adaptive_both;
  cfg.adaptive_min_ms = 50.0;
  cfg.adaptive_max_ms = 1500.0;
  cfg.adaptive_percentile = 0.92;
  cfg.adaptive_margin_pct = 10.0;
  cfg.resync_gap_ms = 400.0;
  cfg.slew_ms_per_s = 0.1; // tiny, so a slew step is clearly distinguishable
  playout_t playout(cfg);

  const auto base = at_ms(250.0);
  auto send_event = [&](double send_ms, double delay_ms) {
    const auto arrival =
        base + std::chrono::nanoseconds(int64_t((send_ms + delay_ms) * 1e6));
    const uint32_t ts = uint32_t(int64_t(send_ms * 10.0));
    playout.start_packet(arrival, ts);
    return playout.on_event(arrival, 0);
  };

  // First event is a resync: target is adaptiveMinMs 50.
  send_event(0.0, 0.0);
  assert_near(playout.buffer_ms(), 50.0);
  ASSERT_EQUAL(playout.stats().resyncs, 1u);

  // Inside the phrase the target is 52.8 ms (48 ms excess + 10 %), but the
  // buffer only slews by 0.1 ms/s * 0.173 s = 0.0173 ms.
  send_event(125.0, 48.0);
  assert_near(playout.buffer_ms(), 50.02, 0.01);
  ASSERT_LT(playout.buffer_ms(), 51.0);
  auto stats = playout.stats();
  ASSERT_EQUAL(stats.resyncs, 1u);
  ASSERT_GTE(stats.resizes, 1u);

  // After a silence with no outstanding deadline the buffer snaps to target.
  send_event(800.0, 48.0);
  assert_near(playout.buffer_ms(), 52.8);
  stats = playout.stats();
  ASSERT_EQUAL(stats.resyncs, 2u);
  ASSERT_EQUAL(stats.late_events, 0u);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_shared_local_clock_and_ticks),
      TEST(test_wire_timestamp_wrap_and_offset),
      TEST(test_fixed_buffer_preserves_spacing),
      TEST(test_late_event_plays_now_and_counts),
      TEST(test_adaptive_resync_only_at_silence),
      TEST(test_adaptive_slew_is_rate_limited),
      TEST(test_adaptive_both_snaps_at_silence_and_slews_between),
      TEST(test_per_stream_monotonic_clamp),
      TEST(test_none_strategy_is_immediate_but_measured),
      TEST(test_late_drop_respects_allow_drop),
      TEST(test_stats_percentiles),
      TEST(test_offset_window_expiry),
  };

  testcase.run(argc, argv);
  return testcase.exit_code();
}

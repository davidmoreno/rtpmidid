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
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rtpmididns {

/// Shared RTP/playout/peer status wire models. These types cross peer, router,
/// device-listing and web boundaries, so they live in one small header rather
/// than in any single owner module.

/// [[json/wo]]
struct latency_ms_t {
  double last = 0.0;
  double average = 0.0;
  double stddev = 0.0;
};

/// [[json/wo]]
struct playout_status_t {
  std::optional<std::string> strategy;
  std::optional<double> offset_ms;
  std::optional<double> buffer_ms;
  std::optional<double> excess_delay_ms;
  std::optional<double> excess_delay_p95_ms;
  std::optional<double> excess_delay_p99_ms;
  std::optional<double> buffer_p95_ms;
  std::optional<double> buffer_p99_ms;
  std::optional<double> playout_latency_p95_ms;
  std::optional<double> playout_latency_p99_ms;
  std::optional<uint64_t> late_events;
  std::optional<double> late_pct;
  std::optional<double> max_late_ms;
  std::optional<uint64_t> dropped_events;
  std::optional<uint64_t> resizes;
  std::optional<uint64_t> resyncs;
  std::optional<uint64_t> events_timed;
  std::optional<uint64_t> events_immediate;
  std::optional<uint64_t> executed_events;
  std::optional<uint64_t> missed_deadlines;
  std::optional<double> max_missed_ms;
  std::optional<double> execute_lateness_p95_ms;
  std::optional<double> execute_lateness_p99_ms;
  std::optional<double> max_execute_lateness_ms;
  std::optional<uint64_t> schedule_failures;
  std::optional<uint64_t> pool_failures;
  std::optional<uint64_t> fallback_to_direct;
  std::optional<int> queue;
  std::optional<double> internal_lateness_p95_ms;
  std::optional<double> internal_lateness_p99_ms;
  std::optional<double> max_internal_overhead_ms;
  std::optional<int> queue_depth;
  std::optional<int> retry_backlog;
  std::optional<uint64_t> late_writes;
};

/// [[json/wo]]
struct rtp_output_status_t {
  uint64_t forwarded_events = 0;
  uint64_t monotonic_clamps = 0;
  double max_forwarded_delay_ms = 0.0;
};

/// [[json/wo]]
struct rtp_input_status_t {
  uint64_t received_events = 0;
  uint64_t monotonic_clamps = 0;
  double max_playout_delay_ms = 0.0;
};

/// [[json/wo]]
struct journal_status_t {
  bool enabled = false;
  uint32_t journals_received = 0;
  uint32_t journals_sent = 0;
  uint32_t losses = 0;
  uint32_t out_of_order = 0;
  uint32_t malformed = 0;
  uint32_t notes_repaired_on = 0;
  uint32_t notes_repaired_off = 0;
  uint32_t notes_skipped = 0;
  uint32_t notes_unknown = 0;
  uint32_t notes_silenced = 0;
  uint32_t controllers_repaired = 0;
  uint32_t pitch_bends_repaired = 0;
  uint32_t program_changes_repaired = 0;
  uint32_t guard_packets = 0;
  uint32_t feedback_sent = 0;
  uint32_t feedback_received = 0;
};

/// [[json/wo]]
struct peer_local_t {
  uint16_t sequence_number = 0;
  uint16_t sequence_number_ack = 0;
  std::string name;
  uint32_t ssrc = 0;
  int port = 0;
  std::string hostname;
};

/// [[json/wo]]
struct peer_remote_t {
  std::string name;
  uint16_t sequence_number = 0;
  uint32_t ssrc = 0;
  int port = 0;
  std::string hostname;
};

/// [[json/wo]]
struct rtp_peer_detail_t {
  latency_ms_t latency_ms;
  std::string status;
  playout_status_t playout;
  rtp_output_status_t rtp_output;
  rtp_input_status_t rtp_input;
  journal_status_t journal;
  peer_local_t local;
  peer_remote_t remote;
};

/// [[json/wo]]
struct peer_stats_t {
  int recv = 0;
  int sent = 0;
};

/// [[json/wo]]
struct listener_endpoint_t {
  std::string hostname;
  std::string port;
};

/// [[json/wo]]
struct alsa_connection_t {
  std::string alsa;
  uint32_t local = 0;
};

/// [[json/wo]]
struct rtp_listening_t {
  std::string name;
  int control_port = 0;
  int midi_port = 0;
};

/// [[json/wo]]
struct peer_status_t {
  std::optional<std::string> name;
  std::optional<rtp_peer_detail_t> peer;
  std::optional<std::vector<rtp_peer_detail_t>> peers;
  std::optional<std::string> device;
  std::optional<std::string> status;
  std::optional<std::vector<listener_endpoint_t>> endpoints;
  std::optional<int> connection_count;
  std::optional<playout_status_t> playout;
  std::optional<rtp_listening_t> listening;
  std::optional<std::vector<alsa_connection_t>> connections;
  std::optional<int> port;
  std::optional<std::string> error;
  std::optional<uint32_t> id;
  std::optional<std::vector<uint32_t>> send_to;
  std::optional<peer_stats_t> stats;
  std::optional<std::string> type;
  std::optional<uint32_t> peer_id;
  std::optional<std::string> peer_type;
  std::optional<std::string> owner_name;
  std::optional<latency_ms_t> latency_ms;
  std::optional<rtp_output_status_t> rtp_output;
  std::optional<rtp_input_status_t> rtp_input;
  std::optional<journal_status_t> journal;
  std::optional<peer_local_t> local;
  std::optional<peer_remote_t> remote;
};

} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "peer_status_models_json.hpp"

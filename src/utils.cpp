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

#include "utils.hpp"
#include "rtpmidid/rtppeer.hpp"

namespace rtpmididns {
rtp_peer_detail_t peer_status(rtpmidid::rtppeer_t &peer) {
  auto stats = peer.stats.average_and_stddev();
  auto playout = peer.playout_stats();
  const auto &journal = peer.recovery_journal.stats;
  rtp_peer_detail_t out;
  out.latency_ms = {
      peer.latency / 10.0,
      stats.average.count() / 1000.0,
      stats.stddev.count() / 1000.0,
  };
  out.status = std::to_string(peer.status);
  playout_status_t &p = out.playout;
  p.strategy = rtpmidid::to_string(peer.playout_config.strategy);
  p.offset_ms = playout.offset_ms;
  p.buffer_ms = playout.buffer_ms;
  p.excess_delay_ms = playout.excess_delay_ms;
  p.excess_delay_p95_ms = playout.excess_delay_p95_ms;
  p.excess_delay_p99_ms = playout.excess_delay_p99_ms;
  p.buffer_p95_ms = playout.buffer_p95_ms;
  p.buffer_p99_ms = playout.buffer_p99_ms;
  p.playout_latency_p95_ms = playout.playout_latency_p95_ms;
  p.playout_latency_p99_ms = playout.playout_latency_p99_ms;
  p.late_events = playout.late_events;
  p.late_pct = playout.late_pct;
  p.max_late_ms = playout.max_late_ms;
  p.dropped_events = playout.dropped_events;
  p.resizes = playout.resizes;
  p.resyncs = playout.resyncs;
  p.events_timed = playout.events_timed;
  p.events_immediate = playout.events_immediate;
  out.rtp_output = {
      peer.out_stats.forwarded_events,
      peer.out_stats.monotonic_clamps,
      peer.out_stats.max_forwarded_delay_ms,
  };
  out.rtp_input = {
      peer.in_stats.received_events,
      peer.in_stats.monotonic_clamps,
      peer.in_stats.max_playout_delay_ms,
  };
  journal_status_t &j = out.journal;
  j.enabled = peer.recovery_journal.enabled;
  j.journals_received = journal.journals_received;
  j.journals_sent = journal.journals_sent;
  j.losses = journal.losses;
  j.out_of_order = journal.out_of_order;
  j.malformed = journal.malformed;
  j.notes_repaired_on = journal.notes_repaired_on;
  j.notes_repaired_off = journal.notes_repaired_off;
  j.notes_skipped = journal.notes_skipped;
  j.notes_unknown = journal.notes_unknown;
  j.notes_silenced = journal.notes_silenced;
  j.controllers_repaired = journal.controllers_repaired;
  j.pitch_bends_repaired = journal.pitch_bends_repaired;
  j.program_changes_repaired = journal.program_changes_repaired;
  j.guard_packets = journal.guard_packets;
  j.feedback_sent = journal.feedback_sent;
  j.feedback_received = journal.feedback_received;
  out.local = {
      peer.seq_nr,     peer.seq_nr_ack,           peer.local_name,
      peer.local_ssrc, peer.local_address.port(), peer.local_address.hostname(),
  };
  out.remote = {
      peer.remote_name,
      peer.remote_seq_nr,
      peer.remote_ssrc,
      peer.remote_address.port(),
      peer.remote_address.hostname(),
  };
  return out;
}
} // namespace rtpmididns

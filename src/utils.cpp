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
#include "json.hpp"
#include "rtpmidid/rtppeer.hpp"

namespace rtpmididns {
json_t peer_status(rtpmidid::rtppeer_t &peer) {
  auto stats = peer.stats.average_and_stddev();
  auto playout = peer.playout_stats();
  const auto &journal = peer.recovery_journal.stats;
  return json_t{
      //
      {"latency_ms",
       {
           {"last", peer.latency / 10.0},
           {"average", stats.average.count() / 1000.0},
           {"stddev", stats.stddev.count() / 1000.0},
       }},
      {"status", std::to_string(peer.status)},
      {"playout",
       {
           {"strategy", rtpmidid::to_string(peer.playout_config.strategy)},
           {"offset_ms", playout.offset_ms},
           {"buffer_ms", playout.buffer_ms},
           {"excess_delay_ms", playout.excess_delay_ms},
           {"excess_delay_p95_ms", playout.excess_delay_p95_ms},
           {"excess_delay_p99_ms", playout.excess_delay_p99_ms},
           {"buffer_p95_ms", playout.buffer_p95_ms},
           {"buffer_p99_ms", playout.buffer_p99_ms},
           {"playout_latency_p95_ms", playout.playout_latency_p95_ms},
           {"playout_latency_p99_ms", playout.playout_latency_p99_ms},
           {"late_events", playout.late_events},
           {"late_pct", playout.late_pct},
           {"max_late_ms", playout.max_late_ms},
           {"dropped_events", playout.dropped_events},
           {"resizes", playout.resizes},
           {"resyncs", playout.resyncs},
           {"events_timed", playout.events_timed},
           {"events_immediate", playout.events_immediate},
       }},
      {"rtp_output",
       {
           {"forwarded_events", peer.out_stats.forwarded_events},
           {"monotonic_clamps", peer.out_stats.monotonic_clamps},
           {"max_forwarded_delay_ms", peer.out_stats.max_forwarded_delay_ms},
       }},
      {"journal",
       {
           {"enabled", peer.recovery_journal.enabled},
           {"journals_received", journal.journals_received},
           {"journals_sent", journal.journals_sent},
           {"losses", journal.losses},
           {"out_of_order", journal.out_of_order},
           {"malformed", journal.malformed},
           {"notes_repaired_on", journal.notes_repaired_on},
           {"notes_repaired_off", journal.notes_repaired_off},
           {"notes_skipped", journal.notes_skipped},
           {"notes_unknown", journal.notes_unknown},
           {"notes_silenced", journal.notes_silenced},
           {"controllers_repaired", journal.controllers_repaired},
           {"pitch_bends_repaired", journal.pitch_bends_repaired},
           {"program_changes_repaired", journal.program_changes_repaired},
           {"guard_packets", journal.guard_packets},
           {"feedback_sent", journal.feedback_sent},
           {"feedback_received", journal.feedback_received},
       }},
      {"local",
       {
           {"sequence_number", peer.seq_nr},            //
           {"sequence_number_ack", peer.seq_nr_ack},    //
           {"name", peer.local_name},                   //
           {"ssrc", peer.local_ssrc},                   //
           {"port", peer.local_address.port()},         //
           {"hostname", peer.local_address.hostname()}, //
       }},                                              //
      {
          "remote",
          {
              //
              {"name", peer.remote_name},                   //
              {"sequence_number", peer.remote_seq_nr},      //
              {"ssrc", peer.remote_ssrc},                   //
              {"port", peer.remote_address.port()},         //
              {"hostname", peer.remote_address.hostname()}, //
          } //
      }
      //
  };
}
} // namespace rtpmididns
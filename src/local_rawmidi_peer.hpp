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

#include "midi_normalizer.hpp"
#include "midipeer.hpp"
#include "rtpmidid/playout.hpp"
#include "rtpmidid/poller.hpp"
#include "rtpmidid/utils.hpp"
#include <chrono>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace rtpmididns {
/**
 * @short ALSA port that just receives data and send to another midipeer_t
 */
class local_rawmidi_peer_t : public midipeer_t {
  NON_COPYABLE_NOR_MOVABLE(local_rawmidi_peer_t);

public:
  std::string device;
  std::string name;
  int fd = -1;
  rtpmidid::poller_t::listener_t fd_listener;
  midi_normalizer_t midi_normalizer;
  int connection_count = 0;
  std::array<uint8_t, 1024> buffer;
  /// Octets the device did not take yet. A raw MIDI port drains at its own
  /// speed (a DIN port sends 3125 octets per second) and the fd is
  /// non-blocking, so a long SysEx needs several writes.
  std::vector<uint8_t> write_buffer;
  size_t write_position = 0;
  rtpmidid::poller_t::timer_t write_timer;

  /// Timed queue for future events, ordered by (play_at, insertion sequence).
  std::multimap<std::pair<rtpmidid::local_time_t, uint64_t>,
                std::vector<uint8_t>>
      timed_queue;
  uint64_t next_timed_sequence = 0;
  rtpmidid::poller_t::timer_t queue_timer;

  double deadline_tolerance_ms = 1.0;
  rtpmidid::rolling_samples_t execute_lateness_samples{10000.0};
  rtpmidid::rolling_samples_t internal_lateness_samples{10000.0};
  uint64_t executed_events = 0;
  uint64_t missed_deadlines = 0;
  uint64_t late_writes = 0;
  double max_execute_lateness_ms = 0.0;
  double max_missed_ms = 0.0;
  double max_internal_overhead_ms = 0.0;

  local_rawmidi_peer_t(const std::string &name, const std::string &device);
  ~local_rawmidi_peer_t() override;

  void read_midi();
  void open();
  void close();

  peer_status_t status() override;
  void send_midi(midipeer_id_t from, const mididata_t &) override;
  /// Write as much of write_buffer as the device takes, and retry later for the
  /// rest.
  void write_pending();
  /// Execute all queued events whose deadline has passed.
  void process_due(rtpmidid::local_time_t now);
  void arm_queue_timer();
  void on_queue_timer();
  void record_execution(rtpmidid::local_time_t now,
                        rtpmidid::local_time_t play_at, bool immediate);
  void event(midipeer_event_e event, midipeer_id_t from) override;
  void connected(midipeer_id_t peer_id);
  void disconnected(midipeer_id_t peer_id);
  const char *get_type() const override { return "local_rawmidi_peer_t"; }
};
} // namespace rtpmididns

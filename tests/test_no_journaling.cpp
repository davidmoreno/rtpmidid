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

// Built only when the library is configured with
// -DLIBRTPMIDID_ENABLE_JOURNALING=OFF. Checks that journaling is really
// compiled out: no J bit, no journal bytes, no repairs, no timers.

#include "../tests/test_utils.hpp"
#include "./test_case.hpp"
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/journal.hpp>
#include <rtpmidid/journal_timer.hpp>
#include <rtpmidid/rtppeer.hpp>
#include <vector>

using namespace rtpmidid;

auto CONNECT_MSG = hex_to_bin("FF FF 'IN'"
                              "0000 0002"
                              "'FA57' 'BEEF'"
                              "'testing' 00");

void test_journaling_is_compiled_out() {
  // The large receiver/sender state arrays are compiled out too.
  static_assert(sizeof(recovery_journal_t) < 256,
                "journal state was not compiled out");
  ASSERT_FALSE(recovery_journal_t::journaling_compiled_in);
  recovery_journal_t journal;
  ASSERT_FALSE(journal.enabled);
  ASSERT_FALSE(journal.has_feedback());
  ASSERT_FALSE(journal.has_received_packet());
  ASSERT_FALSE(journal.sender_has_pending_state());
  ASSERT_FALSE(journal.sender_is_caught_up());
  ASSERT_EQUAL(journal.sender_pending_notes(), 0u);
  ASSERT_EQUAL(journal.sender_pending_commands(), 0u);
  ASSERT_EQUAL(journal.sounding_notes(), 0u);
  ASSERT_FALSE(journal.has_sounding_notes());
}

void test_journal_api_is_inert() {
  recovery_journal_t journal;
  ASSERT_EQUAL(journal.observe(10), journal_loss_e::none);
  ASSERT_EQUAL(journal.observe(12), journal_loss_e::none);
  ASSERT_EQUAL(journal.stats.losses, 0u);

  journal.feedback_in(0x00010002);
  ASSERT_EQUAL(journal.stats.feedback_received, 0u);
  ASSERT_FALSE(journal.has_feedback());

  journal.midi_played(hex_to_bin("90 48 40"), 0);
  ASSERT_EQUAL(journal.sounding_notes(), 0u);
  journal.midi_out(0, hex_to_bin("90 48 40"));
  ASSERT_FALSE(journal.sender_has_pending_state());

  io_bytes_writer_static<16> writer;
  ASSERT_EQUAL(journal.write_journal(writer), 0u);
  ASSERT_EQUAL(writer.pos(), 0u);
  ASSERT_EQUAL(journal.stats.journals_sent, 0u);

  // Even malformed network data is not parsed, so it cannot throw or emit.
  auto malformed = hex_to_bin("FF FF FF");
  io_bytes_reader reader(malformed);
  signal_t<const io_bytes_reader &, local_time_t> out;
  int emitted = 0;
  auto connection = out.connect(
      [&emitted](const io_bytes_reader &, local_time_t) { emitted++; });
  journal.parse_journal(reader, journal_loss_e::single, 100, out);
  ASSERT_EQUAL(emitted, 0);
  ASSERT_EQUAL(journal.session_end(out), 0u);
  ASSERT_EQUAL(emitted, 0);
}

void test_peer_sends_no_journal() {
  rtppeer_t peer("test");
  std::vector<std::vector<uint8_t>> midi_packets;
  auto connection = peer.send_event.connect(
      [&midi_packets](const io_bytes_reader &data, rtppeer_t::port_e port) {
        if (port == rtppeer_t::MIDI_PORT) {
          midi_packets.emplace_back(data.start, data.end);
        }
      });

  peer.data_ready(CONNECT_MSG, rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtppeer_t::MIDI_PORT);
  midi_packets.clear(); // Drop the handshake traffic
  peer.send_midi(hex_to_bin("90 64 7F"), now_local());

  ASSERT_EQUAL(midi_packets.size(), 1u);
  // 12 byte RTP header, then a short command section header with length 3 and
  // J=0, then the 3 MIDI octets. No journal section follows.
  auto packet = midi_packets[0];
  ASSERT_EQUAL(packet.size(), 16u);
  io_bytes_reader payload(packet.data() + 12, packet.size() - 12);
  ASSERT_TRUE(payload.compare(hex_to_bin("03 90 64 7F")));

  ASSERT_FALSE(peer.send_journal_packet());
  ASSERT_EQUAL(peer.recovery_journal.stats.guard_packets, 0u);
}

void test_peer_ignores_incoming_journal() {
  rtppeer_t peer("test");
  peer.data_ready(CONNECT_MSG, rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtppeer_t::MIDI_PORT);

  io_bytes_writer_static<64> midi_io;
  auto midi_connection = peer.midi_event.connect(
      [&midi_io](const io_bytes_reader &data, local_time_t) {
        midi_io.copy_from(data.start, data.size());
      });

  // Sequence 0: NoteOn C4.
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 00"
                             "00 00 00 00"
                             "'BEEF'"
                             "03 90 48 40"),
                  rtppeer_t::MIDI_PORT);
  ASSERT_EQUAL(midi_io.pos(), 3u);

  // Sequence 2 with a Chapter N journal that would repair a lost NoteOff if
  // journaling were compiled in. With it compiled out the packet is just an
  // empty MIDI list: no repair, no state, no stats.
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 02"
                             "00 00 00 10"
                             "'BEEF'"
                             "40"
                             "20 00 00"
                             "00 06 08"
                             "00 99 80"),
                  rtppeer_t::MIDI_PORT);

  ASSERT_EQUAL(midi_io.pos(), 3u); // Only the NoteOn was emitted
  ASSERT_EQUAL(peer.recovery_journal.stats.losses, 0u);
  ASSERT_EQUAL(peer.recovery_journal.stats.notes_repaired_off, 0u);
  ASSERT_EQUAL(peer.recovery_journal.stats.journals_received, 0u);
  ASSERT_EQUAL(peer.recovery_journal.sounding_notes(), 0u);
}

void test_journal_timer_is_not_started() {
  rtppeer_t peer("test");
  peer.data_ready(CONNECT_MSG, rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtppeer_t::MIDI_PORT);
  ASSERT_TRUE(peer.is_connected());

  journal_timer_t timer(peer);
  ASSERT_FALSE(timer.is_running());
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_journaling_is_compiled_out),
      TEST(test_journal_api_is_inert),
      TEST(test_peer_sends_no_journal),
      TEST(test_peer_ignores_incoming_journal),
      TEST(test_journal_timer_is_not_started),
  };

  testcase.run(argc, argv);

  return testcase.exit_code();
}

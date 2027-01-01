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

#include "../tests/test_utils.hpp"
#include "./test_case.hpp"
#include <algorithm>
#include <memory>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/rtppeer.hpp>

auto CONNECT_MSG = hex_to_bin("FF FF 'IN'"
                              "0000 0002"
                              "'FA57' 'BEEF'"
                              "'testing' 00");
auto DISCONNECT_MSG = hex_to_bin("FF FF 'BY'"
                                 "0000 0002"
                                 "'FA57' 'BEEF'");

void test_connect_disconnect() {
  rtpmidid::rtppeer_t peer("test");

  ASSERT_EQUAL(peer.is_connected(), false);

  rtpmidid::rtppeer_t::status_e connected =
      rtpmidid::rtppeer_t::status_e::NOT_CONNECTED;
  auto connected_event_c1 = peer.status_change_event.connect(
      [&connected](rtpmidid::rtppeer_t::status_e st) {
        DEBUG("Status change: {}", st);
        connected = st;
      });
  auto connected_event_c3 =
      peer.send_event.connect([](const rtpmidid::io_bytes_reader &data,
                                 rtpmidid::rtppeer_t::port_e port) {
        DEBUG("Send to {}:",
              port == rtpmidid::rtppeer_t::CONTROL_PORT ? "Control" : "MIDI");
        data.print_hex();
      });

  ASSERT_EQUAL(connected, rtpmidid::rtppeer_t::status_e::NOT_CONNECTED);

  // Control connect
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  ASSERT_EQUAL(connected, rtpmidid::rtppeer_t::status_e::CONTROL_CONNECTED);

  // MIDI connect. Same all.
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  ASSERT_EQUAL(connected, rtpmidid::rtppeer_t::status_e::CONNECTED);

  peer.data_ready(DISCONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(DISCONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  ASSERT_GT(connected, rtpmidid::rtppeer_t::DISCONNECTED);
  ASSERT_EQUAL(peer.is_connected(), false);
}

void test_connect_disconnect_reverse_order() {
  rtpmidid::rtppeer_t peer("test");

  ASSERT_EQUAL(peer.is_connected(), false);

  auto connected = rtpmidid::rtppeer_t::status_e::NOT_CONNECTED;
  auto connected_event_c1 = peer.status_change_event.connect(
      [&connected](rtpmidid::rtppeer_t::status_e st) {
        connected = st;
        INFO("Got status {}", st);
      });
  auto send_event_c1 =
      peer.send_event.connect([](const rtpmidid::io_bytes_reader &data,
                                 rtpmidid::rtppeer_t::port_e port) {
        DEBUG("Send to {}:",
              port == rtpmidid::rtppeer_t::CONTROL_PORT ? "Control" : "MIDI");
        data.print_hex();
      });

  ASSERT_EQUAL(connected, rtpmidid::rtppeer_t::status_e::NOT_CONNECTED);

  // Normally should be control first, but network is a B*** and sometimes is in
  // the other order Also I'm liberal on clients as they should not send the
  // midi conenct until they get the control connect. But I do it myself.
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  ASSERT_EQUAL(connected, rtpmidid::rtppeer_t::status_e::MIDI_CONNECTED);
  ASSERT_EQUAL(peer.is_connected(), false);

  // Control connect. Same all.
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  ASSERT_EQUAL(connected, rtpmidid::rtppeer_t::status_e::CONNECTED);
  ASSERT_EQUAL(peer.is_connected(), true);

  peer.data_ready(DISCONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  ASSERT_EQUAL(peer.status, rtpmidid::rtppeer_t::status_e::MIDI_CONNECTED);
  peer.data_ready(DISCONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  ASSERT_EQUAL(peer.status, rtpmidid::rtppeer_t::status_e::NOT_CONNECTED);

  ASSERT_GTE(connected, rtpmidid::rtppeer_t::status_e::DISCONNECTED);
  ASSERT_EQUAL(peer.is_connected(), false);
}

void test_send_short_midi() {
  rtpmidid::rtppeer_t peer("test");

  bool sent_midi = false;
  auto send_event_c1 = peer.send_event.connect(
      [&peer, &sent_midi](const rtpmidid::io_bytes_reader &data,
                          rtpmidid::rtppeer_t::port_e port) {
        if (peer.is_connected()) {
          data.print_hex();

          auto midi_buffer =
              rtpmidid::io_bytes_reader(data.start + 12, data.size() - 12);
#if LIBRTPMIDID_ENABLE_JOURNALING
          // 0x47: length 7 and J=1, then the MIDI list, then the empty journal
          // of the first packet (no history yet).
          ASSERT_TRUE(midi_buffer.compare(
              hex_to_bin("47 90 64 7F 68 7F 71 7F 80 00 00")));
#else
          // No journal: J=0 and no journal section after the MIDI list.
          ASSERT_TRUE(
              midi_buffer.compare(hex_to_bin("07 90 64 7F 68 7F 71 7F")));
#endif
          sent_midi = true;
        }
      });

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  peer.send_midi(hex_to_bin("90 64 7F 68 7F 71 7F"), rtpmidid::now_local());

  ASSERT_TRUE(sent_midi);
}

void test_send_long_midi() {
  rtpmidid::rtppeer_t peer("test");

  bool sent_midi = false;
  auto send_event_c1 = peer.send_event.connect(
      [&peer, &sent_midi](const rtpmidid::io_bytes_reader &data,
                          rtpmidid::rtppeer_t::port_e port) {
        if (peer.is_connected()) {
          data.print_hex();

          auto midi_buffer =
              rtpmidid::io_bytes_reader(data.start + 12, data.size() - 12);
#if LIBRTPMIDID_ENABLE_JOURNALING
          // Long header: B=1 and J=1 (0xC0) plus the length high nibble, then
          // the MIDI list, then the empty journal of the first packet.
          ASSERT_TRUE(midi_buffer.compare(hex_to_bin(
              "C0 11 F0 7E 7F 06 02 00 01 0C 00 00 00 03 30 32 32 30 F7 "
              "80 00 00")));
#else
          ASSERT_TRUE(midi_buffer.compare(hex_to_bin(
              "80 11 F0 7E 7F 06 02 00 01 0C 00 00 00 03 30 32 32 30 F7")));
#endif
          sent_midi = true;
        }
      });

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  peer.send_midi(
      hex_to_bin("F0 7E 7F 06 02 00 01 0C 00 00 00 03 30 32 32 30 F7"),
      rtpmidid::now_local());

  ASSERT_TRUE(sent_midi);
}

void test_recv_some_midi() {
  rtpmidid::rtppeer_t peer("test");

  int got_midi_nr = 0;

  // This will be called when I get some midi data.
  auto midi_event_c1 = peer.midi_event.connect(
      [&peer, &got_midi_nr](const rtpmidid::io_bytes_reader &data,
                            rtpmidid::local_time_t) {
        ASSERT_TRUE(peer.is_connected());
        ASSERT_EQUAL(peer.status, rtpmidid::rtppeer_t::status_e::CONNECTED);
        data.print_hex(true);
        if (data.compare(hex_to_bin("90 64 7F"))) {
          ASSERT_EQUAL(got_midi_nr, 0);
          got_midi_nr++;
        } else if (data.compare(hex_to_bin("90 7F 71"))) {
          ASSERT_EQUAL(got_midi_nr, 1);
          got_midi_nr++;

        } else if (data.compare(hex_to_bin("F8"))) {
          ASSERT_EQUAL(got_midi_nr, 2);
          got_midi_nr++;
        }
      });

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  peer.data_ready(
      hex_to_bin(
          "[1000 0001] [0110 0001] 'SQ'"
          "00 00 00 00"
          "'BEEF'"
          "0B"                               // No Journal, 11 bytes
          "90 64 7F 00 90 7F 71 80 80 00 F8" // Two note ons and one clock
          ), // Delta times zero (2 different encodings)
      rtpmidid::rtppeer_t::MIDI_PORT);

  ASSERT_EQUAL(got_midi_nr, 3);
}

void test_recv_midi_with_running_status() {
  rtpmidid::rtppeer_t peer("test");

  int got_midi_nr = 0;

  // This will be called when I get some midi data.
  auto midi_event_c1 = peer.midi_event.connect(
      [&peer, &got_midi_nr](const rtpmidid::io_bytes_reader &data,
                            rtpmidid::local_time_t) {
        ASSERT_TRUE(peer.is_connected());
        ASSERT_EQUAL(peer.status, rtpmidid::rtppeer_t::status_e::CONNECTED);
        data.print_hex(true);
        if (data.compare(hex_to_bin("BF 6D 24"))) {
          ASSERT_EQUAL(got_midi_nr, 0);
          got_midi_nr++;
        } else if (data.compare(hex_to_bin("BF 37 01"))) {
          ASSERT_EQUAL(got_midi_nr, 1);
          got_midi_nr++;
        } else if (data.compare(hex_to_bin("BF 6D 20"))) {
          ASSERT_EQUAL(got_midi_nr, 2);
          got_midi_nr++;
        }
      });

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  peer.data_ready(
      hex_to_bin(
          "[1000 0001] [0110 0001] 'SQ'"
          "00 00 00 00"
          "'BEEF'"
          "09"                         // No Journal, 9 bytes
          "BF 6D 24 00 37 01 00 6D 20" // 3 CC commands on ch15 (running status)
          ),                           // Delta times are zero
      rtpmidid::rtppeer_t::MIDI_PORT);

  ASSERT_EQUAL(got_midi_nr, 3);
}

/**
 * A MIDI list that starts with a data octet has no running status to use: the
 * parser must refuse it instead of turning the unknown command length (-1)
 * into a huge event size. Regression test for the advisories reported by
 * Ionavel (GHSA-4qw6-8f5f-82gr) and ApexBound-tech (GHSA-hvxm-3w49-fjrh).
 */
void test_recv_midi_without_running_status() {
  rtpmidid::rtppeer_t peer("test");

  int got_midi_nr = 0;
  auto midi_event_c1 = peer.midi_event.connect(
      [&got_midi_nr](const rtpmidid::io_bytes_reader &,
                     rtpmidid::local_time_t) { got_midi_nr++; });

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  bool refused = false;
  try {
    peer.data_ready(
        hex_to_bin("[1000 0001] [0110 0001] 'SQ'"
                   "00 00 00 00"
                   "'BEEF'"
                   "01"   // No Journal, MIDI list 1 byte long
                   "00"), // Data octet, but there is no running status yet
        rtpmidid::rtppeer_t::MIDI_PORT);
  } catch (const rtpmidid::exception &) {
    refused = true;
  }
  ASSERT_TRUE(refused);
  ASSERT_EQUAL(got_midi_nr, 0);
}

#if LIBRTPMIDID_ENABLE_JOURNALING
/**
 * A lost NoteOff is repaired from the journal of the next packet: this is the
 * stuck note that Chapter N exists for.
 */
void test_journal_repairs_lost_note_off() {
  rtpmidid::rtppeer_t peer("test");

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_event_c = peer.midi_event.connect(
      [&midi_io](const rtpmidid::io_bytes &pb, rtpmidid::local_time_t) {
        midi_io.copy_from(pb.start, pb.size());
      });

  // Sequence 0: NoteOn C4.
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 00"       // Sequence 0
                             "00 00 00 00" // Timestamp
                             "'BEEF'"      // SSRC
                             "03 90 48 40" // NoteOn C4, velocity 64
                             ),
                  rtpmidid::rtppeer_t::MIDI_PORT);

  // Sequence 1 is lost and it carried the NoteOff. Sequence 2 has no MIDI data
  // and a journal whose Chapter N has B=0 (packet I-1 had a NoteOff on this
  // channel) with the NoteOff bit for C4 set.
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 02"       // Sequence 2: sequence 1 is missing
                             "00 00 00 10" // Timestamp
                             "'BEEF'"      // SSRC
                             "40"          // Has journal, no MIDI data
                             // S=0, A=1, TOTCHAN=0, checkpoint sequence 0
                             "20 00 00"
                             // Channel 0: S=0, LENGTH=6, TOC=N
                             "00 06 08"
                             // Chapter N: B=0, LEN=0, LOW=HIGH=9, offbit 72
                             "00 99 80"),
                  rtpmidid::rtppeer_t::MIDI_PORT);

  ASSERT_EQUAL(peer.status, rtpmidid::rtppeer_t::status_e::CONNECTED);
  DEBUG("MIDI DATA. {} bytes", midi_io.pos());
  midi_io.print_hex();

  // The NoteOn of the stream, then the repaired NoteOff.
  ASSERT_EQUAL(midi_io.pos(), 6);
  ASSERT_EQUAL(midi_io.data[0], 0x90);
  ASSERT_EQUAL(midi_io.data[1], 0x48);
  ASSERT_EQUAL(midi_io.data[2], 0x40);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x48);
  ASSERT_EQUAL(midi_io.data[5], 0x00);

  ASSERT_EQUAL(peer.recovery_journal.stats.notes_repaired_off, 1);
  ASSERT_EQUAL(peer.recovery_journal.stats.losses, 1);
  ASSERT_EQUAL(peer.recovery_journal.sounding_notes(), 0);
}

/**
 * Peers like Apple's driver set J=1 on every packet. A journal that arrives in
 * order has nothing to repair, and must not emit anything.
 */
void test_journal_in_order_no_spurious_events() {
  rtpmidid::rtppeer_t peer("test");

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_event_c = peer.midi_event.connect(
      [&midi_io](const rtpmidid::io_bytes &pb, rtpmidid::local_time_t) {
        midi_io.copy_from(pb.start, pb.size());
      });

  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 00"
                             "00 00 00 00"
                             "'BEEF'"
                             "03 90 48 40" // NoteOn C4
                             ),
                  rtpmidid::rtppeer_t::MIDI_PORT);

  // Next packet, in order, carrying the very same journal that repairs the
  // previous test: nothing was lost, so nothing is emitted.
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 01"       // Sequence 1, in order
                             "00 00 00 10" // Timestamp
                             "'BEEF'"
                             "40"
                             "20 00 00"
                             "00 06 08"
                             "00 99 80"),
                  rtpmidid::rtppeer_t::MIDI_PORT);

  DEBUG("MIDI DATA. {} bytes", midi_io.pos());
  midi_io.print_hex();

  ASSERT_EQUAL(midi_io.pos(), 3); // Only the NoteOn
  ASSERT_EQUAL(midi_io.data[0], 0x90);
  ASSERT_EQUAL(peer.recovery_journal.stats.notes_repaired_off, 0);
  ASSERT_EQUAL(peer.recovery_journal.sounding_notes(), 1);
}

/**
 * A peer that says goodbye while a note sounds must not leave it stuck: giving
 * up a session silences every note the receiver believes is sounding (RFC 6295
 * Section 4). Regression: the `BY` path emitted the disconnect event without
 * reset(), so session_end() never ran and the NoteOff was never emitted.
 */
void test_goodbye_silences_sounding_notes() {
  rtpmidid::rtppeer_t peer("test");
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_event_c = peer.midi_event.connect(
      [&midi_io](const rtpmidid::io_bytes &pb, rtpmidid::local_time_t) {
        midi_io.copy_from(pb.start, pb.size());
      });

  // Sequence 0: NoteOn C4, no journal: nothing to repair, just a sounding note.
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 00"       // Sequence 0
                             "00 00 00 00" // Timestamp
                             "'BEEF'"      // SSRC
                             "03 90 48 40" // NoteOn C4, velocity 64
                             ),
                  rtpmidid::rtppeer_t::MIDI_PORT);
  ASSERT_EQUAL(peer.recovery_journal.sounding_notes(), 1);
  ASSERT_EQUAL(midi_io.pos(), 3);

  // The remote says goodbye on both ports.
  peer.data_ready(DISCONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(DISCONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  ASSERT_EQUAL(peer.status, rtpmidid::rtppeer_t::status_e::NOT_CONNECTED);
  ASSERT_EQUAL(peer.recovery_journal.sounding_notes(), 0);
  ASSERT_EQUAL(peer.recovery_journal.stats.notes_silenced, 1);

  // The NoteOn, then the silencing NoteOff.
  ASSERT_EQUAL(midi_io.pos(), 6);
  ASSERT_EQUAL(midi_io.data[0], 0x90);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x48);
  ASSERT_EQUAL(midi_io.data[5], 0x00);
}

#endif // LIBRTPMIDID_ENABLE_JOURNALING

/**
 * End to end: what one peer sends must repair a loss on the other. The sender
 * journals every packet (J=1) and the receiver repairs what the network ate.
 */
#if LIBRTPMIDID_ENABLE_JOURNALING
void test_journal_send_and_repair_between_peers() {
  rtpmidid::rtppeer_t sender("sender");
  rtpmidid::rtppeer_t receiver("receiver");
  receiver.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  // The receiver drops packets from an unknown SSRC.
  sender.local_ssrc = receiver.remote_ssrc;

  std::vector<std::vector<uint8_t>> packets;
  auto send_event_c = sender.send_event.connect(
      [&packets](const rtpmidid::io_bytes_reader &data,
                 rtpmidid::rtppeer_t::port_e) {
        packets.emplace_back(data.start, data.end);
      });

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_event_c = receiver.midi_event.connect(
      [&midi_io](const rtpmidid::io_bytes &pb, rtpmidid::local_time_t) {
        midi_io.copy_from(pb.start, pb.size());
      });

  sender.status = rtpmidid::rtppeer_t::status_e::CONNECTED;
  sender.send_midi(hex_to_bin("90 48 40"),
                   rtpmidid::now_local()); // Packet 0: NoteOn C4
  sender.send_midi(hex_to_bin("80 48 00"),
                   rtpmidid::now_local()); // Packet 1: NoteOff C4 (gets lost)
  sender.send_midi(hex_to_bin("90 49 40"),
                   rtpmidid::now_local()); // Packet 2: NoteOn D4
  ASSERT_EQUAL(packets.size(), 3);

  // Packets 0 and 2 arrive, packet 1 does not.
  for (size_t i : {size_t(0), size_t(2)}) {
    rtpmidid::io_bytes_reader data(packets[i].data(), packets[i].size());
    receiver.data_ready(std::move(data), rtpmidid::rtppeer_t::MIDI_PORT);
  }

  std::string got_hex;
  for (size_t i = 0; i < midi_io.pos(); i++) {
    got_hex += FMT::format("{:02X} ", midi_io.data[i]);
  }
  INFO("MIDI DATA. {} bytes: {}", midi_io.pos(), got_hex);

  // NoteOn C4, the repaired NoteOff C4, then the NoteOn D4 of packet 2.
  ASSERT_EQUAL(midi_io.pos(), 9);
  ASSERT_EQUAL(midi_io.data[0], 0x90);
  ASSERT_EQUAL(midi_io.data[1], 0x48);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x48);
  ASSERT_EQUAL(midi_io.data[5], 0x00);
  ASSERT_EQUAL(midi_io.data[6], 0x90);
  ASSERT_EQUAL(midi_io.data[7], 0x49);

  ASSERT_EQUAL(receiver.recovery_journal.stats.losses, 1);
  ASSERT_EQUAL(receiver.recovery_journal.stats.notes_repaired_off, 1);
  ASSERT_EQUAL(receiver.recovery_journal.sounding_notes(),
               1); // C4 ended, D4 on
}

/// End to end for Chapters P, C and W: a lost packet carrying a Program Change,
/// a Control Change and a Pitch Wheel is repaired before the next packet's own
/// MIDI events.
void test_journal_pcw_send_and_repair_between_peers() {
  rtpmidid::rtppeer_t sender("sender");
  rtpmidid::rtppeer_t receiver("receiver");
  receiver.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  sender.local_ssrc = receiver.remote_ssrc;

  std::vector<std::vector<uint8_t>> packets;
  auto send_event_c = sender.send_event.connect(
      [&packets](const rtpmidid::io_bytes_reader &data,
                 rtpmidid::rtppeer_t::port_e) {
        packets.emplace_back(data.start, data.end);
      });

  std::vector<std::string> events;
  auto midi_event_c = receiver.midi_event.connect(
      [&events](const rtpmidid::io_bytes_reader &data, rtpmidid::local_time_t) {
        std::string hex;
        for (auto *p = data.start; p < data.end; p++) {
          if (!hex.empty()) {
            hex += ' ';
          }
          hex += FMT::format("{:02X}", *p);
        }
        events.push_back(hex);
      });

  sender.status = rtpmidid::rtppeer_t::status_e::CONNECTED;
  // One MIDI command per packet (RFC 6295 / AGENTS.md).
  sender.send_midi(hex_to_bin("B0 07 64"), rtpmidid::now_local()); // 0
  sender.send_midi(hex_to_bin("C0 05"), rtpmidid::now_local());    // 1
  sender.send_midi(hex_to_bin("E0 00 40"), rtpmidid::now_local()); // 2
  sender.send_midi(hex_to_bin("B0 07 32"), rtpmidid::now_local()); // 3 lost
  sender.send_midi(hex_to_bin("C0 09"), rtpmidid::now_local());    // 4 lost
  sender.send_midi(hex_to_bin("E0 00 60"), rtpmidid::now_local()); // 5 lost
  sender.send_midi(hex_to_bin("90 49 40"), rtpmidid::now_local()); // 6
  ASSERT_EQUAL(packets.size(), 7u);

  for (size_t i : {size_t(0), size_t(1), size_t(2), size_t(6)}) {
    rtpmidid::io_bytes_reader data(packets[i].data(), packets[i].size());
    receiver.data_ready(std::move(data), rtpmidid::rtppeer_t::MIDI_PORT);
  }

  // Packets 0-2's own events, then packet 6's repairs in P/C/W order, then
  // packet 6's NoteOn.
  std::vector<std::string> expected{"B0 07 64", "C0 05",    "E0 00 40", "C0 09",
                                    "B0 07 32", "E0 00 60", "90 49 40"};
  ASSERT_EQUAL(events.size(), expected.size());
  for (size_t i = 0; i < expected.size(); i++) {
    ASSERT_EQUAL(events[i], expected[i]);
  }
  ASSERT_EQUAL(receiver.recovery_journal.stats.losses, 1u);
  ASSERT_EQUAL(receiver.recovery_journal.stats.program_changes_repaired, 1u);
  ASSERT_EQUAL(receiver.recovery_journal.stats.controllers_repaired, 1u);
  ASSERT_EQUAL(receiver.recovery_journal.stats.pitch_bends_repaired, 1u);
}
#endif // LIBRTPMIDID_ENABLE_JOURNALING

/**
 * Apple's journal feedback packet carries a 32 bit sequence number: reading
 * only 16 bits (as the old code did) yields 0 for any real stream.
 */
void test_feedback_reads_32_bit_sequence() {
  rtpmidid::rtppeer_t peer("test");
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);

  peer.data_ready(hex_to_bin("FF FF 'RS'"
                             "'BEEF'"      // SSRC
                             "00 01 00 02" // Extended sequence number
                             ),
                  rtpmidid::rtppeer_t::CONTROL_PORT);

  // Reading 16 bits at offset 8 (the old code) gives the high half, 0x0001.
  ASSERT_EQUAL(peer.seq_nr_ack, 0x0002);
#if LIBRTPMIDID_ENABLE_JOURNALING
  ASSERT_EQUAL(peer.recovery_journal.has_feedback(), true);
  // Normalized to our rollover count, which is 0: no packet sent yet.
  ASSERT_EQUAL(peer.recovery_journal.confirmed_extended_seq(), 0x0002u);
  ASSERT_EQUAL(peer.recovery_journal.stats.feedback_received, 1);
#else
  ASSERT_FALSE(peer.recovery_journal.has_feedback());
  ASSERT_EQUAL(peer.recovery_journal.stats.feedback_received, 0u);
#endif
}

void test_send_large_sysex(void) {
  const auto sysex = hex_to_bin(
      "F0 " // this was not in the report.. maybe a bug? if there everything
            // makes sense
      // Bunch of empty sysex.
      "F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 "
      "F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 "
      "F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F7"
      "00 F0"
      "44 01 47 57 2D "
      "00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 "
      "00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 "
      "12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 "
      "0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 "
      "18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 "
      "40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 "
      "17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 "
      "00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 "
      "2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 "
      "3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 "
      "44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F "
      "34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C "
      "48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 "
      "47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F "
      "2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 "
      "01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 "
      "2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 "
      "60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 "
      "44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 "
      "00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 "
      "04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 "
      "04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D "
      "33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 "
      "F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 "
      "00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 "
      "00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 "
      "F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E "
      "1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E "
      "0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 "
      "01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 "
      "1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 "
      "31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 "
      "57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B "
      "69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 "
      "09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D "
      "00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 "
      "00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 "
      "12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 "
      "0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 "
      "18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 "
      "40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 "
      "17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 "
      "00 F7 44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 "
      "2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 44 01 47 57 2D 00 00 0D 33 17 00 "
      "3E 0C 48 31 01 09 44 12 04 40 00 2E 1F 34 1F 2B 69 60 00 04 18 F0 00 F7 "
      "44 01 47 57 2D 00 00 0D 33 17 00 3E 0C 48 31 01 09 44 12 04 40 00 2E 1F "
      "34 1F 2B 69 60 00 04 18 F7 "
      // and more empty packets
      "00 F0 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 "
      "F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 "
      "F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 "
      "F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 "
      "F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 F7 F0 00 "
      "F7 F0 00 F7 F7");

  rtpmidid::rtppeer_t sender("sender");
  rtpmidid::rtppeer_t receiver("receiver");

  auto send_event_c1 = sender.send_event.connect(
      [&receiver](const rtpmidid::io_bytes_reader &data,
                  rtpmidid::rtppeer_t::port_e port) {
        rtpmidid::io_bytes_reader datar(data);
        DEBUG("Write {} bytes to receiver data_ready", data.size());
        receiver.data_ready(std::move(datar), port);
      });

  auto send_event_c2 = receiver.send_event.connect(
      [&sender](const rtpmidid::io_bytes_reader &data,
                rtpmidid::rtppeer_t::port_e port) {
        rtpmidid::io_bytes_reader datar(data);
        DEBUG("Write {} bytes to sender data_ready", data.size());
        sender.data_ready(std::move(datar), port);
      });

  bool got_midi = false;

  auto send_event_c3 = receiver.midi_event.connect(
      [&got_midi](const rtpmidid::io_bytes_reader &midi,
                  rtpmidid::local_time_t) {
        INFO("Got MIDI data, size: {}", midi.size());
        // midi.print_hex();
        ASSERT_EQUAL(*midi.position, 0xF0);
        ASSERT_EQUAL(*(midi.end - 1), 0xF7);
        INFO("Got MIDI data, size: {}", midi.size());
        ASSERT_EQUAL(midi.size(), 1026);

        got_midi = true;
      });

  sender.connect_to(rtpmidid::rtppeer_t::CONTROL_PORT);
  sender.connect_to(rtpmidid::rtppeer_t::MIDI_PORT);

  sender.send_midi(sysex, rtpmidid::now_local());

  ASSERT_TRUE(got_midi);
}

void test_segmented_sysex(void) {
  const auto segmented_sysex1 = hex_to_bin("F0 01 02 03 04 F0");
  const auto segmented_sysex2 = hex_to_bin("F7 05 06 07 08 F7");
  const auto cancel_sysex = hex_to_bin("F7 F4");
  const auto sysex = hex_to_bin("F0 01 02 03 0405 06 07 08 F7");

  rtpmidid::rtppeer_t sender("sender");
  rtpmidid::rtppeer_t receiver("receiver");

  auto send_event_c1 = sender.send_event.connect(
      [&receiver](const rtpmidid::io_bytes_reader &data,
                  rtpmidid::rtppeer_t::port_e port) {
        rtpmidid::io_bytes_reader datar(data);
        DEBUG("Write {} bytes to receiver data_ready", data.size());
        receiver.data_ready(std::move(datar), port);
      });

  auto send_event_c2 = receiver.send_event.connect(
      [&sender](const rtpmidid::io_bytes_reader &data,
                rtpmidid::rtppeer_t::port_e port) {
        rtpmidid::io_bytes_reader datar(data);
        DEBUG("Write {} bytes to sender data_ready", data.size());
        sender.data_ready(std::move(datar), port);
      });
  bool got_data = false;
  auto send_event_c3 = receiver.midi_event.connect(
      [&got_data, &sysex](const rtpmidid::io_bytes_reader &midi,
                          rtpmidid::local_time_t) {
        INFO("Got MIDI data");
        // midi.print_hex();
        DEBUG("Got {} bytes, need {} bytes", midi.size(), sysex.size());
        ASSERT_EQUAL(midi.size(), sysex.size());
        ASSERT_EQUAL(memcmp(midi.start, sysex.start, midi.size()), 0);

        got_data = true;
      });

  sender.connect_to(rtpmidid::rtppeer_t::CONTROL_PORT);
  sender.connect_to(rtpmidid::rtppeer_t::MIDI_PORT);

  DEBUG("Send p1");
  sender.send_midi(segmented_sysex1, rtpmidid::now_local());
  DEBUG("Send cancel");
  sender.send_midi(cancel_sysex, rtpmidid::now_local());

  DEBUG("Send p1");
  sender.send_midi(segmented_sysex1, rtpmidid::now_local());
  DEBUG("Send p2");
  sender.send_midi(segmented_sysex2, rtpmidid::now_local());

  ASSERT_TRUE(got_data);
}

/// Builds a SysEx as a musician would: 0xF0, 7 bit data, 0xF7.
static std::vector<uint8_t> make_sysex(size_t data_size) {
  std::vector<uint8_t> ret;
  ret.reserve(data_size + 2);
  ret.push_back(0xF0);
  for (size_t i = 0; i < data_size; i++) {
    ret.push_back(uint8_t(i * 7) & 0x7F);
  }
  ret.push_back(0xF7);
  return ret;
}

/// The MIDI command list of an RTP-MIDI packet, without the RTP header and the
/// MIDI list length header.
static std::vector<uint8_t> midi_list(const std::vector<uint8_t> &packet) {
  size_t header_size = 13;
  size_t size = packet[12] & 0x0F;
  if (packet[12] & 0x80) {
    size = (size << 8) | packet[13];
    header_size = 14;
  }
  return std::vector<uint8_t>(packet.begin() + header_size,
                              packet.begin() + header_size + size);
}

/// Sends `sysex` from a peer and returns the MIDI list of every packet it
/// wrote.
static std::vector<std::vector<uint8_t>>
send_and_collect(rtpmidid::rtppeer_t &sender,
                 const std::vector<uint8_t> &sysex) {
  std::vector<std::vector<uint8_t>> packets;
  auto send_event_c = sender.send_event.connect(
      [&packets](const rtpmidid::io_bytes_reader &data,
                 rtpmidid::rtppeer_t::port_e) {
        packets.emplace_back(data.start, data.end);
      });
  sender.send_midi(rtpmidid::io_bytes_reader(
                       const_cast<uint8_t *>(sysex.data()), sysex.size()),
                   rtpmidid::now_local());
  return packets;
}

/**
 * A long SysEx must not go in a single packet: it is cut into RFC 6295
 * segments, and the peer joins them back into the original command.
 */
void test_send_long_sysex_is_segmented() {
  const auto sysex = make_sysex(5000);
  rtpmidid::rtppeer_t sender("sender");
  rtpmidid::rtppeer_t receiver("receiver");
  receiver.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);
  // The receiver drops packets from an unknown SSRC.
  sender.local_ssrc = receiver.remote_ssrc;
  sender.status = rtpmidid::rtppeer_t::status_e::CONNECTED;

  const auto packets = send_and_collect(sender, sysex);

  // ceil(5000 / 1022) segments, one packet each.
  ASSERT_EQUAL(packets.size(), 5);
  for (size_t i = 0; i < packets.size(); i++) {
    const auto &packet = packets[i];
    // Below any Ethernet MTU, even with the journal section.
    ASSERT_LT(packet.size(), 1472);
    const auto midi = midi_list(packet);
    // 1022 data octets plus the two status octets.
    ASSERT_LTE(midi.size(), 1024);
    ASSERT_EQUAL(int(midi.front()), i == 0 ? 0xF0 : 0xF7);
    ASSERT_EQUAL(int(midi.back()), i + 1 == packets.size() ? 0xF7 : 0xF0);
    for (size_t j = 1; j + 1 < midi.size(); j++) {
      ASSERT_LT(int(midi[j]), 0x80); // Only data inside the segment
    }
  }

  // And the peer rebuilds exactly the same command.
  receiver.status = rtpmidid::rtppeer_t::status_e::CONNECTED;

  std::vector<uint8_t> received;
  auto midi_event_c = receiver.midi_event.connect(
      [&received](const rtpmidid::io_bytes_reader &data,
                  rtpmidid::local_time_t) {
        received.insert(received.end(), data.start, data.end);
      });

  for (auto &packet : packets) {
    rtpmidid::io_bytes_reader data(const_cast<uint8_t *>(packet.data()),
                                   packet.size());
    receiver.data_ready(std::move(data), rtpmidid::rtppeer_t::MIDI_PORT);
  }

  INFO("Long SysEx: sent {} octets, received {}", sysex.size(),
       received.size());
  if (received.size()) {
    INFO("Received from {:02X} to {:02X}", received.front(), received.back());
  }
  ASSERT_EQUAL(received.size(), sysex.size());
  ASSERT_TRUE(std::equal(received.begin(), received.end(), sysex.begin()));
}

/**
 * Everything that fits in one packet is sent untouched, segments included: the
 * ALSA port already sends segments of 258 octets and must not be re-cut.
 */
void test_send_sysex_segment_boundary() {
  for (const auto data_size :
       {size_t(255), size_t(1020), size_t(1021), size_t(1022), size_t(1023)}) {
    const auto sysex = make_sysex(data_size);
    rtpmidid::rtppeer_t sender("sender");
    sender.status = rtpmidid::rtppeer_t::status_e::CONNECTED;

    const auto packets = send_and_collect(sender, sysex);
    // 1024 octets of MIDI list is the maximum for a single packet.
    const size_t expected = (sysex.size() + 1023) / 1024;
    INFO("SysEx of {} octets: {} packets", sysex.size(), packets.size());
    ASSERT_EQUAL(packets.size(), expected);
    if (packets.size() == 1) {
      const auto midi = midi_list(packets[0]);
      ASSERT_TRUE(std::equal(midi.begin(), midi.end(), sysex.begin()));
    }
  }
}

/// parse_midi() feeds the receiver playout: fixed buffer produces a future
/// deadline, and MIDI-list delta times accumulate into the command timestamps.
void test_parse_midi_playout_and_delta_time() {
  rtpmidid::rtppeer_t peer("test");
  rtpmidid::playout_config_t cfg;
  cfg.strategy = rtpmidid::playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 1000.0;
  peer.configure_playout(cfg);

  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  std::vector<rtpmidid::local_time_t> play_times;
  auto midi_event_c =
      peer.midi_event.connect([&](const rtpmidid::io_bytes_reader &data,
                                  rtpmidid::local_time_t play_at) {
        ASSERT_EQUAL(data.size(), 3u);
        play_times.push_back(play_at);
      });

  const auto before = rtpmidid::now_local();
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 00"       // Sequence 0
                             "00 00 00 00" // RTP timestamp 0
                             "'BEEF'"      // SSRC
                             "07"          // No journal, 7 bytes
                             "90 40 40"    // NoteOn C4
                             "64"          // Delta time 100 ticks = 10 ms
                             "90 41 40"),  // NoteOn C#4
                  rtpmidid::rtppeer_t::MIDI_PORT);
  const auto after = rtpmidid::now_local();

  ASSERT_EQUAL(play_times.size(), 2u);
  const double lead_ms =
      std::chrono::duration<double, std::milli>(play_times[0] - before).count();
  ASSERT_GTE(lead_ms, 999.0);
  ASSERT_LTE(lead_ms, 1100.0);
  const double delta_ms =
      std::chrono::duration<double, std::milli>(play_times[1] - play_times[0])
          .count();
  ASSERT_GTE(delta_ms, 9.99);
  ASSERT_LTE(delta_ms, 10.01);
  (void)after;

  auto stats = peer.playout_stats();
  ASSERT_EQUAL(stats.events_timed, 2u);
  ASSERT_EQUAL(stats.late_events, 0u);
  ASSERT_EQUAL(peer.in_stats.received_events, 2u);
  ASSERT_EQUAL(peer.in_stats.monotonic_clamps, 0u);
  ASSERT_GTE(peer.in_stats.max_playout_delay_ms, 999.0);
}

static uint32_t rtp_timestamp_of(const std::vector<uint8_t> &packet) {
  return (uint32_t(packet[4]) << 24) | (uint32_t(packet[5]) << 16) |
         (uint32_t(packet[6]) << 8) | uint32_t(packet[7]);
}

/// Outgoing future events get a future RTP timestamp, and subsequent packets
/// are monotonically clamped. Guard packets do not count as forwarded MIDI and
/// also respect the monotonic floor.
void test_outgoing_future_timestamp_and_monotonic() {
  rtpmidid::rtppeer_t peer("test");
  peer.status = rtpmidid::rtppeer_t::CONNECTED;
  std::vector<std::vector<uint8_t>> packets;
  auto send_connection =
      peer.send_event.connect([&](const rtpmidid::io_bytes_reader &data,
                                  rtpmidid::rtppeer_t::port_e port) {
        if (port == rtpmidid::rtppeer_t::MIDI_PORT) {
          packets.emplace_back(data.start, data.end);
        }
      });
  int midi_sent_count = 0;
  auto midi_sent_connection =
      peer.midi_sent_event.connect([&]() { midi_sent_count++; });

  const auto before = peer.get_timestamp();
  const auto future = rtpmidid::now_local() + std::chrono::milliseconds(100);
  peer.send_midi(hex_to_bin("90 48 40"), future);
  ASSERT_EQUAL(packets.size(), 1u);
  const uint32_t ts_future = rtp_timestamp_of(packets[0]);
  const int32_t lead_ticks = int32_t(ts_future - uint32_t(before));
  ASSERT_GTE(lead_ticks, 950);
  ASSERT_LTE(lead_ticks, 1050);
  ASSERT_EQUAL(peer.out_stats.forwarded_events, 1u);
  ASSERT_GTE(peer.out_stats.max_forwarded_delay_ms, 95.0);
  ASSERT_EQUAL(midi_sent_count, 1);

  // Immediate event after a future one is clamped to the same timestamp.
  peer.send_midi(hex_to_bin("90 49 40"), rtpmidid::now_local());
  ASSERT_EQUAL(packets.size(), 2u);
  ASSERT_EQUAL(rtp_timestamp_of(packets[1]), ts_future);
  ASSERT_GTE(peer.out_stats.monotonic_clamps, 1u);
  ASSERT_EQUAL(midi_sent_count, 2);

  // Guard packet ignores play_at, does not count as forwarded MIDI or fire
  // midi_sent_event, but its timestamp is still monotonic.
#if LIBRTPMIDID_ENABLE_JOURNALING
  ASSERT_TRUE(peer.send_journal_packet());
#else
  ASSERT_FALSE(peer.send_journal_packet());
#endif
  ASSERT_EQUAL(peer.out_stats.forwarded_events, 2u);
  ASSERT_EQUAL(midi_sent_count, 2);
  ASSERT_EQUAL(rtp_timestamp_of(packets.back()), ts_future);
}

/// All segments of a long SysEx share one computed timestamp.
void test_outgoing_segmented_sysex_same_timestamp() {
  rtpmidid::rtppeer_t peer("test");
  peer.status = rtpmidid::rtppeer_t::CONNECTED;
  std::vector<std::vector<uint8_t>> packets;
  auto send_connection =
      peer.send_event.connect([&](const rtpmidid::io_bytes_reader &data,
                                  rtpmidid::rtppeer_t::port_e port) {
        if (port == rtpmidid::rtppeer_t::MIDI_PORT) {
          packets.emplace_back(data.start, data.end);
        }
      });

  std::vector<uint8_t> sysex;
  sysex.push_back(0xF0);
  sysex.insert(sysex.end(), 1500, 0x01);
  sysex.push_back(0xF7);
  const auto future = rtpmidid::now_local() + std::chrono::milliseconds(50);
  peer.send_midi(rtpmidid::io_bytes_reader(sysex.data(), sysex.size()), future);
  ASSERT_EQUAL(packets.size(), 2u);
  ASSERT_EQUAL(rtp_timestamp_of(packets[0]), rtp_timestamp_of(packets[1]));
  ASSERT_EQUAL(peer.out_stats.forwarded_events, 1u);
}

/// A new session resets the outgoing monotonic timestamp floor.
void test_outgoing_timestamp_resets_on_new_session() {
  rtpmidid::rtppeer_t peer("test");
  peer.status = rtpmidid::rtppeer_t::CONNECTED;
  std::vector<std::vector<uint8_t>> packets;
  auto send_connection =
      peer.send_event.connect([&](const rtpmidid::io_bytes_reader &data,
                                  rtpmidid::rtppeer_t::port_e port) {
        if (port == rtpmidid::rtppeer_t::MIDI_PORT) {
          packets.emplace_back(data.start, data.end);
        }
      });

  peer.send_midi(hex_to_bin("90 48 40"),
                 rtpmidid::now_local() + std::chrono::milliseconds(500));
  ASSERT_EQUAL(packets.size(), 1u);
  const uint32_t ts_future = rtp_timestamp_of(packets[0]);

  peer.reset_session();
  const auto before2 = peer.get_timestamp();
  peer.send_midi(hex_to_bin("90 49 40"), rtpmidid::now_local());
  ASSERT_EQUAL(packets.size(), 2u);
  const uint32_t ts_now = rtp_timestamp_of(packets[1]);
  ASSERT_LT(int32_t(ts_now - ts_future), -1000);
  const int32_t now_ticks = int32_t(ts_now - uint32_t(before2));
  ASSERT_GTE(now_ticks, -50);
  ASSERT_LTE(now_ticks, 50);
}

/// Packets from a stale session on the remote (same reused local port, old
/// remote SSRC) must not reset the latency state machine or journal feedback.
void test_wrong_ssrc_ck_and_feedback_are_ignored() {
  rtpmidid::rtppeer_t peer("test");
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::CONTROL_PORT);
  peer.data_ready(CONNECT_MSG, rtpmidid::rtppeer_t::MIDI_PORT);

  int ck_events = 0;
  auto ck_connection =
      peer.ck_event.connect([&ck_events](float) { ck_events++; });

  auto send_ck = [&](uint32_t ssrc, uint8_t count) {
    rtpmidid::io_bytes_writer_static<64> buffer;
    buffer.write_uint16(0xFFFF);
    buffer.write_uint16(rtpmidid::rtppeer_t::CK);
    buffer.write_uint32(ssrc);
    buffer.write_uint8(count);
    buffer.write_uint8(0);
    buffer.write_uint16(0);
    buffer.write_uint64(0);
    buffer.write_uint64(0);
    buffer.write_uint64(0);
    peer.data_ready(buffer, rtpmidid::rtppeer_t::MIDI_PORT);
  };

  send_ck(0xDEADBEEF, 1);
  ASSERT_EQUAL(ck_events, 0);
  send_ck(peer.remote_ssrc, 1);
  ASSERT_EQUAL(ck_events, 1);

  peer.data_ready(hex_to_bin("FF FF 'RS' 'DEAD' 00 01 00 02"),
                  rtpmidid::rtppeer_t::CONTROL_PORT);
  ASSERT_FALSE(peer.recovery_journal.has_feedback());
  ASSERT_EQUAL(peer.recovery_journal.stats.feedback_received, 0);

  peer.data_ready(hex_to_bin("FF FF 'RS' 'BEEF' 00 01 00 02"),
                  rtpmidid::rtppeer_t::CONTROL_PORT);
#if LIBRTPMIDID_ENABLE_JOURNALING
  ASSERT_TRUE(peer.recovery_journal.has_feedback());
  ASSERT_EQUAL(peer.recovery_journal.stats.feedback_received, 1);
#else
  ASSERT_FALSE(peer.recovery_journal.has_feedback());
  ASSERT_EQUAL(peer.recovery_journal.stats.feedback_received, 0u);
#endif
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_connect_disconnect),
      TEST(test_connect_disconnect_reverse_order),
      TEST(test_send_short_midi),
      TEST(test_send_long_midi),
      TEST(test_recv_some_midi),
      TEST(test_recv_midi_with_running_status),
      TEST(test_recv_midi_without_running_status),
#if LIBRTPMIDID_ENABLE_JOURNALING
      TEST(test_journal_repairs_lost_note_off),
      TEST(test_journal_in_order_no_spurious_events),
      TEST(test_goodbye_silences_sounding_notes),
#endif
      TEST(test_feedback_reads_32_bit_sequence),
#if LIBRTPMIDID_ENABLE_JOURNALING
      TEST(test_journal_send_and_repair_between_peers),
      TEST(test_journal_pcw_send_and_repair_between_peers),
#endif
      TEST(test_send_large_sysex),
      TEST(test_segmented_sysex),
      TEST(test_send_long_sysex_is_segmented),
      TEST(test_send_sysex_segment_boundary),
      TEST(test_parse_midi_playout_and_delta_time),
      TEST(test_outgoing_future_timestamp_and_monotonic),
      TEST(test_outgoing_segmented_sysex_same_timestamp),
      TEST(test_outgoing_timestamp_resets_on_new_session),
      TEST(test_wrong_ssrc_ck_and_feedback_are_ignored),
  };

  testcase.run(argc, argv);

  return testcase.exit_code();
}

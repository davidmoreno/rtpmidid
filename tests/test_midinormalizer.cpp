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

#include "rtpmidid/packet.hpp"
#include "test_case.hpp"
#include "test_utils.hpp"
#include <midi_normalizer.hpp>
#include <vector>

void test_midinormalizer_note_on_off() {
  rtpmididns::midi_normalizer_t normalizer;

  normalizer.parse_midi_byte(0x90, [](const rtpmidid::packet_t &packet) {
    ASSERT_EQUAL(packet.get_size(), 0);
  });
  normalizer.parse_midi_byte(0x64, [](const rtpmidid::packet_t &packet) {
    ASSERT_EQUAL(packet.get_size(), 0);
  });
  normalizer.parse_midi_byte(0x7F, [](const rtpmidid::packet_t &packet) {
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x90);
    ASSERT_EQUAL(packet.get_uint8(1), 0x64);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
  });

  normalizer.parse_midi_byte(0x80, [](const rtpmidid::packet_t &packet) {
    ASSERT_EQUAL(packet.get_size(), 0);
  });
  normalizer.parse_midi_byte(0x64, [](const rtpmidid::packet_t &packet) {
    ASSERT_EQUAL(packet.get_size(), 0);
  });
  normalizer.parse_midi_byte(0x7F, [](const rtpmidid::packet_t &packet) {
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x80);
    ASSERT_EQUAL(packet.get_uint8(1), 0x64);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
  });
}

void test_midinormalizer_sysex() {
  rtpmididns::midi_normalizer_t normalizer;

  rtpmidid::packet_managed_t<1024> packet;
  packet.set_uint8(0, 0xF0);
  packet.set_uint8(1, 0xF7);

  // Minimal packet
  normalizer.normalize_stream(packet.slice(0, 2),
                              [](const rtpmidid::packet_t &packet) {
                                ASSERT_EQUAL(packet.get_size(), 2);
                                ASSERT_EQUAL(packet.get_uint8(0), 0xF0);
                                ASSERT_EQUAL(packet.get_uint8(1), 0xF7);
                              });

  // A longer packet
  packet.set_uint8(0, 0xF0);
  for (int i = 1; i < 128; i++) {
    packet.set_uint8(i, i & 0x7F);
  }
  packet.set_uint8(128, 0xF7);

  normalizer.normalize_stream(packet.slice(0, 128),
                              [](const rtpmidid::packet_t &packet) {
                                ASSERT_EQUAL(packet.get_size(), 129);
                                ASSERT_EQUAL(packet.get_uint8(0), 0xF0);
                                for (int i = 1; i < 128; i++) {
                                  ASSERT_EQUAL(packet.get_uint8(i), i & 0x7F);
                                }
                                ASSERT_EQUAL(packet.get_uint8(128), 0xF7);
                              });
}

void test_midinormalizer_long_packet_into_several_check_packet(
    int ncall, const rtpmidid::packet_t &packet) {
  switch (ncall) {
  case 0:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x90);
    ASSERT_EQUAL(packet.get_uint8(1), 0x64);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
    break;
  case 1:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x90);
    ASSERT_EQUAL(packet.get_uint8(1), 0x65);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
    break;
  case 2:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x90);
    ASSERT_EQUAL(packet.get_uint8(1), 0x66);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
    break;
  case 3:
    ASSERT_EQUAL(packet.get_size(), 6);
    ASSERT_EQUAL(packet.get_uint8(0), 0xF0);
    ASSERT_EQUAL(packet.get_uint8(1), 0x01);
    ASSERT_EQUAL(packet.get_uint8(2), 0x02);
    ASSERT_EQUAL(packet.get_uint8(3), 0x03);
    ASSERT_EQUAL(packet.get_uint8(4), 0x04);
    ASSERT_EQUAL(packet.get_uint8(5), 0xF7);
    break;
  case 4:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x80);
    ASSERT_EQUAL(packet.get_uint8(1), 0x64);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
    break;
  case 5:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x80);
    ASSERT_EQUAL(packet.get_uint8(1), 0x65);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
    break;
  case 6:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0x80);
    ASSERT_EQUAL(packet.get_uint8(1), 0x66);
    ASSERT_EQUAL(packet.get_uint8(2), 0x7F);
    break;
  case 7:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0xB0);
    ASSERT_EQUAL(packet.get_uint8(1), 0x01);
    ASSERT_EQUAL(packet.get_uint8(2), 0x02);
    break;
  case 8:
    ASSERT_EQUAL(packet.get_size(), 3);
    ASSERT_EQUAL(packet.get_uint8(0), 0xB0);
    ASSERT_EQUAL(packet.get_uint8(1), 0x03);
    ASSERT_EQUAL(packet.get_uint8(2), 0x04);
    break;
  default:
    ASSERT_TRUE(false);
  }
}

void test_midinormalizer_long_packet_into_several() {
  rtpmididns::midi_normalizer_t normalizer;

  std::vector<uint8_t> data{
      0x90, 0x64, 0x7F, // Note on
      0x90, 0x65, 0x7F, // Note on
      0x90, 0x66, 0x7F, // Note on
      // now a sysex
      0xF0, 0x01, 0x02, 0x03, 0x04, 0xF7,
      // note offs
      0x80, 0x64, 0x7F, // Note off
      0x80, 0x65, 0x7F, // Note off
      0x80, 0x66, 0x7F, // Note off
      // now some CC changes
      0xB0, 0x01, 0x02, // CC change
      0xB0, 0x03, 0x04, // CC change
  };
  rtpmidid::packet_t packet(data);

  int ncall = 0;
  normalizer.normalize_stream(packet, [&](const rtpmidid::packet_t &packet) {
    test_midinormalizer_long_packet_into_several_check_packet(ncall, packet);
    ncall++;
  });

  ASSERT_EQUAL(ncall, 9);

  // Now split the packet into n parts, same results
  INFO("Now split the packet into n parts, same results");
  ncall = 0;
  int nparts = 4;
  int nbytes = data.size();
  int length = nbytes / nparts;
  int i;
  for (i = 0; i < nbytes; i += length) {
    normalizer.normalize_stream(
        packet.slice(i, std::min(length, nbytes - i)),
        [&](const rtpmidid::packet_t &packet) {
          test_midinormalizer_long_packet_into_several_check_packet(ncall,
                                                                    packet);
          ncall++;
        });
  }

  ASSERT_EQUAL(ncall, 9);
  ASSERT_GTE(i, nbytes);
}

using packets_t = std::vector<std::vector<uint8_t>>;

static packets_t normalize(std::vector<uint8_t> data) {
  rtpmididns::midi_normalizer_t normalizer;
  packets_t packets;
  normalizer.normalize_stream(
      rtpmidid::packet_t(data), [&packets](const rtpmidid::packet_t &packet) {
        packets.emplace_back(packet.get_data(),
                             packet.get_data() + packet.get_size());
      });
  return packets;
}

static std::string hex(const std::vector<uint8_t> &data) {
  std::string ret;
  for (auto byte : data) {
    ret += FMT::format("{:02X} ", byte);
  }
  return ret;
}

/// MIDI clock (0xF8) is a System Real-Time message. It can appear between the
/// data octets of another command, must be forwarded immediately and must not
/// disturb the command in progress (issue #149: a raw MIDI device's clock made
/// the parser get stuck, so no clock and no later notes went through).
void test_midinormalizer_realtime_clock() {
  // NoteOn C4, with a clock between its data octets, then the transport and
  // active sensing messages a clock master sends.
  auto packets = normalize({0x90, 0x40, 0xF8, 0x7F, 0xFA, 0xF8, 0xFC, 0xFE});

  ASSERT_EQUAL(packets.size(), 6);
  ASSERT_EQUAL(hex(packets[0]), hex({0xF8}));
  // The clock did not eat the rest of the NoteOn.
  ASSERT_EQUAL(hex(packets[1]), hex({0x90, 0x40, 0x7F}));
  ASSERT_EQUAL(hex(packets[2]), hex({0xFA}));
  ASSERT_EQUAL(hex(packets[3]), hex({0xF8}));
  ASSERT_EQUAL(hex(packets[4]), hex({0xFC}));
  ASSERT_EQUAL(hex(packets[5]), hex({0xFE}));
}

/// Realtime messages may also appear inside a SysEx. They are not part of the
/// dump: pass them through and keep collecting the command.
void test_midinormalizer_realtime_inside_sysex() {
  auto packets = normalize({0xF0, 0x01, 0xF8, 0x02, 0xF7});

  ASSERT_EQUAL(packets.size(), 2);
  ASSERT_EQUAL(hex(packets[0]), hex({0xF8}));
  ASSERT_EQUAL(hex(packets[1]), hex({0xF0, 0x01, 0x02, 0xF7}));
}

/// System Common messages have a fixed size too. They used to be treated as
/// invalid, which also wedged the parser.
void test_midinormalizer_system_common() {
  // MTC quarter frame, song position pointer, song select, tune request.
  auto packets = normalize({0xF1, 0x10, 0xF2, 0x01, 0x02, 0xF3, 0x05, 0xF6});

  ASSERT_EQUAL(packets.size(), 4);
  ASSERT_EQUAL(hex(packets[0]), hex({0xF1, 0x10}));
  ASSERT_EQUAL(hex(packets[1]), hex({0xF2, 0x01, 0x02}));
  ASSERT_EQUAL(hex(packets[2]), hex({0xF3, 0x05}));
  ASSERT_EQUAL(hex(packets[3]), hex({0xF6}));
}

/// A truncated command (a lost octet) must not poison the rest of the stream:
/// the next status octet starts a fresh command.
void test_midinormalizer_resync_after_truncated_command() {
  // NoteOn C4 without its velocity, then a complete NoteOff C4.
  auto packets = normalize({0x90, 0x40, 0x80, 0x40, 0x7F});

  ASSERT_EQUAL(packets.size(), 1);
  ASSERT_EQUAL(hex(packets[0]), hex({0x80, 0x40, 0x7F}));
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_midinormalizer_note_on_off),
      TEST(test_midinormalizer_sysex),
      TEST(test_midinormalizer_long_packet_into_several),
      TEST(test_midinormalizer_realtime_clock),
      TEST(test_midinormalizer_realtime_inside_sysex),
      TEST(test_midinormalizer_system_common),
      TEST(test_midinormalizer_resync_after_truncated_command)};

  testcase.run(argc, argv);
  return testcase.exit_code();
}

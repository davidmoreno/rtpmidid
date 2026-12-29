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

// Deterministic mutation fuzzing of the network protocol parsers, plus
// regression tests for the resource bounds that protect the daemon from
// malicious or broken peers.

#include "../tests/test_utils.hpp"
#include "./test_case.hpp"
#include <algorithm>
#include <chrono>
#include <netinet/in.h>
#include <random>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/journal.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/networkaddress.hpp>
#include <rtpmidid/playout.hpp>
#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtpmidipacket.hpp>
#include <rtpmidid/rtppeer.hpp>
#include <rtpmidid/rtpserver.hpp>
#include <string>
#include <vector>

using namespace rtpmidid;
using namespace std::chrono_literals;

using bytes_t = std::vector<uint8_t>;

static bytes_t to_bytes(const io_bytes &b) { return bytes_t(b.start, b.end); }

static std::vector<bytes_t> seed_packets() {
  return {
      // Valid RTP MIDI command sections and journals (from the regular tests).
      to_bytes(hex_to_bin("80 61 00 00 00 00 00 00 'BEEF' 03 90 48 40")),
      to_bytes(hex_to_bin("80 61 00 01 00 00 00 10 'BEEF' "
                          "03 90 48 40")),
      to_bytes(hex_to_bin("80 61 00 02 00 00 00 10 'BEEF' 40 20 00 00 "
                          "00 06 08 00 99 80")),
      to_bytes(hex_to_bin("80 61 00 03 00 00 00 00 'BEEF' 85 11 F0 7E 7F "
                          "06 02 00 01 0C 00 00 00 03 30 32 32 30 F7 "
                          "80 00 03")),
      to_bytes(hex_to_bin("80 61 00 04 00 00 00 00 'BEEF' 03 F7 01 F0")),
      // Control protocol commands.
      to_bytes(hex_to_bin("FF FF 'IN' 0000 0002 0012 3400 00BE EF00 "
                          "'first' 00")),
      to_bytes(hex_to_bin("FF FF 'OK' 0000 0002 0012 3400 00BE EF00 "
                          "'first' 00")),
      to_bytes(hex_to_bin("FF FF 'BY' 0000 0002 0012 3400 00BE EF00")),
      to_bytes(hex_to_bin("FF FF 'NO' 0000 0002 0012 3400 00BE EF00")),
      to_bytes(hex_to_bin("FF FF 'CK' 00BE EF00 02 00 0000 "
                          "0000 0000 0000 0000 0000 0000 0000 0000 0000 "
                          "0000 0000 0000 0000 0000 0000")),
      to_bytes(hex_to_bin("FF FF 'RS' 'BEEF' 00 01 00 02")),
  };
}

/// Protocol keywords and other interesting byte sequences (like AFL/libFuzzer
/// dictionaries, plus interesting integer boundary values).
static const std::vector<bytes_t> &fuzz_dictionary() {
  static const std::vector<bytes_t> dict = {
      {'I', 'N'},
      {'O', 'K'},
      {'N', 'O'},
      {'B', 'Y'},
      {'C', 'K'},
      {'R', 'S'},
      {0xFF, 0xFF},
      {0x61},
      {0x80},
      {0x90},
      {0xB0},
      {0xC0},
      {0xE0},
      {0xF0},
      {0xF7},
      {0xF4},
      {0xFF},
      {0x80, 0x00, 0x00},
      {0x40, 0x10},
      {0x08},
      {0x40},
      {0x10},
      {0x00, 0x00, 0x00, 0x00},
      {0xFF, 0xFF, 0xFF, 0xFF},
      {0x7F, 0x7F, 0x7F, 0x7F},
      {0x80, 0x00, 0x00, 0x01},
      {0x7F, 0xFF, 0xFF, 0xFF},
  };
  return dict;
}

static const std::vector<uint32_t> &interesting_integers() {
  static const std::vector<uint32_t> values = {
      0,          1,          0x7F,       0x80,       0xFF,       0x100,
      0x7FFF,     0x8000,     0xFFFF,     0x10000,    0x7FFFFFFF, 0x80000000,
      0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFF80, 0x55555555,
  };
  return values;
}

/// Apply a few random structural mutations to a seed packet.
template <typename Rng> static void mutate(bytes_t &data, Rng &rng) {
  const int rounds = 1 + int(rng() % 6);
  for (int r = 0; r < rounds; r++) {
    if (data.empty()) {
      data.push_back(uint8_t(rng()));
    }
    switch (rng() % 8) {
    case 0: // flip a bit
      data[rng() % data.size()] ^= uint8_t(1u << (rng() % 8));
      break;
    case 1: // replace a byte
      data[rng() % data.size()] = uint8_t(rng());
      break;
    case 2: // truncate
      data.resize(rng() % (data.size() + 1));
      break;
    case 3: { // insert random bytes
      auto idx = rng() % (data.size() + 1);
      bytes_t extra(1 + rng() % 16);
      for (auto &b : extra) {
        b = uint8_t(rng());
      }
      data.insert(data.begin() + std::ptrdiff_t(idx), extra.begin(),
                  extra.end());
      break;
    }
    case 4: { // erase a range
      auto idx = rng() % data.size();
      auto len = std::min<size_t>(data.size() - idx, 1 + rng() % 8);
      data.erase(data.begin() + std::ptrdiff_t(idx),
                 data.begin() + std::ptrdiff_t(idx + len));
      break;
    }
    case 5: { // write an interesting 16/32 bit value
      if (data.size() >= 4) {
        const auto &values = interesting_integers();
        const uint32_t v = values[rng() % values.size()];
        const auto idx = rng() % (data.size() - 3);
        switch (rng() % 3) {
        case 0:
          data[idx] = uint8_t(v >> 8);
          data[idx + 1] = uint8_t(v);
          break;
        case 1:
          data[idx] = uint8_t(v >> 24);
          data[idx + 1] = uint8_t(v >> 16);
          data[idx + 2] = uint8_t(v >> 8);
          data[idx + 3] = uint8_t(v);
          break;
        default:
          data[idx] = uint8_t(v);
          data[idx + 1] = uint8_t(v >> 8);
          data[idx + 2] = uint8_t(v >> 16);
          data[idx + 3] = uint8_t(v >> 24);
          break;
        }
      }
      break;
    }
    case 6: { // inject or overwrite with a dictionary token
      const auto &tokens = fuzz_dictionary();
      const auto &token = tokens[rng() % tokens.size()];
      if (rng() % 2) {
        auto idx = rng() % (data.size() + 1);
        data.insert(data.begin() + std::ptrdiff_t(idx), token.begin(),
                    token.end());
      } else {
        auto idx = rng() % data.size();
        for (size_t i = 0; i < token.size() && idx + i < data.size(); i++) {
          data[idx + i] = token[i];
        }
      }
      break;
    }
    case 7: // make it look like an RTP-MIDI packet
      if (data.size() >= 13) {
        data[0] = 0x80;
        data[1] = 0x61;
        data[12] = uint8_t(rng());
      }
      break;
    }
    if (data.size() > 4096) {
      data.resize(4096); // Keep it within a RTP-MIDI length header
    }
  }
}

template <typename Rng> static bytes_t random_bytes(Rng &rng, size_t max_size) {
  bytes_t data(1 + rng() % max_size);
  for (auto &b : data) {
    b = uint8_t(rng());
  }
  return data;
}

void test_fuzz_rtppeer_parsers() {
  std::mt19937 rng(0x5eed1234u);
  const auto seeds = seed_packets();
  logger2.set_log_level(logger_level_t::ERROR);
  for (int batch = 0; batch < 120; batch++) {
    // Reuse one peer for a run of mutated packets so stateful paths (session
    // reset, partial SysEx, sequence numbers) are exercised as well as fresh
    // peers.
    rtppeer_t peer("fuzz");
    peer.remote_ssrc =
        0x42454546; // 'BEEF', so MIDI packets get past SSRC check
    auto send_connection = peer.send_event.connect(
        [](const io_bytes_reader &, rtppeer_t::port_e) {});
    auto midi_connection =
        peer.midi_event.connect([](const io_bytes_reader &, local_time_t) {});
    for (int j = 0; j < 25; j++) {
      const int i = batch * 25 + j;
      bytes_t data;
      if (i % 7 == 0) {
        data = random_bytes(rng, 256);
      } else {
        data = seeds[rng() % seeds.size()];
        mutate(data, rng);
      }
      if (data.empty()) {
        data.push_back(0);
      }
      try {
        io_bytes_reader reader(data.data(), data.size());
        peer.data_ready(std::move(reader), (i % 3 == 0)
                                               ? rtppeer_t::CONTROL_PORT
                                               : rtppeer_t::MIDI_PORT);
      } catch (const std::exception &) {
        // Malformed protocol data is expected to be rejected.
      } catch (...) {
        // Nothing in the parser may abort the process on arbitrary bytes.
      }
      ASSERT_LTE(peer.sysex.size(), peer.max_sysex_bytes);
    }
  }
  logger2.set_log_level(logger_level_t::INFO);
}

void test_fuzz_packet_codec() {
  std::mt19937 rng(0xabcdef01u);
  const auto seeds = seed_packets();
  logger2.set_log_level(logger_level_t::ERROR);
  for (int i = 0; i < 2000; i++) {
    bytes_t data = seeds[rng() % seeds.size()];
    mutate(data, rng);
    if (data.empty()) {
      continue;
    }
    try {
      packet_t packet(data.data(), data.size());
      packet.get_packet_type();
      packet_midi_t midi(data.data(), data.size());
      midi.to_string();
      midi.get_midi_events();
      packet_command_t command(data.data(), data.size());
      command.to_string();
      packet_command_in_ok_t inout(data.data(), data.size());
      inout.get_name();
      inout.get_size_to_send();
      packet_command_ck_t ck(data.data(), data.size());
      ck.to_string();
    } catch (const std::exception &) {
    } catch (...) {
      ASSERT_TRUE(false);
    }
  }
  logger2.set_log_level(logger_level_t::INFO);
}

#if LIBRTPMIDID_ENABLE_JOURNALING
void test_fuzz_journal_decoder() {
  std::mt19937 rng(0x13579bdfu);

  // A valid journal with all supported chapters is the main seed; random
  // bytes cover journals that never started from a valid layout.
  journal_channel_t channel;
  channel.channel = 0;
  channel.has_chapter_p = true;
  channel.chapter_p.program = 5;
  channel.has_chapter_c = true;
  journal_controller_log_t cclog;
  cclog.controller = 7;
  cclog.value = 100;
  channel.chapter_c.logs.push_back(cclog);
  channel.has_chapter_w = true;
  channel.chapter_w.set_value(0x2000);
  channel.has_chapter_n = true;
  channel.chapter_n.note_logs.push_back(journal_note_log_t{60, 64, true, true});
  channel.chapter_n.set_note_off(61);
  io_bytes_managed base(512);
  {
    io_bytes_writer writer(base);
    journal_codec_t::write_journal(writer, 0x1234, true, {channel});
    base.end = writer.position;
  }
  const bytes_t seed(base.start, base.end);

  logger2.set_log_level(logger_level_t::ERROR);
  for (int i = 0; i < 3000; i++) {
    bytes_t data;
    if (i % 5 == 0) {
      data = random_bytes(rng, 300);
    } else {
      data = seed;
      mutate(data, rng);
    }
    if (data.empty()) {
      data.push_back(0);
    }
    try {
      io_bytes_reader reader(data.data(), data.size());
      auto message = journal_codec_t::read_journal(reader);
      ASSERT_LTE(message.channels.size(), 16u);
      for (const auto &ch : message.channels) {
        ASSERT_LTE(ch.chapter_c.logs.size(), 128u);
        ASSERT_LTE(ch.chapter_n.note_logs.size(), 128u);
      }
    } catch (const std::exception &) {
      // bad_journal / truncated input is the expected outcome.
    } catch (...) {
      ASSERT_TRUE(false);
    }

    // Also feed the mutated journal through the receiver state machine.
    try {
      recovery_journal_t receiver;
      signal_t<const io_bytes_reader &, local_time_t> out;
      auto connection =
          out.connect([](const io_bytes_reader &, local_time_t) {});
      receiver.observe(0);
      receiver.observe(2);
      io_bytes_reader reader(data.data(), data.size());
      receiver.parse_journal(reader, journal_loss_e::single, 100, out);
      ASSERT_LTE(receiver.sounding_notes(), 16u * 128u);
    } catch (const std::exception &) {
    } catch (...) {
      ASSERT_TRUE(false);
    }
  }
  logger2.set_log_level(logger_level_t::INFO);
}
#endif

static bytes_t make_rtp_midi(uint16_t seq, const bytes_t &midi,
                             uint32_t ssrc = 0x42454546) {
  bytes_t packet;
  auto put8 = [&](uint8_t v) { packet.push_back(v); };
  auto put16 = [&](uint16_t v) {
    put8(uint8_t(v >> 8));
    put8(uint8_t(v));
  };
  auto put32 = [&](uint32_t v) {
    put8(uint8_t(v >> 24));
    put8(uint8_t(v >> 16));
    put8(uint8_t(v >> 8));
    put8(uint8_t(v));
  };
  put8(0x80);
  put8(0x61);
  put16(seq);
  put32(0);
  put32(ssrc);
  if (midi.size() < 16) {
    put8(uint8_t(midi.size()));
  } else {
    put8(uint8_t(0x80 | ((midi.size() >> 8) & 0x0F)));
    put8(uint8_t(midi.size() & 0xFF));
  }
  packet.insert(packet.end(), midi.begin(), midi.end());
  return packet;
}

void test_sysex_reassembly_is_bounded() {
  ASSERT_EQUAL(rtppeer_t::default_max_sysex_bytes, 4u * 1024 * 1024);
  ASSERT_EQUAL(rtpserver_t::default_max_peers, 64u);
  rtppeer_t peer("sysex-fuzz");
  peer.max_sysex_bytes = 8 * 1024;
  peer.remote_ssrc = 0x42454546;
  auto midi_connection =
      peer.midi_event.connect([](const io_bytes_reader &, local_time_t) {});
  auto send_connection = peer.send_event.connect(
      [](const io_bytes_reader &, rtppeer_t::port_e) {});

  bytes_t start(1000, 0x01);
  start.insert(start.begin(), 0xF0);
  start.push_back(0xF0);
  uint16_t seq = 0;
  {
    auto packet = make_rtp_midi(seq++, start);
    io_bytes_reader reader(packet.data(), packet.size());
    peer.data_ready(std::move(reader), rtppeer_t::MIDI_PORT);
  }
  ASSERT_GT(peer.sysex.size(), 0u);
  ASSERT_LTE(peer.sysex.size(), peer.max_sysex_bytes);

  bytes_t cont(1000, 0x02);
  cont.insert(cont.begin(), 0xF7);
  cont.push_back(0xF0);
  for (int i = 0; i < 400; i++) {
    auto packet = make_rtp_midi(seq++, cont);
    io_bytes_reader reader(packet.data(), packet.size());
    peer.data_ready(std::move(reader), rtppeer_t::MIDI_PORT);
    ASSERT_LTE(peer.sysex.size(), peer.max_sysex_bytes);
  }
  // Once the cap is exceeded the partial SysEx is dropped, not kept growing.
  ASSERT_EQUAL(peer.sysex.size(), 0u);

  // A partial SysEx also does not survive a session reset.
  auto first = make_rtp_midi(seq++, start);
  io_bytes_reader first_reader(first.data(), first.size());
  peer.data_ready(std::move(first_reader), rtppeer_t::MIDI_PORT);
  ASSERT_GT(peer.sysex.size(), 0u);
  peer.reset();
  ASSERT_EQUAL(peer.sysex.size(), 0u);
}

static network_address_t test_addr(uint16_t port) {
  sockaddr_in sin{};
  sin.sin_family = AF_INET;
  sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  sin.sin_port = htons(port);
  network_address_t addr(reinterpret_cast<sockaddr *>(&sin), sizeof(sin));
  return addr.dup();
}

void test_server_short_packets_do_not_crash() {
  rtpserver_t server("fuzz", "0");
  server.max_peers = 8;
  server.handshake_timeout = 1000ms;
  auto status_connection = server.status_change_event.connect(
      [](std::shared_ptr<rtppeer_t>, rtppeer_t::status_e) {});
  auto midi_connection =
      server.midi_event.connect([](const io_bytes_reader &, local_time_t) {});

  std::mt19937 rng(0x0badbeefu);
  logger2.set_log_level(logger_level_t::ERROR);
  for (int i = 0; i < 1000; i++) {
    bytes_t data;
    if (i < 16) {
      // Explicitly cover every packet too short to hold a command header.
      data.assign(1 + (i % 15), uint8_t(i * 17));
    } else {
      data = random_bytes(rng, 64);
    }
    auto addr = test_addr(uint16_t(20000 + (rng() % 1000)));
    try {
      io_bytes_reader reader(data.data(), data.size());
      server.data_ready(reader, addr,
                        (i % 2) ? rtppeer_t::CONTROL_PORT
                                : rtppeer_t::MIDI_PORT);
    } catch (const std::exception &) {
    } catch (...) {
      ASSERT_TRUE(false);
    }
    ASSERT_LTE(server.peers.size(), server.max_peers);
  }
  logger2.set_log_level(logger_level_t::INFO);
}

void test_server_peer_limit_and_handshake_timeout() {
  rtpserver_t server("fuzz", "0");
  server.max_peers = 4;
  server.handshake_timeout = 60ms;
  auto status_connection = server.status_change_event.connect(
      [](std::shared_ptr<rtppeer_t>, rtppeer_t::status_e) {});
  auto send_connection =
      server.midi_event.connect([](const io_bytes_reader &, local_time_t) {});

  auto connect_msg = hex_to_bin("FF FF 'IN' 0000 0002 0012 3400 00BE EF00 "
                                "'first' 00");
  auto send_in = [&](uint16_t port) {
    bytes_t data(connect_msg.start, connect_msg.end);
    io_bytes_reader reader(data.data(), data.size());
    server.data_ready(reader, test_addr(port), rtppeer_t::CONTROL_PORT);
  };

  for (uint16_t i = 0; i < 10; i++) {
    send_in(uint16_t(30000 + i));
  }
  ASSERT_EQUAL(server.peers.size(), 4u);

  // Incomplete IN handshakes are reaped by handshake_timeout, freeing slots.
  poller_wait_until([&] { return server.peers.empty(); }, 1000ms);
  ASSERT_TRUE(server.peers.empty());

  for (uint16_t i = 0; i < 4; i++) {
    send_in(uint16_t(31000 + i));
  }
  ASSERT_EQUAL(server.peers.size(), 4u);
  poller_wait_until([&] { return server.peers.empty(); }, 1000ms);
  ASSERT_TRUE(server.peers.empty());
}

void test_playout_buffers_are_bounded() {
  rolling_samples_t samples(10000.0);
  const auto now = now_local();
  for (int i = 0; i < 10000; i++) {
    samples.add(now, double(i));
  }
  ASSERT_LTE(samples.size(), rolling_samples_t::max_samples);
  ASSERT_GT(samples.size(), 0u);

  playout_t playout;
  playout_config_t config;
  config.strategy = playout_strategy_e::fixed;
  config.fixed_buffer_ms = 1000.0;
  playout.set_config(config);
  playout.start_packet(now, 0);
  for (uint32_t i = 1; i <= 10000; i++) {
    playout.on_event(now, i * 10000u, true, false);
  }
  ASSERT_LTE(playout.pending_deadlines_count(now),
             playout_t::max_pending_deadlines);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_fuzz_rtppeer_parsers),
      TEST(test_fuzz_packet_codec),
#if LIBRTPMIDID_ENABLE_JOURNALING
      TEST(test_fuzz_journal_decoder),
#endif
      TEST(test_sysex_reassembly_is_bounded),
      TEST(test_server_short_packets_do_not_crash),
      TEST(test_server_peer_limit_and_handshake_timeout),
      TEST(test_playout_buffers_are_bounded),
  };

  testcase.run(argc, argv);
  return testcase.exit_code();
}

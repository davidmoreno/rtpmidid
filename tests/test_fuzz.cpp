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
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <poll.h>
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
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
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

/// Apply a few random structural mutations to a seed packet.
template <typename Rng> static void mutate(bytes_t &data, Rng &rng) {
  const int rounds = 1 + int(rng() % 8);
  for (int r = 0; r < rounds; r++) {
    const int op = int(rng() % 14);
    if (data.empty()) {
      data.push_back(uint8_t(rng()));
    }
    switch (op) {
    case 0: { // flip a bit
      auto idx = rng() % data.size();
      data[idx] ^= uint8_t(1u << (rng() % 8));
      break;
    }
    case 1: { // replace a byte
      auto idx = rng() % data.size();
      data[idx] = uint8_t(rng());
      break;
    }
    case 2: { // truncate
      data.resize(rng() % (data.size() + 1));
      break;
    }
    case 3: { // append random bytes
      size_t extra = rng() % 32;
      for (size_t i = 0; i < extra; i++) {
        data.push_back(uint8_t(rng()));
      }
      break;
    }
    case 4: { // insert a byte
      auto idx = rng() % (data.size() + 1);
      data.insert(data.begin() + std::ptrdiff_t(idx), uint8_t(rng()));
      break;
    }
    case 5: { // erase a range
      auto idx = rng() % data.size();
      auto len = std::min<size_t>(data.size() - idx, 1 + rng() % 8);
      data.erase(data.begin() + std::ptrdiff_t(idx),
                 data.begin() + std::ptrdiff_t(idx + len));
      break;
    }
    case 6: { // special value
      static const uint8_t specials[] = {0x00, 0x7F, 0x80, 0xF0, 0xF7, 0xFF};
      auto idx = rng() % data.size();
      data[idx] = specials[rng() % std::size(specials)];
      break;
    }
    case 7: { // duplicate a slice
      auto idx = rng() % data.size();
      auto len = std::min<size_t>(data.size() - idx, 1 + rng() % 16);
      bytes_t chunk(data.begin() + std::ptrdiff_t(idx),
                    data.begin() + std::ptrdiff_t(idx + len));
      data.insert(data.end(), chunk.begin(), chunk.end());
      break;
    }
    case 8: { // swap two bytes
      auto a = rng() % data.size();
      auto b = rng() % data.size();
      std::swap(data[a], data[b]);
      break;
    }
    case 9: { // overwrite a 16 or 32 bit field
      if (data.size() >= 4) {
        auto idx = rng() % (data.size() - 3);
        uint32_t value = uint32_t(rng());
        if (rng() % 2) {
          data[idx] = uint8_t(value >> 8);
          data[idx + 1] = uint8_t(value);
        } else {
          data[idx] = uint8_t(value >> 24);
          data[idx + 1] = uint8_t(value >> 16);
          data[idx + 2] = uint8_t(value >> 8);
          data[idx + 3] = uint8_t(value);
        }
      }
      break;
    }
    case 10: { // fill a slice with a pattern
      auto idx = rng() % data.size();
      auto len = std::min<size_t>(data.size() - idx, 1 + rng() % 32);
      uint8_t value = uint8_t(rng());
      std::fill(data.begin() + std::ptrdiff_t(idx),
                data.begin() + std::ptrdiff_t(idx + len), value);
      break;
    }
    case 11: { // shuffle a slice
      if (data.size() > 2) {
        auto idx = rng() % (data.size() - 1);
        auto len = std::min<size_t>(data.size() - idx, 2 + rng() % 32);
        for (size_t i = len; i > 1; i--) {
          std::swap(data[idx + i - 1], data[idx + rng() % i]);
        }
      }
      break;
    }
    case 12: { // make an explicit MIDI/RTP-looking structure
      if (data.size() >= 13) {
        data[0] = 0x80;
        data[1] = 0x61;
        data[12] = uint8_t(rng());
        if (data.size() > 13 && (data[12] & 0x80) == 0) {
          data[13] = uint8_t(rng());
        }
      }
      break;
    }
    case 13: { // random 7-bit MIDI-ish bytes
      for (auto &b : data) {
        if (rng() % 3) {
          b &= 0x7F;
        }
      }
      break;
    }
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

// ── Long-running crash-isolated fuzzing harness ─────────────────────────

struct fuzz_shared_t {
  volatile uint64_t iteration;
  volatile uint64_t seed;
  volatile uint64_t heartbeat_ns;
  volatile uint32_t parser;
  volatile uint32_t len;
  uint8_t input[4096];
};

static fuzz_shared_t *g_fuzz_shared = nullptr;
static int g_fuzz_crash_pipe = -1;

static uint64_t monotonic_ns() {
  struct timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
}

static void fuzz_fatal_signal_handler(int sig) {
  if (g_fuzz_crash_pipe >= 0) {
    char c = char(sig);
    auto ignored = write(g_fuzz_crash_pipe, &c, 1); // async-signal-safe
    (void)ignored;
  }
  // Stay alive (stopped in this handler) so the parent can generate a core
  // dump and then kill us. Do not return to the faulting instruction.
  for (;;) {
    pause();
  }
}

static void fuzz_publish_case(uint64_t iteration, uint64_t seed,
                              uint32_t parser, const bytes_t &data) {
  auto &sh = *g_fuzz_shared;
  const size_t len = std::min(data.size(), sizeof(sh.input));
  memcpy(sh.input, data.data(), len);
  __atomic_store_n(&sh.len, uint32_t(len), __ATOMIC_RELEASE);
  __atomic_store_n(&sh.parser, parser, __ATOMIC_RELEASE);
  __atomic_store_n(&sh.seed, seed, __ATOMIC_RELEASE);
  __atomic_store_n(&sh.iteration, iteration, __ATOMIC_RELEASE);
  __atomic_store_n(&sh.heartbeat_ns, monotonic_ns(), __ATOMIC_RELEASE);
}

static const char *const fuzz_parser_names[] = {
    "rtppeer_midi", "rtppeer_control", "packet_codec", "journal_decoder",
    "rtpserver"};

static bytes_t generate_long_input(std::mt19937_64 &rng,
                                   const std::vector<bytes_t> &seeds) {
  switch (rng() % 6) {
  case 0:
    return random_bytes(rng, 4096);
  case 1: { // random RTP MIDI-ish skeleton
    bytes_t data = random_bytes(rng, 255);
    if (data.size() < 14) {
      data.resize(14);
    }
    data[0] = 0x80;
    data[1] = 0x61;
    for (size_t i = 2; i < data.size(); i++) {
      data[i] = uint8_t(rng());
    }
    return data;
  }
  case 2: { // splice two seeds
    bytes_t data = seeds[rng() % seeds.size()];
    auto &other = seeds[rng() % seeds.size()];
    if (data.empty() || other.empty()) {
      return data;
    }
    auto cut = rng() % data.size();
    auto other_cut = rng() % other.size();
    data.insert(data.begin() + std::ptrdiff_t(cut),
                other.begin() + std::ptrdiff_t(other_cut), other.end());
    return data;
  }
  case 3: { // biased protocol-ish bytes
    static const uint8_t values[] = {0x00, 0x01, 0x7F, 0x80,
                                     0xC0, 0xF0, 0xF4, 0xF7};
    bytes_t data(1 + rng() % 256);
    for (auto &b : data) {
      b = (rng() % 2) ? values[rng() % std::size(values)] : uint8_t(rng());
    }
    return data;
  }
  default: {
    bytes_t data = seeds[rng() % seeds.size()];
    mutate(data, rng);
    return data;
  }
  }
}

static void run_long_fuzz_child(uint64_t seed, uint64_t max_iterations,
                                uint64_t max_seconds, bool pause_on_crash,
                                uint64_t crash_after, pid_t parent_pid) {
  prctl(PR_SET_PDEATHSIG, SIGKILL);
  if (getppid() != parent_pid) {
    _exit(2);
  }
  prctl(PR_SET_NAME, "rtpmidid-fuzz", 0, 0, 0);
  prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
  if (pause_on_crash) {
    prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
  }
  struct rlimit core_limit{RLIM_INFINITY, RLIM_INFINITY};
  setrlimit(RLIMIT_CORE, &core_limit);

  if (pause_on_crash) {
    static constexpr size_t altstack_size = 64 * 1024;
    static uint8_t altstack[altstack_size];
    stack_t ss{};
    ss.ss_sp = altstack;
    ss.ss_size = altstack_size;
    sigaltstack(&ss, nullptr);
    struct sigaction sa{};
    sa.sa_handler = fuzz_fatal_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_ONSTACK;
    for (int sig : {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE}) {
      sigaction(sig, &sa, nullptr);
    }
  }

  // Silence parser warnings/errors while fuzzing: the parent reports crashes.
  logger2.set_log_level(static_cast<logger_level_t>(100));

  std::mt19937_64 rng(seed);
  const auto seeds = seed_packets();
  rtppeer_t midi_peer("fuzz-long-midi");
  rtppeer_t control_peer("fuzz-long-control");
  midi_peer.remote_ssrc = 0x42454546;
  auto midi_send_connection = midi_peer.send_event.connect(
      [](const io_bytes_reader &, rtppeer_t::port_e) {});
  auto midi_event_connection = midi_peer.midi_event.connect(
      [](const io_bytes_reader &, local_time_t) {});
  auto control_send_connection = control_peer.send_event.connect(
      [](const io_bytes_reader &, rtppeer_t::port_e) {});
  auto control_midi_connection = control_peer.midi_event.connect(
      [](const io_bytes_reader &, local_time_t) {});

  rtpserver_t server("fuzz-long-server", "0");
  server.max_peers = 8;
  server.handshake_timeout = 1000ms;
  auto server_status_connection = server.status_change_event.connect(
      [](std::shared_ptr<rtppeer_t>, rtppeer_t::status_e) {});
  auto server_midi_connection =
      server.midi_event.connect([](const io_bytes_reader &, local_time_t) {});

#if LIBRTPMIDID_ENABLE_JOURNALING
  recovery_journal_t journal_receiver;
  signal_t<const io_bytes_reader &, local_time_t> journal_out;
  auto journal_out_connection =
      journal_out.connect([](const io_bytes_reader &, local_time_t) {});
#endif

  const auto start = std::chrono::steady_clock::now();
  uint64_t iteration = 0;
  while (true) {
    if (max_iterations && iteration >= max_iterations) {
      break;
    }
    if (max_seconds) {
      const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::steady_clock::now() - start);
      if (uint64_t(elapsed.count()) >= max_seconds) {
        break;
      }
    }

    bytes_t data = generate_long_input(rng, seeds);
    if (data.size() > sizeof(g_fuzz_shared->input)) {
      data.resize(sizeof(g_fuzz_shared->input));
    }
    if (data.empty()) {
      data.push_back(0);
    }

    uint32_t parser = uint32_t(rng() % std::size(fuzz_parser_names));
#if !LIBRTPMIDID_ENABLE_JOURNALING
    if (parser == 3) {
      parser = 2; // journaling compiled out
    }
#endif
    fuzz_publish_case(iteration + 1, seed, parser, data);
    if (crash_after && iteration + 1 == crash_after) {
      raise(SIGSEGV); // Deliberate crash to validate the harness.
    }

    switch (parser) {
    case 0: { // RTP-MIDI packet to a rtppeer
      if (data.size() >= 12 && (data[1] & 0x7F) == 0x61) {
        // Let mutated MIDI packets past the stale-SSRC filter so the rest of
        // the parser gets exercised.
        midi_peer.remote_ssrc = (uint32_t(data[8]) << 24) |
                                (uint32_t(data[9]) << 16) |
                                (uint32_t(data[10]) << 8) | uint32_t(data[11]);
      }
      try {
        io_bytes_reader reader(data.data(), data.size());
        midi_peer.data_ready(std::move(reader), rtppeer_t::MIDI_PORT);
      } catch (const std::exception &) {
      }
      if (midi_peer.sysex.size() > midi_peer.max_sysex_bytes) {
        raise(SIGABRT);
      }
      break;
    }
    case 1: { // Apple control packet to a rtppeer
      try {
        io_bytes_reader reader(data.data(), data.size());
        control_peer.data_ready(std::move(reader), rtppeer_t::CONTROL_PORT);
      } catch (const std::exception &) {
      }
      if (control_peer.sysex.size() > control_peer.max_sysex_bytes) {
        raise(SIGABRT);
      }
      break;
    }
    case 2: { // packet helper API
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
      }
      break;
    }
    case 3: { // recovery journal decoder
#if LIBRTPMIDID_ENABLE_JOURNALING
      try {
        io_bytes_reader reader(data.data(), data.size());
        auto message = journal_codec_t::read_journal(reader);
        if (message.channels.size() > 16 ||
            std::any_of(message.channels.begin(), message.channels.end(),
                        [](const journal_channel_t &ch) {
                          return ch.chapter_c.logs.size() > 128 ||
                                 ch.chapter_n.note_logs.size() > 128;
                        })) {
          raise(SIGABRT);
        }
      } catch (const std::exception &) {
      }
      try {
        journal_receiver.observe(uint16_t(rng()));
        journal_receiver.observe(uint16_t(rng()));
        io_bytes_reader reader(data.data(), data.size());
        journal_receiver.parse_journal(reader,
                                       (rng() % 2) ? journal_loss_e::single
                                                   : journal_loss_e::multi,
                                       uint32_t(rng()), journal_out);
      } catch (const std::exception &) {
      }
#endif
      break;
    }
    case 4: { // server packet dispatcher, capped peer table
      try {
        io_bytes_reader reader(data.data(), data.size());
        server.data_ready(reader, test_addr(uint16_t(20000 + (rng() % 64))),
                          (rng() % 2) ? rtppeer_t::CONTROL_PORT
                                      : rtppeer_t::MIDI_PORT);
      } catch (const std::exception &) {
      }
      if (server.peers.size() > server.max_peers) {
        raise(SIGABRT);
      }
      break;
    }
    default:
      break;
    }

    iteration++;
    if (iteration % 20000 == 0) {
      // Exercise reset/session-reset paths and keep state fresh.
      midi_peer.reset();
      control_peer.reset();
      midi_peer.remote_ssrc = 0x42454546;
    }
  }
  _exit(0);
}

static std::string find_gcore() {
  const char *path_env = getenv("PATH");
  std::string paths = path_env ? path_env : "";
  for (const auto &base : {"/usr/sbin", "/usr/bin", "/bin", "/sbin"}) {
    std::string candidate = std::string(base) + "/gcore";
    if (access(candidate.c_str(), X_OK) == 0) {
      return candidate;
    }
  }
  std::string::size_type start = 0;
  while (start <= paths.size()) {
    auto end = paths.find(':', start);
    if (end == std::string::npos) {
      end = paths.size();
    }
    auto dir = paths.substr(start, end - start);
    if (!dir.empty()) {
      auto candidate = dir + "/gcore";
      if (access(candidate.c_str(), X_OK) == 0) {
        return candidate;
      }
    }
    start = end + 1;
  }
  return {};
}

static std::string read_core_pattern() {
  std::ifstream in("/proc/sys/kernel/core_pattern");
  std::string line;
  std::getline(in, line);
  return line;
}

static std::string signal_name(int sig) {
  switch (sig) {
  case SIGSEGV:
    return "SIGSEGV (segmentation fault)";
  case SIGABRT:
    return "SIGABRT (abort)";
  case SIGBUS:
    return "SIGBUS (bus error)";
  case SIGILL:
    return "SIGILL (illegal instruction)";
  case SIGFPE:
    return "SIGFPE (arithmetic exception)";
  case SIGKILL:
    return "SIGKILL";
  case SIGTERM:
    return "SIGTERM";
  default:
    return FMT::format("signal {}", sig);
  }
}

static bool dump_core_with_gcore(const std::string &gcore, pid_t child,
                                 const std::filesystem::path &crashdir,
                                 std::filesystem::path &core_path) {
  auto prefix = crashdir / "core";
  auto log_path = crashdir / "gcore.log";
  pid_t gpid = fork();
  if (gpid == 0) {
    int logfd = open(log_path.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (logfd >= 0) {
      dup2(logfd, STDOUT_FILENO);
      dup2(logfd, STDERR_FILENO);
      close(logfd);
    }
    auto pid_str = std::to_string(child);
    execl(gcore.c_str(), gcore.c_str(), "-o", prefix.c_str(), pid_str.c_str(),
          static_cast<char *>(nullptr));
    _exit(127);
  }
  if (gpid < 0) {
    return false;
  }
  int status = 0;
  if (waitpid(gpid, &status, 0) < 0) {
    return false;
  }
  core_path =
      std::filesystem::path(prefix.string() + "." + std::to_string(child));
  return WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
         std::filesystem::exists(core_path);
}

struct long_fuzz_options_t {
  bool enabled = false;
  uint64_t seconds = 0;    // 0 = unlimited (unless iterations is set)
  uint64_t iterations = 0; // 0 = unlimited
  uint64_t seed = 0;
  bool has_seed = false;
  uint64_t hang_timeout_seconds = 15;
  uint64_t crash_after = 0;
  std::string crash_dir;
};

static bool parse_u64_arg(const char *s, uint64_t &out) {
  try {
    size_t used = 0;
    auto v = std::stoull(s, &used);
    if (used != std::strlen(s)) {
      return false;
    }
    out = v;
    return true;
  } catch (...) {
    return false;
  }
}

static bool parse_long_fuzz_args(int argc, char **argv,
                                 long_fuzz_options_t &opts,
                                 std::string &error) {
  for (int i = 1; i < argc; i++) {
    std::string arg = argv[i];
    auto expect_value = [&](const char *name, const std::string &cur,
                            std::string &value) {
      std::string prefix = std::string(name) + "=";
      if (cur.rfind(prefix, 0) == 0) {
        value = cur.substr(prefix.size());
        return true;
      }
      if (cur == name) {
        if (i + 1 >= argc) {
          error = std::string("Missing value for ") + name;
          return false;
        }
        value = argv[++i];
        return true;
      }
      return false;
    };
    if (arg == "--long-fuzz") {
      opts.enabled = true;
      continue;
    }
    std::string value;
    if (expect_value("--seconds", arg, value)) {
      if (!parse_u64_arg(value.c_str(), opts.seconds)) {
        error = "Invalid --seconds value: " + value;
        return false;
      }
    } else if (expect_value("--iterations", arg, value)) {
      if (!parse_u64_arg(value.c_str(), opts.iterations)) {
        error = "Invalid --iterations value: " + value;
        return false;
      }
    } else if (expect_value("--seed", arg, value)) {
      if (!parse_u64_arg(value.c_str(), opts.seed)) {
        error = "Invalid --seed value: " + value;
        return false;
      }
      opts.has_seed = true;
    } else if (expect_value("--hang-timeout", arg, value)) {
      if (!parse_u64_arg(value.c_str(), opts.hang_timeout_seconds)) {
        error = "Invalid --hang-timeout value: " + value;
        return false;
      }
    } else if (expect_value("--crash-after", arg, value)) {
      if (!parse_u64_arg(value.c_str(), opts.crash_after)) {
        error = "Invalid --crash-after value: " + value;
        return false;
      }
    } else if (expect_value("--crash-dir", arg, value)) {
      opts.crash_dir = value;
    } else if (opts.enabled) {
      error = "Unknown --long-fuzz option: " + arg;
      return false;
    }
  }
  return true;
}

static void print_long_fuzz_help() {
  std::printf(
      "Usage: test_fuzz --long-fuzz [options]\n"
      "\n"
      "Runs the mutation fuzzer in a supervised child process until stopped "
      "or\n"
      "the configured limit is reached. On a fatal signal the parent writes "
      "the\n"
      "crashing input to the crash directory, generates a core dump with "
      "gcore\n"
      "(when available), and prints their locations. Hangs are detected via a\n"
      "heartbeat timeout and also produce a core dump when possible.\n"
      "\n"
      "Options:\n"
      "  --long-fuzz              Enable the long-running crash-isolated "
      "fuzzer\n"
      "  --seconds N              Stop after N seconds (default: until "
      "Ctrl-C)\n"
      "  --iterations N           Stop after N iterations\n"
      "  --seed N                 PRNG seed (default: time/pid based)\n"
      "  --crash-dir PATH         Directory for crash input/core files\n"
      "  --hang-timeout N         Seconds without progress before declaring a "
      "hang (default 15)\n"
      "  --crash-after N          Deliberately SIGSEGV at iteration N (harness "
      "self-test)\n");
}

static int run_long_fuzz(const long_fuzz_options_t &opts) {
  const uint64_t seed = opts.has_seed
                            ? opts.seed
                            : (monotonic_ns() ^ (uint64_t(getpid()) << 32) ^
                               uint64_t(reinterpret_cast<uintptr_t>(&opts)));
  const std::string gcore = find_gcore();
  const std::string core_pattern = read_core_pattern();
  const bool pause_on_crash = !gcore.empty();

  int pipefd[2];
  if (pipe(pipefd) != 0) {
    std::printf("Could not create crash pipe: %s\n", strerror(errno));
    return 2;
  }
  auto *sh = static_cast<fuzz_shared_t *>(
      mmap(nullptr, sizeof(fuzz_shared_t), PROT_READ | PROT_WRITE,
           MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  if (sh == MAP_FAILED) {
    std::printf("Could not mmap shared fuzz state: %s\n", strerror(errno));
    return 2;
  }
  memset(sh, 0, sizeof(*sh));
  sh->seed = seed;
  sh->heartbeat_ns = monotonic_ns();
  g_fuzz_shared = sh;

  std::printf("Long fuzzing: seed=%llu, seconds=%llu, iterations=%llu, "
              "hang-timeout=%llus, gcore=%s\n",
              (unsigned long long)seed, (unsigned long long)opts.seconds,
              (unsigned long long)opts.iterations,
              (unsigned long long)opts.hang_timeout_seconds,
              gcore.empty() ? "unavailable (using kernel core dump)"
                            : gcore.c_str());
  std::printf("Kernel core_pattern: %s\n", core_pattern.c_str());
  std::fflush(stdout);

  const pid_t parent_pid = getpid();
  const pid_t child = fork();
  if (child < 0) {
    std::printf("Could not fork fuzzer: %s\n", strerror(errno));
    return 2;
  }
  if (child == 0) {
    close(pipefd[0]);
    g_fuzz_crash_pipe = pipefd[1];
    run_long_fuzz_child(seed, opts.iterations, opts.seconds, pause_on_crash,
                        opts.crash_after, parent_pid);
    _exit(2);
  }
  close(pipefd[1]);

  auto now = std::chrono::steady_clock::now();
  auto start = now;
  auto last_change = now;
  auto last_progress_print = now;
  uint64_t last_iteration = 0;
  uint64_t last_heartbeat = sh->heartbeat_ns;

  bool hung = false;
  int crash_signal = 0;
  int child_status = 0;
  bool child_reaped = false;

  while (true) {
    struct pollfd pfd{};
    pfd.fd = pipefd[0];
    pfd.events = POLLIN;
    int pr = poll(&pfd, 1, 100);
    if (pr > 0 && (pfd.revents & POLLIN)) {
      char c = 0;
      if (read(pipefd[0], &c, 1) == 1) {
        crash_signal = static_cast<unsigned char>(c);
        break;
      }
    }

    pid_t w = waitpid(child, &child_status, WNOHANG);
    if (w == child) {
      child_reaped = true;
      if (WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0) {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start);
        auto it = __atomic_load_n(&sh->iteration, __ATOMIC_ACQUIRE);
        const double secs = std::max(0.001, elapsed.count() / 1000.0);
        std::printf("\nLong fuzzing finished cleanly: %llu iterations in "
                    "%.2fs (%.0f iter/s)\n",
                    (unsigned long long)it, secs, double(it) / secs);
        std::fflush(stdout);
        close(pipefd[0]);
        munmap(sh, sizeof(*sh));
        return 0;
      }
      if (WIFSIGNALED(child_status)) {
        crash_signal = WTERMSIG(child_status);
        break;
      }
      // Unexpected exit code.
      crash_signal = 0;
      break;
    }

    now = std::chrono::steady_clock::now();
    const auto it = __atomic_load_n(&sh->iteration, __ATOMIC_ACQUIRE);
    const auto hb = __atomic_load_n(&sh->heartbeat_ns, __ATOMIC_ACQUIRE);
    if (it != last_iteration || hb != last_heartbeat) {
      last_iteration = it;
      last_heartbeat = hb;
      last_change = now;
    }
    if (opts.hang_timeout_seconds > 0 &&
        std::chrono::duration_cast<std::chrono::seconds>(now - last_change)
                .count() >= int64_t(opts.hang_timeout_seconds)) {
      hung = true;
      break;
    }
    if (now - last_progress_print >= 1s) {
      last_progress_print = now;
      const double secs = std::chrono::duration<double>(now - start).count();
      const uint32_t parser_now =
          __atomic_load_n(&sh->parser, __ATOMIC_ACQUIRE);
      std::printf("\rFuzzing... %llu iterations (%.0f/s), last parser: %s   ",
                  (unsigned long long)it, secs > 0 ? double(it) / secs : 0.0,
                  fuzz_parser_names[std::min<uint32_t>(
                      parser_now, uint32_t(std::size(fuzz_parser_names) - 1))]);
      std::fflush(stdout);
    }
  }

  // A crash/hang was detected. Capture the shared state before anything else.
  const auto iteration = __atomic_load_n(&sh->iteration, __ATOMIC_ACQUIRE);
  const auto parser = __atomic_load_n(&sh->parser, __ATOMIC_ACQUIRE);
  const auto len = std::min<size_t>(__atomic_load_n(&sh->len, __ATOMIC_ACQUIRE),
                                    sizeof(sh->input));
  bytes_t input(sh->input, sh->input + len);
  const char *parser_name = fuzz_parser_names[std::min<uint32_t>(
      parser, std::size(fuzz_parser_names) - 1)];

  auto ts = std::time(nullptr);
  std::filesystem::path crashdir;
  if (!opts.crash_dir.empty()) {
    crashdir = std::filesystem::absolute(opts.crash_dir);
  } else {
    crashdir = std::filesystem::current_path() /
               FMT::format("rtpmidid-fuzz-crash-{}-{}", uint64_t(ts), child);
  }
  std::filesystem::create_directories(crashdir);
  auto case_bin = crashdir / "case.bin";
  auto case_txt = crashdir / "case.txt";
  {
    std::ofstream out(case_bin, std::ios::binary);
    out.write(reinterpret_cast<const char *>(input.data()),
              std::streamsize(input.size()));
  }
  {
    std::ofstream out(case_txt);
    out << "result=" << (hung ? "hang" : "crash") << "\n";
    if (!hung) {
      out << "signal=" << crash_signal << " " << signal_name(crash_signal)
          << "\n";
    }
    out << "parser=" << parser << " " << parser_name << "\n";
    out << "iteration=" << iteration << "\n";
    out << "seed=" << seed << "\n";
    out << "len=" << input.size() << "\n";
    out << "core_pattern=" << core_pattern << "\n";
    out << "input_hex=";
    for (size_t i = 0; i < input.size() && i < 4096; i++) {
      out << FMT::format("{:02X}", input[i]);
    }
    out << "\n";
  }

  std::printf("\n\n%s detected at iteration %llu (seed=%llu, parser=%s, "
              "%zu input octets)\n",
              hung ? "HANG" : "CRASH", (unsigned long long)iteration,
              (unsigned long long)seed, parser_name, input.size());
  if (!hung) {
    std::printf("Signal: %s\n", signal_name(crash_signal).c_str());
  }
  std::printf("Crash input saved to: %s\n", case_bin.c_str());
  std::printf("Crash metadata saved to: %s\n", case_txt.c_str());

  bool core_saved = false;
  std::filesystem::path core_path;
  if (!child_reaped && !gcore.empty()) {
    if (dump_core_with_gcore(gcore, child, crashdir, core_path)) {
      core_saved = true;
      std::printf("Core dump saved to: %s\n", core_path.c_str());
    } else {
      std::printf("gcore could not write a core dump (see %s)\n",
                  (crashdir / "gcore.log").c_str());
    }
  }
  if (!child_reaped) {
    kill(child, SIGKILL);
    int ignored_status = 0;
    waitpid(child, &ignored_status, 0);
  }
  if (!core_saved) {
    if (!core_pattern.empty() && core_pattern[0] == '|') {
      std::printf("Kernel core_pattern pipes dumps to: %s\n",
                  core_pattern.c_str());
      std::printf("If using systemd-coredump, inspect with: coredumpctl info "
                  "%d\n",
                  int(child));
    } else {
      std::printf("Kernel core_pattern: %s\n", core_pattern.c_str());
    }
  }
  std::printf("To reproduce, the crashing case is in %s\n", case_bin.c_str());
  std::fflush(stdout);

  close(pipefd[0]);
  munmap(sh, sizeof(*sh));
  return 1;
}

int main(int argc, char **argv) {
  long_fuzz_options_t long_opts;
  std::string long_error;
  if (!parse_long_fuzz_args(argc, argv, long_opts, long_error)) {
    std::printf("test_fuzz: %s\n", long_error.c_str());
    print_long_fuzz_help();
    return 2;
  }
  if (long_opts.enabled) {
    if (long_opts.seconds == 0 && long_opts.iterations == 0 &&
        long_opts.crash_after == 0) {
      // No explicit limit: run until Ctrl-C (PDEATHSIG kills the child on
      // parent exit). This is the normal long fuzzing mode.
    }
    return run_long_fuzz(long_opts);
  }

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

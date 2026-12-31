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

// Writing to a [rawmidi] device: the fd is non-blocking and a device drains at
// its own speed (3125 octets per second on a DIN port), so a long SysEx is
// never taken in one write(). The rest must be written as the device accepts
// it, not dropped.

#include "../src/json.hpp"
#include "../src/local_rawmidi_peer.hpp"
#include "../src/mididata.hpp"
#include "./test_case.hpp"
#include "./test_utils.hpp"
#include "rtpmidid/rtppeer.hpp"
#include <algorithm>
#include <fcntl.h>
#include <rtpmidid/logger.hpp>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

using rtpmididns::local_rawmidi_peer_t;
using rtpmididns::mididata_t;

using bytes_t = std::vector<uint8_t>;

/// A classic bulk dump: F0, 7 bit data, F7.
static bytes_t make_sysex(size_t data_size) {
  bytes_t ret;
  ret.reserve(data_size + 2);
  ret.push_back(0xF0);
  for (size_t i = 0; i < data_size; i++) {
    ret.push_back(uint8_t(i * 7) & 0x7F);
  }
  ret.push_back(0xF7);
  return ret;
}

/**
 * A pipe with the write end non-blocking, like a raw MIDI device: a write
 * bigger than its buffer is short, and the rest has to wait.
 */
class pipe_t {
public:
  int read_fd = -1;
  int write_fd = -1;

  pipe_t() {
    int fds[2];
    ASSERT_EQUAL(::pipe(fds), 0);
    read_fd = fds[0];
    write_fd = fds[1];
    // Both ends non-blocking: the write end like a raw MIDI device (short
    // writes), the read end so the test never blocks waiting for data.
    for (auto fd : {read_fd, write_fd}) {
      auto flags = fcntl(fd, F_GETFL, 0);
      ASSERT_GTE(flags, 0);
      ASSERT_EQUAL(fcntl(fd, F_SETFL, flags | O_NONBLOCK), 0);
    }
  }
  ~pipe_t() {
    if (read_fd >= 0) {
      ::close(read_fd);
    }
    if (write_fd >= 0) {
      ::close(write_fd);
    }
  }
};

/// Reads everything available, waiting a bit for the daemon to write more.
static void drain(int fd, bytes_t &received) {
  uint8_t buffer[4096];
  while (true) {
    auto ret = ::read(fd, buffer, sizeof(buffer));
    if (ret <= 0) {
      return;
    }
    received.insert(received.end(), buffer, buffer + ret);
  }
}

void test_rawmidi_long_sysex_is_written_completely() {
  const auto sysex = make_sysex(128 * 1024);
  pipe_t pipe;

  local_rawmidi_peer_t peer("test", "/dev/snd/midiC0D0");
  // The peer is not opened: use the pipe as the device.
  peer.fd = pipe.write_fd;

  peer.send_midi(0, mididata_t(const_cast<uint8_t *>(sysex.data()),
                               sysex.size(), rtpmidid::now_local()));

  // The first write filled the pipe (64 kB by default) and left the rest
  // pending; the peer writes the rest from its timer as we drain.
  bytes_t received;
  for (int i = 0; i < 200 && received.size() < sysex.size(); i++) {
    drain(pipe.read_fd, received);
    poller_wait_for(std::chrono::milliseconds(5));
  }
  drain(pipe.read_fd, received);

  INFO("Sent {} octets, the pipe got {} back", sysex.size(), received.size());
  ASSERT_EQUAL(received.size(), sysex.size());
  ASSERT_TRUE(std::equal(received.begin(), received.end(), sysex.begin()));

  // The peer closes the fd it was given.
  peer.close();
  pipe.write_fd = -1;
}

/// A short message still goes out on the first write, without any timer.
void test_rawmidi_short_message() {
  pipe_t pipe;
  local_rawmidi_peer_t peer("test", "/dev/snd/midiC0D0");
  peer.fd = pipe.write_fd;

  auto note_on_bin = hex_to_bin("90 40 40");
  bytes_t note_on(note_on_bin.start, note_on_bin.end);
  peer.send_midi(
      0, mididata_t(note_on.data(), note_on.size(), rtpmidid::now_local()));

  bytes_t received;
  drain(pipe.read_fd, received);
  ASSERT_EQUAL(received.size(), 3);
  ASSERT_TRUE(std::equal(received.begin(), received.end(), note_on.begin()));

  peer.close();
  pipe.write_fd = -1;
}

/// A future event waits for its deadline; immediate events never wait behind
/// an already queued future event, and equal deadlines keep insertion order.
void test_rawmidi_timed_queue() {
  pipe_t pipe;
  local_rawmidi_peer_t peer("test", "/dev/snd/midiC0D0");
  peer.fd = pipe.write_fd;

  auto send = [&peer](const bytes_t &bytes, rtpmidid::local_time_t play_at) {
    peer.send_midi(0, mididata_t(const_cast<uint8_t *>(bytes.data()),
                                 bytes.size(), play_at));
  };

  const bytes_t note_a{0x90, 0x41, 0x40};
  const bytes_t note_b{0x90, 0x42, 0x40};
  const bytes_t note_c{0x90, 0x43, 0x40};

  const auto start = rtpmidid::now_local();
  send(note_a, start + std::chrono::milliseconds(120));

  bytes_t received;
  poller_wait_for(std::chrono::milliseconds(35));
  drain(pipe.read_fd, received);
  ASSERT_EQUAL(received.size(), 0u);
  ASSERT_EQUAL(peer.timed_queue.size(), 1u);

  // Immediate event bypasses the future one.
  send(note_b, rtpmidid::now_local());
  drain(pipe.read_fd, received);
  ASSERT_EQUAL(received.size(), note_b.size());
  ASSERT_TRUE(std::equal(received.begin(), received.end(), note_b.begin()));

  // The future event arrives around its deadline, after the immediate one.
  poller_wait_until(
      [&]() {
        drain(pipe.read_fd, received);
        return received.size() >= note_a.size() + note_b.size();
      },
      std::chrono::milliseconds(500));
  const double elapsed_ms =
      std::chrono::duration<double, std::milli>(rtpmidid::now_local() - start)
          .count();
  ASSERT_GTE(elapsed_ms, 100.0);
  ASSERT_TRUE(std::equal(received.begin(), received.begin() + note_b.size(),
                         note_b.begin()));
  ASSERT_TRUE(std::equal(received.begin() + note_b.size(), received.end(),
                         note_a.begin()));
  auto status = peer.status();
  ASSERT_TRUE(status.playout.has_value());
  ASSERT_EQUAL(status.playout->executed_events.value_or(0), 2u);
  ASSERT_EQUAL(status.playout->queue_depth.value_or(-1), 0);

  // Equal deadlines keep the insertion order (stable tie-breaker).
  const auto same_time = rtpmidid::now_local() + std::chrono::milliseconds(60);
  send(note_a, same_time);
  send(note_c, same_time);
  bytes_t ordered;
  poller_wait_until(
      [&]() {
        drain(pipe.read_fd, ordered);
        return ordered.size() >= note_a.size() + note_c.size();
      },
      std::chrono::milliseconds(500));
  ASSERT_EQUAL(ordered.size(), note_a.size() + note_c.size());
  // First is note_a, then note_c.
  ASSERT_EQUAL(ordered[1], note_a[1]);
  ASSERT_EQUAL(ordered[4], note_c[1]);

  peer.close();
  pipe.write_fd = -1;
}

/// Known limitation (accepted): future events already handed to a sink are not
/// cancelled when the receiving session ends. session_end() emits its NoteOff
/// immediately while the future NoteOn is still queued, so it fires later
/// (ghost/stuck-note risk).
void test_no_cancellation_queued_future_event_still_plays() {
  pipe_t pipe;
  local_rawmidi_peer_t sink("test", "/dev/snd/midiC0D0");
  sink.fd = pipe.write_fd;

  rtpmidid::rtppeer_t peer("test");
  rtpmidid::playout_config_t cfg;
  cfg.strategy = rtpmidid::playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 100.0;
  peer.configure_playout(cfg);
  auto connect_msg = hex_to_bin("FF FF 'IN'"
                                "0000 0002"
                                "'FA57' 'BEEF'"
                                "'testing' 00");
  peer.data_ready(connect_msg, rtpmidid::rtppeer_t::CONTROL_PORT);
  auto connect_msg2 = hex_to_bin("FF FF 'IN'"
                                 "0000 0002"
                                 "'FA57' 'BEEF'"
                                 "'testing' 00");
  peer.data_ready(connect_msg2, rtpmidid::rtppeer_t::MIDI_PORT);

  auto connection =
      peer.midi_event.connect([&](const rtpmidid::io_bytes_reader &data,
                                  rtpmidid::local_time_t play_at) {
        sink.send_midi(0, mididata_t{data, play_at});
      });

  // NoteOn C4, sequence 0, timestamp 0: lands 100 ms in the rawmidi queue.
  peer.data_ready(hex_to_bin("[1000 0001] [0110 0001] "
                             "00 00"
                             "00 00 00 00"
                             "'BEEF'"
                             "03 90 48 40"),
                  rtpmidid::rtppeer_t::MIDI_PORT);

#if LIBRTPMIDID_ENABLE_JOURNALING
  // Session ends before the future NoteOn is due: session_end() emits NoteOff
  // at now_local(), which goes out immediately.
  peer.reset();

  bytes_t received;
  drain(pipe.read_fd, received);
  ASSERT_EQUAL(received.size(), 3u);
  ASSERT_EQUAL(received[0], 0x80);
  ASSERT_EQUAL(received[1], 0x48);

  // The already queued NoteOn is *not* cancelled and executes later.
  poller_wait_until(
      [&]() {
        drain(pipe.read_fd, received);
        return received.size() >= 6;
      },
      std::chrono::milliseconds(500));
  ASSERT_EQUAL(received.size(), 6u);
  ASSERT_EQUAL(received[3], 0x90);
  ASSERT_EQUAL(received[4], 0x48);
  ASSERT_EQUAL(received[5], 0x40);
#else
  // Without journaling there is no session_end() clean-up; the queued event
  // still plays.
  peer.reset();
  bytes_t received;
  poller_wait_until(
      [&]() {
        drain(pipe.read_fd, received);
        return received.size() >= 3;
      },
      std::chrono::milliseconds(500));
  ASSERT_EQUAL(received.size(), 3u);
  ASSERT_EQUAL(received[0], 0x90);
  ASSERT_EQUAL(received[1], 0x48);
  ASSERT_EQUAL(received[2], 0x40);
#endif

  sink.close();
  pipe.write_fd = -1;
}

void test_rawmidi_rejects_non_rawmidi_paths() {
  for (const char *path :
       {"/dev/null", "/tmp/midiC0D0", "/dev/snd/midiC0D0/../../etc/passwd",
        "/dev/snd/midiC", "/dev/snd/midiC0", "/dev/snd/midiC0D"}) {
    bool rejected = false;
    try {
      local_rawmidi_peer_t peer("test", path);
    } catch (const std::exception &) {
      rejected = true;
    }
    ASSERT_TRUE(rejected);
  }
  // Well-formed rawmidi paths are accepted even if the device is absent.
  local_rawmidi_peer_t peer("test", "/dev/snd/midiC12D3");
  ASSERT_TRUE(peer.status().status.value_or("") == "closed");
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_rawmidi_long_sysex_is_written_completely),
      TEST(test_rawmidi_short_message),
      TEST(test_rawmidi_timed_queue),
      TEST(test_no_cancellation_queued_future_event_still_plays),
      TEST(test_rawmidi_rejects_non_rawmidi_paths),
  };

  testcase.run(argc, argv);
  return testcase.exit_code();
}

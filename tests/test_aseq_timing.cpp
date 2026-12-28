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

// ALSA sequencer sink: future play_at deadlines are scheduled on the ALSA
// queue, due events stay direct, and the queue is created and cleaned up.

#include "../src/aseq.hpp"
#include "../src/json.hpp"
#include "../src/mididata.hpp"
#include "./test_case.hpp"
#include "./test_utils.hpp"
#include <chrono>
#include <rtpmidid/logger.hpp>

using namespace rtpmididns;
using namespace std::chrono_literals;

static void setup_pair(std::shared_ptr<aseq_t> &source,
                       std::shared_ptr<aseq_t> &dest, uint8_t &src_port,
                       uint8_t &dst_port) {
  source = std::make_shared<aseq_t>("playout-source-test");
  dest = std::make_shared<aseq_t>("playout-dest-test");
  src_port = source->create_port("source-port");
  dst_port = dest->create_port("dest-port");
  auto conn = source->connect({source->client_id, src_port},
                              {dest->client_id, dst_port});
  (void)conn;
}

void test_alsa_schedules_future_event() {
  std::shared_ptr<aseq_t> source;
  std::shared_ptr<aseq_t> dest;
  uint8_t src_port = 0;
  uint8_t dst_port = 0;
  try {
    setup_pair(source, dest, src_port, dst_port);
  } catch (const alsa_connect_exception &e) {
    INFO("Skipping test as ALSA sequencer is not available: {}", e.what());
    return;
  }
  ASSERT_GTE(source->queue, 0);

  int received = 0;
  local_time_t received_at{};
  uint8_t received_note = 0;
  auto connection =
      dest->midi_event[dst_port].connect([&](snd_seq_event_t *ev) {
        if (ev->type == SND_SEQ_EVENT_NOTEON) {
          received++;
          received_at = now_local();
          received_note = ev->data.note.note;
        }
      });

  mididata_to_alsaevents_t encoder;
  const auto start = now_local();
  const auto play_at = start + 120ms;
  uint8_t note[3] = {0x90, 0x40, 0x40};
  mididata_t data(note, sizeof(note), play_at);
  source->send_midi_to_subs(src_port, encoder, data);

  poller_wait_for(30ms);
  ASSERT_EQUAL(received, 0);

  poller_wait_until([&]() { return received > 0; }, 500ms);
  ASSERT_EQUAL(received, 1);
  ASSERT_EQUAL(received_note, 0x40);
  const double elapsed_ms =
      std::chrono::duration<double, std::milli>(received_at - start).count();
  ASSERT_GTE(elapsed_ms, 90.0);
  ASSERT_LTE(elapsed_ms, 300.0);

  auto status = source->playout_status();
  ASSERT_GTE(status["executed_events"].get<uint64_t>(), 1u);
  ASSERT_EQUAL(status["schedule_failures"].get<uint64_t>(), 0u);
  ASSERT_EQUAL(status["fallback_to_direct"].get<uint64_t>(), 0u);
}

void test_alsa_direct_event_is_immediate() {
  std::shared_ptr<aseq_t> source;
  std::shared_ptr<aseq_t> dest;
  uint8_t src_port = 0;
  uint8_t dst_port = 0;
  try {
    setup_pair(source, dest, src_port, dst_port);
  } catch (const alsa_connect_exception &e) {
    INFO("Skipping test as ALSA sequencer is not available: {}", e.what());
    return;
  }

  int received = 0;
  local_time_t received_at{};
  auto connection =
      dest->midi_event[dst_port].connect([&](snd_seq_event_t *ev) {
        if (ev->type == SND_SEQ_EVENT_NOTEON) {
          received++;
          received_at = now_local();
        }
      });

  mididata_to_alsaevents_t encoder;
  const auto start = now_local();
  uint8_t note[3] = {0x90, 0x41, 0x40};
  const auto play_at = start - 5ms; // already due: direct path
  mididata_t data(note, sizeof(note), play_at);
  source->send_midi_to_subs(src_port, encoder, data);

  poller_wait_until([&]() { return received > 0; }, 200ms);
  ASSERT_EQUAL(received, 1);
  const double elapsed_ms =
      std::chrono::duration<double, std::milli>(received_at - start).count();
  ASSERT_LT(elapsed_ms, 80.0);
  auto status = source->playout_status();
  ASSERT_GTE(status["executed_events"].get<uint64_t>(), 1u);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_alsa_schedules_future_event),
      TEST(test_alsa_direct_event_is_immediate),
  };
  testcase.run(argc, argv);
  return testcase.exit_code();
}

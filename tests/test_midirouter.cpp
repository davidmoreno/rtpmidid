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

#include "../src/aseq.hpp"
#include "../src/factory.hpp"
#include "../src/json.hpp"
#include "../src/local_alsa_multi_listener.hpp"
#include "../src/mididata.hpp"
#include "../src/midipeer.hpp"
#include "../src/midirouter.hpp"
#include "../src/network_rtpmidi_listener.hpp"
#include "../src/utils.hpp"
#include "../tests/test_case.hpp"
#include "rtpmidid/iobytes.hpp"
#include "rtpmidid/rtppeer.hpp"
#include "test_utils.hpp"
#include <alsa/seq_event.h>
#include <alsa/seqmid.h>
#include <memory>

class test_midiio_t : public rtpmididns::midipeer_t {
public:
  rtpmidid::io_bytes_managed recv;
  rtpmidid::io_bytes_writer writer;
  test_midiio_t() : recv(1024), writer(recv) {}

  void send_midi(rtpmididns::midipeer_id_t from,
                 const rtpmididns::mididata_t &data) override {
    DEBUG("Data at {} to {}", (void *)data.start, (void *)data.end);
    DEBUG("{} got some data: {}", (void *)this, data.size());
    ASSERT_LT((void *)data.start, (void *)data.end);
    writer.copy_from(data);
  }
  const char *get_type() const override { return "test_midiio_t"; }

  rtpmididns::json_t status() override { return rtpmididns::json_t{}; }
};

rtpmididns::network_rtpmidi_listener_t::network_rtpmidi_listener_t(
    const std::string &name, const std::string &udp_port)
    : server(name, "15005") {}
rtpmididns::network_rtpmidi_listener_t::~network_rtpmidi_listener_t() {}

void rtpmididns::network_rtpmidi_listener_t::send_midi(midipeer_id_t from,
                                                       const mididata_t &) {}
rtpmididns::json_t rtpmididns::network_rtpmidi_listener_t::status() {
  return rtpmididns::json_t{};
}

// rtpmididns::alsapeer_t::alsapeer_t(const std::string &name,
//                                    rtpmidid::aseq &seq_)
//     : seq(seq_) {}

// rtpmididns::alsapeer_t::~alsapeer_t(){};

// void rtpmididns::alsapeer_t::send_midi(midipeer_id_t from, const mididata_t
// &) {
// }

// rtpmididns::rtpmidiserver_t::rtpmidiserver_t(const std::string &name) {}
// void rtpmididns::rtpmidiserver_t::send_midi(midipeer_id_t from,
//                                             const mididata_t &) {}

std::shared_ptr<rtpmididns::midipeer_t>
rtpmididns::make_network_rtpmidi_listener(const std::string &name,
                                          const std::string &udp_port) {
  return std::make_shared<test_midiio_t>();
}
// std::shared_ptr<rtpmididns::midipeer_t>
// rtpmididns::make_local_alsa_peer(const std::string &name,
//                           std::shared_ptr<rtpmidins::aseq_t> seq) {
//   return std::make_shared<test_midiio_t>();
// }

void test_basic_midirouter() {
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto peera = std::make_shared<test_midiio_t>();
  auto peerb = std::make_shared<test_midiio_t>();
  auto peerA = router->add_peer(peera);
  auto peerB = router->add_peer(peerb);

  router->connect(peerA, peerB);
  auto mididata = hex_to_bin("90 64 7F");
  auto data = rtpmididns::mididata_t(mididata.start, mididata.size(),
                                     rtpmididns::now_local());

  router->send_midi(peerA, data);

  ASSERT_EQUAL(peera->writer.pos(), 0);

  DEBUG("GOT {} bytes", peerb->writer.pos());
  ASSERT_EQUAL(peerb->writer.pos(), 3);
}

void test_midirouter_from_alsa() {
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  std::shared_ptr<rtpmididns::aseq_t> aseq;
  try {
    aseq = std::make_shared<rtpmididns::aseq_t>("Test");
  } catch (rtpmididns::alsa_connect_exception &exc) {
    ERROR("ALSA CONNECT EXCEPTION: {}", exc.what());
    INFO("Skipping test as ALSA is not available.");
    return;
  }

  auto alsanetwork =
      std::make_shared<rtpmididns::local_alsa_multi_listener_t>("test", aseq);
  router->add_peer(alsanetwork);

  // This must have created a rtpmidid network connection
  auto rtpmidinetwork_id =
      alsanetwork->new_alsa_connection({aseq->client_id, 0}, "KB01");
  ASSERT_GT(rtpmidinetwork_id, 0);
  rtpmididns::mididata_to_alsaevents_t mididata_to_alsaevents;
  auto mididata =
      hex_to_bin("90 64 7F"); // Tis must be in a variable to outlive its use
  auto data = rtpmidid::io_bytes_reader(mididata);
  mididata_to_alsaevents.mididata_to_evs_f(
      data, [&alsanetwork, &aseq](snd_seq_event_t *ev) {
        // proper source
        ev->source.client = aseq->client_id;
        ev->source.port = 0;
        // This test the encoder works
        ASSERT_EQUAL(ev->type, SND_SEQ_EVENT_NOTEON);
        alsanetwork->alsaseq_event(ev);

        // unknown source
        ev->source.client = 120;
        ev->source.port = 0;
        alsanetwork->alsaseq_event(ev);
      });

  rtpmididns::midipeer_t *midipeer =
      router->peers[rtpmidinetwork_id].peer.get();
  ASSERT_TRUE(midipeer);
  test_midiio_t *rtppeer = dynamic_cast<test_midiio_t *>(midipeer);
  // rtppeer->writer.print_hex();
  ASSERT_TRUE(rtppeer);
  ASSERT_EQUAL(rtppeer->writer.pos(), 3);
}

void test_midirouter_for_each_peer() {
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  std::shared_ptr<rtpmididns::aseq_t> aseq;
  try {
    aseq = std::make_shared<rtpmididns::aseq_t>("Test");
  } catch (rtpmididns::alsa_connect_exception &exc) {
    ERROR("ALSA CONNECT EXCEPTION: {}", exc.what());
    INFO("Skipping test as ALSA is not available.");
    return;
  }
  auto alsanetwork =
      std::make_shared<rtpmididns::local_alsa_multi_listener_t>("test", aseq);
  auto midiio = std::make_shared<test_midiio_t>();

  router->add_peer(alsanetwork);
  router->add_peer(midiio);

  int count = 0;
  router->for_each_peer<rtpmididns::midipeer_t>(
      [&count](auto peer) { count++; });
  ASSERT_EQUAL(count, 2);

  count = 0;
  router->for_each_peer<test_midiio_t>([&count, &midiio](auto peer) {
    count++;
    ASSERT_EQUAL((void *)peer, (void *)midiio.get());
  });
  ASSERT_EQUAL(count, 1);

  count = 0;
  router->for_each_peer<rtpmididns::local_alsa_multi_listener_t>(
      [&count, &alsanetwork](auto peer) {
        count++;

        ASSERT_EQUAL((void *)peer, (void *)alsanetwork.get());
      });
  ASSERT_EQUAL(count, 1);
}

class test_signal_t : public rtpmididns::midipeer_t {
public:
  int connections = 0;
  void send_midi(rtpmididns::midipeer_id_t from,
                 const rtpmididns::mididata_t &) override {}
  const char *get_type() const override { return "test_signal_t"; }
  rtpmididns::json_t status() override { return rtpmididns::json_t{}; }

  void event(rtpmididns::midipeer_event_e event,
             rtpmididns::midipeer_id_t from) override {
    switch (event) {
    case rtpmididns::midipeer_event_e::CONNECTED_ROUTER:
      connected(from);
      break;
    case rtpmididns::midipeer_event_e::DISCONNECTED_ROUTER:
      disconnected(from);
      break;
    default:
      break;
    }
    // Default behaviour, logging
    rtpmididns::midipeer_t::event(event, from);
  };

  void connected(rtpmididns::midipeer_id_t to) { connections++; }
  void disconnected(rtpmididns::midipeer_id_t from) { connections--; }
};

void test_connect_disconnect_signals() {
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto peera = std::make_shared<test_signal_t>();
  auto peerb = std::make_shared<test_signal_t>();

  router->add_peer(peera);
  router->add_peer(peerb);

  DEBUG("One connection");
  router->connect(peera->peer_id, peerb->peer_id);
  ASSERT_EQUAL(peera->connections, 1);
  ASSERT_EQUAL(peerb->connections, 1);
  ASSERT_EQUAL(router->peers[peera->peer_id].send_to.size(), 1);
  ASSERT_EQUAL(router->peers[peera->peer_id].send_to[0], peerb->peer_id);
  ASSERT_EQUAL(router->peers[peerb->peer_id].send_to.size(), 0);

  DEBUG("Remove one connection");
  router->disconnect(peera->peer_id, peerb->peer_id);
  ASSERT_EQUAL(peera->connections, 0);
  ASSERT_EQUAL(peerb->connections, 0);

  DEBUG("Bi-directional connections");
  router->connect(peera->peer_id, peerb->peer_id);
  router->connect(peerb->peer_id, peera->peer_id);
  ASSERT_EQUAL(peera->connections, 2);
  ASSERT_EQUAL(peerb->connections, 2);

  DEBUG("Remove the peer, removes all connections");
  router->remove_peer(peera->peer_id);
  ASSERT_EQUAL(peera->connections, 0);
  ASSERT_EQUAL(peerb->connections, 0);
}

void test_peer_status_includes_playout_stats() {
  rtpmidid::rtppeer_t peer("status-test");
  rtpmidid::playout_config_t cfg;
  cfg.strategy = rtpmidid::playout_strategy_e::fixed;
  cfg.fixed_buffer_ms = 250.0;
  peer.configure_playout(cfg);
  auto status = rtpmididns::peer_status(peer);
  ASSERT_TRUE(status.contains("playout"));
  ASSERT_EQUAL(status["playout"]["strategy"].get<std::string>(), "fixed");
  ASSERT_TRUE(status["playout"].contains("buffer_ms"));
  ASSERT_TRUE(status["playout"].contains("excess_delay_p95_ms"));
  ASSERT_TRUE(status["playout"].contains("playout_latency_p99_ms"));
  ASSERT_TRUE(status["playout"].contains("late_events"));
  ASSERT_TRUE(status["playout"].contains("events_timed"));
  ASSERT_TRUE(status.contains("rtp_output"));
  ASSERT_TRUE(status["rtp_output"].contains("forwarded_events"));
  ASSERT_TRUE(status["rtp_output"].contains("monotonic_clamps"));
  ASSERT_TRUE(status["rtp_output"].contains("max_forwarded_delay_ms"));

  auto &journal = peer.recovery_journal.stats;
  journal.journals_received = 3;
  journal.journals_sent = 4;
  journal.losses = 2;
  journal.out_of_order = 1;
  journal.malformed = 1;
  journal.notes_repaired_on = 5;
  journal.notes_repaired_off = 6;
  journal.notes_skipped = 7;
  journal.notes_unknown = 8;
  journal.notes_silenced = 2;
  journal.controllers_repaired = 9;
  journal.pitch_bends_repaired = 10;
  journal.program_changes_repaired = 11;
  journal.guard_packets = 12;
  journal.feedback_sent = 13;
  journal.feedback_received = 14;
  status = rtpmididns::peer_status(peer);
  ASSERT_TRUE(status.contains("journal"));
  const auto &jstatus = status["journal"];
  ASSERT_EQUAL(jstatus["enabled"].get<bool>(),
               rtpmidid::recovery_journal_t::journaling_compiled_in);
  ASSERT_EQUAL(jstatus["journals_received"].get<uint32_t>(), 3u);
  ASSERT_EQUAL(jstatus["journals_sent"].get<uint32_t>(), 4u);
  ASSERT_EQUAL(jstatus["losses"].get<uint32_t>(), 2u);
  ASSERT_EQUAL(jstatus["out_of_order"].get<uint32_t>(), 1u);
  ASSERT_EQUAL(jstatus["malformed"].get<uint32_t>(), 1u);
  ASSERT_EQUAL(jstatus["notes_repaired_on"].get<uint32_t>(), 5u);
  ASSERT_EQUAL(jstatus["notes_repaired_off"].get<uint32_t>(), 6u);
  ASSERT_EQUAL(jstatus["notes_skipped"].get<uint32_t>(), 7u);
  ASSERT_EQUAL(jstatus["notes_unknown"].get<uint32_t>(), 8u);
  ASSERT_EQUAL(jstatus["notes_silenced"].get<uint32_t>(), 2u);
  ASSERT_EQUAL(jstatus["controllers_repaired"].get<uint32_t>(), 9u);
  ASSERT_EQUAL(jstatus["pitch_bends_repaired"].get<uint32_t>(), 10u);
  ASSERT_EQUAL(jstatus["program_changes_repaired"].get<uint32_t>(), 11u);
  ASSERT_EQUAL(jstatus["guard_packets"].get<uint32_t>(), 12u);
  ASSERT_EQUAL(jstatus["feedback_sent"].get<uint32_t>(), 13u);
  ASSERT_EQUAL(jstatus["feedback_received"].get<uint32_t>(), 14u);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_basic_midirouter),
      TEST(test_midirouter_from_alsa),
      TEST(test_midirouter_for_each_peer),
      TEST(test_connect_disconnect_signals),
      TEST(test_peer_status_includes_playout_stats),
  };

  testcase.run(argc, argv);
  return testcase.exit_code();
}

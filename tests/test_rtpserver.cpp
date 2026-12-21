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

#include "../tests/test_case.hpp"
#include "../tests/test_utils.hpp"
#include "rtpmidid/iobytes.hpp"
#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtpserver.hpp>

auto connect_msg = hex_to_bin("FF FF 'IN'"
                              "0000 0002"    // Protocol
                              "00 12 34 00"  // Initiator
                              "00 BE EF 00"  // SSRC
                              "'first' 00"); // Name
auto disconnect_msg = hex_to_bin("FF FF 'BY'"
                                 "0000 0002"
                                 "00 12 34 00"
                                 "00 BE EF 00"
                                 "'first' 00");

// Note on 60, vel 7f
auto midi_msg = hex_to_bin("80 61"
                           "0000"          // seq nr
                           "0000 0000"     // timestamp
                           "00 BE EF 00"   // dest SSRC -- will be changed
                           "03 90 60 7f"); // Lenght + data

// Another peer
auto connect_msg2 = hex_to_bin("FF FF 'IN'"
                               "0000 0002"
                               "00 56 78 00"
                               "00 DE EB 00"
                               "'second' 00");
auto disconnect_msg2 = hex_to_bin("FF FF 'BY'"
                                  "0000 0002"
                                  "00 56 78 00"
                                  "00 DE EB 00");

void test_several_connect_to_server() {
  // random port
  rtpmidid::rtpserver_t server("test", "0");

  DEBUG("Server port is {}", server.port());

  test_client_t control_client(0, server.port());
  test_client_t midi_client(control_client.local_port + 1, server.port() + 1);

  control_client.send(connect_msg);
  midi_client.send(connect_msg);

  // wait 1 event loop cycle (all pending events)
  ASSERT_EQUAL(server.peers.size(), 1);

  // And reverse order, first arrives the midi event
  test_client_t control_client2(0, server.port());
  test_client_t midi_client2(control_client2.local_port + 1, server.port() + 1);

  midi_client2.send(connect_msg2);
  control_client2.send(connect_msg2);

  ASSERT_EQUAL(server.peers.size(), 2);
  for ([[maybe_unused]] auto &x : server.peers) {
    DEBUG("PEER {:#04x} - {}", x.peer->initiator_id, (void *)&x);
    DEBUG("InitID {:#04x}, SSRC local {:#04x} remote {:#04x} ",
          x.peer->initiator_id, x.peer->local_ssrc, x.peer->remote_ssrc);
  }
  ASSERT_EQUAL(server.peers.size(), 2);

  for (auto &peer : server.peers) {
    ASSERT_TRUE(peer.peer->is_connected());
  }

  INFO("Send disconnect");
  control_client.send(disconnect_msg2);
  DEBUG("{} peers", server.peers.size());
  ASSERT_EQUAL(server.peers.size(), 2);
  midi_client.send(disconnect_msg2);
  DEBUG("{} peers", server.peers.size());
  ASSERT_EQUAL(server.peers.size(), 1);

  // Should do nothing, no add, no remove
  midi_client.send(disconnect_msg2); // This may provoke a warning, but can be
                                     // sent by remote side

  DEBUG("{} {} {}", (void *)&server, server.peers.size(), server.peers.size());
  ASSERT_EQUAL(server.peers.size(), 1);

  // Disconnect reverse order, same result
  midi_client.send(disconnect_msg);
  control_client.send(disconnect_msg); // This may provoke a warning, but can
                                       // be sent by remote side

  for ([[maybe_unused]] auto &x : server.peers) {
    DEBUG("TIP FOR ERROR: STILL HERE? PEER {:#04x} - {}", x.peer->initiator_id,
          (void *)&x.peer);
    DEBUG("TIP FOR ERROR: STILL HERE? InitID {:#04x}, SSRC local {:#04x} "
          "remote {:#04x} ",
          x.peer->initiator_id, x.peer->local_ssrc, x.peer->remote_ssrc);
  }

  ASSERT_EQUAL(server.peers.size(), 0);
}

void test_connect_disconnect_send() {
  rtpmidid::rtpserver_t server("test", "0");

  test_client_t control_client(0, server.port());
  test_client_t midi_client(control_client.local_port + 1, server.port() + 1);

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_event_c1 =
      server.midi_event.connect([&midi_io](const rtpmidid::io_bytes &pb) {
        midi_io.copy_from(pb.start, pb.size());
      });

  control_client.send(connect_msg);
  midi_client.send(connect_msg);

  // Fix midi_msg destination
  // auto peer = server.initiator_to_peer.begin()->second;
  // DEBUG("Server's SSRC {:04X}", peer->local_ssrc);
  // auto writer = rtpmidid::io_bytes_writer(midi_msg);
  // writer.seek(8);
  // writer.write_uint32(peer->local_ssrc);

  // This I receive
  midi_client.send(midi_msg);
  DEBUG("Got {} bytes of events", midi_io.pos());
  ASSERT_EQUAL(midi_io.pos(), 3);
  ASSERT_EQUAL(midi_io.data[0], 0x90);
  ASSERT_EQUAL(midi_io.data[1], 0x60);
  ASSERT_EQUAL(midi_io.data[2], 0x7f);

  control_client.send(disconnect_msg);
  midi_client.send(disconnect_msg);

  // Leaving the session silences the sounding note: the NoteOn, then its
  // NoteOff, and nothing else.
  ASSERT_EQUAL(midi_io.pos(), 6);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x60);
  ASSERT_EQUAL(midi_io.data[5], 0x00);

  // This should not
  midi_client.send(midi_msg);

  ASSERT_EQUAL(midi_io.pos(), 6);
}

// Same initiator token, same remote name, but a new remote SSRC: the peer
// restarted its session on the same address (issue #143).
auto connect_msg_same_peer_new_ssrc = hex_to_bin("FF FF 'IN'"
                                                 "0000 0002"
                                                 "00 12 34 00"
                                                 "00 DE AD 00"
                                                 "'first' 00");

static std::string command_of(const rtpmidid::io_bytes_reader &data) {
  if (data.size() < 4)
    return "";
  return std::string(reinterpret_cast<const char *>(data.start + 2), 2);
}

// A peer that re-sends IN on the same address and control port is the same
// peer: no new connection, no new listeners, no new ALSA port above. This is
// what made issue #143 grow without limit.
void test_duplicate_in_is_not_a_new_connection() {
  rtpmidid::rtpserver_t server("test", "0");

  int connected_events = 0;
  auto connection = server.status_change_event.connect(
      [&connected_events](std::shared_ptr<rtpmidid::rtppeer_t>,
                          rtpmidid::rtppeer_t::status_e status) {
        if (status == rtpmidid::rtppeer_t::CONNECTED)
          connected_events++;
      });

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);

  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));

  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(connected_events, 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);

  // Retry the handshake, as a peer does when an OK is lost, as many times as
  // needed: nothing may be created.
  for (int i = 0; i < 3; i++) {
    control.send(
        rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
    midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  }

  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(connected_events, 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);
}

// A peer that does send the same token always, but retries from a new source
// port, is a new attempt: the OK must go to the new address, so it can
// complete.
void test_in_from_new_port_is_a_new_peer() {
  rtpmidid::rtpserver_t server("test", "0");

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);

  // Same token, new source ports.
  test_client_t control2(0, server.port());
  test_client_t midi2(control2.local_port + 1, server.port() + 1);
  control2.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));

  ASSERT_EQUAL(server.peers.size(), 2);
  bool found_new = false;
  for (auto &peer : server.peers) {
    if (peer.address.port() == control2.local_port) {
      found_new = true;
      ASSERT_EQUAL(peer.peer->status,
                   rtpmidid::rtppeer_t::status_e::CONTROL_CONNECTED);
    }
  }
  ASSERT_TRUE(found_new);

  // And the reply went to the new port, not to the old peer.
  rtpmidid::io_bytes_static<64> response;
  rtpmidid::io_bytes_reader response_reader(response.start, response.size());
  control2.recv(std::move(response_reader));
  ASSERT_EQUAL(command_of(response_reader), "OK");

  midi2.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 2);
  for (auto &peer : server.peers) {
    if (peer.address.port() == control2.local_port) {
      ASSERT_EQUAL(peer.peer->status, rtpmidid::rtppeer_t::status_e::CONNECTED);
    }
  }
}

// The MIDI IN may arrive first. The peer is the same, and it must be stored
// with the control address: outgoing MIDI data is sent to control + 1.
void test_midi_in_first_keeps_control_address() {
  rtpmidid::rtpserver_t server("test", "0");

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);

  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->remote_address.port(), control.local_port);
  ASSERT_EQUAL(server.peers[0].address.port(), control.local_port);

  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);
  // Sending MIDI to the peer must not turn the stored address into the data
  // address.
  ASSERT_EQUAL(server.peers[0].address.port(), control.local_port);

  rtpmidid::io_bytes_static<64> midi_out;
  rtpmidid::io_bytes_reader data(midi_msg.start, midi_msg.size());
  server.peers[0].peer->send_midi(data);
  rtpmidid::io_bytes_reader midi_reader(midi_out.start, midi_out.size());
  midi.recv(std::move(midi_reader));
  ASSERT_GTE(midi_reader.size(), 16);
  ASSERT_EQUAL(server.peers[0].address.port(), control.local_port);
}

// Peers that always send the same token (0 is common) must still be told apart
// by their address.
void test_same_token_other_ip_is_a_new_peer() {
  rtpmidid::rtpserver_t server("test", "0");

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);

  test_client_t control2(0, server.port(), "127.0.0.2");
  test_client_t midi2(control2.local_port + 1, server.port() + 1, "127.0.0.2");
  control2.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi2.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));

  ASSERT_EQUAL(server.peers.size(), 2);
  bool found_other_ip = false;
  for (auto &peer : server.peers) {
    if (peer.address.ip() == "::ffff:127.0.0.2")
      found_other_ip = true;
  }
  ASSERT_TRUE(found_other_ip);
}

// The same peer restarting its stream (same address and token, new SSRC) keeps
// the connection, but the old stream state is dropped: notes still sounding are
// silenced, so the new session does not inherit them.
void test_restart_same_connection_resets_stream() {
  rtpmidid::rtpserver_t server("test", "0");

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_connection =
      server.midi_event.connect([&midi_io](const rtpmidid::io_bytes &pb) {
        midi_io.copy_from(pb.start, pb.size());
      });

  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(midi_msg.start, midi_msg.size()));
  ASSERT_EQUAL(midi_io.pos(), 3);

  // A retransmitted IN with the same SSRC is the same session: no reset.
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(midi_io.pos(), 3);
  ASSERT_EQUAL(server.peers.size(), 1);

  // The remote restarted the stream on the same connection.
  control.send(
      rtpmidid::io_bytes_reader(connect_msg_same_peer_new_ssrc.start,
                                connect_msg_same_peer_new_ssrc.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg_same_peer_new_ssrc.start,
                                      connect_msg_same_peer_new_ssrc.size()));

  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);
  // The note that was sounding got its NoteOff.
  ASSERT_EQUAL(midi_io.pos(), 6);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x60);
  ASSERT_EQUAL(midi_io.data[5], 0x00);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_several_connect_to_server),
      TEST(test_connect_disconnect_send),
      TEST(test_duplicate_in_is_not_a_new_connection),
      TEST(test_in_from_new_port_is_a_new_peer),
      TEST(test_midi_in_first_keeps_control_address),
      TEST(test_same_token_other_ip_is_a_new_peer),
      TEST(test_restart_same_connection_resets_stream),
  };

  testcase.run(argc, argv);

  return testcase.exit_code();
}

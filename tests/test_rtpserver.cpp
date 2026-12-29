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
#include <chrono>
#include <netinet/in.h>
#include <rtpmidid/network_monitor.hpp>
#include <rtpmidid/networkaddress.hpp>
#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtpserver.hpp>
#include <rtpmidid/rtpserverpeer.hpp>
#include <sys/socket.h>

using namespace std::chrono_literals;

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

// Keepalive from the peer: count 2, so the peer only measures latency and
// sends no response.
auto ck_msg = hex_to_bin("FF FF 'CK'"
                         "00 BE EF 00"           // Remote SSRC
                         "02 00 0000"            // Count 2, pad
                         "0000 0000 0000 0000"   // ck1
                         "0000 0000 0000 0000"); // ck2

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
  auto midi_event_c1 = server.midi_event.connect(
      [&midi_io](const rtpmidid::io_bytes &pb, rtpmidid::local_time_t) {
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

#if LIBRTPMIDID_ENABLE_JOURNALING
  // Leaving the session silences the sounding note: the NoteOn, then its
  // NoteOff, and nothing else.
  ASSERT_EQUAL(midi_io.pos(), 6);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x60);
  ASSERT_EQUAL(midi_io.data[5], 0x00);
#else
  ASSERT_EQUAL(midi_io.pos(), 3);
#endif

  // This should not
  midi_client.send(midi_msg);

#if LIBRTPMIDID_ENABLE_JOURNALING
  ASSERT_EQUAL(midi_io.pos(), 6);
#else
  ASSERT_EQUAL(midi_io.pos(), 3);
#endif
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
  server.peers[0].peer->send_midi(data, rtpmidid::now_local());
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
  // Compare the two addresses instead of a formatted string: the textual form
  // depends on the socket family (a dual-stack socket shows IPv4 as
  // ::ffff:a.b.c.d), and this needs no assumption beyond 127/8 being local.
  ASSERT_NOT_EQUAL(server.peers[0].address.ip(), server.peers[1].address.ip());
}

// The same peer restarting its stream (same address and token, new SSRC) keeps
// the connection, but the old stream state is dropped: notes still sounding are
// silenced, so the new session does not inherit them.
void test_restart_same_connection_resets_stream() {
  rtpmidid::rtpserver_t server("test", "0");

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_connection = server.midi_event.connect(
      [&midi_io](const rtpmidid::io_bytes &pb, rtpmidid::local_time_t) {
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
#if LIBRTPMIDID_ENABLE_JOURNALING
  // The note that was sounding got its NoteOff.
  ASSERT_EQUAL(midi_io.pos(), 6);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x60);
  ASSERT_EQUAL(midi_io.data[5], 0x00);
#else
  ASSERT_EQUAL(midi_io.pos(), 3);
#endif
}

/// The peer control port of a packet source: data packets come from the peer
/// data port, which is the control port plus one.
void test_peer_control_port() {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(5000);
  rtpmidid::network_address_t control_like((sockaddr *)&addr, sizeof(addr));
  ASSERT_EQUAL(
      rtpmidid::peer_control_port(control_like, rtpmidid::rtppeer_t::MIDI_PORT),
      4999);
  ASSERT_EQUAL(rtpmidid::peer_control_port(control_like,
                                           rtpmidid::rtppeer_t::CONTROL_PORT),
               5000);

  // A malformed packet claiming to come from port 0 must not give -1.
  sockaddr_in zero{};
  zero.sin_family = AF_INET;
  zero.sin_port = 0;
  rtpmidid::network_address_t zero_like((sockaddr *)&zero, sizeof(zero));
  ASSERT_EQUAL(
      rtpmidid::peer_control_port(zero_like, rtpmidid::rtppeer_t::MIDI_PORT),
      0);
}

/// A peer that only sends one of the two INs is not a session: it is dropped
/// when the handshake timeout expires, and told so with a BY.
void test_half_handshake_is_reaped() {
  rtpmidid::rtpserver_t server("test", "0");
  server.handshake_timeout = 80ms;
  server.ck_timeout = 10s;

  test_client_t control(0, server.port());
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONTROL_CONNECTED);

  poller_wait_until([&] { return server.peers.empty(); }, 1000ms);
  ASSERT_TRUE(server.peers.empty());

  // The OK, then the goodbye.
  rtpmidid::io_bytes_static<64> buffer;
  rtpmidid::io_bytes_reader reader(buffer.start, buffer.size());
  control.recv(std::move(reader));
  ASSERT_EQUAL(command_of(reader), "OK");
  rtpmidid::io_bytes_reader reader2(buffer.start, buffer.size());
  control.recv(std::move(reader2));
  ASSERT_EQUAL(command_of(reader2), "BY");
}

/// A completed handshake cancels the handshake timeout: the peer is a session
/// now and is only dropped when its keepalive timeout expires.
void test_handshake_timeout_does_not_reap_a_connected_peer() {
  rtpmidid::rtpserver_t server("test", "0");
  server.handshake_timeout = 80ms;
  server.ck_timeout = 10s;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);

  poller_wait_for(200ms);
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);
}

/// A connected peer that goes silent (no CK, as a peer that vanished after a
/// network drop) is dropped when its keepalive timeout expires.
void test_silent_peer_is_dropped_after_ck_timeout() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_timeout = 80ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);

  poller_wait_until([&] { return server.peers.empty(); }, 1000ms);
  ASSERT_TRUE(server.peers.empty());
}

/// A CK from the peer restarts its keepalive timeout, and the peer is dropped
/// once the restarted timeout expires as well.
void test_ck_rearms_the_peer_timeout() {
  rtpmidid::rtpserver_t server("test", "0");
  server.handshake_timeout = 5s;
  server.ck_timeout = 300ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);

  poller_wait_for(150ms);
  ASSERT_EQUAL(server.peers.size(), 1);
  midi.send(rtpmidid::io_bytes_reader(ck_msg.start, ck_msg.size()));

  // At ~370 ms the original deadline (300 ms) has passed, the restarted one
  // (~450 ms) has not.
  poller_wait_for(220ms);
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);

  poller_wait_until([&] { return server.peers.empty(); }, 1000ms);
  ASSERT_TRUE(server.peers.empty());
}

/// A peer reconnecting from the same source transport (same local port) with a
/// fresh initiator token is the same session restarted: reuse the peer instead
/// of leaving the old one sending stale-SSRC packets. The stream state is reset
/// because the token/SSRC changed.
auto connect_msg_new_token = hex_to_bin("FF FF 'IN'"
                                        "0000 0002"    // Protocol
                                        "00 56 78 00"  // Initiator
                                        "00 DE EB 00"  // SSRC
                                        "'first' 00"); // Name

void test_reconnect_same_port_new_token_reuses_peer() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_probe_interval = 0ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);

  rtpmidid::io_bytes_writer_static<64> midi_io;
  auto midi_connection = server.midi_event.connect(
      [&midi_io](const rtpmidid::io_bytes &pb, rtpmidid::local_time_t) {
        midi_io.copy_from(pb.start, pb.size());
      });

  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  midi.send(rtpmidid::io_bytes_reader(midi_msg.start, midi_msg.size()));
  ASSERT_EQUAL(midi_io.pos(), 3); // Sounding note

  // Same sockets (same source IP and ports), new initiator token and SSRC.
  control.send(rtpmidid::io_bytes_reader(connect_msg_new_token.start,
                                         connect_msg_new_token.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg_new_token.start,
                                      connect_msg_new_token.size()));

  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->initiator_id, 0x00567800);
  ASSERT_EQUAL(server.peers[0].peer->remote_ssrc, 0x00DEEB00);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);
#if LIBRTPMIDID_ENABLE_JOURNALING
  // The old stream's sounding note was silenced and the new session started.
  ASSERT_EQUAL(midi_io.pos(), 6);
  ASSERT_EQUAL(midi_io.data[3], 0x80);
  ASSERT_EQUAL(midi_io.data[4], 0x60);
  ASSERT_EQUAL(midi_io.data[5], 0x00);
#else
  ASSERT_EQUAL(midi_io.pos(), 3);
#endif
}

/// The server probes connected peers with its own CK0, so a peer that does not
/// send CK on its own can still prove it is alive (and the answer gives the
/// server latency and liveness).
void test_server_probes_peer_with_ck() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_timeout = 10s;
  server.ck_probe_interval = 80ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  auto expected_ssrc = server.peers[0].peer->local_ssrc;

  // The handshake answer (OK) arrived at the MIDI client first; drain it.
  rtpmidid::io_bytes_static<64> ok_buffer;
  rtpmidid::io_bytes_reader ok_reader(ok_buffer.start, ok_buffer.size());
  midi.recv(std::move(ok_reader));
  ASSERT_EQUAL(command_of(ok_reader), "OK");

  poller_wait_for(120ms);
  rtpmidid::io_bytes_static<64> buffer;
  rtpmidid::io_bytes_reader reader(buffer.start, buffer.size());
  midi.recv(std::move(reader));
  ASSERT_GTE(reader.size(), 36);
  ASSERT_EQUAL(command_of(reader), "CK");
  reader.position = reader.start + 4;
  ASSERT_EQUAL(reader.read_uint32(), expected_ssrc);
  reader.position = reader.start + 8;
  ASSERT_EQUAL(reader.read_uint8(), 0); // CK0: the probe initiates the cycle

  // Still a live peer after the probe / while probes continue.
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);
}

/// Any valid packet from the peer counts as liveness, not only a 'CK'. A peer
/// that sends MIDI but no CK must not be reaped while it is talking.
void test_midi_activity_rearms_peer_timeout() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_timeout = 300ms;
  server.ck_probe_interval = 0ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);

  poller_wait_for(150ms);
  ASSERT_EQUAL(server.peers.size(), 1);
  midi.send(rtpmidid::io_bytes_reader(midi_msg.start, midi_msg.size()));

  // Without re-arming, the original 300 ms from connect would have expired.
  poller_wait_for(200ms);
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);

  // When the activity stops, the peer is reaped after the timeout.
  poller_wait_until([&] { return server.peers.empty(); }, 1000ms);
  ASSERT_TRUE(server.peers.empty());
}

/// An interface change forces an immediate CK probe to every connected peer.
/// A live peer answers and keeps the normal timeout; a silent one is reaped
/// after interface_change_timeout instead of waiting the full ck_timeout.
void test_interface_change_probes_and_reaps_silent_peer() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_timeout = 10s;
  server.ck_probe_interval = 0ms;
  server.interface_change_timeout = 100ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);

  // Drain the handshake OK on the MIDI port.
  rtpmidid::io_bytes_static<64> ok_buffer;
  rtpmidid::io_bytes_reader ok_reader(ok_buffer.start, ok_buffer.size());
  midi.recv(std::move(ok_reader));
  ASSERT_EQUAL(command_of(ok_reader), "OK");

  // Live peer: it answers the forced probe and the shortened timeout is reset.
  rtpmidid::network_monitor().interface_change_event();
  poller_wait_for(50ms);
  rtpmidid::io_bytes_static<64> probe_buffer;
  rtpmidid::io_bytes_reader probe_reader(probe_buffer.start,
                                         probe_buffer.size());
  midi.recv(std::move(probe_reader));
  ASSERT_EQUAL(command_of(probe_reader), "CK");
  midi.send(rtpmidid::io_bytes_reader(ck_msg.start, ck_msg.size()));
  poller_wait_for(250ms); // Longer than interface_change_timeout.
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].peer->status,
               rtpmidid::rtppeer_t::status_e::CONNECTED);

  // Silent peer: the same probe is not answered, so it is reaped quickly.
  rtpmidid::network_monitor().interface_change_event();
  poller_wait_until([&]() { return server.peers.empty(); }, 1000ms);
  ASSERT_TRUE(server.peers.empty());
}

/// A peer added to the server moves the others (the peers vector grows): the
/// probe schedule must survive the move as well as the silence timeout, or a
/// peer could go unprobed indefinitely while other peers connect.
void test_probe_deadline_survives_other_peers_connecting() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_timeout = 5s;
  server.ck_probe_interval = 1s;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_TRUE(server.peers[0].probe_armed);
  auto deadline_before = server.peers[0].probe_deadline;

  poller_wait_for(100ms);
  test_client_t control2(0, server.port());
  test_client_t midi2(control2.local_port + 1, server.port() + 1);
  control2.send(
      rtpmidid::io_bytes_reader(connect_msg2.start, connect_msg2.size()));
  midi2.send(
      rtpmidid::io_bytes_reader(connect_msg2.start, connect_msg2.size()));
  ASSERT_EQUAL(server.peers.size(), 2);
  ASSERT_TRUE(server.peers[0].probe_armed);
  auto deadline_after = server.peers[0].probe_deadline;
  auto drift_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      deadline_after - deadline_before)
                      .count();
  ASSERT_TRUE(drift_ms > -50 && drift_ms < 50);
}

/// A peer added to the server moves the others (the peers vector grows): their
/// timers must keep the original deadline instead of starting a fresh one, or
/// a peer that is constantly next to a new connection is never reaped.
void test_peer_timer_deadline_survives_other_peers_connecting() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_timeout = 300ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  ASSERT_EQUAL(server.peers.size(), 1);
  auto first_id = server.peers[0].id;

  poller_wait_for(150ms);
  test_client_t control2(0, server.port());
  test_client_t midi2(control2.local_port + 1, server.port() + 1);
  control2.send(
      rtpmidid::io_bytes_reader(connect_msg2.start, connect_msg2.size()));
  midi2.send(
      rtpmidid::io_bytes_reader(connect_msg2.start, connect_msg2.size()));
  ASSERT_EQUAL(server.peers.size(), 2);
  auto second_id = server.peers[1].id;

  // The first peer's deadline was ~0 + 300 ms. A fresh 300 ms from the move
  // (~150 + 300 ms) would keep it alive past this wait.
  poller_wait_until(
      [&] { return server.find_peer_data_by_id(first_id) == nullptr; }, 250ms);
  ASSERT_TRUE(server.find_peer_data_by_id(first_id) == nullptr);
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].id, second_id);
}

/// Erasing a peer shifts the following ones into its slot. The moved-in peer
/// must not inherit the timer of the peer that was there, and the overwritten
/// peer's timer must be cancelled, not left to fire on the new occupant.
void test_remove_peer_does_not_leave_the_old_timer() {
  rtpmidid::rtpserver_t server("test", "0");
  server.ck_timeout = 200ms;

  test_client_t control(0, server.port());
  test_client_t midi(control.local_port + 1, server.port() + 1);
  control.send(
      rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));
  midi.send(rtpmidid::io_bytes_reader(connect_msg.start, connect_msg.size()));

  test_client_t control2(0, server.port());
  test_client_t midi2(control2.local_port + 1, server.port() + 1);
  control2.send(
      rtpmidid::io_bytes_reader(connect_msg2.start, connect_msg2.size()));
  midi2.send(
      rtpmidid::io_bytes_reader(connect_msg2.start, connect_msg2.size()));
  ASSERT_EQUAL(server.peers.size(), 2);

  auto first_id = server.peers[0].id;
  auto second_id = server.peers[1].id;
  // The second peer between its timer firing and re-arming: no timer of its
  // own, while the first peer does have one.
  server.peers[1].timer_armed = false;
  ASSERT_NOT_EQUAL(server.peers[0].timer_connection.id, 0);

  server.remove_peer(first_id);
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].id, second_id);
  ASSERT_FALSE(server.peers[0].timer_armed);
  ASSERT_EQUAL(server.peers[0].timer_connection.id, 0);

  // The removed peer's timer must not fire on the shifted peer.
  poller_wait_for(400ms);
  ASSERT_EQUAL(server.peers.size(), 1);
  ASSERT_EQUAL(server.peers[0].id, second_id);
  ASSERT_TRUE(server.peers[0].peer->is_connected());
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
      TEST(test_reconnect_same_port_new_token_reuses_peer),
      TEST(test_peer_control_port),
      TEST(test_half_handshake_is_reaped),
      TEST(test_handshake_timeout_does_not_reap_a_connected_peer),
      TEST(test_silent_peer_is_dropped_after_ck_timeout),
      TEST(test_ck_rearms_the_peer_timeout),
      TEST(test_server_probes_peer_with_ck),
      TEST(test_midi_activity_rearms_peer_timeout),
      TEST(test_probe_deadline_survives_other_peers_connecting),
      TEST(test_interface_change_probes_and_reaps_silent_peer),
      TEST(test_peer_timer_deadline_survives_other_peers_connecting),
      TEST(test_remove_peer_does_not_leave_the_old_timer),
  };

  testcase.run(argc, argv);

  return testcase.exit_code();
}

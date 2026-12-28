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
#include <chrono>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/network_monitor.hpp>
#include <rtpmidid/packet.hpp>
#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtpclient.hpp>
#include <rtpmidid/rtpmidipacket.hpp>
#include <rtpmidid/rtpserver.hpp>
#include <rtpmidid/udppeer.hpp>
#include <unistd.h>

using namespace std::chrono_literals;

static std::string get_hostname();

void test_network_address_list() {
  rtpmidid::network_address_list_t localhost_resolutions("localhost", "13001");

  int count = 0;
  for (auto &addr : localhost_resolutions) {
    DEBUG("Address: {}", addr.to_string());
    DEBUG("Hostname: {}", addr.hostname());
    count += 1;
  }
  ASSERT_GT(count, 0);

  // Another way, using iterator directly
  rtpmidid::network_address_list_t google_resolutions("google.com", "https");

  count = 0;
  auto I = google_resolutions.begin();
  auto endI = google_resolutions.end();
  for (; I != endI; ++I) {
    auto &addr = *I;
    DEBUG("Address: {}", addr.to_string());
    DEBUG("Hostname: {}", addr.hostname());
    count += 1;
  }
  ASSERT_GT(count, 0);

  // Just get first
  auto first = localhost_resolutions.get_first();
  ASSERT_EQUAL(first.hostname(), "localhost");
  ASSERT_IN(first.ip(), "127.0.0.1", "::1");

  // Move first
  localhost_resolutions = rtpmidid::network_address_list_t("::", "13001");
  first = localhost_resolutions.get_first();
  DEBUG("First: {}", first.to_string());
  ASSERT_EQUAL(first.hostname(), "::");
  ASSERT_EQUAL(first.ip(), "::");
}

void test_udppeer() {
  rtpmidid::rtpclient_t client("Test");

  DEBUG("Open peerA");
  rtpmidid::udppeer_t peerA("localhost", "13001");
  DEBUG("Open peerB");
  rtpmidid::udppeer_t peerB(
      rtpmidid::network_address_list_t("localhost", "13002"));

  DEBUG("Get addresses");
  auto peerA_address = peerA.get_address();
  auto peerB_address = peerB.get_address();
  DEBUG("PeerA address: {}", peerA_address.to_string());
  DEBUG("PeerB address: {}", peerB_address.to_string());

  int read_at_a = 0;
  int read_at_b = 0;

  auto conn_on_read_a =
      peerA.on_read.connect([&](const rtpmidid::packet_t &data,
                                const rtpmidid::network_address_t &c) {
        DEBUG("Got data on read {}, {} bytes", c.to_string(), data);
        std::string str = std::string((const char *)data.get_data());
        ASSERT_TRUE(str == "test data");
        auto hostname = get_hostname();
        DEBUG("Hostname: {}", hostname);
        DEBUG("Address: {}", c.to_string());
        ASSERT_IN(c.hostname(), hostname.c_str(), "127.0.0.1", "::1",
                  "localhost", "localhost6");
        ASSERT_IN(c.ip(), "127.0.0.1", "::1");
        ASSERT_TRUE(c.port() == 13002);

        read_at_a++;
      });
  auto conn_on_read_b =
      peerB.on_read.connect([&](const rtpmidid::packet_t &data,
                                const rtpmidid::network_address_t &c) {
        DEBUG("Got data on read {}, {} bytes", c.to_string(), data);
        std::string str = std::string((const char *)data.get_data());
        ASSERT_TRUE(str == "test data");
        ASSERT_TRUE(c.hostname() == "localhost");
        ASSERT_IN(c.ip(), "127.0.0.1", "::1");
        ASSERT_TRUE(c.port() == 13001);

        read_at_b++;
      });

  DEBUG("Peer ready");
  rtpmidid::io_bytes_writer_static<1500> data;
  data.write_str0("test data");
  rtpmidid::packet_t packet(data.start, data.size());
  peerA.sendto(packet, peerB_address);

  poller_wait_until([&]() { return read_at_b == 1; });
  ASSERT_EQUAL(read_at_b, 1);

  peerB.sendto(packet, peerA_address);

  poller_wait_until([&]() { return read_at_a == 1; });
  ASSERT_EQUAL(read_at_a, 1);

  peerB.sendto(packet, peerA_address);

  poller_wait_until([&]() { return read_at_a == 2; });
  ASSERT_EQUAL(read_at_a, 2);
}

static std::string get_hostname() {
  constexpr auto MAX_HOSTNAME_SIZE = 256;
  std::array<char, MAX_HOSTNAME_SIZE> hostname{0};
  hostname.fill(0);
  ::gethostname(hostname.data(), std::size(hostname));
  return std::string(hostname.data());
}

void test_basic_packet() {
  std::array<uint8_t, 16> buffer;
  rtpmidid::packet_t package(buffer);

  package.set_uint8(0, 0x01);
  package.set_uint8(1, 0x02);
  package.set_uint16(2, 0x0304);
  package.set_uint16(4, 0x0506); // this should be overwritten
  package.set_uint32(4, 0x0708090A);
  package.set_uint64(8, 0x0B0C0D0E0F101112);
  DEBUG("Packet: {}", package.to_string());

  ASSERT_EQUAL(package.get_uint8(0), 0x01);
  ASSERT_EQUAL(package.get_uint8(1), 0x02);
  ASSERT_EQUAL(package.get_uint16(2), 0x0304);
  ASSERT_EQUAL(package.get_uint32(4), 0x0708090A);
  ASSERT_EQUAL(package.get_uint64(8), 0x0B0C0D0E0F101112);
}

void test_midi_packet() {
  auto midi_msg = hex_to_bin("80 61"
                             "0001"          // seq nr
                             "0000 1000"     // timestamp
                             "00 BE EF 00"   // dest SSRC -- will be changed
                             "03 90 60 7f"); // Lenght + data
  auto midi_packet = rtpmidid::packet_midi_t(midi_msg.start, midi_msg.size());

  DEBUG("MIDI PACKET: {}", midi_packet);

  ASSERT_EQUAL(midi_packet.get_ssrc(), 0x00BEEF00);
  ASSERT_EQUAL(midi_packet.get_timestamp(), 0x00001000);
  ASSERT_EQUAL(midi_packet.get_sequence_number(), 1);

  auto event_list = midi_packet.get_midi_events();
  DEBUG("Event list: {}", event_list.to_string());
  int count = 0;
  for ([[maybe_unused]] auto midi_event : event_list) {
    DEBUG("MIDI EVENT: {}", midi_event.to_string());
    count += 1;
  }
  ASSERT_EQUAL(count, 1);
}

void test_client_state_machine() {
  rtpmidid::rtpclient_t client("Test");

  rtpmidid::udppeer_t peerA_control("localhost", "13001");
  rtpmidid::udppeer_t peerA_midi("localhost", "13002");

  bool got_control_connection = false;
  bool got_midi_connection = false;
  bool received_ck_request = false;
  auto peerA_on_read_connection_control = peerA_control.on_read.connect(
      [&](const rtpmidid::packet_t &data,
          const rtpmidid::network_address_t &data_address) {
        auto packet_type = data.get_packet_type();

        DEBUG("Received a CONTROL {} packet", packet_type);
        if (packet_type == rtpmidid::packet_type_e::COMMAND) {
          rtpmidid::packet_command_t req(data);
          DEBUG("Packet: {}", req.to_string());
        }

        ASSERT_FALSE(got_control_connection);
        ASSERT_FALSE(got_midi_connection);
        DEBUG("Got data on read {}, {} bytes", data_address.to_string(), data);
        DEBUG("Control port is {}", client.control_address.port());
        ASSERT_TRUE(data_address.port() == client.local_base_port);

        ASSERT_TRUE(packet_type == rtpmidid::packet_type_e::COMMAND);

        rtpmidid::packet_command_in_ok_t req(data);
        got_control_connection = req.is_command_packet();
        DEBUG("Packet: {}", req.to_string());

        std::array<uint8_t, 1500> buffer;
        rtpmidid::packet_command_in_ok_t response(buffer.data(), buffer.size());
        response.initialize(rtpmidid::command_e::OK)
            .set_sender_ssrc(0xBEEF)
            .set_initiator_token(req.get_initiator_token())
            .set_name("Manual packets");
        DEBUG("Response: {} {} bytes", response.to_string(),
              response.get_size_to_send());
        ASSERT_GT(response.get_size_to_send(), 16);

        peerA_control.sendto(response.as_send_packet(), data_address);
      });

  auto peerA_on_read_connection_midi = peerA_midi.on_read.connect(
      [&](const rtpmidid::packet_t &data,
          const rtpmidid::network_address_t &data_address) {
        auto packet_type = data.get_packet_type();
        DEBUG("Received a MIDI {} packet", packet_type);

        ASSERT_EQUAL(packet_type, rtpmidid::packet_type_e::COMMAND);

        rtpmidid::packet_command_t req(data);
        DEBUG("Packet: {}", req.to_string());

        switch (req.get_command()) {
        case rtpmidid::command_e::IN: {
          ASSERT_FALSE(got_midi_connection);
          DEBUG("Got data on read {}, {} bytes", data_address.to_string(),
                data);
          DEBUG("MIDI port is {}", client.midi_address.port());
          ASSERT_TRUE(data_address.port() == client.local_base_port + 1);

          ASSERT_TRUE(packet_type == rtpmidid::packet_type_e::COMMAND);

          rtpmidid::packet_command_in_ok_t req(data);
          DEBUG("Packet: {}", req.to_string());

          std::array<uint8_t, 1500> buffer;
          rtpmidid::packet_command_in_ok_t response(buffer.data(),
                                                    buffer.size());
          response.initialize(rtpmidid::command_e::OK)
              .set_sender_ssrc(0xBEEF)
              .set_initiator_token(req.get_initiator_token())
              .set_name("Manual packets");

          DEBUG("Response: {} {} bytes", response.to_string(),
                response.get_size_to_send());
          ASSERT_GT(response.get_size_to_send(), 16);
          peerA_midi.sendto(response.as_send_packet(), data_address);

          got_midi_connection = true;
        } break;
        case rtpmidid::command_e::CK: {
          ASSERT_TRUE(got_midi_connection);
          ASSERT_TRUE(client.peer.status ==
                      rtpmidid::rtppeer_t::status_e::CONNECTED);
          rtpmidid::packet_command_ck_t req(data);
          DEBUG("Got ck packet: {}", req.to_string());
          std::array<uint8_t, 1500> buffer;
          rtpmidid::packet_command_ck_t response(buffer.data(), buffer.size());
          if (req.get_count() == 0) {
            response.initialize()
                .set_count(req.get_count() + 1)
                .set_sender_ssrc(0xBEEF)
                .set_ck0(req.get_ck0())
                .set_ck1(100);

            DEBUG("Send response: {} bytes", response.to_string());

            peerA_midi.sendto(response.as_send_packet(), data_address);
          } else {
            ASSERT_EQUAL(req.get_count(), 2);
            received_ck_request = true;
          }

        } break;
        default: {
          rtpmidid::packet_command_t req(data);
          FAIL(FMT::format("Unexpected command: {}", req.get_command()));
        }
        }
      });

  client.add_server_address("localhost", "13001");
  client.connect();

  poller_wait_until([&]() { return got_control_connection; });
  ASSERT_TRUE(got_control_connection)
  poller_wait_until([&]() { return got_midi_connection; });
  ASSERT_TRUE(got_midi_connection)

  poller_wait_until([&]() {
    return client.state == rtpmidid::rtpclient_t::state_e::SendCkShort;
  });

  // Wait for some CK
  poller_wait_until([&]() { return received_ck_request; });
}

void wait_for_in_and_answer_ok(std::function<void()> wait_for_packet,
                               rtpmidid::packet_managed_t<1500> &packet,
                               rtpmidid::network_address_t &remote_address,
                               rtpmidid::udppeer_t &udppeer) {
  wait_for_packet();
  {
    rtpmidid::packet_command_in_ok_t command_in_pkt(packet);
    ASSERT_TRUE(command_in_pkt.get_command() == rtpmidid::command_e::IN);
    DEBUG("Got {} from {}", command_in_pkt.to_string(),
          remote_address.to_string());
    rtpmidid::packet_managed_t<100> resM;
    rtpmidid::packet_command_in_ok_t res(resM);
    res.initialize(rtpmidid::command_e::OK)
        .set_sender_ssrc(0xBEEF)
        .set_initiator_token(command_in_pkt.get_initiator_token())
        .set_name("Manual packets");
    DEBUG("Send: {} to: {}", res.to_string(), remote_address.to_string());
    udppeer.sendto(res.as_send_packet(), remote_address);
  }
}
void wait_for_in_and_answer_no(std::function<void()> wait_for_packet,
                               rtpmidid::packet_managed_t<1500> &packet,
                               rtpmidid::network_address_t &remote_address,
                               rtpmidid::udppeer_t &udppeer) {

  wait_for_packet();
  {
    rtpmidid::packet_command_in_ok_t midi_pkt(packet);
    DEBUG("Got {} from {}", midi_pkt.to_string(), remote_address.to_string());
    ASSERT_TRUE(midi_pkt.get_command() == rtpmidid::command_e::IN);
    rtpmidid::packet_managed_t<100> resM;
    rtpmidid::packet_command_in_ok_t res(resM);
    res.initialize(rtpmidid::command_e::NO) // reject!
        .set_sender_ssrc(0xBEEF)
        .set_initiator_token(midi_pkt.get_initiator_token());
    DEBUG("Send: {} to: {}", res.to_string(), remote_address.to_string());
    udppeer.sendto(res.as_send_packet(), remote_address);
  }
}
void wait_for_by(std::function<void()> wait_for_packet,
                 rtpmidid::packet_managed_t<1500> &packet,
                 rtpmidid::network_address_t &remote_address,
                 rtpmidid::udppeer_t &udppeer) {
  wait_for_packet();
  {
    rtpmidid::packet_command_t midi_pkt(packet);
    DEBUG("Got {} from {}", midi_pkt.to_string(), remote_address.to_string());
    ASSERT_TRUE(midi_pkt.get_command() == rtpmidid::command_e::BY);
  }
}

void test_client_try_several_connections() {
  rtpmidid::rtpclient_t client("Test");

  rtpmidid::udppeer_t peerA_control("localhost", "14001");
  rtpmidid::udppeer_t peerA_midi("localhost", "14002");

  rtpmidid::packet_managed_t<1500> control_packet;
  rtpmidid::network_address_t control_remote_address;
  bool control_packet_received = false;
  rtpmidid::packet_managed_t<1500> midi_packet;
  rtpmidid::network_address_t midi_remote_address;
  bool midi_packet_received = false;

  auto wait_for_control_packet = [&]() {
    control_packet_received = false;
    poller_wait_until([&]() { return control_packet_received; }, 10s);
    ASSERT_TRUE(control_packet_received);
  };
  auto wait_for_midi_packet = [&]() {
    midi_packet_received = false;
    poller_wait_until([&]() { return midi_packet_received; }, 10s);
    ASSERT_TRUE(midi_packet_received);
  };

  auto peerA_control_on_read_connection = peerA_control.on_read.connect(
      [&](const rtpmidid::packet_t &packet,
          const rtpmidid::network_address_t &from) {
        DEBUG("Got control packet: {}", packet);
        control_packet.copy_from(packet);
        control_packet_received = true;
        control_remote_address = from.dup();
      });
  auto peerA_midi_on_read_connection =
      peerA_midi.on_read.connect([&](const rtpmidid::packet_t &packet,
                                     const rtpmidid::network_address_t &from) {
        midi_packet.copy_from(packet);
        midi_packet_received = true;
        midi_remote_address = from.dup();
      });

  client.connect_timeout = 200ms;
  // all in one list. Connects in reverse order (uses back() its more efficient.
  client.add_server_addresses({
      {"localhost", "14001"},
      {"localhost", "14001"},
      {"nonexixtentlocalhost", "14001"},
      {"localhost", "14000"},
  });

  // client.connect(); implicit from before
  INFO("Send initial IN. When we set the address to connect to, at the end "
       "starts the connection.");

  wait_for_in_and_answer_ok(wait_for_control_packet, control_packet,
                            control_remote_address, peerA_control);
  INFO("SENT OK");
  DEBUG("Client state: {}", client.state);
  ASSERT_EQUAL(client.state, rtpmidid::rtpclient_t::state_e::ConnectControl);
  ASSERT_EQUAL(client.peer.status,
               rtpmidid::rtppeer_t::status_e::NOT_CONNECTED);

  wait_for_in_and_answer_no(wait_for_midi_packet, midi_packet,
                            midi_remote_address, peerA_midi);
  INFO("SENT NO");
  ASSERT_EQUAL(client.state, rtpmidid::rtpclient_t::state_e::ConnectMidi);
  ASSERT_EQUAL(client.peer.status,
               rtpmidid::rtppeer_t::status_e::CONTROL_CONNECTED);

  control_packet_received = false;
  midi_packet_received = false;
  wait_for_by(wait_for_control_packet, control_packet, control_remote_address,
              peerA_control);

  ASSERT_EQUAL(client.state, rtpmidid::rtpclient_t::state_e::ConnectControl);
  ASSERT_EQUAL(client.peer.status,
               rtpmidid::rtppeer_t::status_e::NOT_CONNECTED);
  INFO("First try to proper port failed, try next oportunity");
  control_packet_received = false;
  midi_packet_received = false;
  // Accept this second oportunity
  wait_for_in_and_answer_ok(wait_for_control_packet, control_packet,
                            control_remote_address, peerA_control);
  INFO("Control OK, try MIDI");
  wait_for_in_and_answer_ok(wait_for_midi_packet, midi_packet,
                            midi_remote_address, peerA_midi);
  INFO("Sent MIDI ok, status should get right");
  poller_wait_until([&] {
    return client.state == rtpmidid::rtpclient_t::state_e::SendCkShort;
  });

  ASSERT_EQUAL(client.state, rtpmidid::rtpclient_t::state_e::SendCkShort);
  ASSERT_EQUAL(client.peer.status, rtpmidid::rtppeer_t::status_e::CONNECTED);
}

/// A peer that goes away (BY, or a server restart) must not need a daemon
/// restart: the client reconnects on its own, keeping the same local port (so
/// the remote replaces the same session instead of leaving a stale peer) and
/// using a fresh initiator token.
void test_client_reconnects_after_peer_restart() {
  rtpmidid::rtpclient_t client("Test");
  client.connect_timeout = 200ms;
  client.reconnect_timeout = 100ms;
  client.ck_short_period = 500ms;
  client.ck_long_period = 500ms;

  auto server = std::make_unique<rtpmidid::rtpserver_t>("server", "0");
  server->ck_probe_interval = 0ms;
  int port = server->port();

  client.add_server_address("127.0.0.1", std::to_string(port));
  poller_wait_until(
      [&] { return server->peers.size() == 1 && client.peer.is_connected(); },
      3000ms);
  ASSERT_TRUE(client.peer.is_connected());
  auto first_local_port = client.local_base_port;
  auto first_token = client.peer.initiator_id;
  auto first_local_ssrc = client.peer.local_ssrc;
  ASSERT_EQUAL(server->peers[0].address.port(), first_local_port);

  // Restart the remote on the same address and port.
  server.reset();
  auto server2 =
      std::make_unique<rtpmidid::rtpserver_t>("server", std::to_string(port));
  server2->ck_probe_interval = 0ms;

  poller_wait_until(
      [&] { return server2->peers.size() == 1 && client.peer.is_connected(); },
      3000ms);
  ASSERT_EQUAL(server2->peers.size(), 1);
  ASSERT_TRUE(client.peer.is_connected());
  ASSERT_EQUAL(client.local_base_port, first_local_port);
  ASSERT_EQUAL(server2->peers[0].address.port(), first_local_port);
  ASSERT_NOT_EQUAL(client.peer.initiator_id, first_token);
  ASSERT_NOT_EQUAL(client.peer.local_ssrc, first_local_ssrc);
}

/// A peer that stops answering CK (half-open connection, no BY) is detected by
/// the CK timeout and the client reconnects through a fresh DNS resolution and
/// handshake, without restarting anything.
void test_client_reconnects_after_ck_timeout() {
  rtpmidid::rtpclient_t client("Test");
  client.connect_timeout = 120ms;
  client.reconnect_timeout = 100ms;
  client.ck_short_period = 1s;
  client.ck_long_period = 1s;

  rtpmidid::udppeer_t peer_control("127.0.0.1", 0);
  int control_port = peer_control.get_address().port();
  rtpmidid::udppeer_t peer_midi("127.0.0.1", control_port + 1);

  int control_ins = 0;
  int midi_ins = 0;
  std::vector<uint32_t> tokens;

  auto answer_in = [&](const rtpmidid::packet_t &data,
                       rtpmidid::udppeer_t &peer,
                       const rtpmidid::network_address_t &from, int &in_count) {
    rtpmidid::packet_command_t command(data);
    if (!command.is_command_packet() ||
        command.get_command() != rtpmidid::command_e::IN) {
      return; // Ignore CK and anything else: simulate a half-open peer.
    }
    rtpmidid::packet_command_in_ok_t in(data);
    tokens.push_back(in.get_initiator_token());
    in_count++;
    std::array<uint8_t, 1500> buffer{};
    rtpmidid::packet_command_in_ok_t response(buffer.data(), buffer.size());
    response.initialize(rtpmidid::command_e::OK)
        .set_sender_ssrc(0xBEEF)
        .set_initiator_token(in.get_initiator_token())
        .set_name("Manual packets");
    peer.sendto(response.as_send_packet(), from);
  };

  auto control_connection = peer_control.on_read.connect(
      [&](const rtpmidid::packet_t &data,
          const rtpmidid::network_address_t &from) {
        answer_in(data, peer_control, from, control_ins);
      });
  auto midi_connection =
      peer_midi.on_read.connect([&](const rtpmidid::packet_t &data,
                                    const rtpmidid::network_address_t &from) {
        answer_in(data, peer_midi, from, midi_ins);
      });

  client.add_server_address("127.0.0.1", std::to_string(control_port));
  poller_wait_until(
      [&] {
        return control_ins == 1 && midi_ins == 1 && client.peer.is_connected();
      },
      2000ms);
  ASSERT_TRUE(client.peer.is_connected());
  ASSERT_EQUAL(tokens.size(), 2);
  auto first_local_port = client.local_base_port;
  auto first_token = tokens[0];
  auto first_local_ssrc = client.peer.local_ssrc;

  // The peer ignores our CK: the connect_timeout fires, the client hangs up,
  // retries the endpoint and completes a new handshake.
  poller_wait_until(
      [&] {
        return control_ins >= 2 && midi_ins >= 2 && client.peer.is_connected();
      },
      3000ms);
  ASSERT_GTE(control_ins, 2);
  ASSERT_GTE(midi_ins, 2);
  ASSERT_TRUE(client.peer.is_connected());
  ASSERT_EQUAL(client.local_base_port, first_local_port);
  ASSERT_GTE(tokens.size(), 4);
  ASSERT_NOT_EQUAL(tokens[0], tokens[2]);
  ASSERT_NOT_EQUAL(first_token, tokens[2]);
  ASSERT_NOT_EQUAL(client.peer.local_ssrc, first_local_ssrc);
}

/// An interface change restarts the short CK phase immediately. If the peer
/// answers, the connection stays; if it does not, the client reconnects right
/// away instead of waiting ck_long_period.
void test_interface_change_forces_ck_check_and_reconnects() {
  rtpmidid::rtpclient_t client("Test");
  client.connect_timeout = 120ms;
  client.reconnect_timeout = 100ms;
  client.ck_short_period = 20ms;
  client.ck_long_period = 10s; // Would be far too long for the test otherwise.

  rtpmidid::udppeer_t peer_control("127.0.0.1", 0);
  int control_port = peer_control.get_address().port();
  rtpmidid::udppeer_t peer_midi("127.0.0.1", control_port + 1);

  int control_ins = 0;
  int midi_ins = 0;
  bool answer_ck = true;
  std::vector<uint32_t> tokens;

  auto handle_packet = [&](const rtpmidid::packet_t &data,
                           rtpmidid::udppeer_t &peer,
                           const rtpmidid::network_address_t &from,
                           int &in_count) {
    rtpmidid::packet_command_t command(data);
    if (!command.is_command_packet()) {
      return;
    }
    if (command.get_command() == rtpmidid::command_e::IN) {
      rtpmidid::packet_command_in_ok_t in(data);
      tokens.push_back(in.get_initiator_token());
      in_count++;
      std::array<uint8_t, 1500> buffer{};
      rtpmidid::packet_command_in_ok_t response(buffer.data(), buffer.size());
      response.initialize(rtpmidid::command_e::OK)
          .set_sender_ssrc(0xBEEF)
          .set_initiator_token(in.get_initiator_token())
          .set_name("Manual packets");
      peer.sendto(response.as_send_packet(), from);
    } else if (command.get_command() == rtpmidid::command_e::CK && answer_ck) {
      rtpmidid::packet_command_ck_t ck(data);
      if (ck.get_count() == 0) {
        std::array<uint8_t, 1500> buffer{};
        rtpmidid::packet_command_ck_t response(buffer.data(), buffer.size());
        response.initialize()
            .set_count(1)
            .set_sender_ssrc(0xBEEF)
            .set_ck0(ck.get_ck0())
            .set_ck1(100);
        peer.sendto(response.as_send_packet(), from);
      }
    }
  };

  auto control_connection = peer_control.on_read.connect(
      [&](const rtpmidid::packet_t &data,
          const rtpmidid::network_address_t &from) {
        handle_packet(data, peer_control, from, control_ins);
      });
  auto midi_connection =
      peer_midi.on_read.connect([&](const rtpmidid::packet_t &data,
                                    const rtpmidid::network_address_t &from) {
        handle_packet(data, peer_midi, from, midi_ins);
      });

  client.add_server_address("127.0.0.1", std::to_string(control_port));
  poller_wait_until(
      [&] {
        return client.peer.is_connected() &&
               client.state == rtpmidid::rtpclient_t::state_e::WaitSendCkLong;
      },
      2000ms);
  ASSERT_TRUE(client.peer.is_connected());
  ASSERT_EQUAL(client.state, rtpmidid::rtpclient_t::state_e::WaitSendCkLong);
  auto first_local_port = client.local_base_port;
  auto first_local_ssrc = client.peer.local_ssrc;
  ASSERT_EQUAL(tokens.size(), 2);

  // The path is now silent, as after swapping wifi for wired without the peer
  // noticing. A forced CK check must fail and reconnect without waiting 10 s.
  answer_ck = false;
  rtpmidid::network_monitor().interface_change_event();
  ASSERT_EQUAL(client.state, rtpmidid::rtpclient_t::state_e::SendCkShort);

  poller_wait_until(
      [&] {
        return control_ins >= 4 && midi_ins >= 4 && client.peer.is_connected();
      },
      2000ms);
  ASSERT_GTE(control_ins, 4);
  ASSERT_GTE(midi_ins, 4);
  ASSERT_TRUE(client.peer.is_connected());
  ASSERT_EQUAL(client.local_base_port, first_local_port);
  ASSERT_GTE(tokens.size(), 4);
  ASSERT_NOT_EQUAL(tokens[0], tokens[2]);
  ASSERT_NOT_EQUAL(client.peer.local_ssrc, first_local_ssrc);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_network_address_list),
      TEST(test_udppeer),
      TEST(test_basic_packet),
      TEST(test_midi_packet),
      TEST(test_client_state_machine),
      TEST(test_client_try_several_connections),
      TEST(test_client_reconnects_after_peer_restart),
      TEST(test_client_reconnects_after_ck_timeout),
      TEST(test_interface_change_forces_ck_check_and_reconnects),
  };

  testcase.run(argc, argv);

  return testcase.exit_code();
}

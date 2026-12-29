/**
 * Real Time Protocol Music Instrument Digital Interface Daemon
 * Copyright (C) 2019-2026 David Moreno Montero <dmoreno@coralbits.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA
 */

#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtppeer.hpp>
#include <rtpmidid/rtpserverpeer.hpp>
#include <rtpmidid/signal.hpp>
#include <rtpmidid/udppeer.hpp>

namespace rtpmidid {
class rtpserver_t {
  NON_COPYABLE_NOR_MOVABLE(rtpserver_t)
public:
  // Callbacks to call when new connections
  using status_change_event_t =
      signal_t<std::shared_ptr<rtppeer_t>, rtppeer_t::status_e>;
  status_change_event_t status_change_event;

  using midi_event_t = signal_t<const io_bytes_reader &, local_time_t>;
  midi_event_t midi_event;

  int max_peer_data_id = 1;
  static constexpr size_t default_max_peers = 64;
  /// Upper bound on entries in @c peers, including peers still in the
  /// two-port handshake. New IN requests are ignored once the table is full.
  /// This caps memory use and timers under an IN flood; half-handshakes are
  /// also reaped by @c handshake_timeout. The daemon configures it from
  /// [general] max_peers.
  size_t max_peers = default_max_peers;
  /// Maximum reassembled SysEx size applied to peers created by this server.
  size_t max_sysex_bytes = rtppeer_t::default_max_sysex_bytes;
  std::vector<rtpserverpeer_t> peers;

  std::string name;
  /// Playout strategy/config applied to peers created by this server.
  playout_config_t playout_config;
  /// Time a peer has to complete the two-port handshake before it is dropped.
  /// Public so tests can shorten it.
  std::chrono::milliseconds handshake_timeout{5000};
  /// Silence (no valid packet at all) before a connected peer is dropped.
  std::chrono::milliseconds ck_timeout{60000};
  /// How often to send a 'CK0' probe to each connected peer. 0 disables
  /// active probes (the peer must still send something within ck_timeout).
  std::chrono::milliseconds ck_probe_interval{10000};
  /// Timeout for the immediate CK probe sent to connected peers when the
  /// local network interfaces change. 0 keeps the normal ck_timeout.
  std::chrono::milliseconds interface_change_timeout{5000};
  rtpmidid::connection_t<> interface_change_connection;
  udppeer_t control;
  udppeer_t midi;
  udppeer_t::on_read_t::connection_t on_read_control;
  udppeer_t::on_read_t::connection_t on_read_midi;

  rtpserver_t(std::string name, const std::string &port);
  // NOLINTNEXTLINE(bugprone-exception-escape)
  ~rtpserver_t();

  int port() { return control.get_address().port(); }

  void create_peer_from(io_bytes_reader &&buffer, const network_address_t &addr,
                        rtppeer_t::port_e port);
  void remove_peer(int peer_id);
  void force_ck_checks();

  void send_midi_to_all_peers(const io_bytes_reader &bufer,
                              local_time_t play_at);

  void data_ready(const io_bytes_reader &data, const network_address_t &addr,
                  rtppeer_t::port_e port);
  void sendto(const io_bytes_reader &b, rtppeer_t::port_e port,
              const network_address_t &address, int remote_base_port);

  rtpserverpeer_t *find_peer_data_by_id(int id);
  rtpserverpeer_t *find_peer_by_packet(io_bytes_reader &b,
                                       const network_address_t &addr,
                                       rtppeer_t::port_e port);
  rtpserverpeer_t *find_peer_by_initiator_id(uint32_t initiator_id,
                                             const network_address_t &addr,
                                             rtppeer_t::port_e port);
  rtpserverpeer_t *find_peer_by_transport(const network_address_t &addr,
                                          rtppeer_t::port_e port);
  rtpserverpeer_t *find_peer_by_ssrc(uint32_t ssrc);
};

/// The source address of a packet, as the address of the peer control port.
///
/// Apple's protocol puts the data port right after the control port, so an IN
/// or data packet arriving at our MIDI port comes from the peer data port, and
/// must still identify the same peer as the IN arriving at our control port.
int peer_control_port(const network_address_t &addr, rtppeer_t::port_e port);
} // namespace rtpmidid

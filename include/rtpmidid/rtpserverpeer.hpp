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

#include "journal_timer.hpp"
#include "rtppeer.hpp"
#include <rtpmidid/networkaddress.hpp>
#include <rtpmidid/utils.hpp>

namespace rtpmidid {
class rtpserver_t;

class rtpserverpeer_t {
  NON_COPYABLE(rtpserverpeer_t);

public:
  int id;
  std::shared_ptr<rtppeer_t> peer;
  /// Receiver feedback and guard packets for this peer (see journal_timer.hpp)
  std::unique_ptr<journal_timer_t> journal_timer;
  network_address_t address;
  rtpserver_t *server;

  rtppeer_t::send_event_t::connection_t send_event_connection;
  rtppeer_t::status_change_event_t::connection_t status_change_event_connection;
  rtppeer_t::activity_event_t::connection_t activity_event_connection;

  rtppeer_t::midi_event_t::connection_t midi_event_connection;

  poller_t::timer_t timer_connection;
  /// Deadline of `timer_connection`, so a move of this object (vector growth)
  /// does not restart the timeout.
  std::chrono::steady_clock::time_point timer_deadline;
  bool timer_armed = false;
  bool timer_is_ck_timeout = false;

  /// Periodic server-initiated 'CK0' probe while connected. Same move rules
  /// as `timer_connection`: `probe_deadline` keeps the schedule across a
  /// vector reallocation.
  poller_t::timer_t probe_connection;
  std::chrono::steady_clock::time_point probe_deadline;
  bool probe_armed = false;

public:
  rtpserverpeer_t(io_bytes_reader &&buffer, const network_address_t &addr,
                  rtppeer_t::port_e port, const std::string &name,
                  rtpserver_t *server);
  rtpserverpeer_t(rtpserverpeer_t &&other);
  rtpserverpeer_t &operator=(rtpserverpeer_t &&other);
  ~rtpserverpeer_t();

  void setup_connections();
  void sendto(const io_bytes_reader &buff, rtppeer_t::port_e port);
  void status_change(rtppeer_t::status_e st);
  void arm_timer(std::chrono::milliseconds delay, bool is_ck_timeout);
  void rearm_ck_timeout();
  void on_activity();
  void force_ck_check();
  void arm_probe();
  void arm_probe_in(std::chrono::milliseconds delay);
};
} // namespace rtpmidid
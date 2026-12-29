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

#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtpserver.hpp>
#include <rtpmidid/rtpserverpeer.hpp>

namespace rtpmidid {
rtpserverpeer_t::rtpserverpeer_t(io_bytes_reader &&buffer,
                                 const network_address_t &addr,
                                 rtppeer_t::port_e port,
                                 const std::string &name, rtpserver_t *srv) {
  server = srv;
  id = server->max_peer_data_id++;

  peer = std::make_shared<rtppeer_t>(name);
  peer->configure_playout(server->playout_config);
  peer->max_sysex_bytes = server->max_sysex_bytes;

  DEBUG("Connected from {}", addr.to_string());
  peer->remote_address = addr.dup();
  peer->local_address = srv->control.get_address().dup();

  address = addr.dup();

  // Setup some callbacks
  setup_connections();
  // A peer that never completes the handshake (only one of the two INs arrived)
  // is not a session: drop it, or a retrying peer would leave one behind per
  // attempt.
  arm_timer(server->handshake_timeout, false);
  // Start the journal timers before any packet arrives, so a connection that
  // completes during the first data_ready() is not missed.
  journal_timer = std::make_unique<journal_timer_t>(*peer);
  // Finally pass the data to the peer
  peer->data_ready(std::move(buffer), port);

  DEBUG("rtpserverpeer_t::rtpserverpeer_t({});", id);
}

void rtpserverpeer_t::setup_connections() {
  send_event_connection = peer->send_event.connect(
      [this](const io_bytes_reader &buff, rtppeer_t::port_e port) {
        sendto(buff, port);
      });

  status_change_event_connection = peer->status_change_event.connect(
      [this](rtppeer_t::status_e st) { status_change(st); });

  midi_event_connection = peer->midi_event.connect(
      [this](const io_bytes_reader &data, local_time_t play_at) {
        server->midi_event(data, play_at);
      });

  activity_event_connection =
      peer->activity_event.connect([this]() { on_activity(); });
}

rtpserverpeer_t::rtpserverpeer_t(rtpserverpeer_t &&other) {
  id = -1;
  *this = std::move(other);
  DEBUG("rtpserverpeer_t::rtpserverpeer_t({}) DUP;", id);
}

rtpserverpeer_t::~rtpserverpeer_t() {
  send_event_connection.disconnect();
  status_change_event_connection.disconnect();
  activity_event_connection.disconnect();
  midi_event_connection.disconnect();
  timer_connection.disable();
  probe_connection.disable();
  probe_armed = false;
  DEBUG("rtpserverpeer_t::~rtpserverpeer_t({})", id);
  id = -2;
}

void rtpserverpeer_t::arm_timer(std::chrono::milliseconds delay,
                                bool is_ck_timeout) {
  timer_connection.disable();
  timer_deadline = std::chrono::steady_clock::now() + delay;
  timer_armed = true;
  timer_is_ck_timeout = is_ck_timeout;
  // Keep the peer alive while disconnecting it: `disconnect()` emits
  // DISCONNECTED, the server removes this rtpserverpeer_t, and that drops the
  // last reference to the rtppeer_t while `disconnect()` is still running
  // inside it (it calls reset() after sending the goodbyes).
  auto keepalive = peer;
  timer_connection =
      poller.add_timer_event(delay, [this, keepalive, is_ck_timeout]() {
        timer_armed = false;
        if (is_ck_timeout || !keepalive->is_connected()) {
          DEBUG("Connection timeout. Disconnecting.");
          keepalive->disconnect();
        }
      });
}

void rtpserverpeer_t::rearm_ck_timeout() {
  // If no signal in the configured time, remove the peer
  arm_timer(server->ck_timeout, true);
}

void rtpserverpeer_t::on_activity() {
  if (!peer || !peer->is_connected()) {
    return; // The handshake timeout is absolute until CONNECTED
  }
  // Any packet proves the peer is alive. Avoid resetting the timer for every
  // MIDI packet of a busy stream: only push the deadline when most of it has
  // already elapsed.
  auto now = std::chrono::steady_clock::now();
  if (timer_is_ck_timeout && timer_armed &&
      timer_deadline - now > server->ck_timeout * 3 / 4) {
    return;
  }
  rearm_ck_timeout();
}

void rtpserverpeer_t::force_ck_check() {
  if (!peer || !peer->is_connected()) {
    return;
  }
  DEBUG("Network interface changed, probing peer '{}'", peer->remote_name);
  // Ask the peer now instead of waiting for the periodic probe. Any answer is
  // activity and restores the normal ck_timeout; silence lets the shortened
  // timeout reap the old session so the peer can reconnect cleanly.
  peer->send_ck0();
  if (server && server->interface_change_timeout.count() > 0 &&
      server->interface_change_timeout < server->ck_timeout) {
    arm_timer(server->interface_change_timeout, true);
  }
}

void rtpserverpeer_t::arm_probe() {
  if (!server || server->ck_probe_interval.count() <= 0) {
    return;
  }
  arm_probe_in(server->ck_probe_interval);
}

void rtpserverpeer_t::arm_probe_in(std::chrono::milliseconds delay) {
  probe_connection.disable();
  probe_deadline = std::chrono::steady_clock::now() + delay;
  probe_armed = true;
  auto keepalive = peer;
  probe_connection = poller.add_timer_event(delay, [this, keepalive]() {
    probe_armed = false;
    if (!keepalive->is_connected()) {
      return;
    }
    // If the peer is really there, its answer is activity and re-arms the
    // silence timeout. If it is gone, no answer arrives and the timeout reaps
    // it.
    keepalive->send_ck0();
    arm_probe();
  });
}

rtpserverpeer_t &rtpserverpeer_t::operator=(rtpserverpeer_t &&other) {
  DEBUG("rtpserverpeer_t::operator=({} -> {})", id, other.id);
  // We may be an existing peer being overwritten when erase() shifts the
  // vector. Detach ourselves from what we hold now (the timer callback and the
  // peer signals capture this) before taking the moved peer's state: the old
  // peer's destructor sends its goodbyes and emits status changes, and with
  // `id` already the moved peer's those would remove the wrong peer, or this
  // very object, while the assignment is running.
  this->send_event_connection.disconnect();
  this->status_change_event_connection.disconnect();
  this->activity_event_connection.disconnect();
  this->midi_event_connection.disconnect();
  this->timer_connection.disable();
  this->timer_armed = false;
  this->probe_connection.disable();
  this->probe_armed = false;
  this->journal_timer.reset();
  this->peer.reset();

  this->id = other.id;
  this->address = std::move(other.address);
  this->server = std::move(other.server);
  this->peer = std::move(other.peer);
  this->journal_timer = std::move(other.journal_timer);

  other.send_event_connection.disconnect();
  other.status_change_event_connection.disconnect();
  other.activity_event_connection.disconnect();
  other.midi_event_connection.disconnect();
  other.timer_connection.disable();
  other.probe_connection.disable();
  // Keep the original deadline: this object was moved (vector growth) and it
  // must not get a fresh timeout, or peers would never be reaped while the
  // peers vector keeps changing.
  if (other.timer_armed) {
    auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        other.timer_deadline - std::chrono::steady_clock::now());
    if (remaining < std::chrono::milliseconds(1)) {
      remaining = std::chrono::milliseconds(1);
    }
    arm_timer(remaining, other.timer_is_ck_timeout);
    other.timer_armed = false;
  }
  if (other.probe_armed) {
    auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        other.probe_deadline - std::chrono::steady_clock::now());
    if (remaining < std::chrono::milliseconds(1)) {
      remaining = std::chrono::milliseconds(1);
    }
    arm_probe_in(remaining);
  }
  other.probe_armed = false;
  other.id = -1;

  setup_connections();

  return *this;
}

void rtpserverpeer_t::sendto(const io_bytes_reader &buff,
                             rtppeer_t::port_e port) {
  server->sendto(buff, port, address, peer->remote_address.port());
}

void rtpserverpeer_t::status_change(rtppeer_t::status_e st) {
  DEBUG("rptserverpeer_t status change to {}", st);

  server->status_change_event(peer, st);
  if (st == rtppeer_t::CONNECTED) {
    rearm_ck_timeout();
    arm_probe();
  } else if (rtppeer_t::is_disconnected(st)) {
    probe_connection.disable();
    probe_armed = false;
    DEBUG("Remove from server the peer {}, status: {}", id, st);
    server->remove_peer(id);
  }
}
} // namespace rtpmidid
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

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <rtpmidid/rtppeer.hpp>

namespace rtpmidid {
class poller_t;
}

namespace rtpmidid::bridge {

struct endpoint_t {
  std::string name; // discovered endpoint name, empty for a manual host:port
  std::string host;
  std::string port;
};

struct discovered_endpoint_t {
  std::string name;
  std::string address;
  int port = 5004;
};

/// Parse HOST, HOST:PORT or [IPv6]:PORT. The default port is 5004. Returns
/// nullopt for malformed values or a port outside 1..65535.
std::optional<endpoint_t> parse_host_port(const std::string &value);

/// A point-in-time view of the engine. Updated by the worker thread and copied
/// under a lock for the CLI / GUI / diagnostics.
struct snapshot_t {
  enum class connection_e {
    disconnected = 0,
    connecting = 1,
    connected = 2,
    error = 3
  };

  connection_e connection = connection_e::disconnected;
  rtpmidid::rtppeer_t::status_e peer_status =
      rtpmidid::rtppeer_t::status_e::NOT_CONNECTED;

  bool has_target = false;
  std::string target_name;
  std::string target_host;
  std::string target_port;
  std::string error;    // last connection failure/phase description
  uint32_t retries = 0; // failed connection attempts since last connect

  double latency_ms = 0.0;
  double latency_avg_ms = 0.0;
  double latency_stddev_ms = 0.0;

  uint32_t lost_packets = 0;
  uint32_t out_of_order = 0;
  uint32_t malformed = 0;
  uint32_t notes_repaired_on = 0;
  uint32_t notes_repaired_off = 0;
  uint32_t feedback_received = 0;
  uint32_t feedback_sent = 0;
  uint64_t journals_sent = 0;
  uint64_t guard_packets = 0;
  size_t journal_pending = 0;
  bool sender_caught_up = false;

  uint64_t midi_sent = 0;
  uint64_t midi_events_processed = 0;
  uint64_t tx_no_peer = 0;
  uint64_t tx_dropped_queue_full = 0;
  uint64_t tx_dropped_too_long = 0;
  uint64_t tx_dropped_not_running = 0;
  uint64_t incoming_activity = 0;
  uint64_t rx_midi_events = 0;
  uint64_t rx_dropped_queue_full = 0;
  uint64_t rx_dropped_too_long = 0;

  bool discovery_active = false;
  bool discovery_ready = false;
  std::vector<discovered_endpoint_t> discovered;

  std::chrono::steady_clock::time_point last_midi_sent{};
  std::chrono::steady_clock::time_point last_incoming_activity{};

  const char *connection_string() const;
};

/// Lock-free values read by the CLAP process()/params path on the audio thread.
struct param_values_t {
  uint32_t status = 0; // snapshot_t::connection_e
  double latency_ms = 0.0;
  uint64_t lost_packets = 0;
  uint64_t out_of_order = 0;
  uint64_t midi_sent = 0;
  uint64_t journal_pending = 0;
  uint64_t discovered = 0;
  uint64_t tx_dropped = 0;
  uint32_t peer_selector = 0; // 0 none, 1..N discovered, 256 manual
};

class engine_t;
struct session_impl_t;
struct engine_manager_t;

/**
 * @short One independent RTP-MIDI endpoint session.
 *
 * A CLAP host can host several plugin instances in one process (Bitwig does).
 * Each plugin instance owns its own session: its own active peer, outgoing and
 * incoming lock-free MIDI queues, counters and snapshot. All sessions share the
 * single process-wide poller thread and the mDNS discovery service managed by
 * engine_t.
 */
class session_t {
public:
  ~session_t();
  session_t(const session_t &) = delete;
  session_t &operator=(const session_t &) = delete;

  bool send_midi(const uint8_t *data, size_t size);
  void select_peer(const std::string &host, const std::string &port);
  void select_peer(const endpoint_t &endpoint);
  void select_peer_by_name(const std::string &name);
  void clear_peer();
  std::optional<endpoint_t> target() const;
  snapshot_t snapshot() const;
  param_values_t param_values() const;
  /// Returns a view of the next received MIDI command. The pointer stays
  /// valid until the next pop_received_midi() call (or session close).
  bool pop_received_midi(const uint8_t *&data, size_t &size);

private:
  friend class engine_t;
  friend struct engine_manager_t;
  explicit session_t(std::shared_ptr<session_impl_t> impl_);
  std::shared_ptr<session_impl_t> impl_;
};

/**
 * @short Process-wide poller/discovery engine and default CLI session.
 *
 * The engine owns librtpmidid's process-wide poller while it is running, on a
 * dedicated worker thread. Plugin instances create independent session_t
 * objects through create_session(); the CLI/tests use the built-in default
 * session via the convenience methods below.
 *
 * Only one engine exists per process (see engine()). It can be started and
 * stopped again as long as the global poller has not been closed.
 */
class engine_t {
public:
  /// Events up to this size use a small inline ring; larger ones (up to
  /// max_midi_event_size, matching rtppeer_t's 4 MiB SysEx limit) use
  /// the per-session large-message slots.
  static constexpr size_t inline_midi_event_size = 256;
  static constexpr size_t max_midi_event_size = 4 * 1024 * 1024;

  engine_t();
  ~engine_t();

  engine_t(const engine_t &) = delete;
  engine_t &operator=(const engine_t &) = delete;

  /// Must be set before start(). Default: true (Avahi/mDNS discovery).
  void set_discovery_enabled(bool enabled);
  bool discovery_enabled() const;

  bool start();
  void stop();
  bool is_running() const;

  /// Audio-thread safe. Copies up to max_midi_event_size bytes (4 MiB) into
  /// the lock-free queue and wakes the worker. Returns false if not running,
  /// too long, or the queue is full (the event is dropped and counted).
  bool send_midi(const uint8_t *data, size_t size);

  /// Thread-safe. Changes the single active RTP-MIDI peer. Applied on the
  /// worker thread; the previous client is disconnected first.
  void select_peer(const std::string &host, const std::string &port);
  void select_peer(const endpoint_t &endpoint);
  /// Select by discovered endpoint name. The worker resolves it whenever the
  /// endpoint is currently (or later becomes) discovered; this is what state
  /// save/load uses so saved projects follow the peer across IP changes.
  void select_peer_by_name(const std::string &name);
  void clear_peer();
  /// The requested target (desired, not necessarily connected yet).
  std::optional<endpoint_t> target() const;

  /// Thread-safe snapshot (locks; do not call from the audio thread).
  snapshot_t snapshot() const;
  /// Lock-free values for the audio thread / CLAP params.
  param_values_t param_values() const;
  /// Audio-thread safe. Drains one MIDI command received from the active
  /// RTP-MIDI peer. Returns false when the incoming queue is empty.
  /// Returns a view of the next received MIDI command. The pointer stays
  /// valid until the next pop_received_midi() call (or session close).
  bool pop_received_midi(const uint8_t *&data, size_t &size);

  /// Create/close an independent plugin-instance session. close_session()
  /// must be called while the engine is running or stopped; the worker thread
  /// tears down the session's client on its own thread.
  std::shared_ptr<session_t> create_session();
  void close_session(std::shared_ptr<session_t> &session);

private:
  struct impl_t;
  std::unique_ptr<impl_t> impl_;
};

/// Process-wide engine singleton.
engine_t &engine();

} // namespace rtpmidid::bridge

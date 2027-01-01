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

#include "engine.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <unistd.h>

#include <sys/eventfd.h>

#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/mdns_rtpmidi.hpp>
#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtpclient.hpp>
#include <rtpmidid/time.hpp>

using namespace std::chrono_literals;

namespace rtpmidid::bridge {

std::optional<endpoint_t> parse_host_port(const std::string &value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    return std::nullopt;
  }
  const auto last = value.find_last_not_of(" \t\r\n");
  const std::string text = value.substr(first, last - first + 1);
  std::string host;
  std::string port = "5004";
  if (text.front() == '[') {
    const auto close = text.find(']');
    if (close == std::string::npos || close <= 1) {
      return std::nullopt;
    }
    host = text.substr(1, close - 1);
    if (close + 1 < text.size()) {
      if (text[close + 1] != ':') {
        return std::nullopt;
      }
      port = text.substr(close + 2);
      if (port.empty()) {
        return std::nullopt;
      }
    }
  } else {
    const auto colon_count = std::count(text.begin(), text.end(), ':');
    if (colon_count > 1) {
      return std::nullopt; // IPv6 literals must be bracketed.
    }
    const auto colon = text.rfind(':');
    if (colon == std::string::npos) {
      host = text;
    } else {
      if (colon == 0 || colon + 1 >= text.size()) {
        return std::nullopt;
      }
      host = text.substr(0, colon);
      port = text.substr(colon + 1);
    }
  }
  if (host.empty()) {
    return std::nullopt;
  }
  char *end = nullptr;
  errno = 0;
  const long port_number = std::strtol(port.c_str(), &end, 10);
  if (errno != 0 || !end || *end != '\0' || port_number < 1 ||
      port_number > 65535) {
    return std::nullopt;
  }
  return endpoint_t{"", host, std::to_string(port_number)};
}

const char *snapshot_t::connection_string() const {
  switch (connection) {
  case connection_e::disconnected:
    return "disconnected";
  case connection_e::connecting:
    return "connecting";
  case connection_e::connected:
    return "connected";
  case connection_e::error:
    return "error";
  }
  return "unknown";
}

namespace {
constexpr auto kTickPeriod = std::chrono::milliseconds(100);
constexpr size_t kRingCapacity = 512;
constexpr size_t kLargeMidiSlots = 4;
constexpr uint32_t kNoLargeSlot = 0xFFFFFFFFu;
constexpr size_t kMaxDiscovered = 256;

bool same_endpoint(const std::optional<endpoint_t> &a,
                   const std::optional<endpoint_t> &b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  if (!a.has_value()) {
    return true;
  }
  return a->name == b->name && a->host == b->host && a->port == b->port;
}

snapshot_t::connection_e
connection_from_peer_status(rtpmidid::rtppeer_t::status_e status,
                            bool has_target) {
  if (!has_target) {
    return snapshot_t::connection_e::disconnected;
  }
  if (status == rtpmidid::rtppeer_t::status_e::CONNECTED) {
    return snapshot_t::connection_e::connected;
  }
  if (status >= rtpmidid::rtppeer_t::status_e::DISCONNECTED) {
    return snapshot_t::connection_e::error;
  }
  return snapshot_t::connection_e::connecting;
}

void write_eventfd(const std::atomic<int> &fd) {
  const int value = fd.load(std::memory_order_acquire);
  if (value < 0) {
    return;
  }
  uint64_t one = 1;
  [[maybe_unused]] auto ret = ::write(value, &one, sizeof(one));
}
} // namespace

struct engine_manager_t;

struct session_impl_t {
  struct midi_event_t {
    uint32_t size = 0;
    uint32_t large_slot = kNoLargeSlot;
    std::array<uint8_t, engine_t::inline_midi_event_size> data{};
  };
  struct large_slot_t {
    std::vector<uint8_t> data;
  };

  engine_manager_t *manager = nullptr;

  // Lock-free SPSC rings. Outgoing is audio -> worker; incoming is worker ->
  // audio. Small events live inline in the ring; larger events (SysEx up to
  // 4 MiB) use a small FIFO of preallocated sequence slots referenced by
  // `large_slot`. The large slots are recycled in the same order as their
  // descriptors, so producer and consumer each need only one atomic index.
  std::array<midi_event_t, kRingCapacity> ring{};
  alignas(64) std::atomic<uint32_t> ring_head{0}; // producer writes
  alignas(64) std::atomic<uint32_t> ring_tail{0}; // consumer reads
  std::array<large_slot_t, kLargeMidiSlots> outgoing_large{};
  alignas(64) std::atomic<uint32_t> outgoing_large_head{0}; // producer writes
  alignas(64) std::atomic<uint32_t> outgoing_large_tail{0}; // consumer reads

  std::array<midi_event_t, kRingCapacity> incoming_ring{};
  alignas(64) std::atomic<uint32_t> incoming_head{0}; // worker writes
  alignas(64) std::atomic<uint32_t> incoming_tail{0}; // audio reads
  std::array<large_slot_t, kLargeMidiSlots> incoming_large{};
  alignas(64) std::atomic<uint32_t> incoming_large_head{0}; // worker writes
  alignas(64) std::atomic<uint32_t> incoming_large_tail{0}; // audio reads
  midi_event_t pending_incoming{};
  bool has_pending_incoming = false;

  std::atomic<uint64_t> events_queued{0};
  std::atomic<uint64_t> events_processed{0};
  std::atomic<uint64_t> events_sent{0};
  std::atomic<uint64_t> tx_no_peer{0};
  std::atomic<uint64_t> tx_dropped_queue_full{0};
  std::atomic<uint64_t> tx_dropped_too_long{0};
  std::atomic<uint64_t> tx_dropped_not_running{0};
  std::atomic<uint64_t> incoming_activity{0};
  std::atomic<uint64_t> rx_midi_events{0};
  std::atomic<uint64_t> rx_dropped_queue_full{0};
  std::atomic<uint64_t> rx_dropped_too_long{0};

  // Lock-free values for the CLAP audio thread.
  std::atomic<uint32_t> param_status{0};
  std::atomic<double> param_latency_ms{0.0};
  std::atomic<uint64_t> param_lost_packets{0};
  std::atomic<uint64_t> param_out_of_order{0};
  std::atomic<uint64_t> param_midi_sent{0};
  std::atomic<uint64_t> param_journal_pending{0};
  std::atomic<uint64_t> param_discovered{0};
  std::atomic<uint64_t> param_tx_dropped{0};
  std::atomic<uint32_t> param_peer_selector{0};

  mutable std::mutex target_mutex;
  std::optional<endpoint_t> desired_target;
  mutable std::mutex snapshot_mutex;
  snapshot_t latest_snapshot;

  std::atomic<bool> close_requested{false};
  std::atomic<bool> closed{false};

  // Worker-thread owned.
  std::unique_ptr<rtpmidid::rtpclient_t> client;
  rtpmidid::rtppeer_t::status_change_event_t::connection_t client_status_conn;
  rtpmidid::rtppeer_t::ck_event_t::connection_t client_ck_conn;
  rtpmidid::rtppeer_t::midi_sent_event_t::connection_t client_sent_conn;
  rtpmidid::rtppeer_t::activity_event_t::connection_t client_activity_conn;
  rtpmidid::rtppeer_t::midi_event_t::connection_t client_midi_conn;

  std::optional<endpoint_t> applied_target;
  std::vector<std::pair<std::string, std::string>> applied_candidates;
  std::string last_error;
  std::string last_attempt_phase;
  uint32_t retries = 0;
  rtpmidid::rtpclient_t::state_e last_client_state =
      rtpmidid::rtpclient_t::state_e::WaitToStart;
  std::chrono::steady_clock::time_point last_midi_sent{};
  std::chrono::steady_clock::time_point last_incoming_activity{};

  explicit session_impl_t(engine_manager_t *manager_) : manager(manager_) {}

  void reset_queues() {
    ring_head.store(0, std::memory_order_relaxed);
    ring_tail.store(0, std::memory_order_relaxed);
    outgoing_large_head.store(0, std::memory_order_relaxed);
    outgoing_large_tail.store(0, std::memory_order_relaxed);
    incoming_head.store(0, std::memory_order_relaxed);
    incoming_tail.store(0, std::memory_order_relaxed);
    incoming_large_head.store(0, std::memory_order_relaxed);
    incoming_large_tail.store(0, std::memory_order_relaxed);
    has_pending_incoming = false;
  }

  bool push_midi(const uint8_t *data, size_t size) {
    if (size == 0 || data == nullptr) {
      return false;
    }
    if (size > engine_t::max_midi_event_size) {
      tx_dropped_too_long.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    auto head = ring_head.load(std::memory_order_relaxed);
    auto next = (head + 1) % kRingCapacity;
    if (next == ring_tail.load(std::memory_order_acquire)) {
      tx_dropped_queue_full.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    uint32_t large_slot = kNoLargeSlot;
    if (size > engine_t::inline_midi_event_size) {
      const auto lhead = outgoing_large_head.load(std::memory_order_relaxed);
      const auto lnext = (lhead + 1) % kLargeMidiSlots;
      if (lnext == outgoing_large_tail.load(std::memory_order_acquire)) {
        tx_dropped_queue_full.fetch_add(1, std::memory_order_relaxed);
        return false;
      }
      try {
        outgoing_large[lhead].data.assign(data, data + size);
      } catch (const std::exception &) {
        tx_dropped_queue_full.fetch_add(1, std::memory_order_relaxed);
        return false;
      }
      large_slot = lhead;
      outgoing_large_head.store(lnext, std::memory_order_release);
    }
    auto &event = ring[head];
    event.size = static_cast<uint32_t>(size);
    event.large_slot = large_slot;
    if (large_slot == kNoLargeSlot) {
      std::memcpy(event.data.data(), data, size);
    }
    ring_head.store(next, std::memory_order_release);
    events_queued.fetch_add(1, std::memory_order_relaxed);
    return true;
  }

  bool pop_midi(midi_event_t &out) {
    auto tail = ring_tail.load(std::memory_order_relaxed);
    if (tail == ring_head.load(std::memory_order_acquire)) {
      return false;
    }
    out = ring[tail];
    ring_tail.store((tail + 1) % kRingCapacity, std::memory_order_release);
    return true;
  }

  void release_outgoing_event(const midi_event_t &event) {
    if (event.large_slot != kNoLargeSlot) {
      outgoing_large_tail.store((event.large_slot + 1) % kLargeMidiSlots,
                                std::memory_order_release);
    }
  }

  void push_received_midi(const uint8_t *data, size_t size) {
    if (size == 0 || data == nullptr) {
      return;
    }
    if (size > engine_t::max_midi_event_size) {
      rx_dropped_too_long.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    auto head = incoming_head.load(std::memory_order_relaxed);
    auto next = (head + 1) % kRingCapacity;
    if (next == incoming_tail.load(std::memory_order_acquire)) {
      rx_dropped_queue_full.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    uint32_t large_slot = kNoLargeSlot;
    if (size > engine_t::inline_midi_event_size) {
      const auto lhead = incoming_large_head.load(std::memory_order_relaxed);
      const auto lnext = (lhead + 1) % kLargeMidiSlots;
      if (lnext == incoming_large_tail.load(std::memory_order_acquire)) {
        rx_dropped_queue_full.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      try {
        incoming_large[lhead].data.assign(data, data + size);
      } catch (const std::exception &) {
        rx_dropped_queue_full.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      large_slot = lhead;
      incoming_large_head.store(lnext, std::memory_order_release);
    }
    auto &event = incoming_ring[head];
    event.size = static_cast<uint32_t>(size);
    event.large_slot = large_slot;
    if (large_slot == kNoLargeSlot) {
      std::memcpy(event.data.data(), data, size);
    }
    incoming_head.store(next, std::memory_order_release);
    rx_midi_events.fetch_add(1, std::memory_order_relaxed);
  }

  bool pop_received_event(midi_event_t &out) {
    auto tail = incoming_tail.load(std::memory_order_relaxed);
    if (tail == incoming_head.load(std::memory_order_acquire)) {
      return false;
    }
    out = incoming_ring[tail];
    incoming_tail.store((tail + 1) % kRingCapacity, std::memory_order_release);
    return true;
  }

  void release_pending_incoming() {
    if (has_pending_incoming) {
      if (pending_incoming.large_slot != kNoLargeSlot) {
        incoming_large_tail.store((pending_incoming.large_slot + 1) %
                                      kLargeMidiSlots,
                                  std::memory_order_release);
      }
      has_pending_incoming = false;
    }
  }

  bool pop_received_midi(const uint8_t *&data, size_t &size) {
    release_pending_incoming();
    midi_event_t event;
    if (!pop_received_event(event)) {
      data = nullptr;
      size = 0;
      return false;
    }
    pending_incoming = event;
    has_pending_incoming = true;
    if (event.large_slot == kNoLargeSlot) {
      data = pending_incoming.data.data();
    } else {
      data = incoming_large[event.large_slot].data.data();
    }
    size = event.size;
    return true;
  }

  void drain_ring();
  void publish_snapshot();
  void teardown_client();
  void apply_desired_target();

  bool push_outgoing_midi(const uint8_t *data, size_t size);
};

struct engine_manager_t {
  mutable std::mutex lifecycle_mutex;
  std::thread thread;
  std::atomic<int> wake_fd{-1};
  rtpmidid::poller_t::listener_t wake_listener;
  rtpmidid::poller_t::timer_t tick_timer;

  std::atomic<bool> running{false};
  std::atomic<bool> stop_requested{false};
  std::atomic<bool> discovery_enabled{true};

  std::mutex ready_mutex;
  std::condition_variable ready_cv;
  bool ready = false;
  bool ready_ok = false;

  std::mutex sessions_mutex;
  std::vector<std::shared_ptr<session_impl_t>> sessions;
  std::shared_ptr<session_impl_t> default_session;

  // Worker-thread owned.
  std::unique_ptr<rtpmidid::mdns_rtpmidi_t> mdns;
  using discover_signal_t =
      rtpmidid::signal_t<const std::string &, const std::string &,
                         const std::string &>;
  discover_signal_t::connection_t discover_conn;
  discover_signal_t::connection_t remove_conn;
  std::vector<discovered_endpoint_t> discovered;

  engine_manager_t();
  ~engine_manager_t();

  bool start();
  void stop();
  bool is_running() const { return running.load(std::memory_order_acquire); }

  std::shared_ptr<session_t> create_session();
  void close_session(std::shared_ptr<session_t> &session);

  void process_sessions(bool drain_ring);
  void on_discovered(const std::string &name, const std::string &address,
                     const std::string &port);
  void on_removed(const std::string &name, const std::string &address,
                  const std::string &port);
  void schedule_tick();
  void handle_wake();
  void worker_main();
};

void session_impl_t::drain_ring() {
  midi_event_t event;
  while (pop_midi(event)) {
    events_processed.fetch_add(1, std::memory_order_relaxed);
    if (!client || !client->peer.is_connected()) {
      tx_no_peer.fetch_add(1, std::memory_order_relaxed);
      release_outgoing_event(event);
      continue;
    }
    try {
      const uint8_t *data = event.large_slot == kNoLargeSlot
                                ? event.data.data()
                                : outgoing_large[event.large_slot].data.data();
      rtpmidid::io_bytes_reader reader(const_cast<uint8_t *>(data), event.size);
      client->peer.send_midi(reader, rtpmidid::now_local());
    } catch (const std::exception &e) {
      WARNING_RATE_LIMIT(5, "Could not send MIDI to RTP-MIDI peer: {}",
                         e.what());
    }
    release_outgoing_event(event);
  }
}

void session_impl_t::publish_snapshot() {
  snapshot_t snap;
  std::optional<endpoint_t> desired;
  {
    std::lock_guard<std::mutex> lock(target_mutex);
    desired = desired_target;
  }
  snap.has_target = desired.has_value() || applied_target.has_value();
  if (applied_target) {
    snap.target_name = applied_target->name;
    snap.target_host = applied_target->host;
    snap.target_port = applied_target->port;
  }
  if (desired) {
    if (!desired->name.empty()) {
      snap.target_name = desired->name;
    }
    if (snap.target_host.empty() && !desired->host.empty()) {
      snap.target_host = desired->host;
      snap.target_port = desired->port;
    }
  }

  if (client) {
    const auto &peer = client->peer;
    const auto state = client->state;
    if (state != last_client_state) {
      last_client_state = state;
      switch (state) {
      case rtpmidid::rtpclient_t::state_e::ConnectControl:
        last_attempt_phase = "control port handshake (no reply from peer)";
        last_error = "connecting: waiting for control port reply";
        break;
      case rtpmidid::rtpclient_t::state_e::ConnectMidi:
        last_attempt_phase = "MIDI port handshake";
        last_error = "connecting: waiting for MIDI port reply";
        break;
      case rtpmidid::rtpclient_t::state_e::ResolveNextIpPort:
      case rtpmidid::rtpclient_t::state_e::PrepareNextDNS:
        last_attempt_phase = "address resolution";
        last_error = "connecting: resolving peer address";
        break;
      case rtpmidid::rtpclient_t::state_e::SendCkShort:
      case rtpmidid::rtpclient_t::state_e::WaitSendCkShort:
      case rtpmidid::rtpclient_t::state_e::SendCkLong:
      case rtpmidid::rtpclient_t::state_e::WaitSendCkLong:
        last_attempt_phase = "latency check (CK)";
        last_error = "connected: waiting for latency check";
        break;
      case rtpmidid::rtpclient_t::state_e::Error:
        retries++;
        last_error = "connection failed during " + last_attempt_phase +
                     " - retrying every 10s (attempt " +
                     std::to_string(retries) + ")";
        break;
      default:
        break;
      }
    }
    snap.peer_status = peer.status;
    snap.error = last_error;
    snap.retries = retries;
    snap.connection =
        peer.status == rtpmidid::rtppeer_t::status_e::CONNECTED
            ? snapshot_t::connection_e::connected
            : (state == rtpmidid::rtpclient_t::state_e::Error
                   ? snapshot_t::connection_e::error
                   : connection_from_peer_status(peer.status, snap.has_target));
    if (peer.status == rtpmidid::rtppeer_t::status_e::CONNECTED) {
      last_error.clear();
      retries = 0;
      snap.error.clear();
      snap.retries = 0;
    }
    snap.latency_ms = double(peer.latency) / 10.0;
    auto stats = peer.stats.average_and_stddev();
    snap.latency_avg_ms = double(stats.average.count()) / 1e6;
    snap.latency_stddev_ms = double(stats.stddev.count()) / 1e6;

    const auto &journal = peer.recovery_journal.stats;
    snap.lost_packets = journal.losses;
    snap.out_of_order = journal.out_of_order;
    snap.malformed = journal.malformed;
    snap.notes_repaired_on = journal.notes_repaired_on;
    snap.notes_repaired_off = journal.notes_repaired_off;
    snap.feedback_received = journal.feedback_received;
    snap.feedback_sent = journal.feedback_sent;
    snap.journals_sent = journal.journals_sent;
    snap.guard_packets = journal.guard_packets;
    snap.journal_pending = peer.recovery_journal.sender_pending_commands();
    snap.sender_caught_up = peer.recovery_journal.sender_is_caught_up();
  } else {
    snap.error = last_error;
    snap.retries = retries;
    snap.connection = snap.has_target ? snapshot_t::connection_e::connecting
                                      : snapshot_t::connection_e::disconnected;
  }

  snap.midi_sent = events_sent.load(std::memory_order_relaxed);
  snap.midi_events_processed = events_processed.load(std::memory_order_relaxed);
  snap.tx_no_peer = tx_no_peer.load(std::memory_order_relaxed);
  snap.tx_dropped_queue_full =
      tx_dropped_queue_full.load(std::memory_order_relaxed);
  snap.tx_dropped_too_long =
      tx_dropped_too_long.load(std::memory_order_relaxed);
  snap.tx_dropped_not_running =
      tx_dropped_not_running.load(std::memory_order_relaxed);
  snap.incoming_activity = incoming_activity.load(std::memory_order_relaxed);
  snap.rx_midi_events = rx_midi_events.load(std::memory_order_relaxed);
  snap.rx_dropped_queue_full =
      rx_dropped_queue_full.load(std::memory_order_relaxed);
  snap.rx_dropped_too_long =
      rx_dropped_too_long.load(std::memory_order_relaxed);
  snap.discovery_active = manager && manager->mdns != nullptr;
  snap.discovery_ready =
      manager && manager->mdns && manager->mdns->client != nullptr;
  if (manager) {
    snap.discovered = manager->discovered;
  }
  std::sort(snap.discovered.begin(), snap.discovered.end(),
            [](const discovered_endpoint_t &a, const discovered_endpoint_t &b) {
              if (a.name != b.name) {
                return a.name < b.name;
              }
              if (a.address != b.address) {
                return a.address < b.address;
              }
              return a.port < b.port;
            });
  snap.last_midi_sent = last_midi_sent;
  snap.last_incoming_activity = last_incoming_activity;

  {
    std::lock_guard<std::mutex> lock(snapshot_mutex);
    latest_snapshot = snap;
  }

  param_status.store(static_cast<uint32_t>(snap.connection),
                     std::memory_order_relaxed);
  param_latency_ms.store(snap.latency_ms, std::memory_order_relaxed);
  param_lost_packets.store(snap.lost_packets, std::memory_order_relaxed);
  param_out_of_order.store(snap.out_of_order, std::memory_order_relaxed);
  param_midi_sent.store(snap.midi_sent, std::memory_order_relaxed);
  param_journal_pending.store(snap.journal_pending, std::memory_order_relaxed);
  param_discovered.store(snap.discovered.size(), std::memory_order_relaxed);
  uint64_t dropped = snap.tx_dropped_queue_full + snap.tx_dropped_too_long +
                     snap.tx_dropped_not_running + snap.tx_no_peer;
  param_tx_dropped.store(dropped, std::memory_order_relaxed);

  uint32_t peer_selector = 0;
  if (snap.has_target) {
    peer_selector = 256;
    for (size_t i = 0; i < snap.discovered.size() && i < 255; i++) {
      const auto &endpoint = snap.discovered[i];
      const bool match_name =
          !snap.target_name.empty() && endpoint.name == snap.target_name;
      const bool match_address =
          snap.target_name.empty() && !snap.target_host.empty() &&
          endpoint.address == snap.target_host &&
          std::to_string(endpoint.port) == snap.target_port;
      if (match_name || match_address) {
        peer_selector = uint32_t(i + 1);
        break;
      }
    }
  }
  param_peer_selector.store(peer_selector, std::memory_order_relaxed);
}

void session_impl_t::teardown_client() {
  applied_target.reset();
  applied_candidates.clear();
  if (client) {
    // Silence notes still sounding on the host (received via the journal's
    // session_end) while the midi_event subscriber is still connected. The
    // rtpclient destructor only sends BY and does not emit session_end.
    try {
      client->peer.disconnect();
    } catch (const std::exception &e) {
      WARNING_RATE_LIMIT(5, "Could not send goodbye to RTP-MIDI peer: {}",
                         e.what());
      try {
        client->peer.reset();
      } catch (...) {
      }
    } catch (...) {
      client->peer.reset();
    }
  }
  client_status_conn.disconnect();
  client_ck_conn.disconnect();
  client_sent_conn.disconnect();
  client_activity_conn.disconnect();
  client_midi_conn.disconnect();
  client.reset();
}

void session_impl_t::apply_desired_target() {
  std::optional<endpoint_t> want;
  {
    std::lock_guard<std::mutex> lock(target_mutex);
    want = desired_target;
  }
  if (!want) {
    if (applied_target) {
      teardown_client();
      applied_target.reset();
      INFO("RTP-MIDI bridge: no active peer");
    }
    last_error.clear();
    retries = 0;
    return;
  }

  endpoint_t resolved = *want;
  std::vector<std::pair<std::string, std::string>> candidates;
  if (!resolved.name.empty()) {
    const auto &discovered = manager->discovered;
    std::vector<discovered_endpoint_t> matches;
    for (const auto &endpoint : discovered) {
      if (endpoint.name == resolved.name) {
        matches.push_back(endpoint);
      }
    }
    if (matches.empty()) {
      if (applied_target) {
        teardown_client();
        INFO("RTP-MIDI bridge: waiting for endpoint \"{}\"", resolved.name);
      }
      last_error = "connecting: waiting for endpoint discovery";
      return;
    }
    // Prefer IPv4 candidates first; try every resolved address/interface so
    // an unreachable IPv6 (or wrong-interface) answer cannot block the peer.
    std::sort(
        matches.begin(), matches.end(),
        [](const discovered_endpoint_t &a, const discovered_endpoint_t &b) {
          const bool a6 = a.address.find(':') != std::string::npos;
          const bool b6 = b.address.find(':') != std::string::npos;
          if (a6 != b6) {
            return !a6;
          }
          if (a.address != b.address) {
            return a.address < b.address;
          }
          return a.port < b.port;
        });
    resolved.host = matches[0].address;
    resolved.port = std::to_string(matches[0].port);
    for (const auto &match : matches) {
      candidates.emplace_back(match.address, std::to_string(match.port));
    }
  } else {
    candidates.emplace_back(resolved.host, resolved.port);
  }

  if (same_endpoint(resolved, applied_target)) {
    applied_candidates = candidates;
    return;
  }

  teardown_client();
  applied_target = resolved;
  applied_candidates = candidates;
  if (resolved.host.empty()) {
    return;
  }
  try {
    client = std::make_unique<rtpmidid::rtpclient_t>("rtpmidid bridge");
    last_error.clear();
    last_attempt_phase.clear();
    retries = 0;
    last_client_state = rtpmidid::rtpclient_t::state_e::WaitToStart;
    // Keep failed-address fallback and reconnect responsive for a plugin.
    client->connect_timeout = std::chrono::seconds(3);
    client->reconnect_timeout = std::chrono::seconds(10);
    client_status_conn = client->peer.status_change_event.connect(
        [this](rtpmidid::rtppeer_t::status_e status) {
          INFO("RTP-MIDI bridge: peer status {}", status);
          publish_snapshot();
        });
    client_ck_conn = client->peer.ck_event.connect([this](float ms) {
      param_latency_ms.store(double(ms), std::memory_order_relaxed);
    });
    client_sent_conn = client->peer.midi_sent_event.connect([this]() {
      events_sent.fetch_add(1, std::memory_order_relaxed);
      last_midi_sent = std::chrono::steady_clock::now();
    });
    client_activity_conn = client->peer.activity_event.connect([this]() {
      incoming_activity.fetch_add(1, std::memory_order_relaxed);
      last_incoming_activity = std::chrono::steady_clock::now();
    });
    client_midi_conn = client->peer.midi_event.connect(
        [this](const rtpmidid::io_bytes_reader &events, local_time_t) {
          if (events.size() > 0 && events.start != nullptr) {
            push_received_midi(events.start, events.size());
          }
        });
    INFO("RTP-MIDI bridge: connecting to {}:{} ({} candidate{})", resolved.host,
         resolved.port, candidates.size(), candidates.size() == 1 ? "" : "s");
    // rtpclient tries pending addresses LIFO, so enqueue in reverse order.
    std::vector<rtpmidid::rtpclient_t::endpoint_t> addresses;
    addresses.reserve(candidates.size());
    for (auto it = candidates.rbegin(); it != candidates.rend(); ++it) {
      addresses.push_back({it->first, it->second});
    }
    client->add_server_addresses(addresses);
  } catch (const std::exception &e) {
    last_error = std::string("could not create client: ") + e.what();
    ERROR("RTP-MIDI bridge: could not create client for {}:{}: {}",
          resolved.host, resolved.port, e.what());
    teardown_client();
  }
}

bool session_impl_t::push_outgoing_midi(const uint8_t *data, size_t size) {
  if (!manager || !manager->is_running()) {
    tx_dropped_not_running.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  if (!push_midi(data, size)) {
    return false;
  }
  write_eventfd(manager->wake_fd);
  return true;
}

engine_manager_t::engine_manager_t() {
  default_session = std::make_shared<session_impl_t>(this);
  sessions.push_back(default_session);
}

engine_manager_t::~engine_manager_t() {
  stop();
  const int fd = wake_fd.exchange(-1, std::memory_order_acq_rel);
  if (fd >= 0) {
    ::close(fd);
  }
}

void engine_manager_t::process_sessions(bool drain) {
  std::vector<std::shared_ptr<session_impl_t>> current;
  {
    std::lock_guard<std::mutex> lock(sessions_mutex);
    current = sessions;
  }
  bool removed = false;
  for (auto &session : current) {
    if (session->close_requested.load(std::memory_order_acquire)) {
      session->teardown_client();
      session->closed.store(true, std::memory_order_release);
      removed = true;
      continue;
    }
    session->apply_desired_target();
    if (drain) {
      session->drain_ring();
    }
    session->publish_snapshot();
  }
  if (removed) {
    std::lock_guard<std::mutex> lock(sessions_mutex);
    sessions.erase(
        std::remove_if(sessions.begin(), sessions.end(),
                       [](const std::shared_ptr<session_impl_t> &session) {
                         return session->closed.load(std::memory_order_acquire);
                       }),
        sessions.end());
  }
}

void engine_manager_t::on_discovered(const std::string &name,
                                     const std::string &address,
                                     const std::string &port) {
  int port_number = 5004;
  try {
    port_number = std::stoi(port);
  } catch (...) {
    return;
  }
  auto it = std::find_if(discovered.begin(), discovered.end(),
                         [&](const discovered_endpoint_t &endpoint) {
                           return endpoint.name == name &&
                                  endpoint.address == address &&
                                  endpoint.port == port_number;
                         });
  if (it != discovered.end()) {
    return;
  }
  if (discovered.size() >= kMaxDiscovered) {
    WARNING_RATE_LIMIT(30, "RTP-MIDI bridge: too many discovered endpoints");
    return;
  }
  discovered.push_back({name, address, port_number});
  INFO("RTP-MIDI bridge: discovered \"{}\" at {}:{}", name, address,
       port_number);
  process_sessions(false);
}

void engine_manager_t::on_removed(const std::string &name,
                                  const std::string &address,
                                  const std::string &port) {
  int port_number = 5004;
  try {
    port_number = std::stoi(port);
  } catch (...) {
    return;
  }
  auto it = std::find_if(discovered.begin(), discovered.end(),
                         [&](const discovered_endpoint_t &endpoint) {
                           return endpoint.name == name &&
                                  endpoint.address == address &&
                                  endpoint.port == port_number;
                         });
  if (it == discovered.end()) {
    return;
  }
  discovered.erase(it);
  INFO("RTP-MIDI bridge: removed \"{}\" at {}:{}", name, address, port_number);
  process_sessions(false);
}

void engine_manager_t::schedule_tick() {
  tick_timer = rtpmidid::poller.add_timer_event(kTickPeriod, [this]() {
    try {
      process_sessions(true);
    } catch (const std::exception &e) {
      ERROR("RTP-MIDI bridge: tick failed: {}", e.what());
    } catch (...) {
      ERROR("RTP-MIDI bridge: tick failed with unknown error");
    }
    if (!stop_requested.load(std::memory_order_relaxed)) {
      try {
        schedule_tick();
      } catch (const std::exception &e) {
        ERROR("RTP-MIDI bridge: could not reschedule tick: {}", e.what());
      }
    }
  });
}

void engine_manager_t::handle_wake() {
  const int fd = wake_fd.load(std::memory_order_acquire);
  if (fd < 0) {
    return;
  }
  uint64_t value = 0;
  while (::read(fd, &value, sizeof(value)) == sizeof(value)) {
  }
  try {
    process_sessions(true);
  } catch (const std::exception &e) {
    ERROR("RTP-MIDI bridge: wake handling failed: {}", e.what());
  } catch (...) {
    ERROR("RTP-MIDI bridge: wake handling failed with unknown error");
  }
}

void engine_manager_t::worker_main() {
  bool ok = false;
  try {
    const int fd = wake_fd.load(std::memory_order_acquire);
    wake_listener =
        rtpmidid::poller.add_fd_in(fd, [this](int) { handle_wake(); });

    if (discovery_enabled.load(std::memory_order_relaxed)) {
      // A fresh Avahi client will re-announce every service. Drop the old list
      // so names cannot resolve to stale addresses from a previous engine run.
      discovered.clear();
      try {
        mdns = std::make_unique<rtpmidid::mdns_rtpmidi_t>();
        mdns->address_from_mdns = true;
        discover_conn = mdns->discover_event.connect(
            [this](const std::string &name, const std::string &address,
                   const std::string &port) {
              on_discovered(name, address, port);
            });
        remove_conn = mdns->remove_event.connect(
            [this](const std::string &name, const std::string &address,
                   const std::string &port) {
              on_removed(name, address, port);
            });
      } catch (const std::exception &e) {
        ERROR("RTP-MIDI bridge: mDNS discovery unavailable: {}", e.what());
        mdns.reset();
      }
    }

    process_sessions(true);
    schedule_tick();
    running.store(true, std::memory_order_release);
    ok = true;
  } catch (const std::exception &e) {
    ERROR("RTP-MIDI bridge: worker startup failed: {}", e.what());
  } catch (...) {
    ERROR("RTP-MIDI bridge: worker startup failed with unknown error");
  }

  {
    std::lock_guard<std::mutex> lock(ready_mutex);
    ready_ok = ok;
    ready = true;
  }
  ready_cv.notify_all();

  if (ok) {
    while (!stop_requested.load(std::memory_order_acquire)) {
      try {
        rtpmidid::poller.wait();
      } catch (const std::exception &e) {
        ERROR("RTP-MIDI bridge: poller error: {}", e.what());
      } catch (...) {
        ERROR("RTP-MIDI bridge: poller unknown error");
      }
    }
  }

  tick_timer.disable();
  {
    std::lock_guard<std::mutex> lock(sessions_mutex);
    for (auto &session : sessions) {
      session->teardown_client();
      if (session->close_requested.load(std::memory_order_acquire)) {
        session->closed.store(true, std::memory_order_release);
      }
    }
    sessions.erase(
        std::remove_if(sessions.begin(), sessions.end(),
                       [](const std::shared_ptr<session_impl_t> &session) {
                         return session->close_requested.load(
                                    std::memory_order_acquire) ||
                                session->closed.load(std::memory_order_acquire);
                       }),
        sessions.end());
  }
  discover_conn.disconnect();
  remove_conn.disconnect();
  mdns.reset();
  discovered.clear();
  wake_listener.stop();
  running.store(false, std::memory_order_release);
}

bool engine_manager_t::start() {
  std::lock_guard<std::mutex> lock(lifecycle_mutex);
  if (thread.joinable() || running.load()) {
    return true;
  }
  int fd = wake_fd.load(std::memory_order_acquire);
  if (fd < 0) {
    fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) {
      ERROR("RTP-MIDI bridge: could not create wake eventfd: {}",
            strerror(errno));
      return false;
    }
    wake_fd.store(fd, std::memory_order_release);
  } else {
    // Drop any wakeup left over from a previous run before starting the
    // worker; the fd is kept open across stop/start so writers never race
    // with close().
    uint64_t value = 0;
    while (::read(fd, &value, sizeof(value)) == sizeof(value)) {
    }
  }
  stop_requested.store(false, std::memory_order_release);
  {
    std::lock_guard<std::mutex> sessions_lock(sessions_mutex);
    for (auto &session : sessions) {
      session->reset_queues();
    }
  }
  {
    std::lock_guard<std::mutex> ready_lock(ready_mutex);
    ready = false;
    ready_ok = false;
  }

  try {
    thread = std::thread([this]() { worker_main(); });
  } catch (const std::exception &e) {
    ERROR("RTP-MIDI bridge: could not start worker thread: {}", e.what());
    return false;
  }

  bool ok = false;
  {
    std::unique_lock<std::mutex> ready_lock(ready_mutex);
    ready_cv.wait(ready_lock, [this]() { return ready; });
    ok = ready_ok;
  }
  if (!ok) {
    if (thread.joinable()) {
      thread.join();
    }
    running.store(false, std::memory_order_release);
    return false;
  }
  return true;
}

void engine_manager_t::stop() {
  std::lock_guard<std::mutex> lock(lifecycle_mutex);
  if (!thread.joinable()) {
    return;
  }
  stop_requested.store(true, std::memory_order_release);
  write_eventfd(wake_fd);
  thread.join();
  stop_requested.store(false, std::memory_order_release);
  running.store(false, std::memory_order_release);
  // close_session() may have raced with the worker's final sweep: finalize
  // any session that asked to close while the worker was exiting.
  {
    std::lock_guard<std::mutex> sessions_lock(sessions_mutex);
    for (auto &session : sessions) {
      if (session->close_requested.load(std::memory_order_acquire)) {
        session->teardown_client();
        session->closed.store(true, std::memory_order_release);
      }
    }
    sessions.erase(
        std::remove_if(sessions.begin(), sessions.end(),
                       [](const std::shared_ptr<session_impl_t> &session) {
                         return session->closed.load(std::memory_order_acquire);
                       }),
        sessions.end());
  }
}

std::shared_ptr<session_t> engine_manager_t::create_session() {
  auto impl = std::make_shared<session_impl_t>(this);
  {
    std::lock_guard<std::mutex> lock(sessions_mutex);
    sessions.push_back(impl);
  }
  write_eventfd(wake_fd);
  return std::shared_ptr<session_t>(new session_t(impl));
}

void engine_manager_t::close_session(std::shared_ptr<session_t> &session) {
  if (!session) {
    return;
  }
  auto impl = session->impl_;
  session.reset();
  if (!impl) {
    return;
  }
  if (running.load(std::memory_order_acquire)) {
    impl->close_requested.store(true, std::memory_order_release);
    write_eventfd(wake_fd);
    return;
  }
  std::lock_guard<std::mutex> lock(sessions_mutex);
  impl->close_requested.store(true, std::memory_order_release);
  impl->teardown_client();
  impl->closed.store(true, std::memory_order_release);
  sessions.erase(
      std::remove_if(sessions.begin(), sessions.end(),
                     [&](const std::shared_ptr<session_impl_t> &other) {
                       return other == impl;
                     }),
      sessions.end());
}

struct engine_t::impl_t : engine_manager_t {};

session_t::session_t(std::shared_ptr<session_impl_t> impl_)
    : impl_(std::move(impl_)) {}
session_t::~session_t() = default;

bool session_t::send_midi(const uint8_t *data, size_t size) {
  return impl_ && impl_->push_outgoing_midi(data, size);
}

void session_t::select_peer(const std::string &host, const std::string &port) {
  select_peer(endpoint_t{"", host, port.empty() ? "5004" : port});
}

void session_t::select_peer(const endpoint_t &endpoint) {
  if (!impl_) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(impl_->target_mutex);
    impl_->desired_target = endpoint;
  }
  if (impl_->manager) {
    write_eventfd(impl_->manager->wake_fd);
  }
}

void session_t::select_peer_by_name(const std::string &name) {
  select_peer(endpoint_t{name, "", ""});
}

void session_t::clear_peer() {
  if (!impl_) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(impl_->target_mutex);
    impl_->desired_target.reset();
  }
  if (impl_->manager) {
    write_eventfd(impl_->manager->wake_fd);
  }
}

std::optional<endpoint_t> session_t::target() const {
  if (!impl_) {
    return std::nullopt;
  }
  std::lock_guard<std::mutex> lock(impl_->target_mutex);
  return impl_->desired_target;
}

snapshot_t session_t::snapshot() const {
  if (!impl_) {
    return snapshot_t{};
  }
  std::lock_guard<std::mutex> lock(impl_->snapshot_mutex);
  return impl_->latest_snapshot;
}

param_values_t session_t::param_values() const {
  param_values_t values;
  if (!impl_) {
    return values;
  }
  values.status = impl_->param_status.load(std::memory_order_relaxed);
  values.latency_ms = impl_->param_latency_ms.load(std::memory_order_relaxed);
  values.lost_packets =
      impl_->param_lost_packets.load(std::memory_order_relaxed);
  values.out_of_order =
      impl_->param_out_of_order.load(std::memory_order_relaxed);
  values.midi_sent = impl_->param_midi_sent.load(std::memory_order_relaxed);
  values.journal_pending =
      impl_->param_journal_pending.load(std::memory_order_relaxed);
  values.discovered = impl_->param_discovered.load(std::memory_order_relaxed);
  values.tx_dropped = impl_->param_tx_dropped.load(std::memory_order_relaxed);
  values.peer_selector =
      impl_->param_peer_selector.load(std::memory_order_relaxed);
  return values;
}

bool session_t::pop_received_midi(const uint8_t *&data, size_t &size) {
  if (!impl_) {
    data = nullptr;
    size = 0;
    return false;
  }
  return impl_->pop_received_midi(data, size);
}

engine_t::engine_t() : impl_(std::make_unique<impl_t>()) {}

engine_t::~engine_t() { stop(); }

void engine_t::set_discovery_enabled(bool enabled) {
  impl_->discovery_enabled.store(enabled, std::memory_order_relaxed);
}

bool engine_t::discovery_enabled() const {
  return impl_->discovery_enabled.load(std::memory_order_relaxed);
}

bool engine_t::start() { return impl_->start(); }
void engine_t::stop() { impl_->stop(); }
bool engine_t::is_running() const { return impl_->is_running(); }

bool engine_t::send_midi(const uint8_t *data, size_t size) {
  return impl_->default_session->push_outgoing_midi(data, size);
}

void engine_t::select_peer(const std::string &host, const std::string &port) {
  session_t(impl_->default_session)
      .select_peer(endpoint_t{"", host, port.empty() ? "5004" : port});
}

void engine_t::select_peer(const endpoint_t &endpoint) {
  session_t(impl_->default_session).select_peer(endpoint);
}

void engine_t::select_peer_by_name(const std::string &name) {
  session_t(impl_->default_session).select_peer_by_name(name);
}

void engine_t::clear_peer() { session_t(impl_->default_session).clear_peer(); }

std::optional<endpoint_t> engine_t::target() const {
  return session_t(impl_->default_session).target();
}

snapshot_t engine_t::snapshot() const {
  return session_t(impl_->default_session).snapshot();
}

param_values_t engine_t::param_values() const {
  return session_t(impl_->default_session).param_values();
}

bool engine_t::pop_received_midi(const uint8_t *&data, size_t &size) {
  return session_t(impl_->default_session).pop_received_midi(data, size);
}

std::shared_ptr<session_t> engine_t::create_session() {
  return impl_->create_session();
}

void engine_t::close_session(std::shared_ptr<session_t> &session) {
  impl_->close_session(session);
}

engine_t &engine() {
  static engine_t instance;
  return instance;
}

} // namespace rtpmidid::bridge

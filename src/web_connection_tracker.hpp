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
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace rtpmididns {

/// Tracks accepted HTTP connections to bound concurrency and enforce a total
/// connection lifetime (including keep-alive parking). The tracker keeps a dup
/// of each socket so it can shut it down safely without racing against file
/// descriptor reuse.
class web_connection_tracker_t {
public:
  struct options_t {
    size_t max_connections = 10;
    std::chrono::milliseconds ttl{5000};
  };

  web_connection_tracker_t();
  explicit web_connection_tracker_t(options_t options);
  ~web_connection_tracker_t();
  web_connection_tracker_t(const web_connection_tracker_t &) = delete;
  web_connection_tracker_t &
  operator=(const web_connection_tracker_t &) = delete;

  /// Accept @p socket if fewer than max_connections are tracked. Returns false
  /// when the connection should be rejected.
  bool admit(int socket);
  /// Number of tracked connections, after expiring closed/expired ones.
  size_t size();

private:
  struct tracked_connection_t {
    int original_fd = -1;
    int dup_fd = -1;
    uint64_t cookie = 0;
    bool has_cookie = false;
    std::chrono::steady_clock::time_point deadline;
  };

  void run();
  void reap_locked(std::chrono::steady_clock::time_point now);
  bool original_still_open(const tracked_connection_t &connection) const;
  void release_locked(tracked_connection_t &connection, bool shutdown_socket);

  options_t options_;
  mutable std::mutex mutex_;
  std::condition_variable condition_;
  std::vector<tracked_connection_t> connections_;
  bool shutdown_ = false;
  std::thread worker_;
};

} // namespace rtpmididns

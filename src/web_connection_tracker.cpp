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
#include "web_connection_tracker.hpp"

#include <algorithm>
#include <cerrno>
#include <sys/socket.h>
#include <unistd.h>

namespace rtpmididns {

namespace {
constexpr auto REAP_INTERVAL = std::chrono::milliseconds(20);

bool socket_cookie(int fd, uint64_t &cookie) {
#ifdef SO_COOKIE
  socklen_t length = sizeof(cookie);
  return ::getsockopt(fd, SOL_SOCKET, SO_COOKIE, &cookie, &length) == 0;
#else
  (void)fd;
  (void)cookie;
  return false;
#endif
}
} // namespace

web_connection_tracker_t::web_connection_tracker_t()
    : web_connection_tracker_t(options_t{}) {}

web_connection_tracker_t::web_connection_tracker_t(options_t options)
    : options_(options), worker_([this] { run(); }) {}

web_connection_tracker_t::~web_connection_tracker_t() {
  {
    std::lock_guard lock(mutex_);
    shutdown_ = true;
  }
  condition_.notify_all();
  if (worker_.joinable())
    worker_.join();
  std::lock_guard lock(mutex_);
  for (auto &connection : connections_)
    release_locked(connection, false);
  connections_.clear();
}

bool web_connection_tracker_t::original_still_open(
    const tracked_connection_t &connection) const {
  if (!connection.has_cookie)
    return true;
  uint64_t current = 0;
  if (!socket_cookie(connection.original_fd, current))
    return false;
  return current == connection.cookie;
}

void web_connection_tracker_t::release_locked(tracked_connection_t &connection,
                                              bool shutdown_socket) {
  if (connection.dup_fd >= 0) {
    if (shutdown_socket)
      ::shutdown(connection.dup_fd, SHUT_RDWR);
    ::close(connection.dup_fd);
    connection.dup_fd = -1;
  }
}

bool web_connection_tracker_t::admit(int socket) {
  if (socket < 0)
    return false;
  std::lock_guard lock(mutex_);
  if (shutdown_)
    return false;
  reap_locked(std::chrono::steady_clock::now());
  if (connections_.size() >= options_.max_connections)
    return false;
  const int dup_fd = ::dup(socket);
  if (dup_fd < 0)
    return false;
  tracked_connection_t connection;
  connection.original_fd = socket;
  connection.dup_fd = dup_fd;
  connection.has_cookie = socket_cookie(socket, connection.cookie);
  connection.deadline = std::chrono::steady_clock::now() + options_.ttl;
  connections_.push_back(connection);
  condition_.notify_all();
  return true;
}

size_t web_connection_tracker_t::size() {
  std::lock_guard lock(mutex_);
  reap_locked(std::chrono::steady_clock::now());
  return connections_.size();
}

void web_connection_tracker_t::reap_locked(
    std::chrono::steady_clock::time_point now) {
  for (auto it = connections_.begin(); it != connections_.end();) {
    bool remove = false;
    bool shutdown_socket = false;
    if (!original_still_open(*it)) {
      // The HTTP server already closed its side; release the dup so the peer
      // sees the close promptly and the slot is available again.
      remove = true;
    } else if (now >= it->deadline) {
      shutdown_socket = true;
      remove = true;
    } else if (it->dup_fd >= 0) {
      char byte = 0;
      const auto result = ::recv(it->dup_fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
      if (result == 0) {
        remove = true;
      } else if (result < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
                 errno != EINTR) {
        remove = true;
      }
    }
    if (remove) {
      release_locked(*it, shutdown_socket);
      it = connections_.erase(it);
    } else {
      ++it;
    }
  }
}

void web_connection_tracker_t::run() {
  std::unique_lock lock(mutex_);
  while (!shutdown_) {
    const auto now = std::chrono::steady_clock::now();
    reap_locked(now);
    auto next = now + REAP_INTERVAL;
    for (const auto &connection : connections_)
      next = std::min(next, connection.deadline);
    condition_.wait_until(lock, next, [this] { return shutdown_; });
  }
}

} // namespace rtpmididns

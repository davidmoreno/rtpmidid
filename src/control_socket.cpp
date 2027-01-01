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
#include "control_socket.hpp"
#include "control_commands.hpp"
#include "factory.hpp"
#include "settings.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <grp.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "json.hpp"
#include "midipeer.hpp"
#include "stringpp.hpp"
#include <rtpmidid/mdns_rtpmidi.hpp>

namespace rtpmididns {
// NOLINTNEXTLINE
extern const char *VERSION;

const char *const MSG_CLOSE_CONN =
    "{\"event\": \"close\", \"detail\": \"Shutdown\", \"code\": 0}\n";
const char *const MSG_TOO_LONG =
    "{\"event\": \"close\", \"detail\": \"Message too long\", \"code\": 1}\n";
// const char *const MSG_UNKNOWN_COMMAND =
//     "{\"error\": \"Unknown command\", \"code\": 2}";

static const std::regex PEER_COMMAND_RE = std::regex("^(\\d*)\\.(.*)");

namespace {
bool send_all(int fd, const char *data, size_t size) {
  size_t sent = 0;
  while (sent < size) {
    const auto n = ::send(fd, data + sent, size - sent, MSG_NOSIGNAL);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return false;
    }
    if (n == 0)
      return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}
} // namespace

control_socket_t::control_socket_t() {
  // Stateful commands must run on the poller thread, just like the web API.
  // socket I/O and JSON parsing stay here on the dedicated control thread.
  command_queue_ = std::make_unique<queue_t>(
      [this](const control_call_t &call) -> api_result_t {
        return execute_control_call(*this, call);
      });

  wake_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (wake_fd < 0) {
    ERROR("Could not create control socket eventfd: {}", strerror(errno));
    return;
  }

  std::string &socketfile = settings.control_filename;

  int ret = unlink(socketfile.c_str());
  if (ret >= 0) {
    INFO("Removed old control socket. Creating new one.");
  }

  socket = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (socket == -1) {
    ERROR("Error creating socket: {}", strerror(errno));
    return;
  }
  struct sockaddr_un addr = {};
  // memset(&addr, 0, sizeof(struct sockaddr_un));
  addr.sun_family = AF_UNIX;
  // NOLINTNEXTLINE
  strncpy(addr.sun_path, socketfile.c_str(), sizeof(addr.sun_path) - 1);

  // NOLINTNEXTLINE
  ret = bind(socket, (const struct sockaddr *)(&addr),
             sizeof(struct sockaddr_un));
  if (ret == -1) {
    ERROR("Error Binding socket at {}: {}", socketfile, strerror(errno));
    close(socket);
    socket = -1;
    return;
  }
  if (listen(socket, 20) == -1) {
    ERROR("Error Listening to socket at {}: {}", socketfile, strerror(errno));
    close(socket);
    socket = -1;
    return;
  }
  // Keep the control socket owner-readable/writable and allow members of the
  // configured group (audio by default, matching the Debian/RPM systemd unit
  // and container user) to use the CLI/control protocol.
  if (!settings.control_group.empty()) {
    struct group *group = ::getgrnam(settings.control_group.c_str());
    if (!group) {
      WARNING("Control socket group '{}' does not exist; keeping current "
              "group",
              settings.control_group);
    } else if (::chown(socketfile.c_str(), static_cast<uid_t>(-1),
                       group->gr_gid) < 0) {
      WARNING("Could not set control socket group '{}' (gid {}): {}",
              settings.control_group, group->gr_gid, strerror(errno));
    }
  }
  if (::chmod(socketfile.c_str(), 0660) < 0) {
    WARNING("Could not set control socket permissions to 0660: {}",
            strerror(errno));
  }
  start_time = time(NULL);
  stopping_.store(false);
  worker_ = std::thread([this] { this->run(); });
  INFO("Control socket ready at {}", socketfile);
}

// NOLINTNEXTLINE(bugprone-exception-escape)
rtpmididns::control_socket_t::~control_socket_t() noexcept {
  // Wake a control worker blocked on the poller before joining it.
  if (command_queue_)
    command_queue_->close("control socket shutting down");
  stopping_.store(true);
  wake();
  if (worker_.joinable())
    worker_.join();

  for (auto &client : clients) {
    if (client.fd >= 0) {
      if (!send_all(client.fd, MSG_CLOSE_CONN, strlen(MSG_CLOSE_CONN)))
        DEBUG("Could not send goodbye packet to control.");
      ::close(client.fd);
      client.fd = -1;
    }
  }
  clients.clear();
  if (socket >= 0) {
    ::close(socket);
    socket = -1;
  }
  if (wake_fd >= 0) {
    ::close(wake_fd);
    wake_fd = -1;
  }
  command_queue_.reset();
  DEBUG("Closed control socket");
}

void control_socket_t::wake() {
  if (wake_fd < 0)
    return;
  const uint64_t one = 1;
  ssize_t written;
  do {
    written = ::write(wake_fd, &one, sizeof(one));
  } while (written < 0 && errno == EINTR);
  if (written < 0 && errno != EAGAIN)
    WARNING("Control socket eventfd write failed: {}", strerror(errno));
}

void control_socket_t::drain_wake() {
  if (wake_fd < 0)
    return;
  uint64_t value = 0;
  for (;;) {
    const auto n = ::read(wake_fd, &value, sizeof(value));
    if (n > 0)
      continue;
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
      WARNING("Control socket eventfd read failed: {}", strerror(errno));
    return;
  }
}

void control_socket_t::run() {
  while (!stopping_.load(std::memory_order_relaxed)) {
    std::vector<struct pollfd> pfds;
    pfds.reserve(2 + clients.size());
    pfds.push_back({wake_fd, POLLIN, 0});
    if (socket >= 0)
      pfds.push_back({socket, POLLIN, 0});
    const size_t client_start = pfds.size();
    for (const auto &client : clients)
      pfds.push_back({client.fd, POLLIN, 0});

    const auto n = ::poll(pfds.data(), pfds.size(), -1);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      ERROR("Control socket poll failed: {}", strerror(errno));
      break;
    }
    if (stopping_.load(std::memory_order_relaxed))
      break;
    if (pfds[0].revents & POLLIN)
      drain_wake();

    const bool listener_ready =
        socket >= 0 &&
        (pfds[1].revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL));
    std::vector<int> ready_clients;
    for (size_t i = client_start; i < pfds.size(); i++) {
      if (pfds[i].revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL))
        ready_clients.push_back(pfds[i].fd);
    }
    if (listener_ready)
      connection_ready();
    for (int fd : ready_clients)
      data_ready(fd);
  }
}

void rtpmididns::control_socket_t::connection_ready() {
  int fd;
  do {
    fd = accept(socket, nullptr, nullptr);
  } while (fd == -1 && errno == EINTR);

  if (fd != -1) {
    if (clients.size() >= max_clients) {
      WARNING_RATE_LIMIT(30,
                         "Control socket client limit ({}) reached, "
                         "closing new connection",
                         max_clients);
      ::close(fd);
      return;
    }
    clients.push_back(client_t{fd});
    // DEBUG("Added control connection: {}", fd);
  } else {
    ERROR("\"accept()\" failed, continuing...");
  }
}

void control_socket_t::data_ready(int fd) {
  char buf[1024]; // NOLINT
  ssize_t l;
  do {
    l = recv(fd, buf, sizeof(buf), 0); // NOLINT
  } while (l < 0 && errno == EINTR);
  auto remove_client = [&](int client_fd) {
    auto it =
        std::find_if(clients.begin(), clients.end(), [client_fd](auto &client) {
          return client.fd == client_fd;
        });
    if (it != clients.end()) {
      ::close(it->fd);
      clients.erase(it);
    } else if (client_fd >= 0) {
      ::close(client_fd);
    }
  };
  if (l <= 0) {
    remove_client(fd);
    return;
  }
  if (l >= static_cast<ssize_t>(sizeof(buf) - 1)) {
    if (!send_all(fd, MSG_TOO_LONG, strlen(MSG_TOO_LONG))) {
      ERROR(
          "Could not send msg too long to control socket! Closing connection.");
      remove_client(fd);
    }
    return;
  }
  buf[l] = 0;                               // NOLINT
  auto ret = parse_command(trim_copy(buf)); // NOLINT
  ret += "\n";
  if (!send_all(fd, ret.c_str(), ret.length())) {
    ERROR("Could not send msg to control socket! Closing Connection.");
    remove_client(fd);
  }
}

std::string control_socket_t::parse_command(const std::string &command) {
  auto error_response = [](const std::string &message) {
    return json::serialize(error_result_t{message});
  };
  struct raw_request_t {
    std::optional<std::string> method;
    request_id_t id = nullptr;
    std::string_view params = "{}";
  };
  raw_request_t request;
  try {
    json::Reader reader(command);
    reader.start_object();
    std::string key;
    while (reader.next_object_key(key)) {
      if (key == "method") {
        std::string method;
        reader.read_string(method);
        request.method = std::move(method);
      } else if (key == "id") {
        json::read(reader, request.id);
      } else if (key == "params") {
        request.params = reader.read_raw_value();
      } else {
        reader.skip_value();
      }
    }
    reader.end_object();
    reader.finish();
  } catch (const std::exception &e) {
    return error_response(e.what());
  }
  if (!request.method)
    return error_response("Need a JSON object with a string method");

  control_call_t call;
  try {
    call = parse_control_call(*request.method, request.params);
  } catch (const std::exception &e) {
    control_response_t response;
    response.id = request.id;
    response.error = e.what();
    return json::serialize(response);
  }

  control_response_t response;
  response.id = request.id;
  if (!command_queue_) {
    response.error = "control command queue unavailable";
    return json::serialize(response);
  }
  auto result = command_queue_->send_and_wait(call);
  if (!result.ok) {
    if (result.timed_out) {
      response.error = "control command timed out";
    } else {
      response.error =
          result.error.empty() ? "control command failed" : result.error;
      if (!result.closed)
        ERROR("Error running method: {}", *response.error);
    }
    return json::serialize(response);
  }
  try {
    if (std::holds_alternative<peer_command_call_t>(call)) {
      if (auto *error = std::get_if<error_result_t>(&result.value)) {
        response.error = error->error;
      } else {
        response.result = std::move(result.value);
      }
    } else {
      response.result = std::move(result.value);
    }
    return json::serialize(response);
  } catch (const std::exception &e) {
    ERROR("Error running method: {}", e.what());
    response.result.reset();
    response.error = e.what();
    return json::serialize(response);
  }
}
} // namespace rtpmididns

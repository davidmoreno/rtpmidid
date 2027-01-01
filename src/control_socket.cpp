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
#include <cerrno>
#include <cstring>
#include <grp.h>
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

control_socket_t::control_socket_t() {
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
  connection_listener = rtpmidid::poller.add_fd_in(
      socket, [this](int fd) { this->connection_ready(); });
  INFO("Control socket ready at {}", socketfile);
  start_time = time(NULL);
}

// NOLINTNEXTLINE(bugprone-exception-escape)
rtpmididns::control_socket_t::~control_socket_t() noexcept {
  for (auto &client : clients) {
    client.listener.stop();

    auto n = write(client.fd, MSG_CLOSE_CONN, strlen(MSG_CLOSE_CONN));
    if (n < 0) {
      DEBUG("Could not send goodbye packet to control.");
    }
    close(client.fd);
  }
  connection_listener.stop();
  close(socket);
  DEBUG("Closed control socket");
}

void rtpmididns::control_socket_t::connection_ready() {
  int fd = accept(socket, NULL, NULL);

  if (fd != -1) {
    if (clients.size() >= max_clients) {
      WARNING_RATE_LIMIT(30,
                         "Control socket client limit ({}) reached, "
                         "closing new connection",
                         max_clients);
      ::close(fd);
      return;
    }
    client_t client;
    client.listener = rtpmidid::poller.add_fd_in(
        fd, [this](int fd) { this->data_ready(fd); });
    client.fd = fd;
    clients.push_back(std::move(client));
    // DEBUG("Added control connection: {}", fd);
  } else {
    ERROR("\"accept()\" failed, continuing...");
  }
}

void control_socket_t::data_ready(int fd) {
  char buf[1024];                           // NOLINT
  size_t l = recv(fd, buf, sizeof(buf), 0); // NOLINT
  auto remove_client = [&](int client_fd) {
    auto it =
        std::find_if(clients.begin(), clients.end(), [client_fd](auto &client) {
          return client.fd == client_fd;
        });
    if (it != clients.end()) {
      it->listener.stop();
      close(it->fd);
      clients.erase(it);
    } else if (client_fd >= 0) {
      ::close(client_fd);
    }
  };
  if (l <= 0) {
    remove_client(fd);
    return;
  }
  if (l >= sizeof(buf) - 1) {
    auto w = write(fd, MSG_TOO_LONG, strlen(MSG_TOO_LONG));
    if (w < 0) {
      ERROR(
          "Could not send msg too long to control socket! Closing connection.");
      remove_client(fd);
    }
    return;
  }
  buf[l] = 0;                               // NOLINT
  auto ret = parse_command(trim_copy(buf)); // NOLINT
  ret += "\n";
  auto w = write(fd, ret.c_str(), ret.length());
  if (w < 0) {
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
  try {
    api_result_t result = execute_control_call(*this, call);
    if (std::holds_alternative<peer_command_call_t>(call)) {
      if (auto *error = std::get_if<error_result_t>(&result)) {
        response.error = error->error;
      } else {
        response.result = std::move(result);
      }
    } else {
      response.result = std::move(result);
    }
    return json::serialize(response);
  } catch (const std::exception &e) {
    ERROR("Error running method: {}", e.what());
    response.error = e.what();
    return json::serialize(response);
  }
}
} // namespace rtpmididns

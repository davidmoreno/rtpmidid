#pragma once
#include "command_queue.hpp"
#include "control_commands.hpp"
#include "json.hpp"
#include "rtpmidid/poller.hpp"
#include "web_connection_tracker.hpp"
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace rtpmididns {
class control_socket_t;

/// [[json/wo]]
struct health_t {
  std::string status;
  std::string version;
};

/// [[json/wo]]
struct api_command_info_t {
  std::string name;
  std::string method;
  std::string path;
  std::string description;
};

/// [[json/wo]]
struct api_discovery_t {
  std::string name;
  std::vector<api_command_info_t> commands;
  std::string openapi;
  std::string ui;
  std::optional<std::string> swagger;
};

/// [[json/wo]]
struct connections_entry_t {
  uint32_t from = 0;
  uint32_t to = 0;
};

/// [[json/wo]]
struct connections_response_t {
  std::vector<connections_entry_t> connections;
};

using web_body_t =
    std::variant<error_result_t, empty_result_t, ok_result_t, daemon_status_t,
                 connect_result_t, export_error_t, peer_status_t,
                 router_create_help_t, std::vector<help_entry_t>,
                 std::vector<device_entry_t>, alsa_list_t,
                 alsa_operation_result_t, health_t, api_discovery_t,
                 connections_response_t, std::vector<peer_status_t>>;

inline web_body_t to_web_body(api_result_t result) {
  return std::visit([](auto &&value) -> web_body_t { return std::move(value); },
                    result);
}

struct web_reply_t {
  int status = 200;
  web_body_t body;
};

class web_api_t {
  int socket = -1;
  rtpmidid::poller_t::listener_t listener;
  std::thread server_thread;
  mutable std::mutex control_mutex_;
  std::shared_ptr<control_socket_t> control_;
  using web_request_t = std::function<web_reply_t()>;
  using web_response_queue_t = response_queue_t<web_reply_t>;
  using web_command_queue_t = command_queue_t<web_request_t, web_reply_t>;
  std::unique_ptr<web_command_queue_t> command_queue_;
  std::shared_ptr<web_connection_tracker_t> connection_tracker_;

public:
  using reply_t = web_response_queue_t::result_t;
  using request_t = web_request_t;

  web_api_t(std::shared_ptr<control_socket_t> control, uint16_t port,
            const std::string &bind_address = "127.0.0.1");
  ~web_api_t() noexcept;

  void set_control(std::shared_ptr<control_socket_t> control);
  std::shared_ptr<control_socket_t> control_snapshot() const;
  /// Execute a request on the poller thread, blocking this (HTTP worker) thread
  /// until the response queue is answered, closed or times out. Called from
  /// the poller/owner thread it executes inline.
  reply_t run_on_poller(request_t request,
                        std::optional<std::chrono::milliseconds> timeout =
                            std::chrono::milliseconds{5000});

  std::string route(const std::string &method, const std::string &path,
                    const std::string &body);
};
} // namespace rtpmididns

// Generated serializer/deserializer specializations for these models.
#include "web_json.hpp"

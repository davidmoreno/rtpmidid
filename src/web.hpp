#pragma once
#include "command_queue.hpp"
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

namespace rtpmididns {
class control_socket_t;

struct web_reply_t {
  int status = 200;
  json_t body;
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

private:
  json_t connections() const;
};
} // namespace rtpmididns

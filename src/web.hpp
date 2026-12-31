#pragma once
#include "json.hpp"
#include "rtpmidid/poller.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>

namespace rtpmididns {
class control_socket_t;

class web_api_t {
  int socket = -1;
  rtpmidid::poller_t::listener_t listener;
  std::thread server_thread;
  std::shared_ptr<control_socket_t> control_;

public:
  web_api_t(std::shared_ptr<control_socket_t> control, uint16_t port,
            const std::string &bind_address = "127.0.0.1");
  ~web_api_t() noexcept;

  void set_control(std::shared_ptr<control_socket_t> control);
  std::string route(const std::string &method, const std::string &path,
                    const std::string &body);

private:
  json_t connections() const;
};
} // namespace rtpmididns

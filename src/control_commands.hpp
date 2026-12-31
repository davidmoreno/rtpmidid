#pragma once

#include "json.hpp"
#include <functional>
#include <string>
#include <vector>

namespace rtpmididns {
class control_socket_t;

struct control_command_t {
  const char *name;
  /// HTTP method for the REST route: "GET" for read-only commands, "POST"
  /// (or "DELETE") for mutating commands.
  const char *method;
  const char *description;
  std::function<json_t(control_socket_t &, const json_t &)> func;
};

const std::vector<control_command_t> &control_commands();
json_t run_control_command(control_socket_t &control, const std::string &method,
                           const json_t &params);
} // namespace rtpmididns

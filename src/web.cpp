#include "web.hpp"

#include "control_commands.hpp"
#include "control_socket.hpp"
#include "json.hpp"
#include "midipeer.hpp"
#include "midirouter.hpp"
#include "rtpmidid/logger.hpp"
#include "settings.hpp"

#include "../third_party/cpp-httplib/httplib.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <iomanip>
#include <memory>
#include <mutex>
#include <openssl/evp.h>
#include <sstream>
#include <string>
#include <thread>

namespace rtpmididns {
extern const char *VERSION;

namespace {
constexpr size_t MAX_REQUEST = 16 * 1024;

class single_thread_task_queue_t : public httplib::TaskQueue {
  std::mutex mutex_;
  std::condition_variable condition_;
  std::deque<std::function<void()>> pending;
  bool shutdown_ = false;
  std::thread worker;

  void run() {
    for (;;) {
      std::function<void()> fn;
      {
        std::unique_lock lock(mutex_);
        condition_.wait(lock, [&] { return shutdown_ || !pending.empty(); });
        if (pending.empty() && shutdown_)
          return;
        fn = std::move(pending.front());
        pending.pop_front();
      }
      fn();
    }
  }

public:
  single_thread_task_queue_t() : worker([this] { run(); }) {}
  ~single_thread_task_queue_t() override { shutdown(); }

  bool enqueue(std::function<void()> fn) override {
    std::unique_lock lock(mutex_);
    if (shutdown_)
      return false;
    pending.push_back(std::move(fn));
    condition_.notify_one();
    return true;
  }
  void shutdown() override {
    {
      std::unique_lock lock(mutex_);
      if (shutdown_)
        return;
      shutdown_ = true;
    }
    condition_.notify_all();
    if (worker.joinable())
      worker.join();
  }
  // This queue runs one task at a time. Reporting it lets httplib's keep-alive
  // parking hand idle connections to its event loop instead of keeping the
  // only worker blocked on a kept-alive connection until its read timeout.
  size_t max_threads() const override { return 1; }
};

std::unique_ptr<httplib::Server> server;
std::unique_ptr<httplib::Server> test_server;
std::atomic<uint16_t> bound_port{0};

std::string join_path(const std::string &base, const std::string &relative) {
  if (base.empty())
    return relative;
  if (base.back() == '/')
    return base + relative;
  return base + "/" + relative;
}

std::string url_path(const std::string &command) {
  std::string path = "/api/v1/";
  for (char c : command)
    path += c == '.' ? '/' : c;
  return path;
}

const control_command_t *find_command_for_path(const std::string &path) {
  for (const auto &command : control_commands()) {
    if (path == url_path(command.name))
      return &command;
  }
  return nullptr;
}

json::value_t parse_json_body(const httplib::Request &req) {
  if (req.body.empty())
    return json::value_t::object();
  auto parsed = json::value_t::parse(req.body);
  if (!parsed.is_object() && !parsed.is_array())
    throw std::invalid_argument("JSON body must be an object or array");
  return parsed;
}

template <typename T>
void set_json(httplib::Response &res, int status, const T &body) {
  res.status = status;
  res.set_content(json::serialize(body), "application/json");
}

void set_error(httplib::Response &res, int status, const std::string &error) {
  set_json(res, status, json::value_t{{"error", error}});
}

int status_for_error(const std::string &error) {
  if (error.find("Unknown") != std::string::npos ||
      error.find("not found") != std::string::npos)
    return 404;
  return 400;
}

void set_queue_error(httplib::Response &res, const web_api_t::reply_t &reply) {
  if (reply.timed_out)
    return set_error(res, 504, "control command timed out");
  if (reply.closed)
    return set_error(res, 503,
                     reply.error.empty() ? "web command queue closed"
                                         : reply.error);
  set_error(res, 500,
            reply.error.empty() ? "control command failed" : reply.error);
}

void set_reply(httplib::Response &res, const web_api_t::reply_t &reply) {
  if (!reply.ok)
    return set_queue_error(res, reply);
  set_json(res, reply.value.status, reply.value.body);
}

void dispatch_command(web_api_t &web, httplib::Response &res,
                      const std::string &command, json::value_t params) {
  auto control = web.control_snapshot();
  if (!control)
    return set_error(res, 500, "control socket unavailable");
  auto reply = web.run_on_poller([control, command,
                                  params = std::move(params)]() -> web_reply_t {
    try {
      auto result = run_control_command(*control, command, params);
      if (result.is_object() && result.contains("error") &&
          result["error"].is_string())
        return {status_for_error(result["error"].get<std::string>()), result};
      return {200, result};
    } catch (const std::exception &e) {
      return {400, json::value_t{{"error", e.what()}}};
    }
  });
  set_reply(res, reply);
}

std::string sha256_hex(const std::string &value) {
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int digest_size = 0;
  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  if (!ctx || EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1 ||
      EVP_DigestUpdate(ctx, value.data(), value.size()) != 1 ||
      EVP_DigestFinal_ex(ctx, digest, &digest_size) != 1) {
    if (ctx)
      EVP_MD_CTX_free(ctx);
    return {};
  }
  EVP_MD_CTX_free(ctx);
  std::ostringstream out;
  out << std::hex << std::setfill('0');
  for (unsigned int i = 0; i < digest_size; i++)
    out << std::setw(2) << static_cast<unsigned int>(digest[i]);
  return out.str();
}

std::string decode_basic_auth(const std::string &value) {
  if (value.rfind("Basic ", 0) != 0)
    return {};
  auto encoded = value.substr(6);
  std::string decoded;
  int bits = 0;
  unsigned int accumulator = 0;
  for (char c : encoded) {
    if (c == '=')
      break;
    int digit = -1;
    if (c >= 'A' && c <= 'Z')
      digit = c - 'A';
    else if (c >= 'a' && c <= 'z')
      digit = c - 'a' + 26;
    else if (c >= '0' && c <= '9')
      digit = c - '0' + 52;
    else if (c == '+')
      digit = 62;
    else if (c == '/')
      digit = 63;
    else
      return {};
    accumulator = (accumulator << 6) | static_cast<unsigned int>(digit);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      decoded.push_back(static_cast<char>((accumulator >> bits) & 0xFF));
    }
  }
  return decoded;
}

bool constant_time_equal(const std::string &left, const std::string &right) {
  if (left.size() != right.size())
    return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < left.size(); i++)
    diff |= static_cast<unsigned char>(left[i] ^ right[i]);
  return diff == 0;
}

bool check_password(const settings_t::web_user_t &user,
                    const std::string &password) {
  if (user.password.rfind("sha256:", 0) != 0)
    return constant_time_equal(user.password, password);
  auto nonce_start = std::string("sha256:").size();
  auto nonce_end = user.password.find(':', nonce_start);
  if (nonce_end == std::string::npos)
    return false;
  auto nonce = user.password.substr(nonce_start, nonce_end - nonce_start);
  auto expected = user.password.substr(nonce_end + 1);
  return constant_time_equal(sha256_hex(nonce + ":" + password), expected);
}

bool is_authorized(const httplib::Request &req) {
  auto header = req.get_header_value("Authorization");
  auto decoded = decode_basic_auth(header);
  auto separator = decoded.find(':');
  if (separator == std::string::npos)
    return false;
  auto username = decoded.substr(0, separator);
  auto password = decoded.substr(separator + 1);
  bool matched = false;
  for (const auto &user : settings.web_users) {
    if (user.username == username && check_password(user, password))
      matched = true;
  }
  return matched;
}

thread_local std::optional<std::chrono::steady_clock::time_point>
    request_start_time;

void log_request(const httplib::Request &req, const httplib::Response &res) {
  auto response_length = res.body.size();
  if (response_length == 0 && res.has_header("Content-Length"))
    response_length = res.get_header_value_u64("Content-Length");
  const auto now = std::chrono::steady_clock::now();
  const double duration_ms =
      request_start_time
          ? std::chrono::duration<double, std::milli>(now - *request_start_time)
                .count()
          : 0.0;
  request_start_time.reset();
  INFO("HTTP {} {} -> {} bytes={} time={:.2f}ms peer={}:{} user-agent=\"{}\"",
       req.method, req.target, res.status, response_length, duration_ms,
       req.remote_addr.empty() ? "-" : req.remote_addr, req.remote_port,
       req.get_header_value("User-Agent"));
}

void install_routes(httplib::Server &svr, web_api_t &web_ref) {
  web_api_t *web = &web_ref;
  svr.Get("/api/v1/health",
          [](const httplib::Request &, httplib::Response &res) {
            set_json(res, 200, health_t{"ok", VERSION});
          });
  svr.Get("/api/v1", [](const httplib::Request &, httplib::Response &res) {
    api_discovery_t discovery;
    discovery.name = "rtpmidid";
    for (const auto &command : control_commands())
      discovery.commands.push_back({command.name, command.method,
                                    url_path(command.name),
                                    command.description});
    discovery.openapi = "/openapi.yaml";
    discovery.ui = "/ui/";
    if (settings.web_swagger)
      discovery.swagger = "/swagger/";
    set_json(res, 200, discovery);
  });
  svr.Get("/", [](const httplib::Request &, httplib::Response &res) {
    res.set_redirect("/ui/", 302);
  });

  for (const auto &command : control_commands()) {
    const std::string path = url_path(command.name);
    const std::string command_name = command.name;
    const std::string method = command.method;
    auto handler = [web, command_name, method](const httplib::Request &req,
                                               httplib::Response &res) {
      try {
        json::value_t params = json::value_t::object();
        if (method == "POST") {
          params =
              req.body.empty() ? json::value_t::object() : parse_json_body(req);
        } else {
          for (const auto &[key, value] : req.params)
            params[key] = value;
        }
        dispatch_command(*web, res, command_name, std::move(params));
      } catch (const std::exception &e) {
        set_error(res, 400, e.what());
      }
    };
    if (method == "GET")
      svr.Get(path, handler);
    else if (method == "DELETE")
      svr.Delete(path, handler);
    else
      svr.Post(path, handler);
  }

  svr.Get("/api/v1/peers",
          [web](const httplib::Request &, httplib::Response &res) {
            auto control = web->control_snapshot();
            if (!control)
              return set_error(res, 500, "control socket unavailable");
            auto reply = web->run_on_poller([control]() -> web_reply_t {
              return {200, json::to_value(control->router->status())};
            });
            set_reply(res, reply);
          });
  svr.Get(R"(/api/v1/peers/(\d+))",
          [web](const httplib::Request &req, httplib::Response &res) {
            auto control = web->control_snapshot();
            if (!control)
              return set_error(res, 500, "control socket unavailable");
            const auto id = static_cast<peer_id_t>(std::stoul(req.matches[1]));
            auto reply = web->run_on_poller([control, id]() -> web_reply_t {
              auto peer = control->router->get_peer_by_id(id);
              if (!peer)
                return {404, json::value_t{{"error", "peer not found"}}};
              return {200, json::to_value(peer->status())};
            });
            set_reply(res, reply);
          });
  svr.Post("/api/v1/peers", [web](const httplib::Request &req,
                                  httplib::Response &res) {
    auto control = web->control_snapshot();
    if (!control)
      return set_error(res, 500, "control socket unavailable");
    try {
      auto body = parse_json_body(req);
      if (!body.is_object() || !body.contains("type") || !body.contains("name"))
        return set_error(res, 400, "type and name are required");
      auto reply = web->run_on_poller(
          [control, body = std::move(body)]() -> web_reply_t {
            try {
              auto result =
                  run_control_command(*control, "router.create", body);
              if (result.is_object() && result.contains("error") &&
                  result["error"].is_string())
                return {400, result};
              return {201, result};
            } catch (const std::exception &e) {
              return {400, json::value_t{{"error", e.what()}}};
            }
          });
      set_reply(res, reply);
    } catch (const std::exception &e) {
      set_error(res, 400, e.what());
    }
  });
  svr.Delete(R"(/api/v1/peers/(\d+))", [web](const httplib::Request &req,
                                             httplib::Response &res) {
    auto control = web->control_snapshot();
    if (!control)
      return set_error(res, 500, "control socket unavailable");
    const auto id = static_cast<peer_id_t>(std::stoul(req.matches[1]));
    auto reply = web->run_on_poller([control, id]() -> web_reply_t {
      if (!control->router->get_peer_by_id(id))
        return {404, json::value_t{{"error", "peer not found"}}};
      control->router->remove_peer(id);
      return {200, json::value_t{{"ok", true}}};
    });
    set_reply(res, reply);
  });

  svr.Get("/api/v1/connections",
          [web](const httplib::Request &, httplib::Response &res) {
            auto control = web->control_snapshot();
            if (!control)
              return set_error(res, 500, "control socket unavailable");
            auto reply = web->run_on_poller([control]() -> web_reply_t {
              json::value_t answer = json::value_t::array();
              for (const auto &[id, data] : control->router->peers)
                for (auto to : data.send_to)
                  answer.push_back({{"from", id}, {"to", to}});
              return {200, json::value_t{{"connections", answer}}};
            });
            set_reply(res, reply);
          });
  svr.Post("/api/v1/connections", [web](const httplib::Request &req,
                                        httplib::Response &res) {
    auto control = web->control_snapshot();
    if (!control)
      return set_error(res, 500, "control socket unavailable");
    try {
      auto body = parse_json_body(req);
      auto reply = web->run_on_poller(
          [control, body = std::move(body)]() -> web_reply_t {
            try {
              auto result =
                  run_control_command(*control, "router.connect", body);
              if (result.is_object() && result.contains("error") &&
                  result["error"].is_string())
                return {400, result};
              return {201, body};
            } catch (const std::exception &e) {
              return {400, json::value_t{{"error", e.what()}}};
            }
          });
      set_reply(res, reply);
    } catch (const std::exception &e) {
      set_error(res, 400, e.what());
    }
  });
  svr.Delete(R"(/api/v1/connections/(\d+)/(\d+))",
             [web](const httplib::Request &req, httplib::Response &res) {
               auto control = web->control_snapshot();
               if (!control)
                 return set_error(res, 500, "control socket unavailable");
               json::value_t body{{"from", std::stoul(req.matches[1])},
                                  {"to", std::stoul(req.matches[2])}};
               auto reply = web->run_on_poller(
                   [control, body = std::move(body)]() -> web_reply_t {
                     auto result = run_control_command(
                         *control, "router.disconnect", body);
                     if (result.is_object() && result.contains("error") &&
                         result["error"].is_string())
                       return {400, result};
                     return {200, json::value_t{{"ok", true}}};
                   });
               set_reply(res, reply);
             });

  svr.Post(R"(/api/v1/peer/(\d+)/([A-Za-z0-9_.-]+))",
           [web](const httplib::Request &req, httplib::Response &res) {
             auto control = web->control_snapshot();
             if (!control)
               return set_error(res, 500, "control socket unavailable");
             const auto id = static_cast<peer_id_t>(std::stoul(req.matches[1]));
             const auto command = req.matches[2].str();
             try {
               auto params = parse_json_body(req);
               auto reply = web->run_on_poller(
                   [control, id, command,
                    params = std::move(params)]() -> web_reply_t {
                     auto peer = control->router->get_peer_by_id(id);
                     if (!peer)
                       return {404, json::value_t{{"error", "peer not found"}}};
                     try {
                       auto result = peer->command(command, params);
                       if (result.is_object() && result.contains("error") &&
                           result["error"].is_string())
                         return {400, result};
                       return {200, result};
                     } catch (const std::exception &e) {
                       return {400, json::value_t{{"error", e.what()}}};
                     }
                   });
               set_reply(res, reply);
             } catch (const std::exception &e) {
               set_error(res, 400, e.what());
             }
           });

  const std::string asset_root =
      settings.web_root.empty() ? "." : settings.web_root;
  const std::string openapi_path = join_path(asset_root, "openapi.yaml");
  const std::string swagger_path = join_path(asset_root, "swagger.html");
  const std::string ui_dir = join_path(asset_root, "ui");
  svr.Get("/openapi.yaml",
          [openapi_path](const httplib::Request &, httplib::Response &res) {
            res.set_file_content(openapi_path, "application/yaml");
          });
  svr.Get("/swagger", [](const httplib::Request &, httplib::Response &res) {
    if (!settings.web_swagger)
      return set_error(res, 404,
                       "Swagger UI is disabled; enable it with "
                       "web_swagger=true in [general] or --web-swagger=true, "
                       "or download /openapi.yaml");
    res.set_redirect("/swagger/", 302);
  });
  svr.Get("/swagger/",
          [swagger_path](const httplib::Request &, httplib::Response &res) {
            if (!settings.web_swagger)
              return set_error(res, 404,
                               "Swagger UI is disabled; enable it with "
                               "web_swagger=true in [general] or "
                               "--web-swagger=true, or download /openapi.yaml");
            res.set_file_content(swagger_path, "text/html");
          });
  if (!svr.set_mount_point("/ui", ui_dir))
    WARNING("Web UI directory not found at {}; check web_root in [general] or "
            "--web-root",
            ui_dir);
  // Swagger UI assets are intentionally loaded from a CDN (unpkg), not served
  // by the daemon. /openapi.yaml remains available even when Swagger is off.
}

} // namespace

web_api_t::web_api_t(std::shared_ptr<control_socket_t> control, uint16_t port,
                     const std::string &bind_address) {
  {
    std::lock_guard lock(control_mutex_);
    control_ = std::move(control);
  }
  command_queue_ = std::make_unique<web_command_queue_t>(
      [](const request_t &request) { return request(); });

  server = std::make_unique<httplib::Server>();
  // Bound the number of concurrent/kept-alive connections and give every
  // connection a hard 5 s lifetime so slow or trickling clients cannot hold
  // the server worker forever.
  connection_tracker_ = std::make_shared<web_connection_tracker_t>(
      web_connection_tracker_t::options_t{10, std::chrono::seconds(5)});
  server->set_accept_handler([tracker = connection_tracker_](int sock) {
    if (tracker->admit(sock))
      return true;
    WARNING_RATE_LIMIT(
        30, "Web server connection limit reached; rejecting connection");
    return false;
  });
  // httplib takes ownership of the task queue returned by new_task_queue and
  // deletes it after listen_internal() joins its worker.
  server->new_task_queue = [] { return new single_thread_task_queue_t(); };
  server->set_read_timeout(std::chrono::seconds(5));
  server->set_write_timeout(std::chrono::seconds(5));
  server->set_payload_max_length(MAX_REQUEST);
  server->set_keep_alive_max_count(16);
  server->set_logger(log_request);
  server->set_error_logger(
      [](const httplib::Error &error, const httplib::Request *req) {
        INFO("HTTP error {} method={} path={}", httplib::to_string(error),
             req ? req->method : "-", req ? req->target : "-");
      });
  server->set_pre_routing_handler(
      [](const httplib::Request &req, httplib::Response &res) {
        request_start_time = std::chrono::steady_clock::now();
        // Prevent stale UI assets (index.html/app.js/style.css) and API
        // responses from being served after the daemon is upgraded.
        res.set_header("Cache-Control", "no-store");
        if (is_authorized(req)) {
          const bool peer_route = req.path.rfind("/api/v1/peer/", 0) == 0;
          if (peer_route && req.method != "POST") {
            res.status = 405;
            res.set_header("Allow", "POST");
            set_error(res, 405, "method not allowed");
            return httplib::Server::HandlerResponse::Handled;
          }
          if (const auto *command = find_command_for_path(req.path);
              command && req.method != command->method) {
            res.status = 405;
            res.set_header("Allow", command->method);
            set_error(res, 405, "method not allowed");
            return httplib::Server::HandlerResponse::Handled;
          }
          return httplib::Server::HandlerResponse::Unhandled;
        }
        res.status = 401;
        res.set_header("WWW-Authenticate", "Basic realm=\"rtpmidid\"");
        res.set_content("{\"error\":\"authentication required\"}",
                        "application/json");
        return httplib::Server::HandlerResponse::Handled;
      });
  server->set_exception_handler([](const httplib::Request &,
                                   httplib::Response &res,
                                   std::exception_ptr ep) {
    try {
      if (ep)
        std::rethrow_exception(ep);
    } catch (const std::exception &e) {
      set_error(res, 500, e.what());
    }
  });
  install_routes(*server, *this);

  if (port != 0) {
    const std::string host =
        bind_address == "localhost" ? "127.0.0.1" : bind_address;
    if (!server->bind_to_port(host, port)) {
      ERROR("Error binding web server at {}:{}", host, port);
      server.reset();
      return;
    }
    bound_port = port;
    // keep the listening thread joinable so shutdown never destroys the
    // httplib::Server while its thread is still using it.
    server_thread =
        std::thread([srv = server.get()]() { srv->listen_after_bind(); });
  }
  const auto url_address =
      bind_address == "0.0.0.0" ? "127.0.0.1" : bind_address;
  INFO("Web API ready. Open http://{}:{}/ui/ (assets: {})", url_address,
       port == 0 ? 0 : port, settings.web_root);
}

web_api_t::~web_api_t() noexcept {
  // Fail blocked HTTP handlers before joining them: a handler waiting in
  // run_on_poller() must wake up when the polling loop is gone.
  if (command_queue_)
    command_queue_->close("web server shutting down");
  if (server) {
    server->stop();
  }
  if (server_thread.joinable())
    server_thread.join();
  server.reset();
  connection_tracker_.reset();
  command_queue_.reset();
}

void web_api_t::set_control(std::shared_ptr<control_socket_t> control) {
  std::lock_guard lock(control_mutex_);
  control_ = std::move(control);
}

std::shared_ptr<control_socket_t> web_api_t::control_snapshot() const {
  std::lock_guard lock(control_mutex_);
  return control_;
}

web_api_t::reply_t
web_api_t::run_on_poller(request_t request,
                         std::optional<std::chrono::milliseconds> timeout) {
  if (!command_queue_) {
    reply_t result;
    result.closed = true;
    result.error = "web command queue unavailable";
    return result;
  }
  return command_queue_->send_and_wait(std::move(request), timeout);
}

std::string web_api_t::route(const std::string &method,
                             const std::string &raw_path,
                             const std::string &body) {
  auto reply = run_on_poller([this, method, raw_path, body]() -> web_reply_t {
    const auto question = raw_path.find('?');
    const std::string path =
        question == std::string::npos ? raw_path : raw_path.substr(0, question);
    auto query_params = [&]() {
      json::value_t params = json::value_t::object();
      if (question != std::string::npos) {
        std::istringstream query(raw_path.substr(question + 1));
        std::string part;
        while (std::getline(query, part, '&')) {
          auto eq = part.find('=');
          if (eq != std::string::npos)
            params[part.substr(0, eq)] = part.substr(eq + 1);
        }
      }
      return params;
    };

    if (method == "GET" && path.rfind("/api/v1/health", 0) == 0)
      return {200, json::value_t{{"status", "ok"}, {"version", VERSION}}};
    auto control = control_snapshot();
    if (method == "GET" && path.rfind("/api/v1/peers", 0) == 0 &&
        path.find("/api/v1/peers/") == std::string::npos) {
      if (!control)
        return {500, json::value_t{{"error", "control socket unavailable"}}};
      return {200, json::to_value(control->router->status())};
    }
    if (const auto *command = find_command_for_path(path)) {
      if (method != command->method)
        return {405, json::value_t{{"error", "method not allowed"}}};
      if (!control)
        return {500, json::value_t{{"error", "control socket unavailable"}}};
      if (method == "POST") {
        auto params =
            body.empty() ? json::value_t::object() : json::value_t::parse(body);
        return {200, run_control_command(*control, command->name, params)};
      }
      return {200,
              run_control_command(*control, command->name, query_params())};
    }
    return {404, json::value_t{{"error", "not found"}}};
  });
  if (!reply.ok)
    return json::value_t{
        {"error", reply.error.empty() ? "command queue error" : reply.error}}
        .dump();
  return reply.value.body.dump();
}

} // namespace rtpmididns

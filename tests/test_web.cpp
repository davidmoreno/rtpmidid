#include "../src/control_socket.hpp"
#include "../src/json.hpp"
#include "../src/midirouter.hpp"
#include "../src/settings.hpp"
#include "../src/web.hpp"
#include "../src/web_connection_tracker.hpp"
#include "../tests/test_case.hpp"
#include "test_utils.hpp"
#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <netinet/in.h>
#include <rtpmidid/mdns_rtpmidi.hpp>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace rtpmididns {
// NOLINTNEXTLINE
settings_t settings;
// NOLINTNEXTLINE
std::shared_ptr<::rtpmidid::mdns_rtpmidi_t> mdns;
// NOLINTNEXTLINE
const char *VERSION = "TEST";
} // namespace rtpmididns

namespace {
struct http_response_t {
  int status = 0;
  std::string body;
};

uint16_t find_free_port() {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return 0;
  struct sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (::bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) !=
      0) {
    ::close(fd);
    return 0;
  }
  socklen_t len = sizeof(addr);
  if (::getsockname(fd, reinterpret_cast<struct sockaddr *>(&addr), &len) !=
      0) {
    ::close(fd);
    return 0;
  }
  uint16_t port = ntohs(addr.sin_port);
  ::close(fd);
  return port;
}

http_response_t
http_request(uint16_t port, const std::string &method, const std::string &path,
             const std::string &body = "",
             const std::string &authorization = "Basic YWRtaW46cnRwbWlkaWQ=") {
  http_response_t response;
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return response;
  struct timeval timeout = {2, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  struct sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);
  if (::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) !=
      0) {
    ::close(fd);
    return response;
  }

  std::ostringstream request;
  request << method << " " << path << " HTTP/1.1\r\n"
          << "Host: 127.0.0.1:" << port << "\r\n"
          << "Connection: close\r\n";
  if (!authorization.empty())
    request << "Authorization: " << authorization << "\r\n";
  if (!body.empty())
    request << "Content-Type: application/json\r\n"
            << "Content-Length: " << body.size() << "\r\n";
  request << "\r\n" << body;
  auto data = request.str();
  size_t sent = 0;
  while (sent < data.size()) {
    auto n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n <= 0)
      break;
    sent += static_cast<size_t>(n);
  }

  std::string raw;
  char buffer[4096];
  for (;;) {
    auto n = ::recv(fd, buffer, sizeof(buffer), 0);
    if (n <= 0)
      break;
    raw.append(buffer, static_cast<size_t>(n));
  }
  ::close(fd);

  auto line_end = raw.find("\r\n");
  if (line_end == std::string::npos)
    return response;
  std::istringstream status_line(raw.substr(0, line_end));
  std::string version;
  status_line >> version >> response.status;
  auto headers_end = raw.find("\r\n\r\n");
  if (headers_end != std::string::npos)
    response.body = raw.substr(headers_end + 4);
  return response;
}

void pump_until(const std::function<bool()> &condition,
                std::chrono::milliseconds timeout = std::chrono::milliseconds{
                    2000}) {
  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!condition() && std::chrono::steady_clock::now() < deadline)
    rtpmidid::poller.wait(std::chrono::milliseconds{5});
}

int connect_http_socket(uint16_t port) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return -1;
  struct timeval timeout = {2, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
  struct sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);
  if (::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) !=
      0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

bool send_keepalive_get(int fd, uint16_t port, const std::string &path) {
  std::ostringstream request;
  request << "GET " << path << " HTTP/1.1\r\n"
          << "Host: 127.0.0.1:" << port << "\r\n"
          << "Connection: keep-alive\r\n"
          << "Authorization: Basic YWRtaW46cnRwbWlkaWQ=\r\n"
          << "\r\n";
  auto data = request.str();
  size_t sent = 0;
  while (sent < data.size()) {
    auto n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n <= 0)
      return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

bool read_http_response(int fd, int &status, std::string &body) {
  std::string raw;
  char buffer[4096];
  size_t headers_end = std::string::npos;
  while ((headers_end = raw.find("\r\n\r\n")) == std::string::npos) {
    auto n = ::recv(fd, buffer, sizeof(buffer), 0);
    if (n <= 0)
      return false;
    raw.append(buffer, static_cast<size_t>(n));
  }
  std::istringstream status_line(raw.substr(0, raw.find("\r\n")));
  std::string version;
  status_line >> version >> status;
  size_t content_length = 0;
  size_t line_start = raw.find("\r\n") + 2;
  while (line_start < headers_end) {
    auto line_end = raw.find("\r\n", line_start);
    if (line_end == std::string::npos || line_end > headers_end)
      break;
    auto line = raw.substr(line_start, line_end - line_start);
    auto colon = line.find(':');
    if (colon != std::string::npos) {
      auto key = line.substr(0, colon);
      for (char &c : key)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (key == "content-length")
        content_length =
            static_cast<size_t>(std::stoul(line.substr(colon + 1)));
    }
    line_start = line_end + 2;
  }
  const size_t body_start = headers_end + 4;
  while (raw.size() < body_start + content_length) {
    auto n = ::recv(fd, buffer, sizeof(buffer), 0);
    if (n <= 0)
      return false;
    raw.append(buffer, static_cast<size_t>(n));
  }
  body = raw.substr(body_start, content_length);
  return true;
}
} // namespace

void test_web_routes() {
  rtpmididns::settings.control_filename = "/tmp/rtpmidid-test-web.sock";
  ASSERT_EQUAL(rtpmididns::settings.web_port, 5004);
  ASSERT_FALSE(rtpmididns::settings.web_swagger);
  auto port = find_free_port();
  ASSERT_TRUE(port != 0);
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto control = std::make_shared<rtpmididns::control_socket_t>();
  control->router = router;
  rtpmididns::web_api_t web(control, port, "127.0.0.1");

  http_response_t health;
  http_response_t peers;
  http_response_t status;
  http_response_t wrong_status;
  http_response_t help;
  http_response_t list;
  http_response_t wrong_help;
  http_response_t swagger;
  http_response_t missing;
  std::atomic<bool> done{false};
  std::thread client([&] {
    health = http_request(port, "GET", "/api/v1/health");
    peers = http_request(port, "GET", "/api/v1/peers");
    status = http_request(port, "GET", "/api/v1/status");
    wrong_status = http_request(port, "POST", "/api/v1/status", "{}");
    help = http_request(port, "GET", "/api/v1/help");
    list = http_request(port, "GET", "/api/v1/list?location=local");
    wrong_help = http_request(port, "POST", "/api/v1/help", "{}");
    swagger = http_request(port, "GET", "/swagger/");
    missing = http_request(port, "GET", "/api/v1/peers/99");
    done = true;
  });
  pump_until([&] { return done.load(); });
  client.join();
  ASSERT_TRUE(done.load());

  ASSERT_EQUAL(health.status, 200);
  ASSERT_TRUE(health.body.find("\"status\":\"ok\"") != std::string::npos);
  ASSERT_TRUE(health.body.find("\"version\":\"TEST\"") != std::string::npos);

  ASSERT_EQUAL(peers.status, 200);
  ASSERT_TRUE(peers.body.find("[]") != std::string::npos);

  ASSERT_EQUAL(status.status, 200);
  ASSERT_TRUE(status.body.find("\"router\"") != std::string::npos);
  ASSERT_EQUAL(wrong_status.status, 405);
  ASSERT_TRUE(wrong_status.body.find("method not allowed") !=
              std::string::npos);

  ASSERT_EQUAL(help.status, 200);
  ASSERT_TRUE(help.body.find("list") != std::string::npos);
  ASSERT_EQUAL(wrong_help.status, 405);
  ASSERT_TRUE(wrong_help.body.find("method not allowed") != std::string::npos);

  ASSERT_EQUAL(list.status, 200);
  ASSERT_TRUE(list.body.find("[") != std::string::npos);
  ASSERT_TRUE(list.body.find("network") == std::string::npos);

  ASSERT_EQUAL(swagger.status, 404);
  ASSERT_TRUE(swagger.body.find("Swagger UI is disabled") != std::string::npos);

  ASSERT_EQUAL(missing.status, 404);
  ASSERT_TRUE(missing.body.find("not found") != std::string::npos);
}

void test_web_http_routes_through_poller() {
  rtpmididns::settings.control_filename = "/tmp/rtpmidid-test-web-http.sock";
  auto port = find_free_port();
  ASSERT_TRUE(port != 0);
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto control = std::make_shared<rtpmididns::control_socket_t>();
  control->router = router;
  rtpmididns::web_api_t web(control, port, "127.0.0.1");

  http_response_t health;
  http_response_t peers;
  http_response_t help;
  http_response_t unauthorized;
  http_response_t status_get;
  http_response_t status_post;
  http_response_t help_post;
  http_response_t create_get;
  http_response_t peers_after;
  http_response_t discovery;
  std::atomic<bool> done{false};
  std::thread client([&] {
    health = http_request(port, "GET", "/api/v1/health");
    peers = http_request(port, "GET", "/api/v1/peers");
    help = http_request(port, "GET", "/api/v1/help");
    unauthorized = http_request(port, "GET", "/api/v1/peers", "", "");
    status_get = http_request(port, "GET", "/api/v1/status");
    status_post = http_request(port, "POST", "/api/v1/status", "{}");
    help_post = http_request(port, "POST", "/api/v1/help", "{}");
    create_get = http_request(
        port, "GET", "/api/v1/router/create?type=local_alsa_peer_t&name=csrf");
    peers_after = http_request(port, "GET", "/api/v1/peers");
    discovery = http_request(port, "GET", "/api/v1");
    done = true;
  });
  pump_until([&] { return done.load(); });
  client.join();

  ASSERT_TRUE(done.load());
  ASSERT_EQUAL(health.status, 200);
  ASSERT_TRUE(health.body.find("\"status\":\"ok\"") != std::string::npos);
  ASSERT_TRUE(health.body.find("\"version\":\"TEST\"") != std::string::npos);
  ASSERT_EQUAL(peers.status, 200);
  ASSERT_TRUE(peers.body.find("[]") != std::string::npos);
  ASSERT_EQUAL(help.status, 200);
  ASSERT_TRUE(help.body.find("list") != std::string::npos);
  ASSERT_EQUAL(unauthorized.status, 401);
  ASSERT_EQUAL(status_get.status, 200);
  ASSERT_EQUAL(status_post.status, 405);
  ASSERT_EQUAL(help_post.status, 405);
  ASSERT_EQUAL(create_get.status, 405);
  ASSERT_EQUAL(peers_after.status, 200);
  ASSERT_TRUE(peers_after.body.find("csrf") == std::string::npos);
  ASSERT_EQUAL(discovery.status, 200);
  ASSERT_TRUE(discovery.body.find("\"method\":\"GET\"") != std::string::npos);
  ASSERT_TRUE(discovery.body.find("\"method\":\"POST\"") != std::string::npos);
}

void test_web_device_commands_http() {
  rtpmididns::settings.control_filename = "/tmp/rtpmidid-test-web-device.sock";
  rtpmididns::settings.rawmidi.clear();
  rtpmididns::settings_t::rawmidi_t raw;
  raw.device = "/dev/snd/midiC0D0";
  raw.name = "Web Rawmidi";
  raw.local_udp_port = "0";
  raw.remote_udp_port = "0";
  rtpmididns::settings.rawmidi.push_back(raw);
  auto port = find_free_port();
  ASSERT_TRUE(port != 0);
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto control = std::make_shared<rtpmididns::control_socket_t>();
  control->router = router;
  rtpmididns::web_api_t web(control, port, "127.0.0.1");

  http_response_t export_response;
  http_response_t list_exported;
  http_response_t unexport_response;
  http_response_t list_unexported;
  std::atomic<bool> done{false};
  std::thread client([&] {
    export_response = http_request(port, "POST", "/api/v1/device/export",
                                   "{\"id\":\"rawmidi:/dev/snd/midiC0D0\"}");
    list_exported = http_request(port, "GET", "/api/v1/list?location=local");
    unexport_response = http_request(port, "POST", "/api/v1/device/unexport",
                                     "{\"id\":\"rawmidi:/dev/snd/midiC0D0\"}");
    list_unexported = http_request(port, "GET", "/api/v1/list?location=local");
    done = true;
  });
  pump_until([&] { return done.load(); });
  client.join();

  ASSERT_TRUE(done.load());
  ASSERT_EQUAL(export_response.status, 200);
  ASSERT_TRUE(export_response.body.find("\"ok\":true") != std::string::npos);
  ASSERT_EQUAL(list_exported.status, 200);
  ASSERT_TRUE(list_exported.body.find("Web Rawmidi") != std::string::npos);
  ASSERT_TRUE(list_exported.body.find("\"exported\":true") !=
              std::string::npos);
  ASSERT_EQUAL(unexport_response.status, 200);
  ASSERT_EQUAL(list_unexported.status, 200);
  ASSERT_TRUE(list_unexported.body.find("\"exported\":false") !=
              std::string::npos);
  rtpmididns::settings.rawmidi.clear();
}

void test_web_static_assets_from_web_root() {
  auto root = std::filesystem::temp_directory_path() /
              ("rtpmidid-test-webroot-" + std::to_string(getpid()));
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "ui");
  {
    std::ofstream(root / "openapi.yaml") << "openapi: 3.1.0\n";
    std::ofstream(root / "swagger.html") << "<html>swagger</html>";
    std::ofstream(root / "ui" / "index.html") << "<html>ui</html>";
  }
  const std::string previous_root = rtpmididns::settings.web_root;
  rtpmididns::settings.web_root = root.string();
  auto port = find_free_port();
  ASSERT_TRUE(port != 0);
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto control = std::make_shared<rtpmididns::control_socket_t>();
  control->router = router;
  rtpmididns::web_api_t web(control, port, "127.0.0.1");

  http_response_t openapi;
  http_response_t ui;
  http_response_t unauthorized;
  std::atomic<bool> done{false};
  std::thread client([&] {
    openapi = http_request(port, "GET", "/openapi.yaml");
    ui = http_request(port, "GET", "/ui/index.html");
    unauthorized = http_request(port, "GET", "/openapi.yaml", "", "");
    done = true;
  });
  pump_until([&] { return done.load(); });
  client.join();

  rtpmididns::settings.web_root = previous_root;
  std::filesystem::remove_all(root);

  ASSERT_TRUE(done.load());
  ASSERT_EQUAL(openapi.status, 200);
  ASSERT_TRUE(openapi.body.find("openapi: 3.1.0") != std::string::npos);
  ASSERT_EQUAL(ui.status, 200);
  ASSERT_TRUE(ui.body.find("<html>ui</html>") != std::string::npos);
  ASSERT_EQUAL(unauthorized.status, 401);
}

void test_web_idle_keepalive_does_not_block_other_client() {
  rtpmididns::settings.control_filename =
      "/tmp/rtpmidid-test-web-keepalive.sock";
  auto port = find_free_port();
  ASSERT_TRUE(port != 0);
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto control = std::make_shared<rtpmididns::control_socket_t>();
  control->router = router;
  rtpmididns::web_api_t web(control, port, "127.0.0.1");

  // Keep two connections open and idle, as a browser does after loading a
  // page and its parallel assets.
  std::vector<int> keepalive_fds;
  for (int i = 0; i < 2; i++) {
    int fd = connect_http_socket(port);
    ASSERT_TRUE(fd >= 0);
    keepalive_fds.push_back(fd);
    ASSERT_TRUE(send_keepalive_get(fd, port, "/api/v1/health"));
    int status = 0;
    std::string body;
    ASSERT_TRUE(read_http_response(fd, status, body));
    ASSERT_EQUAL(status, 200);
    ASSERT_TRUE(body.find("\"status\":\"ok\"") != std::string::npos);
  }

  // The idle connections must not make a new client wait for the server's
  // keep-alive read timeout on either of them.
  auto start = std::chrono::steady_clock::now();
  auto second = http_request(port, "GET", "/api/v1/health");
  auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);
  ASSERT_EQUAL(second.status, 200);
  ASSERT_LT(elapsed.count(), 1000);
  for (auto fd : keepalive_fds)
    ::close(fd);
}

void test_web_connection_tracker_limit_and_ttl() {
  int pairs[4][2];
  for (auto &pair : pairs) {
    ASSERT_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
  }

  rtpmididns::web_connection_tracker_t tracker(
      rtpmididns::web_connection_tracker_t::options_t{
          2, std::chrono::milliseconds(150)});
  ASSERT_EQUAL(tracker.size(), 0u);
  ASSERT_TRUE(tracker.admit(pairs[0][0]));
  ASSERT_TRUE(tracker.admit(pairs[1][0]));
  ASSERT_FALSE(tracker.admit(pairs[2][0]));
  ASSERT_EQUAL(tracker.size(), 2u);

  // Once the HTTP server closes its fd the slot is released promptly.
  ::close(pairs[0][0]);
  pairs[0][0] = -1;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (tracker.size() != 1 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQUAL(tracker.size(), 1u);
  ASSERT_TRUE(tracker.admit(pairs[2][0]));

  // The hard TTL shuts down the connection even while the peer is idle.
  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (tracker.size() != 0 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQUAL(tracker.size(), 0u);
  ASSERT_TRUE(tracker.admit(pairs[3][0]));
  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (tracker.size() != 0 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_EQUAL(tracker.size(), 0u);
  char byte = 0;
  auto received = ::recv(pairs[3][1], &byte, 1, MSG_DONTWAIT);
  ASSERT_TRUE(received == 0 ||
              (received < 0 && errno != EAGAIN && errno != EWOULDBLOCK));

  for (auto &pair : pairs) {
    if (pair[0] >= 0)
      ::close(pair[0]);
    if (pair[1] >= 0)
      ::close(pair[1]);
  }
}

int main(int argc, char **argv) {
  test_case_t tests{
      TEST(test_web_routes),
      TEST(test_web_http_routes_through_poller),
      TEST(test_web_device_commands_http),
      TEST(test_web_static_assets_from_web_root),
      TEST(test_web_idle_keepalive_does_not_block_other_client),
      TEST(test_web_connection_tracker_limit_and_ttl),
  };
  return tests.run(argc, argv) ? 0 : 1;
}

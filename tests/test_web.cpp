#include "../src/control_socket.hpp"
#include "../src/json.hpp"
#include "../src/midirouter.hpp"
#include "../src/settings.hpp"
#include "../src/web.hpp"
#include "../tests/test_case.hpp"
#include "test_utils.hpp"
#include <memory>
#include <rtpmidid/mdns_rtpmidi.hpp>

namespace rtpmididns {
// NOLINTNEXTLINE
settings_t settings;
// NOLINTNEXTLINE
std::shared_ptr<::rtpmidid::mdns_rtpmidi_t> mdns;
// NOLINTNEXTLINE
const char *VERSION = "TEST";
} // namespace rtpmididns

void test_web_routes() {
  rtpmididns::settings.control_filename = "/tmp/rtpmidid-test-web.sock";
  ASSERT_EQUAL(rtpmididns::settings.web_port, 5004);
  ASSERT_FALSE(rtpmididns::settings.web_swagger);
  auto router = std::make_shared<rtpmididns::midirouter_t>();
  auto control = std::make_shared<rtpmididns::control_socket_t>();
  control->router = router;
  rtpmididns::web_api_t web(control, 0, "127.0.0.1");
  web.set_control(control);

  auto health = web.route("GET", "/api/v1/health", "");
  ASSERT_TRUE(health.find("\"status\":\"ok\"") != std::string::npos);

  auto peers = web.route("GET", "/api/v1/peers", "");
  ASSERT_TRUE(peers.find("[]") != std::string::npos);

  auto status = web.route("POST", "/api/v1/status", "{}");
  ASSERT_TRUE(status.find("\"router\"") != std::string::npos);

  auto help = web.route("GET", "/api/v1/help", "");
  ASSERT_TRUE(help.find("list") != std::string::npos);

  auto list = web.route("GET", "/api/v1/list?location=local", "");
  ASSERT_TRUE(list.find("[") != std::string::npos);
  ASSERT_TRUE(list.find("network") == std::string::npos);

  auto dynamic = web.route("POST", "/api/v1/help", "{}");
  ASSERT_TRUE(dynamic.find("list") != std::string::npos);

  auto swagger = web.route("GET", "/swagger/", "");
  ASSERT_TRUE(swagger.find("not found") != std::string::npos);

  auto missing = web.route("GET", "/api/v1/peers/99", "");
  ASSERT_TRUE(missing.find("not found") != std::string::npos);
}

int main(int argc, char **argv) {
  test_case_t tests{
      TEST(test_web_routes),
  };
  return tests.run(argc, argv) ? 0 : 1;
}

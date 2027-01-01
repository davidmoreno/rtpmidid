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

#include "../src/alsa_commands.hpp"
#include "../src/control_socket.hpp"
#include "../src/device_list.hpp"
#include "../src/json.hpp"
#include "../src/peer_status_models.hpp"
#include "../src/settings.hpp"
#include "../src/web.hpp"
#include "../tests/test_case.hpp"

#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <rtpmidid/mdns_rtpmidi.hpp>
#include <string>
#include <vector>

namespace rtpmididns {
// NOLINTNEXTLINE
settings_t settings;
// NOLINTNEXTLINE
std::shared_ptr<::rtpmidid::mdns_rtpmidi_t> mdns;
// NOLINTNEXTLINE
const char *VERSION = "TEST";
} // namespace rtpmididns

using namespace rtpmididns;
namespace json = rtpmididns::json;

namespace {

bool throws_json(const std::function<void()> &fn,
                 std::string *message = nullptr) {
  try {
    fn();
  } catch (const json::exception &e) {
    if (message)
      *message = e.what();
    return true;
  } catch (const std::exception &) {
    return false;
  }
  return false;
}

} // namespace

void test_typed_serializers() {
  latency_ms_t latency{1.25, 2.5, 0.5};
  const auto encoded = json::serialize(latency);
  ASSERT_EQUAL(encoded,
               std::string(R"({"last":1.25,"average":2.5,"stddev":0.5})"));

  peer_status_t status;
  status.id = 7;
  status.type = "network_rtpmidi_client_t";
  status.name = "peer";
  status.send_to = {1u, 2u};
  status.status = "CONNECTED";
  const auto status_json = json::serialize(status);
  ASSERT_TRUE(status_json.find("\"id\":7") != std::string::npos);
  ASSERT_TRUE(status_json.find("\"send_to\":[1,2]") != std::string::npos);
  ASSERT_TRUE(status_json.find("\"playout\"") == std::string::npos);

  device_entry_t entry;
  entry.id = "rawmidi:/dev/snd/midiC0D0";
  entry.name = "Raw";
  entry.type = "rawmidi";
  entry.location = "local";
  entry.config.device = "/dev/snd/midiC0D0";
  entry.config.port = 3;
  entry.share = share_info_t{{"127.0.0.1", "::1"}, 5004};
  entry.peer_ids = {1, 2, 2, 3};
  const auto entry_json = json::serialize(entry);
  ASSERT_TRUE(entry_json.find("\"client\"") == std::string::npos);
  ASSERT_TRUE(entry_json.find("\"port\":3") != std::string::npos);
  ASSERT_TRUE(entry_json.find("\"share\":{\"addresses\":[\"127.0.0.1\","
                              "\"::1\"],\"port\":5004}") != std::string::npos);

  device_entry_t network;
  network.id = "connect:h:5999";
  network.name = "Remote";
  network.type = "rtpmidi";
  network.location = "network";
  network.config.hostname = "h";
  network.config.port = std::string("5999");
  const auto network_json = json::serialize(network);
  ASSERT_TRUE(network_json.find("\"port\":\"5999\"") != std::string::npos);
  ASSERT_TRUE(network_json.find("\"share\":null") != std::string::npos);
  ASSERT_TRUE(network_json.find("\"local\":null") != std::string::npos);

  alsa_list_t listing;
  alsa_client_t client;
  client.id = 20;
  client.name = "Client";
  client.type = "software";
  client.daemon = false;
  alsa_port_t port;
  port.id = 0;
  port.name = "Port";
  port.address = "20:0";
  port.capabilities.subs_read = true;
  port.connections.to = {"21:0"};
  client.ports.push_back(port);
  listing.daemon_client = 128;
  listing.clients.push_back(client);
  const auto alsa_json = json::serialize(listing);
  ASSERT_TRUE(alsa_json.find("\"daemon_client\":128") != std::string::npos);
  ASSERT_TRUE(alsa_json.find("\"subs_read\":true") != std::string::npos);
  ASSERT_TRUE(alsa_json.find("\"to\":[\"21:0\"]") != std::string::npos);
}

void test_typed_parsers() {
  auto connect = json::parse<router_connect_params_t>(
      R"({"from":7,"to":9,"future":{"nested":[1,2]}})");
  ASSERT_EQUAL(connect.from.value_or(0), 7u);
  ASSERT_EQUAL(connect.to.value_or(0), 9u);

  auto list = json::parse<list_params_t>(
      R"({"location":"local","type":"rawmidi","unknown":1})");
  ASSERT_EQUAL(list.location.value_or(""), "local");
  ASSERT_EQUAL(list.type.value_or(""), "rawmidi");

  auto endpoint = json::parse<endpoint_command_params_t>(
      R"({"hostname":"127.0.0.1","port":5004})");
  ASSERT_EQUAL(endpoint.hostname.value_or(""), "127.0.0.1");
  ASSERT_TRUE(endpoint.port.has_value());
  ASSERT_EQUAL(std::get<int64_t>(*endpoint.port), 5004);

  auto endpoint_text = json::parse<endpoint_command_params_t>(
      R"({"hostname":"localhost","port":"5004"})");
  ASSERT_TRUE(endpoint_text.port.has_value());
  ASSERT_EQUAL(std::get<std::string>(*endpoint_text.port), "5004");

  auto connect_object = json::parse<connect_object_params_t>(
      R"({"address":"127.0.0.1:5999","local_udp_port":5004})");
  ASSERT_EQUAL(connect_object.address.value_or(""), "127.0.0.1:5999");
  ASSERT_TRUE(connect_object.local_udp_port.has_value());
  ASSERT_EQUAL(std::get<int64_t>(*connect_object.local_udp_port), 5004);

  auto alsa = json::parse<alsa_endpoint_params_t>(
      R"({"from":"20:0","to":"21:0","bidirectional":false})");
  ASSERT_EQUAL(alsa.from.value_or(""), "20:0");
  ASSERT_TRUE(alsa.bidirectional.has_value());
  ASSERT_FALSE(std::get<bool>(*alsa.bidirectional));
  auto alsa_text = json::parse<alsa_endpoint_params_t>(
      R"({"from":"20:0","to":"21:0","bidirectional":"true"})");
  ASSERT_TRUE(alsa_text.bidirectional.has_value());
  ASSERT_EQUAL(std::get<std::string>(*alsa_text.bidirectional), "true");

  auto remove_array = json::parse<router_remove_params_t>("[7]");
  ASSERT_TRUE(std::holds_alternative<std::vector<uint32_t>>(remove_array));
  ASSERT_EQUAL(std::get<std::vector<uint32_t>>(remove_array)[0], 7u);
  auto remove_object = json::parse<router_remove_params_t>(R"({"id":8})");
  ASSERT_TRUE(
      std::holds_alternative<router_remove_object_params_t>(remove_object));
  ASSERT_EQUAL(
      std::get<router_remove_object_params_t>(remove_object).id.value_or(0),
      8u);
}

void test_containers() {
  std::vector<int> ints{1, 2, 3};
  ASSERT_EQUAL(json::serialize(ints), std::string("[1,2,3]"));
  auto ints_back = json::parse<std::vector<int>>("[4,5,6]");
  ASSERT_EQUAL(ints_back.size(), 3u);
  ASSERT_EQUAL(ints_back[2], 6);

  std::map<std::string, int> map{{"a", 1}, {"b", 2}};
  ASSERT_EQUAL(json::serialize(map), std::string(R"({"a":1,"b":2})"));
  auto map_back = json::parse<std::map<std::string, int>>(R"({"x":10,"y":20})");
  ASSERT_EQUAL(map_back.at("y"), 20);
}

void test_typed_command_calls() {
  auto params = parse_command_params(control_command_e::device_export,
                                     R"({"id":"rawmidi:/dev/snd/midiC0D0"})");
  auto *device = std::get_if<device_export_params_t>(&params);
  ASSERT_TRUE(device != nullptr);
  ASSERT_TRUE(device->id.has_value());
  ASSERT_EQUAL(*device->id, "rawmidi:/dev/snd/midiC0D0");

  auto call = parse_control_call("router.connect", R"({"from":7,"to":9})");
  auto *typed = std::get_if<typed_control_command_t>(&call);
  ASSERT_TRUE(typed != nullptr);
  ASSERT_EQUAL(static_cast<int>(typed->id),
               static_cast<int>(control_command_e::router_connect));
  auto *connect = std::get_if<router_connect_params_t>(&typed->params);
  ASSERT_TRUE(connect != nullptr);
  ASSERT_EQUAL(connect->from.value_or(0), 7u);
  ASSERT_EQUAL(connect->to.value_or(0), 9u);

  auto peer = parse_control_call("42.add_endpoint",
                                 R"({"hostname":"127.0.0.1","port":5004})");
  auto *peer_call = std::get_if<peer_command_call_t>(&peer);
  ASSERT_TRUE(peer_call != nullptr);
  ASSERT_EQUAL(peer_call->peer_id, 42u);
  ASSERT_EQUAL(peer_call->command, "add_endpoint");
  auto *endpoint = std::get_if<endpoint_command_params_t>(&peer_call->params);
  ASSERT_TRUE(endpoint != nullptr);
  ASSERT_EQUAL(endpoint->hostname.value_or(""), "127.0.0.1");
  ASSERT_TRUE(endpoint->port.has_value());
  ASSERT_EQUAL(std::get<int64_t>(*endpoint->port), 5004);

  ASSERT_TRUE(
      throws_json([] { (void)parse_control_call("does.not.exist", "{}"); }));

  control_response_t response;
  response.id = int64_t{99};
  response.result = api_result_t{ok_result_t{true, std::nullopt}};
  auto encoded = json::serialize(response);
  ASSERT_TRUE(encoded.find("\"id\":99") != std::string::npos);
  ASSERT_TRUE(encoded.find("\"result\":{\"ok\":true}") != std::string::npos);
  ASSERT_TRUE(encoded.find("\"error\"") == std::string::npos);

  control_response_t error;
  error.id = nullptr;
  error.error = "Need a JSON object with a string method";
  auto error_encoded = json::serialize(error);
  ASSERT_TRUE(error_encoded.find("\"id\":null") != std::string::npos);
  ASSERT_TRUE(error_encoded.find("\"result\"") == std::string::npos);
  ASSERT_TRUE(error_encoded.find("Need a JSON object") != std::string::npos);
}

void test_numbers_and_strings() {
  ASSERT_EQUAL(
      json::serialize(static_cast<int64_t>(-9223372036854775807LL - 1)),
      std::string("-9223372036854775808"));
  ASSERT_EQUAL(json::serialize(static_cast<uint64_t>(18446744073709551615ULL)),
               std::string("18446744073709551615"));
  ASSERT_EQUAL(json::serialize(-42), std::string("-42"));
  ASSERT_EQUAL(json::serialize(true), std::string("true"));
  ASSERT_EQUAL(json::serialize("a\"b\\c\n\t\x01"),
               std::string("\"a\\\"b\\\\c\\n\\t\\u0001\""));
  auto escaped_back = json::parse<std::string>("\"a\\\"b\\\\c\\n\\t\\u0001\"");
  ASSERT_EQUAL(escaped_back, std::string("a\"b\\c\n\t\x01"));

  for (double value :
       {0.0, 1.0, -2.5, 1e-9, 1234567.89, std::numeric_limits<double>::max()}) {
    auto text = json::serialize(value);
    auto back = json::parse<double>(text);
    ASSERT_EQUAL(back, value);
  }
  ASSERT_TRUE(throws_json([] {
    std::string out;
    json::Writer writer(out);
    writer.floating(std::numeric_limits<double>::quiet_NaN());
  }));
  ASSERT_TRUE(throws_json([] {
    std::string out;
    json::Writer writer(out);
    writer.floating(std::numeric_limits<double>::infinity());
  }));
}

void test_parse_errors() {
  std::string message;
  ASSERT_TRUE(
      throws_json([] { (void)json::parse<list_params_t>("{"); }, &message));
  ASSERT_TRUE(message.find("offset") != std::string::npos);
  ASSERT_TRUE(throws_json([] {
    (void)json::parse<list_params_t>(R"({"location":"ok","type":})");
  }));
  ASSERT_TRUE(throws_json(
      [] { (void)json::parse<list_params_t>(R"({"location":1})"); }));
  ASSERT_TRUE(throws_json([] {
    (void)json::parse<list_params_t>(R"({"location":"ok"} trailing)");
  }));
  ASSERT_TRUE(throws_json([] { (void)json::parse<list_params_t>(R"([])"); }));
  ASSERT_TRUE(throws_json([] { (void)json::parse<std::string>(R"("\x")"); }));
  ASSERT_TRUE(throws_json([] { (void)json::parse<double>("12abc"); }));
  ASSERT_TRUE(
      throws_json([] { (void)json::parse<std::vector<int>>("[1,2,]"); }));
  ASSERT_TRUE(throws_json(
      [] { (void)json::parse<std::variant<int, std::string>>("true"); }));
}

int main(int argc, char **argv) {
  test_case_t tests{
      TEST(test_typed_serializers),   TEST(test_typed_parsers),
      TEST(test_containers),          TEST(test_typed_command_calls),
      TEST(test_numbers_and_strings), TEST(test_parse_errors),
  };
  return tests.run(argc, argv) ? 0 : 1;
}

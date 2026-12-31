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
#include "../src/web.hpp"
#include "../tests/test_case.hpp"

#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <vector>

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

void test_value_parse_and_dump() {
  auto parsed = json::value_t::parse(R"({
    "name": "a\"b\nc",
    "count": 42,
    "ratio": 1.5,
    "flag": true,
    "nothing": null,
    "items": [1, "two", false, {"x": 3}],
    "unicode": "\ud83d\ude00"
  })");
  ASSERT_TRUE(parsed.is_object());
  ASSERT_TRUE(throws_json([&] { (void)parsed.get<std::string>(); }));
}

void test_value_access_and_roundtrip() {
  auto parsed = json::value_t::parse(
      R"({"name":"a\"b\nc","count":42,"ratio":1.5,"flag":true,"nothing":null,"items":[1,"two",false,{"x":3}],"u":"\u00e9\ud83d\ude00"})");
  ASSERT_TRUE(parsed.is_object());
  ASSERT_EQUAL(parsed["name"].get<std::string>(), "a\"b\nc");
  ASSERT_EQUAL(parsed["count"].get<int>(), 42);
  ASSERT_EQUAL(parsed["flag"].get<bool>(), true);
  ASSERT_TRUE(parsed["nothing"].is_null());
  ASSERT_EQUAL(parsed["items"].size(), 4u);
  ASSERT_EQUAL(parsed["items"][1].get<std::string>(), "two");
  ASSERT_EQUAL(parsed["items"][3]["x"].get<int>(), 3);
  ASSERT_EQUAL(parsed["u"].get<std::string>(), "\xC3\xA9\xF0\x9F\x98\x80");
  ASSERT_TRUE(parsed.contains("name"));
  ASSERT_FALSE(parsed.contains("missing"));
  ASSERT_EQUAL(parsed.value("missing", "fallback"), "fallback");
  ASSERT_EQUAL(parsed.value("count", 0), 42);

  auto serialized = json::serialize(parsed);
  auto reparsed = json::value_t::parse(serialized);
  ASSERT_EQUAL(reparsed["name"].get<std::string>(), "a\"b\nc");
  ASSERT_EQUAL(reparsed["u"].get<std::string>(), "\xC3\xA9\xF0\x9F\x98\x80");
  ASSERT_EQUAL(reparsed["items"][3]["x"].get<int>(), 3);

  auto pretty = parsed.dump(2);
  ASSERT_TRUE(pretty.find("\n  \"name\"") != std::string::npos);
  // Unknown keys are preserved by the dynamic value.
  auto with_extra = json::value_t::parse(R"({"known":1,"future":[2,3]})");
  ASSERT_TRUE(with_extra.contains("future"));
  ASSERT_EQUAL(with_extra["future"][1].get<int>(), 3);
}

void test_typed_roundtrip() {
  latency_ms_t latency{1.25, 2.5, 0.5};
  const auto encoded = json::serialize(latency);
  ASSERT_EQUAL(encoded,
               std::string(R"({"last":1.25,"average":2.5,"stddev":0.5})"));
  auto decoded = json::parse<latency_ms_t>(encoded);
  ASSERT_EQUAL(decoded.last, 1.25);
  ASSERT_EQUAL(decoded.average, 2.5);
  ASSERT_EQUAL(decoded.stddev, 0.5);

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
  auto parsed_status = json::parse<peer_status_t>(
      R"({"id":7,"type":"x","unknown":{"nested":[1,2,3]},"send_to":[3]})");
  ASSERT_EQUAL(parsed_status.id.value_or(0), 7u);
  ASSERT_EQUAL(parsed_status.type.value_or(""), "x");
  ASSERT_FALSE(parsed_status.name.has_value());
  ASSERT_EQUAL(parsed_status.send_to.value().size(), 1u);
  ASSERT_EQUAL(parsed_status.send_to->at(0), 3u);
}

void test_optional_variant_and_containers() {
  device_entry_t entry;
  entry.id = "rawmidi:/dev/snd/midiC0D0";
  entry.name = "Raw";
  entry.type = "rawmidi";
  entry.location = "local";
  entry.config.device = "/dev/snd/midiC0D0";
  entry.config.port = 3;
  entry.share = share_info_t{{"127.0.0.1", "::1"}, 5004};
  entry.peer_ids = {1, 2, 2, 3};
  const auto encoded = json::serialize(entry);
  ASSERT_TRUE(encoded.find("\"client\"") == std::string::npos);
  ASSERT_TRUE(encoded.find("\"port\":3") != std::string::npos);
  ASSERT_TRUE(
      encoded.find(
          "\"share\":{\"addresses\":[\"127.0.0.1\",\"::1\"],\"port\":5004}") !=
      std::string::npos);

  auto decoded = json::parse<device_entry_t>(encoded);
  ASSERT_EQUAL(decoded.id, entry.id);
  ASSERT_TRUE(decoded.config.port.has_value());
  ASSERT_TRUE(std::holds_alternative<int>(*decoded.config.port));
  ASSERT_EQUAL(std::get<int>(*decoded.config.port), 3);
  ASSERT_TRUE(std::holds_alternative<share_info_t>(decoded.share));
  ASSERT_EQUAL(std::get<share_info_t>(decoded.share).addresses.size(), 2u);
  ASSERT_EQUAL(decoded.peer_ids.size(), 4u);

  // A string port and a null share are also valid.
  auto network = json::parse<device_entry_t>(
      R"({"id":"connect:h:5999","name":"Remote","type":"rtpmidi","location":"network","config":{"hostname":"h","port":"5999"},"share":null,"local":null})");
  ASSERT_EQUAL(network.id, "connect:h:5999");
  ASSERT_TRUE(network.config.port.has_value());
  ASSERT_TRUE(std::holds_alternative<std::string>(*network.config.port));
  ASSERT_EQUAL(std::get<std::string>(*network.config.port), "5999");
  ASSERT_TRUE(std::holds_alternative<std::nullptr_t>(network.share));
  ASSERT_TRUE(std::holds_alternative<std::nullptr_t>(network.local));
  ASSERT_TRUE(json::serialize(network).find("\"share\":null") !=
              std::string::npos);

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
  auto alsa_roundtrip = json::parse<alsa_list_t>(json::serialize(listing));
  ASSERT_EQUAL(alsa_roundtrip.daemon_client, 128);
  ASSERT_EQUAL(alsa_roundtrip.clients.size(), 1u);
  ASSERT_EQUAL(alsa_roundtrip.clients[0].ports[0].capabilities.subs_read, true);
  ASSERT_EQUAL(alsa_roundtrip.clients[0].ports[0].connections.to[0], "21:0");

  std::vector<int> ints{1, 2, 3};
  ASSERT_EQUAL(json::serialize(ints), std::string("[1,2,3]"));
  auto ints_back = json::parse<std::vector<int>>("[4,5,6]");
  ASSERT_EQUAL(ints_back.size(), 3u);
  ASSERT_EQUAL(ints_back[2], 6);

  std::map<std::string, int> map{{"a", 1}, {"b", 2}};
  ASSERT_EQUAL(json::serialize(map), std::string(R"({"a":1,"b":2})"));
}

void test_control_envelope() {
  auto request = json::parse<control_request_t>(
      R"({"id":99,"method":"device.export","params":{"id":"rawmidi:/dev/snd/midiC0D0"}})");
  ASSERT_EQUAL(request.method.value_or(""), "device.export");
  ASSERT_TRUE(request.params.has_value());
  ASSERT_EQUAL(request.params->value("id", ""), "rawmidi:/dev/snd/midiC0D0");
  ASSERT_EQUAL(request.id->get<int>(), 99);

  control_response_t response;
  response.id = 99;
  response.result = json::value_t::parse(R"({"ok":true})");
  auto encoded = json::serialize(response);
  auto decoded = json::parse<control_response_t>(encoded);
  ASSERT_EQUAL(decoded.id.get<int>(), 99);
  ASSERT_TRUE(decoded.result.has_value());
  ASSERT_TRUE(decoded.result->value("ok", false));
  ASSERT_FALSE(decoded.error.has_value());

  control_response_t error;
  error.id = json::value_t(nullptr);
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
  ASSERT_TRUE(throws_json([] { (void)json::value_t::parse("{"); }, &message));
  ASSERT_TRUE(message.find("offset") != std::string::npos);
  ASSERT_TRUE(throws_json(
      [] { (void)json::parse<health_t>(R"({"status":"ok","version":})"); }));
  ASSERT_TRUE(
      throws_json([] { (void)json::parse<health_t>(R"({"status":1})"); }));
  ASSERT_TRUE(throws_json(
      [] { (void)json::parse<health_t>(R"({"status":"ok"} trailing)"); }));
  ASSERT_TRUE(throws_json([] { (void)json::parse<health_t>(R"([])"); }));
  ASSERT_TRUE(throws_json([] { (void)json::parse<std::string>(R"("\x")"); }));
  ASSERT_TRUE(throws_json([] { (void)json::parse<double>("12abc"); }));
  ASSERT_TRUE(
      throws_json([] { (void)json::parse<std::vector<int>>("[1,2,]"); }));
  ASSERT_TRUE(throws_json(
      [] { (void)json::parse<std::variant<int, std::string>>("true"); }));
}

int main(int argc, char **argv) {
  test_case_t tests{
      TEST(test_value_parse_and_dump),
      TEST(test_value_access_and_roundtrip),
      TEST(test_typed_roundtrip),
      TEST(test_optional_variant_and_containers),
      TEST(test_control_envelope),
      TEST(test_numbers_and_strings),
      TEST(test_parse_errors),
  };
  return tests.run(argc, argv) ? 0 : 1;
}

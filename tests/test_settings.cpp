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

#include "ini.hpp"
#include "settings.hpp"
#include "test_case.hpp"
#include <argv.hpp>
#include <cmath>

void test_parse_ini(void) {
  rtpmididns::settings_t settings;
  INFO("Default settings={}", settings);
  ASSERT_EQUAL(settings.web_root, "www");
  ASSERT_EQUAL(settings.control_group, "audio");

  rtpmididns::IniReader reader(&settings);

  reader.parse_line("[general]");
  reader.parse_line("alsa_name=testrtpmidid");
  reader.parse_line("control=/tmp/control.sock");
  reader.parse_line("control_group=midi");
  reader.parse_line("web_port=5004");
  reader.parse_line("web_address=0.0.0.0");
  reader.parse_line("web_root=/usr/share/rtpmidid");

  ASSERT_EQUAL(settings.alsa_name, "testrtpmidid");
  ASSERT_EQUAL(settings.control_filename, "/tmp/control.sock");
  ASSERT_EQUAL(settings.control_group, "midi");
  ASSERT_EQUAL(settings.web_port, 5004);
  ASSERT_EQUAL(settings.web_address, "0.0.0.0");
  ASSERT_EQUAL(settings.web_root, "/usr/share/rtpmidid");
  ASSERT_FALSE(settings.web_swagger);
  reader.parse_line("web_swagger=true");
  ASSERT_TRUE(settings.web_swagger);
  ASSERT_EQUAL(settings.web_users.size(), 1);
  ASSERT_EQUAL(settings.web_users[0].username, "admin");
  ASSERT_TRUE(settings.web_users[0].password.find("sha256:") == 0);
  ASSERT_EQUAL(settings.max_sysex_bytes, 4u * 1024 * 1024);
  ASSERT_EQUAL(settings.max_peers, 64u);
  reader.parse_line("max_sysex_bytes=4MB");
  ASSERT_EQUAL(settings.max_sysex_bytes, 4u * 1024 * 1024);
  reader.parse_line("max_sysex_bytes=256KB");
  ASSERT_EQUAL(settings.max_sysex_bytes, 256u * 1024);
  reader.parse_line("max_sysex_bytes=1048576");
  ASSERT_EQUAL(settings.max_sysex_bytes, 1024u * 1024);
  reader.parse_line("max_peers=128");
  ASSERT_EQUAL(settings.max_peers, 128u);

  ASSERT_EQUAL(settings.connect_to.size(), 0);
  reader.parse_line("[connect_to]");
  reader.parse_line("hostname=hostname");
  reader.parse_line("port=port");
  reader.parse_line("name=name");
  reader.parse_line("local_udp_port=local_udp_port");
  ASSERT_EQUAL(settings.connect_to.size(), 1);
  ASSERT_EQUAL(settings.connect_to[0].hostname, "hostname");
  ASSERT_EQUAL(settings.connect_to[0].port, "port");
  ASSERT_EQUAL(settings.connect_to[0].name, "name");
  ASSERT_EQUAL(settings.connect_to[0].local_udp_port, "local_udp_port");

  reader.parse_line("[connect_to]");
  reader.parse_line("hostname=hostname2");
  reader.parse_line("port=port2");
  reader.parse_line("name=name2");
  reader.parse_line("local_udp_port=local_udp_port2");
  ASSERT_EQUAL(settings.connect_to.size(), 2);
  ASSERT_EQUAL(settings.connect_to[1].hostname, "hostname2");
  ASSERT_EQUAL(settings.connect_to[1].port, "port2");
  ASSERT_EQUAL(settings.connect_to[1].name, "name2");
  ASSERT_EQUAL(settings.connect_to[1].local_udp_port, "local_udp_port2");

  ASSERT_EQUAL(settings.rtpmidi_announces.size(), 0);
  reader.parse_line("[rtpmidi_announce]");
  reader.parse_line("name=name");
  reader.parse_line("port=port");
  ASSERT_EQUAL(settings.rtpmidi_announces.size(), 1);
  ASSERT_EQUAL(settings.rtpmidi_announces[0].name, "name");
  ASSERT_EQUAL(settings.rtpmidi_announces[0].port, "port");

  reader.parse_line("[rtpmidi_announce]");
  reader.parse_line("name=name2");
  reader.parse_line("port=port2");
  ASSERT_EQUAL(settings.rtpmidi_announces.size(), 2);
  ASSERT_EQUAL(settings.rtpmidi_announces[1].name, "name2");
  ASSERT_EQUAL(settings.rtpmidi_announces[1].port, "port2");

  ASSERT_EQUAL(settings.rtpmidi_discover.enabled, true);
  // Defaults to the behaviour every platform had: connect to the announced
  // host name, not to the address avahi resolved.
  ASSERT_EQUAL(settings.rtpmidi_discover.address_from_mdns, false);
  reader.parse_line("[rtpmidi_discover]");
  reader.parse_line("address_from_mdns=true");
  ASSERT_EQUAL(settings.rtpmidi_discover.address_from_mdns, true);
  reader.parse_line("address_from_mdns=false");
  ASSERT_EQUAL(settings.rtpmidi_discover.address_from_mdns, false);
  bool matches = std::regex_search(
      "anything", settings.rtpmidi_discover.name_positive_regex);
  ASSERT_TRUE(matches);
  matches = std::regex_search("nothing",
                              settings.rtpmidi_discover.name_negative_regex);
  ASSERT_FALSE(matches);
  reader.parse_line("[rtpmidi_discover]");
  reader.parse_line("enabled=false");
  reader.parse_line("name_positive_regex=server:port/device");
  reader.parse_line("name_negative_regex=.*");
  matches = std::regex_search("anything",
                              settings.rtpmidi_discover.name_positive_regex);
  ASSERT_FALSE(matches);
  matches = std::regex_search("server:port/device",
                              settings.rtpmidi_discover.name_positive_regex);
  ASSERT_TRUE(matches);
  matches = std::regex_search("nothing",
                              settings.rtpmidi_discover.name_negative_regex);
  ASSERT_TRUE(matches);

  // Repeat overwrites
  reader.parse_line("name_positive_regex=mydevice");
  matches = std::regex_search("server:port/mydevice",
                              settings.rtpmidi_discover.name_positive_regex);
  ASSERT_TRUE(matches);
  matches = std::regex_search("server:port/device",
                              settings.rtpmidi_discover.name_positive_regex);
  ASSERT_FALSE(matches);

  reader.parse_line("[alsa_hw_auto_export]");
  reader.parse_line("type=none");
  ASSERT_EQUAL(settings.alsa_hw_auto_export.type,
               rtpmididns::settings_t::alsa_hw_auto_export_type_e::NONE);
  reader.parse_line("type=hardware");
  ASSERT_EQUAL(settings.alsa_hw_auto_export.type,
               rtpmididns::settings_t::alsa_hw_auto_export_type_e::HARDWARE);
  reader.parse_line("type=software");
  ASSERT_EQUAL(settings.alsa_hw_auto_export.type,
               rtpmididns::settings_t::alsa_hw_auto_export_type_e::SOFTWARE);
  reader.parse_line("type=all");
  ASSERT_EQUAL(settings.alsa_hw_auto_export.type,
               rtpmididns::settings_t::alsa_hw_auto_export_type_e::ALL);

  reader.parse_line("name_positive_regex=(mydevice|otherdevice)");
  matches = std::regex_search(
      "mydevice", settings.alsa_hw_auto_export.name_positive_regex.value());
  ASSERT_TRUE(matches);
  reader.parse_line("name_negative_regex=(mydevice|otherdevice)");
  matches = std::regex_search(
      "mydevice", settings.alsa_hw_auto_export.name_negative_regex.value());
  ASSERT_TRUE(matches);

  ASSERT_EQUAL(settings.rawmidi.size(), 0);
  reader.parse_line("[rawmidi]");
  reader.parse_line("device=device");
  reader.parse_line("name=name");
  reader.parse_line("local_udp_port=local_udp_port");
  reader.parse_line("remote_udp_port=remote_udp_port");
  reader.parse_line("hostname=hostname");
  ASSERT_EQUAL(settings.rawmidi.size(), 1);
  ASSERT_EQUAL(settings.rawmidi[0].device, "device");
  ASSERT_EQUAL(settings.rawmidi[0].name, "name");
  ASSERT_EQUAL(settings.rawmidi[0].local_udp_port, "local_udp_port");
  ASSERT_EQUAL(settings.rawmidi[0].remote_udp_port, "remote_udp_port");
  ASSERT_EQUAL(settings.rawmidi[0].hostname, "hostname");

  reader.parse_line("[rawmidi]");
  reader.parse_line("device=device2");
  reader.parse_line("name=name2");
  reader.parse_line("local_udp_port=local_udp_port2");
  reader.parse_line("remote_udp_port=remote_udp_port2");
  reader.parse_line("hostname=hostname2");
  ASSERT_EQUAL(settings.rawmidi.size(), 2);
  ASSERT_EQUAL(settings.rawmidi[1].device, "device2");
  ASSERT_EQUAL(settings.rawmidi[1].name, "name2");
  ASSERT_EQUAL(settings.rawmidi[1].local_udp_port, "local_udp_port2");
  ASSERT_EQUAL(settings.rawmidi[1].remote_udp_port, "remote_udp_port2");
  ASSERT_EQUAL(settings.rawmidi[1].hostname, "hostname2");
  reader.parse_line("[web.user]");
  reader.parse_line("username=operator");
  reader.parse_line("password=sha256:nonce:deadbeef");
  ASSERT_EQUAL(settings.web_users.size(), 2);
  ASSERT_EQUAL(settings.web_users[1].username, "operator");
  ASSERT_EQUAL(settings.web_users[1].password, "sha256:nonce:deadbeef");
}

void test_argv(void) {
  rtpmididns::settings_t settings;
  rtpmididns::parse_argv(
      {
          "--control=test.ini",
          "--control-group=midi",
          "--rtpmidi-discover=false",
          "--web-port=5004",
          "--web-address=0.0.0.0",
          "--web-root=/tmp/rtpmidid-webroot",
          "--port",
          "1234",
      },
      &settings);
  INFO("settings={}", settings);
  ASSERT_EQUAL(settings.control_filename, "test.ini");
  ASSERT_EQUAL(settings.control_group, "midi");
  ASSERT_EQUAL(settings.web_port, 5004);
  ASSERT_EQUAL(settings.web_address, "0.0.0.0");
  ASSERT_EQUAL(settings.web_root, "/tmp/rtpmidid-webroot");
  ASSERT_FALSE(settings.web_swagger);
  ASSERT_EQUAL(settings.rtpmidi_discover.enabled, false);
  ASSERT_EQUAL(settings.rtpmidi_announces.size(), 1);
  ASSERT_EQUAL(settings.rtpmidi_announces[0].port, "1234");

  rtpmididns::parse_argv(
      {
          "--version",
      },
      &settings);

  settings.rawmidi.clear();

  // Bugfixes
  rtpmididns::parse_argv(
      {
          "--rawmidi=",
      },
      &settings);
  ASSERT_EQUAL(settings.rawmidi.size(), 0);
}

void test_playout_settings(void) {
  rtpmididns::settings_t settings;
  rtpmididns::IniReader reader(&settings);

  ASSERT_EQUAL(settings.playout.strategy, rtpmidid::playout_strategy_e::none);
  ASSERT_EQUAL(settings.playout.fixed_buffer_ms, 1000.0);

  reader.parse_line("[playout]");
  reader.parse_line("strategy=adaptive-resync");
  reader.parse_line("buffer_ms=750");
  reader.parse_line("adaptive_percentile=92");
  reader.parse_line("adaptive_margin_pct=15");
  reader.parse_line("adaptive_margin_ms=5");
  reader.parse_line("adaptive_min_ms=40");
  reader.parse_line("adaptive_max_ms=1200");
  reader.parse_line("sample_window_ms=5000");
  reader.parse_line("offset_window_ms=8000");
  reader.parse_line("resync_gap_ms=350");
  reader.parse_line("slew_ms_per_s=25");
  reader.parse_line("late_policy=drop");
  reader.parse_line("missed_deadline_tolerance_ms=2.5");

  ASSERT_EQUAL(settings.playout.strategy,
               rtpmidid::playout_strategy_e::adaptive_resync);
  ASSERT_EQUAL(settings.playout.fixed_buffer_ms, 750.0);
  ASSERT_TRUE(std::fabs(settings.playout.adaptive_percentile - 0.92) < 1e-9);
  ASSERT_EQUAL(settings.playout.adaptive_margin_pct, 15.0);
  ASSERT_EQUAL(settings.playout.adaptive_margin_ms, 5.0);
  ASSERT_EQUAL(settings.playout.adaptive_min_ms, 40.0);
  ASSERT_EQUAL(settings.playout.adaptive_max_ms, 1200.0);
  ASSERT_EQUAL(settings.playout.sample_window_ms, 5000.0);
  ASSERT_EQUAL(settings.playout.offset_window_ms, 8000.0);
  ASSERT_EQUAL(settings.playout.resync_gap_ms, 350.0);
  ASSERT_EQUAL(settings.playout.slew_ms_per_s, 25.0);
  ASSERT_TRUE(settings.playout.late_drop);
  ASSERT_EQUAL(settings.playout.missed_deadline_tolerance_ms, 2.5);

  reader.parse_line("strategy=fixed");
  ASSERT_EQUAL(settings.playout.strategy, rtpmidid::playout_strategy_e::fixed);
  reader.parse_line("late_policy=play");
  ASSERT_FALSE(settings.playout.late_drop);
  reader.parse_line("strategy=adaptive-slew");
  ASSERT_EQUAL(settings.playout.strategy,
               rtpmidid::playout_strategy_e::adaptive_slew);
  reader.parse_line("strategy=adaptive-both");
  ASSERT_EQUAL(settings.playout.strategy,
               rtpmidid::playout_strategy_e::adaptive_both);
  reader.parse_line("strategy=none");
  ASSERT_EQUAL(settings.playout.strategy, rtpmidid::playout_strategy_e::none);
}

int main(int argc, char **argv) {
  test_case_t testcase{TEST(test_parse_ini), TEST(test_playout_settings),
                       TEST(test_argv)};

  testcase.run(argc, argv);
  return testcase.exit_code();
}
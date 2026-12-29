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

#include "./test_case.hpp"
#include <avahi-common/address.h>
#include <avahi-common/defs.h>
#include <linux/rtnetlink.h>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/mdns_rtpmidi.hpp>
#include <rtpmidid/network_monitor.hpp>
#include <unistd.h>

void test_warning_once(void) {
  INFO("For this test some open/close of files is going on");

  // Set the fds 0 and 1 to read / write.
  // keep a copy, for recover later
  int oldfd0 = dup(0);
  int oldfd1 = dup(1);

  int pipefd[2];
  close(0);
  close(1);
  auto ok = pipe(pipefd);
  ASSERT_TRUE(ok >= 0);
  ASSERT_EQUAL(pipefd[0], 0);
  ASSERT_EQUAL(pipefd[1], 1);

  for (int i = 0; i < 100; i++) {
    WARNING_ONCE("This warning should appear only once");
    ERROR_ONCE("This error should appear only once");
  }

  char buffer[1024];
  auto len = read(0, &buffer, sizeof(buffer));

  close(0);
  auto fd0 = dup(oldfd0);
  ASSERT_EQUAL(fd0, 0);
  close(1);
  auto fd1 = dup(oldfd1);
  ASSERT_EQUAL(fd1, 1);
  close(oldfd0);
  close(oldfd1);

  ASSERT_TRUE(len < 1000);
  buffer[len] = 0;

  INFO("Output text:\n\t {}", buffer);
  int nbr = 0;
  for (char *ch = buffer; ch < buffer + len; ch++) {
    if (*ch == '\n') {
      nbr++;
    }
  }
  ASSERT_EQUAL(nbr, 2);
}

void test_remote_address(void) {
  AvahiAddress address{};
  ASSERT_TRUE(avahi_address_parse("192.168.1.42", AVAHI_PROTO_INET, &address) !=
              nullptr);

  // Default: the announced host name, as every platform did before this option
  // existed, even when avahi already gave us the address.
  ASSERT_EQUAL(rtpmidid::remote_address("rasppi32.local", &address, false),
               "rasppi32.local");
  // Opt-in: the address avahi resolved, which is what works where
  // "<host>.local" does not resolve (no nss-mdns, as on the MPC).
  ASSERT_EQUAL(rtpmidid::remote_address("rasppi32.local", &address, true),
               "192.168.1.42");
  // No address from avahi: fall back to the name.
  ASSERT_EQUAL(rtpmidid::remote_address("rasppi32.local", nullptr, true),
               "rasppi32.local");
  ASSERT_EQUAL(rtpmidid::remote_address(nullptr, nullptr, true), "");
}

void test_mdns_remote_announcement_changes() {
  rtpmidid::mdns_rtpmidi_t mdns;
  int discovered = 0;
  int removed = 0;
  std::string last_address;
  std::string last_removed;
  auto discover_connection = mdns.discover_event.connect(
      [&](const std::string &, const std::string &address,
          const std::string &) {
        discovered++;
        last_address = address;
      });
  auto remove_connection = mdns.remove_event.connect(
      [&](const std::string &, const std::string &address,
          const std::string &) {
        removed++;
        last_removed = address;
      });

  // An unchanged resolution (avahi refreshes) is not a new peer nor an event.
  mdns.discovered_remote({"peer", "10.0.0.1", 5004, 1});
  mdns.discovered_remote({"peer", "10.0.0.1", 5004, 1});
  ASSERT_EQUAL(discovered, 1);
  ASSERT_EQUAL(removed, 0);
  ASSERT_EQUAL(mdns.remote_announcements.size(), 1);

  // Same service on the same interface at a new address: the old endpoint is
  // replaced, not accumulated.
  mdns.discovered_remote({"peer", "10.0.0.2", 5004, 1});
  ASSERT_EQUAL(discovered, 2);
  ASSERT_EQUAL(removed, 1);
  ASSERT_EQUAL(last_removed, "10.0.0.1");
  ASSERT_EQUAL(last_address, "10.0.0.2");
  ASSERT_EQUAL(mdns.remote_announcements.size(), 1);

  // Another interface is another legitimate address for the same service.
  mdns.discovered_remote({"peer", "10.0.0.9", 5004, 2});
  ASSERT_EQUAL(discovered, 3);
  ASSERT_EQUAL(removed, 1);
  ASSERT_EQUAL(mdns.remote_announcements.size(), 2);

  // Removing the interface at 10.0.0.2 removes that endpoint, keeping the one
  // still announced on the other interface.
  mdns.removed_remote("peer", 1);
  ASSERT_EQUAL(removed, 2);
  ASSERT_EQUAL(last_removed, "10.0.0.2");
  ASSERT_EQUAL(mdns.remote_announcements.size(), 1);
  ASSERT_EQUAL(mdns.remote_announcements.front().address, "10.0.0.9");

  // The same endpoint on two interfaces is announced once and survives the
  // removal of one interface (disable wifi, keep wired).
  mdns.discovered_remote({"other", "same.local", 5004, 1});
  mdns.discovered_remote({"other", "same.local", 5004, 2});
  ASSERT_EQUAL(discovered, 4);
  ASSERT_EQUAL(removed, 2);
  ASSERT_EQUAL(mdns.remote_announcements.size(), 3);
  mdns.removed_remote("other", 1);
  ASSERT_EQUAL(removed, 2);
  ASSERT_EQUAL(mdns.remote_announcements.size(), 2);
  mdns.removed_remote("other", 2);
  ASSERT_EQUAL(removed, 3);
  ASSERT_EQUAL(last_removed, "same.local");
  ASSERT_EQUAL(mdns.remote_announcements.size(), 1);

  // mDNS is unauthenticated: the remote announcement table is capped.
  mdns.remote_announcements.clear();
  mdns.max_remote_announcements = 2;
  const int discovered_before_cap = discovered;
  mdns.discovered_remote({"cap1", "10.0.0.1", 5004, 1});
  mdns.discovered_remote({"cap2", "10.0.0.2", 5004, 1});
  mdns.discovered_remote({"cap3", "10.0.0.3", 5004, 1});
  ASSERT_EQUAL(mdns.remote_announcements.size(), 2);
  ASSERT_EQUAL(discovered, discovered_before_cap + 2);
}

void test_network_monitor_detects_link_and_address_changes() {
  auto &monitor = rtpmidid::network_monitor();
  int events = 0;
  auto connection = monitor.interface_change_event.connect([&]() { events++; });

  std::array<char, 128> buffer{};
  auto fill = [&](uint16_t type) {
    buffer.fill(0);
    auto *header = reinterpret_cast<nlmsghdr *>(buffer.data());
    header->nlmsg_len = NLMSG_HDRLEN;
    header->nlmsg_type = type;
  };

  fill(RTM_NEWADDR);
  ASSERT_TRUE(monitor.process_netlink_data(buffer.data(), NLMSG_HDRLEN));
  ASSERT_EQUAL(events, 1);
  fill(RTM_DELADDR);
  ASSERT_TRUE(monitor.process_netlink_data(buffer.data(), NLMSG_HDRLEN));
  ASSERT_EQUAL(events, 2);
  fill(RTM_NEWLINK);
  ASSERT_TRUE(monitor.process_netlink_data(buffer.data(), NLMSG_HDRLEN));
  ASSERT_EQUAL(events, 3);
  fill(RTM_DELLINK);
  ASSERT_TRUE(monitor.process_netlink_data(buffer.data(), NLMSG_HDRLEN));
  ASSERT_EQUAL(events, 4);

  // Other route-table messages are not interface changes.
  fill(RTM_NEWROUTE);
  ASSERT_FALSE(monitor.process_netlink_data(buffer.data(), NLMSG_HDRLEN));
  ASSERT_EQUAL(events, 4);
}

int main(int argc, char **argv) {
  test_case_t testcase{
      TEST(test_warning_once),
      TEST(test_remote_address),
      TEST(test_mdns_remote_announcement_changes),
      TEST(test_network_monitor_detects_link_and_address_changes),
  };

  testcase.run(argc, argv);

  return testcase.exit_code();
}

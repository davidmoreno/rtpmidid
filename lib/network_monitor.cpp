/**
 * Real Time Protocol Music Instrument Digital Interface Daemon
 * Copyright (C) 2019-2026 David Moreno Montero <dmoreno@coralbits.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA
 */

#include <array>
#include <cerrno>
#include <cstring>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/network_monitor.hpp>
#include <sys/socket.h>
#include <unistd.h>

using namespace rtpmidid;

/// True if the buffer contains at least one link or address change.
static bool has_interface_change(const char *data, size_t size) {
  int remaining = int(size);
  bool changed = false;
  for (const auto *nh = reinterpret_cast<const nlmsghdr *>(data);
       NLMSG_OK(nh, remaining); nh = NLMSG_NEXT(nh, remaining)) {
    switch (nh->nlmsg_type) {
    case RTM_NEWLINK:
    case RTM_DELLINK:
    case RTM_NEWADDR:
    case RTM_DELADDR:
      changed = true;
      break;
    default:
      break;
    }
  }
  return changed;
}

network_monitor_t::network_monitor_t() {
  fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK,
              NETLINK_ROUTE);
  if (fd < 0) {
    WARNING("Can not open netlink socket for interface monitoring: {}",
            strerror(errno));
    return;
  }
  sockaddr_nl addr{};
  addr.nl_family = AF_NETLINK;
  addr.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR;
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
    WARNING("Can not bind netlink socket for interface monitoring: {}",
            strerror(errno));
    close(fd);
    fd = -1;
    return;
  }
  listener = poller.add_fd_in(fd, [this](int) { read_events(); });
}

network_monitor_t::~network_monitor_t() {
  listener.stop();
  if (fd >= 0) {
    close(fd);
    fd = -1;
  }
}

bool network_monitor_t::process_netlink_data(const char *data, size_t size) {
  if (!has_interface_change(data, size)) {
    return false;
  }
  DEBUG("Network interface change detected");
  interface_change_event();
  return true;
}

void network_monitor_t::read_events() {
  std::array<char, 8192> buffer{};
  bool changed = false;
  while (true) {
    auto len = recv(fd, buffer.data(), buffer.size(), MSG_DONTWAIT);
    if (len < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno != EAGAIN && errno != EWOULDBLOCK) {
        ERROR("Error reading netlink interface events: {}", strerror(errno));
      }
      break;
    }
    if (len == 0) {
      break;
    }
    // Collect the whole burst of messages and emit one event per wakeup.
    changed |= has_interface_change(buffer.data(), size_t(len));
  }
  if (changed) {
    DEBUG("Network interface change detected");
    interface_change_event();
  }
}

network_monitor_t &rtpmidid::network_monitor() {
  static network_monitor_t monitor;
  return monitor;
}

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

#pragma once

#include "poller.hpp"
#include "signal.hpp"
#include "utils.hpp"
#include <cstddef>

namespace rtpmidid {

/**
 * @short Watches the local network interfaces for changes.
 *
 * On Linux this listens to rtnetlink for link and address changes (wifi down,
 * wired up, DHCP address changes, ...). When something changes it emits
 * interface_change_event so connections can check their liveness immediately
 * instead of waiting for the next scheduled CK.
 *
 * If rtnetlink is not available the monitor is inert: the signal still exists
 * and can be emitted manually (tests do that).
 */
class network_monitor_t {
  NON_COPYABLE_NOR_MOVABLE(network_monitor_t)

public:
  network_monitor_t();
  ~network_monitor_t();

  signal_t<> interface_change_event;

  /// Parse a netlink message buffer and emit interface_change_event if it
  /// contains a link or address change. Returns true when it fired.
  bool process_netlink_data(const char *data, size_t size);

private:
  void read_events();
  int fd = -1;
  poller_t::listener_t listener;
};

/// Process-wide monitor. Constructed lazily on first use.
network_monitor_t &network_monitor();

} // namespace rtpmidid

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
#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include <rtpmidid/iobytes.hpp>

class test_client_t {
public:
  int sockfd;
  int local_port;
  int remote_port;
  // UDP connection to "localhost":port
  test_client_t(int local_port, int remote_port,
                const std::string &local_addr = "0.0.0.0",
                const std::string &remote_addr = "127.0.0.1");
  void send(rtpmidid::io_bytes_reader &&data);
  void recv(rtpmidid::io_bytes_reader &&data);

private:
  std::string remote_addr;
};

rtpmidid::io_bytes_managed hex_to_bin(const std::string &str);
void poller_wait_for(std::chrono::milliseconds ms);
void poller_wait_until(
    const std::function<bool(void)> &f,
    std::chrono::milliseconds ms = std::chrono::milliseconds(500));

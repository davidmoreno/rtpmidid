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

#include "engine.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <poll.h>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include <rtpmidid/logger.hpp>

using namespace rtpmidid::clapsink;

namespace {
std::optional<endpoint_t> parse_host_port(const std::string &value) {
  if (value.empty()) {
    return std::nullopt;
  }
  auto colon = value.rfind(':');
  if (colon == std::string::npos) {
    return endpoint_t{"", value, "5004"};
  }
  if (colon == 0 || colon + 1 >= value.size()) {
    return std::nullopt;
  }
  return endpoint_t{"", value.substr(0, colon), value.substr(colon + 1)};
}

void print_help() {
  std::cout
      << "Usage: rtpmidid-clap-midi-sink-cli [options]\n"
      << "\nOptions:\n"
      << "  --peer HOST:PORT      select the single active RTP-MIDI peer\n"
      << "  --no-discovery        disable mDNS/Avahi discovery\n"
      << "  --seconds N           exit after N seconds\n"
      << "  --log-level LEVEL     debug | info | warning | error\n"
      << "  --help                show this help\n"
      << "\nInteractive commands:\n"
      << "  list                         list discovered RTP-MIDI endpoints\n"
      << "  status                       show connection/latency/loss "
         "counters\n"
      << "  connect HOST [PORT]          connect to a manual peer\n"
      << "  connect HOST:PORT            connect to a manual peer\n"
      << "  disconnect                   drop the active peer\n"
      << "  send HEX                     send raw MIDI bytes (e.g. send 90 3c "
         "7f)\n"
      << "  noteon KEY [VEL]             send a NoteOn (default velocity 100)\n"
      << "  noteoff KEY [VEL]            send a NoteOff (default velocity 0)\n"
      << "  quit                         exit\n";
}

void print_endpoints(const snapshot_t &snap) {
  if (snap.discovered.empty()) {
    std::cout << "No RTP-MIDI endpoints discovered yet.\n";
    return;
  }
  std::cout << "Discovered RTP-MIDI endpoints (" << snap.discovered.size()
            << "):\n";
  for (const auto &endpoint : snap.discovered) {
    std::cout << "  \"" << endpoint.name << "\"  " << endpoint.address << ":"
              << endpoint.port << "\n";
  }
}

void print_status(const snapshot_t &snap, bool verbose) {
  auto now = std::chrono::steady_clock::now();
  auto fmt_age =
      [&](std::chrono::steady_clock::time_point then) -> std::string {
    if (then.time_since_epoch().count() == 0) {
      return "-";
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - then);
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1fs", double(ms.count()) / 1000.0);
    return buffer;
  };

  char latency[64];
  std::snprintf(latency, sizeof(latency), "last=%.1fms avg=%.1fms sd=%.1fms",
                snap.latency_ms, snap.latency_avg_ms, snap.latency_stddev_ms);

  std::cout << "status=" << snap.connection_string();
  if (snap.has_target) {
    std::cout << " target=" << snap.target_host << ":" << snap.target_port;
  } else {
    std::cout << " target=-";
  }
  std::cout << " peer=" << FMT::format("{}", snap.peer_status) << " " << latency
            << " loss=" << snap.lost_packets << " ooo=" << snap.out_of_order
            << " repaired=" << snap.notes_repaired_on << "/"
            << snap.notes_repaired_off << " sent=" << snap.midi_sent
            << " dropped="
            << (snap.tx_dropped_queue_full + snap.tx_dropped_too_long +
                snap.tx_dropped_not_running + snap.tx_no_peer)
            << " pending=" << snap.journal_pending
            << " guards=" << snap.guard_packets
            << " feedback=" << snap.feedback_received
            << " activity_tx=" << fmt_age(snap.last_midi_sent)
            << " activity_rx=" << fmt_age(snap.last_incoming_activity)
            << " discovery="
            << (!snap.discovery_active
                    ? "off"
                    : (snap.discovery_ready ? "ready" : "unavailable"))
            << " discovered=" << snap.discovered.size();
  if (!snap.error.empty()) {
    std::cout << " error=\"" << snap.error << "\" retries=" << snap.retries;
  }
  if (verbose) {
    std::cout << " queued=" << snap.midi_events_processed
              << " no_peer=" << snap.tx_no_peer
              << " qfull=" << snap.tx_dropped_queue_full
              << " too_long=" << snap.tx_dropped_too_long
              << " not_running=" << snap.tx_dropped_not_running
              << " caught_up=" << (snap.sender_caught_up ? "yes" : "no")
              << " journals=" << snap.journals_sent
              << " malformed=" << snap.malformed;
  }
  std::cout << "\n" << std::flush;
}

void send_raw(const std::string &hex) {
  std::string clean;
  for (char c : hex) {
    if (c != ' ' && c != '\t' && c != ',' && c != ':') {
      clean.push_back(c);
    }
  }
  if (clean.size() < 2 || (clean.size() % 2) != 0) {
    std::cout << "Expected an even number of hex digits.\n";
    return;
  }
  std::vector<uint8_t> bytes;
  bytes.reserve(clean.size() / 2);
  for (size_t i = 0; i < clean.size(); i += 2) {
    char *end = nullptr;
    std::string pair = clean.substr(i, 2);
    unsigned long value = std::strtoul(pair.c_str(), &end, 16);
    if (end == pair.c_str() || *end != '\0' || value > 0xFF) {
      std::cout << "Invalid hex byte: " << pair << "\n";
      return;
    }
    bytes.push_back(static_cast<uint8_t>(value));
  }
  if (bytes.size() > engine_t::max_midi_event_size) {
    std::cout << "MIDI event too long (max " << engine_t::max_midi_event_size
              << " bytes).\n";
    return;
  }
  bool ok = engine().send_midi(bytes.data(), bytes.size());
  std::cout << (ok ? "Queued " : "Dropped ") << bytes.size() << " byte(s).\n";
}

bool handle_command(const std::string &line) {
  std::istringstream stream(line);
  std::string command;
  stream >> command;
  if (command.empty()) {
    return false;
  }
  if (command == "help") {
    print_help();
    return false;
  }
  if (command == "list") {
    print_endpoints(engine().snapshot());
    return false;
  }
  if (command == "status") {
    print_status(engine().snapshot(), true);
    return false;
  }
  if (command == "connect") {
    std::string host;
    std::string port;
    stream >> host;
    if (stream >> port) {
      engine().select_peer(host, port);
      std::cout << "Connecting to " << host << ":" << port << "\n";
      return false;
    }
    auto endpoint = parse_host_port(host);
    if (!endpoint) {
      std::cout << "Usage: connect HOST [PORT] | connect HOST:PORT\n";
      return false;
    }
    engine().select_peer(*endpoint);
    std::cout << "Connecting to " << endpoint->host << ":" << endpoint->port
              << "\n";
    return false;
  }
  if (command == "disconnect") {
    engine().clear_peer();
    std::cout << "Disconnected.\n";
    return false;
  }
  if (command == "send") {
    std::string rest;
    std::getline(stream, rest);
    send_raw(rest);
    return false;
  }
  if (command == "noteon" || command == "noteoff") {
    int key = -1;
    int velocity = command == "noteon" ? 100 : 0;
    if (!(stream >> key)) {
      std::cout << "Usage: " << command << " KEY [VEL]\n";
      return false;
    }
    stream >> velocity;
    if (key < 0 || key > 127 || velocity < 0 || velocity > 127) {
      std::cout << "KEY and VEL must be 0..127.\n";
      return false;
    }
    uint8_t message[3] = {
        static_cast<uint8_t>(command == "noteon" ? 0x90 : 0x80),
        static_cast<uint8_t>(key), static_cast<uint8_t>(velocity)};
    bool ok = engine().send_midi(message, sizeof(message));
    std::cout << (ok ? "Queued " : "Dropped ") << command << " " << key << "\n";
    return false;
  }
  if (command == "quit" || command == "exit") {
    std::cout << "Bye.\n";
    return true;
  }
  std::cout << "Unknown command: " << command << " (try 'help')\n";
  return false;
}
} // namespace

int main(int argc, char **argv) {
  std::optional<endpoint_t> peer;
  bool discovery = true;
  double seconds = 0.0;
  std::string log_level = "warning";

  for (int i = 1; i < argc; i++) {
    std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      print_help();
      return 0;
    }
    if (arg == "--no-discovery") {
      discovery = false;
      continue;
    }
    if (arg == "--peer" && i + 1 < argc) {
      peer = parse_host_port(argv[++i]);
      if (!peer) {
        std::cerr << "Invalid --peer value; expected HOST:PORT\n";
        return 2;
      }
      continue;
    }
    if (arg == "--seconds" && i + 1 < argc) {
      seconds = std::strtod(argv[++i], nullptr);
      continue;
    }
    if (arg == "--log-level" && i + 1 < argc) {
      log_level = argv[++i];
      continue;
    }
    std::cerr << "Unknown argument: " << arg << "\n";
    print_help();
    return 2;
  }

  try {
    rtpmidid::logger2.set_log_level(rtpmidid::str_to_log_level(log_level));
  } catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 2;
  }

  engine().set_discovery_enabled(discovery);
  if (peer) {
    engine().select_peer(*peer);
  }
  if (!engine().start()) {
    std::cerr << "Could not start RTP-MIDI engine.\n";
    return 1;
  }

  std::cout << "RTP-MIDI CLAP headless engine. Type 'help' for commands.\n";
  if (peer) {
    std::cout << "Active peer: " << peer->host << ":" << peer->port << "\n";
  }
  print_status(engine().snapshot(), true);

  auto start_time = std::chrono::steady_clock::now();
  auto next_status = start_time + std::chrono::seconds(1);
  std::string pending;
  bool quit = false;
  while (!quit) {
    int timeout_ms = 200;
    if (seconds > 0.0) {
      auto elapsed = std::chrono::duration<double>(
          std::chrono::steady_clock::now() - start_time);
      if (elapsed.count() >= seconds) {
        break;
      }
      timeout_ms = std::min<int>(
          timeout_ms, int(std::max(0.0, (seconds - elapsed.count()) * 1000.0)));
    }

    struct pollfd pfd{};
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    int ret = ::poll(&pfd, 1, timeout_ms);
    if (ret > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
      char buffer[256];
      ssize_t n = ::read(STDIN_FILENO, buffer, sizeof(buffer));
      if (n == 0) {
        break; // EOF
      }
      if (n > 0) {
        pending.append(buffer, size_t(n));
        size_t newline = 0;
        while ((newline = pending.find('\n')) != std::string::npos) {
          std::string line = pending.substr(0, newline);
          pending.erase(0, newline + 1);
          if (!line.empty() && line.back() == '\r') {
            line.pop_back();
          }
          quit = handle_command(line);
        }
      }
    } else if (ret < 0 && errno != EINTR) {
      break;
    }

    auto now = std::chrono::steady_clock::now();
    if (now >= next_status) {
      print_status(engine().snapshot(), false);
      next_status = now + std::chrono::seconds(1);
    }
  }

  engine().stop();
  return 0;
}

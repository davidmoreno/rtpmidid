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

#include "argv.hpp"
#include "aseq.hpp"
#include "control_socket.hpp"
#include "factory.hpp"
#include "hwautoannounce.hpp"
#include "local_rawmidi_peer.hpp"
#include "midipeer.hpp"
#include "rtpmidid/exceptions.hpp"
#include "rtpmidid/logger.hpp"
#include "rtpmidid/mdns_rtpmidi.hpp"
#include "rtpmidid/poller.hpp"
#include "rtpmidiremotehandler.hpp"
#include "settings.hpp"
#include "web.hpp"
#include <chrono>
#include <signal.h>
#include <unistd.h>

namespace rtpmididns {
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::shared_ptr<::rtpmidid::mdns_rtpmidi_t> mdns;
} // namespace rtpmididns

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static bool exiting = false;

void sigterm_f(int) {
  if (exiting) {
    exit(1);
  }
  exiting = true;
  INFO("SIGTERM received. Closing.");
  rtpmidid::poller.close();
}
void sigint_f(int) {
  if (exiting) {
    exit(1);
  }
  exiting = true;
  INFO("SIGINT received. Closing.");
  rtpmidid::poller.close();
}

class main_t {
protected:
  std::shared_ptr<rtpmididns::midirouter_t> router;
  std::shared_ptr<rtpmididns::aseq_t> aseq;
  std::optional<rtpmididns::HwAutoAnnounce> hwautoannounce;
  std::shared_ptr<rtpmididns::control_socket_t> control;
  std::unique_ptr<rtpmididns::web_api_t> web;
  std::optional<rtpmididns::rtpmidi_remote_handler_t> rtpmidi_remote_handler;

public:
  // I want setup inside a try catch (and survive it), so I need a setup method
  void setup() {
    if (aseq.get() == nullptr)
      aseq =
          std::make_shared<rtpmididns::aseq_t>(rtpmididns::settings.alsa_name);
    if (rtpmididns::mdns.get() == nullptr) {
      rtpmididns::mdns = std::make_unique<rtpmidid::mdns_rtpmidi_t>();
      rtpmididns::mdns->address_from_mdns =
          rtpmididns::settings.rtpmidi_discover.address_from_mdns;
    }
    router = std::make_shared<rtpmididns::midirouter_t>();
    control = std::make_shared<rtpmididns::control_socket_t>();
    control->router = router;
    control->aseq = aseq;
    control->mdns = rtpmididns::mdns;
    if (rtpmididns::settings.web_port != 0)
      web = std::make_unique<rtpmididns::web_api_t>(
          control, rtpmididns::settings.web_port,
          rtpmididns::settings.web_address);
    rtpmidi_remote_handler.emplace(router, aseq);
    control->remote_handler = &*rtpmidi_remote_handler;

    setup_local_alsa_multilistener();
    setup_network_rtpmidi_multilistener();
    setup_network_rtpmidi_listener();
    setup_rawmidi_peers();

    hwautoannounce.emplace(aseq, router);
  }

  void close() { rtpmididns::mdns = nullptr; }

protected:
  void setup_local_alsa_multilistener() {
    // Create all the alsa network midipeers
    for (const auto &announce : rtpmididns::settings.alsa_announces) {
      router->add_peer(
          rtpmididns::make_local_alsa_multi_listener(announce.name, aseq));
    }
  }

  void setup_network_rtpmidi_multilistener() {
    // Create all the rtpmidi network midipeers
    for (const auto &announce : rtpmididns::settings.rtpmidi_announces) {
      router->add_peer(rtpmididns::make_network_rtpmidi_multi_listener(
          announce.name, announce.port, aseq));
    }
  }

  void setup_network_rtpmidi_listener() {
    // Connect to all static endpoints
    for (const auto &connect_to : rtpmididns::settings.connect_to) {
      router->add_peer(rtpmididns::make_local_alsa_listener(
          router, connect_to.name, connect_to.hostname, connect_to.port, aseq,
          connect_to.local_udp_port));
    }
  }

  void setup_rawmidi_peers() {
    for (const auto &rawmidi : rtpmididns::settings.rawmidi) {
      create_rawmidi_rtpclient_pair(router.get(), rawmidi);
    }
  }
};

// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char **argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; i++) {
    args.push_back(argv[i]);
  }

  rtpmididns::parse_argv(std::move(args), &rtpmididns::settings);

  // Initialize logger level from settings with validation
  // LOG_LEVEL: 1=DEBUG, 2=INFO, 3=WARNING, 4=ERROR
  // enum: DEBUG=0, INFO=1, WARNING=2, ERROR=3
  constexpr int compile_time_min_enum = LOG_LEVEL - 1; // Convert to enum value
  int runtime_level = static_cast<int>(rtpmididns::settings.log_level);
  if (runtime_level < compile_time_min_enum) {
    WARNING("Requested log level {} is lower than compile-time minimum {}. "
            "Using minimum level {} instead.",
            rtpmididns::settings.log_level, LOG_LEVEL,
            static_cast<rtpmidid::logger_level_t>(compile_time_min_enum));
    rtpmidid::logger2.set_log_level(
        static_cast<rtpmidid::logger_level_t>(compile_time_min_enum));
  } else {
    rtpmidid::logger2.set_log_level(rtpmididns::settings.log_level);
  }

  std::optional<rtpmididns::HwAutoAnnounce> hwautoannounce;

  signal(SIGINT, sigint_f);
  signal(SIGTERM, sigterm_f);

  main_t maindata;

  // SETUP
  try {
    maindata.setup();
  } catch (const std::exception &exc) {
    ERROR("Error on setup: {}", exc.what());
    return 1;
  } catch (...) {
    ERROR("Unhandled exception in setup!");
    return 1;
  }

  // MAIN RUN
  try {
    INFO("Waiting for connections.");
    while (rtpmidid::poller.is_open()) {
      rtpmidid::poller.wait();
    }
  } catch (const std::exception &exc) {
    ERROR("Unhandled exception: {}!", exc.what());
  } catch (...) {
    ERROR("Unhandled exception!");
  }

  maindata.close();

  INFO("FIN");
  return 0;
}

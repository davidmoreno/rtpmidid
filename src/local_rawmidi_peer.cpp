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

#include <alsa/asoundlib.h>
#include <fcntl.h>
#include <fstream>
#include <regex>
#include <rtpmidid/exceptions.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/packet.hpp>
#include <rtpmidid/poller.hpp>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "json.hpp"
#include "local_rawmidi_peer.hpp"
#include "mididata.hpp"
#include "midirouter.hpp"
#include "settings.hpp"
#include "stringpp.hpp"
#include <alsa/rawmidi.h>

using namespace rtpmididns;

static std::string get_rawmidi_name(const std::string &device);

local_rawmidi_peer_t::local_rawmidi_peer_t(const std::string &name_,
                                           const std::string &device_)
    : device(device_), name(name_) {
  static const std::regex rawmidi_device_path(
      R"(^/dev/snd/midiC[0-9]+D[0-9]+$)");
  if (!std::regex_match(device, rawmidi_device_path))
    throw rtpmidid::exception(
        "Rawmidi device must be /dev/snd/midiC<card>D<device>: {}", device);
  deadline_tolerance_ms = settings.playout.missed_deadline_tolerance_ms;
  execute_lateness_samples.set_window_ms(settings.playout.sample_window_ms);
  internal_lateness_samples.set_window_ms(settings.playout.sample_window_ms);
  if (name == "") {
    name = get_rawmidi_name(device);
    INFO("Guessed name device={} name={}", name, device);
  }
}

void local_rawmidi_peer_t::open() {
  assert(fd < 0);
  buffer.fill(0);
  INFO("Creating rawmidi peer=\"{}\", device={}", name, device);
  fd = ::open(device.c_str(), O_RDWR | O_NONBLOCK);
  if (fd < 0) {
    if (fd == ENOENT) {
      WARNING("Device {} does not exist. Try to create as pipe.", device);
      if (mkfifo(device.c_str(), 0666) == 0) {
        fd = ::open(device.c_str(), O_RDWR | O_NONBLOCK);
      }
    }
    if (fd < 0) {
      ERROR("Error opening rawmidi {}: {}", device, strerror(errno));
      return;
    }
  }
  try {
    fd_listener =
        rtpmidid::poller.add_fd_in(fd, [this](int fd) { read_midi(); });
  } catch (const std::exception &e) {
    ERROR("Error adding rawmidi {}: {}. Will allow writing, no reading.",
          device, e.what());
  }
}

void local_rawmidi_peer_t::close() {
  if (fd >= 0) {
    fd_listener.stop();
    ::close(fd);
    fd = -1;
  }
  write_buffer.clear();
  write_position = 0;
  write_timer = {};
  timed_queue.clear();
  queue_timer = {};
}

local_rawmidi_peer_t::~local_rawmidi_peer_t() { close(); }

json_t local_rawmidi_peer_t::status() {
  const auto now = now_local();
  execute_lateness_samples.prune(now);
  internal_lateness_samples.prune(now);
  json_t j{
      {"name", name},
      {"device", device},
      {"status", fd >= 0 ? "open" : "closed"},
      {"playout",
       {
           {"executed_events", executed_events},
           {"missed_deadlines", missed_deadlines},
           {"max_missed_ms", max_missed_ms},
           {"execute_lateness_p95_ms",
            execute_lateness_samples.percentile_ms(0.95)},
           {"execute_lateness_p99_ms",
            execute_lateness_samples.percentile_ms(0.99)},
           {"max_execute_lateness_ms", max_execute_lateness_ms},
           {"internal_lateness_p95_ms",
            internal_lateness_samples.percentile_ms(0.95)},
           {"internal_lateness_p99_ms",
            internal_lateness_samples.percentile_ms(0.99)},
           {"max_internal_overhead_ms", max_internal_overhead_ms},
           {"queue_depth", timed_queue.size()},
           {"retry_backlog", write_buffer.size() - write_position},
           {"late_writes", late_writes},
       }} //
  };
  return j;
}

void local_rawmidi_peer_t::record_execution(local_time_t now,
                                            local_time_t play_at,
                                            bool immediate) {
  const auto lateness_ns =
      std::chrono::duration_cast<std::chrono::nanoseconds>(now - play_at);
  const double lateness_ms =
      std::max(0.0, rtpmidid::duration_to_ms(lateness_ns));
  executed_events++;
  execute_lateness_samples.add(now, lateness_ms);
  max_execute_lateness_ms = std::max(max_execute_lateness_ms, lateness_ms);
  if (immediate) {
    internal_lateness_samples.add(now, lateness_ms);
    max_internal_overhead_ms = std::max(max_internal_overhead_ms, lateness_ms);
  }
  if (lateness_ms > deadline_tolerance_ms) {
    missed_deadlines++;
    late_writes++;
    max_missed_ms = std::max(max_missed_ms, lateness_ms);
    WARNING_RATE_LIMIT(
        30, "rawmidi {}: missed playout deadline by {:.1f} ms ({} missed)",
        device, lateness_ms, missed_deadlines);
  }
}

void local_rawmidi_peer_t::process_due(local_time_t now) {
  while (!timed_queue.empty() && timed_queue.begin()->first.first <= now) {
    auto it = timed_queue.begin();
    const auto play_at = it->first.first;
    auto bytes = std::move(it->second);
    timed_queue.erase(it);
    record_execution(now, play_at, false);
    write_buffer.insert(write_buffer.end(), bytes.begin(), bytes.end());
  }
}

void local_rawmidi_peer_t::arm_queue_timer() {
  queue_timer.disable();
  if (timed_queue.empty()) {
    return;
  }
  const auto now = now_local();
  const auto earliest = timed_queue.begin()->first.first;
  if (earliest <= now) {
    // Due now: call again after the current event loop turn rather than
    // recursing into send_midi.
    queue_timer = rtpmidid::poller.add_timer_event(
        std::chrono::milliseconds(0), [this]() { on_queue_timer(); });
    return;
  }
  auto remaining =
      std::chrono::duration_cast<std::chrono::milliseconds>(earliest - now);
  // poller adds 1 ms to the requested delay; subtract it so the callback lands
  // close to the real deadline.
  if (remaining.count() > 1) {
    remaining -= std::chrono::milliseconds(1);
  } else {
    remaining = std::chrono::milliseconds(0);
  }
  queue_timer = rtpmidid::poller.add_timer_event(
      remaining, [this]() { on_queue_timer(); });
}

void local_rawmidi_peer_t::on_queue_timer() {
  const auto now = now_local();
  process_due(now);
  write_pending();
  arm_queue_timer();
}

void local_rawmidi_peer_t::send_midi(midipeer_id_t from,
                                     const mididata_t &data) {
  (void)from;
  if (fd < 0 || data.size() == 0) {
    return;
  }
  const auto now = now_local();
  if (data.play_at <= now) {
    // Due now: never wait behind future events already in the timed queue.
    process_due(now);
    record_execution(now, data.play_at, true);
    write_buffer.insert(write_buffer.end(), data.start, data.end);
    write_pending();
    return;
  }

  // Future event: copy the bytes (mididata_t is a non-owning view) and keep
  // them ordered by deadline with a stable insertion tie-breaker.
  std::vector<uint8_t> bytes(data.start, data.end);
  const auto was_empty = timed_queue.empty();
  const auto old_earliest =
      was_empty ? local_time_t{} : timed_queue.begin()->first.first;
  timed_queue.emplace(std::make_pair(data.play_at, next_timed_sequence++),
                      std::move(bytes));
  if (was_empty || data.play_at < old_earliest) {
    arm_queue_timer();
  }
}

void local_rawmidi_peer_t::write_pending() {
  if (fd < 0) {
    return;
  }
  while (write_position < write_buffer.size()) {
    auto ret = ::write(fd, write_buffer.data() + write_position,
                       write_buffer.size() - write_position);
    if (ret < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break; // Device buffer full, retry from the timer.
      }
      ERROR("Error writing to rawmidi {}: {}", device, strerror(errno));
      WARNING("Will not try again.");
      write_buffer.clear();
      write_position = 0;
      write_timer = {};
      return;
    }
    if (ret == 0) {
      break;
    }
    write_position += size_t(ret);
  }

  if (write_position >= write_buffer.size()) {
    write_buffer.clear();
    write_position = 0;
    write_timer = {}; // Nothing pending, no need to keep waking up.
    return;
  }
  // Retry later. This reassigns (and so cancels) any timer already armed,
  // including the one whose callback we are in: the device now has room.
  write_timer = rtpmidid::poller.add_timer_event(std::chrono::milliseconds(10),
                                                 [this]() { write_pending(); });
}

void local_rawmidi_peer_t::read_midi() {
  if (fd < 0) {
    return;
  }
  ssize_t count = read(fd, buffer.data(), buffer.size());

  if (count <= 0) {
    return;
  }
  rtpmidid::packet_t packet(buffer.begin(), (uint32_t)count);

  // FIXME: Even if received several message in the stream, send one by one.
  // Maybe would be better send full packets, but would need some stack space
  // or something...
  midi_normalizer.normalize_stream(
      packet, [&](const rtpmidid::packet_t &packet) {
        router->send_midi(peer_id,
                          mididata_t{packet.get_data(),
                                     (uint32_t)packet.get_size(), now_local()});
      });
}

void local_rawmidi_peer_t::event(midipeer_event_e event,
                                 midipeer_id_t peer_id) {
  DEBUG("event={} from={}", event, peer_id);
  switch (event) {
  case midipeer_event_e::CONNECTED_PEER:
    connected(peer_id);
    break;
  case midipeer_event_e::DISCONNECTED_PEER:
    disconnected(peer_id);
    break;
  default:
    DEBUG("Ignore event={} from={}", event, peer_id);
  }
  // default behaviour, logging
  midipeer_t::event(event, peer_id);
}
void local_rawmidi_peer_t::connected(midipeer_id_t peer_id) {
  connection_count++;
  if (connection_count == 1) {
    INFO("Open rawmidi {}", device);
    open();
  }
  DEBUG("Connected to rawmidi device={} count={}", device, connection_count);
}

void local_rawmidi_peer_t::disconnected(midipeer_id_t peer_id) {
  connection_count--;
  if (connection_count == 0) {
    INFO("Close rawmidi {}", device);
    close();
  }
  DEBUG("Disconnected to rawmidi device={} count={}", device, connection_count);
}

static std::string get_name_from_devname(const std::string &device);
static std::string get_name_from_alsalib(int card_id, int device_id);

static std::string get_rawmidi_name(const std::string &device) {
  std::string name;

  auto devname = rtpmididns::split(device, '/').back();
  if (std::startswith(devname, "midiC")) {
    auto CDpart = devname.substr(4);
    auto Dindex = CDpart.find('D');
    try {
      int card_id = std::stoi(CDpart.substr(1, Dindex - 1));
      int device_id =
          std::stoi(CDpart.substr(Dindex + 1, CDpart.size() - Dindex - 1));

      name = get_name_from_alsalib(card_id, device_id);
    } catch (const std::exception &e) {
      WARNING("Error parsing device={} error={}", device, e.what());
      DEBUG("CDpart={} Dindex={} C={} D={}", CDpart, Dindex,
            CDpart.substr(1, Dindex - 1),
            CDpart.substr(Dindex, CDpart.size() - Dindex));
    }
  }
  if (name == "") {
    name = get_name_from_devname(devname);
  }
  return name;
}

static std::string get_name_from_alsalib(int card_id, int device_id) {
  std::string name;
  char cardname[32];
  snd_ctl_t *ctl;
  snd_rawmidi_info_t *rawmidi_info;

  sprintf(cardname, "hw:%d",
          card_id); // Format the card name as "hw:<card_number>"
  if (snd_ctl_open(&ctl, cardname, 0) < 0) {
    DEBUG("Error opening control interface for card {}", card_id);
    return "";
  }
  snd_rawmidi_info_alloca(&rawmidi_info);
  snd_rawmidi_info_set_device(rawmidi_info, device_id);
  snd_rawmidi_info_set_stream(rawmidi_info, SND_RAWMIDI_STREAM_OUTPUT);
  if (snd_ctl_rawmidi_info(ctl, rawmidi_info) >= 0) {
    const char *cname = snd_rawmidi_info_get_name(rawmidi_info);
    name = cname;
    DEBUG("card={} device={} name={}", card_id, device_id, name);
  }

  snd_ctl_close(ctl);
  return name;
}

static std::string get_name_from_devname(const std::string &device) {
  std::string name;
  auto dev = rtpmididns::split(device, '/').back();

  std::string sysfs = FMT::format("/sys/class/sound/{}/device/id", dev);
  DEBUG("Checking for MIDI device={} in sysfs={}", device, sysfs);
  std::ifstream file(sysfs);
  if (file.is_open()) {
    std::getline(file, name);
  }
  return name;
}

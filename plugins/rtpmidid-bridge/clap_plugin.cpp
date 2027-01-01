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
#include "gui.hpp"

#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>

#include <rtpmidid/logger.hpp>

#ifndef RTPMIDID_VERSION
#define RTPMIDID_VERSION "0.0.0"
#endif

namespace rtpmidid::bridge {
namespace {

constexpr clap_id kParamStatus = 1;
constexpr clap_id kParamLatency = 2;
constexpr clap_id kParamLost = 3;
constexpr clap_id kParamOutOfOrder = 4;
constexpr clap_id kParamMidiSent = 5;
constexpr clap_id kParamJournalPending = 6;
constexpr clap_id kParamDiscovered = 7;
constexpr clap_id kParamTxDropped = 8;
constexpr clap_id kParamPeer = 9;
constexpr clap_id kParamChannel = 10;
constexpr clap_id kParamSink = 11;
constexpr clap_id kParamSource = 12;
constexpr clap_id kParamThru = 13;

struct param_desc_t {
  clap_id id;
  const char *name;
  double min_value;
  double max_value;
  double default_value;
  clap_param_info_flags flags;
};

constexpr clap_param_info_flags kReadOnly = CLAP_PARAM_IS_READONLY;
constexpr clap_param_info_flags kReadOnlyStepped =
    CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_STEPPED;
constexpr clap_param_info_flags kWritableEnum =
    CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM | CLAP_PARAM_IS_AUTOMATABLE;

const param_desc_t kParams[] = {
    {kParamStatus, "Connection", 0.0, 3.0, 0.0,
     CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM},
    {kParamLatency, "Latency (ms)", 0.0, 5000.0, 0.0, kReadOnly},
    {kParamLost, "Lost packets", 0.0, 1.0e12, 0.0, kReadOnlyStepped},
    {kParamOutOfOrder, "Out of order", 0.0, 1.0e12, 0.0, kReadOnlyStepped},
    {kParamMidiSent, "MIDI sent", 0.0, 1.0e12, 0.0, kReadOnlyStepped},
    {kParamJournalPending, "Journal pending", 0.0, 1.0e6, 0.0,
     kReadOnlyStepped},
    {kParamDiscovered, "Discovered peers", 0.0, 1.0e4, 0.0, kReadOnlyStepped},
    {kParamTxDropped, "TX dropped", 0.0, 1.0e12, 0.0, kReadOnlyStepped},
    {kParamPeer, "Peer", 0.0, 256.0, 0.0, kWritableEnum},
    {kParamChannel, "Channel", 0.0, 16.0, 0.0, kWritableEnum},
    {kParamSink, "Sink", 0.0, 1.0, 1.0, kWritableEnum},
    {kParamSource, "Source", 0.0, 1.0, 1.0, kWritableEnum},
    {kParamThru, "Thru", 0.0, 1.0, 1.0, kWritableEnum},
};
constexpr uint32_t kParamCount = sizeof(kParams) / sizeof(kParams[0]);

const char *connection_text(uint32_t status) {
  switch (status) {
  case 0:
    return "disconnected";
  case 1:
    return "connecting";
  case 2:
    return "connected";
  case 3:
    return "error";
  default:
    return "unknown";
  }
}

double param_value_for(const param_values_t &values, clap_id id) {
  switch (id) {
  case kParamStatus:
    return double(values.status);
  case kParamLatency:
    return values.latency_ms;
  case kParamLost:
    return double(values.lost_packets);
  case kParamOutOfOrder:
    return double(values.out_of_order);
  case kParamMidiSent:
    return double(values.midi_sent);
  case kParamJournalPending:
    return double(values.journal_pending);
  case kParamDiscovered:
    return double(values.discovered);
  case kParamTxDropped:
    return double(values.tx_dropped);
  case kParamPeer:
    return double(values.peer_selector);
  default:
    return 0.0;
  }
}

int midi_message_length(uint8_t status) {
  if (status < 0x80) {
    return 0;
  }
  if (status < 0xF0) {
    auto command = status & 0xF0;
    // Program Change and Channel Pressure are 2-byte messages.
    return (command == 0xC0 || command == 0xD0) ? 2 : 3;
  }
  switch (status) {
  case 0xF1:
  case 0xF3:
    return 2;
  case 0xF2:
    return 3;
  case 0xF6:
  case 0xF8:
  case 0xF9:
  case 0xFA:
  case 0xFB:
  case 0xFC:
  case 0xFD:
  case 0xFE:
  case 0xFF:
    return 1;
  default:
    return 0; // SysEx is delivered via CLAP_EVENT_MIDI_SYSEX.
  }
}

std::mutex g_engine_refs_mutex;
int g_engine_refs = 0;

bool acquire_engine() {
  std::lock_guard<std::mutex> lock(g_engine_refs_mutex);
  if (g_engine_refs == 0) {
    if (!engine().start()) {
      return false;
    }
  }
  g_engine_refs++;
  return true;
}

void release_engine() {
  std::lock_guard<std::mutex> lock(g_engine_refs_mutex);
  if (g_engine_refs > 0) {
    g_engine_refs--;
    if (g_engine_refs == 0) {
      engine().stop();
    }
  }
}

bool write_stream(const clap_ostream_t *stream, const std::string &data) {
  size_t offset = 0;
  while (offset < data.size()) {
    auto n = stream->write(stream, data.data() + offset,
                           static_cast<uint64_t>(data.size() - offset));
    if (n <= 0) {
      return false;
    }
    offset += static_cast<size_t>(n);
  }
  return true;
}

bool read_stream(const clap_istream_t *stream, std::string &out) {
  char buffer[512];
  for (;;) {
    auto n = stream->read(stream, buffer, sizeof(buffer));
    if (n < 0) {
      return false;
    }
    if (n == 0) {
      return true;
    }
    out.append(buffer, static_cast<size_t>(n));
    if (out.size() > 64 * 1024) {
      return false;
    }
  }
}

void copy_audio_passthrough(const clap_process_t *process) {
  const uint32_t frames = process->frames_count;
  for (uint32_t i = 0; i < process->audio_outputs_count; i++) {
    const clap_audio_buffer_t &out = process->audio_outputs[i];
    const clap_audio_buffer_t *in =
        i < process->audio_inputs_count ? &process->audio_inputs[i] : nullptr;

    for (uint32_t ch = 0; ch < out.channel_count; ch++) {
      const float *src32 = nullptr;
      const double *src64 = nullptr;
      bool constant32 = false;
      bool constant64 = false;
      if (in) {
        if (in->data32 && ch < in->channel_count && in->data32[ch]) {
          src32 = in->data32[ch];
          constant32 = ch < 64 && ((in->constant_mask >> ch) & 1U) != 0;
        }
        if (in->data64 && ch < in->channel_count && in->data64[ch]) {
          src64 = in->data64[ch];
          constant64 = ch < 64 && ((in->constant_mask >> ch) & 1U) != 0;
        }
      }

      if (out.data32 && out.data32[ch]) {
        float *dst = out.data32[ch];
        if (src32) {
          if (constant32) {
            std::fill_n(dst, frames, src32[0]);
          } else {
            std::copy_n(src32, frames, dst);
          }
        } else if (src64) {
          if (constant64) {
            std::fill_n(dst, frames, static_cast<float>(src64[0]));
          } else {
            for (uint32_t f = 0; f < frames; f++) {
              dst[f] = static_cast<float>(src64[f]);
            }
          }
        } else {
          std::fill_n(dst, frames, 0.0f);
        }
      }

      if (out.data64 && out.data64[ch]) {
        double *dst = out.data64[ch];
        if (src64) {
          if (constant64) {
            std::fill_n(dst, frames, src64[0]);
          } else {
            std::copy_n(src64, frames, dst);
          }
        } else if (src32) {
          if (constant32) {
            std::fill_n(dst, frames, static_cast<double>(src32[0]));
          } else {
            for (uint32_t f = 0; f < frames; f++) {
              dst[f] = static_cast<double>(src32[f]);
            }
          }
        } else {
          std::fill_n(dst, frames, 0.0);
        }
      }
    }
  }
}

class rtpmidid_bridge_plugin_t {
public:
  clap_plugin_t plugin{};
  const clap_host_t *host = nullptr;
  const clap_host_log_t *host_log = nullptr;
  const clap_host_params_t *host_params = nullptr;
  const clap_host_timer_support_t *host_timer = nullptr;
  bool active = false;
  clap_id gui_timer_id = 0;
  bool gui_timer_registered = false;
  gui_t gui;
  std::shared_ptr<session_t> session;
  std::atomic<uint8_t> output_channel{0}; // 0 = as played, 1..16 = forced
  std::atomic<uint8_t> behavior_sink{1};
  std::atomic<uint8_t> behavior_source{1};
  std::atomic<uint8_t> behavior_thru{1};
  std::string target_name;
  std::string target_host;
  std::string target_port;
  uint64_t last_discovered_count = 0;
  std::mutex pending_peer_mutex;
  std::optional<endpoint_t> pending_manual_peer;
  double last_param_values[kParamCount];

  explicit rtpmidid_bridge_plugin_t(const clap_host_t *host_) : host(host_) {
    for (auto &value : last_param_values) {
      value = std::numeric_limits<double>::quiet_NaN();
    }
    plugin.desc = &descriptor();
    plugin.plugin_data = this;
    plugin.init = &cb_init;
    plugin.destroy = &cb_destroy;
    plugin.activate = &cb_activate;
    plugin.deactivate = &cb_deactivate;
    plugin.start_processing = &cb_start_processing;
    plugin.stop_processing = &cb_stop_processing;
    plugin.reset = &cb_reset;
    plugin.process = &cb_process;
    plugin.get_extension = &cb_get_extension;
    plugin.on_main_thread = &cb_on_main_thread;
    gui.set_callbacks(
        [this](const std::string &name, const std::string &host,
               const std::string &port) { connect_to(name, host, port); },
        [this]() { disconnect_peer(); });
    gui.set_channel_callbacks([this]() { return get_output_channel(); },
                              [this](int channel) {
                                set_output_channel(channel);
                                if (host_params && host_params->request_flush) {
                                  host_params->request_flush(host);
                                }
                              });
    gui.set_behavior_callbacks(
        [this](int which) { return get_behavior(which); },
        [this](int which, bool value) {
          set_behavior(which, value);
          if (host_params && host_params->request_flush) {
            host_params->request_flush(host);
          }
        });
    gui.set_snapshot_callback([this]() { return current_snapshot(); });
  }

  snapshot_t current_snapshot() const {
    return session ? session->snapshot() : snapshot_t{};
  }

  param_values_t current_param_values() const {
    return session ? session->param_values() : param_values_t{};
  }

  void send_midi(const uint8_t *data, size_t size) {
    if (session) {
      session->send_midi(data, size);
    }
  }

  bool get_behavior(int which) const {
    switch (which) {
    case 0:
      return behavior_sink.load(std::memory_order_relaxed) != 0;
    case 1:
      return behavior_source.load(std::memory_order_relaxed) != 0;
    case 2:
      return behavior_thru.load(std::memory_order_relaxed) != 0;
    default:
      return false;
    }
  }

  void set_behavior(int which, bool value) {
    std::atomic<uint8_t> *target = nullptr;
    switch (which) {
    case 0:
      target = &behavior_sink;
      break;
    case 1:
      target = &behavior_source;
      break;
    case 2:
      target = &behavior_thru;
      break;
    default:
      return;
    }
    target->store(value ? 1 : 0, std::memory_order_relaxed);
  }

  static int behavior_index_for_param(clap_id id) {
    switch (id) {
    case kParamSink:
      return 0;
    case kParamSource:
      return 1;
    case kParamThru:
      return 2;
    default:
      return -1;
    }
  }

  void remember_param_value(clap_id id, double value) {
    for (uint32_t i = 0; i < kParamCount; i++) {
      if (kParams[i].id == id) {
        last_param_values[i] = value;
        return;
      }
    }
  }

  int get_output_channel() const {
    return int(output_channel.load(std::memory_order_relaxed));
  }

  void set_output_channel(int channel) {
    output_channel.store(static_cast<uint8_t>(std::clamp(channel, 0, 16)),
                         std::memory_order_relaxed);
  }

  int effective_channel(int host_channel) const {
    int selected = get_output_channel();
    if (selected > 0) {
      return selected - 1;
    }
    return (host_channel >= 0 && host_channel <= 15) ? host_channel : -1;
  }

  void connect_to(const std::string &host, const std::string &port) {
    connect_to("", host, port);
  }

  void connect_to(const std::string &name, const std::string &host,
                  const std::string &port) {
    target_name = name;
    target_host = host;
    target_port = port;
    if (!active || !session) {
      return;
    }
    if (!target_name.empty()) {
      session->select_peer_by_name(target_name);
    } else {
      session->select_peer(target_host,
                           target_port.empty() ? "5004" : target_port);
    }
  }

  void disconnect_peer() {
    target_name.clear();
    target_host.clear();
    target_port.clear();
    if (active && session) {
      session->clear_peer();
    }
  }

  void start_gui_timer() {
    if (!host_timer || !host_timer->register_timer || gui_timer_registered) {
      return;
    }
    clap_id id = 0;
    if (host_timer->register_timer(host, 50, &id)) {
      gui_timer_id = id;
      gui_timer_registered = true;
    }
  }

  void stop_gui_timer() {
    if (gui_timer_registered && host_timer && host_timer->unregister_timer) {
      host_timer->unregister_timer(host, gui_timer_id);
    }
    gui_timer_registered = false;
    gui_timer_id = 0;
  }

  static const clap_plugin_descriptor_t &descriptor() {
    static const char *features[] = {
        CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
        CLAP_PLUGIN_FEATURE_NOTE_EFFECT,
        CLAP_PLUGIN_FEATURE_STEREO,
        nullptr,
    };
    static const clap_plugin_descriptor_t desc = []() {
      clap_plugin_descriptor_t d{};
      d.clap_version = CLAP_VERSION;
      d.id = "com.coralbits.rtpmidid-bridge";
      d.name = "rtpmidid bridge";
      d.vendor = "Coralbits";
      d.url = "https://github.com/davidmoreno/rtpmidid";
      d.manual_url = "https://github.com/davidmoreno/rtpmidid";
      d.support_url = "https://github.com/davidmoreno/rtpmidid/issues";
      d.version = RTPMIDID_VERSION;
      d.description =
          "Experimental CLAP MIDI bridge: passes audio through and exchanges "
          "MIDI with an RTP-MIDI peer in both directions.";
      d.features = features;
      return d;
    }();
    return desc;
  }

  static rtpmidid_bridge_plugin_t *get(const clap_plugin_t *plugin) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
    return static_cast<rtpmidid_bridge_plugin_t *>(plugin->plugin_data);
  }

  void log(clap_log_severity severity, const std::string &message) {
    if (host_log && host_log->log) {
      host_log->log(host, severity, message.c_str());
    }
  }

  void load_env_target() {
    const char *env = std::getenv("RTPMIDID_CLAP_PEER");
    if (!env || !*env) {
      return;
    }
    if (auto endpoint = parse_host_port(env)) {
      target_host = endpoint->host;
      target_port = endpoint->port;
    }
  }

  void apply_target_to_engine() {
    if (!active || !session) {
      return;
    }
    if (!target_name.empty()) {
      session->select_peer_by_name(target_name);
    } else if (!target_host.empty()) {
      session->select_peer(target_host,
                           target_port.empty() ? "5004" : target_port);
    } else {
      session->clear_peer();
    }
  }

  void emit_param_changes(const clap_output_events_t *out_events) {
    if (!out_events || !out_events->try_push) {
      return;
    }
    auto values = current_param_values();
    for (uint32_t i = 0; i < kParamCount; i++) {
      const auto &desc = kParams[i];
      double value = 0.0;
      if (desc.id == kParamChannel) {
        value = double(get_output_channel());
      } else if (int behavior = behavior_index_for_param(desc.id);
                 behavior >= 0) {
        value = get_behavior(behavior) ? 1.0 : 0.0;
      } else {
        value = param_value_for(values, desc.id);
      }
      double &last = last_param_values[i];
      if (!std::isnan(last) && last == value) {
        continue;
      }

      const bool writable =
          desc.id == kParamChannel || behavior_index_for_param(desc.id) >= 0;
      const bool gesture = writable && !std::isnan(last) && last != value;
      if (gesture) {
        clap_event_param_gesture_t begin{};
        begin.header.size = sizeof(begin);
        begin.header.time = 0;
        begin.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        begin.header.type = CLAP_EVENT_PARAM_GESTURE_BEGIN;
        begin.param_id = desc.id;
        out_events->try_push(out_events, &begin.header);
      }

      clap_event_param_value_t event{};
      event.header.size = sizeof(event);
      event.header.time = 0;
      event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      event.header.type = CLAP_EVENT_PARAM_VALUE;
      event.header.flags =
          (desc.flags & CLAP_PARAM_IS_READONLY) ? CLAP_EVENT_DONT_RECORD : 0;
      event.param_id = desc.id;
      event.cookie = nullptr;
      event.note_id = -1;
      event.port_index = -1;
      event.channel = -1;
      event.key = -1;
      event.value = value;
      if (out_events->try_push(out_events, &event.header)) {
        last = value;
      }
      if (gesture) {
        clap_event_param_gesture_t end{};
        end.header.size = sizeof(end);
        end.header.time = 0;
        end.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        end.header.type = CLAP_EVENT_PARAM_GESTURE_END;
        end.param_id = desc.id;
        out_events->try_push(out_events, &end.header);
      }
    }
  }

  void handle_note_event(const clap_event_header_t *header) {
    const auto *note =
        reinterpret_cast<const clap_event_note_t *>(header); // NOLINT
    if (note->port_index > 0) {
      return; // only note input port 0 (or wildcard -1)
    }
    if (note->key < 0 || note->key > 127) {
      return;
    }
    int channel = effective_channel(note->channel);
    if (channel < 0) {
      return;
    }
    int velocity = 0;
    if (header->type == CLAP_EVENT_NOTE_ON) {
      velocity = int(std::lround(std::clamp(note->velocity, 0.0, 1.0) * 127.0));
      velocity = std::clamp(velocity, 1, 127);
      uint8_t message[3] = {static_cast<uint8_t>(0x90 | channel),
                            static_cast<uint8_t>(note->key),
                            static_cast<uint8_t>(velocity)};
      send_midi(message, sizeof(message));
    } else if (header->type == CLAP_EVENT_NOTE_OFF ||
               header->type == CLAP_EVENT_NOTE_CHOKE) {
      velocity = int(std::lround(std::clamp(note->velocity, 0.0, 1.0) * 127.0));
      velocity = std::clamp(velocity, 0, 127);
      uint8_t message[3] = {static_cast<uint8_t>(0x80 | channel),
                            static_cast<uint8_t>(note->key),
                            static_cast<uint8_t>(velocity)};
      send_midi(message, sizeof(message));
    }
  }

  void handle_note_expression(const clap_event_header_t *header) {
    const auto *expression =
        reinterpret_cast<const clap_event_note_expression_t *>(
            header); // NOLINT
    if (expression->port_index > 0 ||
        expression->expression_id != CLAP_NOTE_EXPRESSION_PRESSURE ||
        expression->key < 0 || expression->key > 127) {
      return;
    }
    int channel = effective_channel(expression->channel);
    if (channel < 0) {
      return;
    }
    int value =
        int(std::lround(std::clamp(expression->value, 0.0, 1.0) * 127.0));
    value = std::clamp(value, 0, 127);
    uint8_t message[3] = {static_cast<uint8_t>(0xA0 | channel),
                          static_cast<uint8_t>(expression->key),
                          static_cast<uint8_t>(value)};
    send_midi(message, sizeof(message));
  }

  void handle_midi_event(const clap_event_header_t *header) {
    const auto *midi =
        reinterpret_cast<const clap_event_midi_t *>(header); // NOLINT
    if (midi->port_index > 0) {
      return;
    }
    int length = midi_message_length(midi->data[0]);
    if (length <= 0) {
      return;
    }
    uint8_t message[3] = {};
    std::memcpy(message, midi->data, static_cast<size_t>(length));
    if (message[0] >= 0x80 && message[0] < 0xF0) {
      int selected = get_output_channel();
      if (selected > 0) {
        message[0] = static_cast<uint8_t>((message[0] & 0xF0) |
                                          static_cast<uint8_t>(selected - 1));
      }
    }
    send_midi(message, static_cast<size_t>(length));
  }

  void handle_sysex_event(const clap_event_header_t *header) {
    const auto *sysex =
        reinterpret_cast<const clap_event_midi_sysex_t *>(header); // NOLINT
    if (sysex->port_index > 0 || sysex->buffer == nullptr || sysex->size == 0) {
      return;
    }
    send_midi(sysex->buffer, sysex->size);
  }

  void handle_param_event(const clap_event_header_t *header) {
    const auto *event =
        reinterpret_cast<const clap_event_param_value_t *>(header); // NOLINT
    if (int behavior = behavior_index_for_param(event->param_id);
        behavior >= 0) {
      set_behavior(behavior, std::lround(event->value) != 0);
      remember_param_value(event->param_id, get_behavior(behavior) ? 1.0 : 0.0);
      return;
    }
    if (event->param_id == kParamChannel) {
      set_output_channel(int(std::lround(event->value)));
      remember_param_value(event->param_id, double(get_output_channel()));
      return;
    }
    if (event->param_id != kParamPeer) {
      return;
    }
    long selector = std::lround(event->value);
    remember_param_value(event->param_id, double(selector));
    if (selector <= 0) {
      disconnect_peer();
      return;
    }
    if (selector >= 256) {
      // Manual target: text_to_value() stored the parsed host:port and the
      // host is now applying value 256; otherwise it comes from state/env.
      std::optional<endpoint_t> pending;
      {
        std::lock_guard<std::mutex> lock(pending_peer_mutex);
        pending = pending_manual_peer;
        pending_manual_peer.reset();
      }
      if (pending) {
        if (!pending->name.empty()) {
          connect_to(pending->name, "", "");
        } else {
          connect_to("", pending->host, pending->port);
        }
      }
      return;
    }
    auto snap = current_snapshot();
    size_t index = static_cast<size_t>(selector - 1);
    if (index >= snap.discovered.size()) {
      return;
    }
    const auto &endpoint = snap.discovered[index];
    connect_to(endpoint.name, endpoint.address, std::to_string(endpoint.port));
  }

  void emit_received_midi(const clap_output_events_t *out, const uint8_t *data,
                          size_t size) {
    if (!out || !out->try_push || size == 0 || data == nullptr) {
      return;
    }
    if (data[0] >= 0x80 && data[0] < 0xF0) {
      const uint8_t status = data[0];
      const uint8_t command = status & 0xF0;
      const int expected = (command == 0xC0 || command == 0xD0) ? 2 : 3;
      if (size < size_t(expected)) {
        return;
      }
      const int channel = status & 0x0F;
      if (command == 0x80 || command == 0x90) {
        const uint8_t velocity = data[2];
        const bool note_on = command == 0x90 && velocity != 0;
        clap_event_note_t event{};
        event.header.size = sizeof(event);
        event.header.time = 0;
        event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        event.header.type = note_on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
        event.note_id = -1;
        event.port_index = 0;
        event.channel = static_cast<int16_t>(channel);
        event.key = static_cast<int16_t>(data[1]);
        event.velocity = double(velocity) / 127.0;
        out->try_push(out, &event.header);
        return;
      }
      if (command == 0xA0) {
        clap_event_note_expression_t event{};
        event.header.size = sizeof(event);
        event.header.time = 0;
        event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        event.header.type = CLAP_EVENT_NOTE_EXPRESSION;
        event.expression_id = CLAP_NOTE_EXPRESSION_PRESSURE;
        event.note_id = -1;
        event.port_index = 0;
        event.channel = static_cast<int16_t>(channel);
        event.key = static_cast<int16_t>(data[1]);
        event.value = double(data[2]) / 127.0;
        out->try_push(out, &event.header);
        return;
      }
      clap_event_midi_t event{};
      event.header.size = sizeof(event);
      event.header.time = 0;
      event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      event.header.type = CLAP_EVENT_MIDI;
      event.port_index = 0;
      std::memcpy(event.data, data, size_t(expected));
      out->try_push(out, &event.header);
      return;
    }
    if (data[0] == 0xF0 || data[0] == 0xF7) {
      clap_event_midi_sysex_t event{};
      event.header.size = sizeof(event);
      event.header.time = 0;
      event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      event.header.type = CLAP_EVENT_MIDI_SYSEX;
      event.port_index = 0;
      event.buffer = data;
      event.size = static_cast<uint32_t>(size);
      out->try_push(out, &event.header);
      return;
    }
    if (size <= 3) {
      clap_event_midi_t event{};
      event.header.size = sizeof(event);
      event.header.time = 0;
      event.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      event.header.type = CLAP_EVENT_MIDI;
      event.port_index = 0;
      std::memcpy(event.data, data, size);
      out->try_push(out, &event.header);
    }
  }

  void process_received_midi(const clap_output_events_t *out) {
    if (!session) {
      return;
    }
    const bool source = get_behavior(1);
    const uint8_t *data = nullptr;
    size_t size = 0;
    while (session->pop_received_midi(data, size)) {
      if (source) {
        emit_received_midi(out, data, size);
      }
    }
  }

  void echo_input_event(const clap_output_events_t *out,
                        const clap_event_header_t *header) {
    if (!out || !out->try_push) {
      return;
    }
    switch (header->type) {
    case CLAP_EVENT_NOTE_ON:
    case CLAP_EVENT_NOTE_OFF:
    case CLAP_EVENT_NOTE_EXPRESSION:
    case CLAP_EVENT_MIDI:
    case CLAP_EVENT_MIDI_SYSEX:
      out->try_push(out, header);
      break;
    case CLAP_EVENT_NOTE_CHOKE: {
      const auto *note =
          reinterpret_cast<const clap_event_note_t *>(header); // NOLINT
      clap_event_note_t event = *note;
      event.header.type = CLAP_EVENT_NOTE_OFF;
      event.velocity = 0.0;
      out->try_push(out, &event.header);
      break;
    }
    default:
      break;
    }
  }

  void process_events(const clap_process_t *process) {
    const clap_input_events_t *in = process->in_events;
    if (!in || !in->size || !in->get) {
      return;
    }
    const bool sink = get_behavior(0);
    const bool thru = get_behavior(2);
    const uint32_t count = in->size(in);
    for (uint32_t i = 0; i < count; i++) {
      const clap_event_header_t *header = in->get(in, i);
      if (!header || header->space_id != CLAP_CORE_EVENT_SPACE_ID) {
        continue;
      }
      if (thru) {
        echo_input_event(process->out_events, header);
      }
      if (!sink) {
        if (header->type == CLAP_EVENT_PARAM_VALUE) {
          handle_param_event(header);
        }
        continue;
      }
      switch (header->type) {
      case CLAP_EVENT_NOTE_ON:
      case CLAP_EVENT_NOTE_OFF:
      case CLAP_EVENT_NOTE_CHOKE:
        handle_note_event(header);
        break;
      case CLAP_EVENT_NOTE_EXPRESSION:
        handle_note_expression(header);
        break;
      case CLAP_EVENT_MIDI:
        handle_midi_event(header);
        break;
      case CLAP_EVENT_MIDI_SYSEX:
        handle_sysex_event(header);
        break;
      case CLAP_EVENT_PARAM_VALUE:
        handle_param_event(header);
        break;
      default:
        break;
      }
    }
  }

  void maybe_rescan_peer_text() {
    auto values = current_param_values();
    if (values.discovered == last_discovered_count) {
      return;
    }
    last_discovered_count = values.discovered;
    if (host && host->request_callback) {
      host->request_callback(host);
    }
  }

  static bool cb_init(const clap_plugin_t *plugin) {
    auto *self = get(plugin);
    self->host_log = static_cast<const clap_host_log_t *>(
        self->host->get_extension(self->host, CLAP_EXT_LOG));
    self->host_params = static_cast<const clap_host_params_t *>(
        self->host->get_extension(self->host, CLAP_EXT_PARAMS));
    self->host_timer = static_cast<const clap_host_timer_support_t *>(
        self->host->get_extension(self->host, CLAP_EXT_TIMER_SUPPORT));
    const char *level = std::getenv("RTPMIDID_CLAP_LOG_LEVEL");
    if (level && *level) {
      try {
        rtpmidid::logger2.set_log_level(rtpmidid::str_to_log_level(level));
      } catch (...) {
        rtpmidid::logger2.set_log_level(rtpmidid::logger_level_t::WARNING);
      }
    } else {
      rtpmidid::logger2.set_log_level(rtpmidid::logger_level_t::WARNING);
    }
    const char *no_discovery = std::getenv("RTPMIDID_CLAP_NO_DISCOVERY");
    if (no_discovery && *no_discovery && std::strcmp(no_discovery, "0") != 0) {
      engine().set_discovery_enabled(false);
    }
    self->load_env_target();
    return true;
  }

  static void cb_destroy(const clap_plugin_t *plugin) {
    auto *self = get(plugin);
    self->stop_gui_timer();
    self->gui.destroy();
    if (self->session) {
      engine().close_session(self->session);
    }
    if (self->active) {
      release_engine();
      self->active = false;
    }
    delete self;
  }

  static bool cb_activate(const clap_plugin_t *plugin, double sample_rate,
                          uint32_t min_frames_count,
                          uint32_t max_frames_count) {
    [[maybe_unused]] auto *self = get(plugin);
    (void)sample_rate;
    (void)min_frames_count;
    (void)max_frames_count;
    if (self->active) {
      return true;
    }
    if (!acquire_engine()) {
      self->log(CLAP_LOG_ERROR, "RTP-MIDI bridge: could not start engine");
      return false;
    }
    self->session = engine().create_session();
    self->active = true;
    self->apply_target_to_engine();
    self->log(CLAP_LOG_INFO,
              self->target_host.empty()
                  ? "RTP-MIDI bridge active (no peer selected)"
                  : ("RTP-MIDI bridge active: " + self->target_host + ":" +
                     (self->target_port.empty() ? "5004" : self->target_port)));
    return true;
  }

  static void cb_deactivate(const clap_plugin_t *plugin) {
    auto *self = get(plugin);
    if (self->session) {
      engine().close_session(self->session);
    }
    if (self->active) {
      release_engine();
      self->active = false;
    }
  }

  static bool cb_start_processing(const clap_plugin_t *plugin) {
    [[maybe_unused]] auto *self = get(plugin);
    return true;
  }

  static void cb_stop_processing(const clap_plugin_t *plugin) {
    [[maybe_unused]] auto *self = get(plugin);
  }

  static void cb_reset(const clap_plugin_t *plugin) {
    [[maybe_unused]] auto *self = get(plugin);
  }

  static clap_process_status cb_process(const clap_plugin_t *plugin,
                                        const clap_process_t *process) {
    auto *self = get(plugin);
    if (!process) {
      return CLAP_PROCESS_ERROR;
    }
    copy_audio_passthrough(process);
    self->process_received_midi(process->out_events);
    self->emit_param_changes(process->out_events);
    self->process_events(process);
    self->maybe_rescan_peer_text();
    return CLAP_PROCESS_CONTINUE;
  }

  static const void *cb_get_extension(const clap_plugin_t *plugin,
                                      const char *id) {
    [[maybe_unused]] auto *self = get(plugin);
    if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) {
      return &audio_ports_ext();
    }
    if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) {
      return &note_ports_ext();
    }
    if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) {
      return &params_ext();
    }
    if (std::strcmp(id, CLAP_EXT_STATE) == 0) {
      return &state_ext();
    }
    if (std::strcmp(id, CLAP_EXT_GUI) == 0) {
      return &gui_ext();
    }
    if (std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0) {
      return &timer_support_ext();
    }
    return nullptr;
  }

  static void cb_on_main_thread(const clap_plugin_t *plugin) {
    auto *self = get(plugin);
    if (self->host_params && self->host_params->rescan) {
      self->host_params->rescan(self->host, CLAP_PARAM_RESCAN_TEXT |
                                                CLAP_PARAM_RESCAN_VALUES);
    }
  }

  // GUI extension
  static bool gui_is_api_supported(const clap_plugin_t *plugin, const char *api,
                                   bool is_floating) {
    [[maybe_unused]] auto *self = get(plugin);
    return gui_t::is_api_supported(api, is_floating);
  }

  static bool gui_get_preferred_api(const clap_plugin_t *plugin,
                                    const char **api, bool *is_floating) {
    [[maybe_unused]] auto *self = get(plugin);
    if (!api || !is_floating) {
      return false;
    }
    *api = CLAP_WINDOW_API_X11;
    *is_floating = false;
    return true;
  }

  static bool gui_create(const clap_plugin_t *plugin, const char *api,
                         bool is_floating) {
    auto *self = get(plugin);
    return self->gui.create(api, is_floating);
  }

  static void gui_destroy(const clap_plugin_t *plugin) {
    auto *self = get(plugin);
    self->stop_gui_timer();
    self->gui.destroy();
  }

  static bool gui_set_scale(const clap_plugin_t *plugin, double scale) {
    [[maybe_unused]] auto *self = get(plugin);
    (void)scale;
    return false; // X11 uses physical pixels.
  }

  static bool gui_get_size(const clap_plugin_t *plugin, uint32_t *width,
                           uint32_t *height) {
    auto *self = get(plugin);
    if (!width || !height) {
      return false;
    }
    self->gui.get_size(*width, *height);
    return true;
  }

  static bool gui_can_resize(const clap_plugin_t *plugin) {
    [[maybe_unused]] auto *self = get(plugin);
    return gui_t::can_resize();
  }

  static bool gui_get_resize_hints(const clap_plugin_t *plugin,
                                   clap_gui_resize_hints_t *hints) {
    [[maybe_unused]] auto *self = get(plugin);
    if (!hints) {
      return false;
    }
    std::memset(hints, 0, sizeof(*hints));
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically = true;
    hints->preserve_aspect_ratio = false;
    return true;
  }

  static bool gui_adjust_size(const clap_plugin_t *plugin, uint32_t *width,
                              uint32_t *height) {
    [[maybe_unused]] auto *self = get(plugin);
    if (!width || !height) {
      return false;
    }
    return gui_t::adjust_size(*width, *height);
  }

  static bool gui_set_size(const clap_plugin_t *plugin, uint32_t width,
                           uint32_t height) {
    auto *self = get(plugin);
    return self->gui.set_size(width, height);
  }

  static bool gui_set_parent(const clap_plugin_t *plugin,
                             const clap_window_t *window) {
    auto *self = get(plugin);
    if (!window) {
      return self->gui.set_parent(0);
    }
    if (!window->api || std::strcmp(window->api, CLAP_WINDOW_API_X11) != 0) {
      return false;
    }
    return self->gui.set_parent(window->x11);
  }

  static bool gui_set_transient(const clap_plugin_t *plugin,
                                const clap_window_t *window) {
    [[maybe_unused]] auto *self = get(plugin);
    (void)window;
    return false;
  }

  static void gui_suggest_title(const clap_plugin_t *plugin,
                                const char *title) {
    [[maybe_unused]] auto *self = get(plugin);
    (void)title;
  }

  static bool gui_show(const clap_plugin_t *plugin) {
    auto *self = get(plugin);
    bool ok = self->gui.show();
    if (ok) {
      self->start_gui_timer();
    }
    return ok;
  }

  static bool gui_hide(const clap_plugin_t *plugin) {
    auto *self = get(plugin);
    self->stop_gui_timer();
    return self->gui.hide();
  }

  // Timer support extension
  static void timer_on_timer(const clap_plugin_t *plugin, clap_id timer_id) {
    auto *self = get(plugin);
    if (self->gui_timer_registered && timer_id == self->gui_timer_id) {
      self->gui.on_timer();
    }
  }

  // Audio ports
  static uint32_t audio_ports_count(const clap_plugin_t *plugin,
                                    bool is_input) {
    [[maybe_unused]] auto *self = get(plugin);
    (void)is_input;
    return 1;
  }

  static bool audio_ports_get(const clap_plugin_t *plugin, uint32_t index,
                              bool is_input, clap_audio_port_info_t *info) {
    [[maybe_unused]] auto *self = get(plugin);
    if (index != 0 || !info) {
      return false;
    }
    std::memset(info, 0, sizeof(*info));
    info->id = is_input ? 0 : 1;
    std::strncpy(info->name, is_input ? "Input" : "Output", CLAP_NAME_SIZE - 1);
    info->flags = CLAP_AUDIO_PORT_IS_MAIN | CLAP_AUDIO_PORT_SUPPORTS_64BITS;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
  }

  // Note ports
  static uint32_t note_ports_count(const clap_plugin_t *plugin, bool is_input) {
    [[maybe_unused]] auto *self = get(plugin);
    (void)is_input;
    return 1;
  }

  static bool note_ports_get(const clap_plugin_t *plugin, uint32_t index,
                             bool is_input, clap_note_port_info_t *info) {
    [[maybe_unused]] auto *self = get(plugin);
    if (index != 0 || !info) {
      return false;
    }
    std::memset(info, 0, sizeof(*info));
    info->id = is_input ? 0 : 1;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::strncpy(info->name, is_input ? "Notes In" : "Notes Out",
                 CLAP_NAME_SIZE - 1);
    return true;
  }

  // Params
  static uint32_t params_count(const clap_plugin_t *plugin) {
    [[maybe_unused]] auto *self = get(plugin);
    return kParamCount;
  }

  static bool params_get_info(const clap_plugin_t *plugin, uint32_t param_index,
                              clap_param_info_t *info) {
    [[maybe_unused]] auto *self = get(plugin);
    if (param_index >= kParamCount || !info) {
      return false;
    }
    const auto &desc = kParams[param_index];
    std::memset(info, 0, sizeof(*info));
    info->id = desc.id;
    info->flags = desc.flags;
    info->cookie = nullptr;
    std::strncpy(info->name, desc.name, CLAP_NAME_SIZE - 1);
    std::strncpy(info->module, "RTP-MIDI", CLAP_PATH_SIZE - 1);
    info->min_value = desc.min_value;
    info->max_value = desc.max_value;
    info->default_value = desc.default_value;
    return true;
  }

  static bool params_get_value(const clap_plugin_t *plugin, clap_id param_id,
                               double *out_value) {
    auto *self = get(plugin);
    if (!out_value) {
      return false;
    }
    if (param_id == kParamChannel) {
      *out_value = double(self->get_output_channel());
      return true;
    }
    if (int behavior = behavior_index_for_param(param_id); behavior >= 0) {
      *out_value = self->get_behavior(behavior) ? 1.0 : 0.0;
      return true;
    }
    auto values = self->current_param_values();
    for (const auto &desc : kParams) {
      if (desc.id == param_id) {
        *out_value = param_value_for(values, param_id);
        return true;
      }
    }
    return false;
  }

  static bool params_value_to_text(const clap_plugin_t *plugin,
                                   clap_id param_id, double value,
                                   char *out_buffer,
                                   uint32_t out_buffer_capacity) {
    [[maybe_unused]] auto *self = get(plugin);
    if (!out_buffer || out_buffer_capacity == 0) {
      return false;
    }
    switch (param_id) {
    case kParamStatus:
      std::snprintf(out_buffer, out_buffer_capacity, "%s",
                    connection_text(static_cast<uint32_t>(value)));
      return true;
    case kParamLatency:
      std::snprintf(out_buffer, out_buffer_capacity, "%.1f ms", value);
      return true;
    case kParamSink:
    case kParamSource:
    case kParamThru:
      std::snprintf(out_buffer, out_buffer_capacity, "%s",
                    value >= 0.5 ? "On" : "Off");
      return true;
    case kParamChannel: {
      unsigned long channel =
          static_cast<unsigned long>(std::lround(std::clamp(value, 0.0, 16.0)));
      if (channel == 0) {
        std::snprintf(out_buffer, out_buffer_capacity, "As played");
      } else {
        std::snprintf(out_buffer, out_buffer_capacity, "%lu", channel);
      }
      return true;
    }
    case kParamPeer: {
      auto snap = self->current_snapshot();
      unsigned long selector = static_cast<unsigned long>(std::lround(value));
      if (selector == 0) {
        std::snprintf(out_buffer, out_buffer_capacity, "none");
      } else if (selector >= 256) {
        if (!snap.target_name.empty()) {
          std::snprintf(out_buffer, out_buffer_capacity, "\"%s\"",
                        snap.target_name.c_str());
        } else if (snap.has_target) {
          std::snprintf(out_buffer, out_buffer_capacity, "manual %s:%s",
                        snap.target_host.c_str(), snap.target_port.c_str());
        } else {
          std::snprintf(out_buffer, out_buffer_capacity, "manual");
        }
      } else if (selector <= snap.discovered.size()) {
        const auto &endpoint = snap.discovered[selector - 1];
        std::snprintf(out_buffer, out_buffer_capacity, "\"%s\" %s:%d",
                      endpoint.name.c_str(), endpoint.address.c_str(),
                      endpoint.port);
      } else {
        std::snprintf(out_buffer, out_buffer_capacity, "unavailable");
      }
      return true;
    }
    case kParamLost:
    case kParamOutOfOrder:
    case kParamMidiSent:
    case kParamJournalPending:
    case kParamDiscovered:
    case kParamTxDropped:
      std::snprintf(out_buffer, out_buffer_capacity, "%llu",
                    static_cast<unsigned long long>(value));
      return true;
    default:
      return false;
    }
  }

  static bool params_text_to_value(const clap_plugin_t *plugin,
                                   clap_id param_id,
                                   const char *param_value_text,
                                   double *out_value) {
    auto *self = get(plugin);
    if (!param_value_text || !out_value ||
        (param_id != kParamPeer && param_id != kParamChannel &&
         behavior_index_for_param(param_id) < 0)) {
      return false;
    }
    std::string text = param_value_text;
    auto first = text.find_first_not_of(" \t");
    auto last = text.find_last_not_of(" \t");
    text = first == std::string::npos ? std::string()
                                      : text.substr(first, last - first + 1);
    if (behavior_index_for_param(param_id) >= 0) {
      std::string lower = text;
      std::transform(lower.begin(), lower.end(), lower.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (lower == "on" || lower == "true" || lower == "yes" || lower == "1") {
        *out_value = 1.0;
        return true;
      }
      if (lower == "off" || lower == "false" || lower == "no" || lower == "0") {
        *out_value = 0.0;
        return true;
      }
      return false;
    }
    if (param_id == kParamChannel) {
      std::string lower = text;
      std::transform(lower.begin(), lower.end(), lower.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (lower.empty() || lower == "as played" || lower == "as-played" ||
          lower == "none") {
        *out_value = 0.0;
        return true;
      }
      char *end = nullptr;
      unsigned long numeric = std::strtoul(lower.c_str(), &end, 10);
      if (end != lower.c_str() && end && *end == '\0' && numeric <= 16) {
        *out_value = double(numeric);
        return true;
      }
      return false;
    }
    if (text.empty() || text == "none") {
      *out_value = 0.0;
      return true;
    }
    char *end = nullptr;
    unsigned long numeric = std::strtoul(text.c_str(), &end, 10);
    if (end != text.c_str() && end && *end == '\0' && numeric <= 256) {
      *out_value = double(numeric);
      return true;
    }
    std::string candidate = text;
    std::string quoted_name;
    if (candidate.rfind("manual ", 0) == 0) {
      candidate = candidate.substr(7);
    } else if (!candidate.empty() && candidate.front() == '"') {
      const auto close = candidate.find('"', 1);
      if (close == std::string::npos) {
        return false;
      }
      quoted_name = candidate.substr(1, close - 1);
      const auto space = candidate.find_first_not_of(" \t", close + 1);
      candidate =
          space == std::string::npos ? std::string() : candidate.substr(space);
      if (candidate.empty() && !quoted_name.empty()) {
        std::lock_guard<std::mutex> lock(self->pending_peer_mutex);
        self->pending_manual_peer = endpoint_t{quoted_name, "", ""};
        *out_value = 256.0;
        return true;
      }
    }
    auto endpoint = parse_host_port(candidate);
    if (!endpoint) {
      return false;
    }
    // Store the parsed target; the host will apply value 256 via a
    // PARAM_VALUE event, which is where connect_to() happens.
    {
      std::lock_guard<std::mutex> lock(self->pending_peer_mutex);
      self->pending_manual_peer =
          endpoint_t{quoted_name, endpoint->host, endpoint->port};
    }
    *out_value = 256.0;
    return true;
  }

  static void params_flush(const clap_plugin_t *plugin,
                           const clap_input_events_t *in,
                           const clap_output_events_t *out) {
    auto *self = get(plugin);
    if (in && in->size && in->get) {
      const uint32_t count = in->size(in);
      for (uint32_t i = 0; i < count; i++) {
        const clap_event_header_t *header = in->get(in, i);
        if (header && header->space_id == CLAP_CORE_EVENT_SPACE_ID &&
            header->type == CLAP_EVENT_PARAM_VALUE) {
          self->handle_param_event(header);
        }
      }
    }
    self->emit_param_changes(out);
  }

  // State
  static bool state_save(const clap_plugin_t *plugin,
                         const clap_ostream_t *stream) {
    auto *self = get(plugin);
    if (!stream || !stream->write) {
      return false;
    }
    std::string data = "v1\n";
    data += "channel=" + std::to_string(self->get_output_channel()) + "\n";
    data += "sink=" + std::to_string(self->get_behavior(0) ? 1 : 0) + "\n";
    data += "source=" + std::to_string(self->get_behavior(1) ? 1 : 0) + "\n";
    data += "thru=" + std::to_string(self->get_behavior(2) ? 1 : 0) + "\n";
    if (!self->target_name.empty()) {
      data += "name=" + self->target_name + "\n";
    } else if (!self->target_host.empty()) {
      data += "host=" + self->target_host + "\n";
      data += "port=" +
              (self->target_port.empty() ? std::string("5004")
                                         : self->target_port) +
              "\n";
    }
    return write_stream(stream, data);
  }

  static bool state_load(const clap_plugin_t *plugin,
                         const clap_istream_t *stream) {
    auto *self = get(plugin);
    if (!stream || !stream->read) {
      return false;
    }
    std::string data;
    if (!read_stream(stream, data)) {
      return false;
    }
    std::string name;
    std::string host;
    std::string port;
    int channel = 0;
    int sink = 1;
    int source = 1;
    int thru = 1;
    std::string line;
    size_t pos = 0;
    while (pos <= data.size()) {
      auto newline = data.find('\n', pos);
      if (newline == std::string::npos) {
        line = data.substr(pos);
        pos = data.size() + 1;
      } else {
        line = data.substr(pos, newline - pos);
        pos = newline + 1;
      }
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (line.rfind("name=", 0) == 0) {
        name = line.substr(5);
      } else if (line.rfind("host=", 0) == 0) {
        host = line.substr(5);
      } else if (line.rfind("port=", 0) == 0) {
        port = line.substr(5);
      } else if (line.rfind("channel=", 0) == 0) {
        channel = std::atoi(line.substr(8).c_str());
      } else if (line.rfind("sink=", 0) == 0) {
        sink = std::atoi(line.substr(5).c_str());
      } else if (line.rfind("source=", 0) == 0) {
        source = std::atoi(line.substr(7).c_str());
      } else if (line.rfind("thru=", 0) == 0) {
        thru = std::atoi(line.substr(5).c_str());
      }
      if (newline == std::string::npos) {
        break;
      }
    }
    self->set_output_channel(channel);
    self->set_behavior(0, sink != 0);
    self->set_behavior(1, source != 0);
    self->set_behavior(2, thru != 0);
    if (!name.empty()) {
      self->connect_to(name, host, port);
    } else if (!host.empty()) {
      self->connect_to("", host, port.empty() ? "5004" : port);
    } else {
      self->disconnect_peer();
    }
    return true;
  }

  static const clap_plugin_audio_ports_t &audio_ports_ext() {
    static const clap_plugin_audio_ports_t ext = {
        &rtpmidid_bridge_plugin_t::audio_ports_count,
        &rtpmidid_bridge_plugin_t::audio_ports_get,
    };
    return ext;
  }

  static const clap_plugin_note_ports_t &note_ports_ext() {
    static const clap_plugin_note_ports_t ext = {
        &rtpmidid_bridge_plugin_t::note_ports_count,
        &rtpmidid_bridge_plugin_t::note_ports_get,
    };
    return ext;
  }

  static const clap_plugin_params_t &params_ext() {
    static const clap_plugin_params_t ext = {
        &rtpmidid_bridge_plugin_t::params_count,
        &rtpmidid_bridge_plugin_t::params_get_info,
        &rtpmidid_bridge_plugin_t::params_get_value,
        &rtpmidid_bridge_plugin_t::params_value_to_text,
        &rtpmidid_bridge_plugin_t::params_text_to_value,
        &rtpmidid_bridge_plugin_t::params_flush,
    };
    return ext;
  }

  static const clap_plugin_state_t &state_ext() {
    static const clap_plugin_state_t ext = {
        &rtpmidid_bridge_plugin_t::state_save,
        &rtpmidid_bridge_plugin_t::state_load,
    };
    return ext;
  }

  static const clap_plugin_gui_t &gui_ext() {
    static const clap_plugin_gui_t ext = {
        &rtpmidid_bridge_plugin_t::gui_is_api_supported,
        &rtpmidid_bridge_plugin_t::gui_get_preferred_api,
        &rtpmidid_bridge_plugin_t::gui_create,
        &rtpmidid_bridge_plugin_t::gui_destroy,
        &rtpmidid_bridge_plugin_t::gui_set_scale,
        &rtpmidid_bridge_plugin_t::gui_get_size,
        &rtpmidid_bridge_plugin_t::gui_can_resize,
        &rtpmidid_bridge_plugin_t::gui_get_resize_hints,
        &rtpmidid_bridge_plugin_t::gui_adjust_size,
        &rtpmidid_bridge_plugin_t::gui_set_size,
        &rtpmidid_bridge_plugin_t::gui_set_parent,
        &rtpmidid_bridge_plugin_t::gui_set_transient,
        &rtpmidid_bridge_plugin_t::gui_suggest_title,
        &rtpmidid_bridge_plugin_t::gui_show,
        &rtpmidid_bridge_plugin_t::gui_hide,
    };
    return ext;
  }

  static const clap_plugin_timer_support_t &timer_support_ext() {
    static const clap_plugin_timer_support_t ext = {
        &rtpmidid_bridge_plugin_t::timer_on_timer,
    };
    return ext;
  }
};

// ---------------------------------------------------------------------------
// CLAP entry and plugin factory
// ---------------------------------------------------------------------------

uint32_t factory_get_plugin_count(const clap_plugin_factory_t *factory) {
  (void)factory;
  return 1;
}

const clap_plugin_descriptor_t *
factory_get_plugin_descriptor(const clap_plugin_factory_t *factory,
                              uint32_t index) {
  (void)factory;
  if (index != 0) {
    return nullptr;
  }
  return &rtpmidid_bridge_plugin_t::descriptor();
}

const clap_plugin_t *factory_create_plugin(const clap_plugin_factory_t *factory,
                                           const clap_host_t *host,
                                           const char *plugin_id) {
  (void)factory;
  if (!host || !plugin_id ||
      std::strcmp(plugin_id, "com.coralbits.rtpmidid-bridge") != 0) {
    return nullptr;
  }
  auto *plugin = new rtpmidid_bridge_plugin_t(host);
  return &plugin->plugin;
}

const clap_plugin_factory_t &plugin_factory() {
  static const clap_plugin_factory_t factory = {
      &factory_get_plugin_count,
      &factory_get_plugin_descriptor,
      &factory_create_plugin,
  };
  return factory;
}

const void *get_factory(const char *factory_id) {
  if (std::strcmp(factory_id, CLAP_PLUGIN_FACTORY_ID) == 0) {
    return &plugin_factory();
  }
  return nullptr;
}

bool entry_init(const char *plugin_path) {
  (void)plugin_path;
  return true;
}

void entry_deinit() {}

} // namespace
} // namespace rtpmidid::bridge

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION_INIT,
    &rtpmidid::bridge::entry_init,
    &rtpmidid::bridge::entry_deinit,
    &rtpmidid::bridge::get_factory,
};

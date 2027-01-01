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
#include "test_case.hpp"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <poll.h>
#include <thread>
#include <vector>

#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/poller.hpp>
#include <rtpmidid/rtpserver.hpp>

using namespace std::chrono_literals;
using namespace rtpmidid::bridge;

namespace {
template <typename F>
bool wait_until(F &&condition, std::chrono::milliseconds timeout = 2000ms) {
  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(5ms);
  }
  return condition();
}

void test_engine_starts_sends_and_restarts() {
  rtpmidid::logger2.disable();
  engine().set_discovery_enabled(false);
  ASSERT_TRUE(engine().start());
  ASSERT_TRUE(engine().is_running());

  uint8_t note_on[3] = {0x90, 60, 100};
  ASSERT_TRUE(engine().send_midi(note_on, sizeof(note_on)));
  ASSERT_TRUE(wait_until([]() {
    auto snap = engine().snapshot();
    return snap.midi_events_processed >= 1 && snap.tx_no_peer >= 1;
  }));

  // The maximum accepted event is 4 MiB (the librtpmidid SysEx limit).
  std::vector<uint8_t> max_sysex(engine_t::max_midi_event_size, 0x01);
  max_sysex.front() = 0xF0;
  max_sysex.back() = 0xF7;
  ASSERT_TRUE(engine().send_midi(max_sysex.data(), max_sysex.size()));
  ASSERT_TRUE(wait_until([]() {
    auto snap = engine().snapshot();
    return snap.midi_events_processed >= 2 && snap.tx_no_peer >= 2;
  }));

  std::vector<uint8_t> too_long(engine_t::max_midi_event_size + 1, 0x90);
  ASSERT_FALSE(engine().send_midi(too_long.data(), too_long.size()));
  ASSERT_TRUE(wait_until(
      []() { return engine().snapshot().tx_dropped_too_long >= 1; }));

  engine().select_peer("127.0.0.1", "1");
  ASSERT_TRUE(wait_until([]() {
    auto snap = engine().snapshot();
    return snap.has_target && snap.target_host == "127.0.0.1" &&
           snap.target_port == "1";
  }));
  engine().clear_peer();
  ASSERT_TRUE(wait_until([]() { return !engine().snapshot().has_target; }));

  // Multiple sessions in one process are independent (Bitwig can host
  // several plugin instances in a single plugin-host process).
  auto session_a = engine().create_session();
  auto session_b = engine().create_session();
  ASSERT_TRUE(session_a != nullptr && session_b != nullptr);
  session_a->select_peer("127.0.0.1", "5004");
  session_b->select_peer("127.0.0.1", "5005");
  ASSERT_TRUE(wait_until([&]() {
    auto a = session_a->snapshot();
    auto b = session_b->snapshot();
    return a.has_target && b.has_target && a.target_port == "5004" &&
           b.target_port == "5005";
  }));
  session_a->clear_peer();
  ASSERT_TRUE(wait_until([&]() { return !session_a->snapshot().has_target; }));
  ASSERT_TRUE(session_b->snapshot().has_target &&
              session_b->snapshot().target_port == "5005");
  engine().close_session(session_a);
  engine().close_session(session_b);

  engine().stop();
  ASSERT_TRUE(!engine().is_running());

  // The process-wide poller stays open, so the engine can be started again.
  ASSERT_TRUE(engine().start());
  ASSERT_TRUE(engine().is_running());
  engine().stop();
  ASSERT_TRUE(!engine().is_running());
}

void test_parse_host_port() {
  auto endpoint = parse_host_port("192.168.1.4");
  ASSERT_TRUE(endpoint.has_value());
  ASSERT_EQUAL(endpoint->host, std::string("192.168.1.4"));
  ASSERT_EQUAL(endpoint->port, std::string("5004"));

  endpoint = parse_host_port("  example.local:5005 \t");
  ASSERT_TRUE(endpoint.has_value());
  ASSERT_EQUAL(endpoint->host, std::string("example.local"));
  ASSERT_EQUAL(endpoint->port, std::string("5005"));

  endpoint = parse_host_port("[::1]:5006");
  ASSERT_TRUE(endpoint.has_value());
  ASSERT_EQUAL(endpoint->host, std::string("::1"));
  ASSERT_EQUAL(endpoint->port, std::string("5006"));

  endpoint = parse_host_port("[fe80::1]");
  ASSERT_TRUE(endpoint.has_value());
  ASSERT_EQUAL(endpoint->host, std::string("fe80::1"));
  ASSERT_EQUAL(endpoint->port, std::string("5004"));

  ASSERT_FALSE(parse_host_port("").has_value());
  ASSERT_FALSE(parse_host_port("host:0").has_value());
  ASSERT_FALSE(parse_host_port("host:65536").has_value());
  ASSERT_FALSE(parse_host_port("host:not-a-port").has_value());
  ASSERT_FALSE(parse_host_port("::1").has_value());
}

// End-to-end through a real local RTP-MIDI server: note + long SysEx in both
// directions, and NoteOffs for sounding notes when the plugin drops the peer.
void test_engine_roundtrip_teardown_and_sysex() {
  rtpmidid::logger2.disable();
  engine().set_discovery_enabled(false);

  rtpmidid::rtpserver_t server("bridge-test", "0");
  const int server_port = server.port();

  std::mutex received_mutex;
  std::vector<uint8_t> server_received;
  auto server_midi_connection = server.midi_event.connect(
      [&](const rtpmidid::io_bytes_reader &data, rtpmidid::local_time_t) {
        std::lock_guard<std::mutex> lock(received_mutex);
        server_received.insert(server_received.end(), data.start,
                               data.start + data.size());
      });

  std::vector<uint8_t> server_sysex(4096, 0x11);
  server_sysex.front() = 0xF0;
  server_sysex.back() = 0xF7;
  auto server_sysex_ptr = std::make_shared<std::vector<uint8_t>>(server_sysex);
  std::atomic<bool> server_connected{false};
  auto note_timer = std::make_shared<rtpmidid::poller_t::timer_t>();
  auto sysex_timer = std::make_shared<rtpmidid::poller_t::timer_t>();
  auto server_status_connection = server.status_change_event.connect(
      [&](std::shared_ptr<rtpmidid::rtppeer_t> peer,
          rtpmidid::rtppeer_t::status_e status) {
        if (status != rtpmidid::rtppeer_t::status_e::CONNECTED ||
            server_connected.exchange(true)) {
          return;
        }
        *note_timer = rtpmidid::poller.add_timer_event(
            std::chrono::milliseconds(100), [peer]() {
              if (!peer->is_connected()) {
                return;
              }
              uint8_t note_on[3] = {0x90, 60, 100};
              rtpmidid::io_bytes_reader reader(note_on, sizeof(note_on));
              peer->send_midi(reader, rtpmidid::now_local());
            });
        *sysex_timer = rtpmidid::poller.add_timer_event(
            std::chrono::milliseconds(300), [peer, server_sysex_ptr]() {
              if (!peer->is_connected()) {
                return;
              }
              rtpmidid::io_bytes_reader reader(server_sysex_ptr->data(),
                                               server_sysex_ptr->size());
              peer->send_midi(reader, rtpmidid::now_local());
            });
      });

  ASSERT_TRUE(engine().start());
  auto session = engine().create_session();
  ASSERT_TRUE(session != nullptr);
  session->select_peer("127.0.0.1", std::to_string(server_port));
  ASSERT_TRUE(wait_until(
      [&]() {
        return session->snapshot().connection ==
                   snapshot_t::connection_e::connected &&
               server_connected.load();
      },
      5000ms));

  auto wait_for_incoming = [&](const std::vector<uint8_t> &expected) {
    return wait_until(
        [&]() {
          const uint8_t *data = nullptr;
          size_t size = 0;
          while (session->pop_received_midi(data, size)) {
            if (size == expected.size() &&
                std::memcmp(data, expected.data(), size) == 0) {
              return true;
            }
          }
          return false;
        },
        5000ms);
  };

  const std::vector<uint8_t> expected_note_on = {0x90, 60, 100};
  ASSERT_TRUE(wait_for_incoming(expected_note_on));
  ASSERT_TRUE(wait_for_incoming(server_sysex));

  // Plugin -> server: a short note and a long segmented SysEx.
  const std::vector<uint8_t> plugin_note = {0x90, 64, 90};
  ASSERT_TRUE(session->send_midi(plugin_note.data(), plugin_note.size()));
  std::vector<uint8_t> plugin_sysex(4096, 0x22);
  plugin_sysex.front() = 0xF0;
  plugin_sysex.back() = 0xF7;
  ASSERT_TRUE(session->send_midi(plugin_sysex.data(), plugin_sysex.size()));
  ASSERT_TRUE(wait_until(
      [&]() {
        std::lock_guard<std::mutex> lock(received_mutex);
        auto contains = [&](const std::vector<uint8_t> &needle) {
          return std::search(server_received.begin(), server_received.end(),
                             needle.begin(),
                             needle.end()) != server_received.end();
        };
        return contains(plugin_note) && contains(plugin_sysex);
      },
      5000ms));

  // Dropping the peer must silence the note the server was still holding on
  // to on the plugin side (the recovery journal's session_end NoteOff).
  session->clear_peer();
  const std::vector<uint8_t> expected_note_off = {0x80, 60, 0};
  ASSERT_TRUE(wait_until(
      [&]() {
        const uint8_t *data = nullptr;
        size_t size = 0;
        while (session->pop_received_midi(data, size)) {
          if (size == expected_note_off.size() &&
              std::memcmp(data, expected_note_off.data(), size) == 0) {
            return true;
          }
        }
        return false;
      },
      5000ms));

  engine().close_session(session);
  engine().stop();
  ASSERT_FALSE(engine().is_running());
}

// ---------------------------------------------------------------------------
// CLAP DSO test
// ---------------------------------------------------------------------------

void fake_request_restart(const clap_host_t *) {}
void fake_request_process(const clap_host_t *) {}
void fake_request_callback(const clap_host_t *) {}

struct fake_host_t {
  clap_host_t host{};
  clap_host_timer_support_t timer_support{};
  clap_id timer_id = 0;
  bool timer_registered = false;
};

const void *fake_get_extension(const clap_host_t *host, const char *id) {
  auto *self = host && host->host_data
                   ? static_cast<fake_host_t *>(host->host_data)
                   : nullptr;
  if (self && id && std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) == 0) {
    return &self->timer_support;
  }
  return nullptr;
}

bool fake_register_timer(const clap_host_t *host, uint32_t period_ms,
                         clap_id *timer_id) {
  (void)period_ms;
  auto *self = host && host->host_data
                   ? static_cast<fake_host_t *>(host->host_data)
                   : nullptr;
  if (!self || !timer_id) {
    return false;
  }
  self->timer_id = 1;
  self->timer_registered = true;
  *timer_id = self->timer_id;
  return true;
}

bool fake_unregister_timer(const clap_host_t *host, clap_id timer_id) {
  auto *self = host && host->host_data
                   ? static_cast<fake_host_t *>(host->host_data)
                   : nullptr;
  if (!self) {
    return false;
  }
  if (self->timer_id == timer_id) {
    self->timer_registered = false;
  }
  return true;
}

struct input_events_t {
  const clap_event_header_t *events[4]{};
  uint32_t count = 0;
  clap_input_events_t api{};
};

uint32_t input_events_size(const clap_input_events_t *list) {
  return static_cast<input_events_t *>(list->ctx)->count;
}

const clap_event_header_t *input_events_get(const clap_input_events_t *list,
                                            uint32_t index) {
  auto *self = static_cast<input_events_t *>(list->ctx);
  return index < self->count ? self->events[index] : nullptr;
}

struct output_events_t {
  uint32_t pushes = 0;
  uint32_t param_values = 0;
  clap_output_events_t api{};
};

bool output_events_push(const clap_output_events_t *list,
                        const clap_event_header_t *event) {
  auto *self = static_cast<output_events_t *>(list->ctx);
  self->pushes++;
  if (event->type == CLAP_EVENT_PARAM_VALUE) {
    self->param_values++;
  }
  return true;
}

int64_t mem_write(const clap_ostream_t *stream, const void *buffer,
                  uint64_t size) {
  auto *self = static_cast<std::string *>(stream->ctx);
  self->append(static_cast<const char *>(buffer), static_cast<size_t>(size));
  return static_cast<int64_t>(size);
}

int64_t mem_read(const clap_istream_t *stream, void *buffer, uint64_t size) {
  using state_t = std::pair<const std::string *, size_t>;
  auto *state = static_cast<state_t *>(stream->ctx);
  if (state->second >= state->first->size()) {
    return 0;
  }
  size_t available = state->first->size() - state->second;
  size_t n = std::min<size_t>(available, static_cast<size_t>(size));
  std::memcpy(buffer, state->first->data() + state->second, n);
  state->second += n;
  return static_cast<int64_t>(n);
}

void test_clap_plugin_dso(const char *plugin_path) {
  ASSERT_TRUE(plugin_path != nullptr && *plugin_path != '\0');
  const char *interactive_env = std::getenv("RTPMIDID_CLAP_TEST_INTERACTIVE");
  const bool interactive = interactive_env && *interactive_env &&
                           std::strcmp(interactive_env, "0") != 0;
  setenv("RTPMIDID_CLAP_NO_DISCOVERY", "1", 1);
  if (!interactive) {
    setenv("RTPMIDID_CLAP_WINDOW_STATE", "0", 1);
  }
  unsetenv("RTPMIDID_CLAP_PEER");

  void *handle = dlopen(plugin_path, RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    INFO("dlopen failed: {}", dlerror());
  }
  ASSERT_TRUE(handle != nullptr);

  auto *entry =
      static_cast<const clap_plugin_entry_t *>(dlsym(handle, "clap_entry"));
  ASSERT_TRUE(entry != nullptr);
  ASSERT_TRUE(entry->init(plugin_path));

  auto *factory = static_cast<const clap_plugin_factory_t *>(
      entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  ASSERT_TRUE(factory != nullptr);
  ASSERT_EQUAL(factory->get_plugin_count(factory), 1U);

  const auto *desc = factory->get_plugin_descriptor(factory, 0);
  ASSERT_TRUE(desc != nullptr);
  ASSERT_TRUE(std::strcmp(desc->id, "com.coralbits.rtpmidid-bridge") == 0);
  ASSERT_TRUE(std::strcmp(desc->name, "rtpmidid bridge") == 0);

  fake_host_t fake_host;
  fake_host.host.clap_version = CLAP_VERSION;
  fake_host.host.host_data = &fake_host;
  fake_host.host.name = "fake-host";
  fake_host.host.vendor = "test";
  fake_host.host.url = "http://example.invalid";
  fake_host.host.version = "1.0";
  fake_host.host.get_extension = &fake_get_extension;
  fake_host.host.request_restart = &fake_request_restart;
  fake_host.host.request_process = &fake_request_process;
  fake_host.host.request_callback = &fake_request_callback;
  fake_host.timer_support.register_timer = &fake_register_timer;
  fake_host.timer_support.unregister_timer = &fake_unregister_timer;

  const clap_plugin_t *plugin =
      factory->create_plugin(factory, &fake_host.host, desc->id);
  ASSERT_TRUE(plugin != nullptr);
  ASSERT_TRUE(plugin->init(plugin));

  // Audio: stereo passthrough.
  auto *audio = static_cast<const clap_plugin_audio_ports_t *>(
      plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
  ASSERT_TRUE(audio != nullptr);
  ASSERT_EQUAL(audio->count(plugin, true), 1U);
  ASSERT_EQUAL(audio->count(plugin, false), 1U);
  clap_audio_port_info_t audio_info{};
  ASSERT_TRUE(audio->get(plugin, 0, true, &audio_info));
  ASSERT_EQUAL(audio_info.channel_count, 2U);

  // Notes: one input port and one output port.
  auto *notes = static_cast<const clap_plugin_note_ports_t *>(
      plugin->get_extension(plugin, CLAP_EXT_NOTE_PORTS));
  ASSERT_TRUE(notes != nullptr);
  ASSERT_EQUAL(notes->count(plugin, true), 1U);
  ASSERT_EQUAL(notes->count(plugin, false), 1U);
  clap_note_port_info_t note_info{};
  ASSERT_TRUE(notes->get(plugin, 0, true, &note_info));
  ASSERT_TRUE((note_info.supported_dialects & CLAP_NOTE_DIALECT_CLAP) != 0);
  clap_note_port_info_t note_out_info{};
  ASSERT_TRUE(notes->get(plugin, 0, false, &note_out_info));
  ASSERT_TRUE(std::strcmp(note_out_info.name, "Notes Out") == 0);

  // Embedded X11 GUI.
  auto *gui = static_cast<const clap_plugin_gui_t *>(
      plugin->get_extension(plugin, CLAP_EXT_GUI));
  ASSERT_TRUE(gui != nullptr);
  ASSERT_TRUE(gui->is_api_supported(plugin, CLAP_WINDOW_API_X11, false));
  ASSERT_FALSE(gui->is_api_supported(plugin, CLAP_WINDOW_API_X11, true));
  const char *preferred_api = nullptr;
  bool preferred_floating = true;
  ASSERT_TRUE(
      gui->get_preferred_api(plugin, &preferred_api, &preferred_floating));
  ASSERT_TRUE(preferred_api != nullptr &&
              std::strcmp(preferred_api, CLAP_WINDOW_API_X11) == 0);
  ASSERT_FALSE(preferred_floating);
  uint32_t gui_width = 0;
  uint32_t gui_height = 0;
  ASSERT_TRUE(gui->get_size(plugin, &gui_width, &gui_height));
  ASSERT_GT(gui_width, 0U);
  ASSERT_GT(gui_height, 0U);
  ASSERT_TRUE(gui->can_resize(plugin));
  clap_gui_resize_hints_t hints{};
  ASSERT_TRUE(gui->get_resize_hints(plugin, &hints));
  ASSERT_TRUE(hints.can_resize_horizontally);
  ASSERT_TRUE(hints.can_resize_vertically);
  ASSERT_FALSE(hints.preserve_aspect_ratio);
  uint32_t adjusted_width = 1000;
  uint32_t adjusted_height = 600;
  ASSERT_TRUE(gui->adjust_size(plugin, &adjusted_width, &adjusted_height));
  ASSERT_TRUE(adjusted_width <= 1000U);
  ASSERT_TRUE(adjusted_height <= 600U);
  ASSERT_TRUE(adjusted_width >= 360U);
  ASSERT_TRUE(adjusted_height >= 374U);

  // Exercise actual window creation when an X display is available.
  if (Display *x_display = XOpenDisplay(nullptr)) {
    ASSERT_TRUE(gui->create(plugin, CLAP_WINDOW_API_X11, false));
    uint32_t current_width = gui_width;
    uint32_t current_height = gui_height;
    if (interactive) {
      ASSERT_TRUE(gui->get_size(plugin, &current_width, &current_height));
    }
    const uint32_t parent_width = interactive ? current_width : 640;
    const uint32_t parent_height = interactive ? current_height : 480;
    Window parent =
        XCreateSimpleWindow(x_display, DefaultRootWindow(x_display), 0, 0,
                            parent_width, parent_height, 0, 0, 0);
    Atom wm_protocols = None;
    Atom wm_delete = None;
    if (interactive) {
      XStoreName(x_display, parent, "rtpmidid bridge - interactive test");
      wm_protocols = XInternAtom(x_display, "WM_PROTOCOLS", False);
      wm_delete = XInternAtom(x_display, "WM_DELETE_WINDOW", False);
      XSetWMProtocols(x_display, parent, &wm_delete, 1);
      XSelectInput(x_display, parent, StructureNotifyMask);
      XSizeHints size_hints{};
      size_hints.flags = PMinSize | PMaxSize;
      size_hints.min_width = 360;
      size_hints.min_height = 374;
      size_hints.max_width = 2160;
      size_hints.max_height = 2240;
      XSetWMNormalHints(x_display, parent, &size_hints);
      XMapWindow(x_display, parent);
      XFlush(x_display);
    }
    XSync(x_display, False);
    clap_window_t clap_window{};
    clap_window.api = CLAP_WINDOW_API_X11;
    clap_window.x11 = parent;
    ASSERT_TRUE(gui->set_parent(plugin, &clap_window));
    ASSERT_TRUE(gui->show(plugin));
    bool parent_destroyed = false;
    if (interactive) {
      std::fprintf(stderr, "Interactive CLAP GUI: close the window to exit.\n");
      ASSERT_TRUE(plugin->activate(plugin, 48000.0, 1, 512));
      auto *plugin_timer = static_cast<const clap_plugin_timer_support_t *>(
          plugin->get_extension(plugin, CLAP_EXT_TIMER_SUPPORT));
      double auto_close_seconds = 0.0;
      if (const char *seconds =
              std::getenv("RTPMIDID_CLAP_TEST_INTERACTIVE_SECONDS")) {
        auto_close_seconds = std::atof(seconds);
      }
      const auto deadline =
          std::chrono::steady_clock::now() +
          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
              std::chrono::duration<double>(auto_close_seconds));
      bool closed = false;
      while (!closed) {
        while (XPending(x_display) > 0) {
          XEvent event{};
          XNextEvent(x_display, &event);
          if (event.type == ClientMessage &&
              event.xclient.message_type == wm_protocols &&
              Atom(event.xclient.data.l[0]) == wm_delete) {
            closed = true;
          } else if (event.type == DestroyNotify &&
                     event.xdestroywindow.window == parent) {
            parent_destroyed = true;
            closed = true;
          } else if (event.type == ConfigureNotify &&
                     event.xconfigure.window == parent &&
                     event.xconfigure.width > 0 &&
                     event.xconfigure.height > 0) {
            uint32_t width = uint32_t(event.xconfigure.width);
            uint32_t height = uint32_t(event.xconfigure.height);
            if (gui->adjust_size(plugin, &width, &height)) {
              gui->set_size(plugin, width, height);
            }
          }
        }
        if (closed) {
          break;
        }
        if (auto_close_seconds > 0.0 &&
            std::chrono::steady_clock::now() >= deadline) {
          closed = true;
          break;
        }
        if (plugin_timer && plugin_timer->on_timer &&
            fake_host.timer_registered) {
          plugin_timer->on_timer(plugin, fake_host.timer_id);
        }
        struct pollfd pfd{};
        pfd.fd = ConnectionNumber(x_display);
        pfd.events = POLLIN;
        ::poll(&pfd, 1, 25);
      }
      plugin->deactivate(plugin);
    } else {
      ASSERT_TRUE(gui->set_size(plugin, 480, 360));
      uint32_t resized_width = 0;
      uint32_t resized_height = 0;
      ASSERT_TRUE(gui->get_size(plugin, &resized_width, &resized_height));
      ASSERT_EQUAL(resized_width, 480U);
      ASSERT_EQUAL(resized_height, 374U);

      // Bitwig-style resize: the host grows its embed parent window directly
      // and does not call the plugin resize API with the new size. The GUI
      // must mirror the parent's new size onto its child window by watching
      // the parent's ConfigureNotify.
      auto *plugin_timer = static_cast<const clap_plugin_timer_support_t *>(
          plugin->get_extension(plugin, CLAP_EXT_TIMER_SUPPORT));
      ASSERT_TRUE(plugin_timer != nullptr);
      ASSERT_TRUE(plugin_timer->on_timer != nullptr);
      XResizeWindow(x_display, parent, 800, 600);
      XSync(x_display, False);
      bool mirrored = wait_until([&]() {
        plugin_timer->on_timer(plugin, fake_host.timer_id);
        uint32_t w = 0;
        uint32_t h = 0;
        return gui->get_size(plugin, &w, &h) && w == 800U && h == 600U;
      });
      ASSERT_TRUE(mirrored);
      uint32_t mirrored_width = 0;
      uint32_t mirrored_height = 0;
      ASSERT_TRUE(gui->get_size(plugin, &mirrored_width, &mirrored_height));
      ASSERT_EQUAL(mirrored_width, 800U);
      ASSERT_EQUAL(mirrored_height, 600U);

      // Bitwig also echoes the pre-resize size back through set_size() after
      // growing the parent. The parent must win, otherwise the child
      // oscillates between the echoed size and the parent's size.
      ASSERT_TRUE(gui->set_size(plugin, 480, 360));
      uint32_t after_echo_width = 0;
      uint32_t after_echo_height = 0;
      ASSERT_TRUE(gui->get_size(plugin, &after_echo_width, &after_echo_height));
      ASSERT_EQUAL(after_echo_width, 800U);
      ASSERT_EQUAL(after_echo_height, 600U);
    }
    ASSERT_TRUE(gui->hide(plugin));
    ASSERT_TRUE(gui->set_parent(plugin, nullptr));
    gui->destroy(plugin);
    if (!parent_destroyed) {
      XDestroyWindow(x_display, parent);
    }
    XCloseDisplay(x_display);
  }

  // Read-only status parameters for headless hosts.
  auto *params = static_cast<const clap_plugin_params_t *>(
      plugin->get_extension(plugin, CLAP_EXT_PARAMS));
  ASSERT_TRUE(params != nullptr);
  ASSERT_EQUAL(params->count(plugin), 13U);
  clap_param_info_t param_info{};
  ASSERT_TRUE(params->get_info(plugin, 0, &param_info));
  ASSERT_TRUE((param_info.flags & CLAP_PARAM_IS_READONLY) != 0);
  double value = -1.0;
  ASSERT_TRUE(params->get_value(plugin, param_info.id, &value));
  ASSERT_EQUAL(value, 0.0);
  char text[64];
  ASSERT_TRUE(
      params->value_to_text(plugin, param_info.id, 2.0, text, sizeof(text)));
  ASSERT_TRUE(std::strcmp(text, "connected") == 0);

  // Peer selector: writable enum over discovered endpoints.
  clap_param_info_t peer_info{};
  ASSERT_TRUE(params->get_info(plugin, 8, &peer_info));
  ASSERT_TRUE((peer_info.flags & CLAP_PARAM_IS_READONLY) == 0);
  ASSERT_TRUE((peer_info.flags & CLAP_PARAM_IS_ENUM) != 0);
  ASSERT_TRUE(
      params->value_to_text(plugin, peer_info.id, 0.0, text, sizeof(text)));
  ASSERT_TRUE(std::strcmp(text, "none") == 0);
  double peer_value = -1.0;
  ASSERT_TRUE(params->text_to_value(plugin, peer_info.id, "none", &peer_value));
  ASSERT_EQUAL(peer_value, 0.0);

  // Output channel selector: 0 = as played, 1..16 = forced channel.
  clap_param_info_t channel_info{};
  ASSERT_TRUE(params->get_info(plugin, 9, &channel_info));
  ASSERT_TRUE((channel_info.flags & CLAP_PARAM_IS_READONLY) == 0);
  ASSERT_TRUE((channel_info.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0);
  ASSERT_TRUE((channel_info.flags & CLAP_PARAM_IS_ENUM) != 0);
  ASSERT_TRUE(
      params->value_to_text(plugin, channel_info.id, 0.0, text, sizeof(text)));
  ASSERT_TRUE(std::strcmp(text, "As played") == 0);
  ASSERT_TRUE(
      params->value_to_text(plugin, channel_info.id, 7.0, text, sizeof(text)));
  ASSERT_TRUE(std::strcmp(text, "7") == 0);
  double channel_value = -1.0;
  ASSERT_TRUE(
      params->text_to_value(plugin, channel_info.id, "12", &channel_value));
  ASSERT_EQUAL(channel_value, 12.0);
  double as_played = -1.0;
  ASSERT_TRUE(
      params->text_to_value(plugin, channel_info.id, "As played", &as_played));
  ASSERT_EQUAL(as_played, 0.0);

  // Sink / Source / Thru behavior toggles.
  const char *behavior_names[3] = {"Sink", "Source", "Thru"};
  for (uint32_t i = 0; i < 3; i++) {
    clap_param_info_t behavior_info{};
    ASSERT_TRUE(params->get_info(plugin, 10 + i, &behavior_info));
    ASSERT_TRUE(std::strcmp(behavior_info.name, behavior_names[i]) == 0);
    ASSERT_TRUE((behavior_info.flags & CLAP_PARAM_IS_READONLY) == 0);
    ASSERT_TRUE((behavior_info.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0);
    ASSERT_TRUE((behavior_info.flags & CLAP_PARAM_IS_ENUM) != 0);
    ASSERT_EQUAL(behavior_info.default_value, 1.0);
    ASSERT_TRUE(params->value_to_text(plugin, behavior_info.id, 1.0, text,
                                      sizeof(text)));
    ASSERT_TRUE(std::strcmp(text, "On") == 0);
    ASSERT_TRUE(params->value_to_text(plugin, behavior_info.id, 0.0, text,
                                      sizeof(text)));
    ASSERT_TRUE(std::strcmp(text, "Off") == 0);
    double behavior_value = -1.0;
    ASSERT_TRUE(params->text_to_value(plugin, behavior_info.id, "off",
                                      &behavior_value));
    ASSERT_EQUAL(behavior_value, 0.0);
  }

  ASSERT_TRUE(plugin->activate(plugin, 48000.0, 1, 512));

  clap_event_note_t note_on{};
  note_on.header.size = sizeof(note_on);
  note_on.header.time = 0;
  note_on.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
  note_on.header.type = CLAP_EVENT_NOTE_ON;
  note_on.note_id = -1;
  note_on.port_index = 0;
  note_on.channel = 0;
  note_on.key = 60;
  note_on.velocity = 0.8;

  clap_event_note_t note_off = note_on;
  note_off.header.type = CLAP_EVENT_NOTE_OFF;
  note_off.velocity = 0.5;

  clap_event_param_value_t channel_change{};
  channel_change.header.size = sizeof(channel_change);
  channel_change.header.time = 0;
  channel_change.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
  channel_change.header.type = CLAP_EVENT_PARAM_VALUE;
  channel_change.param_id = channel_info.id;
  channel_change.note_id = -1;
  channel_change.port_index = -1;
  channel_change.channel = -1;
  channel_change.key = -1;
  channel_change.value = 9.0;

  input_events_t input;
  input.events[0] = &note_on.header;
  input.events[1] = &note_off.header;
  input.events[2] = &channel_change.header;
  input.count = 3;
  input.api.ctx = &input;
  input.api.size = &input_events_size;
  input.api.get = &input_events_get;

  output_events_t output;
  output.api.ctx = &output;
  output.api.try_push = &output_events_push;

  float in_left[4] = {0.1f, 0.2f, 0.3f, 0.4f};
  float in_right[4] = {-0.1f, -0.2f, -0.3f, -0.4f};
  float out_left[4] = {};
  float out_right[4] = {};
  float *in_channels[2] = {in_left, in_right};
  float *out_channels[2] = {out_left, out_right};
  clap_audio_buffer_t in_buffer{};
  in_buffer.data32 = in_channels;
  in_buffer.channel_count = 2;
  clap_audio_buffer_t out_buffer{};
  out_buffer.data32 = out_channels;
  out_buffer.channel_count = 2;

  clap_process_t process{};
  process.steady_time = 0;
  process.frames_count = 4;
  process.audio_inputs = &in_buffer;
  process.audio_outputs = &out_buffer;
  process.audio_inputs_count = 1;
  process.audio_outputs_count = 1;
  process.in_events = &input.api;
  process.out_events = &output.api;

  ASSERT_TRUE(plugin->process(plugin, &process) == CLAP_PROCESS_CONTINUE);
  for (int i = 0; i < 4; i++) {
    ASSERT_TRUE(out_left[i] == in_left[i]);
    ASSERT_TRUE(out_right[i] == in_right[i]);
  }
  ASSERT_TRUE(output.param_values >= 13);

  // The host can edit the output channel parameter during process().
  double host_channel = 0.0;
  ASSERT_TRUE(params->get_value(plugin, channel_info.id, &host_channel));
  ASSERT_EQUAL(host_channel, 9.0);

  // State persists the output channel and a discovered endpoint by name.
  auto *state = static_cast<const clap_plugin_state_t *>(
      plugin->get_extension(plugin, CLAP_EXT_STATE));
  ASSERT_TRUE(state != nullptr);
  std::string saved;
  clap_ostream_t ostream{};
  ostream.ctx = &saved;
  ostream.write = &mem_write;
  ASSERT_TRUE(state->save(plugin, &ostream));
  ASSERT_TRUE(saved.find("channel=9") != std::string::npos);
  ASSERT_TRUE(saved.find("sink=1") != std::string::npos);
  ASSERT_TRUE(saved.find("source=1") != std::string::npos);
  ASSERT_TRUE(saved.find("thru=1") != std::string::npos);

  const std::string loaded_data = "v1\nchannel=12\nsink=0\nsource=1\nthru=1\n"
                                  "name=JUPITER-Xm MIDI 1\n";
  std::pair<const std::string *, size_t> input_state{&loaded_data, 0};
  clap_istream_t istream{};
  istream.ctx = &input_state;
  istream.read = &mem_read;
  ASSERT_TRUE(state->load(plugin, &istream));
  std::string resaved;
  clap_ostream_t ostream2{};
  ostream2.ctx = &resaved;
  ostream2.write = &mem_write;
  ASSERT_TRUE(state->save(plugin, &ostream2));
  ASSERT_TRUE(resaved.find("channel=12") != std::string::npos);
  ASSERT_TRUE(resaved.find("sink=0") != std::string::npos);
  ASSERT_TRUE(resaved.find("name=JUPITER-Xm MIDI 1") != std::string::npos);

  // With no peer selected, both notes are dropped by the worker; the
  // read-only TX dropped parameter must reflect that.
  bool dropped = wait_until([&]() {
    double dropped_value = 0.0;
    if (!params->get_value(plugin, 8, &dropped_value)) {
      return false;
    }
    return dropped_value >= 2.0;
  });
  ASSERT_TRUE(dropped);

  plugin->deactivate(plugin);
  plugin->destroy(plugin);
  entry->deinit();
  dlclose(handle);
}
} // namespace

int main(int argc, char **argv) {
  test_case_t tests{
      TEST(test_parse_host_port),
      TEST(test_engine_starts_sends_and_restarts),
      TEST(test_engine_roundtrip_teardown_and_sysex),
  };
  const char *plugin_path = std::getenv("RTPMIDID_CLAP_PLUGIN");
  if (plugin_path && *plugin_path) {
    tests.tests.push_back({"test_clap_plugin_dso", [plugin_path]() {
                             test_clap_plugin_dso(plugin_path);
                           }});
  }
  return tests.run(argc, argv) ? 0 : 1;
}

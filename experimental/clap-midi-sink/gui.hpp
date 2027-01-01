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

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "engine.hpp"

namespace rtpmidid::clapsink {

/// Minimal embedded X11 + Cairo GUI for the CLAP MIDI sink.
///
/// It creates a child window inside the host-provided X11 window and draws an
/// endpoint list, a manual peer field and the connection/activity status.
/// All X11 work happens on the host main thread, driven by the CLAP timer
/// extension (the host calls on_timer()).
class gui_t {
public:
  using connect_callback_t =
      std::function<void(const std::string &name, const std::string &host,
                         const std::string &port)>;
  using disconnect_callback_t = std::function<void()>;
  using channel_getter_t = std::function<int()>;
  using channel_setter_t = std::function<void(int)>;
  // Behavior index: 0 = sink, 1 = source, 2 = thru.
  using behavior_getter_t = std::function<bool(int)>;
  using behavior_setter_t = std::function<void(int, bool)>;
  using snapshot_getter_t = std::function<snapshot_t()>;

  gui_t();
  ~gui_t();
  gui_t(const gui_t &) = delete;
  gui_t &operator=(const gui_t &) = delete;

  void set_callbacks(connect_callback_t on_connect,
                     disconnect_callback_t on_disconnect);
  void set_channel_callbacks(channel_getter_t getter, channel_setter_t setter);
  void set_behavior_callbacks(behavior_getter_t getter,
                              behavior_setter_t setter);
  void set_snapshot_callback(snapshot_getter_t getter);

  static bool is_api_supported(const char *api, bool is_floating);
  bool create(const char *api, bool is_floating);
  void destroy();
  bool set_parent(unsigned long x11_parent);

  bool show();
  bool hide();
  bool set_size(uint32_t width, uint32_t height);
  void get_size(uint32_t &width, uint32_t &height) const;
  static bool can_resize() { return true; }
  static bool adjust_size(uint32_t &width, uint32_t &height);
  static void get_resize_aspect(uint32_t &width, uint32_t &height);
  void on_timer();
  bool visible() const;

private:
  struct impl_t;
  std::unique_ptr<impl_t> impl_;
};

} // namespace rtpmidid::clapsink

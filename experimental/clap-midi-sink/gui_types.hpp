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

#include <functional>
#include <string>

#include "engine.hpp"
#include "gui_layout.hpp"

namespace rtpmidid::clapsink {

using connect_callback_t = std::function<void(
    const std::string &name, const std::string &host, const std::string &port)>;
using disconnect_callback_t = std::function<void()>;
using channel_getter_t = std::function<int()>;
using channel_setter_t = std::function<void(int)>;
// Behavior index: 0 = sink, 1 = source, 2 = thru.
using behavior_getter_t = std::function<bool(int)>;
using behavior_setter_t = std::function<void(int, bool)>;
using snapshot_getter_t = std::function<snapshot_t()>;

struct gui_callbacks_t {
  connect_callback_t on_connect;
  disconnect_callback_t on_disconnect;
  channel_getter_t channel_getter;
  channel_setter_t channel_setter;
  behavior_getter_t behavior_getter;
  behavior_setter_t behavior_setter;
  snapshot_getter_t snapshot_getter;
};

inline bool peer_connected(const snapshot_t &snap) {
  return snap.connection == snapshot_t::connection_e::connected;
}

/// Mutable widget state shared by the input controller and the renderer.
struct ui_state_t {
  bool manual_focused = false;
  std::string manual_text;
  std::string manual_error;
  int scroll = 0;
  int mouse_x = 0;
  int mouse_y = 0;
  int visible_rows = 1;
  bool scrollbar_dragging = false;
  double scrollbar_drag_offset = 0.0;
  bool help_visible = false;
  rect_t link_hit_rect;
};

} // namespace rtpmidid::clapsink

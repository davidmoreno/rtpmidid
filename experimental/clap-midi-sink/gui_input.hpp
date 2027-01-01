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

#include <X11/Xlib.h>

#include "gui_types.hpp"

namespace rtpmidid::clapsink {

/// Translates pointer/keyboard events into UI state changes and engine
/// callbacks. It is independent of X11 window lifecycle and rendering.
class gui_input_t {
public:
  gui_input_t(const layout_t &layout, ui_state_t &state,
              const gui_callbacks_t &callbacks);

  void handle_button_press(Display *display, Window window, int x, int y,
                           unsigned int button);
  void handle_mouse_release(Display *display);
  void handle_mouse_move();
  void handle_key_press(const XKeyEvent &event);

  snapshot_t current_snapshot() const;
  int current_channel() const;
  bool behavior_enabled(int index) const;

private:
  void submit_manual();
  void cycle_channel(int delta);
  void change_channel(int channel);
  void set_behavior(int index, bool value);
  bool handle_list_scroll_press(int x, int y);
  bool handle_channel_press(int x, int y);
  bool handle_behavior_press(int x, int y);
  void handle_scrollbar_press(Display *display, Window window, int x, int y);
  bool handle_endpoint_row_press(int x, int y);
  void handle_manual_field_press(Display *display, Window window);

  const layout_t &layout_;
  ui_state_t &state_;
  const gui_callbacks_t &callbacks_;
};

} // namespace rtpmidid::clapsink

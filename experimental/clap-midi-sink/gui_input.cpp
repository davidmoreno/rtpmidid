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

#include "gui_input.hpp"

#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

#include "gui_scroll.hpp"
#include "gui_style.hpp"

namespace rtpmidid::clapsink {
namespace {

bool parse_host_port(const std::string &input, std::string &host,
                     std::string &port) {
  const auto first = input.find_first_not_of(" \t");
  const auto last = input.find_last_not_of(" \t");
  if (first == std::string::npos) {
    return false;
  }
  const std::string value = input.substr(first, last - first + 1);
  const auto colon = value.rfind(':');
  if (colon == std::string::npos) {
    host = value;
    port = "5004";
  } else {
    if (colon == 0 || colon + 1 >= value.size()) {
      return false;
    }
    host = value.substr(0, colon);
    port = value.substr(colon + 1);
  }
  if (host.empty()) {
    return false;
  }
  char *end = nullptr;
  const long port_number = std::strtol(port.c_str(), &end, 10);
  if (!end || *end != '\0' || port_number <= 0 || port_number > 65535) {
    return false;
  }
  return true;
}

void open_url(const char *url) {
  const pid_t pid = ::fork();
  if (pid == 0) {
    const pid_t grandchild = ::fork();
    if (grandchild == 0) {
      ::setsid();
      ::execlp("xdg-open", "xdg-open", url, static_cast<char *>(nullptr));
      ::execlp("gio", "gio", "open", url, static_cast<char *>(nullptr));
      ::_exit(127);
    }
    ::_exit(grandchild < 0 ? 1 : 0);
  }
  if (pid > 0) {
    int status = 0;
    while (::waitpid(pid, &status, 0) == -1 && errno == EINTR) {
    }
  }
}

} // namespace

gui_input_t::gui_input_t(const layout_t &layout, ui_state_t &state,
                         const gui_callbacks_t &callbacks)
    : layout_(layout), state_(state), callbacks_(callbacks) {}

snapshot_t gui_input_t::current_snapshot() const {
  return callbacks_.snapshot_getter ? callbacks_.snapshot_getter()
                                    : snapshot_t{};
}

int gui_input_t::current_channel() const {
  if (!callbacks_.channel_getter) {
    return 0;
  }
  return std::clamp(callbacks_.channel_getter(), 0, 16);
}

bool gui_input_t::behavior_enabled(int index) const {
  if (!callbacks_.behavior_getter) {
    return true;
  }
  return callbacks_.behavior_getter(index);
}

void gui_input_t::change_channel(int channel) {
  if (callbacks_.channel_setter) {
    callbacks_.channel_setter(std::clamp(channel, 0, 16));
  }
}

void gui_input_t::set_behavior(int index, bool value) {
  if (callbacks_.behavior_setter) {
    callbacks_.behavior_setter(index, value);
  }
}

void gui_input_t::cycle_channel(int delta) {
  int channel = (current_channel() + delta) % 17;
  if (channel < 0) {
    channel += 17;
  }
  change_channel(channel);
}

void gui_input_t::submit_manual() {
  std::string host;
  std::string port;
  if (!parse_host_port(state_.manual_text, host, port)) {
    state_.manual_error = "Expected host:port";
    return;
  }
  state_.manual_error.clear();
  state_.manual_focused = false;
  if (callbacks_.on_connect) {
    callbacks_.on_connect("", host, port);
  }
}

void gui_input_t::handle_scrollbar_press(Display *display, Window window, int x,
                                         int y) {
  const snapshot_t snap = current_snapshot();
  state_.visible_rows = layout_.max_visible_rows();
  const size_t count = snap.discovered.size();
  if (scrollbar_max_scroll(count, state_.visible_rows) <= 0) {
    return;
  }
  const scrollbar_geometry_t geometry =
      scrollbar_geometry(layout_, count, state_.visible_rows, state_.scroll);
  if (y >= geometry.thumb_y && y <= geometry.thumb_y + geometry.thumb_height) {
    state_.scrollbar_drag_offset = double(y) - geometry.thumb_y;
  } else {
    state_.scrollbar_drag_offset = geometry.thumb_height / 2.0;
    state_.scroll =
        scroll_from_thumb_top(layout_, count, state_.visible_rows,
                              double(y) - state_.scrollbar_drag_offset);
  }
  state_.scrollbar_dragging = true;
  if (display && window) {
    XGrabPointer(display, window, False,
                 PointerMotionMask | ButtonReleaseMask | ButtonPressMask,
                 GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
  }
}

bool gui_input_t::handle_endpoint_row_press(int x, int y) {
  if (!layout_.endpoint_rows().contains_half_open_y(x, y)) {
    return false;
  }
  const int rows_y = layout_.list_content_y() + 2;
  const int row = (y - rows_y) / layout_t::row_height;
  if (row < 0 || row >= state_.visible_rows) {
    return false;
  }
  const snapshot_t snap = current_snapshot();
  const int index = state_.scroll + row;
  if (index < 0 || size_t(index) >= snap.discovered.size()) {
    return false;
  }
  const auto &endpoint = snap.discovered[size_t(index)];
  state_.manual_error.clear();
  state_.manual_focused = false;
  if (callbacks_.on_connect) {
    callbacks_.on_connect(endpoint.name, endpoint.address,
                          std::to_string(endpoint.port));
  }
  return true;
}

void gui_input_t::handle_manual_field_press(Display *display, Window window) {
  state_.manual_focused = true;
  state_.manual_error.clear();
  if (display && window) {
    XSetInputFocus(display, window, RevertToParent, CurrentTime);
    XFlush(display);
  }
}

bool gui_input_t::handle_list_scroll_press(int x, int y) {
  if (layout_.list_up_button().contains(x, y)) {
    state_.scroll -= std::max(1, state_.visible_rows - 1);
    return true;
  }
  if (layout_.list_down_button().contains(x, y)) {
    state_.scroll += std::max(1, state_.visible_rows - 1);
    return true;
  }
  return false;
}

bool gui_input_t::handle_channel_press(int x, int y) {
  if (layout_.channel_prev_button().contains(x, y)) {
    cycle_channel(-1);
    return true;
  }
  if (layout_.channel_next_button().contains(x, y)) {
    cycle_channel(1);
    return true;
  }
  if (layout_.channel_value_box().contains(x, y)) {
    change_channel(0);
    return true;
  }
  return false;
}

bool gui_input_t::handle_behavior_press(int x, int y) {
  for (int i = 0; i < 3; i++) {
    if (layout_.behavior_hit(i).contains(x, y)) {
      set_behavior(i, !behavior_enabled(i));
      return true;
    }
  }
  return false;
}

void gui_input_t::handle_button_press(Display *display, Window window, int x,
                                      int y, unsigned int button) {
  if (button == Button4 || button == Button5) {
    state_.scroll += (button == Button4) ? -3 : 3;
    return;
  }
  if (button != Button1) {
    return;
  }
  if (layout_.help_button(state_.help_visible).contains(x, y)) {
    state_.help_visible = !state_.help_visible;
    return;
  }
  if (state_.help_visible) {
    return;
  }
  if (state_.link_hit_rect.width > 0.0 && state_.link_hit_rect.contains(x, y)) {
    open_url(kProjectUrl);
    return;
  }
  if (layout_.disconnect_button().contains(x, y)) {
    if (peer_connected(current_snapshot())) {
      state_.manual_error.clear();
      if (callbacks_.on_disconnect) {
        callbacks_.on_disconnect();
      }
    }
    return;
  }
  if (handle_list_scroll_press(x, y) || handle_channel_press(x, y) ||
      handle_behavior_press(x, y)) {
    return;
  }
  if (layout_.scroll_track_hit().contains(x, y)) {
    handle_scrollbar_press(display, window, x, y);
    return;
  }
  if (handle_endpoint_row_press(x, y)) {
    return;
  }
  if (layout_.manual_field().contains(x, y)) {
    handle_manual_field_press(display, window);
    return;
  }
  if (layout_.connect_button().contains(x, y)) {
    submit_manual();
    return;
  }
  state_.manual_focused = false;
}

void gui_input_t::handle_mouse_release(Display *display) {
  if (!state_.scrollbar_dragging) {
    return;
  }
  state_.scrollbar_dragging = false;
  if (display) {
    XUngrabPointer(display, CurrentTime);
  }
}

void gui_input_t::handle_mouse_move() {
  if (!state_.scrollbar_dragging) {
    return;
  }
  const snapshot_t snap = current_snapshot();
  state_.visible_rows = layout_.max_visible_rows();
  state_.scroll = scroll_from_thumb_top(
      layout_, snap.discovered.size(), state_.visible_rows,
      double(state_.mouse_y) - state_.scrollbar_drag_offset);
}

void gui_input_t::handle_key_press(const XKeyEvent &event) {
  if (state_.help_visible) {
    char buffer[8]{};
    KeySym keysym = NoSymbol;
    XLookupString(const_cast<XKeyEvent *>(&event), buffer, sizeof(buffer) - 1,
                  &keysym, nullptr);
    if (keysym == XK_Escape || keysym == XK_Return || keysym == XK_space) {
      state_.help_visible = false;
    }
    return;
  }
  if (!state_.manual_focused) {
    return;
  }
  char buffer[16]{};
  KeySym keysym = NoSymbol;
  const int length = XLookupString(const_cast<XKeyEvent *>(&event), buffer,
                                   sizeof(buffer) - 1, &keysym, nullptr);
  if (keysym == XK_BackSpace) {
    if (!state_.manual_text.empty()) {
      state_.manual_text.pop_back();
      state_.manual_error.clear();
    }
    return;
  }
  if (keysym == XK_Return || keysym == XK_KP_Enter) {
    submit_manual();
    return;
  }
  if (keysym == XK_Escape) {
    state_.manual_focused = false;
    state_.manual_error.clear();
    return;
  }
  if (length > 0 && state_.manual_text.size() < 128) {
    for (int i = 0; i < length; i++) {
      const unsigned char c = static_cast<unsigned char>(buffer[i]);
      if (c >= 32 && c < 127) {
        state_.manual_text.push_back(char(c));
        state_.manual_error.clear();
      }
    }
  }
}

} // namespace rtpmidid::clapsink

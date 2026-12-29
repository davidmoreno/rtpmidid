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

#include "gui.hpp"
#include "engine.hpp"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

#ifndef RTPMIDID_VERSION
#define RTPMIDID_VERSION "unknown"
#endif

namespace rtpmidid::clapsink {
namespace {
constexpr uint32_t kDefaultWidth = 520;
constexpr uint32_t kDefaultHeight = 510;
constexpr uint32_t kMinWidth = 420;
constexpr uint32_t kMinHeight = 430;

constexpr int kMargin = 12;
constexpr int kTitleBaseline = 24;
constexpr int kStatusY = 34;
constexpr int kStatusH = 116;
constexpr int kListHeaderBaseline = 170;
constexpr int kListY = 180;
constexpr int kRowHeight = 20;
constexpr int kBottomAreaH = 118;
constexpr int kManualFieldH = 24;
constexpr int kChannelControlsH = 22;
constexpr int kCheckboxSize = 16;
constexpr const char *kProjectUrl = "https://github.com/davidmoreno/rtpmidid";

void set_color(cairo_t *cr, uint32_t rgb) {
  double r = double((rgb >> 16) & 0xFF) / 255.0;
  double g = double((rgb >> 8) & 0xFF) / 255.0;
  double b = double(rgb & 0xFF) / 255.0;
  cairo_set_source_rgb(cr, r, g, b);
}

void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
                  double radius) {
  if (radius <= 0.0) {
    cairo_rectangle(cr, x, y, w, h);
    return;
  }
  const double pi = 3.14159265358979323846;
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - radius, y + radius, radius, -pi / 2, 0);
  cairo_arc(cr, x + w - radius, y + h - radius, radius, 0, pi / 2);
  cairo_arc(cr, x + radius, y + h - radius, radius, pi / 2, pi);
  cairo_arc(cr, x + radius, y + radius, radius, pi, 3 * pi / 2);
  cairo_close_path(cr);
}

void fill_rounded(cairo_t *cr, double x, double y, double w, double h,
                  double radius, uint32_t color) {
  set_color(cr, color);
  rounded_rect(cr, x, y, w, h, radius);
  cairo_fill(cr);
}

void stroke_rounded(cairo_t *cr, double x, double y, double w, double h,
                    double radius, uint32_t color, double line_width = 1.0) {
  set_color(cr, color);
  cairo_set_line_width(cr, line_width);
  rounded_rect(cr, x, y, w, h, radius);
  cairo_stroke(cr);
}

void draw_text_font(cairo_t *cr, double x, double y, const std::string &text,
                    double size, bool bold, uint32_t color,
                    const char *family) {
  set_color(cr, color);
  cairo_select_font_face(cr, family, CAIRO_FONT_SLANT_NORMAL,
                         bold ? CAIRO_FONT_WEIGHT_BOLD
                              : CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, size);
  cairo_move_to(cr, x, y);
  cairo_show_text(cr, text.c_str());
}

void draw_text(cairo_t *cr, double x, double y, const std::string &text,
               double size = 12.0, bool bold = false,
               uint32_t color = 0xE6E6E6) {
  draw_text_font(cr, x, y, text, size, bold, color, "Sans");
}

void draw_mono_text(cairo_t *cr, double x, double y, const std::string &text,
                    double size, bool bold = false, uint32_t color = 0xE6E6E6) {
  draw_text_font(cr, x, y, text, size, bold, color, "Monospace");
}

double text_width_font(cairo_t *cr, const std::string &text, double size,
                       bool bold, const char *family) {
  cairo_select_font_face(cr, family, CAIRO_FONT_SLANT_NORMAL,
                         bold ? CAIRO_FONT_WEIGHT_BOLD
                              : CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, size);
  cairo_text_extents_t extents{};
  cairo_text_extents(cr, text.c_str(), &extents);
  return extents.x_advance;
}

double text_width(cairo_t *cr, const std::string &text, double size = 12.0,
                  bool bold = false) {
  return text_width_font(cr, text, size, bold, "Sans");
}

std::string truncate_text(cairo_t *cr, const std::string &text, double size,
                          double max_width) {
  if (text_width(cr, text, size) <= max_width) {
    return text;
  }
  std::string shortened = text;
  while (!shortened.empty() &&
         text_width(cr, shortened + "...", size) > max_width) {
    shortened.pop_back();
  }
  return shortened + "...";
}

void draw_button(cairo_t *cr, double x, double y, double w, double h,
                 const std::string &label, uint32_t bg, uint32_t fg,
                 bool hover) {
  fill_rounded(cr, x, y, w, h, 4.0, hover ? 0x3A4A63 : bg);
  double tw = text_width(cr, label, 11.0);
  draw_text(cr, x + (w - tw) / 2.0, y + h - 7.0, label, 11.0, false, fg);
}

std::string age_text(std::chrono::steady_clock::time_point then) {
  if (then.time_since_epoch().count() == 0) {
    return "-";
  }
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - then);
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.1fs", double(ms.count()) / 1000.0);
  return buffer;
}

bool parse_host_port(const std::string &input, std::string &host,
                     std::string &port) {
  auto first = input.find_first_not_of(" \t");
  auto last = input.find_last_not_of(" \t");
  if (first == std::string::npos) {
    return false;
  }
  std::string value = input.substr(first, last - first + 1);
  auto colon = value.rfind(':');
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
  long port_number = std::strtol(port.c_str(), &end, 10);
  if (!end || *end != '\0' || port_number <= 0 || port_number > 65535) {
    return false;
  }
  return true;
}

void open_url(const char *url) {
  pid_t pid = ::fork();
  if (pid == 0) {
    pid_t grandchild = ::fork();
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

uint32_t connection_color(uint32_t status) {
  switch (status) {
  case 2:
    return 0x4CAF50;
  case 1:
    return 0xFFB300;
  case 3:
    return 0xE53935;
  default:
    return 0x9AA0A6;
  }
}
} // namespace

struct gui_t::impl_t {
  Display *display = nullptr;
  Window window = 0;
  cairo_surface_t *surface = nullptr; // X11 window surface
  cairo_t *window_cr = nullptr;       // blit context for the window surface
  cairo_surface_t *back_surface = nullptr; // image back buffer
  cairo_t *cr = nullptr;                   // drawing context on back_surface

  uint32_t width = kDefaultWidth;
  uint32_t height = kDefaultHeight;
  bool created = false;
  bool shown = false;
  bool manual_focused = false;
  std::string manual_text;
  std::string manual_error;
  int scroll = 0;
  int mouse_x = 0;
  int mouse_y = 0;
  int visible_rows = 1;
  double link_x = 0.0;
  double link_y = 0.0;
  double link_w = 0.0;
  double help_button_x = 0.0;
  double help_button_y = 0.0;
  double help_button_size = 20.0;
  bool help_visible = false;

  connect_callback_t on_connect;
  disconnect_callback_t on_disconnect;
  channel_getter_t channel_getter;
  channel_setter_t channel_setter;
  behavior_getter_t behavior_getter;
  behavior_setter_t behavior_setter;
  snapshot_getter_t snapshot_getter;

  // Layout helpers
  int list_height() const {
    return std::max(20, int(height) - kListY - kBottomAreaH);
  }
  int max_visible_rows() const {
    return std::max(1, (list_height() - 8) / kRowHeight);
  }
  int channel_row_y() const { return int(height) - kBottomAreaH; }
  int channel_button_y() const { return channel_row_y() + 4; }
  int channel_prev_x() const { return kMargin + 108; }
  int channel_value_x() const { return channel_prev_x() + 32; }
  int channel_next_x() const { return channel_value_x() + 100; }
  int checkbox_row_y() const { return channel_row_y() + 32; }
  int checkbox_y() const { return checkbox_row_y() + 4; }
  int checkbox_x(int index) const { return kMargin + index * 120; }
  int manual_field_y() const { return int(height) - kMargin - kManualFieldH; }
  int disconnect_x() const { return int(width) - kMargin - 96; }
  int list_up_x() const { return int(width) - kMargin - 84; }
  int list_down_x() const { return int(width) - kMargin - 42; }
  int connect_button_x() const { return int(width) - kMargin - 96; }
  int manual_field_w() const { return connect_button_x() - kMargin - 10; }

  void create_back_buffer() {
    if (cr) {
      cairo_destroy(cr);
      cr = nullptr;
    }
    if (back_surface) {
      cairo_surface_destroy(back_surface);
      back_surface = nullptr;
    }
    back_surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, int(width),
                                              int(height));
    cr = cairo_create(back_surface);
  }

  void clamp_scroll(const snapshot_t &snap) {
    int max_scroll = std::max(0, int(snap.discovered.size()) - visible_rows);
    scroll = std::clamp(scroll, 0, max_scroll);
  }

  snapshot_t current_snapshot() const {
    return snapshot_getter ? snapshot_getter() : snapshot_t{};
  }

  int current_channel() const {
    if (!channel_getter) {
      return 0;
    }
    return std::clamp(channel_getter(), 0, 16);
  }

  void change_channel(int channel) {
    if (channel_setter) {
      channel_setter(std::clamp(channel, 0, 16));
    }
  }

  bool behavior_enabled(int index) const {
    if (!behavior_getter) {
      return true;
    }
    return behavior_getter(index);
  }

  void set_behavior(int index, bool value) {
    if (behavior_setter) {
      behavior_setter(index, value);
    }
  }

  void cycle_channel(int delta) {
    int channel = (current_channel() + delta) % 17;
    if (channel < 0) {
      channel += 17;
    }
    change_channel(channel);
  }

  void submit_manual() {
    std::string host;
    std::string port;
    if (!parse_host_port(manual_text, host, port)) {
      manual_error = "Expected host:port";
      return;
    }
    manual_error.clear();
    manual_focused = false;
    if (on_connect) {
      on_connect("", host, port);
    }
  }

  void handle_button_press(int x, int y, unsigned int button) {
    if (button == Button4 || button == Button5) {
      scroll += (button == Button4) ? -3 : 3;
      return;
    }
    if (button != Button1) {
      return;
    }

    // Help button in the title bar.
    if (x >= help_button_x && x <= help_button_x + help_button_size &&
        y >= help_button_y && y <= help_button_y + help_button_size) {
      help_visible = !help_visible;
      return;
    }
    if (help_visible) {
      return;
    }

    // GitHub project link in the status panel.
    if (link_w > 0.0 && x >= link_x - 4.0 && x <= link_x + link_w + 4.0 &&
        y >= link_y - 12.0 && y <= link_y + 4.0) {
      open_url(kProjectUrl);
      return;
    }

    // Disconnect button in the status panel.
    if (x >= disconnect_x() && x <= int(width) - kMargin && y >= 42 &&
        y <= 66) {
      manual_error.clear();
      if (on_disconnect) {
        on_disconnect();
      }
      return;
    }

    // List scroll buttons.
    if (y >= kListHeaderBaseline - 19 && y <= kListHeaderBaseline + 1) {
      if (x >= list_up_x() && x <= list_up_x() + 38) {
        scroll -= std::max(1, visible_rows - 1);
        return;
      }
      if (x >= list_down_x() && x <= list_down_x() + 38) {
        scroll += std::max(1, visible_rows - 1);
        return;
      }
    }

    // Output channel controls.
    const int channel_y = channel_button_y();
    if (y >= channel_y && y <= channel_y + kChannelControlsH) {
      if (x >= channel_prev_x() && x <= channel_prev_x() + 28) {
        cycle_channel(-1);
        return;
      }
      if (x >= channel_next_x() && x <= channel_next_x() + 28) {
        cycle_channel(1);
        return;
      }
      if (x >= channel_value_x() && x <= channel_value_x() + 96) {
        change_channel(0);
        return;
      }
    }

    // Behavior checkboxes.
    const int checkbox_top = checkbox_y();
    if (y >= checkbox_top && y <= checkbox_top + kCheckboxSize) {
      for (int i = 0; i < 3; i++) {
        const int bx = checkbox_x(i);
        if (x >= bx && x <= bx + 96) {
          set_behavior(i, !behavior_enabled(i));
          return;
        }
      }
    }

    // Endpoint rows.
    if (y >= kListY + 4 && y < kListY + list_height() - 4 && x >= kMargin &&
        x <= int(width) - kMargin) {
      int row = (y - (kListY + 4)) / kRowHeight;
      if (row >= 0 && row < visible_rows) {
        auto snap = current_snapshot();
        int index = scroll + row;
        if (index >= 0 && size_t(index) < snap.discovered.size()) {
          const auto &endpoint = snap.discovered[size_t(index)];
          manual_error.clear();
          manual_focused = false;
          if (on_connect) {
            on_connect(endpoint.name, endpoint.address,
                       std::to_string(endpoint.port));
          }
          return;
        }
      }
    }

    // Manual field and connect button.
    int field_y = manual_field_y();
    if (x >= kMargin && x <= kMargin + manual_field_w() && y >= field_y &&
        y <= field_y + kManualFieldH) {
      manual_focused = true;
      manual_error.clear();
      if (display && window) {
        XSetInputFocus(display, window, RevertToParent, CurrentTime);
        XFlush(display);
      }
      return;
    }
    if (x >= connect_button_x() && x <= int(width) - kMargin && y >= field_y &&
        y <= field_y + kManualFieldH) {
      submit_manual();
      return;
    }
    manual_focused = false;
  }

  void handle_key_press(const XKeyEvent &event) {
    if (help_visible) {
      char buffer[8]{};
      KeySym keysym = NoSymbol;
      XLookupString(const_cast<XKeyEvent *>(&event), buffer, sizeof(buffer) - 1,
                    &keysym, nullptr);
      if (keysym == XK_Escape || keysym == XK_Return || keysym == XK_space) {
        help_visible = false;
      }
      return;
    }
    if (!manual_focused) {
      return;
    }
    char buffer[16]{};
    KeySym keysym = NoSymbol;
    int length = XLookupString(const_cast<XKeyEvent *>(&event), buffer,
                               sizeof(buffer) - 1, &keysym, nullptr);
    if (keysym == XK_BackSpace) {
      if (!manual_text.empty()) {
        manual_text.pop_back();
        manual_error.clear();
      }
      return;
    }
    if (keysym == XK_Return || keysym == XK_KP_Enter) {
      submit_manual();
      return;
    }
    if (keysym == XK_Escape) {
      manual_focused = false;
      manual_error.clear();
      return;
    }
    if (length > 0 && manual_text.size() < 128) {
      for (int i = 0; i < length; i++) {
        unsigned char c = static_cast<unsigned char>(buffer[i]);
        if (c >= 32 && c < 127) {
          manual_text.push_back(char(c));
          manual_error.clear();
        }
      }
    }
  }

  void handle_event(const XEvent &event) {
    switch (event.type) {
    case ConfigureNotify:
      if (event.xconfigure.width > 0 && event.xconfigure.height > 0 &&
          (uint32_t(event.xconfigure.width) != width ||
           uint32_t(event.xconfigure.height) != height)) {
        width = uint32_t(event.xconfigure.width);
        height = uint32_t(event.xconfigure.height);
        if (surface) {
          cairo_xlib_surface_set_size(surface, int(width), int(height));
        }
        create_back_buffer();
      }
      break;
    case ButtonPress:
      mouse_x = event.xbutton.x;
      mouse_y = event.xbutton.y;
      handle_button_press(mouse_x, mouse_y, event.xbutton.button);
      draw();
      break;
    case MotionNotify:
      mouse_x = event.xmotion.x;
      mouse_y = event.xmotion.y;
      break;
    case KeyPress:
      handle_key_press(event.xkey);
      draw();
      break;
    case Expose:
      draw();
      break;
    default:
      break;
    }
  }

  void draw() {
    if (!cr || !display) {
      return;
    }
    auto snap = current_snapshot();
    visible_rows = max_visible_rows();
    clamp_scroll(snap);

    const double w = double(width);
    const double h = double(height);

    // Background.
    set_color(cr, 0x1E1E24);
    cairo_paint(cr);

    // Title, version and connection pill.
    draw_text(cr, kMargin, kTitleBaseline, "rtpmidid sink", 16.0, true,
              0xF0F0F0);
    const double title_w = text_width(cr, "rtpmidid sink", 16.0, true);
    draw_text(cr, kMargin + title_w + 8.0, kTitleBaseline,
              std::string("v") + RTPMIDID_VERSION, 10.0, false, 0x9AA0A6);
    const std::string status_text = snap.connection_string();
    uint32_t status_color =
        connection_color(static_cast<uint32_t>(snap.connection));
    double pill_w = text_width(cr, status_text, 11.0, true) + 18.0;
    double pill_x = w - kMargin - pill_w;
    fill_rounded(cr, pill_x, kTitleBaseline - 15.0, pill_w, 20.0, 10.0,
                 status_color);
    draw_text(cr, pill_x + 9.0, kTitleBaseline, status_text, 11.0, true,
              0x101014);

    // Help button.
    help_button_size = 20.0;
    help_button_x = pill_x - help_button_size - 8.0;
    help_button_y = kTitleBaseline - 15.0;
    const bool help_hover = mouse_x >= help_button_x &&
                            mouse_x <= help_button_x + help_button_size &&
                            mouse_y >= help_button_y &&
                            mouse_y <= help_button_y + help_button_size;
    fill_rounded(cr, help_button_x, help_button_y, help_button_size,
                 help_button_size, 10.0,
                 help_visible ? 0x4C9AFF : (help_hover ? 0x3A4A63 : 0x2A2A33));
    const double q_w = text_width(cr, "?", 12.0, true);
    draw_text(cr, help_button_x + (help_button_size - q_w) / 2.0,
              help_button_y + 14.0, "?", 12.0, true, 0xF0F0F0);

    // Status panel.
    fill_rounded(cr, kMargin, kStatusY, w - 2 * kMargin, kStatusH, 6.0,
                 0x2A2A33);
    stroke_rounded(cr, kMargin, kStatusY, w - 2 * kMargin, kStatusH, 6.0,
                   0x3A3A45);

    const double left = kMargin + 12.0;
    double line_y = kStatusY + 22.0;
    const uint32_t muted = 0x9AA0A6;
    const uint32_t text_color = 0xE6E6E6;

    std::string target = "(none)";
    if (snap.has_target) {
      if (!snap.target_name.empty()) {
        target = "\"" + snap.target_name + "\"";
        if (!snap.target_host.empty()) {
          target += " (" + snap.target_host + ":" + snap.target_port + ")";
        } else {
          target += " (waiting for discovery)";
        }
      } else if (!snap.target_host.empty()) {
        target = snap.target_host + ":" + snap.target_port;
      } else {
        target = "(resolving)";
      }
    }
    draw_text(cr, left, line_y, "Target:", 11.0, false, muted);
    draw_text(cr, left + 90.0, line_y, target, 11.0, false, text_color);
    line_y += 18.0;
    char latency[128];
    std::snprintf(latency, sizeof(latency), "%.1f ms (avg %.1f, sd %.1f)",
                  snap.latency_ms, snap.latency_avg_ms, snap.latency_stddev_ms);
    draw_text(cr, left, line_y, "Latency:", 11.0, false, muted);
    draw_text(cr, left + 90.0, line_y, latency, 11.0, false, text_color);
    line_y += 18.0;
    char losses[160];
    std::snprintf(losses, sizeof(losses),
                  "%u lost, %u out of order, repaired %u/%u", snap.lost_packets,
                  snap.out_of_order, snap.notes_repaired_on,
                  snap.notes_repaired_off);
    draw_text(cr, left, line_y, "Stream:", 11.0, false, muted);
    draw_text(cr, left + 90.0, line_y, losses, 11.0, false, text_color);
    line_y += 18.0;
    char counts[200];
    std::snprintf(counts, sizeof(counts),
                  "%llu sent, %llu recv, %llu drop, jrnl %zu, guards %llu",
                  static_cast<unsigned long long>(snap.midi_sent),
                  static_cast<unsigned long long>(snap.rx_midi_events),
                  static_cast<unsigned long long>(
                      snap.tx_dropped_queue_full + snap.tx_dropped_too_long +
                      snap.tx_dropped_not_running + snap.tx_no_peer),
                  snap.journal_pending,
                  static_cast<unsigned long long>(snap.guard_packets));
    draw_text(cr, left, line_y, "MIDI:", 11.0, false, muted);
    draw_text(cr, left + 90.0, line_y, counts, 11.0, false, text_color);
    line_y += 18.0;
    const bool tx_active =
        snap.last_midi_sent.time_since_epoch().count() != 0 &&
        std::chrono::steady_clock::now() - snap.last_midi_sent <
            std::chrono::milliseconds(500);
    const bool rx_active =
        snap.last_incoming_activity.time_since_epoch().count() != 0 &&
        std::chrono::steady_clock::now() - snap.last_incoming_activity <
            std::chrono::milliseconds(500);
    set_color(cr, tx_active ? 0x4CAF50 : 0x555560);
    cairo_arc(cr, left + 4.0, line_y - 4.0, 4.0, 0.0, 2 * 3.141592653589793);
    cairo_fill(cr);
    draw_text(cr, left + 14.0, line_y, "TX " + age_text(snap.last_midi_sent),
              11.0, false, muted);
    set_color(cr, rx_active ? 0x4CAF50 : 0x555560);
    cairo_arc(cr, left + 112.0, line_y - 4.0, 4.0, 0.0, 2 * 3.141592653589793);
    cairo_fill(cr);
    draw_text(cr, left + 122.0, line_y,
              "RX " + age_text(snap.last_incoming_activity), 11.0, false,
              muted);

    // GitHub project link.
    const double url_w = text_width(cr, kProjectUrl, 10.0);
    link_x = w - kMargin - 12.0 - url_w;
    link_y = kStatusY + kStatusH - 8.0;
    link_w = url_w;
    const bool link_hover = mouse_x >= link_x - 4.0 &&
                            mouse_x <= link_x + link_w + 4.0 &&
                            mouse_y >= link_y - 12.0 && mouse_y <= link_y + 4.0;
    draw_text(cr, link_x, link_y, kProjectUrl, 10.0, false,
              link_hover ? 0x8AB4F8 : 0x4C9AFF);
    if (link_hover) {
      set_color(cr, 0x8AB4F8);
      cairo_set_line_width(cr, 1.0);
      cairo_move_to(cr, link_x, link_y + 2.0);
      cairo_line_to(cr, link_x + link_w, link_y + 2.0);
      cairo_stroke(cr);
    }
    if (!snap.error.empty()) {
      const double max_error_w = std::max(40.0, link_x - left - 10.0);
      const std::string error_text =
          truncate_text(cr, snap.error, 10.0, max_error_w);
      draw_text(cr, left, link_y, error_text, 10.0, false,
                snap.connection == snapshot_t::connection_e::error ? 0xE57373
                                                                   : 0xFFB300);
    }

    const bool disconnect_hover = mouse_x >= disconnect_x() &&
                                  mouse_x <= int(width) - kMargin &&
                                  mouse_y >= 42 && mouse_y <= 66;
    draw_button(cr, disconnect_x(), 42.0, 96.0, 24.0, "Disconnect", 0x394150,
                0xF0F0F0, disconnect_hover);

    // Endpoint list heading.
    draw_text(cr, kMargin, kListHeaderBaseline,
              "RTP-MIDI endpoints (" + std::to_string(snap.discovered.size()) +
                  ")",
              12.0, true, 0xF0F0F0);
    const bool up_hover = mouse_x >= list_up_x() &&
                          mouse_x <= list_up_x() + 38 &&
                          mouse_y >= kListHeaderBaseline - 19 &&
                          mouse_y <= kListHeaderBaseline + 1;
    const bool down_hover = mouse_x >= list_down_x() &&
                            mouse_x <= list_down_x() + 38 &&
                            mouse_y >= kListHeaderBaseline - 19 &&
                            mouse_y <= kListHeaderBaseline + 1;
    draw_button(cr, list_up_x(), kListHeaderBaseline - 19.0, 38.0, 20.0, "Up",
                0x394150, 0xE6E6E6, up_hover);
    draw_button(cr, list_down_x(), kListHeaderBaseline - 19.0, 38.0, 20.0,
                "Down", 0x394150, 0xE6E6E6, down_hover);

    // Endpoint list.
    const double list_x = kMargin;
    const double list_w = w - 2 * kMargin;
    const double list_h = list_height();
    fill_rounded(cr, list_x, kListY, list_w, list_h, 6.0, 0x24242C);
    stroke_rounded(cr, list_x, kListY, list_w, list_h, 6.0, 0x3A3A45);

    cairo_save(cr);
    rounded_rect(cr, list_x, kListY, list_w, list_h, 6.0);
    cairo_clip(cr);
    if (snap.discovered.empty()) {
      if (!snap.discovery_active) {
        draw_text(cr, list_x + 12.0, kListY + 26.0,
                  "mDNS discovery disabled. Enter a manual peer below.", 12.0,
                  false, muted);
      } else if (!snap.discovery_ready) {
        const std::string command =
            "flatpak override --user --system-talk-name=org.freedesktop.Avahi "
            "com.bitwig.BitwigStudio";
        const double wx = list_x + 8.0;
        const double wy = kListY + 8.0;
        const double ww = list_w - 16.0;
        const double wh = list_h - 16.0;
        fill_rounded(cr, wx, wy, ww, wh, 5.0, 0x332B18);
        stroke_rounded(cr, wx, wy, ww, wh, 5.0, 0xB07A1A);
        double ty = wy + 20.0;
        draw_text(cr, wx + 12.0, ty,
                  "mDNS discovery unavailable (Flatpak sandbox)", 12.0, true,
                  0xFFB300);
        ty += 18.0;
        draw_text(cr, wx + 12.0, ty,
                  "Bitwig's Flatpak sandbox has no access to the system D-Bus.",
                  11.0, false, text_color);
        ty += 15.0;
        draw_text(cr, wx + 12.0, ty,
                  "Avahi uses the system D-Bus to discover RTP-MIDI endpoints,",
                  11.0, false, text_color);
        ty += 15.0;
        draw_text(cr, wx + 12.0, ty,
                  "so discovery cannot work until the permission is granted.",
                  11.0, false, text_color);
        ty += 19.0;
        draw_text(cr, wx + 12.0, ty,
                  "Run this on the host, then restart Bitwig:", 11.0, true,
                  text_color);
        ty += 16.0;
        double command_size = 9.5;
        const double max_command_w = ww - 24.0;
        while (command_size > 6.0 &&
               text_width_font(cr, command, command_size, false, "Monospace") >
                   max_command_w) {
          command_size -= 0.5;
        }
        fill_rounded(cr, wx + 10.0, ty - 2.0, ww - 20.0, 20.0, 3.0, 0x1B1B22);
        draw_mono_text(cr, wx + 15.0, ty + 12.0, command, command_size, false,
                       0xFFE08A);
        ty += 31.0;
        draw_text(
            cr, wx + 12.0, ty,
            "It lets Bitwig talk to org.freedesktop.Avahi on the system bus.",
            11.0, false, text_color);
        ty += 15.0;
        draw_text(cr, wx + 12.0, ty,
                  "Manual host:port entry below still works without it.", 11.0,
                  false, muted);
      } else {
        draw_text(cr, list_x + 12.0, kListY + 26.0,
                  "No endpoints discovered yet. Enter a manual peer below.",
                  12.0, false, muted);
      }
    }
    for (int row = 0; row < visible_rows; row++) {
      int index = scroll + row;
      if (index < 0 || size_t(index) >= snap.discovered.size()) {
        break;
      }
      const auto &endpoint = snap.discovered[size_t(index)];
      const double row_y = double(kListY + 4 + row * kRowHeight);
      const bool is_target = snap.has_target &&
                             endpoint.address == snap.target_host &&
                             std::to_string(endpoint.port) == snap.target_port;
      const bool hover = mouse_x >= list_x && mouse_x <= list_x + list_w &&
                         mouse_y >= row_y && mouse_y < row_y + kRowHeight;
      if (is_target) {
        fill_rounded(cr, list_x + 4.0, row_y + 1.0, list_w - 8.0,
                     kRowHeight - 2.0, 3.0, 0x2E4A6E);
      } else if (hover) {
        fill_rounded(cr, list_x + 4.0, row_y + 1.0, list_w - 8.0,
                     kRowHeight - 2.0, 3.0, 0x30303A);
      }
      draw_text(cr, list_x + 10.0, row_y + 14.0, endpoint.name, 12.0, false,
                is_target ? 0xFFFFFF : text_color);
      const std::string address =
          endpoint.address + ":" + std::to_string(endpoint.port);
      const double address_w = text_width(cr, address, 10.0);
      draw_text(cr, list_x + list_w - address_w - 10.0, row_y + 14.0, address,
                10.0, false, is_target ? 0xD0E0FF : muted);
    }
    cairo_restore(cr);

    // Output channel selector.
    const int channel_y = channel_button_y();
    const int channel = current_channel();
    draw_text(cr, kMargin, channel_y + 16.0, "Output channel:", 11.0, false,
              muted);
    const bool prev_hover =
        mouse_x >= channel_prev_x() && mouse_x <= channel_prev_x() + 28 &&
        mouse_y >= channel_y && mouse_y <= channel_y + kChannelControlsH;
    const bool next_hover =
        mouse_x >= channel_next_x() && mouse_x <= channel_next_x() + 28 &&
        mouse_y >= channel_y && mouse_y <= channel_y + kChannelControlsH;
    const bool value_hover =
        mouse_x >= channel_value_x() && mouse_x <= channel_value_x() + 96 &&
        mouse_y >= channel_y && mouse_y <= channel_y + kChannelControlsH;
    draw_button(cr, channel_prev_x(), channel_y, 28.0, kChannelControlsH, "<",
                0x394150, 0xE6E6E6, prev_hover);
    fill_rounded(cr, channel_value_x(), channel_y, 96.0, kChannelControlsH, 4.0,
                 value_hover ? 0x30303A : 0x24242C);
    stroke_rounded(cr, channel_value_x(), channel_y, 96.0, kChannelControlsH,
                   4.0, 0x3A3A45);
    const std::string channel_text =
        channel == 0 ? "As played" : ("Channel " + std::to_string(channel));
    const double channel_text_w = text_width(cr, channel_text, 11.0);
    draw_text(cr, channel_value_x() + (96.0 - channel_text_w) / 2.0,
              channel_y + 16.0, channel_text, 11.0, false, text_color);
    draw_button(cr, channel_next_x(), channel_y, 28.0, kChannelControlsH, ">",
                0x394150, 0xE6E6E6, next_hover);

    // Behavior checkboxes: Sink, Source, Thru.
    const char *behavior_labels[3] = {"Sink", "Source", "Thru"};
    const int checkbox_top = checkbox_y();
    for (int i = 0; i < 3; i++) {
      const int bx = checkbox_x(i);
      const bool on = behavior_enabled(i);
      const bool hover = mouse_x >= bx && mouse_x <= bx + 96 &&
                         mouse_y >= checkbox_top &&
                         mouse_y <= checkbox_top + kCheckboxSize;
      fill_rounded(cr, bx, checkbox_top, kCheckboxSize, kCheckboxSize, 3.0,
                   on ? 0x2E6BC7 : (hover ? 0x30303A : 0x24242C));
      stroke_rounded(cr, bx, checkbox_top, kCheckboxSize, kCheckboxSize, 3.0,
                     on ? 0x4C9AFF : (hover ? 0x6A7A90 : 0x4A4A56));
      if (on) {
        set_color(cr, 0xFFFFFF);
        cairo_set_line_width(cr, 2.0);
        cairo_move_to(cr, bx + 3.5, checkbox_top + 8.5);
        cairo_line_to(cr, bx + 6.5, checkbox_top + 11.5);
        cairo_line_to(cr, bx + 12.5, checkbox_top + 4.5);
        cairo_stroke(cr);
      }
      draw_text(cr, bx + 22.0, checkbox_top + 12.0, behavior_labels[i], 11.0,
                false, on ? text_color : muted);
    }

    // Manual peer entry.
    const int field_y = manual_field_y();
    const double field_w = manual_field_w();
    draw_text(cr, kMargin, field_y - 7.0, "Manual peer (host:port)", 10.0,
              false, muted);
    if (!manual_error.empty()) {
      const double error_w = text_width(cr, manual_error, 10.0);
      draw_text(cr, kMargin + field_w - error_w, field_y - 7.0, manual_error,
                10.0, false, 0xE53935);
    }
    fill_rounded(cr, kMargin, field_y, field_w, kManualFieldH, 4.0, 0x24242C);
    stroke_rounded(cr, kMargin, field_y, field_w, kManualFieldH, 4.0,
                   manual_focused ? 0x4C9AFF : 0x3A3A45);
    const std::string field_text =
        manual_text.empty() ? "192.168.1.33:5004" : manual_text;
    draw_text(cr, kMargin + 8.0, field_y + 16.0, field_text, 11.0, false,
              manual_text.empty() ? 0x666672 : 0xE6E6E6);
    if (manual_focused) {
      const double cursor_x = kMargin + 8.0 + text_width(cr, manual_text, 11.0);
      set_color(cr, 0x4C9AFF);
      cairo_set_line_width(cr, 1.5);
      cairo_move_to(cr, cursor_x, field_y + 5.0);
      cairo_line_to(cr, cursor_x, field_y + 19.0);
      cairo_stroke(cr);
    }
    const bool connect_hover =
        mouse_x >= connect_button_x() && mouse_x <= int(width) - kMargin &&
        mouse_y >= field_y && mouse_y <= field_y + kManualFieldH;
    draw_button(cr, connect_button_x(), field_y, 96.0, kManualFieldH, "Connect",
                0x2E6BC7, 0xFFFFFF, connect_hover);

    if (help_visible) {
      const double ox = kMargin;
      const double oy = kStatusY - 2.0;
      const double ow = w - 2 * kMargin;
      const double oh = h - oy - kMargin;
      fill_rounded(cr, ox, oy, ow, oh, 6.0, 0x181820);
      stroke_rounded(cr, ox, oy, ow, oh, 6.0, 0x4C9AFF);
      double tx = ox + 14.0;
      double ty = oy + 22.0;
      draw_text(cr, tx, ty, "Recording emitted notes in Bitwig Studio", 13.0,
                true, 0xF0F0F0);
      ty += 20.0;
      draw_text(cr, tx, ty,
                "Bitwig records a track's INPUT, not a plugin's note output.",
                11.0, false, text_color);
      ty += 15.0;
      draw_text(cr, tx, ty,
                "This plugin already emits them on its \"Notes Out\" port, so",
                11.0, false, text_color);
      ty += 15.0;
      draw_text(cr, tx, ty,
                "route that output into a second track and record it.", 11.0,
                false, text_color);
      ty += 22.0;
      const char *steps[] = {
          "1. Put \"rtpmidid sink\" on the source track A.",
          "2. Create an empty instrument track B (no instrument needed).",
          "3. Set track B's Note/MIDI input to the output of track A's",
          "   \"rtpmidid sink\" device (or a device after it).",
          "   If your Bitwig only shows track outputs, use track A's Note",
          "   output \"Send MIDI Notes To\" and choose track B instead.",
          "4. Arm track B and record.",
      };
      for (const char *step : steps) {
        draw_text(cr, tx, ty, step, 11.0, false, text_color);
        ty += 15.0;
      }
      ty += 12.0;
      draw_text(cr, tx, ty, "What appears on Notes Out:", 11.0, true, 0xF0F0F0);
      ty += 16.0;
      draw_text(cr, tx, ty, "- Source: notes received from the RTP-MIDI peer.",
                11.0, false, muted);
      ty += 15.0;
      draw_text(cr, tx, ty,
                "- Thru: host notes passed through the plugin unchanged.", 11.0,
                false, muted);
      ty += 15.0;
      draw_text(cr, tx, ty,
                "- Sink only sends host notes to the network, not locally.",
                11.0, false, muted);
      ty += 20.0;
      draw_text(cr, tx, ty, "Other CLAP-compatible Linux hosts:", 11.0, true,
                0xF0F0F0);
      ty += 15.0;
      draw_text(cr, tx, ty,
                "- REAPER: set record mode to \"Record: output (MIDI)\" (or "
                "route to track B).",
                10.5, false, muted);
      ty += 14.0;
      draw_text(
          cr, tx, ty,
          "- Qtractor: plugin MIDI cannot leave its MIDI bus; use a loopback.",
          10.5, false, muted);
      ty += 14.0;
      draw_text(cr, tx, ty,
                "- Zrythm/Carla: route the note/MIDI output port into a "
                "recordable track.",
                10.5, false, muted);
      ty += 18.0;
      draw_text(cr, tx, ty, "Click ? or press Esc to close.", 10.0, false,
                0x4C9AFF);
    }

    if (window_cr && surface && back_surface) {
      cairo_set_source_surface(window_cr, back_surface, 0.0, 0.0);
      cairo_set_operator(window_cr, CAIRO_OPERATOR_SOURCE);
      cairo_paint(window_cr);
      cairo_surface_flush(surface);
      XFlush(display);
    }
    (void)h;
  }
};

gui_t::gui_t() : impl_(std::make_unique<impl_t>()) {}
gui_t::~gui_t() { destroy(); }

void gui_t::set_callbacks(connect_callback_t on_connect,
                          disconnect_callback_t on_disconnect) {
  impl_->on_connect = std::move(on_connect);
  impl_->on_disconnect = std::move(on_disconnect);
}

void gui_t::set_channel_callbacks(channel_getter_t getter,
                                  channel_setter_t setter) {
  impl_->channel_getter = std::move(getter);
  impl_->channel_setter = std::move(setter);
}

void gui_t::set_behavior_callbacks(behavior_getter_t getter,
                                   behavior_setter_t setter) {
  impl_->behavior_getter = std::move(getter);
  impl_->behavior_setter = std::move(setter);
}

void gui_t::set_snapshot_callback(snapshot_getter_t getter) {
  impl_->snapshot_getter = std::move(getter);
}

bool gui_t::is_api_supported(const char *api, bool is_floating) {
  return api != nullptr && !is_floating && std::strcmp(api, "x11") == 0;
}

bool gui_t::create(const char *api, bool is_floating) {
  if (!is_api_supported(api, is_floating)) {
    return false;
  }
  if (impl_->display != nullptr) {
    return true;
  }
  impl_->display = XOpenDisplay(nullptr);
  if (!impl_->display) {
    return false;
  }
  impl_->created = true;
  return true;
}

void gui_t::destroy() {
  if (!impl_) {
    return;
  }
  if (impl_->cr) {
    cairo_destroy(impl_->cr);
    impl_->cr = nullptr;
  }
  if (impl_->back_surface) {
    cairo_surface_destroy(impl_->back_surface);
    impl_->back_surface = nullptr;
  }
  if (impl_->window_cr) {
    cairo_destroy(impl_->window_cr);
    impl_->window_cr = nullptr;
  }
  if (impl_->surface) {
    cairo_surface_destroy(impl_->surface);
    impl_->surface = nullptr;
  }
  if (impl_->display) {
    // Closing the display releases the child window created on it.
    XCloseDisplay(impl_->display);
    impl_->display = nullptr;
  }
  impl_->window = 0;
  impl_->shown = false;
  impl_->created = false;
}

bool gui_t::set_parent(unsigned long x11_parent) {
  if (!impl_->display || x11_parent == 0) {
    return false;
  }
  if (impl_->window != 0) {
    return true;
  }
  const int screen = DefaultScreen(impl_->display);
  impl_->window =
      XCreateSimpleWindow(impl_->display, Window(x11_parent), 0, 0,
                          impl_->width, impl_->height, 0, 0x1E1E24, 0x1E1E24);
  if (!impl_->window) {
    return false;
  }
  XStoreName(impl_->display, impl_->window, "rtpmidid sink");
  XSelectInput(impl_->display, impl_->window,
               ExposureMask | StructureNotifyMask | ButtonPressMask |
                   ButtonReleaseMask | PointerMotionMask | KeyPressMask);
  impl_->surface = cairo_xlib_surface_create(
      impl_->display, impl_->window, DefaultVisual(impl_->display, screen),
      int(impl_->width), int(impl_->height));
  impl_->window_cr = cairo_create(impl_->surface);
  impl_->create_back_buffer();
  impl_->draw();
  return true;
}

bool gui_t::show() {
  if (!impl_->display || !impl_->window) {
    return false;
  }
  XMapWindow(impl_->display, impl_->window);
  impl_->shown = true;
  impl_->draw();
  return true;
}

bool gui_t::hide() {
  if (!impl_->display || !impl_->window) {
    return false;
  }
  XUnmapWindow(impl_->display, impl_->window);
  XFlush(impl_->display);
  impl_->shown = false;
  return true;
}

bool gui_t::set_size(uint32_t width, uint32_t height) {
  width = std::max(width, kMinWidth);
  height = std::max(height, kMinHeight);
  impl_->width = width;
  impl_->height = height;
  if (impl_->display && impl_->window) {
    XResizeWindow(impl_->display, impl_->window, width, height);
    if (impl_->surface) {
      cairo_xlib_surface_set_size(impl_->surface, int(width), int(height));
    }
    impl_->create_back_buffer();
    impl_->draw();
  }
  return true;
}

void gui_t::get_size(uint32_t &width, uint32_t &height) const {
  width = impl_->width;
  height = impl_->height;
}

bool gui_t::adjust_size(uint32_t &width, uint32_t &height) {
  width = std::clamp(width, kMinWidth, 4096U);
  height = std::clamp(height, kMinHeight, 4096U);
  return true;
}

void gui_t::on_timer() {
  if (!impl_->display || !impl_->window || !impl_->shown) {
    return;
  }
  while (XPending(impl_->display) > 0) {
    XEvent event{};
    XNextEvent(impl_->display, &event);
    impl_->handle_event(event);
  }
  impl_->draw();
}

bool gui_t::visible() const { return impl_->shown; }

} // namespace rtpmidid::clapsink

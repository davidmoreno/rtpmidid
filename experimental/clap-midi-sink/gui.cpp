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
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

#ifndef RTPMIDID_VERSION
#define RTPMIDID_VERSION "unknown"
#endif

namespace rtpmidid::clapsink {
namespace {
// Palette and typography mirrored from the web control UI (www/ui/style.css):
// dark navy panels, orange accent, bright ink, muted blue-grey text, thin
// 1-2 px outlines and square corners.
constexpr uint32_t kBg = 0x07142B;
constexpr uint32_t kPanel = 0x0B2144;
constexpr uint32_t kPanel2 = 0x102B57;
constexpr uint32_t kInk = 0xF7FBFF;
constexpr uint32_t kMuted = 0xA9BAD0;
constexpr uint32_t kAccent = 0xFF9B21;
constexpr uint32_t kAccent2 = 0xFFBD61;
constexpr uint32_t kLine = 0x6681A8;
constexpr uint32_t kDanger = 0xFF6969;
constexpr uint32_t kOk = 0x7DFFBD;
constexpr uint32_t kErrorBg = 0x2B0C12;
constexpr const char *kMonoFamily = "DejaVu Sans Mono";

constexpr uint32_t kDefaultWidth = 540;
constexpr uint32_t kDefaultHeight = 560;
constexpr uint32_t kMinWidth = 360;
constexpr uint32_t kMinHeight = 374;
constexpr uint32_t kMaxWidth = 2160;
constexpr uint32_t kMaxHeight = 2240;

constexpr int kMargin = 12;
constexpr int kTopbarH = 36;
constexpr int kIntroKickerBaseline = 53;
constexpr int kIntroTitleBaseline = 80;
constexpr int kStatusY = 92;
constexpr int kStatusH = 140;
constexpr int kListY = 264;
constexpr int kListHeaderH = 28;
constexpr int kRowHeight = 22;
constexpr int kBottomAreaH = 132;
constexpr int kManualFieldH = 24;
constexpr int kChannelControlsH = 24;
constexpr int kCheckboxSize = 16;
constexpr int kScrollbarW = 10;
constexpr const char *kProjectUrl = "https://github.com/davidmoreno/rtpmidid";

bool window_state_enabled() {
  const char *value = std::getenv("RTPMIDID_CLAP_WINDOW_STATE");
  return !(value && *value && std::strcmp(value, "0") == 0);
}

std::filesystem::path window_state_path() {
  if (const char *dir = std::getenv("RTPMIDID_CLAP_WINDOW_STATE_DIR");
      dir && *dir) {
    return std::filesystem::path(dir) / "clap-midi-sink-window";
  }
  std::filesystem::path base;
  if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
    base = xdg;
  } else if (const char *home = std::getenv("HOME"); home && *home) {
    base = std::filesystem::path(home) / ".config";
  } else {
    return {};
  }
  return base / "rtpmidid" / "clap-midi-sink-window";
}

bool load_saved_window_size(uint32_t &width, uint32_t &height) {
  if (!window_state_enabled()) {
    return false;
  }
  const auto path = window_state_path();
  if (path.empty()) {
    return false;
  }
  std::ifstream in(path);
  if (!in) {
    return false;
  }
  uint32_t saved_width = 0;
  uint32_t saved_height = 0;
  std::string line;
  while (std::getline(in, line)) {
    unsigned int value = 0;
    if (std::sscanf(line.c_str(), "width=%u", &value) == 1) {
      saved_width = value;
    } else if (std::sscanf(line.c_str(), "height=%u", &value) == 1) {
      saved_height = value;
    }
  }
  if (saved_width == 0 || saved_height == 0) {
    return false;
  }
  width = std::clamp(saved_width, kMinWidth, kMaxWidth);
  height = std::clamp(saved_height, kMinHeight, kMaxHeight);
  return true;
}

void save_window_size(uint32_t width, uint32_t height) {
  if (!window_state_enabled()) {
    return;
  }
  const auto path = window_state_path();
  if (path.empty()) {
    return;
  }
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    return;
  }
  auto tmp_path = path;
  tmp_path += "." + std::to_string(::getpid()) + ".tmp";
  {
    std::ofstream out(tmp_path);
    if (!out) {
      return;
    }
    out << "width=" << width << "\nheight=" << height << "\n";
  }
  std::filesystem::rename(tmp_path, path, ec);
  if (ec) {
    std::filesystem::remove(tmp_path, ec);
  }
}

void set_color(cairo_t *cr, uint32_t rgb) {
  double r = double((rgb >> 16) & 0xFF) / 255.0;
  double g = double((rgb >> 8) & 0xFF) / 255.0;
  double b = double(rgb & 0xFF) / 255.0;
  cairo_set_source_rgb(cr, r, g, b);
}

void fill_rect(cairo_t *cr, double x, double y, double w, double h,
               uint32_t color) {
  set_color(cr, color);
  cairo_rectangle(cr, x, y, w, h);
  cairo_fill(cr);
}

void stroke_rect(cairo_t *cr, double x, double y, double w, double h,
                 uint32_t color, double line_width = 1.0) {
  set_color(cr, color);
  cairo_set_line_width(cr, line_width);
  cairo_rectangle(cr, x, y, w, h);
  cairo_stroke(cr);
}

void stroke_rect_dashed(cairo_t *cr, double x, double y, double w, double h,
                        uint32_t color, double line_width = 1.0) {
  set_color(cr, color);
  cairo_set_line_width(cr, line_width);
  const double dashes[] = {4.0, 3.0};
  cairo_set_dash(cr, dashes, 2, 0.0);
  cairo_rectangle(cr, x, y, w, h);
  cairo_stroke(cr);
  cairo_set_dash(cr, nullptr, 0, 0.0);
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
               double size = 10.0, bool bold = false, uint32_t color = kInk) {
  draw_text_font(cr, x, y, text, size, bold, color, kMonoFamily);
}

void draw_mono_text(cairo_t *cr, double x, double y, const std::string &text,
                    double size, bool bold = false, uint32_t color = kInk) {
  draw_text_font(cr, x, y, text, size, bold, color, kMonoFamily);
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

double text_width(cairo_t *cr, const std::string &text, double size = 10.0,
                  bool bold = false) {
  return text_width_font(cr, text, size, bold, kMonoFamily);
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

std::string upper_text(std::string value) {
  for (char &c : value) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  return value;
}

void draw_button(cairo_t *cr, double x, double y, double w, double h,
                 const std::string &label, uint32_t bg, uint32_t fg,
                 uint32_t border, bool hover, double font_size = 9.0) {
  fill_rect(cr, x, y, w, h, hover ? kAccent : bg);
  stroke_rect(cr, x, y, w, h, hover ? kAccent : border, 1.0);
  const double tw = text_width(cr, label, font_size, true);
  draw_text(cr, x + (w - tw) / 2.0, y + h / 2.0 + font_size * 0.36, label,
            font_size, true, hover ? kBg : fg);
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
    return kOk;
  case 1:
    return kAccent2;
  case 3:
    return kDanger;
  default:
    return kMuted;
  }
}
} // namespace

struct gui_t::impl_t {
  Display *display = nullptr;
  Window window = 0;
  Window parent = 0;         // host-provided embed window (tracked for resize)
  uint32_t parent_width = 0; // last known size of the embed parent
  uint32_t parent_height = 0;
  cairo_surface_t *surface = nullptr; // X11 window surface
  cairo_t *window_cr = nullptr;       // blit context for the window surface
  cairo_surface_t *back_surface = nullptr; // image back buffer
  cairo_t *cr = nullptr;                   // drawing context on back_surface

  uint32_t width = kDefaultWidth;
  uint32_t height = kDefaultHeight;
  bool created = false;
  bool shown = false;
  bool has_saved_size = false;
  bool window_size_dirty = false;
  std::chrono::steady_clock::time_point window_size_dirty_since{};
  bool manual_focused = false;
  std::string manual_text;
  std::string manual_error;
  int scroll = 0;
  int mouse_x = 0;
  int mouse_y = 0;
  int visible_rows = 1;
  double view_scale = 1.0;
  double view_off_x = 0.0;
  double view_off_y = 0.0;
  bool scrollbar_dragging = false;
  double scrollbar_drag_offset = 0.0;
  double link_x = 0.0;
  double link_y = 0.0;
  double link_w = 0.0;
  double help_button_x = 0.0;
  double help_button_y = 0.0;
  double help_button_w = 20.0;
  double help_button_h = 20.0;
  bool help_visible = false;

  impl_t() {
    uint32_t saved_width = 0;
    uint32_t saved_height = 0;
    if (load_saved_window_size(saved_width, saved_height)) {
      width = saved_width;
      height = saved_height;
      has_saved_size = true;
    }
  }

  void mark_window_size_dirty() {
    window_size_dirty = true;
    window_size_dirty_since = std::chrono::steady_clock::now();
  }

  void persist_window_size() {
    if (!window_state_enabled()) {
      return;
    }
    save_window_size(width, height);
    window_size_dirty = false;
  }

  void flush_window_size() {
    if (!window_size_dirty) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - window_size_dirty_since < std::chrono::milliseconds(300)) {
      return;
    }
    persist_window_size();
  }

  void apply_initial_screen_size() {
    if (!display || has_saved_size) {
      return;
    }
    const int screen = DefaultScreen(display);
    const double screen_w = double(DisplayWidth(display, screen));
    const double screen_h = double(DisplayHeight(display, screen));
    if (screen_w <= 0.0 || screen_h <= 0.0) {
      return;
    }
    double dpi = 96.0;
    if (const char *dpi_value = XGetDefault(display, "Xft", "dpi");
        dpi_value && *dpi_value) {
      const double parsed = std::atof(dpi_value);
      if (parsed >= 48.0 && parsed <= 480.0) {
        dpi = parsed;
      }
    }
    const double resolution_scale =
        std::max(1.0, std::min(screen_w / 1920.0, screen_h / 1080.0));
    const double dpi_scale = std::clamp(dpi / 96.0, 1.0, 4.0);
    double scale = std::max(resolution_scale, dpi_scale);
    const double min_scale = std::max(double(kMinWidth) / kDefaultWidth,
                                      double(kMinHeight) / kDefaultHeight);
    scale = std::min(scale, screen_w * 0.85 / kDefaultWidth);
    scale = std::min(scale, screen_h * 0.85 / kDefaultHeight);
    scale = std::clamp(scale, min_scale, double(kMaxWidth) / kDefaultWidth);
    width = std::clamp(uint32_t(std::lround(double(kDefaultWidth) * scale)),
                       kMinWidth, kMaxWidth);
    height = std::clamp(uint32_t(std::lround(double(kDefaultHeight) * scale)),
                        kMinHeight, kMaxHeight);
  }

  connect_callback_t on_connect;
  disconnect_callback_t on_disconnect;
  channel_getter_t channel_getter;
  channel_setter_t channel_setter;
  behavior_getter_t behavior_getter;
  behavior_setter_t behavior_setter;
  snapshot_getter_t snapshot_getter;

  // Layout helpers. The UI is designed in a fixed 540x560 logical canvas and
  // uniformly scaled/centred to the actual window size, so resizing scales
  // every panel, font and control instead of reflowing the layout.
  int list_height() const {
    return std::max(40, int(kDefaultHeight) - kListY - kBottomAreaH);
  }
  int list_content_y() const { return kListY + kListHeaderH + 2; }
  int list_content_height() const {
    return std::max(16, list_height() - kListHeaderH - 4);
  }
  int max_visible_rows() const {
    return std::max(1, (list_content_height() - 4) / kRowHeight);
  }
  int list_button_h() const { return 18; }
  int list_up_y() const { return kListY + 5; }
  int list_down_x() const { return int(kDefaultWidth) - kMargin - 8 - 42; }
  int list_up_x() const { return list_down_x() - 6 - 42; }
  int scroll_track_x() const {
    return int(kDefaultWidth) - kMargin - 8 - kScrollbarW;
  }
  int scroll_track_y() const { return list_content_y() + 4; }
  int scroll_track_h() const { return std::max(20, list_content_height() - 8); }
  int channel_row_y() const { return int(kDefaultHeight) - kBottomAreaH + 4; }
  int channel_button_y() const { return channel_row_y(); }
  int channel_prev_x() const { return kMargin + 108; }
  int channel_value_x() const { return channel_prev_x() + 32; }
  int channel_next_x() const { return channel_value_x() + 100; }
  int checkbox_row_y() const { return int(kDefaultHeight) - kBottomAreaH + 40; }
  int checkbox_y() const { return checkbox_row_y(); }
  int checkbox_x(int index) const { return kMargin + index * 120; }
  int manual_block_x() const { return kMargin; }
  int manual_block_y() const { return int(kDefaultHeight) - 68; }
  int manual_block_w() const { return int(kDefaultWidth) - 2 * kMargin; }
  int manual_block_h() const { return 60; }
  int manual_field_x() const { return kMargin + 8; }
  int manual_field_y() const { return manual_block_y() + 28; }
  int connect_button_w() const { return 90; }
  int connect_button_x() const {
    return int(kDefaultWidth) - kMargin - 8 - connect_button_w();
  }
  int manual_field_w() const {
    return connect_button_x() - manual_field_x() - 8;
  }
  int status_inner_x() const { return kMargin + 8; }
  int disconnect_w() const { return 86; }
  int disconnect_x() const {
    return int(kDefaultWidth) - kMargin - 8 - disconnect_w();
  }
  int disconnect_y() const { return kStatusY + 5; }
  int disconnect_h() const { return 20; }

  void update_transform() {
    const double sw = double(width) / double(kDefaultWidth);
    const double sh = double(height) / double(kDefaultHeight);
    view_scale = std::max(0.1, std::min(sw, sh));
    view_off_x = (double(width) - double(kDefaultWidth) * view_scale) / 2.0;
    view_off_y = (double(height) - double(kDefaultHeight) * view_scale) / 2.0;
  }

  void update_mouse(int window_x, int window_y) {
    update_transform();
    mouse_x = int(std::lround((double(window_x) - view_off_x) / view_scale));
    mouse_y = int(std::lround((double(window_y) - view_off_y) / view_scale));
  }

  void create_back_buffer() {
    if (cr) {
      cairo_destroy(cr);
      cr = nullptr;
    }
    if (back_surface) {
      cairo_surface_destroy(back_surface);
      back_surface = nullptr;
    }
    update_transform();
    back_surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, int(width),
                                              int(height));
    cr = cairo_create(back_surface);
  }

  // Resize the child window to new_width x new_height. Does NOT paint; the
  // caller repaints (set_size() paints immediately, on_timer() paints once
  // after draining events so a resize drag does not redraw per event).
  // Returns true if the size actually changed.
  bool resize_to(uint32_t new_width, uint32_t new_height) {
    if (new_width == 0 || new_height == 0) {
      return false;
    }
    if (new_width == width && new_height == height) {
      return false;
    }
    width = new_width;
    height = new_height;
    mark_window_size_dirty();
    if (display && window) {
      XResizeWindow(display, window, width, height);
      if (surface) {
        cairo_xlib_surface_set_size(surface, int(width), int(height));
      }
      create_back_buffer();
    }
    return true;
  }

  int scrollbar_max_scroll(const snapshot_t &snap) const {
    return std::max(0, int(snap.discovered.size()) - visible_rows);
  }

  double scrollbar_thumb_height(const snapshot_t &snap) const {
    const double track_h = double(scroll_track_h());
    if (snap.discovered.empty() ||
        int(snap.discovered.size()) <= visible_rows) {
      return track_h;
    }
    const double total = double(snap.discovered.size());
    const double visible =
        double(std::min(visible_rows, int(snap.discovered.size())));
    return std::clamp(track_h * (visible / total), std::min(24.0, track_h),
                      track_h);
  }

  void scrollbar_geometry(const snapshot_t &snap, double &thumb_y,
                          double &thumb_h) const {
    const double track_y = double(scroll_track_y());
    const double track_h = double(scroll_track_h());
    thumb_h = scrollbar_thumb_height(snap);
    const int max_scroll = scrollbar_max_scroll(snap);
    if (max_scroll <= 0) {
      thumb_y = track_y;
      return;
    }
    const double ratio =
        std::clamp(double(scroll) / double(max_scroll), 0.0, 1.0);
    thumb_y = track_y + (track_h - thumb_h) * ratio;
  }

  void set_scroll_from_thumb_top(const snapshot_t &snap, double thumb_top) {
    const int max_scroll = scrollbar_max_scroll(snap);
    if (max_scroll <= 0) {
      scroll = 0;
      return;
    }
    const double track_y = double(scroll_track_y());
    const double track_h = double(scroll_track_h());
    const double thumb_h = scrollbar_thumb_height(snap);
    const double travel = track_h - thumb_h;
    double ratio = 0.0;
    if (travel > 0.0) {
      ratio = (thumb_top - track_y) / travel;
    }
    ratio = std::clamp(ratio, 0.0, 1.0);
    scroll = int(std::lround(ratio * max_scroll));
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

    // Help / modal close button in the top bar or modal head.
    if (x >= help_button_x && x <= help_button_x + help_button_w &&
        y >= help_button_y && y <= help_button_y + help_button_h) {
      help_visible = !help_visible;
      return;
    }
    if (help_visible) {
      return;
    }

    // GitHub project link in the status panel.
    if (link_w > 0.0 && x >= link_x - 4.0 && x <= link_x + link_w + 4.0 &&
        y >= link_y - 10.0 && y <= link_y + 4.0) {
      open_url(kProjectUrl);
      return;
    }

    // Disconnect button in the status panel head.
    if (x >= disconnect_x() && x <= disconnect_x() + disconnect_w() &&
        y >= disconnect_y() && y <= disconnect_y() + disconnect_h()) {
      manual_error.clear();
      if (on_disconnect) {
        on_disconnect();
      }
      return;
    }

    // List scroll buttons.
    if (y >= list_up_y() && y <= list_up_y() + list_button_h()) {
      if (x >= list_up_x() && x <= list_up_x() + 42) {
        scroll -= std::max(1, visible_rows - 1);
        return;
      }
      if (x >= list_down_x() && x <= list_down_x() + 42) {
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

    // Endpoint list scrollbar: click the track to jump, drag the thumb.
    const int sb_x = scroll_track_x();
    const int sb_y = scroll_track_y();
    const int sb_h = scroll_track_h();
    if (x >= sb_x - 4 && x <= sb_x + kScrollbarW + 4 && y >= sb_y - 2 &&
        y <= sb_y + sb_h + 2) {
      auto snap = current_snapshot();
      visible_rows = max_visible_rows();
      if (scrollbar_max_scroll(snap) > 0) {
        double thumb_y = 0.0;
        double thumb_h = 0.0;
        scrollbar_geometry(snap, thumb_y, thumb_h);
        if (y >= thumb_y && y <= thumb_y + thumb_h) {
          scrollbar_drag_offset = double(y) - thumb_y;
        } else {
          scrollbar_drag_offset = thumb_h / 2.0;
          set_scroll_from_thumb_top(snap, double(y) - scrollbar_drag_offset);
        }
        scrollbar_dragging = true;
        if (display && window) {
          XGrabPointer(display, window, False,
                       PointerMotionMask | ButtonReleaseMask | ButtonPressMask,
                       GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        }
      }
      return;
    }

    // Endpoint rows.
    const int rows_y = list_content_y() + 2;
    const int rows_h = list_content_height() - 4;
    if (y >= rows_y && y < rows_y + rows_h && x >= kMargin + 6 &&
        x <= scroll_track_x() - 4) {
      int row = (y - rows_y) / kRowHeight;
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
    if (x >= manual_field_x() && x <= manual_field_x() + manual_field_w() &&
        y >= field_y && y <= field_y + kManualFieldH) {
      manual_focused = true;
      manual_error.clear();
      if (display && window) {
        XSetInputFocus(display, window, RevertToParent, CurrentTime);
        XFlush(display);
      }
      return;
    }
    if (x >= connect_button_x() &&
        x <= connect_button_x() + connect_button_w() && y >= field_y &&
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
      if (event.xconfigure.window == parent) {
        // Some hosts (Bitwig on Linux) resize their embed window directly
        // during an interactive resize instead of calling the plugin resize
        // API, and X11 does not auto-resize a child when its parent changes
        // size. Mirror the parent's new size onto our child window so the
        // GUI follows the host's resize.
        parent_width = uint32_t(event.xconfigure.width);
        parent_height = uint32_t(event.xconfigure.height);
        resize_to(parent_width, parent_height);
      }
      // The child's own ConfigureNotify is intentionally ignored: the child
      // is only resized by set_size() or the parent mirror above, both of
      // which already update width/height. Re-resizing from the child's
      // (possibly stale) ConfigureNotify would fight the parent and make the
      // window oscillate between the old and new sizes.
      break;
    case DestroyNotify:
      if (event.xdestroywindow.window == parent) {
        parent = 0;
      }
      break;
    case ButtonPress:
      update_mouse(event.xbutton.x, event.xbutton.y);
      handle_button_press(mouse_x, mouse_y, event.xbutton.button);
      draw();
      break;
    case ButtonRelease:
      update_mouse(event.xbutton.x, event.xbutton.y);
      if (scrollbar_dragging) {
        scrollbar_dragging = false;
        if (display) {
          XUngrabPointer(display, CurrentTime);
        }
        draw();
      }
      break;
    case MotionNotify:
      update_mouse(event.xmotion.x, event.xmotion.y);
      if (scrollbar_dragging) {
        auto snap = current_snapshot();
        visible_rows = max_visible_rows();
        set_scroll_from_thumb_top(snap,
                                  double(mouse_y) - scrollbar_drag_offset);
        draw();
      }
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

    update_transform();
    const double w = double(kDefaultWidth);
    const double h = double(kDefaultHeight);

    // Background in physical window coordinates, then draw the fixed logical
    // canvas scaled and centred inside the window.
    fill_rect(cr, 0.0, 0.0, double(width), double(height), kBg);
    cairo_save(cr);
    cairo_translate(cr, view_off_x, view_off_y);
    cairo_scale(cr, view_scale, view_scale);

    // Top bar: light strip, orange rule, brand, version badge, status badge.
    fill_rect(cr, 0.0, 0.0, w, double(kTopbarH), kInk);
    fill_rect(cr, 0.0, double(kTopbarH - 4), w, 4.0, kAccent);
    double brand_x = double(kMargin);
    const double brand_y = 22.0;
    const double brand_size = 12.5;
    draw_text(cr, brand_x, brand_y, "RTPMIDID", brand_size, true, kBg);
    brand_x += text_width(cr, "RTPMIDID", brand_size, true);
    draw_text(cr, brand_x, brand_y, "/", brand_size, true, kAccent);
    brand_x += text_width(cr, "/", brand_size, true);
    draw_text(cr, brand_x, brand_y, "SINK", brand_size, true, kBg);
    brand_x += text_width(cr, "SINK", brand_size, true);
    const std::string version_text = std::string("v") + RTPMIDID_VERSION;
    const double version_w = text_width(cr, version_text, 8.5, true) + 10.0;
    fill_rect(cr, brand_x + 8.0, 9.0, version_w, 18.0, kAccent);
    draw_text(cr, brand_x + 13.0, 21.5, version_text, 8.5, true, kBg);

    help_button_w = 20.0;
    help_button_h = 20.0;
    help_button_x = w - kMargin - help_button_w;
    help_button_y = 8.0;
    const bool help_hover =
        mouse_x >= help_button_x && mouse_x <= help_button_x + help_button_w &&
        mouse_y >= help_button_y && mouse_y <= help_button_y + help_button_h;
    draw_button(cr, help_button_x, help_button_y, help_button_w, help_button_h,
                "?", kInk, kBg, kBg, help_hover, 10.0);

    const std::string status_text = upper_text(snap.connection_string());
    const uint32_t status_color =
        connection_color(static_cast<uint32_t>(snap.connection));
    const double badge_w = text_width(cr, status_text, 8.5, true) + 12.0;
    const double badge_x = help_button_x - 8.0 - badge_w;
    fill_rect(cr, badge_x, 8.0, badge_w, 20.0, status_color);
    draw_text(cr, badge_x + 6.0, 22.0, status_text, 8.5, true, kBg);

    // Intro block.
    draw_text(cr, kMargin, kIntroKickerBaseline,
              "MIDI OVER NETWORK // CLAP MIDI SINK", 8.5, true, kAccent);
    draw_text(cr, kMargin, kIntroTitleBaseline, "RTP-MIDI PEER", 23.0, true,
              kInk);

    // Status panel.
    const double panel_x = double(kMargin);
    const double panel_w = w - 2.0 * kMargin;
    fill_rect(cr, panel_x, kStatusY, panel_w, kStatusH, kPanel);
    stroke_rect(cr, panel_x, kStatusY, panel_w, kStatusH, kLine, 2.0);

    const double inner_left = double(status_inner_x());
    const double inner_right = w - kMargin - 8.0;
    draw_text(cr, inner_left, kStatusY + 18.0, "CONNECTION // STATUS", 10.5,
              true, kAccent);
    const bool disconnect_hover = mouse_x >= disconnect_x() &&
                                  mouse_x <= disconnect_x() + disconnect_w() &&
                                  mouse_y >= disconnect_y() &&
                                  mouse_y <= disconnect_y() + disconnect_h();
    draw_button(cr, disconnect_x(), disconnect_y(), disconnect_w(),
                disconnect_h(), "DISCONNECT", kPanel, kInk, kAccent,
                disconnect_hover, 8.0);
    set_color(cr, kLine);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, inner_left, kStatusY + 27.0);
    cairo_line_to(cr, inner_right, kStatusY + 27.0);
    cairo_stroke(cr);

    const double metric_size = 9.0;
    const double label_x = inner_left;
    const double value_x = inner_left + 66.0;
    const double value_max_w = std::max(40.0, inner_right - value_x);
    double line_y = kStatusY + 44.0;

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
    draw_text(cr, label_x, line_y, "TARGET", metric_size, true, kAccent2);
    draw_text(cr, value_x, line_y,
              truncate_text(cr, target, metric_size, value_max_w), metric_size,
              false, snap.has_target ? kInk : kMuted);
    line_y += 17.0;

    char latency[192];
    std::snprintf(latency, sizeof(latency),
                  "last %.1fms // avg %.1fms // sd %.1fms", snap.latency_ms,
                  snap.latency_avg_ms, snap.latency_stddev_ms);
    draw_text(cr, label_x, line_y, "LATENCY", metric_size, true, kAccent2);
    draw_text(cr, value_x, line_y,
              truncate_text(cr, latency, metric_size, value_max_w), metric_size,
              false, kMuted);
    line_y += 17.0;

    char journal[256];
    std::snprintf(
        journal, sizeof(journal),
        "loss %u // ooo %u // malformed %u // repairs %u/%u // guards "
        "%llu // jrnl %zu",
        snap.lost_packets, snap.out_of_order, snap.malformed,
        snap.notes_repaired_on, snap.notes_repaired_off,
        static_cast<unsigned long long>(snap.guard_packets),
        snap.journal_pending);
    const bool journal_bad =
        snap.lost_packets > 0 || snap.out_of_order > 0 || snap.malformed > 0;
    draw_text(cr, label_x, line_y, "JOURNAL", metric_size, true, kAccent2);
    draw_text(cr, value_x, line_y,
              truncate_text(cr, journal, metric_size, value_max_w), metric_size,
              false, journal_bad ? kDanger : kMuted);
    line_y += 17.0;

    const unsigned long long dropped =
        static_cast<unsigned long long>(snap.tx_dropped_queue_full +
                                        snap.tx_dropped_too_long +
                                        snap.tx_dropped_not_running) +
        snap.tx_no_peer;
    char midi_counts[256];
    std::snprintf(midi_counts, sizeof(midi_counts),
                  "sent %llu // recv %llu // drop %llu // RS %u/%u",
                  static_cast<unsigned long long>(snap.midi_sent),
                  static_cast<unsigned long long>(snap.rx_midi_events), dropped,
                  snap.feedback_sent, snap.feedback_received);
    draw_text(cr, label_x, line_y, "MIDI", metric_size, true, kAccent2);
    draw_text(cr, value_x, line_y,
              truncate_text(cr, midi_counts, metric_size, value_max_w),
              metric_size, false, kMuted);

    const double activity_y = kStatusY + 114.0;
    const bool tx_active =
        snap.last_midi_sent.time_since_epoch().count() != 0 &&
        std::chrono::steady_clock::now() - snap.last_midi_sent <
            std::chrono::milliseconds(500);
    const bool rx_active =
        snap.last_incoming_activity.time_since_epoch().count() != 0 &&
        std::chrono::steady_clock::now() - snap.last_incoming_activity <
            std::chrono::milliseconds(500);
    const double dot = 7.0;
    fill_rect(cr, label_x, activity_y - 7.0, dot, dot, tx_active ? kOk : kLine);
    draw_text(cr, label_x + 12.0, activity_y, "TX", metric_size, true,
              kAccent2);
    draw_text(cr, label_x + 34.0, activity_y, age_text(snap.last_midi_sent),
              metric_size, false, kMuted);
    fill_rect(cr, label_x + 94.0, activity_y - 7.0, dot, dot,
              rx_active ? kOk : kLine);
    draw_text(cr, label_x + 106.0, activity_y, "RX", metric_size, true,
              kAccent2);
    draw_text(cr, label_x + 128.0, activity_y,
              age_text(snap.last_incoming_activity), metric_size, false,
              kMuted);

    const double bottom_y = kStatusY + kStatusH - 9.0;
    const double url_w = text_width(cr, kProjectUrl, 8.5);
    link_x = inner_right - url_w;
    link_y = bottom_y;
    link_w = url_w;
    const bool link_hover = mouse_x >= link_x - 4.0 &&
                            mouse_x <= link_x + link_w + 4.0 &&
                            mouse_y >= link_y - 10.0 && mouse_y <= link_y + 4.0;
    draw_text(cr, link_x, link_y, kProjectUrl, 8.5, false,
              link_hover ? kAccent2 : kAccent);
    if (link_hover) {
      set_color(cr, kAccent2);
      cairo_set_line_width(cr, 1.0);
      cairo_move_to(cr, link_x, link_y + 2.5);
      cairo_line_to(cr, link_x + link_w, link_y + 2.5);
      cairo_stroke(cr);
    }
    if (!snap.error.empty()) {
      const double max_error_w = std::max(40.0, link_x - 12.0 - inner_left);
      const std::string error_text =
          truncate_text(cr, snap.error, 8.5, max_error_w);
      const bool error_state =
          snap.connection == snapshot_t::connection_e::error;
      draw_text(cr, inner_left, bottom_y, error_text, 8.5, error_state,
                error_state ? kDanger : kAccent2);
    }

    // Endpoint list panel.
    const double list_x = double(kMargin);
    const double list_w = w - 2.0 * kMargin;
    const double list_h = double(list_height());
    fill_rect(cr, list_x, kListY, list_w, list_h, kPanel);
    stroke_rect(cr, list_x, kListY, list_w, list_h, kLine, 2.0);
    draw_text(cr, list_x + 8.0, kListY + 18.0,
              "RTP-MIDI ENDPOINTS (" + std::to_string(snap.discovered.size()) +
                  ")",
              10.0, true, kAccent);

    const bool up_hover =
        mouse_x >= list_up_x() && mouse_x <= list_up_x() + 42 &&
        mouse_y >= list_up_y() && mouse_y <= list_up_y() + list_button_h();
    const bool down_hover =
        mouse_x >= list_down_x() && mouse_x <= list_down_x() + 42 &&
        mouse_y >= list_up_y() && mouse_y <= list_up_y() + list_button_h();
    draw_button(cr, list_up_x(), list_up_y(), 42.0, list_button_h(), "UP",
                kPanel2, kInk, kLine, up_hover, 8.0);
    draw_button(cr, list_down_x(), list_up_y(), 42.0, list_button_h(), "DOWN",
                kPanel2, kInk, kLine, down_hover, 8.0);
    set_color(cr, kLine);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, list_x + 8.0, kListY + kListHeaderH);
    cairo_line_to(cr, list_x + list_w - 8.0, kListY + kListHeaderH);
    cairo_stroke(cr);

    const double content_y = double(list_content_y());
    const double content_h = double(list_content_height());
    cairo_save(cr);
    cairo_rectangle(cr, list_x + 2.0, content_y, list_w - 4.0, content_h);
    cairo_clip(cr);

    if (snap.discovered.empty()) {
      if (!snap.discovery_active) {
        draw_text(cr, list_x + 10.0, content_y + 20.0,
                  "mDNS discovery disabled. Enter a manual peer below.", 9.5,
                  false, kMuted);
      } else if (!snap.discovery_ready) {
        const double wx = list_x + 8.0;
        const double wy = content_y + 4.0;
        const double ww = list_w - 16.0;
        const double wh = std::max(40.0, content_h - 8.0);
        fill_rect(cr, wx, wy, ww, wh, kErrorBg);
        stroke_rect(cr, wx, wy, ww, wh, kDanger, 2.0);
        double ty = wy + 18.0;
        draw_text(cr, wx + 10.0, ty,
                  "mDNS DISCOVERY UNAVAILABLE (FLATPAK SANDBOX)", 9.5, true,
                  kDanger);
        ty += 15.0;
        draw_text(cr, wx + 10.0, ty,
                  "Bitwig's Flatpak sandbox has no access to the system D-Bus.",
                  9.0, false, kInk);
        ty += 13.0;
        draw_text(cr, wx + 10.0, ty,
                  "Avahi uses the system D-Bus to discover RTP-MIDI endpoints,",
                  9.0, false, kInk);
        ty += 13.0;
        draw_text(cr, wx + 10.0, ty,
                  "so discovery cannot work until the permission is granted.",
                  9.0, false, kInk);
        ty += 17.0;
        draw_text(cr, wx + 10.0, ty,
                  "Run this on the host, then restart Bitwig:", 9.0, true,
                  kAccent2);
        ty += 8.0;
        fill_rect(cr, wx + 10.0, ty, ww - 20.0, 34.0, kBg);
        stroke_rect(cr, wx + 10.0, ty, ww - 20.0, 34.0, kLine, 1.0);
        draw_mono_text(cr, wx + 16.0, ty + 13.0,
                       "flatpak override --user --system-talk-name=", 8.5,
                       false, kAccent2);
        draw_mono_text(cr, wx + 16.0, ty + 26.0,
                       "  org.freedesktop.Avahi com.bitwig.BitwigStudio", 8.5,
                       false, kAccent2);
        ty += 45.0;
        draw_text(cr, wx + 10.0, ty,
                  "Manual host:port entry below still works without it.", 9.0,
                  false, kMuted);
      } else {
        draw_text(cr, list_x + 10.0, content_y + 20.0,
                  "No endpoints discovered yet. Enter a manual peer below.",
                  9.5, false, kMuted);
      }
    }

    const int rows_y = list_content_y() + 2;
    for (int row = 0; row < visible_rows; row++) {
      int index = scroll + row;
      if (index < 0 || size_t(index) >= snap.discovered.size()) {
        break;
      }
      const auto &endpoint = snap.discovered[size_t(index)];
      const double row_y = double(rows_y + row * kRowHeight);
      const bool is_target = snap.has_target &&
                             endpoint.address == snap.target_host &&
                             std::to_string(endpoint.port) == snap.target_port;
      const double card_x = list_x + 6.0;
      const double card_w = double(scroll_track_x()) - 4.0 - card_x;
      const double card_y = row_y + 1.0;
      const double card_h = kRowHeight - 3.0;
      const bool hover = mouse_x >= card_x && mouse_x <= card_x + card_w &&
                         mouse_y >= row_y && mouse_y < row_y + kRowHeight;
      fill_rect(cr, card_x, card_y, card_w, card_h, is_target ? kBg : kPanel2);
      stroke_rect(cr, card_x, card_y, card_w, card_h,
                  is_target ? kAccent : (hover ? kAccent : kLine),
                  is_target ? 2.0 : 1.0);
      const std::string address =
          endpoint.address + ":" + std::to_string(endpoint.port);
      const double address_w = text_width(cr, address, 8.5);
      const double name_max_w = std::max(20.0, card_w - address_w - 26.0);
      draw_text(cr, card_x + 8.0, row_y + 15.0,
                truncate_text(cr, endpoint.name, 9.5, name_max_w), 9.5, true,
                kInk);
      draw_text(cr, card_x + card_w - address_w - 8.0, row_y + 15.0, address,
                8.5, false, is_target ? kAccent2 : kMuted);
    }
    cairo_restore(cr);

    // Endpoint list scrollbar (drag the thumb or click the track).
    const int sb_x = scroll_track_x();
    const int sb_y = scroll_track_y();
    const int sb_h = scroll_track_h();
    const int max_scroll = scrollbar_max_scroll(snap);
    const bool sb_hover =
        scrollbar_dragging ||
        (mouse_x >= sb_x - 4 && mouse_x <= sb_x + kScrollbarW + 4 &&
         mouse_y >= sb_y - 2 && mouse_y <= sb_y + sb_h + 2);
    fill_rect(cr, sb_x, sb_y, kScrollbarW, sb_h, kBg);
    stroke_rect(cr, sb_x, sb_y, kScrollbarW, sb_h,
                (max_scroll > 0 && sb_hover) ? kAccent : kLine, 1.0);
    double thumb_y = double(sb_y);
    double thumb_h = double(sb_h);
    scrollbar_geometry(snap, thumb_y, thumb_h);
    uint32_t thumb_color = kLine;
    if (max_scroll > 0) {
      thumb_color = (sb_hover || scrollbar_dragging) ? kAccent2 : kAccent;
    }
    fill_rect(cr, sb_x + 2.0, thumb_y, kScrollbarW - 4.0, thumb_h, thumb_color);

    // Output channel controls.
    const int channel_y = channel_button_y();
    const int channel = current_channel();
    draw_text(cr, kMargin, channel_y + 16.0, "OUTPUT CHANNEL", 9.0, true,
              kAccent2);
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
                kPanel2, kInk, kLine, prev_hover, 10.0);
    fill_rect(cr, channel_value_x(), channel_y, 96.0, kChannelControlsH, kBg);
    stroke_rect(cr, channel_value_x(), channel_y, 96.0, kChannelControlsH,
                value_hover ? kAccent : kLine, 1.0);
    const std::string channel_text =
        channel == 0 ? "AS PLAYED" : ("CHANNEL " + std::to_string(channel));
    const double channel_text_w = text_width(cr, channel_text, 9.0, true);
    draw_text(cr, channel_value_x() + (96.0 - channel_text_w) / 2.0,
              channel_y + 16.0, channel_text, 9.0, true, kInk);
    draw_button(cr, channel_next_x(), channel_y, 28.0, kChannelControlsH, ">",
                kPanel2, kInk, kLine, next_hover, 10.0);

    // Behavior checkboxes: Sink, Source, Thru.
    const char *behavior_labels[3] = {"SINK", "SOURCE", "THRU"};
    const int checkbox_top = checkbox_y();
    for (int i = 0; i < 3; i++) {
      const int bx = checkbox_x(i);
      const bool on = behavior_enabled(i);
      const bool hover = mouse_x >= bx && mouse_x <= bx + 96 &&
                         mouse_y >= checkbox_top &&
                         mouse_y <= checkbox_top + kCheckboxSize;
      fill_rect(cr, bx, checkbox_top, kCheckboxSize, kCheckboxSize,
                on ? kAccent : kBg);
      stroke_rect(cr, bx, checkbox_top, kCheckboxSize, kCheckboxSize,
                  on ? kAccent : (hover ? kAccent : kLine), on ? 2.0 : 1.0);
      if (on) {
        set_color(cr, kBg);
        cairo_set_line_width(cr, 2.0);
        cairo_move_to(cr, bx + 3.5, checkbox_top + 8.5);
        cairo_line_to(cr, bx + 6.5, checkbox_top + 11.5);
        cairo_line_to(cr, bx + 12.5, checkbox_top + 4.5);
        cairo_stroke(cr);
      }
      draw_text(cr, bx + 22.0, checkbox_top + 12.0, behavior_labels[i], 9.0,
                true, on ? kInk : kMuted);
    }

    // Manual peer entry: dashed panel like the web manual import form.
    const int mbx = manual_block_x();
    const int mby = manual_block_y();
    const int mbw = manual_block_w();
    const int mbh = manual_block_h();
    fill_rect(cr, mbx, mby, mbw, mbh, kPanel2);
    stroke_rect_dashed(cr, mbx, mby, mbw, mbh, kAccent, 1.0);

    const int field_y = manual_field_y();
    draw_text(cr, manual_field_x(), field_y - 8.0, "MANUAL PEER (HOST:PORT)",
              8.5, true, kAccent2);
    if (!manual_error.empty()) {
      const double error_w = text_width(cr, manual_error, 8.5, true);
      draw_text(cr, mbx + mbw - 8.0 - error_w, field_y - 8.0, manual_error, 8.5,
                true, kDanger);
    }
    fill_rect(cr, manual_field_x(), field_y, manual_field_w(), kManualFieldH,
              kBg);
    stroke_rect(cr, manual_field_x(), field_y, manual_field_w(), kManualFieldH,
                manual_focused ? kAccent : kLine, manual_focused ? 2.0 : 1.0);
    const std::string field_text =
        manual_text.empty() ? "192.168.1.33:5004" : manual_text;
    draw_text(cr, manual_field_x() + 8.0, field_y + 16.0, field_text, 9.5,
              false, manual_text.empty() ? kMuted : kInk);
    if (manual_focused) {
      const double cursor_x =
          manual_field_x() + 8.0 + text_width(cr, manual_text, 9.5);
      set_color(cr, kAccent);
      cairo_set_line_width(cr, 1.5);
      cairo_move_to(cr, cursor_x, field_y + 5.0);
      cairo_line_to(cr, cursor_x, field_y + 19.0);
      cairo_stroke(cr);
    }
    const bool connect_hover =
        mouse_x >= connect_button_x() &&
        mouse_x <= connect_button_x() + connect_button_w() &&
        mouse_y >= field_y && mouse_y <= field_y + kManualFieldH;
    draw_button(cr, connect_button_x(), field_y, connect_button_w(),
                kManualFieldH, "CONNECT", kPanel, kInk, kAccent, connect_hover,
                9.0);

    if (help_visible) {
      cairo_set_source_rgba(cr, 2.0 / 255.0, 8.0 / 255.0, 20.0 / 255.0, 0.86);
      cairo_paint(cr);

      const double ox = double(kMargin);
      const double oy = double(kTopbarH + 8);
      const double ow = w - 2.0 * kMargin;
      const double oh = h - oy - kMargin;
      cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.5);
      cairo_rectangle(cr, ox + 6.0, oy + 6.0, ow, oh);
      cairo_fill(cr);
      fill_rect(cr, ox, oy, ow, oh, kPanel);
      stroke_rect(cr, ox, oy, ow, oh, kAccent, 2.0);

      double tx = ox + 12.0;
      double ty = oy + 22.0;
      draw_text(cr, tx, ty, "RECORDING EMITTED NOTES IN BITWIG STUDIO", 10.5,
                true, kAccent);

      help_button_w = 56.0;
      help_button_h = 20.0;
      help_button_x = ox + ow - 8.0 - help_button_w;
      help_button_y = oy + 6.0;
      const bool close_hover = mouse_x >= help_button_x &&
                               mouse_x <= help_button_x + help_button_w &&
                               mouse_y >= help_button_y &&
                               mouse_y <= help_button_y + help_button_h;
      draw_button(cr, help_button_x, help_button_y, help_button_w,
                  help_button_h, "CLOSE", kPanel, kInk, kAccent, close_hover,
                  8.0);

      set_color(cr, kLine);
      cairo_set_line_width(cr, 1.0);
      cairo_move_to(cr, tx, oy + 32.0);
      cairo_line_to(cr, ox + ow - 8.0, oy + 32.0);
      cairo_stroke(cr);

      ty = oy + 50.0;
      draw_text(cr, tx, ty,
                "Bitwig records a track's INPUT, not a plugin's note output.",
                9.5, false, kInk);
      ty += 14.0;
      draw_text(cr, tx, ty,
                "This plugin already emits them on its \"Notes Out\" port, so",
                9.5, false, kInk);
      ty += 14.0;
      draw_text(cr, tx, ty,
                "route that output into a second track and record it.", 9.5,
                false, kInk);
      ty += 20.0;
      draw_text(cr, tx, ty, "STEPS", 9.5, true, kAccent2);
      ty += 14.0;
      const char *steps[] = {
          "1. Put \"rtpmidid bridge\" on the source track A.",
          "2. Create an empty instrument track B (no instrument needed).",
          "3. Set track B's Note/MIDI input to the output of track A's",
          "   \"rtpmidid bridge\" device (or a device after it).",
          "   If your Bitwig only shows track outputs, use track A's Note",
          "   output \"Send MIDI Notes To\" and choose track B instead.",
          "4. Arm track B and record.",
      };
      for (const char *step : steps) {
        draw_text(cr, tx, ty, step, 9.5, false, kInk);
        ty += 14.0;
      }
      ty += 8.0;
      draw_text(cr, tx, ty, "WHAT APPEARS ON NOTES OUT", 9.5, true, kAccent2);
      ty += 14.0;
      draw_text(cr, tx, ty, "- Source: notes received from the RTP-MIDI peer.",
                9.5, false, kMuted);
      ty += 14.0;
      draw_text(cr, tx, ty,
                "- Thru: host notes passed through the plugin unchanged.", 9.5,
                false, kMuted);
      ty += 14.0;
      draw_text(cr, tx, ty,
                "- Sink only sends host notes to the network, not locally.",
                9.5, false, kMuted);
      ty += 18.0;
      draw_text(cr, tx, ty, "OTHER CLAP-COMPATIBLE LINUX HOSTS", 9.5, true,
                kAccent2);
      ty += 14.0;
      draw_text(cr, tx, ty,
                "- REAPER: set record mode to \"Record: output (MIDI)\" (or "
                "route to track B).",
                9.0, false, kMuted);
      ty += 13.0;
      draw_text(
          cr, tx, ty,
          "- Qtractor: plugin MIDI cannot leave its MIDI bus; use a loopback.",
          9.0, false, kMuted);
      ty += 13.0;
      draw_text(cr, tx, ty,
                "- Zrythm/Carla: route the note/MIDI output port into a "
                "recordable track.",
                9.0, false, kMuted);
      ty += 18.0;
      draw_text(cr, tx, ty, "PRESS ESC OR CLICK CLOSE TO DISMISS.", 9.0, true,
                kAccent2);
    }

    cairo_restore(cr);

    if (window_cr && surface && back_surface) {
      cairo_set_source_surface(window_cr, back_surface, 0.0, 0.0);
      cairo_set_operator(window_cr, CAIRO_OPERATOR_SOURCE);
      cairo_paint(window_cr);
      cairo_surface_flush(surface);
      XFlush(display);
    }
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
  impl_->apply_initial_screen_size();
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
  if (impl_->created) {
    impl_->persist_window_size();
  }
  if (impl_->display) {
    // Closing the display releases the child window created on it.
    XCloseDisplay(impl_->display);
    impl_->display = nullptr;
  }
  impl_->window = 0;
  impl_->parent = 0;
  impl_->parent_width = 0;
  impl_->parent_height = 0;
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
  impl_->parent = Window(x11_parent);
  // Watch the host's embed window so we can follow a host that resizes it
  // directly (Bitwig) rather than driving the plugin resize API. This is
  // per-connection, so it does not disturb the host's own event mask.
  XSelectInput(impl_->display, impl_->parent, StructureNotifyMask);
  impl_->window = XCreateSimpleWindow(impl_->display, Window(x11_parent), 0, 0,
                                      impl_->width, impl_->height, 0, kBg, kBg);
  if (!impl_->window) {
    return false;
  }
  XStoreName(impl_->display, impl_->window, "rtpmidid bridge");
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
  impl_->persist_window_size();
  impl_->shown = false;
  return true;
}

bool gui_t::set_size(uint32_t width, uint32_t height) {
  width = std::clamp(width, kMinWidth, kMaxWidth);
  height = std::clamp(height, kMinHeight, kMaxHeight);
  // When embedded, the host's window is the source of truth for the child
  // size. Bitwig resizes its embed window directly during a drag and only
  // echoes the pre-resize size back through set_size(); in that case follow
  // the parent's actual size so the child does not oscillate between sizes.
  if (impl_->parent_width > 0 && impl_->parent_height > 0 &&
      (impl_->parent_width != width || impl_->parent_height != height)) {
    width = impl_->parent_width;
    height = impl_->parent_height;
  }
  if (impl_->resize_to(width, height)) {
    impl_->draw();
  }
  return true;
}

void gui_t::get_size(uint32_t &width, uint32_t &height) const {
  width = impl_->width;
  height = impl_->height;
}

bool gui_t::adjust_size(uint32_t &width, uint32_t &height) {
  width = std::clamp(width, kMinWidth, kMaxWidth);
  height = std::clamp(height, kMinHeight, kMaxHeight);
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
  impl_->flush_window_size();
}

bool gui_t::visible() const { return impl_->shown; }

} // namespace rtpmidid::clapsink

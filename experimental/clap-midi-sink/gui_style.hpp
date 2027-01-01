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

#include <chrono>
#include <cstdint>
#include <string>

#include <cairo/cairo.h>

#include "gui_layout.hpp"

namespace rtpmidid::clapsink {

// Palette and typography mirrored from the web control UI (www/ui/style.css):
// dark navy panels, orange accent, bright ink, muted blue-grey text, thin 1-2
// px outlines and square corners.
inline constexpr uint32_t kBg = 0x07142B;
inline constexpr uint32_t kPanel = 0x0B2144;
inline constexpr uint32_t kPanel2 = 0x102B57;
inline constexpr uint32_t kInk = 0xF7FBFF;
inline constexpr uint32_t kMuted = 0xA9BAD0;
inline constexpr uint32_t kAccent = 0xFF9B21;
inline constexpr uint32_t kAccent2 = 0xFFBD61;
inline constexpr uint32_t kLine = 0x6681A8;
inline constexpr uint32_t kDanger = 0xFF6969;
inline constexpr uint32_t kOk = 0x7DFFBD;
inline constexpr uint32_t kErrorBg = 0x2B0C12;

constexpr const char *kProjectUrl = "https://github.com/davidmoreno/rtpmidid";

/// Small, type-safe wrapper around the Cairo drawing calls used by the GUI.
class canvas_t {
public:
  explicit canvas_t(cairo_t *cr) : cr_(cr) {}

  cairo_t *raw() const { return cr_; }

  void set_color(uint32_t rgb);
  void set_rgba(double r, double g, double b, double a);
  void set_line_width(double line_width);

  void fill_rect(double x, double y, double width, double height,
                 uint32_t color);
  void fill_rect(const rect_t &rect, uint32_t color);
  void stroke_rect(double x, double y, double width, double height,
                   uint32_t color, double line_width = 1.0);
  void stroke_rect(const rect_t &rect, uint32_t color, double line_width = 1.0);
  void stroke_rect_dashed(const rect_t &rect, uint32_t color,
                          double line_width = 1.0);
  void draw_line(double x1, double y1, double x2, double y2, uint32_t color,
                 double line_width = 1.0);

  void draw_text(double x, double y, const std::string &text,
                 double size = 10.0, bool bold = false, uint32_t color = kInk);
  double text_width(const std::string &text, double size = 10.0,
                    bool bold = false);
  std::string truncate(const std::string &text, double size, double max_width);
  void draw_button(const rect_t &rect, const std::string &label, uint32_t bg,
                   uint32_t fg, uint32_t border, bool hover,
                   double font_size = 9.0);

  void save();
  void restore();
  void translate(double x, double y);
  void scale(double sx, double sy);
  void clip_rect(const rect_t &rect);
  void paint_rgba(double r, double g, double b, double a);

private:
  cairo_t *cr_;
};

uint32_t connection_color(uint32_t status);
std::string age_text(std::chrono::steady_clock::time_point then);
std::string upper_text(std::string value);

} // namespace rtpmidid::clapsink

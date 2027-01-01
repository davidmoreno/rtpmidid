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

#include "gui_style.hpp"

#include <cctype>
#include <cstdio>

namespace rtpmidid::clapsink {
namespace {
constexpr const char *kMonoFamily = "DejaVu Sans Mono";

void select_mono_font(cairo_t *cr, double size, bool bold) {
  cairo_select_font_face(cr, kMonoFamily, CAIRO_FONT_SLANT_NORMAL,
                         bold ? CAIRO_FONT_WEIGHT_BOLD
                              : CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, size);
}
} // namespace

void canvas_t::set_color(uint32_t rgb) {
  const double r = double((rgb >> 16) & 0xFF) / 255.0;
  const double g = double((rgb >> 8) & 0xFF) / 255.0;
  const double b = double(rgb & 0xFF) / 255.0;
  cairo_set_source_rgb(cr_, r, g, b);
}

void canvas_t::set_rgba(double r, double g, double b, double a) {
  cairo_set_source_rgba(cr_, r, g, b, a);
}

void canvas_t::set_line_width(double line_width) {
  cairo_set_line_width(cr_, line_width);
}

void canvas_t::fill_rect(double x, double y, double width, double height,
                         uint32_t color) {
  set_color(color);
  cairo_rectangle(cr_, x, y, width, height);
  cairo_fill(cr_);
}

void canvas_t::fill_rect(const rect_t &rect, uint32_t color) {
  fill_rect(rect.x, rect.y, rect.width, rect.height, color);
}

void canvas_t::stroke_rect(double x, double y, double width, double height,
                           uint32_t color, double line_width) {
  set_color(color);
  set_line_width(line_width);
  cairo_rectangle(cr_, x, y, width, height);
  cairo_stroke(cr_);
}

void canvas_t::stroke_rect(const rect_t &rect, uint32_t color,
                           double line_width) {
  stroke_rect(rect.x, rect.y, rect.width, rect.height, color, line_width);
}

void canvas_t::stroke_rect_dashed(const rect_t &rect, uint32_t color,
                                  double line_width) {
  set_color(color);
  set_line_width(line_width);
  const double dashes[] = {4.0, 3.0};
  cairo_set_dash(cr_, dashes, 2, 0.0);
  cairo_rectangle(cr_, rect.x, rect.y, rect.width, rect.height);
  cairo_stroke(cr_);
  cairo_set_dash(cr_, nullptr, 0, 0.0);
}

void canvas_t::draw_line(double x1, double y1, double x2, double y2,
                         uint32_t color, double line_width) {
  set_color(color);
  set_line_width(line_width);
  cairo_move_to(cr_, x1, y1);
  cairo_line_to(cr_, x2, y2);
  cairo_stroke(cr_);
}

void canvas_t::draw_text(double x, double y, const std::string &text,
                         double size, bool bold, uint32_t color) {
  set_color(color);
  select_mono_font(cr_, size, bold);
  cairo_move_to(cr_, x, y);
  cairo_show_text(cr_, text.c_str());
}

double canvas_t::text_width(const std::string &text, double size, bool bold) {
  select_mono_font(cr_, size, bold);
  cairo_text_extents_t extents{};
  cairo_text_extents(cr_, text.c_str(), &extents);
  return extents.x_advance;
}

std::string canvas_t::truncate(const std::string &text, double size,
                               double max_width) {
  if (text_width(text, size) <= max_width) {
    return text;
  }
  std::string shortened = text;
  while (!shortened.empty() &&
         text_width(shortened + "...", size) > max_width) {
    shortened.pop_back();
  }
  return shortened + "...";
}

void canvas_t::draw_button(const rect_t &rect, const std::string &label,
                           uint32_t bg, uint32_t fg, uint32_t border,
                           bool hover, double font_size) {
  fill_rect(rect, hover ? kAccent : bg);
  stroke_rect(rect, hover ? kAccent : border, 1.0);
  const double label_width = text_width(label, font_size, true);
  draw_text(rect.x + (rect.width - label_width) / 2.0,
            rect.y + rect.height / 2.0 + font_size * 0.36, label, font_size,
            true, hover ? kBg : fg);
}

void canvas_t::save() { cairo_save(cr_); }
void canvas_t::restore() { cairo_restore(cr_); }
void canvas_t::translate(double x, double y) { cairo_translate(cr_, x, y); }
void canvas_t::scale(double sx, double sy) { cairo_scale(cr_, sx, sy); }

void canvas_t::clip_rect(const rect_t &rect) {
  cairo_rectangle(cr_, rect.x, rect.y, rect.width, rect.height);
  cairo_clip(cr_);
}

void canvas_t::paint_rgba(double r, double g, double b, double a) {
  set_rgba(r, g, b, a);
  cairo_paint(cr_);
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

std::string upper_text(std::string value) {
  for (char &c : value) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  return value;
}

} // namespace rtpmidid::clapsink

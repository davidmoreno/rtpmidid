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

#include <algorithm>
#include <cstdint>

namespace rtpmidid::clapsink {

constexpr uint32_t kDefaultWidth = 540;
constexpr uint32_t kDefaultHeight = 584;
constexpr uint32_t kMinWidth = 360;
constexpr uint32_t kMinHeight = 374;
constexpr uint32_t kMaxWidth = 2160;
constexpr uint32_t kMaxHeight = 2240;

struct rect_t {
  double x = 0.0;
  double y = 0.0;
  double width = 0.0;
  double height = 0.0;

  double right() const { return x + width; }
  double bottom() const { return y + height; }

  bool contains(double px, double py) const {
    return px >= x && px <= right() && py >= y && py <= bottom();
  }

  bool contains_half_open_y(double px, double py) const {
    return px >= x && px <= right() && py >= y && py < bottom();
  }
};

struct view_transform_t {
  double scale = 1.0;
  double offset_x = 0.0;
  double offset_y = 0.0;

  static view_transform_t for_window(uint32_t width, uint32_t height);
  void to_logical(int window_x, int window_y, int &logical_x,
                  int &logical_y) const;
};

struct viewport_t {
  uint32_t width = kDefaultWidth;
  uint32_t height = kDefaultHeight;
  view_transform_t transform;
};

/// Geometry of the fixed 540x584 logical canvas. Resizing scales this canvas as
/// a whole instead of reflowing individual widgets.
class layout_t {
public:
  static constexpr int margin = 12;
  static constexpr int topbar_h = 36;
  static constexpr int intro_kicker_baseline = 53;
  static constexpr int intro_title_baseline = 80;
  static constexpr int status_y = 92;
  static constexpr int status_h = 140;
  static constexpr int list_y = 264;
  static constexpr int list_header_h = 28;
  static constexpr int row_height = 22;
  static constexpr int bottom_area_h = 132;
  static constexpr int footer_h = 24;
  static constexpr int manual_field_h = 24;
  static constexpr int channel_controls_h = 24;
  static constexpr int checkbox_size = 16;
  static constexpr int scrollbar_w = 10;

  int footer_y() const;
  int list_height() const;
  int list_content_y() const;
  int list_content_height() const;
  int max_visible_rows() const;

  rect_t status_panel() const;
  int status_inner_x() const;
  double status_inner_right() const;
  rect_t disconnect_button() const;
  rect_t project_link(double link_x, double link_baseline,
                      double text_width) const;

  rect_t list_panel() const;
  rect_t list_content() const;
  rect_t list_up_button() const;
  rect_t list_down_button() const;
  rect_t scroll_track() const;
  rect_t scroll_track_hit() const;
  rect_t endpoint_rows() const;
  rect_t endpoint_row(int row) const;
  rect_t endpoint_card(int row) const;

  rect_t channel_prev_button() const;
  rect_t channel_value_box() const;
  rect_t channel_next_button() const;

  rect_t behavior_box(int index) const;
  rect_t behavior_hit(int index) const;

  rect_t manual_block() const;
  rect_t manual_field() const;
  rect_t connect_button() const;

  rect_t footer() const;

  rect_t help_modal() const;
  rect_t help_toggle_button() const;
  rect_t help_close_button() const;
  rect_t help_button(bool help_visible) const;

private:
  int list_button_height() const { return 18; }
  int list_up_y() const { return list_y + 5; }
  int list_down_x() const { return int(kDefaultWidth) - margin - 8 - 42; }
  int list_up_x() const { return list_down_x() - 6 - 42; }
  int scroll_track_x() const {
    return int(kDefaultWidth) - margin - 8 - scrollbar_w;
  }
  int scroll_track_y() const { return list_content_y() + 4; }
  int scroll_track_height() const {
    return std::max(20, list_content_height() - 8);
  }
  int channel_row_y() const { return footer_y() - bottom_area_h + 4; }
  int channel_prev_x() const { return margin + 108; }
  int channel_value_x() const { return channel_prev_x() + 32; }
  int channel_next_x() const { return channel_value_x() + 100; }
  int checkbox_row_y() const { return footer_y() - bottom_area_h + 40; }
  int checkbox_x(int index) const { return margin + index * 120; }
  int manual_block_y() const { return footer_y() - 8 - 60; }
  int manual_field_x() const { return margin + 8; }
  int manual_field_y() const { return manual_block_y() + 28; }
  int connect_button_w() const { return 90; }
  int connect_button_x() const {
    return int(kDefaultWidth) - margin - 8 - connect_button_w();
  }
  int manual_field_w() const {
    return connect_button_x() - manual_field_x() - 8;
  }
};

} // namespace rtpmidid::clapsink

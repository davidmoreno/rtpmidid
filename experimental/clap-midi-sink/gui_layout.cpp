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

#include "gui_layout.hpp"

#include <algorithm>
#include <cmath>

namespace rtpmidid::clapsink {

view_transform_t view_transform_t::for_window(uint32_t width, uint32_t height) {
  const double sw = double(width) / double(kDefaultWidth);
  const double sh = double(height) / double(kDefaultHeight);
  view_transform_t transform;
  transform.scale = std::max(0.1, std::min(sw, sh));
  transform.offset_x =
      (double(width) - double(kDefaultWidth) * transform.scale) / 2.0;
  transform.offset_y =
      (double(height) - double(kDefaultHeight) * transform.scale) / 2.0;
  return transform;
}

void view_transform_t::to_logical(int window_x, int window_y, int &logical_x,
                                  int &logical_y) const {
  logical_x = int(std::lround((double(window_x) - offset_x) / scale));
  logical_y = int(std::lround((double(window_y) - offset_y) / scale));
}

int layout_t::footer_y() const { return int(kDefaultHeight) - footer_h; }

int layout_t::list_height() const {
  return std::max(40, footer_y() - list_y - bottom_area_h);
}

int layout_t::list_content_y() const { return list_y + list_header_h + 2; }

int layout_t::list_content_height() const {
  return std::max(16, list_height() - list_header_h - 4);
}

int layout_t::max_visible_rows() const {
  return std::max(1, (list_content_height() - 4) / row_height);
}

rect_t layout_t::status_panel() const {
  return {double(margin), double(status_y),
          double(kDefaultWidth) - 2.0 * margin, double(status_h)};
}

int layout_t::status_inner_x() const { return margin + 8; }

double layout_t::status_inner_right() const {
  return double(kDefaultWidth) - margin - 8.0;
}

rect_t layout_t::disconnect_button() const {
  return {double(kDefaultWidth) - margin - 8 - 86, double(status_y + 5), 86.0,
          20.0};
}

rect_t layout_t::project_link(double link_x, double link_baseline,
                              double text_width) const {
  return {link_x - 4.0, link_baseline - 10.0, text_width + 8.0, 14.0};
}

rect_t layout_t::list_panel() const {
  return {double(margin), double(list_y), double(kDefaultWidth) - 2.0 * margin,
          double(list_height())};
}

rect_t layout_t::list_content() const {
  return {double(margin + 2), double(list_content_y()),
          double(kDefaultWidth) - 2.0 * margin - 4.0,
          double(list_content_height())};
}

rect_t layout_t::list_up_button() const {
  return {double(list_up_x()), double(list_up_y()), 42.0,
          double(list_button_height())};
}

rect_t layout_t::list_down_button() const {
  return {double(list_down_x()), double(list_up_y()), 42.0,
          double(list_button_height())};
}

rect_t layout_t::scroll_track() const {
  return {double(scroll_track_x()), double(scroll_track_y()),
          double(scrollbar_w), double(scroll_track_height())};
}

rect_t layout_t::scroll_track_hit() const {
  return {double(scroll_track_x() - 4), double(scroll_track_y() - 2),
          double(scrollbar_w + 8), double(scroll_track_height() + 4)};
}

rect_t layout_t::endpoint_rows() const {
  return {double(margin + 6), double(list_content_y() + 2),
          double(scroll_track_x() - 4 - (margin + 6)),
          double(list_content_height() - 4)};
}

rect_t layout_t::endpoint_row(int row) const {
  const double row_y = double(list_content_y() + 2 + row * row_height);
  return {double(margin + 6), row_y,
          double(scroll_track_x() - 4 - (margin + 6)), double(row_height)};
}

rect_t layout_t::endpoint_card(int row) const {
  const rect_t row_rect = endpoint_row(row);
  return {row_rect.x, row_rect.y + 1.0, row_rect.width, double(row_height - 3)};
}

rect_t layout_t::channel_prev_button() const {
  return {double(channel_prev_x()), double(channel_row_y()), 28.0,
          double(channel_controls_h)};
}

rect_t layout_t::channel_value_box() const {
  return {double(channel_value_x()), double(channel_row_y()), 96.0,
          double(channel_controls_h)};
}

rect_t layout_t::channel_next_button() const {
  return {double(channel_next_x()), double(channel_row_y()), 28.0,
          double(channel_controls_h)};
}

rect_t layout_t::behavior_box(int index) const {
  return {double(checkbox_x(index)), double(checkbox_row_y()),
          double(checkbox_size), double(checkbox_size)};
}

rect_t layout_t::behavior_hit(int index) const {
  return {double(checkbox_x(index)), double(checkbox_row_y()), 96.0,
          double(checkbox_size)};
}

rect_t layout_t::manual_block() const {
  return {double(margin), double(manual_block_y()),
          double(kDefaultWidth) - 2.0 * margin, 60.0};
}

rect_t layout_t::manual_field() const {
  return {double(manual_field_x()), double(manual_field_y()),
          double(manual_field_w()), double(manual_field_h)};
}

rect_t layout_t::connect_button() const {
  return {double(connect_button_x()), double(manual_field_y()),
          double(connect_button_w()), double(manual_field_h)};
}

rect_t layout_t::footer() const {
  return {0.0, double(footer_y()), double(kDefaultWidth), double(footer_h)};
}

rect_t layout_t::help_modal() const {
  const double oy = double(topbar_h + 8);
  return {double(margin), oy, double(kDefaultWidth) - 2.0 * margin,
          double(kDefaultHeight) - oy - margin};
}

rect_t layout_t::help_toggle_button() const {
  return {double(kDefaultWidth) - margin - 20.0, 8.0, 20.0, 20.0};
}

rect_t layout_t::help_close_button() const {
  const rect_t modal = help_modal();
  return {modal.right() - 8.0 - 56.0, modal.y + 6.0, 56.0, 20.0};
}

rect_t layout_t::help_button(bool help_visible) const {
  return help_visible ? help_close_button() : help_toggle_button();
}

} // namespace rtpmidid::clapsink

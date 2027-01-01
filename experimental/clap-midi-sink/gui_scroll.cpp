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

#include "gui_scroll.hpp"

#include <algorithm>
#include <cmath>

namespace rtpmidid::clapsink {

int scrollbar_max_scroll(size_t endpoint_count, int visible_rows) {
  return std::max(0, int(endpoint_count) - visible_rows);
}

int clamp_scroll(int scroll, size_t endpoint_count, int visible_rows) {
  return std::clamp(scroll, 0,
                    scrollbar_max_scroll(endpoint_count, visible_rows));
}

scrollbar_geometry_t scrollbar_geometry(const layout_t &layout,
                                        size_t endpoint_count, int visible_rows,
                                        int scroll) {
  const double track_h = layout.scroll_track().height;
  const int max_scroll = scrollbar_max_scroll(endpoint_count, visible_rows);
  scrollbar_geometry_t geometry;
  if (endpoint_count == 0 || int(endpoint_count) <= visible_rows) {
    geometry.thumb_height = track_h;
  } else {
    const double total = double(endpoint_count);
    const double visible = double(std::min(visible_rows, int(endpoint_count)));
    geometry.thumb_height = std::clamp(track_h * (visible / total),
                                       std::min(24.0, track_h), track_h);
  }

  const double track_y = layout.scroll_track().y;
  if (max_scroll <= 0) {
    geometry.thumb_y = track_y;
    return geometry;
  }
  const double ratio =
      std::clamp(double(scroll) / double(max_scroll), 0.0, 1.0);
  geometry.thumb_y = track_y + (track_h - geometry.thumb_height) * ratio;
  return geometry;
}

int scroll_from_thumb_top(const layout_t &layout, size_t endpoint_count,
                          int visible_rows, double thumb_top) {
  const int max_scroll = scrollbar_max_scroll(endpoint_count, visible_rows);
  if (max_scroll <= 0) {
    return 0;
  }
  const rect_t track = layout.scroll_track();
  const double thumb_height =
      scrollbar_geometry(layout, endpoint_count, visible_rows, 0).thumb_height;
  const double travel = track.height - thumb_height;
  double ratio = 0.0;
  if (travel > 0.0) {
    ratio = (thumb_top - track.y) / travel;
  }
  ratio = std::clamp(ratio, 0.0, 1.0);
  return int(std::lround(ratio * max_scroll));
}

} // namespace rtpmidid::clapsink

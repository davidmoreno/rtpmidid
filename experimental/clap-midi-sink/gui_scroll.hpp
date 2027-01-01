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

#include <cstddef>

#include "gui_layout.hpp"

namespace rtpmidid::clapsink {

int scrollbar_max_scroll(size_t endpoint_count, int visible_rows);
int clamp_scroll(int scroll, size_t endpoint_count, int visible_rows);

struct scrollbar_geometry_t {
  double thumb_y = 0.0;
  double thumb_height = 0.0;
};

scrollbar_geometry_t scrollbar_geometry(const layout_t &layout,
                                        size_t endpoint_count, int visible_rows,
                                        int scroll);
int scroll_from_thumb_top(const layout_t &layout, size_t endpoint_count,
                          int visible_rows, double thumb_top);

} // namespace rtpmidid::clapsink

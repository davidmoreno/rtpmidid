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

#include <cstdint>
#include <optional>

#include <X11/Xlib.h>

namespace rtpmidid::clapsink {

struct window_size_t {
  uint32_t width = 0;
  uint32_t height = 0;
};

bool window_state_enabled();
std::optional<window_size_t> load_saved_window_size();
void save_window_size(window_size_t size);
window_size_t clamp_window_size(uint32_t width, uint32_t height);
window_size_t screen_aware_window_size(Display *display);

} // namespace rtpmidid::clapsink

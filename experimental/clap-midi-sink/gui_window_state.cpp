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

#include "gui_window_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

#include "gui_layout.hpp"

namespace rtpmidid::clapsink {
namespace {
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
double screen_dpi(Display *display) {
  const char *dpi_value = XGetDefault(display, "Xft", "dpi");
  if (!dpi_value || !*dpi_value) {
    return 96.0;
  }
  const double parsed = std::atof(dpi_value);
  if (parsed < 48.0 || parsed > 480.0) {
    return 96.0;
  }
  return parsed;
}

double initial_window_scale(double screen_w, double screen_h, double dpi) {
  const double resolution_scale =
      std::max(1.0, std::min(screen_w / 1920.0, screen_h / 1080.0));
  const double dpi_scale = std::clamp(dpi / 96.0, 1.0, 4.0);
  double scale = std::max(resolution_scale, dpi_scale);
  const double min_scale = std::max(double(kMinWidth) / kDefaultWidth,
                                    double(kMinHeight) / kDefaultHeight);
  scale = std::min(scale, screen_w * 0.85 / kDefaultWidth);
  scale = std::min(scale, screen_h * 0.85 / kDefaultHeight);
  return std::clamp(scale, min_scale, double(kMaxWidth) / kDefaultWidth);
}

} // namespace

bool window_state_enabled() {
  const char *value = std::getenv("RTPMIDID_CLAP_WINDOW_STATE");
  return !(value && *value && std::strcmp(value, "0") == 0);
}

std::optional<window_size_t> load_saved_window_size() {
  if (!window_state_enabled()) {
    return std::nullopt;
  }
  const auto path = window_state_path();
  if (path.empty()) {
    return std::nullopt;
  }
  std::ifstream in(path);
  if (!in) {
    return std::nullopt;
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
    return std::nullopt;
  }
  return clamp_window_size(saved_width, saved_height);
}

void save_window_size(window_size_t size) {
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
    out << "width=" << size.width << "\nheight=" << size.height << "\n";
  }
  std::filesystem::rename(tmp_path, path, ec);
  if (ec) {
    std::filesystem::remove(tmp_path, ec);
  }
}

window_size_t clamp_window_size(uint32_t width, uint32_t height) {
  return {std::clamp(width, kMinWidth, kMaxWidth),
          std::clamp(height, kMinHeight, kMaxHeight)};
}

window_size_t screen_aware_window_size(Display *display) {
  window_size_t size{kDefaultWidth, kDefaultHeight};
  if (!display) {
    return size;
  }
  const int screen = DefaultScreen(display);
  const double screen_w = double(DisplayWidth(display, screen));
  const double screen_h = double(DisplayHeight(display, screen));
  if (screen_w <= 0.0 || screen_h <= 0.0) {
    return size;
  }
  const double scale =
      initial_window_scale(screen_w, screen_h, screen_dpi(display));
  return {std::clamp(uint32_t(std::lround(double(kDefaultWidth) * scale)),
                     kMinWidth, kMaxWidth),
          std::clamp(uint32_t(std::lround(double(kDefaultHeight) * scale)),
                     kMinHeight, kMaxHeight)};
}

} // namespace rtpmidid::clapsink

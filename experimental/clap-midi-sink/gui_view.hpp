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

#include <array>
#include <string>

#include "gui_style.hpp"
#include "gui_types.hpp"

namespace rtpmidid::clapsink {

/// Renders the whole GUI onto the Cairo canvas from a snapshot and UI state.
class gui_view_t {
public:
  gui_view_t(canvas_t &canvas, const layout_t &layout, ui_state_t &state);

  void draw(const snapshot_t &snap, int channel,
            const std::array<bool, 3> &behavior_enabled,
            const viewport_t &viewport);

private:
  void draw_topbar(const snapshot_t &snap);
  void draw_intro();
  void draw_status_panel(const snapshot_t &snap);
  void draw_metric_row(double label_x, double value_x, double line_y,
                       const std::string &label, const std::string &value,
                       double value_max_w, uint32_t value_color, bool enabled);
  void draw_status_metrics(const snapshot_t &snap, double label_x,
                           double value_x, double value_max_w, bool enabled);
  void draw_status_activity(const snapshot_t &snap, double label_x,
                            bool enabled);
  void draw_status_error(const snapshot_t &snap, double inner_left,
                         double inner_right, double bottom_y, bool enabled);
  void draw_endpoint_list(const snapshot_t &snap);
  void draw_empty_endpoint_list(const snapshot_t &snap, const rect_t &content);
  void draw_discovery_unavailable(const rect_t &content);
  void draw_flatpak_command(const rect_t &box, double x, double y);
  void draw_endpoint_rows(const snapshot_t &snap);
  void draw_scrollbar(const snapshot_t &snap);
  void draw_channel_controls(int channel);
  void draw_behavior_checkboxes(const std::array<bool, 3> &enabled);
  void draw_manual_peer();
  void draw_footer();
  void draw_help_modal();
  void draw_help_intro(double tx, double &ty);
  void draw_help_notes_out(double tx, double &ty);
  void draw_help_other_hosts(double tx, double &ty);

  canvas_t &canvas_;
  const layout_t &layout_;
  ui_state_t &state_;
};

} // namespace rtpmidid::clapsink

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

#include "gui_view.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>

#include "gui_scroll.hpp"

#ifndef RTPMIDID_VERSION
#define RTPMIDID_VERSION "unknown"
#endif

namespace rtpmidid::clapsink {
namespace {
std::string target_text(const snapshot_t &snap) {
  if (!snap.has_target) {
    return "(none)";
  }
  if (!snap.target_name.empty()) {
    std::string text = "\"" + snap.target_name + "\"";
    if (!snap.target_host.empty()) {
      text += " (" + snap.target_host + ":" + snap.target_port + ")";
    } else {
      text += " (waiting for discovery)";
    }
    return text;
  }
  if (!snap.target_host.empty()) {
    return snap.target_host + ":" + snap.target_port;
  }
  return "(resolving)";
}

bool recent_activity(std::chrono::steady_clock::time_point then,
                     std::chrono::steady_clock::time_point now) {
  return then.time_since_epoch().count() != 0 &&
         now - then < std::chrono::milliseconds(500);
}
} // namespace

gui_view_t::gui_view_t(canvas_t &canvas, const layout_t &layout,
                       ui_state_t &state)
    : canvas_(canvas), layout_(layout), state_(state) {}

void gui_view_t::draw(const snapshot_t &snap, int channel,
                      const std::array<bool, 3> &behavior_enabled,
                      const viewport_t &viewport) {
  state_.visible_rows = layout_.max_visible_rows();
  state_.scroll =
      clamp_scroll(state_.scroll, snap.discovered.size(), state_.visible_rows);

  canvas_.fill_rect(0.0, 0.0, double(viewport.width), double(viewport.height),
                    kBg);
  canvas_.save();
  canvas_.translate(viewport.transform.offset_x, viewport.transform.offset_y);
  canvas_.scale(viewport.transform.scale, viewport.transform.scale);

  draw_topbar(snap);
  draw_intro();
  draw_status_panel(snap);
  draw_endpoint_list(snap);
  draw_scrollbar(snap);
  draw_channel_controls(channel);
  draw_behavior_checkboxes(behavior_enabled);
  draw_manual_peer();
  draw_footer();
  if (state_.help_visible) {
    draw_help_modal();
  }

  canvas_.restore();
}

void gui_view_t::draw_topbar(const snapshot_t &snap) {
  const double w = double(kDefaultWidth);
  canvas_.fill_rect(0.0, 0.0, w, double(layout_t::topbar_h), kInk);
  canvas_.fill_rect(0.0, double(layout_t::topbar_h - 4), w, 4.0, kAccent);

  double brand_x = double(layout_t::margin);
  const double brand_y = 22.0;
  const double brand_size = 12.5;
  canvas_.draw_text(brand_x, brand_y, "RTPMIDID", brand_size, true, kBg);
  brand_x += canvas_.text_width("RTPMIDID", brand_size, true);
  canvas_.draw_text(brand_x, brand_y, "/", brand_size, true, kAccent);
  brand_x += canvas_.text_width("/", brand_size, true);
  canvas_.draw_text(brand_x, brand_y, "BRIDGE", brand_size, true, kBg);
  brand_x += canvas_.text_width("BRIDGE", brand_size, true);

  const std::string version_text = std::string("v") + RTPMIDID_VERSION;
  const double version_w = canvas_.text_width(version_text, 8.5, true) + 10.0;
  canvas_.fill_rect(brand_x + 8.0, 9.0, version_w, 18.0, kAccent);
  canvas_.draw_text(brand_x + 13.0, 21.5, version_text, 8.5, true, kBg);

  const rect_t help_button = layout_.help_toggle_button();
  const bool help_hover = help_button.contains(state_.mouse_x, state_.mouse_y);
  canvas_.draw_button(help_button, "?", kInk, kBg, kBg, help_hover, 10.0);

  const std::string status_text = upper_text(snap.connection_string());
  const uint32_t status_color =
      connection_color(static_cast<uint32_t>(snap.connection));
  const double badge_w = canvas_.text_width(status_text, 8.5, true) + 12.0;
  const double badge_x = help_button.x - 8.0 - badge_w;
  canvas_.fill_rect(badge_x, 8.0, badge_w, 20.0, status_color);
  canvas_.draw_text(badge_x + 6.0, 22.0, status_text, 8.5, true, kBg);
}

void gui_view_t::draw_intro() {
  canvas_.draw_text(layout_t::margin, layout_t::intro_kicker_baseline,
                    "MIDI OVER NETWORK // CLAP MIDI BRIDGE", 8.5, true,
                    kAccent);
  canvas_.draw_text(layout_t::margin, layout_t::intro_title_baseline,
                    "RTP-MIDI PEER", 23.0, true, kInk);
}

void gui_view_t::draw_status_panel(const snapshot_t &snap) {
  const bool enabled = peer_connected(snap);
  const rect_t panel = layout_.status_panel();
  canvas_.fill_rect(panel, kPanel);
  canvas_.stroke_rect(panel, kLine, 2.0);

  const double inner_left = double(layout_.status_inner_x());
  const double inner_right = layout_.status_inner_right();
  canvas_.draw_text(inner_left, double(layout_t::status_y) + 18.0,
                    "CONNECTION // STATUS", 10.5, true,
                    enabled ? kAccent : kLine);

  const rect_t disconnect = layout_.disconnect_button();
  const bool disconnect_hover =
      enabled && disconnect.contains(state_.mouse_x, state_.mouse_y);
  canvas_.draw_button(disconnect, "DISCONNECT", kPanel, enabled ? kInk : kLine,
                      enabled ? kAccent : kLine, disconnect_hover, 8.0);
  canvas_.draw_line(inner_left, double(layout_t::status_y) + 27.0, inner_right,
                    double(layout_t::status_y) + 27.0, kLine);

  const double value_x = inner_left + 66.0;
  const double value_max_w = std::max(40.0, inner_right - value_x);
  draw_status_metrics(snap, inner_left, value_x, value_max_w, enabled);
  draw_status_activity(snap, inner_left, enabled);
  const double bottom_y = double(layout_t::status_y + layout_t::status_h) - 9.0;
  draw_status_error(snap, inner_left, inner_right, bottom_y, enabled);
}

void gui_view_t::draw_metric_row(double label_x, double value_x, double line_y,
                                 const std::string &label,
                                 const std::string &value, double value_max_w,
                                 uint32_t value_color, bool enabled) {
  constexpr double metric_size = 9.0;
  canvas_.draw_text(label_x, line_y, label, metric_size, true,
                    enabled ? kAccent2 : kLine);
  canvas_.draw_text(value_x, line_y,
                    canvas_.truncate(value, metric_size, value_max_w),
                    metric_size, false, enabled ? value_color : kLine);
}

void gui_view_t::draw_status_metrics(const snapshot_t &snap, double label_x,
                                     double value_x, double value_max_w,
                                     bool enabled) {
  constexpr double row_step = 17.0;
  double line_y = double(layout_t::status_y) + 44.0;

  draw_metric_row(label_x, value_x, line_y, "TARGET", target_text(snap),
                  value_max_w, snap.has_target ? kInk : kMuted, enabled);
  line_y += row_step;

  char latency[192];
  std::snprintf(latency, sizeof(latency),
                "last %.1fms // avg %.1fms // sd %.1fms", snap.latency_ms,
                snap.latency_avg_ms, snap.latency_stddev_ms);
  draw_metric_row(label_x, value_x, line_y, "LATENCY", latency, value_max_w,
                  kMuted, enabled);
  line_y += row_step;

  char journal[256];
  std::snprintf(journal, sizeof(journal),
                "loss %u // ooo %u // malformed %u // repairs %u/%u // guards "
                "%llu // jrnl %zu",
                snap.lost_packets, snap.out_of_order, snap.malformed,
                snap.notes_repaired_on, snap.notes_repaired_off,
                static_cast<unsigned long long>(snap.guard_packets),
                snap.journal_pending);
  const bool journal_bad =
      snap.lost_packets > 0 || snap.out_of_order > 0 || snap.malformed > 0;
  draw_metric_row(label_x, value_x, line_y, "JOURNAL", journal, value_max_w,
                  journal_bad ? kDanger : kMuted, enabled);
  line_y += row_step;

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
  draw_metric_row(label_x, value_x, line_y, "MIDI", midi_counts, value_max_w,
                  kMuted, enabled);
}

void gui_view_t::draw_status_activity(const snapshot_t &snap, double label_x,
                                      bool enabled) {
  constexpr double metric_size = 9.0;
  constexpr double dot = 7.0;
  const double activity_y = double(layout_t::status_y) + 114.0;
  const auto now = std::chrono::steady_clock::now();
  const bool tx_active = enabled && recent_activity(snap.last_midi_sent, now);
  const bool rx_active =
      enabled && recent_activity(snap.last_incoming_activity, now);

  canvas_.fill_rect(label_x, activity_y - 7.0, dot, dot,
                    tx_active ? kOk : kLine);
  canvas_.draw_text(label_x + 12.0, activity_y, "TX", metric_size, true,
                    enabled ? kAccent2 : kLine);
  canvas_.draw_text(label_x + 34.0, activity_y, age_text(snap.last_midi_sent),
                    metric_size, false, enabled ? kMuted : kLine);

  canvas_.fill_rect(label_x + 94.0, activity_y - 7.0, dot, dot,
                    rx_active ? kOk : kLine);
  canvas_.draw_text(label_x + 106.0, activity_y, "RX", metric_size, true,
                    enabled ? kAccent2 : kLine);
  canvas_.draw_text(label_x + 128.0, activity_y,
                    age_text(snap.last_incoming_activity), metric_size, false,
                    enabled ? kMuted : kLine);
}

void gui_view_t::draw_status_error(const snapshot_t &snap, double inner_left,
                                   double inner_right, double bottom_y,
                                   bool enabled) {
  if (snap.error.empty()) {
    return;
  }
  const double max_error_w = std::max(40.0, inner_right - inner_left);
  const std::string error_text = canvas_.truncate(snap.error, 8.5, max_error_w);
  const bool error_state = snap.connection == snapshot_t::connection_e::error;
  canvas_.draw_text(inner_left, bottom_y, error_text, 8.5,
                    enabled && error_state,
                    enabled ? (error_state ? kDanger : kAccent2) : kLine);
}

void gui_view_t::draw_endpoint_list(const snapshot_t &snap) {
  const rect_t panel = layout_.list_panel();
  canvas_.fill_rect(panel, kPanel);
  canvas_.stroke_rect(panel, kLine, 2.0);
  canvas_.draw_text(panel.x + 8.0, panel.y + 18.0,
                    "RTP-MIDI ENDPOINTS (" +
                        std::to_string(snap.discovered.size()) + ")",
                    10.0, true, kAccent);

  const rect_t up = layout_.list_up_button();
  const rect_t down = layout_.list_down_button();
  canvas_.draw_button(up, "UP", kPanel2, kInk, kLine,
                      up.contains(state_.mouse_x, state_.mouse_y), 8.0);
  canvas_.draw_button(down, "DOWN", kPanel2, kInk, kLine,
                      down.contains(state_.mouse_x, state_.mouse_y), 8.0);
  canvas_.draw_line(panel.x + 8.0, panel.y + layout_t::list_header_h,
                    panel.right() - 8.0, panel.y + layout_t::list_header_h,
                    kLine);

  const rect_t content = layout_.list_content();
  canvas_.save();
  canvas_.clip_rect(content);
  if (snap.discovered.empty()) {
    draw_empty_endpoint_list(snap, content);
  }
  draw_endpoint_rows(snap);
  canvas_.restore();
}

void gui_view_t::draw_empty_endpoint_list(const snapshot_t &snap,
                                          const rect_t &content) {
  if (!snap.discovery_active) {
    canvas_.draw_text(content.x + 8.0, content.y + 20.0,
                      "mDNS discovery disabled. Enter a manual peer below.",
                      9.5, false, kMuted);
    return;
  }
  if (!snap.discovery_ready) {
    draw_discovery_unavailable(content);
    return;
  }
  canvas_.draw_text(content.x + 8.0, content.y + 20.0,
                    "No endpoints discovered yet. Enter a manual peer below.",
                    9.5, false, kMuted);
}

void gui_view_t::draw_discovery_unavailable(const rect_t &content) {
  const rect_t box{content.x + 6.0, content.y + 4.0,
                   std::max(40.0, content.width - 12.0),
                   std::max(40.0, content.height - 8.0)};
  canvas_.fill_rect(box, kErrorBg);
  canvas_.stroke_rect(box, kDanger, 2.0);
  double ty = box.y + 18.0;
  const double tx = box.x + 10.0;
  canvas_.draw_text(tx, ty, "mDNS DISCOVERY UNAVAILABLE (FLATPAK SANDBOX)", 9.5,
                    true, kDanger);
  ty += 15.0;
  canvas_.draw_text(
      tx, ty, "Bitwig's Flatpak sandbox has no access to the system D-Bus.",
      9.0, false, kInk);
  ty += 13.0;
  canvas_.draw_text(
      tx, ty, "Avahi uses the system D-Bus to discover RTP-MIDI endpoints,",
      9.0, false, kInk);
  ty += 13.0;
  canvas_.draw_text(tx, ty,
                    "so discovery cannot work until the permission is granted.",
                    9.0, false, kInk);
  ty += 17.0;
  canvas_.draw_text(tx, ty, "Run this on the host, then restart Bitwig:", 9.0,
                    true, kAccent2);
  ty += 8.0;
  draw_flatpak_command(box, tx, ty);
  ty += 45.0;
  canvas_.draw_text(tx, ty,
                    "Manual host:port entry below still works without it.", 9.0,
                    false, kMuted);
}

void gui_view_t::draw_flatpak_command(const rect_t &box, double x, double y) {
  const rect_t command_box{x, y, std::max(20.0, box.width - 20.0), 34.0};
  canvas_.fill_rect(command_box, kBg);
  canvas_.stroke_rect(command_box, kLine);
  canvas_.draw_text(command_box.x + 6.0, y + 13.0,
                    "flatpak override --user --system-talk-name=", 8.5, false,
                    kAccent2);
  canvas_.draw_text(command_box.x + 6.0, y + 26.0,
                    "  org.freedesktop.Avahi com.bitwig.BitwigStudio", 8.5,
                    false, kAccent2);
}

void gui_view_t::draw_endpoint_rows(const snapshot_t &snap) {
  for (int row = 0; row < state_.visible_rows; row++) {
    const int index = state_.scroll + row;
    if (index < 0 || size_t(index) >= snap.discovered.size()) {
      break;
    }
    const auto &endpoint = snap.discovered[size_t(index)];
    const rect_t row_rect = layout_.endpoint_row(row);
    const rect_t card = layout_.endpoint_card(row);
    const bool is_target = snap.has_target &&
                           endpoint.address == snap.target_host &&
                           std::to_string(endpoint.port) == snap.target_port;
    const bool hover =
        row_rect.contains_half_open_y(state_.mouse_x, state_.mouse_y);
    canvas_.fill_rect(card, is_target ? kBg : kPanel2);
    canvas_.stroke_rect(card, is_target ? kAccent : (hover ? kAccent : kLine),
                        is_target ? 2.0 : 1.0);
    const std::string address =
        endpoint.address + ":" + std::to_string(endpoint.port);
    const double address_w = canvas_.text_width(address, 8.5);
    const double name_max_w = std::max(20.0, card.width - address_w - 26.0);
    canvas_.draw_text(card.x + 8.0, row_rect.y + 15.0,
                      canvas_.truncate(endpoint.name, 9.5, name_max_w), 9.5,
                      true, kInk);
    canvas_.draw_text(card.x + card.width - address_w - 8.0, row_rect.y + 15.0,
                      address, 8.5, false, is_target ? kAccent2 : kMuted);
  }
}

void gui_view_t::draw_scrollbar(const snapshot_t &snap) {
  const rect_t track = layout_.scroll_track();
  const int max_scroll =
      scrollbar_max_scroll(snap.discovered.size(), state_.visible_rows);
  const bool hover =
      state_.scrollbar_dragging ||
      layout_.scroll_track_hit().contains(state_.mouse_x, state_.mouse_y);
  canvas_.fill_rect(track, kBg);
  canvas_.stroke_rect(track, (max_scroll > 0 && hover) ? kAccent : kLine, 1.0);

  const scrollbar_geometry_t geometry = scrollbar_geometry(
      layout_, snap.discovered.size(), state_.visible_rows, state_.scroll);
  uint32_t thumb_color = kLine;
  if (max_scroll > 0) {
    thumb_color = (hover || state_.scrollbar_dragging) ? kAccent2 : kAccent;
  }
  canvas_.fill_rect(track.x + 2.0, geometry.thumb_y,
                    double(layout_t::scrollbar_w - 4), geometry.thumb_height,
                    thumb_color);
}

void gui_view_t::draw_channel_controls(int channel) {
  const rect_t prev = layout_.channel_prev_button();
  const rect_t value = layout_.channel_value_box();
  const rect_t next = layout_.channel_next_button();
  canvas_.draw_text(layout_t::margin, prev.y + 16.0, "OUTPUT CHANNEL", 9.0,
                    true, kAccent2);
  canvas_.draw_button(prev, "<", kPanel2, kInk, kLine,
                      prev.contains(state_.mouse_x, state_.mouse_y), 10.0);
  canvas_.fill_rect(value, kBg);
  canvas_.stroke_rect(
      value, value.contains(state_.mouse_x, state_.mouse_y) ? kAccent : kLine,
      1.0);
  const std::string channel_text =
      channel == 0 ? "AS PLAYED" : ("CHANNEL " + std::to_string(channel));
  const double channel_text_w = canvas_.text_width(channel_text, 9.0, true);
  canvas_.draw_text(value.x + (value.width - channel_text_w) / 2.0,
                    prev.y + 16.0, channel_text, 9.0, true, kInk);
  canvas_.draw_button(next, ">", kPanel2, kInk, kLine,
                      next.contains(state_.mouse_x, state_.mouse_y), 10.0);
}

void gui_view_t::draw_behavior_checkboxes(const std::array<bool, 3> &enabled) {
  const char *labels[3] = {"SINK", "SOURCE", "THRU"};
  for (int i = 0; i < 3; i++) {
    const rect_t box = layout_.behavior_box(i);
    const bool on = enabled[size_t(i)];
    const bool hover =
        layout_.behavior_hit(i).contains(state_.mouse_x, state_.mouse_y);
    canvas_.fill_rect(box, on ? kAccent : kBg);
    canvas_.stroke_rect(box, on ? kAccent : (hover ? kAccent : kLine),
                        on ? 2.0 : 1.0);
    if (on) {
      canvas_.set_color(kBg);
      canvas_.set_line_width(2.0);
      cairo_t *cr = canvas_.raw();
      cairo_move_to(cr, box.x + 3.5, box.y + 8.5);
      cairo_line_to(cr, box.x + 6.5, box.y + 11.5);
      cairo_line_to(cr, box.x + 12.5, box.y + 4.5);
      cairo_stroke(cr);
    }
    canvas_.draw_text(box.x + 22.0, box.y + 12.0, labels[i], 9.0, true,
                      on ? kInk : kMuted);
  }
}

void gui_view_t::draw_manual_peer() {
  const rect_t block = layout_.manual_block();
  const rect_t field = layout_.manual_field();
  canvas_.fill_rect(block, kPanel2);
  canvas_.stroke_rect_dashed(block, kAccent);

  canvas_.draw_text(field.x, field.y - 8.0, "MANUAL PEER (HOST:PORT)", 8.5,
                    true, kAccent2);
  if (!state_.manual_error.empty()) {
    const double error_w = canvas_.text_width(state_.manual_error, 8.5, true);
    canvas_.draw_text(block.right() - 8.0 - error_w, field.y - 8.0,
                      state_.manual_error, 8.5, true, kDanger);
  }
  canvas_.fill_rect(field, kBg);
  canvas_.stroke_rect(field, state_.manual_focused ? kAccent : kLine,
                      state_.manual_focused ? 2.0 : 1.0);
  const std::string field_text =
      state_.manual_text.empty() ? "192.168.1.33:5004" : state_.manual_text;
  canvas_.draw_text(field.x + 8.0, field.y + 16.0, field_text, 9.5, false,
                    state_.manual_text.empty() ? kMuted : kInk);
  if (state_.manual_focused) {
    const double cursor_x =
        field.x + 8.0 + canvas_.text_width(state_.manual_text, 9.5);
    canvas_.draw_line(cursor_x, field.y + 5.0, cursor_x, field.y + 19.0,
                      kAccent, 1.5);
  }
  const rect_t connect = layout_.connect_button();
  canvas_.draw_button(connect, "CONNECT", kPanel, kInk, kAccent,
                      connect.contains(state_.mouse_x, state_.mouse_y), 9.0);
}

void gui_view_t::draw_footer() {
  const rect_t footer = layout_.footer();
  canvas_.fill_rect(footer, kPanel);
  canvas_.draw_line(0.0, footer.y, double(kDefaultWidth), footer.y, kLine);

  constexpr double link_size = 8.5;
  const double link_baseline = footer.y + 16.0;
  const double url_w = canvas_.text_width(kProjectUrl, link_size);
  const double link_x = footer.right() - layout_t::margin - url_w;
  state_.link_hit_rect = layout_.project_link(link_x, link_baseline, url_w);
  const bool hover =
      state_.link_hit_rect.contains(state_.mouse_x, state_.mouse_y);
  canvas_.draw_text(link_x, link_baseline, kProjectUrl, link_size, false,
                    hover ? kAccent2 : kAccent);
}

void gui_view_t::draw_help_modal() {
  canvas_.paint_rgba(2.0 / 255.0, 8.0 / 255.0, 20.0 / 255.0, 0.86);

  const rect_t modal = layout_.help_modal();
  canvas_.set_rgba(0.0, 0.0, 0.0, 0.5);
  cairo_t *cr = canvas_.raw();
  cairo_rectangle(cr, modal.x + 6.0, modal.y + 6.0, modal.width, modal.height);
  cairo_fill(cr);
  canvas_.fill_rect(modal, kPanel);
  canvas_.stroke_rect(modal, kAccent, 2.0);

  const double tx = modal.x + 12.0;
  canvas_.draw_text(tx, modal.y + 22.0,
                    "RECORDING EMITTED NOTES IN BITWIG STUDIO", 10.5, true,
                    kAccent);

  const rect_t close = layout_.help_close_button();
  canvas_.draw_button(close, "CLOSE", kPanel, kInk, kAccent,
                      close.contains(state_.mouse_x, state_.mouse_y), 8.0);
  canvas_.draw_line(tx, modal.y + 32.0, modal.right() - 8.0, modal.y + 32.0,
                    kLine);

  double ty = modal.y + 50.0;
  draw_help_intro(tx, ty);
  draw_help_notes_out(tx, ty);
  draw_help_other_hosts(tx, ty);
  canvas_.draw_text(tx, ty, "PRESS ESC OR CLICK CLOSE TO DISMISS.", 9.0, true,
                    kAccent2);
}

void gui_view_t::draw_help_intro(double tx, double &ty) {
  canvas_.draw_text(
      tx, ty, "Bitwig records a track's INPUT, not a plugin's note output.",
      9.5, false, kInk);
  ty += 14.0;
  canvas_.draw_text(
      tx, ty, "This plugin already emits them on its \"Notes Out\" port, so",
      9.5, false, kInk);
  ty += 14.0;
  canvas_.draw_text(tx, ty,
                    "route that output into a second track and record it.", 9.5,
                    false, kInk);
  ty += 20.0;
  canvas_.draw_text(tx, ty, "STEPS", 9.5, true, kAccent2);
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
    canvas_.draw_text(tx, ty, step, 9.5, false, kInk);
    ty += 14.0;
  }
  ty += 8.0;
}

void gui_view_t::draw_help_notes_out(double tx, double &ty) {
  canvas_.draw_text(tx, ty, "WHAT APPEARS ON NOTES OUT", 9.5, true, kAccent2);
  ty += 14.0;
  canvas_.draw_text(tx, ty, "- Source: notes received from the RTP-MIDI peer.",
                    9.5, false, kMuted);
  ty += 14.0;
  canvas_.draw_text(tx, ty,
                    "- Thru: host notes passed through the plugin unchanged.",
                    9.5, false, kMuted);
  ty += 14.0;
  canvas_.draw_text(tx, ty,
                    "- Sink only sends host notes to the network, not locally.",
                    9.5, false, kMuted);
  ty += 18.0;
}

void gui_view_t::draw_help_other_hosts(double tx, double &ty) {
  canvas_.draw_text(tx, ty, "OTHER CLAP-COMPATIBLE LINUX HOSTS", 9.5, true,
                    kAccent2);
  ty += 14.0;
  canvas_.draw_text(
      tx, ty,
      "- REAPER: set record mode to \"Record: output (MIDI)\" (or route to "
      "track B).",
      9.0, false, kMuted);
  ty += 13.0;
  canvas_.draw_text(
      tx, ty,
      "- Qtractor: plugin MIDI cannot leave its MIDI bus; use a loopback.", 9.0,
      false, kMuted);
  ty += 13.0;
  canvas_.draw_text(
      tx, ty,
      "- Zrythm/Carla: route the note/MIDI output port into a recordable "
      "track.",
      9.0, false, kMuted);
  ty += 18.0;
}

} // namespace rtpmidid::clapsink

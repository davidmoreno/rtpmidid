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

#include "gui.hpp"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>

#include "gui_input.hpp"
#include "gui_layout.hpp"
#include "gui_style.hpp"
#include "gui_view.hpp"
#include "gui_window_state.hpp"

namespace rtpmidid::bridge {

struct gui_t::impl_t {
  Display *display = nullptr;
  Window window = 0;
  Window parent = 0;         // host-provided embed window (tracked for resize)
  uint32_t parent_width = 0; // last known size of the embed parent
  uint32_t parent_height = 0;
  cairo_surface_t *surface = nullptr; // X11 window surface
  cairo_t *window_cr = nullptr;       // blit context for the window surface
  cairo_surface_t *back_surface = nullptr; // image back buffer
  cairo_t *cr = nullptr;                   // drawing context on back_surface

  viewport_t viewport;
  bool created = false;
  bool shown = false;
  bool has_saved_size = false;
  bool window_size_dirty = false;
  std::chrono::steady_clock::time_point window_size_dirty_since{};

  layout_t layout;
  ui_state_t state;
  gui_callbacks_t callbacks;
  gui_input_t input{layout, state, callbacks};

  impl_t() {
    if (const auto saved = load_saved_window_size()) {
      viewport.width = saved->width;
      viewport.height = saved->height;
      has_saved_size = true;
    }
  }

  void mark_window_size_dirty() {
    window_size_dirty = true;
    window_size_dirty_since = std::chrono::steady_clock::now();
  }

  void persist_window_size() {
    if (!window_state_enabled()) {
      return;
    }
    save_window_size({viewport.width, viewport.height});
    window_size_dirty = false;
  }

  void flush_window_size() {
    if (!window_size_dirty) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - window_size_dirty_since < std::chrono::milliseconds(300)) {
      return;
    }
    persist_window_size();
  }

  void apply_initial_screen_size() {
    if (!display || has_saved_size) {
      return;
    }
    const window_size_t size = screen_aware_window_size(display);
    viewport.width = size.width;
    viewport.height = size.height;
  }

  void update_transform() {
    viewport.transform =
        view_transform_t::for_window(viewport.width, viewport.height);
  }

  void update_mouse(int window_x, int window_y) {
    update_transform();
    viewport.transform.to_logical(window_x, window_y, state.mouse_x,
                                  state.mouse_y);
  }

  void create_back_buffer() {
    if (cr) {
      cairo_destroy(cr);
      cr = nullptr;
    }
    if (back_surface) {
      cairo_surface_destroy(back_surface);
      back_surface = nullptr;
    }
    update_transform();
    back_surface = cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32, int(viewport.width), int(viewport.height));
    cr = cairo_create(back_surface);
  }

  // Resize the child window to new_width x new_height. Does NOT paint; the
  // caller repaints (set_size() paints immediately, on_timer() paints once
  // after draining events so a resize drag does not redraw per event).
  // Returns true if the size actually changed.
  bool resize_to(uint32_t new_width, uint32_t new_height) {
    if (new_width == 0 || new_height == 0) {
      return false;
    }
    if (new_width == viewport.width && new_height == viewport.height) {
      return false;
    }
    viewport.width = new_width;
    viewport.height = new_height;
    mark_window_size_dirty();
    if (display && window) {
      XResizeWindow(display, window, viewport.width, viewport.height);
      if (surface) {
        cairo_xlib_surface_set_size(surface, int(viewport.width),
                                    int(viewport.height));
      }
      create_back_buffer();
    }
    return true;
  }

  void destroy_window_resources() {
    if (cr) {
      cairo_destroy(cr);
      cr = nullptr;
    }
    if (back_surface) {
      cairo_surface_destroy(back_surface);
      back_surface = nullptr;
    }
    if (window_cr) {
      cairo_destroy(window_cr);
      window_cr = nullptr;
    }
    if (surface) {
      cairo_surface_destroy(surface);
      surface = nullptr;
    }
    window = 0;
    parent = 0;
    parent_width = 0;
    parent_height = 0;
    shown = false;
  }

  void handle_event(const XEvent &event) {
    switch (event.type) {
    case ConfigureNotify:
      if (event.xconfigure.window == parent) {
        // Some hosts (Bitwig on Linux) resize their embed window directly
        // during an interactive resize instead of calling the plugin resize
        // API, and X11 does not auto-resize a child when its parent changes
        // size. Mirror the parent's new size onto our child window so the
        // GUI follows the host's resize.
        parent_width = uint32_t(event.xconfigure.width);
        parent_height = uint32_t(event.xconfigure.height);
        resize_to(parent_width, parent_height);
      }
      // The child's own ConfigureNotify is intentionally ignored: the child
      // is only resized by set_size() or the parent mirror above, both of
      // which already update the size.
      break;
    case DestroyNotify:
      if (event.xdestroywindow.window == parent ||
          event.xdestroywindow.window == window) {
        // The host destroy the embed window (or destroyed the child through
        // its parent). Drop our drawable immediately: drawing to a destroyed
        // Window raises BadDrawable, which Xlib's default handler turns into
        // a host process exit.
        destroy_window_resources();
      }
      break;
    case ButtonPress:
      update_mouse(event.xbutton.x, event.xbutton.y);
      input.handle_button_press(display, window, state.mouse_x, state.mouse_y,
                                event.xbutton.button);
      break;
    case ButtonRelease:
      update_mouse(event.xbutton.x, event.xbutton.y);
      input.handle_mouse_release(display);
      break;
    case MotionNotify:
      update_mouse(event.xmotion.x, event.xmotion.y);
      input.handle_mouse_move();
      break;
    case KeyPress:
      input.handle_key_press(event.xkey);
      break;
    default:
      break;
    }
  }

  void draw() {
    if (!cr || !display) {
      return;
    }
    const snapshot_t snap = input.current_snapshot();
    std::array<bool, 3> behaviors{};
    for (int i = 0; i < 3; i++) {
      behaviors[size_t(i)] = input.behavior_enabled(i);
    }
    update_transform();
    canvas_t canvas(cr);
    gui_view_t view(canvas, layout, state);
    view.draw(snap, input.current_channel(), behaviors, viewport);

    if (window_cr && surface && back_surface) {
      cairo_set_source_surface(window_cr, back_surface, 0.0, 0.0);
      cairo_set_operator(window_cr, CAIRO_OPERATOR_SOURCE);
      cairo_paint(window_cr);
      cairo_surface_flush(surface);
      XFlush(display);
    }
  }
};

gui_t::gui_t() : impl_(std::make_unique<impl_t>()) {}
gui_t::~gui_t() { destroy(); }

void gui_t::set_callbacks(connect_callback_t on_connect,
                          disconnect_callback_t on_disconnect) {
  impl_->callbacks.on_connect = std::move(on_connect);
  impl_->callbacks.on_disconnect = std::move(on_disconnect);
}

void gui_t::set_channel_callbacks(channel_getter_t getter,
                                  channel_setter_t setter) {
  impl_->callbacks.channel_getter = std::move(getter);
  impl_->callbacks.channel_setter = std::move(setter);
}

void gui_t::set_behavior_callbacks(behavior_getter_t getter,
                                   behavior_setter_t setter) {
  impl_->callbacks.behavior_getter = std::move(getter);
  impl_->callbacks.behavior_setter = std::move(setter);
}

void gui_t::set_snapshot_callback(snapshot_getter_t getter) {
  impl_->callbacks.snapshot_getter = std::move(getter);
}

bool gui_t::is_api_supported(const char *api, bool is_floating) {
  return api != nullptr && !is_floating && std::strcmp(api, "x11") == 0;
}

bool gui_t::create(const char *api, bool is_floating) {
  if (!is_api_supported(api, is_floating)) {
    return false;
  }
  if (impl_->display != nullptr) {
    return true;
  }
  impl_->display = XOpenDisplay(nullptr);
  if (!impl_->display) {
    return false;
  }
  impl_->apply_initial_screen_size();
  impl_->created = true;
  return true;
}

void gui_t::destroy() {
  if (!impl_) {
    return;
  }
  if (impl_->created) {
    impl_->persist_window_size();
  }
  impl_->destroy_window_resources();
  if (impl_->display) {
    // Closing the display releases the child window created on it.
    XCloseDisplay(impl_->display);
    impl_->display = nullptr;
  }
  impl_->created = false;
}

bool gui_t::set_parent(unsigned long x11_parent) {
  if (!impl_->display) {
    return false;
  }
  if (x11_parent == 0) {
    // Unparent: release our child window; a later set_parent() can recreate
    // it for a new host window.
    impl_->destroy_window_resources();
    return true;
  }
  if (impl_->window != 0) {
    if (impl_->parent == Window(x11_parent)) {
      return true;
    }
    impl_->parent = Window(x11_parent);
    impl_->parent_width = 0;
    impl_->parent_height = 0;
    XSelectInput(impl_->display, impl_->parent, StructureNotifyMask);
    XReparentWindow(impl_->display, impl_->window, impl_->parent, 0, 0);
    XFlush(impl_->display);
    return true;
  }
  const int screen = DefaultScreen(impl_->display);
  impl_->parent = Window(x11_parent);
  impl_->parent_width = 0;
  impl_->parent_height = 0;
  // Watch the host's embed window so we can follow a host that resizes it
  // directly (Bitwig) rather than driving the plugin resize API. This is
  // per-connection, so it does not disturb the host's own event mask.
  XSelectInput(impl_->display, impl_->parent, StructureNotifyMask);
  impl_->window = XCreateSimpleWindow(impl_->display, Window(x11_parent), 0, 0,
                                      impl_->viewport.width,
                                      impl_->viewport.height, 0, kBg, kBg);
  if (!impl_->window) {
    return false;
  }
  XStoreName(impl_->display, impl_->window, "rtpmidid bridge");
  XSelectInput(impl_->display, impl_->window,
               ExposureMask | StructureNotifyMask | ButtonPressMask |
                   ButtonReleaseMask | PointerMotionMask | KeyPressMask);
  impl_->surface = cairo_xlib_surface_create(
      impl_->display, impl_->window, DefaultVisual(impl_->display, screen),
      int(impl_->viewport.width), int(impl_->viewport.height));
  impl_->window_cr = cairo_create(impl_->surface);
  impl_->create_back_buffer();
  impl_->draw();
  return true;
}

bool gui_t::show() {
  if (!impl_->display || !impl_->window) {
    return false;
  }
  XMapWindow(impl_->display, impl_->window);
  impl_->shown = true;
  impl_->draw();
  return true;
}

bool gui_t::hide() {
  if (!impl_->display || !impl_->window) {
    return false;
  }
  XUnmapWindow(impl_->display, impl_->window);
  XFlush(impl_->display);
  impl_->persist_window_size();
  impl_->shown = false;
  return true;
}

bool gui_t::set_size(uint32_t width, uint32_t height) {
  const window_size_t clamped = clamp_window_size(width, height);
  width = clamped.width;
  height = clamped.height;
  // When embedded, the host's window is the source of truth for the child
  // size. Bitwig resizes its embed window directly during a drag and only
  // echoes the pre-resize size back through set_size(); in that case follow
  // the parent's actual size so the child does not oscillate between sizes.
  if (impl_->parent_width > 0 && impl_->parent_height > 0 &&
      (impl_->parent_width != width || impl_->parent_height != height)) {
    width = impl_->parent_width;
    height = impl_->parent_height;
  }
  if (impl_->resize_to(width, height)) {
    impl_->draw();
  }
  return true;
}

void gui_t::get_size(uint32_t &width, uint32_t &height) const {
  width = impl_->viewport.width;
  height = impl_->viewport.height;
}

bool gui_t::adjust_size(uint32_t &width, uint32_t &height) {
  const window_size_t clamped = clamp_window_size(width, height);
  width = clamped.width;
  height = clamped.height;
  return true;
}

void gui_t::on_timer() {
  if (!impl_->display || !impl_->window || !impl_->shown) {
    return;
  }
  while (XPending(impl_->display) > 0) {
    XEvent event{};
    XNextEvent(impl_->display, &event);
    impl_->handle_event(event);
  }
  impl_->draw();
  impl_->flush_window_size();
}

bool gui_t::visible() const { return impl_->shown; }

} // namespace rtpmidid::bridge

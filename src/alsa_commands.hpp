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

#include "json.hpp"

namespace rtpmididns {
class control_socket_t;

/// List ALSA sequencer clients, ports, capabilities and connections, with
/// daemon-owned ports tagged with their role (network export, remote peer...).
json_t alsa_list(control_socket_t &control, const json_t &params);

/// Connect two ALSA sequencer ports. By default connects both directions, or
/// as many directions as the ports permit.
json_t alsa_connect(control_socket_t &control, const json_t &params);

/// Disconnect two ALSA sequencer ports. By default disconnects both directions.
json_t alsa_disconnect(control_socket_t &control, const json_t &params);
} // namespace rtpmididns

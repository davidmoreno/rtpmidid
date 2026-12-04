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

#include <sys/types.h>

#include "midi_normalizer.hpp"
#include "rtpmidid/logger.hpp"
#include "rtpmidid/packet.hpp"

// do nothing
#define DEBUG0(...)

namespace rtpmididns {
midi_normalizer_t::midi_normalizer_t() {
  m_buffer.reserve(4); // optimistic about no SysEX in this case, son only quite
                       // small packets
}

midi_normalizer_t::~midi_normalizer_t() {}

void midi_normalizer_t::normalize_stream(
    const rtpmidid::packet_t &packet,
    std::function<void(const rtpmidid::packet_t &)> callback) {
  DEBUG0("Input packet: {}", packet.to_string());
  size_t offset = 0;
  while (offset < packet.get_size()) {
    uint8_t byte = packet.get_uint8(offset);
    parse_midi_byte(byte, callback);
    offset++;
  }
}

void midi_normalizer_t::parse_midi_byte(
    const uint8_t byte,
    std::function<void(const rtpmidid::packet_t &)> callback) {
  DEBUG0("Parsing byte: 0x{:02X}", byte);

  // System Real-Time messages (0xF8..0xFF) may appear anywhere, even between
  // the data octets of another command or inside a SysEx, and they do not
  // change the running status or the SysEx state (MIDI 1.0). A raw MIDI device
  // that sends MIDI clock interleaved with notes is the normal case, so they
  // must be forwarded at once instead of being buffered.
  if (byte >= 0xF8) {
    if (byte == 0xF9 || byte == 0xFD) {
      return; // Undefined real-time messages: nothing to send.
    }
    // The callback consumes the packet synchronously, so a stack octet is
    // enough and it does not disturb a pending command in m_buffer.
    uint8_t status = byte;
    rtpmidid::packet_t packet(&status, 1);
    callback(packet);
    return;
  }

  if (waiting_for_size == 0) {
    DEBUG0("Waiting for SysEx end");
    if (byte == 0xF0) {
      // A new SysEx before the previous one ended: drop the unfinished one.
      m_buffer.assign(1, byte);
      return;
    }
    m_buffer.push_back(byte);
    if (byte == 0xF7) {
      DEBUG0("SysEx end");
      rtpmidid::packet_t packet(m_buffer.data(), m_buffer.size());
      callback(packet);
      m_buffer.clear();
      waiting_for_size = -1;
    }
    return;
  }

  if (byte & 0x80) {
    // A status octet always starts a new command. Anything buffered was an
    // incomplete command (a lost octet, or a SysEx without its 0xF7): drop it
    // so the stream resynchronises instead of getting stuck forever.
    m_buffer.assign(1, byte);
    waiting_for_size = get_size_for_midi_command(byte);
    DEBUG0("New command, size: {}", waiting_for_size);
    if (waiting_for_size < 0) {
      m_buffer.clear();
      return;
    }
  } else {
    // A data octet without a status to attach it to means nothing here (the
    // stream would be using running status, which is not tracked).
    if (waiting_for_size < 0) {
      return;
    }
    m_buffer.push_back(byte);
  }

  if (waiting_for_size == 0) { // SysEx just started: wait for 0xF7
    return;
  }

  DEBUG0("Waiting for size: {}, at {}", waiting_for_size, m_buffer.size());
  if (m_buffer.size() >= (size_t)waiting_for_size) {
    rtpmidid::packet_t packet(m_buffer.data(), m_buffer.size());
    callback(packet);
    m_buffer.clear();
    waiting_for_size = -1;
  }
}

ssize_t midi_normalizer_t::get_size_for_midi_command(uint8_t byte) {
  if ((byte & 0x80) == 0) {
    return -1; // Data octet: only valid as running status, not tracked here.
  }

  switch (byte & 0xF0) {
  case 0x80:
  case 0x90:
  case 0xA0:
  case 0xB0:
  case 0xE0:
    return 3;
  case 0xC0:
  case 0xD0:
    return 2;
  case 0xF0:
    switch (byte) {
    case 0xF0:
      return 0; // SysEx, until 0xF7
    case 0xF1:  // MIDI Time Code quarter frame
      return 2;
    case 0xF2: // Song Position Pointer
      return 3;
    case 0xF3: // Song Select
      return 2;
    case 0xF6: // Tune Request
      return 1;
    case 0xF4: // Undefined system common: drop it, like the undefined
    case 0xF5: // real-time messages above.
      return -1;
    case 0xF7: // End of SysEx with nothing open: nothing to send
      return -1;
    default:
      return -1;
    }
  default:
    return -1;
  }
}
} // namespace rtpmididns
/**
 * Real Time Protocol Music Instrument Digital Interface Daemon
 * Copyright (C) 2019-2026 David Moreno Montero <dmoreno@coralbits.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA
 */

#include <algorithm>
#include <rtpmidid/exceptions.hpp>
#include <rtpmidid/iobytes.hpp>
#include <rtpmidid/logger.hpp>
#include <rtpmidid/rtppeer.hpp>
#include <rtpmidid/utils.hpp>

using namespace rtpmidid;

namespace {
/// Octets of MIDI commands in one packet. RTP-MIDI asks senders to stay under
/// the path MTU (RFC 6295 Section 2.6), so this plus the RTP header, the MIDI
/// list header and the journal section is well below an Ethernet MTU.
constexpr size_t MAX_MIDI_IN_PACKET = 1024;

/// Data octets in one SysEx segment: the two status octets must fit too.
constexpr size_t MAX_SYSEX_SEGMENT_DATA = MAX_MIDI_IN_PACKET - 2;

/// True when the whole list is a single SysEx command or segment: F0 or F7,
/// then only 7 bit data, then F0 (continues) or F7 (ends). Any other list is
/// made of several commands and must not be cut here.
/// True for commands that must never be dropped as late, to avoid stuck notes
/// or losing state resets (NoteOff, NoteOn velocity 0, All Notes Off / All
/// Sound Off, and SysEx).
static bool midi_must_play(const io_bytes_reader &events) {
  if (events.size() == 0) {
    return true;
  }
  const auto *data = events.position;
  const auto size = events.size();
  const uint8_t status = data[0];
  if (status == 0x80) {
    return true; // NoteOff
  }
  if (status == 0x90 && size >= 3 && data[2] == 0) {
    return true; // NoteOn velocity 0 is a NoteOff
  }
  if (status == 0xB0 && size >= 3) {
    const uint8_t controller = data[1];
    if (controller == 120 || controller == 123) {
      return true; // All Sound Off / All Notes Off
    }
  }
  if (status == 0xF0 || status == 0xF7) {
    return true; // SysEx / SysEx segment
  }
  return false;
}

static bool is_sysex_command(const io_bytes_reader &events) {
  const auto size = events.size();
  if (size < 2) {
    return false;
  }
  const auto *data = events.start;
  if (data[0] != 0xF0 && data[0] != 0xF7) {
    return false;
  }
  if (data[size - 1] != 0xF0 && data[size - 1] != 0xF7) {
    return false;
  }
  return std::all_of(data + 1, data + size - 1,
                     [](uint8_t octet) { return octet < 0x80; });
}
} // namespace

/**
 * @short Generic peer constructor
 *
 * A generic peer can be a client or a server. In any case it has a control
 * and midi ports. The port can be random for clients, or fixed for server.
 *
 * BUGS: It needs two consecutive ports for client, but just ask a random and
 *       expects next to be free. It almost always is, but can fail.
 */
rtppeer_t::rtppeer_t(std::string _name)
    : local_ssrc(::rtpmidid::rand_u32()), local_name(std::move(_name)),
      seq_nr(::rtpmidid::rand_u32() & 0x0FFFF) {
  timestamp_start = get_timestamp();

  seq_nr_ack = seq_nr;
}

// NOLINTNEXTLINE(bugprone-exception-escape) - If it happens, it is a bug
rtppeer_t::~rtppeer_t() {
  if (status == CONNECTED) {
    send_goodbye(CONTROL_PORT);
    send_goodbye(MIDI_PORT);
  }
  DEBUG("~rtppeer '{}' (local) <-> '{}' (remote)", local_name, remote_name);
}

void rtppeer_t::reset() {
  status = NOT_CONNECTED;
  remote_name = "";
  remote_ssrc = 0;
  initiator_id = 0;
  running_status = 0;
  sysex.clear();
  // A session must not end with notes sounding: if we believe a note is on, its
  // NoteOff either never arrived or never will. This covers disconnects,
  // network deaths and the peer going away, as every teardown path ends here.
  recovery_journal.session_end(midi_event);
  recovery_journal.reset();
  playout.reset();
  has_last_sent_out_ts = false;
  last_sent_out_ts = 0;
}

void rtppeer_t::reset_session() {
  // The remote restarted its stream on the same connection (same initiator
  // token, same address and ports) with a new remote SSRC: the notes of the old
  // stream will never get their NoteOff, and the new stream has its own
  // sequence numbers and starts with an empty journal.
  recovery_journal.session_end(midi_event);
  recovery_journal.reset();
  playout.reset();
  has_last_sent_out_ts = false;
  last_sent_out_ts = 0;
  running_status = 0;
  sysex.clear();
}

void rtppeer_t::data_ready(io_bytes_reader &&buffer, port_e port) {
  if (port == CONTROL_PORT) {
    if (is_command(buffer)) {
      parse_command(buffer, port);
    } else if (is_feedback(buffer)) {
      parse_feedback(buffer);
    } else {
      buffer.print_hex(true);
      return;
    }
  } else {
    if (is_command(buffer)) {
      parse_command(buffer, port);
    } else {
      parse_midi(buffer);
    }
  }
  activity_event();
}

bool rtppeer_t::is_command(io_bytes_reader &pb) {
  // DEBUG("Is command? {} {} {}", pb.size() >= 16, pb.start[0] == 0xFF,
  // pb.start[1] == 0xFF);
  return (pb.size() >= 16 && pb.start[0] == 0xFF && pb.start[1] == 0xFF);
}
bool rtppeer_t::is_feedback(io_bytes_reader &pb) {
  // DEBUG("Is feedback? {} {} {}", pb.size() >= 16, pb.start[0] == 0xFF,
  // pb.start[1] == 0xFF);
  return (pb.size() >= 12 && pb.start[0] == 0xFF && pb.start[1] == 0xFF &&
          pb.start[2] == 0x52 && pb.start[3] == 0x53);
}

void rtppeer_t::parse_command(io_bytes_reader &buffer, port_e port) {
  if (buffer.size() < 16) {
    // This should never be reachable, but should help to smart compilers for
    // further size checks
    throw exception("Invalid command packet.");
  }
  // auto _command =
  buffer.read_uint16(); // We already know it is 0xFFFF
  auto command = buffer.read_uint16();
  // DEBUG("Got command type {:X}", command);

  switch (command) {
  case rtppeer_t::OK:
    parse_command_ok(buffer, port);
    break;
  case rtppeer_t::IN:
    parse_command_in(buffer, port);
    break;
  case rtppeer_t::CK:
    parse_command_ck(buffer, port);
    break;
  case rtppeer_t::BY:
    parse_command_by(buffer, port);
    break;
  case rtppeer_t::NO:
    parse_command_no(buffer, port);
    break;
  default:
    buffer.print_hex(true);
    throw not_implemented();
  }
}

/**
 * This command is received when I am a client.
 *
 * I already sent before the IN message, the server sent me OK
 */
void rtppeer_t::parse_command_ok(io_bytes_reader &buffer, port_e port) {
  if (status == CONNECTED) {
    WARNING(
        "This peer is already connected. Need to disconnect to connect again.");
    return;
  }
  auto protocol = buffer.read_uint32();
  auto initiator_id = buffer.read_uint32();
  remote_ssrc = buffer.read_uint32();
  remote_name = buffer.read_str0();
  if (protocol != 2) {
    throw exception(
        "rtpmidid only understands RTP MIDI protocol 2. Fill an issue at "
        "https://github.com/davidmoreno/rtpmidid/. Got protocol {}",
        protocol);
  }
  if (initiator_id != this->initiator_id) {
    throw exception(
        "Response to connect from an unknown initiator. Not connecting.");
  }

  INFO("Got confirmation from {}, initiator_id: {} ({}) ssrc: {}, "
       "port: {}",
       remote_name, initiator_id,
       this->initiator_id == initiator_id ? "ok" : "nok", remote_ssrc, port);

  auto old_status = status;
  if (port == MIDI_PORT) {
    status = status_e(int(status) | int(MIDI_CONNECTED));
  } else if (port == CONTROL_PORT) {
    status = status_e(int(status) | int(CONTROL_CONNECTED));
  } else {
    ERROR("Got data on unknown PORT! {}", port);
  }
  DEBUG("New status is {}", status);
  // Only a real change is a status change: a retransmitted OK must not look
  // like a new connection to the listeners above.
  if (status != old_status) {
    status_change_event(status);
  }
}

/**
 * This command is received when I am a server.
 *
 * A client sent me IN, I answer with OK, and we are set.
 *
 * TODO It would be super nice to be able to have several clients
 * connected to me.
 */
void rtppeer_t::parse_command_in(io_bytes_reader &buffer, port_e port) {
  auto protocol = buffer.read_uint32();
  auto new_initiator_id = buffer.read_uint32();
  auto new_remote_ssrc = buffer.read_uint32();
  auto new_remote_name = buffer.read_str0();

  if (protocol != 2) {
    throw exception(
        "rtpmidid only understands RTP MIDI protocol 2. Fill an issue at "
        "https://github.com/davidmoreno/rtpmidid/. Got protocol {}",
        protocol);
  }

  // The same peer may send IN again: a lost OK, or a restart of its session on
  // the same address and control port (the server only matches a peer when the
  // initiator token and the transport agree). Accept it, but it is not a new
  // connection: announcing CONNECTED again would make every listener above
  // allocate another peer and another ALSA port for the same remote (#143).
  if (status != NOT_CONNECTED) {
    DEBUG("Peer {} re-sent IN, status {} -> accepting anew", remote_name,
          status);
    // A new remote SSRC is a new stream. A rename alone is not: the notes of
    // the same stream are still sounding and must not be silenced by a cosmetic
    // change.
    if (new_remote_ssrc != remote_ssrc || new_initiator_id != initiator_id) {
      reset_session();
    }
  }

  initiator_id = new_initiator_id;
  remote_ssrc = new_remote_ssrc;
  remote_name = new_remote_name;

  INFO("Got connection request from remote_name=\"{}\", initiator_id={:X}  "
       "ssrc={:X}, local_name=\"{}\", at port={}",
       remote_name, initiator_id, remote_ssrc, remote_name, port);

  io_bytes_writer_static<128> response;
  response.write_uint16(0xFFFF);
  response.write_uint16(OK);
  response.write_uint32(2);
  response.write_uint32(initiator_id);
  response.write_uint32(local_ssrc);
  response.write_str0(local_name);

  send_event(response, port);

  auto old_status = status;
  if (port == MIDI_PORT)
    status = status_e(int(status) | int(MIDI_CONNECTED));
  if (port == CONTROL_PORT)
    status = status_e(int(status) | int(CONTROL_CONNECTED));

  if (status != old_status)
    status_change_event(status);
}

void rtppeer_t::parse_command_by(io_bytes_reader &buffer, port_e port) {
  auto protocol = buffer.read_uint32();
  initiator_id = buffer.read_uint32();
  auto remote_ssrc = buffer.read_uint32();

  if (protocol != 2) {
    throw exception(
        "rtpmidid only understands RTP MIDI protocol 2. Fill an issue at "
        "https://github.com/davidmoreno/rtpmidid/. Got protocol {}",
        protocol);
  }

  if (remote_ssrc != this->remote_ssrc) {
    WARNING("Trying to disconnect from the wrong rtpmidi peer (bad port)");
    return;
  }

  uint8_t mask = 0xFF;

  if (port == MIDI_PORT)
    mask = ~MIDI_CONNECTED;
  if (port == CONTROL_PORT)
    mask = ~CONTROL_CONNECTED;
  auto nextstatus = status_e(int(status) & mask);

  DEBUG("Parse BY. status: {}, port {}| {:08b} & {:08b} = {:08b}", status, port,
        (uint8_t)(status), (uint8_t)mask, int(status) & mask);

  INFO("Disconnect from {}, {} port. Status {} -> {}", remote_name, port,
       status, nextstatus);
  status = nextstatus;

  // One BY is enough, not even waiting for the midi one.
  if (status == NOT_CONNECTED) {
    // The session is over: silence the notes before the disconnect event, so
    // the midi_event subscribers (the router that writes to ALSA) are still
    // there to deliver the NoteOffs. This cannot live in ~rtppeer_t(): the
    // daemon disconnects its midi_event handler before the peer is destroyed.
    reset();
    status_change_event(DISCONNECTED_PEER_DISCONNECTED);
  } else if (port == MIDI_PORT) {
    // The MIDI half is gone even if the control half is not: no more MIDI is
    // coming, so silence without tearing the peer down.
    recovery_journal.session_end(midi_event);
  }
}

void rtppeer_t::parse_command_no(io_bytes_reader &buffer, port_e port) {
  auto protocol = buffer.read_uint32();
  initiator_id = buffer.read_uint32();
  [[maybe_unused]] auto remote_ssrc = buffer.read_uint32();

  if (protocol != 2) {
    throw exception(
        "rtpmidid only understands RTP MIDI protocol 2. Fill an issue at "
        "https://github.com/davidmoreno/rtpmidid/. Got protocol {}",
        protocol);
  }

  status = (status_e)(((int)status) &
                      ~((int)(port == MIDI_PORT ? MIDI_CONNECTED
                                                : CONTROL_CONNECTED)));
  WARNING("Invitation Rejected (NO) : remote ssrc {:X}", remote_ssrc);
  INFO("Disconnect from {}, {} port. Status {:X}", remote_name,
       port == MIDI_PORT ? "MIDI" : "Control", (int)status);

  // Same as `BY`: a session that ends must not leave notes sounding (RFC 6295
  // Section 4). The rejection may arrive on a peer that had notes pending.
  if (status == NOT_CONNECTED) {
    reset();
  } else if (port == MIDI_PORT) {
    recovery_journal.session_end(midi_event);
  }

  status_change_event(DISCONNECTED_CONNECTION_REJECTED);
}

void rtppeer_t::parse_command_ck(io_bytes_reader &buffer, port_e port) {
  auto ssrc = buffer.read_uint32();
  if (ssrc != remote_ssrc) {
    // Typically a stale peer from the previous session, still alive on the
    // remote side until its timeout, sending to our reused local port.
    WARNING_RATE_LIMIT(30,
                       "Ignoring CK from unknown remote SSRC {:04X} (expected "
                       "{:04X})",
                       ssrc, remote_ssrc);
    return;
  }
  auto count = buffer.read_uint8();
  // padding / unused 24 bits
  buffer.read_uint8();
  buffer.read_uint16();

  uint64_t ck1 = buffer.read_uint64();
  uint64_t ck2 = 0;
  uint64_t ck3 = 0;

  switch (count) {
  case 0: {
    // Send my timestamp. I will use it later when I receive 2.
    ck2 = get_timestamp();
    count = 1;
  } break;
  case 1: {
    // Send my timestamp. I will use it when get answer with 3.
    ck2 = buffer.read_uint64();
    ck3 = get_timestamp();
    count = 2;
    latency = ck3 - ck1;
    waiting_ck = false;
    INFO("Latency {}: {:.2f} ms (client / 2)", std::string_view(remote_name),
         latency / 10.0);
    ck_event(float(latency) / 10.0f);
    stats.add_stat(std::chrono::nanoseconds((int)latency * 100));
  } break;
  case 2: {
    // Receive the other side CK, I can calculate latency
    ck2 = buffer.read_uint64();
    // ck3 = buffer.read_uint64();
    latency = get_timestamp() - ck2;
    INFO("Latency {}: {:.2f} ms (server / 3)", std::string_view(remote_name),
         latency / 10.0);
    // No need to send message
    stats.add_stat(std::chrono::nanoseconds((int)latency * 100));
    // This is the answer to a CK0 the *other* side initiated. Only report it
    // to listeners when we are not waiting for the answer to our own CK0: the
    // connection state machine must not mistake a server-initiated probe for
    // the response to its own check.
    if (!waiting_ck) {
      ck_event(float(latency) / 10.0f);
    }
    return;
  }
  default:
    ERROR("Bad CK count. Ignoring.");
    return;
  }

  io_bytes_writer_static<36> response;
  response.write_uint16(0xFFFF);
  response.write_uint16(rtppeer_t::CK);
  response.write_uint32(local_ssrc);
  response.write_uint8(count);
  // padding
  response.write_uint8(0);
  response.write_uint16(0);
  // cks
  response.write_uint64(ck1);
  response.write_uint64(ck2);
  response.write_uint64(ck3);

  // DEBUG("Got packet CK");
  // response.print_hex(true);
  //
  // DEBUG("Send packet CK");
  // retresponse.print_hex();

  send_event(response, port);
}

void rtppeer_t::send_ck0() {
  waiting_ck = true;
  uint64_t ck1 = get_timestamp();
  uint64_t ck2 = 0;
  uint64_t ck3 = 0;

  io_bytes_writer_static<36> response;
  response.write_uint16(0xFFFF);
  response.write_uint16(rtppeer_t::CK);
  response.write_uint32(local_ssrc);
  response.write_uint8(0);
  // padding
  response.write_uint8(0);
  response.write_uint16(0);
  // cks
  response.write_uint64(ck1);
  response.write_uint64(ck2);
  response.write_uint64(ck3);

  // DEBUG("Send CK0 to {}", std::string_view(remote_name));

  // DEBUG("Got packet CK");
  // buffer.print_hex(true);
  //

  send_event(response, MIDI_PORT);
}

void rtppeer_t::parse_feedback(io_bytes_reader &buffer) {
  // Apple's journal feedback packet: 0xFFFF, 'RS', SSRC (4 octets), and the
  // extended sequence number of the most recently received packet as a 32 bit
  // value. Reading only 16 bits here (as this used to) always yields 0.
  buffer.position = buffer.start + 4;
  auto ssrc = buffer.read_uint32();
  if (ssrc != remote_ssrc) {
    WARNING_RATE_LIMIT(30,
                       "Ignoring RS from unknown remote SSRC {:04X} (expected "
                       "{:04X})",
                       ssrc, remote_ssrc);
    return;
  }
  auto remote_seq_nr_ack = buffer.read_uint32();
  seq_nr_ack = uint16_t(remote_seq_nr_ack & 0xFFFF);
  recovery_journal.feedback_in(remote_seq_nr_ack);
}

int rtppeer_t::next_midi_packet_length(io_bytes_reader &buffer) {
  // Get length depending on midi event
  buffer.check_enough(1);
  auto status = *buffer.position;
  int length = 0;

  // Update running status
  // RealTime Category messages (0xF8 to 0xFF) do nothing to the running status
  // state
  if (0xF0 <= status &&
      status <= 0xF7) { // System Common and System Exclusive messages
    running_status = 0; // cancel the running status state.
  } else if (0x80 <= status && status < 0xF0) { // Voice Category messages
    running_status = status;  // update the runnning status state.
  } else if (status < 0x80) { // Abbreviated commands
    if (running_status == 0) {
      throw bad_midi_packet("Data byte without running status");
    }
    status = running_status; // use the running status state
    length = -1;             // and are 1 byte shorter.
  }

  auto first_byte_f0 = status & 0xF0;
  switch (first_byte_f0) {
  case 0x80:
  case 0x90:
  case 0xA0:
  case 0xB0:
  case 0xE0:
    length += 3;
    break;
  case 0xC0:
  case 0xD0:
    length += 2;
    break;
  }
  if (length <= 0) {
    switch (status) {
    case 0xF6: // Tune request
    case 0xF8: // Clock message (24 ticks per quarter note)
    case 0xF9: // Tick (some master devices send once every 10ms)
    case 0xFA: // Start
    case 0xFB: // Continue
    case 0xFC: // Stop
    case 0xFE: // Active sense (ping every 300ms or so, to advice still
               // connected)
    case 0xFF: // Reset (Panic)
      length = 1;
      break;
    case 0xF1: // MTC Quarter frame
    case 0xF3: // Song select
      length = 2;
      break;
    case 0xF2: // Song position pointer
      length = 3;
      break;
    case 0xF0: // SysEX start
    case 0xF7: // SysEX end
    case 0xF4: // SysEX continue
      length = 2;
      auto byte = buffer.position + 1;
      if (byte >= buffer.end) {
        throw bad_midi_packet("Unexpected SysEx packet end");
      }
      while ((*byte & 0x80) == 0x00) {
        byte++;
        if (byte >= buffer.end) {
          throw bad_midi_packet("Unexpected SysEx packet end");
        }
        length++;
      }
      // DEBUG("Check sysex length: {}", length);
      break;
    }
  }
  return length;
}

/**
 * Read and decode delta time from a RFC 6295 MIDI List Structure.
 *
 * Returns the number of consumed bytes (1-4).
 * buffer (in/out): the buffer from which to consume data (position is updated)
 * delta_time (out): the decoded delta time
 */
int rtppeer_t::read_delta_time(io_bytes_reader &buffer, uint32_t &delta_time) {
  uint8_t delta_byte = buffer.read_uint8();
  int nb_read = 1;
  delta_time = delta_byte & 0x7F;
  // Just look for first bit that will mark if more bytes
  while ((delta_byte & 0x80) != 0x00) {
    if (nb_read >= 4) {
      throw bad_midi_packet("Delta time longer than 4 octets");
    }
    delta_byte = buffer.read_uint8();
    delta_time <<= 7;
    delta_time |= delta_byte & 0x7F;
    nb_read++;
  }
  return nb_read;
}

void rtppeer_t::parse_midi(io_bytes_reader &buffer) {
  if (buffer.size() < 12) {
    throw bad_midi_packet("RTP MIDI packet too short");
  }
  // Capture arrival before parsing anything: this is the ingress time used by
  // the playout timing decisions and stats.
  const auto arrival = now_local();
  // auto _headers =
  buffer.read_uint8(); // Ignore RTP header flags (Byte 0)
  auto rtpmidi_id = buffer.read_uint8() & 0x7f;
  if (rtpmidi_id != 0x61) { // next Byte: Payload type
    WARNING("Received packet (ID: 0x{:02x}) which is not RTP MIDI. Ignoring.",
            rtpmidi_id);
    buffer.print_hex();
    return;
  }
  remote_seq_nr = buffer.read_uint16(); // Ignore RTP sequence no.
  const auto remote_timestamp = buffer.read_uint32();
  auto remote_ssrc = buffer.read_uint32(); // SSRC
  if (remote_ssrc != this->remote_ssrc) {
    WARNING_RATE_LIMIT(30,
                       "Got message for unknown remote SSRC on this port. "
                       "(from {:04X}, expected {:04X})",
                       remote_ssrc, this->remote_ssrc);
    return;
  }

  // Extend the RTP timestamp into the stream's 64-bit wire clock once per
  // packet. If the header had a parse error below we still want the wire clock
  // to follow the stream.
  playout.start_packet(arrival, remote_timestamp);

  // Sequence tracking for the recovery journal: classify this packet against
  // the ones received before it, before anything from it is played.
  auto loss = recovery_journal.observe(remote_seq_nr);

  // RFC 6295 RTP-MIDI _header
  // The Flags are:
  // B = has long header
  // J = has journal
  // Z = delta time on first MIDI-command present
  // P = no status byte in original midi command
  uint8_t header = buffer.read_uint8();
  int length = header & 0x0F;
  if ((header & 0x80) != 0) {
    length <<= 8;
    length += buffer.read_uint8();
    // DEBUG("Long header, {} bytes long", length);
  }
  buffer.check_enough(length);
  auto remaining = length;

  if ((header & 0x40) != 0) {
    // The journal describes the packets before this one, so it is applied
    // before the events of this packet: a recovered NoteOff must land before a
    // new NoteOn for the same note.
    io_bytes_reader journal_data = buffer;
    journal_data.position += length;

    recovery_journal.parse_journal(journal_data, loss,
                                   uint32_t(get_timestamp()), midi_event);
  }

  uint32_t cumulative_delta = 0;
  if ((header & 0x20) != 0) {
    if (remaining <= 0) {
      throw bad_midi_packet("Delta time with empty MIDI list");
    }
    uint32_t delta_time = 0;
    auto delta_len = read_delta_time(buffer, delta_time);
    if (delta_len > remaining) {
      throw bad_midi_packet("Delta time exceeds MIDI list");
    }
    remaining -= delta_len;
    cumulative_delta += delta_time;
  }
  if ((header & 0x10) != 0) {
    WARNING("There was no status byte in original MIDI command. Ignoring.");
  }

  // Parse MIDI list structure
  // (May be several midi messages with delta time)

  // The first MIDI channel command in the MIDI list MUST include a status
  // octet. (RFC 6295, p.16)
  running_status = 0;

  auto emit_command = [&](const io_bytes_reader &midi) {
    const auto result = playout.on_event(arrival, cumulative_delta,
                                         !midi_must_play(midi), false);
    if (result.late || result.drop) {
      WARNING_RATE_LIMIT(
          30, "Playout {}: {} event (late {}, dropped {}, max late {:.1f} ms)",
          remote_name, result.drop ? "dropped late" : "late",
          playout.late_events(), playout.dropped_events(),
          playout.max_late_ms());
    }
    if (!result.drop) {
      emit_midi(midi, arrival, result.play_at, result.monotonic_clamp);
    }
  };

  while (remaining > 0) {
    length = next_midi_packet_length(buffer);
    if (length <= 0) {
      throw bad_midi_packet(
          FMT::format("Unexpected MIDI data: {}", *buffer.position).c_str());
    }
    if (length > remaining) {
      throw bad_midi_packet(
          FMT::format("MIDI event length {} exceeds the {} octets left", length,
                      remaining)
              .c_str());
    }
    buffer.check_enough(length);
    // DEBUG("Remaining {}, length for this packet: {}", remaining, length);
    remaining -= length;

    if (!sysex.empty() || *buffer.position == 0xF0) {
      parse_sysex(buffer, int16_t(length), arrival, cumulative_delta);
    } else if (*buffer.position < 0x80 && running_status) {
      // Abbreviated midi message using running status
      io_bytes_managed midi(length + 1);
      io_bytes_writer midi_writer(midi);
      midi_writer.write_uint8(running_status);
      midi_writer.copy_from(buffer.position, length);
      emit_command(midi);
    } else {
      // Normal flow, simple midi data
      io_bytes midi(buffer.position, length);
      emit_command(midi);
    }
    buffer.skip(length);

    // DEBUG("Remaining: {}, size: {}, left: {}", remaining, buffer.size(),
    //       buffer.size() - buffer.pos());

    if (remaining > 0) {
      // DEBUG("Packet with several midi events. {} bytes remaining",
      // remaining); Skip delta
      uint32_t delta_time = 0;
      auto delta_len = read_delta_time(buffer, delta_time);
      if (delta_len > remaining) {
        throw bad_midi_packet("Delta time exceeds MIDI list");
      }
      remaining -= delta_len;
      cumulative_delta += delta_time;
      // DEBUG("Skip delta_time: {}", delta_time);
    }
  }
}

void rtppeer_t::parse_sysex(io_bytes_reader &buffer, int16_t length,
                            local_time_t arrival,
                            uint32_t cumulative_delta_ticks) {
  if (length < 1) {
    throw bad_sysex_exception("SysEx with empty payload");
  }
  // buffer.print_hex();
  auto last_byte = *(buffer.position + length - 1);

  auto append_sysex = [&](const uint8_t *first, const uint8_t *last) {
    if (first > last || first < buffer.start || last > buffer.end) {
      throw bad_sysex_exception("Invalid SysEx slice");
    }
    const size_t add = size_t(last - first);
    if (add > max_sysex_bytes || sysex.size() + add > max_sysex_bytes) {
      WARNING_RATE_LIMIT(30, "Reassembled SysEx exceeds {} octets, dropping it",
                         max_sysex_bytes);
      sysex.clear();
      return false;
    }
    sysex.insert(sysex.end(), first, last);
    return true;
  };

  if (!sysex.empty()) {
    // DEBUG("Read SysEx cont. {:x} ... {:x} ({:p})", *buffer.position,
    // last_byte, buffer.position);
    if (*buffer.position != 0xF7) {
      throw rtpmidid::bad_sysex_exception("Next packet does not start with F7");
    }
    if (length < 2) {
      throw bad_sysex_exception("Truncated SysEx continuation");
    }
    if (!append_sysex(buffer.position + 1, buffer.position + length - 1)) {
      return;
    }
    // DEBUG("Sysex size: {}", sysex.size());
    // io_bytes(&sysex[0], sysex.size()).print_hex();

    // Final packet
    switch (last_byte) {
    case 0xF7: {
      if (sysex.size() + 1 > max_sysex_bytes) {
        WARNING_RATE_LIMIT(30,
                           "Reassembled SysEx exceeds {} octets, dropping it",
                           max_sysex_bytes);
        sysex.clear();
        return;
      }
      sysex.push_back(0xF7);
      if (sysex.size() == 3) {
        WARNING("NOT Sending empty SysEx packet");
        sysex.clear();
        return;
      }
      auto sysexreader = io_bytes_reader(&sysex[1], sysex.size() - 1);
      // A SysEx assembled over several RTP packets bypasses playout queueing
      // and plays at arrival when the final segment completes.
      const auto result =
          playout.on_event(arrival, cumulative_delta_ticks, false, true);
      if (!result.drop) {
        emit_midi(sysexreader, arrival, result.play_at, result.monotonic_clamp);
      }
      sysex.clear();

    } break;
    case 0xF4:
      // Cancel.. just clear sysex
      sysex.clear();
      break;
    case 0xF0:
      // Continue, do nothing (data already copied before)
      break;
    default:
      WARNING("Bad sysex end byte: {}", last_byte);
      throw rtpmidid::bad_sysex_exception("Bad sysex end byte");
    }
  } else if (*buffer.position == 0xF0) {
    // DEBUG("Read SysEx. {:x} ... {:x} ({:p})", *buffer.position, last_byte,
    // buffer.position);
    if (last_byte == 0xF7) { // Normal packet
      // DEBUG("Read normal sysex packet");
      io_bytes midi(buffer.position, length);
      const auto result =
          playout.on_event(arrival, cumulative_delta_ticks, false, false);
      if (!result.drop) {
        emit_midi(midi, arrival, result.play_at, result.monotonic_clamp);
      }
    } else {
      // DEBUG("First part");
      sysex.clear();
      auto first = buffer.position > buffer.start ? buffer.position - 1
                                                  : buffer.position;
      append_sysex(first, buffer.position + length - 1);
    }
  }
}

/**
 * Returns the times since start of this object in 100 us (1e-4) / 0.1 ms
 *
 * 10 ts = 1ms, 10000 ts = 1s. 1ms = 0.1ts
 */
uint64_t rtppeer_t::get_timestamp() {
  struct timespec spec{};

  clock_gettime(CLOCK_MONOTONIC, &spec);
  // ns is 1e-9s. I need 1e-4s, so / 1e5
  uint64_t now =
      uint64_t(spec.tv_sec * 10000) + uint64_t(double(spec.tv_nsec) / 1.0e5);
  // DEBUG("{}s {}ns", spec.tv_sec, spec.tv_nsec);

  return (now - timestamp_start);
}

void rtppeer_t::emit_midi(const io_bytes_reader &events, local_time_t arrival,
                          local_time_t play_at, bool monotonic_clamp) {
  in_stats.received_events++;
  if (monotonic_clamp) {
    in_stats.monotonic_clamps++;
  }
  const auto delay_ms =
      std::chrono::duration<double, std::milli>(play_at - arrival).count();
  in_stats.max_playout_delay_ms =
      std::max(in_stats.max_playout_delay_ms, std::max(0.0, delay_ms));
  recovery_journal.midi_played(events, uint32_t(get_timestamp()));
  midi_event(events, play_at);
}

void rtppeer_t::send_midi(const io_bytes_reader &events, local_time_t play_at) {
  if (!is_connected()) { // Not connected yet.
    WARNING_RATE_LIMIT(
        10, "Can not send MIDI data to {} yet, not connected ({:X}).",
        remote_name, (int)status);
    return;
  }
  // A long SysEx must not go in one packet: RFC 6295 Section 2.6 asks senders
  // to stay under the path MTU, and the packet buffer would not hold it anyway.
  // It goes as segments, one packet each (Section 3.3).
  if (events.size() > MAX_MIDI_IN_PACKET && is_sysex_command(events)) {
    send_midi_segmented(events, play_at);
  } else {
    send_midi_packet(events, play_at);
  }
  midi_sent_event();
}

void rtppeer_t::send_midi_segmented(const io_bytes_reader &events,
                                    local_time_t play_at) {
  // `F0 data.. F0`, `F7 data.. F0`, ..., `F7 data.. F7`. Each segment is a MIDI
  // command, so it is a valid MIDI list by itself and the receiver joins them.
  const auto command_size = events.size();
  const auto has_start = events.start[0] == 0xF0;
  const auto has_end = events.start[command_size - 1] == 0xF7;
  auto *payload = events.start + (has_start ? 1 : 0);
  const auto payload_size =
      command_size - (has_start ? 1 : 0) - (has_end ? 1 : 0);

  // All segments of one SysEx command share the same RTP timestamp.
  const uint32_t timestamp = packet_timestamp_for(play_at);

  size_t position = 0;
  while (position < payload_size) {
    const auto size = std::min(MAX_SYSEX_SEGMENT_DATA, payload_size - position);
    const auto next = position + size;
    io_bytes_writer_static<MAX_MIDI_IN_PACKET> segment;
    segment.write_uint8((position == 0 && has_start) ? 0xF0 : 0xF7);
    segment.copy_from(payload + position, size);
    segment.write_uint8((has_end && next == payload_size) ? 0xF7 : 0xF0);
    write_midi_packet(io_bytes_reader(segment.start, segment.pos()), timestamp);
    position = next;
  }
}

bool rtppeer_t::send_journal_packet() {
  if (!is_connected() || !recovery_journal.enabled) {
    return false;
  }
  // A guard packet: empty MIDI command list, journal section. It does not fire
  // midi_sent_event, so it is not mistaken for MIDI activity. It ignores
  // play_at and uses the current wire timestamp (still clamped monotonic).
  uint8_t empty_event = 0;
  write_midi_packet(io_bytes_reader(&empty_event, 0),
                    packet_timestamp_for(std::nullopt));
  recovery_journal.stats.guard_packets++;
  return true;
}

uint32_t rtppeer_t::packet_timestamp_for(std::optional<local_time_t> play_at) {
  const auto now = now_local();
  const int64_t peer_now_wire = int64_t(get_timestamp());
  int64_t candidate = peer_now_wire;

  if (play_at.has_value()) {
    out_stats.forwarded_events++;
    const auto remaining_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(*play_at - now);
    const int64_t remaining = std::max<int64_t>(0, remaining_ns.count());
    if (remaining > 0) {
      const auto delay_ms = double(remaining) / 1.0e6;
      out_stats.max_forwarded_delay_ms =
          std::max(out_stats.max_forwarded_delay_ms, delay_ms);
    }
    candidate = peer_now_wire +
                duration_to_rtp_ticks(std::chrono::nanoseconds(remaining));
  }

  if (has_last_sent_out_ts && candidate < last_sent_out_ts) {
    candidate = last_sent_out_ts;
    out_stats.monotonic_clamps++;
  }
  has_last_sent_out_ts = true;
  last_sent_out_ts = candidate;
  return uint32_t(candidate);
}

void rtppeer_t::send_midi_packet(const io_bytes_reader &events,
                                 local_time_t play_at) {
  write_midi_packet(events, packet_timestamp_for(play_at));
}

void rtppeer_t::write_midi_packet(const io_bytes_reader &events,
                                  uint32_t timestamp) {
  io_bytes_writer_static<4096 + 12> buffer;

  seq_nr++;

  buffer.write_uint8(0x80);

  // Here it SHOULD send 0x80 | 0x61 if there is midi data sent, but if done,
  // then rtpmidi for windows does not read messages, so for compatibility,
  // just send 0x61
  buffer.write_uint8(0x61);
  buffer.write_uint16(seq_nr);
  buffer.write_uint32(timestamp);
  buffer.write_uint32(local_ssrc);

  auto events_size = events.size();
  // A stream that uses the recovery journal sets J in every payload, even when
  // the journal section is only its 3 octet header (RFC 6295 Section 2.2).
  const uint8_t journal_bit = recovery_journal.enabled ? 0x40 : 0x00;
  // Now midi
  if (events_size < 16) {
    // Short header, 1 octet
    buffer.write_uint8(events_size | journal_bit);
  } else {
    // Long header, 2 octets
    // DEBUG("Send long message: message_size={} bytes", events_size);
    if (events_size > 1400) {
      WARNING("MIDI message too long, may fail on UDP. message_size={} . If "
              "find any problem report an issue to "
              "http://github.com/davidmoreno/rtpmidid/ .",
              events_size);
    }

    buffer.write_uint8(((events_size & 0x0f00) >> 8) | 0x80 | journal_bit);
    buffer.write_uint8(events_size & 0xff);
  }

  buffer.copy_from(events);

  // The journal codes the history *before* this packet, so it is written before
  // the commands of this packet are recorded.
  if (recovery_journal.enabled) {
    recovery_journal.write_journal(buffer);
  }
  recovery_journal.midi_out(seq_nr, events);

  // events.print_hex();
  // buffer.print_hex();

  send_event(buffer, MIDI_PORT);
}

void rtppeer_t::send_goodbye(port_e to_port) {
  DEBUG("Send goodbye to {}", to_port);
  io_bytes_writer_static<64> buffer;

  buffer.write_uint16(0x0FFFF);
  buffer.write_uint16(::rtppeer_t::BY);
  buffer.write_uint32(2);
  buffer.write_uint32(initiator_id);
  buffer.write_uint32(local_ssrc);

  send_event(buffer, to_port);

  // Keep track of state
  if (status == CONNECTED) {
    if (to_port == MIDI_PORT)
      status = CONTROL_CONNECTED;
    else
      status = MIDI_CONNECTED;
  }
  if (status == MIDI_CONNECTED && to_port == MIDI_PORT)
    status = NOT_CONNECTED;
  if (status == CONTROL_CONNECTED && to_port == CONTROL_PORT)
    status = NOT_CONNECTED;

  if (status == NOT_CONNECTED) {
    DEBUG("Sent both goodbyes and is peer is disconected ({})", remote_name);
    status_change_event(DISCONNECTED_DISCONNECT);
  }
}

void rtppeer_t::send_feedback() {
  if (!is_connected() || !recovery_journal.has_received_packet()) {
    return;
  }
  // The receiver feedback packet: 0xFFFF, 'RS', SSRC, and the extended sequence
  // number of the most recently received packet, as a 32 bit value. It lets the
  // peer shrink its checkpoint history and stop sending guard packets.
  uint32_t seqnum = recovery_journal.highest_received_extended_seq();

  io_bytes_writer_static<96> buffer;
  buffer.write_uint16(0xFFFF);
  buffer.write_uint16(rtppeer_t::RS);
  buffer.write_uint32(local_ssrc);
  buffer.write_uint32(seqnum);

  recovery_journal.stats.feedback_sent++;
  send_event(buffer, CONTROL_PORT);
}

void rtppeer_t::connect_to(port_e rtp_port) {
  io_bytes_writer_static<1500> buffer;

  auto signature = 0xFFFF;
  auto command = rtppeer_t::IN;
  auto protocol = 2;
  auto sender = local_ssrc;

  buffer.write_uint16(signature);
  buffer.write_uint16(command);
  buffer.write_uint32(protocol);
  buffer.write_uint32(initiator_id);
  buffer.write_uint32(sender);
  buffer.write_str0(local_name);

  // DEBUG("Send packet:");
  // buffer.print_hex();

  send_event(buffer, rtp_port);
}

void rtppeer_t::disconnect() {
  if (status & MIDI_CONNECTED) {
    send_goodbye(MIDI_PORT);
  }
  if (status & CONTROL_CONNECTED) {
    send_goodbye(CONTROL_PORT);
  }
  reset();
}

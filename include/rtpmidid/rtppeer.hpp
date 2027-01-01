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

#pragma once
#include "exceptions.hpp"
#include "journal.hpp"
#include "networkaddress.hpp"
#include "playout.hpp"
#include "signal.hpp"
#include "stats.hpp"
#include "time.hpp"
#include <arpa/inet.h>
#include <optional>
#include <string>

namespace rtpmidid {
class io_bytes_reader;
class io_bytes;

class bad_sysex_exception : public ::rtpmidid::exception {
public:
  bad_sysex_exception(const char *what)
      : ::rtpmidid::exception("Bad SysEx: {}", what) {}
};

class bad_midi_packet : public ::rtpmidid::exception {
public:
  bad_midi_packet(const char *what)
      : ::rtpmidid::exception("Bad MIDI packet: {}", what) {}
};

class rtppeer_t {
  NON_COPYABLE_NOR_MOVABLE(rtppeer_t)
public:
  /// Default maximum size of a reassembled multi-packet SysEx (4 MiB). A
  /// malicious peer cannot make this buffer grow without bound; a SysEx that
  /// exceeds the per-peer @c max_sysex_bytes is dropped with a rate-limited
  /// warning and reassembly restarts on the next 0xF0. The daemon configures
  /// the per-peer value from [general] max_sysex_bytes.
  static constexpr size_t default_max_sysex_bytes = 4 * 1024 * 1024;
  size_t max_sysex_bytes = default_max_sysex_bytes;

  // Commands, the id is the same chars as the name
  enum commands_e {
    IN = 0x494e,
    OK = 0x4f4b,
    NO = 0x4e4f,
    BY = 0x4259,
    CK = 0x434b,
    RS = 0x5253
  };
  enum status_e {
    NOT_CONNECTED = 0,
    CONTROL_CONNECTED = 1,
    MIDI_CONNECTED = 2,
    CONNECTED = 3,

    DISCONNECTED =
        128, // to disconnect checks all are >= 128, so & 0x80 is true
    DISCONNECTED_CANT_CONNECT,        //
    DISCONNECTED_PEER_DISCONNECTED,   // Peer disconnected, BY
    DISCONNECTED_CONNECTION_REJECTED, // Connect not accepted, NO
    DISCONNECTED_DISCONNECT,          // Disconnect requested, BY
    DISCONNECTED_CONNECT_TIMEOUT,     // Timeout trying to connect
    DISCONNECTED_CK_TIMEOUT,          // Sent CK0, but no answer
    DISCONNECTED_NETWORK_ERROR,       // Network error, like no data received
  };

  enum port_e {
    MIDI_PORT,
    CONTROL_PORT,
  };

  status_e status = NOT_CONNECTED;
  uint32_t initiator_id = 0;
  uint32_t remote_ssrc = 0;
  uint32_t local_ssrc = 0;
  std::string local_name;
  std::string remote_name;
  uint16_t seq_nr_ack = 0;
  uint16_t seq_nr = 0;
  uint16_t remote_seq_nr = 0;
  uint64_t timestamp_start = 0; // Time in ms
  uint64_t latency = 0;
  bool waiting_ck = false;
  uint8_t running_status = 0;
  // Need some buffer space for sysex. This may require memory alloc.
  std::vector<uint8_t> sysex;
  stats_t stats;
  /// Per-receiving-stream playout configuration and state (bounded latency).
  playout_config_t playout_config;
  playout_t playout;
  /// Outgoing RTP stream timing stats (forwarded events, monotonic clamps).
  struct out_playout_stats_t {
    uint64_t forwarded_events = 0;
    uint64_t monotonic_clamps = 0;
    double max_forwarded_delay_ms = 0.0;
  };
  out_playout_stats_t out_stats;
  /// Incoming RTP stream delivery stats (delivered events, monotonic
  /// playout deadline clamps, maximum event lead time).
  struct in_playout_stats_t {
    uint64_t received_events = 0;
    uint64_t monotonic_clamps = 0;
    double max_playout_delay_ms = 0.0;
  };
  in_playout_stats_t in_stats;
  int64_t last_sent_out_ts = 0; // extended 0.1 ms outgoing wire timestamp
  bool has_last_sent_out_ts = false;
  /// Recovery journal state: incoming journals repair lost note on/off
  /// (received side), and from Phase 3 on it also journals our own stream.
  recovery_journal_t recovery_journal;

  // This is to be filled at connection by whoever makes it
  // It is not used by the rtppeer_t, just nice info to have
  network_address_t remote_address;
  network_address_t local_address;

  typedef signal_t<status_e> status_change_event_t;
  /// Event for connected
  status_change_event_t status_change_event;

  typedef signal_t<const io_bytes_reader &, local_time_t> midi_event_t;
  /// Event for send MIDI.
  // It is const & to make automatic conversion from io_bytes_writer. Need the
  // const or the compiler thinks you are stupid and why give a object to
  // modify when you will not use it. At least it should be a value or a lvalue.
  // But what we need is the conversion. Actually you can force the non-const
  // reader and conversion at connect:
  // `midi_event.connect([](io_bytes_reader reader){})`
  // And everybody happy.
  midi_event_t midi_event;
  typedef signal_t<const io_bytes_reader &, port_e> send_event_t;
  /// Event for send data to network.
  send_event_t send_event;

  // Clock latency check received. in ms
  typedef signal_t<float> ck_event_t;
  ck_event_t ck_event;

  /// Fired when a MIDI packet with data is sent. Guard packets (journal only,
  /// empty MIDI list) do not fire it: they must not count as MIDI activity.
  typedef signal_t<> midi_sent_event_t;
  midi_sent_event_t midi_sent_event;

  /// Fired whenever a valid packet from the peer is processed (a command, a
  /// feedback packet or a MIDI packet). Used for liveness: any traffic from
  /// the peer proves it is still there, not only a 'CK'.
  typedef signal_t<> activity_event_t;
  activity_event_t activity_event;

  static bool is_command(io_bytes_reader &);
  static bool is_feedback(io_bytes_reader &);

  rtppeer_t(std::string _name);
  ~rtppeer_t(); // NOLINT(bugprone-exception-escape)

  bool is_connected() { return status == CONNECTED; }
  bool is_disconnected() { return status & DISCONNECTED; }
  static bool is_disconnected(status_e st) { return st & DISCONNECTED; }
  void reset();
  /// Apply the playout strategy/parameters and reset the stream playout state.
  void configure_playout(const playout_config_t &config) {
    playout_config = config;
    playout.set_config(config);
  }
  playout_stats_t playout_stats() { return playout.stats(); }
  /// End the incoming stream state (notes, journal, sequence tracking) because
  /// the remote started a new session on the same connection, keeping the
  /// connection status and the session identifiers.
  void reset_session();
  void data_ready(io_bytes_reader &&, port_e port);
  void disconnect();

  void parse_command(io_bytes_reader &, port_e port);
  void parse_feedback(io_bytes_reader &);
  void parse_command_ok(io_bytes_reader &, port_e port);
  void parse_command_in(io_bytes_reader &, port_e port);
  void parse_command_ck(io_bytes_reader &, port_e port);
  void parse_command_by(io_bytes_reader &, port_e port);
  void parse_command_no(io_bytes_reader &, port_e port);
  static int read_delta_time(io_bytes_reader &, uint32_t &delta_time);
  int next_midi_packet_length(io_bytes_reader &);
  void parse_midi(io_bytes_reader &);
  void parse_sysex(io_bytes_reader &, int16_t length, local_time_t arrival,
                   uint32_t cumulative_delta_ticks);

  /// Emit an incoming MIDI event: records it in the recovery journal receiver
  /// state (at arrival time) and forwards it to the midi_event subscribers with
  /// its local play deadline.
  void emit_midi(const io_bytes_reader &, local_time_t arrival,
                 local_time_t play_at, bool monotonic_clamp = false);

  /// Build and send an RTP MIDI packet with these events, plus the recovery
  /// journal section (J=1) when journaling is enabled.
  void send_midi_packet(const io_bytes_reader &events, local_time_t play_at);

  /// Send a MIDI list too long for one packet (a long SysEx), cut into RFC 6295
  /// segments, one packet each. See send_midi().
  void send_midi_segmented(const io_bytes_reader &events, local_time_t play_at);

  void send_midi(const io_bytes_reader &buffer, local_time_t play_at);
  void send_goodbye(port_e to_port);

  /// Send an 'RS' receiver feedback packet on the control port, with the
  /// extended sequence number of the highest packet received.
  void send_feedback();
  /**
   * Send a guard packet: an RTP MIDI packet with an empty MIDI command list and
   * only the recovery journal, so a peer that missed something can still repair
   * it (RFC 4696 Section 4.2). Returns false when not connected or when
   * journaling is disabled.
   */
  bool send_journal_packet();
  /// Compute the outgoing 32-bit wire timestamp for a packet. With a play_at
  /// this is now + remaining delay, monotonically clamped per outgoing stream;
  /// without one (guard packets) it is the current wire clock, still clamped.
  uint32_t packet_timestamp_for(std::optional<local_time_t> play_at);
  /// Write and send one packet with an already chosen RTP timestamp.
  void write_midi_packet(const io_bytes_reader &events, uint32_t timestamp);
  void connect_to(port_e rtp_port);
  void send_ck0();
  uint64_t get_timestamp();
};
} // namespace rtpmidid

ENUM_FORMATTER_BEGIN(rtpmidid::rtppeer_t::status_e);
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::NOT_CONNECTED,
                       "NOT_CONNECTED");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::CONTROL_CONNECTED,

                       "CONTROL_CONNECTED");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::MIDI_CONNECTED,
                       "MIDI_CONNECTED");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::CONNECTED, "CONNECTED");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::DISCONNECTED,
                       "DISCONNECTED");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::DISCONNECTED_CANT_CONNECT,
                       "DISCONNECTED_CANT_CONNECT");
ENUM_FORMATTER_ELEMENT(
    rtpmidid::rtppeer_t::status_e::DISCONNECTED_PEER_DISCONNECTED,
    "DISCONNECTED_PEER_DISCONNECTED");
ENUM_FORMATTER_ELEMENT(
    rtpmidid::rtppeer_t::status_e::DISCONNECTED_CONNECTION_REJECTED,
    "DISCONNECTED_CONNECTION_REJECTED");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::DISCONNECTED_DISCONNECT,
                       "DISCONNECTED_DISCONNECT");
ENUM_FORMATTER_ELEMENT(
    rtpmidid::rtppeer_t::status_e::DISCONNECTED_CONNECT_TIMEOUT,
    "DISCONNECTED_CONNECT_TIMEOUT");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::status_e::DISCONNECTED_CK_TIMEOUT,
                       "DISCONNECTED_CK_TIMEOUT");
ENUM_FORMATTER_ELEMENT(
    rtpmidid::rtppeer_t::status_e::DISCONNECTED_NETWORK_ERROR,
    "DISCONNECTED_NETWORK_ERROR");
ENUM_FORMATTER_END();

ENUM_FORMATTER_BEGIN(rtpmidid::rtppeer_t::port_e);
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::port_e::MIDI_PORT, "MIDI_PORT");
ENUM_FORMATTER_ELEMENT(rtpmidid::rtppeer_t::port_e::CONTROL_PORT,
                       "CONTROL_PORT");
ENUM_FORMATTER_END();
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

#include "local_alsa_peer.hpp"
#include "aseq.hpp"
#include "json.hpp"
#include "mididata.hpp"
#include "midipeer.hpp"
#include "midirouter.hpp"
#include "rtpmidid/iobytes.hpp"

using namespace rtpmididns;

local_alsa_peer_t::local_alsa_peer_t(const std::string &name_,
                                     std::shared_ptr<aseq_t> seq_)
    : seq(seq_), name(name_) {
  port = seq->create_port(name);
  INFO("Created alsapeer {}, port {}", name, port);

  midi_connection = seq->midi_event[port].connect([this](snd_seq_event *ev) {
    rtpmidid::io_bytes_static<1024> data;
    auto datawriter = rtpmidid::io_bytes_writer(data);
    mididata_decoder.ev_to_mididata_f(ev, datawriter,
                                      [this](const mididata_t &mididata) {
                                        router->send_midi(peer_id, mididata);
                                      });
  });
}

local_alsa_peer_t::~local_alsa_peer_t() { seq->remove_port(port); }

void local_alsa_peer_t::send_midi(midipeer_id_t from, const mididata_t &data) {
  (void)from;
  packets_recv += 1;
  seq->send_midi_to_subs(port, mididata_encoder, data);
}

json_t local_alsa_peer_t::status() {
  return json_t{
      {"name", name},
      {"port", port},
      {"playout", seq->playout_status()},
      //
  };
}

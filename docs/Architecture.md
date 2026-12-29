# Architecture

These are some random notes on the rtpmidi internal architecture.

See also: [recovery journal](architecture/recovery-journal.md),
[bounded-latency playout / de-jitter design](architecture/bounded-latency.md)
(experimental branch).

## `midipeer_t`

Internally all connections to ALSA, to network, to rtpmidi... anything that can
send or receive MIDI are a `midipeer_t`. Each one has a specific mission and
they coordinate to accomplish all the possible actions.

All `midipeer_t` are stored (`std::shared_ptr`) at the `midirouter_t` that
also is in charge of keeping tabs on connections and resending midi packets
from one peer to the connected ones.

## `local:alsa:multi:listener`

Exports an ALSA `Network` port. Any ALSA connection there creates a new
`network_rtpmidi_listener_t` server. Data is properly routed to/from that
`network_rtpmidi_listener_t`.

It does an impersonated send of data to the `network_rtpmidi_listener_t` and from
it to the right ALSA port.

## `local:alsa:listener`

Created manually or via mDNS/Avahi/Bounjour it creates a local ALSA port
which, when a connection is kept, connects to a remote rtpmidi server.
Connects to a `network_rtpmidi_client_t`.

## `local:alsa:peer`

Just redirects MIDI to/from an ALSA port. Used by `network_rtpmidi_multi_listener_t`

## `network:rtpmidi:client`

Stores an `rtpclient_t` RTP client that connects to a remote peer and redirecs all
MIDI data as needed.

It's used by `local_alsa_listener_t` and is ver similar to `network_rtpmidi_peer_t`, but this
is for a `rtpmidiclient_t`.

## `network:rtpmidi:multi:listener`

Creates a RTP server port on which whenever an RTP peer connects creates
both a `local_alsa_peer_t` and a `network_rtpmidi_peer_t` and connects them.

It does not send nor receive MIDI data.

It does the network interfacing for several `network:rtpmidi:server`, as it
receives the connection, but then the data is sent to the worker.

Maybe it can be removed as a `midipeer_t` as it does not really send nor receive
midi to/from the router. It instead has a list of the workers and send the
raw network data to them, and they parse it and do whatever.

## `network:rtpmidi:listener`

Exports a RTP MIDI port and mDNS, so that any external rtpmidi client can
connect. All connected peers send/receive data from this peer.

## `network:rtpmidi:server`

A connection from a rtppeer_t that send/receives MIDI.

## Connection liveness, reconnection and session identity

### Peer identity

Sessions are identified by the Apple protocol tuple `(initiator token, source
IP, control port)`:

- A re-`IN` with the same token and transport is a retransmission or restart of
the same peer. It is answered with `OK` without announcing a new connection;
the stream is reset when the remote SSRC (or token) changed, silencing the old
stream's notes and starting a fresh recovery journal.
- An `IN` from a new source port or IP is a new peer, and the old one is left
to the silence timeout unless it reconnects on the same transport.
- An `IN` from the same transport with a new initiator token reuses the peer
  (it is the same client socket reconnecting). The stream is reset and the
  existing ALSA port/router connections are kept.
- `OK`/`NO` are matched by token and transport.

Clients keep their local UDP port across reconnects, so the remote sees the
same transport, and generate a fresh initiator token **and a fresh local
SSRC** for every connection attempt. The new SSRC lets the remote map the new
session to the new peer without confusing it with a stale peer of the previous
session (which may survive until its own CK timeout if goodbyes could not be
delivered during a network switch).

Incoming packets are validated against the expected remote SSRC:

- RTP MIDI data, `CK` and `RS` packets from another SSRC are ignored. The
  warning for stale MIDI is rate-limited (30 s) so an old peer cannot flood the
  log while it expires.
- `CK` replies from a stale peer must not reset the client's latency state
  machine, and `RS` from a stale peer must not advance journal feedback.

### Liveness

- **Server**: the two-port handshake has a 5 s timeout (`handshake_timeout`).
  A connected peer is reaped after 60 s without any valid packet
  (`ck_timeout`); commands, `RS` and MIDI all count as activity, not only `CK`.
  The server also sends a `CK0` probe every 10 s (`ck_probe_interval`), and
  re-arms the silence timeout when the answer arrives.
- **Client**: sends `CK0` every 2 s for the first six samples, then every 25 s
  (`ck_short_period` / `ck_long_period`), waiting up to `connect_timeout`
  (10 s) for each answer. A timeout or a peer goodbye goes through
  `TryConnectToAllKnownDNS`, which re-resolves every known endpoint and retries
  immediately; only an exhausted address list waits `reconnect_timeout`
  (30 s) before the next cycle.

On reconnect, `rtpclient_t` closes and reopens its UDP sockets (keeping the
local port), re-resolves DNS, and reuses the same `rtppeer_t`. The local ALSA
port owned by `local_alsa_listener_t`, its router connections and the
`network_rtpmidi_client_t` peer stay alive, so an attached DAW connection
survives the network drop. Inbound peers in per-peer mode
(`network_rtpmidi_multi_listener_t`) still recreate their ALSA port if the
peer session is dropped, but a same-transport `IN` reconnect reuses the peer
and preserves it.

### Local interface changes

`network_monitor_t` (`lib/network_monitor.cpp`) listens to rtnetlink
(`RTM_NEWLINK`/`RTM_DELLINK`/`RTM_NEWADDR`/`RTM_DELADDR`) on a poller fd and
emits one `interface_change_event` per burst. It is a lazily created
process-wide singleton; if the netlink socket cannot be opened it is inert.

- Clients restart the short CK phase immediately on the event. The first
  `CK0` goes out right away; if the peer does not answer in
  `connect_timeout`, the normal timeout path reconnects through fresh DNS and
  a new token/SSRC. If it answers, the connection and latency sampling
  continue.
- Servers send an immediate `CK0` to every connected peer and use a shortened
  `interface_change_timeout` (5 s). An answer restores the normal
  `ck_timeout`; silence reaps the stale peer so the remote can reconnect
  cleanly.
- mDNS bookkeeping is interface-aware: an endpoint is only removed when no
  other interface still announces it, resolver failures do not tear down a
  live peer, and endpoint additions/removals reach the live `rtpclient`. A
  service removed from mDNS drops its endpoint but keeps the ALSA port while
  an ALSA client is still connected.

## Resource limits and malformed input

The network parsers treat every packet as hostile input and keep all
per-connection state bounded:

- **RTP MIDI / control parsers** validate every length and offset before reading
  (`io_bytes_reader`, `packet_t`). Malformed packets throw, are caught by the
  poller, and never abort the daemon. `read_str0()` handles unterminated names,
  MIDI delta times are limited to 4 octets, and MIDI-list lengths/deltas cannot
  overrun the packet section.
- **SysEx reassembly** is capped by `rtppeer_t::max_sysex_bytes` (default 4 MiB,
  configurable in `[general] max_sysex_bytes` in `default.ini`; accepts a byte
  count or K/M/G suffixes). A peer that keeps sending continuation segments
  past the cap has the partial SysEx dropped with a rate-limited warning;
  `reset()` / `reset_session()` also discard partial SysEx.
- **Server peer table** is capped by `rtpserver_t::max_peers` (default 64,
  configurable in `[general] max_peers` in `default.ini`; also applied to the
  mDNS discovery peer table). New `IN` requests beyond the cap are ignored with
  a rate-limited warning. Incomplete two-port `IN` handshakes are reaped by
  `handshake_timeout` (5 s), so they can never wait forever; connected peers
  are reaped by `ck_timeout` (60 s).
- **Control socket** accepts at most `control_socket_t::max_clients` (32)
  concurrent clients; excess connections are closed.
- **mDNS** is unauthenticated: `mdns_rtpmidi_t::max_remote_announcements`
  (256), `rtpmidi_remote_handler_t::max_peers` (64) and
  `local_alsa_listener_t::max_endpoints` (32) bound the remote peer/endpoint
  tables that a flood of announcements can create.
- **Playout** uses bounded sliding windows (`rolling_samples_t::max_samples`,
  4096 samples) and tracks at most `playout_t::max_pending_deadlines` (4096)
  pending deadlines, so a burst or future-timestamp flood cannot grow memory
  without limit.
- **Recovery journal decoding** is bounded by the protocol: at most 16 channel
  journals, 128 note/controller logs each, and the channel `LENGTH` skip field.

`tests/test_fuzz.cpp` runs deterministic mutation fuzzing over the RTP-MIDI,
Apple control, packet helper and journal decoders (plus random inputs), keeps a
peer stateful for batches of mutations, and has explicit regressions for the
SysEx cap, peer-table cap/handshake reaping, and playout buffer caps. It runs in
both the journaling-on and journaling-off builds. `make test` includes it.

For coverage-guided fuzzing use the optional Clang/libFuzzer targets
(`-DENABLE_LIBFUZZER=ON`, targets in `tests/fuzz_*.cpp`, seed corpora in
`tests/fuzz_corpus/`, dictionary in `tests/fuzz_rtpmidi.dict`); see
[docs/FUZZING.md](FUZZING.md) for commands and the full technique checklist.

For longer campaigns there is also a crash-isolated supervisor mode:

```sh
make fuzz                                       # until Ctrl-C, all CPU cores
make fuzz FUZZ_ARGS="--seconds 3600 --jobs 8"
./build/tests/test_fuzz --long-fuzz --iterations 1000000 --seed 1234 --jobs 4
```

By default `--long-fuzz` forks one worker per CPU core (`--jobs N` / `-j N`
to choose explicitly; total `--iterations` is divided across workers and each
worker uses a distinct derived seed). Each worker runs randomized
transformations continuously across all parsers. If
it crashes (SIGSEGV/SIGABRT/SIGBUS/SIGILL/SIGFPE), or stops making progress for
`--hang-timeout` seconds, the parent writes the failing input to
`<crash-dir>/case.bin` and metadata to `case.txt`, generates a core dump with
`gcore` when available (`core.<child-pid>` in the crash directory; otherwise it
prints the kernel `core_pattern`/`coredumpctl` information), and prints every
location. A crash directory defaults to `./rtpmidid-fuzz-crash-<timestamp>-<pid>`
or can be set with `--crash-dir`. `--crash-after N` deliberately triggers
SIGSEGV at iteration N to self-test the reporting path.

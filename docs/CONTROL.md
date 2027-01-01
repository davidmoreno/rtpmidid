# Control protocol

rtpmidi can be controlled using a UNIX socket file. By default it is at
`/var/run/rtpmidid/control.sock` with mode `0660` and group `audio` (configure
with `control_group=...` in `[general]` or `--control-group`). The daemon user
and members of that group can use the control protocol; other users cannot.
The Debian/RPM systemd unit runs the daemon as `rtpmidid` with `Group=audio`,
so this matches the packaged setup.

WARNING: This directory may not exist or not have proper permissions. The
final location can be set at execution time with `./rtpmidid --control PATH`
or create and allow the default location with (replace USER with your username):

```shell
sudo mkdir /var/run/rtpmidid/
sudo chown :USER /var/run/rtpmidid/
```

Current there is only a line based protocol: User writes a command with some
parameters and a JSON answer is returned.

In the future a full JSON RPC protocol might be used.

## CLI

There is a very basic CLI at `cli/rtpmidid-cli.py` that receives command line
arguments and are sent as commands:

```shell
cli/rtpmidid-cli.py help
cli/rtpmidid-cli.py stats
cli/rtpmidid-cli.py connect 192.168.1.13:3000
```

or the three in one, separate them with a single `.`:

```shell
cli/rtpmidid-cli.py help . stats . connect 192.168.1.13:3000
```

## Line based protocol example:

```shell
$ rlwrap nc -U /tmp/rtpmidid.sock
stats
{
    "version": "0.0.1",
    "uptime": 200.0,
    "clients": [

    ],
    "servers": [

    ]
}
```

Hint: `rlwrap` allows to use readline on any command that uses stdin, as netcat.

If there is an error the `error` key will be present, and an optional code.

# Commands

## help

Shows some help about supported commands.

## stats

Shows stats about the current connections.

## quit | exit

Stops rtpmidid

## connect ADDRESS

Imports a remote RTP-MIDI peer by IP address or IP:port:

```shell
cli/rtpmidid-cli.py connect 192.168.1.13
cli/rtpmidid-cli.py connect 192.168.1.13:5004
```

Port 5004 is used by default. This creates the local ALSA port for that peer;
connecting an ALSA client to it establishes the RTP-MIDI connection.

# Events

The server might send asynchornous events on some moments, for subscribed
events (as connections, latency updates) or special events as shutdown.

They will be identified by "event" and then a "code" and "detail".

Example:

```json
{ "event": "close", "detail": "Shutdown", "code": 0 }
```

Known events:

## 0. shutdown

Server is shutting down and will not receive more commands.

## 1. message too long

There is limited size for commands to be received by the server, if too long
this message is sent.

# Tips and tricks

## Use jq to show some data, csvlook as table

```sh
rtpmidid-cli /tmp/rtpmidid.sock status | jq -r "[\"id\", \"name\", \"type\", \"recv\", \"sent\", \"address\", \"send_to\", \"status\", \"latency_ms\"],(.result.router[]|[.id, .name, .type, .stats.recv, .stats.sent, .peer.remote.hostname // \"-\", .send_to[0], (.peers[0].status // .peer.status // (.peers|length)), (.peer.latency_ms // .peers[0].latency_ms)]) | @csv" |csvlook
```

## Playout / latency statistics

`status` returns the playout statistics of each RTP-MIDI peer under
`peer.playout` (or `playout` for local ALSA peers):

- `strategy`, `buffer_ms`, `offset_ms`, `excess_delay_ms`,
  `excess_delay_p95_ms`, `excess_delay_p99_ms`
- `playout_latency_p95_ms`, `playout_latency_p99_ms` (scheduled lead time)
- `late_events`, `late_pct`, `max_late_ms`, `dropped_events`
- `resizes`, `resyncs`, `events_timed`, `events_immediate`

RTP output stats are under `peer.rtp_output` (`forwarded_events`,
`monotonic_clamps`, `max_forwarded_delay_ms`); incoming RTP stats are under
`peer.rtp_input` (`received_events`, `monotonic_clamps`,
`max_playout_delay_ms`). ALSA and rawmidi sink statuses also include their own
`playout` object with executed/missed/lateness metrics.

The CLI top view shows the playout buffer and p95/p99 playout latency, plus the
late event count/percentage/max lateness. The periodic daemon log also emits one
aggregated `Playout <peer>: ...` INFO line every 30 seconds for peers with new
events; missed sink deadlines are logged as rate-limited WARNINGs.

```sh
rtpmidid-cli /tmp/rtpmidid.sock status | jq '.result.router[] | select(.peer.playout) | {id, name, playout: .peer.playout, rtp_output: .peer.rtp_output}'
```

## Recovery journal statistics

`status` returns per-peer recovery journal counters under `peer.journal`
(for listener peers each item of `peers[]` has its own `journal`):

- `enabled` — false when built with `LIBRTPMIDID_ENABLE_JOURNALING=OFF`
- `journals_received`, `journals_sent`, `guard_packets`
- `losses`, `out_of_order`, `malformed`
- `feedback_sent`, `feedback_received`
- `notes_repaired_on`, `notes_repaired_off`, `notes_skipped`, `notes_unknown`,
  `notes_silenced` (Chapter N)
- `controllers_repaired` (Chapter C; also counts Bank Select CCs emitted while
  repairing a Program Change)
- `pitch_bends_repaired` (Chapter W)
- `program_changes_repaired` (Chapter P)

The CLI top view has a `Journal` column showing the repair counters per chapter
as `N<on>/<off> C<cc> W<pitch> P<program>` (or `off` when journaling is
compiled out). The full counters are also in the JSON detail panel at the bottom
of the top view:

```sh
rtpmidid-cli /tmp/rtpmidid.sock status | jq '.result.router[] | select(.peer.journal) | {id, name, journal: .peer.journal}'
```

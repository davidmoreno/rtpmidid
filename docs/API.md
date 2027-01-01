# HTTP management API

The daemon exposes a small HTTP/JSON API for external management programs by
default. It is identical to what the daemon does through the existing control
socket and binds to `127.0.0.1:5004` unless configured otherwise. On startup
the daemon logs the URL to open with an `INFO` message.

All HTTP API requests and the web UI require HTTP Basic authentication.
Users are configured with repeated `[web.user]` sections:

```ini
[general]
web_port=5004

[web.user]
username=admin
password=sha256:rtpmidid:2003fa36687a1cf8f9c0dcca747cf745258d7110c69f6d84383e2f0ef0424f31
```

The default account is `admin` / `rtpmidid`; the password hash above is
`sha256("rtpmidid:" + password)`. A clear-text password is also accepted, but
hashed passwords of the form `sha256:NONCE:SHACODE` are preferred.

The port is configurable in the INI settings or with the `--web-port` and
`--web-address` CLI options. Set `web_port=0` to disable the API:

```ini
[general]
web_port=5004
# web_address=127.0.0.1
# use web_address=0.0.0.0 to listen on all interfaces
# directory containing ui/, openapi.yaml and swagger.html
web_root=/usr/share/rtpmidid
```

Or from the command line:

```sh
rtpmidid --web-port 5004
# optionally:
rtpmidid --web-port 5004 --web-address 0.0.0.0
```

`web_root` defaults to `www` (relative to the current directory), which is what
`make run` uses from the source tree. Packages install the assets under
`/usr/share/rtpmidid` and set that path in the installed `default.ini`; the
installed systemd unit runs with a different working directory, so the
absolute path is required there. `--web-root` overrides `web_root`.

TCP port 5004 can be used for HTTP even when RTP-MIDI is using UDP 5004;
choose another port only if the TCP port is already occupied.

This is intentionally a small management API, not a replacement for the
RTP-MIDI protocol or for the control socket.

## Endpoints

All responses are JSON. Errors use an HTTP error status and a body such as
`{"error": "peer not found"}`.

The root URL is an endpoint overview (`GET /`), so the URL printed by the daemon
can be opened directly in a browser.

### `GET /api/v1/health`

Returns `{"status":"ok","version":"..."}`.

### `GET /api/v1/peers`

Returns the router peer list as a JSON array. Each item contains the existing
peer status data, including `id`, `type`, `name`, `send_to`, `stats`, peer
connection state, latency, playout and recovery-journal statistics when those
are available.

### `GET /api/v1/peers/{id}`

Returns one peer's status object. Unknown IDs return `404`.

### `POST /api/v1/peers`

Creates a peer and returns `201` with `id` and the new peer status. Supported
types are the same peer factories used by the control socket:

```json
{"type":"network_rtpmidi_client_t","name":"Synth","hostname":"192.168.1.20","port":5004}
{"type":"network_rtpmidi_listener_t","name":"Studio","udp_port":5004}
{"type":"local_rawmidi_t","name":"Keys","device":"/dev/snd/midiC1D0"}
{"type":"local_alsa_peer_t","name":"Local"}
```

`name` and `type` are required. For `local_rawmidi_t`, `device` must be a
rawmidi device path of the form `/dev/snd/midiC<card>D<device>`.

### `DELETE /api/v1/peers/{id}`

Removes the peer. Unknown IDs return `404`.

### `GET /api/v1/connections`

Returns the current directed router edges:

```json
{"connections":[{"from":1,"to":2},{"from":2,"to":1}]}
```

### `POST /api/v1/connections`

Creates one directed edge:

```json
{"from":1,"to":2}
```

Both peers must exist. Returns `201` and the created edge.

### `DELETE /api/v1/connections/{from}/{to}`

Removes one directed edge.

### Device export/import

`GET /api/v1/list` returns local (`location=local`) and network
(`location=network`) device entries. Every entry includes `id`, `name`, `type`,
`location`, `config`, `exported`, `imported`, `connected`, `status` and
`peer_ids`. Exported local entries may include `share` (`{"addresses":[...],
"port":N}`) with the local IP addresses and RTP-MIDI control port to share.
Imported network entries include `local` (`{"type":"alsa-seq","name":"...",
"address":"client:port",...}`) describing the local MIDI endpoint. Entries with
active RTP-MIDI connections include a `connections` array (one item per
connected peer, even when one exported server has several remote clients) with
each peer's latency (`latency_ms`), playout/latency compensation (`playout`),
recovery journal counters (`journal`), outgoing RTP stats (`rtp_output`) and
incoming RTP stats (`rtp_input`, with `received_events`, `monotonic_clamps` and
`max_playout_delay_ms`).

Local `alsa-seq` and `rawmidi` devices can be exported or unexported:

```sh
curl -u admin:rtpmidid -X POST http://127.0.0.1:5004/api/v1/device/export \
  -H 'Content-Type: application/json' -d '{"id":"alsa-seq:128:0"}'
curl -u admin:rtpmidid -X POST http://127.0.0.1:5004/api/v1/device/unexport \
  -H 'Content-Type: application/json' -d '{"id":"alsa-seq:128:0"}'
```

`device.export` connects a local ALSA port to the configured Network Export
peer (`local_alsa_multi_listener_t`) or creates the rawmidi + RTP-MIDI pair.
`device.unexport` removes that connection/pair. Internal daemon ports, ALSA
System ports, mDNS/rtpmidid servers and network entries are rejected.

Network entries represent mDNS-discovered endpoints, configured `connect_to`
endpoints and existing `local_alsa_listener_t` peers:

- `discovered`: no matching local `local_alsa_listener_t` midipeer exists.
- `available`: a local listener midipeer exists, but it has no router
  connections.
- `connected`: a local listener midipeer exists and has router connections
  (normally a `network_rtpmidi_client_t` worker).

`imported` is true for `available` and `connected`. The actions are
`device.import` (`{"id":"..."}`) to create the local listener,
`device.unimport` (or the equivalent `device.disconnect`) to drop the client
and remove the local listener, returning the entry to `discovered`. To
disconnect only an ALSA sequencer target and keep the imported listener, use
`alsa.disconnect` with `local.address` and the target from
`local.alsa_connections`; the entry then returns to `available`.
`local.alsa_connections` is an array of `{"address":"CLIENT:PORT",
"name":"..."}` entries, one per connected ALSA sequencer port. The web UI
shows a **DISCONNECT** button for each entry and does not unimport the peer.

A peer that is not discovered via mDNS can be imported manually by address:

```sh
curl -u admin:rtpmidid -X POST http://127.0.0.1:5004/api/v1/connect \
  -H 'Content-Type: application/json' -d '{"address":"192.168.1.20"}'
curl -u admin:rtpmidid -X POST http://127.0.0.1:5004/api/v1/connect \
  -H 'Content-Type: application/json' -d '{"address":"192.168.1.20:5004"}'
```

`connect` accepts an IPv4/hostname with optional port (default 5004) or a
bracketed IPv6 address with optional port. Optional `name` and
`local_udp_port` keys are accepted. It creates the same
`local_alsa_listener_t` as `device.import` and the new entry appears at the end
of the network device list as `available`.

### ALSA sequencer connections

The ALSA sequencer routes expose a small `aconnect -l` / `aconnect SRC DST`
surface so local ALSA devices can be patched to other ALSA ports, including the
local ALSA ports of imported RTP-MIDI peers. Connecting to an imported peer's
port starts its RTP client automatically (and disconnecting stops it).

- `GET /api/v1/alsa/list` returns every ALSA sequencer client and port with its
  name, address (`CLIENT:PORT`), capability flags (`read`, `write`, `subs_read`,
  `subs_write`), current outgoing/incoming connections (`to`/`from`), and for
  daemon-owned ports `daemon: true` plus a `role` (`network_export`,
  `remote_peer`, `remote_client`, `internal`) and `role_name`.
- `POST /api/v1/alsa/connect` with `{"from":"C:P","to":"C:P"}` connects
  `from -> to`. `bidirectional` defaults to `true`, so it also attempts
  `to -> from`; directions are attempted independently and returned in
  `results` (`ok`, `already`, `error`). If one direction is impossible (for
  example a read-only port), the successful direction is kept and `warnings`
  reports the other.
- `POST /api/v1/alsa/disconnect` uses the same body and disconnects both
  directions by default, returning per-direction `removed` flags.

In the web UI, imported network entries with a local ALSA port have a
**CONNECT ALSA...** button that opens a modal listing all ALSA sequencer ports
and their connections, like `aconnect -l`. **CONNECT** makes the bidirectional
subscription (or the directions the ports allow) and **DISCONNECT** removes it.
Connecting the imported peer's local ALSA port to, for example, a local
keyboard or DAW port also starts the RTP-MIDI connection to the remote end.

These commands are also available over the Unix control socket because they are
part of the shared command registry.

## Command routes / OpenAPI

The control command catalogue is shared by the Unix socket and HTTP API. Each
command is available at exactly one method `/api/v1/<name with dots replaced
by />`: read-only commands (`status`, `help`, `list`, `alsa.list`) use `GET`
(query parameters), and mutating commands use `POST` with a JSON body. `GET
/api/v1` lists every route with its `method`; calling a command path with the
wrong HTTP method returns `405 Method Not Allowed` with an `Allow` header.

OpenAPI is always served at `/openapi.yaml`. The optional Swagger UI at
`/swagger/` is disabled by default (`web_swagger=false`) and loads its assets
from the unpkg CDN; enable it with `web_swagger=true` or `--web-swagger=true`.
When disabled, `/openapi.yaml` remains available and `make openapi` can still be
used after enabling Swagger.

The built-in minimal UI is served at `/ui/` (see [WEB.md](WEB.md) for the web
application manual and configuration options). It shows the local **Export**
tab (`location=local`) and network **Import** tab (`location=network`), with
buttons for export/unexport and import/unimport/disconnect backed by the
`/api/v1/device/*` commands above. The UI is vanilla HTML/CSS/JS and uses a
dark navy, white and orange brutalist theme. Its files (`ui/index.html`,
`ui/app.js`, `ui/style.css`), plus `openapi.yaml` and `swagger.html`, are read
from the configured `web_root`; if the UI directory is missing the daemon logs
a warning at startup.

## Scope

This is the minimum useful shared surface for external programs: inspect peers
and their statistics, create/remove peers, and inspect/create/remove router
connections. Authentication, TLS, live WebSocket notifications, MIDI
streaming and bulk configuration are deliberately left to clients built on
top of this API or to the existing control socket.

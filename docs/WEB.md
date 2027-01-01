# Web control application

`rtpmidid` ships a small built-in web application and HTTP/JSON management API.
The web application is served by the daemon itself, uses no external frontend
framework, and is the browser front end for the same device/list/ALSA commands
that the control socket exposes.

**Default address:** <http://127.0.0.1:5004/ui/>. The web server listens on
**localhost only** (`127.0.0.1`, TCP port `5004`) by default and requires HTTP
Basic authentication (default login `admin` / `rtpmidid`). To reach it from
another machine, bind it to all interfaces with `--web-address 0.0.0.0` or
`web_address=0.0.0.0` in the INI file.

It can:

- export local ALSA sequencer and raw-MIDI devices to RTP-MIDI;
- import mDNS-discovered and configured RTP-MIDI endpoints, or import a peer
  manually by IP / IP:port;
- show connection health (latency, playout, recovery journal and RTP output
  counters);
- list ALSA sequencer ports and patch them together (an `aconnect`-style modal).

The UI is an administrative tool, not a MIDI streamer or a DAW. For the
REST API request/response reference see [API.md](API.md); the machine-readable
OpenAPI document is served at `/openapi.yaml` and kept in
[`www/openapi.yaml`](../www/openapi.yaml).

## Quick start

```sh
rtpmidid --web-port 5004 --web-address 127.0.0.1 --web-root www
```

Open <http://127.0.0.1:5004/ui/> (or <http://127.0.0.1:5004/>, which redirects
to `/ui/`). This is localhost-only unless you change `web_address` or
`--web-address`; `0.0.0.0` binds on every IPv4 interface. The browser asks for
HTTP Basic authentication. With the shipped `default.ini` the account is
`admin` / `rtpmidid`.

From the source tree, `make run` already passes `--web-root www`; installed
packages place the assets in `/usr/share/rtpmidid` and set `web_root` in the
installed `default.ini`.

TCP port `5004` can be shared with RTP-MIDI, which uses UDP `5004`. Change
`web_port` only if TCP `5004` is already in use on the host.

## Configuration options

Web options can be set in the `[general]` section of an INI file or from the
command line. Command-line arguments are applied in order; `--ini FILE` loads
an INI file, so put `--ini` before options that should override it.

### Command line

| Option | Default | Description |
|---|---|---|
| `--web-port PORT` | `5004` | TCP port for the HTTP API and web UI. `0` disables the web server completely. Valid values are `0`–`65535`. |
| `--web-address ADDRESS` | `127.0.0.1` | Interface to bind. `127.0.0.1` accepts local connections only; `0.0.0.0` listens on every IPv4 interface. |
| `--web-root DIR` | `www` | Directory containing the UI and documentation assets: `ui/index.html`, `ui/app.js`, `ui/style.css`, `openapi.yaml` and `swagger.html`. Installed packages use `/usr/share/rtpmidid`. Relative paths are resolved from the daemon's working directory. |
| `--web-swagger true` or `--web-swagger=1` | disabled | Enables the optional Swagger UI at `/swagger/`. The value must be `true` or `1` to enable; any other value disables it. `/openapi.yaml` is always served even when Swagger is disabled. |

### INI file

```ini
[general]
# HTTP/JSON management API on TCP (can share the RTP-MIDI port number).
# Set web_port=0 to disable the web server.
web_port=5004
web_address=127.0.0.1
# Directory with ui/, openapi.yaml and swagger.html.
web_root=/usr/share/rtpmidid
# Optional Swagger UI page (assets are loaded from a CDN).
web_swagger=false

[web.user]
username=admin
password=sha256:rtpmidid:2003fa36687a1cf8f9c0dcca747cf745258d7110c69f6d84383e2f0ef0424f31
```

| INI key | Default | Description |
|---|---|---|
| `web_port` | `5004` | TCP listen port; `0` disables the HTTP server. |
| `web_address` | `127.0.0.1` | Bind address. Use `0.0.0.0` to accept connections from other hosts. |
| `web_root` | `www` | Asset directory. The daemon logs a warning at startup and serves 404s for `/ui/` if the UI directory is missing. |
| `web_swagger` | `false` | `true` or `1` enables `/swagger/`; anything else disables it. |
| `[web.user] username` | — | Username for HTTP Basic authentication. The section is repeatable, so several users can be configured. |
| `[web.user] password` | — | Clear-text password (accepted, but warns at startup) or `sha256:NONCE:HASH`, where `HASH` is the SHA-256 hex digest of `NONCE + ":" + password`. |

The built-in `admin` account with password `rtpmidid` is always present in the
daemon settings; the default `[web.user]` section in `default.ini` repeats that
account. Additional `[web.user]` sections add users. Because this default
account is well known, keep the default loopback bind (`web_address=127.0.0.1`)
and do not expose the HTTP port to untrusted networks unless you put it behind
a TLS-authenticating reverse proxy.

To generate a hashed password:

```sh
printf '%s' 'my-nonce:my-secret-password' | sha256sum
# use the output in: password=sha256:my-nonce:<hex digest>
```

The `NONCE` is stored in clear text and is not a salt in the cryptographic
sense; it prevents the password hash from matching a plain password hash.

## The web interface

The page is a single view with a fixed header and no bundler or external
JavaScript. It polls the device list every 10 seconds; **REFRESH** fetches
immediately and also re-fetches the version and API discovery links at load.

### Header

- **RTPMIDID / CONTROL** and the version badge (read from
  `GET /api/v1/health`).
- **EXPORT** and **IMPORT** tabs. The active tab is highlighted.
- **REFRESH** forces a reload of the active tab.
- All responses from the daemon use `Cache-Control: no-store`, so a daemon
  upgrade is picked up by a page reload.

### EXPORT tab — local devices

The **EXPORT** tab shows local export candidates:

- ALSA sequencer ports (`type=alsa-seq`), excluding the daemon's own ports and
  ALSA System ports;
- raw-MIDI devices (`type=rawmidi`) known from the INI file or created at
  runtime.

Each device row shows its name, a green `LOCAL alsa-seq CLIENT:PORT` or
`LOCAL rawmidi /dev/...` line, remaining configuration (raw-MIDI name/port
settings when present), and its state:

| Badge | Meaning | Actions |
|---|---|---|
| `EXPORTED` | The local device is connected to the export RTP-MIDI peer or has a raw-MIDI RTP peer pair. | **UNEXPORT** |
| `AVAILABLE` | The device is not currently exported. | **EXPORT** |

When a device is exported, the row also shows:

- `SHARE rtpmidi address:port` — this host's local IP address(es) and the
  RTP-MIDI control port remote peers can connect to. Each `address:port` is
  clickable and copies its value to the clipboard;
- for raw-MIDI devices configured to connect to a remote host, `REMOTE rtpmidi
  host:port` (also clickable to copy).

The **EXPORT** action calls `POST /api/v1/device/export` with `{"id":"..."}`;
**UNEXPORT** calls `POST /api/v1/device/unexport`. The daemon connects the
device to the configured Network Export peer or creates/removes the raw-MIDI
RTP-MIDI pair.

### IMPORT tab — network devices

The **IMPORT** tab shows network endpoints: mDNS-discovered RTP-MIDI services,
statically configured `connect_to` endpoints, and imported listeners. Each row
shows its name and the remote endpoint as a `REMOTE rtpmidi host:port` line
(orange and clickable to copy, like the manual import address) instead of
separate `hostname=`/`port=` configuration fields.

| Status badge | Meaning | Actions shown |
|---|---|---|
| `DISCOVERED` | Known on the network, but no local listener exists yet. | **IMPORT** |
| `AVAILABLE` | A local listener exists but is not connected to an ALSA target. | **UNIMPORT**, **CONNECT ALSA...** |
| `CONNECTED` | The listener is connected to one or more ALSA targets and routed through a remote client. | **UNIMPORT**, **CONNECT ALSA...**, plus a **DISCONNECT** button per connected ALSA target |

Actions map to:

- **IMPORT** — `POST /api/v1/device/import`, creates the local ALSA listener.
- **UNIMPORT** — `POST /api/v1/device/unimport`, removes that listener.
- **DISCONNECT** (per ALSA target) — `POST /api/v1/alsa/disconnect` with that
  target, removes only that ALSA sequencer connection and keeps the imported
  listener. When the last target is disconnected the entry returns to
  `AVAILABLE`.
- **CONNECT ALSA...** — opens the ALSA sequencer modal for the imported peer's
  local port (shown when the entry has a local ALSA address).

Imported entries also display their local endpoint information:

- a green `LOCAL alsa-seq CLIENT:PORT` line (without peer or first-connection
  names), matching the local device format in the Export tab;
- an **ALSA SEQUENCER CONNECTIONS** block below the connection statistics,
  with one row per connected target (name/address column and **DISCONNECT**
  action column).

#### Manual import

At the bottom of the **IMPORT** tab is the manual import form labelled `IMPORT
RTP-MIDI BY IP OR IP:PORT`. Enter an IPv4 address or hostname, optionally with
`:port` (the port defaults to `5004`), and press **IMPORT**:

```text
192.168.1.20
192.168.1.20:5004
[fe80::1]:5004
```

The form submits `POST /api/v1/connect` with `{"address":"..."}` and creates a
local ALSA listener; the new endpoint appears in the import list as
`AVAILABLE`. IPv6 addresses must be enclosed in brackets when a port is given.

### Raw JSON, status and errors

- **RAW JSON** toggles the raw JSON document returned by `GET /api/v1/list` for
  the active tab, useful for copying data when reporting a problem. The button
  changes to **HIDE JSON** while visible.
- The status line under the page heading shows `FETCHING /api/v1/list?...`,
  then `N DEVICE(S) // <local time>` after each successful refresh. It turns
  red on errors.
- If an API request fails, an error panel appears at the top of the page. It
  shows `NETWORK ERROR` when the browser could not reach the daemon, or
  `HTTP <code> // <reason>` with the request context and server message. The
  known status labels are:

| HTTP status | Label in the UI |
|---|---|
| `401` | `AUTHENTICATION REQUIRED` |
| `403` | `ACCESS DENIED` |
| `404` | `NOT FOUND` |
| `500` | `SERVER ERROR` |
| `503` | `CONTROL UNAVAILABLE` |
| `504` | `CONTROL TIMEOUT` |

  Use **DISMISS** to hide the panel. Failed version or API-discovery requests
  are ignored so they do not replace the device view error.
- Buttons are disabled while their request is in flight; after an action the
  device list is refreshed.

### Connection telemetry

For exported devices and connected network entries, each RTP-MIDI connection
is shown as a nested `CONNECTION i/N` panel:

- `LATENCY` — last, average and standard deviation in milliseconds.
- `PLAYOUT` — strategy, buffer ms, offset ms, excess delay ms, playout latency
  p95 ms, late event count/percentage and dropped events.
- `JOURNAL` — enabled/disabled, loss count, out-of-order count, malformed
  count, repairs for notes on/off (`N`), controllers (`C`), pitch bends (`W`)
  and program changes (`P`), skipped/unknown notes, journals received/sent,
  guard packets and `RS` feedback sent/received.
- `RTP OUT` — forwarded events, monotonic clamps and maximum forwarded delay
  in milliseconds.
- `RTP IN` — received events, playout monotonic clamps and maximum playout
  delay in milliseconds.

Metric lines are coloured red when the journal has losses, out-of-order or
malformed packets or unknown notes, or when playout has late or dropped
events.

### ALSA sequencer connections modal

**CONNECT ALSA...** opens the `ALSA SEQUENCER CONNECTIONS` modal for the
selected imported peer's local ALSA port. It lists every ALSA sequencer client
and port, like `aconnect -l`:

- `OUT` badge — the port can be read from (output/source capability).
- `IN` badge — the port can be written to (input/destination capability).
- Role badges for daemon-owned ports: `NETWORK EXPORT`, `REMOTE PEER`,
  `REMOTE CLIENT` or `INTERNAL` (the daemon-owned port's role name is shown
  after `//`).
- `THIS DEVICE` marks the imported peer port selected at the top of the modal.
- `SRC -> TARGET` / `TARGET -> SRC` show existing connections to and from the
  selected port, including the peer names for known ports.
- **CONNECT** calls `POST /api/v1/alsa/connect` with
  `{"from":"SRC","to":"TARGET","bidirectional":true}`. It attempts
  `SRC -> TARGET` and `TARGET -> SRC` independently; directions the ports do
  not allow are skipped and reported as warnings. **DISCONNECT** calls
  `POST /api/v1/alsa/disconnect` with the same body and removes both
  directions. The selected `THIS DEVICE` row also shows one **DISCONNECT
  <target>** button per connected ALSA sequencer port, which removes only that
  ALSA connection and keeps the imported listener.
- Connecting the imported peer's local port to an ALSA port (a keyboard, DAW
  port, ...) also starts the RTP-MIDI connection to the remote end.
  Disconnecting it stops the client.

The modal closes with **CLOSE**, clicking the dark backdrop, or pressing
`Escape`. Its status line shows progress, `... OK`, warnings, or errors from
the ALSA operation.

## HTTP routes and assets

- `GET /` redirects to `/ui/`.
- `GET /ui/` serves the web application from `web_root/ui/`.
- `GET /openapi.yaml` always serves the OpenAPI document.
- `GET /swagger/` serves the optional Swagger UI when `web_swagger` is enabled
  (otherwise it returns `404` with an explanation).
- `GET /api/v1` returns API discovery: available command routes, `openapi`,
  `ui` and (when enabled) `swagger`.
- All control commands are exposed at `/api/v1/<command>` as documented in
  [API.md](API.md). `GET` is used for read-only commands (`status`, `help`,
  `list`, `alsa.list`, ...); mutating commands use `POST` with a JSON body.
- `GET /api/v1/health`, `/api/v1/peers`, `/api/v1/connections`,
  `/api/v1/alsa/list` and the `/api/v1/device/*` commands are the routes used
  by the UI.

Every route, including static UI files, requires HTTP Basic authentication.
Unauthorized requests receive `401` with `WWW-Authenticate: Basic
realm="rtpmidid"`. The daemon also limits concurrent connections and request
lifetimes; these limits are not configurable through the web options.

The footer shows the API prefix and links to `/openapi.yaml`; the **API DOCS**
link appears only when `/api/v1` discovery reports Swagger enabled.

## Logging and troubleshooting

- HTTP requests are logged at `INFO` level (`HTTP METHOD TARGET -> status
  bytes=... time=...ms peer=... user-agent=...`). Use `--log-level debug` for
  more daemon detail.
- **UI loads but assets are missing (404)** — check `web_root`/`--web-root`.
  The directory must contain `ui/index.html`, `ui/app.js`, `ui/style.css`,
  `openapi.yaml` and `swagger.html`. Startup logs a warning when the UI
  directory is not found.
- **Browser shows `AUTHENTICATION REQUIRED`** — check the `[web.user]`
  credentials. `curl -u admin:rtpmidid http://127.0.0.1:5004/api/v1/health`
  verifies access outside the browser.
- **`CONTROL UNAVAILABLE` / `CONTROL TIMEOUT`** — the daemon's control queue is
  not available or did not answer in time; check the daemon log.
- **`NETWORK ERROR`** — the browser could not reach the daemon (wrong port,
  daemon stopped, or blocked by firewall).
- **Swagger 404** — enable `web_swagger=true` (or `--web-swagger=true`); the
  Swagger page loads its JavaScript from the unpkg CDN and therefore needs
  internet access in the browser.
- **Port already in use** — change `web_port`; remember RTP-MIDI itself uses
  UDP port `5004` and can coexist with TCP `5004`.

## Scope and limitations

- No TLS/HTTPS is built in; use a reverse proxy for remote access.
- The default credentials are well known; only bind to loopback on untrusted
  networks.
- No MIDI streaming, routing editor, drag-and-drop matrix or WebSocket push.
  The UI polls every 10 seconds and offers the device actions listed above.
- Client-side behaviour is implemented with vanilla Fetch/HTML/CSS/JS; there
  is no external frontend build step.

# Web/API plan and tasks

Goal: turn the prototype HTTP endpoint into a small, documented REST/JSON API
and a minimal built-in UI. The daemon remains the source of truth; the web
server is an adapter over the router and the existing control commands.

## Scope

The API is for managing the daemon, not for streaming MIDI. It must expose:

- daemon status and router state;
- every control command, without maintaining a second hand-written command
  list;
- a `list` command that discovers local and network MIDI endpoints;
- a minimal browser UI with **Export** and **Import** tabs;
- an OpenAPI document and a way to open it locally.

Advanced clients can use the same API independently. Do not build a large
frontend application or route editor in this first version.

## Decisions

### Use a maintained HTTP library

Replace the current hand-written HTTP parsing/socket handling in `src/web.cpp`
with a maintained library. It must provide safe request parsing, bounded
request bodies, response framing and static-file/MIME support.

Selection task: evaluate the available library options and pick the smallest
maintainable one that fits the project build. Do not vendor a large framework
or add a custom HTTP parser. The final choice must be recorded in this file
and linked from the relevant source file.

### Dynamic routes from the control commands

The control command table in `src/control_socket.cpp` is the canonical command
catalogue. Refactor it into a shared command registry/dispatcher that can be
used by both the Unix control socket and the web API.

- Route names are derived from command names by replacing `.` with `/`.
  Examples:
  - `status` -> `/api/v1/status`
  - `router.remove` -> `/api/v1/router/remove`
  - `router.connect` -> `/api/v1/router/connect`
  - `router.disconnect` -> `/api/v1/router/disconnect`
  - `connect` -> `/api/v1/connect`
  - `router.create` -> `/api/v1/router/create`
  - `mdns.remove` -> `/api/v1/mdns/remove`
  - `export.rawmidi` -> `/api/v1/export/rawmidi`
  - `list` -> `/api/v1/list`
  - `help` -> `/api/v1/help`
- Peer-specific controls use `/api/v1/peer/{id}/{command}` and dispatch to the
  same peer command mechanism.
- New control commands are automatically available over HTTP after they are
  added to the registry. Do not duplicate the command list in `web.cpp`.
- Use JSON bodies and document the HTTP method/status mapping for each command.
  The existing REST-style aliases may remain only if they delegate to the same
  dispatcher.

### Device model and export/import semantics

`list` returns entries with at least:

```json
{
  "id": "...",
  "name": "...",
  "type": "alsa-seq | rawmidi | rtpmidi",
  "location": "local | network",
  "config": {},
  "exported": false,
  "imported": false,
  "connected": false,
  "status": "available | waiting | connected",
  "peer_ids": []
}
```

Definitions:

- **Local** entries are devices on this machine: ALSA sequencer ports and
  rawmidi devices. Local entries are export candidates.
- **Network** entries are mDNS-discovered services and explicitly configured
  endpoints. Network entries are import candidates.
- A local entry is **exported** when it is connected to an export RTP-MIDI peer
  (the existing `local_alsa_multi_listener_t` / network export path).
- A network entry is **imported** when a suitable peer exists to route that
  endpoint to a local ALSA sequencer device (the existing
  `local_alsa_listener_t` / remote client path).
- A socket or peer being present alone is not enough to call something
  exported or imported; derive the flags from the router/AS connectivity.
- Keep local and network entries distinct even when both ultimately represent
  a MIDI endpoint.

The first implementation returns the data in JSON and renders it in the UI. It
does not persist a new device database; existing settings and mDNS discovery
remain the sources of endpoint information.

### Frontend style and implementation

Use vanilla HTML/CSS/JS unless the UI later grows enough to justify a build
system. The first page is a small read-only status view:

- brutalist dark theme;
- CSS variables for dark navy background, white text and orange accent;
- tabs:
  - **Export**: local devices and whether they are exported;
  - **Import**: network devices and whether they are imported;
- show name, type, location, connection/export/import status;
- refresh button and a raw JSON toggle;
- no drag/drop routing editor, authentication UI or MIDI streaming.

## Security

- [x] All HTTP/UI routes use HTTP Basic authentication.
- [x] Multiple `[web.user]` entries are supported.
- [x] Passwords support `sha256:NONCE:SHACODE` hashes.
- [x] Default `admin` user uses a hash for the documented default password.

## Tasks

### 1. Replace the hand-written web server

- [x] Evaluate and select a maintained HTTP library compatible with the
      project's C++ version and existing build dependencies.
- [x] Add the dependency/configuration and update CMake/build documentation.
- [x] Replace the custom socket/request parser in `src/web.cpp` with the
      selected library.
- [x] Keep the existing graceful shutdown, bounded resources and localhost
      default bind.
- [x] Add tests for request size limits, malformed requests, concurrent
      clients and normal JSON responses.
- [x] Verify the daemon still starts with `--web-port` and `--web-address`,
      including port `5004` alongside RTP-MIDI.

### 2. Make control commands the single catalogue

- [x] Extract the command table and dispatcher from
      `src/control_socket.cpp` into a shared component.
- [x] Keep the Unix socket protocol working through that dispatcher.
- [x] Add command discovery/iteration so the HTTP adapter can register routes
      dynamically from the command names.
- [x] Add a documented mapping for dotted command names to URL paths.
- [x] Make peer commands dynamic as well (`/api/v1/peer/{id}/{command}`).
- [x] Ensure error/result shapes are consistent between Unix socket and HTTP.
- [x] Add tests proving that adding/using a command in the registry makes it
      reachable through HTTP without a second command list.

### 3. Implement discovery and `list`

- [x] Add/complete ALSA sequencer device discovery, using the existing
      `aseq_t` client/port iteration where possible.
- [x] Filter rtpmidid’s internal ports (including `Announcements`) out of the
      exported/importable device list.
- [ ] Add rawmidi discovery for local rawmidi devices.
- [x] Include mDNS announcements and `remote_announcements` as network entries.
- [x] Include statically configured `connect_to`/listener endpoints as network
      entries.
- [x] Derive `exported` from local ALSA connections to the export peer.
- [ ] Derive `imported` from network entries routed through the remote-client
      listener path.
- [x] Add `list` to the shared control command registry.
- [x] Support filters in the API/command:
      - `location=local`
      - `location=network`
      - `location=local,network`
      - optionally `type=alsa-seq,rawmidi,rtpmidi`
- [x] Add unit tests for filtering and for the exported/imported state
      derivation using fake/real router fixtures where available.

### 4. Add HTTP routes and error behavior

- [x] Expose all shared control commands at `/api/v1/<command path>`.
- [x] Use POST JSON for command invocation and define status codes for bad
      input, unknown commands/IDs and successful mutations.
- [x] Keep or delegate the existing REST endpoints:
      `/api/v1/peers`, `/api/v1/peers/{id}`, `/api/v1/connections`,
      `/api/v1/health`.
- [x] Ensure JSON output is stable and documented, especially for `list`.
- [x] Add route tests for status, help, list, router commands, peer commands
      and method/body errors.

### 5. OpenAPI and local documentation

- [x] Add `docs/openapi.yaml` for all public routes and the `list` schema.
- [x] Serve the OpenAPI document from the daemon.
- [x] Add `make openapi` that opens a local OpenAPI/Swagger page using an
      available browser command, with a clear fallback when no browser is
      available.
- [ ] Add a check/test that the OpenAPI document covers every dynamically
      registered control command route.
- [x] Update `docs/API.md` with authentication/security assumptions and the
      export/import definitions.

### 6. Build the minimal UI

- [x] Add static assets and route them without a frontend framework.
- [x] Implement the brutalist dark theme using CSS variables:
      dark navy, white and orange.
- [x] Implement Export/Import tabs driven by `/api/v1/list?location=...`.
- [x] Show local/network name, type, config summary, and exported/imported
      state.
- [x] Add refresh, loading/error states and raw JSON view.
- [ ] Add a browser/HTTP smoke test for the static page and API wiring.

### 7. Verification and cleanup

- [ ] Run `make build-dev`, `test_web`, `test_settings`, and the relevant
      router/device tests.
- [x] Run a live daemon check with mDNS enabled and a configured endpoint.
- [x] Confirm no hand-written HTTP parser remains.
- [x] Confirm no duplicate command catalogue remains in the web adapter.
- [ ] Confirm OpenAPI routes and dynamic HTTP routes stay in sync.
- [x] Document any deliberate first-version limits in `docs/API.md`.

## Explicitly deferred

- Authentication/TLS and remote network exposure policy.
- MIDI streaming over HTTP/WebSocket.
- Interactive routing/connection editor.
- Persistence of dynamically created devices beyond current settings.
- Preact/Parcel or a full frontend application build.
- Advanced export/import configuration wizards.

These can be separate clients built on the same API once the command/list
contract is stable.

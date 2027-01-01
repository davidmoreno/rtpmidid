# rtpmidid bridge CLAP plugin

CLAP plugin that accepts host notes/MIDI and sends them over RTP-MIDI using
`librtpmidid`.

The plugin currently uses a minimal native **X11 + Cairo** GUI embedded through
the CLAP `clap.gui` extension. This was chosen over ImGui for the first
functional UI because it needs no OpenGL/Vulkan context, no second toolkit
event loop, and only uses X11/Cairo (both present in Bitwig’s Flatpak runtime).
The visual language follows the web control UI (`www/ui/style.css`): dark navy
panels, orange accents, monospace uppercase labels, square corners and 1–2 px
outlines.

## Screenshots

The screenshots below use **fake demo data** rendered from the plugin's own
Cairo view code (`docs/images/clap-bridge/`); they do not represent a live
network session.

<img src="../../docs/images/clap-bridge/main-window.png" alt="rtpmidid bridge main window with discovered peers and connection status" width="520">

*Connected to a discovered peer: status/latency/journal/MIDI counters,
discovered endpoints, output channel, behavior toggles and manual peer entry.*

<img src="../../docs/images/clap-bridge/help.png" alt="rtpmidid bridge help modal with Bitwig recording steps" width="520">

*The built-in `?` help modal: recording emitted notes in Bitwig and notes for
other CLAP hosts.*

<img src="../../docs/images/clap-bridge/discovery-unavailable.png" alt="rtpmidid bridge showing mDNS discovery unavailable inside a Flatpak sandbox" width="520">

*Flatpak discovery unavailable: the GUI explains the Avahi D-Bus permission
and reminds that manual `host:port` entry still works.*

## What is implemented

- `rtpmidid-bridge.clap`: a CLAP 1.2 module that presents itself as an
  audio effect with stereo audio passthrough and one CLAP note input port.
  It converts `NOTE_ON` / `NOTE_OFF` / `NOTE_CHOKE` / `NOTE_EXPRESSION`
  (`PRESSURE`) and raw `MIDI` / `MIDI_SYSEX` events from the host into
  RTP-MIDI packets.
- Bidirectional MIDI with three independent behavior toggles, all **enabled by
  default** and available both as GUI checkboxes and CLAP parameters
  (`Sink`, `Source`, `Thru`):
  - **Sink**: host notes/MIDI are sent out over the active RTP-MIDI peer (with
    the selected output channel).
  - **Source**: notes/MIDI received from the active RTP-MIDI peer are emitted
    to the host through the CLAP note output port (`Notes Out`): NoteOn/NoteOff
    become CLAP note events, poly pressure becomes a note expression, and
    CC/pitch/program/SysEx are sent as raw MIDI/SysEx events.
  - **Thru**: host input events are passed straight to the host note output,
    preserving their original channel, so the plugin can sit in the middle of a
    chain without breaking it.
- Embedded X11/Cairo GUI (`clap.gui`): shows the build version
  (`RTPMIDID_VERSION`, compiled into the `.clap`) and a clickable GitHub project
  link (opens via `xdg-open`/`gio open`), plus:
  - resizable window: the logical 540x584 layout is uniformly scaled to fit
    any host-provided size (letterboxed when the aspect ratio differs); the
    first open picks a readable size from the screen resolution/Xft DPI
    (capped to 85% of the screen), and later opens remember the last size
  - connection status, active target, latency, loss/out-of-order/repairs,
    MIDI counters, journal/guard counters and TX/RX activity indicators
  - discovered endpoint list with click-to-connect, mouse-drag scrollbar
    (click the track to jump, drag the thumb), mouse wheel and `Up`/`Down`
    buttons, plus active-peer highlight
  - `Disconnect` button
  - output MIDI channel selector (`As played`, or channels `1..16`)
  - `Sink`, `Source` and `Thru` checkboxes
  - manual `host:port` entry with keyboard text input and `Connect` button
  - refreshed from the host main thread using `clap.timer-support` (50 ms)
- One active RTP-MIDI peer at a time (`rtpclient_t`), selectable through
  CLAP state, `RTPMIDID_CLAP_PEER=HOST:PORT`, or the CLI.
- mDNS discovery (`mdns_rtpmidi_t` / Avahi) of `_apple-midi._udp` endpoints.
- Headless status:
  - CLI: connection status, latency (last/average/stddev), lost packets,
    out-of-order, journal repairs, MIDI sent, dropped, pending journal,
    guard packets, feedback, activity timestamps, discovered endpoints.
  - Host generic UI fallback: read-only CLAP parameters `Connection`,
    `Latency (ms)`, `Lost packets`, `Out of order`, `MIDI sent`,
    `Journal pending`, `Discovered peers`, `TX dropped` (updated via output
    param events), plus a writable `Peer` enum parameter for selecting a
    discovered endpoint from the host (0 = none, 1..N = sorted discovered list,
    256 = manual target), plus a writable `Channel` enum parameter (0 = `As
    played`, 1..16 = forced output MIDI channel for notes, poly pressure and
    channel MIDI messages; SysEx is unchanged).
- State save/load of the selected discovered peer by name (`name=`), manual
  peers by `host=` / `port=`, output channel (`channel=`) and the behavior
  toggles (`sink=`, `source=`, `thru=`). A name-based target reconnects
  automatically when that endpoint is discovered again, even if its IP/port
  changed.
- CLI harness for testing the engine without a DAW.

## Using the plugin (GUI)

1. Build and install the `.clap` into `~/.clap/` (see [Build](#build)):
   `make clap-install`.
2. In your host, scan for CLAP plugins and load **rtpmidid bridge** on a track.
   Use it as an audio effect (it passes stereo audio through untouched) or as a
   note effect.
3. Open the plugin GUI. The top bar shows the connection state badge
   (`DISCONNECTED`, `CONNECTING`, `CONNECTED` or `ERROR`), the compiled version
   and the `?` help button.
4. Choose a peer:
   - **Discovered endpoints**: click a row in `RTP-MIDI ENDPOINTS`. The active
     peer is highlighted. Use `UP`/`DOWN`, the scrollbar (click/drag), or the
     mouse wheel to scroll the list.
   - **Manual peer**: type `host:port` (or `host`, default port `5004`) in
     `MANUAL PEER (HOST:PORT)` and press `Enter` or click `CONNECT`. IPv6
     addresses use brackets, e.g. `[fe80::1]:5004`.
   - **CLAP parameters**: the host's generic parameter list exposes the
     writable `Peer` enum when the GUI is hidden, plus `Channel`, `Sink`,
     `Source` and `Thru`.
5. Watch the `CONNECTION // STATUS` panel for target, latency
   (last/average/stddev), journal/loss/out-of-order/repair counters, MIDI
   sent/received/dropped counters, feedback (`RS`) counts, and the TX/RX
   activity lamps. `DISCONNECT` drops the active peer after sending a proper
   RTP-MIDI goodbye and NoteOffs for sounding notes.
6. Pick the output MIDI channel with `<`/`>`. `AS PLAYED` preserves the host
   channel; `1..16` forces notes, poly pressure and channel MIDI messages onto
   that channel (SysEx is unchanged). Click the channel value box to return to
   `AS PLAYED`.
7. Choose what the plugin does with `SINK`, `SOURCE` and `THRU` (all enabled by
   default; see below). The same toggles are available as CLAP parameters.
8. Save the host project/preset. The selected peer (by discovered name, or
   manual `host`/`port`), output channel and behavior toggles are stored in the
   plugin state; name-based targets reconnect when the endpoint is discovered
   again even if its IP changes.

The three behavior toggles are independent:

- **Sink** — send host notes/MIDI to the active RTP-MIDI peer.
- **Source** — emit MIDI received from the peer on the host's `Notes Out` port
  (NoteOn/NoteOff become CLAP notes, poly pressure becomes a note expression,
  CC/pitch/program/SysEx become raw MIDI/SysEx events).
- **Thru** — pass host input events straight to `Notes Out` unchanged, so the
  plugin can sit in the middle of a chain without breaking it.

For recording/instrument routing see [Recording emitted notes in Bitwig
Studio](#recording-emitted-notes-in-bitwig-studio) and [Other CLAP-compatible
Linux hosts](#other-clap-compatible-linux-hosts).

## Build

The plugin is opt-in (`-DENABLE_RTPMIDID_BRIDGE=ON`, which `make clap` passes)
so normal distro builds do not require CLAP development packages. Building it
requires system CLAP 1.2 headers found through pkg-config as `clap` (Fedora:
`clap-devel`), X11 and Cairo development packages (`x11` and `cairo-xlib`
pkg-config modules; Fedora: `libX11-devel cairo-devel`; Debian/Ubuntu:
`libx11-dev libcairo2-dev`), and a static C++ runtime for the plugin link
(Fedora: `libstdc++-static`). The resulting `.clap` statically links
librtpmidid and libstdc++/libgcc, so it does not depend on the host distro
libstdc++ version (important for Flatpak hosts such as Bitwig Studio):

```sh
cmake -S . -B build
cmake --build build --target rtpmidid-bridge rtpmidid-bridge-cli
cd build && ctest --output-on-failure -R test_rtpmidid_bridge
```

The plugin and CLI link `librtpmidid` statically, so the `.clap` file has no
runtime dependency on `librtpmidid.so` (it still needs Avahi).

From the repository root you can also use:

```sh
make clap          # build rtpmidid-bridge.clap
make clap-test     # build and open an interactive X11 test window (close it to exit)
make clap-install  # build and atomically replace ~/.clap/rtpmidid-bridge.clap
```

`make clap-test` runs `test_rtpmidid_bridge` with
`RTPMIDID_CLAP_TEST_INTERACTIVE=1`, so the X11 GUI stays open for resizing,
scrolling, help and control tinkering without a DAW. Discovery is disabled in
this mode and no MIDI is required; close the window (WM close / Alt+F4) to
finish the test run. The last window size (zoom) is remembered in
`$XDG_CONFIG_HOME/rtpmidid/rtpmidid-bridge-window` (or
`~/.config/rtpmidid/rtpmidid-bridge-window`); set
`RTPMIDID_CLAP_WINDOW_STATE=0` to disable loading/saving it, or
`RTPMIDID_CLAP_WINDOW_STATE_DIR=...` to use another directory.

`clap-install` writes a temporary file and renames it into place, so a host
that still has the previous `.clap` mapped (Bitwig keeps plugin instances in a
separate process) does not get SIGBUS/SIGSEGV from a truncated executable while
it is running. Restart or reload the plugin instance to pick up the new build.

## Run the CLI harness

```sh
# Discover endpoints and inspect them interactively
build/plugins/rtpmidid-bridge/rtpmidid-bridge-cli

# Connect to a manual peer and send a note
build/plugins/rtpmidid-bridge/rtpmidid-bridge-cli \
  --peer 192.168.1.33:5004 --seconds 5
```

Interactive commands: `list`, `status`, `connect HOST [PORT]`,
`connect HOST:PORT`, `disconnect`, `send HEX`, `noteon KEY [VEL]`,
`noteoff KEY [VEL]`, `quit`.

## Load in a CLAP host

Copy `build/plugins/rtpmidid-bridge/rtpmidid-bridge.clap` into
`~/.clap/` (or add its directory to `CLAP_PATH`) and load `rtpmidid bridge` as an
audio effect / note effect. With the GUI open, click a discovered endpoint or
enter a manual `host:port`. You can also preselect a manual peer with:

```sh
RTPMIDID_CLAP_PEER=192.168.1.33:5004 your-clap-host
```

or load a saved state containing `host=` / `port=`. With the GUI open, click a
discovered endpoint or type a manual `host:port` and press `Connect`. The
`Peer` parameter in the host parameter list also works when the GUI is hidden.
Optional environment:

- `RTPMIDID_CLAP_LOG_LEVEL=debug|info|warning|error` (default `warning`).
- `RTPMIDID_CLAP_NO_DISCOVERY=1` to skip Avahi discovery.

## Recording emitted notes in Bitwig Studio

Bitwig records a track's **input**, not the note output of a device in the
track chain. The plugin already emits network notes on its `Notes Out` CLAP
note port, so to record them:

1. Put `rtpmidid bridge` on a source track A (where the notes enter).
2. Create an empty instrument track B (no instrument needed).
3. Set track B's Note/MIDI input to the output of track A's `rtpmidid bridge`
   device (or a device after it). If your Bitwig version only lists track
   outputs, instead set track A's Track I/O note output to `Send MIDI Notes
   To` and choose track B.
4. Arm track B and record.

Which events reach `Notes Out` is controlled by the behavior checkboxes:

- **Source** emits notes/MIDI received from the RTP-MIDI peer.
- **Thru** emits host input events unchanged (preserving their channel).
- **Sink** only sends host input to the network; it does not emit locally.

The same instructions are available from the `?` help button in the plugin GUI.

## Other CLAP-compatible Linux hosts

The plugin only provides the `Notes Out` CLAP note port; recording is always
done by the host. The general rule is the same everywhere: get the plugin's
`Notes Out` signal into the input of a recordable track.

| Host | CLAP support on Linux | How to capture `Notes Out` |
|---|---|---|
| **Bitwig Studio** | Yes (native and Flatpak) | Set track B's input to track A's `rtpmidid bridge` device output, or use track A's note output `Send MIDI Notes To` → track B; arm B and record. |
| **REAPER** | Yes | Right-click the track record-arm button and use `Record: output (MIDI)` (or route the track's MIDI to another track and record that). Depending on the REAPER version, the CLAP note output may need to be routed through the track bus first. |
| **Qtractor** | Yes | Qtractor does not let MIDI generated inside a MIDI track/bus plugin chain leave that chain, so it cannot be recorded directly on another track. Use an external MIDI/ALSA loopback or a MIDI send/return plugin if available. |
| **Zrythm** | Yes | Route the plugin's MIDI output/port to a MIDI or instrument track input, arm that track and record. If your version only records track input, use a MIDI loopback. |
| **Carla** | CLAP host/rack, not a DAW | It can load the plugin and route its note output to other plugins/ports, but it is not a recording DAW. |
| **Ardour / LMMS** | No CLAP plugin support at the time of writing | Use a CLAP host above; the `.clap` file will not appear in these hosts. |

The same host-side rule applies to every entry: **Sink** only sends host notes
to the network; **Source** emits notes received from RTP-MIDI; **Thru** passes
host notes through to `Notes Out` unchanged.

## Flatpak hosts (Bitwig Studio)

Flatpak blocks the system D-Bus by default, so Avahi cannot reach
`avahi-daemon` and mDNS discovery is unavailable inside the sandbox (`Avahi
unavailable` in the GUI/CLI). Grant the Avahi system bus name and restart
Bitwig:

```sh
flatpak override --user --system-talk-name=org.freedesktop.Avahi com.bitwig.BitwigStudio
```

Network access is already allowed, so manual `host:port` peers work even
before granting the Avahi permission.

## Architecture

`engine.cpp` owns the worker thread:

- The audio thread (`process()`) converts CLAP events and pushes them into a
  fixed-capacity lock-free SPSC ring (`512` inline slots of `256` bytes each,
  plus a small pool of large-message slots for SysEx up to 4 MiB) and writes
  to an `eventfd`. It never touches sockets, Avahi, or `librtpmidid` signals.
  The `Peer` parameter path still takes the snapshot mutex to resolve a
  discovered endpoint; deferring that to the worker is a known follow-up.
- The worker thread runs `rtpmidid::poller` (the library's process-wide poller)
  and owns the `mdns_rtpmidi_t` and `rtpclient_t` objects, so all library
  signals and timers run on that thread.
- Main/UI/CLI threads communicate target changes through a mutex-protected
  desired target plus the same eventfd; snapshots are copied under a mutex.
- Read-only values for CLAP params are published with lock-free atomics.
- The GUI is a child X11 window inside the host-provided X11 parent, drawn with
  Cairo. X events are polled and the status is redrawn by the host timer
  (`clap.timer-support`, 50 ms); there is no plugin-owned UI thread.

## Known limitations

- Linux only (the library uses epoll + Avahi).
- Multiple plugin instances in one process each get an independent RTP-MIDI
  session (own active peer, MIDI queues, stats and parameters), while sharing
  one poller thread and one mDNS discovery service.
- GUI is X11-only and embedded (no floating window and no native Wayland); it
  relies on the host implementing `clap.timer-support` (Bitwig does). Without
  that extension the GUI is drawn on show but never processes input or
  redraws. It draws with Cairo’s toy text API, so endpoint names are assumed
  Latin-1.
- SysEx up to 4 MiB per event is supported in both directions (matching
  `librtpmidid`'s `max_sysex_bytes`); larger events are dropped and counted.
  Long messages use a small per-direction FIFO of large-message slots, so a
  burst of more than four pending oversized events can also drop/count.
- MIDI timing is block-quantized: CLAP input event `time` offsets and
  `librtpmidid` `play_at` timestamps are not forwarded through the queues.
  Incoming events are emitted at `time = 0` of the next `process()` call and
  outgoing events are sent as soon as the worker drains them. Manual peer
  entry supports IPv4/hostnames and bracketed IPv6 (`[::1]:5004`).
- Sender-side loss cannot be observed directly: RTP-MIDI `'RS'` feedback only
  reports the highest received sequence number. `Lost packets` shows losses
  detected on the incoming stream; the sender side reports pending journal
  entries and guard packets instead.
- The plugin embeds `rtpclient_t` directly as a lightweight DAW bridge: it does
  not use the daemon's ALSA router, `midi_normalizer`, ini settings or playout
  configuration, and uses librtpmidid's defaults (journaling on).

## Pending points to fix

Known follow-ups, roughly in priority order. Items marked *(deferred)* were
intentionally left out of the latest round of fixes.

- **Audio-thread real-time safety** *(deferred)*: `process()`/`params_flush()`
  still resolve `Peer` parameter changes by calling `current_snapshot()`
  (`snapshot_mutex` + vector/string copies) and `connect_to()`
  (`target_mutex` + string writes) on the audio thread. Move this to a small
  lock-free command to the worker thread so the audio thread never blocks or
  allocates.
- **`Peer` enum automation stability**: `Peer` values `1..N` index into the
  sorted discovered list, so automation recorded before a discovery change can
  point at a different endpoint. The 256th discovered endpoint also collides
  with `256 = manual target`, and the host text rescan currently keys off the
  discovered count rather than endpoint/order changes. Add a discovery revision
  and rescan, and use stable IDs (or mark the parameter non-automatable).
- **Split `clap_plugin.cpp`**: the 1,600-line file mixes CLAP callbacks,
  parameter text/value handling, state persistence and MIDI translation;
  splitting it into params/state/MIDI modules would make review and testing
  easier.
- **Large SysEx bursts**: long events use a 4-slot per-direction large-message
  FIFO. A burst of more than four pending oversized events drops/counts. If
  that becomes common, use a dynamically sized bounded queue or expose the
  in-flight limit.
- **GUI without `clap.timer-support`**: the embedded GUI only drains X events
  and redraws from the host timer callback; without that extension it renders
  once on show and is unresponsive. Either document it as a hard host
  requirement up front or add a fallback event/redraw mechanism.
- **GUI resize workaround**: `gui_t::set_size()` lets the last known parent
  window size win over the host's requested size to support Bitwig's direct
  parent resizing; review whether this heuristic should be narrower for other
  hosts. `gui_set_scale()` currently returns `false` (physical-pixel X11).
- **Sample-accurate timing**: CLAP input event `time` offsets and
  `librtpmidid` `play_at` timestamps are not forwarded through the engine
  queues (block-quantized MIDI). Propagating them would improve DAW recording
  and playback alignment.
- **CI/packaging verification**: the new `clap` CI job and the packaging
  `Dockerfile.clap` build still need a real CI/packaging run on the target
  architectures (`amd64`, `armhf`, `arm64`); the plugin tests are not yet run
  under ASan/TSan/UBSan.
- **Additional GUI/lifecycle tests**: add automated coverage for
  `DestroyNotify` parent teardown, reparenting and the fake-discovery/`Peer`
  rescan path; the current tests cover the loopback RTP-MIDI path, long SysEx,
  teardown NoteOffs, state/params and `set_parent(nullptr)`.
- **State escaping**: state save/load writes peer names verbatim; reject or
  escape names containing newlines/`=` if an mDNS service name can carry them.

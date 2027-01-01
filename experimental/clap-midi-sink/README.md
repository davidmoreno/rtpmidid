# Experimental CLAP MIDI sink

Headless-first prototype of a CLAP plugin that accepts host notes/MIDI and
sends them over RTP-MIDI using `librtpmidid`.

The plugin currently uses a minimal native **X11 + Cairo** GUI embedded through
the CLAP `clap.gui` extension. This was chosen over ImGui for the first
functional UI because it needs no OpenGL/Vulkan context, no second toolkit
event loop, and only uses X11/Cairo (both present in Bitwig’s Flatpak runtime).
The visual language follows the web control UI (`www/ui/style.css`): dark navy
panels, orange accents, monospace uppercase labels, square corners and 1–2 px
outlines.

## What is implemented

- `rtpmidid-clap-midi-sink.clap`: a CLAP 1.2 module that presents itself as an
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
  - resizable window: the logical 540x560 layout is uniformly scaled to fit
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

## Build

The plugin is opt-in (`-DENABLE_CLAP_MIDI_SINK=ON`, which `make clap` passes)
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
cmake --build build --target rtpmidid-clap-midi-sink rtpmidid-clap-midi-sink-cli
cd build && ctest --output-on-failure -R test_clap_midi_sink
```

The plugin and CLI link `librtpmidid` statically, so the `.clap` file has no
runtime dependency on `librtpmidid.so` (it still needs Avahi).

From the repository root you can also use:

```sh
make clap          # build rtpmidid-clap-midi-sink.clap
make clap-test     # build and open an interactive X11 test window (close it to exit)
make clap-install  # build and atomically replace ~/.clap/rtpmidid-clap-midi-sink.clap
```

`make clap-test` runs `test_clap_midi_sink` with
`RTPMIDID_CLAP_TEST_INTERACTIVE=1`, so the X11 GUI stays open for resizing,
scrolling, help and control tinkering without a DAW. Discovery is disabled in
this mode and no MIDI is required; close the window (WM close / Alt+F4) to
finish the test run. The last window size (zoom) is remembered in
`$XDG_CONFIG_HOME/rtpmidid/clap-midi-sink-window` (or
`~/.config/rtpmidid/clap-midi-sink-window`); set
`RTPMIDID_CLAP_WINDOW_STATE=0` to disable loading/saving it, or
`RTPMIDID_CLAP_WINDOW_STATE_DIR=...` to use another directory.

`clap-install` writes a temporary file and renames it into place, so a host
that still has the previous `.clap` mapped (Bitwig keeps plugin instances in a
separate process) does not get SIGBUS/SIGSEGV from a truncated executable while
it is running. Restart or reload the plugin instance to pick up the new build.

## Run the CLI harness

```sh
# Discover endpoints and inspect them interactively
build/experimental/clap-midi-sink/rtpmidid-clap-midi-sink-cli

# Connect to a manual peer and send a note
build/experimental/clap-midi-sink/rtpmidid-clap-midi-sink-cli \
  --peer 192.168.1.33:5004 --seconds 5
```

Interactive commands: `list`, `status`, `connect HOST [PORT]`,
`connect HOST:PORT`, `disconnect`, `send HEX`, `noteon KEY [VEL]`,
`noteoff KEY [VEL]`, `quit`.

## Load in a CLAP host

Copy `build/experimental/clap-midi-sink/rtpmidid-clap-midi-sink.clap` into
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

- The audio thread (`process()`) only converts CLAP events and pushes them into
  a fixed-capacity lock-free SPSC ring (`512` events, `256` bytes each) and
  writes to an `eventfd`. It never touches sockets, Avahi, mutexes, or
  `librtpmidid` signals.
- The worker thread runs `rtpmidid::poller` (the library's process-wide poller)
  and owns the `mdns_rtpmidi_t` and `rtpclient_t` objects, so all library
  signals and timers run on that thread.
- Main/UI/CLI threads communicate target changes through a mutex-protected
  desired target plus the same eventfd; snapshots are copied under a mutex.
- Read-only values for CLAP params are published with lock-free atomics.
- The GUI is a child X11 window inside the host-provided X11 parent, drawn with
  Cairo. X events are polled and the status is redrawn by the host timer
  (`clap.timer-support`, 50 ms); there is no plugin-owned UI thread.

## Known limitations (spike scope)

- Linux only (the library uses epoll + Avahi).
- Multiple plugin instances in one process each get an independent RTP-MIDI
  session (own active peer, MIDI queues, stats and parameters), while sharing
  one poller thread and one mDNS discovery service.
- GUI is X11-only and embedded (no floating window and no native Wayland); it
  relies on the host implementing `clap.timer-support` (Bitwig does). It draws
  with Cairo’s toy text API, so endpoint names are assumed Latin-1.
- Long SysEx over the CLAP transport is limited to `engine_t::max_midi_event_size`
  (256 bytes per event) and dropped/counted beyond that; a long SysEx needs
  splitting or a larger queue in the follow-up.
- Sender-side loss cannot be observed directly: RTP-MIDI `'RS'` feedback only
  reports the highest received sequence number. `Lost packets` shows losses
  detected on the incoming stream; the sender side reports pending journal
  entries and guard packets instead.

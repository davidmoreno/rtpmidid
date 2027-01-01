# RTP MIDI User Space Driver Daemon for Linux

## Real Time Protocol Musical Instrument Digital Interface Daemon

Beta software, close to production ready. We are confident it should work as
expected, but we are still testing it against more real devices and peers.
Please test it and report any problems you find at
https://github.com/davidmoreno/rtpmidid/issues/.

`rtpmidid` allows you to share ALSA sequencer devices on the network using RTP
MIDI, and import other network shared RTP MIDI devices.

`rtpmidid` is an user daemon, and when a RTP MIDI device is announced using mDNS
(also known as Zeroconf, Avahi, and multicast DNS) it exposes this ALSA
sequencer port.

### Main daemon

With optional web control application.

`rtpmidid` is the main daemon: a user-space ALSA sequencer to RTP-MIDI driver
for Linux. It includes an optional built-in web control application and
HTTP/JSON management API. By default it is reachable at
<http://127.0.0.1:5004/ui/> and listens on **localhost only**
(`127.0.0.1:5004`) with HTTP Basic authentication (default login
`admin` / `rtpmidid`). To expose it on the LAN, set `web_address=0.0.0.0` or
pass `--web-address 0.0.0.0`. The web application shows local devices that can
be exported, network endpoints that can be imported, live connection
telemetry, and an `aconnect`-style ALSA sequencer patching modal.

<p>
<img src="docs/images/web/export.png" alt="Web UI Export tab showing local ALSA and raw-MIDI devices with an active RTP-MIDI connection (fake demo data)" width="720">
<img src="docs/images/web/import.png" alt="Web UI Import tab showing connected, available and discovered network RTP-MIDI endpoints (fake demo data)" width="720">
<img src="docs/images/web/alsa-connections.png" alt="Web UI ALSA sequencer connections modal showing ports and direction badges (fake demo data)" width="720">
</p>

*Export and Import tabs with device actions and connection statistics, and the
ALSA sequencer connections modal. The screenshots use fake demo data and are
not a live network session.*

See [docs/WEB.md](docs/WEB.md) for the web application manual: all
configuration options (`web_port`, `web_address`, `web_root`, `web_swagger`,
`[web.user]`), authentication, UI controls, connection metrics, ALSA modal,
error states and troubleshooting. The underlying HTTP endpoints are documented
in [docs/API.md](docs/API.md) and [www/openapi.yaml](www/openapi.yaml).

### CLAP plugin / DAW bridge

The repository also ships the `rtpmidid bridge` CLAP plugin under
`plugins/rtpmidid-bridge/`, which embeds `librtpmidid` in a CLAP host (such as
Bitwig Studio) to send and receive RTP-MIDI from inside a DAW. Build it with
`make clap` and install it to `~/.clap/` with `make clap-install`. See
[plugins/rtpmidid-bridge/README.md](plugins/rtpmidid-bridge/README.md) for
build requirements, usage and known limitations.

<img src="docs/images/clap-bridge/main-window.png" alt="rtpmidid bridge CLAP plugin main window (demo data)" width="420">

### librtpmidid

For information about librtpmidid and how to use it, read
[README.librtpmidid.md](README.librtpmidid.md).

## Other implementations

There is many hardware with RTP MIDI support, normally controllers, but for
example Behringer DeepMind12 Synthesizer has support over Wifi.

### Linux

- [raveloxmidi](https://github.com/ravelox/pimidi) - Intended to be used
  directly with hardware devices or emulate midi over FIFO.
- [rtpmidi](https://mclarenlabs.com/rtpmidi/) from [McLaren
  Labs](https://mclarenlabs.com/). It is a feature complete, GUI driven,
  Comercial implementation. Very similar to Tobias Erichsen's rtpmidi.

### MacOS

On MacOS there is support included in the OS.

### iPad

To test I used `MIDI Network` and `MIDI Wrench` . The first to manage
connections, the second to test.

I was able to communicate exporting at rtpmidid side connecting my gadget to the
`Network` port. Then use the `MIDI Network` on the iPad to make the connection.

### Windows

- [rtpmidi](https://www.tobias-erichsen.de/software/rtpmidi.html) by Tobias
  Erichsen.

### Mobile / Tablet

There are also many Apple iPad / iPhone and Android programs with rtp midi
support. I will try to list them as I find them:

#### Android

- [MIDI Hub] (https://abrahamwisman.com/midihub)
- [MIDI Connector] (https://abrahamwisman.com/midiconnector)
- [TouchDAW](https://www.humatic.de/htools/touchdaw/).

## How to use `rtpmidid`

Recomended use is via debian packages, at https://github.com/davidmoreno/rtpmidid/releases

```
Real Time Protocol Music Instrument Digital Interface Daemon v23.10b1~12~g3495e
(C) 2019-2023 David Moreno Montero <dmoreno@coralbits.com>
Share ALSA sequencer MIDI ports using rtpmidi, and viceversa.

rtpmidi allows to use rtpmidi protocol to communicate with MIDI equipement
using network equipiment. Recomended use is via ethernet cabling as with WiFi
there is a lot more latency. Internet use has not been tested, but may also
deliver high latency.

Options:
  --ini                          Loads an INI file as default configuration. Depending on order may overwrite other arguments
  --port                         Opens local port as server. Default 5004.
  --name                         Forces the alsa and rtpmidi name
  --alsa-name                    Forces the alsa name
  --rtpmidid-name                Forces the rtpmidi name
  --control                      Creates a control socket. Check CONTROL.md. Default `/var/run/rtpmidid/control.sock`
  --version                      Show version
  --help                         Show this help
```

By default it only exports all network discovered rtpmidi network ports
into ALSA ports.

On installation from .deb it uses a default `/etc/rtpmidid/default.ini` ini
file that sets some sensible defaults:

- Export as ALSA a "Network" port to which any ALSA connected device is
  exported to the network.
- Export as ALSA ports any rtpmidi announced on the network.
- Export a Network rtpmidi port at 5004, to which external devices can connect
  to and will be shown as ALSA ports.

If there is no ini file, must use `--alsa-name`, `--rtpmidid-name` or `--name`
to create the ALSA Network port, the rtpmidi host port, or both.

Normal rule is just connect with normal ALSA commands and UIs, and the
communication will be transparent.

### rtpmidi `{{hostname}}` port

Announced an rtpmidi service using mDNS (avahi / zeroconf) with the name
of the current host.

Other services can connect to this rtpmidi port and ALSA ports
will be created for this connection.

### ALSA `Network` port.

To export a local alsa sequencer port, connect it to the "Network" port.

It will create the server, announce the mDNS service so other endpoints know
it exist, and accept connections.

MIDI data is rerouted to the proper endpoint by checking the source port.

When connecting the Network port to an input, it merges all the midi events
from all exported services. Normally this is not the desired behaviour, so it
is recomended to export output ports, not input ones. This will be fixed in the
future.

### Automatic detection of announced rtpmidi ports

Any port announced on the network will be available at the ALSA port always.

For mDNS discovered endpoints, the connection is delayed until the alsa seq
connection.

By default a discovered peer is reached through its announced host name
(`somehost.local`), which means the name has to resolve with `getaddrinfo()`;
that needs NSS mDNS support (`nss-mdns`) on the machine. Where that is not
available — the MPC, for example — set `address_from_mdns=true` in the
`[rtpmidi_discover]` section and the address that mDNS already resolved is used
instead, so no name resolution is involved.

### Direct connection

Also it can connect to other endpoints by IP and port. Use
`rtpmidid-cli connect IP` or `rtpmidid-cli connect IP:PORT` (default port
5004). This creates a local ALSA port for the remote endpoint; connecting an
ALSA client to that port establishes the RTP-MIDI connection.

### `.ini` files

Ini files can be loaded to set up initial status as described above. This the
default, here as reference:

```ini
# example ini file for rtpmidid
[general]
alsa_name=rtpmidid
control=/var/run/rtpmidid/control.sock

## All announce sections and connect_to can appear several times.

# RTPMIDI announcement requires a firewall rule to allow incoming
# connections on port 5004. If you want to not have an rtpmidi_announce
# section, comment it out or delete it.
# This creates an announced rtpmidi endpoint, and any connection
# will create a new ALSA port.
[rtpmidi_announce]
name={{hostname}}
port=5004

# Alsa announcement requires no firewall as it creates random
# ports for each connection. If you want to not have an alsa_announce
# section, comment it out or delete it.
[alsa_announce]
# Name for the ALSA connection so that when a conneciton is made, an rtpmidi
# is announced.
name=Network Export

# and now some fixed connections
# [connect_to]
# hostname=192.168.1.33
# port=5004
# name=DeepMind12D

# [connect_to]
# hostname=192.168.1.210
# # default port is 5004
# name=midid

# Direct raw-MIDI device (hardware or snd-virmidi), bypassing the ALSA
# sequencer. The device must be /dev/snd/midiC<card>D<device>. Leave hostname
# empty to announce it as a server, or set it to
# connect to a remote endpoint; see "Raw-MIDI devices and Bitwig" above.
# [rawmidi]
# name=My Device
# device=/dev/snd/midiC1D0
# local_udp_port=5104
```

## Install and Build

### Docker

Download `docker-compose.yaml` and `default.ini` from the repository, then run:

```bash
docker compose pull
docker compose up -d
```

This pulls the published multi-arch image (`ghcr.io/davidmoreno/rtpmidid:latest`
for `amd64`, `arm64` and `arm/v7`) and starts the container. The container uses
host networking for mDNS/Avahi support and mounts your ALSA MIDI devices. See
`DOCKER.md` for `docker run` and configuration details; use `docker compose
build` instead of `pull` to build the image locally.

View logs with:

```bash
docker compose logs -f
```

### Packages via docker builders

Build Debian packages:

```bash
make docker-deb
```

Build RPM packages:

```bash
make docker-rpm DISTRO=fedora-44
```

Packages are output to `packaging/dist/<distro>/<arch>/`. The main `rtpmidid`
packages for release (including the Akai MPC zips) are also collected in
`packaging/publish/` with the distribution and architecture in the filename.
See `packaging/README.md` for supported distributions and architectures, and
for `make packages-extras` to build the optional library/debug/source side
products.

Build the Akai MPC standalone package (a zip with an `install.sh`, because MPC
firmware has no package manager):

```bash
make docker-mpc                 # armv7, MPC Gen1 hardware
make docker-mpc ARCH=aarch64    # MPC Gen2 hardware
```

## Testing and bug reporting

We are in beta and need your help: please test rtpmidid with your devices, DAWs
and operating systems, and report any problem you find at
https://github.com/davidmoreno/rtpmidid/issues/.

It is very usefull if you can accompany it with the resulting capture file from
executing `make capture` .

`make capture` is tuned to capture the network packets at ports `10000` and
`10001`, but can be tuned to other ports with `make capture PORT=5004`.

The port `10000` is the one used for developing. To run a development version of
the rtpmidid server, execute `make run` . There are more options at `make help`.

This captures packets for connections TO rtpmidid, not connecitons FROM rtpmidid.
For those connecitons another port may need to be set.

## Logging

Logs go to standard output. Set the level with `--log-level` on the command
line or `log_level` in the `[general]` section of the INI file:

- `debug` (`0`): everything, including per-event and protocol details.
- `info` (`1`, default): normal operation and connection changes.
- `warning` (`2`): recoverable problems and anomalies.
- `error` (`3`): errors that need attention.

By default `LOG_LEVEL=1` is compiled in, so `debug` messages are present in the
binary. The runtime level still starts at `info` (`log_level=info` in
`default.ini`), so those messages are hidden unless you pass `--log-level debug`
or set `log_level=debug`. To remove debug messages from the binary entirely,
build with the CMake option `-DLOG_LEVEL=2`; a runtime request below the
compiled-in minimum is clamped with a warning.

Frequent recurring problems (journal repair for an unknown note, malformed
packets, ALSA errors, ...) are logged as **rate-limited warnings**: the first
occurrence is printed, then the same call site is suppressed for a cooldown
(usually 30 s, 10 s in a few hot paths) and the next occurrence is printed
again. A repeated warning therefore means the condition is still happening,
not that it just started; the message itself carries the relevant counters.
`debug` output is not rate-limited and is very verbose, so use it only while
diagnosing a problem.

## Goals

- [x] Daemon, no need for UI
- [x] ALSA MIDI -- Inputs as ALSA MIDI inputs, outputs a ALSA MIDI outputs
- [x] Autoconfigurable for mDNS Endpoints

## Roadmap: Features and status

Development status / plan:

- [x] mDNS client/server
- [x] Async framework (epoll with callbacks based code)
- [x] mDNS publish and learn when there are rtpmidi running on the network
- [x] Create the alsa ports for found rtpmidi servers in the network
- [x] When there is any connection to the alsa sequencer port `rtpmidid` creates
      the rtpmidi connection

- [x] Any message from alsa seq is sent to the MIDI rtp extreme
- [x] Any message from rtpmidi is replayed on the alsa seq
- [x] Can export local ports, with user deciding which ones to export.
- [x] Server mode at a known port, when remote side request connections, create
      the alsa seq virtual port for that connection and connect both ports.

- [x] Allow several connections on the server port. Each its own aseq port.
- [x] Send all MIDI events to rtpmidi
- [x] Receive all MIDI events from rtpmidi
- [x] Periodic check all peers are still on, no new peers (passive any-packet
      activity timeout + server CK probes; client CK timeout with reconnect;
      interface changes force an immediate CK check)
- [x] Remove ports when peer dissapears (a port with an attached ALSA client
      is kept so a transient mDNS loss does not break the session)
- [x] Client send CK every minute
- [x] Can be controlled via Unix socket, but not required.
- [x] JACK and PipeWire MIDI: no native backend, ALSA seq is bridged by
      PipeWire (`Midi-Bridge`) and JACK (`a2jmidid`); raw-MIDI apps such as
      Bitwig use the sequencer side of `snd-virmidi`.
- [x] Use rtp midi timestamps
- [x] Recovery journal for NoteOn / NoteOff (RFC 6295 Chapter N, both directions)
- [x] Journal support for CC (Chapter C)
- [x] Journal support for Program Change (Chapter P)
- [x] Journal support for Pitch Bend (Chapter W)

rtpmidid implements the RFC 6295 recovery journal for **Chapters P, C, W and
N** (Program Change, Control Change, Pitch Bend and NoteOn/NoteOff), in both
directions and on by default. Incoming journals are used when a sequence gap is
detected to repair missing commands (including indefinite artifacts such as a
stuck note from a lost NoteOff, a lost CC 123 All Notes Off, a lost volume CC,
a lost Pitch Bend or a lost Program Change); outgoing active state is journaled
on every packet, with checkpoints driven by the peer's Apple-compatible `'RS'`
feedback and guard packets while the journal is unconfirmed. N-active and
C-active state is reset on the usual messages (CC 120/121/123-127, System
Reset, GM/GM2/DLS SysEx).

Chapter M (parameter system), the aftertouch and system chapters are not
journaled yet; controllers used for RPN/NRPN are currently coded as general
Chapter C controller logs. Journaling can be compiled out of `librtpmidid` with
`-DLIBRTPMIDID_ENABLE_JOURNALING=OFF` (default `ON`). See
[docs/architecture/recovery-journal.md](docs/architecture/recovery-journal.md)
for the wire format, algorithms and limitations.

## CLI Control

There is a basic CLI that used the [Unix socket control](#unix-socket-control).

Use as:

```shell
cli/rtpmidid-cli.py help
```

## License

RtpMidid is GPLv3 licensed. This basically means that you are free to use,
modify and share it, given that you share your modifications with your users.

This includes embeded software uses (anti
[tivoization](https://en.wikipedia.org/wiki/Tivoization) clause of the GPLv3).

The librtpmidid library is LGPL 2.1 license, so it can be embedded freely
on free and commercial software.

If you think the license does not fit your use case, please contact me at
dmoreno@coralbits.com for alternative licensing options. I'm a freelancer
looking for new projects.

## Resources

- https://developer.apple.com/library/archive/documentation/Audio/Conceptual/MIDINetworkDriverProtocol/MIDI/MIDI.html
- https://www.tobias-erichsen.de/software/rtpmidi.html
- https://en.wikipedia.org/wiki/RTP-MIDI
- https://tools.ietf.org/html/rfc6295
- http://www.rfc-editor.org/rfc/rfc4696.txt
- http://john-lazzaro.github.io//rtpmidi/

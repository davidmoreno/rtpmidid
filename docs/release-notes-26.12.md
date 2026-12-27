# rtpmidid 26.12

The main change in 26.12 is the RTP-MIDI recovery journal. rtpmidid now
repairs dropped NoteOn/NoteOff messages from the peer's journal and keeps a
journal for its own outgoing stream. If packets arrive in order, nothing is
replayed.

## Recovery journal

- Incoming journals are only used when a sequence gap is detected, so a
  reordered or in-order packet no longer replays notes that are already
  sounding.
- Outgoing N-active note state is journaled per channel and note, with
  checkpoints from the peer's `'RS'` feedback and the usual N-active resets
  (CC 120/123-127, System Reset, GM/GM2/DLS SysEx).
- `'RS'` feedback is sent periodically with the extended 32-bit sequence
  number. While the peer has not confirmed our journal, guard packets are sent,
  backing off from 100 ms to 1 s. The guard episode now ends when the first
  guard of the episode is confirmed, which avoids endless retransmissions
  against peers whose reports lag.
- Fixed `'RS'` feedback sequence parsing; it was reading 16 bits at the wrong
  offset and always reporting 0.
- Journal counters are exposed, and a rate-limited warning is logged when a
  journal repairs a note we never saw as sounding.

## MIDI and SysEx

- Long ALSA sequencer SysEx is reassembled from the 256-octet events the
  sequencer splits it into, and sent in 1022-octet segments, one per packet
  (#113). One- and two-octet events no longer crash the parser.
- Raw MIDI writes are queued and retried, so a long dump is not cut short by
  the non-blocking device.
- The MIDI normalizer handles System Real-Time and System Common messages.
  MIDI clock (0xF8) no longer stalls the parser and swallows the notes after
  it (#149).
- Exported ALSA names no longer repeat the client name
  (`JUPITER-Xm MIDI 1` instead of `JUPITER-Xm-JUPITER-Xm MIDI 1`).
- Fixed the `alsa_hw_auto_export` regexes: they are matched against the whole
  name, so the default `(System|Timer|Announce)` pattern never matched and the
  ALSA System client was being exported.

## Connections and stability

- Peers are identified by source IP and control port as well as the initiator
  token, so a retry from a new source port completes instead of going to the
  old address (#143). CONNECTED is announced only once per peer.
- Sounding notes are silenced when a peer sends BY/NO or ends the session, and
  the stream restarts if the remote changes SSRC on the same connection.
- Peer timer deadlines survive peer vector moves, half-open handshakes are
  reaped after 5 seconds, and the local SSRC uses all 32 bits.
- Fixed a use-after-free in peer move assignment, callbacks that destroy their
  own signal owner, and timer callbacks destroyed while still running.
- New `address_from_mdns` option in `[rtpmidi_discover]` connects using the
  address resolved by mDNS, for hosts without nss-mdns.
- `--version` works without a value, and `make run` enables debug logging by
  default.

## Packaging

- Main `rtpmidid` packages are available for Debian trixie/bookworm, Ubuntu
  26.04/26.10 and Fedora 43/44, across the supported architectures.
- Akai MPC standalone packages: a zip with an installer, bundled avahi and
  systemd units for devices without a package manager. Both MPC generations
  (`armv7` and `aarch64`) are built.
- `make packages` (or `make all` under `packaging/`) builds the main DEB, RPM
  and MPC packages for all configured distributions and architectures, and
  collects them in `packaging/publish/` with the distribution and architecture
  in the filename. Libraries, dev packages, debug symbols and source RPMs are
  left out by default; use `make packages-extras` to build them.
- Default builds only build the daemon binary (no shared library), and Debian
  package builds skip the source package and automatic debug symbols.
- Docker builds pass the version through `RTPMIDID_VERSION`, and version
  detection works from git worktrees.

## Docs and tests

- Added local copies of RFC 6295, 4696 and 3550 under `docs/rfcs/`, the recovery
  journal description in `docs/architecture/recovery-journal.md`, and working
  notes for contributors in `AGENTS.md`.
- Added tests for the recovery journal codec, receiver, sender and timers,
  ALSA SysEx chunking, raw MIDI writes, server peer timeouts, and signal/timer
  lifetimes.

## Installation

- **Debian, Ubuntu and Raspberry Pi OS**: download the `.deb` for your
  distribution and architecture from the [Downloads](#downloads) table and
  install it with `sudo apt install ./rtpmidid-*.deb`. Raspberry Pi OS uses
  the Debian package for its release; pick `armhf` for a 32-bit userland
  (`dpkg --print-architecture`) and `arm64` for a 64-bit one.
- **Fedora**: download the `.rpm` and run `sudo dnf install ./rtpmidid-*.rpm`.
- **Akai MPC standalone**: there is no package manager on the device, so the
  package is a zip with an installer (`armv7` for Gen1 — MPC One, Live, X,
  Force; `aarch64` for Gen2 — MPC Live III, MPC XL, 2023+ units). Unzip it on
  the device and run `install.sh` as root; it installs the daemon, bundled
  avahi and systemd units under `/data/rtpmidid`. See
  [packaging/mpc/INSTALL.md](https://github.com/davidmoreno/rtpmidid/blob/master/packaging/mpc/INSTALL.md)
  for requirements, install, upgrade, configuration and uninstall.
- **Docker**: multi-arch images (`linux/amd64`, `linux/arm64`,
  `linux/arm/v7`) are published as
  [`ghcr.io/davidmoreno/rtpmidid:latest`](https://github.com/users/davidmoreno/packages/container/package/rtpmidid).
  The container needs host networking (for mDNS/Avahi), `/dev/snd`, the host
  D-Bus socket and ALSA permissions; the repository has a ready
  [docker-compose.yaml](https://github.com/davidmoreno/rtpmidid/blob/master/docker-compose.yaml)
  and [default.ini](https://github.com/davidmoreno/rtpmidid/blob/master/default.ini):
  download both and run `docker compose up -d`. See
  [DOCKER.md](https://github.com/davidmoreno/rtpmidid/blob/master/DOCKER.md)
  for `docker run` and configuration details.
- **From source and building packages**: see the
  [README](https://github.com/davidmoreno/rtpmidid/blob/master/README.md) and
  [packaging/README.md](https://github.com/davidmoreno/rtpmidid/blob/master/packaging/README.md).

# Downloads

| Distribution | Architecture | Package |
| --- | --- | --- |
| <img src="https://www.debian.org/logos/openlogo-nd.svg" alt="Debian" height="16"> Debian 12 (bookworm) | amd64 | [rtpmidid-debian-bookworm-amd64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-debian-bookworm-amd64-26.12.2.g78d3e.deb) |
| <img src="https://www.debian.org/logos/openlogo-nd.svg" alt="Debian" height="16"> <img src="https://assets.raspberrypi.com/static/logo-663a71244b0e42ebedb0ddd72abcae73.png" alt="Raspberry Pi" height="16"> Debian 12 (bookworm) | arm64 | [rtpmidid-debian-bookworm-arm64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-debian-bookworm-arm64-26.12.2.g78d3e.deb) |
| <img src="https://www.debian.org/logos/openlogo-nd.svg" alt="Debian" height="16"> <img src="https://assets.raspberrypi.com/static/logo-663a71244b0e42ebedb0ddd72abcae73.png" alt="Raspberry Pi" height="16"> Debian 12 (bookworm) | armhf | [rtpmidid-debian-bookworm-armhf-26.12.3.g291e9.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-debian-bookworm-armhf-26.12.3.g291e9.deb) |
| <img src="https://www.debian.org/logos/openlogo-nd.svg" alt="Debian" height="16"> Debian 13 (trixie) | amd64 | [rtpmidid-debian-trixie-amd64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-debian-trixie-amd64-26.12.2.g78d3e.deb) |
| <img src="https://www.debian.org/logos/openlogo-nd.svg" alt="Debian" height="16"> <img src="https://assets.raspberrypi.com/static/logo-663a71244b0e42ebedb0ddd72abcae73.png" alt="Raspberry Pi" height="16"> Debian 13 (trixie) | arm64 | [rtpmidid-debian-trixie-arm64-26.12.3.g291e9.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-debian-trixie-arm64-26.12.3.g291e9.deb) |
| <img src="https://www.debian.org/logos/openlogo-nd.svg" alt="Debian" height="16"> <img src="https://assets.raspberrypi.com/static/logo-663a71244b0e42ebedb0ddd72abcae73.png" alt="Raspberry Pi" height="16"> Debian 13 (trixie) | armhf | [rtpmidid-debian-trixie-armhf-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-debian-trixie-armhf-26.12.2.g78d3e.deb) |
| <img src="https://www.debian.org/logos/openlogo-nd.svg" alt="Debian" height="16"> Debian 13 (trixie) | riscv64 | [rtpmidid-debian-trixie-riscv64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-debian-trixie-riscv64-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.04 | amd64 | [rtpmidid-ubuntu-26_04-amd64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_04-amd64-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.04 | arm64 | [rtpmidid-ubuntu-26_04-arm64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_04-arm64-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.04 | armhf | [rtpmidid-ubuntu-26_04-armhf-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_04-armhf-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.04 | riscv64 | [rtpmidid-ubuntu-26_04-riscv64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_04-riscv64-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.10 | amd64 | [rtpmidid-ubuntu-26_10-amd64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_10-amd64-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.10 | arm64 | [rtpmidid-ubuntu-26_10-arm64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_10-arm64-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.10 | armhf | [rtpmidid-ubuntu-26_10-armhf-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_10-armhf-26.12.2.g78d3e.deb) |
| <img src="https://assets.ubuntu.com/v1/29985a98-ubuntu-logo32.png" alt="Ubuntu" height="16"> Ubuntu 26.10 | riscv64 | [rtpmidid-ubuntu-26_10-riscv64-26.12.2.g78d3e.deb](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-ubuntu-26_10-riscv64-26.12.2.g78d3e.deb) |
| <img src="https://fedoraproject.org/assets/images/logos/fedora-logo-official.svg" alt="Fedora" height="16"> Fedora 43 | x86_64 | [rtpmidid-fedora-43-x86_64-26.12.2.g78d3e-1.fc43.rpm](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-fedora-43-x86_64-26.12.2.g78d3e-1.fc43.rpm) |
| <img src="https://fedoraproject.org/assets/images/logos/fedora-logo-official.svg" alt="Fedora" height="16"> Fedora 43 | aarch64 | [rtpmidid-fedora-43-aarch64-26.12.2.g78d3e-1.fc43.rpm](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-fedora-43-aarch64-26.12.2.g78d3e-1.fc43.rpm) |
| <img src="https://fedoraproject.org/assets/images/logos/fedora-logo-official.svg" alt="Fedora" height="16"> Fedora 44 | x86_64 | [rtpmidid-fedora-44-x86_64-26.12.2.g78d3e-1.fc44.rpm](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-fedora-44-x86_64-26.12.2.g78d3e-1.fc44.rpm) |
| <img src="https://fedoraproject.org/assets/images/logos/fedora-logo-official.svg" alt="Fedora" height="16"> Fedora 44 | aarch64 | [rtpmidid-fedora-44-aarch64-26.12.2.g78d3e-1.fc44.rpm](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-fedora-44-aarch64-26.12.2.g78d3e-1.fc44.rpm) |
| <img src="https://upload.wikimedia.org/wikipedia/commons/d/d1/Akai_Professional_red_logo.svg" alt="Akai Professional" height="16"> Akai MPC | aarch64 | [rtpmidid-26.12.2.g78d3e-mpc-aarch64.zip](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-26.12.2.g78d3e-mpc-aarch64.zip) |
| <img src="https://upload.wikimedia.org/wikipedia/commons/d/d1/Akai_Professional_red_logo.svg" alt="Akai Professional" height="16"> Akai MPC | armv7 | [rtpmidid-26.12.2.g78d3e-mpc-armv7.zip](https://github.com/davidmoreno/rtpmidid/releases/download/v26.12/rtpmidid-26.12.2.g78d3e-mpc-armv7.zip) |

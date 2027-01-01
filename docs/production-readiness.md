# Roadmap to production ready

Status: working document. Last reviewed against `master` (`8e89de0`, after the
`journal-chapters-cwp` and `fuzz-hardening` merges and the 26.12 release).

`rtpmidid` works for many people today; the README now labels it **beta**,
close to production ready, and asks users to test and report problems. It ships
packages, a systemd unit, a control socket, 20+ test suites and the recovery
journal. It is reliable on a LAN between Apple-compatible RTP-MIDI peers, with
known functional and operational gaps listed below.

## Scope

This roadmap targets the **Apple-compatible RTP-MIDI profile** that all
real-world peers speak: mDNS discovery, Apple's session control protocol
(`IN`/`OK`/`NO`/`BY`/`CK`), Apple `'RS'` journal feedback, and the RFC 6295
payload with its recovery journal.

Explicitly **not planned** in this roadmap:

- RTCP / EHSNR feedback and standard RTP/RTCP port layout. Apple's protocol
  replaces both with `'RS'`, and practically no active implementation uses
  RTCP/EHSNR (the sfront reference stack and the dormant Scenic `rtpmidi` do;
  nothing in the Apple-ecosystem hardware/software does).
- SDP session negotiation. Only the Apple session protocol is implemented.
- Authentication or encryption. RTP-MIDI has none; document firewall and
  trusted-LAN requirements instead.

## Definition of production ready

A release can drop "alpha"/"beta" and be called production ready when:

- [ ] Interop is verified and documented against real macOS/iOS/Windows peers
      and common hardware, not only against our own loopback tests.
- [x] No common MIDI message can produce an indefinite artifact after packet
      loss: notes, CC, Pitch Bend and Program Change are journaled.
- [ ] The default timing behaviour is safe on a normal LAN without manual
      tuning, and the failure modes are documented.
- [x] Peer liveness, reconnects and name-resolution changes recover without
      restarting the daemon.
- [ ] Malformed network input cannot crash or hang the daemon (fuzz/sanitizer
      coverage in CI).
- [ ] The control socket, firewall requirements and trust model are documented.
- [ ] Packages install, upgrade and uninstall cleanly on the supported distros,
      and release notes + docs match the shipped behaviour.

## Priority 0 — required before leaving beta

### 1. Interop validation and real-device tuning

Everything is currently tested against itself and the RFC byte layouts; the
manual interop matrix in
[`architecture/recovery-journal.md`](architecture/recovery-journal.md) §10 is
still pending (§"Manual interop matrix").

- [ ] Run the matrix against macOS/iOS/Windows (Apple MIDI Network, Tobias
      Erichsen rtpMIDI), the Roland JUPITER-Xm and an Akai MPC.
- [ ] Record peer, firmware/OS version, scenario (notes, long SysEx, clock,
      reconnect) and result in a table in the docs.
- [ ] Tune from real data: first guard delay / `guard_min_period` (use jitter,
      not mean latency), `'RS'` guard budget, `Y` play/skip heuristic.
- [ ] Fix any interop bugs found and add a regression test where possible
      (capture-based unit test if the peer cannot be part of CI).
- [ ] Document known per-peer quirks and any fallback knobs.

Acceptance: published matrix with real peers and no open correctness bug.

### 2. Complete the recovery journal chapters

Chapters N, C, W and P are implemented in both directions; Chapter E, the
parameter-system Chapter M and the system chapters remain unimplemented (skipped
using their LENGTH, documented in the recovery-journal spec).

- [x] Chapter C — Control Change (`0xB`), including the fixed 2-octet logs and
      the note that reset-like CCs interact with Note state.
- [x] Chapter W — Pitch Wheel (`0xE`).
- [x] Chapter P — Program Change (`0xC`), including Bank Select and the X bit.
- [ ] Consider Chapter E (overlapping NoteOns / release velocity), Chapter M
      (parameter system) and the system chapters afterwards; decide and
      document each.
- [x] Sender and receiver paths, checkpoint trimming and `'RS'` integration,
      with tests mirroring `tests/test_recovery_journal.cpp`.
- [x] Update `docs/architecture/recovery-journal.md` and the README roadmap.
- [x] Compile-time toggle `LIBRTPMIDID_ENABLE_JOURNALING` (default ON) and tests
      with journaling compiled out (`tests/test_no_journaling.cpp`).

Acceptance: a dropped packet carrying CC/PB/PC is repaired or converges to the
correct state, covered by tests.

### 3. Bounded-latency playout: finish and pick a safe default

Playout scheduling and stats are already on `master` (`lib/playout.cpp`, exposed
through the CLI and `docs/CONTROL.md`; the old `bounded-latency` branch was
rebased onto `master` and its remaining ref is superseded). The default strategy
is `none` in both `playout_config_t` and `default.ini` (events are timestamped
and measured, but play at arrival), and the README roadmap still lists RTP
timestamp use as open.

- [ ] Validate playout strategies on real hardware/DAWs: `none`, `fixed`,
      `adaptive-resync`, `adaptive-slew`, `adaptive-both`.
- [x] Keep `none` as the default strategy (`default.ini` documents the opt-in
      strategies); revisit a buffered default after hardware validation.
- [x] Resolve/document accepted limitations: no cancellation of already
      handed-off future events, SysEx bypassing queueing, RTP forwarding of
      future timestamps (`docs/architecture/bounded-latency.md` §9 and
      `bounded-latency-implementation.md`, with a known-limitation test).
- [ ] Update README roadmap ("Use rtp midi timestamps") and delete the
      superseded `bounded-latency` branch.
- [x] Keep the playout stats in `docs/CONTROL.md` and the CLI in sync
      (`docs/CONTROL.md` §playout, `cli/rtpmidid-cli.py`; commit `2e636da`).

Acceptance: default configuration is tested with a real device and no
regression in latency/ordering tests.

### 4. Session and connection robustness

- [x] Periodic peer liveness check (README roadmap: "Periodic check all peers
      are still on"): any valid packet re-arms the server's silence timeout,
      the server probes every connected peer with `CK0` every 10 s
      (`ck_probe_interval`), and half-open handshakes / silent peers are
      reaped (5 s / 60 s). A local interface change (rtnetlink monitor) forces
      a CK check on both sides: clients restart the short CK phase and
      reconnect if it fails; servers probe immediately with a 5 s
      `interface_change_timeout`. The client detects silence through its CK
      cycle.
- [x] DNS re-resolution and retry in `lib/rtpclient.cpp`: a CK timeout or peer
      goodbye goes through `TryConnectToAllKnownDNS`, which re-resolves every
      known endpoint; only an exhausted list backs off `reconnect_timeout`.
- [x] Reconnect behaviour after network loss without restarting the daemon:
      the client reconnects with the same local port and a fresh initiator
      token **and local SSRC**; the server reuses the peer when an `IN` arrives
      from the same source transport with a new token (resetting the stream),
      and ignores stale-SSRC MIDI/`CK`/`RS` packets (rate-limited warning).
      SSRC change, reconnect from a new source port, same-transport peer reuse,
      and ALSA port survival are covered by `tests/test_rtpserver.cpp`
      (`test_reconnect_same_port_new_token_reuses_peer`),
      `tests/test_rtpclient.cpp`, `tests/test_rtppeer.cpp`
      (`test_wrong_ssrc_ck_and_feedback_are_ignored`), and
      `test_alsa_port_survives_network_reconnect`
      (`tests/test_midirouter2.cpp`).
- [x] Clean up the remaining mDNS FIXMEs in `lib/mdns_rtpmidi.cpp`: interface
      index tracked per announcement (address change replaces the old endpoint
      on that interface), resolver refresh duplicates ignored, resolver failure
      no longer tears down a live peer, each `AvahiWatch` owns its poller
      listener, and endpoint changes reach the live `rtpclient`. A removed
      service drops its endpoint but keeps the ALSA port while something is
      connected to it, so a transient mDNS loss does not break a DAW session.
- [ ] Add stress/soak tests: many peers, connect/disconnect churn, malformed
      control packets, half-open handshakes. The liveness/reconnect paths above
      are covered, and the stateful `fuzz_session` target exercises
      connect/bad-SSRC/journal/reconnect sequences plus the control-packet
      fuzzer; a long many-peer churn soak is still pending.

Acceptance: reconnect and liveness tests pass; no leaks under churn (churn
soak test still pending).

### 5. Hardening and CI

- [x] Fuzz the RTP-MIDI parser (packet header, MIDI list, journal chapters) and
      the Apple control packet parser; add corpus tests for malformed input.
      `tests/test_fuzz.cpp` does deterministic mutation fuzzing over all of
      them (and packet helpers), plus random inputs and stateful peer batches.
      Coverage-guided Clang/libFuzzer targets live in `tests/fuzz_*.cpp` with
      seed corpora (`tests/fuzz_corpus/`) and a protocol dictionary
      (`tests/fuzz_rtpmidi.dict`), including the stateful `fuzz_session` target
      for connect/bad-SSRC/journal/reconnect sequences; `make fuzz-libfuzzer`
      builds and runs them (CI smoke-runs all targets for 5 s each). Long
      campaigns run with `make fuzz` (alias for `fuzz-libfuzzer`,
      `LIBFUZZER_SECONDS=... LIBFUZZER_JOBS=...`), which handles parallel
      workers, crash/hang artifacts and RSS limits. See `docs/FUZZING.md`.
- [ ] Run ASan/UBSan in CI; keep the existing ctest suite green. (Run locally
      with `-DCMAKE_CXX_FLAGS=-fsanitize=address`: 19/19 tests clean.)
- [x] Bound every allocation driven by network data (packet buffer, SysEx
      reassembly, journal lists, peer tables): SysEx cap 4 MiB and server peer
      cap 64 (both configurable in `default.ini`), control-socket client cap
      32, mDNS remote/peer/endpoint caps, playout sample/deadline caps 4096,
      and `handshake_timeout` reaps half-open `IN` handshakes.
- [ ] Review control socket permissions and JSON-RPC input handling
      (`src/control_socket.cpp`); document that it must not be exposed
      untrusted. (Concurrent clients are now capped; permissions/trust docs
      still pending.)
- [ ] Add a CI check for `clang-format --dry-run -Werror` and build docs/tests.
- [ ] Document security posture: no auth/encryption in RTP-MIDI, firewall port
      5004, trusted LAN only.

Acceptance: fuzz targets run in CI and the suite is clean under sanitizers.

### 6. Packaging, release and upgrade path

- [ ] Keep self-hosted `.deb`/`.rpm`/Docker/MPC artifacts, and pursue distro
      packaging where sensible (Debian ITP, Fedora, Arch AUR/OBS).
- [ ] Test install → upgrade → uninstall on each supported distro, including
      systemd unit reload and `/etc/rtpmidid/default.ini` handling.
- [ ] Write a release checklist: bump version, run `make all-extras`, publish
      packages, update release notes and README, tag.
- [ ] Make the default INI and `rtpmidid --help` reflect the current supported
      options (README still shows a v23.10 example).

Acceptance: a new release can be reproduced from the checklist and upgraded
over the previous one.

### 7. Documentation and positioning

- [x] Replace "Alpha software. Use at your own risk." with an accurate
      "beta"/supported-scope statement (or drop it once P0 is done).
- [ ] Update the README roadmap checkboxes and stale examples.
- [ ] Document supported profile: Apple-compatible RTP-MIDI only; no RTCP/EHSNR
      or SDP; no encryption/authentication.
- [ ] Document known limitations (recovery journal chapters, playout default,
      ALSA Network input merge behaviour).
- [ ] Add a short operations/security note: firewall, running as a user,
      control socket access, logs (`--log-level debug`).

Acceptance: a new user can tell from the README what works, what does not, and
how to report a bug with a capture (`make capture`).

## Priority 1 — valuable, not blocking the beta → production decision

### 8. Observability and diagnostics

- [x] Expose recovery-journal counters (`notes_repaired_on`/`off`,
      `notes_skipped`, `notes_unknown`, `controllers_repaired`,
      `pitch_bends_repaired`, `program_changes_repaired`, guard activity,
      `out_of_order`, feedback) through the control socket `status` JSON as
      `peer.journal` and in `rtpmidid-cli` (playout stats are already exposed;
      see `docs/CONTROL.md`).
- [x] Document log levels and rate-limited warnings.
- [ ] Consider a "doctor"/self-check command summarizing discovered peers,
      negotiated ports, SSRC/connection state and last stats.

### 9. ALSA / PipeWire / JACK integration

- [x] Native JACK/PipeWire MIDI support: **decided against**. ALSA sequencer
      stays the single sequencer backend; PipeWire bridges it into the
      PipeWire graph (`Midi-Bridge`, created by WirePlumber's
      `api.alsa.seq.bridge` monitor) and JACK via `a2jmidid`. Raw-MIDI-only
      apps such as Bitwig hold the raw-MIDI device exclusively, so they use
      `snd-virmidi` and rtpmidid connects to its ALSA-seq side (`VirMidi`);
      `[rawmidi]` is only for rtpmidid owning a free raw-MIDI device itself.
      Rationale: RTP-MIDI timing is not sample-accurate and network jitter
      dominates, so JACK's realtime callback buys nothing while adding an
      audio-server dependency and a lock-free queue between the RT thread and
      the poller. Documented in the README, "PipeWire, JACK and raw-MIDI
      devices".
- [x] Fix or clearly document the `Network` ALSA input merge behaviour (all
      exported peers merged into one input): documented in the README, "ALSA
      `Network` port", with the recommendation to export outputs.
- [ ] Harden ALSA sequencer name handling and multi-client scenarios: name
      handling is done (client name no longer repeated in exported device
      names, `tests/test_aseq_names.cpp`, commit `c21d1cf`); multi-client
      scenarios are still only partly covered by `tests/test_aseq_*`.

## Suggested milestones

1. **M1 — truthful beta**: documentation/positioning (#7), CI hardening groundwork
   (#5), and the interop matrix run (#1). After this the README no longer says
   alpha and we know where real peers break.
2. **M2 — complete loss resilience**: journal chapters C/W/P (#2) plus the
   playout default decision (#3).
3. **M3 — production**: session robustness (#4), packaging/upgrade (#6) and
   hardening acceptance (#5) signed off; tag a release and call it production
   ready.

## References

- [Recovery journal spec](architecture/recovery-journal.md) — §10 open
  questions and manual interop matrix.
- [Bounded-latency design](architecture/bounded-latency.md) and
  [implementation contract](architecture/bounded-latency-implementation.md).
- [Control socket API](CONTROL.md).
- [RFC 6295 notes](RFC6295_notes.md).
- [Release notes 26.12](release-notes-26.12.md).

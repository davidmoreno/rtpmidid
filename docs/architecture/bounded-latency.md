# Bounded-latency playout (de-jitter) — design notes

Status: **implemented**, on `master`. The C++ implementation follows
the contract in
[`bounded-latency-implementation.md`](bounded-latency-implementation.md); the
reference prototype, interactive diagram and simulation core remain in
[`experiments/bounded-latency/`](../../experiments/bounded-latency/README.md).
This document remains the problem/strategy reference and the simulator record.

**Implementation contract:** the agreed C++ decisions are in
[`bounded-latency-implementation.md`](bounded-latency-implementation.md). That
document supersedes this one where they differ: deadlines are fixed at ingress
and executed by the sinks, there is no receiver-owned pending queue or
retiming, there is no cancellation, and every event carries a mandatory
`play_at` in a shared local monotonic clock. The problem description,
simulator results and strategy formulas here remain the reference for the
model.

Related reading:

- `docs/RFC6295_notes.md` — RTP header / timestamp, including "Timestamp can be
  buffered to reduce jitter on the receive end, creating a continuous lag of a
  specific length."
- `docs/rfcs/rfc6295.txt` — RTP-MIDI payload format.
- `docs/architecture/recovery-journal.md` — journal recovery (interacts with
  late/out-of-order playback, see §7.2).

## 1. The problem

Before playout was implemented, rtpmidid received an RTP-MIDI packet and
played its MIDI events immediately:

- `rtppeer_t::parse_midi()` read the RTP timestamp and discarded it.
- `emit_midi()` ran `recovery_journal.midi_played(events, now)` and fired
  `midi_event(events)` right away, which went to the ALSA/rawmidi output.

On WiFi (or mixed WiFi/Ethernet), packet arrival is jittery: packets are
often delayed 10–100 ms by scheduling/retries, occasionally held for
hundreds of ms (stalls/power-save), and packets can arrive out of order. All of
that becomes audible MIDI timing jitter and wrong event order.

RTP-MIDI packets already carry a **timestamp** (32-bit, 0.1 ms units; Apple
flavour), saying when the sender generated the event(s) in the packet. The
receiver can use it to schedule a **bounded-latency playout queue**:

- delay each event until `timestamp + clock_offset + buffer`,
- reorder out-of-order packets naturally (queue keyed by timestamp),
- keep total latency bounded and the rhythm even,
- with a configurable buffer strategy: fixed, adaptive-resync, adaptive-slew,
  adaptive-both (see §3).

## 2. Core model

### 2.1 Clocks and offset

The sender's timestamp is on the sender's clock; the receiver schedules on its
own monotonic clock. For every packet the receiver observes

```
sample = arrival_local − timestamp_sender
```

Network delay is never negative, so `sample = offset + delay ≥ offset`, and the
**minimum** observed `sample` over a sliding window is the closest available
estimate of the true sender→local offset. The prototype uses a 10 s window
(`offsetWindowMs`). Consequences:

- True path latency is absorbed into `offset` (you cannot distinguish clock
  offset from minimum network delay). The buffer is *on top of* estimated
  minimum path delay.
- The estimate only moves when a new best sample enters the window (down) or
  the old best leaves (up). A smaller window tracks changes faster; a larger
  one is more stable. Real clock drift (tens of ppm) is not modelled in the
  simulator — see §7.

### 2.2 Playout formula — anchored to the sender

```
play_time = timestamp + offset + buffer        ← correct (bounded latency)
play_time = arrival + buffer                   ← wrong (jitter comes back)
```

Play is anchored to the *sender* timestamp, not to arrival. Example with 30 ms
path delay and a 1 s buffer:

- sent at t=0, arrives at t=30 ms, plays at ~t=1.03 s (30 ms travel + ~1 s
  queue wait);
- if a packet is delayed by an extra 200 ms (arrives at t=230 ms), it still
  plays at ~t=1.03 s — queue wait is now 800 ms, total latency unchanged;
- if it arrives after t=1.03 s, it is **late** and must be played immediately
  (or dropped, §7.4).

For a packet with excess delay `d` (delay above the estimated minimum), queue
wait = `buffer − d`, and total send→play latency = estimated path minimum +
buffer. That is what "bounded latency" means here: every non-late event plays
at the same fixed offset from its timestamp.

### 2.3 Queue keyed by wire timestamp

Pending events are stored and ordered by **wire timestamp**, not by a
precomputed play time. `offset` and `buffer` are applied at dispatch time.

- If the offset estimate or buffer changes, all queued events shift together
  and keep their relative spacing.
- Only events already played retain the old timing.
- Events in the same packet are inserted in MIDI-list order; a packet's
  timestamp is normally the first event's time (delta times inside a MIDI list
  are a separate RFC 6295 feature — rtpmidid currently rejects/sends one
  command per packet, see `AGENTS.md`).

### 2.4 Late events

An event is **late** when its slot has already passed at arrival:

- `planned = timestamp + offset + buffer < arrival`, or
- a newer event was already played (it lost the race against the playout
  head; happens after a big stall or a buffer increase).

Current policy (prototype): play immediately at arrival, count it, record
lateness (`lateBy = arrival − planned`). A late packet cannot be un-late; the
cost is visible in the rhythm max. See §7.4 for policy choices (NoteOff, drop
vs play) to settle in the real implementation.

## 3. Strategies

All strategies share §2 (offset min-filter, timestamp-keyed queue, late
handling, play formula). They differ only in **how `buffer` is chosen and
changed**. Intended for the real implementation as a single configurable
`strategy` with per-strategy parameters.

### 3.1 `fixed`

A constant buffer configured once (initial experiment value: **1000 ms**).

- Play: `timestamp + offset + fixedBufferMs`.
- Latency: bounded at `fixedBufferMs` + estimated minimum path delay.
- Pros: dead simple, rhythm is clean, no resizing logic, no tempo skew.
- Cons: pays the full latency all the time, even on a clean LAN; still misses
  stalls longer than the buffer (simulation: a 1341 ms WiFi stall caused 3 late
  plays with a 1 s buffer).
- Sizing: choose from measured tail (e.g. `ping_jitter.py` p99.9 + margin) or
  make it a user setting per peer/link.

### 3.2 `adaptive-resync`

Buffer target is derived from recently observed excess delay:

```
p      = percentile(excess delay, pPercentile)   over last sampleWindowMs
target = clamp(p × (1 + marginPct/100) + marginMs, minMs, maxMs)
```

Defaults in the prototype: `pPercentile = 0.92`, `marginPct = 10`,
`marginMs = 0`, `minMs = 50`, `maxMs = 1500`, `sampleWindowMs = 10000`.

How the buffer moves:

- **Resize only at resync points**: a silence in the sender stream with an
  empty queue: `gap ≥ max(resyncGapMs, 2.2 × interval)` (prototype defaults:
  `resyncGapMs = 400 ms`; `interval` is the sender note interval, in the real
  receiver unknown — see §7.5) and `pending` empty. The first event after a
  silence counts as a resync.
- At a resync, `buffer = max(target, need(current event))` so the very packet
  that arrives after the rest cannot immediately be late.
- **Outside resync points, the buffer does not change in this strategy.** In a
  continuous stream without rests it therefore never shrinks — it holds the
  high-water mark reached after bursts.
- **A late packet always bumps the buffer immediately**, regardless of
  strategy: `buffer = max(buffer + lateBy + marginMs, target,
  need(current))`. Rationale: the packet already broke the rhythm; since it
  was played at arrival (~`buffer + lateBy` after its send time), scheduling
  following events at the new larger buffer puts them back near their intended
  gaps instead of adding a second disruption.
- Why not resize mid-phrase: a buffer change of `ΔB` between two notes changes
  that gap by `ΔB` (a tempo hiccup). During a silence it only stretches or
  shortens a rest with no rhythmic expectation.

Trade-off: clean rhythm inside phrases; latency steps only across rests; no
shrink (and thus higher latency) for rest-free streams.

### 3.3 `adaptive-slew` (adaptive skew)

Chase the target continuously, rate-limited:

```
maxStep = slewMsPerSec × dt / 1000       (dt = time since last arrival)
buffer += clamp(target − buffer, −maxStep, +maxStep)
```

- Instead of a step, the buffer changes gradually: a change of `ΔB` per gap
  skews that gap by `ΔB`. With `slewMsPerSec = 10 ms/s` and 125 ms notes, each
  gap is skewed only ~1.25 ms; the `check_sim` rhythm p95 was ~2.6 ms.
- Works without rests, and can relax the buffer after bursts.
- Cons: large changes take tens of seconds (e.g. decaying 300 ms at 10 ms/s =
  30 s), and while slewing every note interval is slightly stretched/compressed
  (a small tempo skew, bounded by `slewMsPerSec × interval`). After a WiFi
  burst, latency stays high longer than with resync.
- Late-triggered bump is still immediate in the prototype (same rationale as
  §3.2); only the ordinary chasing of the target is rate-limited.

### 3.4 `adaptive-both` (resync + slew combination)

Snap to target at resync points, slew between them. Implemented as the
`adaptive-both` config value: a silence with no outstanding deadline snaps
immediately (like `adaptive-resync`), while continuous streams chase the target
gradually (like `adaptive-slew`). Late-triggered bumps are immediate as in the
other adaptive strategies.

### 3.5 `none` (baseline / compatibility)

Recommended as the default until the feature is validated: ignore the timestamp
and play on arrival (today's behaviour). Named here so the config can express
the default explicitly.

## 4. Parameters

Prototype names (`simulator.js` `DEFAULTS`) and intended meaning for the real
implementation. Config keys are illustrative — settle names before coding.

| Prototype key | Default | Meaning / notes |
|---|---:|---|
| `strategy` (`reconcileStrategy`) | `resync` in simulator; production suggestion `none` default | `none` / `fixed` / `adaptive-resync` / `adaptive-slew` / `adaptive-both` |
| `fixedBufferMs` | 1000 | Constant buffer for `fixed`. Range experiment 50…2000 ms |
| `adaptivePercentile` | 0.92 | Percentile of excess delay in sliding window. ~64 samples per 10 s at 125 ms; p92 ≈ 6th-worst sample. |
| `adaptiveMarginPct` | 10 | Relative margin: `target = p × (1 + rel/100) + fixed`. Covers tail estimation noise. |
| `adaptiveMarginMs` | 0 | Optional fixed additive margin (useful for sub-ms Ethernet delay where % is negligible). |
| `adaptiveMinMs` | 50 | Lower clamp. Prevents zero buffer when network is clean. |
| `adaptiveMaxMs` | 1500 | Upper clamp. Bounds worst-case added latency. |
| `sampleWindowMs` | 10000 | Sliding window for delay samples/percentile. Trade-off: stability vs reacting to network changes. |
| `offsetWindowMs` | 10000 | Sliding window for the min-filter clock offset. |
| `resyncGapMs` | 400 | Absolute minimum silence (sender time) to be a resync point. Effective threshold in simulator: `max(resyncGapMs, 2.2 × intervalMs)`; real receiver has no `intervalMs` (see §7.5). |
| `slewMsPerSec` | 10 | Max buffer change rate for `adaptive-slew`. Gap skew = rate × note interval. |
| `intervalMs` | 125 | Simulator sender note spacing (16ths at 120 BPM). Not a receiver config; only used for test generation and the prototype resync threshold. |
| `pattern` | `phrases` | Simulator sender: 4 s notes + 1 s rest (`phrases`) or `continuous`. |

Common constants/formulas:

- Late definition: `planned < arrival || ev.timestamp < lastPlayedTimestamp`.
- Late bump: `buffer = max(buffer + lateBy + marginMs, target, withMargin(d))`.
- `withMargin(x) = clamp(x × (1 + marginPct/100) + marginMs, minMs, maxMs)`.
- Resync guard: never resize below `withMargin(current excess delay d)`.

## 5. Metrics and how to read them

Defined in `experiments/bounded-latency/simulator.js` (`computeMetrics`) and
shown live in the simulator cards:

- **Latency** = `play − send`; mean/max/std. Bounded by buffer (+ estimated
  minimum path delay). Latency std measures spread, not rhythm.
- **Rhythm error** = for consecutive played events `(actual gap − intended
  gap)`; std, p95 of |error|, max |error|. This is the audible "jitterness"
  independent of constant latency. Gaps that span a rest/resync
  (`intendedGap > resyncThreshold`) are excluded: a latency resize there shifts
  the next phrase but does not distort rhythm inside it.
- **Late plays**: count, % of played, max lateness.
- **Buffer now**, **resizes / resyncs**: observability for adaptive logic.

### 5.1 What a percentile does *not* mean

`p95` (or p92) sizing does **not** mean "exactly 5 % (8 %) of packets will be
late". Reality in the simulation:

- Lateness requires exceeding `percentile + margin`, not just the percentile,
  so the raw late fraction is normally lower than `1 − p`.
- The percentile of a small window is noisy: with ~64–80 samples,
  p99 and p99.9 are literally the single worst sample; p92 is a ~6th-worst
  sample. `p92 + 10 %` does not always cover a 0–60 ms uniform tail — uniform
  trace had 7/768 (0.9 %) small lates (≤5.4 ms), mostly startup/estimation
  noise. Higher p/rel% or a fixed margin removes them at the cost of latency.
- Bursts are correlated: late packets cluster in stall episodes, not as an
  independent fraction of every 100 packets (WiFi trace: 28 lates in 13
  episodes; 3.7 % overall).
- Feedback: a late event bumps the buffer, reducing subsequent lates; resync
  may shrink based on a window that does not predict the next phrase.
- Startup transient: buffer starts at `minMs` (50 ms); first phrase may have a
  few lates until the first resync/bump.

## 6. Simulator — what it is and what it found

Prototype files under `experiments/bounded-latency/`:

| File | Purpose |
|---|---|
| `simulator.html` | Interactive diagram + mini app: 3 receivers in parallel, live metrics, scrolling timeline with send/arrive/play lanes, connectors, hover inspector (exact send/arrive/play/latency per event), controls for every parameter/strategy, patterns, rests, view span |
| `simulator.js` | Pure simulation core + metrics (UMD, also loads in Node) |
| `ui.js`, `simulator.css` | Canvas timeline, controls, hover card |
| `check_sim.js` | Headless deterministic runs: `node check_sim.js [seconds] [model] [jitterMs] [fixedBufferMs] [pattern]` |
| `ping_jitter.py` | Estimate network jitter/buffer hints from `ping` (RTT excess percentiles, spike runs, suggested buffers; note ping is round-trip and not exact one-way RTP-MIDI delay) |

Simulator model:

- Sender: one event every `intervalMs` (default 125 ms) with timestamp
  quantized to 0.1 ms; pattern `phrases` (4 s notes + 1 s rest) or `continuous`.
- Network (lossless): `uniform` 0..J, `exponential` mean J/2, or `wifi` = base
  jitter + Poisson stalls (mean start interval 2.5 s, exponential duration mean
  250 ms) that hold packets until the stall ends, producing bunching and
  out-of-order arrivals.
- Receivers: `immediate`, `fixed`, `adaptive` (strategy selectable: resync,
  slew, both).
- Deterministic via seed, so tests and README numbers are reproducible.

Observed numbers (120 s, J=60 ms, phrases, adaptive p92+10 %, resync; from
`check_sim.js`; rhythm in ms, rest gaps excluded):

| trace | receiver | buffer | late | late % | lat mean | lat max | rhythm std | rhythm p95 | rhythm max |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| wifi | immediate | 0 | 0 | 0.0 | 63.0 | 1341.2 | 97.7 | 156.1 | 1167.6 |
| wifi | fixed 1 s | 1000 | 3 | 0.4 | 1001.7 | 1341.2 | 18.0 | 0.0 | 338.9 |
| wifi | adaptive | 119 | 28 | 3.7 | 421.9 | 1475.1 | 52.3 | 14.0 | 1108.8 |
| uniform | immediate | 0 | 0 | 0.0 | 31.2 | 59.9 | 25.1 | 47.7 | 58.1 |
| uniform | fixed 1 s | 1000 | 0 | 0.0 | 1000.8 | 1004.4 | 0.1 | 0.0 | 1.8 |
| uniform | adaptive | 61 | 7 | 0.9 | 61.8 | 108.8 | 1.7 | 0.0 | 40.4 |
| exponential | immediate | 0 | 0 | 0.0 | 32.2 | 203.0 | 45.7 | 94.2 | 199.3 |
| exponential | fixed 1 s | 1000 | 0 | 0.0 | 1000.4 | 1002.3 | 0.1 | 0.0 | 0.9 |
| exponential | adaptive | 119 | 24 | 3.1 | 118.5 | 223.2 | 10.1 | 9.5 | 120.3 |

Strategy comparison (WiFi trace, adaptive target p92+10 %, slew rate 10 ms/s):

| pattern | strategy | buffer end | late | lat mean | rhythm std | rhythm p95 | rhythm max |
|---|---|---:|---:|---:|---:|---:|---:|
| phrases | resync | 119 | 28 | 422 | 52.3 | 14.0 | 1109 |
| phrases | slew | 712 | 8 | 907 | 27.2 | 2.6 | 556 |
| phrases | both | 69 | 28 | 408 | 52.5 | 12.9 | 1108 |
| continuous | resync | 781 | 9 | 583 | 17.8 | 0.0 | 347 |
| continuous | slew | 699 | 11 | 462 | 18.2 | 2.6 | 282 |

Findings that should shape the real implementation:

- Fixed 1 s gives near-zero rhythm jitter at bounded ~1 s latency; a >1 s
  stall still goes late (cannot be fixed by any bounded buffer).
- Adaptive with resync is clean inside phrases and low-latency under ordinary
  jitter; under heavy-tailed WiFi stalls the rhythm max is dominated by late
  packets, not resizes. More conservative percentile/margin trades latency for
  fewer lates.
- Slew removes jumps (good) but introduces a bounded tempo skew and much
  slower latency recovery after bursts; choose per use case/user preference.
- Resync without rests never shrinks the buffer. Whether that is acceptable for
  continuous sequencers/drum machines is an open question (§9).
- The timeline now shows the lifecycle explicitly; the earlier confusion
  "sent then not received" was a visualization issue: travel is only a few px
  on a multi-second scale, and play is anchored to send, not arrival.

Simulator limitations (do not treat as validated reality):

- Lossless network (journal/loss handled separately); no packet duplication.
- No clock drift between sender and receiver; no 32-bit timestamp wrap.
- No ALSA/JACK/rawmidi scheduling latency or kernel/event-loop jitter; the
  receiver is a pure function of arrival times.
- Resync silence threshold uses the sender's known `intervalMs`; real receiver
  must estimate or configure it (§7.5).
- Synthetic delay model; validate against captured RTP-MIDI traffic. `ping`
  gives RTT (both directions) and is only an order-of-magnitude/tail hint.

## 7. Real implementation notes (C++)

Implemented; this section keeps the original sketch for reference. See
[`bounded-latency-implementation.md`](bounded-latency-implementation.md) for
the actual contract.

### 7.1 Where it lives

- Per `rtppeer_t` (each peer has its own sender clock/timestamp base and
  offset). A small `playout_queue_t`/scheduler owned by the peer, or a reusable
  helper class in `lib/`.
- `parse_midi()` currently reads and discards the RTP timestamp; pass it into
  the receiver. Events from one packet share its timestamp (one MIDI command
  per packet today; keep MIDI-list order if multiple ever happen).
- Queue entries: MIDI event bytes + 32-bit timestamp + arrival local time.
- Dispatch: use the existing `poller` timer (one-shot; must store the
  `timer_t`; callback may re-arm/cancel) armed for the earliest due timestamp.
  When due: play via the existing `emit_midi()` path so ALSA/rawmidi routing,
  `midi_event` subscribers and stats behave as before.
- `midi_sent_event` is for outgoing MIDI; guard packets carry no MIDI and must
  not trigger any playout event (keep journal/guard logic separate).
- The reference `offset` estimator should be per peer, on `CLOCK_MONOTONIC`
  (reuse `get_timestamp()` units or convert 0.1 ms timestamps to the same
  units; timestamp values are arithmetic modulo 2^32 and need signed-difference
  comparisons for wrap).

### 7.2 Interaction with the recovery journal

- Journal entries are recovered in `parse_midi()` before the current packet's
  events, with historical timestamps, and must stay ordered before the current
  packet's notes (recovered NoteOff before new NoteOn).
- Journaled events are already old by definition (a replayed loss); they will
  normally be **late** relative to the playout head. Options: play immediately
  in journal-recovery order (current journal behavior at arrival), or insert at
  their historical timestamp into the queue (they will be due immediately/never
  in order relative to already-played notes). Decide and test; do not let a
  recovered event jump before already-played notes or reorder a pending queue.
- `recovery_journal.midi_played(events, timestamp)` is currently called from
  `emit_midi()`. If dispatch moves to the playout queue, decide whether the
  journal records **arrival** (packet received; needed for sender-side journal
  state/feedback) or **playout** (actually emitted). Probably keep journal
  bookkeeping at arrival/parse and only delay the output dispatch; verify the
  guard/feedback loops use the same seq/timestamp accounting.
- The journal's own retransmission/feedback timing must not be affected by the
  playout delay (it is based on RTP seq/RS, not playout time).

### 7.3 Offsets, drift, wrap

- Offset = sliding-window minimum of `arrival − timestamp` per peer
  (`offsetWindowMs` configurable). Use a monotonic deque/heap or simple ring
  buffer (~window/interval samples).
- 32-bit wrap every ~4.97 days; use `int32_t(timestamp_a - timestamp_b)` for
  ordering/latency, never raw `<` on wrapped values.
- Clock drift: soundcard/host clocks can differ by tens of ppm (a few ms/min).
  The min filter will re-anchor as new minima arrive, but a downward step must
  not make queued events go backwards. Policy options: only allow offset
  decreases by clamping events already in the "past" to play now; slow slew of
  the offset; re-anchor at silence/resync points. Needs a drift test.
- Sparse traffic: with few packets the min filter is stale while the buffer
  may be wrong; consider resetting/anchoring on the first event after a long
  silence (same resync point as the buffer).

### 7.4 Late policy

Prototype: play immediately and count. To decide for production:

- **NoteOff / All Notes Off / CC 123 etc. that are late should probably always
  be played** (avoid stuck notes even if late).
- NoteOn/CC/others: play late (keeps musical information, one gap glitch) vs
  drop (keeps rhythm, loses event). Could make configurable per event type or
  global; default play-immediately matches current behavior and is safest.
- Late NoteOn followed by its NoteOff: if the NoteOff is also late, immediate
  playback preserves ordering; if only NoteOn is late, ensure ordering with
  pending events (nearest timestamp logic vs immediate). Define this explicitly
  in tests.
- Logging: per-event late events are frequent under WiFi; follow `AGENTS.md`:
  `DEBUG` for detail, rate-limited `WARNING` with counters for a steady stream
  of late/dropped events; expose counters (`late`, `max_late_ms`, `resizes`,
  `resyncs`, `buffer_ms`, `offset_ms`).

### 7.5 Detecting resync silences without the sender's interval

The simulator knows the sender's `intervalMs` and uses
`max(resyncGapMs, 2.2 × intervalMs)`. The real receiver does not know the
sender's note grid. Options:

- Fixed absolute threshold (default `resyncGapMs = 400 ms`): simple, works for
  typical musical streams; dense/fast streams (32nd notes at high tempo) may
  look like silence only at real rests, which is what we want.
- Estimate the recent typical inter-event gap from timestamps (median/EMA of
  consecutive timestamp deltas within the stream) and use
  `max(resyncGapMs, 2.2 × medianGap)`. Handles slow/fast streams, needs
  robustness for sparse events and bursts.
- Consider a config override per peer/port.

### 7.6 Buffer changes in the real queue

- All pending events are keyed by timestamp; changing `buffer` shifts every
  pending event's computed due time together (no reorder). Compute due time at
  dispatch/decision time rather than storing a frozen absolute play time, or
  recompute pending due times on a buffer/offset change.
- When a buffer change is applied, any pending event whose new due time is
  already in the past must be handled (played now / counted late), not held.
- Strategy `fixed`: just a constant; no resize code.
- `adaptive-resync`: at resync (silence + empty queue) snap to target; late
  packet immediate bump; otherwise keep buffer.
- `adaptive-slew`: rate-limit change per elapsed monotonic time; late packet
  immediate bump (or optionally also slew the bump — test what sounds better).
- Target guard: at resync, `buffer ≥ withMargin(current excess d)`.

### 7.7 Configuration (proposal)

Per peer or global defaults (names to settle):

```
[rtpmidi]
; none | fixed | adaptive-resync | adaptive-slew | adaptive-both
playout_strategy = none
playout_buffer_ms = 1000          ; fixed
playout_adaptive_percentile = 92  ; adaptive
playout_adaptive_margin_pct = 10
playout_adaptive_margin_ms = 0
playout_adaptive_min_ms = 50
playout_adaptive_max_ms = 1500
playout_sample_window_ms = 10000
playout_offset_window_ms = 10000
playout_resync_gap_ms = 400
playout_slew_ms_per_s = 10
playout_late_policy = play        ; play | drop (NoteOff always play)
```

Consider default `none` until the feature has soak tests; let users opt in to
`fixed` first (predictable) then adaptive strategies. Configuration should not
require reconnecting the peer if changed? (Decide; simplest: applied to new
sessions/peers, or live-updated per peer).

## 8. Test and validation plan

Unit/property tests (simulator as oracle, then C++):

- Fixed buffer: a synthetic arrival trace with jitter/reordering gives exact
  intended gaps at playout; max latency bounded; out-of-order packets play in
  timestamp order.
- Late event: arrival after slot plays immediately, increments late counter,
  rhythm max reflects it; adaptive bump re-aligns subsequent notes.
- Queue ordering: changing offset/buffer shifts pending events without
  changing their relative order/gaps.
- Resync strategy: intra-phrase rhythm unchanged by resizes; resync only with
  empty queue and gap threshold; no shrink on continuous stream.
- Slew strategy: per-gap skew ≤ slew rate × interval (allow numerical
  tolerance); continuous stream relaxes slowly; no backwards play.
- Offset filter: min selection over sliding window; wrap-safe signed
  differences (test values across 2^32 boundary); offset drop handling.
- Journal interaction: recovered NoteOff before current NoteOn; late journal
  events ordering vs pending queue; guard packets produce no MIDI.
- Multiple peers: independent offsets/buffers/timers; shared output ordering.
- Drift: simulated ppm clock drift (add to simulator model before relying on
  real behavior).

Simulator/experiments to reproduce the design numbers:

- `node check_sim.js 120 wifi` (and `uniform`, `exponential`, `continuous`,
  custom fixed buffer, jitter, pattern) — deterministic seeds.
- Use `simulator.html` hover/timeline to validate visual behavior and
  parameter sweeps (strategy, p, margins, slew rate, rest pattern).
- Real-network validation: capture RTP-MIDI UDP (data port base+1) arrival
  times and compare with RTP timestamps using the same min-offset model, to get
  the true one-way delay distribution/sign. `ping_jitter.py` is only a rough
  RTT-based estimate; use it for a quick link check and to choose initial
  parameter ranges.

## 9. Open questions / decisions

- **Resync without silences**: continuous sequencer/drum machine streams never
  reset buffer in `adaptive-resync`; is hold-high-WM acceptable, or do we add
  `adaptive-slew` (skewing) as the alternative, or an explicit resync signal
  (not in RFC 6295 / Apple protocol)? This is why both strategies are
  configurable.
- **Explicit resync**: could use session/control events or MIDI System
  Real-Time/meta events as sync hints? None standard for RTP-MIDI; likely stay
  with silence or slew.
- **Late policy per event type** (esp. NoteOff/All Notes Off) and whether to
  drop or play.
- **Journal bookkeeping vs playout**: what timestamp `midi_played()` gets;
  replayed events already late; interaction with guard packets/feedback.
- **Offset drift and re-anchoring** policy; timestamp wrap handling across all
  comparisons.
- **Buffer sizing defaults** for real deployments: measured percentiles depend
  heavily on WiFi/link; give user config and telemetry; probably default
  `none` then `fixed` 1 s opt-in; adaptive needs soak data.
- **Parameter naming/config scope** (global vs per-peer vs per-port/ALSA
  port) and live reconfiguration.
- **Metering/UI**: CLI control socket stats for buffer/late/resync counters?
- **Whether to expose "buffer now" per peer** for troubleshooting.
- **Loss interaction**: loss is not modelled in the simulator; journal
  repairs notes, but unrepaired events (CC/etc.) leave timestamp gaps; decide
  whether replay/late logic accounts for that.
- **ALSA scheduling**: real output has its own latency/queue; measured total
  end-to-end latency must include ALSA/rawmidi write behavior; simulator
  ignores it.

## 9.1 Implemented behaviour notes

- Configuration lives in the INI `[playout]` section (`strategy`, `buffer_ms`,
  `adaptive_*`, `sample_window_ms`, `offset_window_ms`, `resync_gap_ms`,
  `slew_ms_per_s`, `late_policy`, `missed_deadline_tolerance_ms`). Default
  strategy is `none`: events are still timestamped and measured, but play at
  arrival.
- Deadlines are computed at ingress and fixed; there is no receiver-owned queue
  and no retiming of already-dispatched events. `playout_t` keeps only a shadow
  of outstanding deadlines for adaptive resync decisions and statistics.
- A late event plays at arrival (or is dropped when `late_policy=drop`, except
  NoteOff / All Notes Off / SysEx), then is clamped to the stream's monotonic
  deadline. Adaptive strategies bump the buffer for future events on a late
  event; `adaptive-resync` only resizes at a sender silence with no outstanding
  deadline, `adaptive-slew` chases the target at the configured rate, and
  `adaptive-both` snaps at resync silences and slews between them.
- Sinks are deadline-ordered: ALSA uses a kernel sequencer queue with the HR
  timer when available (system timer fallback); rawmidi has a copy-owning timed
  queue ordered by `(play_at, insertion)`; outgoing RTP forwards immediately
  with a future timestamp clamped monotonically per outgoing stream and shared
  across segmented SysEx.
- A SysEx assembled over several RTP packets bypasses playout queueing and is
  emitted at completion time. Journal repairs and `session_end()` note-offs also
  play immediately at `now_local()`.
- **Accepted limitation (no cancellation):** future events already handed to
  ALSA, rawmidi or an outgoing RTP stream are not cancelled on reset,
  disconnect or session end. `session_end()` NoteOffs play immediately while a
  queued future NoteOn may still execute later, which can produce ghost/stuck
  notes. This is covered by a known-limitation test; per-source cancellation is
  future work.
- Statistics are exposed in peer/sink `status()` JSON (and therefore the
  control socket): offset/buffer/excess-delay/playout-latency percentiles, late
  and dropped counters, resizes/resyncs, sink executed/missed/lateness and ALSA
  schedule/pool/fallback counters, rawmidi queue depth/retry backlog, and RTP
  output forwarded/clamped counts. The CLI top view shows buffer, p95/p99
  playout latency and late counts; the daemon logs one aggregated playout line
  per active peer every 30 s (`latency_log_period` in `journal_timer_t`), and
  rate-limited WARNINGs for late/dropped events and missed sink deadlines.

## 10. Quick reference

- Prototype code: `experiments/bounded-latency/{simulator.html,simulator.js,ui.js,simulator.css,check_sim.js,ping_jitter.py,README.md}`.
- Run simulator: open `simulator.html` (or serve directory with
  `python3 -m http.server`).
- Headless: `cd experiments/bounded-latency && node check_sim.js 120 wifi`.
- Network estimate: `./ping_jitter.py --duration 30 <host>` or
  `./ping_jitter.py --file ping.log`.
- Key formulas: `play = timestamp + offset + buffer`;
  `offset = min(arrival − timestamp)` sliding window;
  `target = clamp(p × (1 + rel%) + fixed, min, max)`;
  `late if planned < arrival or ev.timestamp < lastPlayedTimestamp`;
  `late bump = max(buffer + lateBy + marginMs, target, withMargin(d))`;
  `slew step = clamp(target − buffer, ±slewMsPerSec × dt)`.

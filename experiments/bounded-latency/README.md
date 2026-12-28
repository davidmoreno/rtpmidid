# Bounded-latency / de-jitter experiment

Experimental branch `bounded-latency`. Prototype first, no C++ changes yet.

**Design/decision reference for the real implementation:
[`docs/architecture/bounded-latency.md`](../../docs/architecture/bounded-latency.md)**
— problem, model, strategies (fixed / adaptive-resync / adaptive-slew),
parameters, metrics, observed simulator numbers, C++ sketch, test plan and open
questions. This README is the quick guide to the prototype; the architecture
doc is the reference to carry forward.

## The idea

RTP-MIDI packets carry a **timestamp** (32-bit, 0.1 ms units; see
`docs/RFC6295_notes.md` — "Timestamp can be buffered to reduce jitter on the
receive end, creating a continuous lag of a specific length"). rtpmidid
currently ignores it (`lib/rtppeer.cpp`, `parse_midi()` reads and discards the
RTP timestamp) and plays events as soon as the packet arrives, so every bit of
WiFi jitter becomes audible timing wobble, and out-of-order packets are played
out of order.

The proposal: on the receive side keep a small queue keyed by the wire
timestamp and dispatch each event at `timestamp + clock_offset + buffer`. A
packet that arrives early waits; a packet that arrives out of order lands in its
correct slot; the stream keeps a constant, bounded latency and the rhythm is
even. Start with a fixed 1 s buffer, then size it adaptively from observed
network delay.

**Playout is anchored to the sender, not to arrival.** The play time is
`timestamp + offset + buffer`, not `arrival + buffer`. If play followed arrival,
the network jitter would come straight back. For an event with ~30 ms path
delay and a 1 s buffer, play happens ~1.03 s after send: ~30 ms travelling and
~1 s in the queue. A packet delayed by an extra 200 ms waits only ~800 ms in the
queue — total send→play latency stays ~1.03 s.

## Files

| File | What it is |
|---|---|
| `simulator.html` | Interactive diagram + mini app (open it in a browser) |
| `simulator.js` | Pure simulation core: network model, receivers, metrics (also exports for Node) |
| `ui.js` / `simulator.css` | Canvas timeline, controls, live metrics, hover inspector |
| `check_sim.js` | Headless run: `node check_sim.js [seconds] [model] [jitterMs] [fixedBufferMs] [pattern]` |
| `ping_jitter.py` | Measure RTT jitter with ping and get buffer hints |

No build step and no dependencies. Either open `simulator.html` directly or
serve the directory (`python3 -m http.server`) if the browser complains about
`file://`.

## What the simulator does

One sender emits MIDI events every `intervalMs` (default 125 ms = 16ths at
120 BPM) with `timestamp` on the sender clock. The default pattern is
**phrases**: 4 s of notes followed by a 1 s rest (switch to `continuous` to see
the difference for the adaptive receiver). The network is lossless and adds
delay per packet:

- `uniform`: delay uniform in `[0, J]`
- `exponential`: delay ~ Exp(mean = J/2) (heavier tail, same mean)
- `wifi`: base jitter plus **stalls**: a Poisson process of stall starts
  (mean interval 2.5 s), each holding every packet until the stall ends
  (exponential duration, mean 250 ms). This produces bursts and out-of-order
  arrivals, which is the pathological case we care about.

The same arrival stream is fed to three receivers:

1. **immediate** — play on arrival (today's behaviour). Reordering and jitter
   go straight through.
2. **fixed** — sliding-window minimum of `arrival − timestamp` estimates the
   sender→local clock offset (network delay is never negative, so the minimum
   is the closest observation of the true offset; 10 s window here). Events are
   queued by wire timestamp and played at
   `timestamp + offset + fixedBufferMs` (default 1000 ms).
3. **adaptive** — same queue, with buffer target
   `clamp(p × (1 + rel%) + fixed, 50 ms, 1500 ms)`, where `p` is a percentile of
   the excess delay over the last 10 s of `arrival − timestamp − offset`.
   Defaults: p92, relative margin 10 %, fixed margin 0 ms (both margins are
   adjustable; fixed margin adds absolute safety for tiny excesses).

   How the buffer moves to that target (the **reconciliation strategy**):

   - **resync (default)** — apply the new size only at a resync point: a
     silence (`gap ≥ max(resyncGapMs, 2.2 × interval)`, default 400 ms) with an
     empty queue. Changing the buffer between two notes skews that gap by
     Δbuffer (a tempo hiccup); doing it during a rest only stretches/shortens
     the silence. In a continuous stream without rests it never shrinks — it
     holds the session high-water mark.
   - **slew** — chase the target continuously, limited to `slewMsPerSec`
     (default 10 ms/s). Each note's gap is skewed by `slewMsPerSec × interval`
     (10 ms/s × 125 ms = 1.25 ms per gap), and large changes take tens of
     seconds. Works without rests.
   - **both** — snap to the target at silences, slew in between.
   - **Late packets always grow the buffer immediately** regardless of
     strategy: the packet missed its slot, so the rhythm is already broken;
     raising the buffer by `lateBy + margin` puts the following events back on
     their intended spacing (the late packet was played ~buffer+lateBy after
     its send time, and the following ones now target the new latency).
   - The very first event counts as a resync (nothing is playing yet).

Two implementation details that matter:

- **Queue by wire timestamp, not by precomputed play time.** Offset and buffer
  are applied when deciding whether an event is due. If either estimate
  changes, all pending events shift together and keep their relative spacing;
  only events already played keep the old timing.
- **A packet that arrives after its slot is late.** That is either
  `planned < arrival` or a newer event was already played (it lost the race
  against the playout head). It is played immediately, counted as late, and
  its lateness shows up in the rhythm max.

## Metrics shown

- **Latency** = `play − send` (mean/max, and its standard deviation). A buffer
  trades mean latency for predictability.
- **Rhythm jitter (std)** and **rhythm error p95/max**: for consecutive played
  events, `(actual gap − intended gap)`. This is the "jitterness" a listener
  hears, independent of constant added latency. Pairs that span a rest/resync
  gap are excluded: a latency resize there shifts the next phrase but does not
  distort rhythm inside it.
- **Late plays**: count, % of played events, and worst lateness. The adaptive
  card's percentile is a buffer target, not the late rate: with ~80 samples in
  the 10 s window, p99/p99.9 are the single worst sample, the 10 ms margin
  turns "above percentile" into "must exceed percentile + margin" to be late,
  and WiFi stalls make lates cluster in episodes rather than arrive as an
  independent 5 % of packets.
- **Buffer now**: the fixed buffer or the current adaptive value; the adaptive
  card also shows buffer resizes / resyncs.

The timeline has lanes for send, arrival, and the three play strategies, with
connectors from send→arrive (network travel) and arrive→play (queue wait).
Hovering an event shows the exact send / arrive / play times and latencies.

## Sample numbers (120 s, J = 60 ms, phrases pattern)

From `node check_sim.js 120 wifi`, `... uniform`, `... exponential`
(adaptive defaults p92 + 10 %, resync strategy; rhythm values in ms;
rest-spanning gaps excluded):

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

Reconciliation strategies on the WiFi trace (adaptive, same target formula):

| pattern | strategy | buffer end | late | lat mean | rhythm std | rhythm p95 | rhythm max |
|---|---|---:|---:|---:|---:|---:|---:|
| phrases | resync | 119 | 28 | 422 | 52.3 | 14.0 | 1109 |
| phrases | slew (10 ms/s) | 712 | 8 | 907 | 27.2 | 2.6 | 556 |
| phrases | both | 69 | 28 | 408 | 52.5 | 12.9 | 1108 |
| continuous | resync | 781 | 9 | 583 | 17.8 | 0.0 | 347 |
| continuous | slew (10 ms/s) | 699 | 11 | 462 | 18.2 | 2.6 | 282 |

Reading:

- With a fixed 1 s buffer the jitter is gone (rhythm std ~0.1 ms, p95 0) and
  latency is bounded at ~1 s, but a stall longer than 1 s (the WiFi model's
  exponential tail produced a 1341 ms one) still misses the slot: those are the
  3 late plays and the 339 ms rhythm max.
- Under uniform jitter the adaptive buffer keeps latency at ~60 ms. The 7 late
  plays (0.9 %) are the cost of p92 + 10 % estimating a 0–60 ms tail from a
  ~64-sample window: the 92nd percentile is noisy and 10 % of it does not
  always cover the max. Raising the percentile, relative margin or fixed margin
  removes them at the cost of latency.
- Under heavy-tailed stalls there is a real trade-off: p92 keeps latency
  moderate but events arriving beyond the current buffer are late; higher
  percentiles absorb more at higher latency. The rhythm max is the honest
  score, not the std.
- `slew` removes mid-stream jumps (no big rhythm-max step from a resize) but
  pays for it: while the buffer decays at 10 ms/s every note's gap is skewed
  ~1.25 ms (visible as rhythm p95 ≈ 2.6 ms), and after a burst the latency
  stays high much longer (lat mean 907 ms on WiFi phrases). `resync` keeps the
  phrase rhythm clean at the cost of a latency step during silence, and under
  bursts its rhythm max is dominated by late packets, not by resizes.
- In continuous mode `resync` never shrinks (holds ~780 ms after early stalls);
  `slew` can relax, but slowly.

## Questions to settle before touching C++

- **Where does the queue live?** Likely between `parse_midi()`/`emit_midi()`
  and the ALSA/rawmidi output in each `rtppeer_t`, with a `poller` timer
  armed for the next due timestamp. `midi_event` subscribers (including the
  recovery journal's `midi_played()` and tests) currently expect events the
  instant they are parsed — decide whether the journal logs at arrival
  (`midi_played(events, timestamp)`) or at dispatch.
- **Journal interaction:** recovered events from the journal section are
  stamped retrospectively and must stay ordered before the current packet's
  events (a recovered NoteOff before a new NoteOn). The queue must insert them
  at their historical timestamps, not play them immediately — but they are
  already late by definition, so they need an explicit ordering policy.
- **Clock drift:** the min-filter offset only tracks sender and receiver clocks
  at the resolution of the best sample in its window. Real soundcard clocks
  drift by tens of ppm (a few ms per minute); periodic re-anchoring or a slow
  slew of the offset is needed, and a decrease of the offset must not make
  queued events go backwards.
- **Timestamp wrap:** 32-bit 0.1 ms wraps every ~4.97 days. All comparisons
  (queue order, latency, min-filter) must use signed 32-bit differences.
- **Sparse traffic:** with long silences there are no samples and no events to
  play; the second silence is also the natural place to re-anchor the offset
  estimate, not just the buffer.
- **Resync points:** in this prototype any silence longer than
  `max(400 ms, 2.2 × interval)` is a resync point. Real music has rests, but a
  continuous sequencer/drum machine may not. Do we want an explicit resync
  signal (not in RFC 6295; Apple session control has no such field), or a
  slower fallback (e.g. shrinking by ≤1 ms per note = sub-perceptual tempo
  skew) when no silence occurs? The current answer is "hold the buffer until a
  rest".
- **Per-peer vs global:** each peer has its own timestamp base and its own
  clock offset; the queue and estimator must be per `rtppeer_t`. Output ports
  shared by several peers could also sum their latencies, which is fine since
  each event is scheduled independently.
- **Late policy:** play immediately (keeps the note, breaks the rhythm) vs drop
  (keeps the rhythm, loses the note). Current prototype plays immediately and
  counts it; a NoteOff that is late should probably always be played.
- **Adaptive tuning:** percentile, relative/fixed margin, min/max, resync gap,
  reconciliation strategy and slew rate, and whether to use a stall detector
  (burst length) instead of only a delay percentile. Also note p92 of a ~64
  sample window is noisy (order statistic); a longer window or smoothing may
  beat a tighter margin.

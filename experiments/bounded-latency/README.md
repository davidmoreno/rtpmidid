# Bounded-latency / de-jitter experiment

Experimental branch `bounded-latency`. Prototype first, no C++ changes yet.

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

## Files

| File | What it is |
|---|---|
| `simulator.html` | Interactive diagram + mini app (open it in a browser) |
| `simulator.js` | Pure simulation core: network model, receivers, metrics (also exports for Node) |
| `ui.js` / `simulator.css` | Canvas timeline, controls, live metrics |
| `check_sim.js` | Headless run of the same core: `node check_sim.js [seconds] [model] [jitterMs] [fixedBufferMs]` |

No build step and no dependencies. Either open `simulator.html` directly or
serve the directory (`python3 -m http.server`) if the browser complains about
`file://`.

## What the simulator does

One sender emits a MIDI event every `intervalMs` (default 125 ms = 16ths at
120 BPM) with `timestamp` on the sender clock. The network is lossless and adds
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
3. **adaptive** — same queue, but the buffer is
   `clamp(percentile(excess delay, p) + 10 ms, 50 ms, 1500 ms)`, percentile over
   the last 30 s of observed `arrival − timestamp − offset`. It grows
   immediately (and additionally jumps by the lateness when a packet misses its
   slot), and shrinks slowly (100 ms/s) so a quiet second does not cause a late
   burst.

Two implementation details that matter:

- **Queue by wire timestamp, not by precomputed play time.** Offset and buffer
  are applied when deciding whether an event is due. If either estimate
  changes, all pending events shift together and keep their relative spacing;
  only events already played keep the old timing.
- **A packet that arrives after its slot is late.** That is either
  `planned < arrival` or a newer event was already played (it lost the race
  against the playout head). It is played immediately, counted as late, and
  its lateness shows up in the rhythm max. A late packet cannot be un-late;
  the adaptive buffer then grows to absorb the next one.

## Metrics shown

- **Latency** = `play − send` (mean/max, and its standard deviation). A buffer
  trades mean latency for predictability.
- **Rhythm jitter (std)** and **rhythm error p95/max**: for consecutive played
  events, `(actual gap − intended gap)`. This is the "jitterness" a listener
  hears, independent of constant added latency. For buffered receivers it is
  ~0 unless an event is late or the offset/buffer estimate shifts mid-stream.
- **Late plays**: count and worst lateness.
- **Buffer now**: the fixed buffer or the current adaptive value.

## Sample numbers (120 s, 960 events, J = 60 ms)

From `node check_sim.js 120 wifi`, `... uniform`, `... exponential`
(rhythm values in ms):

| trace | receiver | buffer | late | lat mean | lat max | rhythm std | rhythm p95 | rhythm max |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| wifi | immediate | 0 | 0 | 48.5 | 726.4 | 86.0 | 180.6 | 644.1 |
| wifi | fixed 1 s | 1000 | 0 | 1000.8 | 1004.4 | 0.2 | 0.0 | 3.8 |
| wifi | adaptive p95 | ~393 | 19 | 214.5 | 728.8 | 36.2 | 16.7 | 454.9 |
| wifi | adaptive p99.9 | ~725 | 1 | 528 | 730 | 12.7 | 0.3 | 272.0 |
| uniform | immediate | 0 | 0 | 31.0 | 59.9 | 25.1 | 47.7 | 58.1 |
| uniform | fixed 1 s | 1000 | 0 | 1000.7 | 1004.4 | 0.2 | 0.0 | 3.8 |
| uniform | adaptive p95 | 67 | 0 | 67.1 | 108.8 | 1.5 | 0.3 | 40.4 |
| exponential | immediate | 0 | 0 | 31.7 | 203.0 | 44.3 | 92.2 | 199.3 |
| exponential | fixed 1 s | 1000 | 0 | 1000.4 | 1002.3 | 0.1 | 0.0 | 2.0 |
| exponential | adaptive p95 | 99 | 30 | 106.7 | 206.9 | 9.6 | 13.9 | 129.0 |

Reading:

- With a fixed 1 s buffer the jitter is gone (rhythm std < 0.2 ms) and latency
  is bounded at ~1 s for every trace, including 700 ms WiFi stalls.
- Under uniform jitter the adaptive buffer gets the same rhythm quality at
  ~70 ms latency, and grows only while the network is bad.
- With heavy-tailed stalls there is a real trade-off: p95 keeps latency low
  (often ~200 ms) but ~2% of events arrive after their slot and are late; p99.9
  absorbs almost everything at ~0.5–0.7 s latency. Choosing the percentile (and
  how fast the buffer decays) is the tuning knob, and the *rhythm max* is the
  honest score, not the std.
- The residual rhythm max on the uniform fixed trace (~4 ms) and the adaptive
  max (~40 ms) are startup transients of the offset estimate / initial buffer;
  they do not recur once the estimate has converged.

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
  play; the buffer decays while idle, so the first event after a silence may
  find the offset stale. Decide whether to keep the last buffer until a new
  sample arrives.
- **Per-peer vs global:** each peer has its own timestamp base and its own
  clock offset; the queue and estimator must be per `rtppeer_t`. Output ports
  shared by several peers could also sum their latencies, which is fine since
  each event is scheduled independently.
- **Late policy:** play immediately (keeps the note, breaks the rhythm) vs drop
  (keeps the rhythm, loses the note). Current prototype plays immediately and
  counts it; a NoteOff that is late should probably always be played.
- **Adaptive tuning:** percentile, margin, decay rate, min/max, and whether to
  use a stall detector (burst length) instead of only a delay percentile.

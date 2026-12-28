# Bounded-latency implementation contract

Status: **implemented** (branch `bounded-latency`). This is the C++ design
contract that follows the experiments and the design notes in
[`bounded-latency.md`](bounded-latency.md). Where the two documents differ,
this one wins: scheduling deadlines are fixed at ingress and executed by the
sinks; there is no receiver-owned pending queue and no retiming of already
dispatched events.

Related:

- [`bounded-latency.md`](bounded-latency.md) — problem, simulator, strategies
  and parameters.
- [`recovery-journal.md`](recovery-journal.md) — journal interaction.
- [`../../experiments/bounded-latency/`](../../experiments/bounded-latency/README.md)
  — reference simulator.

## Decisions

| # | Decision |
|---|---|
| D1 | **Sink-owned fixed deadlines.** The receiving peer computes an absolute local deadline and emits the event immediately. Sinks execute it (ALSA kernel queue, rawmidi timer, RTP future timestamp). Deadlines are never retimed after dispatch. |
| D2 | **No cancellation.** Pending future events are not cancelled on reset/disconnect/session end. This is an accepted model defect (ghost/stuck-note risk is documented below). |
| D3 | **Immediate RTP forwarding.** An event with a future deadline is sent immediately with an RTP timestamp representing the remaining delay, so the final receiving side does the final emission scheduling. Timestamps are kept monotonic (see §6). |
| D4 | **No source field in `mididata_t`.** `from` stays on the router/sink API; per-stream playout stats live in each `rtppeer_t`. A source/stream identifier is not required without cancellation and can be added later only if per-stream sink statistics need it. |
| D5 | **Playback statistics are required**, including missed deadlines, current buffer length, buffer/excess p95/p99, lateness and internal latency. |
| D6 | **One shared global monotonic clock.** All ingress events are translated to it at reception. Every downstream decision and sink uses only that clock (except converting to the outgoing peer's wire clock for RTP). |
| D7 | **Timing is mandatory on every event.** `play_at` is always present, assigned as early as possible at reception, including local inputs and internally generated events. There is no "untimed" path; `playout_strategy = none` means `play_at = arrival` (immediate), not "no timestamp". |

### Resolved open points

- **Shared-sink merge rule:** deadline-ordered. ALSA schedules on its kernel
  queue; rawmidi uses a timed queue ordered by `play_at` with a stable insertion
  sequence tie-breaker. Immediate (`play_at <= now`) events are never held behind
  future events.
- **Statistics definitions:** percentiles use the configured sliding
  `sampleWindowMs` window (nearest-rank, same as the simulator). A sink missed
  deadline is `execute_lateness > missed_deadline_tolerance_ms` (default 1 ms);
  raw lateness is still recorded as the internal-overhead metric. ALSA counts
  deadlines already past at submission and scheduling/pool failures, since it
  cannot observe subscriber delivery.
- **SysEx spanning packets:** the assembled command bypasses playout queueing
  and is emitted at `now_local()` when the final segment completes. A complete
  single-packet SysEx is timed normally.
- **Per-stream sink attribution:** not added; D4 stays as agreed.
- **Configuration:** `[playout]` section in the INI, default strategy `none`
  (still timestamped and measured). Strategies: `none`, `fixed`,
  `adaptive-resync`, `adaptive-slew`, `adaptive-both`.


## 1. Time model

- Local time type: `std::chrono::steady_clock::time_point` (Linux
  `CLOCK_MONOTONIC`), process-wide. Add a shared helper such as
  `now_local()`; do not use `rtppeer_t::get_timestamp()` as the shared clock
  because it is relative to each peer's `timestamp_start`.
- RTP wire timestamps remain 32-bit, 0.1 ms ticks (Apple flavour), modulo
  2^32. Extend them into the shared 64-bit local clock per peer using an epoch
  and signed 32-bit differences (`int32_t(a - b)`), never raw `<` on wrapped
  values.
- `play_at` is an **absolute** local deadline, not a relative delay. This makes
  it independent of routing/encoding time and lets every sink compare against
  its own `now_local()`.

## 2. Data model and interfaces

### `mididata_t`

`src/mididata.hpp` carries the timing; no wrapper type:

```cpp
using local_time_t = std::chrono::steady_clock::time_point;

class mididata_t : public rtpmidid::io_bytes_reader {
public:
  local_time_t play_at; // always set, shared local monotonic clock
  // constructors take/require play_at and copies preserve it
};
```

All ingress and internal creation sites pass a `play_at`.

### Signals and router

- `rtppeer_t::midi_event_t` becomes
  `signal_t<const io_bytes_reader &, local_time_t>` (or the equivalent
  timestamp parameter). `rtpserver_t::midi_event_t` does the same.
- The `src/` adapters (`network_rtpmidi_peer_t`,
  `network_rtpmidi_listener_t`, `network_rtpmidi_client_t`,
  `rtpserverpeer_t`) build `mididata_t` and copy the timestamp into
  `mididata_t::play_at`.
- `midipeer_t::send_midi(midipeer_id_t from, const mididata_t &)` and
  `midirouter_t::send_midi(...)` pass `play_at` unchanged. The router is not a
  timing component.
- Naming: `rtpmidid::midi_event_t` is already a parsed-packet class in
  `include/rtpmidid/rtpmidipacket.hpp`; do not reuse that name for the signal
  type or the timed envelope.

### Ownership

`mididata_t` is a non-owning byte view. ALSA and RTP sinks encode immediately;
rawmidi and any other sink that keeps bytes must copy them into its timed
queue.

## 3. Ingress timestamping

Every event gets `play_at` at the earliest point where it is observable:

| Ingress | `play_at` |
|---|---|
| RTP-MIDI packet (`rtppeer_t::parse_midi`) | `w_ext + offset + buffer`, clamped by the late policy to `arrival` if the slot passed |
| Local ALSA input (`aseq_t` → local peer) | `now_local()` when the event is read/decoded |
| Rawmidi input (`local_rawmidi_peer_t::read_midi`) | `now_local()` when the normalizer dispatches the complete command |
| Internally generated (`session_end()`, journal repair, control) | `now_local()` at generation |
| Forwarded through router | unchanged from the receiving peer |

Details for RTP-MIDI:

- Capture `arrival = now_local()` at the start of `parse_midi()`, before
  parsing the MIDI list and journal.
- Save the RTP header timestamp (currently discarded in
  `lib/rtppeer.cpp`, `parse_midi()`). For a MIDI list with delta times, command
  `k` has wire time `w_k = RTP_timestamp + cumulative_delta_k (mod 2^32)`; the
  current parser reads and discards deltas and must accumulate them if
  multi-command timing is to be correct.
- Extend each `w_k` into local time using the peer's epoch; maintain the
  sliding-window minimum offset:
  `offset = min(arrival_i - w_ext_i)` (signed/wrap-safe differences).
- Excess delay: `d_k = (arrival - w_ext_k) - offset`.
- Candidate deadline: `candidate_k = w_ext_k + offset + buffer`.
- Apply the strategy and late policy from
  [`bounded-latency.md`](bounded-latency.md) §3, with the D1 simplification:
  buffer/offset changes affect only **future** received events, never events
  already dispatched to sinks.
- `playout_strategy = none`: `play_at = arrival` (still timestamped and
  measured).
- Late event (`candidate_k < arrival`, or older than the stream's emitted
  frontier): per policy, set `play_at = arrival` (or drop) and count it.
- For a SysEx assembled over several RTP packets, define the command's
  timestamp (proposal: the packet completing the command / the command's RTP
  timestamp) before implementation.

Journal interaction:

- `recovery_journal.midi_played(events, timestamp)` stays at ingress/arrival
  time: it records what the receiver accepted, not a future `play_at`.
- Events repaired by `parse_journal()` get `play_at = now_local()` at repair
  time (there is no original timestamp in the journal), and are emitted before
  the current packet's events as today.
- `session_end()` note-offs get `play_at = now_local()`.

## 4. Receiving peer and strategies

The receiving `rtppeer_t` owns:

- the per-peer offset min-filter and excess-delay samples,
- the buffer strategy/state and resync detection,
- late detection/policy and counters,
- a shadow of outstanding deadlines (no bytes) to know whether any deadline is
  still in the future, for resync checks and stats.

Buffer changes:

- `fixed`: constant; only the offset estimate changes future deadlines.
- `adaptive-resync`: resize only at a resync point (silence and no outstanding
  deadline in the future) and apply to subsequent events.
- `adaptive-slew`: change the buffer gradually; apply to subsequent events.
  Already dispatched deadlines are not moved.
- `adaptive-both`: snap to target at resync points (silence with no outstanding
  deadline) and slew between them.
- A late-triggered buffer bump applies only to events received after the bump.
  It cannot re-space events already handed to sinks.

## 5. Sinks

### ALSA sequencer

- `aseq_t` needs a queue (create/activate/free it), currently absent; all
  outputs use `snd_seq_ev_set_direct()` today.
- If `play_at <= now_local()`: keep the direct path (this also covers
  immediate/local events).
- Otherwise schedule the event on the queue with
  `snd_seq_ev_schedule_real()` / `snd_seq_ev_schedule_tick()`:
  - convert `play_at - now_local()` to ALSA queue time (relative scheduling or
    queue-status real-time offset, because the ALSA queue clock has its own
    base),
  - select the HR timer when available (`SND_TIMER_GLOBAL_HRTIMER`), otherwise
    fall back to the system timer (1 ms resolution here).
- All events produced from one `mididata_t` (e.g. SysEx segments) share the
  target time.
- Do not call `snd_seq_drop_output()` on errors: it would discard all queued
  future events. Handle pool/output failures explicitly (log, count, fallback
  to direct or drop according to policy).
- Future events occupy kernel client pool cells (2000 cells set in
  `src/aseq.cpp`); account for this with dense traffic/SysEx.

### rawmidi

- Copy bytes into a per-sink timed queue ordered by `play_at` (see §6 for
  shared-sink ordering), with a stable tie-breaker for equal times.
- Arm a one-shot timer for the earliest deadline; write when due.
- Keep the existing retry mechanism for `EAGAIN`/partial writes.
- `play_at <= now_local()` events are due now and must not wait behind future
  events.

### RTP-MIDI output

- Immediate forwarding (D3): send now, with a future RTP timestamp.
- Let `peer_now_wire` be the outgoing `rtppeer_t`'s current 0.1 ms wire clock:
  ```
  remaining = max(0, play_at - now_local())
  out_ts    = peer_now_wire + ticks(remaining)
  ```
  Apply the monotonic rule in §6; write the resulting timestamp instead of
  always using `get_timestamp()`.
- Segmented SysEx (`send_midi_segmented`) uses the same computed timestamp for
  all segments.
- Guard/journal-only packets (`send_journal_packet`) and `send_feedback()`
  ignore `play_at` and keep current timestamps.
- `midi_sent_event()` continues to fire at send time (it is MIDI activity, not
  playout).

## 6. Monotonicity

### Per receiving stream

Maintain `last_emitted_play_at` for the stream. If a candidate deadline is
earlier, clamp it up:

```
play_at = max(candidate, last_emitted_play_at)
```

An out-of-order event that is late relative to a still-pending later event is
therefore coalesced at the pending deadline rather than jumping ahead of it.
(Playing it immediately would produce a decreasing `play_at`; that requires
deadline ordering in every sink.)

### Per outgoing RTP stream

Maintain the last sent wire timestamp in extended 64-bit form:

```
candidate = peer_now_wire + ticks(max(0, play_at - now_local()))
candidate = max(candidate, last_sent_out_ts)
out_ts    = uint32_t(candidate)
last_sent_out_ts = candidate
```

This keeps sequential RTP packet timestamps non-decreasing as required by
RFC 6295 §3.1. Consequence: an immediate/local event forwarded after a
future-dated event is clamped to that future timestamp, delaying all later
events on that outgoing stream until the monotonic horizon passes. Reset the
last timestamp on a new session.

### Shared sinks and open point

Even with per-stream monotonicity, a shared sink receives events from several
sources (e.g. a remote 1 s-buffered peer and a local immediate keyboard), so
incoming deadlines can interleave as `[future, now]`.

Before coding this part, confirm the merge rule:

- **Proposed:** sink merges by `play_at` (ALSA kernel queue already orders by
  timestamp; rawmidi uses a heap). This preserves musical order and local
  immediacy, but is deadline ordering rather than a monotonic ingress sequence.
- **Alternative:** enforce one monotonic horizon per sink (clamp every event to
  the sink's current maximum deadline). This removes the need for a heap, but
  delays local events behind the largest remote buffer on that output.

## 7. No cancellation (accepted defect)

On reset/disconnect/session end, future events already handed to ALSA, rawmidi
or an outgoing RTP stream are not cancelled:

- `session_end()` emits NoteOffs at `now_local()` while a pending future NoteOn
  may still execute later, causing ghost/stuck notes.
- RTP packets already sent cannot be recalled; a downstream receiver must deal
  with its own pending queue/session end.
- A destroyed `rtppeer_t` does not remove events already in a sink queue.

This is explicitly accepted for now; document it and add a test/known-limitation
note rather than implementing per-source cancellation.

## 8. Statistics

Add playout statistics to peer/sink `status()` JSON and the control socket.
Computations should use the configured sliding window (`sampleWindowMs`) for
percentiles.

Per receiving stream (`rtppeer_t`):

- `offset_ms` — current offset estimate.
- `buffer_ms` — current buffer length.
- `excess_delay_ms`, `excess_delay_p95_ms`, `excess_delay_p99_ms` — observed
  excess delay and its percentiles.
- `buffer_p95_ms`, `buffer_p99_ms` — buffer length percentiles over the window
  (or session, settle naming).
- `playout_latency_p95_ms`, `playout_latency_p99_ms` — scheduled lead time
  (`play_at - arrival` / send-to-play latency).
- `late_events`, `late_pct`, `max_late_ms` — deadline already past at ingress.
- `dropped_events` — if late policy drops.
- `resizes`, `resyncs`, `events_timed`, `events_immediate` (none strategy).

Per sink:

- `executed_events`, `missed_deadlines`, `max_missed_ms`.
- `execute_lateness = actual_execute_time - play_at` with p95/p99 and max.
- `internal_overhead` — for immediate/local events, the same lateness measures
  internal processing/routing/encoding load.
- ALSA: schedule failures, pool failures, fallback-to-direct count.
- rawmidi: queue depth, retry backlog, late writes.
- RTP output: forwarded events, monotonic-clamped count, max forwarded delay.

Definitions to settle before exposing numbers:

- Every local/immediate event will reach a sink a few microseconds after
  `play_at == now_local()`. Do not define `missed_deadline` as
  `actual > play_at`; use a configurable tolerance (e.g. 1 ms), and keep the
  raw `execute_lateness` distribution as the internal-latency metric.
- ALSA does not report actual delivery time to subscribers; the ALSA sink can
  count deadlines already past at submission and scheduling/pool failures, but
  actual kernel delivery slip is only measurable at rawmidi or at the far-side
  RTP receiver.
- "missed deadlines" at ingress (jitter exceeded buffer) and at a sink
  (internal/kernel/device delay exceeded the deadline) are distinct counters.

## 9. Implementation checklist

- [x] Shared local monotonic clock helper (`now_local()`).
- [x] `mididata_t::play_at` mandatory; update constructors/copy/adapters.
- [x] `rtppeer_t`/`rtpserver_t` `midi_event` signals carry the timestamp.
- [x] `parse_midi()` saves the RTP timestamp, captures `arrival`, accumulates
      MIDI-list deltas, computes extended wire time, min-offset, excess delay,
      candidate deadline, late policy, per-stream monotonic clamp.
- [x] Buffer strategies (`fixed`, `adaptive-resync`, `adaptive-slew`,
      `adaptive-both`, `none`) applied to future events only; shadow
      outstanding-deadline tracking.
- [x] Settings/INI/default.ini for strategy, buffer and adaptive parameters.
- [x] Ingress timestamps for local ALSA, rawmidi, control, journal repairs and
      `session_end()`.
- [x] ALSA: queue creation/cleanup, HR timer selection, real-time scheduling,
      error/pool handling.
- [x] Rawmidi: timed queue + one-shot timer + existing EAGAIN retry.
- [x] RTP output: future timestamp conversion, monotonic floor, segmented
      SysEx, guard/feedback unchanged.
- [x] Stats fields and `status()`/control exposure.
- [x] Tests: shared clock/wrap, fixed buffer, late/out-of-order, per-stream and
      outgoing monotonicity, ALSA scheduling, rawmidi timing, RTP timestamp
      mapping, local internal-latency measurement, documented no-cancellation
      limitation.
- [x] Update `docs/architecture/bounded-latency.md` and config docs with the
      implemented behaviour.

## 10. Resolved decisions (formerly open points)

1. Shared-sink merge rule (§6): **deadline-ordered** (ALSA kernel queue, rawmidi
   timed queue with stable tie-breaker).
2. Statistics: percentiles over `sampleWindowMs`; missed deadline is
   `execute_lateness > missed_deadline_tolerance_ms` (default 1 ms); raw
   lateness is exposed as the internal-overhead metric; `buffer_p95/p99` are the
   history of applied buffer values.
3. SysEx spanning several RTP packets: **bypasses playout queueing** and emits
   at completion time (`now_local()`); single-packet SysEx is timed normally.
4. Per-stream attribution of sink statistics: **not needed now** (no source id
   in `mididata_t`).

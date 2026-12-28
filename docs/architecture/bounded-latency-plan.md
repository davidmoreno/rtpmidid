# Bounded-latency implementation plan

Implementation plan for
[`bounded-latency-implementation.md`](bounded-latency-implementation.md).
The contract is the source of truth; this file tracks the order of work and
the tests that prove each step.

## Confirmed decisions

- **Shared-sink merge rule:** deadline-ordered. ALSA kernel queue orders
  scheduled events by timestamp; rawmidi uses a timed queue ordered by
  `play_at` with a stable insertion tie-breaker. Immediate (`play_at <= now`)
  events are written immediately and do not wait behind future events.
- **Statistics:** percentiles use the configured sliding `sampleWindowMs`
  window. A sink counts a missed deadline when
  `execute_lateness > missed_deadline_tolerance_ms` (default 1 ms), while still
  recording the raw `execute_lateness` distribution as the internal-latency
  metric.
- **SysEx over several RTP packets:** the assembled command bypasses playout
  queueing and is emitted at `now_local()` when the final segment completes,
  to keep the implementation simple. A complete SysEx in one packet is timed
  like any other command.
- **Default strategy:** `none` (play at arrival, still timestamped and
  measured).

## Phases

### Phase 1 — Clock, timed `mididata_t`, signal plumbing
- [x] Add shared local monotonic clock helper (`now_local()`, RTP tick helpers).
- [x] Make `mididata_t::play_at` mandatory; update constructors/copies/adapters.
- [x] Change `rtppeer_t`/`rtpserver_t` `midi_event` and journal emission signals
      to carry `local_time_t`.
- [x] Timestamp ingress: local ALSA, rawmidi, journal repairs, `session_end()`.
- [x] Update tests and all signal consumers.

### Phase 2 — Playout receiver core
- [x] Add `playout_config_t`, `playout_t`, rolling stats helpers in `lib/`.
- [x] Wrap-safe extended RTP timestamp clock and min-offset estimator.
- [x] `parse_midi()` captures arrival + RTP timestamp, accumulates MIDI-list
      deltas, computes deadlines, late policy, per-stream monotonic clamp.
- [x] Strategies: `none`, `fixed`, `adaptive-resync`, `adaptive-slew`,
      `adaptive-both`; late bump; shadow outstanding deadlines.
- [x] Playout stats + JSON exposure.

### Phase 3 — Settings
- [x] Add `[playout]` settings to `settings_t`, INI parser, `default.ini`.
- [x] Propagate config to peers created by servers and clients.

### Phase 4 — Rawmidi timed sink
- [x] Timed queue ordered by `play_at` with stable tie-breaker.
- [x] One-shot deadline timer, immediate path, existing EAGAIN retry.
- [x] Sink stats (executed, missed, lateness percentiles, queue depth, retry).

### Phase 5 — ALSA sequenced sink
- [x] Create/activate/free an ALSA queue; select HR timer with system fallback.
- [x] Direct path for due events; real-time absolute queue scheduling for future
      events, sharing one target time per `mididata_t`.
- [x] Explicit error/pool handling without `snd_seq_drop_output()`.
- [x] Sink stats and test.

### Phase 6 — RTP output
- [x] Future-dated outgoing timestamps: `peer_now_wire + ticks(remaining)`.
- [x] Per-stream outgoing monotonic floor and reset on new session.
- [x] Shared timestamp for segmented SysEx; guard packets stay valid.
- [x] Forwarding stats and tests.

### Phase 7 — Documentation and regression tests
- [x] Add `tests/test_playout.cpp` covering wrap, fixed buffer, late/out-of-order,
      monotonicity, adaptive resync/slew, stats, late policy.
- [x] Add rawmidi timing/order tests and ALSA scheduling test.
- [x] Add RTP timestamp mapping/monotonicity/segmented SysEx tests.
- [x] Document the accepted no-cancellation limitation and SysEx decision.
- [x] Update `docs/architecture/bounded-latency.md`,
      `bounded-latency-implementation.md` checklist, `default.ini`.

## Verification

```sh
make build
cd build && ctest --output-on-failure
clang-format --dry-run -Werror <changed files>
```

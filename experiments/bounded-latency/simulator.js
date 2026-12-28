/*
 * Bounded-latency / de-jitter simulator core.
 *
 * Models the RTP-MIDI receive problem: the sender stamps each MIDI event with
 * its own clock (100 us units, RFC 6295), the network reorders and delays
 * packets, and the receiver must choose WHEN to actually play each event.
 *
 * Three receivers see the exact same jittered stream:
 *   1. immediate - play on arrival (what rtpmidid does today)
 *   2. fixed     - reorder + play at timestamp + offset + fixed buffer
 *   3. adaptive  - same, with the buffer sized from observed network delay
 *
 * No dependencies; plain script that also exports for Node (see check_sim.js).
 */
(function (root, factory) {
  if (typeof module === "object" && module.exports) {
    module.exports = factory();
  } else {
    root.BoundedLatencySim = factory();
  }
})(typeof globalThis !== "undefined" ? globalThis : this, function () {
  "use strict";

  const DEFAULTS = {
    seed: 12345,
    intervalMs: 125, // one note every 125 ms = 16ths at 120 BPM
    pattern: "phrases", // "phrases" (notes + rests) | "continuous"
    phraseMs: 4000, // notes duration before a rest
    restMs: 1000, // silence between phrases; adaptive buffer resyncs here
    jitterMs: 60, // uniform 0..J, or exponential mean J/2
    delayModel: "wifi", // "uniform" | "exponential" | "wifi"
    burstMeanIntervalMs: 2500,
    burstMeanDurationMs: 250,
    fixedBufferMs: 1000,
    adaptivePercentile: 0.92,
    adaptiveMarginPct: 10, // relative margin on top of the percentile excess
    adaptiveMarginMs: 0, // optional fixed additive margin
    adaptiveMinMs: 50,
    adaptiveMaxMs: 1500,
    reconcileStrategy: "resync", // "resync" | "slew" | "both"
    slewMsPerSec: 10, // max buffer change per second while slewing
    resyncGapMs: 400, // silence (sender time) that allows a buffer resize
    offsetWindowMs: 10000, // window for the min-filter clock offset estimate
    sampleWindowMs: 10000, // window for the adaptive delay distribution
  };

  function clamp(v, lo, hi) {
    return v < lo ? lo : v > hi ? hi : v;
  }

  function definedOnly(obj) {
    const out = {};
    for (const k of Object.keys(obj)) {
      if (obj[k] !== undefined && obj[k] !== null) out[k] = obj[k];
    }
    return out;
  }

  // Small deterministic PRNG so a trace can be replayed exactly.
  function makeRng(seed) {
    let a = seed >>> 0;
    return function () {
      a |= 0;
      a = (a + 0x6d2b79f5) | 0;
      let t = Math.imul(a ^ (a >>> 15), 1 | a);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  function exponential(rng, mean) {
    // rng() in [0,1): 1-rng() in (0,1]
    return -Math.log(1 - rng()) * mean;
  }

  /* ---------------------------------------------------------------- network */

  class NetworkModel {
    constructor(cfg, rng) {
      this.cfg = cfg;
      this.rng = rng;
      this.reset();
    }

    reset() {
      this.nextBurstStart = null;
      this.burstUntil = -Infinity;
    }

    delayFor(sendTime) {
      const rng = this.rng;
      const J = Math.max(0, this.cfg.jitterMs);
      let base;
      if (this.cfg.delayModel === "exponential") {
        base = exponential(rng, J / 2); // same mean as uniform 0..J
      } else {
        base = rng() * J;
      }

      if (this.cfg.delayModel !== "wifi") return base;

      // WiFi-like: base jitter plus stalls (beacons, retries, power save) that
      // hold every packet until the stall ends. Packets pile up and arrive out
      // of order relative to the sender's rhythm.
      if (this.nextBurstStart === null) {
        this.nextBurstStart = exponential(rng, this.cfg.burstMeanIntervalMs);
      }
      while (sendTime >= this.nextBurstStart) {
        const dur = exponential(rng, this.cfg.burstMeanDurationMs);
        this.burstUntil = Math.max(this.burstUntil, this.nextBurstStart + dur);
        this.nextBurstStart += exponential(
          rng,
          Math.max(1, this.cfg.burstMeanIntervalMs)
        );
      }
      if (sendTime < this.burstUntil) {
        return this.burstUntil - sendTime + base;
      }
      return base;
    }
  }

  /* --------------------------------------------------------------- receivers */

  // Sliding-window minimum of (arrival - timestamp). This estimates the
  // sender-clock-to-local-clock offset, assuming the network delay is never
  // negative: the lowest observed value is the closest to the true offset.
  class MinOffsetEstimator {
    constructor(windowMs) {
      this.windowMs = windowMs;
      this.samples = []; // { t, value }
    }

    observe(t, value) {
      this.samples.push({ t, value });
      const cutoff = t - this.windowMs;
      while (this.samples.length && this.samples[0].t < cutoff) {
        this.samples.shift();
      }
      let min = Infinity;
      for (const s of this.samples) if (s.value < min) min = s.value;
      return min;
    }
  }

  class ReceiverBase {
    constructor(cfg, name) {
      this.cfg = cfg;
      this.name = name;
      this.pending = []; // scheduled plays, sorted by wire timestamp
      this.played = []; // chronological play log
      this.lateCount = 0;
      this.maxLateMs = 0;
      this.offsetBase = 0; // estimate of sender clock -> local clock
      this.lastPlayedTimestamp = -Infinity;
    }

    // The buffering latency applied on top of the timestamp. Subclasses
    // override for fixed/adaptive; pending events are keyed by their wire
    // timestamp, so a change in offset or buffer shifts all of them together
    // and never reorders pending events.
    _bufferMs() {
      return 0;
    }

    _playTime(item) {
      return item.ev.timestamp + this.offsetBase + this._bufferMs();
    }

    advanceTo(t) {
      while (this.pending.length) {
        const playTime = this._playTime(this.pending[0]);
        if (playTime > t) break;
        const p = this.pending.shift();
        this._playNow(p.ev, playTime, false, 0);
      }
    }

    _insertPending(item) {
      // binary insertion, keep stable by event id
      let lo = 0;
      let hi = this.pending.length;
      while (lo < hi) {
        const mid = (lo + hi) >> 1;
        const m = this.pending[mid];
        if (
          m.ev.timestamp < item.ev.timestamp ||
          (m.ev.timestamp === item.ev.timestamp && m.ev.id < item.ev.id)
        ) {
          lo = mid + 1;
        } else {
          hi = mid;
        }
      }
      this.pending.splice(lo, 0, item);
    }

    _playNow(ev, playTime, late, lateBy) {
      this.played.push({ ev, playTime, late, lateBy });
      this.lastPlayedTimestamp = ev.timestamp;
    }

    // Schedule an event for `planned`; if that moment already passed when the
    // packet arrives, or a newer event was already played (the packet lost the
    // race against the playout head), play it immediately and account it.
    _schedule(ev, planned) {
      const alreadyPast = ev.timestamp < this.lastPlayedTimestamp;
      if (alreadyPast || planned < ev.arrival) {
        const lateBy = Math.max(0, ev.arrival - planned);
        this.lateCount++;
        this.maxLateMs = Math.max(this.maxLateMs, lateBy);
        this._playNow(ev, ev.arrival, true, lateBy);
        return true;
      }
      this._insertPending({ ev });
      return false;
    }

    onArrival() {
      throw new Error("not implemented");
    }
  }

  class ImmediateReceiver extends ReceiverBase {
    constructor(cfg) {
      super(cfg, "immediate");
    }
    onArrival(ev) {
      // No queue: whatever arrives is played right now.
      this._playNow(ev, ev.arrival, false, 0);
    }
  }

  class FixedBufferReceiver extends ReceiverBase {
    constructor(cfg) {
      super(cfg, "fixed");
      this.offset = new MinOffsetEstimator(cfg.offsetWindowMs);
    }
    _bufferMs() {
      return this.cfg.fixedBufferMs;
    }
    onArrival(ev) {
      const sample = ev.arrival - ev.timestamp;
      this.offsetBase = this.offset.observe(ev.arrival, sample);
      const planned = ev.timestamp + this.offsetBase + this._bufferMs();
      this._schedule(ev, planned);
    }
  }

  class AdaptiveBufferReceiver extends ReceiverBase {
    constructor(cfg) {
      super(cfg, "adaptive");
      this.offset = new MinOffsetEstimator(cfg.offsetWindowMs);
      this.delays = []; // { t, d } excess delay above min offset
      this.bufferMs = cfg.adaptiveMinMs;
      this.lastTimestamp = null;
      this.lastSlewTime = null;
      this.resizes = 0;
      this.resyncs = 0;
    }

    _prune(t) {
      const cutoff = t - this.cfg.sampleWindowMs;
      while (this.delays.length && this.delays[0].t < cutoff) {
        this.delays.shift();
      }
    }

    _quantile(p) {
      if (!this.delays.length) return 0;
      const s = this.delays.map((x) => x.d).sort((a, b) => a - b);
      const idx = clamp(Math.ceil(p * s.length) - 1, 0, s.length - 1);
      return s[idx];
    }

    _bufferMs() {
      return this.bufferMs;
    }

    _withMargin(excessMs) {
      const cfg = this.cfg;
      return clamp(
        excessMs * (1 + (cfg.adaptiveMarginPct || 0) / 100) +
          (cfg.adaptiveMarginMs || 0),
        cfg.adaptiveMinMs,
        cfg.adaptiveMaxMs
      );
    }

    // Target buffer: percentile of recent excess delay, plus relative margin
    // (default 10 %) and optional fixed margin.
    _target() {
      return this._withMargin(this._quantile(this.cfg.adaptivePercentile));
    }

    onArrival(ev) {
      const cfg = this.cfg;
      const sample = ev.arrival - ev.timestamp;
      this.offsetBase = this.offset.observe(ev.arrival, sample);
      const d = Math.max(0, sample - this.offsetBase);

      this.delays.push({ t: ev.arrival, d });
      this._prune(ev.arrival);

      // Resync point: a silence in the sender stream (rest, or a long gap) and
      // nothing queued. Changing the buffer shifts future play times, so doing
      // it here only stretches/shortens a silent gap instead of skewing the
      // notes inside a phrase.
      const gap =
        this.lastTimestamp === null
          ? Infinity
          : ev.timestamp - this.lastTimestamp;
      if (this.lastTimestamp === null || ev.timestamp > this.lastTimestamp) {
        this.lastTimestamp = ev.timestamp;
      }
      const atResync =
        gap >= resyncThreshold(cfg) && this.pending.length === 0;
      if (atResync) this.resyncs++;

      const target = this._target();
      const strategy = cfg.reconcileStrategy || "resync";
      const allowResync = strategy === "resync" || strategy === "both";
      const allowSlew = strategy === "slew" || strategy === "both";

      if (atResync && allowResync) {
        // Snap at a silence. Never resize below what this very packet needs.
        const wanted = Math.max(target, this._withMargin(d));
        if (wanted !== this.bufferMs) {
          this.bufferMs = wanted;
          this.resizes++;
        }
      } else if (allowSlew) {
        // Rate-limited change: a buffer delta of deltaB between two consecutive
        // notes changes their gap by deltaB, so slew rate x interval must stay
        // small (10 ms/s with 125 ms notes = 1.25 ms per gap).
        const dt =
          this.lastSlewTime === null
            ? 0
            : Math.max(0, ev.arrival - this.lastSlewTime);
        if (this.lastSlewTime === null || ev.arrival > this.lastSlewTime) {
          this.lastSlewTime = ev.arrival;
        }
        const maxStep = ((cfg.slewMsPerSec || 0) * dt) / 1000;
        if (maxStep > 0) {
          const delta = clamp(target - this.bufferMs, -maxStep, maxStep);
          if (Math.abs(delta) > 0.0001) {
            this.bufferMs = clamp(
              this.bufferMs + delta,
              cfg.adaptiveMinMs,
              cfg.adaptiveMaxMs
            );
            this.resizes++;
          }
        }
      }
      // strategy "resync" outside a resync point: keep the current buffer.

      const planned = ev.timestamp + this.offsetBase + this.bufferMs;
      const late = this._schedule(ev, planned);
      if (late) {
        // The packet missed its slot: the rhythm is already disturbed, so bump
        // the buffer now to absorb the next stall. Because the late packet was
        // played at arrival (~B + lateBy after its send time), the next packet
        // scheduled with the raised buffer lands close to its intended gap.
        const lateBy = ev.arrival - planned;
        const wanted = clamp(
          Math.max(
            this.bufferMs + lateBy + (cfg.adaptiveMarginMs || 0),
            target,
            this._withMargin(d)
          ),
          cfg.adaptiveMinMs,
          cfg.adaptiveMaxMs
        );
        if (wanted !== this.bufferMs) {
          this.bufferMs = wanted;
          this.resizes++;
        }
      }
    }
  }

  // A gap in sender time large enough to be silence (a rest, not simply one
  // lost packet) and therefore a safe point to change playout latency.
  function resyncThreshold(cfg) {
    return Math.max(cfg.resyncGapMs || 400, (cfg.intervalMs || 125) * 2.2);
  }

  /* --------------------------------------------------------------- simulator */

  class Simulator {
    constructor(overrides) {
      this.cfg = Object.assign({}, DEFAULTS, definedOnly(overrides || {}));
      this.reset();
    }

    setConfig(partial) {
      Object.assign(this.cfg, definedOnly(partial || {}));
      // Live-tunable knobs propagate; windows are usually fixed.
      this.network.cfg = this.cfg;
      for (const r of this._receivers()) r.cfg = this.cfg;
    }

    reset(seed) {
      if (seed !== undefined) this.cfg.seed = seed;
      this.rng = makeRng(this.cfg.seed);
      this.network = new NetworkModel(this.cfg, this.rng);
      this.immediate = new ImmediateReceiver(this.cfg);
      this.fixed = new FixedBufferReceiver(this.cfg);
      this.adaptive = new AdaptiveBufferReceiver(this.cfg);
      this.events = []; // all generated events, send order
      this.inflight = []; // generated, not yet arrived/processed
      this.nextEventId = 0;
      this.nextSendTime = 0;
      this.now = 0;
    }

    _receivers() {
      return [this.immediate, this.fixed, this.adaptive];
    }

    receiver(kind) {
      return kind === "immediate"
        ? this.immediate
        : kind === "fixed"
        ? this.fixed
        : this.adaptive;
    }

    _generateUpTo(t) {
      const cfg = this.cfg;
      const interval = Math.max(1, cfg.intervalMs);
      const cycle =
        cfg.pattern === "phrases"
          ? Math.max(interval, cfg.phraseMs) + Math.max(interval, cfg.restMs)
          : 0;
      const phraseMs = Math.max(interval, cfg.phraseMs);
      while (this.nextSendTime <= t) {
        if (cycle > 0) {
          const phase = this.nextSendTime % cycle;
          if (phase >= phraseMs) {
            // Inside a rest: jump to the start of the next phrase.
            this.nextSendTime += cycle - phase;
            continue;
          }
        }
        const sendTime = this.nextSendTime;
        this.nextSendTime += interval;
        const delay = this.network.delayFor(sendTime);
        // Wire timestamp: 100 us units, sent as a 32-bit unsigned value.
        const timestamp = Math.round(sendTime * 10) / 10;
        const ev = {
          id: this.nextEventId++,
          sendTime,
          timestamp,
          arrival: sendTime + delay,
          networkDelay: delay,
        };
        this.events.push(ev);
        this.inflight.push(ev);
      }
    }

    advanceTo(t) {
      if (t < this.now) return;
      this._generateUpTo(t);
      // Arrivals can be out of send order, so always process the earliest
      // arrival first; receivers are advanced to that exact moment before the
      // packet is handed over.
      for (;;) {
        let best = -1;
        let bestArrival = Infinity;
        for (let i = 0; i < this.inflight.length; i++) {
          const a = this.inflight[i].arrival;
          if (a <= t && a < bestArrival) {
            bestArrival = a;
            best = i;
          }
        }
        if (best === -1) break;
        const ev = this.inflight.splice(best, 1)[0];
        for (const r of this._receivers()) {
          r.advanceTo(ev.arrival);
          r.onArrival(ev);
          // offset/buffer updates may have made another pending event due
          r.advanceTo(ev.arrival);
        }
      }
      for (const r of this._receivers()) r.advanceTo(t);
      this.now = t;
    }

    // Remove events that were never received (should not happen here; kept
    // for symmetry with lossy networks).
    networkStats() {
      const evs = this.events.filter((e) => e.arrival <= this.now);
      if (!evs.length) {
        return { count: 0, meanDelayMs: 0, p95DelayMs: 0, maxDelayMs: 0 };
      }
      const delays = evs.map((e) => e.networkDelay).sort((a, b) => a - b);
      const mean = delays.reduce((a, b) => a + b, 0) / delays.length;
      const idx = clamp(Math.ceil(0.95 * delays.length) - 1, 0, delays.length - 1);
      return {
        count: evs.length,
        meanDelayMs: mean,
        p95DelayMs: delays[idx],
        maxDelayMs: delays[delays.length - 1],
      };
    }
  }

  /* ----------------------------------------------------------------- metrics */

  function meanStd(values) {
    if (!values.length) return { mean: 0, std: 0 };
    let sum = 0;
    for (const v of values) sum += v;
    const mean = sum / values.length;
    let sq = 0;
    for (const v of values) sq += (v - mean) * (v - mean);
    return { mean, std: Math.sqrt(sq / values.length) };
  }

  function percentile(sorted, p) {
    if (!sorted.length) return 0;
    const idx = clamp(Math.ceil(p * sorted.length) - 1, 0, sorted.length - 1);
    return sorted[idx];
  }

  /*
   * Jitter is reported in two ways:
   *  - latency std: standard deviation of (play - send). A receiver that plays
   *    on arrival has low-ish latency but huge spread; a good de-jitter buffer
   *    has a large mean latency and a tiny spread.
   *  - rhythm error: for consecutive played events, (actual gap - intended
   *    gap). This is what a listener hears as "jitterness" (timing wobble),
   *    independent of any constant added latency. Pairs that span a silence
   *    (rest/resync gap) are excluded: a latency resize there only shifts the
   *    start of the next phrase, it does not distort rhythm inside a phrase.
   */
  function computeMetrics(receiver) {
    const cfg = receiver.cfg;
    const restGap = resyncThreshold(cfg);
    const played = receiver.played;
    const latencies = played.map((p) => p.playTime - p.ev.sendTime);
    const lat = meanStd(latencies);

    let sumAbs = 0;
    const absErrors = [];
    const rhythmErrors = [];
    let reordered = 0;
    for (let i = 1; i < played.length; i++) {
      const a = played[i - 1];
      const b = played[i];
      const actualGap = b.playTime - a.playTime;
      const intendedGap = b.ev.sendTime - a.ev.sendTime;
      if (intendedGap > restGap) continue; // across a rest / resync
      const err = actualGap - intendedGap;
      absErrors.push(Math.abs(err));
      rhythmErrors.push(err);
      sumAbs += Math.abs(err);
      if (b.ev.sendTime < a.ev.sendTime) reordered++;
    }
    absErrors.sort((a, b) => a - b);
    const rhythm = meanStd(rhythmErrors);
    const maxAbs = absErrors.length ? absErrors[absErrors.length - 1] : 0;

    return {
      name: receiver.name,
      played: played.length,
      lateCount: receiver.lateCount,
      maxLateMs: receiver.maxLateMs,
      latencyMeanMs: lat.mean,
      latencyStdMs: lat.std,
      latencyMaxMs: latencies.length ? Math.max(...latencies) : 0,
      latencyMinMs: latencies.length ? Math.min(...latencies) : 0,
      rhythmStdMs: rhythm.std,
      rhythmMeanAbsMs: absErrors.length ? sumAbs / absErrors.length : 0,
      rhythmP95AbsMs: percentile(absErrors, 0.95),
      rhythmMaxAbsMs: maxAbs,
      reorderedPlayed: reordered,
      resizes: receiver.resizes || 0,
      resyncs: receiver.resyncs || 0,
      bufferMs:
        receiver.name === "adaptive"
          ? receiver.bufferMs
          : receiver.name === "fixed"
          ? receiver.cfg.fixedBufferMs
          : 0,
      playedLog: played,
    };
  }

  return {
    DEFAULTS,
    Simulator,
    NetworkModel,
    ImmediateReceiver,
    FixedBufferReceiver,
    AdaptiveBufferReceiver,
    computeMetrics,
    percentile,
    resyncThreshold,
  };
});

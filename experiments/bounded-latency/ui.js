/*
 * Browser UI for the bounded-latency simulator: controls, live metrics and a
 * scrolling timeline showing send / arrive / play for the three receivers.
 */
(function () {
  "use strict";

  const Sim = window.BoundedLatencySim;
  if (!Sim) {
    throw new Error("simulator.js must be loaded before ui.js");
  }

  const WINDOW_MS = 5000; // visible past time span (adjustable in the UI)
  const LEAD_MS = 1200; // future margin so queued events are visible ahead of "now"
  const LOOKBACK_MS = 2500; // draw events sent slightly before the window too
  const LANE_H = 42;
  const TOP = 14;
  const BOTTOM = 28;
  const LEFT = 170;
  const RIGHT = 18;
  const TICK_H = 18;

  const LANES = [
    { key: "send", label: () => "Send (intended)" },
    { key: "arrive", label: () => "Arrive (network)" },
    { key: "imm", label: () => "Play: immediate" },
    { key: "fix", label: () => "Play: fixed +" + sim.cfg.fixedBufferMs + "ms" },
    {
      key: "adp",
      label: () =>
        "Play: adaptive +" + sim.adaptive.bufferMs.toFixed(0) + "ms",
    },
  ];

  const COLORS = {
    send: "#60a5fa",
    imm: "#fb923c",
    fix: "#a78bfa",
    adp: "#2dd4bf",
    late: "#ef4444",
    gridMajor: "rgba(148,163,184,0.16)",
    gridMinor: "rgba(148,163,184,0.07)",
    text: "#93a1bd",
    textDim: "#6f7d9c",
    laneOdd: "rgba(255,255,255,0.018)",
    connector: "rgba(148,163,184,0.20)",
    pending: "rgba(148,163,184,0.6)",
  };

  const canvas = document.getElementById("timeline");
  const ctx = canvas.getContext("2d");
  const controls = document.querySelector(".controls");

  // ------------------------------------------------------------------ config

  function readConfig() {
    const val = (id) => document.getElementById(id).value;
    return {
      seed: parseInt(val("seed"), 10) || 1,
      intervalMs: parseFloat(val("intervalMs")),
      pattern: val("pattern"),
      restMs: parseFloat(val("restMs")),
      jitterMs: parseFloat(val("jitterMs")),
      delayModel: val("delayModel"),
      burstMeanIntervalMs: parseFloat(val("burstMeanIntervalMs")),
      burstMeanDurationMs: parseFloat(val("burstMeanDurationMs")),
      fixedBufferMs: parseFloat(val("fixedBufferMs")),
      adaptivePercentile: parseFloat(val("adaptivePercentile")) / 100,
      adaptiveMarginPct: parseFloat(val("adaptiveMarginPct")),
      adaptiveMarginMs: parseFloat(val("adaptiveMarginMs")),
      reconcileStrategy: val("reconcileStrategy"),
      slewMsPerSec: parseFloat(val("slewMsPerSec")),
    };
  }

  let sim = new Sim.Simulator(readConfig());
  let running = true;
  let speed = 1;
  let viewWindowMs = WINDOW_MS;
  let mousePos = null; // canvas-relative coords for the hover inspector
  let lastFrameWall = performance.now();
  let lastStatsWall = 0;
  let lastSeedApplied = sim.cfg.seed;

  // -------------------------------------------------------------- controls UI

  function syncLabels() {
    document.getElementById("outInterval").textContent = sim.cfg.intervalMs;
    document.getElementById("outJitter").textContent = sim.cfg.jitterMs;
    document.getElementById("outBurstInterval").textContent =
      sim.cfg.burstMeanIntervalMs;
    document.getElementById("outBurstDuration").textContent =
      sim.cfg.burstMeanDurationMs;
    document.getElementById("outFixed").textContent = sim.cfg.fixedBufferMs;
    document.getElementById("fix-bufferLabel").textContent =
      sim.cfg.fixedBufferMs + " ms";
    document.getElementById("outPercentile").textContent =
      (sim.cfg.adaptivePercentile * 100).toFixed(1);
    document.getElementById("outMarginPct").textContent =
      sim.cfg.adaptiveMarginPct;
    document.getElementById("outMarginMs").textContent =
      sim.cfg.adaptiveMarginMs;
    document.getElementById("outSlew").textContent = sim.cfg.slewMsPerSec;
    document.getElementById("outRest").textContent = sim.cfg.restMs;
    document.getElementById("outSpeed").textContent = speed;
    document.getElementById("outViewSpan").textContent =
      (viewWindowMs / 1000).toFixed(1);
    controls.classList.toggle(
      "hide-burst",
      sim.cfg.delayModel !== "wifi"
    );
    controls.classList.toggle("hide-rest", sim.cfg.pattern !== "phrases");
    controls.classList.toggle(
      "hide-slew",
      sim.cfg.reconcileStrategy === "resync"
    );
  }

  function applyLiveConfig() {
    const cfg = readConfig();
    sim.setConfig(cfg);
    syncLabels();
  }

  // Seed changes apply on restart, so keep the UI honest about that.
  document.getElementById("seed").addEventListener("change", () => {
    const hint = document.getElementById("seed").parentElement.querySelector("small");
    const value = parseInt(document.getElementById("seed").value, 10) || 1;
    hint.textContent =
      value === lastSeedApplied ? "Applies on restart" : "Press Restart to apply";
  });

  for (const id of [
    "intervalMs",
    "pattern",
    "restMs",
    "jitterMs",
    "delayModel",
    "burstMeanIntervalMs",
    "burstMeanDurationMs",
    "fixedBufferMs",
    "adaptivePercentile",
    "adaptiveMarginPct",
    "adaptiveMarginMs",
    "reconcileStrategy",
    "slewMsPerSec",
  ]) {
    const el = document.getElementById(id);
    el.addEventListener("input", applyLiveConfig);
    el.addEventListener("change", applyLiveConfig);
  }

  document.getElementById("speed").addEventListener("input", (e) => {
    speed = parseFloat(e.target.value);
    syncLabels();
  });

  document.getElementById("viewSpanSec").addEventListener("input", (e) => {
    viewWindowMs = parseFloat(e.target.value) * 1000;
    syncLabels();
  });

  canvas.addEventListener("mousemove", (e) => {
    const rect = canvas.getBoundingClientRect();
    mousePos = { x: e.clientX - rect.left, y: e.clientY - rect.top };
  });
  canvas.addEventListener("mouseleave", () => {
    mousePos = null;
  });

  document.getElementById("btnPause").addEventListener("click", (e) => {
    running = !running;
    e.target.textContent = running ? "Pause" : "Resume";
    lastFrameWall = performance.now();
  });

  function restart() {
    const cfg = readConfig();
    sim = new Sim.Simulator(cfg);
    lastSeedApplied = cfg.seed;
    sim.advanceTo(6000); // pre-warm so the timeline is not empty
    syncLabels();
    const hint = document.getElementById("seed").parentElement.querySelector("small");
    hint.textContent = "Applies on restart";
    updateStats();
  }

  document.getElementById("btnRestart").addEventListener("click", restart);

  document.getElementById("btnFastForward").addEventListener("click", () => {
    sim.advanceTo(sim.now + 30000);
    updateStats();
  });

  // ------------------------------------------------------------------ stats

  function fmt(v, digits) {
    if (!isFinite(v)) return "–";
    return v.toFixed(digits === undefined ? 1 : digits);
  }

  function setStats(prefix, m) {
    const set = (suffix, text) => {
      const el = document.getElementById(prefix + "-" + suffix);
      if (el) el.textContent = text;
    };
    set("rhythmStd", fmt(m.rhythmStdMs));
    set("rhythmP95", fmt(m.rhythmP95AbsMs));
    set("rhythmMax", fmt(m.rhythmMaxAbsMs, 0));
    set("latMean", fmt(m.latencyMeanMs, 0));
    set("latMax", fmt(m.latencyMaxMs, 0));
    set("latStd", fmt(m.latencyStdMs));
    set("bufferNow", m.name === "immediate" ? "–" : fmt(m.bufferMs, 0) + " ms");
    set(
      "resizes",
      m.name === "adaptive" ? m.resizes + " / " + m.resyncs : "–"
    );
    const latePct = m.played ? (100 * m.lateCount) / m.played : 0;
    set(
      "late",
      m.lateCount === 0
        ? "0"
        : m.lateCount +
            " (" +
            fmt(latePct, 1) +
            "%, max " +
            fmt(m.maxLateMs, 0) +
            " ms late)"
    );
  }

  function updateStats() {
    setStats("imm", Sim.computeMetrics(sim.immediate));
    setStats("fix", Sim.computeMetrics(sim.fixed));
    setStats("adp", Sim.computeMetrics(sim.adaptive));

    const net = sim.networkStats();
    document.getElementById("netSummary").textContent =
      net.count +
      " events, mean delay " +
      fmt(net.meanDelayMs) +
      " ms, p95 " +
      fmt(net.p95DelayMs) +
      " ms, max " +
      fmt(net.maxDelayMs) +
      " ms" +
      (sim.cfg.delayModel === "wifi" ? " (stalls included)" : "");
  }

  // ----------------------------------------------------------------- drawing

  function firstIndexAtOrAfter(events, t) {
    let lo = 0;
    let hi = events.length;
    while (lo < hi) {
      const mid = (lo + hi) >> 1;
      if (events[mid].sendTime < t) lo = mid + 1;
      else hi = mid;
    }
    return lo;
  }

  function delayColor(delay, jitterMs) {
    const denom = Math.max(10, jitterMs * 2);
    const t = Math.max(0, Math.min(1, delay / denom));
    const hue = 140 - 140 * t; // green -> yellow -> red
    return "hsl(" + hue.toFixed(0) + " 75% 60%)";
  }

  function collectPlayState(receiver, windowStart) {
    const playedById = new Map();
    const played = receiver.played;
    for (let i = played.length - 1; i >= 0; i--) {
      if (played[i].playTime < windowStart - LOOKBACK_MS) break;
      playedById.set(played[i].ev.id, played[i]);
    }
    const pendingById = new Map();
    for (const item of receiver.pending) {
      const pt = receiver._playTime(item);
      if (pt >= windowStart - LOOKBACK_MS) pendingById.set(item.ev.id, pt);
    }
    return { playedById, pendingById };
  }

  function resizeCanvas(cssW) {
    const dpr = window.devicePixelRatio || 1;
    const cssH = TOP + LANES.length * LANE_H + BOTTOM;
    const wantW = Math.max(320, Math.round(cssW * dpr));
    const wantH = Math.round(cssH * dpr);
    if (canvas.width !== wantW || canvas.height !== wantH) {
      canvas.width = wantW;
      canvas.height = wantH;
    }
    canvas.style.height = cssH + "px";
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    return { cssW, cssH };
  }

  function drawLaneBackground(cssW, cssH) {
    ctx.clearRect(0, 0, cssW, cssH);
    LANES.forEach((lane, i) => {
      const y = TOP + i * LANE_H;
      if (i % 2 === 1) {
        ctx.fillStyle = COLORS.laneOdd;
        ctx.fillRect(LEFT, y, cssW - LEFT - RIGHT, LANE_H);
      }
      ctx.strokeStyle = "rgba(148,163,184,0.10)";
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(LEFT, y + LANE_H + 0.5);
      ctx.lineTo(cssW - RIGHT, y + LANE_H + 0.5);
      ctx.stroke();

      ctx.fillStyle = COLORS.text;
      ctx.font = "11px system-ui, -apple-system, sans-serif";
      ctx.textAlign = "right";
      ctx.textBaseline = "middle";
      ctx.fillText(lane.label(), LEFT - 18, y + LANE_H / 2);

      // lane accent dot
      const dotColor =
        lane.key === "send"
          ? COLORS.send
          : lane.key === "arrive"
          ? "#94a3b8"
          : COLORS[lane.key];
      ctx.fillStyle = dotColor;
      ctx.beginPath();
      ctx.arc(10, y + LANE_H / 2, 3, 0, Math.PI * 2);
      ctx.fill();
    });

    ctx.strokeStyle = "rgba(148,163,184,0.22)";
    ctx.beginPath();
    ctx.moveTo(LEFT + 0.5, TOP);
    ctx.lineTo(LEFT + 0.5, TOP + LANES.length * LANE_H);
    ctx.stroke();
  }

  function drawTimeGrid(cssW, viewStart, viewEnd, now, x) {
    const plotTop = TOP;
    const plotBottom = TOP + LANES.length * LANE_H;

    // minor grid every 250 ms
    const minorStart = Math.ceil(viewStart / 250) * 250;
    ctx.strokeStyle = COLORS.gridMinor;
    ctx.lineWidth = 1;
    for (let t = minorStart; t <= viewEnd; t += 250) {
      const gx = Math.round(x(t)) + 0.5;
      ctx.beginPath();
      ctx.moveTo(gx, plotTop);
      ctx.lineTo(gx, plotBottom);
      ctx.stroke();
    }

    // major grid every 1000 ms with label relative to "now"
    const majorStart = Math.ceil(viewStart / 1000) * 1000;
    ctx.strokeStyle = COLORS.gridMajor;
    ctx.fillStyle = COLORS.textDim;
    ctx.font = "10.5px ui-monospace, SFMono-Regular, Menlo, monospace";
    ctx.textAlign = "center";
    ctx.textBaseline = "top";
    for (let t = majorStart; t <= viewEnd; t += 1000) {
      const gx = Math.round(x(t)) + 0.5;
      ctx.beginPath();
      ctx.moveTo(gx, plotTop);
      ctx.lineTo(gx, plotBottom);
      ctx.stroke();
      ctx.fillText(((t - now) / 1000).toFixed(1) + "s", gx, plotBottom + 7);
    }

    // "now" marker
    ctx.strokeStyle = "rgba(230,235,245,0.45)";
    ctx.beginPath();
    ctx.moveTo(Math.round(x(now)) + 0.5, plotTop);
    ctx.lineTo(Math.round(x(now)) + 0.5, plotBottom);
    ctx.stroke();
  }

  function tick(cx, cy, color, status) {
    // status: "past" | "pending" | "late"
    const h = status === "pending" ? TICK_H - 6 : TICK_H;
    if (status === "pending") {
      ctx.strokeStyle = COLORS.pending;
      ctx.lineWidth = 1.2;
      ctx.strokeRect(cx - 1.5, cy - h / 2, 3, h);
      return;
    }
    ctx.fillStyle = color;
    ctx.fillRect(cx - 1.5, cy - h / 2, 3.2, h);
    if (status === "late") {
      ctx.strokeStyle = COLORS.late;
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.arc(cx, cy, 6.5, 0, Math.PI * 2);
      ctx.stroke();
      ctx.fillStyle = COLORS.late;
      ctx.beginPath();
      ctx.moveTo(cx, cy - 10);
      ctx.lineTo(cx + 4, cy - 16);
      ctx.lineTo(cx - 4, cy - 16);
      ctx.closePath();
      ctx.fill();
    }
  }

  function drawTimeline() {
    const rect = canvas.getBoundingClientRect();
    const cssW = Math.max(360, rect.width);
    const { cssH } = resizeCanvas(cssW);

    const plotW = cssW - LEFT - RIGHT;
    const now = sim.now;
    const viewStart = now - viewWindowMs;
    const viewEnd = now + LEAD_MS;
    const viewSpan = viewEnd - viewStart;
    const x = (t) => LEFT + ((t - viewStart) / viewSpan) * plotW;
    const laneY = (i) => TOP + i * LANE_H + LANE_H / 2;

    drawLaneBackground(cssW, cssH);
    drawTimeGrid(cssW, viewStart, viewEnd, now, x);

    // Clip the lane area so ticks/lines do not paint over labels or borders.
    ctx.save();
    ctx.beginPath();
    ctx.rect(LEFT, TOP, plotW, LANES.length * LANE_H);
    ctx.clip();

    const ySend = laneY(0);
    const yArrive = laneY(1);
    const yPlay = { imm: laneY(2), fix: laneY(3), adp: laneY(4) };

    const playStates = {
      imm: collectPlayState(sim.immediate, viewStart),
      fix: collectPlayState(sim.fixed, viewStart),
      adp: collectPlayState(sim.adaptive, viewStart),
    };

    const startIdx = firstIndexAtOrAfter(sim.events, viewStart - LOOKBACK_MS);
    const visible = [];
    for (let i = startIdx; i < sim.events.length; i++) {
      const ev = sim.events[i];
      if (ev.sendTime > now) break;
      visible.push(ev);
    }

    // Precompute where each event shows up in every lane.
    const evStates = visible.map((ev) => {
      const xs = x(ev.sendTime);
      const arrived = ev.arrival <= now;
      const xa = x(ev.arrival);
      const stages = [{ x: xs, y: ySend, kind: "send" }];
      if (arrived) stages.push({ x: xa, y: yArrive, kind: "arrive" });
      const play = {};
      for (const kind of ["imm", "fix", "adp"]) {
        const st = playStates[kind];
        const p = st.playedById.get(ev.id);
        const pendingAt = st.pendingById.get(ev.id);
        const playAt = p ? p.playTime : pendingAt;
        play[kind] = { p, pendingAt, playAt };
        if (playAt !== undefined && playAt <= viewEnd) {
          stages.push({ x: x(playAt), y: yPlay[kind], kind: kind });
        }
      }
      return { ev, xs, xa, arrived, stages, play };
    });

    // Connectors first (behind ticks): send -> arrive is the network travel,
    // arrive -> play is the queue wait. Strong enough to read the lifecycle.
    const dense = visible.length > 150;
    const travelAlpha = dense ? 0.22 : 0.55;
    const playAlpha = dense ? 0.12 : 0.35;
    for (const s of evStates) {
      const ev = s.ev;
      ctx.lineWidth = 1.2;
      if (s.arrived) {
        ctx.globalAlpha = travelAlpha;
        ctx.strokeStyle = delayColor(ev.networkDelay, sim.cfg.jitterMs);
        ctx.beginPath();
        ctx.moveTo(s.xs, ySend);
        ctx.lineTo(s.xa, yArrive);
        ctx.stroke();
      }
      ctx.lineWidth = 1;
      for (const kind of ["imm", "fix", "adp"]) {
        const playAt = s.play[kind].playAt;
        if (playAt === undefined || playAt > viewEnd) continue;
        ctx.globalAlpha = playAlpha;
        ctx.strokeStyle = COLORS[kind];
        ctx.beginPath();
        if (s.arrived) {
          ctx.moveTo(s.xa, yArrive);
        } else {
          ctx.moveTo(s.xs, ySend);
        }
        ctx.lineTo(x(playAt), yPlay[kind]);
        ctx.stroke();
      }
    }
    ctx.globalAlpha = 1;

    // Ticks.
    for (const s of evStates) {
      const ev = s.ev;
      const color = delayColor(ev.networkDelay, sim.cfg.jitterMs);
      if (ev.sendTime >= viewStart) tick(s.xs, ySend, COLORS.send, "past");

      if (s.arrived && ev.arrival >= viewStart) {
        tick(s.xa, yArrive, color, "past");
      }

      for (const kind of ["imm", "fix", "adp"]) {
        const info = s.play[kind];
        if (info.p) {
          if (info.p.playTime < viewStart) continue;
          tick(
            x(info.p.playTime),
            yPlay[kind],
            info.p.late ? COLORS.late : COLORS[kind],
            info.p.late ? "late" : "past"
          );
        } else if (info.pendingAt !== undefined) {
          if (info.pendingAt < viewStart || info.pendingAt > viewEnd) continue;
          tick(x(info.pendingAt), yPlay[kind], COLORS[kind], "pending");
        }
      }
    }

    // Hover inspector: highlight the nearest event's ticks and show its times.
    let hovered = null;
    if (
      mousePos &&
      mousePos.x >= LEFT &&
      mousePos.x <= cssW - RIGHT &&
      mousePos.y >= TOP &&
      mousePos.y <= TOP + LANES.length * LANE_H
    ) {
      let bestDist = 22;
      for (const s of evStates) {
        for (const st of s.stages) {
          const d = Math.abs(st.x - mousePos.x);
          if (d < bestDist) {
            bestDist = d;
            hovered = s;
          }
        }
      }
    }
    if (hovered) {
      ctx.strokeStyle = "rgba(230,235,245,0.85)";
      ctx.lineWidth = 1.2;
      for (const st of hovered.stages) {
        ctx.beginPath();
        ctx.arc(st.x, st.y, 6, 0, Math.PI * 2);
        ctx.stroke();
      }
    }

    ctx.restore();

    if (hovered) {
      drawHoverCard(hovered, cssW);
    }
  }

  function drawHoverCard(state, cssW) {
    const ev = state.ev;
    const lines = [
      "event #" + ev.id + "  sent " + (ev.sendTime / 1000).toFixed(2) + " s",
      state.arrived
        ? "arrive: +" + ev.networkDelay.toFixed(1) + " ms (travel)"
        : "arrive: in flight",
    ];
    for (const kind of ["imm", "fix", "adp"]) {
      const label = kind === "imm" ? "immediate" : kind;
      const info = state.play[kind];
      if (info.p) {
        const latency = info.p.playTime - ev.sendTime;
        lines.push(
          "play " + label + ": +" + latency.toFixed(1) + " ms" +
            (info.p.late ? "  LATE" : "")
        );
      } else if (info.pendingAt !== undefined) {
        const latency = info.pendingAt - ev.sendTime;
        lines.push("play " + label + ": +" + latency.toFixed(1) + " ms (queued)");
      }
    }

    const lineH = 15;
    const pad = 8;
    const boxW = 260;
    const boxH = pad * 2 + lines.length * lineH;
    const bx = Math.max(LEFT, cssW - RIGHT - boxW - 4);
    const by = TOP + 4;
    ctx.fillStyle = "rgba(11,16,32,0.94)";
    ctx.strokeStyle = "rgba(148,163,184,0.45)";
    ctx.lineWidth = 1;
    ctx.beginPath();
    if (ctx.roundRect) ctx.roundRect(bx, by, boxW, boxH, 6);
    else ctx.rect(bx, by, boxW, boxH);
    ctx.fill();
    ctx.stroke();

    ctx.font = "11px ui-monospace, SFMono-Regular, Menlo, monospace";
    ctx.textAlign = "left";
    ctx.textBaseline = "middle";
    lines.forEach((line, i) => {
      ctx.fillStyle = i === 0 ? COLORS.text : "#cbd5e1";
      ctx.fillText(line, bx + pad, by + pad + lineH * i + lineH / 2);
    });
  }

  // -------------------------------------------------------------------- loop

  function frame(wall) {
    const dt = Math.min(0.1, (wall - lastFrameWall) / 1000);
    lastFrameWall = wall;

    if (running) {
      sim.advanceTo(sim.now + dt * 1000 * speed);
    }
    drawTimeline();

    if (wall - lastStatsWall > 180) {
      updateStats();
      lastStatsWall = wall;
    }
    requestAnimationFrame(frame);
  }

  // initialize
  syncLabels();
  sim.advanceTo(6000);
  updateStats();
  requestAnimationFrame(frame);
})();

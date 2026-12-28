#!/usr/bin/env node
/*
 * Headless sanity check for simulator.js: runs a trace and prints the metrics
 * for the three receivers, so the algorithms can be tested without a browser.
 *
 *   node check_sim.js                          # default WiFi-like trace, 120 s
 *   node check_sim.js 60 uniform 40            # seconds, model, jitterMs
 *   node check_sim.js 60 wifi 60 1000 continuous # ... fixed buffer, pattern
 */
"use strict";
const Sim = require("./simulator.js");

const seconds = parseFloat(process.argv[2] || "120");
const delayModel = process.argv[3] || "wifi";
const jitterMs = process.argv[4] ? parseFloat(process.argv[4]) : undefined;
const fixedBufferMs = process.argv[5] ? parseFloat(process.argv[5]) : undefined;
const pattern = process.argv[6] || undefined;

const sim = new Sim.Simulator({ delayModel, jitterMs, fixedBufferMs, pattern });
sim.advanceTo(seconds * 1000);

const net = sim.networkStats();
console.log(
  `Trace: ${seconds}s, model=${delayModel}, pattern=${sim.cfg.pattern}, ` +
    `jitter=${sim.cfg.jitterMs}ms, interval=${sim.cfg.intervalMs}ms`
);
console.log(
  `Network: ${net.count} events, mean delay ${net.meanDelayMs.toFixed(1)}ms, ` +
    `p95 ${net.p95DelayMs.toFixed(1)}ms, max ${net.maxDelayMs.toFixed(1)}ms`
);
console.log("");

const rows = ["immediate", "fixed", "adaptive"].map((kind) =>
  Sim.computeMetrics(sim.receiver(kind))
);

const header = [
  "receiver",
  "buf ms",
  "late",
  "late %",
  "lat mean",
  "lat max",
  "lat std",
  "rhythm std",
  "rhythm p95",
  "rhythm max",
  "resizes",
];
const body = rows.map((m) => [
  m.name,
  m.bufferMs.toFixed(0),
  String(m.lateCount),
  ((100 * m.lateCount) / Math.max(1, m.played)).toFixed(2),
  m.latencyMeanMs.toFixed(1),
  m.latencyMaxMs.toFixed(1),
  m.latencyStdMs.toFixed(1),
  m.rhythmStdMs.toFixed(1),
  m.rhythmP95AbsMs.toFixed(1),
  m.rhythmMaxAbsMs.toFixed(1),
  m.resizes ? `${m.resizes}/${m.resyncs}` : "-",
]);
const widths = header.map((h, i) =>
  Math.max(h.length, ...body.map((r) => r[i].length))
);
const fmt = (r) => r.map((c, i) => c.padEnd(widths[i])).join("  ");
console.log(fmt(header));
console.log(widths.map((w) => "-".repeat(w)).join("  "));
for (const r of body) console.log(fmt(r));

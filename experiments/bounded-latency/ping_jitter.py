#!/usr/bin/env python3
"""
Estimate network jitter from ICMP ping (or an already captured ping log) and
translate it into playout-buffer hints for the bounded-latency experiment.

Usage:
  ./ping_jitter.py 192.168.1.50
  sudo ./ping_jitter.py --interval 0.125 --count 480 192.168.1.50
  ./ping_jitter.py --file ping.log

`ping` measures round-trip time (RTT), so its variation contains both
directions. On WiFi one direction (usually AP -> client, or client -> AP during
power save) often dominates; the "one-way /2" column assumes symmetry and the
"worst-case" column assumes all the variation is in one direction.
"""

import argparse
import math
import re
import statistics
import subprocess
import sys

TIME_RE = re.compile(r"icmp_seq=(\d+).*?time=([\d.]+)\s*ms")
TS_RE = re.compile(r"^\[(\d+\.\d+)\]")


def parse_ping(lines):
    """Return (samples, received, lost, duration_s).

    samples: list of (t, rtt_ms) where t is the ping -D timestamp if present,
    otherwise the sample index (caller substitutes interval).
    """
    times = []
    seqs = set()
    stamps = []
    for line in lines:
        m = TIME_RE.search(line)
        if not m:
            continue
        seq = int(m.group(1))
        rtt = float(m.group(2))
        ts = TS_RE.search(line)
        times.append(rtt)
        seqs.add(seq)
        stamps.append(float(ts.group(1)) if ts else None)

    if not times:
        return [], 0, 0, 0.0

    # Use timestamps for durations and durations of spike runs when available;
    # fall back to interval-based times.
    if all(s is not None for s in stamps):
        # ping -D timestamps are wall-clock seconds
        t0 = stamps[0]
        samples = [(s - t0, r) for s, r in zip(stamps, times)]
        duration = samples[-1][0]
    else:
        samples = [(float(i), r) for i, r in enumerate(times)]
        duration = None

    received = len(times)
    lost = max(0, (max(seqs) - min(seqs) + 1) - received) if seqs else 0
    return samples, received, lost, duration


def percentile(sorted_vals, p):
    if not sorted_vals:
        return 0.0
    idx = min(len(sorted_vals) - 1, max(0, math.ceil(p * len(sorted_vals)) - 1))
    return sorted_vals[idx]


def ceil_to(v, step):
    return math.ceil(v / step) * step


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("host", nargs="?", help="host to ping")
    parser.add_argument("--file", help="parse an existing `ping -D` log instead")
    parser.add_argument("--count", type=int, default=200, help="packets to send (default 200)")
    parser.add_argument("--interval", type=float, default=0.2,
                        help="seconds between pings; <0.2 needs root/sudo (default 0.2)")
    parser.add_argument("--spike-ms", type=float, default=50.0,
                        help="excess RTT above minimum counted as a spike (default 50)")
    parser.add_argument("--margin-ms", type=float, default=10.0,
                        help="buffer safety margin (default 10)")
    args = parser.parse_args()

    if args.file:
        with open(args.file) as f:
            lines = f.readlines()
        interval = args.interval
    elif args.host:
        cmd = ["ping", "-D", "-n", "-c", str(args.count), "-i", str(args.interval),
               "-W", "1", args.host]
        print("running: " + " ".join(cmd), file=sys.stderr)
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0 and not TIME_RE.search(proc.stdout):
            sys.stderr.write(proc.stderr)
            if "minimal interval" in proc.stderr or "Operation not permitted" in proc.stderr:
                print("hint: intervals below 0.2 s need sudo (or use `-i 0.2`)", file=sys.stderr)
            sys.exit(proc.returncode or 1)
        lines = proc.stdout.splitlines()
        interval = args.interval
    else:
        parser.error("provide a host or --file")

    samples, received, lost, duration = parse_ping(lines)
    if not samples:
        print("no ping replies parsed", file=sys.stderr)
        sys.exit(1)

    if duration is None:
        duration = (len(samples) - 1) * interval
        samples = [(i * interval, r) for i, (_, r) in enumerate(samples)]

    rtts = [r for _, r in samples]
    rtts_sorted = sorted(rtts)
    rmin = rtts_sorted[0]
    rmax = rtts_sorted[-1]
    rmean = statistics.fmean(rtts)
    rmed = statistics.median(rtts)
    rstd = statistics.pstdev(rtts) if len(rtts) > 1 else 0.0

    excess = [r - rmin for r in rtts]
    excess_sorted = sorted(excess)
    total = received + lost
    loss_pct = (lost / total * 100.0) if total else 0.0

    print(f"samples: {len(samples)} over {duration:.1f} s, "
          f"lost {lost} ({loss_pct:.1f}%)")
    print(f"RTT min/median/mean/max: {rmin:.1f} / {rmed:.1f} / {rmean:.1f} / "
          f"{rmax:.1f} ms   (std {rstd:.1f} ms, spread {rmax - rmin:.1f} ms)")
    print("")
    print("excess RTT over minimum (ms):")
    row = []
    for name, p in [("p50", 0.50), ("p90", 0.90), ("p95", 0.95),
                    ("p99", 0.99), ("p99.9", 0.999)]:
        row.append(f"{name} {percentile(excess_sorted, p):.1f}")
    row.append(f"max {rmax - rmin:.1f}")
    print("  " + "   ".join(row))

    # Spikes and stalls: runs of consecutive samples above the spike threshold.
    spike = args.spike_ms
    runs = []
    current = 0
    current_start = None
    for (t, _), ex in zip(samples, excess):
        if ex > spike:
            if current == 0:
                current_start = t
            current += 1
        elif current:
            runs.append((current_start, t - current_start, current))
            current = 0
    if current:
        runs.append((current_start, samples[-1][0] - current_start + interval,
                     current))
    spike_count = sum(1 for ex in excess if ex > spike)
    longest = max((d for _, d, _ in runs), default=0.0)
    print(f"spikes > {spike:g} ms above min: {spike_count} samples, "
          f"{len(runs)} runs, longest run {longest:.1f} s")

    print("")
    print("suggested playout buffer, buffer = percentile(excess) + margin")
    print(f"                               one-way (/2)   worst-case (full RTT)")
    for name, p in [("p95", 0.95), ("p99", 0.99), ("p99.9", 0.999), ("max", 1.0)]:
        ex = percentile(excess_sorted, p)
        one = ceil_to(ex / 2 + args.margin_ms, 10)
        full = ceil_to(ex + args.margin_ms, 10)
        print(f"  {name:<5}                       {one:>8.0f} ms    {full:>12.0f} ms")
    print("")
    print("notes:")
    print("  - ping is round-trip and usually deprioritised; it shows order of")
    print("    magnitude and tail spikes, not exact one-way RTP-MIDI delay.")
    print("  - best measured from the rtpmidid host toward the actual peer, while")
    print("    MIDI traffic is flowing. If the peer ignores ICMP, ping the AP or")
    print("    another host on the same WiFi as a proxy.")
    print("  - WiFi power-save / retries often show as periodic spikes ~100 ms or")
    print("    ~1 s apart; those are the stalls the simulator's WiFi model mimics.")
    print("  - exact numbers come from capturing the RTP-MIDI flow itself and")
    print("    comparing arrival time with the RTP timestamp (next step).")


if __name__ == "__main__":
    main()

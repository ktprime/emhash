#!/usr/bin/env python3
"""Compare Google Benchmark JSON results with noise-aware statistics.

The nightly job runs the benchmark three times. Per-benchmark median times are
compared against the previous artifact's medians; a single slow run therefore
cannot by itself produce a warning. This script is intentionally dependency-free
so it runs on the stock ubuntu-latest image.

Usage:
    python3 scripts/compare_benchmark.py BASELINE.json CURRENT.json \
        [--threshold 1.20] [--min-ratio 0.05] [--output summary.md]

`--min-ratio` suppresses warnings for absolute deltas below 5%: small benchmarks
have large relative jitter even when their median ratio moves.
"""
import argparse
import json
import statistics
import sys
from pathlib import Path


def load_medians(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    groups = {}
    for row in data.get("benchmarks", []):
        if row.get("run_type", "iteration") != "iteration":
            continue
        name = row.get("name")
        # Aggregate/report rows are not individual measurements.
        if not name or row.get("aggregate_name"):
            continue
        groups.setdefault(name, []).append(row)
    medians = {}
    for name, rows in groups.items():
        times = [float(r["real_time"]) for r in rows if r.get("real_time", 0) > 0]
        if not times:
            continue
        unit = rows[0].get("time_unit", "ns")
        medians[name] = {
            "time": statistics.median(times),
            "unit": unit,
            "runs": len(times),
        }
    return medians


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("baseline")
    ap.add_argument("current")
    ap.add_argument("--threshold", type=float, default=1.20)
    ap.add_argument("--min-ratio", type=float, default=0.05,
                    help="minimum absolute relative change before warning")
    ap.add_argument("--output")
    args = ap.parse_args()

    baseline = load_medians(args.baseline)
    current = load_medians(args.current)
    regressions, improvements, added = [], [], []
    lines = [
        "### Benchmark comparison",
        "",
        f"Median of repeated iteration rows; regression threshold "
        f"**{args.threshold:.2f}x** and minimum absolute change "
        f"**{args.min_ratio:.0%}**.",
        "",
        "| Benchmark | Baseline | Current | Ratio | Runs (base/cur) |",
        "|---|---:|---:|---:|---:|",
    ]

    for name in sorted(current):
        cur = current[name]
        if name not in baseline:
            added.append(name)
            continue
        base = baseline[name]
        ratio = cur["time"] / base["time"]
        delta = abs(ratio - 1.0)
        if delta < args.min_ratio:
            continue
        row = (f"| `{name}` | {base['time']:.0f} {base['unit']} | "
               f"{cur['time']:.0f} {cur['unit']} | {ratio:.2f}x | "
               f"{base['runs']}/{cur['runs']} |")
        if ratio >= args.threshold:
            regressions.append((name, ratio))
            lines.append(row)
        elif ratio <= 1.0 / args.threshold:
            improvements.append((name, ratio))

    if not regressions:
        lines.append("| — | — | — | — | — |")
    lines.extend(["", f"**Regressions:** {len(regressions)}; "
                      f"**improvements:** {len(improvements)}; "
                      f"**new benchmarks:** {len(added)}."])
    if added:
        lines.append("")
        lines.append("New: " + ", ".join(f"`{n}`" for n in added[:20]) +
                     (" …" if len(added) > 20 else ""))
    if regressions:
        lines.extend(["", "::warning:: benchmark regressions detected: " +
                      ", ".join(f"{n} ({r:.2f}x)" for n, r in regressions[:10])])

    text = "\n".join(lines) + "\n"
    print(text)
    if args.output:
        Path(args.output).write_text(text, encoding="utf-8")
    # Informational workflow: never fail the job on performance noise.
    return 0


if __name__ == "__main__":
    sys.exit(main())

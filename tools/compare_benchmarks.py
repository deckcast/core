#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares two sets of Google Benchmark JSON results and writes a Markdown table.

Each folder holds one JSON file for each benchmark executable, as written by
--benchmark_out=<file> --benchmark_out_format=json. The script matches the
benchmarks by name and compares the real time. A benchmark that is slower by
more than the threshold gets a GitHub Actions warning.

The script only reports. It always exits with status 0, because shared CI
computers are noisy and a person must decide if a slowdown is real.

Usage: compare_benchmarks.py BASE_DIR NEW_DIR [--threshold PERCENT] [--summary FILE]
With --summary, the table is also added to FILE (for example $GITHUB_STEP_SUMMARY).
"""

import argparse
import json
import pathlib


def load(folder):
    """Reads all JSON results in a folder. Gives a dict from benchmark name to real time in ns."""
    results = {}
    for path in sorted(pathlib.Path(folder).glob("*.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        scale = {"ns": 1.0, "us": 1e3, "ms": 1e6, "s": 1e9}
        for bench in data.get("benchmarks", []):
            if bench.get("run_type") == "aggregate" and bench.get("aggregate_name") != "median":
                continue
            name = bench.get("run_name", bench["name"])
            results[name] = bench["real_time"] * scale.get(bench.get("time_unit", "ns"), 1.0)
    return results


def format_ns(value):
    """Gives a time in ns as text with a suitable unit."""
    for unit, size in (("s", 1e9), ("ms", 1e6), ("us", 1e3)):
        if value >= size:
            return f"{value / size:.2f} {unit}"
    return f"{value:.1f} ns"


def main():
    """Compares the results and prints the table."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("base")
    parser.add_argument("new")
    parser.add_argument("--threshold", type=float, default=15.0)
    parser.add_argument("--summary", help="a file to add the table to")
    args = parser.parse_args()

    base = load(args.base)
    new = load(args.new)
    lines = ["| Benchmark | main | this change | Change |", "| --- | ---: | ---: | ---: |"]
    slower = []
    for name in sorted(new):
        if name not in base or base[name] <= 0:
            lines.append(f"| `{name}` | new | {format_ns(new[name])} | |")
            continue
        change = (new[name] - base[name]) / base[name] * 100.0
        mark = ""
        if change > args.threshold:
            mark = " :warning:"
            slower.append((name, change))
        elif change < -args.threshold:
            mark = " :rocket:"
        lines.append(f"| `{name}` | {format_ns(base[name])} | {format_ns(new[name])} | {change:+.1f}%{mark} |")
    for name in sorted(set(base) - set(new)):
        lines.append(f"| `{name}` | {format_ns(base[name])} | removed | |")

    table = "\n".join(lines) + "\n"
    print(table)
    if args.summary:
        with open(args.summary, "a", encoding="utf-8") as summary:
            summary.write(f"### Benchmarks (threshold {args.threshold:.0f}%)\n\n{table}\n")

    for name, change in slower:
        print(f"::warning title=Benchmark slower::{name} is {change:.1f}% slower than on main")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

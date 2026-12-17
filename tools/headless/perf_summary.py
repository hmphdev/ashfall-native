#!/usr/bin/env python3
"""Summarize compare_perf.sh logs. No Python dependencies on the benchmark device."""
import re
import sys
from pathlib import Path
from statistics import median


def number(pattern, log):
    match = re.search(pattern, log, re.MULTILINE)
    if not match:
        raise ValueError(f"missing measurement: {pattern}")
    return float(match.group(1))


def sample(directory):
    stream, world_map, frames = ((directory / f"{name}.log").read_text()
                                 for name in ("stream", "map", "frames"))
    if "ASH_STREAMTEST passed" not in stream:
        raise ValueError(f"{directory}: stream test did not finish")
    return {
        "First playable frame": number(r"surface to first completed playable frame: ([\d.]+) ms", stream),
        "Fast travel": number(r"^fast travel: playable after ([\d.]+) ms", stream),
        "Seed setup": number(r"^seed \d+: setup ([\d.]+) ms", world_map),
        "First map": number(r"^map first ([\d.]+) ms", world_map),
        "Map redraw": number(r"^map redraw ([\d.]+) ms", world_map),
        "Spawn frame": number(r"^spawn .*?([\d.]+) ms/frame", frames),
        "Fire frame": number(r"^fire .*?([\d.]+) ms/frame", frames),
    }


def main(root):
    runs = {tag: [sample(root / f"{tag}{i}") for i in (1, 2, 3)] for tag in ("before", "after")}
    print("Metric | Before (ms) | After (ms) | Time saved | Before samples | After samples")
    print("---|---:|---:|---:|---|---")
    for key in runs["before"][0]:
        a, b = ([r[key] for r in runs[tag]] for tag in ("before", "after"))
        m, n = median(a), median(b)
        print(f"{key} | {m:g} | {n:g} | {(1 - n / m):.1%} | {a} | {b}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(f"usage: {sys.argv[0]} comparison-dir")
    main(Path(sys.argv[1]))

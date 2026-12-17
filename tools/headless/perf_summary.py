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
    hashes = re.findall(r"^map (?:first|redraw) .*?hash ([0-9a-f]+)$", world_map, re.MULTILINE)
    if len(hashes) != 2 or hashes[0] != hashes[1]:
        raise ValueError(f"{directory}: inconsistent map on redraw")
    conditions = []
    for field in ("gpu", "gl", "surface msaa", "render"):
        match = re.search(rf"^{field}: (.*)$", stream, re.MULTILINE)
        if not match:
            raise ValueError(f"{directory}: missing {field}")
        conditions.append(match.group(1))
    return tuple(conditions), hashes[0], {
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
    conditions = {c for group in runs.values() for c, _, _ in group}
    if len(conditions) != 1:
        raise ValueError("GPU, GL version, samples, resolution or quality differed between runs")
    print(" / ".join(conditions.pop()))
    hashes = {h for group in runs.values() for _, h, _ in group}
    print("Map hash: " + ", ".join(sorted(hashes)) + (" (inspect differing map outputs)" if len(hashes) > 1 else ""))
    runs = {tag: [metrics for _, _, metrics in group] for tag, group in runs.items()}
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

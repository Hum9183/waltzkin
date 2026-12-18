"""Summarize one or more repeated runs of the same D3D12 profiler benchmark."""
import csv
import math
from pathlib import Path
from statistics import median
import sys


def read_run(path):
    with path.open(newline="") as file:
        rows = list(csv.DictReader(file))
    if len(rows) != 720:
        raise ValueError(f"{path}: expected 360 pairs")
    pairs = []
    for i in range(360):
        times = {}
        for j, row in enumerate(rows[2*i:2*i+2]):
            variant = "AB"[(i + j + i // 12) % 2]
            if (int(row["pair"]), int(row["order"]), row["variant"]) != (i, j, variant):
                raise ValueError(f"{path}: invalid order in pair {i}")
            scale = 1000 / int(row["hz"])
            bg = int(row["background_ticks"]) * scale
            opaque = int(row["opaque_ticks"]) * scale
            if min(bg, opaque) < 0 or bg + opaque <= 0:
                raise ValueError(f"{path}: invalid timestamp interval")
            times[variant] = bg + opaque
            times[variant + "_bg"] = bg
            times[variant + "_opaque"] = opaque
        times["delta"] = times["B"] - times["A"]
        pairs.append(times)
    return pairs


def summarize(paths):
    runs = [read_run(p) for p in paths]
    medians = [median(t["A"] for t in run) for run in runs]
    spread = max(medians) / min(medians)
    print("A medians (ms):", *(round(t, 4) for t in medians), "ratio", round(spread, 3))
    if len(runs) != 5 or spread > 1.1:
        print("Exploratory only: expected five runs and A max/min <= 1.10")
    print("interval     P50 ms    P95 ms    P99 ms")
    for key in ("A", "B", "delta", "B_bg", "B_opaque"):
        values = sorted(t[key] for run in runs for t in run)
        p95, p99 = (values[math.ceil(q * len(values)) - 1] for q in (.95, .99))
        print(f"{key:10s} {median(values):8.4f} {p95:9.4f} {p99:9.4f}")


if __name__ == "__main__":
    summarize([Path(p) for p in sys.argv[1:]] or [Path("build/gpu-benchmark.csv")])

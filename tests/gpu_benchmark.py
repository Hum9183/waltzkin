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
    modes = {row.get("mode", "settings") for row in rows}
    if len(modes) != 1:
        raise ValueError(f"{path}: mixed benchmark modes")
    mode = modes.pop()
    pairs = []
    for i in range(360):
        times = {"mode": mode}
        for j, row in enumerate(rows[2*i:2*i+2]):
            variant = "AB"[(i + j + i // 12) % 2]
            if (int(row["pair"]), int(row["order"]), row["variant"]) != (i, j, variant):
                raise ValueError(f"{path}: invalid order in pair {i}")
            scale = 1000 / int(row["hz"])
            bg = int(row["background_ticks"]) * scale
            opaque = int(row["opaque_ticks"]) * scale
            if min(bg, opaque) < 0 or bg + opaque <= 0:
                raise ValueError(f"{path}: invalid timestamp interval")
            if "probe_vs" in row:
                for counter in ("vertices", "vs", "ps"):
                    times[variant + "_" + counter] = int(row["probe_" + counter])
                depth_only = mode in ("index-depth", "cluster-depth") or (mode, variant) in (("depth", "B"), ("depth-solid", "A"))
                if depth_only and times[variant + "_ps"]:
                    raise ValueError(f"{path}: unexpected depth-only pixel shader invocations")
            if mode.startswith(("index", "cluster")):
                unique = int(row["unique_vertices"])
                if not 0 < unique <= times[variant + "_vertices"] or unique != int(rows[0]["unique_vertices"]):
                    raise ValueError(f"{path}: invalid unique vertex count")
                times["unique"] = unique
            times[variant] = bg + opaque
            times[variant + "_bg"] = bg
            times[variant + "_opaque"] = opaque
        if mode in ("ssr", "ssr-orbit"):
            times["targets"] = int(row["reflection_targets"])
            if not 0 < times["targets"] <= 960 * 540:
                raise ValueError(f"{path}: invalid SSR coverage")
        if mode == "cluster":
            times["error"] = (int(row["changed_pixels"]), int(row["max_channel_error"]))
        if "unique" in times and times["A_vertices"] != times["B_vertices"]:
            raise ValueError(f"{path}: index comparison changed the input corner count")
        times["delta"] = times["B"] - times["A"]
        times["opaque_delta"] = times["B_opaque"] - times["A_opaque"]
        pairs.append(times)
    return pairs


def summarize(paths):
    runs = [read_run(p) for p in paths]
    if len({run[0]["mode"] for run in runs}) != 1:
        raise ValueError("Use only runs of the same benchmark mode")
    print("Mode:", runs[0][0]["mode"])
    if "unique" in runs[0][0]:
        counts = {run[0]["unique"] for run in runs}
        if len(counts) != 1:
            raise ValueError("Different unique vertex counts")
        print("Unique vertices:", counts.pop())
    if "error" in runs[0][0]:
        print("BGRA8 (changed pixels, max channel error):", sorted({t["error"] for run in runs for t in run}))
    if "targets" in runs[0][0]:
        print("SSR initial target counts:", sorted({t["targets"] for run in runs for t in run}))
    for variant in "AB":
        probes = [(run[0][variant + "_vertices"], run[0][variant + "_vs"], run[0][variant + "_ps"])
                  for run in runs if variant + "_vs" in run[0]]
        if probes:
            print(variant, "untimed probes (vertices, VS, PS):", sorted(set(probes)))
    medians = [median(t["A"] for t in run) for run in runs]
    spread = max(medians) / min(medians)
    print("A medians (ms):", *(round(t, 4) for t in medians), "ratio", round(spread, 3))
    opaque = [median(t["A_opaque"] for t in run) for run in runs]
    opaque_spread = max(opaque) / min(opaque)
    print("A opaque medians (ms):", *(round(t, 4) for t in opaque), "ratio", round(opaque_spread, 3))
    if len(runs) != 5 or max(spread, opaque_spread) > 1.1:
        print("Exploratory only: expected five runs and A max/min <= 1.10")
    print("interval     P05 ms    P50 ms    P95 ms    P99 ms")
    for key in ("A", "B", "delta", "B_bg", "A_opaque", "B_opaque", "opaque_delta"):
        values = sorted(t[key] for run in runs for t in run)
        p05, p95, p99 = (values[math.ceil(q * len(values)) - 1] for q in (.05, .95, .99))
        if key == "delta" and "targets" in runs[0][0]:
            if len(runs) == 5 and max(spread, opaque_spread) <= 1.1:
                print("SSR budget for this run set:", "PASS" if median(values) <= .50 and p95 <= .75 else "FAIL")
            print("Pairs above 0.75 ms:", sum(v > .75 for v in values), "/", len(values))
        print(f"{key:12s} {p05:7.4f} {median(values):8.4f} {p95:9.4f} {p99:9.4f}")


if __name__ == "__main__":
    summarize([Path(p) for p in sys.argv[1:]] or [Path("build/gpu-benchmark.csv")])

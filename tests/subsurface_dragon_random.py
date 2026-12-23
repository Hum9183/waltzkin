"""Compare conditional exit variance and sensitivity to shared path cost."""
import argparse
from pathlib import Path
from statistics import mean, median, variance
from math import isfinite, sqrt


def summarize(points):
    between = variance(p[0] for p in points)
    print("points", len(points), "dark", sum(p[0] == 0 for p in points), "between", between)
    print("mode median_us mean_us fixed_score coarse_score wins_vs_128 mean_var tail_fraction mixed_score")
    costs = []
    for k in range(4):
        rows = [p[1][k] for p in points]
        times = [r[2] for r in rows]
        within = mean(r[0] for r in rows)
        score = mean(r[0]*r[2] for r in rows)
        coarse = mean(r[1]*r[2] for r in rows)
        wins = sum(r[0]*r[2] < p[1][1][0]*p[1][1][2] for p, r in zip(points, rows))
        costs.append((within+between, mean(times)))
        print(k, *(f"{x:.7g}" for x in (median(times), mean(times), score, coarse, wins, within,
              mean(r[5] for r in rows)/within, (within+between)*mean(times))))
    raw, _, _, corrected = costs
    if raw[0] > corrected[0]:
        print("Break-even shared cost (us)",
              (corrected[0]*corrected[1]-raw[0]*raw[1]) / (raw[0]-corrected[0]))
    # Retrospective diagnostic. The threshold was chosen after inspecting
    # these data, so this is not an independent validation of a selector.
    gated = [r[3 if depth < .5 else 0] for _, r, _, depth in points]
    print("posthoc fixed, mixed", mean(r[0]*r[2] for r in gated),
          (mean(r[0] for r in gated)+between)*mean(r[2] for r in gated))
    print("largest corrected scores (seed:index, depth, fraction)")
    scores = [(p[1][3][0]*p[1][3][2], p[2], p[3]) for p in points]
    total = sum(x[0] for x in scores)
    for value, key, depth in sorted(scores, reverse=True)[:5]:
        print(key, round(depth, 4), round(value/total, 4) if total else 0)


def main(path):
    points = {}
    batches = {}
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        fields = line.split()
        if not fields or fields[0] not in ("FLIGHT", "RISK", "BATCH"):
            continue
        tag, seed, index, *data = fields
        if tag == "BATCH":
            batches[seed] = list(map(int, [index, *data]))
            continue
        key = seed + ":" + index
        if tag == "FLIGHT":
            if key in points:
                raise ValueError(key)
            points[key] = float(data[5]), {}, key, float(data[4])
        else:
            mode = int(data[0])
            row = list(map(float, data[1:]))
            if (mode in points[key][1] or len(row) != 6 or not all(map(isfinite, row))
                    or row[0] < 0 or row[2] <= 0):
                raise ValueError(line)
            points[key][1][mode] = row
    expected = {f"{s}:{i}" for s in batches for i in range(1, 65)}
    if len(batches) != 8 or set(points) != expected or any(set(p[1]) != set(range(4)) for p in points.values()):
        raise ValueError("Missing results")
    for seed in sorted({k.split(":")[0] for k in points}):
        print(seed)
        summarize([v for k,v in points.items() if k.startswith(seed+":")])
    all_points = list(points.values())
    print("draws, hits, entered, invalid, accepted", *map(sum, zip(*batches.values())))
    summarize(all_points)
    print("changed by correction", sum(p[1][2][0] != p[1][3][0] for p in all_points))
    for mode in range(4):
        n = 768 if mode else 24576
        delta = mean(p[1][mode][3]-p[0] for p in all_points)
        se = sqrt(sum(p[1][mode][0] for p in all_points)/n)/len(all_points)
        print("mode, observed mean, integral, delta, conditional SE", mode,
              mean(p[1][mode][3] for p in all_points), mean(p[0] for p in all_points), delta, se)
    print("optical depth, count, mean conditional cost per mode, corrected wins vs raw")
    for lo, hi in [(0,.5), (.5,1), (1,2), (2,float("inf"))]:
        group = [p for p in all_points if lo <= p[3] < hi]
        if group:
            scores = [[r[k][0]*r[k][2] for k in range(4)] for _, r, _, _ in group]
            print(lo, hi, len(group), *map(mean, zip(*scores)), sum(s[3]<s[0] for s in scores))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    main(parser.parse_args().log)

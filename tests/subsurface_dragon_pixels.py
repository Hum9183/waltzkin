"""Summarize paired camera-pixel blocks, preserving the pixel as the unit."""
import argparse
from math import isfinite
from pathlib import Path
from random import Random
from statistics import mean, median, variance, stdev


def read(path, modes):
    data = {}
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        if not line.startswith("PIXEL "):
            continue
        _, x, y, block, mode, count, hits, us, value, var = line.split()
        key = int(mode), int(block)
        pixel = data.setdefault((int(x), int(y)), {})
        row = int(count), int(hits), float(us), float(value), float(var)
        if (key in pixel or not all(map(isfinite, row)) or not 0 <= row[1] <= row[0]
                or row[0] < 2 or row[2] <= 0 or row[4] < 0):
            raise ValueError(line)
        pixel[key] = row
    expected = {(k, b) for k in range(modes) for b in range(-1, 32)}
    if len(data) != (128 if modes == 5 else 64) or any(set(p) != expected for p in data.values()):
        raise ValueError("Expected 64 complete pixels")
    for p in data.values():
        if len({p[k, -1][:2] for k in range(modes)}) != 1 or p[0, -1][0] != 1024:
            raise ValueError("Mismatched camera path counts")
    return data


def summary(data, modes):
    print("mode mean_ms median_spp timed_mean timed_var fixed_mean fixed_var fixed_var_us")
    risks = []
    for k in range(modes):
        blocks = [[p[k, b] for b in range(32)] for p in data.values()]
        fixed = [p[k, -1] for p in data.values()]
        risks.append([variance(r[3] for r in rows) for rows in blocks])
        print(k, mean(r[2] for rows in blocks for r in rows)/1000,
              median(r[0] for rows in blocks for r in rows),
              mean(r[3] for rows in blocks for r in rows), mean(risks[k]),
              mean(r[3] for r in fixed), mean(r[4] for r in fixed),
              mean(r[4]*r[2]/r[0] for r in fixed))
        print("halves", *[mean(variance(r[3] for r in rows[i:i+16]) for rows in blocks)
                           for i in (0, 16)])
        print("largest", max(zip(risks[k], data)), max(risks[k])/sum(risks[k]))
    pairs_to_check = [(1, 0), (2, 0), (2, 1)]
    if modes == 5:
        pairs_to_check.extend([(3, 0), (4, 0), (4, 1), (4, 2), (4, 3)])
    for a, b in pairs_to_check:
        delta = [mean(p[a,i][3]-p[b,i][3] for i in range(32)) for p in data.values()]
        print("paired mean difference and SE", mean(delta), stdev(delta)/len(delta)**.5)
        pairs = list(zip(risks[a], risks[b]))
        rng = Random(71413)
        ratios = []
        for _ in range(10000):
            sample = rng.choices(pairs, k=len(pairs))
            ratios.append(sum(x for x, _ in sample)/sum(y for _, y in sample))
        ratios.sort()
        print(a, "vs", b, "wins ties ratio median_ratio pixel_bootstrap_95",
              sum(x < y for x, y in pairs), sum(x == y for x, y in pairs),
              sum(risks[a])/sum(risks[b]), median(x/y for x, y in pairs if y),
              ratios[250], ratios[9749])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--far", action="store_true")
    args = parser.parse_args()
    modes = 5 if args.far else 3
    combined = {}
    for log in args.logs:
        panel = read(log, modes)
        if combined.keys() & panel.keys():
            raise ValueError("Overlapping pixels")
        combined.update(panel)
    print("pixels", len(combined))
    summary(combined, modes)
    if args.far:
        for start in (0, 64):
            panel = list(combined.values())[start:start+64]
            print("panel", start//64+1, "timed variances",
                  *[mean(variance(p[k,b][3] for b in range(32)) for p in panel)
                    for k in range(modes)])

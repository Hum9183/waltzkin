"""Summarize the four fixed-view SSR runs written by ssr.cmd."""
import csv
from pathlib import Path
from statistics import mean

root = Path(__file__).resolve().parents[1] / "build"
groups = {}
for seed in range(4):
    with (root / f"ssr-{seed}.csv").open() as f:
        for row in csv.DictReader(f):
            key = int(row.pop("width")), int(row.pop("index"))
            groups.setdefault(key, []).append({k: float(v) for k, v in row.items()})

for width in (1, 2, 4):
    points = [v for (w, i), v in groups.items() if w == width]
    if not points or any(len(v) != 4 for v in points):
        raise ValueError("Incomplete capture")
    pixels = [{k: mean(r[k] for r in p) for k in p[0]} for p in points]

    def avg(k):
        return mean(r[k] for r in pixels)

    print(f"width {width}, points {len(points)}")
    for a, b in (("good", "hits"), ("good", "screenHits"), ("energy", "onlyLight"), ("steps", "rays")):
        print(f"{a}/{b}: {avg(a) / avg(b):.5f}")
    for k in ("sky", "color", "relit", "exact", "pt"):
        mae = [mean(abs(r[k] - r[t]) for r in pixels) for t in ("pt", "exact")]
        print(f"{k}: Y {avg(k):.4f}, MAE vs PT {mae[0]:.4f}, vs one hit {mae[1]:.4f}")
    if width == 2:
        # Compare each individual run against the other three seeds.
        for k in ("s1", "s4", "s16", "s64", "relit"):
            err = mean(abs(r[k] - (4 * pixel["pt"] - r["pt"]) / 3)
                       for pixel, point in zip(pixels, points) for r in point)
            print(f"{k}: single-run MAE vs held-out PT {err:.4f}")

low = root / "ssr-low.csv"
if low.exists():
    with low.open() as f:
        samples = list(csv.DictReader(f))
    print("layout, rays, passes, MAE vs 512, MAE vs PT, edge MAE, mean ratio, bright ratio")
    for layout, seeds in (("pixel", range(4)), ("tile", range(5, 9))):
        for count in (1, 2, 4, 8, 16, 32, 64):
            for passes in range(3):
                rows = [r for r in samples if int(r["seed"]) in seeds
                        and int(r["rays"]) == count and int(r["passes"]) == passes]
                if {int(r["seed"]) for r in rows} != set(seeds):
                    raise ValueError("Incomplete low-sample sweep")
                values = [mean(float(r[k]) for r in rows)
                          for k in ("mae", "pt", "edge", "meanRatio", "brightRatio")]
                print(layout, count, passes, *(f"{v:.4f}" for v in values))

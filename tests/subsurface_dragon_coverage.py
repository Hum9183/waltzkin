"""Summarize a complete --sss-dragon-coverage log. Lower scores are better."""
import argparse
from itertools import product
from math import isfinite
from pathlib import Path
from statistics import median


def summarize(path):
    grid = {key: {} for key in product((128, 256, 384, 512), (16, 32, 64))}
    max_error = max_z = 0.0
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        if not line.startswith("COVER "):
            continue
        _, point, budget, limit, kept, *fields = line.split()
        rows = grid[int(budget), int(limit)]
        mean, variance, tail, coarse, time, estimate, sample_variance = map(float, fields)
        if (point in rows or not all(isfinite(float(v)) for v in fields)
                or not 0 <= int(kept) <= int(limit) or min(time, variance) <= 0):
            raise ValueError(line)
        max_error = max(max_error, abs(coarse / variance - 1))
        max_z = max(max_z, abs(estimate - mean) / (variance / 4096) ** .5)
        rows[point] = time, variance * time

    base = grid[128, 16]
    if len(base) != 17 or any(rows.keys() != base.keys() for rows in grid.values()):
        raise ValueError("Expected all 12 configurations at the same 17 points")

    def total(key, omit=None):
        return sum(cost for point, (_, cost) in grid[key].items() if point != omit)

    print("budget limit median_us total score wins median_ratio worst_point worst_ratio")
    for key, rows in grid.items():
        ratios = {point: cost / base[point][1] for point, (_, cost) in rows.items()}
        worst = max(ratios, key=ratios.get)
        print(*key, f"{median(t for t, _ in rows.values()):.2f}",
              f"{total(key):.8g}", f"{100 * total(key) / total((128, 16)):.3f}",
              sum(v < 1 for v in ratios.values()), f"{median(ratios.values()):.3f}",
              worst, f"{ratios[worst]:.3f}")
    best = min(grid, key=total)
    print("Best", best, "max relative integration difference", max_error, "max z", max_z)
    for point in sorted(base):
        winner = min(grid, key=lambda k: total(k, point))
        if winner != best:
            print("Omitting", point, "changes winner to", winner)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    summarize(parser.parse_args().log)

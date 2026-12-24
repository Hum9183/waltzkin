"""Compare per-pixel variance times serial cost for --sss-dragon-mixture."""
import math
import random
import sys
from statistics import fmean, variance


def read(path):
    rows = {}
    with open(path, encoding="utf-8", errors="replace") as log:
        for line in log:
            if not line.startswith(("COST ", "MIX ")):
                continue
            kind, light, pixel, block, ratio, us, value, var = line.split()
            key = kind, int(light), int(pixel), int(block), float(ratio)
            data = float(us), float(value), float(var)
            if key in rows or not all(map(math.isfinite, data)) or min(data) < 0:
                raise ValueError(line)
            rows[key] = data
    return rows


def report(rows):
    pixels = sorted({key[2] for key in rows})
    if len(pixels) != 64 or len(rows) != 3*64*20*4:
        raise ValueError("Expected one complete 64-pixel run")
    rng = random.Random(71231)
    draws = [rng.choices(range(64), k=64) for _ in range(5000)]
    print("yaw fraction mean us variance max_share% var_ratio% cost_ratio% bootstrap95%")
    for light in range(3):
        for ratio in (0., .01, .05, .25):
            costs, means, vs = [], [], []
            for pixel in pixels:
                costs.append(fmean(rows["COST", light, pixel, i, ratio][0] for i in range(4)))
                _, values, within = zip(*(rows["MIX", light, pixel, i, ratio] for i in range(16)))
                means.append(fmean(values))
                vs.append((2047*sum(within) + 2048*15*variance(values))/32767)
            scores = [v*t for v, t in zip(vs, costs)]
            if not ratio:
                base, raw = scores, vs
            ratios = sorted(100*sum(scores[i] for i in d)/sum(base[i] for i in d) for d in draws)
            print(light*90, ratio, f"{fmean(means):.6g}", round(fmean(costs), 3),
                  f"{fmean(vs):.6g}", round(100*max(scores)/sum(scores), 1),
                  round(100*sum(vs)/sum(raw), 2), round(100*sum(scores)/sum(base), 2),
                  round(ratios[125], 1), round(ratios[4874], 1))


if __name__ == "__main__":
    report(read(sys.argv[1]))

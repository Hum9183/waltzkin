"""Summarize a complete --sss-dragon-sweep log."""
import math
import sys
from statistics import fmean, variance


def read(path):
    rows = {}
    with open(path, encoding="utf-8", errors="replace") as log:
        for line in log:
            if not line.startswith("SWEEP "):
                continue
            _, rough, light, pixel, block, mode, n, us, value, var = line.split()
            key = float(rough), int(light), int(pixel), int(block), int(mode)
            data = int(n), float(us), float(value), float(var)
            if key in rows or not all(map(math.isfinite, data)) or min(data) < 0:
                raise ValueError(line)
            if data[0] < 2 or (key[3] == -1 and data[0] != 256):
                raise ValueError(line)
            rows[key] = data
    return rows


def report(rows):
    pixels = sorted({key[2] for key in rows})
    if len(pixels) != 64 or len(rows) != 9 * 64 * 17 * 4:
        raise ValueError("Expected a complete 64-pixel sweep")
    print("rough yaw mode ms samples mean var ratio% wins max_share% fixed_mean fixed_var_us")
    for r in (.1, .5, .9):
        for light in range(3):
            if r == .5:
                for p in pixels:
                    if rows[r, light, p, -1, 2][2:] != rows[r, light, p, -1, 3][2:]:
                        raise ValueError("Identical proposals disagree")
            for mode in range(4):
                fixed = [rows[r, light, p, -1, mode] for p in pixels]
                runs = [[rows[r, light, p, b, mode] for b in range(16)] for p in pixels]
                times, counts, means, variances = [], [], [], []
                for run in runs:
                    n, us, values, _ = zip(*run)
                    times.extend(us)
                    counts.extend(n)
                    means.append(fmean(values))
                    variances.append(variance(values))
                if mode == 0:
                    base = variances
                print(r, light * 90, mode, round(fmean(times)/1000, 3), round(fmean(counts)),
                      f"{fmean(means):.6g}", f"{fmean(variances):.5g}",
                      round(100*sum(variances)/sum(base), 2),
                      sum(a < b for a, b in zip(variances, base)),
                      round(100*max(variances)/sum(variances), 1),
                      f"{fmean(x[2] for x in fixed):.6g}",
                      f"{fmean(v*t/n for n,t,_,v in fixed):.5g}")


def sharp_report(path, rows):
    samples = {}
    with open(path, encoding="utf-8", errors="replace") as log:
        for line in log:
            if not line.startswith("SHARP "):
                continue
            _, light, pixel, block, mode, value, var = line.split()
            key = int(light), int(pixel), int(block), int(mode)
            data = float(value), float(var)
            if key in samples or not all(map(math.isfinite, data)) or min(data) < 0:
                raise ValueError(line)
            samples[key] = data
    if len(samples) != 3 * 64 * 16 * 4:
        raise ValueError("Expected a complete sharp replication")
    pixels = sorted({key[2] for key in rows})
    print("sharp yaw mode mean paired_se variance ratio% max_share% estimated_equal_time%")
    for light in range(3):
        for mode in range(4):
            means, variances, costs, errors = [], [], [], []
            for p in pixels:
                run = [samples[light, p, b, mode] for b in range(16)]
                values, within = zip(*run)
                means.append(fmean(values))
                # Pool 16 equal-size blocks per pixel, including between-block variation.
                v = (4095*sum(within) + 4096*15*variance(values))/65535
                variances.append(v)
                errors.append(variance(x-samples[light, p, b, 0][0]
                                       for b, x in enumerate(values))/16)
                timed = [rows[.1, light, p, b, mode] for b in range(16)]
                costs.append(v*sum(x[1] for x in timed)/sum(x[0] for x in timed))
            if mode == 0:
                base, baseline = sum(variances), sum(costs)
            print("sharp", light*90, mode, f"{fmean(means):.7g}",
                  f"{math.sqrt(sum(errors))/64:.5g}", f"{fmean(variances):.6g}",
                  round(100*sum(variances)/base, 2), round(100*max(variances)/sum(variances), 1),
                  round(100*sum(costs)/baseline, 2))


if __name__ == "__main__":
    rows = read(sys.argv[1])
    report(rows)
    if len(sys.argv) > 2:
        sharp_report(sys.argv[2], rows)

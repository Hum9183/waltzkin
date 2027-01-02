"""Display and CPU cost for paired isotropic and Dwivedi walks."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_cap import load_pairs
from subsurface_exit_display import measure
from subsurface_rgb import denoise


def summarize(x, mask, exposure, label):
    a, b = [measure(mode, mask, exposure) for mode in x]
    print(label, "off/on mean, G-R, variance RGB/G-R/Y'", a[0], b[0],
          "variance %", 100*b[0][2:]/a[0][2:], "lower G-R pairs",
          (b[1] < a[1]).sum(), "/", len(a[1]), flush=True)


def analyze(log, oidn):
    raw, mask, exposure, times = load_pairs(log)
    if raw.shape[1] != 64 or not np.array_equal(raw[0, ..., 6], raw[1, ..., 6]):
        raise ValueError("Expected 64 paired frames with matching coverage")
    t = times.mean(axis=1)
    print(log.parent.name, "pixels", mask.sum(), "seconds", t, "ratio", t[1]/t[0])
    y = raw[:, :, mask, 3:6].astype(float) @ [.2126, .7152, .0722]
    diff = (y[1]-y[0]).mean(axis=1)
    print("linear SSS", y.mean(axis=(1, 2)), "delta", diff.mean(),
          "SE", diff.std(ddof=1)/np.sqrt(len(diff)), flush=True)
    for n in (8, 1):
        x = raw[..., :3].reshape(2, 64//n, n, -1, 3).mean(axis=2, dtype=float)
        summarize(x, mask, exposure, f"{32*n} raw")
        if oidn:
            filtered = np.stack([[denoise(f, oidn) for f in mode] for mode in x]).astype(float)
            summarize(filtered, mask, exposure, f"{32*n} OIDN")
    # Six disjoint groups. Give both methods the same first eight frames,
    # and spend saved time on a ninth guided frame.
    batches = raw[:, :54, :, :3].reshape(2, 6, 9, -1, 3)
    x = np.stack([batches[0, :, :8].mean(axis=1, dtype=float), batches[1].mean(axis=1, dtype=float)])
    seconds = np.stack([times[0, :54].reshape(6, 9)[:, :8].sum(axis=1),
                        times[1, :54].reshape(6, 9).sum(axis=1)]).mean(axis=1)
    print("256 vs 288 seconds", seconds)
    summarize(x, mask, exposure, "256 vs 288 raw")
    if oidn:
        filtered = np.stack([[denoise(f, oidn) for f in mode] for mode in x]).astype(float)
        summarize(filtered, mask, exposure, "256 vs 288 OIDN")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("logs", type=Path, nargs="+")
    parser.add_argument("--oidn", type=Path)
    args = parser.parse_args()
    np.set_printoptions(precision=4)
    for log in args.logs:
        analyze(log, args.oidn)

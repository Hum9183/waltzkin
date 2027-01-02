"""Paired Dragon test. Keep the balance weights fixed and average extra connections."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_cap import encode, load_pairs
from subsurface_rgb import denoise


def report(frames, exposure, mask, references, oidn, color_check=False):
    baseline = None
    for name, frame in frames:
        if oidn:
            frame = np.stack([denoise(x, oidn) for x in frame]).astype(float)
        linear = frame[:, mask]
        v = encode(linear, exposure)
        var = v.var(axis=0, ddof=1)
        chroma = (v[..., 1]-v[..., 0]).var(axis=0, ddof=1)
        variance = np.array([linear.var(axis=0, ddof=1).mean(), var.mean(), chroma.mean()])
        mse = ((v[None]-references[:, None])**2).mean(axis=(2, 3))
        if baseline is None:
            baseline = variance, mse, var.mean(axis=1)
            base_color = v[..., 1]-v[..., 0]
        if color_check:
            color = v[..., 1]-v[..., 0]
            target = references[..., 1]-references[..., 0]
            errors = np.sqrt(((color[None]-target[:, None])**2).mean(axis=(1, 2)))
            def pairs(x):
                return ((x[::2]-x[1::2])**2).mean(axis=1)/2
            change = pairs(color)-pairs(base_color)
            print("G-R RMSE pooled/off/on", errors, "paired variance change", change.mean(),
                  "SE", change.std(ddof=1)/np.sqrt(len(change)), "worse pairs", (change>0).sum())
        diff = mse-baseline[1]
        print(name, "variance % linear/display/G-R", 100*variance/baseline[0],
              "improved", (var.mean(axis=1)<baseline[2]).sum(),
              "RMSE pooled/off/on", np.sqrt(mse.mean(axis=1)),
              "delta MSE", diff.mean(axis=1), "SE", diff.std(axis=1, ddof=1)/np.sqrt(len(v)),
              flush=True)
        if not oidn:
            hot = linear*exposure >= .8
            print("  above knee %", 100*hot.mean(), "display mean", v.mean(),
                  "offset RMS", np.sqrt(np.mean((v.mean(axis=0)-references[0])**2)))


def analyze(args):
    data = [load_pairs(p) for p in args.pairs]
    raw, _, exposure, _ = data[0]
    if len({p.resolve() for p in args.pairs}) != 3 or any(
            a.shape != raw.shape or e != exposure for a, _, e, _ in data):
        raise ValueError("Expected disjoint matching evaluation and reference logs")
    mask = np.logical_and.reduce([m for _, m, _, _ in data])
    if not mask.any():
        raise ValueError("No common pixels")
    refs = np.mean([a[:, :, mask, :3].mean(axis=1, dtype=float)
                    for a, _, _, _ in data[1:]], axis=0)
    targets = encode(np.stack([refs.mean(axis=0), *refs]), exposure)
    off, on = raw[..., :3].astype(float)
    rows = [line.split() for line in args.log.read_text(encoding="utf-8-sig").splitlines()
            if line.startswith("RAYS ")]
    ids = [int(row[1]) for row in rows]
    if not ids or ids != list(range(ids[0], ids[0]+len(on))):
        raise ValueError("Incomplete connection sweep")
    draws = np.stack([np.fromfile(args.log.with_name(f"cap-rays-{i}.bin"), "<f4")
                      .reshape(on.shape[1], 4, 3) for i in ids]).astype(float)/32
    first = draws[:, :, 0]
    residual = on-first
    if not np.isfinite(draws).all() or np.any(draws < 0) or np.any(residual < -2e-5*np.maximum(on, 1)):
        raise ValueError("Check that the first draw matches the paired images")
    print("pixels", mask.sum(), "time for 64 rays", np.mean([float(r[2]) for r in rows]))
    frames = [("off", off), ("1", on)]
    for j, count in enumerate((4, 16, 64), 1):
        frames.append((str(count), np.maximum(residual, 0)+(first+draws[:, :, j])/count))
    for name, f in frames[1:]:
        extra = (f[:, mask]-residual[:, mask])*exposure
        print(name, "extra mean, variance, % crossing knee from below",
              extra.mean(), extra.var(axis=0, ddof=1).mean(),
              100*np.mean((residual[:, mask]*exposure < .8) & (f[:, mask]*exposure >= .8)))
    # Both endpoints share ordinary paths. Interpolate before display and OIDN.
    frames.extend((f"mix {w}", off+w*(on-off)) for w in (.125, .25, .5))
    report(frames, exposure, mask, targets, None)
    if args.oidn:
        print("OIDN")
        report(frames, exposure, mask, targets, args.oidn)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("log", type=Path)
    parser.add_argument("pairs", nargs=3, type=Path, metavar="LOG")
    parser.add_argument("--oidn", type=Path)
    np.set_printoptions(precision=3)
    analyze(parser.parse_args())

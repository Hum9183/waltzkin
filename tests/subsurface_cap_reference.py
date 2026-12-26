"""Compare held-out Dragon Beauty frames with two disjoint high-spp batches."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_cap import encode, load_pairs
from subsurface_rgb import denoise


def rms(x):
    return np.sqrt(np.mean(x*x))


def compare(frames, target, alternate):
    # Empirical MSE = squared distance of the batch mean + population variance.
    center = frames.mean(axis=1)
    scatter = frames - center[:, None]
    shift = center - target
    variance = np.mean(scatter**2, axis=(1, 2, 3))
    offset = np.mean(shift**2, axis=(1, 2))
    error = ((frames-target)**2).mean(axis=(2, 3))
    np.testing.assert_allclose(error.mean(axis=1), offset+variance)
    delta = error[1]-error[0]
    sensitivity = [np.mean((frames[1]-ref)**2)-np.mean((frames[0]-ref)**2) for ref in alternate]
    # Subtract finite-group noise in the batch mean. The reference itself
    # still has error, so this is not bias relative to a converged solution.
    adjusted = offset-variance/(delta.size-1)
    print("  adjusted squared offset", adjusted, "sample variance", variance*delta.size/(delta.size-1))
    print("  mean", center.mean(axis=(1, 2)), "offset RMS", np.sqrt(offset),
          "noise RMS", np.sqrt(variance), "RMSE", np.sqrt(error.mean(axis=1)))
    print("  delta MSE", delta.mean(), "paired SE", delta.std(ddof=1)/np.sqrt(delta.size),
          "alternate deltas", np.array(sensitivity))


def analyze(logs, oidn):
    if len({p.resolve() for p in logs}) != 3:
        raise ValueError("Use three different logs with disjoint seeds")
    data = [load_pairs(log) for log in logs]
    raw, _, exposure, _ = data[0]
    if any(a.shape != raw.shape or e != exposure for a, _, e, _ in data) or raw.shape[1] != 64:
        raise ValueError("Expected matching 64-run renders")
    mask = np.logical_and.reduce([m for _, m, _, _ in data])
    if not mask.any():
        raise ValueError("Empty common foreground")
    print("pixels", mask.sum(), "exposure", exposure)
    # The two modes share paths, so one paired run counts only once.
    refs = np.stack([a[:, :, mask, :3].astype(float).mean(axis=1) for a, _, _, _ in data[1:]])
    halves = encode(refs.mean(axis=1), exposure)
    methods = encode(refs.mean(axis=0), exposure)
    target = encode(refs.mean(axis=(0, 1)), exposure)
    print("2048 spp halves", halves.mean(axis=(1, 2)), "RMSE", rms(halves[1]-halves[0]))
    print("4096 spp modes", methods.mean(axis=(1, 2)), "RMSE", rms(methods[1]-methods[0]))
    print("combined reference mean", target.mean())
    print("reference mean by spp, off/on/pooled")
    for count in (8, 16, 32, 64):
        batch = np.stack([a[:, :, mask, :3].astype(float).reshape(
            2, 64//count, count, -1, 3).mean(axis=2) for a, _, _, _ in data[1:]])
        print(count*32, encode(batch, exposure).mean(axis=(0, 2, 3, 4)),
              encode(batch.mean(axis=1), exposure).mean())
    # Repeat the comparison with no nonlinear display transform. Independent
    # target noise cancels in expectation in a paired difference of MSEs.
    linear = raw[:, :, mask, :3].astype(float)*exposure
    for n in (1, 16):
        pooled = linear.reshape(2, 64//n, n, -1, 3).mean(axis=2)
        ref = refs.mean(axis=(0, 1))*exposure
        diff = ((pooled-ref)**2).mean(axis=(2, 3))
        print("linear spp", n*32, "RMSE", np.sqrt(diff.mean(axis=1)),
              "delta MSE", (diff[1]-diff[0]).mean(), "SE",
              (diff[1]-diff[0]).std(ddof=1)/np.sqrt(diff.shape[1]))
    for n in (1, 2, 4, 8, 16):
        grouped = raw[..., :3].reshape(2, 64//n, n, -1, 3).mean(axis=2, dtype=float)
        print("spp", 32*n)
        compare(encode(grouped[:, :, mask], exposure), target, [*halves, *methods])
        if oidn:
            filtered = np.array([[denoise(f, oidn)[mask] for f in mode] for mode in grouped], dtype=float)
            print("OIDN", 32*n)
            compare(encode(filtered, exposure), target, [*halves, *methods])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("logs", nargs=3, type=Path, metavar="LOG")
    parser.add_argument("--oidn", type=Path)
    args = parser.parse_args()
    np.set_printoptions(precision=4)
    analyze(args.logs, args.oidn)

"""Validate SNEE estimates against disjoint high-spp reference batches."""
import argparse
from pathlib import Path
from time import perf_counter

import numpy as np

from subsurface_convergence import LUMA
from subsurface_images import display
from subsurface_pilot import read_pair, variance


def load(folder):
    rows = [line.split() for line in (folder/"pilot.log").read_text(errors="replace").splitlines()
            if line.startswith("IMAGE ")]
    assert sorted((int(row[1]), int(row[2])) for row in rows) == list(np.ndindex(64, 2))
    times = np.empty((64, 2))
    for _, i, mode, sec, exposure in rows:
        assert float(exposure) == .25 and float(sec) > 0
        times[int(i), int(mode)] = float(sec)
    frames = np.stack([read_pair(folder, "eval", i) for i in range(64)])
    valid = (frames[:, 0, :, 6] >= 0).all(axis=0)
    return frames[..., :6], valid, times


def rms(x):
    return np.sqrt(np.mean(x*x))


def deep_choices(test, ev, repeats):
    rows = [s.split() for s in (test/"deep.log").read_text().splitlines() if s.startswith("PILOT ")]
    times = {(int(i), int(k)): float(t) for _, i, k, t, _ in rows}
    assert len(times) == len(rows) == 192
    modes, charges = [], []
    for j in range(8):
        indices = [32*r+2*j+i for r in range(repeats) for i in range(2)]
        pairs = np.stack([read_pair(test, "deep", i) for i in indices])
        extra = np.stack([np.fromfile(test/f"deep-{i+16}-0.bin", "<f4").reshape(-1, 7)
                          for i in indices])
        assert np.isfinite(extra).all() and extra[..., :6].min() >= 0
        elapsed = sum(times[i, 0]+times[i, 1]+times[i+16, 0] for i in indices)
        start = perf_counter()
        pairs[:, 0, :, :3] = (pairs[:, 0, :, :3]+extra[:, :, :3])*.5
        pairs[:, 0, :, 6] = np.minimum(pairs[:, 0, :, 6], extra[:, :, 6])
        groups = pairs.reshape(repeats, 2, 2, -1, 7)
        avg = groups.mean(axis=0, dtype=float)
        avg[..., 6] = groups[..., 6].min(axis=0)
        score = variance(avg, .25*2.**ev)
        modes.append(int(score[1] < score[0]))
        charges.append(elapsed+perf_counter()-start)
    return modes, charges


def analyze(test, refs, stops, deep):
    if len({p.resolve() for p in [test, *refs]}) != 3:
        raise ValueError("Use separate test and reference runs with distinct seed ranges")
    decisions = {(ev, n): deep_choices(test, ev, n) for ev in stops for n in (1, 2, 4)} if deep else {}
    frames, mask, times = load(test)
    halves = []
    for folder in refs:
        data, valid, _ = load(folder)
        mask &= valid
        halves.append(data.mean(axis=0, dtype=float))
    halves = np.stack(halves)[:, :, mask]*.25
    frames = frames[:, :, mask].astype(float)*.25
    print("pixels", mask.sum())
    y = halves[..., 3:] @ LUMA
    for k in range(2):
        print("reference", k, "half difference Y RMS", rms(y[0, k]-y[1, k]))
    # Match the previous fixed-mode replay. Decisions use timings only.
    sizes = np.empty((8, 2), int)
    spent = np.zeros(2)
    for j, block in enumerate(times.reshape(8, 8, 2)):
        target = spent[0]+block[:, 0].sum()
        elapsed = spent+block.cumsum(axis=0)
        sizes[j] = (np.abs(elapsed-target)).argmin(axis=0)+1
        spent = elapsed[sizes[j]-1, np.arange(2)]
    print("mean spp", sizes.mean(axis=0)*32, "time ratio", spent[1]/spent[0])
    estimates = np.stack([[frames[8*j:8*j+n, k].mean(axis=0) for k, n in enumerate(row)]
                          for j, row in enumerate(sizes)])
    # A and B are independent batches. Keep signed MSE estimates, even below zero.
    for k in range(2):
        value = estimates[:, k, None, :, 3:] @ LUMA
        err = (value-y[0])*(value-y[1])
        print("mode", k, "Y cross MSE vs ordinary/guided", err.mean(axis=(0, 2)),
              "block wins vs other mode", end=" ")
        other = estimates[:, 1-k, None, :, 3:] @ LUMA
        print((err.mean(axis=2) < ((other-y[0])*(other-y[1])).mean(axis=2)).sum(axis=0))
    for ev in stops:
        def shown(x):
            return display(x[..., :3]*2.**ev)*255
        ref = shown(halves.mean(axis=0))
        print("stops", ev, "reference disagreement", rms(ref[0]-ref[1]))
        for k in range(2):
            diff = shown(estimates[:, k, None])-ref
            print("mode", k, "display RMSE vs ordinary/guided",
                  np.sqrt((diff**2).mean(axis=(0, 2, 3))))
        for (offset, repeats), (modes, charges) in decisions.items():
            if ev != offset:
                continue
            used = 0.
            outputs = []
            for j, mode in enumerate(modes):
                target = times[:8*j+8, 0].sum()
                elapsed = used+charges[j]+times[8*j:8*j+8, mode].cumsum()
                n = np.abs(elapsed-target).argmin()+1
                used = elapsed[n-1]
                outputs.append(frames[8*j:8*j+n, mode].mean(axis=0))
            diff = shown(np.stack(outputs)[:, None])-ref
            print("pilot", 64*repeats, "on", sum(modes), "cost", round(sum(charges)/spent[0], 3),
                  "budget", round(used/spent[0], 3), "RMSE", np.sqrt((diff**2).mean(axis=(0, 2, 3))))
        for n in (1, 2, 4):
            errors = []
            for k, count in enumerate((2*n, n)):
                avg = frames[:, k].reshape(-1, count, mask.sum(), 6).mean(axis=1)
                diff = shown(avg[:, None])-ref
                errors.append(np.sqrt((diff**2).mean(axis=(0, 2, 3))))
            print("spp", 64*n, 32*n, *errors)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("test", type=Path)
    parser.add_argument("refs", type=Path, nargs=2)
    parser.add_argument("--stops", type=float, nargs="+", default=[0, 2])
    parser.add_argument("--deep", action="store_true")
    args = parser.parse_args()
    analyze(args.test, args.refs, args.stops, args.deep)

"""Pool paired --sss-rgb outputs. Use disjoint seed ranges for each log."""
from pathlib import Path
import sys

import numpy as np
from subsurface_convergence import LUMA
from subsurface_images import display, save_pair


def summarize(label, pairs):
    # One observation per 32 spp image pair, not per pixel.
    n = len(pairs)
    base, shared = pairs.mean(axis=0)
    delta = pairs[:, 1] - pairs[:, 0]
    se = delta.std(ddof=1)/np.sqrt(n)
    leave = (pairs.sum(axis=0)-pairs)/(n-1)
    ratio = 100*(leave[:, 1]/leave[:, 0]-1)
    print(label, "mean", base, shared, "delta", delta.mean(), "SE", se,
          "percent", 100*(shared/base-1), "omit-one %", ratio.min(), ratio.max())


def paired_interval(label, pairs):
    """Resample whole 32 spp frames, keeping the two estimators paired."""
    if np.any(pairs.mean(axis=0) <= 0):
        return
    rng = np.random.default_rng(71391)
    estimates = []
    for _ in range(100):
        indices = rng.integers(len(pairs), size=(200, len(pairs)))
        means = pairs[indices].mean(axis=1)
        if np.any(means[:, 0] <= 0):
            print(label, "undefined bootstrap ratio")
            return
        estimates.append(100*(means[:, 1]/means[:, 0]-1))
    lo, hi = np.percentile(np.concatenate(estimates), [2.5, 97.5])
    print(label, f"paired bootstrap 95% [{lo:+.3f}, {hi:+.3f}]%")
    if len(pairs) >= 128:
        # Sensitivity to an entire seed range, not an additional confidence interval.
        leave = pairs.sum(axis=0) - pairs.reshape(-1, 64, 2).sum(axis=1)
        if np.all(leave[:, 0] > 0):
            ratio = 100*(leave[:, 1]/leave[:, 0]-1)
            print(label, f"omit-log [{ratio.min():+.3f}, {ratio.max():+.3f}]%")


def analyze(logs):
    paths = [p.resolve() for p in logs]
    if len(set(paths)) != len(paths) or len({p.stem for p in paths}) != 1:
        raise ValueError("Use distinct logs of the same model")
    frames = []
    exits = []
    for log in paths:
        rows = [line.split() for line in log.read_text().splitlines() if line.startswith("IMAGE ")]
        assert sorted((int(r[1]), int(r[2])) for r in rows) == list(np.ndindex(64, 2))
        if not frames:
            exposure = float(rows[0][-1])
        assert all(float(r[-1]) == exposure for r in rows)
        for i in range(64):
            pair = np.stack([np.fromfile(log.with_name(f"{log.stem}-{i}-{j}.bin"), "<f4")
                             .reshape(-1, 7) for j in range(2)])
            assert np.isfinite(pair).all() and pair[..., :6].min() >= 0
            assert np.array_equal(pair[0, :, 6], pair[1, :, 6])
            frames.append(pair)
            if log.stem.startswith("rgb-snee-"):
                exits.append(np.stack([np.fromfile(log.with_name(f"direct-{log.stem}-{i}-{j}.bin"), "<f4")
                                       .reshape(-1, 3) for j in range(2)]))
    images = np.stack(frames)
    del frames
    slots = images[0, 0, :, 6]
    valid = (slots >= 0) & (images[..., 6] == slots).all(axis=(0, 1))
    assert valid.any()
    print("spp", len(images)*32, "pixels", valid.sum(), "exposure", exposure)
    save_pair(paths[0].with_name(f"pooled-rgb-{len(images)*32}.png"), images, exposure)
    for label, start in [("SSS", 3), ("Beauty", 0)]:
        x = images[:, :, valid, start:start+3].astype(float)*exposure
        rgb = x.mean(axis=2)
        y = rgb @ LUMA
        for n in (8, 32, 64, 128, 256, 512):
            if n < len(y):
                summarize(f"{label} {32*n}", y[:n])
        summarize(label, y)
        paired_interval(label, y)
        if len(y) > 64:
            summarize(label+" excluding first log", y[64:])
            paired_interval(label+" excluding first log", y[64:])
        for i, c in enumerate("RGB"):
            summarize(label+" channel "+c, rgb[..., i])
            paired_interval(label+" channel "+c, rgb[..., i])
        if label == "SSS" and len(y) > 64:
            summarize("Blue excluding first log", rgb[64:, :, 2])
            paired_interval("Blue excluding first log", rgb[64:, :, 2])
            for i in range(0, len(y), 64):
                summarize(f"SSS block {i//64+1}", y[i:i+64])
        a, b = np.split(x, 2)
        for part, data in [("A", a), ("B", b)]:
            summarize(label+" half "+part, data.mean(axis=2) @ LUMA)
            if label == "SSS":
                summarize("Blue half "+part, data[..., 2].mean(axis=2))
        # Compare after integrating, never clip an individual path.
        shown = display(x.mean(axis=0))*255
        split = np.abs(display(a.mean(axis=0))-display(b.mean(axis=0)))*255
        print(label, "display Y", shown.mean(axis=1) @ LUMA,
              "display MAE", np.abs(shown[1]-shown[0]).mean(),
              "half MAE", split.mean(axis=(1, 2)))
        if label == "SSS":
            if exits:
                direct = np.stack(exits)[:, :, valid].astype(float)*(exposure/32)
                assert np.isfinite(direct).all() and direct.min() >= 0
                assert np.all(direct <= x + 1e-5*(1+x))
                for name, term in [("exit direct", direct), ("remaining", x-direct)]:
                    means = term.mean(axis=2) @ LUMA
                    summarize(name, means)
                    paired_interval(name, means)
                    blue = term[..., 2].mean(axis=2)
                    summarize(name+" blue", blue)
                    paired_interval(name+" blue", blue)
                    print(name, "SD of paired differences", np.diff(means, axis=1).std(ddof=1))
            # Describe the high-energy tail without removing it from the estimate.
            for mode in range(2):
                samples = (x[:, mode] @ LUMA).ravel()
                count = max(1, int(np.ceil(.001*len(samples))))
                print("top 0.1% of pixel-batches", mode,
                      np.partition(samples, -count)[-count:].sum()/samples.sum())
            all_y = images[..., 3:6].mean(axis=2, dtype=float) @ LUMA
            summarize("SSS with edges", all_y*exposure)
            paired_interval("SSS with edges", all_y*exposure)
            if paths[0].stem.endswith("-spheres"):
                assert set(slots[valid]) == set(range(12))
                for row in range(3):
                    summarize(f"row {row}", x[:, :, slots[valid]//4 == row].mean(axis=2) @ LUMA)


if __name__ == "__main__":
    analyze([Path(arg) for arg in sys.argv[1:]])

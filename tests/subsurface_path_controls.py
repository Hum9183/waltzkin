"""Denoiser sensitivity to exit paths on a 128px --sss-boundary-audit crop."""
import argparse
from itertools import combinations
from pathlib import Path

import numpy as np

from subsurface_boundary_audit import Y, read
from subsurface_crop import box
from subsurface_images import display
from subsurface_rgb import denoise


# Layout of boundaryTest::Breakdown, in the order stored in the .parts file.
GROUPS = {
    "all": range(11),
    "SSS": range(8),
    "disk": range(4),
    "disk single": (0, 2),
    "disk multiple": (1, 3),
    "disk first": (0, 1),
    "disk later": (2, 3),
    "disk first single": (0,),
    "disk first multiple": (1,),
    "disk later single": (2,),
    "disk later multiple": (3,),
    "sky": (4, 5),
    "rehit": (6, 7),
    "rehit single": (6,),
    "rehit multiple": (7,),
    "multiple no rehit": (1, 3, 5),
    "single": (0, 2, 4, 6),
    "multiple": (1, 3, 5, 7),
    "non-SSS": range(8, 11),
    "direct specular": (8,),
    "indirect specular": (9,),
    "transmission": (10,),
}


def load(root, seeds, check_detail, mode="paths"):
    frames, post, parts, coverage, exposure = [], [], [], [], []
    worst = 0.
    for s in seeds:
        a, out, meta = read(root, mode, 128, s, "fixed")
        filename = f"sss-rr-{mode}-128-{s}-fixed.parts"
        v = np.fromfile(root / filename, "<f4").reshape(128, 128, 11, 3).astype(float)
        if mode == "paths-snee":
            ref, _, m = read(root, "paths", 128, s, "fixed")
            pristine = np.fromfile(root / filename.replace("paths-snee", "paths"), "<f4").reshape(v.shape)
            # Only the direct light after multiple scattering can change.
            other = [0, 2, *range(4, 11)]
            np.testing.assert_array_equal(pristine[..., other, :], v[..., other, :])
            np.testing.assert_array_equal(a[..., 6:17], ref[..., 6:17])
            np.testing.assert_array_equal(a[..., 25], ref[..., 25])
            assert m[2] == meta[2]
        if check_detail:
            b, previous, m = read(root, "detail", 128, s, "fixed")
            np.testing.assert_array_equal(a, b)
            np.testing.assert_array_equal(out, previous)
            assert m[2] == meta[2]
        assert np.isfinite(v).all() and (v >= 0).all()
        rgb = a[..., :3].astype(float)
        total = v.sum(-2)
        for actual, reference in ((v[..., :8, :].sum(-2), a[..., 3:6]), (total, rgb)):
            np.testing.assert_allclose(actual, reference, rtol=2e-5)
            delta = abs(actual-reference)/np.maximum(reference, 1e-20)
            worst = max(worst, delta.max())
        # Remove the roundoff due to summing components in a different order.
        v *= np.divide(rgb, total, out=np.ones_like(rgb), where=total>0)[..., None, :]
        frames.append(rgb)
        parts.append(v)
        post.append(out[..., :3])
        coverage.append(a[..., 9] == 1)
        exposure.append(meta[2])
    assert len(set(exposure)) == 1
    print(mode, "max relative reconstruction error:", worst)
    return np.stack(frames), np.stack(post), np.stack(parts), np.all(coverage, axis=0), exposure[0]


def masks(coverage):
    roi = np.zeros_like(coverage)
    roi[32:96, 32:96] = True
    windows = (box(coverage[None].astype(float), 31)[0] == 1) & roi[15:-15, 15:-15]
    if not windows.any():
        raise ValueError("No fully covered windows")
    return coverage & roi, windows


def fields(v, exposure, windows):
    green = 100*v[..., 1]/np.maximum(v.sum(-1), 1e-20)
    light = display(v*exposure)@Y*255
    values = np.stack([green, light], axis=1)
    averages = np.stack([box(x, 31)[:, windows] for x in values])
    averages[:, 0] -= averages[:, 0].mean(1, keepdims=True)
    return averages


def sd(averages):
    return np.sqrt(averages.var(0, ddof=1).mean(-1))


def apply_oidn(frames, executable):
    return np.stack([denoise(frame.reshape(-1, 3), executable).reshape(128, 128, 3)
                     for frame in frames]).astype(float)


def evaluate(root, seeds, executable, check_detail, groups, mode):
    raw, post, parts, cover, exposure = load(root, seeds, check_detail, mode)
    centers, windows = masks(cover)
    print("Covered, centers, windows:", cover.sum(), centers.sum(), windows.sum())
    lum = raw@Y
    assert np.all(lum[:, cover] > 0)
    baseline = fields(post.astype(float), exposure, windows)
    print("Raw SD G, Yprime:", sd(fields(raw, exposure, windows)))
    print("OIDN SD G, Yprime:", sd(baseline))
    print("Change, component, mean Y %, variance ratio %, G SD, Yprime SD, "
          "G change %, leave-one-out min/max change %")

    def report(label, data, part):
        frames = np.where(cover[None, ..., None], data, raw)
        assert frames.min() >= -1e-9
        filtered = apply_oidn(np.maximum(frames, 0), executable)
        if label == "unchanged":
            np.testing.assert_array_equal(filtered, post)
        result = fields(filtered, exposure, windows)
        keep = np.arange(len(seeds))
        ratios = [sd(result[keep!=i])[0]/sd(baseline[keep!=i])[0] for i in keep]
        share = (part[:, centers].mean()/lum[:, centers].mean(),
                 part[:, centers].var(0).mean()/lum[:, centers].var(0).mean())
        print(f"{label:29s}", *(f"{x:9.4f}" for x in
              (100*share[0], 100*share[1], *sd(result), 100*(sd(result)[0]/sd(baseline)[0]-1),
               100*(min(ratios)-1), 100*(max(ratios)-1))), flush=True)

    report("unchanged", raw, lum)
    for name in groups:
        rgb = parts[..., list(GROUPS[name]), :].sum(-2)
        y = rgb@Y
        # Keep this frame's full RGB ratios. Only vary the total brightness.
        for label, target in (("fix Y", lum-y+y.mean(0)), ("vary Y", lum.mean(0)-y.mean(0)+y)):
            scale = np.divide(target, lum, out=np.ones_like(lum), where=cover)
            report(f"{label} {name}", raw*scale[..., None], y)
        # A separate test also replaces this component's color.
        report(f"fix RGB {name}", raw-rgb+rgb.mean(0), y)


def grid_errors(root, grid, seeds, cover, exposure, images):
    used = set(seeds)
    batches = []
    for start, count in grid:
        more = range(start, start+count)
        if used.intersection(more):
            raise ValueError("Grid and test seeds must be disjoint")
        used.update(more)
        buf = np.fromfile(root / f"sss-rr-grid-{start}-{count}.bin", "<f4")
        batches.append(buf.reshape(count, 16, 16, 2, 26))
    a = np.concatenate(batches).astype(float)
    assert np.isfinite(a).all() and (a[..., :10] >= 0).all()
    np.testing.assert_array_equal(a[..., 0, 6:17], a[..., 1, 6:17])
    grid_area = np.s_[34:96:4, 34:96:4]
    valid = cover[grid_area] & np.all(a[..., 9] == 1, axis=(0, 3))
    if not valid.any():
        raise ValueError("No fully covered reference pixels")
    samples = a[:, valid, :, :3]
    linear = samples.mean(0)
    print("Grid pixels", valid.sum(), "spp", len(a)*256)
    if len(a)%2 == 0:
        halves = display(samples.reshape(2, len(a)//2, -1, 2, 3).mean(1)*exposure)*255
        print("Split-half reference RMSE off, on", np.sqrt(((halves[0]-halves[1])**2).mean((0, 2))))
        for label, image in images:
            rgb = image[:, grid_area[0], grid_area[1]][:, valid].astype(float)
            delta = (display(rgb*exposure)*255)[None, :, :, None, :] - halves[:, None]
            print(label, "RMSE against each half (off, on)", np.sqrt((delta**2).mean((1, 2, 4))))
    for strategy in range(2):
        ref = linear[:, strategy]
        print("Reference", ("Off", "On")[strategy], "mean Y", (ref@Y).mean())
        target = display(ref*exposure)*255
        for label, v in images:
            rgb = v[:, grid_area[0], grid_area[1]][:, valid].astype(float)
            diff = display(rgb*exposure)*255-target
            rmse = np.sqrt(np.mean(diff**2))
            print(label, "mean Y, display RMSE, mean display RGB error",
                  (rgb@Y).mean(), rmse, diff.mean((0, 1)))
    d = np.diff(display(linear*exposure)*255, axis=1)
    print("Reference display RMSE", np.sqrt(np.mean(d**2)))


def compare(root, seeds, executable, grid):
    raw, post, parts, cover, exposure = load(root, seeds, False)
    ref, filtered, extra, common, _ = load(root, seeds, False, "paths-snee")
    np.testing.assert_array_equal(cover, common)
    centers, windows = masks(cover)
    for mode, rgb, image, components in (("paths", raw, post, parts), ("paths-snee", ref, filtered, extra)):
        timings = np.array([read(root, mode, 128, s, "fixed")[2] for s in seeds])
        print(mode, "median trace, total", np.median(timings[:, :2], axis=0))
        for name in ("disk multiple", "disk first multiple", "disk later multiple", "all"):
            y = components[:, centers][:, :, list(GROUPS[name])].sum(-2)@Y
            print(name, "mean, mean variance, median pixel SD", y.mean(), y.var(0, ddof=1).mean(),
                  np.median(y.std(0, ddof=1)))
        print("Raw G, Yprime", sd(fields(rgb, exposure, windows)))
        z = fields(image.astype(float), exposure, windows)
        print("OIDN G, Yprime", sd(z))
        if mode == "paths":
            base = z
        else:
            keep = np.arange(len(seeds))
            ratios = np.stack([sd(z[keep!=i])/sd(base[keep!=i]) for i in keep])
            print("Change %, leave-one-out min/max %", 100*(sd(z)/sd(base)-1),
                  100*(ratios.min(0)-1), 100*(ratios.max(0)-1))

    # Pool two independent batches before denoising. Compare disjoint pairs
    # only. The different pairings reuse the same underlying seeds.
    pairs = list(combinations(range(len(seeds)), 2))
    pooled = np.stack([(raw[i]+raw[j])/2 for i, j in pairs])
    denoised = apply_oidn(pooled, executable)
    for label, frames in (("raw", pooled), ("OIDN", denoised)):
        estimates = fields(frames, exposure, windows)
        differences = [(estimates[i]-estimates[j])**2/2 for i, j in combinations(range(len(pairs)), 2)
                       if set(pairs[i]).isdisjoint(pairs[j])]
        print("Off 2 x 256", label, "G, Yprime (disjoint pairs)", np.sqrt(np.mean(differences, axis=(0, 2))))
    if grid:
        grid_errors(root, grid, seeds, cover, exposure, [
            ("Off raw", raw), ("On raw", ref), ("Off", post), ("On", filtered), ("Off pooled", denoised)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("start", type=int)
    parser.add_argument("count", type=int)
    parser.add_argument("--check-detail", action="store_true", help="Check against existing detail runs")
    parser.add_argument("--oidn", type=Path, help="Path to oidnDenoise.exe")
    parser.add_argument("--groups", nargs="+", choices=GROUPS)
    parser.add_argument("--mode", choices=("paths", "paths-snee", "compare"), default="paths")
    parser.add_argument("--grid", nargs=2, type=int, metavar=("FIRST", "BATCHES"), action="append")
    args = parser.parse_args()
    if args.count < 3:
        parser.error("Supply at least three seeds")
    program = args.oidn or args.root / "oidn/bin/oidnDenoise.exe"
    if args.check_detail and args.mode != "paths":
        parser.error("Only paths reproduces detail")
    if args.grid and (args.mode != "compare" or min(n for _, n in args.grid) < 1):
        parser.error("Use --grid with --mode compare and a positive batch count")
    seeds = range(args.start, args.start+args.count)
    if args.mode == "compare":
        if not 4 <= args.count <= 12:
            parser.error("Use 4 to 12 seeds for the pooled comparison")
        compare(args.root, seeds, program.resolve(), args.grid)
    else:
        evaluate(args.root, seeds, program.resolve(), args.check_detail, args.groups or GROUPS, args.mode)

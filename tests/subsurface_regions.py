"""Paired first re-hit SNEE tests at fixed positions in a 900px view."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_boundary_audit import Y, read
from subsurface_crop import box
from subsurface_images import display
from subsurface_rehit import change
from subsurface_rgb import denoise

# Centers chosen from geometry only. Origins for the 64px crops are center - 32.
CENTERS = {"horn": (275, 241), "center": (450, 450), "edge": (825, 450)}


def recover(src, shape):
    """Recover both estimates by summing their disjoint path bins."""
    parts = np.fromfile(src.with_suffix(".parts"), "<f4").reshape(*shape, 11, 3).astype(float)
    bins = np.fromfile(src.with_suffix(".returns"), "<f4").reshape(*shape, 2, 12, 3).astype(float)/256
    for values in (bins, parts):
        assert np.isfinite(values).all() and (values >= 0).all()
    # Use the ordinary exit weights before MIS for the original two segments.
    ordinary = bins[..., [0, 1, 2, 10, 11, 5, 6, 7, 8, 9], :].sum(-2)
    extra = bins[..., :10, :].sum(-2)
    np.testing.assert_allclose(extra, parts[..., 6:8, :], rtol=2e-5)
    other = [0, 1, 2, 3, 4, 5, 8, 9, 10]
    paired = parts[..., other, :].sum(-2) + np.stack([ordinary, extra]).sum(-2)
    return paired, parts, bins, ordinary, other


def reconstruct(root, tag, width, seed, check=None):
    a, post, meta = read(root, tag, width, seed, "fixed")
    src = root / f"sss-rr-{tag}-{width}-{seed}-fixed"
    paired, parts, bins, ordinary, other = recover(src, (width, width))
    np.testing.assert_allclose(paired[1], a[..., :3], rtol=2e-5)
    if check:
        ref, out, control = read(root, check, width, seed, "fixed")
        np.testing.assert_array_equal(a[..., 6:17], ref[..., 6:17])
        np.testing.assert_array_equal(a[..., 25], ref[..., 25])
        assert control[2] == meta[2]
        base = np.fromfile(root / f"sss-rr-{check}-{width}-{seed}-fixed.parts", "<f4").reshape(parts.shape)
        np.testing.assert_array_equal(parts[..., other, :], base[..., other, :])
        np.testing.assert_allclose(ordinary, base[..., 6:8, :], rtol=2e-5)
        np.testing.assert_allclose(paired[0], ref[..., :3], rtol=2e-5)
        raw = np.stack([ref[..., :3], a[..., :3]])
        filtered = np.stack([out[..., :3], post[..., :3]])
        print("Control", tag, seed, "max relative error", np.max(abs(paired-raw)/np.maximum(raw, 1e-20)))
        return paired, raw, filtered
    return paired, a, meta[2], parts @ Y, bins[..., [10, 11], :].sum((-2, -3)) @ Y


def point(root, site, x, y, angle, replay, start, count):
    if count < 2 or start <= replay < start+count:
        raise ValueError("Use at least two new batches, excluding the replay seed")
    tag = f"sss-rr-point-{x}-{y}-{angle}"
    pair, _, bins, _, _ = recover(root/f"{tag}-{replay}-1", (1,))
    cx, cy = CENTERS[site]
    i, j = y-cy+32, x-cx+32
    if not (0 <= i < 64 and 0 <= j < 64):
        raise ValueError("Replay coordinate lies outside the crop")
    source = root/f"sss-rr-region-{cx-32}-{cy-32}-{angle}-64-{replay}-fixed"
    crop, _, returns, _, _ = recover(source, (64, 64))
    np.testing.assert_array_equal(pair[:, 0], crop[:, i, j])
    np.testing.assert_array_equal(bins[0], returns[i, j])
    print("Replay Y", pair[:, 0] @ Y, "first pair RGB after single scattering", bins[0, 0, 10])
    pair, parts, bins, _, _ = recover(root/f"{tag}-{start}-{count}", (count,))
    eligible = np.stack([bins[..., [10, 11], :], bins[..., 3:5, :]]).sum((-2, -3))
    for name, linear in (("fore", pair), ("eligible", eligible)):
        value = linear @ Y
        diff = value[1]-value[0]
        print(name, "Y mean, SD, maximum", value.mean(1), value.std(1, ddof=1), value.max(1))
        print("paired delta, SE, half-means", diff.mean(), diff.std(ddof=1)/np.sqrt(count),
              [a.mean() for a in np.array_split(diff, 2)])
        print("mean RGB", linear.mean(1))
        print("paired RGB delta, SE", (linear[1]-linear[0]).mean(0),
              (linear[1]-linear[0]).std(0, ddof=1)/np.sqrt(count))
        print("blue maxima and counts above 100", linear[..., 2].max(1), (linear[..., 2]>100).sum(1))
    y = pair[1] @ Y
    k = y.argmax()
    # Parts 6 and 7 include the bins, so report their covariance shares separately.
    for name, components in (("foreground", parts @ Y), ("re-hit", bins[..., :10, :].sum(1) @ Y)):
        cov = ((components-components.mean(0))*(y-y.mean())[:, None]).mean(0)
        print(name, "contributions at maximum", start+k, components[k])
        print(name, "covariance shares %", 100*cov/y.var())


def filter_frames(raw, program):
    return np.stack([denoise(x.reshape(-1, 3), program).reshape(x.shape) for x in raw]).astype(float)


def windows(rgb, cover, exposure, size=31, fraction=.5):
    """Evaluate the inner 32px. Keep the spatial mean as a separate control."""
    w = len(cover)
    roi = np.zeros_like(cover)
    roi[w//2-16:w//2+16, w//2-16:w//2+16] = True
    pad = size//2
    weights = box(cover[None].astype(float), size)[0]
    valid = (roi & cover)[pad:w-pad, pad:w-pad] & (weights >= fraction)
    if not valid.any():
        return None
    mean = lambda x: box(x*cover, size)[:, valid]/weights[valid]
    g = mean(100*rgb[..., 1]/np.maximum(rgb.sum(-1), 1e-20))
    light = mean(display(rgb*exposure) @ Y * 255)
    return np.stack([g-g.mean(1, keepdims=True), g, light], axis=1)


def metrics(label, pair, cover, exposure, size=31, fraction=.5):
    a, b = (windows(v, cover, exposure, size, fraction) for v in pair)
    if a is None:
        return
    delta, lo, hi = change(a, b)
    values = [np.sqrt(x.var(0, ddof=1).mean(1)) for x in (a, b)]
    print(label, size, fraction, "n", a.shape[-1], "SD before / after / change % / omit one min max %")
    for i, key in enumerate(("centered G", "absolute G", "display Y")):
        print(f"  {key:12s}", *(f"{v[i]:9.5f}" for v in (*values, delta, lo, hi)))


def sensitivity(parts, raw, post, cover, exposure, program):
    """Hold the luminance of one path group at its paired-seed mean."""
    baseline = windows(post, cover, exposure)
    y = raw @ Y
    assert (y[:, cover] > 0).all()
    print("Added SNEE, fix Y: centered G change % / omit one min max %, display Y change %")
    for name, ids in (("single", [0, 2]), ("multiple early", [1]), ("multiple later", [3]),
                      ("sky", [4, 5]), ("re-hit", [6, 7]), ("non-SSS", [8, 9, 10])):
        component = parts[..., ids].sum(-1)
        target = y-component+component.mean(0)
        scale = np.divide(target, y, out=np.ones_like(y), where=cover)
        assert scale.min() >= 0
        out = filter_frames(raw*scale[..., None], program)
        delta, lo, hi = change(baseline, windows(out, cover, exposure))
        print(f"  {name:15s} {delta[0]:9.4f} {lo[0]:9.4f} {hi[0]:9.4f} {delta[2]:9.4f}", flush=True)


def region(root, seeds, program, location, yaw, controls=False):
    cx, cy = CENTERS[location]
    tag = f"region-{cx-32}-{cy-32}-{yaw}"
    raw, cover, segments, exposures, groups = [], [], [], [], []
    for s in seeds:
        pair, frame, exposure, parts, energy = reconstruct(root, tag, 64, s)
        raw.append(pair)
        cover.append(frame[..., 9] == 1)
        segments.append(energy)
        exposures.append(exposure)
        groups.append(parts)
    assert len(set(exposures)) == 1
    common = np.all(cover, axis=0)
    roi = np.zeros_like(common)
    roi[16:48, 16:48] = True
    mask = common & roi
    raw = np.stack(raw, axis=1)
    y = raw[:, :, mask] @ Y
    print("Mean Y per seed", y.mean(2))
    means = y.mean(2)
    print("Mean change %, leave-one-out %", 100*(means[1].mean()/means[0].mean()-1),
          100*((means[1].sum()-means[1])/(means[0].sum()-means[0])-1))
    k, j = np.unravel_index(np.argmax(abs(y[1]-y[0])), y.shape[1:])
    yy, xx = np.nonzero(mask)
    print("Largest difference: seed, xy, Y", seeds[k], cx-32+xx[j], cy-32+yy[j], y[:, k, j])
    v = np.stack(segments)[:, mask]
    def var(z):
        return float(z.var(axis=0, ddof=1).mean())
    t = frame[..., 10][mask]*10
    print(location, yaw, "centers", mask.sum(), "positive chord median mm", np.median(t[t > 0]))
    print("Raw mean Y, pixel variance", y.mean((1, 2)), [var(z) for z in y],
          "eligible Y %, variance change without eligible %", 100*v.mean()/y[0].mean(),
          100*(var(y[0]-v)/var(y[0])-1))
    post = np.stack([filter_frames(frames, program) for frames in raw])
    metrics("raw", raw, common, exposure)
    for width, threshold in ((31, .5), (31, 1.), (15, .5), (1, 1.)):
        metrics("filtered", post, common, exposure, width, threshold)
    if controls:
        sensitivity(np.stack(groups), raw[1], post[1], common, exposure, program)
    return raw, post, common, exposure


def control(root, program, start, count):
    pair, raw, filtered = reconstruct(root, "region-418-418-180", 64, start, "region-base-418-418-180")
    output = filter_frames(pair, program)
    error = abs(output-filtered).sum()/filtered.sum()
    print("Control relative L1 after OIDN", error)
    assert error < 2e-5
    if not count:
        return
    frames, post, cover = [], [], []
    for s in range(890000, 890000+count):
        pair, raw, filtered = reconstruct(root, "rehit", 128, s, "paths-snee")
        frames.append(raw.astype(float))
        post.append(filtered.astype(float))
        a, _, meta = read(root, "rehit", 128, s, "fixed")
        cover.append(a[..., 9] == 1)
    common = np.all(cover, axis=0)
    inner = np.s_[32:96, 32:96]
    small = np.stack([filter_frames(x[:, 32:96, 32:96], program) for x in frames], axis=1)
    large = np.stack(post, axis=1)
    # The input to the raw measurement is identical for both spatial contexts.
    for a in np.stack(frames, axis=1):
        np.testing.assert_allclose(windows(a, common, meta[2]),
                                   windows(a[:, 32:96, 32:96], common[inner], meta[2]), atol=1e-10)
    metrics("128px OIDN", large, common, meta[2])
    metrics("64px OIDN", small, common[inner], meta[2])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("start", type=int)
    parser.add_argument("count", type=int)
    parser.add_argument("--context", action="store_true", help="Re-filter the previous eight 128px horn pairs")
    parser.add_argument("--controls", action="store_true", help="Test sensitivity to each path group's brightness")
    parser.add_argument("--point", nargs=4, type=int, metavar=("X", "Y", "ANGLE", "REPLAY"),
                        help="Check one pixel using the specified batch start and count")
    args = parser.parse_args()
    if args.point:
        x, y, angle, replay = args.point
        for site, (cx, cy) in CENTERS.items():
            if -32 <= x-cx < 32 and -32 <= y-cy < 32:
                point(args.root, site, x, y, angle, replay, args.start, args.count)
                return
        parser.error("Point must be in a test crop")
    if args.count < 3:
        parser.error("At least three paired seeds are required")
    executable = (args.root/"oidn/bin/oidnDenoise.exe").resolve()
    control(args.root, executable, args.start, 8 if args.context else 0)
    for angle in (0, 180):
        for site in CENTERS:
            region(args.root, range(args.start, args.start+args.count), executable, site, angle, args.controls)


if __name__ == "__main__":
    main()

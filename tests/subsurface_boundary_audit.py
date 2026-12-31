"""Summarize paired --sss-boundary-audit runs. Requires NumPy."""
import argparse
from pathlib import Path

import numpy as np
from subsurface_crop import box
from subsurface_images import display
from subsurface_rgb import denoise

Y = np.array([.2126, .7152, .0722])


def read(root, mode, width, seed, policy):
    base = root / f"sss-rr-{mode}-{width}-{seed}-{policy}"
    meta = np.loadtxt(base.with_suffix(".txt"))
    buf = np.memmap(base.with_suffix(".bin"), dtype="<f4", mode="r")
    n = width**2
    assert buf.size == 30*n and np.isfinite(buf).all()
    data = buf[:26*n].reshape(width, width, 26)
    post = buf[26*n:].reshape(width, width, 4)
    assert np.isfinite(meta).all() and (meta > 0).all()
    np.testing.assert_array_equal(post[..., 3], data[..., 9])
    assert (data[..., :10] >= 0).all() and (data[..., 11:] >= 0).all()
    assert (data[..., 11] >= data[..., 13]).all()
    assert (data[..., 13] >= data[..., 14:16].max(-1)).all()
    assert (data[..., 14:16].sum(-1) >= data[..., 13]).all()
    assert (data[..., 17] >= data[..., 18]).all()
    assert (data[..., 23] >= data[..., 24]).all()
    assert np.array_equal(data[..., 25] >= 8, data[..., 13] > 0)
    if policy == "sparse" and data[..., 25].max() < 64:
        assert not data[..., 16].any()
    return data, post, meta


def regions(mm):
    # Reject near-zero repeat intersections and missing opposite faces.
    edges = [.1, 1., 2., 5., np.inf]
    yield "all", np.ones_like(mm, dtype=bool)
    for lo, hi in zip(edges, edges[1:]):
        yield f"{lo}..{hi}", (mm >= lo) & (mm < hi)


def path_stats(measurements, mm):
    for name, mask in regions(mm):
        stats = measurements[mask]
        if not len(stats) or not stats[:, 0].any():
            continue
        (paths, reflected, reached, first, later, survived, y, hit_y, square,
         hit_square, high, high_hit) = stats.sum(0)
        ratio = lambda a, b: 100*a/b if b else float("nan")
        print(f"{name} mm, {mask.sum()} centers, paths {paths:.0f}, reflections/path "
              f"{reflected/paths:.5f}, reached {reached:.0f} ({100*reached/paths:.4f}%), "
              f"first {first:.0f}, later {later:.0f}, survived checks {survived:.0f}, "
              f"Y {ratio(hit_y, y):.4f}%, Y^2 {ratio(hit_square, square):.5f}%, "
              f"high {high_hit:.0f}/{high:.0f}")


def fluctuations(data, mask, width, seconds):
    # Columns are raw and denoised green percentage, then display luminance.
    field = np.stack(data)
    n = len(field)
    centered = field - field.mean(0)
    var = np.sum(centered**2, axis=0)/(n-1)
    rms = lambda a: np.sqrt(np.maximum(a, 0).mean(axis=0))
    print(f"Full {width}px windows {mask.sum()}, SD G/Gpost/Ypost", rms(var))
    leave = np.array([rms(((n-1)*var-n/(n-1)*x*x)/(n-2)) for x in centered])
    return rms(var), leave, np.median(seconds)


def evaluate(root, mode, size, seeds):
    policies = ["fixed", "sparse"]
    support = np.ones((size, size), dtype=bool)
    mm = None
    for s in seeds:
        (a, _, _), (b, _, _) = (read(root, mode, size, s, p) for p in policies)
        np.testing.assert_array_equal(a[..., 6:12], b[..., 6:12])
        if mm is None:
            mm = a[..., 10].astype(float)*10
        np.testing.assert_array_equal(a[..., 10].astype(float)*10, mm)
        support &= a[..., 9] == 1
        # The SNEE stream is shared by paths of a stratum. Downstream draws
        # may change when one of them reaches the first altered decision.
        clean = (a[..., 13] == 0) & (b[..., 13] == 0)
        np.testing.assert_array_equal(a[clean], b[clean])
        np.testing.assert_array_equal(a[..., 13] > 0, b[..., 13] > 0)
    win = 31
    roi = np.ones_like(support)
    if mode == "detail":
        roi[:] = False
        roi[32:96, 32:96] = True
    print("Fully covered pixels", (roi & support).sum(), "center hits", np.sum(roi & (mm != 0)),
          "invalid or <0.1 mm", np.sum(roi & (mm != 0) & (mm < .1)))
    strict = box(support[None].astype(float), win)[0] == 1
    pad = win//2
    strict &= roi[pad:-pad, pad:-pad]
    support &= roi
    if not strict.any():
        raise ValueError("No fully covered 31px window")
    summary = []
    for policy in policies:
        totals = np.zeros((size, size, 12))
        peaks = np.zeros(3)
        timings, features, local = [], [], []
        for s in seeds:
            data, filtered, meta = read(root, mode, size, s, policy)
            timings.append(float(meta[1]))
            totals[..., :6] += data[..., 11:17]
            totals[..., 6:] += data[..., 19:25]
            peaks = np.maximum(peaks, data[roi][:, [17, 18, 25]].max(0))
            raw = data[..., :3].astype(float)
            post = np.maximum(0, filtered[..., :3].astype(float))
            green = lambda v: 100*v[..., 1]/np.maximum(v.sum(-1), 1e-20)
            fields = np.stack([green(raw), green(post), display(post*meta[2])@Y*255])
            averages = box(fields, win)[:, strict]
            averages[:2] -= averages[:2].mean(1, keepdims=True)
            features.append(averages.T)
            local.append(fields[:, support].T)
        print(policy, "seconds", timings, "peak, reached peak, max boundary", peaks)
        path_stats(totals[roi], mm[roi])
        summary.append(fluctuations(features, strict, win, timings))
        var = np.var(local, axis=0, ddof=1)
        for name, mask in regions(mm[support]):
            if mask.any():
                print(name, "mm, pixel SD G/Gpost/Ypost", np.sqrt(var[mask].mean(0)))
    (a, x, t), (b, y, u) = summary
    print("Median seconds", t, u)
    print("Sparse vs fixed %", 100*(b/a-1))
    print("Median time scaled SD change %", 100*(b/a*np.sqrt(u/t)-1))
    print("Leave one pair out %", 100*(y/x-1))


def detail_controls(root, seeds, policy, executable):
    """Change the denoiser input only, holding the same camera samples."""
    captures = [read(root, "detail", 128, s, policy) for s in seeds]
    raw = np.stack([c[0][..., :3] for c in captures]).astype(float)
    filtered = np.stack([c[1][..., :3] for c in captures])
    exposure = captures[0][2][2]
    cover = np.all([c[0][..., 9] == 1 for c in captures], axis=0)
    roi = np.zeros_like(cover)
    roi[32:96, 32:96] = True
    centers = roi & cover
    windows = (box(cover[None].astype(float), 31)[0] == 1) & roi[15:-15, 15:-15]

    def report(label, v):
        green = 100*v[..., 1]/np.maximum(v.sum(-1), 1e-20)
        luma = display(v*exposure)@Y*255
        fields = np.stack([green, luma], axis=1)
        averages = np.stack([box(x, 31)[:, windows] for x in fields])
        averages[:, 0] -= averages[:, 0].mean(1, keepdims=True)
        for tag, values in (("pixel", fields[:, :, centers]), ("window", averages)):
            print(policy, label, tag, "SD G Yprime", np.sqrt(values.var(0, ddof=1).mean(1)))

    def apply(v):
        return np.stack([denoise(frame.reshape(-1, 3), executable.resolve()).reshape(128, 128, 3)
                         for frame in v]).astype(float)

    original = apply(raw)
    np.testing.assert_array_equal(original, filtered)
    report("raw", raw)
    report("original", original)
    lum = (raw@Y)[..., None]
    assert np.all(lum[:, cover] > 0)
    mean = lum.mean(0)
    fixed_y = raw*(mean/np.maximum(lum, 1e-20))
    fixed_color = raw.mean(0)*(lum/np.maximum(mean, 1e-20))
    var = lum[..., 0].var(0)
    if cover.sum() < 100 or not var[cover].sum():
        raise ValueError("Not enough fully covered pixels with varying luminance")
    top = np.zeros_like(cover)
    top.flat[np.argsort(-np.where(cover, var, -1), axis=None)[:100]] = True
    print(policy, "top 100 share of Y variance", var[top].sum()/var[cover].sum())
    for label, mask, values in [("fixed Y", cover, fixed_y), ("fixed color", cover, fixed_color),
                                ("fixed Y top 100", top, fixed_y), ("fixed Y rest", cover & ~top, fixed_y)]:
        report(label, apply(np.where(mask[None, ..., None], values, raw)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("mode", choices=("shared", "split", "detail"))
    parser.add_argument("width", type=int)
    parser.add_argument("start", type=int)
    parser.add_argument("count", type=int)
    parser.add_argument("--oidn", type=Path, help="Run detail controls with oidnDenoise")
    args = parser.parse_args()
    if args.count < 3:
        parser.error("Supply at least three pairs")
    if args.mode == "detail" and args.width != 128:
        parser.error("Use width 128 for detail")
    if args.oidn and args.mode != "detail":
        parser.error("--oidn only applies to detail")
    seeds = range(args.start, args.start+args.count)
    evaluate(args.root, args.mode, args.width, seeds)
    if args.oidn:
        for policy in ("fixed", "sparse"):
            detail_controls(args.root, seeds, policy, args.oidn)

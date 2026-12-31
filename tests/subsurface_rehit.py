"""Break down direct light and continuations at the first SSS re-hit."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_boundary_audit import Y, read
from subsurface_crop import box
from subsurface_path_controls import apply_oidn, fields, grid_errors, load, masks, sd

# See rehitTest::Bin. The second row of bins starts after a primary walk
# with multiple collisions, independent of the collision count in this medium.
GROUPS = {
    "all returns": range(10),
    "all direct": range(6),
    "surface direct": [0],
    "clear direct": [1],
    "single direct": [2],
    "multiple direct": [3, 4, 5],
    "SNEE segments": [3, 4],
    "first segment": [3],
    "later segment": [4],
    "separated": [5],
    "remaining direct": [0, 1, 2, 5],
    "reflected": [6],
    "clear sky": [7],
    "scattered sky": [8],
    "further hit": [9],
    "non-direct": [6, 7, 8, 9],
}


def breakdown(root, seeds, original_parts, new_parts):
    original, added = [], []
    worst = 0.
    for i, s in enumerate(seeds):
        source = root / f"sss-rr-rehit-128-{s}-fixed"
        a, _, m = read(root, "paths-snee", 128, s, "fixed")
        b, _, n = read(root, "rehit", 128, s, "fixed")
        np.testing.assert_array_equal(a[..., 6:17], b[..., 6:17])
        np.testing.assert_array_equal(a[..., 25], b[..., 25])
        assert m[2] == n[2]
        # Before any roundoff correction, all contributions outside
        # the first SSS re-hit must be bit-identical.
        old = np.fromfile(root / f"sss-rr-paths-snee-128-{s}-fixed.parts", "<f4")
        new = np.fromfile(source.with_suffix(".parts"), "<f4")
        other = [0, 1, 2, 3, 4, 5, 8, 9, 10]
        np.testing.assert_array_equal(old.reshape(-1, 11, 3)[:, other], new.reshape(-1, 11, 3)[:, other])
        v = np.fromfile(source.with_suffix(".returns"), "<f4").reshape(128, 128, 2, 12, 3).astype(float)/256
        assert np.isfinite(v).all() and (v >= 0).all()
        for dest, data, target in ((original, v[..., [0, 1, 2, 10, 11, 5, 6, 7, 8, 9], :], original_parts[i]),
                                   (added, v[..., :10, :], new_parts[i])):
            total = data.sum(-2)
            ref = target[..., 6:8, :]
            np.testing.assert_allclose(total, ref, rtol=2e-5)
            worst = max(worst, (abs(total-ref)/np.maximum(ref, 1e-20)).max())
            # Allocate summation roundoff in proportion to each contribution.
            dest.append(data*np.divide(ref, total, out=np.ones_like(ref), where=total>0)[..., None, :])
    print("Largest relative re-hit reconstruction error", worst)
    return np.stack(original), np.stack(added)


def change(base, result):
    keep = np.arange(len(base))
    ratios = np.stack([sd(result[keep!=i])/sd(base[keep!=i]) for i in keep])
    return 100*(sd(result)/sd(base)-1), 100*(ratios.min(0)-1), 100*(ratios.max(0)-1)


def spatial_check(original, updated, cover, mm):
    """Check if fully covered windows leave out the thinnest parts."""
    centers, _ = masks(cover)
    for width, threshold in ((1, 1), (7, 1), (15, 1), (31, 1), (31, .5)):
        pad = width//2
        region = np.s_[pad:128-pad, pad:128-pad]
        fraction = box(cover[None].astype(float), width)[0]
        valid = centers[region] & (fraction >= threshold)
        upper = (np.indices(cover.shape)[0] < 64)[region][valid]
        stats = []
        for rgb in (original, updated):
            v = rgb.astype(float)
            g = 100*v[..., 1]/np.maximum(v.sum(-1), 1e-20)
            means = box(g*cover, width)[:, valid]/fraction[valid]
            means -= means.mean(1, keepdims=True)
            stats.append(means)
        u, v = (g.var(0, ddof=1) for g in stats)
        print("Width, coverage, improved, total", width, threshold, (v<u).sum(), valid.sum())
        d = mm[region][valid]
        for name, keep in (("both", np.ones_like(upper)), ("top", upper), ("bottom", ~upper),
                           ("0.1..1 mm", (d>=.1) & (d<1))):
            if keep.any():
                delta, lo, hi = change(*(g[:, None, keep] for g in stats))
                print(name, keep.sum(), "G SD", np.sqrt(u[keep].mean()), np.sqrt(v[keep].mean()),
                      "delta and leave-one-out %", delta[0], lo[0], hi[0])


def control(label, raw, bins, cover, exposure, program, groups, base):
    centers, windows = masks(cover)
    y = raw@Y
    assert np.all(y[:, cover] > 0)
    dy = y[:, centers]-y[:, centers].mean(0)
    lum = bins@Y
    print(label, "group, mean Y, covariance share %, G SD, Yprime SD, G change %, leave-one-out min/max %")
    for name in groups:
        part = lum[..., list(GROUPS[name])].sum((-1, -2))
        cov = (part[:, centers]*dy).sum()/(dy*dy).sum()
        scale = np.divide(y-part+part.mean(0), y, out=np.ones_like(y), where=cover)
        assert np.all(scale >= 0)
        post = apply_oidn(raw*scale[..., None], program)
        result = fields(post, exposure, windows)
        delta, lo, hi = change(base, result)
        values = (part[:, centers].mean(), 100*cov, *sd(result), delta[0], lo[0], hi[0])
        print(f"{label} {name:18s}", *(f"{x:9.4f}" for x in values), flush=True)


def extended_baseline(root, seeds, raw, parts, program, cover, exposure, windows, results):
    tail, _, _, extra_cover, scale = load(root, seeds, False, "tail")
    assert scale == exposure
    # Direct Specular (index 8) stopped at 32 spp, Direct Diffuse is zero.
    direct = parts[..., 8, :]
    extended = direct+((raw-direct)*16+tail)/17
    post = apply_oidn(extended, program)
    t = [read(root, "paths-snee", 128, s, "fixed")[2][1]+read(root, "tail", 128, s, "fixed")[2][0]
         for s in seeds]
    print("272 spp trace sum plus one filter, median", np.median(t))
    _, common_windows = masks(cover & extra_cover)
    np.testing.assert_array_equal(common_windows, windows)
    z = fields(post, exposure, windows)
    print("272 spp G and Yprime raw, OIDN", sd(fields(extended, exposure, windows)), sd(z))
    print("Re-hit vs 272 change %, leave-one-out min/max %", *change(z, results[1]))
    return post, extra_cover


def compare(root, seeds, program, grid, groups, tail):
    a, pa, parts, cover, exposure = load(root, seeds, False, "paths-snee")
    b, pb, updated, mask, _ = load(root, seeds, False, "rehit")
    np.testing.assert_array_equal(cover, mask)
    before, after = breakdown(root, seeds, parts, updated)
    centers, windows = masks(cover)
    print("Covered, centers, windows", cover.sum(), centers.sum(), windows.sum())
    results = []
    images = []
    for mode, raw, post, bins in (("paths-snee", a, pa, before), ("rehit", b, pb, after)):
        t = np.stack([read(root, mode, 128, s, "fixed")[2] for s in seeds])
        print(mode, "median trace, total", np.median(t[:, :2], axis=0))
        np.testing.assert_array_equal(apply_oidn(raw, program), post)
        print("Raw G, Yprime", sd(fields(raw, exposure, windows)))
        z = fields(post.astype(float), exposure, windows)
        print("OIDN G, Yprime", sd(z))
        results.append(z)
        images.append((mode, post))
        if groups:
            control(mode, raw, bins, cover, exposure, program, groups, z)
    print("G and Yprime change %, leave-one-out min/max %", *change(*results))
    mm = read(root, "paths-snee", 128, seeds[0], "fixed")[0][..., 10].astype(float)*10
    spatial_check(pa, pb, cover, mm)
    if len(seeds) >= 4:
        for batch in np.array_split(np.arange(len(seeds)), 2):
            print("First seed", seeds[batch[0]], "G and Yprime before/after", *(sd(x[batch]) for x in results))

    # Compare selection rules that are known when the second walk starts,
    # or before sampling a segment after an internal reflection. Only the
    # selected connection and matching MIS contributions are replaced.
    for name, row, segment in (("single entry", [0], [3, 4]), ("multiple entry", [1], [3, 4]),
                               ("first segment", [0, 1], [3]), ("later segment", [0, 1], [4])):
        delta = sum(after[..., i, j, :]-before[..., i, j, :] for i in row for j in segment)
        assert np.min(a+delta) > -1e-8
        sample = apply_oidn(np.maximum(0, a+delta), program)
        z = fields(sample, exposure, windows)
        print(name, "OIDN G, Yprime", sd(z), "changes %", *change(results[0], z))
        images.append((name, sample))
    if tail:
        extended, extra_cover = extended_baseline(root, seeds, a, parts, program, cover, exposure,
                                                 windows, results)
        images.append(("272 spp", extended))
        cover = cover & extra_cover
        print("Spatial comparison: 272 spp vs re-hit 256 spp")
        spatial_check(extended, pb, cover, mm)
    if grid:
        grid_errors(root, grid, seeds, cover, exposure, images)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("start", type=int)
    parser.add_argument("count", type=int)
    parser.add_argument("--grid", nargs=2, type=int, metavar=("FIRST", "BATCHES"), action="append")
    parser.add_argument("--oidn", type=Path)
    parser.add_argument("--tail", action="store_true", help="Compare against 16 extra primary samples")
    parser.add_argument("--groups", nargs="*", choices=GROUPS,
                        help="Run luminance controls. Omit names after this flag to run all groups.")
    args = parser.parse_args()
    if not 3 <= args.count <= 32 or (args.grid and min(n for _, n in args.grid) < 1):
        parser.error("Use 3 to 32 paired seeds and positive reference batch counts")
    exe = args.oidn or args.root / "oidn/bin/oidnDenoise.exe"
    compare(args.root, range(args.start, args.start+args.count), exe.resolve(), args.grid,
            GROUPS if args.groups == [] else args.groups, args.tail)

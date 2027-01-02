"""Compare independent GGX exit accumulations before denoising. Requires NumPy."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_boundary_audit import Y, read
from subsurface_images import display, save_rgb


def load_blocks(root, size, x, y, width, first, count):
    samples = []
    exposure = None
    seconds = 0.
    for k in range(first, first+count):
        stem = root / f"sss-raw-{size}-{x}-{y}-{width}-{k}"
        elapsed, scale = np.loadtxt(stem.with_suffix(".txt"))
        if not (elapsed > 0 and scale > 0 and (exposure is None or scale == exposure)):
            raise ValueError(f"Invalid exposure or timing for {stem}")
        exposure = scale
        seconds += elapsed
        a = np.fromfile(stem.with_suffix(".bin"), "<f4").reshape(width, width, 10)
        if not (np.isfinite(a).all() and (a >= 0).all() and (a[..., 9] <= 1).all()):
            raise ValueError(f"Invalid values in {stem}")
        if np.any(a[..., 3:6] > a[..., :3] * 1.00001):
            raise ValueError(f"SSS exceeds foreground in {stem}")
        samples.append(a)
    print(size, (x, y), width, "blocks", count, "trace seconds", round(seconds, 2))
    return np.stack(samples), exposure


def reduce_box(a, n):
    h, w = a.shape[:2]
    return a.reshape(h//n, n, w//n, n, *a.shape[2:]).mean((1, 3))


def capture(a):
    # Both foreground and sky were already weighted by camera coverage.
    return a[..., :3] + a[..., 6:9]


def measure(name, blocks, scale, dst, footprints):
    valid = blocks[..., 9].min(0) == 1
    if not valid.any():
        raise ValueError("No fully covered pixels")
    samples = len(blocks)
    if samples < 2 or samples % 2:
        raise ValueError("Expected an even number of blocks")
    mean = blocks.mean(0, dtype=float)
    output = capture(mean)
    save_rgb(dst/f"{name}.png", output, scale)
    np.save(dst/f"{name}.npy", output)
    y = blocks[:, valid, :3].mean(1, dtype=float) @ Y
    print(name, "block SE", round(y.std(ddof=1)/np.sqrt(samples), 4))
    print(name, valid.sum(), "pixels. spp, linear Y, median Y, top 1% share, display Y'")
    for n in sorted({1, 4, samples//2, samples}):
        if n > samples:
            continue
        rgb = blocks[:n, ..., :3].mean(0, dtype=float)[valid]
        values = rgb @ Y
        top = np.sort(values)[-int(np.ceil(values.size*.01)):]
        print(256*n, *np.round([values.mean(), np.median(values), 100*top.sum()/values.sum(),
                               (display(rgb*scale) @ Y).mean()*255], 4))
    halves = [a.mean(0, dtype=float) for a in (blocks[::2], blocks[1::2])]
    np.testing.assert_allclose(mean, (halves[0]+halves[1])*.5, rtol=1e-12)
    print("half spp", samples*128, "linear Y", *[round((a[valid, :3] @ Y).mean(), 4) for a in halves])
    for step in footprints:
        area = reduce_box(valid, step) == 1
        if not area.any():
            continue
        a, b = [reduce_box(capture(z), step) for z in halves]
        pa, pb = [display(v[area]*scale)*255 for v in (a, b)]
        print("box", step, "valid", area.sum(), "display RGB MAE", round(np.abs(pa-pb).mean(), 3))
        if step > 1:
            save_rgb(dst/f"{name}-box-{step}.png", reduce_box(output, step), scale)
    return valid, halves


def regions(blocks, valid, halves, scale, masks):
    for name, area in masks.items():
        mask = area & valid
        if not mask.any():
            raise ValueError(f"No covered pixels in {name}")
        values = np.array([frame[mask, :3].mean(0, dtype=float) @ Y for frame in blocks])
        print(name, mask.sum(), "Y, block SE, Y per half, display Y' per half", *np.round([
            values.mean(), values.std(ddof=1)/np.sqrt(len(values)),
            *[(z[mask, :3] @ Y).mean() for z in halves],
            *[(display(z[mask, :3]*scale) @ Y).mean()*255 for z in halves]], 3))


def compare(root, blocks, valid, scale):
    """Compare existing OIDN results to disjoint raw blocks, in linear light."""
    modes = ("refracted-rgb", "mixed-rgb", "diffuse-rgb")
    cover = valid.copy()
    candidates = []
    for seed in (0, 1):
        row = []
        for mode in modes:
            a, b, meta = read(root, "exit-frame", 288, seed, mode)
            if meta[2] != scale:
                raise ValueError("Exposure differs from exit comparison")
            cover &= a[..., 9] == 1
            row.append(b[..., :3])
        candidates.append(row)
    ref = blocks[:, cover, :3].astype(float)
    rgb = np.array(candidates)[:, :, cover, :].astype(float)
    print("comparison pixels", cover.sum(), "raw Y", (ref @ Y).mean().round(4))
    print("OIDN Y by seed and mode", (rgb @ Y).mean(-1).round(4))
    for label, target, estimates in (("Y", ref @ Y, rgb @ Y), ("RGB", ref, rgb)):
        for seed, (refracted, mixed, diffuse) in enumerate(estimates):
            for name, test in (("refracted", refracted), ("mixed", mixed)):
                # E[(A-R)^2 - (B-R)^2] is linear in R. Do not square the
                # very large individual samples just to subtract them again.
                d = ((test-diffuse)*(test+diffuse-2*target)).reshape(len(ref), -1).mean(1)
                print(label, seed, name, "minus diffuse MSE, SE, positive blocks",
                      round(d.mean(), 4), round(d.std(ddof=1)/np.sqrt(len(d)), 4), (d > 0).sum())


def horn_pair(frame):
    # Two disjoint 32x48 regions within the 900px camera, not a single crop.
    return np.concatenate((frame[..., 9:57, 4:36, :], frame[..., 9:57, 64:96, :]), axis=-2)


def deep_horn(root, data, scale, compare_outputs, dst):
    def load(first, count):
        stem = root / f"sss-horn-{first}-{count}"
        elapsed, exposure = np.loadtxt(stem.with_suffix(".txt"))
        if not (elapsed > 0 and exposure == scale):
            raise ValueError(f"Invalid exposure or timing for {stem}")
        return np.fromfile(stem.with_suffix(".bin"), "<f4").reshape(count, 48, 64, 4)

    initial = horn_pair(data)[..., [0, 1, 2, 9]]
    np.testing.assert_array_equal(initial[:1], load(130000, 1))
    blocks = np.concatenate([initial] + [load(k, 32) for k in range(130032, 130256, 32)])
    if not (np.isfinite(blocks).all() and (blocks >= 0).all() and (blocks[..., 3] <= 1).all()):
        raise ValueError("Invalid horn samples")
    valid = (blocks[..., 3] == 1).all(0)
    filtered = {}
    if compare_outputs:
        for mode in ("refracted", "mixed", "diffuse"):
            tag = "mixed" if mode == "mixed" else "thin"
            for k in (0, 1):
                a, b, meta = read(root, f"{tag}-416-184-0", 128, k, mode+"-rgb")
                if meta[2] != scale:
                    raise ValueError("Exposure changed between horn tests")
                # Align the previous 128px crop at (416,184) with (432,208).
                a, b = [horn_pair(z[24:88, 16:]) for z in (a, b)]
                valid &= (a[..., 9] == 1) & (a[..., 10] > .01)
                filtered[mode, k] = b[..., :3].astype(float)
    areas = [valid & m for m in (np.arange(64) < 32, np.arange(64) >= 32)]
    if not all(mask.any() for mask in areas):
        raise ValueError("Empty horn region")
    print("horn pixel counts", *(mask.sum() for mask in areas))
    for count in (32, 128, 256):
        pair = [blocks[:count, mask, :3].mean(1, dtype=float) @ Y for mask in areas]
        for name, v in zip(("tip", "base", "tip-base"), (*pair, pair[0]-pair[1])):
            print(count*256, name, "Y, SE, even, odd", *np.round([
                v.mean(), v.std(ddof=1)/np.sqrt(count), v[::2].mean(), v[1::2].mean()], 4))
        print(count*256, "tip/base display Y'", *np.round([
            (display(blocks[:count, m, :3].mean(0, dtype=float)*scale) @ Y).mean()*255
            for m in areas], 3))
    mean = blocks[..., :3].mean(0, dtype=float)
    np.savez(dst/"horn-65536.npz", foreground=mean, valid=valid)
    for name, img in [("raw", mean), *filtered.items()]:
        rgb = np.stack([img[m].mean(0) for m in areas])
        print(name, "tip/base Y and display Y'", *np.round(rgb @ Y, 3), *np.round([
            (display(img[m]*scale) @ Y).mean()*255 for m in areas], 3))
        print("linear RGB and fractions", np.column_stack((rgb, rgb/rgb.sum(1, keepdims=True))).round(3))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--frames", type=int, default=16)
    parser.add_argument("--horn", type=int, default=32)
    parser.add_argument("--compare", action="store_true",
                        help="Compare to exit-frame seeds 0 and 1, plus thin and mixed with --deep")
    parser.add_argument("--deep", action="store_true", help="Extend the two horn regions to 65536 spp")
    args = parser.parse_args()
    if any(n < 0 or n % 2 for n in (args.frames, args.horn)) or not (args.frames or args.horn):
        parser.error("Supply even block counts, with at least one positive count")
    if args.compare and not args.frames:
        parser.error("--compare requires whole frames")
    if args.deep and args.horn != 32:
        parser.error("--deep requires the first 32 horn blocks")
    dst = args.output or args.root
    dst.mkdir(parents=True, exist_ok=True)
    if args.frames:
        data, scale = load_blocks(args.root, 288, 0, 0, 288, 120000, args.frames)
        valid, halves = measure(f"dragon-{args.frames*256}", data, scale, dst, [1, 4, 9])
        y, x = np.mgrid[:288, :288]
        masks = {name: (x>=i) & (x<i+16) & (y>=j) & (y<j+12)
                 for name, i, j in (("back", 80, 127), ("head", 173, 90), ("neck", 190, 148))}
        regions(data, valid, halves, scale, masks)
        if args.compare:
            compare(args.root, data, valid, scale)
    if args.horn:
        left, scale = load_blocks(args.root, 900, 432, 208, 64, 130000, args.horn)
        right, other = load_blocks(args.root, 900, 496, 208, 64, 130000, args.horn)
        if scale != other:
            raise ValueError("Exposure changed between crops")
        data = np.concatenate((left, right), axis=2)
        valid, halves = measure(f"horn-{args.horn*256}", data, scale, dst, [1, 4])
        y, x = np.mgrid[208:272, 432:560]
        regions(data, valid, halves, scale, {
            "tip": (x>=436) & (x<468) & (y>=217) & (y<265),
            "base": (x>=496) & (x<528) & (y>=217) & (y<265)})
        if args.deep:
            deep_horn(args.root, data, scale, args.compare, dst)


if __name__ == "__main__":
    main()

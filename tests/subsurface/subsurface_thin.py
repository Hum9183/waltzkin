"""Separate clear environment paths from scattered light on the Dragon horn."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_boundary_audit import Y, read
from subsurface_images import display
from subsurface_rgb import denoise
from subsurface_spatial import bands, chroma, spatial_rms


def report(root, angle, seeds, executable, mixed=False):
    tag = f"thin-416-184-{angle}"
    y, x = np.mgrid[184:312, 416:544]
    valid = (x >= 436) & (x < 528) & (y >= 217) & (y < 265)
    for seed in seeds:
        data, _, _ = read(root, tag, 128, seed, "refracted-rgb")
        valid &= (data[..., 9] == 1) & (data[..., 10] > .01)
    groups = {"tip": valid & (x < 468), "base": valid & (x >= 496)}
    for name, mask in groups.items():
        if not mask.any():
            raise ValueError("No valid pixels in the selected horn area")
        print(angle, name, mask.sum(), "pixels, median normal chord (mm)",
              np.median(data[..., 10][mask])*10)

    def filter_rgb(rgb):
        return denoise(rgb.reshape(-1, 3), executable).reshape(rgb.shape)

    print("angle mode region clear_Y median_SSS_Y raw_Y' post_Y' raw_delta post_delta")
    for strategy in ("split", "rgb"):
        exits = ["refracted", "diffuse"]
        if mixed and strategy == "rgb":
            exits.append("mixed")
        rows = {name: [] for name in groups}
        for seed in seeds:
            for exit_name in exits:
                mode = exit_name + "-" + strategy
                test = f"mixed-416-184-{angle}" if exit_name == "mixed" else tag
                a, b, meta = read(root, test, 128, seed, mode)
                path = root / f"sss-rr-{test}-128-{seed}-{mode}"
                p = np.fromfile(path.with_suffix(".parts"), "<f4").reshape(128, 128, 11, 3)
                clear = np.fromfile(path.with_suffix(".clear"), "<f4").reshape(128, 128, 3)/256.
                np.testing.assert_allclose(a[..., :3], p.sum(-2), rtol=3e-5, atol=1e-6)
                np.testing.assert_allclose(a[..., 3:6], p[..., :8, :].sum(-2), rtol=3e-5, atol=1e-6)
                assert np.all((clear >= 0) & (clear <= p[..., 10, :]*1.0001))
                if mode.startswith("refracted"):
                    ref, coverage = clear, a[..., 9]
                    single = p[..., :6:2, :]
                else:
                    np.testing.assert_array_equal(clear, ref)
                    np.testing.assert_array_equal(a[..., 9], coverage)
                    if exit_name == "diffuse":
                        multiple = p[..., 1:6:2, :]
                    else:
                        # Only the first medium. A re-hit makes a new decision.
                        np.testing.assert_array_equal(p[..., :6:2, :], single)
                        np.testing.assert_array_equal(p[..., 1:6:2, :], multiple)
                raw, filtered = a[..., :3].astype(float), b[..., :3]
                np.testing.assert_array_equal(filter_rgb(raw), filtered)
                without = np.maximum(0, raw - clear)
                luma = lambda v: display(v.astype(float)*meta[2]) @ Y * 255
                pre, post = luma(raw), luma(filtered)
                delta_pre = pre - luma(without)
                delta_post = post - luma(filter_rgb(without))
                for name, mask in groups.items():
                    values = [(clear[mask] @ Y).mean(), np.median(a[..., 3:6][mask] @ Y),
                              pre[mask].mean(), post[mask].mean(),
                              delta_pre[mask].mean(), delta_post[mask].mean()]
                    rows[name].append(values)
        for index, exit_name in enumerate(exits):
            for name, values in rows.items():
                print(angle, exit_name + "-" + strategy, name, *np.mean(values[index::len(exits)], axis=0).round(3))


def brightness(root, k, mode, a, b, exposure, valid, executable):
    """Locate energy in the undenoised frame and isolate first-medium direct light."""
    path = root / f"sss-rr-exit-frame-288-{k}-{mode}.parts"
    parts = np.fromfile(path, "<f4").reshape(288, 288, 11, 3).astype(float)
    np.testing.assert_allclose(parts.sum(2), a[..., :3], rtol=4e-5, atol=1e-6)
    raw = a[..., :3][valid].astype(float)
    y = raw @ Y
    top = np.argsort(y)[-int(np.ceil(y.size * .01)):]
    direct = parts[valid][..., :4, :].sum(1) @ Y
    # Retain re-hits and surface lighting. Sum the remaining bins to avoid
    # cancellation at the brightest pixels, then run OIDN on the full crop.
    other = parts[..., 4:, :].sum(2)
    reduced = denoise(other.reshape(-1, 3), executable).reshape(other.shape)
    values = [y.mean(), (b[..., :3][valid] @ Y).mean(),
              100*y[top].sum()/y.sum(), 100*direct[top].sum()/y[top].sum(),
              (display(raw*exposure) @ Y).mean()*255,
              (display(reduced[valid].astype(float)*exposure) @ Y).mean()*255]
    print(mode, k, "Y before/after, top %, direct in top %, raw display, reduced display",
          *np.round(values, 3))


def frames(root, seeds, executable):
    """Measure each denoised image separately, without averaging the renders."""
    masks = [read(root, "exit-frame", 288, k, "refracted-rgb")[0][..., 9] for k in seeds]
    valid = np.min(masks, axis=0) == 1
    areas = [(slice(y, y+12), slice(x, x+16)) for x, y in ((80, 127), (173, 90), (190, 148))]
    assert all(valid[area].all() for area in areas)
    print("exit seed pixels windows mean_Y' back_GR head_GR neck_GR chroma_RMS")
    for mode in ("refracted-rgb", "mixed-rgb", "diffuse-rgb"):
        renders = []
        for k, coverage in zip(seeds, masks):
            a, b, meta = read(root, "exit-frame", 288, k, mode)
            np.testing.assert_array_equal(a[..., 9], coverage)
            brightness(root, k, mode, a, b, meta[2], valid, executable)
            srgb = display(b[..., :3].astype(float)*meta[2])
            gr = 255*(srgb[..., 1]-srgb[..., 0])
            sd = [gr[area].std() for area in areas]
            residual = bands(srgb[None], valid)
            values = [(srgb[valid] @ Y).mean()*255, *sd, spatial_rms(residual)[0]]
            print(mode, k, valid.sum(), residual.shape[1], *np.round(values, 3))
            renders.append(srgb)
        delta = chroma(renders[1]) - chroma(renders[0])
        squared = np.square(delta).sum(-1)
        changes = [np.sqrt(squared[area].mean()) for area in (valid, *areas)]
        print(mode, "paired chroma RMS, model back head neck", *np.round(changes, 3))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--oidn", type=Path, required=True)
    parser.add_argument("--mixed", action="store_true", help="Also check the mixed exit and 288px frames")
    args = parser.parse_args()
    for rotation in (0, 180):
        report(args.root, rotation, range(2), args.oidn.resolve(), args.mixed)
    if args.mixed:
        frames(args.root, range(2), args.oidn.resolve())

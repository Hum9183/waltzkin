"""Compare ear exit modes with a clipped environment and a directional light."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_ear import Y, read_pixels
from subsurface_images import display, save_rgb
from subsurface_rgb import denoise
from subsurface_spatial import bands, spatial_rms


def read(folder, yaw, seed, lighting):
    base = folder/f"sss-pinna-day-{yaw}-146688-320-256-{seed}.day"
    with base.open("rb") as stream:
        header = stream.readline().decode("ascii").strip()
        light = stream.readline().decode("utf8").strip()
        if header != f"WALTZKIN_EAR_1 146688 320 256 {seed}" or light != f"{yaw} {lighting}":
            raise ValueError(f"Wrong mesh, sampling or lighting in {base}")
        meta = np.array(stream.readline().split(), dtype=float)
        q = read_pixels(stream, 256)
    if meta.shape != (7,) or not np.isfinite(meta).all() or meta[0] <= 0:
        raise ValueError(f"Invalid lighting in {base}")
    beauty, clear, _, sss, trans, direct, sky, rehit = np.split(q[..., :24], 8, axis=-1)
    np.testing.assert_allclose(sss, direct+sky+rehit, rtol=1e-5)
    np.testing.assert_array_equal(clear[:, :, 0], clear[:, :, 1])
    if np.any(clear > trans*1.00001) or np.any(trans+sss > beauty*1.00001):
        raise ValueError("Inconsistent component totals")
    return meta, q


def analyze(folder, dest, oidn, lighting):
    dest.mkdir(parents=True, exist_ok=True)
    rows = {}
    reference = None
    for yaw in (0, 180):
        runs = [read(folder, yaw, k, lighting) for k in range(4)]
        for meta, pixels in runs:
            aligned = meta.copy()
            if yaw:
                aligned[[1, 3]] *= -1
            if reference is None:
                reference = aligned, pixels[:, :, 0, 24].copy()
            np.testing.assert_allclose(aligned, reference[0], atol=1e-6)
            np.testing.assert_array_equal(pixels[:, :, 0, 24], reference[1])
        print("yaw, scale, direction and lux", yaw, meta)
        scale = meta[0]
        data = np.stack([pixels for _, pixels in runs])
        del runs
        valid = data[..., 0, 25].min(0) == 1
        mm = reference[1]
        if not (mm[valid] > 0).all():
            raise ValueError("Missing opposite face")
        panels = {}
        for m, mode in [(1, "Diffuse"), (0, "Refracted")]:
            layers = data[..., m, :24].reshape(4, 320, 320, 8, 3)
            print(mode, "mean Y (Beauty, clear sky, SSS, transmission, direct SSS, sky SSS, re-hit SSS)")
            for mask in (valid, valid & (mm < 2), valid & (mm >= 6)):
                means = (layers[:, mask] @ Y).mean(1)
                avg = means.mean(0)
                print(mask.sum(), avg[[0, 1, 3, 4, 5, 6, 7]].round(5),
                      "Beauty by seed", means[:, 0].round(4),
                      "clear, SSS, specular %", (100*np.array([avg[1], avg[3], avg[0]-avg[3]-avg[4]])/avg[0]).round(3))

            def evaluate(rgb, label):
                pooled = rgb.mean(0)
                post = np.stack([denoise(a.reshape(-1, 3), oidn).reshape(a.shape)
                                 for a in [*rgb, pooled]])
                residual = bands(display(np.maximum(post.astype(float), 0)*scale), valid)
                spread = np.sqrt(residual[:4].var(0, ddof=1).sum(-1).mean())
                print(label, "OIDN chroma RMS (4 seeds, pooled)", spatial_rms(residual).round(3),
                      "seed variation", round(spread, 3))
                if label == "Beauty":
                    y = rgb[:, valid] @ Y
                    count = int(np.ceil(.01*y.shape[1]))
                    top = np.argsort(y, axis=1)[:, -count:]
                    bright = np.take_along_axis(y, top, axis=1)
                    share = bright.sum(1)/y.sum(1)
                    disk = np.take_along_axis(layers[:, valid, 5, :] @ Y, top, axis=1)
                    print("Top 1% share", share.round(4), "direct SSS in top", (disk.sum()/bright.sum()).round(4),
                          "pooled top share", (np.sort(y.mean(0))[-count:].sum()/y.mean(0).sum()).round(4),
                          "pooled raw / OIDN Y",
                          y.mean().round(4), (post[-1, valid] @ Y).mean().round(4))
                return post

            beauty = layers[..., 0, :]
            post = evaluate(beauty, "Beauty")
            # Subtract only the first-medium SSS disk estimate in linear RGB.
            # Secondary intersections, specular and transmission remain lit.
            minus = evaluate(np.maximum(beauty-layers[..., 5, :], 0), "Without direct SSS")

            def panel(label, image, alpha):
                matte = (1-alpha)*np.array([.014, .017, .023])/scale
                view = np.where(alpha > 0, image, 0)+matte
                panels.setdefault(label, []).append(view[:, 48:272])

            alpha = data[..., m, 25:26]
            panel("256-oidn", post[0], alpha[0])
            panel("256-raw", beauty[0], alpha[0])
            panel("1024-oidn", post[-1], alpha.mean(0))
            panel("1024-raw", beauty.mean(0), alpha.mean(0))
            panel("256-minus-direct-sss", minus[0], alpha[0])
        for label, pair in panels.items():
            rows.setdefault(label, []).append(np.hstack(pair))
        del data, layers, alpha, beauty
    for label, pair in rows.items():
        save_rgb(dest/f"ear-daylight-{label}.png", np.vstack(pair), scale)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--lighting", required=True, help="Expected lighting preset ID")
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--oidn", type=Path, default=Path("build/oidn/bin/oidnDenoise.exe"))
    args = parser.parse_args()
    analyze(args.folder, args.report, args.oidn.resolve(), args.lighting)

"""Compare statbench outputs. Run from the repository root with Python + NumPy."""
import sys
from pathlib import Path

import numpy as np


def display(rgb):
    # Eitai EV 14.03, knee 0.8, sRGB. Do all spatial averaging in linear space.
    x = np.maximum(rgb * (1000 * np.pi / 2.5 * 2**-14.03), 0)
    excess = np.maximum(x - .8, 0)
    y = np.minimum(x, .8) + .2 * excess / (excess + .2)
    return 255 * np.where(y > .0031308, 1.055 * y**(1/2.4) - .055, 12.92 * y)


def compare(mode, size, runs, regular=False, nfor=False):
    prefix = "regular" if regular else "stat"
    def files(spp, ext):
        return [Path("build") / f"{prefix}_{mode}_{size}_{i}_{spp}.{ext}" for i in range(runs)]

    def read(spp, ext):
        x = np.stack([np.fromfile(p, "<f4").reshape(size, size, 4) for p in files(spp, ext)])
        if not np.isfinite(x).all():
            raise ValueError(f"Invalid values in {ext}")
        x[x[..., 3] == 0] = 0
        return x

    full = read(256, "raw")
    mask = full[..., 3].max(axis=0) > 0
    interior = full[..., 3].min(axis=0)[mask] == 1
    print(prefix, mode, size, runs, mask.sum(), "pixels,", interior.sum(), "interior")
    linear = full[:, mask, :3].astype(float)
    reference_linear = (linear.sum(axis=0) - linear) / (runs - 1)
    reference = display(reference_linear)
    reference_variance = linear.var(axis=0, ddof=1).mean() / (runs - 1)
    print("spp method  luminance change % (SE)  noise  MAE   p99 abs error  linear RMSE*  ms  interior MAE  edge MAE")
    for spp in (32, 256):
        raw = read(spp, "raw")
        times = np.median([np.loadtxt(p) for p in files(spp, "time")], axis=0)
        methods = dict(zip(("raw", "oidn", "stat", "sym"), (0, *times)))
        if nfor:
            methods["nfor"] = np.median([np.loadtxt(p) for p in files(spp, "nfortime")])
        for ext, ms in methods.items():
            output = read(spp, ext)
            np.testing.assert_array_equal(output[..., 3], raw[..., 3])
            rgb = output[:, mask, :3].astype(float)
            lum = np.array([.2126, .7152, .0722])
            ratio = 100 * ((rgb.sum(axis=1) @ lum) /
                           (raw[:, mask, :3].sum(axis=1, dtype=float) @ lum) - 1)
            if ext == "sym":
                np.testing.assert_allclose(rgb.sum(axis=1), raw[:, mask, :3].sum(axis=1, dtype=float), rtol=1e-6)
            if ext == "nfor":
                print("NFOR negative RGB fraction", (rgb < 0).mean(), "min", rgb.min(),
                      "clamped brightness change %", (100 * ((rgb.clip(min=0).sum(axis=1) @ lum) /
                       (raw[:, mask, :3].sum(axis=1, dtype=float) @ lum) - 1)).mean())
            y = display(rgb)
            noise = np.sqrt(y.var(axis=0, ddof=1).mean())
            errors = np.abs(y - reference)
            mse = ((rgb - reference_linear)**2).mean() - reference_variance
            def mae(region):
                return errors[:, region].mean() if region.any() else float("nan")
            print(f"{spp:3} {ext:4} {ratio.mean():+.3f} ({ratio.std(ddof=1)/np.sqrt(runs):.3f})"
                  f"  {noise:.3f}  {errors.mean():.3f}  {np.percentile(errors,99):.3f}  {np.sqrt(max(0,mse)):.3f}  {ms:.1f}"
                  f"  {mae(interior):.3f}  {mae(~interior):.3f}")


if __name__ == "__main__":
    if len(sys.argv) < 4 or sys.argv[4:] not in ([], ["regular"], ["regular", "nfor"]) or int(sys.argv[3]) < 2:
        sys.exit("statbench.py glass|opaque SIZE RUNS>=2 [regular [nfor]]")
    compare(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), len(sys.argv) >= 5, len(sys.argv) == 6)

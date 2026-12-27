"""Compare 64 full paths with 32 full paths plus 640 first-flight attempts."""
import argparse
from pathlib import Path
import numpy as np

from subsurface_cap import encode, load_pairs
from subsurface_cap_rays import report


def load_flights(log, count, spp, pixels):
    rows = [line.split() for line in log.read_text(encoding="utf-8-sig").splitlines()
            if line.startswith("FLIGHT ")]
    if len(rows) != count or any(int(r[3]) != spp for r in rows):
        raise ValueError("Unexpected flight batch")
    files = [log.with_name(f"flight-{r[1]}.bin") for r in rows]
    if len(set(files)) != count:
        raise ValueError("Repeated batch")
    return (np.stack([np.fromfile(f, "<f4").reshape(pixels, 3) for f in files]).astype(float),
            np.mean([float(r[2]) for r in rows]))


def main(args):
    datasets = [load_pairs(p) for p in args.pairs]
    raw, _, exposure, _ = datasets[0]
    if raw.shape[1] != 64 or any(a.shape != raw.shape or e != exposure for a, _, e, _ in datasets):
        raise ValueError("Expected matching sets of 64 frames")
    mask = np.logical_and.reduce([m for _, m, _, _ in datasets])
    refs = np.mean([a[:, :, mask, :3].mean(axis=1, dtype=float)
                    for a, _, _, _ in datasets[1:]], axis=0)
    targets = encode(np.stack([refs.mean(axis=0), *refs]), exposure)
    check, _, _, times = load_pairs(args.timing)
    np.testing.assert_array_equal(check, raw[:, :check.shape[1]])
    off, on = raw[..., :3].astype(float)
    size = on.shape[1]
    first = np.stack([np.fromfile(args.rays/f"cap-rays-{i}.bin", "<f4").reshape(size, 4, 3)[:, 0]
                      for i in range(args.seed, args.seed+64)]).astype(float)/32
    a, ta = load_flights(args.large, 64, 256, size)
    b, tb = load_flights(args.small, 32, 128, size)
    extra = (a[::2]+a[1::2]+b)/640
    residual = on-first
    if np.any(residual < -2e-5*np.maximum(on, 1)) or not np.isfinite(extra).all() or np.any(extra < 0):
        raise ValueError("Invalid contribution or mismatched seeds")
    split = np.maximum(residual[::2], 0)+(first[::2]+20*extra)/21
    print("pixels", mask.sum(), "seconds off/on/split", *list(2*times.mean(axis=1)),
          times[1].mean()+2*ta+tb)
    print("first vs extra mean", first[:, mask].mean(), extra[:, mask].mean())
    frames = [("off64", (off[::2]+off[1::2])/2), ("on64", (on[::2]+on[1::2])/2),
              ("split", split), ("on32", on[::2])]
    report(frames, exposure, mask, targets, None, color_check=True)
    if args.oidn:
        print("OIDN")
        report(frames, exposure, mask, targets, args.oidn, color_check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("pairs", nargs=3, type=Path)
    for name in ("timing", "rays", "large", "small"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--seed", type=int, default=853102)
    parser.add_argument("--oidn", type=Path)
    np.set_printoptions(precision=3)
    main(parser.parse_args())

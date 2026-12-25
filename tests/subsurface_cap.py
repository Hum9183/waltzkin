"""Paired linear and display statistics for --sss-cap logs (NumPy)."""
from pathlib import Path
import numpy as np
from subsurface_images import display as encode_display
from subsurface_rgb import denoise


def encode(beauty, exposure):
    return 255*encode_display(beauty*exposure)


def display_report(beauty, exposure):
    display = encode(beauty, exposure)
    for data in (display, display[..., 1]-display[..., 0]):
        var = data.var(axis=1, ddof=1).reshape(2, -1).mean(axis=1)
        print("sd", np.sqrt(var), "var%", round(100*var[1]/var[0], 2))


def load_pairs(log):
    timing = {}
    for line in log.read_text(encoding="utf-8-sig").splitlines():
        if line.startswith("IMAGE "):
            _, run, mode, sec, stops = line.split()
            timing[int(run), int(mode)] = float(sec)
            exposure = float(stops)
    count = len(timing)//2
    if count < 2 or len(timing) != 2*count:
        raise ValueError("Incomplete run")
    times = np.array([[timing[i, j] for i in range(count)] for j in range(2)])
    raw = np.array([[np.fromfile(log.with_name(f"cap-{log.stem[3:]}-{i}-{j}.bin"),
                                 dtype="<f4").reshape(-1, 7) for i in range(count)] for j in range(2)])
    mask = (raw[..., 6] >= 0).all(axis=(0, 1))
    if not mask.any() or not np.isfinite(raw).all():
        raise ValueError("Invalid image")
    return raw, mask, exposure, times


def report(log, oidn):
    raw, mask, exposure, times = load_pairs(log)
    count = raw.shape[1]
    print(log.stem, "Soft Clip, RGB then G-R")
    if oidn:
        filtered = np.array([[denoise(frame[:, :3], oidn) for frame in mode] for mode in raw])
        print("OIDN + Soft Clip 32 spp")
        display_report(filtered[:, :, mask].astype(float), exposure)
    pixels = raw[:, :, mask, :6].astype(float)
    beauty, sss = pixels[..., :3], pixels[..., 3:]
    # Subtraction after float32 storage can lose the entire specular residual.
    error = abs((beauty-sss)[0] - (beauty-sss)[1])
    if np.any(error > 8*np.finfo("f4").eps*np.maximum(1, abs(beauty).max(axis=0))):
        raise ValueError("Non-SSS component changed")
    dx = (sss[1]-sss[0]).mean(axis=1)
    print(log.stem, "RGB change", dx.mean(axis=0), "SE", dx.std(axis=0, ddof=1)/np.sqrt(count))
    if count % 4 == 0 and count >= 8:
        for group in (2, 4):
            pooled = beauty.reshape(2, count//group, group, -1, 3).mean(axis=2)
            print("pooled spp", 32*group)
            display_report(pooled, exposure)
    display = encode(beauty, exposure)

    cost = times[1].mean()/times[0].mean()
    print(log.stem, count, mask.sum(), "seconds", times.mean(axis=1), "ratio", round(cost, 4))
    for label, data in (("SSS Y", sss @ [.2126,.7152,.0722]), ("Beauty Y", beauty @ [.2126,.7152,.0722]),
                        ("display RGB", display), ("G-R", display[...,1]-display[...,0])):
        var = data.var(axis=1, ddof=1).reshape(2,-1).mean(axis=1)
        means = data.reshape(2, count, -1).mean(axis=2)
        delta = means[1]-means[0]
        ratio = var[1]/var[0]
        print(label, "means", means.mean(axis=1), "delta SE", round(delta.std(ddof=1)/np.sqrt(count),6),
              "sd", np.sqrt(var), "var%", round(100*ratio,2), "time adj%", round(100*ratio*cost,2))


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument("--oidn", type=Path)
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    for log in args.logs:
        report(log, args.oidn)

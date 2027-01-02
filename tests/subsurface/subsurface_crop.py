"""Compare center crops of a 900px render across independent seeds."""
import argparse
from pathlib import Path

import numpy as np
from subsurface_images import display, save_pair
from subsurface_rgb import denoise


def box(x, width):
    a = np.pad(x, ((0, 0), (1, 0), (1, 0))).cumsum(1).cumsum(2)
    w = width
    return (a[:, w:, w:] - a[:, :-w, w:] - a[:, w:, :-w] + a[:, :-w, :-w]) / (w*w)


def metrics(a):
    def sd(z, width):
        start = 16 - width//2
        windows = box(z, width)[:, start:start+64, start:start+64]
        return np.sqrt(windows.var(0, ddof=1).mean())

    lum = display(a) @ [.2126, .7152, .0722] * 255
    green = 100*a[..., 1] / np.maximum(1e-10, a.sum(-1))
    return [*(sd(green, w) for w in (1, 7, 31)), sd(lum, 1), sd(lum, 31),
            lum[:, 16:80, 16:80].mean()]


def report(args, name, x):
    assert len(x) in (2, 4) and x.shape[1:] == (96, 96, 3) and np.isfinite(x).all()
    x = np.maximum(x.astype(float), 0)
    f = np.stack([denoise(a.reshape(-1, 3), args.oidn.resolve()).reshape(a.shape)
                  for a in x]).astype(float)
    f = np.maximum(f, 0)
    save_pair(args.folder/(name+".png"), np.stack([x[:1], f[:1]], 1).reshape(1, 2, -1, 3),
              args.exposure)
    for label, a in (("raw", x), ("OIDN", f)):
        print(name, label, np.round(metrics(a*args.exposure), 4))
        linear = a[:, 16:80, 16:80] @ [.2126, .7152, .0722]
        print("linear Y per seed", np.round(linear.mean((1, 2))*args.exposure, 4))
    return f


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("folder", type=Path)
    parser.add_argument("--exposure", required=True, type=float)
    parser.add_argument("--oidn", required=True, type=Path)
    parser.add_argument("--references", action="store_true")
    parser.add_argument("--second", type=Path, help="Independent four-run variant 3 directory")
    args = parser.parse_args()
    print("green SD 1/7/31, display Y' SD 1/31, display Y' mean")
    for i in (0, 1, 2, 3, 5, 7):
        paths = sorted(args.folder.glob(f"crop-{i}-*.bin"))
        if paths:
            a = np.stack([np.fromfile(p, "<f4").reshape(96, 96, 7) for p in paths])
            print(i, "coverage", (a[:, 16:80, 16:80, 6] >= 0).mean())
            first = report(args, str(i), a[..., :3])
            if i == 3 and args.second:
                assert args.second.resolve() != args.folder.resolve()
                b = np.stack([np.fromfile(p, "<f4").reshape(96, 96, 7)[..., :3]
                              for p in sorted(args.second.glob("crop-3-*.bin"))])
                assert len(a) == len(b) == 4
                second = report(args, "repeat", b)
                report(args, "pool", np.stack([a[..., :3], b]).mean(1, dtype=float))
                print("split", np.round(metrics(np.stack([first, second]).mean(1)*args.exposure), 4))
    if args.references:
        import mitsuba as mi
        for name in ("ar", "cy"):
            report(args, name, np.stack([np.array(mi.Bitmap(str(args.folder/f"{name}{i}.exr")))[..., :3]
                                         for i in range(4)]))


if __name__ == "__main__":
    main()

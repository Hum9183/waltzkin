"""Measure spatial color fluctuations in repeated square --sss-orders captures."""
import argparse
from math import isqrt
from pathlib import Path

import numpy as np
from numpy.lib.stride_tricks import sliding_window_view
from subsurface_orders import read
from subsurface_exit_display import load
from subsurface_images import display
from subsurface_rgb import denoise


def measure(logs, oidn, scales, boundary):
    terms, sss, beauty, mask, exposure = read(logs)
    side = isqrt(mask.size)
    windows = (1, 3, 5, 7)
    valid = mask & (beauty.mean(axis=0).sum(axis=-1) > 0.03)
    if boundary:
        pairs = []
        shared = []
        assert len(boundary) <= len(logs)
        for path, block in zip(boundary, np.split(beauty, len(logs))):
            exp, covered, rgb, _, _ = load(path)
            assert exp == exposure and len(rgb) % 8 == 0 and len(rgb) <= len(block)
            valid &= covered
            pairs.append(rgb*exp)
            shared.append(block[:len(rgb)])
    y, x = np.where(sliding_window_view(valid.reshape(side, side), (7, 7)).all(axis=(-1, -2)))
    assert len(y)
    print("common centers", len(y))

    def stats(rgb):
        view = display(rgb)*255
        print("display Y' SD", np.sqrt((view @ [.2126, .7152, .0722]).reshape(
            -1, side, side)[:, y+3, x+3].var(axis=0, ddof=1).mean()))
        fields = (view[..., 1]-view[..., 0],
                  100*rgb[..., 1]/np.maximum(rgb.sum(axis=-1), 1e-12))
        for label, field in zip(("G-R", "g%"), fields):
            blocks = sliding_window_view(field.reshape(-1, side, side), (7, 7), axis=(1, 2))[:, y, x]
            values = []
            for w in windows:
                start = (7-w)//2
                avg = blocks[..., start:start+w, start:start+w].mean(axis=(-1, -2))
                values.append(np.sqrt(avg.var(axis=0, ddof=1).mean()))
            print(label, *("%.5f" % v for v in values))

    def pool(a):
        assert len(a) >= 16 and len(a) % 8 == 0
        return a.reshape(-1, 8, mask.size, 3).mean(axis=1)

    b = pool(beauty)
    if boundary:
        for name, images in zip(("separate", "shared", "shared+SNEE"),
                                (*np.concatenate(pairs).transpose(1, 0, 2, 3), np.concatenate(shared))):
            frames = pool(images)
            print(name, len(frames), "raw")
            stats(frames)
            print(name, "OIDN")
            stats(np.maximum(np.stack([denoise(f/exposure, oidn) for f in frames]), 0)*exposure)
        return
    if scales:
        for scale in [None, *scales]:
            filtered = np.stack([denoise(frame/exposure, oidn, input_scale=scale)
                                 for frame in b])*exposure
            print("scale", scale, "mean RGB", filtered[:, valid].mean(axis=(0, 1)))
            stats(np.maximum(filtered, 0))
        print("raw mean RGB", b[:, valid].mean(axis=(0, 1)))
        return
    single, retained, other, added, removed = map(pool, terms.transpose(2, 0, 1, 3))
    residual = pool(sss)-single-retained-added-other
    for name, part in (("baseline", None), ("SNEE off", added-removed),
                       ("single", single), ("consecutive", retained+added),
                       ("other", other), ("residual", residual), ("surface", b-pool(sss))):
        frames = b if part is None else b-part
        if part is not None and name != "SNEE off":
            frames = frames+part.mean(axis=0)
        frames = np.maximum(frames, 0)
        print(name, "raw")
        stats(frames)
        filtered = np.stack([denoise(frame/exposure, oidn) for frame in frames])*exposure
        print(name, "OIDN")
        stats(np.maximum(filtered, 0))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--oidn", required=True, type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--scales", type=float, nargs="+")
    group.add_argument("--boundary", type=Path, nargs="+")
    args = parser.parse_args()
    measure([p.resolve() for p in args.logs], args.oidn.resolve(), args.scales, args.boundary)

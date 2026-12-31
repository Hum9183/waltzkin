"""Measure spatial color structure in matched linear RGB renders, one frame at a time."""
import argparse
from pathlib import Path

import numpy as np
from subsurface_crop import box
from subsurface_images import display
from subsurface_rgb import denoise


def chroma(srgb):
    # D65-referenced CIELAB a*, b* after the common display transform.
    linear = np.where(srgb <= .04045, srgb/12.92, ((srgb+.055)/1.055)**2.4)
    xyz = linear @ np.array([[.4124564, .2126729, .0193339],
                             [.3575761, .7151522, .1191920],
                             [.1804375, .0721750, .9503041]])
    t = xyz/[.95047, 1., 1.08883]
    d = 6/29
    x, y, z = np.moveaxis(np.where(t > d**3, np.cbrt(t), t/(3*d*d)+4/29), -1, 0)
    return np.stack([500*(x-y), 200*(y-z)], axis=-1)


def bands(srgb, mask):
    # Both squares must lie entirely inside the projected model. Include
    # gradients, material changes and shape detail as seen in a single image.
    valid = box(mask[None].astype(float), 17)[0] == 1
    if not valid.any():
        raise ValueError("No fully covered 17px windows")
    ab = chroma(srgb)
    return np.stack([(box(c, 5)[:, 6:-6, 6:-6]-box(c, 17))[:, valid]
                     for c in np.moveaxis(ab, -1, 0)], axis=-1)


def spatial_rms(residual):
    return np.sqrt(np.square(residual).sum(-1).mean(1))


def describe(name, images, mask, multiplier, reference=None):
    srgb = display(np.maximum(images.astype(float), 0)*multiplier)
    residual = bands(srgb, mask)
    rms = spatial_rms(residual)
    print(name, "windows", residual.shape[1], "chroma RMS", rms.round(4), "median", np.median(rms))
    if reference is not None:
        error = spatial_rms(residual-reference)
        print("Spatial difference from reference", error.round(4), "median", np.median(error))
    if len(images) > 1:
        print("Band variation across seeds", np.sqrt(residual.var(0, ddof=1).sum(-1).mean()))
    if mask.shape == (288, 288):
        gr = 255*(srgb[..., 1]-srgb[..., 0])
        for x, y in ((80, 127), (173, 90)):
            if mask[y:y+12, x:x+16].all():
                sd = gr[:, y:y+12, x:x+16].std((1, 2))
                print("G-R SD", x, y, sd.round(3), "median", np.median(sd))
    return residual


def measure(raw, mask, multiplier, program, reference=None):
    if mask.ndim != 2 or mask.shape[0] != mask.shape[1] or mask.shape[0] < 17:
        raise ValueError("Expected a square mask at least 17 pixels wide")
    for frames in (raw, reference):
        if frames is None:
            continue
        if frames.ndim != 4 or frames.shape[1:] != (*mask.shape, 3) or not len(frames):
            raise ValueError("Expected square RGB images and matching mask")
        if not np.isfinite(frames).all() or frames.min() < 0:
            raise ValueError("Expected finite, nonnegative linear radiance")

    def filtered(image):
        return denoise(image.reshape(-1, 3), program).reshape(image.shape)

    post = np.stack([filtered(a) for a in raw])
    average = filtered(raw.astype(float).mean(0))
    target = None
    if reference is not None:
        ref = filtered(reference.astype(float).mean(0))
        target = describe("reference OIDN", ref[None], mask, multiplier)
    describe("raw", raw, mask, multiplier)
    describe("OIDN", post, mask, multiplier, target)
    describe("pooled OIDN", average[None], mask, multiplier, target)
    return post, average


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mask", type=Path, help="Boolean mask in NPY format")
    parser.add_argument("renders", type=Path, nargs="+", help="Linear RGB NPY images, same camera and settings")
    parser.add_argument("--reference", type=Path, nargs="+", help="Disjoint equal-spp linear RGB NPY images")
    parser.add_argument("--oidn", type=Path, default=Path("build/oidn/bin/oidnDenoise.exe"))
    parser.add_argument("--multiplier", type=float, default=.0751205906272)
    args = parser.parse_args()
    if args.reference and {x.resolve() for x in args.renders} & {x.resolve() for x in args.reference}:
        parser.error("Reference images must be independent of the test images")
    reference = np.stack([np.load(x) for x in args.reference]) if args.reference else None
    measure(np.stack([np.load(x) for x in args.renders]), np.load(args.mask).astype(bool),
            args.multiplier, args.oidn.resolve(), reference)

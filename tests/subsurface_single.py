"""Separate single-scatter direct light by boundary history in --sss-orders runs."""
from pathlib import Path
import argparse

import numpy as np

from subsurface_orders import LUMA, read


def report(paths, single, direct, sss):
    def center(x):
        return x-x.mean(axis=0)

    targets = [center(t) for t in (single, direct, sss)]
    print("before after facet | mean variance SD | covariance shares % single direct SSS")
    for label, t in zip(("single", "direct", "SSS"), targets):
        print(label, "variance", (t*t).sum()/(len(t)-1)/t.shape[1])
    for label, values in paths:
        delta = center(values)
        var = delta.var(axis=0, ddof=1).mean()
        ratios = [(delta*t).sum()*100/(t*t).sum() if t.any() else np.nan for t in targets]
        print(label, f"{values.mean():.8g} {var:.8g} {np.sqrt(var):.8g}", *np.round(ratios, 5))


def analyze(logs):
    terms, sss, _, mask, exposure = read(logs)
    n = len(terms)//len(logs)
    data = np.stack([
        np.fromfile(log.with_name(f"single-{log.stem}-{i}-1.bin"), "<f4").reshape(-1, 8, 3)
        for log in logs for i in range(n)
    ]).astype(float)*exposure/32
    assert np.isfinite(data).all() and data.min() >= 0
    single = terms[:, :, 0]
    np.testing.assert_allclose(data.sum(axis=2), single, rtol=1e-5, atol=1e-7)
    direct = terms[:, :, :4].sum(axis=2)
    for name, axis in [("Y", LUMA), ("G-R", np.array([-1., 1., 0.]))]:
        print(name)
        bins = data[:, mask] @ axis
        targets = [t[:, mask] @ axis for t in (single, direct, sss)]
        groups = [(f"{i//4} {i//2%2} {'later' if i%2 else 'first'}", bins[..., i]) for i in range(8)]
        strict = bins[..., 0]+bins[..., 1]
        eligible = bins[..., 0]+bins[..., 4]
        report(groups+[("no reflections", strict), ("eligible", eligible),
                       ("all single", targets[0])], *targets)
        # Check sensitivity to a single bright pixel across the whole ensemble.
        centered = targets[0]-targets[0].mean(axis=0)
        peak = np.argmax((centered**2).sum(axis=0))
        keep = np.arange(centered.shape[1]) != peak
        if keep.any():
            print("Omit highest single variance pixel", np.flatnonzero(mask)[peak])
            report([("no reflections", strict[:, keep]), ("eligible", eligible[:, keep])],
                   *(t[:, keep] for t in targets))
        for i in range(len(logs)):
            block = slice(i*n, (i+1)*n)
            print("Block", i)
            report([("no reflections", strict[block]), ("eligible", eligible[block])],
                   *(t[block] for t in targets))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    analyze([p.resolve() for p in parser.parse_args().logs])

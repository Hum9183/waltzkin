"""Select a global SNEE profile from sparse paired renders, then replay held-out frames."""
from pathlib import Path
import argparse
from time import perf_counter

import numpy as np

from subsurface_convergence import LUMA
from subsurface_images import display


def read_pair(folder, prefix, index):
    name = f"{prefix}-{index}"
    pair = np.stack([np.fromfile(folder/f"{name}-{k}.bin", "<f4").reshape(-1, 7)
                     for k in range(2)])
    delta = np.fromfile(folder/f"delta-{name}-1.bin", "<f4").reshape(-1, 2, 3)/32
    assert np.isfinite(pair).all() and np.isfinite(delta).all() and pair[..., :6].min() >= 0
    assert np.array_equal(pair[0, :, 6], pair[1, :, 6])
    assert np.allclose(pair[1, :, 3:6]+delta[:, 1], pair[0, :, 3:6]+delta[:, 0],
                       atol=1e-6, rtol=2e-6)
    return pair


def variance(pair, exposure, linear=False):
    # Estimate variance from two independent observations per method.
    valid = (pair[..., 6] >= 0).all(axis=(0, 1))
    if linear:
        y = pair[:, :, valid, 3:6] @ LUMA
        return np.mean((y[1]-y[0])**2, axis=1)*.5
    shown = display(pair[:, :, valid, :3].astype(float)*exposure)
    return np.mean((shown[1]-shown[0])**2, axis=(1, 2))*.5


def analyze(log, stops=0):
    rows = [r.split() for r in log.read_text(encoding="ascii", errors="replace").splitlines() if r.startswith(("IMAGE ", "PILOT "))]
    exposure = float(rows[0][-1])
    blocks = len(rows)//22
    assert blocks >= 2 and len(rows) == blocks*22
    sparse = np.full((blocks*2, 2), np.nan)
    extra = np.full((blocks*2,), np.nan)
    full = np.full((blocks*8, 2), np.nan)
    for kind, index, mode, t, exp in rows:
        assert float(exp) == exposure
        if kind == "PILOT" and int(index) >= 2*blocks:
            assert mode == "0"
            extra[int(index)-2*blocks] = float(t)
        else:
            (sparse if kind == "PILOT" else full)[int(index), int(mode)] = float(t)
    assert (extra > 0).all() and (sparse > 0).all() and (full > 0).all()
    view = exposure*2.**stops
    scaled, matched, linear, overhead, extended, linear_cost = [], [], [], [], [], []
    for j in range(blocks):
        indices = range(2*j, 2*j+2)
        pair = np.stack([read_pair(log.parent, "pilot", i) for i in indices])
        ordinary = np.stack([np.fromfile(log.parent/f"pilot-{2*blocks+i}-0.bin", "<f4").reshape(-1, 7)
                             for i in indices])
        assert np.isfinite(ordinary).all() and ordinary[..., :6].min() >= 0
        cost = sparse[2*j:2*j+2].sum(axis=0)
        start = perf_counter()
        score = variance(pair, view)*cost
        scaled.append(int(score[1] < score[0]))
        overhead.append(cost.sum()+perf_counter()-start)

        start = perf_counter()
        pair[:, 0, :, :6] = (pair[:, 0, :, :6]+ordinary[:, :, :6])*.5
        pair[:, 0, :, 6] = np.minimum(pair[:, 0, :, 6], ordinary[:, :, 6])
        cost[0] += extra[2*j:2*j+2].sum()
        common = cost.sum()+perf_counter()-start
        start = perf_counter()
        direct = variance(pair, view)
        matched.append(int(direct[1] < direct[0]))
        extended.append(common+perf_counter()-start)
        start = perf_counter()
        energy = variance(pair, view, linear=True)
        linear.append(int(energy[1] < energy[0]))
        linear_cost.append(common+perf_counter()-start)
        print(f"pilot {j} scaled {score[1]/score[0]:.3f} matched {direct[1]/direct[0]:.3f} "
              f"time ratio {cost[1]/cost[0]:.3f} linear {energy[1]/energy[0]:.3f}")
    # Selection is frozen before opening any evaluation images.
    frames = np.stack([read_pair(log.parent, "eval", i) for i in range(blocks*8)])
    mask = (frames[:, 0, :, 6] >= 0).all(axis=0)
    assert set(frames[0, 0, mask, 6]) == set(range(12))
    frames = frames[:, :, mask, :6].astype(float)
    frames[..., :3] *= view
    frames[..., 3:] *= exposure
    # Diagnostic only. Use every valid pixel and vary spp without changing
    # the 2:1 ratio of ordinary to guided samples used for selection.
    for n in (1, 2, 4):
        estimates = []
        for mode, count in enumerate((2*n, n)):
            averaged = frames[:, mode, :, :3].reshape(-1, count, mask.sum(), 3).mean(axis=1)
            estimates.append(np.sqrt(display(averaged).var(axis=0, ddof=1).mean())*255)
        print(f"dense {64*n}/{32*n} displaySD {estimates[0]:.3f} {estimates[1]:.3f}")
    baseline = full[:, 0].sum()
    for label, modes, charges in [("ordinary", [0]*blocks, [0]*blocks),
                                  ("guided", [1]*blocks, [0]*blocks),
                                  ("scaled", scaled, overhead),
                                  ("matched", matched, extended),
                                  ("linear", linear, linear_cost),
                                  ("cached", [matched[0]]*blocks, [extended[0]]+[0]*(blocks-1))]:
        spent = 0.
        outputs, diffs, counts, luminance = [], [], [], []
        for j, mode in enumerate(modes):
            section = slice(8*j, 8*j+8)
            spent += charges[j]
            target = full[:section.stop, 0].sum()
            elapsed = spent+full[section, mode].cumsum()
            n = 1+np.abs(elapsed-target).argmin()
            spent = elapsed[n-1]
            counts.append(n)
            data = frames[section]
            outputs.append(display(data[:n, mode, :, :3].mean(axis=0))*255)
            luminance.append(data[:n, mode, :, 3:].mean(axis=0) @ LUMA)
            diffs.extend((data[:, mode, :, 3:]-data[:, 0, :, 3:]).mean(axis=1) @ LUMA)
        sd = np.sqrt(np.var(outputs, axis=0, ddof=1).mean())
        y_sd = np.sqrt(np.var(luminance, axis=0, ddof=1).mean())
        # Check whether a single block dominates the linear metric.
        loo = [np.sqrt(np.var(np.delete(luminance, i, axis=0), axis=0, ddof=1).mean())
               for i in range(blocks)] if blocks > 2 else [np.nan]
        se = np.std(diffs, ddof=1)/np.sqrt(len(diffs))
        print(f"{label} on {sum(modes)} cost {sum(charges)/baseline:.4f} spp {32*np.mean(counts):.1f} budget {spent/baseline:.4f} "
              f"displaySD {sd:.3f} deltaY {np.mean(diffs):+.7g} SE {se:.7g} "
              f"linearSD {y_sd:.5g} omit {min(loo):.5g} {max(loo):.5g}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--stops", type=float, default=0, help="Display offset only")
    args = parser.parse_args()
    analyze(args.log, args.stops)

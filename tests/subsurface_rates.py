"""Compare depth-thinned SNEE schedules at measured, nearly equal frame budgets."""
from pathlib import Path
import sys

import numpy as np

from subsurface_images import display
from subsurface_convergence import LUMA


def analyze(log):
    rows = [s.split() for s in log.read_text().splitlines()]
    rates = {int(r[1]): tuple(map(float, r[2:])) for r in rows if r[:1] == ["RATE"]}
    frames = [r for r in rows if r[:1] == ["IMAGE"]]
    modes = len(rates)
    runs = len(frames)//modes
    assert runs >= 16 and runs % 8 == 0 and rates[0] == (0, 0, 0)
    assert sorted((int(r[1]), int(r[2])) for r in frames) == list(np.ndindex(runs, modes))
    seconds = np.empty((runs, modes))
    exposure = float(frames[0][4])
    for _, i, mode, sec, exp in frames:
        seconds[int(i), int(mode)] = float(sec)
        assert float(exp) == exposure and float(sec) > 0
    for i in range(runs):
        for k in range(modes):
            name = f"rate-{i}-{k}.bin"
            frame = np.fromfile(log.parent/name, "<f4").reshape(-1, 7)
            if not i and not k:
                slot = frame[:, 6].copy()
                valid = slot >= 0
                y = np.empty((modes, runs, len(slot)))
                beauty = np.empty((*y.shape, 3), dtype=np.float32)
            assert np.isfinite(frame).all() and frame[:, :6].min() >= 0
            valid &= frame[:, 6] == slot
            if not k:
                baseline = frame
            else:
                delta = np.fromfile(log.parent/("delta-"+name), "<f4").reshape(-1, 2, 3)/32
                assert np.isfinite(delta).all()
                assert np.allclose(frame[:, 3:6]+delta[:, 1], baseline[:, 3:6]+delta[:, 0],
                                   atol=1e-6, rtol=2e-6)
                disabled = (slot >= 0) & (frame[:, 6] == slot) & (np.array(rates[k])[(slot//4).astype(int)] == 0)
                assert np.array_equal(frame[disabled], baseline[disabled])
            y[k, i] = exposure*(frame[:, 3:6] @ LUMA)
            beauty[k, i] = frame[:, :3]
    assert set(slot[valid]) == set(range(12))
    times = seconds.mean(axis=0)
    # Carry sub-frame budget remainders across blocks. Never use pixel values
    # to decide how many renders to include.
    blocks = runs//8
    elapsed = seconds.reshape(blocks, 8, modes).cumsum(axis=1)
    sizes = np.empty((blocks, modes), dtype=int)
    used = np.zeros(modes)
    for j, block in enumerate(elapsed):
        target = used[0]+block[-1, 0]
        sizes[j] = np.abs(used+block-target).argmin(axis=0)+1
        used += block[sizes[j]-1, np.arange(modes)]
    print("pixels", valid.sum(), "blocks", blocks)
    print("rates sec spp budgetRatio group Y0 delta SE z equalTimeY displaySD omitMin omitMax fixedSD")
    for k in range(modes):
        shown = np.stack([display(beauty[k, 8*j:8*j+n].mean(axis=0, dtype=float)*exposure)*255
                          for j, n in enumerate(sizes[:, k])])
        fixed = display(beauty[k].reshape(blocks, 8, -1, 3).mean(axis=1, dtype=float)*exposure)*255
        # Leave one time block out to check sensitivity to a few bright samples.
        centered = shown-shown.mean(axis=0)
        omitted = (np.sum(centered**2, axis=0)-blocks/(blocks-1)*centered**2)/(blocks-2) if blocks > 2 else None
        for group in range(-1, 3):
            mask = valid if group < 0 else valid & (slot//4 == group)
            base = y[0][:, mask]
            test = y[k][:, mask]
            diff = (test-base).mean(axis=1)
            se = diff.std(ddof=1)/np.sqrt(runs)
            ratio = np.sqrt(test.var(axis=0).mean()/base.var(axis=0).mean()*times[k]/times[0])
            sd = np.sqrt(shown[:, mask].var(axis=0, ddof=1).mean())
            fixed_sd = np.sqrt(fixed[:, mask].var(axis=0, ddof=1).mean())
            loo = np.sqrt(omitted[:, mask].mean(axis=(1, 2))) if omitted is not None else np.array([np.nan])
            print("/".join(f"{v:g}" for v in rates[k]), f"{times[k]:.4f}",
                  32*sizes[:, k].mean(), f"{used[k]/used[0]:.3f}", group,
                  *(f"{v:.6g}" for v in (base.mean(), diff.mean(), se,
                                          diff.mean()/se if se else 0, ratio, sd, loo.min(), loo.max(), fixed_sd)))


if __name__ == "__main__":
    analyze(Path(sys.argv[1]))

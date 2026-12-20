"""Pool independent --sss-snee runs and check spatially repeatable differences."""
from pathlib import Path
import sys

import numpy as np

from subsurface_images import display, save_pair

LUMA = np.array([.2126, .7152, .0722])


def analyze(logs):
    if len(logs) < 2 or len(logs) % 2 or len({log.parent for log in logs}) != len(logs):
        raise ValueError("Supply an even number of separate directories with distinct seed offsets")
    images, times = [], []
    for index, log in enumerate(logs):
        rows = [s.split() for s in log.read_text().splitlines() if s.startswith("IMAGE ")]
        n = len(rows)//2
        assert n >= 2 and sorted((int(r[1]), int(r[2])) for r in rows) == list(np.ndindex(n, 2))
        if not images:
            exposure = float(rows[0][-1])
            runs = n
        assert runs == n and all(float(r[-1]) == exposure for r in rows)
        times.extend((int(r[2]), float(r[3])) for r in rows)
        for i in range(n):
            x = np.stack([np.fromfile(log.parent/f"snee-{i}-{j}.bin", "<f4").reshape(-1, 7)
                          for j in range(2)])
            change = np.fromfile(log.parent/f"delta-{i}.bin", "<f4").reshape(-1, 2, 3)/32
            assert np.isfinite(x).all() and x[:, :, :6].min() >= 0
            assert np.isfinite(change).all()
            assert np.allclose(x[1, :, 3:6]+change[:, 1], x[0, :, 3:6]+change[:, 0],
                               atol=1e-6, rtol=2e-6)
            if not images:
                slot = x[0, :, 6].copy()
                valid = slot >= 0
                beauty = np.zeros((2, *x[:, :, :3].shape), dtype=float)
            valid &= (x[:, :, 6] == slot).all(axis=0)
            beauty[index // (len(logs)//2)] += x[:, :, :3]
            images.append((x[:, :, 3:6] @ LUMA)*exposure)
    assert set(slot[valid]) == set(range(12))
    y = np.stack(images)
    del images
    total = len(y)
    assert total % 2 == 0
    beauty /= total//2
    save_pair(logs[0].with_name(f"pooled-{total*32}.png"), beauty, exposure)
    halves = display(beauty*exposure)*255
    shown = display(beauty.mean(axis=0)*exposure)*255
    seconds = np.array([sum(t for j, t in times if j == k) for k in range(2)])
    print("spp", 32*total, "seconds", *seconds, "pixels", valid.sum())
    print("group Y0 Y1 diff SE z half1 half2 spatialRMS spatialZ rms0 rms1 equalTime split0 split1 displayMAE")
    groups = [("all", valid)] + [(f"row{i}", valid & (slot//4 == i)) for i in range(3)]
    groups += [(f"slot{i}", valid & (slot == i)) for i in range(12)]
    for name, mask in groups:
        values = y[:, :, mask]
        diff = values[:, 1]-values[:, 0]
        means = diff.mean(axis=1)
        se = means.std(ddof=1)/np.sqrt(total)
        # Cross-products of disjoint halves avoid the positive noise floor of MSE.
        a, b = np.split(diff, 2)
        cross = (a @ b.T)/mask.sum()
        # Null standard deviation of the cross mean for independent zero-mean runs.
        scale = np.sqrt(np.sum(cross**2))/cross.size
        noise = np.sqrt(values.var(axis=0, ddof=1).mean(axis=1)/total)
        rms = np.sqrt(np.mean(diff.mean(axis=0)**2))
        split = np.abs(halves[0]-halves[1])[:, mask].mean(axis=(1, 2))
        mae = np.abs(shown[0, mask]-shown[1, mask]).mean()
        print(name, *(f"{v:.7g}" for v in (*values.mean(axis=(0, 2)), means.mean(), se,
              means.mean()/se, a.mean(), b.mean(), rms, cross.mean()/scale,
              *noise, noise[1]/noise[0]*np.sqrt(seconds[1]/seconds[0]), *split, mae)))


if __name__ == "__main__":
    analyze([Path(s).resolve() for s in sys.argv[1:]])

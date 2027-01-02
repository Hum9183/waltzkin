"""Compare the first SSS exit's direct response on identical paths, before SNEE."""
from pathlib import Path
import sys
import numpy as np
from subsurface_convergence import LUMA


def analyze(log):
    rows = [line.split() for line in log.read_text(encoding="utf-8", errors="replace").splitlines() if line.startswith("IMAGE ")]
    runs = len(rows)//2
    assert runs >= 2 and sorted((int(r[1]), int(r[2])) for r in rows) == list(np.ndindex(runs, 2))
    exposure = float(rows[0][-1])
    assert all(float(row[-1]) == exposure for row in rows)
    frames = []
    slots = []
    for i, j in np.ndindex(runs, 2):
        data = np.fromfile(log.with_name(f"{log.stem}-{i}-{j}.bin"), "<f4")
        n = len(data)//13
        pixels = data[:7*n].reshape(n, 7)
        slots.append(pixels[:, 6])
        frames.append(data[7*n:].reshape(n, 2, 3))
    valid = (slots[0] >= 0) & np.all(np.stack(slots) == slots[0], axis=0)
    x = np.stack(frames)[:, valid].astype(float).reshape(runs, 2, -1, 2, 3)*(exposure/32)
    assert valid.any() and np.isfinite(x).all() and x.min() >= 0
    print("pairs", runs, "pixels", valid.sum())
    for j, mode in enumerate(("separate", "shared")):
        for k, response in enumerate(("GGX", "diffuse")):
            rgb = x[:, j, :, k]
            y = rgb @ LUMA
            mean = y.mean()
            sd = np.sqrt(y.var(axis=0, ddof=1).mean())
            gr = np.sqrt((rgb[..., 1]-rgb[..., 0]).var(axis=0, ddof=1).mean())
            count = int(np.ceil(.001*y.size))
            tail = np.partition(y.ravel(), -count)[-count:].sum()/y.sum()
            print(mode, response, "Y", mean, "SD", sd, "SD/mean", sd/mean,
                  "G-R SD", gr, "top 0.1%", tail)


if __name__ == "__main__":
    analyze(Path(sys.argv[1]))

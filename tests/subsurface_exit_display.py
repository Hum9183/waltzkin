"""Paired display diagnostics for saved --sss-boundary frames."""
import argparse
from pathlib import Path
import numpy as np

from subsurface_cap import encode
from subsurface_rgb import denoise


def load(log):
    rows = [s.split() for s in log.read_text(encoding="utf-8", errors="replace").splitlines()
            if s.startswith("IMAGE ")]
    runs = len(rows)//2
    if runs < 4 or runs % 2 or sorted((int(r[1]), int(r[2])) for r in rows) != list(np.ndindex(runs, 2)):
        raise ValueError("Expected complete pairs and even run count")
    exposure, = {float(r[-1]) for r in rows}
    raw = np.stack([np.fromfile(log.with_name(f"{log.stem}-{i}-{j}.bin"), "<f4")
                    for i, j in np.ndindex(runs, 2)]).reshape(runs, 2, -1)
    n = raw.shape[-1]//13
    pixels = raw[..., :7*n].reshape(runs, 2, n, 7)
    valid = (pixels[..., 6] >= 0).all(axis=(0, 1))
    exits = raw[..., 7*n:].reshape(runs, 2, n, 2, 3).astype(float)/32
    beauty = pixels[..., :3].astype(float)
    residual = beauty-exits[..., 0, :]
    if (not valid.any() or not np.isfinite(raw).all() or np.any(exits < 0)
            or np.any(residual < -2e-5*np.maximum(1, beauty))):
        raise ValueError("Invalid exit measurement")
    return exposure, valid, beauty, np.maximum(residual, 0), exits[..., 1, :]


def measure(rgb, mask, exposure):
    v = encode(rgb[:, mask], exposure)
    gr = v[..., 1]-v[..., 0]
    pairs = ((gr[::2]-gr[1::2])**2).mean(axis=1)/2
    y = v @ [.2126, .7152, .0722]
    return np.array([v.mean(), gr.mean(), v.var(axis=0, ddof=1).mean(),
                     gr.var(axis=0, ddof=1).mean(), y.var(axis=0, ddof=1).mean()]), pairs


def analyze(log, oidn, split, group):
    exposure, mask, beauty, rest, diffuse = load(log)
    if len(beauty) % (2*group):
        raise ValueError("Need an even number of groups")
    def pool(x):
        return x.reshape(-1, group, *x.shape[1:]).mean(axis=1)
    beauty, rest, diffuse = map(pool, (beauty, rest, diffuse))
    print(log.parent.name, "pixels", mask.sum(), "mean RGB, mean G-R, var RGB, var G-R, var Y'", flush=True)
    for j, mode in enumerate(("separate", "shared")):
        for filtered in ([False, True] if oidn else [False]):
            cases = [("GGX", beauty[:, j]), ("omit", rest[:, j])]
            if split and filtered:
                cases.append(("split", np.maximum(beauty[:, j]-rest[:, j], 0)))
            elif not split:
                cases.append(("diffuse", rest[:, j]+diffuse[:, j]))
            for name, x in cases:
                if filtered:
                    x = np.stack([denoise(image, oidn) for image in x]).astype(float)
                    if name == "omit":
                        filtered_rest = x
                    if name == "split":
                        x += filtered_rest
                metrics, pairs = measure(x, mask, exposure)
                if name == "GGX":
                    base, ref = metrics, pairs
                print(mode, "OIDN" if filtered else "raw", name, metrics,
                      "var %", 100*metrics[2:]/base[2:], "lower G-R pairs",
                      (pairs < ref).sum(), "/", len(ref), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("logs", type=Path, nargs="+")
    parser.add_argument("--oidn", type=Path)
    parser.add_argument("--split", action="store_true")
    parser.add_argument("--group", type=int, choices=(1, 2, 4, 8), default=1)
    args = parser.parse_args()
    np.set_printoptions(precision=3)
    for path in args.logs:
        analyze(path, args.oidn, args.split, args.group)

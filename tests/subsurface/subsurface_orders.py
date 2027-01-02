"""Attribute variance in --sss-orders captures to scatter orders, including MIS."""
from pathlib import Path
import argparse
import numpy as np
from subsurface_convergence import LUMA
from subsurface_images import display
from subsurface_rgb import denoise


def read(logs):
    assert len(set(logs)) == len(logs) and len({p.stem for p in logs}) == 1
    pixels, classes, direct = [], [], []
    runs = None
    for log in logs:
        rows = [l.split() for l in log.read_text().splitlines() if l.startswith("IMAGE ")]
        if runs is not None:
            assert len(rows) == runs
        runs = len(rows)
        assert len(rows) >= 2 and [(int(r[1]), int(r[2])) for r in rows] == [(i, 1) for i in range(len(rows))]
        if not pixels:
            exposure = float(rows[0][-1])
        for i, row in enumerate(rows):
            assert float(row[-1]) == exposure
            name = f"{log.stem}-{i}-1.bin"
            pixels.append(np.fromfile(log.with_name(name), "<f4").reshape(-1, 7))
            classes.append(np.fromfile(log.with_name("classes-"+name), "<f4").reshape(-1, 5, 3))
            direct.append(np.fromfile(log.with_name("direct-"+name), "<f4").reshape(-1, 3))
    frames = np.stack(pixels)
    slot = frames[..., 6]
    mask = (slot[0] >= 0) & (slot == slot[0]).all(axis=0)
    assert mask.any() and np.isfinite(frames).all() and frames[..., :6].min() >= 0
    terms = np.stack(classes).astype(float)*exposure/32
    recorded = np.stack(direct).astype(float)*exposure/32
    assert np.isfinite(terms).all() and terms.min() >= 0
    np.testing.assert_allclose(terms[:, :, :4].sum(axis=2), recorded, rtol=1e-5, atol=1e-7)
    sss = frames[..., 3:6].astype(float)*exposure
    assert np.all(recorded <= sss + 1e-5*(1+sss))
    print("runs", len(frames), "pixels", mask.sum())
    return terms, sss, frames[..., :3].astype(float)*exposure, mask, exposure


def shares(name, parts):
    centered = parts-parts.mean(axis=0)
    total = centered.sum(axis=2)
    power = (total*total).sum()
    assert power > 0
    cov = (centered*total[:, :, None]).sum(axis=(0, 1))
    if cov.ndim == 2:
        cov = cov.sum(axis=1)
    np.testing.assert_allclose(cov.sum(), power)
    print(name, "SD", np.sqrt(power/(len(total)-1)/total[0].size), "shares %", cov*100/power)


def analyze(logs, oidn):
    terms, sss, beauty, mask, exposure = read(logs)
    single, retained, other, added, removed = terms.transpose(2, 0, 1, 3)
    direct = single+retained+added+other
    for label, multi in [("off reconstructed", retained+removed), ("on", retained+added)]:
        parts = np.stack([single, multi, other], axis=2)[:, mask]
        y = parts @ LUMA
        print(label, "mean Y", y.mean(axis=(0, 1)))
        for block in np.split(parts, len(logs)):
            shares("block direct Y", block @ LUMA)
            shares("block direct G-R", block[..., 1]-block[..., 0])
        shares("direct Y", y)
        shares("direct G-R", parts[..., 1]-parts[..., 0])
        shares("direct RGB", parts)
    full = np.stack([single, retained+added, other, sss-direct], axis=2)
    for n in (1, 8):
        if len(sss) % n or len(sss) < n*2:
            continue
        x = full.reshape(-1, n, *full.shape[1:]).mean(axis=1)
        print("spp", n*32)
        shares("SSS Y", x[:, mask] @ LUMA)
        shares("SSS G-R", (x[..., 1]-x[..., 0])[:, mask])
        # Sensitivity only. Replace one group's deviation by its ensemble mean.
        b = beauty.reshape(-1, n, *beauty.shape[1:]).mean(axis=1)
        for i in (-1, 0, 1, 2, 3):
            rgb = b if i < 0 else b-x[:, :, i]+x[:, :, i].mean(axis=0)
            shown = display(np.maximum(rgb[:, mask], 0))*255
            gr = shown[..., 1]-shown[..., 0]
            print("fixed", i, "display G-R SD", np.sqrt(gr.var(axis=0, ddof=1).mean()))
            if oidn and n == 8:
                filtered = np.stack([denoise(np.maximum(frame, 0)/exposure, oidn)
                                     for frame in rgb])[:, mask]*exposure
                view = display(np.maximum(filtered, 0))*255
                diff = view[..., 1]-view[..., 0]
                if i == -1:
                    reference = diff
                sd = np.sqrt(diff.var(axis=0, ddof=1).mean())
                ratio = []
                if len(diff) >= 4:
                    for k in range(len(diff)):
                        use = np.arange(len(diff)) != k
                        ratio.append(np.sqrt(diff[use].var(axis=0).mean()/reference[use].var(axis=0).mean()))
                print("OIDN fixed", i, "G-R SD", sd, "omit-one ratio range",
                      (min(ratio), max(ratio)) if ratio else None,
                      "RGB SD", np.sqrt(view.var(axis=0, ddof=1).mean()))
    for block in np.split(full[:, mask], len(logs)):
        shares("block SSS Y", block @ LUMA)
        shares("block SSS G-R", block[..., 1]-block[..., 0])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--oidn", type=Path)
    args = parser.parse_args()
    analyze([p.resolve() for p in args.logs], args.oidn.resolve() if args.oidn else None)

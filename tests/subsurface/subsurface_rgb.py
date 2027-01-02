"""Compare repeated 32 spp walks, excluding pixels with partial coverage."""
import sys
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from subsurface_images import display, save_pair


def denoise(beauty, executable, *, input_scale=None):
    """Run the RT color-only filter on the linear foreground."""
    size = int(np.sqrt(len(beauty)))
    with tempfile.TemporaryDirectory() as directory:
        src = Path(directory)/"input.pfm"
        dst = Path(directory)/"output.pfm"
        with src.open("wb") as f:
            f.write(f"PF\n{size} {size}\n-1.0\n".encode())
            beauty.reshape(size, size, 3)[::-1].astype("<f4").tofile(f)
        scale = [] if input_scale is None else ["--is", str(input_scale)]
        subprocess.run([executable, "-d", "cpu", "--hdr", src, "-o", dst, *scale],
                       check=True, stdout=subprocess.DEVNULL)
        with dst.open("rb") as f:
            assert f.readline().strip() == b"PF"
            assert list(map(int, f.readline().split())) == [size, size]
            assert float(f.readline()) < 0
            rgb = np.fromfile(f, "<f4").reshape(size, size, 3)[::-1].reshape(-1, 3)
            assert np.isfinite(rgb).all()
            return rgb


def filtered_pairs(images, log, exposure, valid, executable):
    # Denoise after accumulation. Compare disjoint groups, not spatial variation.
    for count in (1, 2, 4, 8):
        if len(images) % count:
            continue
        groups = images[..., :3].reshape(-1, count, *images.shape[1:3], 3).mean(axis=1)
        for group in groups:
            for mode in range(2):
                group[mode] = denoise(group[mode], executable)
        save_pair(log.with_name(f"{log.stem}-oidn-{count*32}.png"), groups[:1], exposure)
        if count == 2:
            baseline = groups[0, 0].copy()
        if count == 8:
            pair = np.stack([baseline, groups[0, 1]])
            save_pair(log.with_name(f"{log.stem}-oidn-64-256.png"), pair[None], exposure)
        if len(groups) < 2:
            continue
        rgb = display(groups[:, :, valid]*exposure)*255
        diff = rgb[..., 1]-rgb[..., 0]
        print("OIDN", count*32, "spp", len(groups), "groups G-R",
              np.sqrt(diff.var(axis=0, ddof=1).mean(axis=1)), "RGB",
              np.sqrt(rgb.var(axis=0, ddof=1).mean(axis=(1, 2))))


def compare(log):
    rows = sorted([float(v) for v in line.split()[1:]]
                  for line in log.read_text().splitlines() if line.startswith("IMAGE "))
    runs = len(rows) // 2
    assert runs >= 4 and [r[:2] for r in rows] == [list(i) for i in np.ndindex(runs, 2)]
    times = np.array(rows)[:, 2].reshape(runs, 2).mean(axis=0)
    exposure = rows[0][3]
    images = np.array([[np.fromfile(log.with_name(f"{log.stem}-{i}-{j}.bin"), "<f4").reshape(-1, 7)
                        for j in range(2)] for i in range(runs)])
    assert np.isfinite(images).all() and images[..., :6].min() >= 0
    slots = images[0, 0, :, 6]
    valid = (slots >= 0) & (images[..., 6] == slots).all(axis=(0, 1))
    assert valid.any()
    save_pair(log.with_suffix(".png"), images, exposure)
    if runs % 4 == 0:
        # Match four shared batches to the first separate batch in each group.
        # Evaluate after accumulation rather than extrapolating display variance.
        x = images[:, :, valid, :3].astype(float)
        paired = np.stack([x[::4, 0], x[:, 1].reshape(-1, 4, valid.sum(), 3).mean(axis=1)], axis=1)
        rgb = display(paired*exposure)*255
        print("32 vs 128 seconds", np.mean([r[2] for r in rows[::8]]), 4*times[1])
        if runs >= 8:
            print("32 vs 128 G-R", np.sqrt((rgb[..., 1]-rgb[..., 0]).var(axis=0, ddof=1).mean(axis=1)),
                  "RGB", np.sqrt(rgb.var(axis=0, ddof=1).mean(axis=(1, 2))))
    if len(sys.argv) > 2:
        filtered_pairs(images, log, exposure, valid, Path(sys.argv[2]).resolve())
    print("seconds", times, "valid", valid.sum())
    groups = {"all": valid}
    if log.stem.endswith("-spheres"):
        groups.update({f"row{r}": valid & (slots//4 == r) for r in range(3)})
    for label, mask in groups.items():
        x = images[:, :, mask, :6].astype(float)*exposure
        y = (x[..., 3:] @ [.2126, .7152, .0722]).mean(axis=-1)
        delta = y[:, 1]-y[:, 0]
        print(label, "SSS Y", y.mean(axis=0), "delta", delta.mean(),
              "SE", delta.std(ddof=1)/np.sqrt(runs))
        for name, rgb in [("SSS", x[..., 3:]), ("Beauty", display(x[..., :3])*255)]:
            for field, values in [("RGB", rgb), ("G-R", rgb[..., 1]-rgb[..., 0]),
                                  ("B-G", rgb[..., 2]-rgb[..., 1])]:
                sd = np.sqrt(values.var(axis=0, ddof=1).reshape(2, -1).mean(axis=1))
                print(label, name, field, sd)


if __name__ == "__main__":
    compare(Path(sys.argv[1]))

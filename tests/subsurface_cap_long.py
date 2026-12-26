"""Paired long-run convergence at four preselected Dragon pixels."""
import argparse
from pathlib import Path
import numpy as np

from subsurface_cap import encode, load_pairs

PIXELS = [(18, 28), (46, 22), (18, 32), (34, 47)]
Y = np.array([.2126, .7152, .0722])


def read(log):
    lines = log.read_text(encoding="utf-8-sig").splitlines()
    header, = [line.split() for line in lines if line.startswith("LONG ")]
    runs = int(header[1])
    if runs < 4 or runs % 2 or sum(line.startswith("IMAGE ") for line in lines) != runs*2:
        raise ValueError("Expected an even number of complete paired runs")

    def frames(prefix, channels):
        return np.array([[np.fromfile(log.with_name(f"{prefix}long-cap-{i}-{m}.bin"), "<f4")
                          .reshape(512, len(PIXELS), channels) for i in range(runs)]
                         for m in range(2)], dtype=float)

    images = frames("", 7)
    direct = frames("direct-", 3)/32
    if not np.isfinite(images).all() or not np.isfinite(direct).all() or (images[..., 6] < 0).any():
        raise ValueError("Incomplete coverage or non-finite result")
    x = images[..., :3]
    residual = x-direct
    if np.any(abs(residual[0]-residual[1]) > 2e-5*np.maximum(1, x.max(axis=0))):
        raise ValueError("Change outside exit direct light")
    print("seed", header[2], "spp", runs*512*32)
    return x, float(header[3])


def report(log, evaluation):
    x, exposure = read(log)
    runs = x.shape[1]
    batches = x.mean(axis=2)
    mean = batches.mean(axis=1)
    delta = batches[1]-batches[0]
    display = encode(mean, exposure)
    se = delta.std(axis=0, ddof=1)/np.sqrt(runs)
    for k, pixel in enumerate(PIXELS):
        print("pixel", pixel)
        print("RGB", mean[:, k], "paired SE", se[k], "z", delta[:, k].mean(axis=0)/se[k])
        print("display", display[:, k])
        y = batches[:, :, k] @ Y
        dy = y[1]-y[0]
        print("Y", y.mean(axis=1), "SE", y.std(axis=1, ddof=1)/np.sqrt(runs),
              "delta", dy.mean(), "paired SE", dy.std(ddof=1)/np.sqrt(runs))
        changes = (x[1, :, :, k]-x[0, :, :, k]) @ Y
        down = np.maximum(-changes, 0)
        up = np.maximum(changes, 0)
        print("net rise/fall means", up.mean(), down.mean(),
              "largest shares %", 100*up.max()/up.sum(), 100*down.max()/down.sum())
        for side in np.split(dy, 2):
            print("half delta and SE", side.mean(), side.std(ddof=1)/np.sqrt(len(side)))
        half = batches[:, :, k].reshape(2, 2, -1, 3).mean(axis=2)
        print("half Y", half @ Y, "half display RMS",
              np.sqrt(np.mean(np.diff(encode(half, exposure), axis=1)**2, axis=(1, 2))))
        print("largest 32 spp share %", 100*(x[:, :, :, k] @ Y).max(axis=(1, 2))/(y.sum(axis=1)*512))
        for n in (1, 4, 16, 32, 64):
            if n <= runs:
                print(n*16384, "Y", y[:, :n].mean(axis=1), "display mean",
                      encode(batches[:, :n, k].mean(axis=1), exposure).mean(axis=1))
    if evaluation:
        raw, _, e, _ = load_pairs(evaluation)
        if not np.isclose(exposure, e) or raw.shape[1:3] != (64, 4096):
            raise ValueError("Mismatched evaluation data")
        test = raw[:, :, [y*64+x for x, y in PIXELS], :3].astype(float)
        targets = [*display, encode(mean.mean(axis=0), exposure)]
        for n in (1, 4, 16):
            v = encode(test.reshape(2, -1, n, len(PIXELS), 3).mean(axis=2), exposure)
            diff = ((v-targets[-1])**2).mean(axis=(2, 3))
            delta = diff[1]-diff[0]
            print("delta MSE and SE", delta.mean(), delta.std(ddof=1)/np.sqrt(len(delta)))
            print("spp", 32*n, "RMSE vs off, on, pooled",
                  np.array([np.sqrt(((v-t)**2).mean(axis=(1, 2, 3))) for t in targets]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("log", type=Path)
    parser.add_argument("--evaluation", type=Path)
    args = parser.parse_args()
    np.set_printoptions(precision=5)
    report(args.log, args.evaluation)

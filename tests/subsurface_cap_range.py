"""Identify the intensity ranges responsible for the cap MIS variance reversal."""
import argparse
from pathlib import Path
import numpy as np
from subsurface_cap import load_pairs
from subsurface_rgb import denoise
from subsurface_images import display as encode_display


def power(x):
    return x.var(axis=1, ddof=1).mean(axis=(1, 2))


def stages(x):
    high = np.maximum(x-.8, 0)
    soft = np.minimum(x, .8) + .2*high/(high+.2)
    hard = np.minimum(x, 1.)
    gamma = np.where(hard < .0031308, 12.92*hard, 1.055*hard**(1/2.4)-.055)
    return x, soft, hard, gamma, encode_display(x)


def diagnose(log, oidn):
    raw, mask, exposure, _ = load_pairs(log)
    runs = raw.shape[1]
    x = raw[:, :, mask, :3].astype(float)*exposure
    direct = np.array([[np.fromfile(log.with_name(f"direct-cap-{log.stem[3:]}-{i}-{j}.bin"),
                                   "<f4").reshape(-1, 3)[mask] for i in range(runs)]
                       for j in range(2)], dtype=float)*exposure/32
    if not np.isfinite(direct).all():
        raise ValueError("Invalid direct term")
    residual = x-direct
    if np.any(abs(residual[0]-residual[1]) > 2e-5*np.maximum(1,x.max(axis=0))):
        raise ValueError("Change outside direct exit term")
    print(log.stem, "runs", runs, "pixels", mask.sum(), "residual max", abs(residual[0]-residual[1]).max())
    # Pool in linear space before any display transform. Keep at least four groups.
    group = 1
    while runs % group == 0 and runs//group >= 4:
        v = x.reshape(2, runs//group, group, -1, 3).mean(axis=2)
        d = encode_display(v)
        linear, shown = power(v), power(d)
        print("pooled", 32*group, "linear%", round(100*linear[1]/linear[0], 2),
              "display%", round(100*shown[1]/shown[0], 2),
              "SD", 255*np.sqrt(shown), "mean", 255*d.mean(axis=(1,2,3)))
        group *= 2
    y = encode_display(x)
    for label, v in zip(("linear", "soft", "hard", "hard+sRGB", "soft+sRGB"), stages(x)):
        p = power(v)
        print(label, p, "ratio%", round(100*p[1]/p[0], 2))
    n = int(np.ceil(mask.sum()*.01))
    for label, v in (("linear", x), ("display", y)):
        per_pixel = v.var(axis=1, ddof=1).mean(axis=-1)
        top = np.sort(per_pixel, axis=1)[:, -n:].sum(axis=1)/per_pixel.sum(axis=1)
        print(label, "top1% share", top, "median", np.median(per_pixel, axis=1))
    # Use one common mask rather than trimming the methods independently.
    score = x.var(axis=1, ddof=1).mean(axis=-1).max(axis=0)
    keep = np.argsort(score)[:-n]
    for label, v in (("linear", x), ("display", y)):
        p = power(v[:, :, keep])
        changes = v.var(axis=1, ddof=1).mean(axis=-1)
        ratios = []
        for skip in range(runs):
            pair = power(np.delete(v, skip, axis=1))
            ratios.append(100*pair[1]/pair[0])
        print(label, "trimmed%", 100*p[1]/p[0], "worse pixels",
              (changes[1] > changes[0]).sum(), "leave-one-out%", min(ratios), max(ratios))
    # Bin each channel by the larger of the two exposed values.
    # Each pair is counted once. This also captures a lone peak in a dark pixel.
    i, j = np.triu_indices(runs, k=1)
    bins = np.array([0, .8, 1, 4, 16, 100, np.inf])
    weight = runs*(runs-1)*mask.sum()*3

    for label, v in (("linear", x), ("display", y)):
        sums = np.zeros((2, len(bins)-1))
        for start in range(0, len(i), 32):
            a, b = i[start:start+32], j[start:start+32]
            for m in range(2):
                upper = np.maximum(x[m, a], x[m, b])
                diff = (v[m, a]-v[m, b])**2
                sums[m] += np.bincount(np.searchsorted(bins, upper.ravel(), side="right")-1,
                                       weights=diff.ravel(), minlength=len(bins)-1)
        sums /= weight
        np.testing.assert_allclose(sums.sum(axis=1), power(v), rtol=1e-8)
        print(label, "share%", 100*sums/power(v)[:, None], "delta% of off", 100*(sums[1]-sums[0])/power(v)[0])
    # Signed changes on matching runs, before and after applying the display curve.
    for label, v in (("linear", x), ("display", y)):
        off, on = v
        gain = np.maximum(on-off, 0)
        loss = np.minimum(on-off, 0)
        # Exact symmetric allocation of the interaction between gain and loss.
        def change(d):
            return ((d-d.mean(axis=0))*(on+off)).mean()*runs/(runs-1)
        contributions = np.array([change(gain), change(loss)])
        p = power(v)
        np.testing.assert_allclose(sum(contributions), p[1]-p[0])
        print(label, "rise/fall delta% of off", 100*contributions/p[0])
    # Paired net change in direct exit contribution, in units of exposed white.
    delta = direct[1]-direct[0]
    for threshold in (.1, 1, 4, 100):
        print("changes", threshold, "up/down", (delta>threshold).sum(), (delta < -threshold).sum(),
              "emerging/clipped", ((delta>threshold)&(x[0]<.8)).sum(), ((delta < -threshold)&(x[1]>=.8)).sum())
    for name, v in (("beauty", x), ("direct", direct)):
        print(name, "channel frequency%", np.array([100*np.histogram(a,bins)[0]/a.size for a in v]))
    for stop in (-8,-6,-4,-2,0,2):
        p = power(encode_display(x*2.**stop))
        print("EV",stop,"ratio%",round(100*p[1]/p[0],2))
    if oidn:
        filtered = np.array([[denoise(f[:, :3], oidn)[mask] for f in mode] for mode in raw],dtype=float)
        print("OIDN display variance retained%",100*power(encode_display(filtered*exposure))/power(y))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--oidn", type=Path)
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    for log in args.logs:
        diagnose(log, args.oidn)

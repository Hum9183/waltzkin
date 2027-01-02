"""Measure direct-light variance at SSS boundary visits in --sss-exit captures."""
import sys
from pathlib import Path
import numpy as np
from subsurface_images import display, save_pair


def main(log):
    rows = [line.split() for line in log.read_text().splitlines() if line.startswith("IMAGE ")]
    exposure = float(rows[0][-1])
    assert len(rows) >= 2
    data = []
    for run, row in enumerate(rows):
        assert int(row[1]) == run and row[2] == "0"
        values = np.fromfile(log.parent / f"exit-{run}-0.bin", "<f4")
        pixels = values.size // 28
        base = values[:7*pixels].reshape(-1, 7)
        probes = values[7*pixels:].reshape(pixels, 21) / 32
        data.append(np.hstack((base, probes)))
    a = np.array(data)
    assert np.isfinite(a).all()
    slot = a[0,:,6]
    valid = (slot >= 0) & (slot == a[:,:,6]).all(axis=0)
    beauty, sss, direct, facet, boundary, extra, aligned, single, consecutive = (
        a[:,:,k:k+3].astype(float) for k in (0,3,7,10,13,16,19,22,25))
    four = (direct + extra) / 4
    pair = np.stack((beauty, np.maximum(0, beauty - direct + four)), axis=1)
    save_pair(log.with_suffix(".png"), pair, exposure)
    shown = display(pair * exposure) * 255
    print("group pixels mean1 mean4 sd1 sd4 ratio sdResidual firstFacet firstBoundary top0.1% alignedMean alignedVarianceShare boundaryVarianceShare display1 display4 singleMean singleShare consecutiveMean consecutiveShare")
    for name, use in [("all", valid)] + [(f"row{i}",valid & (slot//4 == i)) for i in range(3)] + [
            (f"slot{i}",valid & (slot == i)) for i in range(12)]:
        def sd(x):
            return x[:,use].var(axis=0, ddof=1).mean()**.5 * exposure

        def mean(x):
            return (x[:,use].mean(axis=(0,1)) @ [.2126,.7152,.0722]) * exposure

        def share(x):
            # Covariance shares add to one even for correlated contributions.
            v = x[:,use]
            return ((v-v.mean(axis=0))*centered).sum() / (centered**2).sum()

        noise = shown[:,:,use].var(axis=0, ddof=1).mean(axis=(1,2))**.5
        d = direct[:,use]
        centered = d-d.mean(axis=0)
        sorted_values = np.sort(d.ravel())
        tail = sorted_values[-max(1, sorted_values.size//1000):].sum()/sorted_values.sum()
        print(name, use.sum(), *(round(v,6) for v in (
            mean(direct), mean(four), sd(direct), sd(four), sd(four)/sd(direct),
            sd(sss-direct), mean(facet)/mean(direct), mean(boundary)/mean(direct), tail,
            mean(aligned)/mean(direct), share(aligned), share(boundary), *noise,
            mean(single)/mean(direct), share(single), mean(consecutive)/mean(direct), share(consecutive))))


if __name__ == "__main__":
    main(Path(sys.argv[1]))

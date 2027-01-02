"""Compare transferred luminance for the (18, 28) Dragon pixel."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_cap_long import Y, read


def report(log, reference, paired):
    rows = [s.split() for s in log.read_text(encoding="utf-8-sig").splitlines()]
    header, = [s for s in rows if s and s[0] == "LONG"]
    runs, seed = map(int, header[1:3])
    ids = list(range(seed, seed+runs))
    if [int(s[1]) for s in rows if s and s[0] == "AUDIT"] != ids:
        raise ValueError("Incomplete audit")
    refs = [s.split() for s in reference.read_text(encoding="utf-8-sig").splitlines()
            if s.startswith("REFERENCE ")]
    if [int(s[1]) for s in refs] != ids:
        raise ValueError("Mismatched reference")
    estimates = np.array([s[2:] for s in refs], dtype=float).reshape(runs, 65)
    ref, draws = estimates[:, 0], estimates[:, 1:]
    first, second = draws.reshape(runs, 2, 32).mean(axis=2).T
    batches = []
    hits = 0
    for i in ids:
        raw = np.fromfile(log.with_name(f"audit-{i}.bin"), "<f4").reshape(512, 230)
        hits += np.count_nonzero(raw[:, 12::7])
        batches.append(raw[:, :6].reshape(512, 2, 3) @ Y / 32)
    values = np.array(batches)
    if not np.isfinite(values).all() or not np.isfinite(estimates).all():
        raise ValueError("Nonfinite result")
    print("collisions", hits, "largest block shares", values.max((0, 1))/values.sum((0, 1)))
    added, removed = values.mean(axis=1).T
    repeats = draws.mean(axis=0)
    print("replay min, quartiles, max", np.percentile(repeats, [0, 25, 50, 75, 100]))
    print("at or below original", np.count_nonzero(repeats <= removed.mean()), "of", len(repeats))
    print("net", (added-removed).mean(), (added-removed).std(ddof=1)/np.sqrt(runs))
    if paired:
        x, _ = read(paired)
        delta = (x[1, :, :, 0]-x[0, :, :, 0]) @ Y
        np.testing.assert_allclose(values[:, :, 0]-values[:, :, 1], delta, atol=.002, rtol=1e-5)
    for name, v in [("integral", ref), ("added", added), ("removed", removed),
                    ("replay A", first), ("replay B", second), ("replay", (first+second)/2)]:
        d = v-ref
        print(name, v.mean(), v.std(ddof=1)/np.sqrt(runs),
              "vs integral", d.mean(), d.std(ddof=1)/np.sqrt(runs))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("log", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--paired", type=Path)
    args = parser.parse_args()
    report(args.log, args.reference, args.paired)

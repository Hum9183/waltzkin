"""Compare original, permuted and fresh exit states across entry seeds."""
import argparse
from pathlib import Path

import numpy as np


def read(path):
    lines = path.read_text(encoding="utf-8-sig").splitlines()
    header, = [s.split() for s in lines if s.startswith("LONG ")]
    n, seed = map(int, header[1:3])
    rows = np.array([s.split()[1:] for s in lines if s.startswith("SEEDS ")], dtype=float)
    expected = seed + np.arange(32)[:, None]*65536 + np.arange(n)
    if rows.shape != (n*32, 7) or not np.array_equal(rows[:, 0], expected.ravel()):
        raise ValueError("Missing or reordered seed batches")
    if not np.isfinite(rows).all() or np.any(rows[:, 1] > 16384) or np.any(rows[:, 1:] < 0):
        raise ValueError("Invalid measurements")
    print("samples per start", n*16384, "collisions", int(rows[:, 1].sum()))
    # Non-overlapping stream indices can still collide after the camera/path XOR.
    streams = seed + np.arange(32)[:, None]*65536 + np.arange(n*512)
    keys = streams.astype(np.uint32).ravel()*np.uint32(0x27d4eb2d) ^ (28*64+18)
    for name, mix in [("path", lambda d, a: 0x9e3779b9*(d+a+1)),
                      ("camera", lambda d, a: 0x85ebca6b*(d+1) ^ 0xc2b2ae35*(a+1))]:
        states = np.concatenate([keys ^ np.uint32(mix(d, a) & 0xffffffff)
                                 for d in (0, 16) for a in range(4)])
        print(name, "duplicate initial states", states.size-np.unique(states).size, "of", states.size)
    return rows[:, 2:].reshape(32, n, 5).mean(axis=1)


def report(data):
    def stats(name, x):
        print(name, "mean, SE", x.mean(), x.std(ddof=1)/np.sqrt(len(x)),
              "min/median/max", np.percentile(x, [0, 50, 100]), "halves", x.reshape(2, -1).mean(1))

    for name, v in zip(("added", "original", "shuffled", "fresh", "integral"), data.T):
        stats(name, v)
    for i, name in [(2, "shuffled"), (3, "fresh"), (4, "integral"), (0, "added")]:
        d = data[:, 1]-data[:, i]
        stats("original minus "+name, d)
        print("positive pairs", np.count_nonzero(d > 0), "leave-one-out range",
              (d.sum()-d.max())/(len(d)-1), (d.sum()-d.min())/(len(d)-1))
    print("at or below prior 0.434365", (data[:, 1:4] <= .434365).sum(axis=0))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("log", type=Path)
    report(read(parser.parse_args().log))

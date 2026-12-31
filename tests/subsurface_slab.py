"""Normal-incidence transport in a smooth, homogeneous scattering slab.

Compare the two faces of the renderer with a forward Monte Carlo simulation
and a deterministic cosine expansion of the collision source. Lengths are in
mean free paths. See docs/research/subsurface.md for the equations.
"""
import argparse
from functools import lru_cache
from pathlib import Path

import numpy as np

from subsurface_profile import ALBEDO, CRITICAL, ENTRY, check, fresnel, gauss, integrate_disks, se


def ballistic(depth):
    """Unscattered front and rear fractions, including all internal reflections."""
    f = 1-ENTRY
    a = np.exp(-depth)
    back = ENTRY**2*a/(1-(f*a)**2)
    return np.array([f*(1+a*back), back])


def response(depth, k, modes, polar, azimuth):
    """Return total scattered and singly scattered modulation on both faces."""
    # Start with perfect mirrors. The free-flight operator is diagonal in
    # cos(n*pi*z/depth). Subtract the escaping part only over the escape cone.
    x, w = gauss(polar)
    u = (1+x)/2
    mu = CRITICAL+(1-CRITICAL)*u*u
    w = w*u*(1-CRITICAL)
    f = fresnel(mu)
    if k == 0:
        azimuth = 1
    cosine = np.cos((np.arange(azimuth)+.5)*np.pi/azimuth)
    p = 1+1j*k*np.sqrt(1-mu[:, None]**2)*cosine
    flight = np.exp(-p*(depth/mu[:, None]))
    result = np.zeros((2, 2))
    for parity in (0, 1):
        sign = 1-2*parity
        n = np.arange(parity, modes, 2)
        q = n*np.pi/depth
        norm = np.sqrt(np.where(n == 0, 1., 2.)/depth)
        freq = np.hypot(k, q)
        diagonal = np.divide(np.arctan(freq), freq, where=freq != 0, out=np.ones_like(q))
        # The image sum includes arbitrarily many bounces in one flight.
        # Products are bilinear, not Hermitian. Opposite azimuths are conjugates.
        d = norm[:, None, None]*p/(p**2+(q[:, None, None]*mu[None, :, None])**2)
        d = d.reshape(len(q), -1)
        weight = (w*mu*(1-f)/azimuth)[:, None]*(1-sign*flight)/(1-sign*f[:, None]*flight)
        weight = weight.ravel()
        kernel = np.diag(diagonal)-((d*weight) @ d.T).real
        a = sign*np.exp(-depth)
        source = ALBEDO*ENTRY*norm/(1+q**2)*(1-a)/(1-(1-ENTRY)*a)
        collisions = np.linalg.solve(np.eye(len(n))-ALBEDO*kernel, source)
        escape = .5*(d @ weight).real
        result += np.outer([collisions @ escape, source @ escape], [1, sign])
        if parity == 0:
            absorbed = collisions[0]*np.sqrt(depth)*(1-ALBEDO)/ALBEDO
    if k == 0:
        total = result[0].sum()+ballistic(depth).sum()+absorbed
        np.testing.assert_allclose(total, 1, atol=1e-11, rtol=0)
    return result


def reference(depth, frequencies):
    k = np.r_[0., frequencies]
    coarse = np.array([response(depth, t, max(64, int(16*depth)), 40, 48) for t in k])
    fine = np.array([response(depth, t, max(96, int(32*depth)), 56, 64) for t in k])
    np.testing.assert_allclose(coarse, fine, atol=3e-7, rtol=0)
    print(f"{depth*.1:g} mm refinement {np.max(abs(fine-coarse)):.3g}, "
          f"unscattered {ballistic(depth)}, SSS {fine[0, 0]}, single {fine[0, 1]}")
    return fine


def far_flux(depth, radii):
    # Only compare large radii here. A sharp slab imprint at small radii
    # would require resolving substantially higher spatial frequencies.
    def solve(modes, polar, azimuth, nodes, waves, order):
        @lru_cache(None)
        def values(k):
            return response(depth, k, modes, polar, azimuth)[0]

        return np.array([values(0)[side]-integrate_disks(
            radii, lambda k: values(k)[side], 16, nodes, waves, order) for side in (0, 1)])

    coarse = solve(max(32, int(24*depth)), 40, 48, 14, 32, 16)
    fine = solve(max(44, int(32*depth)), 48, 64, 16, 44, 20)
    np.testing.assert_allclose(coarse, fine, atol=2e-8, rtol=0)
    print(f"    tail refinement {np.max(abs(fine-coarse)):.3g}, "
          f"outside 1 mm (ppm) {fine[:, 0]*1e6}")
    return fine


def read(path, repeat=False):
    lines = path.read_text(encoding="ascii", errors="replace").splitlines()
    header, = [line.split()[1:] for line in lines if line.startswith("SLAB ")]
    batches, samples = map(int, header[:2])
    radii = np.array(header[2:], float)
    freq, = [line.split()[1:] for line in lines if line.startswith("FREQUENCIES ")]
    frequencies = np.array(freq, float)
    data, timing = {}, {}
    for line in lines:
        if line.startswith(("SECONDS ", "FLUX ")):
            label, t, m, *values = line.split()
            key = int(t), int(m)
            if label == "SECONDS":
                timing.setdefault(key, []).append(float(values[0]))
            else:
                data.setdefault(key, []).append(values)
    expected = {(1, mode) for mode in [0, 1, 4]} if repeat else {
        (t, mode) for t in (1, 5, 10, 40, 80) for mode in (0, 1, 2, 3, 4)
        if mode < 2 or (mode == 2 and t in (1, 10)) or (mode >= 3 and t <= 10)}
    rounds = 8 if repeat else 1
    if set(data) != expected or set(timing) != expected:
        raise ValueError("Incomplete or unexpected slab conditions")
    for key, values in data.items():
        rows = np.array(values, float)
        if (rows.shape != (batches*rounds, 5+2*(2*(len(radii)+1)+len(frequencies))) or
                not np.isfinite(rows).all() or len(timing[key]) != rounds):
            raise ValueError(f"Missing batches or invalid data for {key}")
        if rows[:, 0].min() < 0 or rows[:, 0].mean() > 1e-6:
            raise AssertionError(f"Excessive lateral leakage for {key}")
        data[key] = rows
    print(f"{rounds} x {batches} batches of {samples} trials per condition")
    return radii, frequencies, data, timing


def unpack(rows, bins):
    sides = rows[:, 5:].reshape(len(rows), 2, -1)
    flux = sides[:, :, :2*bins].reshape(len(rows), 2, 2, bins)
    if flux.min() < 0:
        raise ValueError("Negative flux")
    return rows[:, 3:5], flux, sides[:, :, 2*bins:]


def cumulative(rings):
    return rings.cumsum(2)[:, :, :-1]/rings.sum(2, keepdims=True)


def validate(path, repeat=False):
    radii, frequencies, data, timing = read(path, repeat)
    bins = len(radii)+1
    near = np.flatnonzero(radii == 1).item()
    start = np.flatnonzero(radii == 10).item()
    for t in sorted({key[0] for key in data}):
        depth = t/10
        ref = reference(depth, frequencies)
        tail_ref = far_flux(depth, radii[start:])
        base = unpack(data[t, 0], bins)[1].sum(2)
        for mode in range(5):
            if (t, mode) not in data:
                continue
            rows = data[t, mode]
            direct, flux, spectrum = unpack(rows, bins)
            rings = flux.sum(2)
            totals = rings.sum(2)
            measured = np.concatenate([totals[:, :, None], spectrum], axis=2)
            check("unscattered", direct, ballistic(depth))
            check("both faces with unscattered", totals+direct, ref[0, 0]+ballistic(depth))
            check("single", flux[:, :, 0].sum(2), ref[0, 1])
            check("multiple", flux[:, :, 1].sum(2), ref[0, 0]-ref[0, 1])
            mod_z = check("all orders", measured, ref[:, 0].T)
            tails = np.cumsum(rings[:, :, ::-1], axis=2)[:, :, ::-1][:, :, start+1:]
            # Distant bins can have few or no nonzero batches. Keep reporting
            # those differences but do not treat a zero variance as certainty.
            covered = np.count_nonzero(tails[:, :, 0], axis=0)
            delta = np.max(abs(cumulative(rings).mean(0)-cumulative(base).mean(0)))
            print(f"  mode {mode} SSS {totals.mean(0)} SE {se(totals)}, "
                  f"max |z| modulation {mod_z:.2f}, max CDF delta {delta*100:.5f} pp")
            print(f"    R,T incl. ballistic {(totals+direct).mean(0)}, "
                  f"max CDF delta by face {abs(cumulative(rings).mean(0)-cumulative(base).mean(0)).max(1)*100}")
            print(f"    CDF at 0.1 mm (%) {cumulative(rings)[:, :, near].mean(0)*100}")
            if mode:
                print(f"    SSS peak {rows[:, 1].max():.4f}, "
                      f"second moment {rows[:, 2].mean():.6f}")
            print(f"    outside 1 mm (ppm) "
                  f"{tails[:, :, 0].mean(0)*1e6} SE {se(tails[:, :, 0])*1e6}")
            # Sum both faces within a batch to preserve their covariance.
            both = tails[:, :, 0].sum(1)*1e6
            print(f"    combined {both.mean():.3f} ppm SE {se(both):.3f}, "
                  f"nonempty batches by face {covered} of {len(rows)}")
            if np.any(covered < len(rows)/2):
                print("    WARNING: under-sampled tail. Delta vs reference (ppm)",
                      (tails[:, :, 0].mean(0)-tail_ref[:, 0])*1e6)
                # Still check all resolved bands inside 1 mm.
                check("inner annuli vs forward", rings[:, :, :start+1],
                      base[:, :, :start+1].mean(0), se(base[:, :, :start+1]))
            else:
                # Total beyond 1 mm is better sampled than its individual outer rings.
                check("outside 1 mm", tails[:, :, 0], tail_ref[:, 0])
                if mode:
                    check("annuli vs forward", rings, base.mean(0), se(base))
                    check("CDF vs forward", cumulative(rings), cumulative(base).mean(0),
                          se(cumulative(base)))
        if (t, 2) in data:
            diff = data[t, 1]-data[t, 2]
            print("    regular minus small offset, unscattered transmission",
                  diff[:, 4].mean(), "SE", se(diff[:, 4]))
    if repeat:
        def cost(mode):
            y = unpack(data[1, mode], bins)[1].sum((1, 2, 3))
            seconds = np.array(timing[1, mode])
            var = y.reshape(len(seconds), -1).var(1, ddof=1)
            print(f"Mode {mode} seconds {seconds.mean():.5f}, SSS SE {se(y):.8f}")
            return y.var(ddof=1)*seconds.mean(), var*seconds

        regular, a = cost(1)
        sparse, b = cost(4)
        print(f"Estimated equal-time SD ratio {np.sqrt(sparse/regular):.4f}",
              "by round", np.sqrt(b/a))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--repeat", type=Path, help="Separate --sss-slab-repeat log")
    args = parser.parse_args()
    validate(args.log)
    if args.repeat:
        validate(args.repeat, True)

"""Validate the radial SSS profile produced by glass_furnace --sss-profile.

All lengths in the solver are optical distances. The documented extinction
coefficient of 100/cm gives a mean free path of 0.1 mm. See docs/research/
subsurface.md for the collision kernel and Laguerre projection.
"""
import argparse
from functools import lru_cache
from pathlib import Path

import numpy as np

from subsurface_half_space import reflectance

ALBEDO = .9
IOR = 1.5
CRITICAL = np.sqrt(1 - IOR**-2)
ENTRY = 1 - ((IOR-1)/(IOR+1))**2


@lru_cache(maxsize=16)
def gauss(size):
    return np.polynomial.legendre.leggauss(size)


def fresnel(mu):
    out = np.sqrt(np.maximum(0., 1 - IOR**2 * (1-mu**2)))
    rs = (IOR*mu-out)/(IOR*mu+out)
    rp = (mu-IOR*out)/(mu+IOR*out)
    return (rs**2+rp**2)/2


def single_tail(radii, offset=0., order=128):
    """Flux exiting beyond each radius after exactly one volume collision."""
    x, w = gauss(order)
    theta = np.pi*(1+x)/4
    mu = CRITICAL + (1-CRITICAL)*np.sin(theta)**2
    weights = w*np.pi*(1-CRITICAL)*np.sin(2*theta)/4
    # All nonzero test radii exceed the maximum lateral offset for zero flight.
    # Clamp the threshold for the integral over the entire plane (r = 0).
    slope = np.sqrt(1-mu**2)/mu
    if np.any((radii > 0) & (radii < offset/np.sqrt(IOR**2-1))):
        raise ValueError("Split quadrature at the threshold for smaller apertures")
    lower = np.maximum(0., radii[:, None]/slope - offset)
    escape = np.exp(-offset/mu - lower*(1+1/mu))
    return ENTRY*ALBEDO/2 * (escape @ (weights*(1-fresnel(mu))*mu/(1+mu)))


def spatial_response(k, size):
    """Solve for the reflected modulation at angular wavenumber k (all orders)."""
    # Split at the critical angle. Resolve grazing incidence and both
    # endpoints of the escape cone, including the narrow high-k axial lobe.
    x, w = gauss(2*size)
    u = (1+x)/2
    mu = np.r_[CRITICAL*u*u, CRITICAL+(1-CRITICAL)*np.sin(np.pi*u/2)**2]
    w = np.r_[CRITICAL*w*u, (1-CRITICAL)*w*np.pi/4*np.sin(np.pi*u)]
    f = fresnel(mu)
    # Coefficients of the exit kernel exp(-z/mu)*J0(k*z*tan(theta))
    # in sqrt(2*s)*exp(-s*z)*L_n(2*s*z), divided by sqrt(2*s)*mu.
    # Balance the incident and high-frequency length scales.
    s = (1+k*k)**.25
    lateral = k*k*(1-mu**2)
    a = (1+s*mu)**2 + lateral
    b = (1-(s*mu)**2 + lateral)/a
    c = ((1-s*mu)**2 + lateral)/a
    g = np.empty((2*size, len(mu)))
    g[0] = a**-.5
    g[1] = b*g[0]
    for n in range(2, 2*size):
        g[n] = ((2*n-1)*b*g[n-1] - (n-1)*c*g[n-2])/n

    # A straight flight depends on |z-z'|. A flight reflected once at the
    # plane depends on z+z'. After projection these use index difference and sum.
    d = -np.diff(g, axis=0)/2
    i = np.arange(size)
    direct = np.r_[w @ g[0], -d[:size-1] @ w]
    reflected = d @ (w*f)
    kernel = direct[np.abs(i[:, None]-i)] + reflected[i[:, None]+i]
    source = ALBEDO*ENTRY*np.sqrt(2*s)/(1+s)*((1-s)/(1+s))**i
    collisions = np.linalg.solve(np.eye(size)-ALBEDO*kernel, source)
    escape = g[:size] @ (w*(1-f)*mu*np.sqrt(s/2))
    return collisions @ escape


def integrate_disks(radii, response, end, nodes_per_interval, halfwaves, order):
    """Integrate a radial profile inside disks by inverse Hankel transform."""
    # Interpolate k*R(k) in dyadic intervals and extrapolate as a quadratic
    # in 1/k. Test convergence when moving the cutoff and raising the orders.
    limits = np.r_[0., 2.**np.arange(-1, np.log2(end)+1)]
    nodes = np.cos(np.pi*(np.arange(nodes_per_interval)+.5)/nodes_per_interval)
    intervals = []
    for low, high in zip(limits, limits[1:]):
        ks = low+.5*(high-low)*(1+nodes)
        values = np.array([k*response(k) for k in ks])
        fit = np.polynomial.chebyshev.chebfit(nodes, values, nodes_per_interval-1)
        intervals.append((low, high, fit))
    tail = np.polynomial.polynomial.polyfit(end/ks, values, 2)

    def spectrum(k):
        result = np.zeros_like(k)
        for low, high, fit in intervals:
            sel = (k > low) & (k <= high)
            t = 2*(k[sel]-low)/(high-low)-1
            result[sel] = np.polynomial.chebyshev.chebval(t, fit)
        sel = k > end
        result[sel] = np.polynomial.polynomial.polyval(end/k[sel], tail)
        return result/k

    # The disk integral is the integral of J1(t)*R(t/r) over t >= 0.
    # Resolve the origin, integrate in half-periods, then repeatedly average
    # adjacent partial sums to accelerate the alternating tail (Euler).
    edges = np.pi*np.r_[0., 2.**np.arange(-12, 0), np.arange(1, halfwaves+1)]
    x, w = gauss(order)
    t = edges[:-1, None]+np.diff(edges)[:, None]*(1+x)/2
    cosine = np.cos((np.arange(256)+.5)*np.pi/256)
    j1 = np.mean(cosine*np.sin(t[:, :, None]*cosine), axis=2)
    y = (spectrum(t[None, :, :]/radii[:, None, None])*j1*w).sum(2)*np.diff(edges)/2
    acc = np.cumsum(y, axis=1)[:, -halfwaves//2:]
    while acc.shape[1] > 1:
        acc = (acc[:, 1:]+acc[:, :-1])/2
    return acc[:, 0]


def reference_disks(r):
    coarse = integrate_disks(r, lambda k: spatial_response(k, 128), 512, 10, 32, 16)
    fine = integrate_disks(r, lambda k: spatial_response(k, 192), 1024, 12, 48, 20)
    # Known inverse transform pair, independent of the transport solver.
    control = integrate_disks(r, lambda k: 1/np.sqrt(1+k*k), 1024, 12, 48, 20)
    np.testing.assert_allclose(control, -np.expm1(-r), rtol=0, atol=1e-8)
    np.testing.assert_allclose(fine, coarse, rtol=0, atol=1e-8)
    print(f"Disk flux refinement {np.max(abs(fine-coarse)):.3g}, "
          f"control error {np.max(abs(control+np.expm1(-r))):.3g}")
    return fine


def load(path):
    records, offsets = {}, {}
    lines = path.read_text(encoding="ascii", errors="replace").splitlines()
    header, = [s.split()[1:] for s in lines if s.startswith("PROFILE ")]
    frequencies, = [s.split()[1:] for s in lines if s.startswith("FREQUENCIES ")]
    radii = np.array([0, *header[2:], np.inf], float)
    k = np.array([0, *frequencies], float)
    batches, samples = map(int, header[:2])
    bins = len(radii)-1
    for line in lines:
        if line.startswith("OFFSET "):
            _, key, shift = line.split()
            offsets[int(key)] = float(shift)
        if line.startswith("RADIAL "):
            _, key, *values = line.split()
            records.setdefault(int(key), []).append(values)
    if set(records) != set(offsets) or set(records) != {0, 32, 64, 128, -128}:
        raise ValueError("Incomplete profile log")
    if batches < 2 or samples < 1 or not np.all(np.diff(radii) > 0):
        raise ValueError("Invalid profile header")
    print(f"{batches} batches of {samples} trials per condition")
    profiles = {}
    for key, values in records.items():
        rows = np.asarray(values, float)
        if rows.shape != (batches, 2+2*bins+len(k)-1) or not np.isfinite(rows).all():
            raise ValueError(f"Invalid batch data for {key}")
        check("entry reflection", rows[:, 0], 1-ENTRY)
        flux = rows[:, 2:2+2*bins].reshape(batches, 2, bins)
        if flux.min() < 0 or rows[:, 1].min() < 0 or rows[:, 1].mean() >= 1e-6:
            raise ValueError(f"Invalid flux or excessive leakage for {key}")
        profiles[key] = flux, rows[:, 2+2*bins:]
    return radii, k, profiles, offsets


def se(x):
    return x.std(0, ddof=1)/np.sqrt(len(x))


def check(label, x, target, target_se=0.):
    # For correlated cases pass differences, computed batch by batch.
    delta = x.mean(0)-target
    limit = np.hypot(se(x), target_se)
    if not np.isfinite(delta+limit).all() or np.any(np.abs(delta) > 5*limit + 1e-10):
        raise AssertionError(f"{label} delta {delta} SE {limit}")
    return np.max(np.abs(delta)/np.maximum(limit, 1e-10))


def cumulative(rings):
    return np.cumsum(rings, axis=1)[:, :-1]/rings.sum(1, keepdims=True)


def validate(path):
    radii, k, profiles, offsets = load(path)
    ref = profiles[0][0].sum(1)
    cdf = cumulative(ref)
    exact = np.array([spatial_response(t, 128) for t in k])
    finer = np.array([spatial_response(t, 256) for t in k])
    np.testing.assert_allclose(exact, finer, rtol=0, atol=1e-10)
    np.testing.assert_allclose(exact[0], reflectance(128, IOR)-(1-ENTRY), rtol=0, atol=1e-10)
    disks = reference_disks(radii[1:-1])
    expected_rings = np.diff(np.r_[0., disks, exact[0]])
    expected_cdf = disks/exact[0]
    single = -np.diff(single_tail(radii))
    np.testing.assert_allclose(single, -np.diff(single_tail(radii, order=256)), rtol=0, atol=1e-10)
    print("Wavenumber", k, "Quadrature", exact)
    # Pool rare single-scatter exits beyond 2 mfp for the statistical test.
    starts = np.arange(np.flatnonzero(radii == 2.).item()+1)
    for key, (flux, spectrum) in profiles.items():
        rings = flux.sum(1)
        combined = np.column_stack((rings.sum(1), spectrum))
        freq_z = check("modulation", combined, exact)
        single_z = check("single", np.add.reduceat(flux[:, 0], starts, axis=1),
                         np.add.reduceat(single, starts))
        check("multiple", flux[:, 1].sum(1), exact[0]-single.sum())
        print(f"{key:4d} SSS {rings.sum(1).mean():.9f} SE {se(rings.sum(1)):.9f} "
              f"single {flux[:, 0].sum(1).mean():.9f} "
              f"max SE for spectrum {freq_z:.3f}, single {single_z:.3f}")
        c = cumulative(rings)
        radial_z = check("quadrature rings", rings, expected_rings)
        fraction_z = check("quadrature CDF", c, expected_cdf)
        check("multiple rings", flux[:, 1], expected_rings-single)
        print(f"     vs solver max |z| ring {radial_z:.3f}, CDF {fraction_z:.3f}, "
              f"max CDF delta {100*np.max(abs(c.mean(0)-expected_cdf)):.5f} pp")
        if key:
            ring_z = check("ring", rings, ref.mean(0), se(ref))
            cdf_z = check("cdf", c, cdf.mean(0), se(cdf))
            print(f"     vs forward max |z| ring {ring_z:.3f}, CDF {cdf_z:.3f}, "
                  f"max CDF delta {100*np.max(abs(c.mean(0)-cdf.mean(0))):.5f} pp")
    # Isolate the effect of the origin offset using common random numbers.
    for other in (32, -128):
        diff = profiles[128][0]-profiles[other][0]
        observed = diff[:, 0, 0]
        expected = [-np.diff(single_tail(radii[:2], offsets[key]))[0] for key in (128, other)]
        check("paired near-origin shift", observed, expected[0]-expected[1])
        print(f"128 minus {other} single inside first bin {observed.mean():.9g} "
              f"SE {se(observed):.4g} predicted {expected[0]-expected[1]:.9g} "
              f"SSS change {diff.sum((1,2)).mean():.9g} SE {se(diff.sum((1,2))):.4g}")
    # 0.1 mm per optical distance. No finite area for the overflow bin.
    area = np.pi*np.diff((radii[:-1]*.1)**2)
    wk = profiles[64][0].sum(1)
    print("upper_mm  ring_calc  ring_wk  calc/mm2  wk/mm2  CDF_calc  CDF_forward  CDF_wk  SE_wk")
    for values in zip(radii[1:-1]*.1, expected_rings, wk.mean(0), expected_rings[:-1]/area,
                      wk.mean(0)[:-1]/area, expected_cdf, cdf.mean(0),
                      cumulative(wk).mean(0), se(cumulative(wk))):
        print(" ".join(f"{x:.8g}" for x in values))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    validate(parser.parse_args().log)

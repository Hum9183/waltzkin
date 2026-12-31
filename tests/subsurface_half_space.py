"""Normal-incidence total reflectance of an isotropically scattering half-space.

See docs/research/subsurface.md for the derivation and experimental limits.
Only the optional renderer comparison needs Mitsuba 3.
"""
import argparse

import numpy as np


def reflectance(order, ior, albedo=0.9):
    # Integrate over internal cosine. Split at the critical angle and use a
    # squared coordinate at zero and at the start of the transmission range.
    x, w = np.polynomial.legendre.leggauss(order)
    u = (x + 1) / 2
    critical = np.sqrt(1 - ior**-2)
    mu = critical + (1 - critical) * u**2
    weights = w * u * (1 - critical)
    if critical > 0:
        mu = np.r_[critical * u**2, mu]
        weights = np.r_[critical * w * u, weights]

    # d'Eon & McCormick (2019), Eq. 50 with G = 1 in three dimensions.
    kernel = (albedo / 2) * mu[:, None] * weights / (mu[:, None] + mu)
    h = np.ones_like(mu)
    for _ in range(500):
        previous = h
        h = 1 / (1 - kernel @ previous)
        if np.max(np.abs(h - previous)) < 5e-15:
            break
    else:
        raise ArithmeticError("H function did not converge")
    h_normal = 1 / (1 - (albedo / 2) * ((weights / (1 + mu)) @ h))

    # Eq. 77, integrated as outgoing flux per incoming unit of flux.
    scale = (albedo / 2) * mu * weights * h
    first = scale * h_normal / (mu + 1)
    np.testing.assert_allclose(first.sum(), 1 - np.sqrt(1 - albedo) * h_normal,
                               rtol=0, atol=2e-10)  # Eq. 78

    # Return internally reflected flux to the medium until escape or absorption.
    out = np.sqrt(np.maximum(0, 1 - ior**2 * (1 - mu**2)))
    rs = (ior * mu - out) / (ior * mu + out)
    rp = (mu - ior * out) / (mu + ior * out)
    fresnel = (rs**2 + rp**2) / 2
    scatter = scale[:, None] * h / (mu[:, None] + mu)
    flux = np.linalg.solve(np.eye(len(mu)) - scatter * fresnel, first)
    surface = ((ior - 1) / (ior + 1))**2
    return surface + (1 - surface) * ((1 - fresnel) @ flux)


def compare_mitsuba(mi, method, optical_radius, half_extent, top):
    """Probe the top face under unit radiance, with no custom BSDF or imager."""
    tr = mi.ScalarTransform4f
    view = tr().look_at(origin=[0, 0, top + 1], target=[0, 0, top], up=[0, 1, 0])
    footprint = 0.001 * half_extent
    scene = mi.load_dict({
        'type': 'scene',
        'integrator': {'type': method, 'max_depth': -1, 'rr_depth': 5},
        'object': {
            'type': 'cube',
            'to_world': tr().translate([0, 0, top - half_extent]) @ tr().scale([half_extent]*3),
            'bsdf': {'type': 'dielectric', 'int_ior': 1.5, 'ext_ior': 1.0},
            'interior': {'type': 'homogeneous', 'sigma_t': 1.0,
                         'scale': optical_radius / half_extent, 'albedo': 0.9,
                         'phase': {'type': 'isotropic'}},
        },
        'sky': {'type': 'constant', 'radiance': 1.0},
        'camera': {
            'type': 'orthographic',
            'to_world': view @ tr().scale([footprint, footprint, 1]),
            'sampler': {'type': 'independent'},
            'film': {'type': 'hdrfilm', 'width': 64, 'height': 64,
                     'rfilter': {'type': 'box'}, 'pixel_format': 'rgb'},
        },
    })
    first = (361500 if method == 'volpath' else 374100) + 100 * optical_radius
    values = np.array([np.asarray(mi.render(scene, spp=128, seed=first+i), dtype=float).mean((0, 1))
                       for i in range(64)])
    if not np.isfinite(values).all():
        raise ArithmeticError("Invalid radiance")
    r = values[:, 0]
    print(f"{method} optical_radius={optical_radius} half_extent={half_extent} top={top} "
          f"R={r.mean():.8f} SE={r.std(ddof=1)/np.sqrt(len(r)):.8f}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mitsuba", action="store_true", help="Also run the optional CPU comparison")
    args = parser.parse_args()
    for ior, reference in ((1.0, 0.41494747913), (1.5, 0.25991856992)):
        for order in (32, 64, 128, 256):
            value = reflectance(order, ior)
            print(f"IOR {ior} order {order} R {value:.12f}")
            np.testing.assert_allclose(value, reference, rtol=0, atol=1e-10)
    if args.mitsuba:
        import mitsuba as mi
        mi.set_variant('scalar_rgb')
        print(mi.__version__, mi.variant())
        for method in ('volpath', 'volpathmis'):
            for radius in (64, 128):
                compare_mitsuba(mi, method, radius, radius, 0)
                compare_mitsuba(mi, method, radius, 1, 1)
        for extent, z in ((1, 0), (64, 1)):
            compare_mitsuba(mi, 'volpath', 64, extent, z)


if __name__ == "__main__":
    main()

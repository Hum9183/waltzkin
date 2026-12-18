"""Run from the repo root with Python 3 and NumPy. No HDRI required."""
import json
from pathlib import Path

import numpy as np


def exact(f, tint, c):
    # Complex Fresnel for the same Gulbrandsen input as brdf.cpp.
    upper = (1 + np.sqrt(f)) / (1 - np.sqrt(f))
    n = (1-f)/(1+f) + (1-tint)*(upper-(1-f)/(1+f))
    eta = n + 1j*np.sqrt(np.maximum(0, (upper-n)*(n-1/upper)))
    t = np.sqrt(eta**2-1+c*c)
    return (abs((c-t)/(c+t))**2 + abs((eta**2*c-t)/(eta**2*c+t))**2)/2


def schlick(f, c):
    return f+(1-f)*(1-c)**5


def lut_samples():
    # Same 64x64 texel centers and 256 half vectors as integrateBrdf().
    nv = (np.arange(64)[:, None]+0.5)/64
    u = (np.arange(256)+0.5)/256
    phi = 2*np.pi*np.array([int(f'{i:08b}'[::-1], 2)/256 for i in range(256)])
    for r in (np.arange(64)+0.5)/64:
        a2 = r**4
        nh = np.sqrt((1-u)/(1+(a2-1)*u))
        vh = np.sqrt(1-nv**2)*np.sqrt(1-nh**2)*np.cos(phi)+nv*nh
        nl = 2*vh*nh-nv
        gv = np.sqrt(a2+(1-a2)*nv**2)
        gl = np.sqrt(a2+(1-a2)*nl**2)
        w = np.zeros_like(vh)
        np.divide(2*nl*vh, nh*(nv*gl+nl*gv)*256, out=w, where=(vh>0) & (nl>0))
        yield np.clip(vh, 0, 1), w


def polynomial(c, coeff):
    return c*(1-c)**2*(coeff[0]+c*(coeff[1]+c*coeff[2]))


def compare(f, tint, c, basis, grid, poly):
    target = exact(f, tint, c)
    s = schlick(f, c)
    # Unrestricted signed correction, not OpenPBR's artist tint input.
    b = (exact(f, tint, 1/7)-schlick(f, 1/7))/((6/7)**6/7)
    anchor = 1/3
    b2 = (exact(f, tint, anchor)-schlick(f, anchor))/(anchor*(1-anchor)**2)
    residual = np.interp(c, grid, basis)
    coeff = (exact(f, tint, 0.28)-schlick(f, 0.28))/np.interp(0.28, grid, basis)
    scale = (exact(f, tint, 0.28)-schlick(f, 0.28))/polynomial(0.28, poly)
    return np.stack([s, s+b*c*(1-c)**6, s+b2*c*(1-c)**2, s+coeff*residual,
                     s+scale*polynomial(c, poly)])-target


if __name__ == '__main__':
    data = json.loads(Path('assets/builtin/materials/metal.json').read_text())
    colors = np.array([v['baseColor'] for k,v in data['materials'].items() if k.endswith('-10')])
    assert colors.shape == (5, 3)
    grid = np.linspace(0, 1, 128)
    # Independent F0 grid, white tint only. Learn one residual on top of Schlick.
    train = np.linspace(0.05, 0.995, 96)[:, None]
    basis = np.linalg.svd(exact(train, 1, grid)-schlick(train, grid), full_matrices=False)[2][0]
    design = (grid*(1-grid)**2)[:, None]*np.vander(grid, 3, increasing=True)
    poly = np.linalg.lstsq(design, basis, rcond=None)[0]
    print('Normalized polynomial', poly/poly[0])
    c = np.cos(np.deg2rad(np.arange(9001)/100))
    print('Columns: Schlick, signed F82, beta=2, one residual basis, polynomial')
    for tint in [1, 0.5, 0]:
        err = compare(colors[..., None], tint, c, basis, grid, poly)
        print('tint', tint, 'MAE', abs(err).mean(axis=(1,2,3)))
        print('max', abs(err).max(axis=(1,2,3)))
        if tint == 1:
            print('max by material', abs(err).max(axis=(2,3)).T)
    # Additional validation F0s, including values below the training range.
    extra = np.arange(1, 1000, 2)[:, None]/1000
    check = compare(extra, 1, c[::10], basis, grid, poly)
    print('White tint sweep max', abs(check).max(axis=(1,2)))
    print('White tint F0 >= 0.4 max', abs(check[:, extra[:,0] >= 0.4]).max(axis=(1,2)))
    delta = []
    for vh, w in lut_samples():
        err = compare(colors.reshape(-1,1,1), 1, vh, basis, grid, poly)
        delta.append((err*w).sum(axis=-1))
    print('LUT MAE', abs(np.asarray(delta)).mean(axis=(0,2,3)))
    print('LUT max', abs(np.asarray(delta)).max(axis=(0,2,3)))

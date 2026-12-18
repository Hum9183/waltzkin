"""Belcour et al. (2020) four-term reconstruction vs the single-polynomial fit."""
import json
from pathlib import Path
import numpy as np
from metal_fresnel_fit import exact, schlick, polynomial, lut_samples


def decomposition():
    # Reconstruct the two consecutive SVDs of the authors' notebook.
    mu = np.linspace(0, 1, 1000)
    n = np.r_[1.1, np.linspace(1.01, 3, 990)[1:]]
    f = ((n-1)/(n+1))**2
    # Keep the final training reflectance strictly below 1.
    r = np.linspace(0.1, 1, 10)*(1-2e-5)+1e-5
    f = np.r_[f, r][:, None]
    tint = np.r_[np.zeros(n.size), np.ones(r.size)][:, None]
    curves = (exact(f, tint, mu)-f)/(1-f)
    first = np.abs(np.linalg.svd(curves, full_matrices=False)[2][0])
    first /= first.max()
    modes = np.linalg.svd(curves-first, full_matrices=False)[2][:2]
    modes /= abs(modes).max(axis=1)[:, None]
    i = abs(modes[0]).argmax()
    j = max([modes[1].argmin(), modes[1].argmax()], key=lambda x: abs(x-i))
    print('Projection indices', i, j)
    return mu, np.vstack([first,modes]), [i,j]


def project(f, tint, grid, basis, indices):
    h = grid[indices]
    delta = exact(f[:,None],tint,h)-f[:,None]-(1-f[:,None])*basis[0,indices]
    return np.linalg.solve(basis[1:,indices].T,delta.T).T


def evaluate(mu, f, tint, grid, basis, coeff):
    p = [1., -0.886916, 0.351617]
    c = (exact(f,tint,0.28)-schlick(f,0.28))/polynomial(0.28,p)
    b = np.array([np.interp(mu, grid, v) for v in basis])
    reconstructed = f[:,None]+np.column_stack([1-f,coeff])@b
    ref = exact(f[:,None],tint,mu)
    s = schlick(f[:,None],mu)
    return np.array([s, s+c[:,None]*polynomial(mu,p), reconstructed])-ref


if __name__ == '__main__':
    data = json.loads(Path('assets/builtin/materials/metal.json').read_text())
    f = np.array([v['baseColor'] for k,v in data['materials'].items() if k.endswith('-10')]).flatten()
    grid,basis,indices = decomposition()
    mu = np.cos(np.deg2rad(np.arange(9001)/100))
    for tint in (1, 0.5, 0):
        coeff = project(f,tint,grid,basis,indices)
        err = abs(evaluate(mu,f,tint,grid,basis,coeff))
        print('Angle',tint,err.mean((1,2)),err.max((1,2)))
        integrated = []
        for vh,w in lut_samples():
            errors = evaluate(vh.ravel(), f,tint,grid,basis,coeff)
            integrated.append((errors.reshape(3,len(f),64,256)*w).sum(-1))
        e = abs(np.asarray(integrated))
        print('Split',tint,e.mean((0,2,3)),e.max((0,2,3)))

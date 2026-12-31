"""Generate a closed pinna-like test mesh. Dimensions are synthetic, in mm."""
import argparse
from pathlib import Path

import numpy as np

from subsurface_images import save_rgb
from subsurface_rgb import denoise


Y = np.array([.2126, .7152, .0722])


def geometry(n):
    # Rings cover both surfaces and meet at the silhouette. One pole at
    # each end avoids duplicate boundary vertices or an open ear canal.
    phi = np.linspace(-np.pi/2, np.pi/2, n+1)[1:-1, None]
    theta = np.arange(2*n)[None, :]*np.pi/n
    y = 30*np.sin(phi)
    left = (-15.2 - .055*y + 2.7*np.exp(-((y+17)/6)**2)
            + 2.5*np.exp(-((y-2)/5)**2) + 1.3*np.exp(-((y+10)/2.5)**2))
    right = 17.4 + .11*y - 3.5*np.exp(-((y+21)/5)**2)
    mid = .17*y - .9
    u = np.sin(theta)
    x = mid + np.cos(phi)*u*((right-left)/2 + u*(right+left)/2)
    edge = np.cos(phi)*np.abs(np.cos(theta))
    edge /= np.sqrt(.045+.955*edge**2)
    y = np.broadcast_to(y, x.shape)

    def bump(cx, cy, rx, ry):
        return np.exp(-((x-cx)/rx)**2-((y-cy)/ry)**2)

    def ridge(width, points):
        # Cubic interpolation through a short set of control points.
        p = np.array([points[0], *points, points[-1]], dtype=float)
        a, b, c, d = p[:-3], p[1:-2], p[2:-1], p[3:]
        t = np.linspace(0, 1, 12, endpoint=False)[:, None, None]
        curve = b + .5*t*(c-a + t*(2*a-5*b+4*c-d + t*(3*(b-c)+d-a)))
        dist2 = np.full_like(x, np.inf)
        line = np.vstack([curve.transpose(1, 0, 2).reshape(-1, 2), points[-1]])
        for (cx, cy), (dx, dy) in zip(line[:-1], np.diff(line, axis=0)):
            u = np.clip(((x-cx)*dx+(y-cy)*dy)/(dx*dx+dy*dy), 0, 1)
            np.minimum(dist2, (x-cx-u*dx)**2+(y-cy-u*dy)**2, out=dist2)
        return np.exp(-dist2/width**2)

    rim = ridge(3.2, [(-2, 3), (-8, 5), (-11, 10), (-10, 17), (-5, 24),
                      (2, 27), (9, 26), (15, 20), (17, 12), (16, 3),
                      (13, -7), (9, -15), (4, -20)])
    fold = ridge(3.6, [(-4, -14), (2, -11), (6, -5), (7, 2), (5, 8),
                       (2, 12), (3, 17), (6, 21)])
    fork = ridge(2.4, [(-6, 13), (-1, 12), (2, 11), (5, 7)])
    bowl = bump(-3, -3, 8, 9)
    canal = bump(-8.2, -4.7, 3.6, 4.1)
    tragus = bump(-14, -4.3, 3.7, 5.4)
    lobe = bump(-6, -23, 9.7, 7.2)
    root = bump(-12, 2, 5, 15)
    lower = bump(-2, -13.5, 4, 3)
    height = (1.1 + .11*x + .035*y + 5.7*rim + 4.6*fold + 2.9*fork
              - 5.1*bowl - 4.4*canal + 6*tragus + 2.1*lobe + 2.5*lower)
    thickness = (1.28 + 3.9*rim + 2.7*fold + 1.8*fork + 4.2*tragus
                 + 6.6*lobe + 3.4*root + 1.6*lower + .65*canal)
    z = height - thickness*.5 + .5*thickness*edge*np.sign(np.cos(theta))
    pts = np.column_stack((x.ravel(), y.ravel(), z.ravel()))
    poles = [[mid[j, 0], 30*s, z[j].mean()] for j, s in [(0, -1), (-1, 1)]]
    vertices = np.vstack((pts, poles))*.1
    grid = np.arange(len(pts)).reshape(n-1, 2*n)
    wrap = np.roll(grid, -1, axis=1)
    a, b, c, d = grid[:-1], wrap[:-1], wrap[1:], grid[1:]
    tri = lambda *v: np.stack(np.broadcast_arrays(*v), axis=-1).reshape(-1, 3)
    faces = np.vstack((tri(a, b, c), tri(a, c, d), tri(len(pts), wrap[0], grid[0]),
                       tri(len(pts)+1, grid[-1], wrap[-1])))
    return vertices, faces


def generate(folder, n):
    vertices, faces = geometry(n)
    vertices = vertices.astype("<f4")
    faces = faces.astype("<i4")
    edges = np.stack([faces, np.roll(faces, -1, axis=1)], axis=2).reshape(-1, 2)
    keys = edges.astype(np.int64) @ [len(vertices), 1]
    assert len(np.unique(keys)) == len(keys)
    np.testing.assert_array_equal(np.sort(keys), np.sort(edges[:, ::-1].astype(np.int64) @ [len(vertices), 1]))
    assert len(vertices)-len(keys)//2+len(faces) == 2
    a, b, c = vertices[faces].transpose(1, 0, 2).astype(float)
    crosses = np.cross(b-a, c-a)
    assert np.linalg.norm(crosses, axis=1).min() > 1e-10
    assert (a*crosses).sum() > 0
    pivot = (vertices.min(0)+vertices.max(0))*.5
    radius = np.linalg.norm(vertices-pivot, axis=1).max()
    folder.mkdir(parents=True, exist_ok=True)
    path = folder/"sss-ear.ply"
    with path.open("wb") as out:
        out.write(("ply\nformat binary_little_endian 1.0\n"
                   f"element vertex {len(vertices)}\nproperty float x\nproperty float y\nproperty float z\n"
                   f"element face {len(faces)}\nproperty list uchar int vertex_indices\nend_header\n").encode())
        vertices.tofile(out)
        packed = np.empty(len(faces), dtype=[("count", "u1"), ("indices", "<i4", 3)])
        packed["count"], packed["indices"] = 3, faces
        packed.tofile(out)
    path.with_suffix(".txt").write_text(f"{len(faces)} {radius:.9g} " +
                                      " ".join(f"{v:.9g}" for v in pivot), encoding="ascii")
    print("triangles", len(faces), "extent mm", np.ptp(vertices, axis=0)*10)


def read_pixels(name, spp):
    q = np.fromfile(name, "<f4").reshape(320, 320, 2, 26).astype(float)
    q[..., :24] /= spp
    q[..., 25] /= spp
    if not (np.isfinite(q).all() and (q >= 0).all() and (q[..., 25] <= 1).all()):
        raise ValueError(f"Invalid measurements in {name}")
    np.testing.assert_array_equal(q[:, :, 0, 24:], q[:, :, 1, 24:])
    return q


def load(folder, faces, spp, seed):
    q = read_pixels(folder/f"sss-pinna-{faces}-320-{spp}-{seed}.bin", spp)
    for i in (0, 12):
        np.testing.assert_array_equal(q[:, :, 0, i+3:i+6], q[:, :, 1, i+3:i+6])
        a, clear, rehit, sss = np.split(q[..., i:i+12], 4, axis=-1)
        # Re-hits and SSS overlap. Clear paths are disjoint from both.
        if np.any(clear + np.maximum(sss, rehit) > a*1.0001):
            raise ValueError("Inconsistent component totals")
    return q


def pictures(dst, frame, oidn):
    alpha = frame[:, :, 0, 25:26]
    scale = 3.6
    matte = (1-alpha)*np.array([.014, .017, .023])/scale

    def view(image, filtered=False):
        if filtered:
            image = denoise(image.reshape(-1, 3), oidn).reshape(image.shape)
            image = np.where(alpha > 0, image, 0)
        return (image+matte)[:, 48:272]

    for filtering in ([False, True] if oidn else [False]):
        rows = [np.hstack([view(frame[:, :, mode, i:i+3], filtering) for mode in (1, 0)])
                for i in (0, 12)]
        suffix = "oidn" if filtering else "raw"
        save_rgb(dst/f"ear-{suffix}.png", np.vstack(rows), scale)
    layers = [view(frame[:, :, 1, i:i+3]) for i in (12, 15, 21)]
    save_rgb(dst/"ear-back-layers.png", np.hstack(layers), scale)


def summarize(folder, dst, oidn, check_mesh):
    frames = np.stack([load(folder, 146688, 256, k) for k in range(4)])
    avg = frames.mean(0)
    valid = avg[:, :, 0, 25] == 1
    t = avg[:, :, 0, 24]
    if not valid.any() or not (t[valid] > 0).all():
        raise ValueError("Missing opposite face")
    print("Chord min, median, max (mm)", np.percentile(t[valid], [0, 50, 100]).round(4))
    print("Y, clear %, rehit %, SSS % by mode (refraction, diffuse), paired delta % per seed")
    for offset, light in [(0, "front"), (12, "back")]:
        for group, mask in [("all", valid), ("thin", valid & (t < 2)), ("thick", valid & (t >= 6))]:
            if not mask.any():
                raise ValueError("Empty thickness group")
            values = frames[:, mask, :, offset:offset+12].reshape(4, -1, 2, 4, 3) @ Y
            means = values.mean((0, 1))
            means[:, 1:] *= 100/means[:, :1]
            delta = values[..., 0].mean(1)
            print(light, group, mask.sum(), means.round(5).tolist(),
                  (100*(delta[:, 1]/delta[:, 0]-1)).round(3))
    if check_mesh:
        meshes = np.stack([load(folder, n, 64, 8) for n in (36480, 146688, 588288)])
        common = valid & (meshes[..., 0, 25].min(0) == 1)
        for i in (0, 12):
            y = meshes[:, common, :, i:i+3] @ Y
            print("Mesh check", i, common.sum(), y.mean(1).round(6))
    dst.mkdir(parents=True, exist_ok=True)
    pictures(dst, avg, oidn)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--rings", type=int, default=192, choices=(96, 192, 384))
    parser.add_argument("--report", type=Path, help="Analyze existing runs and write PNGs here")
    parser.add_argument("--oidn", type=Path, help="Optional oidnDenoise executable for Beauty previews")
    parser.add_argument("--check-mesh", action="store_true", help="Compare the three 64 spp runs")
    args = parser.parse_args()
    if args.report:
        summarize(args.folder, args.report, args.oidn.resolve() if args.oidn else None, args.check_mesh)
    else:
        generate(args.folder, args.rings)

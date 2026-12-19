"""Z-buffered flat-shaded preview renderer with optional translucent materials."""
import numpy as np
from PIL import Image
from mesh import rot_x, rot_y, compose


def render(mesh, colors, size=420, yaw=25, pitch=-10, alpha=None, bg=(0, 0, 0), light=(0.4, 0.6, 0.7), ext=None):
    alpha = alpha or {}
    xf = compose(rot_y(yaw), rot_x(pitch))
    lo, hi = mesh.bounds()
    ext = ext or max(np.abs(lo).max(), np.abs(hi).max()) * 1.12
    s = (size / 2) / ext
    L = np.array(light, float); L /= np.linalg.norm(L)
    H = L + np.array([0, 0, 1.0]); H /= np.linalg.norm(H)
    img = np.zeros((size, size, 3), float); img[:] = bg
    zbuf = np.full((size, size), -1e9)
    ys, xs = np.mgrid[0:size, 0:size]
    xs = xs + 0.5; ys = ys + 0.5
    opaque, xlu = [], []
    for mat, ts in mesh.tris.items():
        for t in ts:
            p = np.array([xf(v) for v in t])
            n = np.cross(p[1] - p[0], p[2] - p[0]); ln = np.linalg.norm(n)
            if ln < 1e-9 or n[2] <= 0:
                continue
            n /= ln
            shade = 0.35 + 0.65 * max(0.0, n @ L)
            spec = max(0.0, n @ H) ** 18
            c = np.clip(np.array(colors[mat], float) * shade + 255 * 0.35 * spec, 0, 255)
            (xlu if mat in alpha else opaque).append((p, c, alpha.get(mat, 255) / 255))
    def raster(p, c, a, write_z):
        sx = size / 2 + p[:, 0] * s; sy = size / 2 - p[:, 1] * s
        x0, x1 = int(max(0, np.floor(sx.min()))), int(min(size, np.ceil(sx.max())))
        y0, y1 = int(max(0, np.floor(sy.min()))), int(min(size, np.ceil(sy.max())))
        if x0 >= x1 or y0 >= y1:
            return
        X = xs[y0:y1, x0:x1]; Y = ys[y0:y1, x0:x1]
        d = (sy[1] - sy[2]) * (sx[0] - sx[2]) + (sx[2] - sx[1]) * (sy[0] - sy[2])
        if abs(d) < 1e-12:
            return
        w0 = ((sy[1] - sy[2]) * (X - sx[2]) + (sx[2] - sx[1]) * (Y - sy[2])) / d
        w1 = ((sy[2] - sy[0]) * (X - sx[2]) + (sx[0] - sx[2]) * (Y - sy[2])) / d
        w2 = 1 - w0 - w1
        inside = (w0 >= -1e-6) & (w1 >= -1e-6) & (w2 >= -1e-6)
        z = w0 * p[0, 2] + w1 * p[1, 2] + w2 * p[2, 2]
        zb = zbuf[y0:y1, x0:x1]
        mask = inside & (z > zb + 1e-4)
        reg = img[y0:y1, x0:x1]
        reg[mask] = reg[mask] * (1 - a) + c * a
        if write_z:
            zb[mask] = z[mask]
    for p, c, a in opaque:
        raster(p, c, a, True)
    xlu.sort(key=lambda t: t[0][:, 2].mean())
    for p, c, a in xlu:
        raster(p, c, a, False)
    return Image.fromarray(img.astype(np.uint8))

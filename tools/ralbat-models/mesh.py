import math
import numpy as np


class Mesh:
    """Triangle soup grouped by material name. Flat shading: every triangle keeps its own normal."""

    def __init__(self):
        self.tris = {}  # material -> list of (p0, p1, p2) numpy arrays

    def tri(self, mat, a, b, c, outward_from=None, double=False):
        a, b, c = (np.asarray(p, float) for p in (a, b, c))
        n = np.cross(b - a, c - a)
        if np.linalg.norm(n) < 1e-9:
            return
        if outward_from is not None:
            centre = (a + b + c) / 3
            if np.dot(n, centre - np.asarray(outward_from, float)) < 0:
                b, c = c, b
        self.tris.setdefault(mat, []).append((a, b, c))
        if double:
            self.tris[mat].append((a, c, b))

    def quad(self, mat, a, b, c, d, **kw):
        self.tri(mat, a, b, c, **kw)
        self.tri(mat, a, c, d, **kw)

    def poly(self, mat, pts, **kw):
        """Fan-triangulate a convex polygon."""
        for i in range(1, len(pts) - 1):
            self.tri(mat, pts[0], pts[i], pts[i + 1], **kw)

    def merge(self, other, xform=None):
        for mat, tris in other.tris.items():
            for t in tris:
                if xform is not None:
                    t = tuple(xform(p) for p in t)
                self.tris.setdefault(mat, []).append(t)

    def transformed(self, fn):
        m = Mesh()
        m.merge(self, fn)
        return m

    def count(self):
        return sum(len(t) for t in self.tris.values())

    def bounds(self):
        pts = np.array([p for ts in self.tris.values() for t in ts for p in t])
        return pts.min(0), pts.max(0)


def rot_y(deg):
    r = math.radians(deg)
    c, s = math.cos(r), math.sin(r)
    return lambda p: np.array([c * p[0] + s * p[2], p[1], -s * p[0] + c * p[2]])


def rot_z(deg):
    r = math.radians(deg)
    c, s = math.cos(r), math.sin(r)
    return lambda p: np.array([c * p[0] - s * p[1], s * p[0] + c * p[1], p[2]])


def rot_x(deg):
    r = math.radians(deg)
    c, s = math.cos(r), math.sin(r)
    return lambda p: np.array([p[0], c * p[1] - s * p[2], s * p[1] + c * p[2]])


def translate(dx, dy, dz):
    return lambda p: np.asarray(p, float) + np.array([dx, dy, dz])


def compose(*fns):
    def f(p):
        for fn in fns:
            p = fn(p)
        return p
    return f


def extrude(mesh, mat, outline, z0, z1, cap=True, triangles=None):
    """Extrude a polygon outline (list of 2D points, CCW seen from +Z) between z0 (back) and z1 (front).
    triangles: optional list of index triples for non-convex caps."""
    n = len(outline)
    front = [np.array([x, y, z1]) for x, y in outline]
    back = [np.array([x, y, z0]) for x, y in outline]
    if cap:
        if triangles is None:
            triangles = [(0, i, i + 1) for i in range(1, n - 1)]
        for i, j, k in triangles:
            mesh.tri(mat, front[i], front[j], front[k])
            mesh.tri(mat, back[i], back[k], back[j])
    for i in range(n):
        j = (i + 1) % n
        mesh.quad(mat, back[i], back[j], front[j], front[i])


def ear_clip(outline):
    """Triangulate a simple CCW polygon; returns index triples."""
    idx = list(range(len(outline)))
    pts = [np.array(p, float) for p in outline]
    out = []

    def cross(o, a, b):
        return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])

    def inside(p, a, b, c):
        return cross(a, b, p) >= 0 and cross(b, c, p) >= 0 and cross(c, a, p) >= 0

    guard = 0
    while len(idx) > 3 and guard < 10000:
        guard += 1
        for k in range(len(idx)):
            i0, i1, i2 = idx[k - 1], idx[k], idx[(k + 1) % len(idx)]
            a, b, c = pts[i0], pts[i1], pts[i2]
            if cross(a, b, c) <= 1e-9:
                continue
            if any(inside(pts[j], a, b, c) for j in idx if j not in (i0, i1, i2)):
                continue
            out.append((i0, i1, i2))
            idx.pop(k)
            break
    out.append(tuple(idx))
    return out


def tube(mesh, mat, path, radius, sides=5, cap_start=True, cap_end=True, radius_fn=None):
    """Polygonal tube along a 3D path (list of points)."""
    path = [np.asarray(p, float) for p in path]
    rings = []
    prev_n = None
    for i, p in enumerate(path):
        t = path[min(i + 1, len(path) - 1)] - path[max(i - 1, 0)]
        t /= np.linalg.norm(t)
        ref = prev_n if prev_n is not None else (np.array([0, 0, 1.0]) if abs(t[2]) < 0.9 else np.array([1.0, 0, 0]))
        nrm = ref - np.dot(ref, t) * t
        nrm /= np.linalg.norm(nrm)
        prev_n = nrm
        b = np.cross(t, nrm)
        r = radius_fn(i / (len(path) - 1)) if radius_fn else radius
        rings.append([p + r * (math.cos(2 * math.pi * k / sides) * nrm + math.sin(2 * math.pi * k / sides) * b) for k in range(sides)])
    for i in range(len(rings) - 1):
        c = (path[i] + path[i + 1]) / 2
        for k in range(sides):
            k2 = (k + 1) % sides
            mesh.quad(mat, rings[i][k], rings[i][k2], rings[i + 1][k2], rings[i + 1][k], outward_from=c)
    if cap_start:
        mesh.poly(mat, rings[0], outward_from=path[0] + (path[0] - path[1]) * -1)
    if cap_end:
        mesh.poly(mat, rings[-1], outward_from=path[-1] - (path[-1] - path[-2]))

import math
import numpy as np
from mesh import Mesh, tube

COLORS = {
    "wood": (125, 66, 28),
    "wood_dark": (92, 46, 18),
    "leaf": (70, 165, 35),
    "leaf_light": (125, 205, 60),
    "gold": (225, 165, 35),
}
SEG = 9


def body_profile():
    # (y, radius) from top to bottom: rounded acorn that narrows to a point.
    return [(14, 15.5), (8, 19.5), (0, 20.5), (-8, 18.5), (-16, 14), (-23, 8), (-28, 2.5)]


def surface_point(y, ang):
    prof = body_profile()
    for (y0, r0), (y1, r1) in zip(prof, prof[1:]):
        if y1 <= y <= y0:
            r = r0 + (r1 - r0) * (y0 - y) / (y0 - y1)
            break
    else:
        r = prof[0][1] if y > prof[0][0] else prof[-1][1]
    return np.array([r * math.sin(ang), y, r * math.cos(ang) * 0.92])


def build():
    m = Mesh()
    prof = body_profile()
    rings = []
    for y, r in prof:
        rings.append([np.array([r * math.sin(2 * math.pi * k / SEG), y, r * math.cos(2 * math.pi * k / SEG) * 0.92]) for k in range(SEG)])
    for i in range(len(rings) - 1):
        for k in range(SEG):
            k2 = (k + 1) % SEG
            mat = "wood" if (k + i) % 3 else "wood_dark"
            m.quad(mat, rings[i][k], rings[i][k2], rings[i + 1][k2], rings[i + 1][k], outward_from=(0, (prof[i][0] + prof[i + 1][0]) / 2, 0))
    # Golden tip at the bottom.
    tip = np.array([0, -34.0, 0])
    for k in range(SEG):
        k2 = (k + 1) % SEG
        m.tri("gold", rings[-1][k], rings[-1][k2], tip, outward_from=(0, -20, 0))

    # Leaf cap: low dome on top plus pointed leaves hanging over the rim.
    top = rings[0]
    dome = [np.array([p[0] * 0.75, 19.0, p[2] * 0.75]) for p in top]
    apex = np.array([0, 22.0, 0])
    for k in range(SEG):
        k2 = (k + 1) % SEG
        m.quad("leaf", top[k], top[k2], dome[k2], dome[k], outward_from=(0, 10, 0))
        m.tri("leaf_light" if k % 2 else "leaf", dome[k], dome[k2], apex, outward_from=(0, 10, 0))
    leaves = 7
    for k in range(leaves):
        a = 2 * math.pi * (k + 0.3) / leaves
        d = np.array([math.sin(a), 0, math.cos(a) * 0.92])
        side = np.array([math.cos(a), 0, -math.sin(a) * 0.92])
        base_c = np.array([0, 18.5, 0]) + d * 11
        tipp = np.array([0, 3.0 - 4 * (k % 2), 0]) + d * 28
        mid = (base_c + tipp) / 2 + np.array([0, 4.5, 0]) + d * 2.5
        l = base_c - side * 9
        r = base_c + side * 9
        ml = mid - side * 9
        mr = mid + side * 9
        mat = "leaf_light" if k % 2 else "leaf"
        for tri in ((l, ml, mid), (l, mid, base_c), (base_c, mid, r), (r, mid, mr), (ml, tipp, mid), (mid, tipp, mr)):
            m.tri(mat, *tri, outward_from=(0, 0, 0))
        under = -np.array([0, 1.4, 0])
        for tri in ((l, ml, mid), (l, mid, base_c), (base_c, mid, r), (r, mid, mr), (ml, tipp, mid), (mid, tipp, mr)):
            m.tri("leaf", *[p + under for p in tri], outward_from=(0, 60, 0))

    # Two leaves standing up behind the stem, as in the concept art.
    for base, tipp, w in ((np.array([6, 20, -3.0]), np.array([20, 36, -6.0]), 6.5), (np.array([10, 19, 2.0]), np.array([27, 27, 0.0]), 5.5)):
        axis = tipp - base
        side = np.cross(axis, np.array([0, 0, 1.0]))
        side = side / np.linalg.norm(side) * w
        mid = base + axis * 0.45 + np.array([0, 0, 2.5])
        pts = [base, mid + side, tipp, mid - side]
        for a, b, c in ((pts[0], pts[1], pts[2]), (pts[0], pts[2], pts[3])):
            m.tri("leaf_light", a, b, c, double=True)

    # Curled golden stem.
    path = []
    for i in range(14):
        u = i / 13
        if u < 0.45:
            path.append(np.array([-2 - 6 * u, 21 + 26 * u, 0]))
        else:
            ang = (u - 0.45) / 0.55 * 1.6 * math.pi
            cx, cy, rr = -14.5, 32.5, 7.0
            path.append(np.array([cx + rr * math.cos(ang), cy + rr * math.sin(ang) + 0.0 * u, 0]))
    path[6] = (path[5] + path[7]) / 2 + np.array([0.3, 0.6, 0])
    tube(m, "gold", path, 2.8, sides=5, radius_fn=lambda u: 3.0 - 1.4 * u)

    # Raised golden spiral on the front of the body.
    spiral = []
    turns = 2.1
    n = 34
    for i in range(n):
        u = i / (n - 1)
        th = u * turns * 2 * math.pi
        rad = 1.5 + 10.5 * u
        x, y = rad * math.cos(th), -4 + rad * math.sin(th)
        ang = math.asin(max(-1, min(1, x / 21)))
        p = surface_point(y, ang)
        p = p + np.array([0, 0, 1.6])
        spiral.append(p)
    tube(m, "gold", spiral, 1.9, sides=4, radius_fn=lambda u: 1.7 + 1.1 * u)
    return m

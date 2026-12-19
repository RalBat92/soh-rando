import math
import numpy as np
from mesh import Mesh, extrude, ear_clip

COLORS = {"gold": (235, 175, 40), "gold_dark": (200, 140, 25), "symbol": (45, 30, 10)}
HEAD_C = (-9.0, -20.0)
HEAD_SIDES = 10


def body():
    m = Mesh()
    cx, cy = HEAD_C
    rings = [(10.0, 7.0), (13.6, 4.4), (14.8, 0.0), (13.6, -4.4), (10.0, -7.0)]
    pts = []
    for r, z in rings:
        pts.append([np.array([cx + r * math.cos(2 * math.pi * (k + 0.5) / HEAD_SIDES), cy + r * math.sin(2 * math.pi * (k + 0.5) / HEAD_SIDES) * 0.92, z]) for k in range(HEAD_SIDES)])
    centre = np.array([cx, cy, 0])
    for i in range(len(rings) - 1):
        for k in range(HEAD_SIDES):
            k2 = (k + 1) % HEAD_SIDES
            mat = "gold" if (k + i) % 2 else "gold_dark"
            m.quad(mat, pts[i][k], pts[i][k2], pts[i + 1][k2], pts[i + 1][k], outward_from=centre)
    m.poly("gold", pts[0], outward_from=centre)
    m.poly("gold", pts[-1], outward_from=centre)

    # Stem: a square-ish beam rising from the right side of the head.
    stem = [(2.0, -19.0), (6.8, -21.0), (6.8, 36.0), (2.0, 34.5)]
    extrude(m, "gold", stem, -3.6, 3.6)
    # Flag: thick wedge sweeping down to the right.
    flag = [(6.8, 36.0), (6.8, 23.0), (11.0, 20.5), (16.0, 15.0), (20.5, 9.0), (22.0, 14.0), (21.5, 21.0), (17.5, 28.0), (12.0, 33.0)]
    flag = flag[::-1] if _area(flag) < 0 else flag
    extrude(m, "gold_dark", flag, -3.0, 3.0, triangles=ear_clip(flag))
    return m


def _area(poly):
    return sum(poly[i][0] * poly[(i + 1) % len(poly)][1] - poly[(i + 1) % len(poly)][0] * poly[i][1] for i in range(len(poly))) / 2


def symbol(button):
    """Raised dark symbol on the flat front of the head."""
    m = Mesh()
    s = 0.9
    tri_up = [(0, 6.5), (-7, -5), (7, -5)]
    shapes = {
        "C_UP": [tri_up],
        "C_DOWN": [[(x, -y) for x, y in tri_up]],
        "C_LEFT": [[(-y, x) for x, y in tri_up]],
        "C_RIGHT": [[(y, -x) for x, y in tri_up]],
        "A": [
            [(-7.0, -6.5), (-4.2, -6.5), (0.0, 3.4), (-1.6, 6.5)],
            [(4.2, -6.5), (7.0, -6.5), (1.6, 6.5), (0.0, 3.4)],
            [(-1.6, 6.5), (0.0, 3.4), (1.6, 6.5)],
            [(-3.3, -2.2), (3.3, -2.2), (2.5, 0.2), (-2.5, 0.2)],
        ],
    }
    cx, cy = HEAD_C
    for shape in shapes[button]:
        pts = [(cx + x * s, cy + y * s) for x, y in shape]
        if _area(pts) < 0:
            pts = pts[::-1]
        extrude(m, "symbol", pts, 6.6, 7.9)
    return m


def build(button="A"):
    m = body()
    m.merge(symbol(button))
    return m

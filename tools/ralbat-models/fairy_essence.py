import math
import numpy as np
from mesh import Mesh, extrude, rot_y, compose, translate

COLORS = {
    "gold": (230, 170, 40),
    "crystal": (35, 95, 235),
    "crystal_light": (90, 175, 255),
    "wing": (205, 225, 255),
}
ALPHA = {"wing": 150}


def hexagon(w, top, bot, shoulder_top, shoulder_bot):
    return [(0, top), (-w, shoulder_top), (-w, shoulder_bot), (0, bot), (w, shoulder_bot), (w, shoulder_top)]


def build():
    m = Mesh()
    # Crystal: elongated hexagonal gem with faceted front and back.
    outer = hexagon(9.5, 23, -27, 11, -13)
    inner = [(x * 0.5, y * 0.55 + 1) for x, y in outer]
    ring = [np.array([x, y, 0.0]) for x, y in outer]
    for side, zi, zc in ((1, 4.2, 6.0), (-1, -4.2, -6.0)):
        inn = [np.array([x, y, zi]) for x, y in inner]
        centre = np.array([0.0, 2.0, zc])
        for i in range(6):
            j = (i + 1) % 6
            mat = "crystal_light" if i in (0, 5) else "crystal"
            m.quad(mat, ring[i], ring[j], inn[j], inn[i], outward_from=(0, 0, -side * 20))
            mat2 = "crystal_light" if i in (0, 4) else "crystal"
            m.tri(mat2, inn[i], inn[j], centre, outward_from=(0, 0, -side * 20))

    # Gold frame around the crystal (front bevel, outer wall, back).
    frame_out = [(x * 1.32, y * 1.16 + (2 if y > 0 else -1)) for x, y in outer]
    fo_f = [np.array([x, y, 2.6]) for x, y in frame_out]
    fo_b = [np.array([x, y, -2.6]) for x, y in frame_out]
    fi_f = [np.array([x, y, 1.4]) for x, y in outer]
    fi_b = [np.array([x, y, -1.4]) for x, y in outer]
    for i in range(6):
        j = (i + 1) % 6
        m.quad("gold", fi_f[i], fi_f[j], fo_f[j], fo_f[i], outward_from=(0, 0, -30))
        m.quad("gold", fi_b[i], fi_b[j], fo_b[j], fo_b[i], outward_from=(0, 0, 30))
        m.quad("gold", fo_f[i], fo_f[j], fo_b[j], fo_b[i], outward_from=(0, 0, 0))
    # Finial: chevron arrowhead above the frame.
    top_y = frame_out[0][1]
    arrow = [(0, top_y + 13), (-8.5, top_y + 3.5), (-4, top_y + 3.5), (-2.4, top_y - 1), (2.4, top_y - 1), (4, top_y + 3.5), (8.5, top_y + 3.5)]
    _bevelled_plate(m, "gold", arrow, 3.4, 1.6)
    # Small spike below.
    bot_y = frame_out[3][1]
    spike = [(0, bot_y - 6), (-3, bot_y + 1), (3, bot_y + 1)]
    _bevelled_plate(m, "gold", spike, 2.6, 1.2)

    # Wings: two pairs of flat, double-sided translucent wings behind the frame.
    for length, width, angle, base, z in ((36, 19, 40, (10, 5), -3.2), (25, 13, -24, (10, -10), -3.6)):
        wing = _leaf(length, width, 10)
        for sign in (1, -1):
            r = math.radians(angle)
            c, s = math.cos(r), math.sin(r)
            pts = [np.array([sign * (base[0] + x * c - y * s), base[1] + x * s + y * c, 0.0]) for x, y in wing]
            xf = compose(translate(-sign * base[0], 0, 0), rot_y(sign * 20), translate(sign * base[0], 0, z))
            pts = [xf(q) for q in pts]
            centre = sum(pts) / len(pts)
            for i in range(len(pts)):
                m.tri("wing", centre, pts[i], pts[(i + 1) % len(pts)], double=True)
    return m


def _bevelled_plate(m, mat, outline, thick, bevel):
    """Plate with a raised centre line so it catches light like the game's metal pieces."""
    n = len(outline)
    cx = sum(p[0] for p in outline) / n
    cy = sum(p[1] for p in outline) / n
    front_edge = [np.array([x, y, thick / 2 - bevel]) for x, y in outline]
    back_edge = [np.array([x, y, -thick / 2 + bevel]) for x, y in outline]
    fc = np.array([cx, cy, thick / 2 + 0.6])
    bc = np.array([cx, cy, -thick / 2 - 0.6])
    for i in range(n):
        j = (i + 1) % n
        m.tri(mat, front_edge[i], front_edge[j], fc, outward_from=(cx, cy, -50))
        m.tri(mat, back_edge[i], back_edge[j], bc, outward_from=(cx, cy, 50))
        m.quad(mat, front_edge[i], front_edge[j], back_edge[j], back_edge[i], outward_from=(cx, cy, 0))


def _leaf(length, width, segments):
    """Teardrop wing outline along +X, base at origin."""
    pts = []
    for k in range(segments + 1):
        u = k / segments
        x = length * u
        y = width * 0.5 * math.sin(math.pi * u) * (1.0 - 0.35 * u)
        pts.append((x, y))
    for k in range(segments - 1, 0, -1):
        u = k / segments
        pts.append((length * u, -width * 0.5 * math.sin(math.pi * u) * (1.0 - 0.35 * u)))
    return pts

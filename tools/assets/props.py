"""Living-world props (HANDOFF4 D): interiors, market and outdoor pieces in the characters' toon language.

Flat vertex colour on the existing `anime_white` layer (no new textures), ink outline on the main forms,
<= 1.5k triangles each, no rig. Space: metres, +Y up, the front faces +Z, origin on the floor at the
footprint's centre (prop_torch_bracket: origin on the wall, +Z out of it). Flames, coals and lantern glass
are emissive (vertex emis). prop_banner's cloth carries vertex wind (0 at the pole, up to 0.6 at the free
edge) so the engine's foliage sway can move it; everything else has none.
"""
import math

import numpy as np

from anime import ellipsoid, hex2, tube
from common import Mesh
from viewmodel import _box, _wind

I3 = np.eye(3)
WOOD, DARK, PALE, IRON, STONE = "#8a6a44", "#5a3e28", "#b08a5a", "#4a4c52", "#8a8680"


class _P:
    """A prop under construction."""

    def __init__(self, name):
        self.m = Mesh(name)
        self.m.layer_index("anime_white")

    def add(self, P, N, I, color, outline=True, emis=0.0, wind=0.0):
        P, N = np.asarray(P, float), np.asarray(N, float)
        col = np.asarray(color, float) if np.ndim(color) == 2 else np.tile(hex2(color), (len(P), 1))
        self.m.add(P, N, np.zeros((len(P), 2)) + 0.5, _wind(P, N, I), "anime_white", color=col, rough=1.0,
                   emis=emis, wind=wind, metal=0.0, outline=1.0 if outline else 0.0)

    def box(self, c, half, color, ax=I3, **kw):
        P, N, I = _box(np.asarray(c, float), np.asarray(ax, float), np.asarray(half, float))
        self.add(P, N, I, color, **kw)

    def cyl(self, p0, p1, r0, r1=None, color=WOOD, segs=10, caps=True, **kw):
        """A closed (capped) tapered cylinder between two points."""
        r1 = r0 if r1 is None else r1
        p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
        P, N, _, I = tube([p0, p1], [r0, r1], segs)
        self.add(P, N, I, color, **kw)
        if caps:
            d = (p1 - p0) / np.linalg.norm(p1 - p0)
            for c, r, n in ((p0, r0, -d), (p1, r1, d)):
                if c is p0:
                    ring = P[:segs]
                else:
                    ring = P[-(segs + 1):-1]
                Pc = np.concatenate([[c], ring])
                Ic = [x for k in range(segs) for x in (0, 1 + k, 1 + (k + 1) % segs)]
                self.add(Pc, np.tile(n, (len(Pc), 1)), np.array(Ic), color, outline=False)

    def path(self, pts, rad, color, segs=8, **kw):
        P, N, _, I = tube(pts, rad, segs)
        self.add(P, N, I, color, **kw)

    def ball(self, c, rad, color, seg=8, wobble=0.0, **kw):
        P, N, _, I = ellipsoid(np.asarray(c, float), rad, seg, wobble)
        self.add(P, N, I, color, **kw)

    def flame(self, base, h=0.06, r=0.018):
        """A teardrop of warm light (emissive), no outline."""
        P, N, _, I = ellipsoid(np.asarray(base, float) + [0, h * 0.45, 0], [r, h * 0.55, r], 8, 0)
        c = np.asarray(base, float)
        top = P[:, 1] > c[1] + h * 0.45
        k = 1 - np.clip((P[top, 1] - c[1] - h * 0.45) / (h * 0.6), 0, 1)  # pinch the upper half to a tip
        P[top, 0] = c[0] + (P[top, 0] - c[0]) * k
        P[top, 2] = c[2] + (P[top, 2] - c[2]) * k
        self.add(P, N, I, "#ffc45a", outline=False, emis=1.0)


def _planks(p, x0, x1, y, z0, z1, n, t, color, along="x"):
    """n boards side by side covering [x0,x1] x [z0,z1] at height y, thickness t, alternating shades."""
    c = np.asarray(hex2(color))
    for k in range(n):
        shade = c * (1.0 if k % 2 == 0 else 0.9)
        if along == "x":
            zz0, zz1 = z0 + (z1 - z0) * k / n, z0 + (z1 - z0) * (k + 1) / n
            p.box([(x0 + x1) / 2, y, (zz0 + zz1) / 2], [(x1 - x0) / 2, t / 2, (zz1 - zz0) / 2 - 0.004],
                  np.tile(shade, (24, 1)))
        else:
            xx0, xx1 = x0 + (x1 - x0) * k / n, x0 + (x1 - x0) * (k + 1) / n
            p.box([(xx0 + xx1) / 2, y, (z0 + z1) / 2], [(xx1 - xx0) / 2 - 0.004, t / 2, (z1 - z0) / 2],
                  np.tile(shade, (24, 1)))


# ---------------------------------------------------------------- interiors

def prop_table(p):
    _planks(p, -0.7, 0.7, 0.75, -0.4, 0.4, 4, 0.05, WOOD)
    for x in (-0.62, 0.62):
        for z in (-0.32, 0.32):
            p.box([x, 0.36, z], [0.035, 0.36, 0.035], DARK)
    for z in (-0.32, 0.32):  # stretchers
        p.box([0, 0.15, z], [0.6, 0.02, 0.02], DARK)


def prop_bench(p):
    _planks(p, -0.7, 0.7, 0.44, -0.15, 0.15, 2, 0.05, WOOD)
    for x in (-0.55, 0.55):
        p.box([x, 0.21, 0], [0.03, 0.21, 0.13], DARK)
    p.box([0, 0.12, 0], [0.55, 0.02, 0.02], DARK)


def prop_chair(p):
    _planks(p, -0.22, 0.22, 0.45, -0.22, 0.22, 3, 0.04, WOOD)
    for x in (-0.19, 0.19):
        for z in (-0.19, 0.19):
            h = 0.95 if z < 0 else 0.43
            p.box([x, h / 2, z], [0.022, h / 2, 0.022], DARK)
    for y in (0.68, 0.88):  # back rails
        p.box([0, y, -0.19], [0.19, 0.03, 0.015], WOOD)


def prop_bed(p):
    p.box([0, 0.22, 0], [0.5, 0.08, 1.0], DARK)  # frame
    for x in (-0.46, 0.46):
        for z in (-0.96, 0.96):
            p.box([x, 0.15, z], [0.04, 0.15, 0.04], DARK)
    p.box([0, 0.65 / 2 + 0.1, -0.98], [0.5, 0.33, 0.03], WOOD)  # headboard
    p.box([0, 0.35, 0], [0.46, 0.06, 0.94], "#e8e0cc")  # straw mattress under a sheet
    p.box([0, 0.42, 0.25], [0.48, 0.03, 0.66], "#7a3a3a")  # blanket over the lower two thirds
    p.ball([0, 0.44, -0.72], [0.3, 0.06, 0.14], "#f2ede2", seg=8)


def prop_shelf(p):
    for x in (-0.5, 0.5):
        p.box([x, 0.9, 0], [0.025, 0.9, 0.17], DARK)
    for y in (0.05, 0.5, 0.95, 1.4, 1.78):
        p.box([0, y, 0], [0.475, 0.02, 0.17], WOOD)
    p.box([0, 0.9, -0.165], [0.475, 0.88, 0.008], "#6a4a30", outline=False)  # back boards
    rng = np.random.default_rng(3)
    for y in (0.5, 0.95, 1.4):  # pots, books and jars on the boards
        x = -0.42
        while x < 0.38:
            kind = rng.integers(3)
            if kind == 0:  # a row of books
                for _ in range(rng.integers(2, 5)):
                    w = 0.03 + 0.02 * rng.random()
                    h = 0.18 + 0.08 * rng.random()
                    p.box([x + w / 2, y + 0.02 + h / 2, 0], [w / 2, h / 2, 0.1],
                          ["#7a2a2a", "#2a4a6a", "#4a5a2a", "#6a4a2a"][rng.integers(4)])
                    x += w + 0.004
            elif kind == 1:  # a jar
                r = 0.05 + 0.02 * rng.random()
                p.cyl([x + r, y + 0.02, 0], [x + r, y + 0.02 + 0.12 + 0.06 * rng.random(), 0], r, r * 0.8,
                      ["#b8a080", "#6a7a8a", "#8a5a3a"][rng.integers(3)], segs=8)
                x += 2 * r + 0.02
            else:
                x += 0.06
            x += 0.02


def prop_chest(p):
    p.box([0, 0.2, 0], [0.4, 0.2, 0.25], WOOD)
    # a rounded lid: half a cylinder along X
    ang = np.linspace(0, math.pi, 9)
    rows = []
    for x in (-0.4, 0.4):
        rows.append([[x, 0.4 + math.sin(a) * 0.13, math.cos(a) * 0.25] for a in ang])
    P = np.array(rows[0] + rows[1])
    N = np.array([[0, math.sin(a), math.cos(a)] for a in ang] * 2)
    k = len(ang)
    I = [x for j in range(k - 1) for x in (j, j + 1, k + j, j + 1, k + j + 1, k + j)]
    p.add(P, N, np.array(I), WOOD)
    for sgn in (-1, 1):  # lid ends
        e = np.array([[sgn * 0.4, 0.4 + math.sin(a) * 0.13, math.cos(a) * 0.25] for a in ang] + [[sgn * 0.4, 0.4, 0]])
        p.add(e, np.tile([sgn, 0, 0], (len(e), 1)), np.array([x for j in range(k - 1) for x in (k, j, j + 1)]), DARK,
              outline=False)
    for x in (-0.3, 0.3):  # iron bands over body and lid
        p.box([x, 0.2, 0], [0.025, 0.205, 0.255], IRON)
        p.path([[x, 0.4 + math.sin(a) * 0.135, math.cos(a) * 0.255] for a in ang], [0.012] * len(ang), IRON, segs=4)
    p.box([0, 0.34, 0.255], [0.045, 0.06, 0.012], "#b08a46")  # lock plate


def prop_barrel(p):
    ys = np.linspace(0, 0.9, 9)
    rad = [0.27 + 0.05 * math.sin(math.pi * y / 0.9) for y in ys]
    p.path([[0, y, 0] for y in ys], rad, WOOD, segs=14)
    p.cyl([0, 0.0, 0], [0, 0.005, 0], 0.27, color=DARK, segs=14)
    p.cyl([0, 0.88, 0], [0, 0.895, 0], 0.265, color=PALE, segs=14)  # the head, sunk below the chime
    for y in (0.1, 0.32, 0.58, 0.8):
        r = 0.275 + 0.05 * math.sin(math.pi * y / 0.9)
        p.cyl([0, y - 0.022, 0], [0, y + 0.022, 0], r + 0.006, color=IRON, segs=14, caps=False)


def prop_crate(p):
    s = 0.3
    p.box([0, s, 0], [s - 0.01, s - 0.01, s - 0.01], PALE)
    for a in range(3):  # the frame: twelve edge battens
        for u in (-1, 1):
            for v in (-1, 1):
                c = np.zeros(3)
                c[(a + 1) % 3], c[(a + 2) % 3] = u * (s - 0.025), v * (s - 0.025)
                c[1] += s
                h = np.full(3, 0.03)
                h[a] = s
                p.box(c, h, DARK)
    for f in (1, -1):  # diagonal braces front and back
        ax = np.array([[1, 0, 0], [0, 1, 0], [0, 0, 1.0]])
        a = math.radians(45)
        R = np.array([[math.cos(a), -math.sin(a), 0], [math.sin(a), math.cos(a), 0], [0, 0, 1]])
        p.box([0, s, f * (s - 0.005)], [s * 1.25, 0.03, 0.012], DARK, ax=R @ ax)


def prop_sack(p):
    P, N, _, I = ellipsoid(np.array([0, 0.3, 0]), [0.24, 0.3, 0.2], 10, 0.06)
    P[:, 1] = np.maximum(P[:, 1], 0.0)
    top = P[:, 1] > 0.45
    P[top, 0] *= 1 - (P[top, 1] - 0.45) * 3.5
    P[top, 2] *= 1 - (P[top, 1] - 0.45) * 3.5
    p.add(P, N, I, "#c8b088")
    p.cyl([0, 0.55, 0], [0, 0.58, 0], 0.05, color="#7a5a3a", segs=8)  # the tie
    p.ball([0, 0.63, 0], [0.06, 0.05, 0.06], "#c8b088", seg=6)


def prop_cauldron(p):
    P, N, _, I = ellipsoid(np.array([0, 0.42, 0]), [0.36, 0.3, 0.36], 12, 0)
    keep = P[:, 1] < 0.56
    tri = I.reshape(-1, 3)
    tri = tri[keep[tri].all(1)]
    used = np.unique(tri)
    remap = np.zeros(len(P), np.int64)
    remap[used] = np.arange(len(used))
    p.add(P[used], N[used], remap[tri].reshape(-1), "#2e3034")
    ang = np.linspace(0, 2 * math.pi, 21)
    rr = 0.36 * math.sqrt(1 - ((0.56 - 0.42) / 0.3) ** 2)
    p.path([[math.cos(a) * rr, 0.56, math.sin(a) * rr] for a in ang], [0.022] * len(ang), "#3a3c40", segs=6)
    p.cyl([0, 0.53, 0], [0, 0.535, 0], rr - 0.01, color="#7a9a4a", segs=16, emis=0.25)  # the stew
    for k in range(3):
        a = k * 2 * math.pi / 3
        d = np.array([math.cos(a), 0, math.sin(a)])
        p.cyl(d * 0.22 + [0, 0.2, 0], d * 0.26, 0.025, 0.02, color="#2e3034", segs=6)
    p.path([[math.cos(a) * rr, 0.56 + math.sin(a) * 0.22 * (a > 0), 0] for a in np.linspace(0, math.pi, 9)],
           [0.01] * 9, IRON, segs=4)
    for k in range(5):  # embers under it
        a = k * 1.3
        p.ball([math.cos(a) * 0.12, 0.03, math.sin(a) * 0.12], [0.07, 0.03, 0.05], "#d8501e", seg=5,
               outline=False, emis=0.9)


def prop_candle(p):
    p.cyl([0, 0, 0], [0, 0.015, 0], 0.07, color="#b08a46", segs=12)
    p.cyl([0, 0.015, 0], [0, 0.03, 0], 0.03, 0.025, color="#b08a46", segs=10)
    p.path([[0.07, 0.01, 0], [0.11, 0.03, 0], [0.1, 0.06, 0]], [0.008] * 3, "#b08a46", segs=5)  # finger ring
    p.cyl([0, 0.03, 0], [0, 0.17, 0], 0.016, 0.015, color="#efe6cc", segs=10)
    p.cyl([0, 0.17, 0], [0, 0.182, 0], 0.0015, color="#2a2420", segs=4, caps=False)
    p.flame([0, 0.178, 0], 0.045, 0.011)


def prop_lantern(p):
    h = 0.26
    p.box([0, 0.012, 0], [0.075, 0.012, 0.075], IRON)
    p.box([0, h, 0], [0.08, 0.012, 0.08], IRON)
    p.cyl([0, h + 0.012, 0], [0, h + 0.07, 0], 0.07, 0.015, color=IRON, segs=8)  # the cap
    p.path([[0, h + 0.07, 0], [0, h + 0.11, 0.0]], [0.006, 0.006], IRON, segs=4)
    ang = np.linspace(0, 2 * math.pi, 13)
    p.path([[math.cos(a) * 0.022, h + 0.13 + math.sin(a) * 0.022, 0] for a in ang], [0.005] * len(ang), IRON, segs=4)
    for x in (-1, 1):
        for z in (-1, 1):
            p.box([x * 0.07, h / 2, z * 0.07], [0.008, h / 2, 0.008], IRON)
    p.box([0, h / 2 + 0.006, 0], [0.064, h / 2 - 0.018, 0.064], "#ffd890", outline=False, emis=0.85)  # glass
    p.flame([0, 0.05, 0], 0.08, 0.02)


def prop_forge(p):
    rng = np.random.default_rng(11)
    # a coursed stone hearth, waist high, a bed of coals, a brick hood on four posts and a chimney, bellows
    p.box([0, 0.36, 0], [0.56, 0.36, 0.46], "#6a6660")  # the core
    for row in range(3):  # facing stones, courses offset, on all four sides
        y = 0.12 + row * 0.24
        for side, (axis, half_len, depth) in enumerate(((0, 0.56, 0.46), (0, 0.56, -0.46), (2, 0.46, 0.56),
                                                        (2, 0.46, -0.56))):
            n = 4 if axis == 0 else 3
            for k in range(n):
                t = -half_len + (k + 0.5 + 0.5 * (row % 2) - 0.25) * 2 * half_len / n
                if abs(t) > half_len - 0.06:
                    continue
                sh = np.asarray(hex2(STONE)) * (0.8 + 0.3 * rng.random())
                c = [t, y, depth + np.sign(depth) * 0.02] if axis == 0 else [depth + np.sign(depth) * 0.02, y, t]
                hx = [half_len / n - 0.012, 0.11, 0.03] if axis == 0 else [0.03, 0.11, half_len / n - 0.012]
                p.box(c, hx, np.tile(sh, (24, 1)))
    p.box([0, 0.74, 0], [0.62, 0.03, 0.52], "#5a5650")  # the slab
    for k in range(9):  # coals
        x, z = rng.uniform(-0.25, 0.25), rng.uniform(-0.2, 0.2)
        p.ball([x, 0.78, z], [0.07, 0.035, 0.06], "#e0601e" if k % 3 else "#ffb040", seg=5, outline=False,
               emis=1.0)
    for x in (-0.5, 0.5):  # posts carrying the hood
        for z in (-0.42, 0.3):
            p.box([x, 1.03, z], [0.04, 0.27, 0.04], DARK)
    p.box([0, 1.32, -0.06], [0.56, 0.03, 0.42], DARK)  # the hood's frame
    p.cyl([0, 1.35, -0.06], [0, 1.75, -0.06], 0.5, 0.2, color="#7a4a3a", segs=4)  # hood
    p.box([0, 2.2, -0.06], [0.15, 0.46, 0.15], "#7a4a3a")  # chimney
    p.box([0.85, 0.6, 0], [0.12, 0.05, 0.22], "#5a3e28")  # bellows
    p.box([0.85, 0.66, 0], [0.11, 0.04, 0.2], "#7a5a3a")
    p.path([[0.73, 0.62, 0], [0.6, 0.7, 0]], [0.02, 0.015], IRON, segs=5)


def prop_anvil(p):
    p.cyl([0, 0, 0], [0, 0.5, 0], 0.24, 0.21, color=DARK, segs=10)  # the stump
    p.cyl([0, 0.5, 0], [0, 0.505, 0], 0.205, color=PALE, segs=10)
    X = np.array([1.0, 0, 0])
    p.box([0, 0.55, 0], [0.12, 0.05, 0.09], "#3e4046")  # foot
    p.box([0, 0.64, 0], [0.07, 0.05, 0.05], "#3e4046")  # waist
    p.box([0, 0.74, 0], [0.2, 0.05, 0.075], "#4a4c52")  # face
    p.cyl([0.2, 0.75, 0], [0.38, 0.76, 0], 0.045, 0.006, color="#4a4c52", segs=8)  # horn
    p.box([-0.21, 0.72, 0], [0.03, 0.035, 0.06], "#4a4c52")  # heel
    p.box([0, 0.792, 0], [0.18, 0.003, 0.065], "#8a8e96", outline=False)  # worn bright face


# ---------------------------------------------------------------- market and economy

def prop_stall(p):
    for x in (-1.15, 1.15):
        for z in (-0.55, 0.55):
            h = 2.1 if z < 0 else 1.8
            p.box([x, h / 2, z], [0.04, h / 2, 0.04], DARK)
    p.box([0, 0.85, 0.45], [1.2, 0.04, 0.2], WOOD)  # counter
    p.box([0, 0.42, 0.62], [1.18, 0.4, 0.02], PALE)  # counter front
    _planks(p, -1.15, 1.15, 0.5, -0.5, 0.3, 3, 0.03, WOOD)  # back shelf
    # striped canopy: sloping from the back posts to the front, overhanging, a scalloped valance
    n = 8
    for k in range(n):
        x0, x1 = -1.3 + 2.6 * k / n, -1.3 + 2.6 * (k + 1) / n
        P = np.array([[x0, 2.14, -0.65], [x1, 2.14, -0.65], [x1, 1.82, 0.8], [x0, 1.82, 0.8]])
        nrm = np.cross(P[1] - P[0], P[3] - P[0])
        nrm /= np.linalg.norm(nrm)
        col = "#c23a2e" if k % 2 == 0 else "#efe6d2"
        for sgn in (1, -1):
            p.add(P + nrm * sgn * 0.004, np.tile(nrm * sgn, (4, 1)), np.array([0, 1, 2, 0, 2, 3]), col)
        V = np.array([[x0, 1.82, 0.8], [x1, 1.82, 0.8], [(x0 + x1) / 2, 1.68, 0.82]])
        for sgn in (1, -1):
            p.add(V + [0, 0, sgn * 0.003], np.tile([0, 0, sgn], (3, 1)), np.array([0, 1, 2]), col)
    rng = np.random.default_rng(5)
    for k in range(10):  # goods on the counter: apples, loaves, a jug
        x = -1.0 + 0.21 * k
        kind = k % 3
        if kind == 0:
            for j in range(3):
                p.ball([x + 0.04 * j, 0.92, 0.42 + 0.03 * (j % 2)], [0.04] * 3, "#b83a2a", seg=6)
        elif kind == 1:
            p.ball([x, 0.93, 0.45], [0.09, 0.045, 0.05], "#c8904a", seg=7)
        else:
            p.cyl([x, 0.89, 0.45], [x, 1.03, 0.45], 0.05, 0.03, color="#8a5a3a", segs=8)


def prop_cart(p):
    _planks(p, -0.6, 0.6, 0.62, -1.0, 0.8, 4, 0.04, WOOD, along="z")  # bed
    for x in (-0.6, 0.6):  # sides
        p.box([x, 0.82, -0.1], [0.025, 0.18, 0.9], WOOD)
    p.box([0, 0.82, -1.0], [0.6, 0.18, 0.025], WOOD)
    for x in (-0.68, 0.68):  # wheels: rim, hub, spokes
        ang = np.linspace(0, 2 * math.pi, 19)
        p.path([[x, 0.48 + math.cos(a) * 0.44, -0.15 + math.sin(a) * 0.44] for a in ang], [0.035] * len(ang), DARK,
               segs=6)
        p.cyl([x - 0.06, 0.48, -0.15], [x + 0.06, 0.48, -0.15], 0.07, color=DARK, segs=8)
        for k in range(8):
            a = k * math.pi / 4
            p.path([[x, 0.48, -0.15], [x, 0.48 + math.cos(a) * 0.42, -0.15 + math.sin(a) * 0.42]], [0.016] * 2, WOOD,
                   segs=4)
    p.cyl([-0.75, 0.48, -0.15], [0.75, 0.48, -0.15], 0.03, color=IRON, segs=6)  # axle
    for x in (-0.35, 0.35):  # shafts to the front, resting on the ground
        p.path([[x, 0.6, 0.8], [x * 0.9, 0.35, 1.7], [x * 0.85, 0.06, 2.3]], [0.03, 0.03, 0.025], WOOD, segs=6)
    p.box([0, 0.62 + 0.15, 0.8], [0.55, 0.15, 0.025], WOOD)
    p.ball([-0.25, 0.8, -0.4], [0.22, 0.17, 0.18], "#c8b088", seg=8, wobble=0.06)  # cargo: a sack
    p.box([0.25, 0.85, -0.5], [0.2, 0.2, 0.2], PALE)  # and a crate


def prop_signpost(p):
    p.box([0, 1.15, 0], [0.05, 1.15, 0.05], DARK)
    p.cyl([0, 2.3, 0], [0, 2.36, 0], 0.06, 0.0, color=DARK, segs=4)  # cap
    for y, a, col in ((1.95, 20, PALE), (1.7, 160, WOOD), (1.45, 95, PALE)):
        r = math.radians(a)
        d = np.array([math.cos(r), 0, math.sin(r)])
        side = np.cross([0, 1.0, 0], d)
        ax = np.stack([d, [0, 1.0, 0], side], 1)
        c = d * 0.36
        p.box(c + [0, y, 0], [0.3, 0.07, 0.015], col, ax=ax)
        tip = c + d * 0.3 + [0, y, 0]
        P = np.array([tip, tip + d * 0.1 + [0, 0, 0], tip + [0, 0.07, 0], tip - [0, 0.07, 0]])
        for sgn in (1, -1):  # the arrow point
            Q = np.array([tip + [0, 0.07, 0] + side * sgn * 0.015, tip + d * 0.1 + side * sgn * 0.015,
                          tip - [0, 0.07, 0] + side * sgn * 0.015])
            p.add(Q, np.tile(side * sgn, (3, 1)), np.array([0, 1, 2]), col)
        p.box(c + [0, y, 0] + side * 0.016, [0.2, 0.012, 0.002], "#3a2a20", ax=ax, outline=False)  # painted name


def prop_coin_pile(p):
    rng = np.random.default_rng(2)
    P, N, _, I = ellipsoid(np.array([0, 0.0, 0]), [0.14, 0.07, 0.14], 10, 0.05)
    keep = P[:, 1] >= -0.001
    tri = I.reshape(-1, 3)
    tri = tri[keep[tri].all(1)]
    used = np.unique(tri)
    remap = np.zeros(len(P), np.int64)
    remap[used] = np.arange(len(used))
    p.add(P[used], N[used], remap[tri].reshape(-1), "#d6a845")
    for k in range(16):  # loose coins on and around the heap
        a = rng.uniform(0, 2 * math.pi)
        r = rng.uniform(0.02, 0.2)
        x, z = math.cos(a) * r, math.sin(a) * r
        y = max(0.07 * (1 - (r / 0.14) ** 2), 0) ** 1 if r < 0.14 else 0
        tilt = rng.normal(0, 0.3, 2)
        n = np.array([tilt[0], 1, tilt[1]])
        n /= np.linalg.norm(n)
        c = np.array([x, y + 0.004, z])
        p.cyl(c - n * 0.002, c + n * 0.003, 0.016, color="#e8c055" if k % 2 else "#c89838", segs=8, outline=False)


def prop_produce_basket(p):
    ys = np.linspace(0, 0.26, 5)
    p.path([[0, y, 0] for y in ys], [0.17 + 0.08 * (y / 0.26) for y in ys], "#a8845a", segs=12)
    p.cyl([0, 0.0, 0], [0, 0.01, 0], 0.17, color="#8a6a44", segs=12)
    p.path([[math.cos(a) * 0.25, 0.26, math.sin(a) * 0.25] for a in np.linspace(0, 2 * math.pi, 17)], [0.015] * 17,
           "#7a5a3a", segs=5)
    for k in range(3):  # weave bands
        y = 0.06 + 0.07 * k
        r = 0.17 + 0.08 * (y / 0.26) + 0.004
        p.cyl([0, y - 0.008, 0], [0, y + 0.008, 0], r, color="#8a6a44", segs=12, caps=False, outline=False)
    p.path([[-0.25, 0.26, 0], [-0.18, 0.48, 0], [0, 0.55, 0], [0.18, 0.48, 0], [0.25, 0.26, 0]], [0.014] * 5,
           "#7a5a3a", segs=5)  # handle
    rng = np.random.default_rng(9)
    for k in range(9):  # apples and pears heaped up
        a = rng.uniform(0, 2 * math.pi)
        r = rng.uniform(0, 0.15)
        p.ball([math.cos(a) * r, 0.25 + 0.06 * (1 - r / 0.15), math.sin(a) * r], [0.045] * 3,
               ["#b83a2a", "#8aa83a", "#d8a03a"][k % 3], seg=6)


def prop_well(p):
    rng = np.random.default_rng(4)
    n = 14
    for row in range(3):  # a ring of dressed stones, courses offset
        for k in range(n):
            a = (k + 0.5 * (row % 2)) / n * 2 * math.pi
            d = np.array([math.cos(a), 0, math.sin(a)])
            t = np.cross([0, 1.0, 0], d)
            sh = np.asarray(hex2(STONE)) * (0.85 + 0.25 * rng.random())
            p.box(d * 0.62 + [0, 0.13 + row * 0.25, 0], [0.11, 0.12, 0.13], np.tile(sh, (24, 1)),
                  ax=np.stack([d, [0, 1.0, 0], t], 1))
    p.cyl([0, 0.6, 0], [0, 0.61, 0], 0.52, color="#1a2a30", segs=14, outline=False)  # dark water far down
    for x in (-0.72, 0.72):
        p.box([x, 1.15, 0], [0.06, 1.15, 0.06], DARK)
    p.cyl([-0.72, 1.6, 0], [0.72, 1.6, 0], 0.05, color=WOOD, segs=8)  # the windlass
    p.path([[0.78, 1.6, 0], [0.92, 1.6, 0], [0.92, 1.45, 0], [1.0, 1.45, 0]], [0.015] * 4, IRON, segs=4)  # crank
    p.path([[0, 1.55, 0], [0, 1.05, 0]], [0.008, 0.008], "#c8b088", segs=4)  # rope
    p.cyl([0, 0.82, 0], [0, 1.0, 0], 0.1, 0.12, color=WOOD, segs=10)  # bucket
    p.path([[-0.11, 1.0, 0], [0, 1.08, 0], [0.11, 1.0, 0]], [0.006] * 3, IRON, segs=4)
    for sgn in (1, -1):  # a little pitched roof
        Pq = np.array([[-0.95, 2.35, 0], [0.95, 2.35, 0], [0.95, 1.95, sgn * 0.7], [-0.95, 1.95, sgn * 0.7]])
        nrm = np.cross(Pq[1] - Pq[0], Pq[3] - Pq[0])
        nrm *= sgn / np.linalg.norm(nrm) if (nrm[1] * sgn) > 0 else -sgn / np.linalg.norm(nrm)
        nrm = nrm if nrm[1] > 0 else -nrm
        for s2 in (1, -1):
            p.add(Pq + nrm * s2 * 0.02, np.tile(nrm * s2, (4, 1)), np.array([0, 1, 2, 0, 2, 3]), "#6a4a30")
    p.box([0, 2.36, 0], [0.97, 0.03, 0.03], DARK)


# ---------------------------------------------------------------- outdoors

def prop_fence(p):
    # a 2 m section between two posts (origin under its middle); sections line up post to post
    for x in (-1.0, 1.0):
        p.box([x, 0.55, 0], [0.05, 0.55, 0.05], DARK)
        p.cyl([x, 1.1, 0], [x, 1.16, 0], 0.07, 0.0, color=DARK, segs=4)
    for y in (0.35, 0.8):
        p.box([0, y, 0.0], [0.96, 0.045, 0.025], WOOD)


def prop_banner(p):
    p.cyl([0, 0, 0], [0, 3.0, 0], 0.035, 0.028, color=DARK, segs=8)
    p.ball([0, 3.04, 0], [0.05, 0.05, 0.05], "#b08a46", seg=8)
    p.cyl([-0.05, 2.8, 0], [0.75, 2.8, 0], 0.018, color=DARK, segs=6)  # crossbar
    # the cloth: hangs from the bar, a gentle wave across it, swallowtail at the bottom
    nx, ny = 7, 12
    P, N, C, W = [], [], [], []
    for j in range(ny + 1):
        t = j / ny
        for i in range(nx + 1):
            u = i / nx
            x = 0.02 + u * 0.66
            y = 2.78 - t * 1.4
            if t == 1:
                y += 0.25 * (1 - abs(2 * u - 1))  # swallowtail
            z = 0.035 * math.sin(u * math.pi * 1.5 + t * 2) * t
            P.append([x, y, z])
            N.append([0, 0, 1])
            stripe = 0.42 < u < 0.58 or 0.18 < t < 0.24
            C.append(hex2("#d6a845" if stripe else "#7a1e22"))
            W.append(0.6 * t ** 1.2 * (0.4 + 0.6 * u))
    P, N, C, W = np.array(P), np.array(N, float), np.array(C), np.array(W)
    I = [x for j in range(ny) for i in range(nx) for x in (j * (nx + 1) + i, j * (nx + 1) + i + 1,
                                                           (j + 1) * (nx + 1) + i, j * (nx + 1) + i + 1,
                                                           (j + 1) * (nx + 1) + i + 1, (j + 1) * (nx + 1) + i)]
    for sgn in (1, -1):  # two skins (a single sheet loses its ink hull on one side)
        p.add(P + [0, 0, sgn * 0.003], N * sgn, np.array(I), C, wind=W)


def prop_torch_bracket(p):
    # origin on the wall at the plate's centre, +Z out of the wall
    p.box([0, 0, 0.008], [0.05, 0.09, 0.008], IRON)
    for y in (-0.06, 0.06):
        p.ball([0, y, 0.018], [0.008] * 3, "#2a2c30", seg=4, outline=False)
    p.path([[0, -0.03, 0.016], [0, 0.0, 0.12], [0, 0.03, 0.16]], [0.012] * 3, IRON, segs=5)  # arm
    ang = np.linspace(0, 2 * math.pi, 11)
    p.path([[math.cos(a) * 0.035, 0.03, 0.16 + math.sin(a) * 0.035] for a in ang], [0.008] * len(ang), IRON,
           segs=4)  # the ring
    # the torch: a stick leaning out, a pitch-soaked head, the flame
    b, t = np.array([0, -0.12, 0.1]), np.array([0, 0.22, 0.2])
    p.cyl(b, t, 0.018, 0.022, color=DARK, segs=7)
    d = (t - b) / np.linalg.norm(t - b)
    p.cyl(t - d * 0.07, t + d * 0.01, 0.03, 0.032, color="#2a2018", segs=8)
    p.flame(t + d * 0.005, 0.2, 0.05)


PROPS = {n: f for n, f in globals().items() if n.startswith("prop_") and callable(f)}


def build(names=None):
    out = []
    for name in names or PROPS:
        p = _P(name)
        PROPS[name](p)
        lo = np.min([v["p"].min(0) for v, _ in p.m.parts], 0)
        hi = np.max([v["p"].max(0) for v, _ in p.m.parts], 0)
        p.m.size = hi - lo
        print(f"  {name}: {p.m.tris()} tris, {hi[0] - lo[0]:.2f} x {hi[1] - lo[1]:.2f} x {hi[2] - lo[2]:.2f} m")
        out.append(p.m)
    return out

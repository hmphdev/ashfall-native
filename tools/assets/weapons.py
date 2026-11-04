"""Hand-held weapons for characters, attached by the engine to a hand part.

Grip space: origin where the hand closes, +Y towards the tip, +Z out of the palm, metres. One-handed.
Same toon language as everything else: flat vertex colour on anime_white, ink outline, low poly.

    wpn_sword  ~0.9 m    wpn_axe  ~0.8 m    wpn_spear  ~1.9 m    wpn_club  ~0.7 m    wpn_bow  ~1.2 m (XY plane)
    wpn_shield_round 0.6 m    wpn_shield_kite 0.92 m: left hand, face towards -Z (the back of the hand), top +Y
    wpn_arrow  0.74 m (origin at the nock)    wpn_quiver ~0.75 m with its arrows (origin on the wearer's back)
"""
import math

import numpy as np

from anime import ellipsoid, tube
from common import Mesh
from viewmodel import _add, _blade, _box, arrow

O = np.zeros(3)
UP, SIDE, PALM = np.array([0, 1.0, 0]), np.array([1.0, 0, 0]), np.array([0, 0, 1.0])
# (along the weapon, across the edges, flat of the blade): edges in the thumb plane, flat towards the palm
FRAME = np.stack([UP, SIDE, np.cross(UP, SIDE)], 1)


def _quad_strip(m, rows, color, outline=True):
    """Closed loops of points (each row: (k, 3), same k) skinned into quads; normals from the row centre."""
    rows = [np.asarray(r, float) for r in rows]
    k = len(rows[0])
    P = np.concatenate(rows)
    cs = [r.mean(0) for r in rows]
    N = np.concatenate([r - c for r, c in zip(rows, cs)])
    I = []
    for i in range(len(rows) - 1):
        for j in range(k):
            a, b = i * k + j, i * k + (j + 1) % k
            I += [a, b, a + k, b, b + k, a + k]
    _add(m, P, N, np.array(I), color, outline)


def wpn_sword(m):
    # an arming sword that reads at 20 m: a broad blade (5 cm) with a lenticular section and a dark fuller
    # down both faces, a wide forward-curved guard, a wheel pommel. Pommel at -0.12, tip at +0.80
    X, Z = SIDE, np.cross(UP, SIDE)
    P, N, _, I = tube([UP * -0.085, UP * 0.075], [0.017, 0.015], 8)
    _add(m, P, N, I, "#4a3022")
    for y in (-0.06, -0.02, 0.02, 0.06):  # grip wire rings
        P, N, _, I = tube([UP * (y - 0.004), UP * (y + 0.004)], [0.019, 0.019], 8)
        _add(m, P, N, I, "#8a6a3a", outline=False)
    # guard: a bar swept a little towards the tip at its ends
    xs = np.linspace(-0.1, 0.1, 9)
    pts = [UP * (0.088 + 0.25 * x * x) + X * x for x in xs]
    P, N, _, I = tube(pts, [0.013 if abs(x) < 0.09 else 0.016 for x in xs], 6)
    _add(m, P, N, I, "#b08a46")
    P, N, _, I = ellipsoid(UP * -0.105, [0.03, 0.03, 0.016], 10, 0)
    _add(m, P, N, I, "#b08a46")
    # blade rings: (y, half width, half thickness); 6-sided lens
    rows = []
    for y, w, t in ((0.09, 0.027, 0.008), (0.2, 0.026, 0.0075), (0.45, 0.024, 0.0065), (0.65, 0.021, 0.0055),
                    (0.75, 0.014, 0.004), (0.795, 0.002, 0.0012)):
        c = UP * y
        rows.append([c + X * w, c + X * w * 0.55 + Z * t, c - X * w * 0.55 + Z * t, c - X * w,
                     c - X * w * 0.55 - Z * t, c + X * w * 0.55 - Z * t])
    _quad_strip(m, rows, "#c9ced6")
    for f in (1, -1):  # fullers: dark grooves on both flats
        P, N, I = _box(UP * 0.37 + Z * f * 0.0062, np.stack([UP, X, Z], 1), [0.25, 0.006, 0.001])
        _add(m, P, N, I, "#6f7783", outline=False)


def wpn_axe(m):
    # a bearded war axe: ash haft, a thick cheek round the eye, a broad bit whose beard hooks down along the
    # haft, and a squared poll. Edge towards +X. Butt at -0.12, top at +0.70
    X, Z = SIDE, np.cross(UP, SIDE)
    P, N, _, I = tube([UP * -0.12, UP * 0.3, UP * 0.7], [0.019, 0.018, 0.017], 8)
    _add(m, P, N, I, "#8a6a44")
    P, N, _, I = tube([UP * -0.06, UP * 0.06], [0.021, 0.021], 8)
    _add(m, P, N, I, "#4a3022")
    P, N, _, I = ellipsoid(UP * -0.125, [0.024, 0.014, 0.024], 8, 0)  # swollen butt
    _add(m, P, N, I, "#8a6a44")
    eye = UP * 0.62
    P, N, I = _box(eye, np.stack([UP, X, Z], 1), [0.05, 0.03, 0.026])  # cheek round the eye
    _add(m, P, N, I, "#5e6168")
    P, N, I = _box(eye - X * 0.045, np.stack([UP, X, Z], 1), [0.03, 0.02, 0.024])  # poll
    _add(m, P, N, I, "#4e5158")
    # the bit, as a closed profile extruded with a taper towards the edge: (x along the edge direction,
    # y up the haft), from the cheek out to the edge and the beard down along the haft
    prof = [(0.03, 0.045), (0.09, 0.075), (0.16, 0.095), (0.175, 0.03), (0.165, -0.06), (0.13, -0.13),
            (0.095, -0.15), (0.075, -0.1), (0.05, -0.05), (0.03, -0.04)]
    def th(x):
        return 0.02 * (1 - (x - 0.03) / 0.15) + 0.003
    P, N, I = [], [], []
    k = len(prof)
    for f in (1, -1):
        o = len(P)
        for x, y in prof:
            P.append(eye + X * x + UP * y + Z * f * th(x))
            N.append(Z * f)
        I += [x for j in range(1, k - 1) for x in (o, o + j, o + j + 1)]
    for j in range(k):  # the rim, edge included
        (x0, y0), (x1, y1) = prof[j], prof[(j + 1) % k]
        a0, a1 = eye + X * x0 + UP * y0, eye + X * x1 + UP * y1
        n = np.cross(a1 - a0, Z)
        n /= np.linalg.norm(n)
        o = len(P)
        P += [a0 + Z * th(x0), a1 + Z * th(x1), a1 - Z * th(x1), a0 - Z * th(x0)]
        N += [n] * 4
        I += [o, o + 1, o + 2, o, o + 2, o + 3]
    _add(m, np.array(P), np.array(N, float), np.array(I), "#9aa0a8")
    # a bright bevel strip along the cutting edge
    edge = [(0.175, 0.03), (0.165, -0.06)]
    for f in (1, -1):
        P, N, I = _box(eye + X * 0.168 + UP * -0.015 + Z * f * 0.004, np.stack([UP, X, Z], 1), [0.05, 0.006, 0.001])
        _add(m, P, N, I, "#d6dbe2", outline=False)


def wpn_club(m):
    # a knotted oak cudgel: a crooked shaft with knots, swelling to a lumpy head bound with two iron bands
    # and studded with nails. Butt at -0.10, top at +0.62
    rng = np.random.default_rng(7)
    ys = np.linspace(-0.1, 0.5, 9)
    pts = [UP * y + SIDE * 0.012 * math.sin(y * 9) + PALM * 0.008 * math.cos(y * 7) for y in ys]
    rad = [0.021 + 0.03 * max(y - 0.15, 0) / 0.35 for y in ys]
    P, N, _, I = tube(pts, rad, 9)
    _add(m, P, N, I, "#7a5a3a")
    P, N, _, I = ellipsoid(UP * 0.53, [0.064, 0.1, 0.06], 10, 0.12)
    _add(m, P, N, I, "#7a5a3a")
    for k in range(7):  # knots and burls
        y = 0.05 + 0.08 * k + rng.uniform(-0.02, 0.02)
        a = rng.uniform(0, 2 * math.pi)
        d = SIDE * math.cos(a) + PALM * math.sin(a)
        r = 0.021 + 0.03 * max(y - 0.15, 0) / 0.35
        P, N, _, I = ellipsoid(UP * y + d * r * 0.85, [0.016 + 0.008 * (k > 3)] * 3, 6, 0.1)
        _add(m, P, N, I, "#6a4a2e")
    for y, r in ((0.38, 0.052), (0.47, 0.066)):
        P, N, _, I = tube([UP * (y - 0.014), UP * (y + 0.014)], [r, r], 9)
        _add(m, P, N, I, "#4a4c52")
    for k in range(10):
        a = k / 10 * 2 * math.pi
        y = 0.52 + 0.06 * ((k % 3) - 1)
        d = SIDE * math.cos(a) + PALM * math.sin(a)
        P, N, _, I = ellipsoid(UP * y + d * 0.064, [0.011] * 3, 4, 0)
        _add(m, P, N, I, "#5e6168", outline=False)
    P, N, _, I = tube([UP * -0.06, UP * 0.06], [0.024, 0.024], 8)
    _add(m, P, N, I, "#4a3022")


# shields: grip space as for weapons (origin in the fist on the handle, +Y along the handle, the thumb's way,
# +Z out of the palm). The face looks out along -Z (the back of the hand's side) and the shield's top is +Y.
FACE = -PALM


def _disc(m, c, n, up, R, ring, color, dome=0.0):
    """A disc (or annulus from ring[0] to ring[1] of R) facing n, slightly domed."""
    side = np.cross(up, n)
    ang = np.linspace(0, 2 * math.pi, 33)[:-1]
    rows = []
    for t in np.linspace(ring[0], ring[1], 4):
        rows.append([c + (side * math.cos(a) + up * math.sin(a)) * R * t + n * dome * (1 - t * t) for a in ang])
    P = np.concatenate(rows)
    N = np.tile(n, (len(P), 1)) + (P - c) * 0.3
    k = len(ang)
    I = [x for i in range(3) for j in range(k) for x in (i * k + j, i * k + (j + 1) % k, (i + 1) * k + j,
                                                           i * k + (j + 1) % k, (i + 1) * k + (j + 1) % k, (i + 1) * k + j)]
    _add(m, P, N, np.array(I), color, outline=False)
    return P


def _shield_back(m, grip_len=0.12):
    """Handle bar in the fist and a forearm strap above it (the back, +Z side)."""
    P, N, _, I = tube([UP * -grip_len / 2 - PALM * 0.0, UP * grip_len / 2], [0.015, 0.015], 7)
    _add(m, P, N, I, "#4a3022")
    for y in (-grip_len / 2 - 0.012, grip_len / 2 + 0.012):  # the bar's feet into the boards
        P, N, I = _box(UP * y + FACE * 0.02, np.stack([UP, SIDE, PALM], 1), [0.012, 0.016, 0.022])
        _add(m, P, N, I, "#3a2618")


def wpn_shield_round(m):
    # a round board shield, 0.6 m: painted planks (owner colour quarters), an iron rim, a domed iron boss
    # over the hand. The face is 4.5 cm in front of the fist
    c = FACE * 0.045
    R = 0.3
    side = SIDE
    # face: owner colour (light) and accent quarters, as separate rings of quads
    ang = np.linspace(0, 2 * math.pi, 33)
    for q in range(4):
        a0, a1 = q * math.pi / 2, (q + 1) * math.pi / 2
        aa = np.linspace(a0, a1, 9)
        rows = [[c + (side * math.cos(a) + UP * math.sin(a)) * R * t + FACE * 0.02 * (1 - t * t) for a in aa]
                for t in np.linspace(0.0, 0.97, 5)]
        P = np.concatenate([np.asarray(r) for r in rows])
        N = np.tile(FACE, (len(P), 1))
        k = len(aa)
        I = [x for i in range(4) for j in range(k - 1) for x in (i * k + j, i * k + j + 1, (i + 1) * k + j,
                                                                 i * k + j + 1, (i + 1) * k + j + 1, (i + 1) * k + j)]
        _add(m, P, N, np.array(I), "#e4e2da" if q % 2 == 0 else "#2f4f7a", outline=False)
    # the board's back and its edge: a flat disc and a short tube make the shield a closed solid (ink outline)
    rim = [c + (side * math.cos(a) + UP * math.sin(a)) * R for a in ang]
    P, N, _, I = tube([c + FACE * 0.012, c - FACE * 0.012], [R * 1.0, R * 1.0], 32)
    _add(m, P, N, I, "#5a3e28")
    P, N, _, I = tube(rim, [0.009] * len(rim), 5)  # iron rim
    _add(m, P, N, I, "#5e6168")
    _disc(m, c - FACE * 0.0125, PALM, UP, R * 0.98, (0, 1), "#6a4a30")
    # boss: a dome on the face, over the hand
    P, N, _, I = ellipsoid(c + FACE * 0.02, [0.075, 0.075, 0.075], 12, 0)
    keep = (P - (c + FACE * 0.02)) @ FACE > -0.005
    tri = I.reshape(-1, 3)
    tri = tri[keep[tri].all(1)]
    used = np.unique(tri)
    remap = np.zeros(len(P), np.int64)
    remap[used] = np.arange(len(used))
    _add(m, P[used], N[used], remap[tri].reshape(-1), "#7a7e86")
    for a in np.linspace(0, 2 * math.pi, 7)[:-1]:  # rivets round the boss
        P, N, _, I = ellipsoid(c + FACE * 0.023 + (side * math.cos(a) + UP * math.sin(a)) * 0.085, [0.008] * 3, 4, 0)
        _add(m, P, N, I, "#4a4c52", outline=False)
    _shield_back(m)


def wpn_shield_kite(m):
    # a kite shield, 0.92 m: rounded top, tapering to a point below, gently curved round the bearer; owner
    # colour field with an accent stripe, iron edging, a small boss. The fist is in the upper third.
    def outline_pts(n=40):
        pts = []
        for t in np.linspace(0, 1, n, endpoint=False):
            a = t * 2 * math.pi
            x, y = math.sin(a), math.cos(a)
            w = 0.24 if y > 0 else 0.24 * (1 + y) ** 0.75  # round shoulder above, a point below
            yy = 0.24 * y if y > 0 else 0.66 * y
            pts.append((x * w, yy + 0.1))
        return pts
    prof = outline_pts()
    curve = lambda x: -0.06 * (x / 0.24) ** 2  # curls back towards the bearer at the sides
    base = FACE * 0.05
    def at(x, y, dz=0.0):
        return base + SIDE * x + UP * y + FACE * (curve(x) + dz)
    # the face: owner colour as a fan from the centre, then the accent stripe down the middle on top of it
    cen = (0.0, -0.05)
    P, N, I = [at(*cen, 0.004)], [FACE], []
    for x, y in prof:
        P.append(at(x, y, 0.004))
        N.append(FACE + SIDE * (x / 0.24) * 0.4)
    k = len(prof)
    I = [x for j in range(k) for x in (0, 1 + j, 1 + (j + 1) % k)]
    _add(m, np.array(P), np.array(N, float), np.array(I), "#e4e2da", outline=False)
    ys = np.linspace(0.32, -0.54, 12)
    rows = []
    for y in ys:
        half = 0.035 * (1.0 if y > -0.3 else max((y + 0.56) / 0.26, 0.05))
        rows.append([at(-half, y, 0.007), at(half, y, 0.007)])
    P = np.array([q for r in rows for q in r])
    N = np.tile(FACE, (len(P), 1))
    I = [x for i in range(len(ys) - 1) for x in (2 * i, 2 * i + 1, 2 * i + 2, 2 * i + 1, 2 * i + 3, 2 * i + 2)]
    _add(m, P, N, np.array(I), "#6a1418", outline=False)
    # board: front and back skins joined by the rim (closed solid for the outline), back in raw wood
    k = len(prof)
    P, N, I = [], [], []
    for dz, n in ((0.0, FACE), (-0.022, -FACE)):
        o = len(P)
        P += [at(0, -0.05, dz)] + [at(x, y, dz) for x, y in prof]
        N += [n] * (k + 1)
        I += [x for j in range(k) for x in (o, o + 1 + j, o + 1 + (j + 1) % k)]
    for j in range(k):
        (x0, y0), (x1, y1) = prof[j], prof[(j + 1) % k]
        a0, a1, b0, b1 = at(x0, y0), at(x1, y1), at(x0, y0, -0.022), at(x1, y1, -0.022)
        n = np.cross(a1 - a0, FACE)
        n /= np.linalg.norm(n)
        o = len(P)
        P += [a0, a1, b1, b0]
        N += [n] * 4
        I += [o, o + 1, o + 2, o, o + 2, o + 3]
    _add(m, np.array(P), np.array(N, float), np.array(I), "#5a3e28")
    edge = [at(x * 1.0, y, -0.011) for x, y in prof] + [at(prof[0][0], prof[0][1], -0.011)]
    P, N, _, I = tube(edge, [0.008] * len(edge), 5)
    _add(m, P, N, I, "#5e6168")
    P, N, _, I = ellipsoid(at(0, 0.0, 0.01), [0.05, 0.05, 0.03], 10, 0)
    _add(m, P, N, I, "#7a7e86")
    _shield_back(m)


def wpn_spear(m):
    # ash shaft, iron butt cap, socket and a leaf blade with a raised midrib
    P, N, _, I = tube([UP * -0.5, UP * 1.2], [0.015, 0.014], 7)
    _add(m, P, N, I, "#8a6a44")
    P, N, _, I = tube([UP * -0.06, UP * 0.06], [0.018, 0.018], 7)
    _add(m, P, N, I, "#4a3022")
    P, N, _, I = ellipsoid(UP * -0.5, [0.019, 0.03, 0.019], 6, 0)
    _add(m, P, N, I, "#5e6168")
    P, N, _, I = tube([UP * 1.17, UP * 1.25], [0.018, 0.014], 7)
    _add(m, P, N, I, "#5e6168")
    P, N, I = _blade(UP * 1.24, FRAME, 0.16, 0.034, 0.008, 0.45)
    _add(m, P, N, I, "#c9ced6")


def wpn_club(m):
    # a knotted oak cudgel thickening to a heavy head, two iron bands, a few nail heads
    P, N, _, I = tube([UP * -0.1, UP * 0.2, UP * 0.48], [0.021, 0.028, 0.045], 8)
    _add(m, P, N, I, "#7a5a3a")
    P, N, _, I = ellipsoid(UP * 0.5, [0.055, 0.1, 0.055], 8, 0.08)
    _add(m, P, N, I, "#7a5a3a")
    for y, r in ((0.36, 0.04), (0.42, 0.046)):
        P, N, _, I = tube([UP * (y - 0.012), UP * (y + 0.012)], [r, r], 8)
        _add(m, P, N, I, "#4a4c52")
    for k in range(6):
        a = k / 6 * 2 * math.pi
        d = np.array([math.cos(a), 0, math.sin(a)])
        P, N, _, I = ellipsoid(UP * (0.5 + 0.04 * (k % 2)) + d * 0.055, [0.012] * 3, 4, 0)
        _add(m, P, N, I, "#5e6168", outline=False)
    P, N, _, I = tube([UP * -0.06, UP * 0.06], [0.024, 0.024], 8)
    _add(m, P, N, I, "#4a3022")


def wpn_bow(m):
    # a recurve-ish self bow in the XY plane: belly towards -X (away from the archer's string hand)
    def limb(y):
        t = abs(y) / 0.6
        return np.array([-0.05 * (1 - t * t) + 0.03 * max(t - 0.85, 0) / 0.15, y, 0])
    ys = np.linspace(-0.6, 0.6, 13)
    pts = [limb(y) for y in ys]
    rad = [0.012 if abs(y) > 0.1 else 0.017 for y in ys]
    P, N, _, I = tube(pts, rad, 6)
    _add(m, P, N, I, "#7a5232")
    P, N, _, I = tube([UP * -0.07, UP * 0.07], [0.02, 0.02], 7)
    _add(m, P, N, I, "#4a3022")
    P, N, _, I = tube([pts[0] + [0.006, 0.0, 0], pts[-1] + [0.006, 0.0, 0]], [0.0025, 0.0025], 4)
    _add(m, P, N, I, "#e6dcc4", outline=False)


def wpn_arrow(m):
    # grip space for an arrow: origin at the nock (where the string hand holds it), +Y to the head
    arrow(m, O, UP, PALM)


def wpn_quiver(m):
    # back quiver: origin at its middle on the wearer's back, +Y up to the open mouth, +Z away from the back.
    # A leather tube, flaring a little, with a rim band, a strap loop, and six arrows' fletching above it.
    ys = np.linspace(-0.27, 0.27, 7)
    P, N, _, I = tube([PALM * 0.06 + UP * y for y in ys], list(np.linspace(0.05, 0.062, 7)), 9)
    _add(m, P, N, I, "#6a4630")
    P, N, _, I = ellipsoid(PALM * 0.06 + UP * -0.27, [0.05, 0.012, 0.05], 8, 0)  # the bottom cap
    _add(m, P, N, I, "#4a3022")
    for y, r in ((0.255, 0.066), (-0.2, 0.055)):  # rim and lower bands
        P, N, _, I = tube([PALM * 0.06 + UP * (y - 0.014), PALM * 0.06 + UP * (y + 0.014)], [r, r], 9)
        _add(m, P, N, I, "#3a2618")
    P, N, I = _box(UP * 0.0 + PALM * 0.004, np.stack([UP, SIDE, PALM], 1), [0.24, 0.022, 0.004])  # strap
    _add(m, P, N, I, "#3a2618")
    for k in range(6):  # arrows, heads down inside: only their nocks and vanes stand out of the mouth
        a = k / 6 * 2 * math.pi + 0.3
        off = PALM * 0.06 + SIDE * math.cos(a) * 0.028 + PALM * math.sin(a) * 0.026
        tilt = UP + SIDE * 0.04 * math.cos(a) + PALM * 0.04 * math.sin(a)
        nock = off + UP * (0.43 + 0.02 * (k % 3))
        arrow(m, nock, -tilt, SIDE, length=0.72)


WEAPONS = {"wpn_sword": wpn_sword, "wpn_axe": wpn_axe, "wpn_spear": wpn_spear, "wpn_club": wpn_club,
           "wpn_bow": wpn_bow, "wpn_arrow": wpn_arrow, "wpn_quiver": wpn_quiver,
           "wpn_shield_round": wpn_shield_round, "wpn_shield_kite": wpn_shield_kite}


def build(names=WEAPONS):
    out = []
    for name in names:
        m = Mesh(name)
        m.layer_index("anime_white")
        WEAPONS[name](m)
        lo = np.min([v["p"].min(0) for v, _ in m.parts], 0)
        hi = np.max([v["p"].max(0) for v, _ in m.parts], 0)
        print(f"  {name}: {m.tris()} tris, length {hi[1] - lo[1]:.2f} m ({lo[1]:+.2f} .. {hi[1]:+.2f})")
        out.append(m)
    return out

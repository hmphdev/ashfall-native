"""Hand-held weapons for characters, attached by the engine to a hand part.

Grip space: origin where the hand closes, +Y towards the tip, +Z out of the palm, metres. One-handed.
Same toon language as everything else: flat vertex colour on anime_white, ink outline, low poly.

    wpn_sword  ~0.9 m    wpn_axe  ~0.8 m    wpn_spear  ~1.9 m    wpn_club  ~0.7 m    wpn_bow  ~1.2 m (XY plane)
"""
import math

import numpy as np

from anime import ellipsoid, tube
from common import Mesh
from viewmodel import _add, _blade, _box, axe, sword

O = np.zeros(3)
UP, SIDE, PALM = np.array([0, 1.0, 0]), np.array([1.0, 0, 0]), np.array([0, 0, 1.0])
# (along the weapon, across the edges, flat of the blade): edges in the thumb plane, flat towards the palm
FRAME = np.stack([UP, SIDE, np.cross(UP, SIDE)], 1)


def wpn_sword(m):
    sword(m, O, FRAME, blade=0.71)  # pommel at -0.11, tip at +0.79


def wpn_axe(m):
    axe(m, O, FRAME, haft=0.66)  # butt at -0.12, top at +0.68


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


WEAPONS = {"wpn_sword": wpn_sword, "wpn_axe": wpn_axe, "wpn_spear": wpn_spear, "wpn_club": wpn_club,
           "wpn_bow": wpn_bow}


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

#!/usr/bin/env python3
"""Anime-style (painted, cel-shaded) vegetation: conifers, firs, broadleaf trees, charred dead trees,
bushes, grass clumps and ferns, plus the procedurally painted foliage card layers they use.

    build_vegetation() -> (meshes, {layer name: Layer})

Look: Genshin / BotW-flavoured. Conifers are stacked tiers ("skirts": a low cone ring whose hem is
a painted, jagged row of needle tufts) with a few bough cards lying on each tier to break the outline.
Broadleaf crowns are a handful of big rounded clump masses (domed cards around a small core sphere)
with spherical normals, so the engine's cel terminator draws clean light/shadow shapes per clump.
Grass is crossed tapered-blade cards (dark root -> light tip); ferns are arched frond cards.

Texture layers painted here (all cutout, 512px):
  anime_pine_clump  top: a bough card (base at u=0, tip at u=1); bottom strip (v 0.74..1): a skirt
                    hem that tiles horizontally (solid at the top, needle tufts hanging to v~1)
  anime_leaf_clump  one puffy leaf mass, scalloped leafy edge; its solid centre also skins the cores
  anime_grass       5 blade-clump variants (see GRASS_RECTS)
  anime_fern        2 frond variants (base at the bottom)
Bark layers are referenced by name only: bark_pine, bark_oak, bark_charred.

Painted textures carry no directional light, only soft AO-like value variation (darker towards the
trunk / roots / clump crevices) and a few painted shapes; the engine does the light.

    python3 tools/assets/stylized_vegetation.py      # toon preview -> /tmp/claude-0/ashfall_wf/vegetation
"""
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from common import LAYER_SIZE, Layer, Mesh, box_down, dilate_color  # noqa: E402
from vegetation import tube  # noqa: E402

S = LAYER_SIZE
P = 2 * S  # paint resolution (supersampled, box-filtered down to S)


# ================================================================ painting helpers

def _smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def _poster(v, bands=4, soft=0.32):
    """Soft posterisation: flat-ish value bands with painted (not hard) transitions."""
    x = np.clip(v, 0, 0.999) * bands
    f = np.floor(x)
    return (f + _smooth(0.5 - soft, 0.5 + soft, x - f)) / bands


def _ramp(v, stops):
    """Piecewise-linear sRGB colour ramp; stops = [(pos, (r, g, b)), ...]."""
    v = np.clip(v, 0, 1)
    out = np.zeros(v.shape + (3,), np.float32)
    pos = [s[0] for s in stops]
    cols = np.array([s[1] for s in stops], np.float32)
    for c in range(3):
        out[..., c] = np.interp(v, pos, cols[:, c])
    return out


# palettes (sRGB albedo, before vertex colour and lighting): dark = cooler, light = warmer
PINE = [(0.0, (0.045, 0.105, 0.095)), (0.3, (0.075, 0.185, 0.155)), (0.6, (0.15, 0.30, 0.21)),
        (0.85, (0.27, 0.42, 0.25)), (1.0, (0.40, 0.52, 0.28))]
LEAF = [(0.0, (0.07, 0.14, 0.07)), (0.3, (0.14, 0.26, 0.10)), (0.6, (0.28, 0.42, 0.15)),
        (0.85, (0.42, 0.52, 0.21)), (1.0, (0.56, 0.62, 0.29))]
GRASS = [(0.0, (0.08, 0.15, 0.07)), (0.35, (0.18, 0.31, 0.11)), (0.7, (0.38, 0.52, 0.19)),
         (1.0, (0.58, 0.65, 0.31))]
GRASS_DRY = [(0.0, (0.13, 0.15, 0.07)), (0.4, (0.32, 0.35, 0.14)), (0.75, (0.55, 0.54, 0.25)),
             (1.0, (0.76, 0.70, 0.42))]
# solid blades: no painted card to carry the midtones, so the ramp starts brighter than the card art
# Dark root, bright yellow-green tip: the contrast is what makes a mass of overlapping blades read
# as individual grass instead of averaging into one flat green sheet.
GRASS_BLADE = [(0.0, (0.10, 0.18, 0.05)), (0.35, (0.18, 0.31, 0.09)), (0.7, (0.32, 0.50, 0.15)),
               (1.0, (0.52, 0.72, 0.26))]
FERN = [(0.0, (0.05, 0.13, 0.08)), (0.35, (0.12, 0.27, 0.13)), (0.7, (0.27, 0.45, 0.19)),
        (1.0, (0.50, 0.64, 0.28))]
# single-blade leaf tints: mostly fresh summer green, then lime, then amber autumn accents
LEAF_LIGHT = [(0.0, (0.13, 0.19, 0.05)), (0.35, (0.26, 0.36, 0.10)), (0.65, (0.46, 0.54, 0.15)),
              (1.0, (0.70, 0.72, 0.26))]
LEAF_GOLD = [(0.0, (0.23, 0.12, 0.04)), (0.35, (0.46, 0.24, 0.07)), (0.65, (0.70, 0.41, 0.11)),
             (1.0, (0.88, 0.60, 0.20))]
FLOWER = [(0.0, (0.62, 0.52, 0.38)), (0.6, (0.86, 0.78, 0.58)), (1.0, (0.97, 0.92, 0.76))]
FLOWER_B = [(0.0, (0.38, 0.36, 0.55)), (0.6, (0.56, 0.54, 0.76)), (1.0, (0.72, 0.70, 0.88))]
# snow-laden needles: the upper, lit-facing parts of every tuft carry snow (the painted value field
# already runs dark at the bough -> light at the tuft tips, so the top of the ramp turns white)
PINE_SNOW = [(0.0, (0.04, 0.09, 0.09)), (0.3, (0.07, 0.16, 0.15)), (0.5, (0.14, 0.25, 0.21)),
             (0.58, (0.62, 0.70, 0.78)), (0.75, (0.86, 0.90, 0.95)), (1.0, (0.97, 0.98, 1.0))]
TWIG = [(0.0, (0.12, 0.09, 0.07)), (1.0, (0.26, 0.19, 0.13))]


class _Paint:
    """A canvas painted with soft-edged shapes, back to front. Each shape brings its own value
    field (posterised and mapped through a palette), a dome height (for the normal map) and an
    optional painted edge line where it overlaps what is already there (the layered-clump look)."""

    def __init__(self, w, h):
        self.W, self.H = w, h
        self.rgb = np.zeros((h, w, 3), np.float32)
        self.a = np.zeros((h, w), np.float32)
        self.h = np.zeros((h, w), np.float32)

    def shape(self, fn, bbox, shade, ramp, height=1.0, edge=0.25, outer=0.08, edge_px=5.0, bands=4,
              wrapx=False, hbase=0.0):
        """fn(X, Y) -> (d, lu, lv): signed distance in px (<0 inside) and local coords. shade(lu, lv)
        -> value 0..1. bbox = (x0, y0, x1, y1) in px."""
        offsets = (-self.W, 0, self.W) if wrapx else (0,)
        for ox in offsets:
            x0, y0, x1, y1 = bbox
            x0, x1 = x0 + ox, x1 + ox
            ix0, iy0 = max(0, int(math.floor(x0)) - 2), max(0, int(math.floor(y0)) - 2)
            ix1, iy1 = min(self.W, int(math.ceil(x1)) + 2), min(self.H, int(math.ceil(y1)) + 2)
            if ix1 <= ix0 or iy1 <= iy0:
                continue
            Y, X = np.mgrid[iy0:iy1, ix0:ix1].astype(np.float32)
            d, lu, lv = fn(X + 0.5 - ox, Y + 0.5)
            cov = np.clip(0.5 - d, 0, 1)
            if not cov.any():
                continue
            sl = (slice(iy0, iy1), slice(ix0, ix1))
            prev = self.a[sl]
            val = shade(lu, lv)
            band = np.clip(1 + d / edge_px, 0, 1) ** 1.5  # 1 on the edge, 0 edge_px inside
            val = val - band * (edge * prev + outer * (1 - prev))
            col = _ramp(_poster(val, bands), ramp)
            dome = hbase + height * np.sqrt(np.clip(1 - lv * lv, 0, 1)) * np.clip(-d / 18.0, 0, 1) ** 0.5
            m = cov[..., None]
            self.rgb[sl] = col * m + self.rgb[sl] * (1 - m)
            self.h[sl] = dome * cov + self.h[sl] * (1 - cov)
            self.a[sl] = cov + prev * (1 - cov)

    def layer(self, name, normal_strength=0.35, blur=3.0):
        from scipy import ndimage
        h = ndimage.gaussian_filter(self.h, blur, mode="wrap")
        gy, gx = np.gradient(h)
        n = np.stack([-gx, -gy], -1) * (normal_strength * 40.0)
        mag = np.linalg.norm(n, axis=-1, keepdims=True)
        n = n / np.maximum(1.0, mag / 0.45)  # gentle: never tilt more than ~27 degrees
        rgb, a = self.rgb, self.a
        while rgb.shape[0] > S:
            rgb, a, n = box_down(rgb), box_down(a), box_down(n)
        return Layer(name, dilate_color(rgb, a), a, n, cutout=True)


def _ellipse(cx, cy, rx, ry, ang=0.0):
    c, s = math.cos(ang), math.sin(ang)

    def fn(X, Y):
        dx, dy = X - cx, Y - cy
        qx = (dx * c + dy * s) / rx
        qy = (-dx * s + dy * c) / ry
        k = np.sqrt(qx * qx + qy * qy)
        return (k - 1) * min(rx, ry), 0.5 - 0.5 * np.clip(qy, -1, 1), np.clip(qx, -1, 1)
    r = max(rx, ry)
    return fn, (cx - r, cy - r, cx + r, cy + r)


def _tuft(bx, by, ang, length, width, serr=0.0, nserr=6, bend=0.0, round_base=0.35):
    """A pointed leaf / needle-tuft shape from base (bx, by) along angle ang (radians, image space:
    0 = +x, pi/2 = down). lu: 0 base -> 1 tip; lv: -1..1 across. serr adds needle notches."""
    c, s = math.cos(ang), math.sin(ang)

    def fn(X, Y):
        dx, dy = X - bx, Y - by
        x = dx * c + dy * s
        y = -dx * s + dy * c
        t = x / length
        y = y - bend * length * np.clip(t, 0, 1) ** 2
        tt = np.clip(t, 0, 1)
        hw = 0.5 * width * np.clip(tt / round_base, 0, 1) ** 0.5 * (1 - tt) ** 0.85 / (1 - min(round_base, 0.9)) ** 0.0
        if serr:
            saw = (tt * nserr) % 1.0
            hw = hw * (1 - serr * saw * (tt > 0.08))
        d = np.abs(y) - hw
        d = np.where(t < 0, np.maximum(d, -x), d)
        d = np.where(t > 1, np.hypot(x - length, y), d)
        return d, tt, np.clip(y / np.maximum(hw, 1e-3), -1, 1)
    r = length + width
    return fn, (bx - r, by - r, bx + r, by + r)


def _blade(bx, by, height, width, lean, curl=0.0):
    """A tapered grass blade rising from (bx, by) (image y down). lean: tip x offset as a fraction
    of height; curl bends it further near the tip."""
    def fn(X, Y):
        t = (by - Y) / height
        tt = np.clip(t, 0, 1)
        xc = bx + height * (lean * tt + curl * tt ** 3)
        hw = 0.5 * width * (1 - tt) ** 0.8 * (0.7 + 0.3 * np.clip(tt * 6, 0, 1))
        d = np.abs(X - xc) - hw
        d = np.where(t < 0, np.maximum(d, Y - by), d)
        d = np.where(t > 1, np.hypot(X - xc, Y - (by - height)), d)
        return d * 0.9, tt, np.clip((X - xc) / np.maximum(hw, 1e-3), -1, 1)
    r = height * (abs(lean) + abs(curl)) + width
    return fn, (bx - r, by - height - 2, bx + r, by + 2)


# ================================================================ painted layers

PINE_BOUGH_RECT = (0.0, 0.01, 1.0, 0.69)   # u0, v0, u1, v1 of the bough card (base at u0)
PINE_HEM_V = (0.745, 0.995)                 # skirt strip: v at the inner ring .. v at the hem


def paint_pine(name="anime_pine_clump", ramp=None):
    ramp = ramp or PINE
    rng = np.random.default_rng(31)
    pt = _Paint(P, P)
    # ---- bough card (rows 0 .. 0.7P): a drooping fan of needle tufts along a central twig
    cy = 0.35 * P
    L = 0.95 * P

    def env(t):  # half-height of the bough envelope along it
        return 0.31 * P * np.sin(np.pi * np.clip(t, 0, 1) ** 0.75) ** 0.8 + 0.03 * P
    tufts = []
    for layer_i, (n, val0, lenk) in enumerate(((14, 0.30, 1.0), (13, 0.48, 0.85), (11, 0.66, 0.62))):
        for i in range(n):
            t = 0.04 + 0.9 * (i + rng.uniform(0, 0.8)) / n
            side = rng.choice([-1, 1]) if layer_i == 2 else (1 if i % 2 else -1)
            x = 0.02 * P + t * L * 0.95
            yc = cy + rng.normal(0, 0.02) * P
            e = float(env(t + 0.08))
            ang = side * math.radians(rng.uniform(28, 58) if layer_i < 2 else rng.uniform(8, 35))
            length = e * lenk * rng.uniform(0.95, 1.2) / max(math.sin(abs(ang)) + 0.35, 0.6) * 1.15
            tufts.append((layer_i, x, yc, ang, length, val0, t))
    # tip tufts along the twig
    for k in range(3):
        tufts.append((2, 0.80 * P + k * 0.035 * P, cy, rng.normal(0, 0.12), 0.16 * P - k * 0.03 * P, 0.7, 0.95))
    for layer_i, x, yc, ang, length, val0, t in tufts:
        width = length * (0.62 if layer_i < 2 else 0.55)
        fn, bb = _tuft(x, yc, ang, length * 0.9, width, serr=0.12, nserr=5, bend=rng.uniform(-0.1, 0.1),
                       round_base=0.5)
        tb = t

        def shade(lu, lv, val0=val0, tb=tb):
            return val0 + 0.20 * lu - 0.05 * np.abs(lv) - 0.18 * (1 - tb) ** 2 + 0.06 * tb
        pt.shape(fn, bb, shade, ramp, height=0.6 + 0.2 * layer_i, edge=0.2, outer=0.10, edge_px=7)
    # ---- skirt hem strip (rows 0.745P .. P), seamless in x
    y0, y1 = int(0.745 * P), P
    top = int(0.735 * P)  # start a little above (bleed margin for mips)
    solid_end = 0.86 * P

    def solid(X, Y):
        d = np.maximum(top - Y, Y - solid_end)
        return d, np.clip((Y - top) / (solid_end - top), 0, 1), np.zeros_like(X)
    pt.shape(solid, (0, top, P, solid_end), lambda lu, lv: 0.14 + 0.22 * lu, ramp, height=0.2,
             edge=0.0, outer=0.0)
    # three overlapping rows of downward tufts; the back row reaches the jagged edge
    for row, (n, base_y, length, val0, wk) in enumerate(((9, 0.83, 0.150, 0.34, 0.50),
                                                         (9, 0.80, 0.135, 0.46, 0.46),
                                                         (8, 0.775, 0.105, 0.60, 0.44))):
        for i in range(n):
            x = (i + 0.5 * row + rng.uniform(-0.15, 0.15)) / n * P
            Lp = length * P * rng.uniform(0.85, 1.1)
            ang = math.pi / 2 + rng.uniform(-0.28, 0.28)
            fn, bb = _tuft(x, base_y * P, ang, Lp, Lp * wk * 1.45 * rng.uniform(0.9, 1.15), serr=0.1, nserr=4,
                           bend=rng.uniform(-0.08, 0.08), round_base=0.5)

            def shade(lu, lv, val0=val0):
                return val0 + 0.24 * lu - 0.05 * np.abs(lv)
            pt.shape(fn, bb, shade, ramp, height=0.7, edge=0.22, outer=0.10, edge_px=7, wrapx=True)
    # clip the strip so nothing leaks below the hem
    pt.a[int(0.997 * P):] = 0
    return pt.layer(name)


def paint_leaf(name="anime_leaf_clump", ramp=None, extra=None):
    """One puffy leaf mass (centre ~(0.5, 0.52), radius ~0.45) built from overlapping lobes whose
    outlines are scalloped with small pointed leaves. Lobes higher up are painted first, lower ones
    overlap them, each a touch lighter on top (sky AO), with a painted edge where they overlap."""
    LEAFR = ramp or LEAF
    rng = np.random.default_rng(41)
    pt = _Paint(P, P)
    cx, cy = 0.5 * P, 0.52 * P
    lobes = [(0.0, -0.20, 0.20), (-0.20, -0.10, 0.19), (0.21, -0.11, 0.19), (-0.26, 0.10, 0.17),
             (0.27, 0.09, 0.17), (0.0, 0.0, 0.24), (-0.12, 0.20, 0.19), (0.14, 0.21, 0.18)]
    lobes = sorted(lobes, key=lambda l: l[1])  # top first
    for li, (ox, oy, r) in enumerate(lobes):
        lx, ly, R = cx + ox * P, cy + oy * P, r * P
        depth = 0.42 + 0.22 * (oy + 0.2) / 0.45  # lower lobes are in front: a bit lighter overall
        # scallop: small leaves around the lobe's rim (pointing outward), then the lobe body
        nl = 11
        for k in range(nl):
            a = k / nl * 2 * math.pi + rng.uniform(-0.15, 0.15)
            Ll = R * rng.uniform(0.28, 0.34)
            bx, by = lx + math.cos(a) * R * 0.72, ly + math.sin(a) * R * 0.72
            fn, bb = _tuft(bx, by, a + rng.uniform(-0.25, 0.25), Ll, Ll * 1.25, round_base=0.75)
            up = -math.sin(a)

            def shade(lu, lv, up=up, depth=depth):
                return depth + 0.10 * up + 0.10 * lu - 0.04
            pt.shape(fn, bb, shade, LEAFR, height=0.5, edge=0.10, outer=0.03, edge_px=5)
        fn, bb = _ellipse(lx, ly, R * 0.88, R * 0.84, rng.uniform(0, 3))

        def shade(lu, lv, depth=depth):
            return depth + 0.22 * (lu - 0.5) - 0.06 * lv * lv
        pt.shape(fn, bb, shade, LEAFR, height=1.0, edge=0.16, outer=0.03, edge_px=9)
        # a few painted leaf accents on the lit upper part of the lobe
        for k in range(2):
            a = rng.uniform(-2.6, -0.5)
            rr = R * rng.uniform(0.25, 0.6)
            bx, by = lx + math.cos(a) * rr, ly + math.sin(a) * rr
            Ll = R * rng.uniform(0.22, 0.3)
            fn, bb = _tuft(bx, by, a + rng.uniform(-0.6, 0.6), Ll, Ll * 0.55, round_base=0.45)
            pt.shape(fn, bb, lambda lu, lv, depth=depth: depth + 0.2 + 0.1 * lu, LEAFR, height=0.3, hbase=0.6,
                     edge=0.0, outer=0.0, edge_px=3)
    if extra:
        extra(pt, rng)
    return pt.layer(name, normal_strength=0.3, blur=4.0)


LEAF_ATLAS_GRID = 8  # cells per side; each cell is one whole leaf, tip up (low v) stem at high v


def _leaf_blade(bx, by, L, W, rot, lobes, lobe_amp):
    """One lobed oak-style leaf: base point (bx, by), tip at distance L along `rot`, serrated lobes
    along both margins, rounded base, pointed tip. d in px; lu 0 base -> 1 tip; lv -1..1 across."""
    c, s = math.cos(rot), math.sin(rot)

    def fn(X, Y):
        dx, dy = X - bx, Y - by
        x = dx * c + dy * s
        y = -dx * s + dy * c
        t = x / L
        tt = np.clip(t, 0.0, 1.0)
        env = np.sin(np.pi * np.clip(0.10 + 0.90 * tt, 0.0, 1.0) ** 0.9)
        env = np.maximum(env, 0.0) ** 0.5
        env = np.maximum(env, 0.30 * (1.0 - tt))  # rounded basal lobes
        lb = 0.82 + lobe_amp * np.abs(np.sin(lobes * math.pi * tt)) ** 0.55
        hw = 0.5 * W * env * lb
        d = np.abs(y) - hw
        d = np.where(t > 1.0, np.hypot(x - L, y * 1.9), d)   # pointed tip
        d = np.where(t < 0.0, np.hypot(x, y * 2.4), d)       # taper into the stem
        return d, tt, np.clip(y / np.maximum(hw, 1e-3), -1, 1)

    r = L + W
    return fn, (bx - r, by - r, bx + r, by + r)


def paint_leaf_blade(name="anime_leaf_blade"):
    """A cutout atlas of 8x8 whole leaves (one per cell, tip up, small stem at the base). Each is a
    single lobed blade with a light midrib, serrated margins and a soft rim line; cells vary lobe
    count, aspect and tint: 48 fresh green, 8 lime, 8 amber, so trees can scatter autumn accents
    by cell index. A leaf card UVs one whole cell."""
    pt = _Paint(P, P)
    g = LEAF_ATLAS_GRID
    cw = P / g
    for r in range(g):
        for c in range(g):
            idx = r * g + c
            crng = np.random.default_rng(4000 + idx)
            cx, cy = (c + 0.5) * cw, (r + 0.5) * cw
            ramp = LEAF if idx < 48 else (LEAF_LIGHT if idx < 56 else LEAF_GOLD)
            lobes = int(crng.integers(3, 7))
            lobe_amp = float(crng.uniform(0.22, 0.36))
            L = cw * float(crng.uniform(0.62, 0.70))
            W = L * float(crng.uniform(0.78, 0.92))
            rot = -math.pi / 2 + float(crng.uniform(-0.13, 0.13))  # tip up
            axx, axy = math.cos(rot), math.sin(rot)
            bx, by = cx - axx * L * 0.46, cy - axy * L * 0.46
            base = float(crng.uniform(0.30, 0.42))
            fn, bb = _leaf_blade(bx, by, L, W, rot, lobes, lobe_amp)

            def shade(lu, lv, base=base):
                return base + 0.32 * lu - 0.10 * np.abs(lv) \
                    + 0.13 * np.exp(-((lv * 2.6) ** 2)) * (0.30 + 0.70 * lu)

            pt.shape(fn, bb, shade, ramp, height=0.5, edge=0.0, outer=0.09, edge_px=2.5, bands=4)
            # small dark stem at the base, pointing away from the tip
            fn_s, bb_s = _tuft(bx, by, rot + math.pi, L * 0.13, max(L * 0.05, 3.0), round_base=0.5)
            pt.shape(fn_s, bb_s, lambda lu, lv: 0.18 + 0.18 * lu, TWIG, height=0.4, edge=0.0, outer=0.0,
                     edge_px=1.5)
    return pt.layer(name, normal_strength=0.3, blur=4.0)

def paint_leaf_dab(name="anime_leaf_dab", ramp=None):
    """A leaf dab: a fan of three overlapping leaves, each pointed at both ends and a little bent
    (small-magic's kind-0 touch), filling most of the quad so a crown of dabs reads as leafy
    marks, not dots. Back leaves first, the fat front leaf last, painted edge where they overlap.
    One whole leaf card for a dab's uv 0..1; vertex tone picks the brightness per dab."""
    LEAFR = ramp or LEAF
    pt = _Paint(P, P)
    rng = np.random.default_rng(71)
    marks = []  # (ang, base_x, base_y, L, W, val0, lobes) painted back to front
    for k, (da, bx, by, Lk, val0) in enumerate(((-0.95, 0.80, 0.83, 0.68, 0.30),   # back right
                                                (0.85, 0.21, 0.87, 0.62, 0.33))):  # back left
        L, W = Lk * P, Lk * 0.78 * P
        marks.append((-math.pi / 2 + da, bx * P, by * P, L, W, val0, 3))
    marks.append((-math.pi / 2 + 0.14, 0.49 * P, 0.90 * P, 0.86 * P, 0.60 * P, 0.44, 4))  # front
    for ang, bx, by, L, W, val0, lobes in marks:
        fn, bb = _leaf_blade(bx, by, L, W, ang, lobes, float(rng.uniform(0.18, 0.30)))

        def shade(lu, lv, val0=val0):
            return val0 + 0.34 * lu - 0.10 * np.abs(lv) + 0.10 * np.exp(-((lv * 2.4) ** 2)) * lu
        pt.shape(fn, bb, shade, LEAFR, height=0.55, edge=0.20, outer=0.08, edge_px=4.5, bands=4)
    return pt.layer(name, normal_strength=0.35, blur=2.5)

def paint_mass_dab(name="anime_mass_dab", ramp=None):
    """A mass dab: one big soft round mass with a scalloped leafy rim (a mini paint_leaf, but
    softer and feathered), for the big marks that fill a crown's interior (small-magic's kind 2)."""
    LEAFR = ramp or LEAF
    pt = _Paint(P, P)
    rng = np.random.default_rng(81)
    cx, cy, R = 0.5 * P, 0.5 * P, 0.40 * P
    for k in range(8):  # scallop: pointed leaves around the rim, tips out
        a = k / 8 * 2 * math.pi + rng.uniform(-0.2, 0.2)
        L = R * float(rng.uniform(0.30, 0.40))
        fn, bb = _tuft(cx + math.cos(a) * R * 0.70, cy + math.sin(a) * R * 0.70, a, L, L * 1.15,
                       round_base=0.7)
        pt.shape(fn, bb, lambda lu, lv: 0.34 + 0.12 * lu, LEAFR, height=0.5, edge=0.10, outer=0.05, edge_px=6)
    fn, bb = _ellipse(cx, cy, R * 0.92, R * 0.86, rng.uniform(0, 3))
    pt.shape(fn, bb, lambda lu, lv: 0.26 + 0.16 * (lu - 0.5) - 0.05 * lv * lv, LEAFR, height=1.0,
             edge=0.10, outer=0.04, edge_px=10)
    from scipy import ndimage
    pt.a = np.minimum(ndimage.gaussian_filter(pt.a, 0.045 * P, mode="wrap"), 1.0) * 0.94  # soft, ~0.9 in the middle
    return pt.layer(name, normal_strength=0.25, blur=6.0)

def paint_needle_dab(name="anime_needle_dab", ramp=None):
    """A needle dab: nine needles fanning off a twig that runs up the middle (small-magic's
    kind-1 spray), so a conifer tier reads as a scatter of needle marks along its rim."""
    PINER = ramp or PINE
    pt = _Paint(P, P)
    rng = np.random.default_rng(91)
    cx, cy = 0.5 * P, 0.51 * P
    ty0, ty1 = 0.88 * P, 0.14 * P
    # twig up the middle
    fn, bb = _tuft(cx, ty0, -math.pi / 2, ty0 - ty1, 0.05 * P, round_base=0.15)
    pt.shape(fn, bb, lambda lu, lv: 0.14 + 0.18 * lu - 0.10 * np.abs(lv), PINER, height=0.3,
             edge=0.0, outer=0.0, edge_px=2.5)
    for fi in range(9):
        at = -0.85 + fi * 0.2                       # position along the twig, -1..1 dab space
        side = -1 if fi % 2 else 1
        by = cy - at * 0.5 * (ty0 - ty1)
        dx = side * (0.75 + 0.3 * rng.uniform(0, 1))
        dy = 0.55 + 0.3 * rng.uniform(0, 1)         # outward and down
        ang = math.atan2(dy, dx)                    # image space: y down
        ln = (0.62 + 0.25 * rng.uniform(0, 1)) * 0.5 * P
        fn, bb = _tuft(cx + side * 0.02 * P, by, ang, ln, ln * 0.30, round_base=0.12)

        def shade(lu, lv):
            return 0.30 + 0.34 * lu - 0.05 * np.abs(lv)
        pt.shape(fn, bb, shade, PINER, height=0.55, edge=0.14, outer=0.08, edge_px=4)
    return pt.layer(name, normal_strength=0.35, blur=2.0)


# grass atlas rects: (u0, v0, u1, v1, aspect) with v0 at the blade tips and v1 at the base
GRASS_RECTS = [(0.0, 0.02, 0.5, 0.49, 1.06), (0.5, 0.02, 1.0, 0.49, 1.06),
               (0.0, 0.51, 1 / 3, 0.995, 0.69), (1 / 3, 0.51, 2 / 3, 0.995, 0.69),
               (2 / 3, 0.51, 1.0, 0.995, 0.69)]


def paint_grass():
    rng = np.random.default_rng(51)
    pt = _Paint(P, P)

    def clump(rect, n, hmin, hmax, wmin, wmax, spread, lean, ramp=GRASS, flowers=0, fl_ramp=FLOWER, seeds=0):
        u0, v0, u1, v1, _ = rect
        x0, x1 = u0 * P, u1 * P
        top, base = v0 * P, v1 * P
        cw = x1 - x0
        H = base - top
        blades = []
        for i in range(n):
            f = rng.uniform(-1, 1)
            bx = x0 + cw * (0.5 + 0.5 * spread * f * abs(f) ** 0.3)
            h = H * rng.uniform(hmin, hmax) * (1 - 0.35 * abs(f))
            ln = lean * f * rng.uniform(0.6, 1.2) + rng.normal(0, 0.05)
            blades.append((rng.uniform(), bx, h, cw * rng.uniform(wmin, wmax), ln, rng.normal(0, 0.06)))
        blades.sort(key=lambda b: b[0])  # depth order
        for k, (dep, bx, h, w, ln, curl) in enumerate(blades):
            fn, bb = _blade(bx, base, h, w, ln, curl)
            v0_ = 0.12 + 0.20 * dep

            def shade(lu, lv, v0_=v0_):
                return v0_ + 0.62 * lu ** 0.85 - 0.04 * lv
            pt.shape(fn, bb, shade, ramp, height=0.5, edge=0.14, outer=0.0, edge_px=3, bands=5)
        for k in range(flowers):
            b = blades[rng.integers(len(blades))]
            fx = b[1] + b[2] * (b[4] + b[5]) * 0.92
            fy = base - b[2] * 0.92
            r = cw * rng.uniform(0.035, 0.05)
            for p in range(5):
                a = p / 5 * 2 * math.pi + rng.uniform(0, 0.3)
                fn, bb = _ellipse(fx + math.cos(a) * r * 0.75, fy + math.sin(a) * r * 0.75, r * 0.62, r * 0.48, a)
                pt.shape(fn, bb, lambda lu, lv: 0.55 + 0.35 * lu, fl_ramp, height=0.4, edge=0.15, outer=0.12,
                         edge_px=2.5)
            fn, bb = _ellipse(fx, fy, r * 0.38, r * 0.38)
            pt.shape(fn, bb, lambda lu, lv: 0.1 + 0.3 * lu, [(0, (0.55, 0.38, 0.12)), (1, (0.85, 0.65, 0.22))],
                     height=0.4, edge=0, outer=0)
        for k in range(seeds):
            b = blades[rng.integers(len(blades))]
            fx = b[1] + b[2] * (b[4] + b[5])
            fy = base - b[2]
            fn, bb = _tuft(fx, fy + H * 0.07, -math.pi / 2 + (b[4] + b[5]) * 0.8, H * 0.13, cw * 0.05,
                           serr=0.35, nserr=5, round_base=0.5)
            pt.shape(fn, bb, lambda lu, lv: 0.55 + 0.35 * lu, GRASS_DRY, height=0.5, edge=0.1, outer=0.1,
                     edge_px=3)

    clump(GRASS_RECTS[0], 22, 0.55, 0.98, 0.07, 0.11, 0.8, 0.35)
    clump(GRASS_RECTS[1], 16, 0.5, 0.95, 0.09, 0.14, 0.7, 0.45)
    clump(GRASS_RECTS[2], 14, 0.6, 0.99, 0.10, 0.16, 0.75, 0.22)
    clump(GRASS_RECTS[3], 14, 0.45, 0.85, 0.10, 0.16, 0.75, 0.25, flowers=4)
    clump(GRASS_RECTS[4], 12, 0.55, 0.92, 0.08, 0.13, 0.7, 0.3, ramp=GRASS_DRY, seeds=4)
    return pt.layer("anime_grass", normal_strength=0.25, blur=2.0)


FERN_RECTS = [(0.01, 0.01, 0.49, 0.995, 0.48), (0.51, 0.01, 0.99, 0.995, 0.48)]


def paint_fern():
    rng = np.random.default_rng(61)
    pt = _Paint(P, P)
    for fi, (u0, v0, u1, v1, _) in enumerate(FERN_RECTS):
        x0, x1 = u0 * P, u1 * P
        top, base = v0 * P, v1 * P
        cx = (x0 + x1) / 2
        H = base - top
        W = (x1 - x0) * 0.5
        bend = 0.10 if fi == 0 else -0.08

        def rach(t):
            return cx + W * bend * 2 * t * t, base - H * t
        # pinnae: pairs along the rachis, longest at t~0.3, pointed tip
        n = 15 if fi == 0 else 13
        for i in range(n):
            t = 0.06 + 0.86 * i / n
            env = math.sin(math.pi * min(1, (t + 0.05) / 1.02) ** 0.8) * (1 - 0.15 * t)
            for side in (-1, 1):
                bx, by = rach(t)
                ln = W * 0.97 * env * rng.uniform(0.92, 1.05)
                ang = (0 if side > 0 else math.pi) + side * -math.radians(28 + 18 * t)
                fn, bb = _tuft(bx, by, ang, ln, max(ln * 0.30, 10), serr=0.28, nserr=7 if fi == 0 else 5,
                               bend=-0.10 * side * 0, round_base=0.25)

                def shade(lu, lv, t=t):
                    return 0.22 + 0.45 * t + 0.25 * lu - 0.06 * np.abs(lv)
                pt.shape(fn, bb, shade, FERN, height=0.6, edge=0.14, outer=0.06, edge_px=4, bands=5)
        # tip and rachis
        bx, by = rach(0.9)
        fn, bb = _tuft(bx, by, -math.pi / 2 + bend * 0.5, H * 0.1, W * 0.22, serr=0.3, nserr=4)
        pt.shape(fn, bb, lambda lu, lv: 0.75 + 0.2 * lu, FERN, height=0.6, edge=0.1, outer=0.06, edge_px=4)
        for k in range(28):
            t0, t1 = k / 28 * 0.92, (k + 1) / 28 * 0.92
            (ax, ay), (bx, by) = rach(t0), rach(t1)
            fn, bb = _tuft(ax, ay, math.atan2(by - ay, bx - ax), math.hypot(bx - ax, by - ay) * 1.4,
                           max(10 * (1 - t0), 4), round_base=0.02)
            pt.shape(fn, bb, lambda lu, lv, t0=t0: 0.25 + 0.5 * t0, FERN, height=0.8, edge=0, outer=0)
    return pt.layer("anime_fern", normal_strength=0.3, blur=2.0)


def build_layers():
    return {l.name: l for l in (paint_pine(), paint_pine("anime_pine_snow", PINE_SNOW), paint_leaf(), paint_grass(),
                                paint_fern(), paint_leaf_blade(), paint_leaf_dab(), paint_mass_dab(),
                                paint_needle_dab(), paint_needle_dab("anime_needle_snow_dab", PINE_SNOW))}


# ================================================================ mesh helpers

def _unit(v):
    v = np.asarray(v, np.float64)
    return v / max(np.linalg.norm(v), 1e-9)

# the painting sun (world-space): dab tones bake a little sun-facing value variation into vertex
# colours the same way small-magic's clump() does (world.js); the engine's own light adds the rest
SUN_PAINT = _unit((0.58, 0.54, 0.61))

def _dab(m, p, half, crown_normal, layer, wind, color=(1, 1, 1)):
    """Leaf dabs: tiny camera-billboarded marks (the engine's dab system). All 4 corners of a quad
    sit at the same centre p; n.w carries the dab half-size (the shader scales it by byte/127 *
    0.508 m and offsets the corners toward the camera), aUV spans the full 0..1 quad (the shader
    maps it to the -1..+1 corners and spins it by a hash of the centre), and n.xyz is the crown
    normal so the dab lights as part of the round mass it belongs to.
    p: (N,3) centres; half: (N,) metres in 1/127..0.508 (bigger is clamped; n.w saturates at 127);
    crown_normal: (N,3) or one for all; wind: scalar or (N,); color: (3,) or (N,3).
    Mesh.add stores one outline width per part, so the half-size bytes are patched per vertex
    on the part it just created (all dabs of a call batch into ONE add()).
    """
    p = np.atleast_2d(np.asarray(p, np.float64))
    n = np.asarray(crown_normal, np.float64)
    n = np.broadcast_to(n, p.shape) if n.ndim == 1 else n
    half = np.broadcast_to(np.asarray(half, np.float64), (len(p),))
    wind = np.broadcast_to(np.asarray(wind, np.float64), (len(p),))
    col = np.asarray(color, np.float64)
    col = np.broadcast_to(col, (len(p), 3)) if col.ndim == 1 else col
    k = len(p)
    pos = np.repeat(p, 4, axis=0)
    uv = np.tile(np.array([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)], np.float32), (k, 1))
    idx = (np.arange(k)[:, None] * 4 + np.array([0, 1, 2, 0, 2, 3], np.int64)).reshape(-1)
    m.add(pos, np.repeat(n, 4, axis=0), uv, idx, layer, color=np.repeat(col, 4, axis=0),
          wind=np.repeat(wind, 4), outline=0.0)
    ob = np.repeat(np.round(np.clip(half / 0.508, 1.0 / 127.0, 1.0) * 127.0), 4)
    m.parts[-1][0]["n"][:, 3] = ob.astype(np.int8)  # per-vertex dab half-size bytes
    return m


def _grid_card(m, center, right, up, w, h, rect, layer, normal_fn, wind_fn, color=(1, 1, 1), nu=1, nv=1,
               bulge=0.0, back=None):
    """A (nu x nv)-quad card. rect=(u0, v0, u1, v1): +up is v0. bulge pushes the edges back along
    `back` (domed card). normal_fn(p) / wind_fn(p) give per-vertex normals and wind."""
    u0, v0, u1, v1 = rect[:4]
    right, up = _unit(right), _unit(up)
    back = np.cross(right, up) if back is None else _unit(back)
    pos, nrm, uv, wind, cols = [], [], [], [], []
    for j in range(nv + 1):
        y = j / nv - 0.5
        for i in range(nu + 1):
            x = i / nu - 0.5
            p = center + right * (x * w) + up * (y * h) - back * (bulge * (x * x + y * y) * 4)
            pos.append(p)
            nrm.append(normal_fn(p))
            wind.append(wind_fn(p))
            uv.append((u0 + (x + 0.5) * (u1 - u0), v1 + (y + 0.5) * (v0 - v1)))
            cols.append(color(p) if callable(color) else color)
    idx = []
    for j in range(nv):
        for i in range(nu):
            a = j * (nu + 1) + i
            b, c, d = a + 1, a + nu + 1, a + nu + 2
            idx += [a, b, d, a, d, c]
    m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), layer, color=np.array(cols, np.float64),
          wind=np.clip(np.array(wind), 0, 1))


def _strip(m, rows, layer, colors=None):
    """Generic ring/strip mesh: rows = list of lists of (pos, nrm, uv, wind); quads between rows."""
    pos, nrm, uv, wind, cols = [], [], [], [], []
    n = len(rows[0])
    for r, row in enumerate(rows):
        for k, (p, nn, t, w) in enumerate(row):
            pos.append(p)
            nrm.append(nn)
            uv.append(t)
            wind.append(w)
            cols.append(colors[r] if colors is not None else (1, 1, 1))
    idx = []
    for r in range(len(rows) - 1):
        for k in range(n - 1):
            a = r * n + k
            b, c, d = a + 1, a + n, a + n + 1
            idx += [a, c, b, b, c, d]
    m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), layer, color=np.array(cols, np.float64),
          wind=np.clip(np.array(wind), 0, 1))


def _icosphere(m, c, r, layer, normal_fn, wind_fn, uv_center=(0.5, 0.52), uv_r=0.16, color=(1, 1, 1)):
    """20-triangle core sphere, UVs mapped (planar) into the solid middle of a clump texture."""
    t = (1 + 5 ** 0.5) / 2
    V = np.array([(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t), (0, 1, -t),
                  (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)], np.float64)
    V /= np.linalg.norm(V, axis=1, keepdims=True)
    F = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6),
         (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10),
         (8, 6, 7), (9, 8, 1)]
    P_ = c + V * np.array([r, r * 0.85, r])
    uv = np.column_stack([uv_center[0] + V[:, 0] * uv_r, uv_center[1] - V[:, 1] * uv_r * 0.9 + V[:, 2] * 0.02])
    m.add(P_, np.array([normal_fn(p) for p in P_]), uv, np.array(F).reshape(-1), layer, color=color,
          wind=np.clip([wind_fn(p) for p in P_], 0, 1))


# ================================================================ conifers

def conifer(name, seed, height=11.0, lod=0, fir=False, bark="bark_pine", needles="anime_pine_clump",
            trunk_k=0.022, crown_frac=None, rmax_k=None, tiers=None, flare=1.3,
            needle_dabs=None):
    """Stacked-tier conifer. Each tier: a drooping skirt ring whose hem is the painted tuft strip,
    with needle dabs scattered along it (the small-magic dab system; lod=1 keeps bough cards).
    lod=1: very cheap distant version (<200 tris).
    trunk_k: trunk radius / height; crown_frac: where the crown starts (fraction of the height);
    rmax_k: widest tier radius / height; flare: root flare at the base (redwoods: a big buttress)."""
    rng = np.random.default_rng(seed)
    # Needle dabs are opt-in. Measured against the tiered skirts (preview pine_new_vs_old): the
    # skirts give a denser, more solid conifer at 2.5x fewer triangles; the dabs read looser and
    # moth-eaten. Broadleaf crowns are where dabs win (see oak()).
    if needle_dabs is None:
        needle_dabs = False
    nd_layer = "anime_needle_snow_dab" if needle_dabs and needles == "anime_pine_snow" else "anime_needle_dab"
    m = Mesh(name)
    H = height
    lean = rng.normal(0, 0.01, 2)

    def axis(y):
        return np.array([lean[0] * y * y * 0.3, y, lean[1] * y * y * 0.3])
    # trunk
    steps = 6 if lod == 0 else 2
    tp, tr = [axis(-0.3)], []
    for i in range(steps + 1):
        tp.append(axis(i / steps * H * 0.9))
    tr = [H * trunk_k * 1.09 * flare] + [H * trunk_k * (1 - 0.85 * i / steps) * (1 + (flare - 1.3) * 0.6 * (i == 0))
                                          for i in range(steps + 1)]
    tube(m, tp, tr, bark, segs=6 if lod == 0 else 4, uv_scale=(1, 0.5),
         ao_base=lambda p: 0.6 + 0.4 * min(1, p[1] / 2.5))

    crown_base = H * (crown_frac if crown_frac is not None else 0.24 if fir else 0.40)
    Rmax = H * (rmax_k if rmax_k is not None else 0.20 if fir else 0.235)
    ntiers = (tiers or (8 if fir else 7)) if lod == 0 else 4
    segs = 10 if lod == 0 else 6
    tprof = (0.0, 0.4, 0.75, 1.0) if lod == 0 else (0.0, 1.0)
    nb = 5 if lod == 0 else 3
    crown_c = axis(crown_base + (H - crown_base) * 0.3)
    hem_v0, hem_v1 = PINE_HEM_V
    tint = np.array((0.86, 0.97, 1.02) if fir else (1.0, 1.0, 1.0))

    for k in range(ntiers):
        f = k / (ntiers - 1)  # 0 bottom tier .. 1 top tier
        ya = crown_base + (H * 0.84 - crown_base) * f ** 0.92
        hf = (ya - crown_base) / (H - crown_base)
        R = Rmax * (1 - hf) ** 0.85 + 0.45 * (1 - 0.5 * f) * H / 11
        drop = R * ((0.62 if fir else 0.8) + rng.uniform(-0.05, 0.05))
        drop = max(drop, 1.45 * (H * 0.84 - crown_base) / (ntiers - 1))
        top = k == ntiers - 1
        c = axis(ya)

        def prof(t, R=R, drop=drop, ya=ya, top=top):
            if top:  # the top tier closes into a point
                return R * t, ya + (H - ya) * (1 - t) ** 1.3 - drop * t ** 1.6
            return R * (0.1 + 0.9 * t), ya + drop * (0.12 - 1.12 * t ** 1.5)

        def prof_n(t, prof=prof):
            e = 0.02
            r0, y0 = prof(max(t - e, 0))
            r1, y1 = prof(min(t + e, 1))
            nr, ny = (y1 - y0), -(r1 - r0)
            l = math.hypot(nr, ny)
            return -nr / l if nr < 0 else nr / l, abs(ny) / l

        def normal(p, nr, ny, a):
            surf = np.array([nr * math.cos(a), ny, nr * math.sin(a)])
            crown = _unit(p - crown_c)
            return _unit(surf * 0.55 + crown * 0.45 + np.array([0, 0.1, 0]))

        def wind_at(t, y):
            return (0.06 + 0.25 * (y / H)) + t * (0.35 + 0.6 * (y / H))
        phase = rng.uniform(0, 2 * math.pi)
        circ = 2 * math.pi * R
        reps = max(2, int(round(circ / (3.2 if lod == 0 else 5.0))))
        jit = rng.uniform(-1, 1, segs)
        jit = np.append(jit, jit[0])
        rows, cols = [], []
        # v along the slant length of the profile
        ts = np.linspace(0, 1, 24)
        pts = np.array([prof(t) for t in ts])
        slen = np.concatenate([[0], np.cumsum(np.hypot(*np.diff(pts, axis=0).T))])
        for ti, t in enumerate(tprof):
            r, y = prof(t)
            # v in metres up the slant from the hem, so the painted tufts keep their proportions
            # (the tuft zone, ~0.2 of v, spans ~0.85 m); the solid upper part absorbs the rest
            from_hem = slen[-1] - np.interp(t, ts, slen)
            v = max(hem_v0, hem_v1 - from_hem * (0.2 / (0.85 * H / 11 if lod == 0 else 1.3 * H / 11)))
            nr, ny = prof_n(t)
            row = []
            for s in range(segs + 1):
                a = phase + s / segs * 2 * math.pi
                rr = r * (1 + 0.07 * jit[s] * t)
                yy = y + drop * 0.08 * jit[s] * t * t
                p = c + np.array([rr * math.cos(a), yy - ya, rr * math.sin(a)])
                row.append((p, normal(p, nr, ny, a), (s / segs * reps, v), wind_at(t, yy)))
            rows.append(row)
            ao = 0.70 + 0.30 * t ** 0.7
            cols.append(tint * ao * (0.86 + 0.14 * hf))
        _strip(m, rows, needles, cols)
        # needle dabs scattered along the tier (lod 0): the surface-weighted clump scatter of
        # small-magic, mapped onto the tier's conical shell so the rim reads as fanned sprays
        if needle_dabs:
            r_edge, y_hem = prof(1.0)
            n = int(max(30, round(2 * math.pi * r_edge / 0.16)))
            au = rng.uniform(0, 2 * math.pi, n)
            ar = rng.uniform(0, 1, n)
            ak = 0.35 + 0.65 * np.cbrt(rng.uniform(0, 1, n))
            af = rng.uniform(0.0, 1.0, n)
            rt = np.clip(af * 0.98 + 0.02, 0.03, 1.12)
            rr, yy = np.empty(n), np.empty(n)
            inside = af <= 1.0
            rr[inside], yy[inside] = prof(rt[inside])
            rr[~inside] = r_edge * (1.0 + (rt[~inside] - 1.0) * 0.35)
            yy[~inside] = y_hem + (y_hem - prof(0.9)[1]) * (rt[~inside] - 1.0) * 0.4
            rr = rr * (0.92 + 0.16 * ak)
            pp = c + np.column_stack([rr * np.cos(au), yy - ya, rr * np.sin(au)])
            nrm = np.array([normal(p, *prof_n(0.9), a) for p, a in zip(pp, au)])
            col = tint[None, :] * (0.74 + 0.16 * hf) * (0.72 + 0.40 * (nrm @ SUN_PAINT))[:, None] \
                * rng.uniform(0.93, 1.07, (n, 1))
            _dab(m, pp, rng.uniform(0.06, 0.11, n) * np.where(af > 0.92, 0.88, 1.0), nrm, nd_layer,
                 rng.uniform(0.08, 0.25, n), col)
            continue
        # bough cards lying on the tier (slightly above the skirt), tips past the hem
        nbk = nb if not top else (2 if lod == 0 else 0)
        for b in range(nbk):
            a = phase + (b + rng.uniform(0.2, 0.8)) / nbk * 2 * math.pi
            outd = np.array([math.cos(a), 0, math.sin(a)])
            tang = np.array([-math.sin(a), 0, math.cos(a)])
            nseg = 2 if lod == 0 else 1
            Lk = rng.uniform(0.95, 1.04)
            pos, nrm, uv, wind, cl = [], [], [], [], []
            width = R * rng.uniform(0.62, 0.78) * (0.8 if top else 1.0)
            for i in range(nseg + 1):
                t = 0.08 + (Lk - 0.08) * i / nseg
                r, y = prof(min(t, 1.0))
                if t > 1.0:  # extrapolate past the hem along the profile's slope
                    r2, y2 = prof(0.95)
                    r, y = r + (r - r2) * (t - 1) / 0.05, y + (y - y2) * (t - 1) / 0.05
                nr, ny = prof_n(min(t, 1.0))
                lift = np.array([nr * math.cos(a), ny, nr * math.sin(a)]) * (0.10 + 0.05 * R)
                base = c + outd * r + np.array([0, y - ya, 0]) + lift
                # the card's width axis: tangential, tipped up a little so it shows at the silhouette
                tilt = math.radians(rng.uniform(15, 30))
                wd = tang * math.cos(tilt) + np.array([0, 1, 0]) * math.sin(tilt) * (1 if b % 2 else -1)
                wk = width * (0.55 + 0.45 * math.sin(math.pi * min(1, 0.25 + t * 0.7)))
                for j, sgn in enumerate((-0.5, 0.5)):
                    p = base + wd * (wk * sgn)
                    pos.append(p)
                    nrm.append(normal(p, nr, ny, a))
                    u = PINE_BOUGH_RECT[0] + (PINE_BOUGH_RECT[2] - PINE_BOUGH_RECT[0]) * i / nseg
                    vv = PINE_BOUGH_RECT[1] if j == 0 else PINE_BOUGH_RECT[3]
                    uv.append((u, vv))
                    wind.append(wind_at(min(t, 1.0), p[1]) * 1.05)
                    cl.append(tint * (0.82 + 0.18 * min(t, 1)) * (0.88 + 0.12 * hf) * rng.uniform(0.96, 1.04))
            idx = []
            for i in range(nseg):
                q = i * 2
                idx += [q, q + 2, q + 1, q + 1, q + 2, q + 3]
            m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), needles, color=np.array(cl),
                  wind=np.clip(wind, 0, 1))
    return m


# ================================================================ broadleaf

def _limb(m, p0, p1, r0, r1, layer, rng, steps=3, segs=5, wobble=0.12, wind=None):
    pts = [np.asarray(p0, np.float64)]
    d = np.asarray(p1, np.float64) - pts[0]
    for i in range(1, steps + 1):
        t = i / steps
        q = pts[0] + d * t
        if i < steps:
            q = q + rng.normal(0, wobble * np.linalg.norm(d) / steps, 3) * np.array([1, 0.4, 1])
        pts.append(q)
    rr = list(np.linspace(r0, r1, steps + 1))
    tube(m, pts, rr, layer, segs=segs, uv_scale=(1, 0.6), wind=wind)
    return pts


def oak(name, seed, height=7.5, bark="bark_oak", leaves="anime_leaf_clump", nclumps=6, spread=1.0, lod=0,
        tint_mul=(1.0, 1.0, 1.0), lean_k=0.05, droop=0.0, leaf_dabs=None, mass_dabs=None, dab_dens=110):
    """Broadleaf: short trunk, a few limbs, crown of clumps. Each clump is a dark core sphere, a few
    big rim cards (the silhouette) and a scatter of camera-billboarded leaf dabs denser at its
    surface (small-magic clumps), plus soft mass dabs filling the interior. Non-default `leaves`
    layers (cherry, far LODs) keep the old all-cards crown."""
    leaf_dabs = leaf_dabs if leaf_dabs is not None else \
        ("anime_leaf_dab" if leaves == "anime_leaf_clump" and lod == 0 else None)
    mass_dabs = mass_dabs if mass_dabs is not None else ("anime_mass_dab" if leaf_dabs else None)
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    trunk_top = H * rng.uniform(0.38, 0.45)
    lean = rng.normal(0, lean_k, 2)
    tt = np.array([lean[0] * trunk_top, trunk_top, lean[1] * trunk_top])
    pts = [np.array([0, -0.3, 0])] + [tt * f + np.array([0, 0, 0]) for f in (0.0, 0.35, 0.7, 1.0)]
    r0 = H * 0.034
    tube(m, pts, [r0 * 1.5, r0 * 1.35, r0 * 1.0, r0 * 0.88, r0 * 0.78], bark, segs=7 if lod == 0 else 4, uv_scale=(1, 0.6),
         ao_base=lambda p: 0.6 + 0.4 * min(1, p[1] / 2.0))
    # crown layout
    Rc = H * 0.32
    C = tt + np.array([0, H * 0.27, 0])
    clumps = [(C + np.array([0, Rc * 0.48, 0]) + rng.normal(0, 0.1, 3), Rc * 0.55)]
    nring = nclumps - 1
    ph = rng.uniform(0, 2 * math.pi)
    for k in range(nring):
        a = ph + k / nring * 2 * math.pi + rng.uniform(-0.3, 0.3)
        el = rng.uniform(-0.25, 0.15)
        off = np.array([math.cos(a) * Rc * 0.62 * spread, el * Rc - droop * Rc * 0.3, math.sin(a) * Rc * 0.62 * spread])
        clumps.append((C + off, Rc * rng.uniform(0.46, 0.55)))
    # limbs from the trunk top into each clump
    for c, r in clumps:
        start = tt - np.array([0, rng.uniform(0.0, 0.6), 0])
        end = start + (c - start) * 0.78
        _limb(m, start, end, r0 * 0.62, r0 * 0.22, bark, rng, steps=2 if lod == 0 else 1, segs=5 if lod == 0 else 3, wobble=0.08)
    Cn = C - np.array([0, Rc * 0.25, 0])

    def wind_fn(p):
        rad = np.hypot(p[0] - tt[0], p[2] - tt[2]) / (Rc * 1.4)
        return 0.18 + 0.5 * min(rad, 1) + 0.3 * np.clip((p[1] - trunk_top) / (H - trunk_top), 0, 1)
    for ci, (c, r) in enumerate(clumps):
        def nfun(p, c=c, r=r):
            return _unit(0.6 * _unit(p - c) + 0.4 * _unit(p - Cn) + np.array([0, 0.08, 0]))
        shade = 0.84 + 0.16 * np.clip((c[1] - C[1] + Rc * 0.3) / (Rc * 0.8), 0, 1)
        tint = np.array(tint_mul) * shade * rng.uniform(0.95, 1.04, 3) ** 0.3
        _icosphere(m, c, r * 0.74, leaves, nfun, wind_fn, color=tint * 0.9)
        ncard = (3 if lod == 0 else 2) if leaf_dabs else (7 if lod == 0 else 2)
        dirs = _fib_dirs(ncard, rng)
        for d in dirs:
            if d[1] < -0.75:
                d = _unit(d + np.array([0, 0.9, 0]))
            up = np.array([0, 1.0, 0]) - d * d[1]
            if np.linalg.norm(up) < 0.2:
                up = np.cross(d, [1, 0, 0])
            up = _unit(up)
            # spin the card a little about its normal so neighbours don't repeat
            rot = rng.uniform(-0.5, 0.5)
            right = _unit(np.cross(up, d))
            right, up = right * math.cos(rot) + up * math.sin(rot), -right * math.sin(rot) + up * math.cos(rot)
            size = r * rng.uniform(1.45, 1.65)
            _grid_card(m, c + d * r * 0.5, right, up, size, size, (0.0, 0.0, 1.0, 1.0), leaves, nfun, wind_fn,
                       color=tint, nu=2 if lod == 0 else 1, nv=2 if lod == 0 else 1, bulge=r * 0.09, back=d)
        if leaf_dabs:
            # leaf dabs inside the clump, denser at its surface (surface-weighted radii like
            # small-magic), plus an edge pass poking out past the rim for the silhouette
            n = max(24, int(dab_dens * r * r))
            u = rng.uniform(-1, 1, n)
            a = rng.uniform(0, 2 * math.pi, n)
            s = np.sqrt(1 - u * u)
            edge = rng.uniform(0, 1, n) < 0.3
            k = np.where(edge, 0.95 + 0.32 * rng.uniform(0, 1, n), 0.4 + 0.6 * np.cbrt(rng.uniform(0, 1, n)))
            dp = np.column_stack([c[0] + np.cos(a) * s * r * k, c[1] + u * r * 0.8 * k, c[2] + np.sin(a) * s * r * k])
            nrm = np.array([nfun(p) for p in dp])
            # its own green: lighter the more it faces the sun and the sky (small-magic clump tones)
            tone = 0.2 + 0.5 * (nrm @ SUN_PAINT * 0.5 + 0.5) + 0.22 * (nrm[:, 1] * 0.5 + 0.5) \
                + 0.2 * (rng.uniform(-0.5, 0.5, n)) + np.where(edge, 0.05, 0.0)
            col = tint[None, :] * np.clip(0.70 + 0.45 * tone, 0, 1.12)[:, None] * rng.normal(1.0, 0.03, (n, 3))
            _dab(m, dp, rng.uniform(0.06, 0.12, n) * np.where(edge, 0.85, 1.0), nrm, leaf_dabs,
                 rng.uniform(0.1, 0.25, n), col)
            # a few big soft masses in the clump's interior (wind still: they are the crown body)
            nm = int(rng.integers(2, 4))
            mp = c[None, :] + rng.normal(0, 0.22 * r, (nm, 3)) * np.array([1, 0.6, 1])
            _dab(m, mp, np.minimum(0.5 * r, 0.5) * rng.uniform(0.8, 1.05, nm), np.array([nfun(p) for p in mp]),
                 mass_dabs, 0.0, tint[None, :] * rng.uniform(0.60, 0.72, (nm, 1)))
    return m


def _fib_dirs(n, rng):
    out = []
    off = rng.uniform(0, 2 * math.pi)
    for i in range(n):
        y = 1 - 2 * (i + 0.5) / n
        y = y * 0.85 + 0.12  # bias upwards: the underside is seen less and shaded anyway
        r = math.sqrt(max(0, 1 - y * y))
        a = off + i * math.pi * (3 - 5 ** 0.5)
        out.append(_unit([math.cos(a) * r, y, math.sin(a) * r]))
    return out


def bush(name, seed, radius=0.9, leaves="anime_leaf_clump", nclumps=2):
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    clumps = [(np.array([0, radius * 0.55, 0]), radius * 0.7)]
    for k in range(nclumps - 1):
        a = rng.uniform(0, 2 * math.pi)
        clumps.append((np.array([math.cos(a) * radius * 0.5, radius * 0.42, math.sin(a) * radius * 0.5]),
                       radius * rng.uniform(0.5, 0.6)))
    Cn = np.array([0, radius * 0.1, 0])

    def wind_fn(p):
        return 0.08 + 0.4 * np.clip(p[1] / (radius * 1.3), 0, 1)
    for c, r in clumps:
        def nfun(p, c=c):
            return _unit(0.55 * _unit(p - c) + 0.45 * _unit(p - Cn))
        tint = np.array([0.9, 0.93, 0.88]) * rng.uniform(0.95, 1.05)
        _icosphere(m, c, r * 0.75, leaves, nfun, wind_fn, color=tint * 0.85)
        for d in _fib_dirs(6, rng):
            if d[1] < -0.3:
                d = _unit(d + np.array([0, 0.8, 0]))
            up = _unit(np.array([0, 1.0, 0]) - d * d[1] + np.array([1e-3, 0, 0]))
            right = _unit(np.cross(up, d))
            size = r * rng.uniform(1.45, 1.6)
            _grid_card(m, c + d * r * 0.45, right, up, size, size, (0.0, 0.0, 1.0, 1.0), leaves, nfun, wind_fn,
                       color=tint, nu=2, nv=2, bulge=r * 0.09, back=d)
    return m


# ================================================================ dead trees

def deadtree(name, seed, height=6.5, bark="bark_charred", lod=0):
    """Charred, leafless and gnarled: a twisting trunk forking into a few clawing limbs that taper to
    sharp points, plus broken stubs. Trunk and limbs are rigid (wind 0); only twig tips stir."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    budget = {"n": 0}

    def grow(p0, d, length, r0, depth):
        steps = (5 if depth == 0 else 3 if depth == 1 else 2)
        pts, rr = [np.array(p0, np.float64)], [r0]
        d = _unit(d)
        p = pts[0].copy()
        for i in range(1, steps + 1):
            t = i / steps
            d = _unit(d + rng.normal(0, 0.22 if depth else 0.1, 3) + np.array([0, 0.06 if depth < 2 else -0.04, 0]))
            p = p + d * length / steps
            pts.append(p.copy())
            tip = 0.02 if depth >= 1 else 0.35
            rr.append(r0 * (1 - (1 - tip) * t ** (1.2 if depth else 0.9)))
        if depth == 0:
            pts.insert(0, pts[0] - np.array([0, 0.3, 0]))
            rr.insert(0, r0 * 1.6)
            rr[1] = r0 * 1.3
        w = [0.0] * len(pts) if depth < 2 else list(np.linspace(0, 0.12, len(pts)))
        tube(m, pts, rr, bark, segs=((7 if depth == 0 else 5 if depth == 1 else 3) if lod == 0 else (4 if depth == 0 else 3 if depth == 1 else 3)), uv_scale=(1, 0.6),
             ao_base=(lambda q: 0.55 + 0.45 * min(1, q[1] / 2.0)) if depth == 0 else None, wind=w)
        budget["n"] += 1
        if depth >= 2:
            return
        kids = (4 if depth == 0 else 2) + int(rng.integers(0, 2))
        for k in range(kids):
            t = rng.uniform(0.55, 0.95) if depth == 0 else rng.uniform(0.35, 0.85)
            idx = min(len(pts) - 2, max(1, int(round(t * (len(pts) - 1)))))
            a = rng.uniform(0, 2 * math.pi) + k * 2 * math.pi / kids
            side = np.array([math.cos(a), 0, math.sin(a)])
            up = rng.uniform(0.25, 0.9) if depth == 0 else rng.uniform(-0.1, 0.6)
            nd = d * 0.35 + side * 0.8 + np.array([0, up, 0])
            ln = length * (rng.uniform(0.55, 0.75) if depth == 0 else rng.uniform(0.45, 0.65))
            if depth == 1 and rng.uniform() < 0.25:
                ln *= 0.35  # broken stub
            grow(pts[idx], nd, ln, rr[idx] * (0.6 if depth == 0 else 0.55), depth + 1)

    grow(np.zeros(3), np.array([rng.normal(0, 0.1), 1.0, rng.normal(0, 0.1)]), H * 0.62, H * 0.036, 0)
    return m


# ================================================================ desert

def cactus_plant(name, seed, height=3.6, lod=0):
    """Saguaro: a ribbed column with a rounded crown and 0-3 arms that leave the stem sideways and turn
    upwards. Rigid (no wind)."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    r0 = H * 0.075
    n = 7
    pts = [np.array([0, -0.2 + H * i / n * 1.02, 0]) + np.array([rng.normal(0, 0.02), 0, rng.normal(0, 0.02)])
           for i in range(n + 1)]
    rr = [r0 * (1.04 if i == 0 else 1.0) for i in range(n + 1)]
    # rounded top: a few short rings closing in
    top = pts[-1]
    for k, f in enumerate((0.85, 0.55, 0.12)):
        pts.append(top + np.array([0, r0 * (0.35 + 0.3 * k), 0]))
        rr.append(r0 * f)
    tube(m, pts, rr, "cactus", segs=10 if lod == 0 else 6, uv_scale=(1, 0.5), ao_base=lambda p: 0.7 + 0.3 * min(1, (p[1] + 0.2) / 1.2))
    narms = int(rng.integers(0, 4))
    a0 = rng.uniform(0, 2 * math.pi)
    for k in range(narms):
        a = a0 + k * 2 * math.pi / max(narms, 1) + rng.uniform(-0.4, 0.4)
        d = np.array([math.cos(a), 0, math.sin(a)])
        y0 = H * rng.uniform(0.35, 0.6)
        out = r0 * rng.uniform(2.0, 2.8)
        up = H * rng.uniform(0.22, 0.38)
        ra = r0 * rng.uniform(0.62, 0.75)
        base = np.array([0, y0, 0])
        arm = [base, base + d * out * 0.55 + np.array([0, ra * 0.2, 0]), base + d * out + np.array([0, ra * 0.9, 0]),
               base + d * out + np.array([0, ra * 0.9 + up * 0.5, 0]), base + d * out + np.array([0, ra * 0.9 + up, 0])]
        ar = [ra] * len(arm)
        endp = arm[-1]
        for kk, f in enumerate((0.8, 0.45, 0.1)):
            arm.append(endp + np.array([0, ra * (0.3 + 0.3 * kk), 0]))
            ar.append(ra * f)
        tube(m, arm, ar, "cactus", segs=8 if lod == 0 else 5, uv_scale=(1, 0.5))
    return m


# ================================================================ ground cover

def blade_tuft(name, height, seed, blades=8, spread=0.10, lean=0.38, ramp=GRASS_BLADE, snow=0.0, width=1.0):
    """A tuft of thin solid blades (1 triangle each, no alpha, no texture): root dark -> tip light in
    vertex colours, wind weight rising to the tip. Cheaper for a fill-bound GPU than alpha cards."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    pos, nrm, uv, idx, col, wind = [], [], [], [], [], []
    for k in range(blades):
        a = rng.uniform(0, 2 * math.pi)
        r = spread * math.sqrt(rng.uniform(0, 1))
        bx, bz = math.cos(a) * r, math.sin(a) * r
        h = height * rng.uniform(0.72, 1.08)
        face = a + rng.uniform(-0.7, 0.7)
        side = np.array([-math.sin(face), 0, math.cos(face)])
        out = np.array([math.cos(face), 0, math.sin(face)])
        hw = max(h * rng.uniform(0.016, 0.026) * width, 0.005)
        tip = np.array([bx, h, bz]) + out * (h * lean * rng.uniform(0.5, 1.1))
        base_i = len(pos)
        pos += [np.array([bx, 0, bz]) - side * hw, np.array([bx, 0, bz]) + side * hw, tip]
        nrm += [np.array([out[0] * 0.18, 1.0, out[2] * 0.18])] * 3
        uv += [(0.0, 0.0)] * 3
        idx += [base_i, base_i + 1, base_i + 2]
        b = rng.uniform(0.86, 1.12)
        cr = _ramp(np.array([0.28]), ramp)[0] * b
        ct = _ramp(np.array([0.98]), ramp)[0] * b
        if snow > 0:
            ct = ct * (1 - snow) + np.array([0.94, 0.96, 1.0]) * snow
        col += [cr, cr, ct]
        wind += [0.0, 0.0, 1.0]
    m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), "flat", color=np.array(col),
          wind=np.array(wind))
    return m


def grass_clump(name, rect, height, seed, planes=3, segs=1, layer="anime_grass"):
    """Crossed tapered-blade cards. 6 tris for planes=3/segs=1, up to 24."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    u0, v0, u1, v1, aspect = rect
    w = height * aspect * 1.05
    for k in range(planes):
        a = k * math.pi / planes + rng.uniform(-0.2, 0.2)
        d = np.array([math.cos(a), 0, math.sin(a)])
        side = np.cross(d, [0, 1, 0])
        lean = side * rng.uniform(-0.12, 0.12)
        pos, nrm, uv, wind, col = [], [], [], [], []
        for i in range(segs + 1):
            t = i / segs
            for s in (-0.5, 0.5):
                p = d * (w * s * (1 + 0.15 * t)) + np.array([0, height * t - 0.03, 0]) + lean * height * t * t
                pos.append(p)
                # normals mostly up (the clump shades like the ground it grows from), a little outward
                nrm.append(np.array([d[0] * s * 0.5, 1.0, d[2] * s * 0.5]) + side * 0.0)
                uv.append((u0 + (u1 - u0) * (s + 0.5), v1 + (v0 - v1) * t))
                wind.append(t)
                col.append([0.82 + 0.18 * t] * 3)
        idx = []
        for i in range(segs):
            q = i * 2
            idx += [q, q + 1, q + 3, q, q + 3, q + 2]
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), layer, color=np.array(col),
              wind=np.array(wind))
    return m


def fern(name, rects, seed, size=0.9, fronds=7, layer="anime_fern"):
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    for k in range(fronds):
        a = k / fronds * 2 * math.pi + rng.uniform(-0.3, 0.3)
        out = np.array([math.cos(a), 0, math.sin(a)])
        u0, v0, u1, v1, aspect = rects[k % len(rects)]
        L = size * rng.uniform(0.8, 1.1)
        W = L * aspect * 0.95
        segs = 3
        pos, nrm, uv, wind, col = [], [], [], [], []
        rise = rng.uniform(0.75, 1.1)
        side = np.cross(out, [0, 1, 0])
        roll = rng.uniform(-0.25, 0.25)
        for i in range(segs + 1):
            t = i / segs
            p = out * (L * 0.85 * t) + np.array([0, L * rise * math.sin(t * math.pi * 0.62) * 0.7, 0])
            for s in (-0.5, 0.5):
                q = p + (side * math.cos(roll) + np.array([0, math.sin(roll), 0])) * (W * s)
                pos.append(q)
                nrm.append(np.array([out[0] * 0.45, 1.0, out[2] * 0.45]))
                uv.append((u0 + (u1 - u0) * (s + 0.5), v1 + (v0 - v1) * t))
                wind.append(0.05 + t * 0.8)
                col.append([0.85 + 0.15 * t] * 3)
        idx = []
        for i in range(segs):
            q = i * 2
            idx += [q, q + 2, q + 1, q + 1, q + 2, q + 3]
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), layer, color=np.array(col),
              wind=np.array(wind))
    return m


# ================================================================ entry point

def build_vegetation():
    """-> (meshes, {layer name: Layer}) with the names the biome scatter rules expect."""
    layers = build_layers()
    meshes = []
    for i, h in enumerate((10.5, 12.5, 14.0, 9.0)):
        meshes.append(conifer(f"pine_{i}", 100 + i, height=h))
    for i, h in enumerate((11.0, 14.0)):
        meshes.append(conifer(f"pine_far_{i}", 200 + i, height=h, lod=1))
    for i, h in enumerate((8.5, 11.0)):
        meshes.append(conifer(f"fir_{i}", 300 + i, height=h, fir=True))
    for i, (h, n) in enumerate(((7.0, 6), (8.5, 6), (6.0, 5))):
        meshes.append(oak(f"oak_{i}", 400 + i, height=h, nclumps=n))
    for i, h in enumerate((6.5, 8.0, 5.0)):
        meshes.append(deadtree(f"deadtree_{i}", 500 + i, height=h))
    for i, (r, n) in enumerate(((0.9, 2), (0.7, 1), (1.1, 3))):
        meshes.append(bush(f"bush_{i}", 600 + i, radius=r, nclumps=n))
    # snowy mountains: the same conifers carrying snow
    for i, h in enumerate((10.5, 12.5, 14.0, 9.0)):
        meshes.append(conifer(f"snowpine_{i}", 150 + i, height=h, needles="anime_pine_snow"))
    for i, h in enumerate((11.0, 14.0)):
        meshes.append(conifer(f"snowpine_far_{i}", 250 + i, height=h, lod=1, needles="anime_pine_snow"))
    # redwoods: very tall, thick red trunks, a narrow crown high up
    for i, h in enumerate((30.0, 36.0, 26.0)):
        meshes.append(conifer(f"redwood_{i}", 900 + i, height=h, bark="bark_redwood", trunk_k=0.032,
                              crown_frac=0.5, rmax_k=0.12, tiers=9, flare=1.8))
    for i, h in enumerate((32.0, 38.0)):
        meshes.append(conifer(f"redwood_far_{i}", 950 + i, height=h, lod=1, bark="bark_redwood", trunk_k=0.032,
                              crown_frac=0.5, rmax_k=0.12, flare=1.8))
    # desert: saguaros and dry scrub
    for i, h in enumerate((3.8, 4.6, 2.6)):
        meshes.append(cactus_plant(f"cactus_{i}", 1000 + i, height=h))
    for i, h in enumerate((1.4, 1.8, 1.1)):
        meshes.append(deadtree(f"scrub_{i}", 1100 + i, height=h, bark="bark_oak"))
    # ground cover: solid thin-blade tufts (1 triangle per blade, no alpha). Thin and cheap per pixel;
    # the per-biome scatter rules set the density and the height by scale.
    grass_cfg = [(0.62, 13, 0.11), (0.70, 12, 0.13), (0.55, 14, 0.10), (0.78, 11, 0.12), (0.66, 12, 0.14)]
    for i, (h, n, sp) in enumerate(grass_cfg):
        meshes.append(blade_tuft(f"grass_{i}", h, 700 + i, blades=n, spread=sp, width=1.2))
    for i, h in enumerate((0.5, 0.6, 0.42)):
        meshes.append(blade_tuft(f"snowgrass_{i}", h, 750 + i, blades=10, spread=0.09, snow=0.65))
    for i in range(2):
        meshes.append(fern(f"fern_{i}", FERN_RECTS, 800 + i, size=0.85 + 0.2 * i))
    return meshes, layers


# ================================================================ preview (toon renderer)

PREVIEW_DIR = "/tmp/claude-0/ashfall_wf/vegetation"

_VS = """#version 330
uniform mat4 uVP; uniform vec3 uOff; uniform float uOutline; uniform vec3 uCam; uniform float uTime;
in vec3 aPos; in vec4 aNrm; in vec4 aCol; in vec2 aUV; in vec4 aPrm;
out vec3 vN; out vec3 vW; out vec4 vCol; out vec3 vUVL; out vec3 vPrm;
void main(){
  vec3 p = aPos + uOff;
  float dist = length(uCam - p);
  if (aNrm.w > 0.0) {
    // leaf dabs, as in the engine's kLitVS: all four corners sit at the dab's centre; billboard
    // cylindrically toward the camera, spin by a hash of the centre, offset by the half-size
    vec3 toCam = uCam - p;
    vec3 ref = abs(normalize(toCam).y) < 0.95 ? vec3(0,1,0) : vec3(1,0,0);
    vec3 bR = normalize(cross(ref, toCam));
    vec3 bU = normalize(cross(toCam, bR));
    float hsh = fract(sin(dot(p.xz + p.y, vec2(12.9898, 78.233))) * 43758.5453);
    float ba = hsh * 6.2832, cs = cos(ba), sn = sin(ba);
    vec2 c = aUV * 2.0 - 1.0;
    c = vec2(c.x * cs - c.y * sn, c.x * sn + c.y * cs);
    p += (bR * c.x + bU * c.y) * (aNrm.w * 0.508);
  } else {
    // ink outline growth, as in the engine: aNrm.w is the outline width (0 = none). MegaKit bark
    // carries 1.0 and the procedural trunks 0 (build_assets sets it to 127 for BARK layers).
    p += aNrm.xyz * uOutline * dist * (aNrm.w > 0.0 ? aNrm.w : 1.0);
  }
  vN = aNrm.xyz; vW = p; vCol = aCol; vUVL = vec3(aUV, floor(aPrm.x * 255.0 + 0.5));
  vPrm = vec3(aPrm.y, aPrm.z, aPrm.w);
  gl_Position = uVP * vec4(p, 1.0);
}"""

_FS = """#version 330
uniform sampler2DArray uTex; uniform sampler2DArray uNrm;
uniform vec3 uCam; uniform vec3 uSunDir; uniform vec3 uSunCol; uniform vec3 uHemiSky; uniform vec3 uHemiGround;
uniform int uMode; uniform vec3 uFog; uniform float uFogDensity; uniform float uExposure;
in vec3 vN; in vec3 vW; in vec4 vCol; in vec3 vUVL; in vec3 vPrm; out vec4 o;
vec3 aces(vec3 color){
  const mat3 inMat = mat3(0.59719,0.07600,0.02840, 0.35458,0.90834,0.13383, 0.04823,0.01566,0.83777);
  const mat3 outMat = mat3(1.60475,-0.10208,-0.00327, -0.53108,1.10813,-0.07276, -0.07367,-0.00605,1.07602);
  vec3 v = inMat * (color * (uExposure / 0.6));
  vec3 a = v * (v + 0.0245786) - 0.000090537;
  vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
  return clamp(outMat * (a / b), 0.0, 1.0);
}
vec3 perturb(vec3 N, vec2 nxy, vec2 uv){
  vec3 dp1 = dFdx(vW), dp2 = dFdy(vW); vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
  vec3 dp2perp = cross(dp2, N), dp1perp = cross(N, dp1);
  vec3 T = dp2perp * duv1.x + dp1perp * duv2.x; vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
  if (dot(T, T) < 1e-24 || dot(B, B) < 1e-24 || dot(nxy, nxy) == 0.0) return N;
  float nz = sqrt(max(1.0 - dot(nxy, nxy), 0.0));
  return normalize(normalize(T) * nxy.x + normalize(B) * nxy.y + N * nz);
}
void main(){
  vec4 tex = texture(uTex, vUVL);
  if (uMode == 2 && tex.a < 0.5) discard;
  vec3 V = normalize(uCam - vW); vec3 N = normalize(vN);
  float foliage = vPrm.z;
  if (!gl_FrontFacing && foliage == 0.0) N = -N;
  vec3 albedo = pow(tex.rgb, vec3(2.2)) * pow(vCol.rgb, vec3(2.2));
  vec2 nxy = texture(uNrm, vUVL).rg * 2.0 - 1.0;
  if (dot(nxy, nxy) < 0.0004) nxy = vec2(0.0);
  N = perturb(N, nxy, vUVL.xy);
  vec3 col;
  if (uMode == 6) {
    col = albedo * mix(uHemiGround, uHemiSky, 0.5) * 0.12 + vec3(0.004, 0.002, 0.003);
  } else {
    vec3 Ld = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5);
    float ndl = dot(N, uSunDir);
    float wrap = foliage > 0.0 ? 0.45 : 0.0;
    float cel = smoothstep(-0.02 - wrap, 0.07 - wrap, ndl) * (0.45 + 0.3 * clamp(ndl, 0.0, 1.0));
    Ld *= vec3(0.92, 0.86, 1.04);
    Ld += uSunCol * cel;
    if (foliage > 0.0) { float back = pow(max(dot(-V, uSunDir), 0.0), 4.0); Ld += uSunCol * back * 0.9 * min(foliage * 2.0, 1.0); }
    col = albedo * Ld * (1.0 / 3.14159265);
    float rim = pow(1.0 - max(dot(N, V), 0.0), 4.0) * smoothstep(-0.4, 0.3, dot(N, uSunDir));
    col += uSunCol * albedo * rim * 0.35;
  }
  float fd = uFogDensity * length(uCam - vW);
  col = mix(col, uFog, 1.0 - exp(-fd * fd));
  vec3 c = aces(col);
  o = vec4(sqrt(c), 1.0);
}"""

_BGVS = """#version 330
in vec2 p; out vec2 v; void main(){ v = p * 0.5 + 0.5; gl_Position = vec4(p, 0.9999, 1); }"""
_BGFS = """#version 330
in vec2 v; out vec4 o; uniform vec3 uTop; uniform vec3 uBot;
void main(){ o = vec4(mix(uBot, uTop, smoothstep(0.25, 1.0, v.y)), 1); }"""


class _Preview:
    def __init__(self, layers):
        import moderngl
        self.mgl = moderngl
        self.ctx = moderngl.create_standalone_context(backend="egl")
        self.prog = self.ctx.program(vertex_shader=_VS, fragment_shader=_FS)
        self.bg = self.ctx.program(vertex_shader=_BGVS, fragment_shader=_BGFS)
        self.bgvao = self.ctx.vertex_array(self.bg, [(self.ctx.buffer(np.array([-1, -1, 3, -1, -1, 3], "f4").tobytes()),
                                                      "2f", "p")])
        from common import resize
        for k, l in list(layers.items()):
            if l.albedo.shape[0] != S:
                n_ = None if l.normal is None else resize(l.normal * 0.5 + 0.5, S, S) * 2 - 1
                layers[k] = Layer(l.name, resize(l.albedo, S, S), resize(l.alpha, S, S), n_, l.cutout)
        self.names = list(layers)
        self.cutout = [layers[n].cutout for n in self.names]
        n = len(layers)
        chains = [layers[k].mips() for k in self.names]
        levels = len(chains[0])
        self.tex = self.ctx.texture_array((S, S, n), 4, dtype="f1")
        self.nrm = self.ctx.texture_array((S, S, n), 2, dtype="f1")
        self.tex.build_mipmaps()
        self.nrm.build_mipmaps()
        # moderngl can't upload a chosen mip level of an array texture: call GL directly so the
        # preview uses the same coverage-preserving cutout mips as the engine
        import ctypes
        try:
            gl = ctypes.CDLL("libOpenGL.so.0")
        except OSError:
            gl = ctypes.CDLL("libGL.so.1")
        gl.glPixelStorei(0x0CF5, 1)
        for t, comps in ((self.tex, 4), (self.nrm, 2)):
            t.use(0)
            for lv in range(levels):
                if comps == 4:
                    arr = np.stack([np.concatenate([c[lv][0], c[lv][1][..., None]], -1) for c in chains])
                    arr = (arr * 255 + 0.5).clip(0, 255).astype(np.uint8)
                else:
                    arr = np.stack([c[lv][2] if c[lv][2] is not None else np.zeros(c[lv][1].shape + (2,))
                                    for c in chains])
                    arr = ((arr * 0.5 + 0.5) * 255 + 0.5).clip(0, 255).astype(np.uint8)
                arr = np.ascontiguousarray(arr)
                h, w = arr.shape[1:3]
                gl.glTexSubImage3D(0x8C1A, lv, 0, 0, 0, w, h, n, 0x1908 if comps == 4 else 0x8227, 0x1401,
                                   arr.ctypes.data_as(ctypes.c_void_p))
        for t in (self.tex, self.nrm):
            t.filter = (moderngl.LINEAR_MIPMAP_LINEAR, moderngl.LINEAR)
            t.repeat_x = t.repeat_y = True
            t.anisotropy = 4.0

    def _vao(self, mesh, char=False):
        v, idx = mesh.merged()
        remap = np.array([self.names.index(t) for t in mesh.layers], np.int64)
        lay = remap[v["layer"]]
        cut = np.array(self.cutout)[lay]
        out = []
        for want in (False, True):
            sel = cut == want
            tri = idx.reshape(-1, 3)
            tri = tri[sel[tri[:, 0]]]
            if not len(tri):
                continue
            data = np.zeros(len(v), [("p", "f4", 3), ("n", "f4", 4), ("c", "f4", 4), ("uv", "f4", 2), ("prm", "f4", 4)])
            data["p"] = v["p"]
            data["n"][:, :3] = v["n"][:, :3] / 127.0
            data["n"][:, 3] = v["n"][:, 3] / 127.0  # dab half-size (or 0: ink outline width)
            data["c"][:, :3] = v["c"][:, :3] / 255.0
            data["uv"] = v["uv"]
            data["prm"] = np.column_stack([lay / 255.0, v["rough"] / 255.0, v["emis"] / 255.0,
                                           (0 if char else 1) * v["wind"] / 255.0])
            vbo = self.ctx.buffer(data.tobytes())
            ibo = self.ctx.buffer(tri.astype("u4").tobytes())
            vao = self.ctx.vertex_array(self.prog, [(vbo, "3f 4f 4f 2f 4f", "aPos", "aNrm", "aCol", "aUV", "aPrm")], ibo)
            out.append((want, vao))
        return out

    def render(self, items, path, W, H, eye, tgt, fov=40, fog=0.0, biome="village"):
        mgl, ctx = self.mgl, self.ctx
        fbo = ctx.simple_framebuffer((W, H), samples=4)
        fbo.use()
        fbo.clear(0, 0, 0, 1)
        top, bot = ((0.20, 0.19, 0.33), (0.93, 0.62, 0.45)) if biome == "village" else ((0.25, 0.10, 0.09), (0.85, 0.36, 0.20))
        self.bg["uTop"].value, self.bg["uBot"].value = top, bot
        ctx.disable(mgl.DEPTH_TEST)
        self.bgvao.render()
        ctx.enable(mgl.DEPTH_TEST)
        eye, tgt = np.array(eye, float), np.array(tgt, float)
        VP = _persp(fov, W / H, 0.1, 400) @ _look_at(eye, tgt)
        pr = self.prog
        pr["uVP"].write(VP.T.astype("f4").tobytes())
        pr["uCam"].value = tuple(eye)
        az, el = math.radians(-35), math.radians(20 if biome == "village" else 14)
        pr["uSunDir"].value = (math.cos(az) * math.cos(el), math.sin(el), math.sin(az) * math.cos(el))
        if biome == "village":
            pr["uSunCol"].value = tuple(np.array([1.0, 0.6, 0.32]) * 3.2)
            pr["uHemiSky"].value = tuple(np.array([0.17, 0.17, 0.25]) * 1.25 * 1.5 * math.pi)
            pr["uHemiGround"].value = tuple(np.array([0.10, 0.08, 0.06]) * 0.55 * math.pi)
            pr["uFog"].value = (0.42, 0.33, 0.33)
        else:
            pr["uSunCol"].value = tuple(np.array([1.0, 0.42, 0.2]) * 2.4)
            pr["uHemiSky"].value = tuple(np.array([0.30, 0.14, 0.11]) * 1.4 * math.pi)
            pr["uHemiGround"].value = tuple(np.array([0.12, 0.06, 0.04]) * 0.55 * math.pi)
            pr["uFog"].value = (0.45, 0.2, 0.13)
        pr["uExposure"].value = 1.5
        pr["uFogDensity"].value = fog
        self.tex.use(0)
        self.nrm.use(1)
        pr["uTex"].value, pr["uNrm"].value = 0, 1
        draws = []
        for mesh, off, char in items:
            for cut, vao in self._vao(mesh, char):
                draws.append((cut, vao, off, char))
        ctx.disable(mgl.CULL_FACE)
        for cut, vao, off, char in draws:  # opaque first, then cutouts with alpha-to-coverage
            if cut:
                continue
            pr["uOff"].value = tuple(off)
            pr["uMode"].value, pr["uOutline"].value = 0, 0.0
            vao.render()
            if char is None:
                continue
            ctx.enable(mgl.CULL_FACE)
            ctx.cull_face = "front"
            pr["uMode"].value, pr["uOutline"].value = 6, (0.0011 if char else 0.0008)
            vao.render()
            ctx.disable(mgl.CULL_FACE)
            ctx.cull_face = "back"
        for cut, vao, off, char in draws:
            if not cut:
                continue
            pr["uOff"].value = tuple(off)
            pr["uMode"].value, pr["uOutline"].value = 2, 0.0
            vao.render()
        res = ctx.simple_framebuffer((W, H))
        ctx.copy_framebuffer(res, fbo)
        from PIL import Image
        img = Image.frombytes("RGB", (W, H), res.read(components=3)).transpose(Image.FLIP_TOP_BOTTOM)
        img.save(path)
        for _, vao, _, _ in draws:
            vao.release()
        fbo.release()
        res.release()
        return img


def _look_at(eye, tgt):
    f = tgt - eye
    f = f / np.linalg.norm(f)
    s = np.cross(f, [0, 1, 0])
    s /= np.linalg.norm(s)
    u = np.cross(s, f)
    M = np.eye(4)
    M[0, :3], M[1, :3], M[2, :3] = s, u, -f
    M[:3, 3] = -M[:3, :3] @ eye
    return M


def _persp(fov, aspect, n, f):
    t = 1 / math.tan(math.radians(fov) / 2)
    M = np.zeros((4, 4))
    M[0, 0], M[1, 1] = t / aspect, t
    M[2, 2], M[2, 3], M[3, 2] = (f + n) / (n - f), 2 * f * n / (n - f), -1
    return M


def _flat(name, rgb, size=8):
    from common import Layer as L_
    a = np.ones((S, S), np.float32)
    return L_(name, np.ones((S, S, 3), np.float32) * np.array(rgb, np.float32), a)


def _ground(name, layer, size, color):
    m = Mesh(name)
    s = size
    m.add(np.array([[-s, 0, -s], [s, 0, -s], [s, 0, s], [-s, 0, s]]), np.array([[0, 1, 0]] * 4),
          np.array([[0, 0], [1, 0], [1, 1], [0, 1]]), np.array([0, 2, 1, 0, 3, 2]), layer, color=color)
    return m


def _layer_sheet(layers, path):
    from PIL import Image
    tiles = []
    for l in layers.values():
        bgc = np.array([0.55, 0.5, 0.6], np.float32)
        a = l.alpha[..., None] if l.cutout else 1
        img = l.albedo * a + bgc * (1 - a)
        tiles.append((img * 255).astype(np.uint8))
    sheet = np.concatenate(tiles, 1)
    Image.fromarray(sheet).save(path)


def main():
    import time
    os.makedirs(PREVIEW_DIR, exist_ok=True)
    t0 = time.time()
    meshes, layers = build_vegetation()
    print(f"built in {time.time() - t0:.1f}s")
    for m in meshes:
        print(f"  {m.name}: {m.tris()} tris  layers={m.layers}")
    _layer_sheet(layers, os.path.join(PREVIEW_DIR, "preview_layers.png"))
    all_layers = dict(layers)
    for n, c in (("bark_pine", (0.36, 0.25, 0.19)), ("bark_oak", (0.40, 0.31, 0.23)),
                 ("bark_charred", (0.14, 0.12, 0.11)), ("ground", (0.36, 0.44, 0.20)),
                 ("ash", (0.20, 0.16, 0.15))):
        all_layers[n] = _flat(n, c)
    chars = []
    try:
        import anime
        gen = anime.Generator()
        for cname in ("pip", "rook"):
            mesh, cl, _ = gen.build(cname, anime.RECIPES[cname])
            all_layers.update(cl)
            chars.append(mesh)
    except Exception as e:  # characters are only for scale/style reference
        print("no characters:", e)
    pv = _Preview(all_layers)
    by = {m.name: m for m in meshes}
    ground = _ground("g", "ground", 200, (1, 1, 1))
    ash = _ground("a", "ash", 200, (1, 1, 1))
    G = None  # 'char' flag None = no ink outline (terrain)

    # lineup: one of each, from eye height
    row = ["pine_0", "fir_0", "oak_0", "pine_far_0", "deadtree_0"]
    items = [(ground, (0, 0, 0), G)]
    xs = np.linspace(-16, 16, len(row))
    for x, n in zip(xs, row):
        items.append((by[n], (x, 0, -6), False))
    small = ["bush_0", "bush_2", "fern_0", "fern_1", "grass_0", "grass_1", "grass_2", "grass_3", "grass_4"]
    for i, n in enumerate(small):
        items.append((by[n], (-6.5 + i * 1.5, 0, 3.0), False))
    for i, c in enumerate(chars):
        items.append((c, (5.5 + i * 0.9, 0, 3.0), True))
    pv.render(items, os.path.join(PREVIEW_DIR, "preview.png"), 1600, 900, (0, 1.65, 18), (0, 4.0, -2), fov=60, fog=0.006)
    # closer view: oak + pine + ground cover around the characters
    items = [(ground, (0, 0, 0), G), (by["pine_1"], (-5, 0, -4), False), (by["oak_1"], (4.5, 0, -3), False),
             (by["bush_1"], (1.6, 0, 0.2), False), (by["fern_0"], (-1.6, 0, 0.8), False)]
    rng = np.random.default_rng(3)
    for k in range(120):
        x, z = rng.uniform(-6, 6), rng.uniform(-3, 4.5)
        if abs(x) < 0.6 and abs(z - 1.5) < 0.6:
            continue
        items.append((by[f"grass_{rng.integers(5)}"], (x, 0, z), False))
    for i, c in enumerate(chars):
        items.append((c, (-0.35 + i * 0.8, 0, 1.5), True))
    pv.render(items, os.path.join(PREVIEW_DIR, "preview_close.png"), 1600, 900, (0.3, 1.6, 7.5), (0, 2.6, -1), fov=55,
              fog=0.004)
    # forest from a distance: a belt of pines/firs and far pines
    items = [(ground, (0, 0, 0), G)]
    rng = np.random.default_rng(5)
    for k in range(70):
        x, z = rng.uniform(-60, 60), rng.uniform(-70, -15)
        n = ["pine_0", "pine_1", "pine_2", "pine_3", "fir_0", "fir_1"][rng.integers(6)] if z > -40 else f"pine_far_{rng.integers(2)}"
        items.append((by[n], (x, 0, z), False))
    for k in range(6):
        items.append((by[f"oak_{k % 3}"], (rng.uniform(-25, 25), 0, rng.uniform(-14, -6)), False))
    pv.render(items, os.path.join(PREVIEW_DIR, "preview_forest.png"), 1600, 900, (0, 1.7, 12), (0, 5, -30), fov=60,
              fog=0.011)
    # wastes: dead trees on ash
    items = [(ash, (0, 0, 0), G)]
    for k, (x, z) in enumerate(((-6, -4), (3, -8), (9, -2), (-12, -14), (14, -18), (-2, -24))):
        items.append((by[f"deadtree_{k % 3}"], (x, 0, z), False))
    for i, c in enumerate(chars[1:]):
        items.append((c, (0.5, 0, 3.0), True))
    pv.render(items, os.path.join(PREVIEW_DIR, "preview_wastes.png"), 1600, 900, (0, 1.65, 9), (0, 3.0, -6), fov=60,
              fog=0.012, biome="wastes")
    print("wrote previews to", PREVIEW_DIR, f"({time.time() - t0:.1f}s)")


if __name__ == "__main__":
    main()

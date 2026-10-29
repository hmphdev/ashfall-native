"""Vegetation for the extra biomes, plus cheap far (distant-chunk) variants of every big tree family.

    build_biome_vegetation() -> (meshes, {layer name: Layer})

Cutout card layers painted here (512 px, same painted-cluster language as stylized_vegetation.py):
  anime_cherry_clump  the leaf-clump card in pink blossom colours (cores skinned from its solid centre)
  anime_willow        a hanging curtain of leaf-lined whips (attached along the top edge, v 0 = top)
  anime_tropic        top half: one palm frond (2:1, base at u=0 tip at u=1, rachis at v=0.25);
                      bottom-left: monstera leaf (base at the bottom); bottom-right: taro / elephant-ear leaf
  anime_reed          0..0.36 cattail clump, 0.36..0.72 plain reeds (both full height, base at the bottom);
                      right column: lily pad, lotus on a pad, short sprouts
  anime_grass_tall    three tall seed-headed grass clumps (full height each), neutral straw/green so the
                      scatter tint turns it golden (savanna) or sage (dunes)
Mesh families (see build_biome_vegetation for counts): willow_ acacia_ palm_ cherry_ jungle_ (+ _far_ of
each), oak_far_ fir_far_ deadtree_far_ cactus_far_, reed_ lily_ tallgrass_ beachgrass_ monstera_ giantfern_
sage_ hoodoo_.
"""
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from common import Mesh  # noqa: E402
from stylized_vegetation import (  # noqa: E402
    FERN, GRASS_DRY, FERN_RECTS, P, _Paint, _blade, _ellipse, _fib_dirs, _grid_card, _limb, _ramp, _tuft, _unit,
    cactus_plant, conifer, deadtree, fern, oak, paint_leaf)
from vegetation import tube  # noqa: E402

CHERRY = [(0.0, (0.40, 0.17, 0.27)), (0.3, (0.68, 0.35, 0.46)), (0.6, (0.92, 0.58, 0.68)),
          (0.85, (0.98, 0.76, 0.83)), (1.0, (1.0, 0.91, 0.93))]
WILLOW = [(0.0, (0.06, 0.13, 0.07)), (0.3, (0.14, 0.26, 0.10)), (0.6, (0.32, 0.46, 0.16)),
          (0.85, (0.52, 0.62, 0.24)), (1.0, (0.70, 0.74, 0.36))]
PALM = [(0.0, (0.05, 0.13, 0.07)), (0.3, (0.11, 0.26, 0.10)), (0.6, (0.24, 0.43, 0.14)),
        (0.85, (0.42, 0.58, 0.20)), (1.0, (0.62, 0.72, 0.32))]
TROPIC = [(0.0, (0.04, 0.11, 0.07)), (0.3, (0.07, 0.20, 0.10)), (0.6, (0.13, 0.32, 0.13)),
          (0.85, (0.24, 0.45, 0.17)), (1.0, (0.38, 0.56, 0.24))]
REED = [(0.0, (0.10, 0.17, 0.07)), (0.35, (0.24, 0.35, 0.12)), (0.7, (0.45, 0.55, 0.22)), (1.0, (0.66, 0.70, 0.34))]
CATTAIL = [(0.0, (0.20, 0.10, 0.05)), (0.5, (0.36, 0.20, 0.10)), (1.0, (0.52, 0.32, 0.16))]
TALL = [(0.0, (0.20, 0.21, 0.10)), (0.4, (0.44, 0.44, 0.20)), (0.75, (0.70, 0.67, 0.35)), (1.0, (0.88, 0.84, 0.55))]
PAD = [(0.0, (0.07, 0.20, 0.10)), (0.5, (0.16, 0.38, 0.16)), (1.0, (0.36, 0.58, 0.26))]
LOTUS = [(0.0, (0.66, 0.34, 0.46)), (0.5, (0.94, 0.66, 0.76)), (1.0, (1.0, 0.92, 0.94))]


# ================================================================ painted layers

def paint_cherry():
    def blossoms(pt, rng):
        cx, cy = 0.5 * P, 0.52 * P
        for _ in range(60):  # open 5-petal flowers on the lit upper half
            a, r = rng.uniform(-3.0, -0.1), rng.uniform(0.08, 0.40) * P
            fx, fy = cx + math.cos(a) * r, cy + math.sin(a) * r * 0.9
            R = P * rng.uniform(0.016, 0.024)
            for k in range(5):
                t = k / 5 * 2 * math.pi + rng.uniform(0, 0.4)
                fn, bb = _ellipse(fx + math.cos(t) * R * 0.7, fy + math.sin(t) * R * 0.7, R * 0.62, R * 0.46, t)
                pt.shape(fn, bb, lambda lu, lv: 0.78 + 0.2 * lu, CHERRY, height=0.3, hbase=0.7, edge=0.1, outer=0.1,
                         edge_px=2.5)
            fn, bb = _ellipse(fx, fy, R * 0.3, R * 0.3)
            pt.shape(fn, bb, lambda lu, lv: 0.1 + 0.2 * lu, [(0, (0.62, 0.30, 0.22)), (1, (0.92, 0.66, 0.3))],
                     height=0.2, hbase=0.7, edge=0, outer=0)
    return paint_leaf("anime_cherry_clump", CHERRY, blossoms)


def paint_willow():
    rng = np.random.default_rng(71)
    pt = _Paint(P, P)
    # attachment band: a solid scalloped mass along the top so strands never leave gaps at the branch
    top_h = 0.10 * P

    def band(X, Y):
        return Y - top_h, np.clip(Y / top_h, 0, 1), np.zeros_like(X)
    pt.shape(band, (0, -4, P, top_h + 4), lambda lu, lv: 0.36 + 0.12 * lu, WILLOW, height=0.3, edge=0, outer=0,
             wrapx=False)
    rows = ((30, 0.22, 0.62, 0.36), (28, 0.20, 0.84, 0.52), (26, 0.18, 1.0, 0.68))
    for ri, (n, y0, lenk, val0) in enumerate(rows):
        for i in range(n):
            x = (i + rng.uniform(0.0, 1.0)) / n * P
            L = P * lenk * rng.uniform(0.62, 1.0) * (0.9 if ri == 0 else 1.0)
            ang = math.pi / 2 + rng.normal(0, 0.05)
            fn, bb = _tuft(x, y0 * P * 0.4, ang, L, P * rng.uniform(0.048, 0.07), serr=0.45, nserr=int(rng.integers(8, 13)),
                           bend=rng.uniform(-0.05, 0.05), round_base=0.12)

            def shade(lu, lv, val0=val0):
                return val0 + 0.34 * lu - 0.05 * abs(1)

            pt.shape(fn, bb, shade, WILLOW, height=0.6, edge=0.2, outer=0.08, edge_px=5, wrapx=True)
    pt.a[int(0.998 * P):] = 0
    return pt.layer("anime_willow", normal_strength=0.3, blur=2.5)


def _mask_shape(maskfn, shade, ramp, edge_px=4):
    """_Paint.shape callable from an analytic mask (<0 inside) with an exact EDT distance."""
    from scipy import ndimage

    def fn(X, Y):
        m = maskfn(X, Y)
        ins = m < 0
        d = np.where(ins, -ndimage.distance_transform_edt(ins) + 0.5,
                     ndimage.distance_transform_edt(~ins) - 0.5).astype(np.float32)
        return d, 0.5 + 0.5 * (Y - Y.min()) / max(Y.max() - Y.min(), 1), np.clip(X * 0, -1, 1)
    return fn


def paint_tropic():
    rng = np.random.default_rng(81)
    pt = _Paint(P, P)
    # ---- palm frond: top half, rachis along y = 0.25P from the left edge
    cy = 0.25 * P

    def env(t):
        return 0.235 * P * np.clip(np.sin(np.pi * np.clip(t, 0, 1) ** 0.62), 0, 1) ** 0.7 + 0.02 * P
    leaflets = []
    for side in (-1, 1):
        for i in range(34):
            t = 0.05 + 0.92 * i / 34 + rng.uniform(-0.005, 0.005)
            x = 0.01 * P + t * 0.97 * P
            ang = side * math.radians(rng.uniform(36, 50) - 12 * t) + (0 if side > 0 else 0)
            Lk = env(t) / max(math.sin(abs(ang)), 0.4) * rng.uniform(0.92, 1.05)
            leaflets.append((rng.uniform(), side, x, ang, min(Lk, 0.38 * P), t))
    leaflets.sort(key=lambda l: l[0])
    for dep, side, x, ang, Lk, t in leaflets:
        fn, bb = _tuft(x, cy, ang, Lk, Lk * 0.085 + 3, serr=0.1, nserr=3, bend=0.1 * side * 0, round_base=0.3)
        v0 = 0.30 + 0.28 * dep

        def shade(lu, lv, v0=v0, t=t):
            return v0 + 0.30 * lu + 0.10 * t - 0.05 * abs(0)
        pt.shape(fn, bb, shade, PALM, height=0.5, edge=0.18, outer=0.06, edge_px=5)
    fn, bb = _tuft(0.0, cy, 0.0, 0.98 * P, 0.03 * P, round_base=0.02)
    pt.shape(fn, bb, lambda lu, lv: 0.62 + 0.25 * lu, PALM, height=0.8, edge=0.0, outer=0.0)
    pt.a[int(0.5 * P):] = 0  # nothing from the frond leaks into the lower half
    pt.rgb[int(0.5 * P):] = 0
    pt.h[int(0.5 * P):] = 0

    # ---- monstera (bottom-left quadrant): petiole at the bottom, heart blade with slits and holes
    x0, y0, x1, y1 = 0.0, 0.5 * P, 0.5 * P, P
    cx, by = (x0 + x1) / 2, y1 - 0.01 * P
    R = 0.43 * (x1 - x0)

    def monstera(X, Y):
        u = (X - cx) / R
        w = (by - Y) / R          # 0 at the base, up
        s = w - 0.58
        hw = 0.98 * np.abs(np.sin(np.pi * np.clip(s / 1.25, 0, 1) ** 0.75)) ** 0.8
        inside = (s > 0) & (np.abs(u) < hw)
        inside &= ~((np.abs(u) < 0.16 * (1 - np.clip(s / 0.22, 0, 1))) & (s < 0.22))
        for k in range(4):
            sk = 0.34 + 0.2 * k
            for sg in (-1, 1):
                ax, ay = sg * 1.3, sk + 0.2
                bx_, by_ = sg * 0.30, sk
                dx, dy = ax - bx_, ay - by_
                tt = np.clip(((u - bx_) * dx + (s - by_) * dy) / (dx * dx + dy * dy), 0, 1)
                dist = np.hypot(u - (bx_ + tt * dx), s - (by_ + tt * dy))
                inside &= dist > 0.022 * (0.6 + tt)
        return np.where(inside, -1.0, 1.0)
    fn = _mask_shape(monstera, None, None)
    pt.shape(fn, (x0, y0, x1, y1), lambda lu, lv: 0.42 + 0.4 * lu, TROPIC, height=0.8, edge=0.2, outer=0.08, edge_px=5)
    # midrib + petiole stalk
    fn, bb = _tuft(cx, by, -math.pi / 2, 0.92 * (y1 - y0) * 0.95, 0.034 * (x1 - x0), round_base=0.02)
    pt.shape(fn, bb, lambda lu, lv: 0.72 + 0.2 * lu, TROPIC, height=0.8, edge=0.0, outer=0.0)

    # ---- taro / elephant ear (bottom-right quadrant): rounded heart, drooping tip, bright veins
    x0, x1 = 0.5 * P, P
    cx = (x0 + x1) / 2

    def taro(X, Y):
        u = (X - cx) / R
        s = (by - Y) / R - 0.62
        hw = 0.95 * np.abs(np.sin(np.pi * np.clip(s / 1.15, 0, 1) ** 0.75)) ** 0.85
        inside = (s > 0) & (np.abs(u) < hw)
        inside &= ~((np.abs(u) < 0.16 * (1 - np.clip(s / 0.2, 0, 1))) & (s < 0.2))
        return np.where(inside, -1.0, 1.0)
    fn = _mask_shape(taro, None, None)
    pt.shape(fn, (x0, y0, x1, y1), lambda lu, lv: 0.36 + 0.42 * lu, TROPIC, height=0.8, edge=0.2, outer=0.08, edge_px=5)
    for k in range(6):
        for sg in (-1, 1):
            sy = by - (0.62 + 0.14 + 0.15 * k) * R
            fn, bb = _tuft(cx, sy + 0.05 * R, -math.pi / 2 + sg * math.radians(62 - 5 * k), 0.62 * R * (1 - 0.08 * k),
                           0.016 * R * 6, round_base=0.02)
            pt.shape(fn, bb, lambda lu, lv: 0.62 + 0.3 * lu, TROPIC, height=0.5, edge=0, outer=0)
    fn, bb = _tuft(cx, by, -math.pi / 2, 1.35 * R + 0.62 * R * 0.0, 0.034 * R * 3, round_base=0.02)
    pt.shape(fn, bb, lambda lu, lv: 0.72 + 0.2 * lu, TROPIC, height=0.8, edge=0.0, outer=0.0)
    return pt.layer("anime_tropic", normal_strength=0.3, blur=2.0)


def paint_reed():
    rng = np.random.default_rng(91)
    pt = _Paint(P, P)

    def clump(u0, u1, n, hmin, hmax, wmin, wmax, heads=0, plume=0):
        x0, x1 = u0 * P, u1 * P
        top, base = 0.015 * P, 0.995 * P
        H, cw = base - top, x1 - x0
        blades = []
        for i in range(n):
            f = rng.uniform(-1, 1)
            bx = x0 + cw * (0.5 + 0.42 * f * abs(f) ** 0.3)
            h = H * rng.uniform(hmin, hmax) * (1 - 0.25 * abs(f))
            blades.append((rng.uniform(), bx, h, cw * rng.uniform(wmin, wmax), 0.22 * f * rng.uniform(0.6, 1.2),
                           rng.normal(0, 0.05)))
        blades.sort(key=lambda b: b[0])
        for dep, bx, h, w, ln, curl in blades:
            fn, bb = _blade(bx, base, h, w, ln, curl)
            v0 = 0.12 + 0.2 * dep
            pt.shape(fn, bb, lambda lu, lv, v0=v0: v0 + 0.62 * lu ** 0.85 - 0.04 * lv, REED, height=0.5, edge=0.14,
                     outer=0.0, edge_px=3, bands=5)
        for k in range(heads):  # cattail: a thin stem to a brown sausage head with a pale spike
            b = blades[rng.integers(len(blades))]
            hx = b[1] + b[2] * b[4] * 0.85
            hy = base - b[2] * rng.uniform(0.62, 0.8)
            fn, bb = _blade(hx - b[2] * b[4] * 0.0, base, base - hy, cw * 0.025, b[4] * 0.9 * (b[2] / max(base - hy, 1)) * 0.85, 0)
            pt.shape(fn, bb, lambda lu, lv: 0.35 + 0.3 * lu, REED, height=0.4, edge=0, outer=0, bands=3)
            fn, bb = _ellipse(hx, hy - cw * 0.12, cw * 0.065, cw * 0.17)
            pt.shape(fn, bb, lambda lu, lv: 0.25 + 0.55 * lu, CATTAIL, height=0.9, edge=0.2, outer=0.2, edge_px=4)
            fn, bb = _tuft(hx, hy - cw * 0.27, -math.pi / 2, cw * 0.18, cw * 0.025, round_base=0.1)
            pt.shape(fn, bb, lambda lu, lv: 0.5 + 0.3 * lu, REED, height=0.3, edge=0, outer=0)
    clump(0.0, 0.36, 16, 0.45, 0.98, 0.10, 0.16, heads=4)
    clump(0.36, 0.72, 20, 0.5, 0.98, 0.09, 0.14)
    clump(0.72, 1.0, 9, 0.12, 0.3, 0.14, 0.22)  # bottom of the right column: short sprouts (rect v 0.6..1)
    # clear the upper part of the right column and paint pads there
    X0 = int(0.72 * P)
    pt.rgb[: int(0.6 * P), X0:] = 0
    pt.a[: int(0.6 * P), X0:] = 0
    pt.h[: int(0.6 * P), X0:] = 0
    for k, (ty, lotus) in enumerate(((0.0, False), (0.3, True))):
        cx, cy, r = 0.86 * P, (ty + 0.14) * P, 0.125 * P
        notch = -math.pi / 2 + 0.4

        def pad(X, Y, cx=cx, cy=cy, r=r, notch=notch):
            dx, dy = X - cx, Y - cy
            d = np.hypot(dx, dy) - r
            a = np.arctan2(dy, dx) - notch
            a = (a + np.pi) % (2 * np.pi) - np.pi
            cut = np.abs(a) < 0.16
            d = np.where(cut & (np.hypot(dx, dy) > r * 0.05), np.maximum(d, -(np.abs(a) - 0.16) * np.hypot(dx, dy) * -1), d)
            return d, 0.5 + 0.5 * np.clip(np.hypot(dx, dy) / r, 0, 1), np.clip(dx / r, -1, 1)
        bb = (cx - r - 2, cy - r - 2, cx + r + 2, cy + r + 2)
        pt.shape(pad, bb, lambda lu, lv: 0.3 + 0.35 * (1 - lu) + 0.12 * abs(0), PAD, height=0.4, edge=0.18, outer=0.1,
                 edge_px=4)
        for j in range(7):
            a = j / 7 * 2 * math.pi + 0.3
            if abs(((a - notch + math.pi) % (2 * math.pi)) - math.pi) < 0.3:
                continue
            fn, bb2 = _tuft(cx, cy, a, r * 0.9, r * 0.06, round_base=0.05)
            pt.shape(fn, bb2, lambda lu, lv: 0.62, PAD, height=0.3, edge=0, outer=0, bands=3)
        if lotus:
            for j in range(8):
                a = j / 8 * 2 * math.pi
                fn, bb2 = _tuft(cx, cy, a - 1.57 * 0, r * 0.62, r * 0.34, round_base=0.45)
                pt.shape(fn, bb2, lambda lu, lv: 0.4 + 0.5 * lu, LOTUS, height=0.6, edge=0.15, outer=0.12, edge_px=3)
            fn, bb2 = _ellipse(cx, cy, r * 0.17, r * 0.17)
            pt.shape(fn, bb2, lambda lu, lv: 0.4 + 0.3 * lu, [(0, (0.70, 0.5, 0.1)), (1, (0.98, 0.84, 0.30))],
                     height=0.4, edge=0, outer=0)
    return pt.layer("anime_reed", normal_strength=0.25, blur=2.0)


def paint_grass_tall():
    rng = np.random.default_rng(101)
    pt = _Paint(P, P)
    for ci in range(3):
        x0, x1 = ci / 3 * P, (ci + 1) / 3 * P
        top, base = 0.012 * P, 0.995 * P
        H, cw = base - top, x1 - x0
        blades = []
        n = (20, 16, 22)[ci]
        for i in range(n):
            f = rng.uniform(-1, 1)
            bx = x0 + cw * (0.5 + 0.40 * f * abs(f) ** 0.3)
            h = H * rng.uniform(0.5, 0.98) * (1 - 0.3 * abs(f))
            blades.append((rng.uniform(), bx, h, cw * rng.uniform(0.07, 0.12), 0.32 * f * rng.uniform(0.6, 1.2) + (ci - 1) * 0.04,
                           rng.normal(0, 0.07)))
        blades.sort(key=lambda b: b[0])
        for dep, bx, h, w, ln, curl in blades:
            fn, bb = _blade(bx, base, h, w, ln, curl)
            v0 = 0.14 + 0.2 * dep
            pt.shape(fn, bb, lambda lu, lv, v0=v0: v0 + 0.62 * lu ** 0.85 - 0.04 * lv, TALL, height=0.5, edge=0.14,
                     outer=0.0, edge_px=3, bands=5)
        for k in range(5 + 3 * (ci == 1)):  # seed heads on the tallest blades
            b = blades[-1 - int(rng.integers(0, max(4, len(blades) // 2)))]
            fx = b[1] + b[2] * (b[4] + b[5])
            fy = base - b[2]
            fn, bb = _tuft(fx, fy + H * 0.1, -math.pi / 2 + (b[4] + b[5]) * 0.9, H * 0.16, cw * 0.07, serr=0.4, nserr=6,
                           round_base=0.4)
            pt.shape(fn, bb, lambda lu, lv: 0.6 + 0.35 * lu, TALL, height=0.5, edge=0.1, outer=0.1, edge_px=3)
    return pt.layer("anime_grass_tall", normal_strength=0.25, blur=2.0)


def build_layers():
    return {l.name: l for l in (paint_cherry(), paint_willow(), paint_tropic(), paint_reed(), paint_grass_tall())}


# ================================================================ rects
TROPIC_RECTS = {"frond": (0.0, 0.0, 1.0, 0.5), "monstera": (0.0, 0.5, 0.5, 1.0, 1.0), "taro": (0.5, 0.5, 1.0, 1.0, 1.0)}
REED_RECTS = [(0.0, 0.015, 0.36, 0.995, 0.36 / 0.98), (0.36, 0.015, 0.72, 0.995, 0.36 / 0.98)]
TALL_RECTS = [(i / 3, 0.012, (i + 1) / 3, 0.995, (1 / 3) / 0.983) for i in range(3)]


# ================================================================ shared mesh helpers

def _ico(m, c, rx, ry, rz, layer, normal_fn, wind_fn, color, uv_center=(0.5, 0.52), uv_r=0.16):
    t = (1 + 5 ** 0.5) / 2
    V = np.array([(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t), (0, 1, -t),
                  (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)], np.float64)
    V /= np.linalg.norm(V, axis=1, keepdims=True)
    F = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6),
         (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10),
         (8, 6, 7), (9, 8, 1)]
    Pp = c + V * np.array([rx, ry, rz])
    uv = np.column_stack([uv_center[0] + V[:, 0] * uv_r, uv_center[1] - V[:, 1] * uv_r * 0.9 + V[:, 2] * 0.02])
    m.add(Pp, np.array([normal_fn(p) for p in Pp]), uv, np.array(F).reshape(-1), layer, color=color,
          wind=np.clip([wind_fn(p) for p in Pp], 0, 1))


def _clump(m, rng, c, rx, ry, leaves, nfun, wind_fn, tint, ncard, hmul=1.0, lod=0, dirs=None):
    """One leaf mass: a flattened core ellipsoid skinned from the clump texture's solid centre, plus domed
    cards (ry/rx squashes the cards' height too: umbrella canopies, low shrubs)."""
    _ico(m, c, rx * 0.74, ry * 0.74, rx * 0.74, leaves, nfun, wind_fn, tint * 0.9)
    dirs = dirs if dirs is not None else _fib_dirs(ncard, rng)
    sq = ry / rx
    for d in dirs:
        if d[1] < -0.75:
            d = _unit(d + np.array([0, 0.9, 0]))
        up = np.array([0, 1.0, 0]) - d * d[1]
        if np.linalg.norm(up) < 0.2:
            up = np.cross(d, [1, 0, 0])
        up = _unit(up)
        rot = rng.uniform(-0.5, 0.5)
        right = _unit(np.cross(up, d))
        right, up = right * math.cos(rot) + up * math.sin(rot), -right * math.sin(rot) + up * math.cos(rot)
        size = rx * rng.uniform(1.45, 1.65)
        sz_up = size * (sq ** 0.6 if abs(rot) < 0.8 else 1.0) * hmul
        ctr = c + d * np.array([rx, ry, rx]) * 0.5
        _grid_card(m, ctr, right, up, size, sz_up, (0.0, 0.0, 1.0, 1.0), leaves, nfun, wind_fn, color=tint,
                   nu=2 if lod == 0 else 1, nv=2 if lod == 0 else 1, bulge=rx * 0.09, back=d)


def _spherical_normal(center_core, c, k=0.6):
    def nfun(p):
        return _unit(k * _unit(p - c) + (1 - k) * _unit(p - center_core) + np.array([0, 0.08, 0]))
    return nfun


# ================================================================ trees

def acacia(name, seed, height=6.5, lod=0):
    """Flat-topped savanna acacia: a leaning, forking trunk and a layered umbrella of flattened leaf masses."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    lean = rng.normal(0, 0.09, 2)
    fork_y = H * rng.uniform(0.40, 0.50)
    pts = [np.array([0, -0.3, 0])] + [np.array([lean[0] * (H * f) * 0.8, H * f, lean[1] * (H * f) * 0.8])
                                       for f in np.linspace(0, fork_y / H, 4)]
    r0 = H * 0.032
    tube(m, pts, [r0 * 1.7, r0 * 1.5, r0 * 1.2, r0 * 1.05, r0 * 0.95], "bark_oak", segs=7 if lod == 0 else 4,
         uv_scale=(1, 0.6), ao_base=lambda p: 0.55 + 0.45 * min(1, p[1] / 2.0), color=(0.78, 0.66, 0.55))
    top = pts[-1]
    Rc = H * rng.uniform(0.52, 0.62)
    cy = H * 0.86
    nlimb = 3
    a0 = rng.uniform(0, 2 * math.pi)
    clumps = []
    for k in range(nlimb):
        a = a0 + k / nlimb * 2 * math.pi + rng.uniform(-0.3, 0.3)
        end = np.array([top[0] + math.cos(a) * Rc * 0.5, cy - H * 0.04, top[2] + math.sin(a) * Rc * 0.5])
        _limb(m, top - np.array([0, rng.uniform(0, 0.4), 0]), end, r0 * 0.7, r0 * 0.3, "bark_oak", rng,
              steps=2 if lod == 0 else 1, segs=5 if lod == 0 else 3, wobble=0.07, wind=None)
        clumps.append((end + np.array([math.cos(a) * Rc * 0.28, H * 0.06, math.sin(a) * Rc * 0.28]), Rc * 0.50))
    clumps.append((np.array([top[0], cy + H * 0.05, top[2]]) + rng.normal(0, 0.1, 3), Rc * 0.55))
    # two outer clumps in the gaps
    for k in range(2):
        a = a0 + (k + 0.5) * math.pi + rng.uniform(-0.3, 0.3)
        clumps.append((np.array([top[0] + math.cos(a) * Rc * 0.8, cy - H * 0.02, top[2] + math.sin(a) * Rc * 0.8]), Rc * 0.38))
    Cn = np.array([top[0], cy - H * 0.2, top[2]])

    def wind_fn(p):
        return 0.15 + 0.5 * min(np.hypot(p[0] - top[0], p[2] - top[2]) / (Rc * 1.4), 1)
    for c, rx in clumps:
        ry = rx * 0.36

        def nfun(p, c=c):
            return _unit(0.35 * _unit(p - c) + 0.65 * np.array([0, 1.0, 0]) + 0.1 * _unit(p - Cn))
        tint = np.array([0.98, 1.04, 0.62]) * rng.uniform(0.94, 1.04) * (0.9 + 0.1 * (c[1] - cy) / H + 0.1)
        dirs = None
        if lod == 0:
            dirs = [_unit(np.array([math.cos(t), s, math.sin(t)])) for t, s in
                    ((rng.uniform(0, 6.28), 0.9), (rng.uniform(0, 6.28), 0.55), (rng.uniform(0, 6.28), 0.35),
                     (rng.uniform(0, 6.28), 0.1), (rng.uniform(0, 6.28), -0.2), (rng.uniform(0, 6.28), 0.55))]
        else:
            dirs = [_unit(np.array([0.2, 1.0, 0.1])), _unit(np.array([0.9, 0.2, 0.3]))]
        _clump(m, rng, c, rx, ry, "anime_leaf_clump", nfun, wind_fn, tint, 6, lod=lod, dirs=dirs)
    return m


def willow(name, seed, height=7.0, lod=0):
    """Weeping willow: a short leaning trunk, arching limbs, a leaf dome and curtains of hanging whips."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    lean = rng.normal(0, 0.07, 2)
    tt = np.array([lean[0] * H * 0.3, H * 0.42, lean[1] * H * 0.3])
    pts = [np.array([0, -0.3, 0])] + [tt * f for f in (0.0, 0.35, 0.7, 1.0)]
    r0 = H * 0.036
    tube(m, pts, [r0 * 1.7, r0 * 1.5, r0 * 1.15, r0 * 0.98, r0 * 0.9], "bark_oak", segs=7 if lod == 0 else 4,
         uv_scale=(1, 0.6), ao_base=lambda p: 0.55 + 0.45 * min(1, p[1] / 2.0), color=(0.62, 0.62, 0.55))
    Rc = H * 0.46
    C = tt + np.array([0, H * 0.26, 0])
    n = 4
    a0 = rng.uniform(0, 2 * math.pi)
    clumps = [(C + np.array([0, Rc * 0.28, 0]), Rc * 0.62)]
    for k in range(n - 1):
        a = a0 + k / (n - 1) * 2 * math.pi + rng.uniform(-0.3, 0.3)
        clumps.append((C + np.array([math.cos(a) * Rc * 0.62, -Rc * 0.02, math.sin(a) * Rc * 0.62]), Rc * 0.5))
    for c, r in clumps:
        _limb(m, tt - np.array([0, rng.uniform(0, 0.5), 0]), tt + (c - tt) * 0.8, r0 * 0.6, r0 * 0.22, "bark_oak", rng,
              steps=2 if lod == 0 else 1, segs=5 if lod == 0 else 3, wobble=0.07)
    Cn = C - np.array([0, Rc * 0.3, 0])

    def wind_fn(p):
        return 0.15 + 0.45 * min(np.hypot(p[0] - tt[0], p[2] - tt[2]) / (Rc * 1.3), 1)
    for c, r in clumps:
        def nfun(p, c=c):
            return _unit(0.6 * _unit(p - c) + 0.4 * _unit(p - Cn) + np.array([0, 0.08, 0]))
        tint = np.array([0.66, 0.80, 0.58]) * rng.uniform(0.95, 1.04)
        _clump(m, rng, c, r, r * 0.85, "anime_leaf_clump", nfun, wind_fn, tint, 6 if lod == 0 else 2, lod=lod)
    # curtains of whips hanging from around the dome (they reach nearly to the ground)
    nc = 14 if lod == 0 else 9
    a0 = rng.uniform(0, 2 * math.pi)
    for k in range(nc):
        a = a0 + k / nc * 2 * math.pi + rng.uniform(-0.12, 0.12)
        out = np.array([math.cos(a), 0, math.sin(a)])
        tang = np.array([-math.sin(a), 0, math.cos(a)])
        rr = Rc * rng.uniform(0.55, 0.98)
        ytop = C[1] + Rc * rng.uniform(-0.05, 0.12)
        hang = (ytop - 0.45) * rng.uniform(0.8, 0.97)
        w = rng.uniform(1.5, 2.0) * Rc / 2.8 * (2 * math.pi * rr / nc) / 1.6 * 1.25
        nv = 3 if lod == 0 else 1
        pos, nrm, uv, wind, cols = [], [], [], [], []
        for j in range(nv + 1):
            t = j / nv
            p = np.array([tt[0], 0, tt[2]]) + out * (rr * (1.0 - 0.12 * t * t)) + np.array([0, ytop - hang * t, 0])
            for s in (-0.5, 0.5):
                q = p + tang * (w * s)
                pos.append(q)
                nrm.append(_unit(out * 0.8 + np.array([0, 0.25, 0]) + _unit(q - Cn) * 0.2))
                uv.append((0.5 + s, 0.0 + 0.995 * t))
                wind.append(0.12 + 0.88 * t)
                cols.append(np.array([0.66, 0.80, 0.60]) * (0.78 + 0.22 * t) * rng.uniform(0.95, 1.04))
        idx = []
        for j in range(nv):
            q = j * 2
            idx += [q, q + 2, q + 1, q + 1, q + 2, q + 3]
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), "anime_willow", color=np.array(cols),
              wind=np.clip(wind, 0, 1))
    return m


def palm(name, seed, height=8.0, lod=0, nfr=None):
    """Coconut palm: a slender curved ringed trunk, a crown of arching, drooping fronds and a few coconuts."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    bend = rng.uniform(0.12, 0.3) * rng.choice([-1, 1])
    ang = rng.uniform(0, 2 * math.pi)
    d = np.array([math.cos(ang), 0, math.sin(ang)])
    steps = 7 if lod == 0 else 3
    pts = []
    for i in range(steps + 1):
        t = i / steps
        pts.append(d * (bend * H * t * t) + np.array([0, H * t * (1 - 0.04 * t), 0]))
    rr = [H * 0.032 * (1.5 - 1.5 * 0.5 * 0 - 0.9 * t_) for t_ in np.linspace(0, 1, steps + 1)]
    rr[0] *= 1.25
    tube(m, [pts[0] - np.array([0, 0.3, 0])] + pts, [rr[0] * 1.2] + rr, "bark_palm", segs=7 if lod == 0 else 4,
         uv_scale=(1, 0.5), ao_base=lambda p: 0.6 + 0.4 * min(1, p[1] / 2.5))
    top = pts[-1]
    nfr = nfr or (11 if lod == 0 else 8)
    Lf = H * rng.uniform(0.40, 0.46)
    crown = top + np.array([0, 0.2, 0])
    a0 = rng.uniform(0, 2 * math.pi)
    nv = 4 if lod == 0 else 2
    ncross = 2 if lod == 0 else 1
    fr = TROPIC_RECTS["frond"]
    for k in range(nfr):
        a = a0 + k * 2.399 + rng.uniform(-0.15, 0.15)  # golden angle
        el = math.radians(65 - 80 * (k / nfr) ** 0.8 + rng.uniform(-6, 6))  # young fronds up, old ones hang
        out = np.array([math.cos(a), 0, math.sin(a)])
        side = np.array([-math.sin(a), 0, math.cos(a)])
        L = Lf * rng.uniform(0.88, 1.08)
        W = L * 0.52
        pos, nrm, uv, wind = [], [], [], []
        for j in range(nv + 1):
            t = j / nv
            # arch: leave at elevation el, gravity bends it down
            p = crown + out * (L * 0.9 * t * math.cos(el)) + np.array([0, L * t * math.sin(el) - L * 0.55 * t * t * (0.5 + 0.5 * (1 - math.sin(el))), 0])
            for s in np.linspace(-1, 1, ncross * 2 + 1):
                q = p + side * (W * 0.5 * s * (1 - 0.35 * t)) - np.array([0, abs(s) ** 1.5 * W * 0.28, 0])  # V-shaped
                pos.append(q)
                nrm.append(_unit((q - crown) * np.array([0.5, 0.3, 0.5]) + np.array([0, 1.0, 0]) * 0.8))
                uv.append((fr[0] + (fr[2] - fr[0]) * t * 0.98 + 0.01, 0.25 + 0.245 * s))
                wind.append(min(1.0, 0.1 + 0.9 * t))
        row = 2 * ncross + 1
        idx = []
        for j in range(nv):
            for i in range(row - 1):
                a_ = j * row + i
                b_, c_, d_ = a_ + 1, a_ + row, a_ + row + 1
                idx += [a_, c_, b_, b_, c_, d_]
        shade = rng.uniform(0.92, 1.04)
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), "anime_tropic",
              color=np.array([0.95, 1.0, 0.85]) * shade, wind=np.clip(wind, 0, 1))
    # coconuts
    if lod == 0:
        for k in range(3):
            a = rng.uniform(0, 2 * math.pi)
            c = crown + np.array([math.cos(a) * 0.28, -0.35 - 0.05 * k, math.sin(a) * 0.28])
            t = (1 + 5 ** 0.5) / 2
            _ico(m, c, 0.17, 0.2, 0.17, "bark_palm", lambda p, c=c: _unit(p - c), lambda p: 0.0,
                 np.array([0.65, 0.78, 0.35]), uv_center=(0.5, 0.5), uv_r=0.1)
    return m


def jungle_tree(name, seed, height=17.0, lod=0):
    """Emergent broadleaf: a tall straight trunk on flared buttress roots and a wide, dark, layered crown."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    lean = rng.normal(0, 0.03, 2)
    steps = 6 if lod == 0 else 3
    r0 = H * 0.026
    pts = [np.array([0, -0.3, 0])] + [np.array([lean[0] * H * f * f * 0.4, H * 0.8 * f, lean[1] * H * f * f * 0.4])
                                      for f in np.linspace(0, 1, steps + 1)]
    flare = [r0 * 2.9, r0 * 2.3, r0 * 1.35, r0 * 1.05, r0 * 0.95, r0 * 0.85, r0 * 0.75, r0 * 0.68][: steps + 2]
    flare = [r0 * 2.9] + [r0 * (2.3 - 1.65 * (i / steps) ** 0.5) for i in range(steps + 1)]
    tube(m, pts, flare, "bark_oak", segs=8 if lod == 0 else 5, uv_scale=(1, 0.6),
         ao_base=lambda p: 0.55 + 0.45 * min(1, p[1] / 3.0), color=(0.72, 0.66, 0.58))
    nb = 4 if lod == 0 else 3
    a0 = rng.uniform(0, 2 * math.pi)
    for k in range(nb):
        a = a0 + k / nb * 2 * math.pi + rng.uniform(-0.3, 0.3)
        out = np.array([math.cos(a), 0, math.sin(a)])
        p0 = np.array([0, H * 0.2, 0]) + out * r0 * 1.0
        p1 = np.array([0, H * 0.07, 0]) + out * r0 * 2.6
        p2 = np.array([0, -0.15, 0]) + out * r0 * 4.6
        tube(m, [p0, p1, p2], [r0 * 0.7, r0 * 0.7, r0 * 0.3], "bark_oak", segs=5 if lod == 0 else 3,
             uv_scale=(1, 0.6), color=(0.72, 0.66, 0.58))
    top = pts[-1]
    Rc = H * 0.30
    cy = H * 0.84
    clumps = [(np.array([top[0], cy + Rc * 0.45, top[2]]), Rc * 0.62)]
    ph = rng.uniform(0, 2 * math.pi)
    for k in range(5):
        a = ph + k / 5 * 2 * math.pi + rng.uniform(-0.3, 0.3)
        clumps.append((np.array([top[0] + math.cos(a) * Rc * 0.78, cy + rng.uniform(-0.12, 0.1) * Rc, top[2] + math.sin(a) * Rc * 0.78]),
                       Rc * rng.uniform(0.5, 0.58)))
    a = ph + 0.5
    clumps.append((np.array([top[0] + math.cos(a) * Rc * 0.25, cy - Rc * 0.55, top[2] + math.sin(a) * Rc * 0.25]), Rc * 0.46))
    for c, r in clumps[1:]:
        _limb(m, top - np.array([0, rng.uniform(0, 1.2), 0]), top + (c - top) * 0.78, r0 * 0.5, r0 * 0.2, "bark_oak", rng,
              steps=2 if lod == 0 else 1, segs=5 if lod == 0 else 3, wobble=0.06, wind=None)
    Cn = np.array([top[0], cy - Rc * 0.3, top[2]])

    def wind_fn(p):
        return 0.12 + 0.5 * min(np.hypot(p[0] - top[0], p[2] - top[2]) / (Rc * 1.5), 1)
    for c, r in clumps:
        def nfun(p, c=c):
            return _unit(0.6 * _unit(p - c) + 0.4 * _unit(p - Cn) + np.array([0, 0.08, 0]))
        tint = np.array([0.70, 0.90, 0.68]) * rng.uniform(0.94, 1.05) * (0.86 + 0.14 * np.clip((c[1] - cy) / Rc + 0.5, 0, 1))
        _clump(m, rng, c, r, r * 0.8, "anime_leaf_clump", nfun, wind_fn, tint, 5 if lod == 0 else 2, lod=lod)
    return m


# ================================================================ ground cover

def _card_clump(name, rect, height, seed, planes=3, segs=2, layer="anime_grass_tall", wscale=1.0, lean_k=0.12):
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    u0, v0, u1, v1, aspect = rect
    w = height * aspect * 1.05 * wscale
    for k in range(planes):
        a = k * math.pi / planes + rng.uniform(-0.2, 0.2)
        d = np.array([math.cos(a), 0, math.sin(a)])
        side = np.cross(d, [0, 1, 0])
        lean = side * rng.uniform(-lean_k, lean_k)
        pos, nrm, uv, wind, col = [], [], [], [], []
        for i in range(segs + 1):
            t = i / segs
            for s in (-0.5, 0.5):
                p = d * (w * s * (1 + 0.15 * t)) + np.array([0, height * t - 0.03, 0]) + lean * height * t * t
                pos.append(p)
                nrm.append(np.array([d[0] * s * 0.5, 1.0, d[2] * s * 0.5]))
                uv.append((u0 + (u1 - u0) * (s + 0.5), v1 + (v0 - v1) * t))
                wind.append(t)
                col.append([0.82 + 0.18 * t] * 3)
        idx = []
        for i in range(segs):
            q = i * 2
            idx += [q, q + 1, q + 3, q, q + 3, q + 2]
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), layer, color=np.array(col), wind=np.array(wind))
    return m


def lily(name, seed, pads=3):
    """Floating pads: flat quads at y = 0 (place at the water surface). Uses the pad / lotus rects."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    rects = [(0.72, 0.0, 1.0, 0.28), (0.72, 0.3 + 0.0, 1.0, 0.58)]
    for k in range(pads):
        rect = rects[1] if k == 0 and seed % 2 == 0 else rects[0]
        ang = rng.uniform(0, 2 * math.pi)
        c = np.array([rng.uniform(-0.8, 0.8), 0.03, rng.uniform(-0.8, 0.8)]) if k else np.zeros(3) + [0, 0.03, 0]
        s = rng.uniform(0.55, 0.85)
        r = np.array([math.cos(ang), 0, math.sin(ang)]) * s
        f = np.array([-math.sin(ang), 0, math.cos(ang)]) * s
        pos = [c - r - f, c + r - f, c + r + f, c - r + f]
        u0, v0, u1, v1 = rect
        uv = [(u0, v1), (u1, v1), (u1, v0), (u0, v0)]
        m.add(np.array(pos), np.array([[0, 1, 0]] * 4), np.array(uv), np.array([0, 1, 2, 0, 2, 3]), "anime_reed",
              color=np.array([0.9, 1.0, 0.9]) * rng.uniform(0.92, 1.05), wind=np.zeros(4))
    return m


def sage(name, seed, radius=0.8):
    """Low wide dry shrub (badlands, scrub): flattened leaf masses in grey-olive."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    Cn = np.array([0, radius * 0.1, 0])

    def wind_fn(p):
        return 0.08 + 0.4 * np.clip(p[1] / (radius * 1.0), 0, 1)
    for k in range(3):
        a = rng.uniform(0, 2 * math.pi)
        c = np.array([math.cos(a) * radius * 0.45 * (k > 0), radius * 0.3, math.sin(a) * radius * 0.45 * (k > 0)])
        rx = radius * rng.uniform(0.6, 0.8)

        def nfun(p, c=c):
            return _unit(0.5 * _unit(p - c) + 0.5 * _unit(p - Cn) + np.array([0, 0.1, 0]))
        tint = np.array([0.78, 0.82, 0.55]) * rng.uniform(0.94, 1.06)
        _clump(m, rng, c, rx, rx * 0.55, "anime_leaf_clump", nfun, wind_fn, tint, 5)
    return m


def hoodoo(name, seed, height=5.0, width=1.0):
    """Banded rock pillar: a lathe with stacked strata, a narrow neck and a wide caprock. Collides."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    nrow, nseg = 13, 10
    ys = np.linspace(-0.4, height, nrow)
    prof = []
    for i, y in enumerate(ys):
        t = i / (nrow - 1)
        r = width * (1.0 - 0.45 * np.sin(np.pi * min(t * 1.1, 1)) ** 0.7 * (t < 0.8) + 0.0)
        r = width * (0.78 + 0.35 * (1 - t) ** 2 - 0.12 * np.sin(np.pi * t * 0.9))
        if t > 0.78:
            r *= 1.0 + 0.55 * np.clip((t - 0.78) / 0.12, 0, 1)
        if t > 0.92:
            r *= 1.0 - 0.7 * np.clip((t - 0.92) / 0.08, 0, 1) ** 1.5
        prof.append(r * rng.uniform(0.93, 1.07))
    pos, nrm, uv, cols = [], [], [], []
    ph = rng.uniform(0, 6.28)
    for i, (y, r) in enumerate(zip(ys, prof)):
        rowj = rng.uniform(0.88, 1.12)
        for k in range(nseg + 1):
            a = ph + k / nseg * 2 * math.pi
            rr = r * (1 + 0.08 * math.sin(a * 3 + seed) + 0.04 * math.sin(a * 5 + y))
            pos.append((math.cos(a) * rr, y, math.sin(a) * rr))
            dr = (prof[min(i + 1, nrow - 1)] - prof[max(i - 1, 0)]) / (ys[min(i + 1, nrow - 1)] - ys[max(i - 1, 0)])
            nrm.append(_unit((math.cos(a), -dr * 0.6, math.sin(a))))
            uv.append((k / nseg * max(1, round(2 * math.pi * width / 1.6)), -y / 3.0))
            cols.append((rowj,) * 3)
    idx = []
    for i in range(nrow - 1):
        for k in range(nseg):
            a_ = i * (nseg + 1) + k
            b_, c_, d_ = a_ + 1, a_ + nseg + 1, a_ + nseg + 2
            idx += [a_, c_, b_, b_, c_, d_]
    m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), "mesa_rock", color=np.array(cols))
    # flat top
    n0 = (nrow - 1) * (nseg + 1)
    ctr = np.array([[0, ys[-1], 0]])
    ring = np.array(pos[n0:])
    tp = np.concatenate([ctr, ring])
    tidx = []
    for k in range(nseg):
        tidx += [0, 1 + k + 1, 1 + k]
    m.add(tp, np.array([[0, 1, 0]] * len(tp)), np.column_stack([0.5 + tp[:, 0] * 0.3, 0.5 + tp[:, 2] * 0.3]),
          np.array(tidx), "mesa_rock", color=(1.05, 1.0, 0.95))
    return m


# ================================================================ entry point

def build_biome_vegetation():
    layers = build_layers()
    meshes = []
    # --- far variants of the existing tree families: same seeds, same layout, cheaper geometry
    for i, (h, n) in enumerate(((7.0, 6), (8.5, 6), (6.0, 5))):
        meshes.append(oak(f"oak_far_{i}", 400 + i, height=h, nclumps=n, lod=1))
    for i, h in enumerate((8.5, 11.0)):
        meshes.append(conifer(f"fir_far_{i}", 300 + i, height=h, fir=True, lod=1))
    for i, h in enumerate((6.5, 8.0, 5.0)):
        meshes.append(deadtree(f"deadtree_far_{i}", 500 + i, height=h, lod=1))
    for i, h in enumerate((3.8, 4.6, 2.6)):
        meshes.append(cactus_plant(f"cactus_far_{i}", 1000 + i, height=h, lod=1))
    # --- swamp
    for i, h in enumerate((7.0, 8.5, 5.5)):
        meshes.append(willow(f"willow_{i}", 1200 + i, height=h))
        meshes.append(willow(f"willow_far_{i}", 1200 + i, height=h, lod=1))
    for i, h in enumerate((1.3, 1.7, 1.0, 1.5)):
        meshes.append(_card_clump(f"reed_{i}", REED_RECTS[i % 2], h * 1.6, 1300 + i, planes=3, segs=2, layer="anime_reed",
                                  wscale=1.5, lean_k=0.08))
    for i in range(2):
        meshes.append(lily(f"lily_{i}", 1400 + i))
    # --- savanna
    for i, h in enumerate((6.0, 7.5, 5.0)):
        meshes.append(acacia(f"acacia_{i}", 1500 + i, height=h))
        meshes.append(acacia(f"acacia_far_{i}", 1500 + i, height=h, lod=1))
    for i, h in enumerate((0.9, 1.2, 1.5)):
        meshes.append(_card_clump(f"tallgrass_{i}", TALL_RECTS[i], h, 1600 + i, planes=4, segs=2, wscale=1.7))
    # --- coast
    for i, h in enumerate((7.5, 9.5, 6.0)):
        meshes.append(palm(f"palm_{i}", 1700 + i, height=h))
        meshes.append(palm(f"palm_far_{i}", 1700 + i, height=h, lod=1))
    for i, h in enumerate((0.55, 0.7, 0.85)):
        meshes.append(_card_clump(f"beachgrass_{i}", TALL_RECTS[i], h, 1800 + i, planes=3, segs=2, wscale=1.8, lean_k=0.3))
    # --- cherry grove
    for i, (h, n) in enumerate(((5.5, 6), (6.8, 7), (4.8, 5))):
        kw = dict(height=h, bark="bark_cherry", leaves="anime_cherry_clump", nclumps=n + 2, spread=0.92, lean_k=0.09,
                  droop=0.3, tint_mul=(1.0, 1.0, 1.0))
        meshes.append(oak(f"cherry_{i}", 1900 + i, **kw))
        meshes.append(oak(f"cherry_far_{i}", 1900 + i, lod=1, **kw))
    # --- badlands
    for i, (h, w) in enumerate(((4.5, 0.9), (6.5, 1.1), (3.2, 0.8))):
        meshes.append(hoodoo(f"hoodoo_{i}", 2000 + i, height=h, width=w))
    for i, r in enumerate((0.7, 0.9, 0.55)):
        meshes.append(sage(f"sage_{i}", 2100 + i, radius=r))
    # --- jungle
    for i, h in enumerate((16.0, 20.0, 13.0)):
        meshes.append(jungle_tree(f"jungle_{i}", 2200 + i, height=h))
        meshes.append(jungle_tree(f"jungle_far_{i}", 2200 + i, height=h, lod=1))
    for i, s in enumerate((1.4, 1.7, 1.2)):
        meshes.append(fern(f"monstera_{i}", [TROPIC_RECTS["monstera"], TROPIC_RECTS["taro"]], 2300 + i, size=s, fronds=6,
                           layer="anime_tropic"))
    for i, s in enumerate((1.7, 2.1)):
        meshes.append(fern(f"giantfern_{i}", FERN_RECTS, 2400 + i, size=s, fronds=8))
    return meshes, layers

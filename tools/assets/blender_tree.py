#!/usr/bin/env python3
"""
blender_tree.py
================
Builds a detailed, showcase-quality anime oak tree entirely in Blender (`bpy` / `bmesh`) and
exports it for Ashfall's exact GLSL cel-shading pipeline.

The tree is NOT a low-poly blob: it has
  * a gnarled trunk with root buttresses, a gentle lean and a few broken stubs,
  * a recursive skeleton of limbs -> branches -> twigs (real 3D branching, tapered tubes),
  * thousands of individually placed leaf cards, each a creased two-quad blade UV'd to one
    cell of the painted `anime_leaf_blade` cutout atlas (lobed oak-style leaves with midribs,
    some lime and amber autumn accents),
  * a soft interior mass of `anime_leaf_clump` cards so the crown reads as one full shape,
  * per-leaf painted shading (crown height gradient, shell brightness, per-leaf dither & hue).

Run inside Blender (never locally - build server / CI only):
    blender -b --factory-startup -P blender_tree.py -- \
        --out bpy_scene.npz --blend ashfall_oak.blend --pak ashfall_oak.pak
"""

import argparse
import math
import os
import sys

import numpy as np

import bpy
import bmesh
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy_asset_kit as kit  # noqa: E402

# must match stylized_vegetation.LEAF_ATLAS_GRID
LEAF_ATLAS_GRID = 8

# ---------------------------------------------------------------- options

TRUNK_TOP_Z = 3.30
CROWN_C = Vector((0.05, -0.05, 5.30))
CROWN_R = Vector((3.45, 3.45, 2.30))   # crown ellipsoid radii (x, y, z = up)
CROWN_BOT = CROWN_C.z - CROWN_R.z
CROWN_TOP = CROWN_C.z + CROWN_R.z


# ---------------------------------------------------------------- small utils

def _frame(d, prev_side=None):
    """Perpendicular basis (side, up) for tube rings, parallel-transported along the tube so
    bark UVs don't twist. side x up = d (right-handed)."""
    d = d.normalized()
    if prev_side is None:
        ref = Vector((1.0, 0.0, 0.0)) if abs(d.z) > 0.9 else Vector((0.0, 0.0, 1.0))
        side = ref.cross(d)
    else:
        side = prev_side - d * prev_side.dot(d)
        if side.length < 1e-5:
            ref = Vector((1.0, 0.0, 0.0)) if abs(d.z) > 0.9 else Vector((0.0, 0.0, 1.0))
            side = ref.cross(d)
    side = side.normalized()
    return side, d.cross(side)


def _rand_vec(rng, s=1.0):
    return Vector((rng.normal(0.0, s), rng.normal(0.0, s), rng.normal(0.0, s)))


def _lerp_pts(pts, t):
    """Point at fraction t along a polyline."""
    if t <= 0.0:
        return pts[0].copy()
    if t >= 1.0:
        return pts[-1].copy()
    segs = len(pts) - 1
    f = t * segs
    i = min(int(f), segs - 1)
    return pts[i].lerp(pts[i + 1], f - i)


def _dir_at(pts, t):
    i = max(1, min(int(round(t * (len(pts) - 1))), len(pts) - 1))
    d = pts[i] - pts[i - 1]
    return d.normalized() if d.length > 1e-6 else (pts[-1] - pts[0]).normalized()


def _crown_pt(dirv, shell):
    """A point on/in the crown ellipsoid: crown_c + dir * crown_r * shell (componentwise)."""
    d = dirv.normalized()
    return CROWN_C + Vector((d.x * CROWN_R.x, d.y * CROWN_R.y, d.z * CROWN_R.z)) * shell


def _crown_norm(p):
    """Outward crown-normal direction at point p (elementwise ellipsoid normal)."""
    n = Vector(((p.x - CROWN_C.x) / CROWN_R.x, (p.y - CROWN_C.y) / CROWN_R.y, (p.z - CROWN_C.z) / CROWN_R.z))
    return n.normalized() if n.length > 1e-5 else Vector((0.0, 0.0, 1.0))


def _crown_rad(p):
    """0 at crown centre, 1 on the crown shell."""
    n = Vector(((p.x - CROWN_C.x) / CROWN_R.x, (p.y - CROWN_C.y) / CROWN_R.y, (p.z - CROWN_C.z) / CROWN_R.z))
    return n.length


def _snap_to_shell(p, lo, hi, rng):
    """Push a point so its crown radius lands in [lo, hi] (keeps twigs in the leafy shell)."""
    r = _crown_rad(p)
    if r < 1e-4:
        return p
    want = min(max(r, lo), hi)
    return CROWN_C + (p - CROWN_C) * (want / r)


# ---------------------------------------------------------------- bark tubes

def add_tube(bm, uv_layer, pts, radii, segs, cap_start=False, cap_end=True, u_tile=0.6, v_scale=0.6):
    """A tapered tube along a polyline with cylindrical bark UVs (u wraps ~every 0.6 m of
    circumference, v runs along the length, matching stylized_vegetation.tube)."""
    rings = []
    arcs = [0.0]
    side = None
    for i, (p, r) in enumerate(zip(pts, radii)):
        d = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)])
        d = d.normalized() if d.length > 1e-6 else Vector((0.0, 0.0, 1.0))
        side, up = _frame(d, side)
        if i:
            arcs.append(arcs[-1] + (pts[i] - pts[i - 1]).length)
        ring = []
        for k in range(segs + 1):
            th = k / segs * 2.0 * math.pi
            nrm = side * math.cos(th) + up * math.sin(th)
            ring.append(bm.verts.new(p + nrm * r))
        rings.append(ring)
    u_rep = max(1, int(round(2.0 * math.pi * max(radii[0], 0.05) / u_tile)))

    def uv(k, i):
        return (k / segs * u_rep, arcs[i] * v_scale)

    for i in range(len(rings) - 1):
        for k in range(segs):
            f = bm.faces.new((rings[i][k], rings[i][k + 1], rings[i + 1][k + 1], rings[i + 1][k]))
            for li, (kk, ii) in enumerate(((k, i), (k + 1, i), (k + 1, i + 1), (k, i + 1))):
                f.loops[li][uv_layer].uv = uv(kk, ii)
            f.smooth = True
    if cap_start:
        c = bm.verts.new(pts[0])
        for k in range(segs):
            f = bm.faces.new((rings[0][k + 1], rings[0][k], c))
            f.loops[0][uv_layer].uv = uv(k + 1, 0)
            f.loops[1][uv_layer].uv = uv(k, 0)
            f.loops[2][uv_layer].uv = (uv(k, 0)[0], uv(0, 0)[1] - 0.08)  # centre pulls v below
            f.smooth = False
    if cap_end:
        c = bm.verts.new(pts[-1])
        last = len(arcs) - 1
        for k in range(segs):
            f = bm.faces.new((rings[-1][k], rings[-1][k + 1], c))
            f.loops[0][uv_layer].uv = uv(k, last)
            f.loops[1][uv_layer].uv = uv(k + 1, last)
            f.loops[2][uv_layer].uv = (uv(k, last)[0], uv(0, last)[1] + 0.08)
            f.smooth = False
    return rings


def curve_to(rng, p0, target, n, bow=0.0, sway=0.06):
    """A gently curved polyline from p0 to target with a random perpendicular sway and an
    optional vertical bow (oak limbs droop then rise)."""
    pts = [p0.copy()]
    d = target - p0
    length = max(d.length, 1e-4)
    d = d.normalized()
    ref = Vector((1.0, 0.0, 0.0)) if abs(d.z) > 0.9 else Vector((0.0, 0.0, 1.0))
    perp = ref.cross(d).normalized()
    perp = (perp + _rand_vec(rng, 0.35)).normalized()
    for i in range(1, n + 1):
        t = i / n
        q = p0.lerp(target, t)
        q += perp * (math.sin(math.pi * t) * length * sway)
        q += Vector((0.0, 0.0, math.sin(math.pi * t) * bow * length))
        pts.append(q)
    return pts


# ---------------------------------------------------------------- leaves

class LeafBank:
    """Builds every leaf card into one bmesh; records per-leaf shade/tint aligned with the
    export order (4 triangles = 12 corners per leaf) for canopy colour grading."""

    def __init__(self):
        self.bm = bmesh.new()
        self.uv = self.bm.loops.layers.uv.verify()
        self.shade = []
        self.tint = []
        self.n = 0

    def add_leaf(self, rng, center, size, cell, n_dir, roll, fold01, shade, tint):
        """One creased two-quad leaf blade. The card maps one atlas cell; the painted leaf
        inside the cell sets the silhouette. Fold = V-crease about the midrib, tip curls down."""
        n = n_dir.normalized()
        ref = Vector((0.35, 0.61, 0.55))
        lng = ref - n * ref.dot(n)
        if lng.length < 1e-3:
            lng = Vector((1.0, 0.0, 0.0)) - n * n.x
        lng = lng.normalized()
        right = lng.cross(n).normalized()  # right x lng = n (keeps face winding outward)

        cr, sr = math.cos(roll), math.sin(roll)
        right, lng = right * cr + lng * sr, lng * cr - right * sr

        # tip points outward/down (droop), then re-orthogonalize about n
        outward = Vector((n.x, n.y, 0.0))
        outward = outward.normalized() if outward.length > 0.05 else Vector((0.3, 0.0, 1.0)).normalized()
        if lng.dot(outward) < 0.0:
            right, lng = -right, -lng
        lng = (lng - n * lng.dot(n))
        if lng.length < 1e-4:
            return
        lng = lng.normalized()
        right = lng.cross(n).normalized()

        len_c = size * 1.282
        hw = size * 0.444
        lift = hw * (0.22 + 0.50 * fold01)
        curl = size * rng.uniform(0.06, 0.16)

        base = center - lng * (0.5 * len_c)
        mid = center.copy()
        tip = center + lng * (0.5 * len_c)
        A = base + right * hw + n * lift
        B = base - right * hw - n * lift
        C = mid + right * hw + n * lift
        D = mid - right * hw - n * lift
        E = tip + right * hw * 0.92 + n * (lift * 1.35 - curl)
        F = tip - right * hw * 0.92 - n * (lift * 1.35 - curl)

        g = LEAF_ATLAS_GRID
        c_col, c_row = cell % g, cell // g
        u0, u1 = c_col / g, (c_col + 1) / g
        v0, v1 = c_row / g, (c_row + 1) / g
        vm = 0.5 * (v0 + v1)

        def quad(verts, uvs):
            vs = [self.bm.verts.new(v) for v in verts]
            f = self.bm.faces.new(vs)
            for li in range(4):
                f.loops[li][self.uv].uv = uvs[li]
            f.smooth = False

        quad((B, A, C, D), ((u0, v1), (u1, v1), (u1, vm), (u0, vm)))
        quad((D, C, E, F), ((u0, vm), (u1, vm), (u1, v0), (u0, v0)))
        self.shade.append(shade)
        self.tint.append(tint)
        self.n += 1

    def place_cluster(self, rng, center, radius, n_leaves, size_lo, size_hi, base_shade, warm):
        """A puff of leaves around a twig tip, biased to the cluster shell."""
        up = Vector((0.0, 0.0, 1.0))
        for _ in range(n_leaves):
            off = _rand_vec(rng, 1.0)
            if off.length < 1e-4:
                off = Vector((0.0, 0.0, 1.0))
            off = off.normalized() * (radius * (0.35 + 0.65 * math.sqrt(rng.uniform(0.0, 1.0))))
            p = center + off

            radir = _crown_norm(p)
            h = radir.z
            rr = _rand_vec(rng, 0.33)
            if h > 0.25:
                nd = radir * 0.35 + up * 0.75 + rr
            elif h > -0.45:
                nd = radir * 0.62 + up * 0.28 + rr
            else:
                nd = radir * 0.70 - up * 0.15 + rr
            nd = nd.normalized()
            if nd.dot(radir) < -0.25:
                nd = (radir * 0.75 + nd * 0.25).normalized()

            r = rng.uniform(0.0, 1.0)
            if r < 0.78:
                band, nb = 0, 48
            elif r < 0.91:
                band, nb = 48, 8
            else:
                band, nb = 56, 8
            cell = int(band + rng.integers(0, nb))

            size = rng.uniform(size_lo, size_hi) * (1.06 - 0.18 * max(0.0, -h))
            shade = base_shade * rng.uniform(0.90, 1.10)
            tint = (
                1.0 + rng.uniform(-0.035, 0.035) + 0.05 * warm,
                1.0 + rng.uniform(-0.03, 0.03),
                1.0 + rng.uniform(-0.045, 0.045) - 0.06 * warm,
            )
            self.add_leaf(rng, p, size, cell, nd, rng.uniform(0.0, 2.0 * math.pi),
                          rng.uniform(0.0, 1.0), shade, tint)


# ---------------------------------------------------------------- domed cards (interior mass)

def add_clump_card(bm, uv_layer, center, right, up, w, h, back, bulge, nu=3, nv=3):
    """A bulged (domed) card like stylized_vegetation._grid_card, mapped to the whole layer."""
    right, up = right.normalized(), up.normalized()
    back = back.normalized()
    grid = []
    for j in range(nv + 1):
        y = j / nv - 0.5
        row = []
        for i in range(nu + 1):
            x = i / nu - 0.5
            p = center + right * (x * w) + up * (y * h) - back * (bulge * (x * x + y * y) * 4.0)
            row.append(bm.verts.new(p))
        grid.append(row)
    for j in range(nv):
        for i in range(nu):
            a, b, c, d = grid[j][i], grid[j][i + 1], grid[j + 1][i], grid[j + 1][i + 1]
            f = bm.faces.new((a, b, d, c))
            for li, (uu, vv) in enumerate(((i / nu, j / nv), ((i + 1) / nu, j / nv),
                                          ((i + 1) / nu, (j + 1) / nv), (i / nu, (j + 1) / nv))):
                f.loops[li][uv_layer].uv = (uu, vv)
            f.smooth = True


def fib_dirs(n, rng, up_bias=0.12):
    dirs = []
    off = rng.uniform(0.0, 2.0 * math.pi)
    for i in range(n):
        y = 1.0 - 2.0 * (i + 0.5) / n
        y = y * 0.85 + up_bias
        r = math.sqrt(max(0.0, 1.0 - y * y))
        a = off + i * math.pi * (3.0 - math.sqrt(5.0))
        dirs.append(Vector((math.cos(a) * r, math.sin(a) * r, y)).normalized())
    return dirs


# ---------------------------------------------------------------- the oak

def build_oak(seed=7, leaf_density=1.0):
    rng = np.random.default_rng(seed)
    kit.reset_scene()

    bark_mat = kit.get_material("bark_oak", tint_hex=0xE8E0D0, rough=0.92, outline=1.0)
    leaf_mat = kit.get_material("anime_leaf_blade", tint_hex=0xFFFFFF, rough=1.0,
                                wind=0.62, outline=0.0, cutout=True)
    mass_mat = kit.get_material("anime_leaf_clump", tint_hex=0xB8D69E, rough=1.0,
                                wind=0.45, outline=0.0, cutout=True)
    core_mat = kit.get_material("anime_leaf_clump", tint_hex=0x93AF7C, rough=1.0,
                                wind=0.40, outline=0.0, cutout=True)

    bark = bmesh.new()
    bark_uv = bark.loops.layers.uv.verify()
    bank = LeafBank()
    mass = bmesh.new()
    mass_uv = mass.loops.layers.uv.verify()
    core = bmesh.new()
    core_uv = core.loops.layers.uv.verify()

    # ---- trunk (flared, gently leaning, S-curved) — Blender is Z-up, so height lives in .z
    lean = Vector((rng.normal(0.0, 0.09), rng.normal(0.0, 0.09), 0.0))
    sway = _rand_vec(rng, 0.10) * Vector((1.0, 1.0, 0.0))
    tz = [-0.25, 0.0, 0.55, 1.35, 2.30, TRUNK_TOP_Z]
    tr = [0.68, 0.55, 0.44, 0.38, 0.33, 0.295]
    trunk_pts = []
    for z in tz:
        t = max(0.0, z) / TRUNK_TOP_Z
        trunk_pts.append(Vector((lean.x * t * t * 1.6 + sway.x * t,
                                 lean.y * t * t * 1.6 + sway.y * t, z)))
    add_tube(bark, bark_uv, trunk_pts, tr, segs=12, cap_start=True, cap_end=True)

    # ---- root buttresses + a couple of long surface roots
    for k in range(int(rng.integers(5, 8))):
        a = k / 6.0 * 2.0 * math.pi + rng.uniform(-0.35, 0.35)
        outd = Vector((math.cos(a), 0.0, math.sin(a)))
        p0 = trunk_pts[1] + Vector((0.0, 0.0, 0.42)) + outd * 0.22
        p1 = trunk_pts[1] + Vector((0.0, 0.0, -0.03)) + outd * rng.uniform(0.75, 1.05)
        pts = curve_to(rng, p0, p1, n=4, bow=-0.12, sway=0.05)
        add_tube(bark, bark_uv, pts, [0.20, 0.15, 0.10, 0.055, 0.03], segs=7, cap_end=True)

    # ---- broken stubs on the trunk (character)
    for _ in range(3):
        a = rng.uniform(0.0, 2.0 * math.pi)
        z0 = rng.uniform(1.1, 2.6)
        t = z0 / TRUNK_TOP_Z
        axis = Vector((lean.x * t, lean.y * t, z0))
        d = Vector((math.cos(a) * 0.8, math.sin(a) * 0.8, rng.uniform(0.35, 0.7))).normalized()
        pts = curve_to(rng, axis + d * 0.16, axis + d * rng.uniform(0.45, 0.8), n=3, sway=0.08)
        add_tube(bark, bark_uv, pts, [0.085, 0.055, 0.028, 0.012], segs=6, cap_end=True)

    # ---- main limbs: trunk top into the crown's mid shell
    n_limbs = int(rng.integers(5, 7))
    limb_data = []
    for j in range(n_limbs):
        az = j / n_limbs * 2.0 * math.pi + rng.uniform(-0.30, 0.30)
        el = rng.uniform(0.30, 0.72)
        dirv = Vector((math.cos(az) * math.cos(el), math.sin(az) * math.cos(el), math.sin(el)))
        target = _crown_pt(dirv, rng.uniform(0.50, 0.66))
        attach_z = rng.uniform(2.45, 3.22)
        t = attach_z / TRUNK_TOP_Z
        attach = Vector((lean.x * t * t * 1.6 + sway.x * t,
                         lean.y * t * t * 1.6 + sway.y * t, attach_z))
        attach += dirv * 0.16
        pts = curve_to(rng, attach, target, n=5, bow=rng.uniform(-0.10, 0.06), sway=0.07)
        r0 = min(0.30, max(0.15, 0.085 * (target - attach).length))
        add_tube(bark, bark_uv, pts, [r0, r0 * 0.72, r0 * 0.52, r0 * 0.38, r0 * 0.26, r0 * 0.16],
                 segs=9, cap_end=True)
        limb_data.append((pts, dirv))

    # ---- secondary branches: reaching the outer crown shell
    sec_data = []
    for pts, dirv in limb_data:
        for _ in range(int(rng.integers(3, 5))):
            t0 = rng.uniform(0.30, 0.88)
            start = _lerp_pts(pts, t0)
            az2 = rng.uniform(0.0, 2.0 * math.pi)
            el2 = rng.uniform(0.10, 0.62)
            d2 = Vector((math.cos(az2) * math.cos(el2), math.sin(az2) * math.cos(el2), math.sin(el2)))
            d2 = (d2 * 0.65 + dirv * 0.35 + Vector((0.0, 0.0, rng.uniform(0.05, 0.3)))).normalized()
            target = _snap_to_shell(start + d2 * rng.uniform(1.1, 2.1), 0.70, 0.94, rng)
            p2 = curve_to(rng, start, target, n=4, bow=rng.uniform(-0.06, 0.10), sway=0.08)
            r0 = rng.uniform(0.062, 0.088)
            add_tube(bark, bark_uv, p2, [r0, r0 * 0.68, r0 * 0.42, r0 * 0.22, r0 * 0.12], segs=7, cap_end=True)
            sec_data.append(p2)

    # ---- twigs: the leaf-bearing tips, snapped into the leafy shell
    clusters = []
    for p2 in sec_data:
        n_tw = int(rng.integers(3, 5))
        for _ in range(n_tw):
            t0 = rng.uniform(0.45, 0.98)
            start = _lerp_pts(p2, t0)
            d3 = _dir_at(p2, t0)
            d3 = (d3 + _rand_vec(rng, 0.55) + Vector((0.0, 0.0, rng.uniform(0.0, 0.4)))).normalized()
            tip = start + d3 * rng.uniform(0.55, 1.15)
            tip = _snap_to_shell(tip, 0.78, 1.04, rng)
            p3 = curve_to(rng, start, tip, n=3, sway=0.10)
            add_tube(bark, bark_uv, p3, [0.030, 0.022, 0.014, 0.008], segs=5, cap_end=True)
            if rng.uniform(0.0, 1.0) < 0.88:  # a few bare dead tips for character
                clusters.append(tip)
    for pts, _ in limb_data:
        clusters.append(pts[-1] + Vector((0.0, 0.0, 0.25)))
    for p2 in sec_data:
        if rng.uniform(0.0, 1.0) < 0.55:
            clusters.append(p2[-1] + Vector((0.0, 0.0, 0.20)))

    # ---- filler clusters to round off the crown top silhouette
    for d in fib_dirs(10, rng, up_bias=0.22):
        c = _crown_pt(d, rng.uniform(0.88, 1.02))
        c += Vector((0.0, 0.0, rng.uniform(0.05, 0.35)))
        clusters.append(c)

    # ---- leaves at every cluster
    bank_rng = np.random.default_rng(seed * 7 + 13)
    for c in clusters:
        rad = _crown_rad(c)
        h01 = (c.z - CROWN_BOT) / (CROWN_TOP - CROWN_BOT)
        shade = 0.74 + 0.30 * h01 + 0.10 * np.clip(rad - 0.72, 0.0, 0.3) * 3.3
        warm = np.clip((h01 - 0.35) * 1.6, 0.0, 1.0)
        n_l = max(10, int((18 + rng.uniform(0.0, 12.0)) * leaf_density))
        bank.place_cluster(bank_rng, c, rng.uniform(0.34, 0.60), n_l,
                           0.34, 0.50, shade, warm)

    # ---- interior mass cards (the crown's soft dark volume behind the leaves)
    mass_rng = np.random.default_rng(seed * 11 + 3)
    for i, d in enumerate(fib_dirs(30, mass_rng, up_bias=0.1)):
        c = _crown_pt(d, mass_rng.uniform(0.45, 0.74))
        up = Vector((0.0, 0.0, 1.0)) - d * d.z
        if up.length < 0.15:
            up = Vector((1.0, 0.0, 0.0))
        up = up.normalized()
        right = up.cross(d).normalized()
        spin = mass_rng.uniform(0.0, 2.0 * math.pi)
        cs, sn = math.cos(spin), math.sin(spin)
        right, up = right * cs + up * sn, up * cs - right * sn
        size = CROWN_R.x * rng.uniform(0.42, 0.62)
        add_clump_card(mass if i < 22 else core, mass_uv if i < 22 else core_uv,
                       c + d * 0.15, right, up, size, size * mass_rng.uniform(0.85, 1.0),
                       d, size * 0.16)

    # ---------------------------------------------------------------- finalize objects
    def finish(name, bm, mat, ao_range=None):
        bm.normal_update()
        mesh = bpy.data.meshes.new(name)
        bm.to_mesh(mesh)
        bm.free()
        obj = bpy.data.objects.new(name, mesh)
        obj.location = (0.0, 0.0, 0.0)
        obj.data.materials.append(mat)
        if ao_range is not None:
            # kit format: [lo_z, hi_z, lo_ao, hi_ao, top_z, top_ao]; -999 disables the top fade
            ao6 = list(ao_range) + [-999.0, 1.0]
            obj["ash_ao_range"] = [float(x) for x in ao6]
        bpy.context.collection.objects.link(obj)
        return obj

    finish("TreeBark", bark, bark_mat, ao_range=(0.0, 6.0, 0.58, 1.02))
    finish("TreeLeaves", bank.bm, leaf_mat)
    finish("TreeLeafMass", mass, mass_mat, ao_range=(CROWN_BOT, CROWN_TOP, 0.52, 0.88))
    finish("TreeLeafCore", core, core_mat, ao_range=(CROWN_BOT, CROWN_TOP, 0.44, 0.70))

    return bank


def grade_leaf_records(records, bank):
    """Multiply the exported leaf vertex colours by the per-leaf shade/tint bank (each leaf
    exports as 4 triangles = 12 consecutive corners)."""
    for rec in records:
        if rec["layer"] != "anime_leaf_blade":
            continue
        n_v = len(rec["pos"])
        if n_v == bank.n * 12:
            shade = np.repeat(np.asarray(bank.shade, np.float32), 12)
            tint = np.repeat(np.asarray(bank.tint, np.float32), 12, axis=0)
            rec["col"] = rec["col"] * tint * shade[:, None]
        else:  # fallback: gentle height gradient from world position
            y = rec["pos"][:, 1]
            t = np.clip((y - CROWN_BOT) / max(CROWN_TOP - CROWN_BOT, 1e-4), 0.0, 1.0)
            g = (0.74 + 0.30 * t)[:, None]
            rec["col"] = rec["col"] * g
    return records


# ---------------------------------------------------------------- main

def main():
    argv = sys.argv
    if "--" in argv:
        argv = argv[argv.index("--") + 1:]
    else:
        argv = argv[1:]

    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="bpy_scene.npz")
    ap.add_argument("--blend", default="")
    ap.add_argument("--pak", default="")
    ap.add_argument("--asset-name", default="ashfall_oak_hero")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--leaf-density", type=float, default=1.0)
    args = ap.parse_args(argv)

    bank = build_oak(seed=args.seed, leaf_density=args.leaf_density)
    print(f"[bpy] oak built: {bank.n} leaf cards, {bank.n * 4} tris of leaves")

    records = kit.evaluate_scene_records()
    records = grade_leaf_records(records, bank)
    kit.export_npz(args.out, records)

    if args.blend:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.blend))
        print(f"[bpy] Saved Blender file -> {args.blend}")

    if args.pak:
        try:
            kit.export_ashm_pak(args.pak, asset_name=args.asset_name, records=records)
        except Exception as e:  # Pillow/scipy may be missing inside Blender's python
            print(f"[bpy] pak export skipped: {e}")


if __name__ == "__main__":
    main()

"""Catfolk pieces for the anime recipes (HANDOFF3): two cat ears seated on the head and an 8-bone tail
from the lower back. Shared by both base bodies; only recipes with `ears` / `tail` get them.

Recipe keys (all optional; colours default from the hair colour):
    ears=True           two ears, ~10 cm (scaled with the head)
    tail=0.55           tail length in metres (0 / missing = no tail)
    fur="#..."          outer ear and tail colour (default: hair)
    fur_tip="#..."      tail tip and ear tips (default: fur darkened)
    ear_inner="#..."    inner-ear face (default: fur, warmer and darker)
    tabby="#..."        stripe colour along the tail (default: none)

Rig: `ear_L`, `ear_R` (parent head, pivot at the base) and `tail_0` (parent hips) -> tail_1 -> ... -> tail_7,
pivots at the joints, swing 0.8, the same chain contract as the cloth.
"""
import math
from functools import lru_cache
from pathlib import Path

import numpy as np

import rig
from anime import hex2

EAR_H, EAR_W, EAR_T = 0.10, 0.074, 0.02  # height, base width, thickness at the base (metres)


def _darken(c, k):
    return np.asarray(hex2(c), float) * k


def _warm(c):
    """The inner ear: the fur colour pulled towards a dusky pink and darkened."""
    return np.asarray(hex2(c), float) * 0.55 + np.array([0.62, 0.42, 0.42]) * 0.45 * 0.8


def _unit(v):
    v = np.asarray(v, float)
    return v / np.linalg.norm(v, axis=-1, keepdims=True)


def _vnormals(P, I):
    tri = np.asarray(I).reshape(-1, 3)
    fn = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
    N = np.zeros_like(P)
    for k in range(3):
        np.add.at(N, tri[:, k], fn)
    return N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-12)


def surface_radius(pts, c, dirs, cone=6.0):
    """Outermost radius of the point cloud around c along each unit direction (within a cone)."""
    d = pts - c
    rad = np.linalg.norm(d, axis=1)
    u = d / rad[:, None]
    cos = math.cos(math.radians(cone))
    out = []
    for q in np.atleast_2d(dirs):
        m = u @ q > cos
        out.append(rad[m].max() if m.any() else np.nan)
    return np.array(out)


def ear_frame(c, side, hs):
    """(base direction from the head centre, up, face, across) for one ear; side +1 = the character's left
    (+X). Up leans outward 28 degrees and a little forward; the face turns outward 18 degrees."""
    base = _unit([side * math.sin(math.radians(40)), math.cos(math.radians(40)), 0.08])
    up = _unit([side * math.sin(math.radians(28)), math.cos(math.radians(28)), 0.10])
    f = _unit([side * math.sin(math.radians(18)), 0, math.cos(math.radians(18))])
    f = _unit(f - (f @ up) * up)
    s = np.cross(up, f)
    return base, up, f, s


def ear_mesh(o, up, f, s, hs, sink):
    """A rounded, slightly cupped triangle on (o, up, face, across): returns (P, I, inner mask, t) where the
    inner mask marks the front-face vertices of the darker inner ear. The outline closes (front and back
    meet); the base is open and goes `sink` metres below o, into the head."""
    h, w, th = EAR_H * hs, EAR_W * hs, EAR_T * hs
    ts = np.concatenate([[-sink / h], np.linspace(0, 1, 11)])
    us = np.linspace(-1, 1, 11)
    rows = []
    for face in (1, -1):  # front (cupped, inner ear) then back (convex, fur)
        for t in ts:
            tt = max(t, 0.0)
            W = w / 2 * (1 - tt ** 1.5) ** 0.85
            for u in us:
                d = th * math.sqrt(max(1 - u * u, 0)) * (1 - 0.65 * tt)
                cup = 0.7 * d * (1 - u * u) * math.sin(math.pi * min(tt / 0.9, 1)) if face > 0 else 0.0
                z = face * 0.5 * d - cup + 0.012 * hs * u * u + 0.018 * hs * tt * tt  # edges and tip curl forward
                rows.append(o + up * (t * h) + s * (u * W) + f * z)
    P = np.array(rows)
    nt, nu = len(ts), len(us)
    I = []
    for face in range(2):
        b = face * nt * nu
        for i in range(nt - 1):
            for k in range(nu - 1):
                a = b + i * nu + k
                q = [a, a + 1, a + nu, a + 1, a + nu + 1, a + nu]
                I += q if face == 0 else [q[0], q[2], q[1], q[3], q[5], q[4]]
    T = np.tile(np.repeat(ts, nu), 2)
    U = np.tile(np.tile(us, nt), 2)
    front = np.arange(len(P)) < nt * nu
    inner = front & (np.abs(U) < 0.62) & (T > 0.06) & (T < 0.82)
    return P, np.array(I), inner, T, U


def _split(P, I, keep):
    """Triangles whose vertices all pass keep, re-indexed."""
    tri = np.asarray(I).reshape(-1, 3)
    tri = tri[keep[tri].all(1)]
    used = np.unique(tri)
    remap = np.zeros(len(P), np.int64)
    remap[used] = np.arange(len(used))
    return used, remap[tri].reshape(-1)


def add(out, r, head_c, fur_layer, hair_layers):
    """Ears and tail for a recipe (no-op without `ears` / `tail`). head_c: the face-shading centre of the
    builder; fur_layer: (layer name, neutral image) of the base's hair; hair_layers: layer names whose
    geometry is hair (parted around the ear roots)."""
    if not (r.get("ears") or r.get("tail")):
        return
    hs = r.get("head", 1.0)
    fur = np.asarray(hex2(r.get("fur", r["hair"])), float)
    tip = np.asarray(hex2(r["fur_tip"]), float) if r.get("fur_tip") else fur * 0.62
    inner = np.asarray(hex2(r["ear_inner"]), float) if r.get("ear_inner") else _warm(r.get("fur", r["hair"]))
    lname, limg = fur_layer
    white = rig.white()
    head_id = rig.PART["head"]
    if r.get("ears"):
        n_hair = len(out.items)
        head_pts = np.concatenate([it["P"][it["part"] == head_id] for it in out.items])
        c = np.asarray(head_c, float)
        ears = []
        for side, name in ((1, "ear_L"), (-1, "ear_R")):
            base, up, f, s = ear_frame(c, side, hs)
            rs = surface_radius(head_pts, c, base)[0]
            o = c + base * (rs - 0.007 * hs)  # just under the surface: the base never floats
            sink = 0.03 * hs
            P, I, inn, T, U = ear_mesh(o, up, f, s, hs, sink)
            # root ring: each base column goes down to 1.5 cm under the head surface below it, so the
            # base is flush however the skull curves under the ear
            root = T < 0
            d = _unit(P[root] - c)
            rr = surface_radius(head_pts, c, d)
            rr = np.where(np.isnan(rr), np.linalg.norm(P[root] - c, axis=1), rr)
            P[root] = c + d * (rr - 0.015 * hs)[:, None]
            N = _vnormals(P, I)  # outward: the front sheet faces +face, the back sheet is wound the other way
            pid = out.add_part(name, "head", o)
            col = np.tile(fur, (len(P), 1))
            k_tip = np.clip((T - 0.72) / 0.28, 0, 1)[:, None]
            col = col * (1 - k_tip) + tip * k_tip  # darker tips
            uv = np.stack([U * 0.25 + 0.5, np.clip(T, 0, 1) * 0.35 + 0.3], 1)
            # the fur skin: everything but the inner patch (shares the outline with the front rim)
            tri = np.asarray(I).reshape(-1, 3)
            fur_tri = tri[~inn[tri].all(1)]
            used = np.unique(fur_tri)
            remap = np.zeros(len(P), np.int64)
            remap[used] = np.arange(len(used))
            out.emit(P[used], N[used], uv[used], remap[fur_tri].reshape(-1), lname, limg, col[used],
                     np.ones(len(used)), True, part=pid)
            # the inner ear, a hair's breadth in front of the cupped face so it never z-fights
            in_tri = tri[inn[tri].all(1)]
            used = np.unique(in_tri)
            remap[used] = np.arange(len(used))
            Pi = P[used] + N[used] * 0.0008
            ci = np.tile(inner, (len(used), 1))
            out.emit(Pi, N[used], np.zeros((len(used), 2)) + 0.5, remap[in_tri].reshape(-1), "anime_white", white,
                     ci, np.ones(len(used)), False, part=pid)
            ears.append((o, up, f, s))
        part_hair(out, ears, hs, hair_layers, n_hair)
    if r.get("tail"):
        tail(out, r, fur, tip)


def part_hair(out, ears, hs, hair_layers, n_items):
    """Hair locks inside an ear (its lens, front cup included, +3 mm) are pushed down its axis to just under
    the ear's base, so the hair parts around the ears and nothing pokes through their faces. A 1 cm falloff
    round the outline keeps the hair surface continuous; only the first n_items (the base's hair, not the
    ears' own fur on the same layer) are touched."""
    names = out.mesh.layers
    lay = {names.index(n) for n in hair_layers if n in names}
    h, w, th = EAR_H * hs, EAR_W * hs, EAR_T * hs
    moved = 0
    for k in range(n_items):
        v = out.mesh.parts[k][0]
        if int(v["layer"][0]) not in lay:
            continue
        P = out.items[k]["P"]
        hit = False
        for o, up, f, s in ears:
            d = P - o
            y, x, z = d @ up, d @ s, d @ f
            t = np.clip(y / h, 0, 1)
            W = w / 2 * (1 - t ** 1.5) ** 0.85
            u = np.clip(x / np.maximum(W, 1e-4), -1, 1)
            dd = th * np.sqrt(1 - u * u) * (1 - 0.65 * t)
            curl = 0.012 * hs * u * u + 0.018 * hs * t * t
            zin = (z > curl - 0.5 * dd - 0.003) & (z < curl + 0.5 * dd + 0.003)
            wgt = np.clip(1 - (np.abs(x) - W) / 0.01, 0, 1) * zin * (y > -0.003) * (y < h + 0.005)
            m = wgt > 0
            if m.any():
                P[m] -= up * (wgt[m] * (y[m] + 0.003))[:, None]
                moved += int((wgt >= 1).sum())
                hit = True
        if hit:
            v["p"] = P
    if moved:
        print(f"    parted {moved} hair vertices around the ears")


@lru_cache(maxsize=3)
def _brush_asset(lod):
    name = ('brush_tail', 'brush_tail_lod1', 'brush_tail_lod2')[lod]
    with np.load(Path(__file__).with_name(name + '.npz'), allow_pickle=False) as mesh:
        return tuple(mesh[k] for k in ('pos', 'normal', 'slot', 'bone', 'index', 'joints'))


def brush_palette(fur, tip, tabby=None):
    fur = np.asarray(fur)
    # Two fields of colour only: carry the character's darker fur swatch along
    # the back and leave the underside light. Ink comes from the silhouette pass.
    coat = (np.asarray(hex2(tabby)) * .65 + np.asarray(tip) * .35 if tabby
            else fur * .35 + np.asarray(tip) * .65)
    belly = fur * .42 + np.array([1., .91, .79]) * .58
    # Only the turned-under edges of raised locks use these shadow tints.
    return np.array([coat, belly, coat * .79, belly * .85])


def brush_mesh(fur, tip, tabby=None, lod=0):
    """Fixed Blender geometry; recipes only customize its coat and size."""
    p, n, slot, bone, index, joints = _brush_asset(lod)
    colors = brush_palette(fur, tip, tabby)[slot]
    # Planar projection across the coat, with strands running root to tip.
    uv = np.column_stack(((p[:, 0] + p[:, 1]) * 5, -p[:, 2] * 1.6))
    return p, n, uv, index, colors, bone, joints


def tail(out, r, fur, tip):
    p, n, uv, index, colors, bones, joints = brush_mesh(fur, tip, r.get('tabby'))
    scale = float(r['tail']) / 0.60
    skin = out.body_ref[0].data
    y = out.pivots[rig.PART['hips']][1] + (0.1 if r.get('skirt') else 0.05)
    band = skin[(np.abs(skin[:, 0]) < 0.03) & (np.abs(skin[:, 1] - y) < 0.015)]
    root = np.array([0, y, band[:, 2].min() + 0.022])
    ids = out.chain('tail', 'hips', root + joints * scale, swing=0.8)
    out.emit(root + p * scale, n.copy(), uv, index, 'fur', rig.white(), colors,
             np.zeros(len(p)), True, part=np.asarray(ids)[bones])

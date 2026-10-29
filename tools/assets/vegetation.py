"""Game-ready vegetation built from photo-sourced cards: conifers, broadleaf trees, bushes, dead trees,
grass clumps and ferns. Polycounts are tuned for Adreno 610-class GPUs (a full tree is ~0.6-1.6k tris).

Foliage cards carry 'spherical' normals (pointing out of the crown) so a flat card reads as part of a
volume under the sun, and a wind weight (0 at the attachment, 1 at the tip) for the vertex shader."""
import math

import numpy as np

from common import Mesh


def _rot(axis, ang):
    axis = np.asarray(axis, np.float64)
    axis = axis / np.linalg.norm(axis)
    x, y, z = axis
    c, s = math.cos(ang), math.sin(ang)
    C = 1 - c
    return np.array([[c + x * x * C, x * y * C - z * s, x * z * C + y * s],
                     [y * x * C + z * s, c + y * y * C, y * z * C - x * s],
                     [z * x * C - y * s, z * y * C + x * s, c + z * z * C]])


def _frame(d):
    d = d / np.linalg.norm(d)
    up = np.array([0, 0, 1.0]) if abs(d[1]) > 0.95 else np.array([0, 1.0, 0])
    side = np.cross(d, up)
    side /= np.linalg.norm(side)
    return side, np.cross(side, d)


def tube(mesh, pts, radii, layer, segs=8, uv_scale=(1.0, 1.0), color=(1, 1, 1), cap=False, wind=None,
         ao_base=None):
    """Tapered tube through pts (N,3) with radii (N,). U wraps around, V runs along the length (metres)."""
    pts = np.asarray(pts, np.float64)
    n = len(pts)
    verts, norms, uvs, cols, winds = [], [], [], [], []
    length = 0.0
    prev_side = None
    for i in range(n):
        d = pts[min(i + 1, n - 1)] - pts[max(i - 1, 0)]
        side, up = _frame(d)
        if prev_side is not None and np.dot(side, prev_side) < 0:
            side, up = -side, -up
        prev_side = side
        if i:
            length += np.linalg.norm(pts[i] - pts[i - 1])
        for k in range(segs + 1):
            a = k / segs * 2 * math.pi
            nrm = side * math.cos(a) + up * math.sin(a)
            verts.append(pts[i] + nrm * radii[i])
            norms.append(nrm)
            circ = 2 * math.pi * max(radii[0], 0.05)
            uvs.append((k / segs * uv_scale[0] * max(1, round(circ / 0.6)), length * uv_scale[1]))
            c = np.asarray(color, np.float64)
            if ao_base is not None:
                c = c * ao_base(pts[i])
            cols.append(c)
            winds.append(0.0 if wind is None else wind[i])
    idx = []
    for i in range(n - 1):
        for k in range(segs):
            a = i * (segs + 1) + k
            b, c, d = a + 1, a + segs + 1, a + segs + 2
            idx += [a, c, b, b, c, d]
    mesh.add(np.array(verts), np.array(norms), np.array(uvs), np.array(idx), layer, color=np.array(cols),
             wind=np.array(winds))


def card(mesh, base, direction, width_dir, length, width, rect, layer, crown_center, droop=0.0, segs=3,
         normal_mix=0.75, wind_scale=1.0, color=(1, 1, 1), tip_wind=1.0, flip_v=False):
    """A curved card from `base` along `direction`. rect = (u0, v0, u1, v1) in the layer; the card's
    U runs base -> tip and V across its width (u0 at base)."""
    u0, v0, u1, v1 = rect[:4]
    direction = direction / np.linalg.norm(direction)
    width_dir = width_dir / np.linalg.norm(width_dir)
    face_n = np.cross(direction, width_dir)
    if face_n[1] < 0:
        face_n = -face_n
    verts, norms, uvs, winds = [], [], [], []
    for i in range(segs + 1):
        t = i / segs
        p = base + direction * (length * t) + np.array([0, -droop * length * t * t, 0])
        for j, s in enumerate((-0.5, 0.5)):
            q = p + width_dir * (width * s)
            radial = q - crown_center
            radial = radial / max(np.linalg.norm(radial), 1e-6)
            nn = radial * normal_mix + face_n * (1 - normal_mix)
            verts.append(q)
            norms.append(nn / np.linalg.norm(nn))
            vv = v0 + (v1 - v0) * (j if not flip_v else 1 - j)
            uvs.append((u0 + (u1 - u0) * t, vv))
            winds.append(min(1.0, (0.15 + t * 0.85) * wind_scale) * tip_wind)
    idx = []
    for i in range(segs):
        a = i * 2
        idx += [a, a + 2, a + 1, a + 1, a + 2, a + 3]
    mesh.add(np.array(verts), np.array(norms), np.array(uvs), np.array(idx), layer, color=color,
             wind=np.array(winds))


# ---------------------------------------------------------------- conifer

def conifer(name, seed, height=11.0, lod=0, bark="bark_pine", needles="pine_branch", fir=False):
    """Pine / fir. lod 0 near (dense whorls), lod 1 distant (fewer, bigger cards)."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    lean = rng.normal(0, 0.012, 2)
    trunk_pts, radii = [], []
    steps = 9 if lod == 0 else 4
    for i in range(steps + 1):
        t = i / steps
        y = t * H * 0.97
        trunk_pts.append([lean[0] * y * y * 0.3, y, lean[1] * y * y * 0.3])
        radii.append(H * 0.022 * (1 - t * 0.88) + (0.06 * (1 - t) ** 6 if i == 0 else 0))
    trunk_pts.insert(0, [0, -0.3, 0])
    radii.insert(0, radii[0] * 1.25)
    tube(m, trunk_pts, radii, bark, segs=8 if lod == 0 else 5, uv_scale=(1, 0.5),
         ao_base=lambda p: 0.55 + 0.45 * min(1, p[1] / 2.5))
    crown_base = H * (0.22 if fir else 0.38)
    rect = (0.0, 0.08, 1.0, 0.92)
    y = crown_base
    whorl = 0
    spacing = (0.55 if lod == 0 else 1.1) * H / 11
    while y < H * 0.96:
        t = (y - crown_base) / (H - crown_base)
        reach = (H * (0.28 if fir else 0.24)) * (1 - t) ** (0.9 if fir else 0.75) + 0.35
        count = (6 if lod == 0 else 4) if t < 0.85 else 3
        phase = rng.uniform(0, 2 * math.pi)
        center = np.array([lean[0] * y * y * 0.3, y, lean[1] * y * y * 0.3])
        crown_center = np.array([center[0], crown_base + (H - crown_base) * 0.4, center[2]])
        for k in range(count):
            a = phase + k / count * 2 * math.pi + rng.uniform(-0.25, 0.25)
            out = np.array([math.cos(a), 0, math.sin(a)])
            tilt = (0.35 if fir else 0.15) - 0.5 * (1 - t) + rng.uniform(-0.1, 0.1)
            d = out + np.array([0, tilt, 0])
            wdir = np.cross(d, [0, 1, 0])
            wdir = wdir / np.linalg.norm(wdir)
            # tip the card plane so it's not perfectly horizontal (reads from the ground)
            wdir = wdir * math.cos(0.5) + np.array([0, 1, 0]) * math.sin(0.5) * rng.choice([-1, 1])
            L = reach * rng.uniform(0.85, 1.1)
            card(m, center + out * radii[1] * 0.5, d, wdir, L, L * 0.85, rect, needles, crown_center,
                 droop=0.18 * (1 - t) + 0.05, segs=3 if lod == 0 else 2, color=(0.95, 1, 0.95))
        whorl += 1
        y += spacing * rng.uniform(0.8, 1.2) * (1 - 0.35 * t)
    # leader at the top: two crossed upright cards
    top = np.array([lean[0] * H * H * 0.3, H * 0.93, lean[1] * H * H * 0.3])
    for a in (0.3, 0.3 + math.pi / 2):
        card(m, top - np.array([0, 0.3, 0]), np.array([0, 1.0, 0]), np.array([math.cos(a), 0, math.sin(a)]),
             H * 0.1 + 0.4, 0.7, rect, needles, top - np.array([0, 2, 0]), segs=1)
    return m


# ---------------------------------------------------------------- broadleaf

def broadleaf(name, seed, height=7.5, bark="bark_oak", leaves="leaf_cluster", lod=0, dead=False):
    """Deciduous tree: recursive tapered branches; leaf clusters at the twig ends (none if dead)."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    H = height
    tips = []

    def branch(p0, d, length, r0, depth):
        steps = 4 if depth == 0 else 3
        pts, rr = [p0], [r0]
        d = d / np.linalg.norm(d)
        p = np.array(p0, np.float64)
        for i in range(1, steps + 1):
            d = d + rng.normal(0, 0.12, 3) + np.array([0, 0.05 if not dead else -0.02, 0])
            d /= np.linalg.norm(d)
            p = p + d * length / steps
            pts.append(p.copy())
            rr.append(r0 * (1 - 0.7 * i / steps))
        if depth == 0:
            pts.insert(0, np.array(p0) - np.array([0, 0.3, 0]))
            rr.insert(0, r0 * 1.35)
        tube(m, pts, rr, bark, segs=(8 if depth == 0 else 5 if depth == 1 else 4) if lod == 0 else 4,
             uv_scale=(1, 0.6), ao_base=(lambda q: 0.55 + 0.45 * min(1, q[1] / 2.0)) if depth == 0 else None,
             wind=[0.0] * len(pts) if depth < 2 else list(np.linspace(0, 0.25, len(pts))))
        if depth >= (2 if lod == 0 else 1) or length < 0.6:
            tips.append((pts[-1], d))
            return
        kids = 4 if depth == 0 else 3
        for k in range(kids):
            t = rng.uniform(0.45, 0.95) if depth == 0 else rng.uniform(0.5, 1.0)
            idx = min(len(pts) - 1, max(1, int(t * (len(pts) - 1))))
            a = rng.uniform(0, 2 * math.pi) + k * 2 * math.pi / kids
            side = np.array([math.cos(a), 0, math.sin(a)])
            nd = d * 0.45 + side * 0.8 + np.array([0, 0.35 if not dead else 0.1, 0])
            branch(pts[idx], nd, length * rng.uniform(0.5, 0.68), rr[idx] * 0.62, depth + 1)

    branch(np.zeros(3), np.array([0, 1.0, 0]), H * 0.55, H * 0.028, 0)
    if dead:
        return m
    crown = np.mean([t[0] for t in tips], 0)
    crown[1] -= 0.4
    for p, d in tips:
        n = 4 if lod == 0 else 2
        for k in range(n):
            out = d + rng.normal(0, 0.6, 3)
            out /= np.linalg.norm(out)
            wdir = np.cross(out, rng.normal(0, 1, 3))
            wdir /= np.linalg.norm(wdir)
            L = rng.uniform(1.1, 1.6) * H / 7.5
            card(m, p - out * 0.25, out, wdir, L, L * 0.62, (0.02, 0.2, 0.98, 0.82), leaves, crown, droop=0.1,
                 segs=2, color=tuple(np.clip(rng.normal([0.7, 0.78, 0.66], 0.05), 0.5, 1.0)))
    return m


def bush(name, seed, radius=0.9, leaves="leaf_cluster"):
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    center = np.array([0, radius * 0.45, 0])
    for k in range(22):
        a = rng.uniform(0, 2 * math.pi)
        el = rng.uniform(0.1, 1.2)
        out = np.array([math.cos(a) * math.cos(el), math.sin(el), math.sin(a) * math.cos(el)])
        base = np.array([0, 0.1, 0]) + out * radius * 0.15
        wdir = np.cross(out, rng.normal(0, 1, 3))
        wdir /= np.linalg.norm(wdir)
        L = radius * rng.uniform(0.9, 1.25)
        card(m, base, out, wdir, L, L * 0.62, (0.02, 0.2, 0.98, 0.82), leaves, center, droop=0.15, segs=2,
             wind_scale=0.5, color=(0.8, 0.88, 0.75))
    return m


# ---------------------------------------------------------------- ground cover

def grass_clump(name, rect, height, seed, layer="grass_cards", planes=3):
    """Crossed cards (`planes` at equal angles) showing one grass clump from the atlas."""
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    u0, v0, u1, v1, aspect = rect
    w = height * aspect
    for k in range(planes):
        a = k * math.pi / planes + rng.uniform(-0.2, 0.2)
        d = np.array([math.cos(a), 0, math.sin(a)])
        pos, nrm, uv, wind = [], [], [], []
        for j, (s, t) in enumerate([(-0.5, 0), (0.5, 0), (0.5, 1), (-0.5, 1)]):
            p = d * (w * s) + np.array([0, height * t - 0.03, 0])
            # normals lean up and outward: the clump shades like a little dome, not like flat cards
            nn = np.array([d[0] * s * 0.6, 1.0, d[2] * s * 0.6])
            pos.append(p)
            nrm.append(nn)
            uv.append((u0 + (u1 - u0) * (s + 0.5), v1 + (v0 - v1) * t))
            wind.append(t)
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array([0, 1, 2, 0, 2, 3]), layer,
              color=[[0.62, 0.62, 0.62], [0.62, 0.62, 0.62], [1.05, 1.05, 1.05], [1.05, 1.05, 1.05]],
              wind=np.array(wind))
    return m


def fern(name, rects, seed, size=0.9, layer="fern_fronds"):
    rng = np.random.default_rng(seed)
    m = Mesh(name)
    fronds = 9
    for k in range(fronds):
        a = k / fronds * 2 * math.pi + rng.uniform(-0.3, 0.3)
        out = np.array([math.cos(a), 0, math.sin(a)])
        u0, v0, u1, v1, aspect = rects[k % len(rects)]
        L = size * rng.uniform(0.75, 1.1)
        W = L * aspect * 1.4
        segs = 4
        pos, nrm, uv, wind = [], [], [], []
        rise = rng.uniform(0.7, 1.1)
        side = np.cross(out, [0, 1, 0])
        for i in range(segs + 1):
            t = i / segs
            # arc: up first, then out and down
            p = out * (L * t) + np.array([0, L * rise * math.sin(t * math.pi * 0.62) * 0.75, 0])
            for j, s in enumerate((-0.5, 0.5)):
                q = p + side * (W * s * (1 - 0.3 * t))
                pos.append(q)
                nrm.append(np.array([out[0] * 0.4, 1.0, out[2] * 0.4]))
                # frond texture: base at the bottom of the rect (v1), tip at the top (v0)
                uv.append((u0 + (u1 - u0) * (s + 0.5), v1 + (v0 - v1) * t))
                wind.append(t * 0.8)
        idx = []
        for i in range(segs):
            b = i * 2
            idx += [b, b + 2, b + 1, b + 1, b + 2, b + 3]
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), layer, wind=np.array(wind),
              color=(0.85, 0.9, 0.85))
    return m

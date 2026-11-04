"""First-person viewmodels: both forearms + fists and a weapon, authored in camera space.

Camera space: origin at the eye, +X right, +Y up, -Z forward, metres. The arms are cut from a character
built by the normal generator (same base body, textures and toon look), with the fingers curled into
fists in the T-pose, then placed rigidly: forearms rising from below the view, fists near
(+-0.18, -0.25, -0.35), the wrist bent (ulnar deviation) so the weapon points forward and up. The
right fist holds the weapon; the left is a raised guard fist. Rest pose only: the engine swings the
whole mesh. The weapons are procedural low-poly pieces on the flat white layer, coloured by vertex.
Vertex wind (head weight) and colour alpha (breath weight) are zero: nothing here may sway or breathe.
"""
import math

import numpy as np

import rig
from anime import Generator, ellipsoid, flat, hex2, tube
from common import Mesh

HAND = np.array([0.18, -0.25, -0.35])
GRIP_DEV = 72.0  # wrist ulnar deviation, degrees (0 = weapon at right angles to the forearm)
ARM_DIR = np.array([-0.12, 0.25, -1.0])  # elbow -> wrist of the right arm (mirrored for the left)


def _fist_ops():
    """Finger curls in the T-pose (character faces +Z, palms down, left hand's fingers along +X)."""
    ops = []
    for side, s in (("left", -1), ("right", 1)):
        for f, base in (("Index", 70), ("Middle", 78), ("Ring", 84), ("Little", 88)):
            ops += [(f"{side}{f}Proximal", [0, 0, 1], s * base), (f"{side}{f}Intermediate", [0, 0, 1], s * 95),
                    (f"{side}{f}Distal", [0, 0, 1], s * 60)]
        # the thumb folds down across the curled fingers
        ops += [(f"{side}ThumbMetacarpal", [1, 0, 0], 25), (f"{side}ThumbMetacarpal", [0, 1, 0], s * 25),
                (f"{side}ThumbProximal", [1, 0, 0], 30), (f"{side}ThumbProximal", [0, 0, 1], s * 25),
                (f"{side}ThumbDistal", [0, 0, 1], s * 35)]
    return ops


# a plain traveller's arms: bare forearms below the short sleeve, nothing character-specific
ARMS = dict(skin="#efc6a8", eyes=("#6a5a4a", "#3a2a1a"), brow="#4a3a2a", hair="#4a3a2a", top="#5a4a3a",
            bottom="#4a3e34", shoes="#3a2c22", arm_down=0, elbow=-18, pre_ops=_fist_ops())


def _frame(a, b):
    """Orthonormal (a, b, a x b) with b made perpendicular to a."""
    a = a / np.linalg.norm(a)
    b = b - a * (a @ b)
    b /= np.linalg.norm(b)
    return np.stack([a, b, np.cross(a, b)], 1)


def arms(gen=None):
    """-> (pieces [(verts, idx)] in camera space, layers, grip (centre, axis) of the right fist)."""
    gen = gen or Generator()
    mesh, layers, items = gen.build("vm_arms", ARMS)
    vpart = np.concatenate(mesh.rig["vertexPart"])
    piv = mesh.rig["pivots"]
    pieces, grip = [], None
    for S, s in (("R", 1), ("L", -1)):
        keep = {rig.PART[f"forearm_{S}"], rig.PART[f"hand_{S}"]}
        wrist = piv[rig.PART[f"hand_{S}"]]
        elbow = piv[rig.PART[f"forearm_{S}"]]
        fore = (wrist - elbow) / np.linalg.norm(wrist - elbow)  # along -X for the right arm in the T-pose
        thumb = np.array([0, 0, 1.0])
        # bend the wrist: the hand turns about the palm normal, thumb side towards the forearm's direction
        dev = rig._rot([0, 1, 0], -s * GRIP_DEV)
        # frames: generator (forearm, thumb) -> camera (arm direction, up)
        arm_dir = ARM_DIR * [s, 1, 1]
        M = _frame(arm_dir, np.array([0, 1.0, 0])) @ _frame(fore, thumb).T
        base = 0
        sel_hand = None
        for (v, idx) in mesh.parts[:mesh.lod_parts]:  # no joint caps: the elbow is out of view
            k = vpart[base:base + len(v)]
            base += len(v)
            tri = idx.reshape(-1, 3)
            tri = tri[np.isin(k[tri], list(keep)).all(1)]
            if not len(tri):
                continue
            used = np.unique(tri)
            remap = np.zeros(len(v), np.int64)
            remap[used] = np.arange(len(used))
            nv = v[used].copy()
            P = nv["p"].astype(np.float64)
            N = nv["n"][:, :3].astype(np.float64) / 127
            on_hand = k[used] == rig.PART[f"hand_{S}"]
            P[on_hand] = (P[on_hand] - wrist) @ dev.T + wrist
            N[on_hand] = N[on_hand] @ dev.T
            pieces.append(dict(v=nv, P=P, N=N, idx=remap[tri].reshape(-1).astype(np.uint32),
                               hand=on_hand, side=S))
        hand_pts = np.concatenate([p["P"][p["hand"]] for p in pieces if p["side"] == S])
        fist = hand_pts.mean(0)
        for p in pieces:
            if p["side"] != S:
                continue
            p["P"] = (p["P"] - fist) @ M.T + HAND * [s, 1, 1]
            p["N"] = p["N"] @ M.T
        if S == "R":
            axis = M @ (dev @ thumb)
            grip = (HAND.copy(), axis / np.linalg.norm(axis))
    out = []
    for p in pieces:
        v = p["v"]
        v["p"] = p["P"]
        n = p["N"] / np.maximum(np.linalg.norm(p["N"], axis=1, keepdims=True), 1e-8)
        v["n"][:, :3] = np.round(n * 127).astype(np.int8)
        v["wind"] = 0
        v["c"][:, 3] = 0
        out.append((v, p["idx"]))
    return out, mesh.layers, layers, grip


def _box(c, ax, half):
    """Box centred at c with axes ax (3 unit columns) and half extents; flat-shaded."""
    P, N, I = [], [], []
    for d in range(3):
        for sgn in (-1, 1):
            n = ax[:, d] * sgn
            u, w = ax[:, (d + 1) % 3] * half[(d + 1) % 3], ax[:, (d + 2) % 3] * half[(d + 2) % 3]
            o = c + n * half[d]
            b = len(P)
            P += [o - u - w, o + u - w, o + u + w, o - u + w]
            N += [n] * 4
            I += [b, b + 1, b + 2, b, b + 2, b + 3]
    return np.array(P), np.array(N), np.array(I)


def _blade(base, ax, length, width, thick, tip):
    """A straight blade with a diamond cross-section: up the axis ax[:,0], flat across ax[:,1]."""
    up, side, face = ax[:, 0], ax[:, 1], ax[:, 2]
    rings = []
    for t in np.linspace(0, 1, 7):
        w = width * (1 - 0.15 * t) if t < 1 else 0.0
        c = base + up * (length * (1 - tip) * t if t < 1 else length)
        rings.append([c + side * w, c + face * thick, c - side * w, c - face * thick])
    P, N, I = [], [], []
    for r0, r1 in zip(rings[:-1], rings[1:]):
        for k in range(4):
            a, b, c2, d = r0[k], r0[(k + 1) % 4], r1[(k + 1) % 4], r1[k]
            n = np.cross(b - a, d - a)
            if np.linalg.norm(n) < 1e-9:
                n = np.cross(c2 - b, a - b)
            n /= np.linalg.norm(n)
            if n @ ((a + b) / 2 - base - up * (up @ ((a + b) / 2 - base))) < 0:
                n = -n
            o = len(P)
            P += [a, b, c2, d]
            N += [n] * 4
            I += [o, o + 1, o + 2, o, o + 2, o + 3]
    return np.array(P), np.array(N), np.array(I)


def _add(mesh, P, N, I, color, outline=True):
    UV = np.zeros((len(P), 2)) + 0.5
    mesh.add(P, N, UV, _wind(P, N, I), "anime_white", color=np.tile(hex2(color), (len(P), 1)), rough=1.0,
             wind=0.0, metal=0.0, outline=1.0 if outline else 0.0)


def _wind(P, N, I):
    """Triangles wound to face along their normals (back-face culling and the ink hull need it)."""
    tri = np.asarray(I).reshape(-1, 3).copy()
    fn = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
    flip = (fn * (N[tri[:, 0]] + N[tri[:, 1]] + N[tri[:, 2]])).sum(1) < 0
    tri[flip] = tri[flip][:, [0, 2, 1]]
    return tri.reshape(-1)


def _weapon_frame(axis):
    """(along the weapon, across the blade/edge, flat face) for a weapon held thumb-side up."""
    side = np.cross(axis, [1.0, 0, 0])  # the blade's edges are in the arm's swing plane (YZ)
    side /= np.linalg.norm(side)
    return np.stack([axis, side, np.cross(axis, side)], 1)


def sword(mesh, c, axis, blade=0.66):
    """axis: the weapon's direction (thumb side up), or a full frame (along, across the edges, flat)."""
    ax = _weapon_frame(axis) if np.ndim(axis) == 1 else np.asarray(axis, float)
    up = ax[:, 0]
    # grip (leather), crossguard and pommel (brass), blade (steel)
    P, N, _, I = tube([c - up * 0.07, c + up * 0.06], [0.016, 0.016], 8)
    _add(mesh, P, N, I, "#4a3022")
    P, N, I = _box(c + up * 0.07, ax, [0.012, 0.085, 0.016])
    _add(mesh, P, N, I, "#b08a46")
    P, N, _, I = ellipsoid(c - up * 0.085, [0.024, 0.024, 0.024], 8, 0)
    _add(mesh, P, N, I, "#b08a46")
    P, N, I = _blade(c + up * 0.082, ax, blade, 0.026, 0.006, 0.09)
    _add(mesh, P, N, I, "#c9ced6")
    # fuller: a thin darker strip down both faces
    for f in (1, -1):
        P, N, I = _box(c + up * (0.082 + blade * 0.38) + ax[:, 2] * f * 0.0055, ax, [blade * 0.33, 0.004, 0.0008])
        _add(mesh, P, N, I, "#8f97a3", outline=False)


def axe(mesh, c, axis, haft=0.5):
    """haft: how far the wood runs above the grip (the head sits just below its end)."""
    ax = _weapon_frame(axis) if np.ndim(axis) == 1 else np.asarray(axis, float)
    up, side = ax[:, 0], ax[:, 1]
    # haft (ash wood) through the fist, a leather wrap at the grip, iron head at the top
    P, N, _, I = tube([c - up * 0.12, c + up * haft], [0.017, 0.015], 8)
    _add(mesh, P, N, I, "#8a6a44")
    P, N, _, I = tube([c - up * 0.06, c + up * 0.06], [0.019, 0.019], 8)
    _add(mesh, P, N, I, "#4a3022")
    head = c + up * (haft - 0.06)
    P, N, I = _box(head, ax, [0.045, 0.03, 0.022])  # eye around the haft
    _add(mesh, P, N, I, "#5e6168")
    # the bit: a wedge flaring forward (towards the swing), thin at the edge
    e = side  # the edge faces this way
    pts = []
    for t, (h, th) in zip((0, 0.6, 1.0), ((0.05, 0.02), (0.08, 0.012), (0.12, 0.003))):
        o = head + e * (0.03 + 0.11 * t)
        pts.append([o - up * h * 0.9, o + up * h * 1.1, th])
    P, N, I = [], [], []
    for (a0, a1, t0), (b0, b1, t1) in zip(pts[:-1], pts[1:]):
        for f in (1, -1):
            fn = ax[:, 2] * f
            q = [a0 + fn * t0, a1 + fn * t0, b1 + fn * t1, b0 + fn * t1]
            o = len(P)
            P += q
            N += [fn] * 4
            I += [o, o + 1, o + 2, o, o + 2, o + 3]
    a0, a1, _ = pts[-1]
    for q, n in (([pts[0][0] + ax[:, 2] * pts[0][2], pts[-1][0] + ax[:, 2] * 0.003, pts[-1][0] - ax[:, 2] * 0.003,
                   pts[0][0] - ax[:, 2] * pts[0][2]], -up),
                 ([pts[0][1] - ax[:, 2] * pts[0][2], pts[-1][1] - ax[:, 2] * 0.003, pts[-1][1] + ax[:, 2] * 0.003,
                   pts[0][1] + ax[:, 2] * pts[0][2]], up),
                 ([a0 - ax[:, 2] * 0.003, a1 - ax[:, 2] * 0.003, a1 + ax[:, 2] * 0.003, a0 + ax[:, 2] * 0.003], e)):
        o = len(P)
        P += q
        N += [n] * 4
        I += [o, o + 1, o + 2, o, o + 2, o + 3]
    _add(mesh, np.array(P), np.array(N, float), np.array(I), "#aab0b8")
    # poll (the blunt back)
    P, N, I = _box(head - e * 0.045, ax, [0.03, 0.018, 0.02])
    _add(mesh, P, N, I, "#5e6168")


WEAPONS = {"vm_sword": sword, "vm_axe": axe}


def build(gen=None, names=WEAPONS):
    """-> ([Mesh], {layer name: Layer}) for the requested viewmodels."""
    pieces, arm_layers, layers, (c, axis) = arms(gen)
    out = []
    for name in names:
        m = Mesh(name)
        m.layers = list(arm_layers)
        m.parts = [(v.copy(), i.copy()) for v, i in pieces]
        m.layer_index("anime_white")
        WEAPONS[name](m, c, axis)
        # keep only the layers this mesh uses (the source character's face and eyes are not needed)
        used = sorted({int(x) for v, _ in m.parts for x in np.unique(v["layer"])})
        remap = np.zeros(len(m.layers), np.uint8)
        remap[used] = np.arange(len(used))
        for v, _ in m.parts:
            v["layer"] = remap[v["layer"]]
        m.layers = [m.layers[k] for k in used]
        out.append(m)
        lo, hi = np.min([v["p"].min(0) for v, _ in m.parts], 0), np.max([v["p"].max(0) for v, _ in m.parts], 0)
        print(f"  {name}: {m.tris()} tris, bounds {np.round(lo, 2)} .. {np.round(hi, 2)}")
    layers = dict(layers)
    if "anime_white" not in layers:
        from anime import _Out
        o = _Out("tmp")
        o.layer("anime_white", flat("#ffffff"))
        layers.update(o.layers)
    return out, {k: layers[k] for k in set(sum((m.layers for m in out), []))}

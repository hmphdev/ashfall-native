"""Quadrupeds for the rigid-part rig. A beast can't reuse the human base body, so it is modelled
procedurally from soft rounded pieces (the same toon language: flat colour areas with a painted
back-to-belly gradient, ink outline, no texture detail), one closed piece per rig part, overlapping at
the joints: every leg segment starts with a ball the size of the segment above, so bending opens no gap.

Space as the characters: metres, standing at the origin on the ground, +Y up, facing +Z (the way the
generator's characters face), left = +X.

    wolf   body (root): head, tail, legFL -> shinFL -> footFL (and FR, BL, BR)
"""
import math

import numpy as np

from anime import ellipsoid, hex2, tube
import rig
from common import Mesh

PARTS = [("body", -1), ("head", 0), ("tail", 0)]
for _leg in ("FL", "FR", "BL", "BR"):
    PARTS += [(f"leg{_leg}", 0), (f"shin{_leg}", len(PARTS)), (f"foot{_leg}", len(PARTS) + 1)]
PART = {n: i for i, (n, _) in enumerate(PARTS)}

# palette: grey wolf (dark saddle, warm grey flanks, cream belly, muzzle and legs)
BACK, FLANK, BELLY, DARK, NOSE, EYE = "#4e4b52", "#7d7880", "#d8cfc2", "#38353c", "#1c1a1e", "#e0a63a"


def _fur(P, N, top=BACK, side=FLANK, under=BELLY):
    """Painted gradient: saddle on top, flanks, light underside (by the surface normal's height)."""
    ny = N[:, 1]
    t_top = np.clip((ny - 0.35) / 0.4, 0, 1)[:, None]
    t_low = np.clip((-ny - 0.1) / 0.5, 0, 1)[:, None]
    c = np.asarray(hex2(side)) * (1 - t_top) + np.asarray(hex2(top)) * t_top
    return c * (1 - t_low) + np.asarray(hex2(under)) * t_low


def _cone(base, tip, r, seg=8):
    """An ear: a cone with an open-free closed base."""
    base, tip = np.asarray(base, float), np.asarray(tip, float)
    d = (tip - base) / np.linalg.norm(tip - base)
    s = np.cross(d, [0, 0, 1.0]) if abs(d[2]) < 0.9 else np.cross(d, [1.0, 0, 0])
    s /= np.linalg.norm(s)
    u = np.cross(d, s)
    P, N, I = [tip, base], [d, -d], []
    for k in range(seg):
        a = k / seg * 2 * math.pi
        n = s * math.cos(a) + u * math.sin(a)
        P.append(base + n * r * (1.0 if math.sin(a) > 0 else 0.45))  # flattened front to back
        N.append(n * 0.8 + d * 0.4)
    for k in range(seg):
        a, b = 2 + k, 2 + (k + 1) % seg
        I += [0, a, b, 1, b, a]
    return np.array(P), np.array(N), np.array(I)


class _Beast:
    def __init__(self, name):
        self.mesh, self.items, self.vpart = Mesh(name), [], []

    def add(self, P, N, I, part, color, outline=True):
        """color: "fur", a hex string, per-vertex (n, 3) sRGB, or a function of (P, N)."""
        P, N = np.asarray(P, float), np.asarray(N, float)
        N = N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-8)
        tri = np.asarray(I).reshape(-1, 3).copy()
        fn = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
        flip = (fn * (N[tri[:, 0]] + N[tri[:, 1]] + N[tri[:, 2]])).sum(1) < 0
        tri[flip] = tri[flip][:, [0, 2, 1]]
        I = tri.reshape(-1)
        if callable(color):  # a painted gradient as a function of (P, N)
            col = color(P, N)
        elif isinstance(color, str):
            col = _fur(P, N) if color == "fur" else np.tile(hex2(color), (len(P), 1))
        else:
            col = np.asarray(color, float)
        UV = np.zeros((len(P), 2)) + 0.5
        self.mesh.add(P, N, UV, I, "anime_white", color=col, rough=1.0, wind=0.0, metal=0.0,
                      outline=1.0 if outline else 0.0)
        part = np.full(len(P), PART[part], np.uint8)
        self.vpart.append(part)
        self.items.append(dict(P=P, N=N, UV=UV, I=I, img=rig.white(), C=col, outline=outline, face=False,
                               part=part))

    def blob(self, c, r, part, color="fur", seg=12, outline=True):
        P, N, _, I = ellipsoid(np.asarray(c, float), r, seg, 0)
        self.add(P, N, I, part, color, outline)

    def limb(self, a, b, ra, rb, part, color="fur", seg=10):
        """A segment from joint a to joint b: a tapered tube with a ball at the top joint (the cap that
        fills the bend) and a smaller ball closing the bottom."""
        a, b = np.asarray(a, float), np.asarray(b, float)
        pts = [a + (b - a) * t for t in np.linspace(0, 1, 5)]
        P, N, _, I = tube(pts, list(np.linspace(ra, rb, 5)), seg)
        self.add(P, N, I, part, color)
        self.blob(a, [ra * 1.08] * 3, part, color, 10)
        self.blob(b, [rb] * 3, part, color, 8)


def wolf():
    """-> (Mesh with .rig, preview items). About 0.72 m at the shoulder, 1.3 m nose to tail tip."""
    w = _Beast("wolf")
    # body: ribcage, deep chest, loins and haunches, with the neck rising forward
    w.blob([0, 0.63, 0.02], [0.15, 0.17, 0.42], "body", seg=16)
    w.blob([0, 0.6, 0.26], [0.16, 0.21, 0.2], "body", seg=14)
    w.blob([0, 0.62, -0.3], [0.14, 0.15, 0.16], "body", seg=12)
    w.blob([0, 0.74, 0.18], [0.12, 0.1, 0.16], "body", seg=10)  # withers / scruff
    P, N, _, I = tube([[0, 0.66, 0.32], [0, 0.74, 0.44], [0, 0.8, 0.52]], [0.12, 0.105, 0.09], 12)
    w.add(P, N, I, "body", "fur")
    # head (pivot at the top of the neck): skull, muzzle, nose, ears, eyes
    w.blob([0, 0.85, 0.6], [0.105, 0.095, 0.12], "head", seg=14)
    w.blob([0, 0.79, 0.74], [0.052, 0.048, 0.1], "head", color=_muzzle, seg=12)
    w.blob([0, 0.81, 0.835], [0.022, 0.018, 0.016], "head", NOSE, 8)
    for s in (1, -1):
        P, N, I = _cone([s * 0.055, 0.92, 0.57], [s * 0.075, 1.02, 0.55], 0.035)
        w.add(P, N, I, "head", DARK)
        w.blob([s * 0.05, 0.87, 0.695], [0.016, 0.012, 0.008], "head", EYE, 8, outline=False)
        w.blob([s * 0.052, 0.871, 0.702], [0.006, 0.008, 0.003], "head", NOSE, 6, outline=False)
        w.blob([s * 0.07, 0.8, 0.62], [0.05, 0.06, 0.07], "head", "fur", 10)  # cheek ruff
    # tail: a full brush hanging back and down, darker tip
    pts = [[0, 0.68, -0.4], [0, 0.64, -0.52], [0, 0.55, -0.63], [0, 0.45, -0.7], [0, 0.36, -0.73]]
    P, N, _, I = tube(pts, [0.045, 0.06, 0.065, 0.055, 0.03], 10)
    w.add(P, N, I, "tail", np.where((P[:, 1] < 0.42)[:, None], np.asarray(hex2(DARK)), _fur(P, N)))
    w.blob([0, 0.36, -0.73], [0.03, 0.03, 0.03], "tail", DARK, 8)
    # legs. front: shoulder -> elbow -> wrist -> paw; hind: hip -> stifle -> hock -> paw
    joints = {}
    for s, S in ((1, "L"), (-1, "R")):
        x = s * 0.095
        sh, el, wr, paw = [x, 0.6, 0.28], [x, 0.36, 0.24], [x, 0.12, 0.27], [x, 0.03, 0.31]
        w.limb(sh, el, 0.065, 0.045, f"legF{S}")
        w.limb(el, wr, 0.042, 0.03, f"shinF{S}", color=_leg)
        w.limb(wr, [x, 0.04, 0.29], 0.03, 0.028, f"footF{S}", color=_leg)
        w.blob(paw, [0.035, 0.025, 0.05], f"footF{S}", BELLY, 10)
        hp, st, hk, hpaw = [x, 0.6, -0.3], [x, 0.38, -0.2], [x, 0.17, -0.36], [x, 0.03, -0.31]
        w.limb(hp, st, 0.08, 0.05, f"legB{S}")
        w.limb(st, hk, 0.045, 0.03, f"shinB{S}", color=_leg)
        w.limb(hk, [x, 0.04, -0.33], 0.03, 0.026, f"footB{S}", color=_leg)
        w.blob(hpaw, [0.033, 0.024, 0.048], f"footB{S}", BELLY, 10)
        joints.update({f"legF{S}": sh, f"shinF{S}": el, f"footF{S}": wr,
                       f"legB{S}": hp, f"shinB{S}": st, f"footB{S}": hk})
    joints.update(body=[0, 0.62, 0.0], head=[0, 0.8, 0.52], tail=[0, 0.68, -0.4])
    piv = np.array([joints[n] for n, _ in PARTS], float)
    w.mesh.rig = dict(parts=PARTS, pivots=piv, vertexPart=w.vpart, caps=[(n, None) for n, _ in PARTS[3:]])
    w.mesh.lod_parts = len(w.mesh.parts)
    print(f"  {w.mesh.name}: {w.mesh.tris()} tris")
    return w.mesh, w.items


def _muzzle(P, N):
    return _fur(P, N, top=FLANK, side=BELLY, under=BELLY)


def _leg(P, N):
    return _fur(P, N, top=FLANK, side="#a49c96", under=BELLY)


BEASTS = {"wolf": wolf}

"""Quadrupeds for the rigid-part rig. A beast can't reuse the human base body, so it is modelled
procedurally from soft rounded pieces (the same toon language: flat colour areas with a painted
back-to-belly gradient, ink outline, no texture detail), one closed piece per rig part, overlapping at
the joints: every leg segment starts with a ball the size of the segment above, so bending opens no gap.

Space as the characters: metres, standing at the origin on the ground, +Y up, facing +Z (the way the
generator's characters face), left = +X.

    wolf    body (root): head, tail, legFL -> shinFL -> footFL (and FR, BL, BR)          15 parts
    deer    body: head, tail, legFL -> shinFL (and FR, BL, BR)                          11 parts
    boar    body: head, tail, legFL -> shinFL (and FR, BL, BR)                          11 parts
    rabbit  body: head, tail, legFL, legFR, legBL -> footBL, legBR -> footBR             9 parts
    crow    body: head -> beak, tail, wingL, wingR, legL, legR                           8 parts
The wildlife is the wolf's language at lower poly (5-10k triangles less): grazers and small game are many.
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
    def __init__(self, name, parts=None):
        self.mesh, self.items, self.vpart = Mesh(name), [], []
        self.parts = parts or PARTS
        self.part = {n: i for i, (n, _) in enumerate(self.parts)}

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
        part = np.full(len(P), self.part[part], np.uint8)
        self.vpart.append(part)
        self.items.append(dict(P=P, N=N, UV=UV, I=I, img=rig.white(), C=col, outline=outline, face=False,
                               part=part))

    def finish(self, joints, caps_from=3):
        piv = np.array([joints[n] for n, _ in self.parts], float)
        self.mesh.rig = dict(parts=self.parts, pivots=piv, vertexPart=self.vpart,
                             caps=[(n, None) for n, _ in self.parts[caps_from:]])
        self.mesh.lod_parts = len(self.mesh.parts)
        print(f"  {self.mesh.name}: {self.mesh.tris()} tris, {len(self.parts)} parts")
        return self.mesh, self.items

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


# ---------------------------------------------------------------- wildlife

LEG4 = [("body", -1), ("head", 0), ("tail", 0)]
for _side in ("FL", "FR", "BL", "BR"):
    LEG4 += [(f"leg{_side}", 0), (f"shin{_side}", len(LEG4))]


def _paint(top, side, under):
    return lambda P, N: _fur(P, N, top=top, side=side, under=under)


def deer():
    """A red deer stag: ~1.05 m at the shoulder, slender legs, white rump, branching antlers."""
    fur = _paint("#7a4e2e", "#9a6438", "#e6d8c2")
    leg = _paint("#8a5a34", "#9a6a44", "#d8c8b0")
    w = _Beast("deer", LEG4)
    w.blob([0, 1.0, 0.02], [0.17, 0.2, 0.5], "body", fur, 14)
    w.blob([0, 0.98, 0.32], [0.18, 0.24, 0.2], "body", fur, 12)
    w.blob([0, 1.0, -0.34], [0.17, 0.18, 0.18], "body", fur, 12)
    w.blob([0, 0.98, -0.5], [0.1, 0.12, 0.05], "body", "#efe6d6", 8)  # rump patch
    # the neck goes with the head (pivot at its base), so a graze can reach the ground
    P, N, _, I = tube([[0, 1.0, 0.34], [0, 1.05, 0.4], [0, 1.22, 0.52], [0, 1.4, 0.6]], [0.11, 0.1, 0.085, 0.07], 10)
    w.add(P, N, I, "head", fur)
    w.blob([0, 1.46, 0.66], [0.075, 0.075, 0.11], "head", fur, 12)
    w.blob([0, 1.4, 0.8], [0.045, 0.045, 0.09], "head", _paint("#9a6438", "#b07a4a", "#e6d8c2"), 10)
    w.blob([0, 1.39, 0.885], [0.024, 0.02, 0.016], "head", NOSE, 6)
    for s in (1, -1):
        P, N, I = _cone([s * 0.05, 1.5, 0.6], [s * 0.15, 1.55, 0.58], 0.035)
        w.add(P, N, I, "head", "#8a5a34")
        w.blob([s * 0.055, 1.48, 0.72], [0.013, 0.012, 0.008], "head", NOSE, 6, outline=False)
        # antlers: a beam sweeping up and back with three tines
        beam = [[s * 0.04, 1.53, 0.64], [s * 0.12, 1.68, 0.6], [s * 0.2, 1.84, 0.52], [s * 0.24, 1.98, 0.46]]
        P, N, _, I = tube(beam, [0.016, 0.014, 0.011, 0.007], 6)
        w.add(P, N, I, "head", "#d8c8a8")
        for b, tip in ((beam[0], [s * 0.08, 1.6, 0.76]), (beam[1], [s * 0.17, 1.78, 0.7]),
                       (beam[2], [s * 0.3, 1.94, 0.6])):
            P, N, _, I = tube([b, tip], [0.01, 0.005], 5)
            w.add(P, N, I, "head", "#d8c8a8")
    P, N, _, I = tube([[0, 1.06, -0.5], [0, 1.0, -0.56], [0, 0.94, -0.57]], [0.03, 0.035, 0.02], 7)
    w.add(P, N, I, "tail", "#7a4e2e")
    joints = dict(body=[0, 0.98, 0.0], head=[0, 1.04, 0.38], tail=[0, 1.06, -0.5])
    for s, S in ((1, "L"), (-1, "R")):
        x = s * 0.1
        for F, top, knee, hoof, r in (("F", [x, 0.95, 0.34], [x, 0.5, 0.3], [x, 0.03, 0.33], 0.06),
                                      ("B", [x, 0.98, -0.34], [x, 0.56, -0.26], [x, 0.03, -0.4], 0.075)):
            w.limb(top, knee, r, 0.035, f"leg{F}{S}", fur)
            w.limb(knee, hoof, 0.03, 0.02, f"shin{F}{S}", leg, seg=8)
            w.blob(hoof, [0.024, 0.03, 0.035], f"shin{F}{S}", "#2a2420", 8)
            joints[f"leg{F}{S}"], joints[f"shin{F}{S}"] = top, knee
    return w.finish(joints)


def boar():
    """A wild boar: ~0.8 m at the shoulder, heavy forequarters with a bristle crest, short legs, tusks."""
    fur = _paint("#2e2620", "#4a3c30", "#6a5a4a")
    w = _Beast("boar", LEG4)
    w.blob([0, 0.58, 0.0], [0.24, 0.27, 0.5], "body", fur, 14)
    w.blob([0, 0.62, 0.28], [0.26, 0.3, 0.26], "body", fur, 12)
    P, N, _, I = tube([[0, 0.84, 0.42], [0, 0.9, 0.2], [0, 0.82, -0.1], [0, 0.72, -0.35]], [0.04, 0.07, 0.05, 0.02],
                      7)  # the bristle crest along the spine
    w.add(P, N, I, "body", "#1e1a16")
    w.blob([0, 0.56, 0.58], [0.16, 0.17, 0.2], "head", fur, 12)
    P, N, _, I = tube([[0, 0.5, 0.7], [0, 0.45, 0.84]], [0.1, 0.065], 10)
    w.add(P, N, I, "head", fur)
    w.blob([0, 0.44, 0.86], [0.066, 0.06, 0.02], "head", "#8a6a62", 10)  # snout disc
    for s in (1, -1):
        w.blob([s * 0.025, 0.445, 0.876], [0.01, 0.012, 0.006], "head", NOSE, 6, outline=False)
        P, N, _, I = tube([[s * 0.06, 0.44, 0.78], [s * 0.1, 0.48, 0.79], [s * 0.1, 0.53, 0.76]], [0.012, 0.009, 0.003],
                          5)  # tusk
        w.add(P, N, I, "head", "#efe6d2")
        P, N, I = _cone([s * 0.1, 0.66, 0.56], [s * 0.17, 0.75, 0.52], 0.04)
        w.add(P, N, I, "head", "#2e2620")
        w.blob([s * 0.1, 0.6, 0.7], [0.012, 0.012, 0.008], "head", "#1a1410", 6, outline=False)
    P, N, _, I = tube([[0, 0.66, -0.48], [0, 0.6, -0.55], [0, 0.5, -0.57]], [0.015, 0.012, 0.01], 5)
    w.add(P, N, I, "tail", "#2e2620")
    w.blob([0, 0.49, -0.57], [0.025, 0.04, 0.025], "tail", "#1e1a16", 6)
    joints = dict(body=[0, 0.58, 0.0], head=[0, 0.62, 0.48], tail=[0, 0.66, -0.48])
    for s, S in ((1, "L"), (-1, "R")):
        x = s * 0.13
        for F, top, knee, hoof, r in (("F", [x, 0.45, 0.32], [x, 0.22, 0.3], [x, 0.03, 0.33], 0.075),
                                      ("B", [x, 0.48, -0.32], [x, 0.24, -0.3], [x, 0.03, -0.34], 0.085)):
            w.limb(top, knee, r, 0.05, f"leg{F}{S}", fur, seg=8)
            w.limb(knee, hoof, 0.045, 0.035, f"shin{F}{S}", fur, seg=8)
            w.blob(hoof, [0.035, 0.03, 0.045], f"shin{F}{S}", "#1a1410", 8)
            joints[f"leg{F}{S}"], joints[f"shin{F}{S}"] = top, knee
    return w.finish(joints)


RABBIT = [("body", -1), ("head", 0), ("tail", 0), ("legFL", 0), ("legFR", 0), ("legBL", 0), ("footBL", 5),
          ("legBR", 0), ("footBR", 7)]


def rabbit():
    """A brown hare-ish rabbit sitting up: ~0.3 m tall at rest, long ears, cotton tail, big hind feet."""
    fur = _paint("#6e5e4c", "#8a7a66", "#efe8dc")
    w = _Beast("rabbit", RABBIT)
    w.blob([0, 0.13, -0.02], [0.085, 0.1, 0.13], "body", fur, 12)
    w.blob([0, 0.17, 0.07], [0.07, 0.08, 0.07], "body", fur, 10)
    w.blob([0, 0.24, 0.12], [0.055, 0.055, 0.065], "head", fur, 12)
    w.blob([0, 0.225, 0.175], [0.025, 0.022, 0.02], "head", _paint("#8a7a66", "#a89884", "#efe8dc"), 8)
    w.blob([0, 0.232, 0.193], [0.009, 0.007, 0.005], "head", "#c88a8a", 6, outline=False)
    for s in (1, -1):
        P, N, _, I = tube([[s * 0.02, 0.28, 0.1], [s * 0.035, 0.36, 0.08], [s * 0.04, 0.42, 0.05]],
                          [0.018, 0.02, 0.008], 7)  # long ears
        P[:, 2] = 0.08 + (P[:, 2] - 0.08) * 0.45  # flattened front to back
        w.add(P, N, I, "head", "#7a6a56")
        w.blob([s * 0.04, 0.25, 0.15], [0.012, 0.013, 0.008], "head", NOSE, 6, outline=False)
    w.blob([0, 0.13, -0.15], [0.035, 0.035, 0.03], "tail", "#f2eee6", 8)
    joints = dict(body=[0, 0.13, 0.0], head=[0, 0.21, 0.1], tail=[0, 0.13, -0.14])
    for s, S in ((1, "L"), (-1, "R")):
        x = s * 0.04
        w.limb([x, 0.12, 0.08], [x, 0.02, 0.1], 0.02, 0.015, f"legF{S}", fur, seg=7)
        w.blob([x, 0.012, 0.11], [0.016, 0.012, 0.022], f"legF{S}", "#efe8dc", 6)
        w.blob([s * 0.06, 0.08, -0.05], [0.04, 0.06, 0.07], f"legB{S}", fur, 10)  # haunch
        w.limb([s * 0.065, 0.03, -0.08], [s * 0.065, 0.015, 0.04], 0.02, 0.016, f"footB{S}", fur, seg=7)
        joints[f"legF{S}"], joints[f"legB{S}"], joints[f"footB{S}"] = [x, 0.12, 0.08], [s * 0.06, 0.1, -0.03], \
            [s * 0.065, 0.03, -0.08]
    return w.finish(joints)


CROW = [("body", -1), ("head", 0), ("beak", 1), ("tail", 0), ("wingL", 0), ("wingR", 0), ("legL", 0), ("legR", 0)]


def crow():
    """A carrion crow standing: ~0.45 m beak to tail, folded wings, glossy black with a blue sheen."""
    gloss = _paint("#2a2c3e", "#1e1c24", "#16151a")
    w = _Beast("crow", CROW)
    w.blob([0, 0.19, -0.01], [0.065, 0.07, 0.12], "body", gloss, 12)
    w.blob([0, 0.215, 0.08], [0.055, 0.06, 0.06], "body", gloss, 10)
    w.blob([0, 0.27, 0.12], [0.045, 0.045, 0.05], "head", gloss, 10)
    P, N, _, I = tube([[0, 0.268, 0.16], [0, 0.262, 0.2], [0, 0.255, 0.225]], [0.016, 0.01, 0.002], 6)
    w.add(P, N, I, "beak", "#2a2a2e")
    for s in (1, -1):
        w.blob([s * 0.032, 0.28, 0.14], [0.008, 0.008, 0.006], "head", "#0c0b0e", 6, outline=False)
        # folded wing: a flattened teardrop along the flank, tips crossing over the tail
        P, N, _, I = ellipsoid(np.array([s * 0.055, 0.2, -0.03]), [0.018, 0.055, 0.15], 10, 0)
        P[:, 1] += (P[:, 2] + 0.03) * 0.25
        w.add(P, N, I, f"wing{'L' if s > 0 else 'R'}", _paint("#30324a", "#1e1c24", "#18171c"))
        x = s * 0.025
        P, N, _, I = tube([[x, 0.14, 0.0], [x, 0.075, 0.01], [x, 0.01, 0.02]], [0.007, 0.005, 0.005], 5)
        w.add(P, N, I, f"leg{'L' if s > 0 else 'R'}", "#26242a")
        for a in (-0.5, 0, 0.5, math.pi):  # toes
            d = np.array([math.sin(a), 0, math.cos(a)])
            P, N, _, I = tube([[x, 0.008, 0.02], [x, 0.006, 0.02] + d * 0.035], [0.004, 0.003], 4)
            w.add(P, N, I, f"leg{'L' if s > 0 else 'R'}", "#26242a")
    P, N, _, I = ellipsoid(np.array([0, 0.19, -0.18]), [0.04, 0.012, 0.09], 8, 0)  # tail fan
    w.add(P, N, I, "tail", gloss)
    joints = dict(body=[0, 0.19, 0.0], head=[0, 0.25, 0.1], beak=[0, 0.268, 0.16], tail=[0, 0.19, -0.1],
                  wingL=[0.05, 0.23, 0.08], wingR=[-0.05, 0.23, 0.08], legL=[0.025, 0.14, 0.0],
                  legR=[-0.025, 0.14, 0.0])
    return w.finish(joints)


def horse():
    """A bay riding horse: ~1.55 m at the withers, long arched neck and legs, black mane, tail and points.

    The neck goes with the head (pivot at its base) so it can be posed grazing or held up. Built on the
    wolf's part list: four legs with shin and foot, so the rig can bend a gallop instead of sliding a
    rigid body."""
    coat = _paint("#5e3a24", "#7c4b2c", "#94603a")
    flank = _paint("#6b4229", "#8a5533", "#a06a42")
    point = _paint("#241b15", "#241b15", "#33261c")   # black points: lower legs, mane, tail
    blaze = _paint("#d8d0c2", "#e2dbce", "#efe8dc")
    w = _Beast("horse")

    def narrow(path, radii, segs, sx):
        """A tube squashed across X: a neck is deep front-to-back but narrow side-to-side."""
        P, N, _, I = tube(path, radii, segs)
        P[:, 0] *= sx
        N[:, 0] /= sx
        N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-8)
        return P, N, I

    # barrel: one long ribcage, a belly tucked inside it, and withers and croup sharing the back line
    w.blob([0, 1.06, 0.00], [0.30, 0.31, 0.62], "body", coat, 18)
    w.blob([0, 0.87, 0.02], [0.26, 0.17, 0.52], "body", flank, 14)
    w.blob([0, 1.28, 0.34], [0.26, 0.17, 0.32], "body", coat, 14)   # withers and shoulder
    w.blob([0, 1.16, -0.56], [0.29, 0.23, 0.24], "body", coat, 16)  # croup
    for s in (1, -1):
        w.blob([s * 0.19, 1.03, -0.50], [0.15, 0.21, 0.23], "body", coat, 12)  # haunch
        w.blob([s * 0.13, 1.18, 0.28], [0.14, 0.15, 0.21], "body", coat, 10)   # shoulder
    # neck: tall and arched, deep but narrow, into a small head with a straight muzzle
    w.add(*narrow([[0, 1.40, 0.48], [0, 1.54, 0.60], [0, 1.69, 0.70], [0, 1.83, 0.79]],
                  [0.23, 0.19, 0.15, 0.105], 14, 0.68), "head", coat)
    w.blob([0, 1.91, 0.87], [0.095, 0.125, 0.15], "head", coat, 14)    # skull
    w.blob([0, 1.83, 0.98], [0.085, 0.095, 0.125], "head", coat, 12)   # jaw
    w.add(*narrow([[0, 1.87, 0.98], [0, 1.82, 1.11], [0, 1.77, 1.23]],
                  [0.078, 0.062, 0.052], 12, 0.82), "head", coat)
    w.blob([0, 1.76, 1.27], [0.053, 0.046, 0.030], "head", point, 10)  # muzzle
    P, N, _, I = tube([[0, 1.99, 0.81], [0, 1.95, 0.93], [0, 1.86, 1.06], [0, 1.79, 1.22]],
                      [0.026, 0.028, 0.021, 0.012], 6)
    w.add(P, N, I, "head", blaze)                                       # blaze
    for s in (1, -1):
        w.blob([s * 0.037, 1.78, 1.28], [0.012, 0.010, 0.007], "head", NOSE, 6, outline=False)
        P, N, I = _cone([s * 0.052, 2.00, 0.82], [s * 0.072, 2.12, 0.77], 0.029)
        w.add(P, N, I, "head", coat)                                    # ear
        w.blob([s * 0.092, 1.93, 0.92], [0.018, 0.014, 0.010], "head", NOSE, 8, outline=False)
        w.blob([s * 0.098, 1.932, 0.928], [0.005, 0.008, 0.003], "head", "#d8c8b0", 6, outline=False)
    # mane: four strands off the crest so it reads as hair, not a fin; the forelock over the blaze
    for k in range(3):
        P, N, _, I = tube([[0, 1.55 + k * 0.012, 0.43 + k * 0.02], [0, 1.66 + k * 0.012, 0.54 + k * 0.02],
                           [0, 1.78 + k * 0.012, 0.65 + k * 0.02], [0, 1.90 + k * 0.012, 0.76 + k * 0.02]],
                          [0.032, 0.042, 0.036, 0.018], 6)
        P[:, 0] += (k - 1) * 0.016
        w.add(P, N, I, "head", point)
    w.blob([0, 1.99, 0.82], [0.048, 0.052, 0.048], "head", point, 8)
    # tail: a dock then three falls of hair down past the hocks
    P, N, _, I = tube([[0, 1.30, -0.78], [0, 1.20, -0.88], [0, 1.06, -0.95]], [0.05, 0.06, 0.05], 8)
    w.add(P, N, I, "tail", point)
    for dx in (-0.022, 0.022, 0.0):
        P, N, _, I = tube([[0, 1.12, -0.93], [dx, 0.96, -1.00], [dx * 1.5, 0.74, -0.99],
                           [dx * 1.8, 0.56, -0.93], [dx * 2.0, 0.44, -0.87]],
                          [0.05, 0.072, 0.068, 0.048, 0.018], 8)
        w.add(P, N, I, "tail", point)
    joints = dict(body=[0, 1.06, 0.0], head=[0, 1.40, 0.48], tail=[0, 1.30, -0.78])
    # legs: shoulder -> elbow -> knee -> fetlock -> hoof, and hip -> stifle -> hock -> fetlock -> hoof.
    # Every limb ends in a ball at the next joint, and the hoof overlaps that ball so nothing floats.
    for s, S in ((1, "L"), (-1, "R")):
        x = s * 0.19
        w.limb([x, 1.16, 0.42], [x, 0.84, 0.40], 0.10, 0.068, f"legF{S}", coat)
        w.limb([x, 0.84, 0.40], [x, 0.50, 0.40], 0.062, 0.042, f"shinF{S}", flank)
        w.limb([x, 0.50, 0.40], [x, 0.15, 0.40], 0.038, 0.032, f"footF{S}", point)
        w.blob([x, 0.075, 0.405], [0.045, 0.070, 0.052], f"footF{S}", "#1b1613", 8)
        joints.update({f"legF{S}": [x, 1.16, 0.42], f"shinF{S}": [x, 0.84, 0.40],
                       f"footF{S}": [x, 0.50, 0.40]})
        hx = s * 0.20
        w.limb([hx, 1.18, -0.46], [hx, 0.82, -0.34], 0.125, 0.080, f"legB{S}", coat)
        w.limb([hx, 0.82, -0.34], [hx, 0.48, -0.54], 0.075, 0.042, f"shinB{S}", flank)
        w.limb([hx, 0.48, -0.54], [hx, 0.15, -0.48], 0.040, 0.032, f"footB{S}", point)
        w.blob([hx, 0.075, -0.475], [0.045, 0.070, 0.052], f"footB{S}", "#1b1613", 8)
        joints.update({f"legB{S}": [hx, 1.18, -0.46], f"shinB{S}": [hx, 0.82, -0.34],
                       f"footB{S}": [hx, 0.48, -0.54]})
    return w.finish(joints, caps_from=3)


BEASTS = {"wolf": wolf, "deer": deer, "boar": boar, "rabbit": rabbit, "crow": crow, "horse": horse}

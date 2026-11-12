"""Quadrupeds and a bird for the rigid-part rig.

The four big animals (wolf, deer, boar, horse) come from CC0 GLBs converted by beastsrc.py: a real
skeleton gives them a real silhouette, which a lofted approximation cannot match at this triangle budget.
The small ones (rabbit, crow) stay procedural here - they are built from few enough triangles that the
loft language reads cleanly, and no CC0 source of the right shape is available. Both paths emit the same
rig contract, so rig.json, verify_rig.py, lod.py and the engine treat them identically.

A procedural beast is modelled in the same toon language as the characters: flat colour areas with a
painted back-to-belly gradient, ink outline, no texture detail, one closed piece per rig part.

Every form is a **loft**: a closed surface swept along a spine through elliptical (or superelliptical) cross
sections of varying width, height and squareness, with rounded ends. That is what makes an animal read as one
mass instead of a pile of balloons: the shoulder is a station the body swells through, the belly is a station
it tucks under, and the flank is one continuous surface between them. Limbs are lofts too, from a thick joint
to a slim one, so a leg has a haunch at the top and a cannon bone at the bottom.

Space as the characters: metres, standing at the origin on the ground, +Y up, facing +Z (the way the
generator's characters face), left = +X.

    wolf, deer, boar, horse   beastsrc.py (CC0), 15 parts:
                              body (root): head, tail, legFL -> shinFL -> footFL (and FR, BL, BR)
    rabbit  body: head, tail, legFL, legFR, legBL -> footBL, legBR -> footBR             9 parts
    crow    body: head -> beak, tail, wingL, wingR, legL, legR                           8 parts

The wildlife is the wolf's language at lower poly: grazers and small game are many.
"""
import math

import numpy as np

from anime import hex2
import rig
from common import Mesh

PARTS = [("body", -1), ("head", 0), ("tail", 0)]
for _leg in ("FL", "FR", "BL", "BR"):
    PARTS += [(f"leg{_leg}", 0), (f"shin{_leg}", len(PARTS)), (f"foot{_leg}", len(PARTS) + 1)]
PART = {n: i for i, (n, _) in enumerate(PARTS)}

NOSE, EYE = "#1a161a", "#e8b34a"


# ---------------------------------------------------------------- colour

def _fur(P, N, top, side, under):
    """Painted gradient: the saddle on top, the flanks, the light underside (by the normal's height)."""
    ny = N[:, 1]
    t_top = np.clip((ny - 0.3) / 0.45, 0, 1)[:, None]
    t_low = np.clip((-ny - 0.1) / 0.5, 0, 1)[:, None]
    c = np.asarray(hex2(side)) * (1 - t_top) + np.asarray(hex2(top)) * t_top
    return c * (1 - t_low) + np.asarray(hex2(under)) * t_low


def _paint(top, side, under, *zones):
    """A `_fur` gradient plus flat zones painted over it: zones are (mask(P, N), colour), applied in order.
    That is how a wolf gets a cream muzzle, dark socks and a black tail tip over its own fur gradient."""
    def f(P, N):
        c = _fur(P, N, top, side, under)
        for mask, col in zones:
            m = mask(P, N)
            if m.any():
                c = np.where(m[:, None], np.asarray(hex2(col) if isinstance(col, str) else col), c)
        return c
    return f


def _fy(bottom, top, y0, y1):
    """A vertical gradient by world height (not by normal): limbs, muzzles and tails, which are all
    near-vertical tubes where a normal-based gradient would band at every joint ball."""
    b, t = np.asarray(hex2(bottom)), np.asarray(hex2(top))
    return lambda P, N: b + (t - b) * np.clip((P[:, 1] - y0) / max(y1 - y0, 1e-6), 0, 1)[:, None]


def _y_below(y):
    return lambda P, N: P[:, 1] < y


def _z_beyond(z):
    return lambda P, N: P[:, 2] > z


def _box(lo, hi):
    lo, hi = np.asarray(lo, float), np.asarray(hi, float)
    return lambda P, N: ((P > lo) & (P < hi)).all(1)


# ---------------------------------------------------------------- geometry

def _frames(path):
    """A tangent, a side and an up vector per point of a spine, the side carried along (parallel transport)
    so a twisting path does not spin its cross sections."""
    path = np.asarray(path, float)
    n = len(path)
    tan = np.zeros_like(path)
    for i in range(n):
        d = path[min(i + 1, n - 1)] - path[max(i - 1, 0)]
        tan[i] = d / max(np.linalg.norm(d), 1e-9)
    up = np.array([0.0, 1.0, 0.0])
    if abs(tan[0] @ up) > 0.9:
        up = np.array([0.0, 0.0, 1.0])
    right = np.cross(up, tan[0])
    right /= max(np.linalg.norm(right), 1e-9)
    out = []
    for i in range(n):
        right = right - tan[i] * float(right @ tan[i])
        nl = np.linalg.norm(right)
        if nl < 1e-6:  # the spine turned along the old side: take any perpendicular
            alt = np.array([0.0, 1.0, 0.0]) if abs(tan[i][1]) < 0.9 else np.array([1.0, 0.0, 0.0])
            right = np.cross(alt, tan[i])
            nl = np.linalg.norm(right)
        right /= nl
        out.append((tan[i], right, np.cross(tan[i], right)))
    return out


def _smooth_normals(P, I):
    """Area-weighted vertex normals from the triangles: one smooth surface, no seams to hide."""
    n = np.zeros_like(P)
    tri = np.asarray(I).reshape(-1, 3)
    fn = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
    for k in range(3):
        np.add.at(n, tri[:, k], fn)
    nl = np.linalg.norm(n, axis=1, keepdims=True)
    n = np.where(nl > 1e-12, n / np.maximum(nl, 1e-12), np.array([0.0, 0.0, 1.0]))
    return n


def loft(stations, segs=14, power=2.0, cap0=2, cap1=2, right0=None):
    """Sweep a closed surface through `stations`: a list of (center, rx, ry) or (center, rx, ry, power).
    rx runs along the local side, ry along the local up; power p makes the section square-ish (>2) or
    diamond-ish (<2). `cap0`/`cap1` are how many rings each rounded end is made of (0 = flat end).
    -> (P, N, I) with outward smooth normals."""
    st = []
    for s in stations:
        st.append((np.asarray(s[0], float), float(s[1]), float(s[2]), float(s[3]) if len(s) > 3 else float(power)))
    path = [s[0] for s in st]
    fr = _frames(path)
    if right0 is not None:
        r0 = np.asarray(right0, float)
        r0 = r0 - fr[0][0] * float(r0 @ fr[0][0])
        fr[0] = (fr[0][0], r0 / np.linalg.norm(r0), np.cross(fr[0][0], r0 / np.linalg.norm(r0)))
        for i in range(1, len(fr)):  # carry the chosen side along the rest of the spine
            t, r, _ = fr[i]
            r = r - t * float(r @ t)
            fr[i] = (t, r / np.linalg.norm(r), np.cross(t, r / np.linalg.norm(r)))

    def ring(c, r, u, rx, ry, p):
        pts = []
        for k in range(segs):
            a = 2 * math.pi * k / segs
            ca, sa = math.cos(a), math.sin(a)
            x = math.copysign(abs(ca) ** (2.0 / p), ca) * rx
            y = math.copysign(abs(sa) ** (2.0 / p), sa) * ry
            pts.append(c + r * x + u * y)
        return np.array(pts)

    rings, poles = [], []
    c0, rx0, ry0, p0 = st[0]
    t0, r0, u0 = fr[0]
    R0 = 0.5 * (rx0 + ry0)
    if cap0:
        poles.append(c0 - t0 * R0)
    for k in range(cap0, 0, -1):
        ph = 0.5 * math.pi * k / (cap0 + 1)
        rings.append(ring(c0 - t0 * (R0 * math.sin(ph)), r0, u0, rx0 * math.cos(ph), ry0 * math.cos(ph), p0))
    for (c, rx, ry, p), (t, r, u) in zip(st, fr):
        rings.append(ring(c, r, u, rx, ry, p))
    c1, rx1, ry1, p1 = st[-1]
    t1, r1, u1 = fr[-1]
    R1 = 0.5 * (rx1 + ry1)
    for k in range(1, cap1 + 1):
        ph = 0.5 * math.pi * k / (cap1 + 1)
        rings.append(ring(c1 + t1 * (R1 * math.sin(ph)), r1, u1, rx1 * math.cos(ph), ry1 * math.cos(ph), p1))
    if cap1:
        poles.append(c1 + t1 * R1)

    P, I = [], []
    base = 0
    for p in poles[:1]:
        P.append(p)
    for R in rings:
        P += list(R)
    if cap1:
        P.append(poles[1])
    end = len(P) - 1
    n0 = 1 if cap0 else 0
    for i in range(len(rings) - 1):
        a0, b0 = n0 + i * segs, n0 + (i + 1) * segs
        for k in range(segs):
            k1 = (k + 1) % segs
            I += [a0 + k, a0 + k1, b0 + k1, a0 + k, b0 + k1, b0 + k]
    if cap0:
        for k in range(segs):
            I += [0, 1 + (k + 1) % segs, 1 + k]
    if cap1:
        last = n0 + (len(rings) - 1) * segs
        for k in range(segs):
            I += [last + k, last + (k + 1) % segs, end]
    P = np.array(P)
    I = np.array(I)
    del base
    return P, _smooth_normals(P, I), I


def _prof(stations):
    """Loft stations from (x, z, back_y, belly_y, rx): a body sculpted by its top and bottom lines, which
    is how a torso reads (the chest drops, the loin tucks up) far more than by a centre and a radius."""
    return [((x, 0.5 * (back + belly), z), rx, 0.5 * (back - belly)) for (x, z, back, belly, rx) in stations]


def _spine(pts, radii):
    """Stations from a list of (x, y, z) centres and matching circular radii."""
    return [(p, r, r) for p, r in zip(pts, radii)]


def _limb(a, b, ra, rb, segs=10, power=2.0, mid=1.0, flat=1.0, n=4):
    """A tapered segment between two joints: thick at the top, slim at the bottom, with a bulge midway
    (`mid` > 1 fills a haunch). `flat` < 1 makes the section narrower across than front-to-back, so a leg
    is a blade of muscle rather than a pipe. Both ends round off into the joint."""
    a, b = np.asarray(a, float), np.asarray(b, float)
    st = []
    for i in range(n + 1):
        t = i / n
        r = ra + (rb - ra) * t
        r *= 1.0 + (mid - 1.0) * math.sin(math.pi * t) ** 0.8
        st.append((a + (b - a) * t, r * flat, r, power))
    return loft(st, segs=segs)


class _Beast:
    def __init__(self, name, parts=None):
        self.mesh, self.items, self.vpart = Mesh(name), [], []
        self.parts = parts or PARTS
        self.part = {n: i for i, (n, _) in enumerate(self.parts)}

    def add(self, P, N, I, part, color, outline=True):
        """color: a hex string, per-vertex (n, 3) sRGB, or a function of (P, N)."""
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
            col = np.tile(hex2(color), (len(P), 1))
        else:
            col = np.broadcast_to(np.asarray(color, float), (len(P), 3))
        UV = np.zeros((len(P), 2)) + 0.5
        self.mesh.add(P, N, UV, I, "anime_white", color=col, rough=1.0, wind=0.0, metal=0.0,
                      outline=1.0 if outline else 0.0)
        part_i = np.full(len(P), self.part[part], np.uint8)
        self.vpart.append(part_i)
        self.items.append(dict(P=P, N=N, UV=UV, I=I, img=rig.white(), C=col, outline=outline, face=False,
                               part=part_i))

    def finish(self, joints, caps_from=3):
        piv = np.array([joints[n] for n, _ in self.parts], float)
        self.mesh.rig = dict(parts=self.parts, pivots=piv, vertexPart=self.vpart,
                             caps=[(n, None) for n, _ in self.parts[caps_from:]])
        self.mesh.lod_parts = len(self.mesh.parts)
        print(f"  {self.mesh.name}: {self.mesh.tris()} tris, {len(self.parts)} parts")
        return self.mesh, self.items

    def shapen(self, stations, part, color, segs=14, power=2.0, cap0=2, cap1=2, right0=None, outline=True):
        """A lofted body form in this beast's language."""
        P, N, I = loft(stations, segs=segs, power=power, cap0=cap0, cap1=cap1, right0=right0)
        self.add(P, N, I, part, color, outline)
        return P, N, I

    def blob(self, c, r, part, color, seg=10, outline=True):
        c = np.asarray(c, float)
        P, N, I = loft([((c - [0, 0, 1e-4]), r[2] * 0.2, r[1] * 0.2),
                        (c, r[2], r[1]),
                        ((c + [0, 0, 1e-4]), r[2] * 0.2, r[1] * 0.2)], segs=seg)
        if r[0] != r[2]:
            P[:, 0] *= r[0] / r[2]
            N = _smooth_normals(P, I)
        self.add(P, N, I, part, color, outline)

    def limb(self, a, b, ra, rb, part, color, segs=10, mid=1.0, power=2.0, flat=1.0, cap=True):
        P, N, I = _limb(a, b, ra, rb, segs=segs, power=power, mid=mid, flat=flat)
        self.add(P, N, I, part, color)
        if cap:  # the ball that fills the joint when the segment above bends
            self.blob(a, [ra * 0.95, ra * 1.05, ra * 0.95], part, color, seg=segs)

    def hoof(self, c, rx, ry, rz, part, color, power=3.2):
        """A squared-off foot: a short superelliptical column closed at both ends."""
        c = np.asarray(c, float)
        P, N, I = loft([((c - [0, rz * 0.55, 0]), rx * 0.8, ry * 0.8, power),
                        ((c + [0, rz * 0.2, 0]), rx, ry, power),
                        ((c + [0, rz * 0.55, 0]), rx * 0.86, ry * 0.86, power)], segs=10, cap0=1, cap1=1)
        self.add(P, N, I, part, color)

    def eye(self, c, r, part, iris, pupil="#100d12", glint="#ffffff", flat=0.7):
        """An anime eye: a coloured iris bead pressed into the socket, a big pupil and a catch light.
        No ink outline on any of them (they are inside the outline hull)."""
        c = np.asarray(c, float)
        self.blob(c, [r * flat, r, r], part, iris, 8, outline=False)
        self.blob(c + [0, -r * 0.12, r * flat * 0.55], [r * flat * 0.55, r * 0.66, r * 0.66], part, pupil, 8,
                  outline=False)
        self.blob(c + [r * 0.2, r * 0.35, r * flat * 0.8], [r * 0.3, r * 0.3, r * 0.3], part, glint, 6,
                  outline=False)


# ---------------------------------------------------------------- wolf, deer, boar, horse

# These four are converted from CC0 GLBs (beastsrc.py): a real skeleton, so a real silhouette. The build
# downloads each GLB once into .cache/cc0 and the pack is reproducible from then on.
import beastsrc  # noqa: E402  (noqa: this import is the point of this section)


def wolf():
    """A grey timber wolf: 0.82 m at the withers (Quaternius animated wolf, CC0)."""
    return beastsrc.wolf()


def deer():
    """A red deer stag: 1.05 m at the shoulder (Quaternius animated stag, CC0)."""
    return beastsrc.deer()


def boar():
    """A wild boar: 0.8 m at the shoulder (Quaternius animated pig, CC0)."""
    return beastsrc.boar()


# ---------------------------------------------------------------- rabbit

RABBIT = [("body", -1), ("head", 0), ("tail", 0), ("legFL", 0), ("legFR", 0), ("legBL", 0), ("footBL", 5),
          ("legBR", 0), ("footBR", 7)]


def rabbit():
    """A hare sitting up: 0.3 m at the ear tips, a deep chest, long ears, big hind feet, a cotton tail."""
    fur = _paint("#6a5c4c", "#8a7c68", "#f0eade", (_y_below(0.10), "#e8e0d2"))
    w = _Beast("rabbit", RABBIT)
    w.shapen([((0, 0.115, -0.150), 0.055, 0.060),
              ((0, 0.135, -0.060), 0.088, 0.100),
              ((0, 0.150, 0.020), 0.092, 0.105),
              ((0, 0.165, 0.075), 0.078, 0.086),
              ((0, 0.190, 0.100), 0.060, 0.062)], "body", fur, segs=14, power=2.15)
    w.shapen([((0, 0.205, 0.100), 0.055, 0.052),
              ((0, 0.235, 0.120), 0.058, 0.056),
              ((0, 0.262, 0.135), 0.052, 0.050)], "head", fur, segs=12)
    w.shapen([((0, 0.258, 0.150), 0.040, 0.036),
              ((0, 0.252, 0.178), 0.032, 0.030),
              ((0, 0.248, 0.196), 0.022, 0.020)], "head", _paint("#8a7c68", "#a89a86", "#f0eade"), segs=10)
    w.blob([0, 0.250, 0.208], [0.012, 0.010, 0.008], "head", "#c88a8a", 6, outline=False)
    for s in (1, -1):
        # long ear: a blade up and slightly back, hollow-pink inside is not worth a second surface
        w.shapen([((s * 0.026, 0.285, 0.118), 0.030, 0.011),
                  ((s * 0.034, 0.335, 0.108), 0.032, 0.011),
                  ((s * 0.040, 0.395, 0.092), 0.026, 0.009),
                  ((s * 0.044, 0.440, 0.078), 0.012, 0.006),
                  ((s * 0.046, 0.462, 0.070), 0.003, 0.002)], "head",
                 _paint("#6a5c4c", "#8a7c68", "#e8e0d2", (lambda P, N: P[:, 1] > 0.30, "#8a7a66")),
                 segs=8, right0=(0, 0, 1))
        w.eye([s * 0.040, 0.252, 0.150], 0.016, "head", "#241c18")
        w.blob([s * 0.024, 0.244, 0.200], [0.008, 0.006, 0.005], "head", NOSE, 6, outline=False)
        # front paw, tucked up under the chin
        w.shapen([((s * 0.036, 0.150, 0.070), 0.020, 0.020),
                  ((s * 0.038, 0.095, 0.090), 0.017, 0.017),
                  ((s * 0.038, 0.045, 0.100), 0.014, 0.014)], f"legF{'L' if s > 0 else 'R'}", fur, segs=8)
        # haunch and long hind foot
        w.shapen([((s * 0.052, 0.145, -0.040), 0.052, 0.070),
                  ((s * 0.062, 0.100, -0.060), 0.056, 0.076),
                  ((s * 0.060, 0.055, -0.030), 0.040, 0.056),
                  ((s * 0.056, 0.025, 0.020), 0.028, 0.030)], f"legB{'L' if s > 0 else 'R'}", fur, segs=10)
        w.shapen([((s * 0.052, 0.022, 0.010), 0.024, 0.020),
                  ((s * 0.052, 0.018, 0.065), 0.022, 0.018),
                  ((s * 0.050, 0.016, 0.105), 0.016, 0.012),
                  ((s * 0.048, 0.014, 0.130), 0.008, 0.006)], f"footB{'L' if s > 0 else 'R'}",
                 _paint("#8a7c68", "#a89884", "#f0eade"), segs=8, right0=(0, 0, 1))
    w.shapen([((0, 0.150, -0.150), 0.030, 0.032),
              ((0, 0.150, -0.185), 0.036, 0.038),
              ((0, 0.148, -0.210), 0.014, 0.014)], "tail", "#f4f0e8", segs=10)
    joints = dict(body=[0, 0.140, 0.0], head=[0, 0.205, 0.100], tail=[0, 0.150, -0.150])
    for s, S in ((1, "L"), (-1, "R")):
        joints[f"legF{S}"] = [s * 0.036, 0.150, 0.070]
        joints[f"legB{S}"] = [s * 0.052, 0.145, -0.040]
        joints[f"footB{S}"] = [s * 0.052, 0.022, 0.010]
    return w.finish(joints, caps_from=9)


# ---------------------------------------------------------------- crow

CROW = [("body", -1), ("head", 0), ("beak", 1), ("tail", 0), ("wingL", 0), ("wingR", 0), ("legL", 0), ("legR", 0)]


def crow():
    """A carrion crow standing: 0.42 m from beak to tail, folded wings that cross over the tail, and the
    blue-green sheen of corvid plumage."""
    sheen = _paint("#2b3040", "#1d2028", "#15161c")
    wing = _paint("#333a4c", "#20232c", "#171820")
    w = _Beast("crow", CROW)
    w.shapen([((0, 0.190, -0.110), 0.040, 0.045),
              ((0, 0.205, -0.040), 0.060, 0.070),
              ((0, 0.210, 0.030), 0.062, 0.072),
              ((0, 0.222, 0.080), 0.050, 0.058),
              ((0, 0.240, 0.105), 0.040, 0.044)], "body", sheen, segs=14)
    w.shapen([((0, 0.252, 0.100), 0.040, 0.040),
              ((0, 0.272, 0.130), 0.042, 0.042),
              ((0, 0.280, 0.152), 0.034, 0.034)], "head", sheen, segs=12)
    # beak: a wedge, upper and lower mandible meeting at a fine tip
    w.shapen([((0, 0.276, 0.160), 0.022, 0.020),
              ((0, 0.270, 0.196), 0.016, 0.014),
              ((0, 0.264, 0.222), 0.008, 0.007),
              ((0, 0.261, 0.236), 0.002, 0.002)], "beak", "#2c2c32", segs=8)
    for s in (1, -1):
        w.eye([s * 0.030, 0.284, 0.150], 0.011, "head", "#1a1c22", glint="#e8e8f0")
        # folded wing: a long plate on the flank, tapering to a point past the tail base
        w.shapen([((s * 0.050, 0.240, 0.070), 0.028, 0.014),
                  ((s * 0.058, 0.222, 0.020), 0.040, 0.016),
                  ((s * 0.060, 0.208, -0.040), 0.044, 0.014),
                  ((s * 0.058, 0.196, -0.100), 0.036, 0.011),
                  ((s * 0.052, 0.188, -0.150), 0.020, 0.008),
                  ((s * 0.048, 0.184, -0.185), 0.006, 0.004)], "wing" + ("L" if s > 0 else "R"), wing,
                 segs=8, right0=(1, 0, 0))
        # primaries: three long blades crossing over the tail
        for i, (a, tip) in enumerate((((s * 0.050, 0.190, -0.120), (s * 0.026, 0.172, -0.230)),
                                      ((s * 0.046, 0.196, -0.100), (s * 0.018, 0.180, -0.240)),
                                      ((s * 0.042, 0.202, -0.080), (s * 0.010, 0.188, -0.235)))):
            w.shapen([(a, 0.010, 0.005), ((np.array(a) + np.array(tip)) * 0.5, 0.008, 0.004),
                      (tip, 0.002, 0.002)], "wing" + ("L" if s > 0 else "R"), wing, segs=5, right0=(1, 0, 0))
        # leg: thin shank with three toes and a back toe
        x = s * 0.022
        w.shapen([((x, 0.150, -0.005), 0.008, 0.008),
                  ((x, 0.100, 0.000), 0.006, 0.006),
                  ((x, 0.030, 0.008), 0.005, 0.005),
                  ((x, 0.014, 0.010), 0.005, 0.005)], "leg" + ("L" if s > 0 else "R"), "#25242a", segs=6)
        for a, ln in ((-0.55, 0.040), (0.0, 0.050), (0.55, 0.040), (math.pi, 0.028)):
            d = np.array([math.sin(a), 0, math.cos(a)]) * ln
            w.shapen(_spine([[x, 0.010, 0.010], [x, 0.007, 0.010] + d], [0.005, 0.002]),
                     "leg" + ("L" if s > 0 else "R"), "#25242a", segs=4)
    # tail: a flat fan, dark, held slightly down
    w.shapen([((0, 0.196, -0.120), 0.032, 0.012),
              ((0, 0.192, -0.170), 0.048, 0.010),
              ((0, 0.186, -0.220), 0.050, 0.008),
              ((0, 0.182, -0.250), 0.036, 0.005)], "tail", sheen, segs=8, right0=(1, 0, 0))
    joints = dict(body=[0, 0.20, 0.0], head=[0, 0.250, 0.095], beak=[0, 0.276, 0.160], tail=[0, 0.196, -0.120],
                  wingL=[0.050, 0.240, 0.070], wingR=[-0.050, 0.240, 0.070], legL=[0.022, 0.150, -0.005],
                  legR=[-0.022, 0.150, -0.005])
    return w.finish(joints, caps_from=3)


# ---------------------------------------------------------------- horse

def horse():
    """A bay riding horse: 1.55 m at the withers (Quaternius animated horse, CC0)."""
    return beastsrc.horse()


BEASTS = {"wolf": wolf, "deer": deer, "boar": boar, "rabbit": rabbit, "crow": crow, "horse": horse}

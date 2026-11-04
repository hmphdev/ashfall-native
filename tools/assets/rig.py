"""Rigid-part rigs: characters split into puppet parts that rotate about pivots (no skinning in the engine).

The generator labels every vertex it emits with a part (the dominant VRM bone, grouped as in PARTS);
generated pieces (hair pieces, garments, shoes) take the part of the nearest body vertex unless the
recipe code says otherwise. After the character is scaled into final space, joint caps (small closed
blobs hidden inside the limb at rest) are added at the shoulders, elbows, hips and knees; when a joint
bends, the cap fills the corner the rigid parts leave open. The cap takes the colour of the surface
around it, has no ink outline and does not move with the head or breath weights.

The manifest (rig.json) lists, per mesh: parts (name, parent index, pivot in final character space)
and vertexPart, one byte per vertex in Mesh.merged() order.
"""
import math

import numpy as np

# (name, parent name, humanoid bone whose joint is the pivot)
PARTS = [
    ("hips", None, "hips"),
    ("torso", "hips", "spine"),
    ("head", "torso", "neck"),
    ("upperarm_L", "torso", "leftUpperArm"),
    ("forearm_L", "upperarm_L", "leftLowerArm"),
    ("hand_L", "forearm_L", "leftHand"),
    ("upperarm_R", "torso", "rightUpperArm"),
    ("forearm_R", "upperarm_R", "rightLowerArm"),
    ("hand_R", "forearm_R", "rightHand"),
    ("thigh_L", "hips", "leftUpperLeg"),
    ("shin_L", "thigh_L", "leftLowerLeg"),
    ("foot_L", "shin_L", "leftFoot"),
    ("thigh_R", "hips", "rightUpperLeg"),
    ("shin_R", "thigh_R", "rightLowerLeg"),
    ("foot_R", "shin_R", "rightFoot"),
]
PART = {n: i for i, (n, _, _) in enumerate(PARTS)}
PARENT = [PART[p] if p else -1 for _, p, _ in PARTS]

# humanoid bone -> part (bones not listed inherit from their nearest listed ancestor)
_BONE_PART = {
    "hips": "hips", "spine": "torso", "chest": "torso", "upperChest": "torso",
    "leftShoulder": "torso", "rightShoulder": "torso", "neck": "head", "head": "head",
}
for s, S in (("left", "L"), ("right", "R")):
    _BONE_PART.update({f"{s}UpperArm": f"upperarm_{S}", f"{s}LowerArm": f"forearm_{S}", f"{s}Hand": f"hand_{S}",
                       f"{s}UpperLeg": f"thigh_{S}", f"{s}LowerLeg": f"shin_{S}", f"{s}Foot": f"foot_{S}",
                       f"{s}Toes": f"foot_{S}"})

# joints that get a cap: (child part whose pivot is the joint, part the cap belongs to)
CAPS = [("upperarm_L", "upperarm_L"), ("forearm_L", "upperarm_L"), ("upperarm_R", "upperarm_R"),
        ("forearm_R", "upperarm_R"), ("thigh_L", "thigh_L"), ("shin_L", "thigh_L"), ("thigh_R", "thigh_R"),
        ("shin_R", "thigh_R")]


def node_parts(v):
    """VRM node index -> part index. Helper bones (J_Aim_*, J_Roll_*, J_Sec_*Tops*) of the twist sample
    hang off the shoulder or the hips in the hierarchy but move with the upper arm / thigh (anime.py poses
    the sleeve helpers together with the upper arm), so those go by name."""
    bone_of = {n: b for b, n in v.bones.items()}
    out = {}
    for i, node in enumerate(v.nodes):
        name = node.get("name", "")
        side = "L" if ("_L_" in name or name.endswith(".L")) else "R" if ("_R_" in name or name.endswith(".R")) else None
        if i not in bone_of and side and "UpperLeg" in name:
            out[i] = PART[f"thigh_{side}"]
            continue
        if i not in bone_of and side and "UpperArm" in name:
            out[i] = PART[f"upperarm_{side}"]
            continue
        k = i
        while k >= 0 and bone_of.get(k) not in _BONE_PART:
            k = v.parent[k]
        out[i] = PART[_BONE_PART[bone_of[k]]] if k >= 0 else PART["hips"]
    return out


def prim_parts(v, pr, nparts=None):
    """Per-vertex part of a skinned primitive: the part with the largest summed skin weight."""
    nparts = nparts or node_parts(v)
    jp = np.array([nparts[j] for j in pr["skin_joints"]])
    acc = np.zeros((len(pr["pos"]), len(PARTS)))
    for k in range(pr["joints"].shape[1]):
        np.add.at(acc, (np.arange(len(acc)), jp[pr["joints"][:, k]]), pr["weights"][:, k])
    return acc.argmax(1).astype(np.uint8)


def pivots(v, G):
    """Posed joint positions (generator space, before _Out.finish's scale) for every part."""
    return np.array([G[v.bones[b]][:3, 3] for _, _, b in PARTS])


# ---------------------------------------------------------------- joint caps

_WHITE = []


def white():
    """One shared flat white image: preview_characters.py caches textures by id(), so short-lived
    images can come back as some other piece's texture once their id is reused."""
    if not _WHITE:
        from anime import flat
        _WHITE.append(flat("#ffffff"))
    return _WHITE[0]


def _sphere(c, r, seg=10):
    P, N, I = [], [], []
    for i in range(seg + 1):
        th = i / seg * math.pi
        for k in range(seg + 1):
            ph = k / seg * 2 * math.pi
            n = np.array([math.sin(th) * math.cos(ph), math.cos(th), math.sin(th) * math.sin(ph)])
            P.append(c + n * r)
            N.append(n)
    for i in range(seg):
        for k in range(seg):
            a = i * (seg + 1) + k
            I += [a, a + seg + 1, a + 1, a + 1, a + seg + 1, a + seg + 2]
    return np.array(P), np.array(N), np.array(I)


def _tri_dist(p, A, B, C):
    """Distance from point p to each triangle (A, B, C arrays)."""
    # project onto the plane, clamp to the triangle by checking edges
    def seg(a, b):
        ab = b - a
        t = np.clip(((p - a) * ab).sum(1) / np.maximum((ab * ab).sum(1), 1e-12), 0, 1)
        return np.linalg.norm(a + ab * t[:, None] - p, axis=1)
    n = np.cross(B - A, C - A)
    nl = np.linalg.norm(n, axis=1)
    n = n / np.maximum(nl, 1e-12)[:, None]
    d = ((p - A) * n).sum(1)
    q = p - n * d[:, None]
    c0 = (np.cross(B - A, q - A) * n).sum(1)
    c1 = (np.cross(C - B, q - B) * n).sum(1)
    c2 = (np.cross(A - C, q - C) * n).sum(1)
    inside = (c0 >= 0) & (c1 >= 0) & (c2 >= 0) & (nl > 1e-12)
    return np.where(inside, np.abs(d), np.minimum(np.minimum(seg(A, B), seg(B, C)), seg(C, A)))


def _enclosed(c, r, A, B, C, n=320, seed=0):
    """True if every ray leaving the sphere (c, r) outward hits a triangle (A, B, C) or the ground
    (y = 0, where the character stands): nothing can see the sphere from outside. Points on the
    sphere, directions in the outward hemisphere."""
    rng = np.random.default_rng(seed)
    d0 = rng.normal(size=(n, 3))
    d0 /= np.linalg.norm(d0, axis=1, keepdims=True)
    o = c + d0 * r
    d = rng.normal(size=(n, 3))
    d /= np.linalg.norm(d, axis=1, keepdims=True)
    d = np.where(((d * d0).sum(1) < 0)[:, None], -d, d)
    d = (d + d0) / np.linalg.norm(d + d0, axis=1, keepdims=True)
    e1, e2 = B - A, C - A
    hit = d[:, 1] < -0.05  # downward rays end on the ground (the openings at hems and cuffs face it)
    for k in range(0, n, 50):  # Moller-Trumbore, rays x triangles in chunks
        oo, dd = o[k:k + 50, None], d[k:k + 50, None]
        p = np.cross(dd, e2[None])
        det = (e1[None] * p).sum(-1)
        ok = np.abs(det) > 1e-12
        inv = np.where(ok, 1 / np.where(ok, det, 1), 0)
        t0 = oo - A[None]
        u = (t0 * p).sum(-1) * inv
        q = np.cross(t0, e1[None])
        v = (dd * q).sum(-1) * inv
        t = (e2[None] * q).sum(-1) * inv
        eps = 1e-3  # rays must not slip between two triangles along their shared edge
        hit[k:k + 50] |= (ok & (u >= -eps) & (v >= -eps) & (u + v <= 1 + eps) & (t > 1e-6)).any(1)
    return hit.all()


def add_joint_caps(out, piv, margin=0.8, max_r=0.055):
    """Adds a cap at each joint in CAPS: a sphere centred on the pivot, its radius `margin` times the
    distance to the closest triangle of the two parts meeting there and small enough that no ray from it
    escapes the character, so it is hidden at rest. Colour is the textured albedo of the nearest surface vertex of those parts (on a flat white
    layer, so the cap never smears a UV atlas)."""
    from scipy.spatial import cKDTree
    mesh = out.mesh
    verts = [v for v, _ in mesh.parts]
    allv = np.concatenate(verts)
    allp = np.concatenate(out.vpart)
    idx = np.concatenate([i + sum(len(x) for x in verts[:k]) for k, (_, i) in enumerate(mesh.parts)]).reshape(-1, 3)
    P = allv["p"].astype(np.float64)
    texs = {l: out.layers[mesh.layers[l]].albedo for l in range(len(mesh.layers))}
    added = []
    for child, owner in CAPS:
        c = piv[PART[child]]
        pair = {PART[child], PARENT[PART[child]]}
        sel = np.isin(allp, list(pair))
        tri = idx[sel[idx].all(1)]
        near = tri[np.linalg.norm(P[tri].mean(1) - c, axis=1) < 0.12]
        if not len(near):  # no surface of these parts near the joint (e.g. legs under a long skirt): the
            continue       # clothing covers it
        d = _tri_dist(c, P[near[:, 0]], P[near[:, 1]], P[near[:, 2]]).min()
        r = min(d * margin, max_r)
        # hidden at rest from every direction, not just near the surface: clothing can leave openings
        # (a sleeve seam, a neckline) through which a cap would show. Shrink until enclosed, else drop.
        around = idx[np.linalg.norm(P[idx].mean(1) - c, axis=1) < 0.35]
        A, B, C = P[around[:, 0]], P[around[:, 1]], P[around[:, 2]]
        while r >= 0.008 and not _enclosed(c, r, A, B, C):
            r *= 0.7
        if r < 0.008:
            continue
        S, SN, SI = _sphere(c, r)
        # colour: albedo under the nearest vertex of the two parts, times its vertex colour
        cand = np.nonzero(sel)[0]
        nn = cand[cKDTree(P[cand]).query(S)[1]]
        col = np.zeros((len(S), 3))
        for j, src in enumerate(nn):
            a = texs[allv["layer"][src]]
            h, w = a.shape[:2]
            u, vv = allv["uv"][src] % 1.0
            col[j] = a[min(int(vv * h), h - 1), min(int(u * w), w - 1), :3] * allv["c"][src, :3] / 255
        out.emit(S, SN, np.zeros((len(S), 2)) + 0.5, SI, "anime_white", white(), col,
                 np.zeros(len(S)), False, body_w=allv["c"][nn, 3] / 255, part=np.full(len(S), PART[owner], np.uint8))
        added.append((child, round(float(r), 4)))
    return added


# ---------------------------------------------------------------- manifest and posing

def entry(mesh):
    """The rig.json entry of a finished character mesh."""
    r = mesh.rig
    vp = np.concatenate(r["vertexPart"]).astype(int)
    assert len(vp) == sum(len(v) for v, _ in mesh.parts)
    fields = r.get("fields", {})
    return {"parts": [dict({"name": n, "parent": p, "pivot": [round(float(x), 5) for x in pv]}, **fields.get(n, {}))
                      for (n, p), pv in zip(r["parts"], r["pivots"])],
            "vertexPart": vp.tolist()}


def _rot(axis, deg):
    a = np.asarray(axis, float)
    a = a / np.linalg.norm(a)
    t = math.radians(deg)
    c, s, C = math.cos(t), math.sin(t), 1 - math.cos(t)
    x, y, z = a
    return np.array([[c + x * x * C, x * y * C - z * s, x * z * C + y * s],
                     [y * x * C + z * s, c + y * y * C, y * z * C - x * s],
                     [z * x * C - y * s, z * y * C + x * s, c + z * z * C]])


def world(parts, pivots, local):
    """Global (R, t) per part from local rotations {part name: 3x3} about each part's pivot, applied
    parent first (the engine's convention for this contract)."""
    names = [n for n, _ in parts]
    G = [None] * len(parts)
    for i, (n, p) in enumerate(parts):
        R = local.get(n, np.eye(3))
        c = np.asarray(pivots[i], float)
        Rl, tl = R, c - R @ c
        if p < 0:
            G[i] = (Rl, tl)
        else:
            Rp, tp = G[p]
            G[i] = (Rp @ Rl, Rp @ tl + tp)
    return G, names

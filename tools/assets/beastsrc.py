"""The four big beasts, converted from CC0 GLBs into this engine's rigid-part rig.

Each source is a CC0 model skinned by its own skeleton (see SOURCES). The engine has no skinning: a mesh
is a set of rigid parts that rotate about pivots, one byte per vertex naming its part. So the converter
does what a retopology pass would do by hand:

  1. **skin on the rest pose** and freeze it. The shipped animal is the source's rest pose, standing on
     the ground at the origin facing +Z (the way the generator's characters face), left = +X.
  2. **rename the source's skeleton onto the engine's part list** (PARTS below). The Quaternius quadruped
     rigs are the same topology as beast.py's: Body -> Head, Tail, four legs in two or three bones each.
     Only the names differ, so a table is enough - and every vertex's dominant joint already tells it its
     part. A part the source has no bone for (the wolf's paws ride the cannon bone) is dropped from the
     rig rather than shipped empty.
  3. **repaint in the toon language**: the source's material split is the animal's own markings (a dark
     saddle, a pale muzzle, a black mane), so it survives as flat zones; only the palette is restyled. No
     fur texture, no metallic or roughness map: flat vertex colour, matte, and no painted gradient on top,
     because a painted gradient on a cel-lit surface reads as fake lighting.
  4. **rescale** to the height beast.py authored for each animal, because the world code that spawns
     wildlife (world.cpp) assumes those sizes.
  5. **thin** each part to a triangle budget, so the animal sits in the wildlife range and survives the
     engine's distance LODs.

The rabbit and the crow are *not* here: no CC0 source of the right shape exists (the bunny GLB is a bipedal
cartoon character holding a carrot, the pigeon a round blob), and at their size beast.py's loft language
reads cleanly. beast.py owns the whole BEASTS table and delegates these four here.

The GLBs download once into tools/assets/.cache/cc0 (gitignored); the build never needs the network again.
"""
import os

import numpy as np

from anime import hex2
import rig
from common import Mesh

CACHE = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".cache", "cc0")

# name -> (poly.pizza asset id, source page, licence). All CC0. The GLB is fetched once into
# .cache/cc0 (gitignored) and the build never needs the network again.
SOURCES = {
    "wolf": ("f1d12388-e39b-4157-b32a-646a1d089fc4", "https://poly.pizza/m/f1d12388-e39b-4157-b32a-646a1d089fc4", "CC0"),
    "deer": ("a9c69fbc-bf7c-4585-9a49-a82e0be1ac6b", "https://poly.pizza/m/a9c69fbc-bf7c-4585-9a49-a82e0be1ac6b", "CC0"),
    "boar": ("665ee586-6494-4fbd-be46-fcbe600f653e", "https://poly.pizza/m/TNvG3QUFlp", "CC0"),
    "horse": ("d37dbc87-ca61-4b2c-a2da-d2f0c4240bef", "https://poly.pizza/m/d37dbc87-ca61-4b2c-a2da-d2f0c4240bef", "CC0"),
}


# ---------------------------------------------------------------- the rig contract

PARTS = [("body", -1), ("head", 0), ("tail", 0)]
for _leg in ("FL", "FR", "BL", "BR"):
    PARTS += [(f"leg{_leg}", 0), (f"shin{_leg}", len(PARTS)), (f"foot{_leg}", len(PARTS) + 1)]
PART = {n: i for i, (n, _) in enumerate(PARTS)}

NOSE, EYE = "#1a161a", "#e8b34a"

# A source joint name -> the engine part that carries it. Everything matched by these rules inherits its
# parent's part, which is what the remaining chain bones (Torso2, Neck3, ...) want anyway.
_JOINT_PART = {
    "Body": "body", "Back": "body", "Torso": "body", "Torso2": "body", "Torso3": "body", "Hips": "body",
    "Abdomen": "body", "Shoulders": "body", "Neck": "head", "Neck1": "head", "Neck2": "head",
    "Neck3": "head", "Head": "head", "Head2": "head", "Head3": "head",
    "Tail": "tail", "Tail1": "tail", "Tail2": "tail", "Tail3": "tail",
}
for _side in ("L", "R"):
    _JOINT_PART.update({
        f"FrontShoulder.{_side}": f"legF{_side}", f"FrontUpperLeg.{_side}": f"legF{_side}",
        f"FrontLeg.{_side}": f"legF{_side}", f"FrontUpLeg.{_side}": f"legF{_side}",
        f"FrontLowLeg.{_side}": f"shinF{_side}", f"FrontLowerLeg.{_side}": f"shinF{_side}",
        f"BackShoulder.{_side}": f"legB{_side}", f"BackLeg.{_side}": f"legB{_side}",
        f"BackUpLeg.{_side}": f"legB{_side}", f"BackUpperLeg.{_side}": f"legB{_side}",
        f"BackLowLeg.{_side}": f"shinB{_side}", f"BackLowerLeg.{_side}": f"shinB{_side}",
        f"Foot.{_side}": f"footB{_side}", f"FrontFoot.{_side}": f"footF{_side}",
        f"BackFoot.{_side}": f"footB{_side}",
        # Quaternius' IK-rigged quadrupeds (wolf, deer, horse) skin the hooves to these foot IK
        # helpers rather than to a Foot bone. Without an explicit rule joint_parts() gives them
        # the tail's part (the last real joint before the helpers), so the hooves ride the tail
        # and swing off the ends of the legs whenever the tail is posed.
        f"IKFrontLeg.{_side}": f"footF{_side}", f"FF.{_side}": f"footF{_side}",
        f"IKBackLeg.{_side}": f"footB{_side}", f"FFB.{_side}": f"footB{_side}",
    })
def joint_parts(joints, table=None):
    """The source's joint list -> an engine part index per joint (by name, then by hierarchy).

    An exact name match wins over a suffix/prefix one, so `Foot.L` (the bunny's hind foot) is not stolen
    by `Foot`. A chain bone with no rule (Ear2, Tail5) inherits the part of the joint above it, which is
    what the source's own hierarchy says it does. `PoleTarget*` / `IK*` / `FF*` helpers carry no geometry
    and stay with the body."""
    table = table or _JOINT_PART
    exact = {k: PART[v] for k, v in table.items()}
    out = []
    for name in joints:
        part = exact.get(name)
        if part is None and not name.startswith(("PoleTarget", "IK", "FF")):
            for key, pn in table.items():
                if name.endswith(key) or name.startswith(key + "."):
                    part = PART[pn]
                    break
        if part is None:
            part = out[-1] if out else PART["body"]  # a chain bone moves with the joint above it
        out.append(part)
    return out


# ---------------------------------------------------------------- glTF reading

def _quat(q):
    x, y, z, w = q
    return np.array([
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
    ])


class Glb:
    """A binary glTF: accessors, node hierarchy, and skinning on the rest pose."""

    NC = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
    CT = {5120: "i1", 5121: "u1", 5122: "i2", 5123: "u2", 5125: "u4", 5126: "f4"}

    def __init__(self, path):
        import json
        import struct
        d = open(path, "rb").read()
        magic, _, _ = struct.unpack_from("<4sII", d, 0)
        if magic != b"glTF":
            raise SystemExit(f"{path}: not a binary glTF")
        cn, _ = struct.unpack_from("<II", d, 12)
        self.g = json.loads(d[20:20 + cn])
        self.blob = d[20 + cn + 8:]

    def acc(self, i):
        a = self.g["accessors"][i]
        n = self.NC[a["type"]]
        bv = self.g["bufferViews"][a["bufferView"]]
        dt = np.dtype(self.CT[a["componentType"]])
        stride = bv.get("byteStride") or dt.itemsize * n
        off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
        raw = np.frombuffer(self.blob, np.uint8,
                            count=(a["count"] - 1) * stride + dt.itemsize * n, offset=off)
        arr = np.lib.stride_tricks.as_strided(raw, (a["count"], dt.itemsize * n), (stride, 1)).copy()
        arr = arr.view(dt).reshape(a["count"], n)
        if a.get("normalized"):
            arr = arr.astype(np.float64) / np.iinfo(dt).max
        return arr

    def rest_globals(self):
        g = self.g
        parent = [-1] * len(g["nodes"])
        for i, n in enumerate(g["nodes"]):
            for c in n.get("children", []):
                parent[c] = i
        world = [None] * len(g["nodes"])

        def local(i):
            n = g["nodes"][i]
            if "matrix" in n:
                return np.asarray(n["matrix"], float).reshape(4, 4).T
            M = np.eye(4)
            M[:3, :3] = _quat(n.get("rotation", [0, 0, 0, 1]))
            M[:3, :3] = M[:3, :3] @ np.diag(n.get("scale", [1, 1, 1]))
            M[:3, 3] = n.get("translation", [0, 0, 0])
            return M

        def w(i):
            if world[i] is None:
                world[i] = w(parent[i]) @ local(i) if parent[i] >= 0 else local(i)
            return world[i]

        for i in range(len(g["nodes"])):
            w(i)
        return world

    def prims(self, table=None):
        """Per-primitive rest-pose geometry: (P, N, I, vertex part, source material colour).

        A primitive with no JOINTS_0 (the stag's horns, a bird's body) is a rigid piece: it takes the part
        of the node that owns it (found by walking up to the nearest skinned ancestor). `table` overrides
        the joint->part rules for sources rigged differently (the bunny is humanoid)."""
        g = self.g
        sk = g.get("skins", [None])[0]
        if sk is not None:
            joints = sk["joints"]
            ibm = self.acc(sk["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
            jparts = joint_parts([g["nodes"][j].get("name", "") for j in joints], table)
        else:
            joints = list(range(len(g["nodes"])))
            ibm = np.stack([np.eye(4)] * len(joints))
            jparts = [PART["body"]] * len(joints)
        W = self.rest_globals()
        mats = np.stack([W[joints[k]] @ ibm[k] for k in range(len(joints))])
        mats = np.where(np.isfinite(mats), mats, 0)
        # the rigid (unskinned) mesh node -> its part, from the nearest skinned node in its own chain
        rigid_part = {}
        if sk is not None:
            parent = [-1] * len(g["nodes"])
            for i, n in enumerate(g["nodes"]):
                for c in n.get("children", []):
                    parent[c] = i
            jset = {j: k for k, j in enumerate(sk["joints"])}
            for i, n in enumerate(g["nodes"]):
                if "mesh" not in n:
                    continue
                k, part = i, None
                while k >= 0 and part is None:
                    if k in jset:
                        part = jparts[jset[k]]
                    else:
                        for c in g["nodes"][k].get("children", []):
                            if c in jset:
                                part = jparts[jset[c]]
                                break
                    k = parent[k]
                rigid_part[i] = PART["body"] if part is None else part
        out = []
        for mi, m in enumerate(g["meshes"]):
            for p in m["primitives"]:
                at = p["attributes"]
                pos = self.acc(at["POSITION"]).astype(float)
                nrm = self.acc(at["NORMAL"]).astype(float)
                if "JOINTS_0" in at:
                    j = self.acc(at["JOINTS_0"]).astype(int)
                    wt = self.acc(at["WEIGHTS_0"]).astype(float)
                    wn = wt / np.maximum(wt.sum(1, keepdims=True), 1e-8)
                    M = np.einsum("vk,vkij->vij", wn, mats[j])
                    dom = j[np.arange(len(j)), np.argmax(wn, 1)]
                    part = np.asarray([jparts[x] for x in dom], np.uint8)
                else:
                    M = np.stack([np.eye(4)] * len(pos))
                    part = np.full(len(pos), rigid_part.get(mi, PART["body"]), np.uint8)
                P = np.einsum("vij,vj->vi", M, np.concatenate([pos, np.ones((len(pos), 1))], 1))[:, :3]
                N = np.einsum("vij,vj->vi", M[:, :3, :3], nrm)
                N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-8)
                idx = (self.acc(p["indices"]).astype(np.uint32).reshape(-1, 3) if "indices" in p
                       else np.arange(len(pos), dtype=np.uint32).reshape(-1, 3))
                out.append(dict(P=P, N=N, I=idx, part=part, mat=p.get("material", 0), mesh=m.get("name", "")))
        return out, mats

    def joint_names(self):
        g = self.g
        sk = g.get("skins", [None])[0]
        if sk is None:
            return []
        return [g["nodes"][j].get("name", "") for j in sk["joints"]]

    def joint_world(self, name, table=None):
        """A joint's rest-pose world position (the source's own units, before the animal is scaled)."""
        g = self.g
        sk = g.get("skins", [None])[0]
        if sk is None:
            return np.zeros(3)
        names = [g["nodes"][j].get("name", "") for j in sk["joints"]]
        if name not in names:
            raise SystemExit(f"joint {name!r} not in {names}")
        W = self.rest_globals()
        return W[sk["joints"][names.index(name)]][:3, 3].copy()

    def colors(self):
        """Source material base colours (sRGB, 0..1) per material index."""
        out = []
        for m in self.g.get("materials", []):
            f = m.get("pbrMetallicRoughness", {}).get("baseColorFactor", [0.6, 0.6, 0.6, 1.0])
            out.append(np.asarray(f[:3], float))
        return out


def source_path(name):
    """The cached GLB of a source, downloaded once (the cache dir is gitignored)."""
    os.makedirs(CACHE, exist_ok=True)
    path = os.path.join(CACHE, f"{name}.glb")
    if not os.path.exists(path):
        rid, _, _ = SOURCES[name]
        import urllib.request
        req = urllib.request.Request(f"https://static.poly.pizza/{rid}.glb",
                                     headers={"User-Agent": "ashfall-asset-pipeline/1.0"})
        with urllib.request.urlopen(req, timeout=120) as r:
            data = r.read()
        if data[:4] != b"glTF":
            raise SystemExit(f"{name}: {SOURCES[name][1]} did not serve a GLB (got {data[:16]!r})")
        with open(path + ".part", "wb") as f:
            f.write(data)
        os.replace(path + ".part", path)
    return path


# ---------------------------------------------------------------- the builder

class Beast:
    """Accumulates converted pieces into one Mesh with a rigid-part rig, the way beast.py's _Beast does."""

    def __init__(self, name, parts=None):
        self.mesh, self.items, self.vpart = Mesh(name), [], []
        self.parts = parts or PARTS
        self.part = {n: i for i, (n, _) in enumerate(self.parts)}

    def add(self, P, N, I, part, color, outline=True):
        """One closed piece. `part` is a part name (or index); `color` is a hex string, an (n,3) array or
        a function of (P, N)."""
        P, N = np.asarray(P, float), np.asarray(N, float)
        N = N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-8)
        tri = np.asarray(I).reshape(-1, 3).copy()
        fn = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
        flip = (fn * (N[tri[:, 0]] + N[tri[:, 1]] + N[tri[:, 2]])).sum(1) < 0
        tri[flip] = tri[flip][:, [0, 2, 1]]
        I = tri.reshape(-1)
        if callable(color):
            col = color(P, N)
        elif isinstance(color, str):
            col = np.tile(hex2(color), (len(P), 1))
        else:
            col = np.asarray(color, float)
        UV = np.zeros((len(P), 2)) + 0.5
        self.mesh.add(P, N, UV, I, "anime_white", color=col, rough=1.0, wind=0.0, metal=0.0,
                      outline=1.0 if outline else 0.0)
        pi = self.part[part] if isinstance(part, str) else int(part)
        part_i = np.full(len(P), pi, np.uint8)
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


def _weld(P, N, I, part, mat, quant=1e-5):
    """Split the source into one closed surface per rig part.

    The GLB is skinned, so a vertex on a seam (the shoulder, where a leg meets the body) is shared by two
    pieces and its part is whichever bone dominates. For a rigid-part rig the seam has to be *owned*: the
    face goes to the part that owns most of it, and its vertices are duplicated so each part is a closed
    shell of its own. Duplicating a seam vertex costs a few triangles and buys a part that can rotate
    without tearing the one next to it.

    -> (P, N, I, part, mat) per welded vertex, with I already local to the returned arrays."""
    faces = np.asarray(I).reshape(-1, 3)
    corner = faces.reshape(-1)
    # the part each face belongs to: the one most of its vertices are in (ties -> the lower part index)
    votes = np.zeros((len(faces), 64), np.uint8)
    for k in range(3):
        np.add.at(votes, (np.arange(len(faces)), part[faces[:, k]]), 1)
    fpart = np.argmax(votes, 1).astype(np.uint8)
    # one vertex per (position, part): a seam vertex appears once per part that needs it
    key = np.round(P / quant).astype(np.int64)
    uv = np.concatenate([key[corner], fpart.repeat(3)[:, None]], 1)
    _, corner_inv = np.unique(uv, axis=0, return_inverse=True)
    corner_inv = corner_inv.reshape(-1)
    nv = int(corner_inv.max()) + 1
    vP = np.zeros((nv, 3))
    vP[corner_inv] = P[corner]
    vN = np.zeros((nv, 3))
    np.add.at(vN, corner_inv, N[corner])
    cnt = np.zeros(nv)
    np.add.at(cnt, corner_inv, 1.0)
    vN /= np.maximum(cnt, 1)[:, None]
    vpart = np.zeros(nv, np.uint8)
    vpart[corner_inv] = fpart.repeat(3)
    # the material of a welded vertex: the one its own faces agree on (they do, inside a part)
    vmat = np.zeros(nv, np.uint8)
    mv = np.zeros((nv, 16), np.int64)
    np.add.at(mv, (corner_inv, mat[corner]), 1)
    vmat = np.argmax(mv, 1).astype(np.uint8)
    return vP, vN, corner_inv.reshape(-1, 3), vpart, vmat


# ---------------------------------------------------------------- per-animal recipes

# how tall each animal stands, matching the sizes beast.py authored: the world code that spawns wildlife
# (world.cpp) assumes them, so they must not drift
HEIGHT = {"wolf": 0.82, "deer": 1.05, "boar": 0.80, "rabbit": 0.30, "crow": 0.42, "horse": 1.55}

# the joint whose height the animal is scaled by (a raised head must not shrink the body): quadrupeds are
# scaled by the withers, the bird by the top of its head
SCALE_JOINT = {"wolf": "Torso3", "deer": "Torso3", "boar": "Torso", "rabbit": "Hips",
               "crow": "Head3", "horse": "Torso3"}


def _load(name, table=None):
    """The source, rest-posed, scaled into engine space, with per-vertex parts and material colours."""
    g = Glb(source_path(name))
    prims, _ = g.prims(table)
    P = np.concatenate([p["P"] for p in prims])
    N = np.concatenate([p["N"] for p in prims])
    part = np.concatenate([p["part"] for p in prims])
    mat = np.concatenate([np.full(len(p["P"]), p["mat"], np.uint8) for p in prims])
    offs, I = 0, []
    for p in prims:
        I.append(p["I"] + offs)
        offs += len(p["P"])
    I = np.concatenate(I)
    k = _scale(g, name, table)
    return g, P * k, N, I, part, mat, g.colors(), k


def _scale(g, name, table):
    """Scale about the feet (y = 0) so the animal is HEIGHT[name] at its withers."""
    prims, _ = g.prims(table)
    P = np.concatenate([p["P"] for p in prims])
    want = HEIGHT[name]
    if name == "crow":  # the bird is scaled by the top of its head, it has no withers
        span = P[:, 1].max() - P[:, 1].min()
    else:
        w = g.joint_world(SCALE_JOINT[name], table)
        span = w[1] - P[:, 1].min()
    return want / max(span, 1e-6)


def _pivots(g, table, k, parts):
    """The engine's part pivots in the animal's final space, from the source's own joints.

    A part's pivot is the joint that starts it: the head pivots at the base of the neck, a leg at the
    shoulder or hip, a shin at the knee. That is the source's own skeleton, which is why a converted
    animal bends exactly where the real one does. A part the source has no bone for (the wolf's paws share
    the cannon bone; the boar has no tail) takes the pivot of the part above it, so it still rotates
    rigidly with its parent and never detaches. `parts` is the pruned list the mesh was built with, so the
    indices line up with the vertex parts."""
    names = g.joint_names()
    jp = joint_parts(names, table)
    by_name = {}
    for n, p in zip(names, jp):
        pn = PARTS[p][0]
        if pn not in by_name:
            by_name[pn] = g.joint_world(n, table) * k
    out = {}
    for pn, parent in parts:
        if pn in by_name:
            out[pn] = by_name[pn]
        else:
            up = parts[parent][0] if parent >= 0 else None
            out[pn] = out[up] if up in out else np.zeros(3)
    return out


def _mix(palette, mats):
    """The colour of every vertex: the palette entry of the source material it came from.

    No gradient is painted on top. The style guide's rule is flat colour that does the work, and a painted
    gradient on a cel-lit surface reads as fake lighting - the cel terminator in the shader already gives
    the shape its light and shade."""
    pal = np.asarray([hex2(c) for c in palette], float)
    return lambda P, N: pal[np.clip(mats, 0, len(pal) - 1)].copy()


def _remap_mats(mats, mapping):
    """Source material index -> a new index (so a recipe can group materials without touching geometry)."""
    out = np.asarray(mats, np.uint8).copy()
    for a, b in mapping.items():
        out[mats == a] = b
    return out


# ---------------------------------------------------------------- palettes
#
# Each recipe keeps the source's own material split (that is the animal's real markings: the wolf's dark
# saddle and pale muzzle, the horse's mane and points) and restyles it in this game's palette. The style
# guide's rule is flat colour that does the work, so the split stays a *flat* zone - no gradient is painted
# on top of it, because a painted gradient on a cel-lit surface reads as fake lighting.

WOLF_MATS = ["#8b8590", "#b5aeb8", "#1a161a", "#3a3540"]            # main, light, eyes, nose
# the stag's materials in source order: 0 unused, 1 head/limb highlight, 2 a darker coat variant,
# 3 the muzzle, 4 the main body mass, 5 the eyes
DEER_MATS = ["#c08a52", "#d8a868", "#a86f3e", "#4a382c", "#b87c46", "#1a161a"]
BOAR_MATS = ["#6b5540", "#3a2c22"]                                  # bristle, hooves
HORSE_MATS = ["#8c5533", "#3a2c22", "#4a3a2e", "#5c4636", "#241a14", "#a86c42", "#1a161a", "#efe6d4"]


# ---------------------------------------------------------------- the animals

def _thin(P, N, F, part, mats, target):
    """Decimate each rig part to `target` triangles, keeping its own vertex set closed.

    The CC0 sources spend their triangles unevenly - the wolf's head is 600 and its shins 8 - which is
    right for a game character but wrong for a 2k-tri wildlife budget that also has to survive LOD
    decimation. One budget per part (the big smooth surfaces give up the most) evens that out."""
    from models import _decimate
    outP, outN, outF, outPart, outMats = [], [], [], [], []
    base = 0
    for pi in np.unique(part):
        faces = F[(part[F] == pi).all(1)]
        sub = np.unique(faces)
        if not len(faces):
            continue
        remap = -np.ones(len(P), np.int64)
        remap[sub] = np.arange(len(sub))
        pos, nrm, mt = P[sub], N[sub], mats[sub]
        faces = remap[faces]
        if len(faces) > target:
            p, f, _ = _decimate(pos, faces, np.zeros((len(pos), 2)) + 0.5, target)
            # _decimate returns a fresh vertex array: take normals/materials from the nearest original
            from scipy.spatial import cKDTree
            src = cKDTree(np.concatenate([pos, np.zeros((len(pos), 2))], 1)).query(
                np.concatenate([p, np.zeros((len(p), 2))], 1))[1]
            pos, nrm, mt = p, nrm[src], mt[src]
            faces = f
        outP.append(pos)
        outN.append(nrm)
        outF.append(faces + base)
        outPart.append(np.full(len(pos), pi, np.uint8))
        outMats.append(mt)
        base += len(pos)
    return (np.concatenate(outP), np.concatenate(outN), np.concatenate(outF),
            np.concatenate(outPart), np.concatenate(outMats))


def _build(name, palette, table=None, mapping=None, parts=None, caps_from=3, budget=None):
    """The shared conversion: load, restyle, split by rig part, emit one closed piece per part.

    The source's own material split is the animal's real markings (a dark saddle, a pale muzzle, a black
    mane), so it survives as flat zones; `palette` is what each of those zones is painted in this game's
    colours. `mapping` regroups source materials first (the wolf's eye and nose materials both become the
    near-black one)."""
    g, P, N, I, part, mats, cols, k = _load(name, table)
    if mapping:
        mats = _remap_mats(mats, mapping)
    vP, vN, F, vpart, vmats = _weld(P, N, I, part, mats)
    if budget:
        vP, vN, F, vpart, vmats = _thin(vP, vN, F, vpart, vmats, budget)
    # A part the source has no bone for (the wolf's paws ride the cannon bone, the boar has no tail) is
    # left out of the rig entirely: the engine walks the part list, and an empty part is a dead entry.
    # Pruning renumbers the survivors, so both the parents and the vertex parts are remapped to the new
    # list - a parent index still pointing at a dropped part would break the engine's tree walk.
    have = np.unique(vpart)
    src = parts or PARTS
    names = [pn for pn, _ in src]
    old_parent = {pn: (names[pr] if pr >= 0 else None) for pn, pr in src}
    kept = [pn for pn in names if PART[pn] in have]
    new_i = {pn: i for i, pn in enumerate(kept)}
    parts = [(pn, new_i[old_parent[pn]] if old_parent[pn] in new_i else -1) for pn in kept]
    remap = np.full(64, 255, np.uint8)
    for new, pn in enumerate(kept):
        remap[PART[pn]] = new
    vpart = remap[vpart]
    w = Beast(name, parts)
    for pi, (pn, _) in enumerate(w.parts):
        sel = (vpart[F] == pi).all(1)
        if not sel.any():
            continue
        sub = np.unique(F[sel])
        rmap = -np.ones(len(vP), np.int64)
        rmap[sub] = np.arange(len(sub))
        w.add(vP[sub], vN[sub], rmap[F[sel]], pn, _mix(palette, vmats[sub]))
    return w.finish(_pivots(g, table, k, parts), caps_from=caps_from)


def wolf():
    """A grey timber wolf: 0.82 m at the withers, from the Quaternius animated wolf (CC0).

    The source's own material split is the wolf's markings - a dark saddle over a lighter flank, a pale
    muzzle, near-black eyes and nose - so it is kept as flat zones; only the palette is restyled."""
    return _build("wolf", WOLF_MATS, mapping={2: 3}, budget=WOLF_BUDGET)


def deer():
    """A red deer stag: 1.05 m at the shoulder, from the Quaternius animated stag (CC0)."""
    return _build("deer", DEER_MATS, budget=DEER_BUDGET)


def _add_boar_details(mesh, items):
    """A lofted tail tuft and a pair of tusks, appended to a converted boar.

    The source pig has neither, and both are what make the animal read as a wild boar rather than a farm
    pig. They are built with beast.py's loft, so they are in exactly the same toon language as the
    converted body: flat colour, ink outline, no texture.

    The tail part is absent from the converted rig (the source has no tail bone), so it is appended at the
    end of the part list rather than spliced into the middle: the engine only needs a valid parent tree,
    and appending keeps every existing piece's vertex part byte valid without renumbering."""
    from beast import loft
    parts = [tuple(x) for x in mesh.rig["parts"]]
    tail_i = len(parts)
    parts.append(("tail", 0))
    w = Beast("boar", parts)
    w.mesh, w.items, w.vpart = mesh, list(items), list(mesh.rig["vertexPart"])
    # the tail: a short tapering tuft off the rump, where the source's geometry ends
    P, N, I = loft([((0, 0.60, -0.50), 0.030, 0.032),
                    ((0, 0.56, -0.56), 0.034, 0.036),
                    ((0, 0.50, -0.61), 0.018, 0.019)], segs=8)
    w.add(P, N, I, "tail", "#3a2c22")
    # tusks: out of the lip, up and forward, one per side
    for s in (1, -1):
        P, N, I = loft([((s * 0.058, 0.44, 0.60), 0.012, 0.012),
                        ((s * 0.082, 0.48, 0.63), 0.010, 0.010),
                        ((s * 0.094, 0.54, 0.65), 0.007, 0.007),
                        ((s * 0.090, 0.58, 0.66), 0.002, 0.002)], segs=6)
        w.add(P, N, I, "head", "#f2ead6")
    joints = {pn: pv for (pn, _), pv in zip(mesh.rig["parts"], mesh.rig["pivots"])}
    joints["tail"] = [0.0, 0.60, -0.50]
    return w.finish(joints)


def boar():
    """A wild boar: 0.8 m at the shoulder, from the Quaternius animated pig (CC0).

    The source has no tail and no tusks, so both are added procedurally in beast.py's loft language: they
    are what makes the animal read as a wild boar rather than a farm pig."""
    mesh, items = _build("boar", BOAR_MATS, budget=BOAR_BUDGET)
    return _add_boar_details(mesh, items)


def horse():
    """A bay riding horse: 1.55 m at the withers, from the Quaternius animated horse (CC0)."""
    return _build("horse", HORSE_MATS, budget=HORSE_BUDGET)


# triangles per rig part after conversion. The budget is what keeps a converted animal in the wildlife
# range (a wolf is ~2k tris, not the source's 2k *plus* the seam duplication) and lets lod.py decimate it
WOLF_BUDGET = 130
DEER_BUDGET = 240
BOAR_BUDGET = 40
HORSE_BUDGET = 150

# The rabbit and the crow stay procedural (beast.py): no CC0 source of the right shape is available -
# the bunny GLB is a bipedal cartoon character holding a carrot and the pigeon is a round blob. They are
# small enough that the loft language reads cleanly anyway.
BEASTS = {"wolf": wolf, "deer": deer, "boar": boar, "horse": horse}

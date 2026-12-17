"""Anime character generator: one VRM base body -> many distinct characters from short recipes.

A recipe picks proportions, a pose, an expression (the base's own blendshapes), skin/eye/hair/outfit
palettes, procedural face details (iris style, blush, freckles, scars), a hair cut (length, ponytail,
bun), extra garments (skirt, scarf) and damage (blood). The result is a posed, static mesh in the
engine layout plus its texture layers. The vertex wind byte carries the head weight (head turns), the
colour alpha the upper-body weight (breathing; characters have no metal) and the normal's w the
ink-outline width (0 for eyes, brows and other face decals).

Base body: pixiv's VRM1_Constraint_Twist_Sample (VRM Public License 1.0: modification and
redistribution allowed, violent use allowed, no credit required).
"""
import io
import json
import math
import struct
import zlib

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

import rig
from cloth_shell import SkinSurface, seat
from garment_fit import WornSurface, grid_normals, smoothstep
from common import LAYER_SIZE, Layer, Mesh, fetch

BASE_URL = ("https://raw.githubusercontent.com/vrm-c/vrm-specification/master/samples/"
            "VRM1_Constraint_Twist_Sample/vrm/VRM1_Constraint_Twist_Sample.vrm")
CT = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NC = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
NO_OUTLINE = ("EyeIris", "EyeWhite", "EyeHighlight", "FaceEyeline", "FaceBrow", "FaceMouth")


def hex2(c):
    if not isinstance(c, str):
        return list(c)
    c = c.lstrip("#")
    return [int(c[i:i + 2], 16) / 255 for i in (0, 2, 4)]


def _rot(axis, deg):
    a = np.asarray(axis, float)
    a /= np.linalg.norm(a)
    t = math.radians(deg)
    c, s = math.cos(t), math.sin(t)
    C = 1 - c
    x, y, z = a
    M = np.eye(4)
    M[:3, :3] = [[c + x * x * C, x * y * C - z * s, x * z * C + y * s],
                 [y * x * C + z * s, c + y * y * C, y * z * C - x * s],
                 [z * x * C - y * s, z * y * C + x * s, c + z * z * C]]
    return M


def _quat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def _hair_cut(P, y0, c):
    """Gathers the hair below the cut line up into a soft bob, in place."""
    below = P[:, 1] < y0
    P[below, 1] = y0 - (y0 - P[below, 1]) * 0.12
    inward = P[below] - c
    inward[:, 1] = 0
    P[below] -= inward * 0.18


class Vrm:
    """Minimal VRM 1.0 (glTF binary) reader: skinned primitives, morph targets, node hierarchy, images."""

    def __init__(self, path):
        d = open(path, "rb").read()
        jl = struct.unpack("<I", d[12:16])[0]
        self.d, self.J, self.bin = d, json.loads(d[20:20 + jl]), 20 + jl + 8
        J = self.J
        self.nodes = J["nodes"]
        self.parent = [-1] * len(self.nodes)
        for i, n in enumerate(self.nodes):
            for c in n.get("children", []):
                self.parent[c] = i
        self.local = []
        for n in self.nodes:
            T, R, S = np.eye(4), np.eye(4), np.diag(list(n.get("scale", [1, 1, 1])) + [1])
            T[:3, 3] = n.get("translation", [0, 0, 0])
            R[:3, :3] = _quat(n.get("rotation", [0, 0, 0, 1]))
            self.local.append(np.array(n["matrix"]).reshape(4, 4).T if "matrix" in n else T @ R @ S)
        self.order = []

        def visit(i):
            self.order.append(i)
            for c in self.nodes[i].get("children", []):
                visit(c)
        for r in J["scenes"][0]["nodes"]:
            visit(r)
        self.rest = [None] * len(self.nodes)
        for i in self.order:
            p = self.parent[i]
            self.rest[i] = self.local[i] if p < 0 else self.rest[p] @ self.local[i]
        self.bones = {k: v["node"] for k, v in J["extensions"]["VRMC_vrm"]["humanoid"]["humanBones"].items()}
        self.names = {n.get("name", ""): i for i, n in enumerate(self.nodes)}
        self.images = [self._image(i) for i in range(len(J["images"]))]
        self.prims = self._prims()

    def _view(self, bv_i, off0, ctype, count):
        bv = self.J["bufferViews"][bv_i]
        return np.frombuffer(self.d, CT[ctype], count=count, offset=self.bin + bv.get("byteOffset", 0) + off0)

    def acc(self, i):
        a = self.J["accessors"][i]
        n = NC[a["type"]]
        if "bufferView" in a:
            bv = self.J["bufferViews"][a["bufferView"]]
            dt = np.dtype(CT[a["componentType"]])
            stride = bv.get("byteStride", 0) or dt.itemsize * n
            off = self.bin + bv.get("byteOffset", 0) + a.get("byteOffset", 0)
            raw = np.frombuffer(self.d, np.uint8, count=stride * (a["count"] - 1) + dt.itemsize * n, offset=off)
            arr = np.lib.stride_tricks.as_strided(raw, (a["count"], dt.itemsize * n), (stride, 1)).copy()
            arr = arr.view(dt).reshape(a["count"], n)
            if a.get("normalized"):
                arr = arr.astype(np.float32) / np.iinfo(dt).max
        else:
            arr = np.zeros((a["count"], n), CT[a["componentType"]])
        sp = a.get("sparse")
        if sp:
            arr = arr.copy()
            idx = self._view(sp["indices"]["bufferView"], sp["indices"].get("byteOffset", 0),
                             sp["indices"]["componentType"], sp["count"])
            val = self._view(sp["values"]["bufferView"], sp["values"].get("byteOffset", 0), a["componentType"],
                             sp["count"] * n)
            arr[idx.astype(np.int64)] = val.reshape(-1, n)
        return arr if n > 1 else arr[:, 0]

    def _image(self, i):
        bv = self.J["bufferViews"][self.J["images"][i]["bufferView"]]
        o = self.bin + bv.get("byteOffset", 0)
        return Image.open(io.BytesIO(self.d[o:o + bv["byteLength"]])).convert("RGB")

    def _prims(self):
        J = self.J
        mesh_node = {n["mesh"]: i for i, n in enumerate(self.nodes) if "mesh" in n}
        out = []
        for mi, m in enumerate(J["meshes"]):
            skin = J["skins"][self.nodes[mesh_node[mi]]["skin"]]
            ibm = self.acc(skin["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
            names = m.get("extras", {}).get("targetNames") or []
            for p in m["primitives"]:
                a = p["attributes"]
                mat = J["materials"][p["material"]]
                tex = mat["pbrMetallicRoughness"].get("baseColorTexture", {}).get("index")
                out.append(dict(
                    mesh=m.get("name", ""), mat=mat["name"], pos=self.acc(a["POSITION"]).astype(np.float64),
                    nrm=self.acc(a["NORMAL"]).astype(np.float64), uv=self.acc(a["TEXCOORD_0"]).astype(np.float64),
                    joints=self.acc(a["JOINTS_0"]).astype(np.int64), weights=self.acc(a["WEIGHTS_0"]).astype(np.float64),
                    idx=self.acc(p["indices"]).astype(np.int64),
                    tex=J["textures"][tex]["source"] if tex is not None else None,
                    targets={n.split(".")[-1]: self.acc(t["POSITION"]).astype(np.float64)
                             for n, t in zip(names, p.get("targets", [])) if "POSITION" in t},
                    skin_joints=skin["joints"], ibm=ibm))
        return out

    def subtree(self, i):
        out = [i]
        for c in self.nodes[i].get("children", []):
            out += self.subtree(c)
        return out

    def pose(self, ops):
        """ops: (bone, 4x4) rotations about the bone's posed pivot, applied in order to its whole subtree.
        `bone` is a humanoid name or a list of node names that pivot together (e.g. sleeve helpers)."""
        G = [m.copy() for m in self.rest]
        for bone, M in ops:
            ids = [self.bones[bone]] if isinstance(bone, str) else [self.names[b] for b in bone if b in self.names]
            if not ids:
                continue
            p = G[ids[0]][:3, 3].copy()
            T1, T2 = np.eye(4), np.eye(4)
            T1[:3, 3], T2[:3, 3] = p, -p
            W = T1 @ M @ T2
            moved = set()
            for i in ids:
                for k in self.subtree(i):
                    if k not in moved:
                        G[k] = W @ G[k]
                        moved.add(k)
        return G

    def skin(self, pr, G, morph):
        P = pr["pos"].copy()
        for name, w in morph.items():
            t = pr["targets"].get(name)
            if t is not None:
                P += t * w
        mats = np.stack([G[j] @ pr["ibm"][k] for k, j in enumerate(pr["skin_joints"])])
        W = pr["weights"] / np.maximum(pr["weights"].sum(1, keepdims=True), 1e-8)
        M = np.einsum("vk,vkij->vij", W, mats[pr["joints"]])
        out = np.einsum("vij,vj->vi", M, np.concatenate([P, np.ones((len(P), 1))], 1))[:, :3]
        N = np.einsum("vij,vj->vi", M[:, :3, :3], pr["nrm"])
        return out, N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-8)


# ---------------------------------------------------------------- texture recipes

def tint(img, color, keep=0.0):
    """Recolour by luminance (keeps the painted shading of the base texture)."""
    a = np.asarray(img, np.float32) / 255
    l = (a * [0.299, 0.587, 0.114]).sum(-1, keepdims=True)
    ref = np.percentile(l, 90) + 1e-3
    out = np.clip(np.asarray(hex2(color), np.float32) * (l / ref) ** 0.85, 0, 1)
    return Image.fromarray(((out * (1 - keep) + a * keep) * 255).astype(np.uint8))


def flat(color, size=64):
    return Image.new("RGB", (size, size), tuple(int(c * 255) for c in hex2(color)))


def splatter(img, amount, seed, region=(0, 0, 1, 1)):
    """Blood: splats with satellite drops, drips and smears; darkens towards deep red."""
    W, H = img.size
    rng = np.random.default_rng(seed + 99)
    m = Image.new("L", (W, H), 0)
    dr = ImageDraw.Draw(m)
    x0, y0, x1, y1 = region
    for _ in range(max(1, int(6 * amount))):
        cx, cy = rng.uniform(x0, x1) * W, rng.uniform(y0, y1) * H
        r = rng.uniform(0.01, 0.04) * W
        dr.ellipse([cx - r, cy - r * 0.8, cx + r, cy + r * 0.8], fill=255)
        for _ in range(int(rng.integers(4, 12))):
            a, dd, rr = rng.uniform(0, 2 * math.pi), rng.uniform(1.2, 3.2) * r, rng.uniform(0.1, 0.3) * r
            dr.ellipse([cx + math.cos(a) * dd - rr, cy + math.sin(a) * dd - rr,
                        cx + math.cos(a) * dd + rr, cy + math.sin(a) * dd + rr], fill=255)
        if rng.random() < 0.6:
            dr.line([cx, cy, cx + rng.uniform(-3, 3), cy + rng.uniform(2, 6) * r], fill=230, width=max(2, int(r * 0.25)))
        if rng.random() < 0.4:  # smear
            ang = rng.uniform(0, math.pi)
            for k in range(8):
                t = k / 7
                dr.ellipse([cx + math.cos(ang) * r * 4 * t - r * 0.5, cy + math.sin(ang) * r * 4 * t - r * 0.3,
                            cx + math.cos(ang) * r * 4 * t + r * 0.5, cy + math.sin(ang) * r * 4 * t + r * 0.3],
                           fill=int(150 * (1 - t)))
    m = m.filter(ImageFilter.GaussianBlur(1.0))
    a = np.asarray(img.convert("RGB"), np.float32) / 255
    k = (np.asarray(m, np.float32) / 255)[..., None] * 0.92
    blood = np.array([0.42, 0.03, 0.04]) * (0.7 + 0.3 * a.mean(-1, keepdims=True))
    return Image.fromarray((np.clip(a * (1 - k) + blood * k, 0, 1) * 255).astype(np.uint8))


def draw_iris(base, colors, style):
    """Procedural anime iris in the base's EyeIris layout: gradient, radial streaks, limbal ring,
    pupil (round, slit or none), lash shadow."""
    W, H = base.size
    src = np.asarray(base, np.float32)
    mask = src.sum(-1) > 40
    ys, xs = np.nonzero(mask)
    c1, c2 = np.array(hex2(colors[0])), np.array(hex2(colors[1]))
    out = np.zeros((H, W, 3), np.float32)
    yy, xx = np.mgrid[0:H, 0:W]
    for side in (xs < W / 2, xs >= W / 2):
        cx, cy = xs[side].mean(), ys[side].mean()
        rx, ry = (xs[side].max() - xs[side].min()) / 2, (ys[side].max() - ys[side].min()) / 2
        r = np.sqrt(((xx - cx) / rx) ** 2 + ((yy - cy) / ry) ** 2)
        t = np.clip((yy - (cy - ry)) / (2 * ry), 0, 1)[..., None]
        col = c1 * (1 - t) + c2 * t
        col = col * (0.55 + 0.45 * np.clip(r, 0, 1))[..., None] ** 0.6
        col = col * (0.88 + 0.12 * np.sin(np.arctan2(yy - cy, xx - cx) * 22))[..., None]
        col = col * np.where(r > 0.86, 0.35, 1.0)[..., None]
        if style == "slit":
            pupil = (np.abs(xx - cx) / rx < 0.12) & (r < 0.8)
        elif style == "none":
            pupil = np.zeros_like(r, bool)
        else:
            pupil = r < 0.38
        col = np.where(pupil[..., None], c2 * 0.12, col)
        col = col * np.where(t[..., 0] < 0.28, 0.55 + 0.45 * t[..., 0] / 0.28, 1.0)[..., None]
        out = np.where((r < 1.0)[..., None], col, out)
    return Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8))


def face_texture(base, skin, blush=0.0, freckles=False, scar=False, blood=0.0, seed=0, paint=None):
    img = tint(base, skin).convert("RGBA")
    W, H = img.size
    rng = np.random.default_rng(seed)
    over = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    dr = ImageDraw.Draw(over)
    if blush:
        for cx in (0.30, 0.70):
            for k in range(14):
                r = 70 - k * 4
                dr.ellipse([cx * W - r * 1.4, 0.53 * H - r * 0.7, cx * W + r * 1.4, 0.53 * H + r * 0.7],
                           fill=(235, 110, 120, int(9 * blush)))
        for cx in (0.27, 0.33, 0.67, 0.73):
            dr.line([cx * W - 10, 0.535 * H + 6, cx * W + 4, 0.52 * H], fill=(220, 90, 100, int(110 * blush)), width=3)
    if freckles:
        for _ in range(40):
            x, y = rng.uniform(0.25, 0.75), rng.uniform(0.5, 0.58)
            if 0.43 < x < 0.57:
                continue
            dr.ellipse([x * W - 2, y * H - 2, x * W + 2, y * H + 2], fill=(150, 90, 70, 120))
    if scar:
        dr.line([0.66 * W, 0.40 * H, 0.74 * W, 0.62 * H], fill=(170, 80, 80, 200), width=6)
        dr.line([0.66 * W, 0.40 * H, 0.74 * W, 0.62 * H], fill=(230, 160, 150, 160), width=2)
        for k in range(5):
            t = 0.2 + k * 0.15
            x, y = 0.66 + 0.08 * t, 0.40 + 0.22 * t
            dr.line([x * W - 9, y * H + 3, x * W + 9, y * H - 3], fill=(170, 80, 80, 170), width=3)
    if paint:  # war paint / tattoo stripes under the eyes
        col = tuple(int(c * 255) for c in hex2(paint)) + (210,)
        for cx in (0.3, 0.7):
            for k in range(2):
                dr.line([cx * W - 30, (0.56 + k * 0.03) * H, cx * W + 30, (0.58 + k * 0.03) * H], fill=col, width=7)
    img = Image.alpha_composite(img, over.filter(ImageFilter.GaussianBlur(1.2))).convert("RGB")
    if blood:
        img = splatter(img, blood, seed, region=(0.15, 0.35, 0.85, 0.8))
    return img


# ---------------------------------------------------------------- procedural garments and hair pieces

def tube(path, radii, segs=10):
    path = np.asarray(path, float)
    P, N, I, UV = [], [], [], []
    length = 0.0
    for i, p in enumerate(path):
        dd = path[min(i + 1, len(path) - 1)] - path[max(i - 1, 0)]
        dd /= np.linalg.norm(dd)
        up = np.array([0, 0, 1.0]) if abs(dd[2]) < 0.9 else np.array([1.0, 0, 0])
        s = np.cross(dd, up)
        s /= np.linalg.norm(s)
        u = np.cross(s, dd)
        if i:
            length += np.linalg.norm(path[i] - path[i - 1])
        for k in range(segs + 1):
            a = k / segs * 2 * math.pi
            n = s * math.cos(a) + u * math.sin(a)
            P.append(p + n * radii[i])
            N.append(n)
            UV.append((k / segs, length * 4))
    for i in range(len(path) - 1):
        for k in range(segs):
            a, b = i * (segs + 1) + k, i * (segs + 1) + k + 1
            I += [a, a + segs + 1, b, b, a + segs + 1, b + segs + 1]
    return np.array(P), np.array(N), np.array(UV), np.array(I)


def ellipsoid(center, radii, seg=14, wobble=0.06):
    P, N, UV, I = [], [], [], []
    for i in range(seg + 1):
        th = i / seg * math.pi
        for k in range(seg + 1):
            ph = k / seg * 2 * math.pi
            n = np.array([math.sin(th) * math.cos(ph), math.cos(th), math.sin(th) * math.sin(ph)])
            P.append(center + n * np.asarray(radii) * (1 + wobble * math.sin(ph * 6 + th * 3)))
            N.append(n)
            UV.append((k / seg, i / seg))
    for i in range(seg):
        for k in range(seg):
            a = i * (seg + 1) + k
            I += [a, a + 1, a + seg + 1, a + 1, a + seg + 2, a + seg + 1]
    return np.array(P), np.array(N), np.array(UV), np.array(I)


def skirt(surface, waist_y, hem_y, width, center, folds=9):
    # Cut the first few rows over the *worn* shirt and shorts. Below the hips the folds
    # release into the original hem, rather than wrapping each leg like trousers.
    ang = np.linspace(0, 2 * np.pi, 41)
    dx, dz = np.sin(ang), np.cos(ang)
    length = waist_y - hem_y
    drops = np.r_[0., .014, .050, .092, np.linspace(.15, length, 7)]
    rings = []
    for drop in drops:
        t, y = drop / length, waist_y - drop
        radius = (.15 + (width - .15) * t ** .8) / np.hypot(dx, dz / .85)
        radius *= 1 + .07 * t * np.sin(ang * folds)
        if drop < .21:
            support = surface.radial(center, ang, y, .21, radius - .004)
            loose = smoothstep((drop - .02) / .18)
            radius = np.maximum(support + .003, (support + .0035) * (1 - loose) + radius * loose)
        rings.append(np.stack([center[0] + dx * radius, np.full_like(dx, y), center[2] + dz * radius], 1))
    grid = np.array(rings)
    P, N, UV, I = _ring_strip(grid, grid_normals(grid, loop=True).reshape(-1, 3), closed=False)
    UV[:] = np.stack(np.meshgrid(ang / (2 * np.pi) * 3, drops / length * 2), axis=-1).reshape(-1, 2)
    return P, N, UV, I


def _subtree_weights(v, bone_names):
    """Per primitive: how much each vertex follows the subtrees of these humanoid bones (0..1)."""
    nodes = set()
    for b in bone_names:
        if b in v.bones:
            nodes |= set(v.subtree(v.bones[b]))
    for pr in v.prims:
        hj = np.array([j in nodes for j in pr["skin_joints"]])
        yield pr, (pr["weights"] * hj[pr["joints"]]).sum(1) / np.maximum(pr["weights"].sum(1), 1e-8)


def _set_body_ref(out, pieces):
    """pieces: [(posed points, upper-body weights, rig parts)] of the base body."""
    from scipy.spatial import cKDTree
    out.body_ref = (cKDTree(np.concatenate([p for p, _, _ in pieces])), np.concatenate([w for _, w, _ in pieces]),
                    np.concatenate([k for _, _, k in pieces]))


class _Out:
    """One character's output: engine mesh + texture layers + preview draw items."""

    def __init__(self, name):
        self.name, self.mesh, self.layers, self.items = name, Mesh(name), {}, []
        self.body_ref = None  # (points, upper-body weights, rig parts) of the base body, for generated pieces
        self.vpart = []  # rig part per vertex, one array per mesh part (rig.py)
        self.pivots = None  # rig pivots in generator space
        self.xparts = []  # extra rig parts (cloth chains, soft chest): (name, parent index, pivot, fields)
        self.extra = []  # hidden rig geometry emitted after the LOD split (each has an "emit" callable)
        self.soft = None  # (size, [(pivot, radius, part index) x 2]) once the chest region is detected
        self.fit_skin = None  # triangle surface, separate from nearest-vertex movement labels

    def add_part(self, name, parent, pivot, **fields):
        """A rig part beyond rig.PARTS (pivot in generator space); returns its index. fields go into
        rig.json as they are (swing, soft)."""
        parent = rig.PART[parent] if isinstance(parent, str) else parent
        self.xparts.append((name, parent, np.asarray(pivot, float), fields))
        return len(rig.PARTS) + len(self.xparts) - 1

    def chain(self, name, parent, pivots, **fields):
        """A line of parts: name_0 (child of parent) -> name_1 -> ...; returns their indices."""
        ids = []
        for k, p in enumerate(pivots):
            ids.append(self.add_part(f"{name}_{k}" if not isinstance(name, list) else name[k],
                                     parent if k == 0 else ids[-1], p, **fields))
        return ids

    def layer(self, lname, img):
        if lname not in self.layers:
            a = np.asarray(img.convert("RGB").resize((LAYER_SIZE, LAYER_SIZE), Image.LANCZOS), np.float32) / 255
            self.layers[lname] = Layer(lname, a, np.ones((LAYER_SIZE, LAYER_SIZE), np.float32))
        return lname

    def emit(self, P, N, UV, I, lname, img, color, head_w, outline, face=False, preview=None, body_w=None,
             part=None, fit=False, claim=False):
        """color: hex string or per-vertex (n, 3) sRGB array. preview: an already-coloured image for
        the preview renderer (the engine gets the neutral layer + vertex colour instead). part: rig part
        per vertex (default: the part of the nearest body vertex). fit: seat this prim on the body
        (cloth_fit) - the base clothes, which otherwise float at their modelled stand-off. claim:
        re-point this prim's chest verts at the soft handles (the body's own skin; garments take the
        bust morph but stay on their part - cloth rides no tissue sim, see soft_chest)."""
        self.layer(lname, img)
        if self.soft is not None:  # chest size morph + part re-pointing, before any part defaults
            part = self.soft_chest(P, part, claim)
        if fit:  # after the morph, so the cloth seats on the bust it follows
            part = self.cloth_fit(P, part, tri=np.asarray(I).reshape(-1, 3), n=N)
        # wind every triangle to face along its normals: back-face culling and the inverted-hull
        # outline both depend on it (the base mesh already is; generated pieces may not be)
        tri = np.asarray(I).reshape(-1, 3).copy()
        fn = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
        flip = (fn * (N[tri[:, 0]] + N[tri[:, 1]] + N[tri[:, 2]])).sum(1) < 0
        tri[flip] = tri[flip][:, [0, 2, 1]]
        I = tri.reshape(-1)
        col = np.asarray(color, float) if np.ndim(color) == 2 else np.tile(np.asarray(hex2(color)), (len(P), 1))
        if body_w is None:  # generated pieces follow the body part they sit on
            body_w = self.body_ref[1][self.body_ref[0].query(P)[1]] if self.body_ref else np.zeros(len(P))
        if part is None:
            if self.body_ref:
                part = self.body_ref[2][self.body_ref[0].query(P)[1]]
            else:  # nothing to copy from yet: the nearest joint
                part = np.linalg.norm(P[:, None] - self.pivots[None], axis=2).argmin(1)
        part = np.broadcast_to(np.asarray(part, np.uint8), (len(P),)).copy()
        self.mesh.add(P, N, UV, I, lname, color=col, rough=1.0, wind=np.clip(head_w, 0, 1),
                      metal=np.clip(body_w, 0, 1), outline=1.0 if outline else 0.0)
        self.vpart.append(part)
        self.items.append(dict(P=P, N=N, UV=UV, I=I, img=img if preview is None else preview,
                               C=col if preview is None else np.ones_like(col), outline=outline, face=face,
                               part=part))

    def soft_chest(self, P, part, claim=False):
        """The bust morph, run on every emitted prim while self.soft is set. Only verts on the torso
        part within a side's support radius morph: the body's chest and the garments that default to
        the torso part. Hair, head, caps and the limbs keep their parts and never morph. With `claim`
        (the body's own skin) the claimed verts' rig part also becomes that side's soft handle, so the
        engine's soft sim moves them; garments take the morph alone. Cloth must not ride a tissue sim:
        its weights fall off from a pivot behind the skin, so it lags the body it wraps, the sim's
        squash term stretches it like rubber, and the label boundary (a neckline) tears under motion -
        the engine's seam fade (soft.cpp) makes the skin's own hand-back clean, but cloth reads best
        as the bust-shaped shell it was fitted to. `part` (None / scalar / array) comes back as a
        per-vertex array when a side claims any vert.
        The bulge is a teardrop, not a ball: it projects along the breast's axis (out of the chest
        wall, a little to the side and down), the upper pole melts into the collarbone instead of
        puffing towards it, and the sternum keeps a valley between the sides."""
        size, sides = self.soft
        rads = np.array([rad for _, rad, _ in sides])
        ds = np.stack([np.linalg.norm(P - pv, axis=1) for pv, _, _ in sides], 1)
        near = ds < rads
        if not near.any():
            return part
        if part is None:  # resolve the default here so the region test can use it
            part = self.body_ref[2][self.body_ref[0].query(P)[1]] if self.body_ref else \
                np.linalg.norm(P[:, None] - self.pivots[None], axis=2).argmin(1)
        part = np.broadcast_to(np.asarray(part), (len(P),)).astype(np.uint8).copy()
        best = ds.argmin(1)  # the sternum sits in both balls: it follows the nearer handle
        for s, (pv, rad, idx) in enumerate(sides):
            m = near[:, s] & (best == s) & (part == rig.PART["torso"])
            if not m.any():
                continue
            t = 1 - ds[m, s] / rads[s]
            w = t * t * (3 - 2 * t)  # smoothstep
            pm = P[m]
            # upper pole fade: full below the pivot + a quarter radius, gone by three quarters up
            u = np.clip((pm[:, 1] - (pv[1] + 0.25 * rad)) / (0.45 * rad), 0, 1)
            up = 1 - u * u * (3 - 2 * u)
            # cleavage: no displacement on the midline, full by half the pivot's own offset out
            c = np.clip(np.abs(pm[:, 0]) / (0.45 * rads[s]), 0, 1)
            sep = c * c * (3 - 2 * c)
            amt = (size - 1) * w * up * sep
            axis = np.array([np.sign(pv[0]) * 0.26, -0.16, 1.0])
            axis /= np.linalg.norm(axis)
            P[m] += axis[None, :] * (amt * (0.8 * rad))[:, None] + (pm - pv) * (amt * 0.25)[:, None]
            if claim:
                part[m] = idx
        return part

    def set_fit_skin(self, v, G, morph, body):
        """Real indexed skin before clothing occlusion cuts, posed and morphed exactly once."""
        ps, ns, ts, parts = [], [], [], []
        off = 0
        for pr in body:
            p, n = v.skin(pr, G, morph)
            if self.soft is not None:
                self.soft_chest(p, pr["part"])
            ps.append(p)
            ns.append(n)
            ts.append(pr["idx"].reshape(-1, 3) + off)
            parts.append(pr["part"])
            off += len(p)
        self.fit_skin = SkinSurface(np.concatenate(ps), np.concatenate(ns), np.concatenate(ts), np.concatenate(parts))

    def cloth_fit(self, P, part, tri=None, n=None, weight=1.):
        """Fit only authored base garments. Positions and normals change in place; labels never do."""
        if self.fit_skin is not None and part is not None and tri is not None and n is not None:
            labels = np.broadcast_to(part, (len(P),))
            pull = np.select([labels == rig.PART["torso"], np.isin(labels, [rig.PART["upperarm_L"], rig.PART["upperarm_R"]]),
                              np.isin(labels, [rig.PART["hips"], rig.PART["thigh_L"], rig.PART["thigh_R"]])],
                             [.78, .48, .55], default=0.)
            seat(P, n, tri, labels, pull * weight, self.fit_skin)
        return part

    def finish(self, height):
        """Scale about the feet, feet on the ground."""
        lo = min(p[0]["p"][:, 1].min() for p in self.mesh.parts)
        self.mesh.lod_parts = len(self.mesh.parts)
        for e in self.extra:  # generator space, like everything emitted so far
            e["emit"]()
        self.soft = None  # the morph is done; what follows (joint caps) lives in final space
        for v_, _ in self.mesh.parts:
            v_["p"][:, 1] -= lo
            v_["p"] *= height
        for it in self.items:
            it["P"] = (it["P"] - [0, lo, 0]) * height
        # rig: pivots scaled like the vertices, then joint caps (kept out of the distant LOD)
        piv = (np.concatenate([self.pivots, [p for _, _, p, _ in self.xparts]]) if self.xparts else self.pivots)
        piv = (piv - [0, lo, 0]) * height
        caps = rig.add_joint_caps(self, piv)
        self.mesh.rig = dict(parts=[(n, p) for (n, _, _), p in zip(rig.PARTS, rig.PARENT)]
                             + [(n, p) for n, p, _, _ in self.xparts], pivots=piv,
                             vertexPart=self.vpart, caps=caps, fields={n: f for n, _, _, f in self.xparts if f})
        print(f"  character {self.name}: {self.mesh.tris()} tris, {len(self.layers)} layers, caps {caps}")
        return self.mesh, self.layers, self.items


# ---------------------------------------------------------------- soft-body chest (rig.py parts "soft_L"/"soft_R")

SOFT_STATS = {}  # per character: the detected region (verts per side, radius, size/softness), for tests


def _soft_region(out, v, G, morph, r, name, size, softness):
    """Detects the chest region on the posed base body (body prims, torso part, a height band above
    the torso pivot, in front of its z plane, within 0.16*H of the midline) and registers the two
    handle parts: soft_L/soft_R, children of the torso, pivot = the side's region centroid pulled 35%
    toward the chest wall plane, support radius = the farthest region vert. Returns (size, sides) for
    _Out.soft_chest; sides is [(pivot, radius, part index), ...] in (L, R) order."""
    torso = rig.PART["torso"]
    chest_y, wall_z = out.pivots[torso][1], out.pivots[torso][2]
    H = r.get("height", 1.0)
    body = [pr for pr in v.prims if pr["mat"].startswith("Body")]
    P = np.concatenate([v.skin(pr, G, morph)[0] for pr in body])
    part = np.concatenate([pr["part"] for pr in body])
    left_x = G[v.bones["leftUpperArm"]][0, 3] > 0  # which x sign is the character's left
    lo, hi, loosened = 0.06, 0.30, False
    while True:
        m = (part == torso) & (P[:, 1] > chest_y + lo * H) & (P[:, 1] < chest_y + hi * H) \
            & (P[:, 2] > wall_z) & (np.abs(P[:, 0]) < 0.16 * H)
        masks = (m & (P[:, 0] > 0), m & (P[:, 0] < 0))
        if min(mask.sum() for mask in masks) >= 30 or loosened:  # one retry with a loosened band
            break
        lo, hi, loosened = lo - 0.02, hi + 0.02, True
    sides, stats = [], []
    for s, mask in enumerate(masks):
        verts = P[mask]
        assert len(verts) >= 30, f"{name}: soft chest region has only {len(verts)} verts on side {s}"
        c = verts.mean(0)
        pivot = c - [0, 0, 0.35 * (c[2] - wall_z)]  # centroid pulled 35% toward the chest wall plane
        radius = float(np.linalg.norm(verts - pivot, axis=1).max())
        side = "soft_L" if (s == 0) == left_x else "soft_R"
        sides.append((pivot, radius, out.add_part(side, "torso", pivot, soft=softness)))
        stats.append(dict(name=side, verts=int(mask.sum()), radius=round(radius, 4),
                          pivot=[round(float(x), 4) for x in pivot]))
    SOFT_STATS[name] = dict(size=size, softness=softness, band=(lo, hi), loosened=loosened, sides=stats)
    print(f"  {name}: soft chest {stats[0]['verts']}+{stats[1]['verts']} verts, "
          f"radius {stats[0]['radius']:.3f}/{stats[1]['radius']:.3f}, size {size}, soft {softness}")
    return size, sides


# ---------------------------------------------------------------- shared garments (both base bodies)

def _ring_strip(rings, outward, closed=True):
    """Quads between consecutive rings of points (each ring: (k, 3)); normals from `outward` (k, 3)
    per ring or one array for all."""
    P = np.concatenate(rings)
    N = np.concatenate([outward] * len(rings)) if np.ndim(outward) == 2 and len(outward) == len(rings[0]) else outward
    k = len(rings[0])
    I = []
    for i in range(len(rings) - 1):
        for j in range(k if closed else k - 1):
            a, b = i * k + j, i * k + (j + 1) % k
            I += [a, b, a + k, b, b + k, a + k]
    return P, np.asarray(N, float), np.zeros((len(P), 2)) + 0.5, np.array(I)


def cloth_grid(grid, loop=False):
    grid = np.asarray(grid)
    P, N, UV, I = _ring_strip(grid, grid_normals(grid, loop).reshape(-1, 3), closed=False)
    UV[:] = np.stack(np.meshgrid(np.linspace(0, 1, grid.shape[1]), np.linspace(0, 1, len(grid))), -1).reshape(-1, 2)
    return P, N, UV, I


def neck_wrap(surface, neck, profile, segments):
    """Horizontal courses of a collar. The centre front dips towards the throat."""
    a = np.linspace(0, 2 * np.pi, segments + 1)
    dx, dz = np.sin(a), np.cos(a)
    grid = []
    for dy, ease in profile:
        ys = neck[1] + dy - .009 * dz
        radius = surface.radial(neck, a, ys, .13, .048) + ease
        grid.append(np.stack([neck[0] + dx * radius, ys, neck[2] + dz * radius], 1))
    return np.array(grid)


def front_ribbon(surface, neck, ys, centers, widths, start_z):
    """The back of the ribbon touches the shirt; its centre has a soft lengthwise ridge."""
    across = np.array([-1., 0., 1.])
    rows = []
    for i, (x, y, w) in enumerate(zip(centers, ys, widths)):
        xs = x + across * w
        under = np.array([surface.reach((xx, y, neck[2]), (0, 0, 1), .25, start_z - neck[2]) for xx in xs])
        zs = neck[2] + under + .003 + .0025 * (1 - np.abs(across))
        if not i:
            zs += start_z - zs[1] + .001  # tuck the root directly into the wrap
        rows.append(np.stack([xs, np.full_like(xs, y), zs], 1))
    grid = surface.clear_panel(rows, neck, sign=1)
    # Preserve the seam after the penetration check; only the hanging length is free.
    grid[0, :, 2] += start_z - grid[0, 1, 2] + .001
    return grid


def garments(out, v, G, r, face_c):
    """Optional recipe garments for silhouettes (both bases; nothing here touches existing recipes):
    hood=colour, mask=colour, helmet=(colour, "kettle" | "crest", crest colour), mantle=colour,
    tabard=(colour, accent, hem y). Head pieces carry the head weight (they turn with the head) and sit
    on the head part; the tabard below the hips is two cloth chains (front, back). face_c: the centre the
    builder shades the face around (the mask is placed from it: hair makes the head's bounds unreliable)."""
    keys = ("hood", "mask", "helmet", "mantle", "tabard")
    if not any(r.get(k) for k in keys):
        return
    head_id = rig.PART["head"]
    white = rig.white()
    head_pts = np.concatenate([it["P"][it["part"] == head_id] for it in out.items])
    neck = G[v.bones["neck"]][:3, 3]
    head_pts = head_pts[head_pts[:, 1] > neck[1] + 0.02]
    lo, hi = head_pts.min(0), head_pts.max(0)
    hc, hr = (lo + hi) / 2, (hi - lo) / 2
    sh = abs(G[v.bones["leftUpperArm"]][0, 3])  # shoulder joint half width
    sh_y = G[v.bones["leftUpperArm"]][1, 3]
    hips = G[v.bones["hips"]][:3, 3]

    def put(P, N, I, color, part, head_w=0.0, outline=True):
        UV = np.zeros((len(P), 2)) + 0.5
        out.emit(np.asarray(P, float), np.asarray(N, float), UV, np.asarray(I), "anime_white", white, color,
                 np.full(len(P), head_w), outline, part=part)

    def shell(c, rad, keep, seg=20):
        """Ellipsoid triangles whose centroid direction passes keep(n) (n: unit directions, (m, 3))."""
        P, N, _, I = ellipsoid(c, rad, seg, 0)
        tri = I.reshape(-1, 3)
        n = N[tri].mean(1)
        n /= np.linalg.norm(n, axis=1, keepdims=True)
        tri = tri[keep(n)]
        used = np.unique(tri)
        remap = np.zeros(len(P), np.int64)
        remap[used] = np.arange(len(used))
        return P[used], N[used], remap[tri].reshape(-1)

    if r.get("helmet"):
        col, style = r["helmet"][0], r["helmet"][1]
        c = hc + [0, 0.004, 0]
        rad = hr * 1.07 + 0.006
        P, N, I = shell(c, rad, lambda n: n[:, 1] > (0.02 if style == "kettle" else -0.08))
        put(P, N, I, col, head_id, 1.0)
        if style == "kettle":  # a wide brim at the dome's rim
            y = c[1] + rad[1] * 0.06
            ang = np.linspace(0, 2 * math.pi, 33)[:-1]
            ring = lambda s, dy: np.stack([c[0] + np.sin(ang) * (rad[0] * s), np.full(len(ang), y + dy),
                                           c[2] + np.cos(ang) * (rad[2] * s)], 1)
            out_n = np.stack([np.sin(ang), np.zeros(len(ang)), np.cos(ang)], 1)
            for dy, ny in ((0.004, 1.0), (-0.004, -1.0)):  # top and underside of the brim
                P, N, UV, I = _ring_strip([ring(0.95, dy), ring(1.55, dy - 0.03)], out_n * 0.3 + [0, ny, 0])
                put(P, N, I, col, head_id, 1.0, outline=False)  # two thin skins: a hull would show between
        else:  # a crest running front to back over the top
            t = np.linspace(-0.45 * math.pi, 1.2 * math.pi, 12)
            pts = [c + [0, math.sin(a) * rad[1] * 1.12, math.cos(a) * rad[2] * 1.1] for a in t if math.sin(a) > -0.2]
            P, N, _, I = tube(pts, [0.016] * len(pts), 6)
            put(P, N, I, r["helmet"][2], head_id, 1.0)
    if r.get("hood"):
        c = hc + [0, 0.005, -0.012]
        rad = hr * 1.12 + 0.012
        # open for the face (front, between brow and chin) and the neck
        face = lambda n: (n[:, 2] > 0.32) & (n[:, 1] > -0.62) & (n[:, 1] < 0.5)
        P, N, I = shell(c, rad, lambda n: ~face(n) & (n[:, 1] > -0.8))
        put(P, N, I, r["hood"], head_id, 1.0)
        # capelet from inside the hood's rim down over the shoulders (torso, so the hood can turn over it)
        ang = np.linspace(0, 2 * math.pi, 29)[:-1]
        rings = []
        for t in np.linspace(0, 1, 5):
            y = c[1] - rad[1] * 0.62 - (c[1] - rad[1] * 0.62 - (sh_y - 0.06)) * t
            rx = rad[0] * 0.85 + (sh + 0.075 - rad[0] * 0.85) * t ** 0.8
            rz = rad[2] * 0.8 + (0.135 - rad[2] * 0.8) * t ** 0.8
            rings.append(np.stack([c[0] + np.sin(ang) * rx, np.full(len(ang), y), neck[2] + np.cos(ang) * rz], 1))
        out_n = np.stack([np.sin(ang), np.full(len(ang), 0.5), np.cos(ang)], 1)
        P, N, UV, I = _ring_strip(rings, out_n)
        put(P, N, I, r["hood"], rig.PART["torso"])
    if r.get("mask"):
        # a bandana over nose and mouth, following the head's contour (+6 mm), dipping to the chin in front
        A = 40
        ang = np.linspace(0, 2 * math.pi, A + 1)[:-1]
        c = np.asarray(face_c, float)
        y_top, y_bot = c[1] - 0.022, c[1] - 0.072
        band = head_pts[(head_pts[:, 1] > y_bot - 0.02) & (head_pts[:, 1] < y_top + 0.01)]
        band = band[np.hypot(band[:, 0] - c[0], band[:, 2] - c[2]) < 0.095]  # the face, not the hair around it
        d = band[:, [0, 2]] - c[[0, 2]]
        a = np.arctan2(d[:, 0], d[:, 1]) % (2 * math.pi)
        rr = np.zeros(A)
        b = (a / (2 * math.pi) * A).astype(int) % A
        np.maximum.at(rr, b, np.hypot(d[:, 0], d[:, 1]))
        rr = np.maximum.reduce([np.roll(rr, k) for k in (-1, 0, 1)]) + 0.006
        dirs = np.stack([np.sin(ang), np.zeros(A), np.cos(ang)], 1)
        front = np.clip(np.cos(ang), 0, 1)
        top = c + dirs * rr[:, None]
        top[:, 1] = y_top
        bot = c + dirs * (rr + 0.006)[:, None]
        bot[:, 1] = y_bot - 0.025 * front
        P, N, UV, I = _ring_strip([top, bot], dirs + [0, 0.05, 0])
        put(P, N, I, r["mask"], head_id, 1.0)
    if r.get("mantle"):
        # a fur ring over the shoulders, fuller at the back
        ang = np.linspace(0, 2 * np.pi, 37)
        grid = []
        for t, loft in ((0, .004), (.18, .015), (.48, .023), (.82, .017), (1, .006)):
            y = neck[1] - .003 - t * (neck[1] - sh_y + .035 - .012 * np.cos(ang))
            y += .003 * np.sin(9 * ang) * t  # broken edge of the fur, fuller over the back
            rr = out.worn.radial(neck, ang, y, sh + .12, .05 + .07 * t) + loft * (1.2 - .2 * np.cos(ang))
            grid.append(np.stack([neck[0] + np.sin(ang) * rr, y, neck[2] + np.cos(ang) * rr], 1))
        P, N, _, I = cloth_grid(grid, loop=True)
        put(P, N, I, r["mantle"], rig.PART["torso"])
    if r.get("tabard"):
        col, accent, hem = r["tabard"]
        # One curved panel per side, with the faction stripe in the fabric rather than
        # a second sheet hovering in front. Release the panels at the hip, not the chest.
        xs = np.array([-.104, -.078, -.052, -.024, -.021, 0., .021, .024, .052, .078, .104])
        top = neck[1] - .042
        mid = (hips[1] + hem) / 2
        ys = np.r_[top, top - .03, top - .056, top - .059, top - .087, top - .090,
                   np.linspace(top - .12, hips[1], 9), np.linspace(hips[1], mid, 5)[1:], np.linspace(mid, hem, 5)[1:]]
        y_hip = np.flatnonzero(ys == hips[1])[0]
        edges = []
        for side, sign in (("front", 1), ("back", -1)):
            rows = []
            for y in ys:
                axis = np.interp(y, [hips[1], top], [hips[2], neck[2]])
                d = np.array([out.worn.reach((x, y, axis), (0, 0, sign), .25, np.nan) for x in xs])
                good = np.isfinite(d)
                d = np.interp(xs, xs[good], d[good]) if good.any() else np.full_like(xs, .085)
                z = sign * axis + d + .0045
                if y < hips[1]:
                    free = (hips[1] - y) / (hips[1] - hem)
                    # Bridge the gap between the legs, leave some stride room and a soft
                    # fold in the hanging fabric. Do not shrink-wrap the individual thighs.
                    z = np.maximum(z + .004 * free, sign * rows[y_hip][:, 2] + free * (.013 + .005 * np.cos(50 * xs)))
                rows.append(np.stack([xs, np.full_like(xs, y), sign * z], 1))
            grid = out.worn.clear_panel(rows, hips, sign)
            edges.append(grid[0])
            chains = out.chain(f"cloth_tabard_{side}", "hips", grid[[y_hip, np.argmin(abs(ys - mid))], len(xs)//2], swing=.6)
            parts = np.select([ys > hips[1] + .025, ys >= hips[1], ys > mid],
                              [rig.PART["torso"], rig.PART["hips"], chains[0]], default=chains[1])
            stripe = np.broadcast_to(np.abs(xs) <= .021, grid.shape[:2]).copy()
            if side == "front":
                stripe[(ys <= top - .059) & (ys >= top - .087)] = True
            colors = np.where(stripe[..., None], hex2(accent), hex2(col))
            P, N, UV, I = cloth_grid(grid)
            part = np.repeat(parts, len(xs))
            fitted = P[:, 1] >= hips[1]
            body = out.body_ref[2][out.body_ref[0].query(P[fitted])[1]]
            # Only hips or torso anchor the attached panel; never bind it to a passing arm or thigh.
            part[fitted] = np.where(body == rig.PART["hips"], rig.PART["hips"], rig.PART["torso"])
            put(P, sign * N, I, colors.reshape(-1, 3), part)
        # The panels actually go over the shoulders. End each strap on the identical
        # panel edge with the same torso binding; the neckline between the straps stays open.
        for cols in (slice(0, 3), slice(-3, None)):
            front, back = (edge[cols] for edge in edges)
            bridge = [front]
            for t in (.2, .4, .6, .8):
                row = front * (1 - t) + back * t
                for p in row:
                    base = top - .04
                    p[1] = base + out.worn.reach((p[0], base, p[2]), (0, 1, 0), .10,
                                                 .04 + .025 * np.sin(np.pi * t)) + .003
                bridge.append(row)
            P, N, UV, I = cloth_grid(bridge + [back])
            put(P, -N, I, col, rig.PART["torso"])


# ---------------------------------------------------------------- the generator

class Generator:
    def __init__(self):
        self.vrm = Vrm(fetch(BASE_URL, "vrm/VRM1_Constraint_Twist_Sample.vrm"))
        v = self.vrm
        # clothes copy their skin weights from the nearest body vertex, so they move exactly with
        # the skin under them when posed (the base's own cloth bones only suit its T-pose)
        from scipy.spatial import cKDTree
        body = next(pr for pr in v.prims if pr["mat"].startswith("Body"))
        tree = cKDTree(body["pos"])
        body_nodes = np.array(body["skin_joints"])
        for pr in v.prims:
            if pr["mat"].startswith(("Tops", "Bottoms", "Shoes")):
                _, nn = tree.query(pr["pos"])
                remap = {n: k for k, n in enumerate(pr["skin_joints"])}
                missing = [n for n in body_nodes if n not in remap]
                if missing:  # extend this primitive's joint list with the body's joints
                    skin_nodes = list(pr["skin_joints"]) + missing
                    pr["ibm"] = np.concatenate([pr["ibm"], body["ibm"][[list(body_nodes).index(n) for n in missing]]])
                    pr["skin_joints"] = skin_nodes
                    remap = {n: k for k, n in enumerate(skin_nodes)}
                pr["joints"] = np.vectorize(lambda j: remap[body_nodes[j]])(body["joints"][nn])
                pr["weights"] = body["weights"][nn]
        for pr, w in _subtree_weights(v, ("upperChest", "chest")):
            pr["body_w"] = w
        nparts = rig.node_parts(v)
        for pr in v.prims:
            pr["part"] = rig.prim_parts(v, pr, nparts)
        head_nodes = set(v.subtree(v.bones["head"]))
        self.head_joint = {}
        for pr in v.prims:
            hj = np.array([j in head_nodes for j in pr["skin_joints"]])
            pr["head_w"] = (pr["weights"] * hj[pr["joints"]]).sum(1) / np.maximum(pr["weights"].sum(1), 1e-8)

    def build(self, name, r):
        """Returns (Mesh, {layer name: Layer}, preview items) for one recipe."""
        if r.get("base") == "seed":
            self.seed = getattr(self, "seed", None) or SeedGenerator()
            return self.seed.build(name, r)
        v = self.vrm
        hs = r.get("head", 1.0)
        arm = r.get("arm_down", 68)
        sleeves = lambda s: [f"J_Bip_{s}_UpperArm", f"J_Aim_{s}_TopsUpperArm", f"J_Roll_{s}_UpperArm"]
        # the shoulder takes part of the swing so the shirt's shoulder seam doesn't tear open
        ops = [("leftShoulder", _rot([0, 0, 1], -arm * 0.22)), ("rightShoulder", _rot([0, 0, 1], arm * 0.22)),
               (sleeves("L"), _rot([0, 0, 1], -arm * 0.78) @ _rot([1, 0, 0], -6)),
               (sleeves("R"), _rot([0, 0, 1], arm * 0.78) @ _rot([1, 0, 0], -6)),
               ("leftLowerArm", _rot([0, 1, 0], -18 - r.get("elbow", 0))),
               ("rightLowerArm", _rot([0, 1, 0], 18 + r.get("elbow", 0))),
               ("spine", _rot([1, 0, 0], r.get("lean", 0))),
               ("head", _rot([1, 0, 0], r.get("tilt", 0)) @ _rot([0, 1, 0], r.get("turn", 0)) @ np.diag([hs, hs, hs, 1]))]
        # optional extra rotations applied first, in the base's T-pose (the viewmodel curls fingers this way)
        ops = [(b, _rot(axis, deg)) for b, axis, deg in r.get("pre_ops", ())] + ops
        G = v.pose(ops)
        morph = r.get("morph", {})
        torso = rig.PART["torso"]

        # textures
        T = {}
        im = v.images
        T[0] = tint(im[0], r["skin"])
        T[9] = face_texture(im[9], r["skin"], **r.get("face", {}))
        T[8] = draw_iris(im[8], r["eyes"], r.get("iris", "round"))
        T[13] = tint(im[13], r["brow"])
        T[15] = tint(im[15], r["hair"])
        T[5] = tint(im[5], r["hair"])
        T[4] = tint(im[4], r["top"])
        T[2] = tint(im[2], r["bottom"], keep=0.0) if r.get("bottom_tex", True) else flat(r["bottom"])
        T[3] = tint(im[3], r["shoes"])
        if r.get("blood"):
            T[4] = splatter(T[4], r["blood"], 4)
            T[2] = splatter(T[2], r["blood"], 2)
            T[0] = splatter(T[0], r["blood"] * 0.6, 7, region=(0, 0.5, 1, 1))
        tops_white = im[4]
        cloth = tint(tops_white, "#ffffff")  # shared neutral cloth: colour comes from the vertices

        out = _Out(name)
        out.pivots = rig.pivots(v, G)

        # soft-body chest: bust = (size, softness) per recipe; 0 opts out (child-coded recipes), an
        # unmarked name hashes to a stable default so those characters still differ from each other
        bust = r.get("bust")
        if bust is None:
            h = zlib.crc32(name.encode())
            bust = (0.9 + (h % 31) / 100, 0.35 + ((h >> 16) % 31) / 100)
        if bust:
            out.soft = _soft_region(out, v, G, morph, r, name, *bust)

        out.set_fit_skin(v, G, morph, [pr for pr in v.prims if pr["mat"].startswith("Body")])

        def emit(P, N, UV, I, img, key, head_w, outline, smooth_face=False, color="#ffffff", body_w=None, part=None,
                 fit=False, claim=False):
            if isinstance(key, int):
                lname, limg, color = target(key, img)
                out.emit(P, N, UV, I, lname, limg, color, head_w, outline, smooth_face, preview=img, body_w=body_w,
                         part=part, fit=fit, claim=claim)
            else:
                out.emit(P, N, UV, I, key, img, color, head_w, outline, smooth_face, body_w=body_w, part=part,
                         fit=fit, claim=claim)

        # Texture sharing: tinted pieces use one neutral (greyscale) base layer shared by every character
        # and take their colour from the vertices; only faces, irises and blood-damaged pieces are unique.
        unique = {9, 8} | ({0, 4, 2} if r.get("blood") else set())
        tint_of = {0: r["skin"], 13: r["brow"], 15: r["hair"], 5: r["hair"], 4: r["top"], 2: r["bottom"], 3: r["shoes"]}

        def target(key, img):
            """(layer name, layer image, vertex colour) for a texture key of the base."""
            if key in unique:
                return f"{name}_t{key}", img, "#ffffff"
            if key in tint_of:
                return f"anime_t{key}", tint(im[key], "#ffffff"), tint_of[key]
            return f"anime_t{key}", im[key], "#ffffff"

        head_c = G[v.bones["head"]][:3, 3] + np.array([0, 0.07 * hs, 0.01])
        # body triangles hidden under clothing are dropped (about a third of the body)
        from scipy.spatial import cKDTree
        cloth_P = np.concatenate([v.skin(pr, G, morph)[0] for pr in v.prims if pr["mat"].startswith(("Tops", "Bottoms", "Shoes"))])
        cloth_tree = cKDTree(cloth_P)
        hem = r["skirt"][0] if r.get("skirt") else None
        hip_y = G[v.bones["hips"]][1, 3]
        cut = r.get("hair_cut")  # hair ends at this many metres below the head pivot (None = as modelled)
        ref, worn = [], []
        for pr in v.prims:
            if pr["mat"].startswith("HairBack") and r.get("hair_back") is False:
                continue
            P, N = v.skin(pr, G, morph)
            if pr["mat"].startswith(("Hair", "HairBack")) and cut is not None:
                # shorter cuts: everything below the line is gathered up into a soft bob
                _hair_cut(P, G[v.bones["head"]][1, 3] - cut, head_c)
            face = pr["mat"].startswith(("Face_", "FaceMouth"))
            if face:  # anime faces shade as a smooth ball, not by their actual creases
                sph = P - head_c
                sph /= np.linalg.norm(sph, axis=1, keepdims=True)
                N = sph * 0.75 + N * 0.25
                N /= np.linalg.norm(N, axis=1, keepdims=True)
            img = T.get(pr["tex"], im[pr["tex"]])
            uv = pr["uv"]
            idx = pr["idx"]
            if pr["mat"].startswith("Body"):
                dist, _ = cloth_tree.query(P)
                hidden = dist < 0.012
                if hem is not None:
                    hc = G[v.bones["hips"]][:3, 3]
                    inside = np.hypot(P[:, 0] - hc[0], P[:, 2] - hc[2]) < 0.15
                    in_skirt = (P[:, 1] > hem + 0.04) & (P[:, 1] < hip_y) & inside & ~hidden
                    hidden |= in_skirt
                    # rig: the legs dropped inside the skirt come back as hidden joint geometry, so a
                    # stride does not leave the shoes floating under the hem (added after the LOD split)
                    tri = idx.reshape(-1, 3)
                    legs = tri[hidden[tri].all(1) & in_skirt[tri].any(1)]
                    if len(legs):
                        out.extra.append(dict(P=P, N=N, uv=uv, idx=legs.reshape(-1), img=img, key=pr["tex"],
                                              head_w=pr["head_w"], body_w=pr["body_w"], part=pr["part"]))
                tri = idx.reshape(-1, 3)
                idx = tri[~hidden[tri].all(1)].reshape(-1)
            emit(P, N, uv, idx, img, pr["tex"], pr["head_w"], not pr["mat"].startswith(NO_OUTLINE), face,
                 body_w=pr["body_w"], part=pr["part"], fit=pr["mat"].startswith(("Tops", "Bottoms")),
                 claim=pr["mat"].startswith("Body"))
            ref.append((P, pr["body_w"], pr["part"]))
            if pr["mat"].startswith(("Body", "Tops", "Bottoms")):
                worn.append((P, idx, pr["part"]))
        _set_body_ref(out, ref)
        out.worn = WornSurface(worn)
        # Outer layers are cut from the already morphed body. Applying the morph again
        # at emit would lift the ribbon or cloak away from a larger chest.
        out.soft = None

        hair_img = T[15]
        hair_P = np.concatenate([v.skin(pr, G, morph)[0] for pr in v.prims if pr["mat"].startswith("Hair_")])
        if cut is not None:  # ties sit on the bob the cut leaves, not on the modelled hair
            _hair_cut(hair_P, G[v.bones["head"]][1, 3] - cut, head_c)
        top_y = hair_P[:, 1].max()

        def back_at(y):  # the bob's back surface at this height
            band = hair_P[np.abs(hair_P[:, 1] - y) < 0.06]
            return band[:, 2].min() if len(band) else hair_P[:, 2].min()
        body_pts = out.body_ref[0].data if out.body_ref else None

        def body_back(y):  # the back of the body (neck, then shoulders and back) at this height
            if body_pts is None:
                return None
            band = body_pts[(np.abs(body_pts[:, 1] - y) < 0.05) & (np.abs(body_pts[:, 0]) < 0.08)]
            return band[:, 2].min() if len(band) else None

        if r.get("ponytail"):
            L = r["ponytail"]
            ry = top_y - 0.09 * hs
            root = np.array([0, ry, back_at(ry) - 0.012])
            ts = np.linspace(0, 1, 14)
            zs = []
            for t in ts:  # the tie hugs the head, the length falls against whatever is behind it
                y = ry - L * t
                z = back_at(y) if y > hair_P[:, 1].min() else None
                bz = body_back(y)
                z = bz if z is None else (z if bz is None else min(z, bz))
                zs.append(z if z is not None else hair_P[:, 2].min())
            zs = np.array(zs)
            zs = np.convolve(np.pad(zs, 2, mode="edge"), np.ones(5) / 5, mode="valid")  # no kinks
            pts = [np.array([0.03 * t * t * r.get("sway", 0), ry - L * t, z - 0.012])
                   for t, z in zip(ts, zs)]
            rad = [0.045 * hs * (1 - 0.7 * t) * (1 + 0.3 * math.sin(t * math.pi)) for t in np.linspace(0, 1, 14)]
            P, N, UV, I = tube(pts, rad, 12)
            part = None
            if L >= 0.25:  # long ponytails swing: a 3-part chain from the head (short ones stay rigid)
                ids = out.chain("cloth_hair", "head", [pts[0], pts[5], pts[10]], swing=0.8)
                part = np.repeat([ids[0]] * 5 + [ids[1]] * 5 + [ids[2]] * 4, 13)
            emit(P, N, UV * [1, 0.5], I, hair_img, 15, np.ones(len(P)), True, part=part)
            P, N, UV, I = ellipsoid(root + np.array([0, 0, 0.005]), [0.03, 0.02, 0.03], 8, 0)
            emit(P, N, UV, I, flat("#ffffff"), "anime_white", np.ones(len(P)), True, color=r.get("tie", "#7a2d2d"))
        if r.get("bun"):
            by = top_y - 0.12 * hs
            c = np.array([0, by, back_at(by) - 0.025])
            P, N, UV, I = ellipsoid(c, np.array([0.065, 0.055, 0.058]) * hs)
            emit(P, N, UV, I, hair_img, 15, np.ones(len(P)), True)
        if r.get("skirt"):
            hem, width, color = r["skirt"]
            hipy = G[v.bones["hips"]][1, 3]
            P, N, UV, I = skirt(out.worn, hipy + 0.07, hem, width, G[v.bones["hips"]][:3, 3])
            # cloth: 8 vertical strips of 2 bands that the engine springs about the waist and the knee line.
            # The skirt is one connected surface, so neighbouring strips stretch rather than part, and the
            # waist ring stays on the hips (it never pulls away from the body).
            rings, A, S, mid = 10, 40, 8, 5
            ring, k = np.divmod(np.arange(len(P)), A + 1)
            strip = np.minimum((k % A) * S // A, S - 1)
            part = np.full(len(P), rig.PART["hips"])
            for st in range(S):
                kc = int(round((st + 0.5) * A / S))
                ia, ib = out.chain([f"cloth_skirt_{st}_a", f"cloth_skirt_{st}_b"], "hips",
                                   [P[kc], P[mid * (A + 1) + kc]], swing=0.8)
                part[(strip == st) & (ring > 0) & (ring < mid)] = ia
                part[(strip == st) & (ring >= mid)] = ib
            emit(P, N, UV, I, cloth, "anime_cloth", np.zeros(len(P)), True, color=color, part=part)
        if r.get("scarf"):
            nk = G[v.bones["neck"]][:3, 3]
            wrap = neck_wrap(out.worn, nk, [(.018, .003), (.013, .010), (.004, .009), (-.002, .004),
                                            (-.009, .012), (-.018, .009), (-.024, .003)], 32)
            P, N, UV, I = cloth_grid(wrap, loop=True)
            emit(P, N, UV, I, cloth, "anime_cloth", np.zeros(len(P)), True, color=r["scarf"], part=torso)
            root = wrap[-1, 2]  # under the front fold, not several cm in front of it
            t = np.linspace(0, 1, 25)
            grid = front_ribbon(out.worn, nk, root[1] - .265 * t, root[0] + .022 * t,
                                .018 - .004 * t, root[2])
            grid[-1, :, 1] -= [.004, .014, .024]  # bias-cut tip
            P, N, UV, I = cloth_grid(grid)
            ids = out.chain("cloth_scarf", "torso", grid[[0, 8, 16], 1], swing=1.0)
            rows = np.array([torso] + [ids[0]] * 7 + [ids[1]] * 8 + [ids[2]] * 9)
            emit(P, N, UV, I, cloth, "anime_cloth", np.zeros(len(P)), True, color=r["scarf"],
                 part=np.repeat(rows, grid.shape[1]))
        if r.get("cloak"):
            # a hooded cloak: a cone from the shoulders, open at the front, down to the knees
            nk = G[v.bones["neck"]][:3, 3]
            col, hem = r["cloak"]
            A = 48
            ang = np.linspace(.2 * np.pi, 1.8 * np.pi, A + 1)  # open at the front
            dx, dz = np.sin(ang), np.cos(ang)
            length = nk[1] - hem
            drops = np.r_[np.linspace(.006, .18, 10), np.linspace(.22, length, 6)]
            grid = []
            for drop in drops:
                t = drop / length
                y = nk[1] - drop
                cut = (.10 + .22 * t ** .7 + .015 * np.sin(7 * ang) * t) / np.hypot(dx, dz / .8)
                if drop < .25:
                    touch = out.worn.radial(nk, ang, y, .245, .05 if drop < .025 else cut) + .005
                    loose = smoothstep((drop - .07) / .17)
                    cut = np.maximum(touch, (1 - loose) * touch + loose * cut)
                grid.append(np.stack([nk[0] + dx * cut, np.full_like(dx, y), nk[2] + dz * cut], 1))
            grid = np.array(grid)
            # Protect the shoulder yoke, including points between the radial samples. The
            # lower cloak hangs behind the arms: don't inflate it around the elbows/hands.
            collar = grid[0].copy()
            grid[:10] = out.worn.clear_panel(grid[:10], nk, clearance=.006)
            grid[0] = collar  # neckline stays pinned; allow ease only below the edge
            P, N, UV, I = cloth_grid(grid)
            UV *= [3, 2]
            if r.get("blood"):
                img, key, c = splatter(tint(tops_white, col), r["blood"], 11), f"{name}_cloak", "#ffffff"
            else:
                img, key, c = cloth, "anime_cloth", col
            P = np.array(P)
            ring, k = np.divmod(np.arange(len(P)), A + 1)
            shoulder = out.body_ref[2][out.body_ref[0].query(P)[1]]
            arm = np.isin(shoulder, [rig.PART["upperarm_L"], rig.PART["upperarm_R"]])
            release = int(np.searchsorted(drops, .18))
            mid = int(np.searchsorted(drops, (.18 + length) / 2))
            part = np.where((ring < release) & arm, shoulder, torso)
            for j, (k0, k1) in enumerate(((0, 16), (16, 33), (33, A + 1))):  # left, back, right panels
                kc = (k0 + min(k1, A)) // 2
                i0, i1 = out.chain(f"cloth_coat_{j}", "torso", grid[[release, mid], kc], swing=0.6)
                part[(k >= k0) & (k < k1) & (ring >= release) & (ring < mid)] = i0
                part[(k >= k0) & (k < k1) & (ring >= mid)] = i1
            emit(P, np.array(N, float), np.array(UV), np.array(I), img, key, np.zeros(len(P)), True, color=c,
                 part=part)

        garments(out, v, G, r, head_c)
        import catfolk  # here, not at the top: catfolk builds on this module
        catfolk.add(out, r, head_c, ("anime_t15", tint(im[15], "#ffffff")), ("anime_t15", "anime_t5"))
        for e in out.extra:
            used = np.unique(e["idx"])
            remap = np.zeros(len(e["P"]), np.int64)
            remap[used] = np.arange(len(used))
            e["emit"] = lambda e=e, used=used, remap=remap: emit(
                e["P"][used], e["N"][used], e["uv"][used], remap[e["idx"]], e["img"], e["key"], e["head_w"][used], True,
                body_w=e["body_w"][used], part=e["part"][used])
        return out.finish(r.get("height", 1.0))


# ---------------------------------------------------------------- second base: Seed-san (male)

SEED_URL = "https://raw.githubusercontent.com/vrm-c/vrm-specification/master/samples/Seed-san/vrm/Seed-san.vrm"
# Seed-san's clothes atlas (1024 px): the front panel of the tunic, which becomes a blazer front
SEED_FRONT = dict(neck=(370, 147), left=(303, 134), right=(437, 134), tip=(370, 262), panel=(140, 470, 262, 492),
                  badge=(418, 182))


def _islands(idx, n):
    """Connected components of a triangle list (UV seams split vertices, so these are UV islands)."""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    tri = idx.reshape(-1, 3)
    a = np.concatenate([tri[:, 0], tri[:, 1], tri[:, 2]])
    b = np.concatenate([tri[:, 1], tri[:, 2], tri[:, 0]])
    _, lab = connected_components(coo_matrix((np.ones(len(a)), (a, b)), shape=(n, n)), directed=False)
    return lab


def blazer_texture(base, pr, r):
    """Seed-san's tunic atlas -> blazer over a shirt and tie, trousers below, painted in UV space.
    Each UV island is classed by its bind-pose position (trousers / shirt collar / blazer)."""
    blazer, trousers, shirt = r["top"], r["bottom"], r.get("shirt", "#f3f0ea")
    trim, tie = r.get("trim", "#d6a845"), r.get("tie", "#2d4f8e")
    rgb = lambda c: tuple(int(x * 255) for x in hex2(c))
    W, H = base.size
    a = np.asarray(base, np.float32) / 255
    l = (a * [0.299, 0.587, 0.114]).sum(-1)
    piping = (a[..., 2] > a[..., 0] + 0.15)  # the base's blue trims and badge become gold piping
    shade = 0.62 + 0.38 * np.clip(l / np.percentile(l, 90), 0, 1)  # keeps folds, lifts the dark belt
    # the front panel loses its small printed details (a badge) but keeps the broad folds
    y0, y1, x0, x1 = SEED_FRONT["panel"]
    shade[y0:y1, x0:x1] = np.asarray(Image.fromarray((shade[y0:y1, x0:x1] * 255).astype(np.uint8))
                                     .filter(ImageFilter.MedianFilter(15)), np.float32) / 255
    lab = _islands(pr["idx"], len(pr["pos"]))
    tri = pr["idx"].reshape(-1, 3)
    cls = Image.new("L", (W, H), 0)  # 0 blazer, 1 trousers
    dr = ImageDraw.Draw(cls)
    for k in np.unique(lab):
        p = pr["pos"][lab == k]
        c = p.mean(0)
        kind = 1 if c[1] < 0.66 else 0
        if kind:
            for t in tri[lab[tri[:, 0]] == k]:
                dr.polygon([(pr["uv"][j, 0] * W, pr["uv"][j, 1] * H) for j in t], fill=kind, outline=kind)
    cls = np.asarray(cls.filter(ImageFilter.MaxFilter(5)))
    pal = np.array([hex2(blazer), hex2(trousers)], np.float32)
    out = pal[cls] * shade[..., None]
    out[piping & (cls == 0)] = np.array(hex2(trim)) * shade[piping & (cls == 0)][:, None]
    out[piping & (cls == 1)] = np.array(hex2(trousers)) * 0.8
    img = Image.fromarray((np.clip(out, 0, 1) * 255).astype(np.uint8))
    dr = ImageDraw.Draw(img)
    f = SEED_FRONT
    nx, ny = f["neck"]
    (lx, ly), (rx, ry), (tx, ty) = f["left"], f["right"], f["tip"]
    # lapels: a darker fold either side of the opening, gold piping on the edge
    lap = tuple(int(c * 0.72) for c in rgb(blazer))
    dr.polygon([(lx - 26, ly - 2), (lx, ly), (tx, ty), (tx, ty + 34)], fill=lap)
    dr.polygon([(rx + 26, ry - 2), (rx, ry), (tx, ty), (tx, ty + 34)], fill=lap)
    dr.polygon([(lx, ly), (rx, ry), (tx, ty)], fill=rgb(shirt))
    for p0, p1 in (((lx, ly), (tx, ty)), ((rx, ry), (tx, ty)), ((lx - 26, ly - 2), (tx, ty + 34)),
                   ((rx + 26, ry - 2), (tx, ty + 34))):
        dr.line([p0, p1], fill=rgb(trim), width=5)
    dr.polygon([(nx - 9, ny - 12), (nx + 9, ny - 12), (nx + 11, ty - 8), (nx, ty + 4), (nx - 11, ty - 8)], fill=rgb(tie))
    for y in (ty + 50, ty + 110):  # buttons
        dr.ellipse([nx - 6, y - 6, nx + 6, y + 6], fill=rgb(trim))
    bx, by = f["badge"]  # the base's raised chest badge maps here: it becomes a gold pin
    dr.ellipse([bx - 13, by - 9, bx + 13, by + 9], fill=rgb(trim))
    return img


def _smooth(P, idx, sel, iters=12):
    """Laplacian smoothing of the selected vertices (melts toes into a shoe)."""
    tri = idx.reshape(-1, 3)
    n = len(P)
    from scipy.sparse import coo_matrix
    a = np.concatenate([tri[:, 0], tri[:, 1], tri[:, 2], tri[:, 1], tri[:, 2], tri[:, 0]])
    b = np.concatenate([tri[:, 1], tri[:, 2], tri[:, 0], tri[:, 0], tri[:, 1], tri[:, 2]])
    A = coo_matrix((np.ones(len(a)), (a, b)), shape=(n, n)).tocsr()
    deg = np.maximum(np.asarray(A.sum(1)).ravel(), 1)
    P = P.copy()
    for _ in range(iters):
        avg = (A @ P) / deg[:, None]
        P[sel] = P[sel] * 0.4 + avg[sel] * 0.6
    return P


def jaw_target(pos, cheek_y, gonion_y, chin_y, gonion_w=0.86, chin_w=0.012, chin_drop=0.008, back_z=-0.05,
               face_z=0.03):
    """A morph target for an anime jaw (bind space, face looking along +z): the side of the face runs
    nearly straight down from the cheekbone to a corner (the gonion) at about mouth level, then a
    straight line runs to a narrow chin. gonion_w is the jaw width at the corner as a fraction of the
    cheek width; lower gonion_y and wider gonion_w read older and more masculine."""
    sel = pos[:, 2] > face_z  # measure the face itself: the ears would make the jaw too wide
    # the base's own half-width at each height (max |x| per 4 mm slice, smoothed)
    bins = np.arange(chin_y - 0.02, cheek_y + 0.03, 0.004)
    w0 = np.array([np.abs(pos[sel & (np.abs(pos[:, 1] - y) < 0.004), 0]).max(initial=0.0) for y in bins])
    w0 = np.maximum(np.convolve(np.pad(w0, 2, mode="edge"), np.ones(5) / 5, "valid"), 1e-3)
    cheek_w = np.interp(cheek_y, bins, w0)
    gw, cw = cheek_w * gonion_w, chin_w
    new_chin = chin_y - chin_drop

    def target(y):  # the wanted half-width at height y
        return np.where(y >= cheek_y, np.interp(y, bins, w0),
               np.where(y >= gonion_y, cheek_w + (gw - cheek_w) * (cheek_y - y) / (cheek_y - gonion_y),
                        cw + (gw - cw) * np.clip((y - new_chin) / (gonion_y - new_chin), 0, 1)))

    y = pos[:, 1]
    # the chin drops: points below the gonion stretch down towards the new chin
    k = np.clip((gonion_y - y) / (gonion_y - chin_y), 0, 1)
    point = np.exp(-(pos[:, 0] / 0.03) ** 2)
    ny = y - chin_drop * k * (0.4 + 0.6 * point)
    scale = target(ny) / np.interp(y, bins, w0)
    fade = np.clip((pos[:, 2] - back_z) / 0.04, 0, 1) * (y < cheek_y + 0.01)
    d = np.zeros_like(pos)
    d[:, 0] = pos[:, 0] * (scale - 1) * fade
    d[:, 1] = (ny - y) * fade
    d[:, 2] = 0.004 * k * point * fade  # chin slightly forward
    return d


def recolour_iris(img, color, highlight=True, slit=False):
    """Seed-san's faceparts: the two big iris ovals take a new colour (shading kept); optionally drop the
    painted highlights for a flat, tired stare. slit: a cat's vertical pupil instead of the painted round one."""
    a = np.asarray(img, np.float32) / 255
    H, W = a.shape[:2]
    yy, xx = np.mgrid[0:H, 0:W] / np.array([H, W])[:, None, None]
    inside = np.zeros((H, W), bool)
    for cx in (0.255, 0.745):
        inside |= ((xx - cx) / 0.21) ** 2 + ((yy - 0.42) / 0.27) ** 2 < 1
    l = (a * [0.299, 0.587, 0.114]).sum(-1, keepdims=True)
    c = np.asarray(hex2(color), np.float32)
    new = np.clip(c * (0.25 + 1.3 * l), 0, 1)
    if not highlight:
        new = np.minimum(new, c * 0.9)
    if slit:  # a soft-edged vertical slit down each iris, lens-shaped (widest at the iris centre)
        k = np.zeros((H, W))
        for cx in (0.255, 0.745):
            dy = (yy - 0.45) / 0.2
            half = 0.028 * np.sqrt(np.clip(1 - dy ** 2, 0, 1))
            k = np.maximum(k, np.clip(1.5 - np.abs(xx - cx) / np.maximum(half, 1e-4), 0, 1) * (np.abs(dy) < 1))
        new = new * (1 - k[..., None]) + (c * 0.07) * k[..., None]
    out = np.where(inside[..., None], new, a)
    return Image.fromarray((out * 255).astype(np.uint8))


class SeedGenerator:
    """Recipes on Seed-san, a male base (VRM Public License 1.0; credit: "Seed-san model by
    VirtualCast, Inc."). Keeps the hair, head, body and tunic; drops the robot arm, backpack and gear."""

    KEEP = {"hair": ("hair",), "head": ("body_bake", "eye"), "wear": ("body_bake", "body_nm", "huku_bake")}

    def __init__(self):
        self.vrm = Vrm(fetch(SEED_URL, "vrm/Seed-san.vrm"))
        v = self.vrm
        head_nodes = set(v.subtree(v.bones["head"]))
        for pr in v.prims:
            hj = np.array([j in head_nodes for j in pr["skin_joints"]])
            pr["head_w"] = (pr["weights"] * hj[pr["joints"]]).sum(1) / np.maximum(pr["weights"].sum(1), 1e-8)
        for pr, w in _subtree_weights(v, ("upperChest", "chest")):
            pr["body_w"] = w
        nparts = rig.node_parts(v)
        for pr in v.prims:
            pr["part"] = rig.prim_parts(v, pr, nparts)
        self.prims = [pr for pr in v.prims if pr["mat"] in self.KEEP.get(pr["mesh"], ())]
        for pr in self.prims:
            if pr["mat"] == "huku_bake":
                # Only the main front/back tunic islands span both the waist and chest.
                # Bind-space selection stays stable when the sleeves swing next to the body.
                from scipy.spatial import cKDTree
                B = pr["pos"]
                lab = _islands(pr["idx"], len(B))
                waist, chest = (v.rest[v.bones[b]][1, 3] for b in ("spine", "chest"))
                panels = np.zeros(len(B), bool)
                for k in np.unique(lab):
                    ys = B[lab == k, 1]
                    if ys.min() < waist and ys.max() > chest:
                        panels[lab == k] = True
                # Leave the entire skirt of the tunic loose and protect the overlapping
                # collar facings, armholes, piping and belt. No nearest-skin fallback.
                ease = np.clip((cKDTree(B[~panels]).query(B)[0] - .006) / .018, 0, 1)
                pr["tunic_fit"] = panels * ease * np.clip((B[:, 1] - waist - .025) / .04, 0, 1)
            if pr["mesh"] == "head":
                pr["targets"]["jaw"] = jaw_target(pr["pos"], cheek_y=1.385, gonion_y=1.338, chin_y=1.30)

    def build(self, name, r):
        v = self.vrm
        hs = r.get("head", 1.0)
        arm = r.get("arm_down", 72)
        ops = [("leftShoulder", _rot([0, 0, 1], -arm * 0.15)), ("rightShoulder", _rot([0, 0, 1], arm * 0.15)),
               ("leftUpperArm", _rot([0, 0, 1], -arm * 0.85) @ _rot([1, 0, 0], -5)),
               ("rightUpperArm", _rot([0, 0, 1], arm * 0.85) @ _rot([1, 0, 0], -5)),
               ("leftLowerArm", _rot([0, 1, 0], -12 - r.get("elbow", 0))),
               ("rightLowerArm", _rot([0, 1, 0], 12 + r.get("elbow", 0))),
               ("spine", _rot([1, 0, 0], r.get("lean", 0))),
               ("head", _rot([1, 0, 0], r.get("tilt", 0)) @ _rot([0, 1, 0], r.get("turn", 0)) @ np.diag([hs, hs, hs, 1]))]
        G = v.pose(ops)
        morph = dict(r.get("morph", {}), jaw=r.get("jaw", 0.0))
        im = v.images
        out = _Out(name)
        out.pivots = rig.pivots(v, G)
        hand_nodes = set(v.subtree(v.bones["leftHand"])) | set(v.subtree(v.bones["rightHand"]))
        hem_y, ankle_y = r.get("trouser_hem", 0.3), 0.085
        skin, legs, shoes = np.array(hex2(r["skin"])), np.array(hex2(r["bottom"])), np.array(hex2(r["shoes"]))
        head_c = G[v.bones["head"]][:3, 3] + np.array([0, 0.08 * hs, 0.02])

        neutral_skin = np.asarray(im[4], np.float32) / 255
        # the gloves are painted dark navy in the skin atlas: lift them to skin brightness
        navy = (neutral_skin[..., 2] > neutral_skin[..., 0] + 0.06) | (neutral_skin.mean(-1) < 0.35)
        neutral_skin[navy] = np.median(neutral_skin[~navy], axis=0) * (0.92 + 0.08 * neutral_skin[navy].mean(-1, keepdims=True))
        skin_img = tint(Image.fromarray((neutral_skin * 255).astype(np.uint8)), "#ffffff")

        shirt = np.array(hex2(r.get("shirt", "#f3f0ea")))
        ref, worn = [], []  # body weights; drawn skin/tunic triangles for garment contact
        from scipy.spatial import cKDTree
        out.set_fit_skin(v, G, morph, [pr for pr in self.prims if pr["mesh"] == "wear" and pr["mat"] == "body_bake"])
        cloth_tree = cKDTree(np.concatenate([v.skin(pr, G, morph)[0] for pr in self.prims if pr["mat"] == "huku_bake"]))
        for pr in self.prims:
            P, N = v.skin(pr, G, morph)
            B = pr["pos"]  # bind pose, for regions
            mat, uv, idx = pr["mat"], pr["uv"], pr["idx"]
            if pr["mesh"] == "hair":
                out.emit(P, N, uv, idx, "seed_hair", tint(im[0], "#ffffff"), r["hair"], pr["head_w"], True,
                         preview=tint(im[0], r["hair"]), body_w=pr["body_w"], part=pr["part"])
            elif mat == "eye":
                eyes = recolour_iris(im[7], r["eyes"], r.get("highlight", True), slit=r.get("iris") == "slit")
                out.emit(P, N, uv, idx, f"{name}_eyes", eyes, "#ffffff", pr["head_w"], False, body_w=pr["body_w"],
                         part=pr["part"])
            elif mat == "huku_bake":
                # the straps hanging off the shorts go (anything weighted to the rope bones)
                rope_j = {k for k, j in enumerate(pr["skin_joints"]) if "rope" in v.nodes[j].get("name", "")}
                hang = (np.isin(pr["joints"], list(rope_j)) * pr["weights"]).sum(1) > 0.05
                lab = _islands(idx, len(P))
                tri = idx.reshape(-1, 3)
                idx = tri[~np.isin(lab[tri[:, 0]], np.unique(lab[hang]))].reshape(-1)
                if r.get("tabard"):  # the tunic's flaps behind a tabard's lower panels would push through it
                    hy = G[v.bones["hips"]][1, 3]
                    skin = cKDTree(np.concatenate([v.skin(q, G, morph)[0] for q in self.prims if q["mat"] == "body_bake"]))
                    loose = skin.query(P)[0] > 0.015  # the flaps hang off the body; the shorts hug it and stay
                    under = (np.abs(P[:, 0]) < 0.1) & (P[:, 1] < hy) & (P[:, 1] > r["tabard"][2] - 0.02) & loose
                    tri = idx.reshape(-1, 3)
                    idx = tri[~under[tri].all(1)].reshape(-1)
                out.cloth_fit(P, pr["part"], tri=idx.reshape(-1, 3), n=N, weight=pr["tunic_fit"])
                out.emit(P, N, uv, idx, f"{name}_clothes", blazer_texture(im[2], pr, r), "#ffffff", pr["head_w"], True,
                         body_w=pr["body_w"], part=pr["part"])
                worn.append((P, idx, pr["part"]))
            else:
                col = np.tile(skin, (len(P), 1))
                if pr["mesh"] == "head":  # anime faces shade as a smooth ball, not by their actual creases
                    sph = P - head_c
                    sph /= np.linalg.norm(sph, axis=1, keepdims=True)
                    N = sph * 0.7 + N * 0.3
                    N /= np.linalg.norm(N, axis=1, keepdims=True)
                elif mat == "body_nm":  # the forearm sleeves; the hands stay skin
                    hj = np.array([j in hand_nodes for j in pr["skin_joints"]])
                    on_hand = (pr["weights"] * hj[pr["joints"]]).sum(1) > 0.5
                    col[~on_hand] = hex2(r["top"])
                else:
                    # the shirt fills the tunic's wide neckline; trousers and shoes over the bare shins and feet
                    col[(B[:, 1] > 1.1) & (B[:, 1] < 1.275) & (np.abs(B[:, 0]) < 0.17)] = shirt
                    shin = (B[:, 1] < hem_y) & (B[:, 1] >= ankle_y - 0.02)
                    foot = B[:, 1] < ankle_y - 0.02
                    col[shin] = legs
                    t = np.clip((B[:, 1] - ankle_y) / (hem_y - ankle_y), 0, 1)
                    P = P + N * (shin * (0.008 + 0.016 * t))[:, None]
                    for side in (P[:, 0] > 0, P[:, 0] <= 0):  # a simple shoe instead of bare toes (follows nothing)
                        f = P[foot & side]
                        lo, hi = f.min(0), f.max(0)
                        c = (lo + hi) / 2 + [0, 0.004, 0.006]
                        S, SN, SUV, SI = ellipsoid(c, (hi - lo) / 2 * [1.0, 1.1, 1.0] + 0.004, 16, 0)
                        S[:, 1] = np.maximum(S[:, 1], lo[1] - 0.004)
                        out.emit(S, SN, SUV, SI, "anime_white", flat("#ffffff"), r["shoes"], np.zeros(len(S)), True,
                                 body_w=np.zeros(len(S)))
                    tri = idx.reshape(-1, 3)
                    idx = tri[~foot[tri].all(1)].reshape(-1)
                    hidden = cloth_tree.query(P)[0] < 0.012  # under the tunic and shorts
                    tri = idx.reshape(-1, 3)
                    idx = tri[~hidden[tri].all(1)].reshape(-1)
                out.emit(P, N, uv, idx, "seed_skin", skin_img, col, pr["head_w"], True, face=pr["mesh"] == "head",
                     body_w=pr["body_w"], part=pr["part"])
                if pr["mesh"] == "wear":
                    worn.append((P, idx, pr["part"]))
            ref.append((P, pr["body_w"], pr["part"]))
        _set_body_ref(out, ref)
        out.worn = WornSurface(worn)
        if r.get("tie"):  # a ribbon down the chest from the collar, meeting the tie painted on the blazer
            nk = G[v.bones["neck"]][:3, 3]
            collar = neck_wrap(out.worn, nk, [(0.004, .002), (-.002, .004), (-.017, .003)], 24)
            P, N, UV, I = cloth_grid(collar, loop=True)
            out.emit(P, N, UV, I, "anime_white", rig.white(), r.get("shirt", "#f3f0ea"), np.zeros(len(P)), True,
                     part=rig.PART["torso"])
            start = collar[-1, 0]  # centre front of the collar, even on a leaning character
            ys = start[1] - np.linspace(0., .102, 9)
            widths = [.013, .015, .008, .009, .01, .012, .013, .014, .011]
            grid = front_ribbon(out.worn, nk, ys, np.full_like(ys, start[0]), widths, start[2])
            P, N, UV, I = cloth_grid(grid)
            out.emit(P, N, UV, I, "anime_white", rig.white(), r["tie"], np.zeros(len(P)), True,
                     part=rig.PART["torso"])
        garments(out, v, G, r, head_c)
        import catfolk
        catfolk.add(out, r, head_c, ("seed_hair", tint(im[0], "#ffffff")), ("seed_hair",))
        return out.finish(r.get("height", 1.0))


RECIPES = {
    "mara": dict(skin="#f1cdb5", eyes=("#7b8a5a", "#3d4a2a"), brow="#8f8a86", hair="#c9c4bf", top="#46573e",
                 bottom="#5a4636", shoes="#3a2c22", bun=True, hair_back=False, hair_cut=0.13,
                 skirt=(0.06, 0.30, "#6b5640"), scarf="#a8492e", height=1.0, head=0.95, arm_down=63, elbow=28, tilt=-5,
                 bust=(1.0, 0.5),
                 morph={"Fcl_EYE_Natural": 0.6, "Fcl_MTH_Fun": 0.25, "Fcl_BRW_Sorrow": 0.25},
                 face=dict(blush=0.3, freckles=True)),
    "pip": dict(skin="#ffe0cf", eyes=("#e2965c", "#8a3f2a"), brow="#a0523d", hair="#e3874f", top="#f1e4c8",
                bottom="#a1544a", shoes="#6a3b2a", ponytail=0.3, hair_back=False, hair_cut=0.1, height=0.93, head=1.06, tilt=4, turn=-10, arm_down=64,
                bust=0,
                morph={"Fcl_ALL_Joy": 0.85}, face=dict(blush=1.0, freckles=True), tie="#3f6e8c"),
    "rook": dict(skin="#e9c2a6", eyes=("#c23b3b", "#3b0d12"), brow="#1c1a1f", hair="#232029", top="#2d2a30",
                 bottom="#3a3238", shoes="#1d1a1c", hair_back=True, height=1.0, head=0.97, blood=1.0, arm_down=74, lean=4, tilt=-7,
                 cloak=("#3b2f2a", 0.55), morph={"Fcl_BRW_Angry": 0.8, "Fcl_EYE_Angry": 0.6, "Fcl_MTH_Angry": 0.4},
                 face=dict(scar=True, blood=1.0, seed=3)),
    "sael": dict(skin="#9b6a4e", eyes=("#f2c14e", "#a8641c"), brow="#e8e4dc", hair="#ecebe6", top="#2f5d6b",
                 bottom="#2a3340", shoes="#4a3426", iris="slit", ponytail=0.5, hair_back=False, hair_cut=0.16,
                 height=1.03, head=0.95, turn=12, elbow=12, lean=-2, bust=(1.0, 0.5), morph={"Fcl_EYE_Natural": 0.3},
                 face=dict(blush=0.15, paint="#e8e4dc"),
                 tie="#c9a34a"),
    # the quiet transfer student: messy ash-brown hair, half-lidded eyes, navy blazer with gold piping
    "kai": dict(base="seed", skin="#f3d6c3", eyes="#5d5a6e", hair="#4f4038", top="#2b3550", bottom="#2f3038",
                shoes="#2c221d", tie="#7e2433", trim="#d1a54a", height=0.98, head=1.0, highlight=False, arm_down=78, tilt=-3, turn=6,
                morph={"eye_zitome": 0.55, "face_relax": 0.0}),
    # ---- medieval city / village / camp cast ----
    # city gate guard: young, steel-grey tunic with silver piping, brown crop, earnest stare
    "tobin": dict(base="seed", skin="#e6bf9f", eyes="#4f6f8f", hair="#6b4a32", top="#5c6670", bottom="#3a3a40",
                  shoes="#2a2420", tie="#8a2f2f", trim="#c8ccd2", shirt="#d9d4c8", height=1.02, head=0.99, arm_down=76, tilt=-2,
                  morph={"Fcl_MTH_Close": 0.0}),
    # guard captain: tall, grey-streaked silver hair, deep crimson coat with gold trim, stern
    "corvin": dict(base="seed", skin="#d9ae8c", eyes="#8a5a2a", hair="#a9a6a8", top="#6e1f2a", bottom="#26262c",
                   shoes="#1e1a18", tie="#1e1e22", trim="#d6a845", shirt="#e8e2d6", height=1.07, head=0.96, jaw=0.6,
                   arm_down=80, lean=-2, tilt=-4, morph={"Fcl_BRW_Angry": 0.5, "Fcl_EYE_Angry": 0.35}),
    # merchant: smiling, dark skin, teal and gold finery, black curly-ish hair
    "dorrin": dict(base="seed", skin="#9a6444", eyes="#3d2a1a", hair="#1f1a1a", top="#1f6a66", bottom="#4a3a2a",
                   shoes="#5a3a22", tie="#d6a845", trim="#e0b94f", shirt="#f0e2b8", height=0.99, head=1.0, arm_down=68, elbow=18,
                   turn=-8, morph={"Fcl_ALL_Joy": 0.6}),
    # blacksmith: biggest man, sooty dark-red hair, brown leather-coloured coat, scowling
    "bram": dict(base="seed", skin="#c98f6a", eyes="#6a4a2a", hair="#7a2e1e", top="#5a4030", bottom="#2c2622",
                 shoes="#201a16", tie="#3a2a20", trim="#8a6a40", shirt="#6a5a4a", height=1.08, head=0.97, jaw=0.9,
                 arm_down=70, elbow=10, lean=3, morph={"Fcl_BRW_Angry": 0.4, "Fcl_MTH_Angry": 0.2}),
    # noble: slim, platinum-blond, plum velvet with gold, smug half-smile
    "lucan": dict(base="seed", skin="#f6e0d0", eyes="#7a6ab0", hair="#e8d8a0", top="#5a2a6a", bottom="#e8e0d0",
                  shoes="#3a2a22", tie="#f2f0ea", trim="#e8c860", shirt="#fbf8f0", height=1.01, head=1.0, arm_down=74, tilt=4, turn=-10,
                  highlight=True, morph={"Fcl_MTH_Fun": 0.3, "Fcl_EYE_Fun": 0.2}),
    # farmer: tanned, ginger tousled hair, sage-green work coat, cheerful
    "hobb": dict(base="seed", skin="#dba37a", eyes="#4a7a3a", hair="#c8641e", top="#6a7a42", bottom="#6a5a3a",
                 shoes="#4a3626", tie="#a08a4a", trim="#8a7a3a", shirt="#e8dcb8", height=1.0, head=1.01, arm_down=66, elbow=10,
                 tilt=3, morph={"Fcl_ALL_Joy": 0.45}),
    # old fisherman: short, weathered, white hair, faded oilskin blue-grey, tired eyes
    "osric": dict(base="seed", skin="#c89a78", eyes="#5a7a8a", hair="#e4e4e0", top="#4a6a7e", bottom="#3e4a52",
                  shoes="#2e2a28", tie="#7a6a50", trim="#9aa8ae", shirt="#bfb8a8", height=0.95, head=0.97, highlight=False,
                  arm_down=62, elbow=14, lean=6, tilt=-6, morph={"Fcl_BRW_Sorrow": 0.4, "eye_zitome": 0.4}),
    # innkeeper: warm plump-looking matron, auburn bun, rose blouse and long apron-brown skirt
    "odile": dict(skin="#efc3a2", eyes=("#7a4a2a", "#3a2010"), brow="#6a3a24", hair="#8a4a2a", top="#c0706a",
                  bottom="#5a4636", shoes="#4a3022", bun=True, hair_back=False, hair_cut=0.12, skirt=(0.08, 0.34, "#7a5a3e"),
                  height=0.99, head=1.0, arm_down=60, elbow=30, tilt=3, bust=(1.25, 0.6),
                  morph={"Fcl_ALL_Joy": 0.55}, face=dict(blush=0.7, freckles=False)),
    # priestess: serene, very long pale-gold hair, white vestments, gold sash scarf, closed calm eyes
    "ysolde": dict(skin="#f8e4d6", eyes=("#a8c4e0", "#5a78a0"), brow="#d8c890", hair="#efe1a8", top="#f2efe6",
                   bottom="#e6e2d6", shoes="#c8b890", skirt=(0.04, 0.30, "#f0ede4"), scarf="#d6a845", height=1.02, head=0.97,
                   arm_down=66, elbow=34, tilt=5, bust=(1.0, 0.45), morph={"Fcl_EYE_Natural": 0.5, "Fcl_MTH_Fun": 0.2, "Fcl_BRW_Sorrow": 0.15},
                   face=dict(blush=0.2)),
    # scholar/librarian: dark hair in a tight bun, olive skin, plum-ink long skirt, sharp violet eyes
    "ines": dict(skin="#c8956e", eyes=("#8a5ab0", "#3a1a5a"), brow="#1c1620", hair="#2a2030", top="#4a3a6a",
                 bottom="#3a2a4a", shoes="#2a2028", bun=True, hair_back=False, hair_cut=0.1, skirt=(0.05, 0.28, "#2e3a5a"),
                 height=1.03, head=0.94, arm_down=62, elbow=40, tilt=-6, turn=8, bust=(0.95, 0.4),
                 morph={"Fcl_BRW_Angry": 0.25, "Fcl_EYE_Natural": 0.4}, face=dict(blush=0.05)),
    # bard: bright teal hair in a long ponytail, magenta tunic, short red cloak, grin
    "lyra": dict(skin="#f0c8a8", eyes=("#e0509a", "#7a1a4a"), brow="#1a7a7a", hair="#2aa6a0", top="#b03a7a",
                 bottom="#3a3a5a", shoes="#7a2a3a", ponytail=0.42, hair_back=False, hair_cut=0.13, tie="#f2c84a",
                 cloak=("#a02a3a", 0.85), height=1.0, head=1.03, arm_down=55, elbow=22, turn=-14, tilt=6, sway=1.5, bust=(1.05, 0.55),
                 morph={"Fcl_ALL_Joy": 0.7}, face=dict(blush=0.6, freckles=True, seed=5)),
    # hunter: lean, short chestnut hair, forest-green hooded cloak, moss shorts, wary look
    "tamsin": dict(skin="#d9a780", eyes=("#c8a040", "#6a4a14"), brow="#3a2618", hair="#5a3a22", top="#4a5a3a",
                   bottom="#5a4a34", shoes="#3a2a1c", hair_back=False, hair_cut=0.09, ponytail=0.18, tie="#2a3a22",
                   cloak=("#3a4a30", 0.62), height=1.04, head=0.96, arm_down=72, lean=3, turn=10, tilt=-3, bust=(0.9, 0.35),
                   morph={"Fcl_EYE_Natural": 0.5, "Fcl_BRW_Angry": 0.2}, face=dict(freckles=True, scar=True, seed=9)),
    # healer/herbalist: gentle, long moss-green hair, sage dress with leaf-brown skirt and cream scarf
    "brigid": dict(skin="#f1d0b4", eyes=("#6ab07a", "#2a5a3a"), brow="#4a6a3a", hair="#7aa05a", top="#e8e2c4",
                   bottom="#6a8a5a", shoes="#6a4a30", skirt=(0.10, 0.32, "#5a7a4a"), scarf="#d8cfa8", height=0.98, head=1.0,
                   arm_down=58, elbow=36, tilt=7, bust=(1.1, 0.5), morph={"Fcl_ALL_Joy": 0.3, "Fcl_BRW_Sorrow": 0.2}, face=dict(blush=0.5, freckles=True, seed=2)),
    # street kid: tiny, scruffy short black hair, grubby grey-brown tunic, mischievous grin, scraped cheek
    "nell": dict(skin="#b07c58", eyes=("#e8c070", "#8a5a20"), brow="#1c1814", hair="#26201c", top="#8a7a66",
                 bottom="#4a4036", shoes="#5a4a3a", hair_back=False, hair_cut=0.08, height=0.9, head=1.08, arm_down=60, elbow=20, bust=0,
                 tilt=6, turn=12, morph={"Fcl_MTH_Fun": 0.6, "Fcl_EYE_Fun": 0.3},
                 face=dict(blush=0.4, freckles=True, scar=True, seed=14)),
    # ---- enemies: silhouettes first (hoods, masks, tabards, helmets read at 20 m), faces second ----
    # bandit, hooded scout: dark leather hood and capelet over a ragged cloak, masked, scarred, grimy
    "bandit_1": dict(skin="#d9b092", eyes=("#8a6a3a", "#3a2a10"), brow="#2a2018", hair="#2a2018", top="#5a4030",
                     bottom="#3a3028", shoes="#2a201a", hair_back=False, hair_cut=0.07, height=0.98, head=0.96,
                     arm_down=70, lean=5, tilt=-6, hood="#3e3226", mask="#2a2420", cloak=("#3d3328", 0.6), blood=0.35,
                     morph={"Fcl_BRW_Angry": 0.7, "Fcl_EYE_Angry": 0.5}, face=dict(scar=True, blood=0.4, seed=21)),
    # bandit bruiser: the biggest of them, fur mantle on the shoulders, red bandana, scowl
    "bandit_2": dict(base="seed", skin="#c08a66", eyes="#5a3a1a", hair="#2a1c16", top="#6a4a30", bottom="#3a3228",
                     shoes="#2a201a", trim="#4a3420", shirt="#5a4a3a", height=1.08, head=0.95, jaw=0.9, arm_down=64,
                     elbow=10, lean=4, mantle="#6a5a48", mask="#7a2a20", highlight=False,
                     morph={"Fcl_BRW_Angry": 0.6, "Fcl_MTH_Angry": 0.3}),
    # bandit runner: short and wiry, long ponytail, dirty scarf, war-paint smudges, bloodied
    "bandit_3": dict(skin="#b88a68", eyes=("#c8a040", "#5a3a10"), brow="#1c1814", hair="#3a2a1e", top="#4a4a38",
                     bottom="#3a3a30", shoes="#2a2620", hair_back=False, hair_cut=0.08, ponytail=0.34, tie="#6a2a20",
                     scarf="#6a5a3a", height=0.92, head=1.02, arm_down=58, elbow=24, lean=8, turn=-10, blood=0.7,
                     morph={"Fcl_MTH_Fun": 0.4, "Fcl_EYE_Angry": 0.4},
                     face=dict(paint="#3a3028", scar=True, blood=0.5, seed=23)),
    # bandit deserter: hooded, a stolen tabard gone brown with grime, no colours left on it
    "bandit_4": dict(base="seed", skin="#d6a888", eyes="#6a6a5a", hair="#5a4a38", top="#4a4236", bottom="#33302a",
                     shoes="#2a221c", trim="#5a5040", shirt="#6a6050", height=1.0, head=0.98, arm_down=72, lean=6,
                     tilt=-8, hood="#3a3a30", tabard=("#5a4a36", "#3e3426", 0.42), highlight=False,
                     morph={"eye_zitome": 0.5, "Fcl_BRW_Angry": 0.3}),
    # city soldier: steel and gold, white tabard with a gold stripe, kettle helmet, upright
    "soldier_1": dict(base="seed", skin="#e2b898", eyes="#4a6a8a", hair="#5a4030", top="#7a828c", bottom="#3a3c42",
                      shoes="#2a2624", trim="#d6a845", shirt="#d9d4c8", height=1.03, head=0.97, arm_down=78, lean=-2,
                      tabard=("#e4e2da", "#d6a845", 0.40), helmet=("#9aa0a8", "kettle"),
                      morph={"Fcl_BRW_Angry": 0.2}),
    # rival faction soldier: black and dark red, red tabard with a black stripe, crested dome helmet
    "soldier_2": dict(base="seed", skin="#d2a07c", eyes="#6a2a2a", hair="#1a1618", top="#1e1a1e", bottom="#26222a",
                      shoes="#141214", trim="#7a1e22", shirt="#3a3034", height=1.04, head=0.96, jaw=0.5, arm_down=80,
                      tabard=("#6a1418", "#141214", 0.38), helmet=("#2a2628", "crest", "#9a1e22"), highlight=False,
                      morph={"Fcl_BRW_Angry": 0.45, "Fcl_EYE_Angry": 0.3}),
    # ash cultist: pale, ash-grey hooded robe to the ground with an ember-red stole and ember face paint
    "cultist_1": dict(skin="#f2e6e0", eyes=("#e0602a", "#7a1a0a"), brow="#c8c0b8", hair="#d8d2cc", top="#6a625c",
                      bottom="#4a4440", shoes="#2a2624", hair_back=False, hair_cut=0.08, height=1.0, head=0.95,
                      skirt=(0.03, 0.30, "#5a5450"), scarf="#c2401e", hood="#4a4440", arm_down=72, elbow=38,
                      tilt=-10, morph={"Fcl_EYE_Natural": 0.6, "Fcl_MTH_Close": 0.0},
                      face=dict(paint="#c2401e", seed=31)),
    # ---- catfolk (catfolk.py): the human face and body of the cast, cat eyes, ears and tail ----
    # playful catgirl: ginger hair, cream ears and tail with orange tabby rings, amber slits, coral top and a
    # short flared skirt, winking
    "mika": dict(skin="#f8dcc6", eyes=("#f4b23e", "#a0521a"), brow="#b86a3a", hair="#e39256", top="#e2684a",
                 bottom="#3a4664", shoes="#6a3a2a", hair_back=False, hair_cut=0.11, skirt=(0.6, 0.27, "#f0e2c4"),
                 tie="#3a4664", height=0.94, head=1.05, arm_down=58, elbow=26, tilt=7, turn=-12,
                 iris="slit", ears=True, tail=0.6, fur="#f2dcb4", tabby="#d9843e", fur_tip="#b8642c",
                 ear_inner="#e7a29a", morph={"Fcl_BRW_Joy": 0.6, "Fcl_MTH_Fun": 0.5, "Fcl_EYE_Joy_R": 0.9}, face=dict(blush=0.8, freckles=True, seed=41)),
    # cold-weather catgirl: long white-silver hair, white fur mantle, ice-blue coat and long navy skirt,
    # silver-tipped ears and tail, pale blue slits, composed
    "yuki": dict(skin="#fbebe4", eyes=("#cde8f8", "#5a88b8"), brow="#c8ced8", hair="#eef1f6", top="#5a7ca6",
                 bottom="#e6e4de", shoes="#4a3a36", hair_back=True, skirt=(0.12, 0.31, "#2e4468"), mantle="#f4f0ea",
                 height=1.01, head=0.97, arm_down=66, elbow=34, tilt=-3, turn=8,
                 iris="slit", ears=True, tail=0.55, fur="#eceff4", fur_tip="#a8b2c2", ear_inner="#dcbcc8",
                 morph={"Fcl_EYE_Natural": 0.5, "Fcl_MTH_Fun": 0.1}, face=dict(blush=0.35, seed=43)),
    # quiet catboy: charcoal hair, ears and tail, teal slits, near-black coat with teal piping, half-lidded.
    # A charcoal tail with no stripes crushes to black under the toon ramp, so his coat is a soft ash
    # grey with darker bands and a lighter tip, which keeps the shingles and the silhouette readable.
    "ren": dict(base="seed", skin="#efd3c0", eyes="#36b4aa", hair="#38383e", top="#2a2d33", bottom="#23252a",
                shoes="#1a1a1c", tie="#2f8a84", trim="#5fbab2", shirt="#d6d8da", height=1.03, head=0.98, arm_down=78,
                tilt=-4, turn=-6, highlight=False, iris="slit", ears=True, tail=0.62, fur="#4c4c55",
                tabby="#2a2a30", fur_tip="#7a7a86", ear_inner="#8a6c72", morph={"eye_zitome": 0.35}),
    # travelling catboy: brown tabby ears and tail, green slits, dusty olive coat under a long sand-coloured
    # travel surcoat, easy smile
    "sora": dict(base="seed", skin="#e2b48e", eyes="#5ea84a", hair="#7a5232", top="#6e6444", bottom="#4a3e30",
                 shoes="#3a2a1c", tie="#a04a2a", trim="#c8a060", shirt="#e2d6bc", height=0.99, head=1.0, arm_down=68,
                 elbow=12, turn=8, tabard=("#a8946a", "#94805a", 0.36), iris="slit", ears=True, tail=0.55, fur="#8a6040",
                 tabby="#4a3020", fur_tip="#33241a", ear_inner="#c08878", morph={"Fcl_ALL_Joy": 0.35}),
}

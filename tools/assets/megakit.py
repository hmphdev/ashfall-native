"""Convert Quaternius Stylized Nature MegaKit glTF models into engine Meshes and texture Layers.

Step 1 of docs/HANDOFF_WORLD_FILL.md: CommonTree_1 end to end, but the glTF parser and the tree
conventions are generic (any MegaKit tree can go through tree_mesh()). Step 2 adds far_oak(),
cheap distant versions (<= 300 tris) derived from the same models.

Read-only with respect to the game paks: this module never writes a pak, merge_pak.py does that.
"""
import json
import math
import os

import numpy as np
from PIL import Image

import common

# Where the MegaKit glTF/PNG files live (extracted from backups/cc0_models.tgz, which is LFS —
# extract to scratch, never into the repo). Override with ASH_MEGAKIT_SRC.
SRC = os.environ.get("ASH_MEGAKIT_SRC", "/tmp/opencode/cc0/glTF")

_COMPONENT = {
    5120: ("i1", np.int8, 127.0),
    5121: ("u1", np.uint8, 255.0),
    5122: ("i2", np.int16, 32767.0),
    5123: ("u2", np.uint16, 65535.0),
    5125: ("u4", np.uint32, 4294967295.0),
    5126: ("f4", np.float32, 1.0),
}
_NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


# ================================================================ glTF parsing

def _read_accessor(gltf, blobs, index):
    """Read one accessor, honouring accessor.byteOffset, bufferView.byteOffset and byteStride."""
    a = gltf["accessors"][index]
    ncomp = _NCOMP[a["type"]]
    code, dtype, denom = _COMPONENT[a["componentType"]]
    count = a["count"]
    if "bufferView" not in a:  # glTF zero-fill (no sparse support needed for the MegaKit)
        if a.get("sparse"):
            raise ValueError("sparse accessors are not supported")
        return np.zeros((count, ncomp), dtype)

    bv = gltf["bufferViews"][a["bufferView"]]
    data = blobs[bv["buffer"]]
    itemsize = np.dtype(code).itemsize * ncomp
    stride = bv.get("byteStride") or itemsize
    base = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
    if stride == itemsize:
        out = np.frombuffer(data, dtype=code, count=count * ncomp,
                            offset=base).reshape(count, ncomp).copy()
    else:  # interleaved: gather each element by hand, copy before viewing (alignment)
        raw = np.frombuffer(data, np.uint8, count=(count - 1) * stride + itemsize, offset=base)
        elems = np.lib.stride_tricks.as_strided(raw, shape=(count, itemsize),
                                                strides=(stride, 1)).copy()
        out = np.frombuffer(elems.tobytes(), dtype=code, count=count * ncomp).reshape(count, ncomp)
    if a.get("normalized") and dtype is not np.float32:
        out = out.astype(np.float32) / denom
    return out


def _node_matrix(node):
    """Local 4x4 transform from a glTF node (matrix or TRS)."""
    if "matrix" in node:
        return np.asarray(node["matrix"], np.float64).reshape(4, 4).T
    m = np.eye(4)
    r = np.eye(3)
    if "rotation" in node:
        x, y, z, w = node["rotation"]
        r = np.array([
            [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
            [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
            [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
        ])
    s = np.diag(node["scale"]) if "scale" in node else np.eye(3)
    m[:3, :3] = r @ s  # glTF TRS: M = T * R * S
    if "translation" in node:
        m[:3, 3] = node["translation"]
    return m


def _material_paths(gltf, base_dir, mat_index):
    """(base colour image path, normal image path or None) for a material."""
    if mat_index is None or "materials" not in gltf:
        return None, None
    mat = gltf["materials"][mat_index]
    pbr = mat.get("pbrMetallicRoughness", {})

    def image_path(tex_ref):
        if not tex_ref:
            return None
        src = gltf["textures"][tex_ref["index"]].get("source")
        if src is None:
            return None
        uri = gltf["images"][src].get("uri")
        return os.path.join(base_dir, uri) if uri else None

    return image_path(pbr.get("baseColorTexture")), image_path(mat.get("normalTexture"))


def load_gltf(path):
    """Flatten a glTF into primitives with node transforms applied.

    Returns [{pos (N,3), nrm (N,3), uv (N,2), idx (K,), material, base_color, normal_map,
              color0 (N,4) or None}, ...].  UVs are passed through exactly as stored.
    """
    base_dir = os.path.dirname(os.path.abspath(path))
    with open(path) as f:
        gltf = json.load(f)
    blobs = []
    for buf in gltf.get("buffers", []):
        uri = buf.get("uri")
        if not uri or uri.startswith("data:"):
            raise ValueError(f"{path}: only external .bin buffers are supported")
        with open(os.path.join(base_dir, uri), "rb") as f:
            blobs.append(f.read())

    out = []

    def emit(node, parent_xf):
        world = parent_xf @ _node_matrix(node)
        if "mesh" in node:
            mesh = gltf["meshes"][node["mesh"]]
            base_color, normal_map = _material_paths(gltf, base_dir, None)
            for prim in mesh["primitives"]:
                attrs = prim["attributes"]
                base_color, normal_map = _material_paths(gltf, base_dir, prim.get("material"))
                pos = _read_accessor(gltf, blobs, attrs["POSITION"]).astype(np.float64)
                nrm = _read_accessor(gltf, blobs, attrs["NORMAL"]).astype(np.float64) \
                    if "NORMAL" in attrs else None
                uv = _read_accessor(gltf, blobs, attrs["TEXCOORD_0"]).astype(np.float64) \
                    if "TEXCOORD_0" in attrs else np.zeros((len(pos), 2))
                color0 = None
                if "COLOR_0" in attrs:
                    c = _read_accessor(gltf, blobs, attrs["COLOR_0"]).astype(np.float64)
                    color0 = c if c.shape[1] == 4 else np.column_stack([c, np.ones(len(c))])
                if "indices" in prim:
                    idx = _read_accessor(gltf, blobs, prim["indices"])[:, 0].astype(np.int64)
                else:
                    idx = np.arange(len(pos), dtype=np.int64)

                # transform positions / normals into scene space
                pos = pos @ world[:3, :3].T + world[:3, 3]
                if nrm is not None:
                    nm = np.linalg.inv(world)[:3, :3].T
                    nrm = nrm @ nm.T

                name = gltf["materials"][prim["material"]]["name"] if "material" in prim else ""
                out.append({
                    "pos": pos.astype(np.float32),
                    "nrm": (nrm.astype(np.float32) if nrm is not None else None),
                    "uv": uv.astype(np.float32),
                    "idx": idx,
                    "material": name,
                    "base_color": base_color,
                    "normal_map": normal_map,
                    "color0": (color0.astype(np.float32) if color0 is not None else None),
                })
        for child in node.get("children", []):
            emit(gltf["nodes"][child], world)

    if gltf.get("scenes"):
        scene = gltf["scenes"][gltf.get("scene", 0)]
        for root in scene.get("nodes", []):
            emit(gltf["nodes"][root], np.eye(4))
    else:
        children = {c for n in gltf.get("nodes", []) for c in n.get("children", [])}
        for i, node in enumerate(gltf.get("nodes", [])):
            if i not in children:
                emit(node, np.eye(4))
    return out


# ================================================================ texture layers

def make_layer(name, albedo_png, normal_png=None, cutout=False):
    """A 512² common.Layer. Opaque alpha = 1 (matte roughness); cutout alpha = the PNG's alpha,
    edge-dilated so mipmaps do not halo."""
    size = common.LAYER_SIZE
    rgb = common.load_rgb(albedo_png, size)
    if cutout:
        alpha = np.asarray(
            Image.open(albedo_png).convert("RGBA").getchannel("A").resize((size, size), Image.LANCZOS),
            np.float32) / 255.0
        rgb = common.dilate_color(rgb, alpha)
    else:
        alpha = np.ones((size, size), np.float32)
    normal = common.normal_from_map(normal_png, size, flip_green=True) if normal_png else None
    return common.Layer(name, rgb, alpha, normal=normal, cutout=cutout)


# ================================================================ tree conventions

def _unit(v):
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    return np.where(n > 1e-8, v / np.maximum(n, 1e-8), np.array([0.0, 1.0, 0.0]))


def _kmeans(pts, k=6, iterations=15, seed=0):
    """Tiny deterministic k-means; returns (centres (k,3), labels (N,))."""
    pts = np.asarray(pts, np.float64)
    rng = np.random.default_rng(seed)
    k = min(k, len(pts))
    centres = pts[rng.choice(len(pts), k, replace=False)].copy()
    labels = np.zeros(len(pts), np.int64)
    for _ in range(iterations):
        d2 = ((pts[:, None, :] - centres[None, :, :]) ** 2).sum(-1)
        labels = d2.argmin(1)
        for j in range(k):
            sel = labels == j
            if sel.any():
                centres[j] = pts[sel].mean(0)
            else:  # keep the empty cluster alive on the worst-served point
                centres[j] = pts[d2.min(1).argmax()]
    return centres, labels


def _is_leaf(prim):
    return "bark" not in (prim["material"] + " " + os.path.basename(prim["base_color"] or "")).lower()


def _vertex_color(prim):
    """Baked COLOR_0 is vertex AO on the MegaKit bark; multiply it in when it is not constant 1."""
    c = prim["color0"]
    if c is None:
        return None
    rgb = c[:, :3]
    if np.allclose(rgb, 1.0, atol=0.02):
        return None
    return rgb


def decimate_bark(prim, target_tris):
    """Quadric decimation of a bark primitive down to ~target_tris, keeping its UVs.

    Most of a MegaKit trunk's triangles are branch detail hidden inside the canopy, so cutting
    them costs almost nothing visually. Vertices are welded by position first (the glTF splits
    them at UV seams) so the seams don't turn into holes; UVs ride along as per-corner wedges and
    are split back into separate vertices afterwards. Normals are recomputed smooth, AO colour is
    carried per vertex."""
    import pymeshlab
    pos = prim["pos"].astype(np.float64)
    tri = prim["idx"].reshape(-1, 3)
    if len(tri) <= target_tris:
        return prim
    key = np.round(pos / 1e-4).astype(np.int64)
    _, weld, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
    inv = inv.reshape(-1)
    wpos = pos[weld]
    col = prim["color0"]
    wcol = np.ones((len(wpos), 4))
    if col is not None:
        acc = np.zeros((len(wpos), 4))
        cnt = np.zeros(len(wpos))
        np.add.at(acc, inv, col[:, :4])
        np.add.at(cnt, inv, 1)
        wcol = np.clip(acc / cnt[:, None], 0, 1)
    wedge = prim["uv"].astype(np.float64)[tri.reshape(-1)]
    # through an OBJ: pymeshlab's in-memory Mesh leaves the wedge texture index unset, and the
    # texture-aware decimation refuses faces "without texture"
    import tempfile
    wf = inv[tri]
    with tempfile.TemporaryDirectory() as tmp:
        obj = os.path.join(tmp, "bark.obj")
        with open(os.path.join(tmp, "bark.mtl"), "w") as f:
            f.write("newmtl bark\nmap_Kd bark.png\n")
        with open(obj, "w") as f:
            f.write("mtllib bark.mtl\nusemtl bark\n")
            for p, c in zip(wpos, wcol):
                f.write(f"v {p[0]:.6f} {p[1]:.6f} {p[2]:.6f} {c[0]:.4f} {c[1]:.4f} {c[2]:.4f}\n")
            for t in wedge:
                f.write(f"vt {t[0]:.6f} {t[1]:.6f}\n")
            for k, (a, b, c) in enumerate(wf):
                f.write(f"f {a + 1}/{3 * k + 1} {b + 1}/{3 * k + 2} {c + 1}/{3 * k + 3}\n")
        ms = pymeshlab.MeshSet()
        ms.load_new_mesh(obj)
    ms.meshing_decimation_quadric_edge_collapse_with_texture(
        targetfacenum=int(target_tris), qualitythr=0.4, extratcoordw=1.0,
        preserveboundary=True, boundaryweight=2.0, optimalplacement=True,
        preservenormal=True, planarquadric=True)
    ms.compute_normal_per_vertex()
    m = ms.current_mesh()
    vp = m.vertex_matrix()
    f = m.face_matrix()
    vn = m.vertex_normal_matrix()
    vc = m.vertex_color_matrix()
    w = m.wedge_tex_coord_matrix().reshape(-1, 2)
    corner_v = f.reshape(-1)
    # split a vertex wherever its corners disagree on UV
    ck = np.column_stack([corner_v, np.round(w * 8192).astype(np.int64)])
    _, first, cinv = np.unique(ck, axis=0, return_index=True, return_inverse=True)
    ov = corner_v[first]
    out = dict(prim)
    out["pos"] = vp[ov].astype(np.float32)
    out["nrm"] = vn[ov].astype(np.float32)
    out["uv"] = w[first].astype(np.float32)
    out["color0"] = vc[ov].astype(np.float32) if col is not None else None
    out["idx"] = cinv.reshape(-1).astype(np.int64)
    return out


def thin_cards(prim, keep, seed=0, grow=1.2):
    """Drop leaf cards (connected pieces of the leaf primitive) at random, keeping `keep` of them,
    and grow each kept card about its centre so the crown stays as full. Autumn crowns have
    ~1300 cards; at a few metres you can't count them, but every one costs vertices and fill."""
    tri = prim["idx"].reshape(-1, 3)
    n = len(prim["pos"])
    parent = np.arange(n)

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    for a, b, c in tri:
        for x, y in ((a, b), (a, c)):
            rx, ry = find(x), find(y)
            if rx != ry:
                parent[rx] = ry
    root = np.array([find(i) for i in range(n)])
    comps = np.unique(root)
    rng = np.random.default_rng(seed)
    kept = set(rng.choice(comps, size=max(1, int(round(len(comps) * keep))), replace=False).tolist())
    tmask = np.array([root[t[0]] in kept for t in tri])
    pos = prim["pos"].astype(np.float64).copy()
    for r in kept:
        vm = root == r
        c = pos[vm].mean(0)
        pos[vm] = c + (pos[vm] - c) * grow
    out = dict(prim)
    out["pos"] = pos.astype(np.float32)
    out["idx"] = tri[tmask].reshape(-1)
    return out


def tree_mesh(gltf_path, name, bark_layer, leaf_layer, scale=1.0, bark_tris=None, leaf_keep=None,
              leaf_grow=1.2, leaf_dabs=None, dab_seed=0, dab_budget=2000):
    """One Mesh, one part per primitive, with the engine's tree conventions.

    Bark keeps the glTF normals and gets an ink outline; leaves get crown-blend normals, no
    outline, and the handoff's wind ramp. Both parts are matte (rough = 1). `scale` normalises
    the height so a family's near variants stay close to its far meshes' height (LOD pop).

    leaf_dabs=("anime_leaf_dab", "anime_mass_dab") replaces the near tree's leaf cards with a
    cloud of camera-billboarded leaf dabs: the leaf prim vertices are samples of the crown
    volume, so `dab_budget` of them (2 each if the model is sparse) are scattered with a small
    jitter and an outward, surface-biased push from their k-means clump, plus one big soft mass
    dab per clump for the interior. Mid/far variants stay on the photo leaf cards."""
    import stylized_vegetation as SV  # _dab + SUN_PAINT live with the other tree conventions
    prims = load_gltf(gltf_path)
    if not prims:
        raise ValueError(f"{gltf_path}: no primitives")
    if bark_tris:
        prims = [p if _is_leaf(p) else decimate_bark(p, bark_tris) for p in prims]
    if leaf_keep:
        prims = [thin_cards(p, leaf_keep, grow=leaf_grow) if _is_leaf(p) else p for p in prims]
    if scale != 1.0:
        for p in prims:
            p["pos"] = (p["pos"].astype(np.float64) * scale).astype(np.float32)
    m = common.Mesh(name)

    all_y = np.concatenate([p["pos"][:, 1] for p in prims])
    H = float(all_y.max())
    leaves = [p for p in prims if _is_leaf(p)]
    leaf_pos = np.concatenate([p["pos"] for p in leaves]) if leaves else np.zeros((0, 3))

    # Crown clumps: k-means over all leaf vertices, one normal blend per clump.
    leaf_start = {}
    if leaves:
        centres, labels = _kmeans(leaf_pos, k=6, iterations=15, seed=0)
        C = centres.mean(0)
        trunk_top = float(leaf_pos[:, 1].min())
        Rc = 0.32 * H
        clump_r = np.array([np.linalg.norm(leaf_pos[labels == k] - centres[k], axis=1).mean()
                            for k in range(len(centres))])  # mean radius per clump
        at = 0
        for p in leaves:
            leaf_start[id(p)] = at
            at += len(p["pos"])
    if leaf_dabs and not leaves:
        leaf_dabs = None  # nothing to scatter from

    if leaf_dabs:  # the dab cloud replaces every leaf primitive (one batched part per prim)
        dabs, mass = leaf_dabs
        rng = np.random.default_rng(dab_seed)
        # sample the crown volume up to the budget: 2 marks per leaf vertex when the model is
        # sparse, else `dab_budget` vertex samples (a dab is 2 tris; the old cards were ~5.4k)
        n_d = min(2 * len(leaf_pos), dab_budget)
        sel = rng.choice(len(leaf_pos), size=n_d, replace=n_d > len(leaf_pos))
        P = leaf_pos[sel].astype(np.float64)
        own = labels[sel]
        clump = centres[own]
        nrm = _unit(0.6 * _unit(P - clump) + 0.4 * _unit(P - C) + np.array([0.0, 0.08, 0.0]))
        # the prim's mean colour tint keeps the MegaKit palette (baked AO where present)
        prim_of = np.repeat(np.arange(len(leaves)), [len(p["pos"]) for p in leaves])[sel]
        tints = np.array([(_vertex_color(p).mean(0) if _vertex_color(p) is not None else np.ones(3))
                          for p in leaves])
        tint = tints[prim_of]
        # a small jitter (0.15-0.3 m) plus an outward push, stronger the closer the sample
        # already is to its clump's surface (small-magic clumps)
        outward = _unit(P - clump)
        surf = 0.25 + 0.75 * np.clip(np.linalg.norm(P - clump, axis=1)
                                      / np.maximum(clump_r[own], 1e-3), 0, 1)
        jit = rng.normal(0.0, 1.0, (n_d, 3))
        jit = _unit(jit) * rng.uniform(0.15, 0.30, (n_d, 1))
        dp = P + jit + outward * (rng.uniform(0.05, 0.28, (n_d, 1)) * surf[:, None])
        # its own green: lighter the more it faces the sun and the sky (small-magic clump tones)
        radial = np.hypot(dp[:, 0], dp[:, 2])
        wind = 0.18 + 0.5 * np.minimum(radial / (Rc * 1.4), 1.0) \
            + 0.3 * np.clip((dp[:, 1] - trunk_top) / (H - trunk_top), 0.0, 1.0)
        tone = 0.55 + 0.45 * (nrm @ SV.SUN_PAINT * 0.5 + 0.5) + 0.30 * (nrm[:, 1] * 0.5 + 0.5) \
            + rng.uniform(-0.12, 0.12, n_d)
        col = tint * np.clip(0.72 + 0.42 * tone, 0.55, 1.25)[:, None]
        SV._dab(m, dp, rng.uniform(0.07, 0.13, n_d), nrm, dabs,
                rng.uniform(0.1, 0.25, n_d), col)
        for k, c in enumerate(centres):  # one big soft mass per clump fills the interior
            nc = _unit(_unit(c - C) + np.array([0.0, 0.08, 0.0]))
            SV._dab(m, c[None, :], min(clump_r[k] * 0.8, 0.5), nc[None, :], mass, 0.0,
                    tints.mean(0)[None, :] * 0.55)

    for prim in prims:
        pos = prim["pos"].astype(np.float64)
        y = pos[:, 1]
        radial = np.hypot(pos[:, 0], pos[:, 2])
        color = _vertex_color(prim)
        if _is_leaf(prim):
            if leaf_dabs:
                continue  # already replaced by the dab cloud above
            # split the shared cluster assignment back onto this primitive
            start = leaf_start[id(prim)]
            own = labels[start:start + len(pos)]
            clump = centres[own]
            nrm = _unit(0.6 * _unit(pos - clump) + 0.4 * _unit(pos - C)
                        + np.array([0.0, 0.08, 0.0]))
            wind = 0.18 + 0.5 * np.minimum(radial / (Rc * 1.4), 1.0) \
                + 0.3 * np.clip((y - trunk_top) / (H - trunk_top), 0.0, 1.0)
            m.add(pos, nrm, prim["uv"], prim["idx"], leaf_layer, color=color,
                  rough=1.0, wind=wind, outline=0.0)
        else:
            nrm = prim["nrm"] if prim["nrm"] is not None else np.tile([0.0, 1.0, 0.0], (len(pos), 1))
            wind = np.clip(0.05 + 0.30 * np.clip(y / H, 0.0, None) ** 1.5
                           + 0.10 * np.minimum(radial / (0.25 * H), 1.0), 0.0, 1.0)
            m.add(pos, nrm, prim["uv"], prim["idx"], bark_layer, color=color,
                  rough=1.0, wind=wind, outline=1.0)
    return m


# ================================================================ far (distant LOD) trees

_ICO_T = (1 + 5 ** 0.5) / 2
_ICO_V = np.array([(-1, _ICO_T, 0), (1, _ICO_T, 0), (-1, -_ICO_T, 0), (1, -_ICO_T, 0),
                   (0, -1, _ICO_T), (0, 1, _ICO_T), (0, -1, -_ICO_T), (0, 1, -_ICO_T),
                   (_ICO_T, 0, -1), (_ICO_T, 0, 1), (-_ICO_T, 0, -1), (-_ICO_T, 0, 1)], np.float64)
_ICO_F = np.array([(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9),
                   (5, 11, 4), (11, 10, 2), (10, 7, 6), (7, 1, 8), (3, 9, 4), (3, 4, 2),
                   (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10),
                   (8, 6, 7), (9, 8, 1)], np.int64)


def far_oak(name, seed, gltf_path=None, bark_layer="mk_bark_normal", leaf_layer="mk_leaves_normal", scale=1.0):
    """Distant oak (<= 300 tris): 5-sided trunk tube + 5 k-means leaf cards + a 20-tri crown core.

    Every dimension comes from the real model: trunk radius from the bark verts' horizontal
    p90 below y=1.5, trunk top from the lowest leaf, clumps from _kmeans over the leaf verts,
    card size from each cluster's rms radius, core radius from the crown's rms radius. Normals
    and wind follow the same conventions as tree_mesh().
    """
    prims = load_gltf(gltf_path or os.path.join(SRC, "CommonTree_1.gltf"))
    if scale != 1.0:
        for p in prims:
            p["pos"] = (p["pos"].astype(np.float64) * scale).astype(np.float32)
    rng = np.random.default_rng(seed)
    m = common.Mesh(name)

    all_y = np.concatenate([p["pos"][:, 1] for p in prims])
    H = float(all_y.max())
    leaf_pos = np.concatenate([p["pos"] for p in prims if _is_leaf(p)]).astype(np.float64)
    trunk_top = float(leaf_pos[:, 1].min())

    # -- trunk: 5-sided tube, 2 segments, white, rigid (same winding/UV style as vegetation.tube)
    bark_pos = np.concatenate([p["pos"] for p in prims if not _is_leaf(p)]).astype(np.float64)
    low = bark_pos[bark_pos[:, 1] < 1.5]
    r0 = float(np.percentile(np.hypot(low[:, 0], low[:, 2]), 90)) if len(low) >= 10 else 0.05 * H
    sides, segs = 5, 2
    ys = np.linspace(-0.2, trunk_top, segs + 1)
    rs = r0 * np.array([1.0, 0.9, 0.78])
    tv, tn, tu, ti = [], [], [], []
    for i, (y, r) in enumerate(zip(ys, rs)):
        for k in range(sides + 1):
            a = k / sides * 2 * math.pi
            nrm = np.array([math.cos(a), 0.0, math.sin(a)])
            tv.append([nrm[0] * r, y, nrm[2] * r])
            tn.append(nrm)
            tu.append((k / sides, (y + 0.2) * 0.6))
    for i in range(segs):
        for k in range(sides):
            a = i * (sides + 1) + k
            b, c, d = a + 1, a + sides + 1, a + sides + 2
            ti += [a, c, b, b, c, d]
    m.add(np.array(tv), np.array(tn), np.array(tu), np.array(ti), bark_layer,
          rough=1.0, wind=0.0, outline=1.0)

    # -- crown: 5 clumps from the real leaf cloud
    centres, labels = _kmeans(leaf_pos, k=5, seed=seed)
    C = centres.mean(0)
    crown_rms = float(np.sqrt(((leaf_pos - C) ** 2).sum(1).mean()))
    Rc = 0.32 * H

    def leaf_wind(p):
        rad = np.hypot(p[:, 0], p[:, 2]) / (Rc * 1.4)
        return 0.18 + 0.5 * np.minimum(rad, 1.0) \
            + 0.3 * np.clip((p[:, 1] - trunk_top) / max(H - trunk_top, 1e-6), 0.0, 1.0)

    def leaf_shade(p):  # bottom-shaded vertex colour, 0.84..1.0 by height (as oak() does)
        return 0.84 + 0.16 * np.clip((p[:, 1] - trunk_top) / max(H - trunk_top, 1e-6), 0.0, 1.0)

    for j, c in enumerate(centres):  # one flat square card per clump, facing outward from the crown
        own = leaf_pos[labels == j]
        rms = float(np.sqrt(((own - c) ** 2).sum(1).mean()))
        size = max(2.0 * rms, 0.8)
        d = c - C
        d = _unit(d) if np.linalg.norm(d) > 0.25 else \
            _unit(np.array([math.cos(seed * 2.1), 0.05, math.sin(seed * 2.1)]))
        right = np.cross([0.0, 1.0, 0.0], d)
        right = _unit(right) if np.linalg.norm(right) > 1e-3 else np.array([1.0, 0.0, 0.0])
        up = np.cross(d, right)
        spin = rng.uniform(0, 2 * math.pi)  # vary card spins per variant
        right, up = right * math.cos(spin) + up * math.sin(spin), \
            -right * math.sin(spin) + up * math.cos(spin)
        ctr = c + d * (0.3 * size)
        h = size / 2
        pos = np.array([ctr - right * h - up * h, ctr + right * h - up * h,
                        ctr - right * h + up * h, ctr + right * h + up * h])
        nrm = _unit(0.6 * _unit(pos - c) + 0.4 * _unit(pos - C) + np.array([0.0, 0.08, 0.0]))
        uv = np.array([(0.0, 0.0), (1.0, 0.0), (0.0, 1.0), (1.0, 1.0)])
        m.add(pos, nrm, uv, np.array([0, 1, 3, 0, 3, 2]), leaf_layer,
              color=np.repeat(leaf_shade(pos)[:, None], 3, 1),
              rough=1.0, wind=leaf_wind(pos), outline=0.0)

    # one 20-tri core so the crown reads solid from above/below
    V = _ICO_V / np.linalg.norm(_ICO_V, axis=1, keepdims=True)
    P = C + V * max(0.5 * crown_rms, 0.2)
    uv = np.column_stack([0.5 + V[:, 0] * 0.15, 0.5 - V[:, 1] * 0.15])
    m.add(P, _unit(_unit(P - C) + np.array([0.0, 0.08, 0.0])), uv, _ICO_F.reshape(-1),
          leaf_layer, color=np.repeat(leaf_shade(P)[:, None], 3, 1),
          rough=1.0, wind=leaf_wind(P), outline=0.0)

    assert m.tris() <= 300, (name, m.tris())
    return m


# ================================================================ small plants and pebbles

def plant_mesh(gltf_path, name, mat_layers, scale=1.0, wind_max=0.5):
    """Small cutout plant. mat_layers maps the glTF material name -> engine layer name.

    MegaKit smalls are oversized (Flower_3_Group is 2 m tall), so positions are scaled.
    Every part is matte, has no ink outline, skips the model's per-card normals (mostly up,
    like grass_clump) and sways from 0 at the root to wind_max at the tip.
    """
    prims = load_gltf(gltf_path)
    if not prims:
        raise ValueError(f"{gltf_path}: no primitives")
    pos_all = [p["pos"].astype(np.float64) * scale for p in prims]
    max_y = float(np.concatenate([p[:, 1] for p in pos_all]).max())
    m = common.Mesh(name)
    for prim, pos in zip(prims, pos_all):
        nrm = prim["nrm"]
        if nrm is None:
            nrm = np.tile([0.0, 1.0, 0.0], (len(pos), 1))
        nrm = _unit(0.4 * nrm + np.array([0.0, 0.8, 0.0]))
        wind = np.clip(pos[:, 1] / max(max_y, 1e-6), 0.0, 1.0) * wind_max
        m.add(pos, nrm, prim["uv"], prim["idx"], mat_layers[prim["material"]],
              color=_vertex_color(prim), rough=1.0, wind=wind, outline=0.0)
    return m


def pebble_mesh(gltf_path, name):
    """Opaque faceted pebble: keep the model's normals, outlined, matte and rigid."""
    prims = load_gltf(gltf_path)
    if not prims:
        raise ValueError(f"{gltf_path}: no primitives")
    m = common.Mesh(name)
    for prim in prims:
        pos = prim["pos"].astype(np.float64)
        nrm = prim["nrm"] if prim["nrm"] is not None else np.tile([0.0, 1.0, 0.0], (len(pos), 1))
        m.add(pos, nrm, prim["uv"], prim["idx"], "mk_pathrocks",
              color=_vertex_color(prim), rough=1.0, wind=0.0, outline=1.0)
    return m


# ================================================================ steps 1 + 2

def build():
    """(meshes, layers) for the current set; nothing is compressed or written."""
    bark = make_layer("mk_bark_normal",
                      os.path.join(SRC, "Bark_NormalTree.png"),
                      os.path.join(SRC, "Bark_NormalTree_Normal.png"))
    leaves = make_layer("mk_leaves_normal",
                        os.path.join(SRC, "Leaves_NormalTree_C.png"),
                        cutout=True)
    flowers = make_layer("mk_flowers", os.path.join(SRC, "Flowers.png"), cutout=True)
    small_leaves = make_layer("mk_leaves", os.path.join(SRC, "Leaves.png"), cutout=True)
    pathrocks = make_layer("mk_pathrocks", os.path.join(SRC, "PathRocks_Diffuse.png"))
    # the painted dab layers the near oaks' crowns use (meshes from here, paint from
    # stylized_vegetation.py, so the pak merge picks them up with the rest)
    import stylized_vegetation as SV
    leaf_dab, mass_dab = SV.paint_leaf_dab(), SV.paint_mass_dab()

    # bark decimated (texture-aware) from 4345 / 1705 / 1882 tris: most of it is branch detail
    # hidden in the canopy, and at 90 oaks a plains view it was the bulk of the near-chunk cost
    # near oaks: photo leaf cards replaced by the painted leaf-dab cloud (the small-magic dab
    # system; mid/far keep the photoreal cards, leaf_keep already thins those)
    dabs = ("anime_leaf_dab", "anime_mass_dab")
    mesh = tree_mesh(os.path.join(SRC, "CommonTree_1.gltf"), "mk_oak_0",
                     bark.name, leaves.name, bark_tris=900, leaf_dabs=dabs, dab_seed=10)
    # three variants per family: variety, and a lower average cost (CommonTree_3/5 are lighter).
    # mk_oak_1 is scaled to ~7 m so it matches the far meshes (mk_oak_far_* are CommonTree_1 stats).
    mesh3 = tree_mesh(os.path.join(SRC, "CommonTree_3.gltf"), "mk_oak_1",
                      bark.name, leaves.name, scale=7.0 / 9.18, bark_tris=600, leaf_dabs=dabs, dab_seed=11)
    mesh5 = tree_mesh(os.path.join(SRC, "CommonTree_5.gltf"), "mk_oak_2",
                      bark.name, leaves.name, bark_tris=600, leaf_dabs=dabs, dab_seed=12)
    far = [far_oak("mk_oak_far_0", 1), far_oak("mk_oak_far_1", 2)]
    # mid versions for the 40-80 m band (World::CHUNK_MID): same shapes, quarter of the cards
    far += [tree_mesh(os.path.join(SRC, g + ".gltf"), f"mk_oak_mid_{i}", bark.name, leaves.name,
                      scale=sc, bark_tris=160, leaf_keep=0.25, leaf_grow=1.6)
            for i, (g, sc) in enumerate((("CommonTree_1", 1.0), ("CommonTree_3", 7.0 / 9.18),
                                         ("CommonTree_5", 1.0)))]

    plant_layers = {"Leaves": small_leaves.name, "Flowers": flowers.name}
    plants = [
        plant_mesh(os.path.join(SRC, "Flower_3_Group.gltf"), "flower3_0",
                   plant_layers, scale=0.30),
        plant_mesh(os.path.join(SRC, "Flower_4_Group.gltf"), "flower4_0",
                   plant_layers, scale=0.28),
        plant_mesh(os.path.join(SRC, "Clover_1.gltf"), "clover_0",
                   {"Leaves": small_leaves.name}, scale=0.30),
        plant_mesh(os.path.join(SRC, "Clover_2.gltf"), "clover_1",
                   {"Leaves": small_leaves.name}, scale=0.30),
    ]
    pebbles = [pebble_mesh(os.path.join(SRC, f + ".gltf"), f"pebble_{i}")
               for i, f in enumerate(("Pebble_Round_1", "Pebble_Round_2",
                                      "Pebble_Square_1"))]
    return [mesh, mesh3, mesh5] + far + plants + pebbles, \
        [bark, leaves, flowers, small_leaves, pathrocks, leaf_dab, mass_dab]


def _bbox(m):
    lo = np.min([v["p"].min(0) for v, _ in m.parts], 0)
    hi = np.max([v["p"].max(0) for v, _ in m.parts], 0)
    return lo, hi


def main():
    meshes, layers = build()
    for l in layers:
        print(f"layer {l.name}: {l.albedo.shape[1]}x{l.albedo.shape[0]} cutout={bool(l.cutout)}"
              f" normal={'yes' if l.normal is not None else 'no'}")
    for m in meshes:
        lo, hi = _bbox(m)
        print(f"mesh {m.name}: parts={len(m.parts)} tris={m.tris()}"
              f" bbox=({lo[0]:.2f},{lo[1]:.2f},{lo[2]:.2f})..({hi[0]:.2f},{hi[1]:.2f},{hi[2]:.2f})")
        for v, i in m.parts:
            lname = m.layers[int(v["layer"][0])]
            print(f"  part {lname}: tris={len(i) // 3} verts={len(v)}"
                  f" wind=({v['wind'].min() / 255:.2f},{v['wind'].max() / 255:.2f})"
                  f" nw={sorted(set(v['n'][:, 3].tolist()))}"
                  f" rough={sorted(set(v['rough'].tolist()))}")

    by_name = {m.name: m for m in meshes}
    plants = [m for m in meshes if m.name.startswith(("flower", "clover"))]
    pebbles = [m for m in meshes if m.name.startswith("pebble")]
    for m in plants:
        for v, _ in m.parts:
            assert np.all(v["n"][:, 3] == 0), f"{m.name}: plant parts must have no ink outline"
            assert np.all(v["rough"] == 255), f"{m.name}: plant parts must be matte"
            assert v["wind"].max() >= 0.4 * 255 * 0.5, (m.name, v["wind"].max())
            print(f"plant {m.name} layer={m.layers[int(v['layer'][0])]}"
                  f" wind_max={v['wind'].max() / 255:.2f}")
    for m in pebbles:
        for v, _ in m.parts:
            assert np.all(v["n"][:, 3] == 127), f"{m.name}: pebbles must be outlined"
            assert np.all(v["wind"] == 0), f"{m.name}: pebbles must be rigid"
            assert np.all(v["rough"] == 255), f"{m.name}: pebbles must be matte"
    f3_lo, f3_hi = _bbox(by_name["flower3_0"])
    f3_h = float(f3_hi[1] - f3_lo[1])
    print(f"flower3_0 height={f3_h:.3f} m")
    assert 0.5 <= f3_h <= 0.7, f3_h

    leaf_parts = [v for v, _ in meshes[0].parts
                  if _is_leaf({"material": meshes[0].layers[int(v["layer"][0])], "base_color": ""})]
    for v in leaf_parts:  # dab leaf parts carry n.w = half-size bytes 1..127; card parts 0
        nw = v["n"][:, 3]
        print(f"  leaf part nw: {nw.min()}..{nw.max()} ({len(set(nw.tolist()))} values)"
              f" dabs={len(nw) // 4}")
    assert all(np.all(v["n"][:, 3] >= 0) for v in leaf_parts), "leaf parts: n.w must be 0 or a dab size"
    assert all(np.all(v["n"][:, 3] <= 127) for v in leaf_parts), "leaf parts: n.w overflows int8"
    for v, _ in meshes[0].parts:  # bark keeps its full ink outline (leaf dabs must not have it)
        if not _is_leaf({"material": meshes[0].layers[int(v["layer"][0])], "base_color": ""}):
            assert np.all(v["n"][:, 3] == 127), "bark parts must keep the ink outline"
    assert all(np.all(v["rough"] == 255) for v, _ in meshes[0].parts), "all parts must be rough=1.0"
    assert meshes[0].tris() <= 6000, meshes[0].tris()  # was 6265 on the old leaf cards


if __name__ == "__main__":
    main()

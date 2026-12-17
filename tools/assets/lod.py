"""Distance LODs for the characters, beasts and viewmodels (HANDOFF4 C).

    <name>_lod1  <= 40 % of the full triangles (aims at 36 %), no joint caps.
    <name>_lod2  <= 12 % (aims at 11 %), and inner garment layers hidden under outer ones are dropped first.

Both decimate every part above 24 triangles, with a budget per part proportional to sqrt(triangles) times a
layer weight (hair cards and the Seed tunic get more, skin less), so big smooth surfaces take the cut and
thin shells stay closed; tiny pieces are kept. Meshes under MIN_TRIS (vm_bow_arrow, 84) get no LODs: their
pieces are already too small to collapse.

Both keep the full mesh's layer list (so the same layer names), and every LOD vertex takes the rig part
of the original vertex it was copied from, so a LOD's rig.json entry is the full entry's parts, parents
and pivots with its own vertexPart.
"""
import numpy as np

from common import Mesh
from models import _decimate

LOD1 = dict(ratio=0.25, keep_below=1200)
SHARE = {1: 0.36, 2: 0.11}  # what a shared-ratio LOD aims for (below the 40 % / 12 % caps)
MIN_TRIS = 200  # smaller meshes get no LODs
LOD_MIN = 4000  # ... and neither do meshes whose parts are too small to decimate to the aims
KEEP = 24  # parts up to this many triangles are never decimated in a shared-ratio LOD


def lod_mesh(mesh, name, ratio=0.25, keep_below=1200, vparts=None, ratios=None, floor=None):
    """A lighter copy of a character for distance: every part above `keep_below` triangles is
    decimated (UV seams respected); the rest (eyes, brows, small pieces) is kept as is. Colour,
    head and body weights, outline width and the authored normals (smooth anime face shading)
    are copied from the nearest original vertex. vparts: the rig part per vertex of each mesh part;
    when given, returns (Mesh, vparts of the LOD). ratios: a ratio per part (overrides `ratio`). floor: the
    fewest triangles a decimated part goes down to (default keep_below // 2)."""
    from scipy.spatial import cKDTree
    out = Mesh(name)
    out.layers = list(mesh.layers)
    lod_vp = []
    for k, (v, idx) in enumerate(mesh.parts):
        faces = idx.reshape(-1, 3).astype(np.int64)
        r = ratio if ratios is None else ratios[k]
        if len(faces) <= keep_below:
            out.parts.append((v.copy(), idx.copy()))
            if vparts is not None:
                lod_vp.append(np.asarray(vparts[k]).copy())
            continue
        pos = v["p"].astype(np.float64)
        p, f, wuv = _decimate(pos, faces, v["uv"].astype(np.float64), max(keep_below // 2 if floor is None else floor, int(len(faces) * r)))
        # one output vertex per (position, uv) corner
        corner_p, corner_uv = p[f.reshape(-1)], wuv.reshape(-1, 2)
        key = np.concatenate([np.round(corner_p * 1e5), np.round(corner_uv * 8192)], 1)
        uniq, inv = np.unique(key, axis=0, return_inverse=True)
        first = np.zeros(len(uniq), np.int64)
        first[inv.reshape(-1)[::-1]] = np.arange(len(inv.reshape(-1)))[::-1]
        P, UV = corner_p[first], corner_uv[first]
        src = cKDTree(np.concatenate([pos, v["uv"] * 0.05], 1)).query(np.concatenate([P, UV * 0.05], 1))[1]
        nv = v[src].copy()
        nv["p"], nv["uv"] = P, UV
        out.parts.append((nv, inv.reshape(-1).astype(np.uint32)))
        if vparts is not None:
            lod_vp.append(np.asarray(vparts[k])[src])
    return (out, lod_vp) if vparts is not None else out


def _body(mesh):
    """The mesh without its joint caps (they are appended after lod_parts)."""
    n = getattr(mesh, "lod_parts", len(mesh.parts))
    body = Mesh(mesh.name)
    body.layers, body.parts = mesh.layers, mesh.parts[:n]
    return body, n


# extra LOD budget for surfaces that fall apart when collapsed: Seed-san's hair is spiky cards and its
# tunic several thin shells, while smooth skin (mostly under the clothes anyway) gives little back
WEIGHT = {"seed_hair": 3.5, "seed_skin": 0.7}
# layers never decimated in LOD1: the tail's fur is the character's signature silhouette, and its shingled
# tufts are exactly the thin seam-heavy geometry quadric collapse smooths back into a pipe (LOD2, beyond
# the 18 m static-tail distance, still decimates - there the detail is sub-pixel anyway)
KEEP_FULL = {"fur"}


def _weight(lname):
    return WEIGHT.get(lname, 2.5 if lname.endswith("_clothes") else 1.0)


def shared(body, name, share, full, vp, budget=None):
    """One decimation ratio for every part above KEEP triangles, lowered until the whole mesh fits
    share * full (quadric collapse stops short of the target on small, seam-heavy parts, so the first
    guess can miss). Parts on a KEEP_FULL layer are left intact and their triangles come out of the
    budget, so the rest loses nothing extra."""
    tris = np.array([len(i) // 3 for _, i in body.parts], float)
    intact = np.array([body.layers[v["layer"][0]] in KEEP_FULL for v, _ in body.parts])
    target = min(share * full, budget) if budget is not None else share * full
    want = target - tris[intact].sum()
    keep, floor = KEEP, 4
    big = (tris > keep) & ~intact
    # budget per part ~ sqrt(triangles): the big smooth surfaces (hair, skin) take most of the cut, thin
    # garment shells (a skirt, shorts) keep enough to stay closed over what is under them
    root = np.sqrt(np.maximum(tris, 1)) * np.array([_weight(body.layers[v["layer"][0]]) for v, _ in body.parts])
    c = max(want - tris[~big].sum(), 0) / max(root[big].sum(), 1)
    for _ in range(14):
        ratios = np.minimum(c * root / np.maximum(tris, 1), 1.0)
        m, v = lod_mesh(body, name, keep_below=keep, vparts=vp, ratios=list(ratios), floor=floor)
        if m.tris() <= target:
            break
        c *= 0.9 * want / max(m.tris() - tris[intact].sum(), 1)
    assert m.tris() <= share * full * 1.08, f"{name}: {m.tris()} tris, over the {share:.0%} aim"
    return m, v


# garment layering for LOD2's hidden-detail pass: a layer's triangles hidden under a higher layer go
# (skin under the clothes, shorts under a skirt); unlisted layers (hair, faces, eyes) are never touched
DEPTH = {"anime_t0": 0, "seed_skin": 0, "anime_t2": 1, "anime_t4": 1, "anime_t3": 1, "anime_cloth": 2,
         "anime_white": 2}
HIDDEN = 0.02  # metres: an inner triangle with every corner this close to an outer layer is covered


def _depth(lname):
    return DEPTH.get(lname, 1 if lname.endswith("_clothes") else None)


def strip_hidden(body):
    """A copy of body whose inner-layer triangles lying under an outer layer are dropped (vertices kept, so
    vertex parts still line up). Layered garments otherwise poke through each other once decimated hard."""
    from scipy.spatial import cKDTree
    depth = [_depth(body.layers[v["layer"][0]]) for v, _ in body.parts]
    out = Mesh(body.name)
    out.layers = body.layers
    dropped = 0
    for k, (v, idx) in enumerate(body.parts):
        d = depth[k]
        outer = [body.parts[j][0]["p"] for j in range(len(body.parts)) if depth[j] is not None and d is not None
                 and depth[j] > d]
        if not outer:
            out.parts.append((v, idx))
            continue
        near = cKDTree(np.concatenate(outer)).query(v["p"])[0] < HIDDEN
        tri = idx.reshape(-1, 3)
        keep = ~near[tri].all(1)
        dropped += int((~keep).sum())
        out.parts.append((v, tri[keep].reshape(-1).astype(np.uint32)))
    return out, dropped


def _rescue(body, vp, m, lvp, nparts, take=3):
    """Every rig part keeps at least one vertex (the engine contract): a part the decimation emptied
    (a tail tip, a skirt strip) takes back the few LOD vertices nearest its original vertices, from
    parts that can spare them."""
    from scipy.spatial import cKDTree
    lvp = [np.asarray(x).copy() for x in lvp]
    flat = np.concatenate(lvp).astype(int)
    counts = np.bincount(flat, minlength=nparts)
    if counts.min() > 0:
        return lvp
    P = np.concatenate([v["p"] for v, _ in m.parts]).astype(np.float64)
    src_p = np.concatenate([v["p"] for v, _ in body.parts]).astype(np.float64)
    src_k = np.concatenate(vp).astype(int)
    tree = cKDTree(P)
    for pid in np.nonzero(counts == 0)[0]:
        c = src_p[src_k == pid]
        if not len(c):
            continue  # the full mesh has none either (joint-cap-only parts): nothing to mirror
        d, idx = tree.query(c.mean(0), k=min(24, len(P)))
        got = 0
        for j in np.atleast_1d(idx):
            if counts[flat[j]] > take + 1:
                counts[flat[j]] -= 1
                flat[j] = pid
                counts[pid] += 1
                got += 1
                if got == take:
                    break
    out, o = [], 0
    for x in lvp:
        out.append(flat[o:o + len(x)].astype(x.dtype))
        o += len(x)
    return out


def lods(mesh, legacy_lod1=False, budgets=(None, None)):
    """-> [lod1, lod2] for a full mesh; each gets a .rig (the full parts and pivots, its own vertexPart,
    no caps) when the full mesh has one. legacy_lod1: LOD1 as the packs had it before HANDOFF4 (a quarter
    of every big part); the build uses the shared ratio, which keeps Seed-san's tunic from breaking up."""
    body, n = _body(mesh)
    rg = getattr(mesh, "rig", None)
    vp = rg["vertexPart"][:n] if rg else [np.zeros(len(v), np.uint8) for v, _ in body.parts]
    full = mesh.tris()
    if legacy_lod1:
        lod1, vp1 = lod_mesh(body, f"{mesh.name}_lod1", vparts=vp, **LOD1)
    else:
        lod1, vp1 = shared(body, f"{mesh.name}_lod1", SHARE[1], full, vp, budgets[0])
    lod2, vp2 = shared(strip_hidden(body)[0], f"{mesh.name}_lod2", SHARE[2], full, vp, budgets[1])
    if rg:
        vp1, vp2 = (_rescue(body, vp, m, v, len(rg["parts"])) for m, v in ((lod1, vp1), (lod2, vp2)))
    out = []
    for m, v in ((lod1, vp1), (lod2, vp2)):
        if rg:
            m.rig = dict(rg, vertexPart=v, caps=[])
        out.append(m)
    print(f"  {mesh.name}: {full} / {lod1.tris()} ({lod1.tris() / full:.0%}) / {lod2.tris()} ({lod2.tris() / full:.0%}) tris")
    return out

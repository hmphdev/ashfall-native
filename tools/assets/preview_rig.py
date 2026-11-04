#!/usr/bin/env python3
"""Preview the rigid-part rigs: each character posed by hand (idle, walk, attack swing, run, turn, glance;
beasts idle, run, lunge), rotating its
parts about their pivots exactly as the engine will (rig.json). Uses preview_characters.py's toon renderer.

    python3 tools/assets/preview_rig.py out.png [names...]   # default: mara tobin rook lyra mika ren + the beasts
    python3 tools/assets/preview_rig.py --rest out.png [names...] # every rotation zero, framed like
                                                                  # preview_characters.py (for diffing)

Writes out.png (three-quarter view, pivots marked on the idle copy), out_side.png (side view) and
out_lod.png: per character, full / lod1 / lod2 in the walk pose close up, then as the engine would draw them
at 20 m and 45 m (960x540 at the landscape FOV, cropped and enlarged 4x so the pixels can be judged).
Pivot markers: red = parts with a joint cap, yellow = the rest.
"""
import math
import os
import sys
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import numpy as np  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

import beast  # noqa: E402
import rig  # noqa: E402
from anime import RECIPES, Generator  # noqa: E402
from preview_characters import look_at, persp, render  # noqa: E402

R = rig._rot
X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)  # characters face +Z; their left is +X

# local rotations (degrees) per part; positive about X swings a hanging limb backwards. Parts a character
# lacks (tail_*, cloth_*) are ignored
POSES = {
    "idle": {"forearm_L": R(X, -12), "forearm_R": R(X, -12), "head": R(Y, 8), "torso": R(X, 2)},
    "walk": {"thigh_L": R(X, -28), "shin_L": R(X, 12), "foot_L": R(X, -8),
             "thigh_R": R(X, 22), "shin_R": R(X, 38), "foot_R": R(X, 10),
             "upperarm_L": R(X, 24), "forearm_L": R(X, -12), "upperarm_R": R(X, -26), "forearm_R": R(X, -30),
             "hips": R(Y, 6), "torso": R(Y, -10) @ R(X, 4)},
    "attack": {"hips": R(Y, 14), "torso": R(Y, -30) @ R(X, 10),  # mid-strike, right-handed
               "upperarm_R": R(Y, 25) @ R(X, -80), "forearm_R": R(X, -25), "hand_R": R(Z, 10),
               "upperarm_L": R(X, -45) @ R(Z, 10), "forearm_L": R(X, -75),
               "thigh_L": R(X, -40), "shin_L": R(X, 38), "foot_L": R(X, 4),
               "thigh_R": R(X, 26), "shin_R": R(X, 14), "foot_R": R(X, -12),
               "head": R(Y, 18)},
    "run": {"thigh_L": R(X, -42), "shin_L": R(X, 28), "foot_L": R(X, -10),  # legs apart, torso lean
            "thigh_R": R(X, 34), "shin_R": R(X, 55), "foot_R": R(X, 15),
            "upperarm_L": R(X, -40), "forearm_L": R(X, -75), "upperarm_R": R(X, 38), "forearm_R": R(X, -60),
            "hips": R(Y, 8), "torso": R(X, 14) @ R(Y, -12), "head": R(X, -10)},
    "turn": {"hips": R(Y, 30), "torso": R(Y, 18), "head": R(Y, 12),  # spinning to her left
             "thigh_L": R(X, -10) @ R(Z, 6), "thigh_R": R(X, 8), "shin_R": R(X, 12),
             "upperarm_L": R(Z, 12), "upperarm_R": R(Z, -18), "forearm_R": R(X, -20)},
    # catfolk: looking over the left shoulder, tail swept hard to one side and flicked (ear seating at a
    # full head turn, tail stretch at every joint); other characters just turn their head
    "glance": {"head": R(Y, 50) @ R(X, -10) @ R(Z, 8), "torso": R(Y, 12),
               # the 8-bone tail: half the old 4-bone bends at each of twice the joints
               "tail_0": R(Y, 20) @ R(X, -10), "tail_1": R(Y, 20) @ R(X, -10), "tail_2": R(Y, 15),
               "tail_3": R(Y, 15), "tail_4": R(Y, 15) @ R(X, -10), "tail_5": R(Y, 15) @ R(X, -10),
               "tail_6": R(Y, 18) @ R(X, -12), "tail_7": R(Y, 18) @ R(X, -12)},
}


def _tip(d, deg):
    d = np.asarray(d, float).copy()
    d[1] = 0
    n = np.linalg.norm(d)
    return np.eye(3) if n < 1e-6 else R(np.cross([0, -1.0, 0], d / n), deg)


def cloth_pose(rg, pose):
    """Secondary motion the engine's springs would give the cloth chains and tails in a pose (preview
    only): run = flare out and stream back, turn = trail against the spin. Rotations are in the parent's
    frame."""
    names = [n for n, _ in rg["parts"]]
    out = {}
    if pose not in ("run", "turn") or "hips" not in names:  # beasts have their own poses and no cloth
        return out
    piv = np.asarray(rg["pivots"])
    hips = piv[names.index("hips")]
    for i, n in enumerate(names):
        if not n.startswith(("cloth_", "tail_")):
            continue
        o = piv[i] - hips
        o[1] = 0
        o = o / max(np.linalg.norm(o), 1e-6)
        spin = np.cross([0, 1.0, 0], o)  # where this point moves when the body turns to its left
        back = np.array([0, 0, -1.0])
        first = not n.endswith(("_b", "_1", "_2"))
        if n.startswith("cloth_skirt"):
            d = o * 0.6 + back * 0.8 if pose == "run" else o * 0.5 - spin
            out[n] = _tip(d, 16 if first else 12)
        elif n.startswith("cloth_coat"):
            d = back + o * 0.3 if pose == "run" else o * 0.3 - spin
            out[n] = _tip(d, 30 if first else 15)
        elif n.startswith("cloth_tabard"):
            front = "front" in n
            d = back if pose == "run" else -spin
            out[n] = _tip(d, (25 if front else 8) if first else 10)
        elif n.startswith("tail_"):  # a tail streams out behind a run and swings against a turn
            if pose == "run":
                out[n] = R(X, 30 if n == "tail_0" else 6)
            else:
                out[n] = R(Y, -20 if n == "tail_0" else -6)
        elif n.startswith(("cloth_scarf", "cloth_hair")):
            d = back if pose == "run" else -spin + back * 0.3
            out[n] = _tip(d, 40 if n.endswith("_0") else 15)
    return out


# quadrupeds: same convention (face +Z, positive about X swings a hanging leg backwards, raises the tail)
BEAST_POSES = {
    "idle": {"head": R(Y, 12) @ R(X, 6), "tail": R(X, -8)},
    "run": {"body": R(X, -4), "head": R(X, -10), "tail": R(X, 35),  # gallop, extended phase
            "legFL": R(X, -50), "shinFL": R(X, -15), "footFL": R(X, -20),
            "legFR": R(X, -30), "shinFR": R(X, 15), "footFR": R(X, -10),
            "legBL": R(X, 45), "shinBL": R(X, -20), "footBL": R(X, 25),
            "legBR": R(X, 30), "shinBR": R(X, -5), "footBR": R(X, 10)},
    "lunge": {"body": R(X, -6), "head": R(X, 18) @ R(Y, -8), "tail": R(X, 15),  # going for the throat
              "legFL": R(X, -60), "shinFL": R(X, 20), "footFL": R(X, -25),
              "legFR": R(X, -45), "shinFR": R(X, 35), "footFR": R(X, -20),
              "legBL": R(X, -25), "shinBL": R(X, 30), "footBL": R(X, -10),
              "legBR": R(X, -10), "shinBR": R(X, 20), "footBR": R(X, -5)},
}


def pose_items(items, rg, local, offset=(0, 0, 0)):
    """Rigidly moves every vertex of the draw items by its part's transform."""
    G, _ = rig.world(rg["parts"], rg["pivots"], local)
    Rs = np.stack([g[0] for g in G])
    ts = np.stack([g[1] for g in G])
    out = []
    for it in items:
        k = it["part"]
        P = np.einsum("vij,vj->vi", Rs[k], it["P"]) + ts[k] + offset
        N = np.einsum("vij,vj->vi", Rs[k], it["N"])
        out.append(dict(it, P=P, N=N))
    pivots = np.array([g[0] @ p + g[1] for g, p in zip(G, rg["pivots"])]) + offset
    return out, pivots


def mark(path, pts, cam_eye, cam_tgt, fov, colours):
    img = Image.open(path)
    W, H = img.size
    VP = persp(fov, W / H, 0.05, 50) @ look_at(np.array(cam_eye, float), np.array(cam_tgt, float))
    dr = ImageDraw.Draw(img)
    for p, c in zip(pts, colours):
        q = VP @ np.append(p, 1)
        x, y = (q[0] / q[3] * 0.5 + 0.5) * W, (0.5 - q[1] / q[3] * 0.5) * H
        dr.ellipse([x - 5, y - 5, x + 5, y + 5], fill=c, outline=(20, 10, 20), width=2)
    img.save(path)


# wildlife (beast.py): a rest-ish idle and a graze / peck per animal (their part names differ from the wolf's)
WILD_POSES = {
    "deer": {"idle": {"head": R(Y, 12) @ R(X, -4), "tail": R(X, -20)},
             "graze": {"body": R(X, 6), "head": R(X, 108), "legFL": R(X, -8), "shinFL": R(X, 10), "tail": R(X, -10)}},
    "boar": {"idle": {"head": R(Y, -12)},
             "graze": {"head": R(X, 35) @ R(Y, 10), "legFL": R(X, -10), "tail": R(Z, 25)}},
    "rabbit": {"idle": {"head": R(Y, 20)},
               "graze": {"body": R(X, 25), "head": R(X, 30), "legFL": R(X, -30), "legFR": R(X, -30)}},
    "crow": {"idle": {"head": R(Y, 30), "tail": R(X, -10)},
             "graze": {"body": R(X, 45), "head": R(X, 20), "beak": R(X, 10), "tail": R(X, -40),
                       "wingL": R(Z, 8), "wingR": R(Z, -8)}},
}

_KEEP = []  # preview_characters.py caches GL textures by id(image): built images must outlive the run


def build(gen, n):
    """-> (mesh, draw items, pose table) for a character recipe or a beast."""
    if n in beast.BEASTS:
        mesh, items = beast.BEASTS[n]()
        _KEEP.append(items)
        return mesh, items, WILD_POSES.get(n, BEAST_POSES)
    mesh, _, items = gen.build(n, RECIPES[n])
    _KEEP.append(items)
    return mesh, items, POSES


def sheet(gen, names, out):
    base, ext = os.path.splitext(out)
    for view, (eye, tgt, suffix) in {"front": ((2.2, 1.25, 4.6), (0, 0.8, 0), ""),
                                     "side": ((5.2, 1.1, 0.0), (0, 0.8, 0), "_side")}.items():
        tiles = []
        for n in names:
            mesh, items, table = build(gen, n)
            poses = list(table)
            rg = mesh.rig
            capped = {[p for p, _ in rg["parts"]].index(c) for c, _ in rg["caps"]}
            chars, marks = [], []
            for i, p in enumerate(poses):
                # copies side by side along the view's horizontal axis
                long = n in beast.BEASTS  # a wolf is longer than it is wide
                c = i - (len(poses) - 1) / 2
                off = (np.array([c * (1.0 if long else 0.85), 0, 0]) if view == "front"
                       else np.array([0, 0, -c * (1.7 if long else 1.0)]))
                its, piv = pose_items(items, rg, dict(table[p], **cloth_pose(rg, p)), off)
                chars.append(its)
                if i == 0:
                    marks = piv
            path = f"{base}_{len(tiles)}{suffix}.png"
            render([sum(chars, [])], path, 1800, 700, cam_eye=eye, cam_tgt=tgt, fov=34)
            mark(path, marks, eye, tgt, 34, [(230, 40, 40) if k in capped else (250, 210, 60)
                                             for k in range(len(marks))])
            tiles.append(Image.open(path))
            os.remove(path)
        img = Image.new("RGB", (1800, 700 * len(tiles)))
        for i, t in enumerate(tiles):
            img.paste(t, (0, i * 700))
        img.save(f"{base}{suffix}{ext}")
        print("wrote", f"{base}{suffix}{ext}")


def engine_items(mesh, layers):
    """Draw items straight from engine data (layers by name, vertex colour), with the rig part per vertex."""
    vp = mesh.rig["vertexPart"]
    out = []
    for (v, idx), k in zip(mesh.parts, vp):
        lname = mesh.layers[v["layer"][0]]
        img = (Image.fromarray((layers[lname].albedo * 255).astype(np.uint8)) if lname in layers else rig.white())
        out.append(dict(P=v["p"].astype(np.float64), N=v["n"][:, :3].astype(np.float64) / 127,
                        UV=v["uv"].astype(np.float64), I=idx, img=img, C=v["c"][:, :3] / 255.0,
                        outline=bool(v["n"][0, 3]), face=False, part=np.asarray(k)))
    _KEEP.append(out)
    return out


def lod_sheet(gen, names, out):
    import lod
    base, ext = os.path.splitext(out)
    rows = []
    for n in names:
        if n in beast.BEASTS:
            mesh, _ = beast.BEASTS[n]()
            layers, table = {}, BEAST_POSES
        else:
            mesh, layers, _ = gen.build(n, RECIPES[n])
            table = POSES
        pose = table["run" if n in beast.BEASTS else "walk"]
        tiles = []
        meshes = [mesh] + lod.lods(mesh)
        posed = []
        for m in meshes:
            its, _ = pose_items(engine_items(m, layers), m.rig, dict(pose, **cloth_pose(m.rig, "walk")))
            posed.append(its)
        p = f"{base}_tmp.png"
        for its in posed:  # close up
            render([its], p, 300, 400, cam_eye=(1.6, 1.1, 3.2), cam_tgt=(0, 0.75, 0), fov=34)
            tiles.append(Image.open(p).copy())
        for dist in (20, 45):  # at distance: the real pixel size, enlarged 4x around the character
            for its in posed:
                d = np.array([0.45, 0.12, 0.88])
                d /= np.linalg.norm(d)
                eye = np.array([0, 0.8, 0]) + d * dist
                render([its], p, 960, 540, cam_eye=tuple(eye), cam_tgt=(0, 0.8, 0), fov=62)
                im = Image.open(p)
                im = im.crop((480 - 38, 270 - 50, 480 + 37, 270 + 50)).resize((300, 400), Image.NEAREST)
                tiles.append(im)
        os.remove(p)
        row = Image.new("RGB", (300 * len(tiles), 400))
        for i, t in enumerate(tiles):
            row.paste(t, (i * 300, 0))
        dr = ImageDraw.Draw(row)
        for i, lab in enumerate([f"{m.name} {m.tris()}" for m in meshes] * 3):
            dr.text((8 + i * 300, 6), lab + ("" if i < 3 else f" @{20 if i < 6 else 45} m"), fill=(255, 255, 255))
        rows.append(row)
    img = Image.new("RGB", (rows[0].size[0], 400 * len(rows)))
    for i, r in enumerate(rows):
        img.paste(r, (0, i * 400))
    img.save(f"{base}_lod{ext}")
    print("wrote", f"{base}_lod{ext}")


if __name__ == "__main__":
    args = sys.argv[1:]
    rest = "--rest" in args
    args = [a for a in args if a != "--rest"]
    out = args[0] if args else "rig_preview.png"
    names = args[1:] or ["mara", "tobin", "rook", "lyra", "mika", "ren", "wolf", "deer", "boar", "rabbit", "crow"]
    gen = Generator()
    if rest:
        # zero rotations through the rig transform, framed exactly like preview_characters.py's lineup
        chars = []
        for n in names:
            mesh, _, items = gen.build(n, RECIPES[n])
            chars.append(pose_items(items, mesh.rig, {})[0])
        render(chars, out, 1600, 900, cam_eye=(0, 0.95, 4.2), cam_tgt=(0, 0.82, 0), fov=28)
        print("wrote", out)
    else:
        sheet(gen, names, out)
        lod_sheet(gen, [n for n in names if n in ("mara", "tobin", "mika", "wolf")] or names[:3], out)

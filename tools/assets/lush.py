#!/usr/bin/env python3
"""The rest of the Stylized Nature MegaKit (CC0, Quaternius): what makes its preview look lush.

Autumn groves (TwistedTree_* in red / orange / gold, one family per colour so a tree keeps its
colour when its chunk swaps to the far version), slim green oaks (CommonTree_2/4, added to the
mk_oak_ family), big mossy rocks, flowering and autumn bushes, ferns, mushrooms and grass clumps
in lime and autumn colours. Conventions are megakit.py's (see docs/HANDOFF_WORLD_FILL.md
section 2): matte everywhere, no ink on leaves or grass, wind rising with height, far versions
<= 300 tris. merge_pak.py picks this up next to megakit.build() and farkit.build().
"""
import os

import numpy as np
from PIL import Image

import common
import megakit as mk
from megakit import SRC, _unit, _vertex_color

# (family, colour) of the autumn leaf layers: the TwistedTree leaf mask tinted, keeping the
# painted texture's light/dark detail. Albedo, so a little under the on-screen colour.
AUTUMN = {
    "red": (196, 58, 30),
    "orange": (226, 118, 34),
    "gold": (232, 172, 52),
}
# columns of MegaKit's Grass.png strip (u centre): the glTF grass sits in the lime one
GRASS_U = {"lime": 0.19, "orange": 0.15, "gold": 0.02}


def autumn_layer(colour):
    size = common.LAYER_SIZE
    src = os.path.join(SRC, "Leaves_TwistedTree_C.png")
    img = Image.open(src).convert("RGBA").resize((size, size), Image.LANCZOS)
    a = np.asarray(img, np.float32) / 255.0
    alpha = a[..., 3]
    lum = a[..., :3].mean(-1)
    mean = float(lum[alpha > 0.5].mean())
    detail = np.clip(lum / max(mean, 1e-4), 0.7, 1.3)[..., None]
    rgb = np.clip(np.array(AUTUMN[colour], np.float32)[None, None] / 255.0 * detail, 0, 1)
    rgb = common.dilate_color(rgb, alpha)
    return common.Layer(f"mk_leaves_{colour}", rgb, alpha, normal=None, cutout=True)


def layers():
    return [
        mk.make_layer("mk_bark_twisted", os.path.join(SRC, "Bark_TwistedTree.png"),
                      os.path.join(SRC, "Bark_TwistedTree_Normal.png")),
        mk.make_layer("mk_rocks", os.path.join(SRC, "Rocks_Diffuse.png")),
        mk.make_layer("mk_grass", os.path.join(SRC, "Grass.png")),
        mk.make_layer("mk_mushrooms", os.path.join(SRC, "Mushrooms.png")),
    ] + [autumn_layer(c) for c in AUTUMN]


def _height(path):
    return float(np.concatenate([p["pos"][:, 1] for p in mk.load_gltf(path)]).max())


def opaque_mesh(gltf_path, name, layer, scale=1.0, target_tris=None, outline=1.0):
    """Rigid opaque model (rocks, mushrooms): model normals, outlined, matte, optionally decimated."""
    prims = mk.load_gltf(gltf_path)
    m = common.Mesh(name)
    for prim in prims:
        if target_tris:
            prim = mk.decimate_bark(prim, target_tris)
        pos = prim["pos"].astype(np.float64) * scale
        nrm = prim["nrm"] if prim["nrm"] is not None else np.tile([0.0, 1.0, 0.0], (len(pos), 1))
        m.add(pos, nrm, prim["uv"], prim["idx"], layer, color=_vertex_color(prim),
              rough=1.0, wind=0.0, outline=outline)
    return m


def bush_mesh(gltf_path, name, mat_layers, scale=1.0):
    """Leafy bush: crown-centre normals (soft round shading, like the oak leaves), no ink."""
    prims = mk.load_gltf(gltf_path)
    allp = np.concatenate([p["pos"] for p in prims]).astype(np.float64) * scale
    C = allp.mean(0)
    H = float(allp[:, 1].max())
    m = common.Mesh(name)
    for prim in prims:
        if prim["material"].startswith("Leaves"):
            prim = mk.thin_cards(prim, 0.5, grow=1.25)  # half the cards, each bigger: same fullness
        pos = prim["pos"].astype(np.float64) * scale
        nrm = _unit(_unit(pos - C) + np.array([0.0, 0.25, 0.0]))
        wind = 0.08 + 0.35 * np.clip(pos[:, 1] / max(H, 1e-6), 0, 1)
        m.add(pos, nrm, prim["uv"], prim["idx"], mat_layers[prim["material"]],
              color=_vertex_color(prim), rough=1.0, wind=wind, outline=0.0)
    return m


def grass_mesh(gltf_path, name, colour, scale=1.0):
    """Opaque grass clump in one of Grass.png's colour columns. The baked COLOR_0 runs 0 at the
    root; it's lifted so the base reads darker green, not black."""
    prims = mk.load_gltf(gltf_path)
    m = common.Mesh(name)
    for prim in prims:
        pos = prim["pos"].astype(np.float64) * scale
        H = float(pos[:, 1].max())
        uv = prim["uv"].copy()
        uv[:, 0] = GRASS_U[colour]
        c = prim["color0"]
        col = None if c is None else 0.55 + 0.45 * c[:, :3]
        nrm = prim["nrm"] if prim["nrm"] is not None else np.tile([0.0, 1.0, 0.0], (len(pos), 1))
        nrm = _unit(0.4 * nrm + np.array([0.0, 0.8, 0.0]))
        wind = np.clip(pos[:, 1] / max(H, 1e-6), 0, 1) * 0.6
        m.add(pos, nrm, uv, prim["idx"], "mk_grass", color=col, rough=1.0, wind=wind, outline=0.0)
    return m


def far_tree(name, seed, gltf, scale, bark, leaves):
    prims_path = os.path.join(SRC, gltf + ".gltf")
    m = mk.far_oak(name, seed, gltf_path=prims_path, bark_layer=bark, leaf_layer=leaves, scale=scale)
    return m


def build():
    out = []
    # slim green oaks join the mk_oak_ family (far versions are already there, ~7 m)
    for i, (g, h, bark) in enumerate((("CommonTree_2", 7.4, 600), ("CommonTree_4", 8.0, 500)), start=3):
        p = os.path.join(SRC, g + ".gltf")
        out.append(mk.tree_mesh(p, f"mk_oak_{i}", "mk_bark_normal", "mk_leaves_normal",
                                scale=h / _height(p), bark_tris=bark))
        out.append(mk.tree_mesh(p, f"mk_oak_mid_{i}", "mk_bark_normal", "mk_leaves_normal",
                                scale=h / _height(p), bark_tris=140, leaf_keep=0.25, leaf_grow=1.6))
    # autumn groves: one family per colour, two shapes each, ~10 m tall
    shapes = {"red": ("TwistedTree_1", "TwistedTree_4"), "orange": ("TwistedTree_3", "TwistedTree_2"),
              "gold": ("TwistedTree_5", "TwistedTree_1")}
    for colour, gl in shapes.items():
        for i, g in enumerate(gl):
            p = os.path.join(SRC, g + ".gltf")
            s = (9.5 + 1.2 * i) / _height(p)
            out.append(mk.tree_mesh(p, f"mk{colour}_{i}", "mk_bark_twisted", f"mk_leaves_{colour}",
                                    scale=s, bark_tris=700, leaf_keep=0.85, leaf_grow=1.06))
            out.append(mk.tree_mesh(p, f"mk{colour}_mid_{i}", "mk_bark_twisted", f"mk_leaves_{colour}",
                                    scale=s, bark_tris=160, leaf_keep=0.14, leaf_grow=1.9))
            out.append(far_tree(f"mk{colour}_far_{i}", 11 + i, g, s, "mk_bark_twisted",
                                f"mk_leaves_{colour}"))
    # big mossy rocks: skyline family, decimated copies far away
    for i in range(3):
        p = os.path.join(SRC, f"Rock_Medium_{i + 1}.gltf")
        out.append(opaque_mesh(p, f"mkrock_{i}", "mk_rocks"))
        out.append(opaque_mesh(p, f"mkrock_far_{i}", "mk_rocks", target_tris=110))
    # bushes: green with pink flowers, and autumn orange
    out.append(bush_mesh(os.path.join(SRC, "Bush_Common_Flowers.gltf"), "mkbush_0",
                         {"Leaves_NormalTree": "mk_leaves_normal", "Flowers": "mk_flowers"}, scale=0.8))
    out.append(bush_mesh(os.path.join(SRC, "Bush_Common.gltf"), "mkbushau_0",
                         {"Leaves_TwistedTree": "mk_leaves_orange"}, scale=0.8))
    out.append(bush_mesh(os.path.join(SRC, "Bush_Common.gltf"), "mkbushau_1",
                         {"Leaves_TwistedTree": "mk_leaves_red"}, scale=0.7))
    # ferns, leafy plants, mushrooms
    out.append(mk.plant_mesh(os.path.join(SRC, "Fern_1.gltf"), "mkfern_0", {"Leaves": "mk_leaves"},
                             scale=0.55, wind_max=0.45))
    out.append(mk.plant_mesh(os.path.join(SRC, "Plant_1.gltf"), "mkplant_0", {"Leaves": "mk_leaves"},
                             scale=0.6, wind_max=0.4))
    out.append(opaque_mesh(os.path.join(SRC, "Mushroom_Common.gltf"), "mushroom_0", "mk_mushrooms",
                           scale=0.55, target_tris=220))
    # grass clumps: lime, and orange / gold for the autumn fields
    for colour, fam in (("lime", "mkgrass_"), ("orange", "mkgrassau_"), ("gold", "mkgrassgd_")):
        out.append(grass_mesh(os.path.join(SRC, "Grass_Common_Short.gltf"), fam + "0", colour, scale=0.5))
        out.append(grass_mesh(os.path.join(SRC, "Grass_Common_Tall.gltf"), fam + "1", colour, scale=0.45))
    return out, layers()


def main():
    meshes, ls = build()
    for l in ls:
        print(f"layer {l.name} cutout={bool(l.cutout)} normal={'yes' if l.normal is not None else 'no'}")
    for m in meshes:
        lo, hi = mk._bbox(m)
        print(f"mesh {m.name}: tris={m.tris()} size=({hi[0]-lo[0]:.2f},{hi[1]-lo[1]:.2f},{hi[2]-lo[2]:.2f})")
        if "_far_" in m.name:
            assert m.tris() <= 300, m.name
        for v, _ in m.parts:
            assert np.all(v["rough"] == 255), m.name
            lname = m.layers[int(v["layer"][0])]
            if "leaves" in lname or lname == "mk_grass" or lname == "mk_flowers":
                assert np.all(v["n"][:, 3] == 0), (m.name, "no ink on leaves/grass")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Builds Ashfall's asset library into app/src/main/assets/:

  textures.pak   every texture layer (ETC2 RGBA8 sRGB albedo+roughness/opacity, EAC RG11 normal), mipped
  meshes.pak     every mesh in the engine's 32-byte vertex layout, textures referenced by layer name
  sky_<name>.sky equirect skies (ETC2 sRGB) with measured sun direction and sky colours
  rig.json       rigid-part rigs of the characters (parts, pivots, one part byte per vertex; see rig.py)

Sources: procedural painting (surfaces, vegetation, skies), Poly Haven (CC0 props), the Quaternius
Stylized Nature MegaKit (CC0, https://opengameart.org/content/stylized-nature-megakit — merged in by
tools/assets/merge_pak.py + megakit.py from backups/cc0_models.tgz) and two VRM sample
bodies for the anime characters (VRM Public License 1.0; Seed-san model by VirtualCast, Inc.). Downloads are cached in tools/assets/.cache.
Characters are recipes in anime.py; preview them with preview_characters.py (rigs: preview_rig.py).
First-person viewmodels (vm_sword, vm_axe, vm_spear, vm_club, vm_bow + vm_bow_arrow) come from viewmodel.py; preview them with preview_viewmodel.py.
Hand-held weapons and shields (wpn_*) come from weapons.py; preview them with preview_weapons.py.
Living-world props (prop_*) come from props.py (preview_props.py); wildlife (deer, boar, rabbit, crow) and
the wolf from beast.py. Characters, beasts and viewmodels get <name>_lod1 / _lod2 from lod.py.

Biomes pick from this library at runtime and load only the layers they reference, so adding a biome
means adding entries here (if it needs new assets) plus a biome definition in the engine.

    python3 tools/assets/build_assets.py            # regenerate the base world library
    python3 tools/assets/build_assets.py --characters out  # just the cast; preserve all installed world assets
    python3 tools/assets/build_assets.py --only mara  # quick iteration on a subset (by name); written to
                                                      # tools/assets/.cache/preview, never to the app
"""
import argparse
import json
import os
import sys
import time
import warnings
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import anime  # noqa: E402
import stylized_sky  # noqa: E402
import stylized_surfaces  # noqa: E402
import stylized_vegetation  # noqa: E402
import biome_surfaces  # noqa: E402
import biome_vegetation  # noqa: E402
import textures as T  # noqa: E402
import beast  # noqa: E402
import lod  # noqa: E402
import props  # noqa: E402
import rig  # noqa: E402
import viewmodel  # noqa: E402
import weapons  # noqa: E402
from common import ROOT, write_mesh_pak, write_texture_pak  # noqa: E402
from models import import_model  # noqa: E402

OUT = os.path.normpath(os.path.join(ROOT, "..", "..", "app", "src", "main", "assets"))

# ---- tileable surfaces (plaster, beams, ground, bark, cloth, ash ...) are painted procedurally in
# stylized_surfaces.py, trees, bushes, grass and ferns in stylized_vegetation.py, skies in stylized_sky.py:
# the world is drawn in the same anime language as the characters, not photographed.

# ---- Poly Haven props: mesh name -> (asset, triangle budget, options)
MODELS = {
    "rock_moss": ("rock_moss_set_01", 900, dict(split=True)),
    "rock_set": ("rock_moss_set_02", 900, dict(split=True)),
    "boulder": ("boulder_01", 1600, {}),
    "fire_pit": ("stone_fire_pit", 2400, {}),
    "barrel": ("barrel_03", 1500, {}),
    "crate": ("wooden_crate_02", 1200, {}),
    "bucket": ("wooden_bucket_01", 900, {}),
    "lantern": ("wooden_lantern_01", 1600, dict(emissive_parts=("glass",))),
    "bench": ("painted_wooden_bench", 700, dict(saturation=0.15, tint=(0.62, 0.5, 0.42))),
    "stump": ("tree_stump_01", 1400, {}),
    "axe": ("wooden_axe", 600, {}),
    "basket": ("wicker_basket_01", 1200, {}),
    "log": ("dead_tree_trunk", 2400, {}),
    "branches": ("dry_branches_medium_01", 1500, {}),
}

SKIES = {"dusk": "dusk", "ember": "ember", "day": "day", "arid": "arid", "cold": "cold", "golden": "golden",
         "tropic": "tropic", "blossom": "blossom", "murk": "murk"}  # sky name -> stylized_sky style

BARK = ("bark_pine", "bark_oak", "bark_charred", "bark_redwood", "cactus", "bark_palm", "bark_cherry", "mesa_rock")


CHARACTER_TRIS = (35000, 12000, 3700)


def character_lods(gen, name):
    """Spend oversize VRM geometry on the large donor surfaces, not eyes, locks,
    tailored edges or joint caps. Keep vertexPart in exactly the exported order."""
    import numpy as np
    from common import Mesh
    mesh, layers, _ = gen.build(name, anime.RECIPES[name])
    vp = mesh.rig['vertexPart']
    # Collapse only intact imported donor surfaces: no rig controls, secondary
    # shapes, procedural hair or silhouettes are removed as whole parts.
    donors = {'anime_t15', 'anime_t0', 'seed_hair', 'seed_skin', f'{name}_clothes'}
    for k in sorted(range(mesh.lod_parts), key=lambda i: -len(mesh.parts[i][1])):
        over = mesh.tris() - CHARACTER_TRIS[0]
        if over <= 0:
            break
        v, idx = mesh.parts[k]
        count = len(idx) // 3
        if mesh.layers[v['layer'][0]] not in donors or count < 2000:
            continue
        one = Mesh(name)
        one.parts, one.layers = [(v, idx)], mesh.layers
        ratio = max(.35, (count - over - 64) / count)
        light, parts = lod.lod_mesh(one, name, ratio=ratio, keep_below=0, floor=4, vparts=[vp[k]])
        # Don't discard the last representative of a rig control.
        if set(np.unique(vp[k])) <= set(np.unique(parts[0])):
            mesh.parts[k], vp[k] = light.parts[0], parts[0]
    levels = [mesh, *lod.lods(mesh, budgets=CHARACTER_TRIS[1:])]
    for m, cap in zip(levels, CHARACTER_TRIS):
        if m.tris() > cap:
            raise ValueError(f'{m.name}: {m.tris()} triangles exceeds {cap}')
    return levels, layers


def build_characters(out, names):
    """Replace ONLY character entries in the installed packs. The full world
    includes later merged props/terrain not produced by build() alone."""
    import merge_pak
    src, out = Path(OUT), Path(out)
    out.mkdir(parents=True, exist_ok=True)
    for f in ('rig.json', 'meshes.pak', 'textures.pak'):
        merge_pak._guard_distinct(src / f, out / f)
    rigs = json.loads((src / 'rig.json').read_text())
    gen, meshes, textures, tris = anime.Generator(), [], {}, {}
    for name in names:
        levels, layers = character_lods(gen, name)
        textures.update(layers)
        meshes.extend(levels)
        tris[name] = [m.tris() for m in levels]
        rigs.update((m.name, rig.entry(m)) for m in levels)
    merge_pak.merge_meshes(src / 'meshes.pak', out / 'meshes.pak', meshes)
    # Leave compressed layers used by untouched meshes alone. This matters for
    # a one-actor study: two ETC encoder versions can encode the same neutral
    # VRM atlas differently. Shared paint changes require rebuilding its users.
    import numpy as np
    replacing = {m.name for m in meshes}
    source = merge_pak.read_mesh_pak(src / 'meshes.pak')
    for record in source['meshes']:
        if record['name'] not in replacing:
            for index in np.unique(record['verts']['layer']):
                textures.pop(source['names'][index], None)
    del source, record
    merge_pak.merge_textures(src / 'textures.pak', out / 'textures.pak', textures.values())
    (out / 'rig.json').write_text(json.dumps(rigs, separators=(',', ':')))
    sizes = {p: (out / p).stat().st_size for p in ('textures.pak', 'meshes.pak')}
    report = {'triangles': tris, 'pack_bytes': sizes,
              'baseline_bytes': {p: (src / p).stat().st_size for p in sizes}}
    (out / 'character-budget.json').write_text(json.dumps(report, indent=2) + '\n')
    print(report)


def build(only=None):
    # a partial build never overwrites the app's packs: it goes to a preview folder in the cache
    out = os.path.join(ROOT, ".cache", "preview") if only else OUT
    os.makedirs(out, exist_ok=True)
    t0 = time.time()
    want = (lambda n: True) if not only else (lambda n: any(o in n for o in only))
    layers = {}
    meshes = []

    print("textures")
    for l in (T.flat_layer(), T.soft_layer(), T.hair_layer(), T.fur_layer(), T.eye_layer(), T.glow_cracks_layer()):
        layers[l.name] = l
    layers.update(stylized_surfaces.surface_layers())
    layers.update(biome_surfaces.biome_layers())

    print("models")
    for name, (asset, tris, kw) in MODELS.items():
        if want(name):
            meshes += import_model(name, asset, tris, layers, **kw)

    print("vegetation")
    veg_meshes, veg_layers = stylized_vegetation.build_vegetation()
    layers.update(veg_layers)
    bio_meshes, bio_layers = biome_vegetation.build_biome_vegetation()  # far variants + swamp/savanna/coast/...
    layers.update(bio_layers)
    veg_meshes += bio_meshes
    for m in veg_meshes:
        if want(m.name):
            for v, _ in m.parts:  # trunks and limbs get the ink outline; foliage cards never do
                if m.layers[v["layer"][0]] in BARK:
                    v["n"][:, 3] = 127
            meshes.append(m)
            print(f"  {m.name}: {m.tris()} tris")

    print("characters")
    gen = None
    rigs = {}
    for name in anime.RECIPES:
        if want(name):
            gen = gen or anime.Generator()
            levels, char_layers = character_lods(gen, name)
            for m in levels:
                meshes.append(m)
                rigs[m.name] = rig.entry(m)
            layers.update(char_layers)

    print("beasts")
    for name, make in beast.BEASTS.items():
        if want(name):
            mesh, _ = make()
            meshes.append(mesh)
            rigs[name] = rig.entry(mesh)
            # LODs only pay off above a few thousand triangles: below that the per-part decimation
            # cannot reach the 36 % / 11 % aims (a limb of 60 triangles has nothing to give) and the
            # engine draws the full mesh at every distance anyway. The CC0 conversions are ~1k tris,
            # the procedural rabbit and crow ~2.6k, so they skip this like the small viewmodels do.
            if mesh.tris() >= lod.LOD_MIN:
                for m in lod.lods(mesh):
                    meshes.append(m)
                    rigs[m.name] = rig.entry(m)
            if "anime_white" not in layers:
                o = anime._Out("tmp")
                o.layer("anime_white", anime.flat("#ffffff"))
                layers.update(o.layers)

    print("weapons")
    for m in weapons.build([n for n in weapons.WEAPONS if want(n)]):
        meshes.append(m)
        if "anime_white" not in layers:
            o = anime._Out("tmp")
            o.layer("anime_white", anime.flat("#ffffff"))
            layers.update(o.layers)

    print("props")
    for m in props.build([n for n in props.PROPS if want(n)]):  # props.py: flat colour, no rig
        meshes.append(m)

    print("viewmodels")
    vm_names = [n for n in viewmodel.WEAPONS if want(n)]
    if vm_names:
        gen = gen or anime.Generator()
        vm_meshes, vm_layers = viewmodel.build(gen, vm_names)
        for m in vm_meshes:
            meshes += [m] + (lod.lods(m) if m.tris() >= lod.MIN_TRIS else [])  # no rig: one rigid piece
        for k, l in vm_layers.items():
            layers.setdefault(k, l)

    # only ship layers some mesh or biome can use (all of them, today), in a stable order
    write_texture_pak(os.path.join(out, "textures.pak"), list(layers.values()))
    write_mesh_pak(os.path.join(out, "meshes.pak"), meshes)
    with open(os.path.join(out, "rig.json"), "w") as f:
        json.dump(rigs, f, separators=(",", ":"))
    print("skies")
    for name, style in SKIES.items():
        if only and not any(o in name or o == "sky" for o in only):
            continue
        stylized_sky.build_painted_sky(name, os.path.join(out, f"sky_{name}.sky"), style)
    for f in sorted(os.listdir(out)):
        print(f"  {f}: {os.path.getsize(os.path.join(out, f)) / 1e6:.2f} MB")
    print(f"done in {time.time() - t0:.0f}s: {len(layers)} layers, {len(meshes)} meshes")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    group = ap.add_mutually_exclusive_group()
    group.add_argument("--only", nargs="*")
    group.add_argument("--characters", metavar="OUT_DIR", help="merge rebuilt characters into copies of the shipped packs")
    ap.add_argument("--names", choices=anime.RECIPES, nargs="+", help="exact actors for --characters (default: all)")
    args = ap.parse_args()
    if args.characters:
        build_characters(args.characters, args.names or anime.RECIPES)
    elif args.names:
        ap.error('--names requires --characters')
    else:
        build(args.only)

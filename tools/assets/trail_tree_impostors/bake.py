#!/usr/bin/env python3
"""Private CI: python3 tools/assets/trail_tree_impostors/bake.py app/src/main/assets OUT"""
import argparse
from pathlib import Path
import sys
import tempfile

sys.dont_write_bytecode = True
from atlas import Atlas, check_packed
from cards import check_mesh, layout, make_mesh
from raster import private_ci, project
from sources import common, merge_pak, load_materials, load_trees, MATERIAL

TEXTURE = 'study_tree_imp_tex.pak'
MESH = 'study_tree_imp_mesh.pak'


def bake(assets, out):
    private_ci()
    trees = load_trees(assets)
    frames = layout(trees)
    meshes = [make_mesh(frames[i:i+2]) for i in range(0, len(frames), 2)]
    for i, mesh in enumerate(meshes):
        check_mesh(*mesh.merged(), frames[2*i:2*i+2])
    materials = load_materials(assets)
    layer = Atlas(frames, (project(f, materials) for f in frames))

    out.mkdir(parents=True, exist_ok=True)
    # Check the actual deliverables before replacing either output. Never mutate
    # an input pak or follow an old output symlink; no persistent intermediates.
    with tempfile.TemporaryDirectory(dir=out) as stage:
        tex, geom = Path(stage) / TEXTURE, Path(stage) / MESH
        common.write_texture_pak(tex, [layer])
        common.write_mesh_pak(geom, meshes)
        check_packed(tex, layer)
        pak = merge_pak.read_mesh_pak(geom)
        if pak['names'] != [MATERIAL] or [m['name'] for m in pak['meshes']] != [t.name for t in trees]:
            raise ValueError('packed ASHM names or materials do not match the input variants')
        for i, m in enumerate(pak['meshes']):
            check_mesh(m['verts'], m['idx'], frames[2*i:2*i+2])
            if (m['lo'] != trees[i].lo).any() or (m['hi'] != trees[i].hi).any():
                raise ValueError(f"{m['name']}: packed AABB mismatch")
        tex.replace(out / TEXTURE)
        geom.replace(out / MESH)
    print(f'{out}: one 512px cutout layer, {len(meshes)} whole trees, 4 triangles each')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('assets', type=Path)
    parser.add_argument('out', type=Path)
    args = parser.parse_args()
    bake(args.assets, args.out)

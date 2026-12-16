#!/usr/bin/env python3
"""Bake supplemental leaf-only study packs; takes a shipped tree_meshes.pak and output dir."""
import argparse
from pathlib import Path
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common
import merge_pak
from boughs import crowns
from sprays import atlas, MATERIAL


def bake(src, out):
    tiles, layer = atlas()
    records = crowns(merge_pak.read_mesh_pak(src), tiles)
    out.mkdir(parents=True, exist_ok=True)
    # No cache/intermediates required on a subsequent run. Replace complete files, not link targets.
    with tempfile.TemporaryDirectory(dir=out) as temp:
        tex, mesh = (Path(temp)/name for name in ('oak_sprays.pak','oak_crowns.pak'))
        common.write_texture_pak(tex, [layer])
        merge_pak.write_mesh_pak_merged(mesh, records, [MATERIAL])
        for path in (tex, mesh):
            path.replace(out/path.name)
    for r in records:
        print(f"{r['name']}: {len(r['idx'])//3} leaf triangles")


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tree_meshes', type=Path)
    parser.add_argument('out_dir', type=Path)
    args = parser.parse_args()
    bake(args.tree_meshes, args.out_dir)

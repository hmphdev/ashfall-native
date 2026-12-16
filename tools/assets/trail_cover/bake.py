#!/usr/bin/env python3
"""Bake the Pass 4 forest floor kit in private CI; inputs are read-only.

python3 tools/assets/trail_cover/bake.py app/src/main/assets OUT
Python 3.11: numpy, Pillow, scipy, etcpak, texture2ddecoder. No Blender/GPU.
--check-geometry runs only CPU mesh/pack checks and leaves no output.
"""
import argparse
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.dont_write_bytecode = True
sys.path.insert(1, str(Path(__file__).resolve().parents[1]))
import common
from checks import check_mesh_pack, check_texture_pack
from impostors import bake_atlas, card_meshes, fern_sources, private_ci
from patches import patch


def build(assets, out, geometry_only=False):
    if not geometry_only:
        private_ci()
    full, mid = ([patch(k, mid=lod) for k in range(3)] for lod in (False, True))
    sources = [*(m.merged() for m in full), *fern_sources(assets)]
    cards = card_meshes(sources)
    if not geometry_only:
        out.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=None if geometry_only else out) as temp:
        mesh = Path(temp)/'study_cover.pak'
        common.write_mesh_pak(mesh, [*full, *mid, *cards])
        check_mesh_pack(mesh, full, mid, cards, sources)
        if geometry_only:
            return
        tex = Path(temp)/'study_cover_tex.pak'
        atlas = bake_atlas(sources, assets)
        common.write_texture_pak(tex, [atlas])
        check_texture_pack(tex, atlas)
        for path in (mesh, tex):
            print(f'{path.name}: {path.stat().st_size:,} bytes')
            path.replace(out/path.name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('assets', type=Path)
    parser.add_argument('out', type=Path, nargs='?')
    parser.add_argument('--check-geometry', action='store_true')
    args = parser.parse_args()
    if args.out is None and not args.check_geometry:
        parser.error('OUT is required for a bake')
    build(args.assets, args.out, args.check_geometry)

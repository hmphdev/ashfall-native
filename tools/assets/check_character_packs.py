"""Check the installed character-only merge against the original shipped world.

    python tools/assets/check_character_packs.py app/src/main/assets out

Checks actual packed data, not Blender or preview triangle counts. Pack bytes
are storage; per-actor mesh bytes below count VBO+IBO, not driver overhead.
"""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np

from build_assets import CHARACTER_TRIS
from merge_pak import read_mesh_pak, read_texture_header


def check(base, result, limits=None):
    report = json.loads((result / 'character-budget.json').read_text())
    recipes = report['triangles']
    records = {}
    suffixes = ('', '_lod1', '_lod2')
    actor_meshes = {name + suffix for name in recipes for suffix in suffixes}
    for directory in (base, result):
        pak = read_mesh_pak(directory / 'meshes.pak')
        # Hash non-character payloads so the large original arrays can be released.
        actors, world, used, world_layers = {}, {}, set(), set()
        for r in pak['meshes']:
            v, i, n = r['verts'], r['idx'], r['name']
            if n in actor_meshes:
                assert len(i) % 3 == 0 and i.max() < len(v), n
                assert np.isfinite(v['p']).all() and np.isfinite(v['uv']).all(), n
                used.update(pak['names'][s] for s in np.unique(v['layer']))
                actors[n] = (len(i) // 3, v.nbytes + i.nbytes)
            else:
                world_layers.update(pak['names'][s] for s in np.unique(v['layer']))
                h = hashlib.sha256(v)
                for arr in (i, r['lo'], r['hi']):
                    h.update(arr)
                world[n] = h.digest()
        tex = read_texture_header(directory / 'textures.pak')
        blobs = {}
        with (directory / 'textures.pak').open('rb') as f:
            for e in tex['entries']:
                f.seek(e['ao']); h = hashlib.sha256(f.read(e['al']))
                f.seek(e['no']); h.update(f.read(e['nl']))
                blobs[e['name']] = (h.digest(), e['flags'])
        assert used <= blobs.keys(), used - blobs.keys()
        records[directory] = actors, world, used, blobs, pak['names'], world_layers
        del pak
    a, b = records[base], records[result]
    assert a[1] == b[1] and b[4][:len(a[4])] == a[4], 'non-character mesh or original layer index changed'
    assert list(b[3])[:len(a[3])]==list(a[3]), 'original texture-array slot changed'
    old_rig, new_rig = (json.loads((p / 'rig.json').read_text()) for p in (base, result))
    assert old_rig.keys() == new_rig.keys(), 'rig manifest names changed'
    assert all(old_rig[k] == new_rig[k] for k in old_rig.keys() - actor_meshes), 'unrelated rig changed'
    untouched_layers = (a[3].keys() - b[2]) | a[5]  # includes textures shared with props/viewmodels
    assert all(a[3][k] == b[3][k] for k in untouched_layers), 'unrelated texture changed'
    for n, expected in recipes.items():
        levels = [n, n + '_lod1', n + '_lod2']
        counts = [b[0][k][0] for k in levels]
        assert counts == expected and all(t <= cap for t, cap in zip(counts, CHARACTER_TRIS)), (n, counts)
    for p, size in report['pack_bytes'].items():
        assert (result / p).stat().st_size == size
        limit = (base / p).stat().st_size if limits is None else limits[p]
        if size > limit:
            raise ValueError(f'{p}: {size:,} bytes exceeds the {limit:,}-byte budget')
    print(f'{len(recipes)} characters; {len(b[1])} unrelated meshes unchanged. '
          f'Largest character VBO + IBO: {max(size for _, size in b[0].values()):,} bytes.')
    print('All actor VBO + IBO bytes (all three LODs):',
          sum(size for _, size in a[0].values()), '->', sum(size for _, size in b[0].values()))
    print('New texture layers:', sorted(b[3].keys() - a[3].keys()))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path)
    parser.add_argument('result', type=Path)
    parser.add_argument('--budget-from', type=Path, help='existing report containing the original baseline_bytes ceiling')
    args = parser.parse_args()
    limits = json.loads(args.budget_from.read_text())['baseline_bytes'] if args.budget_from else None
    check(args.base, args.result, limits)

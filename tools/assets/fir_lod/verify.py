#!/usr/bin/env python3
"""Read-only checks on the shipping bytes, using the repo's independent ASHM/ASHT readers."""
from collections import Counter
import hashlib
from itertools import pairwise
from pathlib import Path
import sys

sys.dont_write_bytecode = True
import build
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from merge_pak import read_mesh_pak, read_texture_header
import numpy as np


def check(ok, message):
    if not ok:
        raise ValueError(message)


def cross_products(mesh):
    a, b, c = mesh['verts']['p'][mesh['idx'].reshape(-1, 3)].astype(float).transpose(1, 0, 2)
    return np.cross(b-a, c-a)


def skirt(faces, positions, uv, start, crown):
    """After welding the seam and tip by position, only the two rims may be open
    (only the hem on the crown). The *entire* near hem must still be the boundary."""
    used = np.unique(faces)
    check(len(used) and np.all((start <= used) & (used < start + 44)), 'missing or joined tier')
    # The original four 11-vertex rings run from the top of this tier to its hem.
    welded = np.unique(positions[start:start+44], axis=0, return_inverse=True)[1].reshape(-1)
    def edge(a, b):
        return tuple(sorted((welded[a-start], welded[b-start])))
    edges = Counter()
    for a, b, c in faces:
        edges.update((edge(a, b), edge(b, c), edge(c, a)))
    boundary = {edge(i, i+1) for i in range(start+33, start+43)}
    root = used[used < start+11]
    check(len(root) >= 5, 'missing inner ring or crown fan')
    if not crown:
        boundary.update(edge(a, b) for a, b in pairwise(root))
    check(max(edges.values()) == 2 and {e for e, n in edges.items() if n == 1} == boundary,
          'open seam, missing hem, hole or non-manifold skirt')
    # U runs over several repeats; a triangle must not shortcut across the wrap.
    repeat = uv[start+10, 0] - uv[start, 0]
    check(np.all(np.ptp(uv[faces, 0], axis=1) <= repeat * 0.20001), 'crossed skirt UV seam')


def verify_pair(near, mid, far, source_layers, layers):
    v, s, f = (m['verts'] for m in (mid, near, far))
    tri = mid['idx'].reshape(-1, 3)
    check(len(near['idx']) == 3*712 and len(far['idx']) == 3*90 and 260 <= len(tri) <= 430,
          'unexpected LOD budget')
    check(np.array_equal(np.unique(tri), np.arange(len(v))), 'unused vertex or invalid index')
    check(np.isfinite(v['p']).all() and np.isfinite(v['uv']).all(), 'non-finite vertex')
    for key, reduce in [('lo', np.min), ('hi', np.max)]:
        check(np.array_equal(mid[key], reduce(v['p'], axis=0)) and np.array_equal(mid[key], near[key]),
              'incorrect bounds or changed silhouette extents')
    layer = v['layer'][tri]
    check(np.all(layer < len(layers)) and np.all(layer == layer[:, :1]), 'invalid or mixed layer')
    bark = layer[:, 0] == layers.index('bark_pine')
    xyz = cross_products(mid)
    area = np.linalg.norm(xyz, axis=1) / 2
    check(np.all(area > 1e-8), 'zero or tiny triangle')
    # The near has outward bark and oppositely wound two-sided needle strips.
    normals = v['n'][tri][:, :, :3].mean(axis=1)
    check(np.all(np.sum(xyz * normals, axis=1) * np.where(bark, 1, -1) > 0), 'reversed face')
    uva, uvb, uvc = v['uv'][tri].transpose(1, 0, 2)
    u, w = uvb-uva, uvc-uva
    check(np.all(abs(u[:, 0]*w[:, 1] - u[:, 1]*w[:, 0]) > 1e-8), 'collapsed UVs')

    # Map the shipped payload back to this particular near mesh, including all
    # packed shading/wind bytes. Only the two pack-local layer IDs may differ.
    original = {p.tobytes(): i for i, p in enumerate(s)}
    remapped = v.copy()
    remapped['layer'] = np.array([source_layers.index(n) for n in layers])[v['layer']]
    source_index = np.array([original[p.tobytes()] for p in remapped])
    faces = source_index[tri]
    check(len(np.unique(np.sort(faces, axis=1), axis=0)) == len(tri), 'duplicate face')
    src_faces = near['idx'].reshape(-1, 3)
    for tier in range(8):
        start = 56 + 74*tier  # 56 trunk verts, then one skirt and its cards per tier
        shell = faces[(faces[:, 0] >= start) & (faces[:, 0] < start+44)]
        skirt(shell, s['p'], s['uv'], start, tier == 7)
        def cards(t):
            return t[(t[:, 0] >= start+44) & (t[:, 0] < start+74)]
        check(np.array_equal(cards(faces), cards(src_faces)), 'bough chart, geometry or winding changed')

    def tip(mesh):
        p = mesh['verts']['p']
        return p[p[:, 1].argmax()]
    check(np.array_equal(tip(near), tip(mid)) and np.array_equal(tip(near), tip(far)),
          'near/mid/far crown tips disagree')
    needle = source_layers.index('anime_pine_clump')
    low = [p['p'][p['layer'] == needle, 1].min() for p in (s, f)]
    collapsed = [np.count_nonzero(np.all(cross_products(m) == 0, axis=1)) for m in (near, far)]
    print(f"{mid['name']}: 712 -> {len(tri)} -> 90 tris; {bark.sum()} bark, {(~bark).sum()} cutout; "
          f"min area {area.min():.5f} m²; tip y {tip(mid)[1]:g}; "
          f"near/far foliage y min {low[0]:.3f}/{low[1]:.3f}, zero-area tris {collapsed[0]}/{collapsed[1]}")


def main():
    base = read_mesh_pak(build.SOURCE)
    pak = read_mesh_pak(build.OUTPUT)
    layers = pak['names']
    check(layers == ['bark_pine', 'anime_pine_clump'], 'unexpected layer table')
    textures = read_texture_header(build.ASSETS / 'textures.pak')['entries']
    flags = {e['name']: e['flags'] & 1 for e in textures}
    check([flags[n] for n in layers] == [0, 1], 'wrong opaque/cutout flags')
    check([m['name'] for m in pak['meshes']] == ['fir_mid_0', 'fir_mid_1'], 'wrong mesh entries')
    sources = {m['name']: m for m in base['meshes']}
    for i, mid in enumerate(pak['meshes']):
        verify_pair(sources[f'fir_{i}'], mid, sources[f'fir_far_{i}'], base['names'], layers)
    data = build.OUTPUT.read_bytes()
    check(build.generate() == data, 'pack differs from deterministic rebuild')
    print(f'Byte-identical rebuild: {len(data)} bytes; SHA-256 {hashlib.sha256(data).hexdigest()}')


if __name__ == '__main__':
    main()

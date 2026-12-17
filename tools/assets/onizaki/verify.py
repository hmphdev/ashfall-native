"""Check fit data with Python + NumPy only (no bpy, no render)."""
import hashlib
import json
import sys
from pathlib import Path

import numpy as np


def verify(folder):
    m = json.loads((folder/'base.json').read_text())
    for name, digest in m['provenance']['atlas_sha256'].items():
        assert hashlib.sha256((folder/name).read_bytes()).hexdigest() == digest
    with np.load(folder/'base.npz', allow_pickle=False) as data:
        a = {k: data[k] for k in data.files}
    for x in a.values():
        if np.issubdtype(x.dtype, np.number):
            assert np.isfinite(x).all()
    p, n, u, i, mat = (a[k] for k in ('p', 'n', 'uv', 'i', 'material'))
    T, V = len(i), len(p)
    assert i.shape == (T, 3) and n.shape == p.shape == (V, 3) and u.shape == (V, 2)
    assert p.dtype == n.dtype == u.dtype == np.float32 and i.dtype == np.int32
    assert i.min() == 0 and i.max() == V-1 and len(np.unique(i)) == V
    assert mat.shape == (T,) and np.all(mat[1:] >= mat[:-1])
    assert list(a['material_name']) == ['Head Skin', 'Body Skin'] and set(mat) == {0, 1}
    assert list(a['material_texture']) == ['Character_Face.png', 'Character_Body.png']
    assert list(np.bincount(mat)) == m['triangle_counts'] and min(m['triangle_counts']) > 0
    assert np.array_equal(np.unique(a['source_polygon']), np.arange(m['polygons']))
    src = a['source_vertex']
    assert src.shape == (V,) and a['source_loop'].shape == (T, 3)
    loose = a['loose_vertex']
    used = np.unique(src)
    assert len(used) < V and len(np.intersect1d(used, loose)) == 0
    assert np.array_equal(np.union1d(used, loose), np.arange(m['source_vertices']))
    assert a['loose_p'].shape == (len(loose), 3) and len(loose) == m['vertices_without_faces']
    assert a['loose_shape_delta'].shape == (28, len(loose), 3)
    assert a['loose_group_weight'].shape == a['loose_group_member'].shape == (len(loose), 12)
    assert a['source_edge'].shape == (m['source_edges'], 2)
    assert np.all((a['source_edge'] >= 0) & (a['source_edge'] < m['source_vertices']))
    assert np.unique(np.column_stack((src, u)), axis=0).shape[0] > len(used)
    np.testing.assert_allclose(np.linalg.norm(n, axis=1), 1, atol=1e-5)
    lo, hi = p.min(0), p.max(0)
    np.testing.assert_allclose([lo[0]+hi[0], lo[1], lo[2]+hi[2]], 0, atol=1e-6)
    assert 1.9 < hi[1] < 2.0 and hi[1] > hi[0]-lo[0] > hi[2]-lo[2]
    assert np.linalg.det(a['world_to_fit'][:3,:3]) > 0
    assert a['group_weight'].shape == a['group_member'].shape == (V, 12)
    assert np.all((a['group_weight'] >= 0) & (a['group_weight'] <= 1))
    assert not np.any(a['group_weight'][~a['group_member']])
    face = a['group_weight'][:, list(a['group_name']).index('Face')] > 0
    scalp = a['group_weight'][:, list(a['group_name']).index('Scalp')] > 0
    feet = a['group_weight'][:, list(a['group_name']).index('Feet')] > 0
    # Use unique source points, not seam-split statistics, to verify height/heading.
    def centre(mask):
        return np.unique(p[mask], axis=0).mean(axis=0)
    assert centre(face)[1] > centre(feet)[1] + 1 and centre(face)[2] > centre(scalp)[2]
    D = a['shape_delta']
    assert D.shape == (len(a['shape_name']), V, 3) and len(D) == 28
    assert np.all(np.max(np.abs(D), axis=(1, 2)) > 1e-5)
    assert not np.any(a['shape_value']) and 'Basis' not in a['shape_name']
    # All split copies retain bit-identical positions, weights and morph deltas.
    _, first, inverse = np.unique(src, return_index=True, return_inverse=True)
    for x in (p, a['group_weight'], a['group_member'], *D):
        assert np.array_equal(x, x[first][inverse])
    cross = np.cross(p[i[:,1]]-p[i[:,0]], p[i[:,2]]-p[i[:,0]])
    winding = (cross*n[i].mean(axis=1)).sum(axis=1)
    usable = np.linalg.norm(cross, axis=1) > 1e-10
    assert np.mean(winding[usable] > 0) > .99, 'Orientation inconsistent with original normals'
    print(f'{V} split vertices ({len(first)} surface source, {len(loose)} loose), {T} triangles; per material: {np.bincount(mat)}')
    print('Bounds:', lo, hi, 'face +z relative to scalp:', centre(face)[2]-centre(scalp)[2])


if __name__ == '__main__':
    verify(Path(sys.argv[1]))

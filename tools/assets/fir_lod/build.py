#!/usr/bin/env python3
"""Reduce Ashfall's packed fir strips. Python standard library; no authoring tools."""
from itertools import pairwise
from pathlib import Path
import struct

ASSETS = Path(__file__).resolve().parents[3] / 'app/src/main/assets'
SOURCE = ASSETS / 'meshes.pak'
OUTPUT = ASSETS / 'fir_lod.pak'
LAYERS = ('bark_pine', 'anime_pine_clump')
POS = struct.Struct('<3f')
TRI = struct.Struct('<3I')
HEADER = struct.Struct('<4sIII')
RECORD = struct.Struct('<II6f')
STRIDE, LAYER = 32, 28


def require(ok, message):
    if not ok:
        raise ValueError(message)


def string(s):
    data = s.encode('utf-8')
    return bytes([len(data)]) + data


def read_firs(path):
    """Read only the four source records; unrelated vertex/index buffers stay on disk."""
    wanted = {'fir_0', 'fir_1', 'fir_far_0', 'fir_far_1'}
    meshes = {}
    with path.open('rb') as f:
        def read(n):
            data = f.read(n)
            require(len(data) == n, f'{path}: truncated record')
            return data

        def name():
            return read(read(1)[0]).decode('utf-8')

        magic, version, count, nl = HEADER.unpack(read(HEADER.size))
        require((magic, version) == (b'ASHM', 1), 'not an ASHM v1 pack')
        layers = [name() for _ in range(nl)]
        layer_ids = tuple(layers.index(layer) for layer in LAYERS)
        for _ in range(count):
            key = name()
            nv, ni, *_ = RECORD.unpack(read(RECORD.size))
            if key not in wanted:
                f.seek(nv * STRIDE + ni * 4, 1)
                continue
            require(key not in meshes and ni % 3 == 0, f'{key}: bad mesh record')
            verts = [read(STRIDE) for _ in range(nv)]
            tris = list(TRI.iter_unpack(read(ni * 4)))
            require(all(i < nv for t in tris for i in t), f'{key}: invalid source index')
            meshes[key] = verts, tris
        require(f.tell() == path.stat().st_size, f'{path}: bad pack length')
    require(meshes.keys() == wanted, 'incomplete source fir family')
    return layer_ids, meshes


def bridge(upper, lower):
    """Stitch nested spokes, never across the UV wrap. Preserve source strip winding."""
    for left, right in pairwise(sorted(upper)):
        spokes = [k for k in sorted(lower) if left <= k <= right]
        # Split at the extra spoke if present. Equal grids use the source diagonal.
        pivot = (len(spokes) - 1) // 2
        yield upper[left], lower[spokes[pivot]], upper[right]
        for j, (a, b) in enumerate(pairwise(spokes)):
            yield upper[left if j < pivot else right], lower[a], lower[b]


def medium(verts, source_tris, layer_ids):
    vi = ti = 0
    tris = []

    def grid(rows, cols, material):
        """Consume one verified authored strip; reject a changed layout rather than guessing."""
        nonlocal vi, ti
        span = rows * cols
        require(len(verts[vi:vi+span]) == span and
                all(v[LAYER] == layer_ids[material] for v in verts[vi:vi+span]),
                f'unexpected vertices/layer at vertex {vi}')
        rings = [dict(enumerate(range(vi + r*cols, vi + (r+1)*cols))) for r in range(rows)]
        faces = [t for a, b in pairwise(rings) for t in bridge(a, b)]
        require(faces == source_tris[ti:ti+len(faces)], f'unexpected strip at triangle {ti}')
        vi += span
        ti += len(faces)
        return rings, faces

    # Root flare, ground ring, end of the visibly shaded lower trunk, trunk tip.
    trunk, _ = grid(8, 7, 0)
    for a, b in pairwise([trunk[i] for i in (0, 1, 3, 7)]):
        tris.extend(bridge(a, b))

    for tier in range(8):
        (root, _, shoulder, hem), _ = grid(4, 11, 1)
        # Keep the complete hem. On the shoulder keep a pentagon plus the odd
        # spokes that deviate most from their neighbours' chord midpoints.
        def bend(k):
            a, b, c = (POS.unpack_from(verts[shoulder[i]]) for i in (k-1, k, k+1))
            return sum((2*y-x-z)**2 for x, y, z in zip(a, b, c))

        even = range(0, 11, 2)  # 10 is a distinct seam vertex, not a wrap to 0
        detail = sorted(range(1, 10, 2), key=lambda k: (-bend(k), k))
        keep = [*even, *detail[:3 if tier < 4 else 2]]
        shoulder = {k: shoulder[k] for k in keep}
        if tier == 7:
            # Source tip ring has zero radius. One real face per sector; use
            # its own tip UV/normal, not a welded apex or a ring with a hole.
            require(len({verts[i][:12] for i in root.values()}) == 1, 'unexpected crown tip')
            for a, b in pairwise(sorted(shoulder)):
                tris.append((root[b], shoulder[a], shoulder[b]))
        else:
            tris.extend(bridge({k: root[k] for k in even}, shoulder))
        tris.extend(bridge(shoulder, hem))

        # These narrow, twisted strips carry the other part of the cutout atlas.
        # Keep their centre bends as well as the silhouette at their ends.
        for _ in range(2 if tier == 7 else 5):
            _, faces = grid(3, 2, 1)
            tris.extend(faces)
    require((vi, ti) == (len(verts), len(source_tris)), 'unexpected trailing fir geometry')

    used = sorted({i for t in tris for i in t})
    local = {old: new for new, old in enumerate(used)}
    def remap(v):
        return v[:LAYER] + bytes([layer_ids.index(v[LAYER])]) + v[LAYER+1:]
    return [remap(verts[i]) for i in used], [tuple(local[i] for i in t) for t in tris]


def generate(path=SOURCE):
    layer_ids, sources = read_firs(path)
    out = bytearray(HEADER.pack(b'ASHM', 1, 2, len(LAYERS)))
    for layer in LAYERS:
        out.extend(string(layer))
    for variant in (0, 1):
        near = sources[f'fir_{variant}']
        far = sources[f'fir_far_{variant}']
        verts, tris = medium(*near, layer_ids)
        require(len(far[1]) < len(tris) < len(near[1]) and 260 <= len(tris) <= 430,
                'outside medium triangle budget')
        axes = list(zip(*(POS.unpack_from(v) for v in verts)))
        out.extend(string(f'fir_mid_{variant}'))
        out.extend(RECORD.pack(len(verts), 3 * len(tris), *map(min, axes), *map(max, axes)))
        out.extend(b''.join(verts))
        out.extend(b''.join(TRI.pack(*t) for t in tris))
    return bytes(out)


if __name__ == '__main__':
    data = generate()
    OUTPUT.write_bytes(data)
    print(f'{OUTPUT}: {len(data)} bytes')

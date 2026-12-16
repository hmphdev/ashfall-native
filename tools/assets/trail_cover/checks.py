"""Check the emitted formats, not just generator settings. No preview images."""
import numpy as np

import common
import merge_pak
from impostors import MATERIAL, SIZE, TILE, GUTTER, decode_albedo, views


def require(ok, message):
    if not ok:
        raise ValueError(message)


def checks_for_blades(mesh):
    phases = {}
    for v, idx in mesh.parts:
        p, wind = v['p'], v['wind']
        phase = v['uv'][0,1]
        roots = p[:,1] <= 0.
        require(roots.any() and (p[roots,1] >= -.004).all() and (wind[roots] == 0).all(),
                f'{mesh.name}: floating or unpinned shoot')
        require((wind[~roots] > 0).all() and wind.max() >= 22, f'{mesh.name}: no flex above roots')
        require((v['uv'][:,0] == 0.).all() and (v['uv'][:,1] == phase).all() and
                -2 < phase < -1 and phase not in phases, f'{mesh.name}: wind phase is not per shoot')
        require(v['c'][~roots,:3].mean() > v['c'][roots,:3].mean()+16., f'{mesh.name}: root pigment')
        require((v['n'][:,1] >= 117).all(), f'{mesh.name}: missing soft sky normals')
        phases[phase] = p[roots].mean(axis=0), p[np.argmax(wind)]
    return phases


def check_mesh_pack(path, full, mid, cards, sources):
    ref = [*full, *mid, *cards]
    packed = merge_pak.read_mesh_pak(path)
    require(packed['names'] == ['flat', MATERIAL] and len(packed['meshes']) == 12, 'bad mesh directory')
    for j, (m, model) in enumerate(zip(packed['meshes'], ref, strict=True)):
        name, v, idx = m['name'], m['verts'], m['idx']
        require(name == model.name and np.isfinite(v['p']).all() and np.isfinite(v['uv']).all(), name)
        require(np.array_equal(np.unique(idx), np.arange(len(v))) and len(idx)%3 == 0, f'{name}: bad indices')
        p, tri = v['p'], v['p'][idx.reshape(-1,3)]
        require(np.all(np.linalg.norm(np.cross(tri[:,1]-tri[:,0], tri[:,2]-tri[:,0]), axis=1) > 1.e-8),
                f'{name}: degenerate triangle')
        require((v['n'][:,3] == 0).all() and (v['c'][:,3] == 0).all() and
                (v['emis'] == 0).all() and (v['rough'] == 255).all(), f'{name}: material/flag bytes')
        require(np.array_equal(m['lo'], p.min(0)) and np.array_equal(m['hi'], p.max(0)), f'{name}: bounds')
        dx, dy, dz = np.ptp(p, axis=0)
        if j < 6:
            limit = 60 if j < 3 else 24
            require(len(idx)//3 <= limit and (v['layer'] == 0).all(), f'{name}: blade budget or layer')
            require(.30 <= min(dx,dz) <= max(dx,dz) <= .45 and .13 <= dy <= .29, f'{name}: wrong size')
        else:
            src = sources[j-6][0]['p']
            require((len(v), len(idx)) == (8, 12) and (v['layer'] == 1).all(), f'{name}: not a pair of quads')
            require(np.array_equal(src.min(0), p.min(0)) and np.array_equal(src.max(0), p.max(0)),
                    f'{name}: changed bounds from source')
            for n, view in enumerate(views(src, j-6)):
                uv = v['uv'][4*n:4*n+4]*SIZE-(view.tile_x*TILE, view.tile_y*TILE)
                require(np.allclose(uv, [(GUTTER,TILE-GUTTER), (TILE-GUTTER,TILE-GUTTER),
                                         (TILE-GUTTER,GUTTER), (GUTTER,GUTTER)]) and
                        (p[4*n:4*n+4,2-view.axis] == 0.).all(), f'{name}: wrong card plane, slot or UV order')
        print(f'{name:20s} {len(idx)//3:2d} tris {len(v):2d} verts   X/Y/Z {dx:.3f}/{dy:.3f}/{dz:.3f} m')
    for a,b in zip(full, mid):
        near, reduced = checks_for_blades(a), checks_for_blades(b)
        for phase, (root, tip) in reduced.items():
            require(phase in near and np.allclose(root, near[phase][0], atol=1.e-5) and
                    np.allclose(tip, near[phase][1]), f'{b.name}: rerolled a mid blade')


def check_texture_pack(path, atlas):
    header = merge_pak.read_texture_header(path)
    entry, = header['entries']
    lengths = [max(1, (SIZE >> level)//4)**2*16 for level in range(10)]
    require((header['size'], header['levels'], entry['name'], entry['flags'], entry['reserved']) ==
            (SIZE, 10, MATERIAL, common.Layer.CUTOUT, 1), 'bad texture directory')
    require(entry['al'] == entry['nl'] == sum(lengths) and entry['ao']+entry['al'] == entry['no'] and
            entry['no']+entry['nl'] == path.stat().st_size, 'bad mip extents')
    with path.open('rb') as f:
        f.seek(entry['ao'])
        for level, length in enumerate(lengths):
            payload = f.read(length)
            if level > 3:
                continue  # all mip extents checked above; no multi-tile block comparisons here
            dim = TILE >> level
            pix = decode_albedo(payload, SIZE >> level)
            for (x,y), source in atlas.tiles.items():
                got = pix[y*dim:(y+1)*dim, x*dim:(x+1)*dim]
                mask = got[..., 3] >= 128
                a = source[..., 3]
                expected = a >= .5
                require(mask.any() and abs(mask.mean()-expected.mean()) < .065,
                        f'atlas slot {x},{y} mip {level}: lost silhouette coverage')
                if level == 0:
                    require(not any(mask.take(j, axis=ax).any() for j in (0, -1) for ax in (0, 1)),
                            'non-transparent atlas gutter')
                    overlap = (expected & mask).sum()/(expected | mask).sum()
                    require(overlap > .86, f'atlas slot {x},{y}: base silhouette mismatch')
                    # Protect against BGRA swaps or dark/black fringe through export.
                    solid = a >= .75
                    ref = common.linear_to_srgb(source[solid,:3]/a[solid,None])*255
                    err = abs(got[solid,:3]-ref).mean()
                    require(err < 16., f'atlas slot {x},{y}: base albedo mismatch ({err:.1f})')
    print('Checked both shader paths, 12 tile silhouettes/pigments and 10 mip extents.')

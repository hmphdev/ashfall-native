"""Read back a compact forest_grass.pak. No Blender, repo imports or pip packages."""
import argparse
from math import isfinite
from pathlib import Path
import struct


# The close mesh only draws in the small player ring. The field must not use it.
LIMITS = {f'grass_forest_{low}{lod}{i}': (17 if lod else 68)
          for low in ('', 'low_') for lod in ('', 'far_') for i in range(5)}


def require(condition, why):
    if not condition:
        raise ValueError(why)


def read(f, fmt):
    size = struct.calcsize(fmt)
    b = f.read(size)
    require(len(b) == size, f'unexpected EOF at byte {f.tell()}')
    return struct.unpack(fmt, b)


def string(f):
    n, = read(f, '<B')
    return read(f, f'<{n}s')[0].decode('ascii')


def check_mesh(name, vs, idx, bounds):
    def check(ok, why):
        require(ok, f'{name}: {why}')

    coords = [v[:3] for v in vs]
    axes = list(zip(*coords))
    check(all(isfinite(t) for axis in axes for t in axis), 'nonfinite position')
    check(tuple(map(min, axes)) + tuple(map(max, axes)) == bounds, 'stale bounds')
    check(-.015 <= bounds[1] <= 0, 'not rooted at the origin plane')
    low = '_low_' in name
    check((.10 if low else .18) <= bounds[4] <= (.245 if low else .485), 'height outside forest range')
    check(max(abs(t) for axis in (axes[0], axes[2]) for t in axis) < .47, 'field-sheet offset in mesh?')
    check(set(idx) == set(range(len(vs))), 'out-of-range indices or unused vertices')
    for v in vs:
        nx, ny, nz, nw = v[3:7]
        check(ny >= 118 and 124**2 < nx*nx + ny*ny + nz*nz < 130**2, 'not a unit sky normal')
        # .a is reserved for culling, not transparency. Only FIXED_BLADE's
        # chunk/ring code sets it (and ring UV.x and outline flag) at placement.
        check((nw, v[10], v[11], *v[13:16]) == (0, 0, 0., 0, 255, 0), 'not a matte flat blade')
        check(-2. <= v[12] <= -1., 'missing ribbon wind phase')

    # Check individual disconnected shoots, not just the box around the tuft:
    # one grounded triangle cannot mask a second, floating leaf.
    links = [set() for _ in vs]
    for a, b, c in zip(idx[::3], idx[1::3], idx[2::3]):
        p, q, r = (coords[i] for i in (a, b, c))
        x, y, z = (n-m for m, n in zip(p, q))
        u, v, w = (n-m for m, n in zip(p, r))
        check((y*w-z*v)**2 + (z*u-x*w)**2 + (x*v-y*u)**2 > 1.e-18, 'degenerate triangle')
        links[a].update((b, c))
        links[b].update((a, c))
        links[c].update((a, b))
    unseen = set(range(len(vs)))
    signatures = {}
    far = '_far_' in name
    while unseen:
        component, stack = set(), [next(iter(unseen))]
        while stack:
            i = stack.pop()
            if i in component:
                continue
            component.add(i)
            stack.extend(links[i] - component)
        unseen -= component
        plant = [vs[i] for i in component]
        roots = [v for v in plant if v[1] <= .001]
        check(len(roots)==2 and all(v[-1] == 0 for v in roots), 'floating or unpinned shoot')
        # Each cross section is a pair at identical flex; the tip is a single vertex.
        levels = {}
        for v in plant: levels.setdefault(v[-1], []).append(v)
        check(len(levels)>=3 and all(len(pair)==2 for w,pair in levels.items() if w!=max(levels)), 'spike, not ribbon')
        check(len(levels[max(levels)])==1, 'blunt or forked tip')
        check(all(sum((a-b)**2 for a,b in zip(pair[0][:3],pair[1][:3])) <= .020**2
                  for pair in levels.values() if len(pair)==2), 'paddle-width cross section')
        phases={v[12] for v in plant}
        check(len(phases)==1 and next(iter(phases)) not in signatures, 'unstable/shared wind phase')
        tip = max(plant, key=lambda v: v[-1])
        check(tip[-1] >= 25 and tip[1] > .035, 'missing flexible raised tip')
        signatures[tip[12]]=tuple(sum(v[i] for v in roots)*.5 for i in range(3))+tip[:3]
        check(sum(tip[7:10]) > max(sum(v[7:10]) for v in roots) + 45, 'missing root-to-tip colour ramp')
    check(len(signatures)==5 if far else 14<=len(signatures)<=16, 'lost clump silhouette')
    return (len(idx)//3, len(vs), bounds[4], signatures)


def verify(path):
    seen, shapes = {}, set()
    with path.open('rb') as f:
        require(read(f, '<4sIII') == (b'ASHM', 1, len(LIMITS), 1), 'expected ASHM v1, 20 meshes and one layer')
        require(string(f) == 'flat', 'requires the existing opaque flat layer')
        for _ in LIMITS:
            name = string(f)
            require(name in LIMITS and name not in seen, f'unexpected or repeated mesh: {name}')
            nv, ni, *bounds = read(f, '<II6f')
            require(0 < ni <= 3*LIMITS[name] and ni % 3 == 0, f'{name}: triangle budget {LIMITS[name]} (ni={ni})')
            require(0 < nv <= ni, f'{name}: invalid vertex count {nv}')
            vs = [read(f, '<3f4b4B2f4B') for _ in range(nv)]
            idx = read(f, f'<{ni}I')
            seen[name] = check_mesh(name, vs, idx, tuple(bounds))
            shape = tuple(v[:3] for v in vs), idx
            require(shape not in shapes, f'{name}: duplicate geometry')
            shapes.add(shape)
        require(not f.read(1), 'trailing bytes')
    for name, (nt, nv, height, signatures) in seen.items():
        if '_far_' in name:
            full = seen[name.replace('_far_', '_')]
            require(nt < full[0] and nv < full[1], f'{name}: LOD did not reduce triangles and vertices')
            require(.65 <= height/full[2] <= 1.15, f'{name}: LOD lost the crown height')
            for phase, pose in signatures.items():
                require(phase in full[3] and max(abs(a-b) for a,b in zip(pose,full[3][phase]))<1.e-5,
                        f'{name}: LOD rerolled the blade root, tip or wind phase')
        print(f'{name:27} {nt:2}/{LIMITS[name]:2} tris   {nv:2} verts   top {height:.3f} m')
    print(f'Checked {len(seen)} forest meshes; {path.stat().st_size:,} bytes.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pak', type=Path)
    verify(parser.parse_args().pak)

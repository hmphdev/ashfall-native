"""Periodic orthographic relief bake. Uses Blender's actual loop triangles, including
nonuniform instance transforms. Works in strips: never holds a full SSAA G-buffer.
"""
import math

import numpy as np

from earth import AA, METRES, SIZE, ease, linear, srgb

N = AA * SIZE
STEP = METRES / N
HALO = 8  # max stencil radius, in supersamples


class Relief:
    def __init__(self, objects):
        # A face ID is an index into the reflectance table. 0 belongs to the soil.
        triangles, ids = [], []
        data = dict(rgb=[(0,0,0)], family=[-1], weather=[0], axis=[(1,0)], origin=[(0,0)], rough=[0])
        cache = {}
        for obj in objects:
            mesh = obj.data
            if mesh.name not in cache:
                mesh.calc_loop_triangles()
                cache[mesh.name] = (np.array([v.co[:] for v in mesh.vertices]),
                                    np.array([t.vertices[:] for t in mesh.loop_triangles]),
                                    np.array([t.polygon_index for t in mesh.loop_triangles]))
            verts, indices, poly = cache[mesh.name]
            m = np.asarray(obj.matrix_world, dtype='f8')
            world = verts @ m[:3,:3].T + m[:3,3]
            tri = world[indices]
            normal = np.cross(tri[:,1]-tri[:,0], tri[:,2]-tri[:,0])
            keep = normal[:,2] > 1.e-13
            tri, normal, poly = tri[keep], normal[keep], poly[keep]
            if not len(tri):
                continue
            normal /= np.linalg.norm(normal, axis=1)[:, None]
            kind, w = mesh['family'], float(obj['weathering'])
            mat = mesh.materials[0]
            base = srgb(np.asarray(mat.diffuse_color[:3]))
            axis = m[:2,0] / np.linalg.norm(m[:2,0])
            # Fracture faces reveal darker fresh stone; approach the dustier crown
            # gradually. A small plane-to-plane mineral change is shared by both
            # triangles of a coplanar cut. No painted outlines or long cast shadow.
            mottling = .5 * np.sin(poly * 28.37 + w * 5.2)
            value = (.028*w + .027*mottling - .100*(1-normal[:,2])
                     + .027*(normal[:,1]*.82 - normal[:,0]*.57))
            if kind == 2:
                value = .034*w + .044*(normal[:,2]-.7) + .015*normal[:,1]
            start = len(data['family'])
            ids.extend(range(start, start+len(tri)))
            tri[:, :, :2] = tri[:, :, :2] / STEP - .5  # integer lattice = sample centres
            triangles.extend(tri)
            data['rgb'].extend(base + value[:,None])
            data['family'].extend([kind]*len(tri))
            data['weather'].extend([w]*len(tri))
            data['axis'].extend([axis]*len(tri))
            data['origin'].extend([m[:2,3]]*len(tri))
            data['rough'].extend(mat.roughness + .032*w + .044*(1-normal[:,2]))
        self.data = {k: np.asarray(v, dtype='i4' if k == 'family' else 'f4') for k,v in data.items()}
        tri = np.array(triangles, dtype='f8')
        self.ids = np.array(ids, dtype='i4')
        self.lo = np.ceil(tri[:,:,:2].min(axis=1)).astype('i4')
        self.hi = np.floor(tri[:,:,:2].max(axis=1)).astype('i4')
        self.p = tri[:,0]
        self.e = tri[:,1] - self.p
        self.f = tri[:,2] - self.p
        self.inv = 1 / (self.e[:,0]*self.f[:,1] - self.e[:,1]*self.f[:,0])

    def project(self, y0, height):
        """Z-buffer against the earth surface; window may straddle *either* cut."""
        y1 = y0 + len(height) - 1
        tag = np.zeros(height.shape, dtype='i4')
        for period in range(y0//N-1, y1//N+2):
            dy = period*N
            rows = (self.hi[:,1] >= y0-dy) & (self.lo[:,1] <= y1-dy)
            for dx in (-N, 0, N):
                visible = rows & (self.hi[:,0] >= -dx) & (self.lo[:,0] < N-dx)
                for i in np.flatnonzero(visible):
                    left, bottom = self.lo[i]
                    right, top = self.hi[i]
                    l, r = max(-dx, left), min(N-1-dx, right)
                    b, t = max(y0-dy, bottom), min(y1-dy, top)
                    if l > r or b > t:
                        continue
                    # Work in the *source* triangle's coordinates even in a seam
                    # copy. Subpixel positions and mineral IDs don't change on wrap.
                    px, py, pz = self.p[i]
                    ex, ey, ez = self.e[i]
                    fx, fy, fz = self.f[i]
                    x = np.arange(l, r+1) - px
                    y = (np.arange(b, t+1) - py)[:,None]
                    a = (fy*x - fx*y) * self.inv[i]
                    c = (ex*y - ey*x) * self.inv[i]
                    z = pz + ez*a + fz*c
                    region = np.s_[b+dy-y0:t+dy-y0+1, l+dx:r+dx+1]
                    h = height[region]
                    win = (a >= -1.e-9) & (c >= -1.e-9) & (a+c <= 1+1.e-9) & (z > h)
                    np.copyto(h, z, where=win, casting='unsafe')
                    np.copyto(tag[region], self.ids[i], where=win)
        return tag

    def surface(self, earth, u, v, bed, h, tag, rgb, rough):
        y, x = np.nonzero(tag)
        if not len(y):
            return
        i = tag[y,x]
        data = self.data
        kind = data['family'][i]
        w = data['weather'][i]
        uv = np.stack((u[0,x], v[y,0]), axis=1)
        delta = ((uv - data['origin'][i]/METRES + .5) % 1 - .5) * METRES
        axis = data['axis'][i]
        along = np.sum(delta * axis, axis=1)
        cross = delta[:,1]*axis[:,0] - delta[:,0]*axis[:,1]
        # Object-anchored mineral fabric, not an image-space speckle overlay. A
        # granite has intergrown buff/dark grains; a shale may expose a narrow,
        # weathered cleavage lamina that really continues across fracture faces.
        grain = earth.noise(23, 269, 293, (along + .13*w)/METRES, cross/METRES)
        fine = earth.noise(24, 643, 617, along/METRES, (cross + .31*w)/METRES)
        lamina = 1 - ease(.0007, .0035, np.abs(cross - .13*along - .014*w + .0018*grain))
        slate = .013*grain + .011*fine + .046*lamina*ease(-.43,.36,w)
        quartz = ease(.12,.65,grain + .48*fine)
        granite = .048*quartz - .036*ease(.1,.71,-grain - .34*fine) + .015*fine
        sheath = (1-ease(.001,.010,along)) * (kind == 2)
        detail = np.where(kind == 0, slate, np.where(kind == 1, granite, .015*grain - .050*sheath))
        color = data['rgb'][i] + detail[:,None]
        color[:,0] += .010 * quartz * (kind == 1)
        # Fines caught at the earth/rock intersection lose their silver colour.
        proud = h[y,x] - bed[y,x]
        dust = np.where(kind == 2, .07, .10 + .46 * (1-ease(.0001,.0058,proud)))
        rgb[y,x] = color * (1-dust[:,None]) + rgb[y,x] * dust[:,None]
        mineral_r = data['rough'][i] + .023*grain - .052*quartz*(kind == 1)
        rough[y,x] = mineral_r * (1-dust) + rough[y,x]*dust


def box(a):
    return a.reshape((a.shape[0]//AA, AA, SIZE, AA) + a.shape[2:]).mean(axis=(1,3))


def strip(earth, relief, first, count, coverage=None):
    y0 = first*AA - HALO
    u = ((np.arange(N, dtype='f4') + .5)/N)[None,:]
    v = (((np.arange(y0, y0+count*AA+2*HALO) % N).astype('f4') + .5)/N)[:,None]
    bed, rgb, rough = earth.sample(u, v)
    h = bed.copy()
    tag = relief.project(y0, h)
    if coverage is not None:
        d = np.minimum(u[0], 1-u[0])
        for i, zone in enumerate((d >= .38, (d >= .12) & (d <= .31))):
            families = 1 + relief.data['family'][tag[HALO:-HALO, zone]]
            coverage[i] += np.bincount(families.ravel(), minlength=4)
    relief.surface(earth, u, v, bed, h, tag, rgb, rough)
    # Short, isotropic contact term for albedo-only reads. No sun direction,
    # bevel line or offset oval under every rock. Silence tiny soil gradients.
    shelter = np.zeros_like(h)
    for radius, strength in ((3,.057), (8,.041)):
        for axis in (0, 1):
            for direction in (-1, 1):
                rise = (np.roll(h, direction*radius, axis) - h) / (radius*STEP)
                shelter += .25 * strength * np.clip(rise-.10, 0, 1.3)
    rgb *= (1-shelter[:,:,None])
    # Unit normals of the visible envelope, not derivatives of albedo. Row
    # indices increase in +V, hence both differences have the same minus sign.
    dx = (np.roll(h, 1, axis=1) - np.roll(h, -1, axis=1)) / (2*STEP)
    dy = (np.roll(h, 1, axis=0) - np.roll(h, -1, axis=0)) / (2*STEP)
    n = np.stack((dx, dy, np.ones_like(h)), axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    core = slice(HALO,-HALO)
    n = box(n[core])
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    rgb = srgb(box(linear(np.clip(rgb[core], 0, 1))))
    return {'albedo': rgb, 'roughness': box(rough[core]), 'normal_xy': n[:,:,:2].copy()}


def bake(earth, objects):
    relief = Relief(objects)
    maps = {k: np.empty(shape, dtype='f4') for k, shape in
            [('albedo', (SIZE,SIZE,3)), ('roughness', (SIZE,SIZE)), ('normal_xy', (SIZE,SIZE,2))]}
    chunk = 32
    coverage = np.zeros((2,4), dtype='i8')
    for y in range(0, SIZE, chunk):
        for key, values in strip(earth, relief, y, chunk, coverage).items():
            maps[key][y:y+chunk] = values
    for zone, counts in zip(('centre', 'shoulders'), coverage):
        print(zone, '% visible soil / slate / granite / litter:', (100*counts/counts.sum()).round(2))
    if not np.all(coverage.sum(axis=0)):
        raise ValueError('A source material did not survive projection')
    # Reproject a window across the cut, not just a comparison of duplicate
    # endpoints (the first and last texels are adjacent, NOT the same texel).
    seam = strip(earth, relief, SIZE-4, 8)
    for key, a in maps.items():
        ref = np.concatenate((a[-4:], a[:4]))
        err = float(np.max(np.abs(seam[key]-ref)))
        edges = np.abs(a - np.roll(a, 1, axis=0)).reshape(SIZE,-1).mean(axis=1)
        typical = float(np.quantile(edges[1:], .99))
        print(f'{key}: V wrap rebake max {err:.2g}; seam/inside-p99 step {edges[0]:.4f}/{typical:.4f}')
        if not np.isfinite(a).all() or not math.isfinite(err) or err > 3.e-5:
            raise ValueError(f'{key}: non-finite data or inconsistent V wrap projection')
        if edges[0] > .002 + 1.65*typical:
            raise ValueError(f'{key}: anomalous discontinuity across V cut')
    return maps

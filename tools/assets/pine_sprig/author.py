"""Private CI, inside Blender. Model in atlas texels; keep actual meshes, not cards."""
import bisect
import math
from pathlib import Path
import random
import sys

import bpy
from mathutils import Vector
import numpy as np


PX = 256.0  # texels per Blender unit
ORIGIN = Vector((256, -256, 0))
UP = Vector((0, 0, 1))
SEED = 0xA5F411
CACHE = '.pine_sprig_geometry.npz'

# Swatches in display sRGB. Paired needle swatches are body / last third.
SWATCHES = [
    ('Fissured chestnut', '745039'), ('Sunward bark', '926449'),
    ('Yearling cinnamon', '9E7151'), ('Resin bud', '986844'),
    # In-game two-sided foliage has wrapped sun + transmission. Preserve a dark
    # interior and reserve the lighter greens for the last third of each needle.
    ('Old interior', '18372F'), ('Old wax', '315344'),
    ('Deep spruce green', '244A37'), ('Deep spruce tips', '3C694B'),
    ('Pine green', '315A3C'), ('Pine tips', '4C7950'),
    ('Grey-green', '365B4B'), ('Grey-green tips', '56846C'),
    ('Olive flush', '485E38'), ('Olive tips', '647F4E'),
]
FAMILIES = (4, 6, 8, 10, 12)


def palette():
    mats = []
    for name, hex_rgb in SWATCHES:
        srgb = np.frombuffer(bytes.fromhex(hex_rgb), np.uint8) / 255.0
        linear = np.where(srgb <= .04045, srgb / 12.92, ((srgb + .055) / 1.055) ** 2.4)
        mat = bpy.data.materials.new(name)
        mat.diffuse_color = (*linear, 1)
        mat.roughness = .88
        mats.append(mat)
    return mats


def p(x, row, z):
    # Work in top-view Blender axes throughout; only the export turns -Y into row.
    return Vector((x, -row, z))


def side_of(v):
    return Vector((-v.y, v.x, 0)).normalized()


class ShootPath:
    def __init__(self, pts):
        self.pts = pts
        self.s = [0.0]
        for a, b in zip(pts, pts[1:]):
            self.s.append(self.s[-1] + (b - a).length)

    def sample(self, t):
        d = min(max(t, 0), 1) * self.s[-1]
        j = min(len(self.s) - 2, max(0, bisect.bisect_right(self.s, d) - 1))
        a, b = self.pts[j:j + 2]
        return a.lerp(b, (d - self.s[j]) / (self.s[j + 1] - self.s[j])), (b - a).normalized()


def arc(start, end, bow, lift):
    lateral = side_of(end - start) * bow + UP * lift
    return ShootPath([start.lerp(end, i / 5) + lateral * math.sin(math.pi * i / 5) for i in range(6)])


class MeshBatch:
    def __init__(self):
        self.v, self.f, self.mi = [], [], []

    def verts(self, points):
        i = len(self.v)
        self.v.extend(points)
        return i

    def face(self, indices, mat):
        self.f.append(indices)
        self.mi.append(mat)

    def link_rings(self, a, b, sides, mat):
        for j in range(sides):
            k = (j + 1) % sides
            self.face((a+j, a+k, b+k, b+j), mat)

    def object(self, ctx, name, origin, parent=None, parent_origin=ORIGIN):
        coll, materials = ctx
        me = bpy.data.meshes.new(name)
        me.from_pydata([tuple((v - origin) / PX) for v in self.v], [], self.f)
        for mat in materials:
            me.materials.append(mat)
        me.polygons.foreach_set('material_index', np.asarray(self.mi, dtype=np.int32))
        me.update()
        obj = bpy.data.objects.new(name, me)
        coll.objects.link(obj)
        obj.parent = parent
        obj.location = (origin - parent_origin) / PX
        obj['pine_region'] = coll['pine_region']
        return obj


def tube(mesh, path, radii, sides, mat):
    # Shared rings, closed ends. Children start *inside* the living axis.
    previous = None
    for i, (pos, radius) in enumerate(zip(path.pts, radii)):
        axis = (path.pts[min(i+1, len(radii)-1)] - path.pts[max(i-1, 0)]).normalized()
        side = side_of(axis)
        high = axis.cross(side)
        ring = mesh.verts([pos + radius * (side * math.cos(j * math.tau / sides) +
                                           high * math.sin(j * math.tau / sides)) for j in range(sides)])
        if previous is None:
            mesh.face(tuple(reversed(range(ring, ring+sides))), mat)
        else:
            mesh.link_rings(previous, ring, sides, mat)
        previous = ring
    mesh.face(tuple(range(previous, previous+sides)), mat)


class Shoot:
    def __init__(self, ctx, name, path, r0, r1, bark, parent=None):
        self.ctx, self.name, self.path = ctx, name, path
        self.origin = path.pts[0]
        wood = MeshBatch()
        tube(wood, path, [r1 + (r0-r1)*(1-s/path.s[-1])**.84 for s in path.s], 7, bark)
        # Imbricated-looking terminal bud, emerging from the last needle whorl.
        tip, axis = path.sample(1)
        b = max(1.1, r1 * 1.45)
        bud = ShootPath([tip - axis*b, tip + axis*b*.6, tip + axis*b*2.1, tip + axis*b*3.3])
        tube(wood, bud, [.72*b, 1.13*b, .81*b, .12*b], 6, 3)
        self.obj = wood.object(ctx, name + ' | twig', self.origin,
                               parent.obj if parent else None, parent.origin if parent else ORIGIN)


def needle(mesh, foot, axis, radial, opening, length, width, curl, pigment):
    # Four stations, triangular section. The keel stands proud of the two margins.
    # Bow outward halfway along, then comb back in the direction of the shoot.
    direction = (axis * math.cos(opening) + radial * math.sin(opening)).normalized()
    swell = (radial * .65 - axis * .35 + UP * curl) * (.13 * length)
    previous = None
    for t, breadth in ((0, .38), (.23, 1), (.66, .77)):
        pos = foot + direction * (length*t) + swell * (4*t*(1-t))
        tangent = (direction * length + swell * (4-8*t)).normalized()
        cross = side_of(tangent)
        high = tangent.cross(cross)
        w = width * breadth
        ring = mesh.verts([pos + cross*(w*.5) - high*(w*.10), pos + high*(w*.30),
                           pos - cross*(w*.5) - high*(w*.10)])
        if previous is None:
            mesh.face((ring+2, ring+1, ring), pigment)
        else:
            mesh.link_rings(previous, ring, 3, pigment)
        previous = ring
    point = mesh.verts([foot + direction * length])
    for j in range(3):
        mesh.face((previous+j, previous+(j+1)%3, point), pigment+1)


def dress(shoot, rng, flushes, length, width, shade=False):
    """flushes = (start, end, number of fascicles); the spaces between expose bark."""
    mesh = MeshBatch()
    for lo, hi, count in flushes:
        phase = rng.uniform(0, math.tau)
        family = rng.choices(FAMILIES, weights=(4, 5, 2, 1, 1) if shade else (1, 3, 5, 2, 3))[0]
        sweep = rng.uniform(.74, 1.02)
        for i in range(count):
            q = (i + rng.uniform(.05, .95)) / count
            foot, axis = shoot.path.sample(lo + (hi-lo)*q)
            side = side_of(axis)
            high = axis.cross(side)
            phi = phase + i*2.39996 + rng.uniform(-.30, .30)
            opening = sweep + .22*(1-q) + rng.uniform(-.16, .16)
            size = length * rng.uniform(.82, 1.18) * (1 - .17*q**3)
            # Neighbours have related colour. A few old, dark fascicles recede
            # behind the shoot; occasional olive-green pairs catch the light.
            pigment = family
            if math.sin(phi) < -.35 and rng.random() < .65:
                pigment = rng.choice((4, 6))
            elif rng.random() < .20:
                pigment = rng.choice((6, 8, 10, 12))
            n = 3 if rng.random() < .57 else 2
            splay = rng.uniform(.16, .34)
            for j in range(n):
                off = j - (n-1)*.5
                a = phi + off*splay
                radial = side*math.cos(a) + high*(.76*math.sin(a))
                needle(mesh, foot, axis, radial, opening + off*.12, size*rng.uniform(.88, 1.10),
                       width*rng.uniform(.86, 1.13), rng.uniform(-.7, .6), pigment)
    mesh.object(shoot.ctx, shoot.name + ' | fascicles', shoot.origin, shoot.obj, shoot.origin)


def spur(parent, rng, tag, t, side, advance, reach, length, width, count, shade=False):
    foot, axis = parent.path.sample(t)
    end = foot + axis*advance + side_of(axis)*(side*reach) + UP*rng.uniform(-5, 6)
    if parent.ctx[0]['pine_region'] == 'bough':
        end.y = min(-53, max(-298, end.y))
    path = arc(foot, end, -side*reach*.16, 2.8)
    shoot = Shoot(parent.ctx, parent.name + '.' + tag, path, width*.99, width*.43, 2, parent)
    dress(shoot, rng, [(.18, .97, count)], length, width, shade)


def make_bough(ctx, rng):
    axis = ShootPath([p(*v) for v in [(-4,179.2,0), (43,179,2), (92,173,5), (144,179,7),
                                 (191,185,6), (240,178,9), (288,173,12), (342,166,13),
                                 (396,175,16), (436,177,16), (474,174,20)]])
    leader = Shoot(ctx, 'Leader', axis, 6.8, 1.28, 0)
    dress(leader, rng, [(.18,.22,9), (.36,.41,13), (.54,.60,16),
                        (.72,.82,22), (.87,.99,31)], 32, 2.12)
    # Asynchronous lateral growth, not a mirrored herringbone. Outer forks
    # change direction and carry separate yearling shoots on their flanks.
    forks = [ # attachment, tip (x,row,z), bow, needle length, number of spurs
        (.060, (107,114,10),  10, 31, 2), (.111, (147,251,11), -11, 33, 2),
        (.233, (210, 59,14), -16, 38, 3), (.315, (255,296, 9),  14, 37, 3),
        (.433, (325, 89,18),  16, 36, 3), (.550, (355,258,25), -14, 36, 2),
        (.659, (412,119,21),  -8, 32, 2), (.747, (441,226,15),   9, 30, 2),
        (.843, (455,147,25),   4, 24, 1),
    ]
    for i, (t, tip, bow, length, n) in enumerate(forks):
        foot, _ = axis.sample(t)
        path = arc(foot, p(*tip), bow, rng.uniform(2, 6))
        shoot = Shoot(ctx, f'Fork {i+1:02}', path, 4.1-1.9*t, 1.1, 1, leader)
        dress(shoot, rng, [(.22,.47,17), (.56,.99,32)], length, 2.19)
        for j in range(n):
            side = 1 if (i+j)%2 else -1
            spur(shoot, rng, f'{j+1}', .20+j*.21+rng.uniform(-.035,.035), side,
                 rng.uniform(17, 31), rng.uniform(18, 34), length*rng.uniform(.78,.99),
                 1.97, rng.randint(22, 32))
    return leader.obj


def make_drape(ctx, rng):
    # Each row is a different pendant. The elbow leans underneath/over its
    # neighbour before turning downhill. No backing sheet or transverse rail.
    pendants = [ # root, elbow, tip (in unwrapped texels)
        ((-15,364), (20,401), (45,477)), (( 77,365), (102,409), (79,451)),
        ((150,365), (126,407), (164,468)), ((200,361), (241,407), (228,482)),
        ((298,362), (267,400), (298,443)), ((339,363), (377,422), (369,469)),
        ((432,363), (435,400), (466,480)), ((487,365), (469,405), (503,446)),
    ]
    # Recessed sprays cross the starts of the pendants, but don't reach their
    # tips. Negative space at the hem is made by the geometry simply ending.
    for i, (x, drift, row) in enumerate([(9,71,406),(121,-37,416),(173,55,406),
                                        (266,58,413),(361,-44,408),(401,40,418),(511,-42,409)]):
        path = arc(p(x,364,-12), p(x+drift,row,-9), rng.uniform(-9,9), 3)
        s = Shoot(ctx, f'Understorey {i+1:02}', path, 2.6, .9, 0)
        dress(s, rng, [(.12,.96,41)], 25, 1.95, True)
        spur(s, rng, '1', .32, (-1)**i, 20, 15, 21, 1.84, 24, True)

    for i, (root, elbow, tip) in enumerate(pendants):
        a, b, c = p(*root, 0), p(*elbow, rng.uniform(2,9)), p(*tip, rng.uniform(9,17))
        path = ShootPath(arc(a,b,(-1)**i*4,3).pts[:-1] + arc(b,c,(-1)**(i//2)*6,3).pts)
        s = Shoot(ctx, f'Pendant {i+1:02}', path, 3.2, .94, 1)
        dress(s, rng, [(.08,.39,21), (.46,.71,19), (.76,.99,23)],
              rng.uniform(23,28), 1.96)
        for j, t in enumerate((.16,.33,.54,.70)):
            spur(s, rng, str(j+1), t+rng.uniform(-.04,.04), (-1)**(i+j),
                 rng.uniform(11,22)*(1-.30*t), rng.uniform(18,31)*(1-.32*t),
                 rng.uniform(20,26), 1.82, rng.randint(23,31), j==0)


def build():
    scene = bpy.context.scene
    for obj in list(scene.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    mats = palette()
    for region, title in [('bough', '01 Bough | base to tip'), ('hem', '02 Curtain | crown to hem')]:
        col = bpy.data.collections.new(title)
        col['pine_region'] = region
        scene.collection.children.link(col)
        if region == 'bough':
            leader = make_bough((col, mats), random.Random(SEED))
        else:
            make_drape((col, mats), random.Random(SEED+1))
    scene['pine_sprig_master'] = 1
    bpy.context.view_layer.objects.active = leader
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == 'VIEW_3D':
                view = area.spaces.active
                view.shading.color_type = 'MATERIAL'
                view.overlay.show_overlays = False
                view.region_3d.view_perspective = 'ORTHO'
                view.region_3d.view_rotation = (1, 0, 0, 0)
                view.region_3d.view_location = (0, 0, 0)
                view.region_3d.view_distance = 3.55


def export_geometry(target):
    """Export the evaluated, placed meshes. The projector never regrows the tree."""
    bpy.context.view_layer.update()
    deps = bpy.context.evaluated_depsgraph_get()
    arrays = {}
    for region in ('bough', 'hem'):
        xyz, rgb = [], []
        for obj in sorted(bpy.context.scene.objects, key=lambda o: o.name):
            if obj.type != 'MESH' or obj.get('pine_region') != region or obj.hide_render:
                continue
            ev = obj.evaluated_get(deps)
            mesh = ev.to_mesh()
            try:
                mesh.calc_loop_triangles()
                tris = mesh.loop_triangles
                v = np.empty((len(mesh.vertices), 3), np.float32)
                mesh.vertices.foreach_get('co', v.ravel())
                m = np.asarray(ev.matrix_world, np.float32)
                v = (v @ m[:3,:3].T + m[:3,3]) * PX + np.asarray(ORIGIN, np.float32)
                v[:,1] *= -1
                idx = np.empty((len(tris),3), np.int32)
                tris.foreach_get('vertices', idx.ravel())
                mi = np.empty(len(tris), np.int32)
                tris.foreach_get('material_index', mi)
                colors = np.asarray([slot.material.diffuse_color[:3] for slot in ev.material_slots], np.float32)
                xyz.append(v[idx])
                rgb.append(colors[mi])
            finally:
                ev.to_mesh_clear()
        arrays[region] = np.concatenate(xyz)
        arrays[region+'_rgb'] = np.concatenate(rgb)
        print(f'{region}: {len(arrays[region]):,} source triangles')
    np.savez_compressed(target, **arrays)


def main():
    args = sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else []
    if len(args) != 1:
        raise SystemExit('expected -- <outdir>')
    out = Path(args[0]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    # Opening the saved master instead of --factory-startup re-exports hand edits.
    if not bpy.context.scene.get('pine_sprig_master'):
        build()
    bpy.context.preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=str(out / 'pine_sprig.blend'), compress=True)
    export_geometry(out / CACHE)


if __name__ == '__main__':
    main()

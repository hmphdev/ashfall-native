"""Build the editable, metre-scale Blender relief master. No render operators."""
import math

import bpy
import numpy as np

from earth import METRES, SEED, linear

TAU = 2 * math.pi


def collection(name):
    group = bpy.data.collections.new(name)
    bpy.context.scene.collection.children.link(group)
    return group


def mesh_data(name, verts, faces):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    return mesh


def material(name, color, rough):
    mat = bpy.data.materials.new(name)
    rgba = (*linear(np.array(color)).tolist(), 1.)
    mat.diffuse_color = rgba
    mat.roughness = rough
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get('Principled BSDF')
    bsdf.inputs['Base Color'].default_value = rgba
    bsdf.inputs['Roughness'].default_value = rough
    return mat


def bed(earth):
    r = 193
    q = np.linspace(0, 1, r)
    u, v = np.meshgrid(q, q)
    z, rgb, _ = earth.sample(u, v)
    verts = np.stack((u * METRES, v * METRES, z), axis=-1).reshape(-1, 3)
    i = np.arange(r*r).reshape(r, r)[:-1, :-1].ravel()
    faces = np.stack((i, i+1, i+r+1, i+r), axis=-1)
    mesh = mesh_data('Compacted silt / relief bed', verts.tolist(), faces.tolist())
    rgba = np.ones((r*r, 4), dtype='f4')
    rgba[:, :3] = linear(rgb.reshape(-1, 3))
    if hasattr(mesh, 'color_attributes'):
        colors = mesh.color_attributes.new(name='Earth reflectance', type='FLOAT_COLOR', domain='POINT')
        colors.data.foreach_set('color', rgba.ravel())
    else:  # Older distro Blender (3.0): vertex colours are face-corner data.
        colors = mesh.vertex_colors.new(name='Earth reflectance')
        colors.data.foreach_set('color', rgba[faces.ravel()].ravel())
    mat = material('Umber / compacted mineral soil', (.493, .365, .256), .86)
    attr = mat.node_tree.nodes.new('ShaderNodeVertexColor')
    attr.layer_name = colors.name
    mat.node_tree.links.new(attr.outputs['Color'], mat.node_tree.nodes['Principled BSDF'].inputs['Base Color'])
    mesh.materials.append(mat)
    obj = bpy.data.objects.new('Trail | soil datum (3.8 m)', mesh)
    collection('01 | Compacted earth').objects.link(obj)


def clip_plane(faces, normal, limit):
    """Cleave a convex polyhedron. Preserve plane faces, including the new fracture."""
    n = np.array(normal, dtype=float)
    kept, rim = [], {}
    for face in faces:
        ring = []
        for a, b in zip(face, face[1:] + face[:1]):
            da, db = a @ n - limit, b @ n - limit
            if da <= 0:
                ring.append(a)
            if (da <= 0) != (db <= 0):
                p = a + (b-a) * (da / (da-db))
                ring.append(p)
                rim[tuple(p.round(9))] = p
        if len(ring) >= 3:
            kept.append(ring)
    if len(rim) >= 3:
        points = list(rim.values())
        c = np.mean(points, axis=0)
        s = np.cross(n, (0, 0, 1) if abs(n[2]) < .8 * np.linalg.norm(n) else (1, 0, 0))
        s /= np.linalg.norm(s)
        t = np.cross(n / np.linalg.norm(n), s)
        kept.append(sorted(points, key=lambda p: math.atan2((p-c) @ t, (p-c) @ s)))
    return kept


def fracture(name, rng, slate):
    # Three cuts of different kinds: joint walls, broken arrises, oblique bedding.
    # Large single faces survive on top; no radial fan of triangles into an apex.
    vs = np.array([(-1,-1,-1), (1,-1,-1), (1,1,-1), (-1,1,-1),
                   (-1,-1,1), (1,-1,1), (1,1,1), (-1,1,1)], dtype=float) * .5
    faces = [[vs[i] for i in ring] for ring in ((3,2,1,0), (4,5,6,7), (0,1,5,4),
                                                (1,2,6,5), (2,3,7,6), (3,0,4,7))]
    phi = rng.uniform(0, TAU)
    for k in range(6):
        a = phi + k * TAU/6 + rng.uniform(-.24, .24)
        faces = clip_plane(faces, (math.cos(a), math.sin(a), rng.uniform(-.2, .2)), rng.uniform(.35, .53))
    for k in range(5):
        a = phi + k * TAU/5 + rng.uniform(-.39, .39)
        faces = clip_plane(faces, (math.cos(a), math.sin(a), rng.uniform(.44, .89)), rng.uniform(.39, .62))
    faces = clip_plane(faces, (rng.uniform(-.32, .32), rng.uniform(-.42, .42), 1),
                       rng.uniform(.24, .37) if slate else rng.uniform(.31, .48))
    # Index the shared vertices so editing a single linked source edits all its stones.
    verts, indices, rings = [], {}, []
    for face in faces:
        ring = []
        for p in face:
            key = tuple(p.round(8))
            if key not in indices:
                indices[key] = len(verts)
                verts.append(p)
            ring.append(indices[key])
        ring = list(dict.fromkeys(ring))
        if len(ring) >= 3:
            rings.append(ring)
    verts = np.array(verts)
    low, high = verts.min(axis=0), verts.max(axis=0)
    verts = (verts - (low + high)*.5) / (high - low)
    return mesh_data(name, verts.tolist(), rings)


def blade(name, rng):
    # A shallow, triangular-section pine leaf, not a painted dash. The toe narrows
    # into a single point and the spine lifts gently before bedding down again.
    verts, faces = [], []
    bend, crook = rng.uniform(-.12, .12), rng.uniform(-.075, .075)
    width, lift = rng.uniform(.017, .029), rng.uniform(.012, .049)
    for i, t in enumerate((0., .09, .32, .60, .83, .95)):
        w = width * (.62 + .38 * math.sin(math.pi*t)) * (1 - t**3)
        y = bend * t*t + crook * math.sin(math.pi*t)
        z = lift * math.sin(math.pi*t) - .003*t
        verts.extend(((t, y-w, z), (t, y+.17*w, z+.72*w), (t, y+w, z)))
        if i:
            j = i*3
            faces.extend(((j-3, j, j+1, j-2), (j-2, j+1, j+2, j-1), (j-1, j+2, j, j-3)))
    j = len(verts)-3
    tip = len(verts)
    verts.append((1., bend, -.004))
    faces.extend(((j,tip,j+1), (j+1,tip,j+2), (j+2,tip,j), (0,1,2)))
    return mesh_data(name, verts, faces)


# Weathered slate, feldspathic granite, ochre-to-umber needles. Deliberately
# close in value to silt, with distinctly cooler/less saturated mineral hues.
PALETTES = (
    ((.387,.384,.363), (.426,.420,.395), (.406,.419,.419), (.459,.443,.396)),
    ((.514,.472,.408), (.565,.523,.464), (.496,.461,.432), (.553,.490,.426)),
    ((.544,.410,.255), (.593,.468,.305), (.475,.354,.221), (.545,.423,.302)),
)
KINDS = ('Slate', 'Granite', 'Pinus litter')


def library():
    rng = np.random.Generator(np.random.PCG64(SEED + 21))
    lib = [[], [], []]
    for kind, count in enumerate((25, 19, 12)):
        mats = [material(f'{KINDS[kind]} / weathering {k+1}', color, (.72,.79,.84)[kind])
                for k, color in enumerate(PALETTES[kind])]
        for i in range(count):
            name = f'{KINDS[kind]} / fracture {i+1:02}' if kind < 2 else f'Pine / blade {i+1:02}'
            mesh = fracture(name, rng, kind == 0) if kind < 2 else blade(name, rng)
            mesh.materials.append(mats[i % len(mats)])
            mesh['family'] = kind
            lib[kind].append(mesh)
    return lib


class Scatter:
    def __init__(self, earth):
        self.earth = earth
        self.lib = library()
        self.groups = [collection('02 | Slate joints'), collection('03 | Granite fragments'),
                       collection('04 | Fallen needles')]
        self.ghosts = collection('05 | Linked seam continuations')
        self.objects = []

    def place(self, rng, kind, uv, z, scale, yaw, pitch=0.):
        mesh = self.lib[kind][rng.integers(len(self.lib[kind]))]
        obj = bpy.data.objects.new(f'{KINDS[kind]} {len(self.objects)+1:04}', mesh)
        self.groups[kind].objects.link(obj)
        obj.location = (uv[0]*METRES, uv[1]*METRES, z)
        obj.scale = scale
        obj.rotation_euler = (0, pitch, yaw)
        obj['weathering'] = float(rng.uniform(-1, 1))
        self.objects.append(obj)
        # Physical copies for inspecting the editable master at the cut. Baking
        # takes the canonical objects only, translating their triangles exactly.
        radius = max(scale) * 1.1
        copies = [[0] + ([1] if s*METRES < radius else []) + ([-1] if (1-s)*METRES < radius else [])
                  for s in uv]
        for du in copies[0]:
            for dv in copies[1]:
                if du or dv:
                    other = obj.copy()
                    other.name = obj.name + ' | wrap'
                    other.location.x += du * METRES
                    other.location.y += dv * METRES
                    self.ghosts.objects.link(other)

    def sites(self, rng, count, litter=False):
        uv = rng.random((12000, 2))
        _, _, verge, band, basin = self.earth.zones(*uv.T)
        weight = (.015 + .14*verge + band*(.55 + 1.95*basin) if litter else
                  .19 + .14*verge + .27*basin + band*(.35 + 1.8*basin))
        picks = rng.choice(len(uv), size=count, replace=False, p=weight/weight.sum(dtype='f8'))
        return zip(uv[picks], band[picks], basin[picks])

    def stones(self):
        rng = np.random.Generator(np.random.PCG64(SEED + 31))
        candidates = []
        for uv, band, basin in self.sites(rng, 410):
            # A few readable 8-12 cm pieces, more 4-8 cm pieces. The fine fraction
            # collects in short, ragged trains rather than covering the path evenly.
            length = .032 + .088 * rng.random()**1.7
            bearing = rng.uniform(0, TAU)
            candidates.append((uv, length, bearing))
            if rng.random() < .16 + .74*band*basin:
                direction = rng.uniform(0, TAU)
                cs, sn = math.cos(direction), math.sin(direction)
                spread = rng.uniform(.053, .117)
                for _ in range(int(rng.integers(2, 7))):
                    along, across = rng.normal(0, spread), rng.normal(0, spread*.39)
                    xy = uv + np.array((cs*along-sn*across, sn*along+cs*across)) / METRES
                    candidates.append((xy % 1, rng.uniform(.022, .053), bearing + rng.normal(0, .89)))
        # Seat the rocks against the actual terrain, not a common flat Z plane.
        uv = np.array([c[0] for c in candidates])
        h, _, _ = self.earth.sample(*uv.T)
        accepted, radii = np.empty_like(uv), np.empty(len(uv))
        used = 0
        for (xy, length, yaw), bed_z in zip(candidates, h):
            kind = int(rng.random() < .43)
            width = length * rng.uniform(*((.37,.72) if kind == 0 else (.54,.85)))
            thick = width * rng.uniform(*((.29,.55) if kind == 0 else (.46,.75)))
            # Allow touching corners, but not one specimen growing out of another.
            delta = (accepted[:used] - xy + .5) % 1 - .5
            r = .40 * width
            if np.any(np.sum(delta*delta, axis=1)*METRES**2 < (radii[:used]+r)**2):
                continue
            accepted[used], radii[used] = xy, r
            used += 1
            self.place(rng, kind, xy, bed_z - thick*rng.uniform(.03, .25), (length,width,thick), yaw)

    def needles(self):
        rng = np.random.Generator(np.random.PCG64(SEED + 41))
        needles = []
        for uv, band, _ in self.sites(rng, 138, litter=True):
            axis = rng.uniform(0, TAU)
            for i in range(1 + int(rng.poisson(.46 + band))):
                root = (uv + (rng.normal(0, .062/METRES, 2) if i else 0)) % 1
                yaw = axis + rng.normal(0, .72)
                length = rng.uniform(.036, .085)
                needles.append((root, yaw, length))
                if rng.random() < .27:  # a still-paired fascicle, with a shared foot
                    needles.append((root, yaw + rng.choice((-1,1))*rng.uniform(.14,.45), length*rng.uniform(.76,1.04)))
        roots = np.array([r for r, _, _ in needles])
        tips = np.array([r + np.array((math.cos(a), math.sin(a)))*l/METRES for r, a, l in needles])
        h0 = self.earth.sample(*roots.T)[0]
        h1 = self.earth.sample(*tips.T)[0]
        for (xy, yaw, length), z, end in zip(needles, h0, h1):
            self.place(rng, 2, xy, z + rng.uniform(-.0004, .0013), (length,)*3,
                       yaw, -math.atan2(end-z, length))


def build_master(earth):
    bed(earth)
    master = Scatter(earth)
    master.stones()
    master.needles()
    bpy.context.view_layer.update()
    print('Canonical mesh instances:', len(master.objects), flush=True)
    return master.objects

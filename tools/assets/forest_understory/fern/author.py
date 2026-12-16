"""CI Blender Python: build editable metre-scale blades, save, hand off *mesh data*.
The scene is Z-up; local mesh origins (not the lineup translations) are planting points.
"""
import math
from pathlib import Path
import random
import sys

import bpy
from mathutils import Vector
import numpy as np

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from form import SIZE, STATIONS, SLEEVE, point

# (count, run in metres, apex height, apex station, max physical half-width)
# The inner crook stays standing when the long, older outer blades fall away.
HABITS = (
    ('Chalice', ((4, .59, .56, .71, .126), (2, .33, .708, .92, .090))),
    ('Bank fan', ((5, .83, .44, .58, .128), (2, .49, .635, .79, .117))),
    ('Shingled rosette', ((5, .73, .47, .62, .142), (3, .41, .683, .84, .105))),
)


def cutout(out):
    img = bpy.data.images.load(str(out/'forest_frond.png'), check_existing=False)
    img.alpha_mode = 'STRAIGHT'
    img.pack()
    img.filepath = '//forest_frond.png'
    mat = bpy.data.materials.new('forest_frond')
    mat.use_nodes = True
    if hasattr(mat, 'surface_render_method'):
        mat.surface_render_method = 'DITHERED'
    else:
        mat.blend_method = 'CLIP'
        mat.alpha_threshold = .5
    tree = mat.node_tree
    tree.nodes.clear()

    def node(kind, x, y):
        n = tree.nodes.new(kind)
        n.location = (x, y)
        return n

    wire = tree.links.new
    tex = node('ShaderNodeTexImage', -700, 180)
    tex.image = img
    tint = node('ShaderNodeVertexColor', -700, -130)
    tint.layer_name = 'Pigment'
    pigment = node('ShaderNodeMixRGB', -430, 180)
    pigment.blend_type = 'MULTIPLY'
    pigment.inputs[0].default_value = 1
    wire(tex.outputs['Color'], pigment.inputs[1])
    wire(tint.outputs['Color'], pigment.inputs[2])
    diffuse = node('ShaderNodeBsdfDiffuse', -200, 180)
    wire(pigment.outputs[0], diffuse.inputs['Color'])
    clip = node('ShaderNodeMath', -420, -160)
    clip.operation = 'GREATER_THAN'
    clip.inputs[1].default_value = .5
    wire(tex.outputs['Alpha'], clip.inputs[0])
    clear = node('ShaderNodeBsdfTransparent', -190, -75)
    mix = node('ShaderNodeMixShader', 30, 100)
    wire(clip.outputs[0], mix.inputs[0])
    wire(clear.outputs[0], mix.inputs[1])
    wire(diffuse.outputs[0], mix.inputs[2])
    wire(mix.outputs[0], node('ShaderNodeOutputMaterial', 255, 100).inputs['Surface'])
    tree.nodes.active = tex
    return mat


def make_crown(index, material):
    label, whorls = HABITS[index]
    rng = random.Random(551 + index*113)
    verts, quads, uvs, tint, wind, groups = [], [], [], [], [], []
    for ring, (count, run, top, peak, breadth) in enumerate(whorls):
        for blade in range(count):
            start = len(verts)
            angle = math.tau * (blade + rng.uniform(-.11, .11))/count + (.16, .73, .36)[index] + .90*ring
            # The bank fan is compressed across the bank and several fronds
            # reach downhill. Not a uniformly scaled version of the chalice.
            reach = run*rng.uniform(.91, 1.06) * (1 + (.15 if index == 1 else .035)*math.cos(angle))
            height = top*rng.uniform(.96, 1.03)
            peak_t = peak+rng.uniform(-.028, .024)
            width = 1.22*breadth*rng.uniform(.91, 1.09)
            sign = (-1, 1)[(blade + ring + index) % 2]
            curve = sign*rng.uniform(.13, .37)
            roll0 = rng.uniform(-.18, .18)
            turnover = sign*rng.uniform(.50, .97)
            root_r = rng.uniform(.013, .037)
            foot = -.021 - .003*(blade % 3)
            lane = int((blade+2*index+ring) % 3 == 0 or (ring and blade % 2 == 0))
            for j, t in enumerate(STATIONS):
                a = angle + curve*t*t
                rad = Vector((math.cos(a), math.sin(a), 0))
                azi = Vector((-rad.y, rad.x, 0))
                up = Vector((0, 0, 1))
                radius = root_r + reach*(.26*t + .74*t**1.48)
                z = foot + (height-foot)*(1-((t-peak_t)/peak_t)**2)
                center = radius*rad + z*up
                along = ((reach*(.26 + 1.48*.74*t**.48))*rad + 2*t*curve*radius*azi
                         + (2*(height-foot)*(peak_t-t)/peak_t**2)*up)
                if index == 1:
                    center.y *= .82
                    along.y *= .82
                along.normalize()
                across = up.cross(along).normalized()
                normal = along.cross(across)
                roll = roll0 + turnover*(t-.16) + sign*.10*math.sin(math.pi*t)
                edge = width*SLEEVE[j]/max(SLEEVE)*(math.cos(roll)*across + math.sin(roll)*normal)
                # Vertex pigment is a light multiplicative wash; the major hue
                # changes live in the atlas so they survive mipmapping.
                wash = (.83+.12*math.sin(.5*math.pi*t))*(.994 if ring else .963)
                for side in (-1, 1):
                    verts.append(tuple(center+side*edge))
                    px, py = point(t, side*SLEEVE[j], lane)
                    uvs.append((px/SIZE, 1-py/SIZE))
                    tint.append((wash, min(.99, wash+.018), wash*(.98 if lane else 1.02), 1.))
                    wind.append(.80*t**1.36)
                if j:
                    n = start+2*(j-1)
                    quads.append((n, n+2, n+3, n+1))  # along x across = leaf front
            groups.append((f'{("Skirt", "Heart")[ring]} {blade+1:02}', list(range(start, start+8))))

    name = f'fern_forest_{index}'
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], quads)
    mesh.materials.append(material)
    mesh.update()
    for poly in mesh.polygons:
        poly.use_smooth = True
    mesh.uv_layers.new(name='Frond lanes')
    mesh.color_attributes.new(name='Pigment', type='FLOAT_COLOR', domain='POINT')
    mesh.attributes.new(name='Flex', type='FLOAT', domain='POINT')
    # Obtain RNA layers only after the last custom-data allocation.
    uv = mesh.uv_layers.active.data
    for loop in mesh.loops:
        uv[loop.index].uv = uvs[loop.vertex_index]
    for j, c in enumerate(mesh.color_attributes['Pigment'].data):
        c.color = tint[j]
    for j, d in enumerate(mesh.attributes['Flex'].data):
        d.value = wind[j]
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    obj.location.x = (index-1)*2.05
    obj['habit'] = label
    for group, members in groups:
        obj.vertex_groups.new(name=group).add(members, 1., 'REPLACE')
    return obj


def stream(obj, data):
    """Indexed local-space export; Blender V grows UP the image. ASHT V grows DOWN."""
    mesh = obj.data
    mesh.calc_loop_triangles()
    uv = mesh.uv_layers.active.data
    uv_by_vertex = {}
    for loop in mesh.loops:
        u, v = uv[loop.index].uv
        vi = loop.vertex_index
        if vi in uv_by_vertex and uv_by_vertex[vi] != (u, 1-v):
            raise ValueError(f'{obj.name}: split a vertex at the UV seam')
        uv_by_vertex[vi] = (u, 1-v)

    def field(name, seq):
        data[obj.name+'_'+name] = np.array(seq, dtype=np.float32)

    field('p', [(v.co.x, v.co.z, v.co.y) for v in mesh.vertices])
    field('n', [(v.normal.x, v.normal.z, v.normal.y) for v in mesh.vertices])
    field('uv', [uv_by_vertex[j] for j in range(len(mesh.vertices))])
    field('tint', [np.sqrt(c.color[:3]) for c in mesh.color_attributes['Pigment'].data])
    field('wind', [d.value for d in mesh.attributes['Flex'].data])
    # Swapping axes is a reflection. Keep front faces on the same leaf surface.
    data[obj.name+'_tri'] = np.array([(a,c,b) for a,b,c in (t.vertices for t in mesh.loop_triangles)], dtype=np.uint32)


def build(out):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    material = cutout(out)
    for i in range(3):
        obj = make_crown(i, material)
        if i == 1:
            bpy.context.view_layer.objects.active = obj
    bpy.context.scene['forest_ferns_source'] = 1
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type != 'VIEW_3D':
                continue
            space = area.spaces.active
            space.region_3d.view_distance = 6.6
            space.region_3d.view_location = (0, 0, .31)
            space.region_3d.view_rotation = Vector((-.14, 1, -.52)).to_track_quat('-Z', 'Y')
            space.overlay.show_overlays = False
            space.shading.type = 'MATERIAL'


def check_material(obj, image):
    if [m.name for m in obj.data.materials] != ['forest_frond']:
        raise ValueError(f'{obj.name}: missing shared cutout material')
    tree = obj.data.materials[0].node_tree
    if not any(n.type == 'TEX_IMAGE' and n.image == image for n in tree.nodes):
        raise ValueError(f'{obj.name}: cutout does not use packed frond art')


def main(out):
    if not bpy.context.scene.get('forest_ferns_source'):
        build(out)
        bpy.context.preferences.filepaths.save_version = 0
        bpy.ops.wm.save_as_mainfile(filepath=str(out/'forest_ferns.blend'), compress=False, relative_remap=False)
        return
    data = {}
    img = bpy.data.images['forest_frond.png']
    # Reopened by bake.sh in a *fresh* process: prove the archive is portable,
    # rather than silently finding an external texture left on the CI runner.
    if img.packed_file is None or bytes(img.packed_file.data) != (out/'forest_frond.png').read_bytes():
        raise ValueError('scene must embed the exact straight-alpha frond PNG')
    for i in range(3):
        obj = bpy.context.scene.objects[f'fern_forest_{i}']
        check_material(obj, img)
        stream(obj, data)
    np.savez(out/'ribbons.npz', **data)


if __name__ == '__main__':
    main(Path(sys.argv[sys.argv.index('--')+1]).resolve())

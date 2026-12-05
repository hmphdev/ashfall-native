"""Editable catfolk brush. Run with Blender in CI, not during character generation.

    blender -b brush_tail.blend --python-exit-code 1 -P blender_brush_tail.py -- --export-only

With factory startup and no arguments, make the source .blend and its game mesh.
The cage coordinates are in cm (X across, -Y back, Z up). Each row goes around
one cross section from the crown, down the right cheek and back up the left.
"""
import sys
from pathlib import Path

import bpy
import bmesh
import numpy as np
from mathutils.bvhtree import BVHTree

# Fixed control vertices, not a swept curve. The belly hangs lower through the
# middle; the crown and the two cheeks finish at different depths at the tip.
CAGE = [
    [(0,0,2),(2,0,1.6),(3,0,0),(2,0,-1.6),(0,0,-2),(-2,0,-1.6),(-3,0,0),(-2,0,1.6)],
    [(0,-3,2.5),(2.5,-3,1.8),(3.5,-3,0),(2.4,-3,-2),(0,-3,-2.8),(-2.5,-3,-2),(-3.4,-3,0),(-2.5,-3,1.8)],
    [(0,-9,3.7),(3.7,-9,2.7),(4.7,-9,-.8),(3.6,-10,-4.5),(0,-9,-5.6),(-3.4,-9,-4.3),(-4.8,-9,-.8),(-3.7,-9,2.6)],
    [(.5,-16,4.6),(5,-16,3.5),(6.8,-16,-1),(5.6,-18,-5.8),(.5,-16,-8),(-4.5,-16,-5.8),(-5.8,-16,-1),(-4,-16,3.4)],
    [(1,-24,6.4),(7,-24,4.4),(9,-24,-.8),(6.5,-24,-7),(1,-24,-9.1),(-5,-26,-6.5),(-7,-24,-1),(-4.6,-24,4.5)],
    [(1.5,-32,8.4),(8.1,-32,6.3),(10,-32,0),(7.8,-34,-6.7),(1,-32,-9.4),(-5,-32,-7),(-7,-32,0),(-4.6,-32,5.8)],
    [(1.8,-40,10.1),(8,-40,8.1),(10.2,-40,2),(7.6,-40,-5.1),(1,-40,-7.7),(-5.5,-42,-5.1),(-7.4,-40,1),(-4.4,-40,7.7)],
    [(1.2,-47,11.7),(7.3,-47,9.7),(9,-47,4.5),(6,-49,-1.9),(1,-47,-4.4),(-4.9,-47,-2.5),(-6.5,-47,4),(-4.1,-47,9.3)],
    [(.6,-52,12.8),(5.2,-53,11.2),(6.4,-52,7.8),(4.4,-54,3),(.2,-52,.1),(-3.4,-52,2.8),(-5,-53,7.2),(-3.3,-52,11.1)],
    [(0,-57,13.8),(2.8,-57,13.2),(3.3,-57,11.4),(2.3,-56,8.5),(0,-56,6.8),(-2.4,-58,9.4),(-3,-57,11),(-2.5,-57,13)],
]
# Eight pivots, plus the end of the last bone. Stored in Blender as editable bones.
SPINE = [(0,0,0),(0,-7.5,-.6),(.4,-15,-1.4),(.9,-22.5,-1.5),(1.3,-30,-.8),
         (1.5,-37.5,.9),(1.2,-45,3.2),(.5,-52,6.8),(0,-60,14.4)]
SLOTS = ('Coat', 'Underside', 'Coat overlap', 'Cream overlap')
# Silhouette breaks in cm: (cage station, crown lift, belly drop,
# right/left cheek flick). The two sides and the belly don't break in sync.
LOCKS = [(2.7,.35,.9,1.35,.55), (4.3,1.1,.45,.7,1.6),
         (6.25,.45,1.1,1.45,.7), (7.65,.95,.6,.6,1.3), (8.65,.5,.85,.9,.5)]


def coat_rows():
    cage = np.asarray(CAGE, float)
    def section(s):
        lo = int(s)
        return cage[lo] + (s-lo)*(cage[lo+1]-cage[lo])

    rows = dict(enumerate(cage))
    for s, crown, belly, right, left in LOCKS:
        # A long rise into each lock and a short return underneath its lip.
        # Vary the edge of the cream patch independently from the outer tufts.
        for ds, strength in [(-.20,.48), (0,1), (.075,-.15), (.18,0)]:
            p = section(s+ds)
            p[:,2] += strength*np.array([crown,.5*crown,-right,-.6*belly,-belly,-.4*belly,-left,.3*crown])
            p[:,0] += strength*np.array([0,.3*right,.6*right,.25*right,0,-.3*left,-.5*left,-.2*left])
            p[[2,6],1] -= strength*np.array([right,left])*.28
            rows[s+ds] = p
    return [p for _,p in sorted(rows.items())]


# Individual locks, not rings: (cm from root, length, start/end angle around
# the brush, angular half-width, relief in cm, coat slot). 0 degrees = crown.
# Work in pairs at the tip; offset the cheek locks so the brush isn't mirrored.
TUFTS = [
    (11, 8, 65, 80, 13, .85, 0), (23, 10, 34, 56, 13, 1.15, 0),
    (36, 9, 77, 84, 12, .95, 0), (31, 8, 136, 145, 11, .8, 1),
    (15, 8, -67, -75, 14, 1.0, 0), (29, 10, -43, -56, 15, 1.0, 0),
    (39, 8, -128, -139, 12, .9, 1), (41, 10, -8, -22, 14, 1.15, 0),
    (49, 9, 25, 39, 16, 1.3, 0), (48, 9, 116, 128, 14, 1.2, 1),
    (51, 7, -59, -69, 16, 1.25, 0),
]


def sculpt_tufts(obj):
    """Closed swept locks: bury the root, lift the ridge, turn under the point."""
    bpy.context.view_layer.update()
    hull = BVHTree.FromObject(obj, bpy.context.evaluated_depsgraph_get())
    spine = np.asarray(SPINE, float)
    bm = bmesh.new()
    bm.from_mesh(obj.data)

    def surface(depth, angle, relief):
        center = np.array([np.interp(depth, -spine[:,1], spine[:,0]), -depth,
                           np.interp(depth, -spine[:,1], spine[:,2])]) * .01
        a = np.radians(angle)
        ray = np.array([np.sin(a), 0, np.cos(a)])
        hit, normal, _, _ = hull.ray_cast(center + ray*.20, -ray)
        if hit is None:
            raise ValueError(f'fur lock missed cage at {depth} cm / {angle} degrees')
        return np.asarray(hit) + np.asarray(normal)*relief*.01

    for start, length, a0, a1, width, relief, slot in TUFTS:
        rings, faces = [], []
        for t, w, lift in [(0,.24,-1.1), (.33,1,-.10), (.65,.88,.48), (.90,.39,.94), (1,.055,1.10)]:
            depth = start + length*t
            angle = (1-t)*a0 + t*a1
            rings.append([bm.verts.new(surface(depth, angle+dw*w*width, relief*(lift+h*w)))
                          for dw,h in [(-1,-.48),(-.18,.42),(1,-.48),(0,-1.10)]])
        faces.append(bm.faces.new(rings[0]))
        for a, b in zip(rings,rings[1:]):
            for k in range(4):
                face = bm.faces.new((a[k], a[(k+1)%4], b[(k+1)%4], b[k]))
                face.material_index = slot + (2 if k >= 2 else 0)
                faces.append(face)
        faces.append(bm.faces.new(rings[-1]))
        faces[0].material_index = slot
        faces[-1].material_index = slot+2
        bmesh.ops.recalc_face_normals(bm, faces=faces)
        for face in faces:
            face.smooth = True
    bm.to_mesh(obj.data)
    bm.free()
    obj.data.update()


def build():
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete()
    rows = coat_rows()
    verts = [p for row in rows for p in row] + [SPINE[-1]]
    faces = [tuple(reversed(range(8)))]
    slots = [0]
    for j in range(len(rows)-1):
        for k in range(8):
            a, b = 8*j+k, 8*j+(k+1)%8
            faces.append((a,b,b+8,a+8))
            slots.append(int(k in (2,3,4,5)))
    last = 8*(len(rows)-1)
    for k in range(8):
        faces.append((last+k,last+(k+1)%8,len(verts)-1))
        slots.append(int(k in (2,3,4,5)))
    mesh = bpy.data.meshes.new('Brush cage')
    mesh.from_pydata(np.asarray(verts)*.01, [], [tuple(reversed(f)) for f in faces])
    mesh.update()
    obj = bpy.data.objects.new('Brush',mesh)
    bpy.context.collection.objects.link(obj)
    for name, rgb in zip(SLOTS, [(0.34,.105,.055),(.9,.66,.39),(.23,.076,.044),(.70,.49,.31)]):
        mat = bpy.data.materials.new(name)
        mat.diffuse_color = (*rgb,1)
        mesh.materials.append(mat)
    for face, slot in zip(mesh.polygons, slots):
        face.material_index = slot
        face.use_smooth = True
    sub = obj.modifiers.new('Soft silhouette','SUBSURF')
    sub.levels = sub.render_levels = 1
    sculpt_tufts(obj)
    arm = bpy.data.armatures.new('Tail chain')
    rig = bpy.data.objects.new('Brush rig',arm)
    bpy.context.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    rig.select_set(True)
    bpy.ops.object.mode_set(mode='EDIT')
    parent = None
    for i in range(8):
        bone = arm.edit_bones.new(f'tail_{i}')
        bone.head, bone.tail = np.asarray(SPINE[i:i+2])*.01
        if parent:
            bone.parent = parent
            bone.use_connect = True
        parent = bone
    bpy.ops.object.mode_set(mode='OBJECT')
    groups = [obj.vertex_groups.new(name=f'tail_{i}') for i in range(8)]
    for v in mesh.vertices:
        i = min(7, np.searchsorted(-np.array(SPINE)[1:,1], -v.co.y*100, side='right'))
        groups[i].add([v.index],1,'REPLACE')
    obj.parent = rig
    obj.modifiers.new('Tail chain','ARMATURE').object = rig
    rig.show_in_front = True


def export(path):
    obj = bpy.data.objects['Brush']
    arm = obj.parent.data
    # Bake the rest mesh, even when an artist has the rig posed for inspection.
    obj.parent.data.pose_position = 'REST'
    bpy.context.view_layer.update()
    evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = evaluated.to_mesh()
    mesh.calc_loop_triangles()
    p, n, slots, parts, indices = [], [], [], [], []
    lookup = {}
    for tri in mesh.loop_triangles:
        slot = SLOTS.index(mesh.materials[tri.material_index].name)
        for i in (tri.vertices[0],tri.vertices[2],tri.vertices[1]):  # Y/Z swap reflects winding
            key = (i,slot)
            if key not in lookup:
                lookup[key] = len(p)
                v = mesh.vertices[i]
                p.append((v.co.x,v.co.z,v.co.y))
                n.append((v.normal.x,v.normal.z,v.normal.y))
                group = max(v.groups,key=lambda g:g.weight).group
                parts.append(int(obj.vertex_groups[group].name.removeprefix('tail_')))
                slots.append(slot)
            indices.append(lookup[key])
    joints = [arm.bones[f'tail_{i}'].head_local for i in range(8)]
    np.savez_compressed(path, pos=np.float32(p), normal=np.float32(n), slot=np.uint8(slots),
                        bone=np.uint8(parts), index=np.uint16(indices),
                        joints=np.float32([(b.x,b.z,b.y) for b in joints]))
    evaluated.to_mesh_clear()


if __name__ == '__main__':
    folder = Path(__file__).resolve().parent
    if '--export-only' not in sys.argv:
        build()
        bpy.ops.wm.save_as_mainfile(filepath=str(folder/'brush_tail.blend'), compress=True)
    obj = bpy.data.objects['Brush']
    subdiv = obj.modifiers['Soft silhouette']
    for level, filename in [(1,'brush_tail'), (0,'brush_tail_lod1'), (0,'brush_tail_lod2')]:
        subdiv.levels = level
        if filename.endswith('lod2'):
            far = obj.modifiers.new('Distant silhouette', 'DECIMATE')
            far.ratio = .52
            far.use_collapse_triangulate = True
        bpy.context.view_layer.update()
        export(folder/(filename+'.npz'))

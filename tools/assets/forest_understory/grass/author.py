"""Build the editable woodland grass field sheet in private CI. No textures/cards."""
from pathlib import Path
import sys
import bpy
from mathutils import Vector
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from specimens import TALL, LOW, blades


def clump(name, habit, idx, low, far, collection, material):
    vertices, faces, records = [], [], []
    for blade, phase in blades(habit, idx, low, far):
        base = len(vertices)
        for p, rgb, normal, wind in blade:
            vertices.append(p)
            records.append((rgb, Vector(normal).normalized(), wind, phase))
        left = base
        for right in range(base+2, len(vertices)-1, 2):
            faces.extend(((left, right, left+1), (left+1, right, right+1)))
            left = right
        faces.append((left,len(vertices)-1,left+1))
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices, [], faces)
    mesh.update()
    if mesh.validate():
        raise ValueError(f'{name}: invalid topology')
    ob = bpy.data.objects.new(name, mesh)
    collection.objects.link(ob)
    mesh.materials.append(material)
    ob['specimen'] = habit.label
    group = ob.vertex_groups.new(name='wind')
    for i, (_,_,wind,_) in enumerate(records):
        group.add([i],wind,'REPLACE')
    # Allocate all layers before caching their RNA data arrays.
    mesh.color_attributes.new(name='pigment',type='BYTE_COLOR',domain='POINT')
    mesh.attributes.new(name='sky_normal',type='FLOAT_VECTOR',domain='POINT')
    mesh.attributes.new(name='blade_phase',type='FLOAT',domain='POINT')
    pigment=mesh.color_attributes['pigment'].data
    sky=mesh.attributes['sky_normal'].data
    phases=mesh.attributes['blade_phase'].data
    for i,(rgb,n,_,phase) in enumerate(records):
        pigment[i].color_srgb=(*[v/255 for v in rgb],1.)
        sky[i].vector=n
        phases[i].value=phase
    mesh.color_attributes.active_color_index=0
    for face in mesh.polygons:
        face.use_smooth=True
    mesh.normals_split_custom_set_from_vertices([n for _,n,_,_ in records])
    return ob


def main(out):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene=bpy.context.scene
    scene.unit_settings.system='METRIC'
    mat=bpy.data.materials.new('flat')
    mat.use_nodes=True
    pigment=mat.node_tree.nodes.new('ShaderNodeVertexColor')
    pigment.layer_name='pigment'
    bsdf=mat.node_tree.nodes.get('Principled BSDF')
    mat.node_tree.links.new(pigment.outputs['Color'],bsdf.inputs['Base Color'])
    bsdf.inputs['Roughness'].default_value=1.
    for low,habits in enumerate((TALL,LOW)):
        for far in (False,True):
            prefix='grass_forest_'+('low_' if low else '')+('far_' if far else '')
            coll=bpy.data.collections.new(prefix.rstrip('_')); scene.collection.children.link(coll)
            for i,h in enumerate(habits):
                ob=clump(prefix+str(i),h,i,low,far,coll,mat)
                ob.location=((i-2)*.82, (1.5-2*low-far)*.76, 0.)
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type=='VIEW_3D':
                space=area.spaces.active; space.shading.color_type='VERTEX'; space.overlay.show_floor=False
                space.region_3d.view_distance=3.6; space.region_3d.view_location=(0.,0.,.10)
                space.region_3d.view_rotation=Vector((-.18,1.,-.84)).to_track_quat('-Z','Y')
                space.region_3d.view_perspective='ORTHO'
    bpy.context.preferences.filepaths.save_version=0
    if 'FINISHED' not in bpy.ops.wm.save_as_mainfile(filepath=str(out.resolve()),compress=True):
        raise RuntimeError(f'failed to save {out}')


if __name__=='__main__':
    main(Path(sys.argv[sys.argv.index('--')+1]))

"""Private CI only: author editable specimens once; reopen that .blend to export edits."""
import json
import os
from pathlib import Path
import sys

import bpy
from mathutils import Vector
import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0,str(HERE))
import stones, plants, deadwood

SPEC = [(stones,0,'Slate shelf'),(stones,1,'Cleft erratic'),(stones,2,'Granite shoulder'),
        (plants,0,'Wood sorrel'),(plants,1,'Bluebells'),(plants,2,'Bilberry'),
        (deadwood,0,'Fallen fork'),(deadwood,1,'Hollow log'),(plants,3,'Campion')]

def private():
    event=Path(os.environ['GITHUB_EVENT_PATH'])
    if os.environ.get('GITHUB_REPOSITORY')!='hmphdev/ashfall-house-render' or not json.loads(event.read_text())['repository']['private']: raise RuntimeError('private build required')

def author(out):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    # Only the new, approved-for-use modeling sheet is included, not the user's private screenshots.
    ref=bpy.data.images.load(str(HERE.parents[2]/'art/reference/woodland-scatter/ref-v1.png'))
    ref.name='Design sheet | woodland scatter';ref.pack();ref.use_fake_user=True
    mat=bpy.data.materials.new('Woodland | painted pigment'); mat.use_nodes=True
    p=mat.node_tree.nodes.get('Principled BSDF');p.inputs['Roughness'].default_value=.96
    att=mat.node_tree.nodes.new('ShaderNodeVertexColor');att.layer_name='Pigment';mat.node_tree.links.new(att.outputs['Color'],p.inputs['Base Color'])
    surfaces={}
    for group in ('woodland_mineral','woodland_rind'):
        mm=mat.copy();mm.name=group;nodes=mm.node_tree.nodes;links=mm.node_tree.links
        img=bpy.data.images.load(str(out/(group+'.png')));img.pack();tx=nodes.new('ShaderNodeTexImage');tx.image=img
        mult=nodes.new('ShaderNodeMixRGB');mult.blend_type='MULTIPLY';mult.inputs[0].default_value=1.
        links.new(next(n for n in nodes if n.type=='VERTEX_COLOR').outputs['Color'],mult.inputs[1]);links.new(tx.outputs['Color'],mult.inputs[2]);links.new(mult.outputs[0],nodes.get('Principled BSDF').inputs['Base Color']);surfaces[group]=mm
    for lod in range(2):
        root=bpy.data.collections.new(('LOD 0 | editable masters','LOD 1 | reduced meshes')[lod]);bpy.context.scene.collection.children.link(root)
        for i,(module,k,name) in enumerate(SPEC):
            col=bpy.data.collections.new(f'{i+1:02d} {name} | L{lod}');root.children.link(col); col['kit_id']=i;col['kit_lod']=lod
            pivot=bpy.data.objects.new(name+' | origin',None);col.objects.link(pivot);pivot.empty_display_size=.08
            pivot.location=((i%3-1)*3.3,(1-i//3)*2.9,0)
            def part(label,verts,faces,colors,smooth=False):
                data=bpy.data.meshes.new(label);data.from_pydata(verts,[],faces);data.update()
                assert len(colors)==len(verts) and not data.validate(),label
                att=data.color_attributes.new(name='Pigment',type='BYTE_COLOR',domain='POINT')
                for entry,rgb in zip(att.data,colors):entry.color_srgb=tuple(float(c)/255 for c in rgb[:3])+(1.,)
                stone=i<3;wood=i in (6,7);surface='woodland_mineral' if stone else 'woodland_rind' if wood else 'flat'
                data.materials.append(surfaces.get(surface,mat));uv=data.uv_layers.new(name='SurfaceUV')
                for face in data.polygons:
                    face.use_smooth=smooth and i not in (0,2);axis=max(range(3),key=lambda k:abs(face.normal[k]))
                    for li in face.loop_indices:
                        x,y,z=data.vertices[data.loops[li].vertex_index].co
                        if wood: u,v=(y,z) if axis==0 else (y*1.85+z*.43,x*.67) if axis==2 else (z*1.85+y*.43,x*.67)
                        else:u,v=(y,z) if axis==0 else (x,z) if axis==1 else (x,y)
                        uv.data[li].uv=(u*(.65 if stone else 1.),1.-v*(.65 if stone else 1.))
                obj=bpy.data.objects.new(label,data);col.objects.link(obj);obj.parent=pivot
                return obj
            module.build(k,lod,part)
        root.hide_viewport=bool(lod);root.hide_render=bool(lod)
    for s in bpy.data.screens:
        for a in s.areas:
            if a.type=='VIEW_3D':a.spaces.active.shading.color_type='VERTEX';a.spaces.active.region_3d.view_distance=12
    bpy.context.scene['kit_notes']='Nine fixed reference-matched specimens. Edit meshes or Pigment vertex colours, then export this .blend. Origins are per specimen; display spacing is not exported.'
    bpy.ops.wm.save_as_mainfile(filepath=str(out/'woodland-kit.blend'),compress=True)

def export(out):
    store={}
    for col in bpy.data.collections:
        if 'kit_id' not in col:continue
        key=f"{col['kit_id']}_{col['kit_lod']}";pos=[];nrm=[];rgb=[];uvs=[];idx=[];seen={}
        for obj in col.objects:
            if obj.type!='MESH':continue
            m=obj.data; m.calc_loop_triangles(); pigments=m.color_attributes['Pigment'].data
            # Ignore only the gallery spacing on the parent empty. Keep every editable child transform.
            mat=obj.matrix_local; normal=mat.to_3x3().inverted().transposed()
            for tri in m.loop_triangles:
                for corner in (0,2,1):
                    k=tri.vertices[corner];v=m.vertices[k];p=mat@v.co;n=(normal@(v.normal if m.polygons[tri.polygon_index].use_smooth else tri.normal)).normalized(); c=tuple(round(255*x) for x in pigments[k].color_srgb[:3]);pn=(p.x,p.z,p.y);nn=(n.x,n.z,n.y);uv=m.uv_layers.active.data[tri.loops[corner]].uv;tex=(uv.x,1.-uv.y);vkey=pn+nn+c+tex
                    if vkey not in seen:seen[vkey]=len(pos);pos.append(pn);nrm.append(nn);rgb.append(c);uvs.append(tex)
                    idx.append(seen[vkey])
        assert idx and len(idx)%3==0,key
        for suffix,data,dt in [('p',pos,'f4'),('n',nrm,'f4'),('rgb',rgb,'u1'),('uv',uvs,'f4'),('i',idx,'u4')]:store[key+suffix]=np.asarray(data,dtype=dt)
    assert len(store)==9*2*5
    np.savez_compressed(out/'woodland.npz',**store)

if __name__=='__main__':
    private(); arg=sys.argv[sys.argv.index('--')+1:];out=Path(arg[1]).resolve();out.mkdir(parents=True,exist_ok=True)
    if arg[0]=='author':author(out)
    elif arg[0]=='export':export(out)
    else:raise ValueError(arg)

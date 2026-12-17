"""Inventory only: open the original .blend with --disable-autoexec in private CI."""
import json
import sys
from pathlib import Path

import bpy
import numpy as np


def world_points(obj):
    p = np.empty(len(obj.data.vertices) * 3, dtype=np.float32)
    obj.data.vertices.foreach_get('co', p)
    w = np.array(obj.matrix_world)
    return p.reshape(-1, 3) @ w[:3, :3].T + w[:3, 3]


def describe(obj):
    d = dict(name=obj.name, type=obj.type, data=getattr(obj.data, 'name', None),
             collections=sorted(c.name for c in obj.users_collection),
             parent=getattr(obj.parent, 'name', None), modifiers=[(m.name, m.type) for m in obj.modifiers],
             matrix_world=[list(row) for row in obj.matrix_world])
    if obj.type == 'ARMATURE':
        d['bones'] = [b.name for b in obj.data.bones]
    if obj.type == 'MESH':
        m = obj.data
        p = world_points(obj)
        keys = m.shape_keys
        d.update(vertices=len(p), polygons=len(m.polygons), uv=[u.name for u in m.uv_layers],
                 groups=[g.name for g in obj.vertex_groups],
                 keys=[(k.name, k.value) for k in keys.key_blocks] if keys else [],
                 materials=[s.name for s in obj.material_slots])
        if len(p):
            d['bounds'] = [p.min(axis=0).tolist(), p.max(axis=0).tolist()]
    return d


output = Path(sys.argv[sys.argv.index('--') + 1])
report = dict(file=Path(bpy.data.filepath).name, blender=bpy.app.version_string,
              scene=bpy.context.scene.name, written_with=list(bpy.data.version),
              objects=[describe(o) for o in sorted(bpy.context.scene.objects, key=lambda o: o.name)],
              images=[dict(name=i.name, path=i.filepath, packed=bool(i.packed_file)) for i in bpy.data.images])
output.write_text(json.dumps(report, indent=2) + chr(10))
for o in report['objects']:
    print('OBJECT', json.dumps(o, ensure_ascii=False))
print('IMAGES', report['images'])

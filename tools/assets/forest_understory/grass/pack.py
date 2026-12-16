"""Export the *saved* Blender specimens, not a second procedural reconstruction."""
from pathlib import Path
import struct
import sys

import bpy


VERTEX = struct.Struct('<3f4b4B2f4B')  # engine::Vertex, common.VERTEX (32 bytes)


def string(s):
    raw = s.encode('ascii')
    return bytes([len(raw)]) + raw


def export(f, ob):
    mesh = ob.data
    if (len(mesh.materials) != 1 or mesh.materials[0].name != 'flat' or
            ob.modifiers or ob.parent or any(abs(x-1.) > 1e-6 for x in ob.scale) or
            ob.matrix_basis.to_quaternion().angle > 1e-6):
        raise ValueError(f'{ob.name}: apply transforms/modifiers and use only flat')
    pigment = mesh.color_attributes['pigment']
    sky = mesh.attributes['sky_normal']
    phase = mesh.attributes['blade_phase']
    if pigment.domain != 'POINT' or sky.domain != 'POINT' or phase.domain != 'POINT':
        raise ValueError(f'{ob.name}: colour and normal must be per vertex')
    wind = ob.vertex_groups['wind'].index
    mesh.calc_loop_triangles()
    points, records = [], []
    for v in mesh.vertices:
        # Every object origin is the ground under its clump. Object translation
        # just arranges the field sheet, and must never enter packed bounds.
        x, y, z = v.co
        points.append((x, z, y))
        nx, ny, nz = sky.data[v.index].vector.normalized()
        rgb = pigment.data[v.index].color_srgb[:3]  # display sRGB, not .color (linear)
        w = next((g.weight for g in v.groups if g.group == wind), 0.)
        records.append(VERTEX.pack(x, z, y, *(round(a*127) for a in (nx, nz, ny)), 0,
                                   *(round(a*255) for a in rgb), 0, 0., phase.data[v.index].value,
                                   0, 255, 0, round(w*255)))
    # Swapping Blender Y/Z is a reflection; reverse winding once.
    idx = []
    for tri in mesh.loop_triangles:
        a, b, c = tri.vertices
        idx.extend((a, c, b))
    axes = list(zip(*points))
    f.write(string(ob.name))
    f.write(struct.pack('<II6f', len(points), len(idx), *map(min, axes), *map(max, axes)))
    f.write(b''.join(records))
    f.write(struct.pack(f'<{len(idx)}I', *idx))


def main(out):
    specimens = sorted((ob for ob in bpy.context.scene.objects if ob.type == 'MESH'), key=lambda ob: ob.name)
    with out.open('wb') as f:
        f.write(struct.pack('<4sIII', b'ASHM', 1, len(specimens), 1))
        f.write(string('flat'))
        for ob in specimens:
            export(f, ob)


if __name__ == '__main__':
    main(Path(sys.argv[sys.argv.index('--') + 1]))

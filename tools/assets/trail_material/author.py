"""Build the metre-scale relief master and bake one trail_packed layer in headless CI."""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import bpy
import numpy as np
from mathutils import Quaternion

from earth import AA, Earth, METRES, SEED, SIZE, linear
from master import build_master, material, mesh_data
from project import bake


def packed_image(name, rgba):
    # Self-contained inspection swatch, NOT a round trip in the engine pack path.
    # Already scene-linear; leave channels independent (roughness is not opacity).
    im = bpy.data.images.new(name, width=SIZE, height=SIZE, alpha=True, float_buffer=True)
    im.colorspace_settings.name = 'Non-Color'
    im.alpha_mode = 'CHANNEL_PACKED'
    im.file_format = 'OPEN_EXR'
    im.pixels.foreach_set(np.ascontiguousarray(rgba, dtype='f4').ravel())
    im.update()
    im.pack()
    return im


def swatch(maps):
    scene = bpy.data.scenes.new('02 | Baked material swatch')
    # No Y flip: Blender pixel 0 lies at UV (0,0), like row 0 of the engine data.
    quad = mesh_data('One repeat', [(0,0,0), (METRES,0,0), (METRES,METRES,0), (0,METRES,0)], [(0,1,2,3)])
    uv = quad.uv_layers.new(name='U across / V along')
    for loop, xy in zip(uv.data, ((0,0),(1,0),(1,1),(0,1))):
        loop.uv = xy
    obj = bpy.data.objects.new('trail_packed | 1:1 swatch', quad)
    scene.collection.objects.link(obj)
    mat = material('trail_packed', (.493,.365,.256), .83)
    quad.materials.append(mat)
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    bsdf = nodes['Principled BSDF']
    rgba = np.empty((SIZE,SIZE,4), dtype='f4')
    rgba[:,:,:3], rgba[:,:,3] = linear(maps['albedo']), maps['roughness']
    ar = nodes.new('ShaderNodeTexImage')
    ar.image = packed_image('Trail | linear reflectance + roughness', rgba)
    ar.location = (-580, 330)
    links.new(ar.outputs['Color'], bsdf.inputs['Base Color'])
    links.new(ar.outputs['Alpha'], bsdf.inputs['Roughness'])
    xy = maps['normal_xy']
    rgba[:,:,:2] = .5 + .5 * xy
    rgba[:,:,2] = .5 + .5 * np.sqrt(np.maximum(0, 1 - np.sum(xy**2, axis=2)))
    rgba[:,:,3] = 1
    nm = nodes.new('ShaderNodeTexImage')
    nm.image = packed_image('Trail | tangent normal (XYZ for Blender)', rgba)
    nm.location = (-580, 10)
    decode = nodes.new('ShaderNodeNormalMap')
    decode.location = (-270, 0)
    links.new(nm.outputs['Color'], decode.inputs['Color'])
    links.new(decode.outputs['Normal'], bsdf.inputs['Normal'])
    nodes.active = ar


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('outdir', type=Path)
    out = parser.parse_args(argv).outdir.resolve()
    if not bpy.app.background:
        parser.error('author.py is for headless Blender in CI')
    out.mkdir(parents=True, exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.preferences.filepaths.save_version = 0
    scene = bpy.context.scene
    scene.name = '01 | Forest trail relief master'
    scene.unit_settings.system = 'METRIC'
    scene['tile_metres'] = METRES
    scene['author_seed'] = SEED
    scene['coordinates'] = 'X = +U across; Y = +V along; Z = relief. One full tile = 3.8 m square.'
    earth = Earth()
    objects = build_master(earth)
    print(f'Baking {SIZE} x {SIZE}, {AA} x {AA} samples per texel', flush=True)
    maps = bake(earth, objects)
    swatch(maps)
    # Start on the actual mesh sources, framed from above. The swatch is separate
    # so it cannot z-fight the relief, contribute to the bake, or hide the sources.
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == 'VIEW_3D':
                view = area.spaces.active
                view.shading.color_type = 'MATERIAL'
                view.overlay.show_floor = False
                view.region_3d.view_rotation = Quaternion((1., 0., 0., 0.))
                view.region_3d.view_perspective = 'ORTHO'
                view.region_3d.view_location = (METRES/2, METRES/2, 0)
                view.region_3d.view_distance = METRES * 1.55
    result = bpy.ops.wm.save_as_mainfile(filepath=str(out/'trail.blend'), check_existing=False)
    if 'FINISHED' not in result:
        raise RuntimeError('Could not save trail.blend')
    np.savez_compressed(out/'maps.npz', **maps)
    print(f'Wrote {out / "trail.blend"} and {out / "maps.npz"}', flush=True)


if __name__ == '__main__':
    main(sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else [])

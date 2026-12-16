"""Pack the Blender bake into the engine's one-layer ASHT v1 texture pack."""
import argparse
import os
from pathlib import Path
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import numpy as np
import common


def load_layer(path):
    size = common.LAYER_SIZE
    if size != 512:
        raise ValueError(f'trail_packed requires 512 px engine layers, got {size}')
    shapes = {'albedo': (size,size,3), 'roughness': (size,size), 'normal_xy': (size,size,2)}
    data = {}
    with np.load(path, allow_pickle=False) as maps:
        if set(maps.files) != set(shapes):
            raise ValueError(f'{path}: expected {list(shapes)}, got {maps.files}')
        for name, shape in shapes.items():
            a = maps[name]
            if a.shape != shape or a.dtype.kind != 'f' or a.dtype.itemsize != 4:
                raise ValueError(f'{name}: expected float32 {shape}, got {a.dtype} {a.shape}')
            lo = -1 if name == 'normal_xy' else 0
            if not np.isfinite(a).all() or a.min() < lo or a.max() > 1:
                raise ValueError(f'{name}: values must be finite and in [{lo}, 1]')
            data[name] = a
    xy = data['normal_xy']
    if np.max(np.sum(xy*xy, axis=-1)) > 1.00001 or not np.any(np.abs(xy) > .05):
        raise ValueError('Expected signed XY of non-flat unit normals')
    return common.Layer('trail_packed', data['albedo'], data['roughness'], normal=xy, cutout=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('maps', type=Path)
    parser.add_argument('pak', type=Path)
    args = parser.parse_args()
    if args.pak.resolve() == args.maps.resolve():
        parser.error('Output must not overwrite maps.npz')
    layer = load_layer(args.maps)
    args.pak.parent.mkdir(parents=True, exist_ok=True)
    # Only publish after both full mip chains have been compressed successfully.
    with tempfile.TemporaryDirectory(dir=args.pak.parent) as scratch:
        path = Path(scratch) / 'layer.pak'
        common.write_texture_pak(path, [layer])
        os.replace(path, args.pak)
    print(f'{args.pak}: trail_packed, 512x512, ETC2 RGBA + EAC RG, {args.pak.stat().st_size} bytes')


if __name__ == '__main__':
    main()

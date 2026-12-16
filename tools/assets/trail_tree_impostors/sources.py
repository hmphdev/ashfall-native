"""Resolve the full, unposed study trees by record AND material name (never by slot)."""
from dataclasses import dataclass
import re
import sys
from pathlib import Path

import numpy as np
import texture2ddecoder

# Reuse the same layouts, writers and transfer functions as the other asset tools.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common
import merge_pak

SIZE = 512
LEVELS = 10
MATERIAL = 'study_tree_imp'

# Opaque ASHT alpha encodes roughness, not opacity. Never use it to cut out bark.
MATERIALS = {
    'bark_oak_surplus': ('tree_textures.pak', False),
    'bark_pine': ('textures.pak', False),
    'anime_pine_clump': ('textures.pak', True),
    'trail_oak_spray': ('oak_sprays.pak', True),
    'pine_sprig': ('pine_sprig.pak', True),
}


def mip_bytes(size):
    return ((size + 3) // 4) ** 2 * 16


def read_albedo(path, name, cutout, level=0):
    header = merge_pak.read_texture_header(path)
    if (header['size'], header['levels']) != (SIZE, LEVELS):
        raise ValueError(f'{path}: expected a 512px full ASHT mip chain')
    entry, = [e for e in header['entries'] if e['name'] == name]
    sizes = [mip_bytes(SIZE >> i) for i in range(LEVELS)]
    if (bool(entry['flags'] & 1) != cutout or
            (entry['al'], entry['nl']) != (sum(sizes), sum(sizes))):
        raise ValueError(f'{path}:{name}: bad material flags or ETC2/EAC lengths')
    n = SIZE >> level
    with path.open('rb') as f:
        f.seek(entry['ao'] + sum(sizes[:level]))
        blob = f.read(sizes[level])
    # decode_etc2a8 emits BGRA, row 0 at V=0, just as uploaded by the engine.
    pixels = texture2ddecoder.decode_etc2a8(blob, n, n)
    return np.frombuffer(pixels, np.uint8).reshape(n, n, 4)[:, :, [2, 1, 0, 3]]


def load_materials(assets):
    # An asymmetric constant block detects an R/B swap or a changed encoder input
    # convention even on a runner where all the actual foliage looks nearly grey.
    probe = np.full((4, 4, 4), [211, 147, 33, 86], np.uint8)
    raw = texture2ddecoder.decode_etc2a8(common.etc2_rgba(probe), 4, 4)
    if not np.allclose(list(raw[:4]), [33, 147, 211, 86], atol=7):
        raise ValueError('unexpected ETC2 RGBA encoder / BGRA decoder channel contract')
    result = {}
    for name, (file, cutout) in MATERIALS.items():
        rgba = read_albedo(assets / file, name, cutout).astype(np.float32) / 255
        rgba[:, :, :3] = common.srgb_to_linear(rgba[:, :, :3])
        if cutout:
            if not .01 < (rgba[:, :, 3] >= .5).mean() < .99:
                raise ValueError(f'{file}:{name}: expected foliage and holes')
        else:
            rgba[:, :, 3] = 1
        result[name] = np.ascontiguousarray(rgba)
    return result


@dataclass
class Part:
    source: str
    material: str
    pos: np.ndarray    # referenced triangle corners only (T, 3, xyz)
    uv: np.ndarray
    tint: np.ndarray   # shader's per-vertex aCol.rgb squared, BEFORE interpolation


@dataclass
class Tree:
    name: str
    bark: Part
    crown: Part
    lo: np.ndarray
    hi: np.ndarray


def part(pak, record, material, *, only=False):
    mesh, = (m for m in pak['meshes'] if m['name'] == record)
    v, t = mesh['verts'], mesh['idx'].reshape(-1, 3)
    layers = v['layer'][t]
    if not (layers == layers[:, :1]).all():
        raise ValueError(f'{record}: mixed-material triangle')
    keep = layers[:, 0] == pak['names'].index(material)
    if not keep.any() or (only and not keep.all()):
        raise ValueError(f'{record}: expected {material} triangles')
    corners = v[t[keep]]
    if MATERIALS[material][1] and corners['n'][:, :, 3].any():
        raise ValueError(f'{record}: expected polygon foliage, not leaf dabs')
    if not np.isfinite(corners['p']).all() or not np.isfinite(corners['uv']).all():
        raise ValueError(f'{record}: nonfinite geometry or UV')
    return Part(record, material, corners['p'].copy(), corners['uv'].copy(),
                (corners['c'][:, :, :3].astype(np.float32) / 255) ** 2)


def variants(pak, prefix):
    return sorted([m['name'] for m in pak['meshes'] if re.fullmatch(prefix + r'\d+', m['name'])],
                  key=lambda name: int(name[len(prefix):]))


def whole(bark, crown):
    lo = np.minimum(bark.pos.min((0, 1)), crown.pos.min((0, 1)))
    hi = np.maximum(bark.pos.max((0, 1)), crown.pos.max((0, 1)))
    if not ((lo <= 0).all() and (hi > 0).all() and 1 < hi[1] - lo[1] < 100
            and (hi - lo > .2).all() and bark.pos[:, :, 1].min() == lo[1]):
        raise ValueError(f'{bark.source}: implausible whole-tree bounds {lo}..{hi}')
    print(f'{bark.source}: {bark.source}/{bark.material} ({len(bark.pos)} tris) + '
          f'{crown.source}/{crown.material} ({len(crown.pos)} tris); '
          f'local bounds {lo.round(3)} .. {hi.round(3)} m')
    return Tree('imp_' + bark.source, bark, crown, lo, hi)


def load_trees(assets):
    read = merge_pak.read_mesh_pak
    source = read(assets / 'tree_meshes.pak')
    result = []
    for prefix, expected, bark, file, alternate, leaves in (
        ('af_oak_', 2, 'bark_oak_surplus', 'oak_crowns.pak', 'study_oak_', 'trail_oak_spray'),
        ('af_pine_', 1, 'bark_pine', 'pine_boughs.pak', 'study_pine_', 'pine_sprig'),
    ):
        crowns = read(assets / file)
        for pak, family in ((source, prefix), (crowns, alternate)):
            found = variants(pak, family)
            if found != [family + str(i) for i in range(expected)]:
                raise ValueError(f'unexpected full-detail {family} records: {found}')
        for i in range(expected):
            result.append(whole(part(source, prefix + str(i), bark),
                                part(crowns, alternate + str(i), leaves, only=True)))
    # Do not substitute a fir_far, the replacement pine, or a snow species.
    forest = read(assets / 'meshes.pak')
    firs = variants(forest, 'fir_')
    print(f'meshes.pak: {len(firs)} full forest fir variants: {firs}')
    if firs != ['fir_0', 'fir_1']:
        print('WARNING: expected fir_0 and fir_1; using actual full fir records', file=sys.stderr)
    if not firs or len(firs) != len(set(firs)):
        raise ValueError('absent or duplicate fir variants')
    for name in firs:
        result.append(whole(part(forest, name, 'bark_pine'), part(forest, name, 'anime_pine_clump')))
    return result

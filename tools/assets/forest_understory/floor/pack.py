#!/usr/bin/env python3
"""Two existing forest terrain slots, now a mossy understory bed and a weathered pine-needle patch."""
import hashlib
import os
from pathlib import Path
import sys

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1]))
import common
from merge_pak import read_texture_header

SETS = [('woodland_duff', '02', 'diffuse', (
    '2bac85cdc76927fa7dc311037bbbc4dfa2633ea56eb0a24c9cabe163a68c9aa5',
    'af70dcaa5f6c8770504132b5a3c25e9b9b5b431148c8796226492c8fff2bd6eb',
    'cf6a40ab24f44d3e891a92a1c252416ed1192af54ac92a5704bdfbda0805e290')),
        ('woodland_needles', '04', 'diff', (
    'a898e6ef0668a40faaf1bcbc6b024f6ef437ec424a10fa47aa6d35d013c9dade',
    'e253ba0615d1da2376a18d8edf26dd02a0be92e5729efd3402be02f7f2ae53be',
    '6b7c4086fc28b7b1f11f4d04aedcc27772ce3bb894cfc00835b4637092c1bb0c'))]

def layer(name, idx, diffuse, digests):
    paths = []
    for kind, sha in zip((diffuse, 'arm', 'nor_gl'), digests):
        p = HERE / 'source' / f'forest_leaves_{idx}_{kind}_1k.jpg'
        assert hashlib.sha256(p.read_bytes()).hexdigest() == sha, p
        assert Image.open(p).size == (1024, 1024)
        paths.append(p)
    a, arm = (common.load_rgb(p, common.LAYER_SIZE) for p in paths[:2])
    n = common.normal_from_map(paths[2], common.LAYER_SIZE)
    if idx == '02':
        # This scan includes moss, soil and twigs: strengthen the actual olive pigments,
        # not a synthetic green wash over the litter. Keep directional lighting in-game.
        ratio = a[...,1] / np.maximum(a[...,0], .02)
        moss = np.clip((ratio-.77)/.13, 0, 1)[...,None]
        moss = moss*moss*(3-2*moss)
        a *= np.array([.74, .80, .81]) + moss*np.array([-.13, .078, -.035])
    else:
        a *= [.76, .82, .82]
    lin = common.srgb_to_linear(a) * (.87+.13*arm[...,0,None])
    a = common.linear_to_srgb(lin)
    # Dry ground: keep terrain on its existing matte path rather than paying for a
    # specular term for one pebble in the scan. Normal maps are optional on the phone.
    rough = np.clip(.83+.16*arm[...,1], .83, 1.)
    assert np.ptp(a)>.35 and np.isfinite(n).all()
    return common.Layer(name, a, rough, normal=n)

if __name__ == '__main__':
    if os.environ.get('GITHUB_ACTIONS') != 'true': sys.exit('Bake only in private CI.')
    out = Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
    pak = out/'forest_floor.pak'
    common.write_texture_pak(pak, [layer(*s) for s in SETS])
    h = read_texture_header(pak)
    assert (h['size'], h['levels']) == (512, 10) and [(e['name'],e['flags']) for e in h['entries']] == [(s[0],2) for s in SETS]

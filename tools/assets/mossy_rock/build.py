#!/usr/bin/env python3
"""Bake one detailed trail-side rock; run the texture bake in private CI."""
import argparse
import hashlib
from pathlib import Path
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import numpy as np
from PIL import Image
import common
from merge_pak import read_mesh_pak, read_texture_header, write_mesh_pak_merged

BASE = HERE.parents[2] / 'app/src/main/assets/meshes.pak'
SOURCE = HERE / 'source'
FILES = {
    'rock_moss_set_01_diff_2k.jpg': 'bdee6da8baba67bd7e85e414e669cd46aab9afaf755114fb5163f0e68775c3d6',
    'rock_moss_set_01_arm_2k.jpg': '6950db6ff777260ac42158103c9f00a0cfe30b86b78d8747804549601d309860',
    'rock_moss_set_01_nor_gl_2k.jpg': 'f11c238a203eebd5e82da3a50468040a78d25fd2e46783c4ad79b1022b144c0d',
    'Rock046S_1K-JPG_Color.jpg': '44d4d3cae729537a81dfaf5862d42d1a2ced10159543b1a1973ae0140b232dba',
}
TEST = 2
S = 512
# Pixel-edge coordinates in the 2K Poly Haven source. Includes a gutter on
# every side of variant 2, without changing aspect, handedness or tangent basis.
BOX = (0, 664, 720, 1384)
LAYER = 'rock_forest_photo'
ORIGINAL = 'rock_moss'


def smooth(a, lo, hi):
    t = np.clip((a - lo) / (hi - lo), 0, 1)
    return t*t*(3-2*t)


def uv_detail(uv):
    return (uv * 2048 - np.asarray(BOX[:2], np.float32)) / (BOX[2]-BOX[0])


def records():
    base = read_mesh_pak(BASE)
    lookup = {m['name']: m for m in base['meshes']}
    items = [lookup[f'rock_moss_{i}'] for i in range(6)]
    for m in items:
        assert np.all(m['verts']['layer'] == base['names'].index(ORIGINAL))
    return items


def clone_meshes(path, items, baseline=False):
    clones=[]
    for i, m in enumerate(items):
        v = m['verts'].copy()
        detail = i == TEST and not baseline
        if detail:
            v['uv'] = uv_detail(v['uv'])
            assert .007 < v['uv'].min() and v['uv'].max() < .993
        v['layer'] = 0
        clones.append(dict(m, name=f'rock_moss_forest_{i}', verts=v, layers=[LAYER if detail else ORIGINAL]))
    write_mesh_pak_merged(path, clones, [ORIGINAL] if baseline else [ORIGINAL,LAYER])


def surface_field(mesh):
    """Interpolate upward facing exposure and object-space X/Z per atlas texel.

    Object-space projection means both sides of UV seams sample the same moss.
    Pad the islands (not the mesh) to prevent an empty seam in the lower mips.
    """
    v = mesh['verts']; uv = uv_detail(v['uv']) * S - .5
    # Average normals at splits for moss placement only (not runtime shading).
    pos, groups = np.unique(v['p'], axis=0, return_inverse=True)
    groups = groups.reshape(-1)
    accum = np.zeros_like(pos); np.add.at(accum, groups, v['n'][:,:3].astype(np.float32)/127)
    n = (accum / np.maximum(1e-6,np.linalg.norm(accum, axis=1, keepdims=True)))[groups]
    height = (v['p'][:,1] - mesh['lo'][1]) / (mesh['hi'][1] - mesh['lo'][1])
    exposure = smooth(n[:,1], -.28, .55)*smooth(height, .04, .45)
    values = np.column_stack([exposure,v['p'][:,0],v['p'][:,2]])
    field = np.zeros((S,S,3), np.float32); owner = np.zeros((S,S), bool)
    for tri in mesh['idx'].reshape(-1,3):
        u = uv[tri]; a,b,c = u
        lo = np.maximum(0,np.floor(u.min(0)).astype(int)); hi = np.minimum(S-1,np.ceil(u.max(0)).astype(int))
        det=(b[1]-c[1])*(a[0]-c[0])+(c[0]-b[0])*(a[1]-c[1])
        if abs(det)<1e-8 or np.any(hi<lo): continue
        x0,y0=lo; x1,y1=hi; yy,xx=np.mgrid[y0:y1+1,x0:x1+1]
        w0=((b[1]-c[1])*(xx-c[0])+(c[0]-b[0])*(yy-c[1]))/det
        w1=((c[1]-a[1])*(xx-c[0])+(a[0]-c[0])*(yy-c[1]))/det
        weights=np.stack([w0,w1,1-w0-w1],axis=-1); inside=weights.min(-1)>=-1.e-5
        field[y0:y1+1,x0:x1+1][inside]=weights[inside]@values[tri]
        owner[y0:y1+1,x0:x1+1]|=inside
    assert owner.mean()>.25
    original=owner.copy()
    for _ in range(6):
        vpad=np.pad(field,((1,1),(1,1),(0,0))); opad=np.pad(owner,1)
        total=np.zeros_like(field); times=np.zeros_like(owner,dtype=np.float32)
        for dy, dx in ((0,1),(2,1),(1,0),(1,2),(0,0),(0,2),(2,0),(2,2)):
            used=opad[dy:dy+S,dx:dx+S]; times+=used
            total+=vpad[dy:dy+S,dx:dx+S]*used[...,None]
        grow=(~owner)&(times>0); field[grow]=total[grow]/times[grow,None]; owner|=grow
    return field, original


def photo(kind):
    with Image.open(SOURCE/f'rock_moss_set_01_{kind}_2k.jpg') as im:
        assert im.size==(2048,2048)
        return np.asarray(im.convert('RGB').crop(BOX).resize((S,S),Image.Resampling.LANCZOS),np.float32)/255


def moss_sample(x,z):
    # Project the scan on upper ledges, not down the steep sides. The real scan
    # supplies both patch boundaries and pigments; no generated spots/noise.
    im=common.load_rgb(SOURCE/'Rock046S_1K-JPG_Color.jpg')
    u=((x*.37+z*.08+.24)%1)*im.shape[1]-.5; v=((z*.37-x*.08+.61)%1)*im.shape[0]-.5
    i=np.floor(u).astype(int); j=np.floor(v).astype(int); fx=(u-i)[...,None]; fy=(v-j)[...,None]
    def at(y,x): return im[y%im.shape[0],x%im.shape[1]]
    return (1-fy)*((1-fx)*at(j,i)+fx*at(j,i+1))+fy*((1-fx)*at(j+1,i)+fx*at(j+1,i+1))


def layer(mesh):
    for name, want in FILES.items():
        assert hashlib.sha256((SOURCE/name).read_bytes()).hexdigest()==want, name
    rgb=photo('diff'); arm=photo('arm'); normal=photo('nor_gl')[...,:2]*2-1; normal[...,1]*=-1
    # Keep photographic variation, temper the brown cast in Ashfall's warm sun.
    luma=rgb @ np.array([.2126,.7152,.0722],np.float32)
    stone=np.clip(1.18*(luma[...,None]+.52*(rgb-luma[...,None]))*[1.,1.025,1.035],0,1)
    field, valid=surface_field(mesh); moss=moss_sample(field[...,1],field[...,2]); r,g,b=np.moveaxis(moss,-1,0)
    vegetation=smooth(g-r,-.025,.008)*smooth(g-b,.023,.085)*(1-smooth(g,.42,.66))
    coverage=np.clip(vegetation*field[...,0],0,1)
    # Add no baked directional light: body/flecks remain useful on balanced and
    # the engine sun is free to move. Darken rock pores with the scan's local AO.
    lin=common.srgb_to_linear(stone)*(.65+.35*arm[...,0,None])
    moss_lin=common.srgb_to_linear(np.clip(moss*[1.,1.10,.98],0,1))
    out=common.linear_to_srgb(lin*(1-coverage[...,None])+moss_lin*coverage[...,None])
    pct=(coverage[valid]>.15).mean(); print(f'moss on {pct:.1%} of occupied rock texels')
    assert .025<pct<.55
    rough=arm[...,1]*(1-.4*coverage)+.92*.4*coverage
    return common.Layer(LAYER,out,rough,normal)


def verify(out,items):
    d=read_texture_header(out/'rock_forest_textures.pak'); assert (d['size'],d['levels'])==(S,10)
    assert [(e['name'],e['flags']) for e in d['entries']]==[(LAYER,2)]
    p=read_mesh_pak(out/'rock_forest_meshes.pak'); assert p['names']==[ORIGINAL,LAYER] and len(p['meshes'])==6
    for i,(m,s) in enumerate(zip(p['meshes'],items)):
        assert m['name']==f'rock_moss_forest_{i}'
        for k in ('idx','lo','hi'): assert m[k].tobytes()==s[k].tobytes()
        v=s['verts'].copy(); v['layer']=int(i==TEST)
        if i==TEST: v['uv']=uv_detail(v['uv'])
        assert v.tobytes()==m['verts'].tobytes()
    print('PASS: one material/UV change, five original materials; all shapes/indices/tints unchanged')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out-dir',type=Path,required=True);out=p.parse_args().out_dir
    out.mkdir(parents=True,exist_ok=True)
    if any(out.iterdir()): raise FileExistsError('choose an empty output directory')
    items=records(); material=layer(items[TEST]); common.write_texture_pak(out/'rock_forest_textures.pak',[material]); clone_meshes(out/'rock_forest_meshes.pak',items)
    Image.fromarray((material.albedo*255+.5).astype('uint8')).save(out/'rock_forest_photo.png');verify(out,items)


if __name__=='__main__': main()

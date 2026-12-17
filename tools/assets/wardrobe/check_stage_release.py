"""CI checks specific to Mara's outfit replacement, additional to check_character_packs.py."""
import hashlib
import json
import sys
from pathlib import Path
import numpy as np

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from merge_pak import read_mesh_pak, read_texture_header


def material_blobs(folder):
    path=folder/'textures.pak'; blobs={}
    with path.open('rb') as f:
        for e in read_texture_header(path)['entries']:
            f.seek(e['ao']);h=hashlib.sha256(f.read(e['al']))
            f.seek(e['no']);h.update(f.read(e['nl']));blobs[e['name']]=(e['flags'],h.digest())
    return blobs


def head_vertices(folder):
    pack=read_mesh_pak(folder/'meshes.pak')
    v=next(r['verts'] for r in pack['meshes'] if r['name']=='mara')
    return v[(v['layer']==pack['names'].index('mara_t9')) & (v['uv'][:,1]<.74)]


def check_bodice(folder):
    from wardrobe.rider_cloth import SUIT,GRAIN,front_depth
    pack=read_mesh_pak(folder/'meshes.pak')
    m=next(r for r in pack['meshes'] if r['name']=='mara');v=m['verts'];tri=m['idx'].reshape(-1,3)
    on_atlas=v['layer']==pack['names'].index('mara_t8'); t=v['uv'][:,1]
    xy=np.array([(x,y) for x in (-.042,-.026,-.010,0,.010,.026,.042) for y in (1.053,1.064,1.075,1.087,1.10,1.113)])
    def depth(rows):
        keep=on_atlas & (t>=rows[0]-.0001) & (t<=rows[1]+.0001)
        return front_depth(v['p'][tri[keep[tri].all(1)]].astype(float),xy)
    wool,linen=depth(GRAIN),depth(SUIT)
    assert np.isfinite(wool).all() and np.isfinite(linen).all(), 'missing waist coverage'
    gap=wool-linen
    assert gap.min()>.0005, f'Linen breaks through bodice: clearance {gap.min()*1000:.2f} mm at {xy[gap.argmin()]}'
    print(f'Packed front waist clearance: {gap.min()*1000:.2f} mm minimum over {len(xy)} rays')


def verify(before,after,style='mara_stage'):
    rider=style=='mara_rider'
    old,new=map(material_blobs,(before,after));assert list(old)==list(new)
    expected={'mara_t8','mara_t9'} if rider else {'mara_t8'}
    assert {k for k in old if old[k]!=new[k]}==expected, 'Unexpected modified material'
    a,b=map(head_vertices,(before,after));assert len(a)==len(b)>1000
    # Grounding on the new platform soles may translate world Y by a constant.
    mask=a['p'][:,1]>1.38
    np.testing.assert_array_equal(a['uv'],b['uv'])
    if rider:
        check_bodice(after)
        # The rider deliberately reshapes the orbits, nose and cheeks. Their source
        # loops and atlas registration must survive, with the scalp still fixed.
        d=b['p'].astype(float)-a['p']; d-=np.median(d[a['p'][:,1]>1.55],axis=0)
        assert .002 < np.max(np.linalg.norm(d,axis=1)) < .011
        assert np.max(np.linalg.norm(d[a['p'][:,1]>1.55],axis=1)) < 1e-5
        assert np.any(a['n'][mask]!=b['n'][mask]), 'portrait planes were not cooked'
    else:
        np.testing.assert_array_equal(a['n'][mask],b['n'][mask])
        np.testing.assert_array_equal(a['p'][mask][:,[0,2]],b['p'][mask][:,[0,2]])
        assert np.ptp((a['p'][mask]-b['p'][mask])[:,1])<2.e-6
    rigs=[json.loads((d/'rig.json').read_text()) for d in (before,after)]
    def body_controls(r):return [(p['name'],p['parent'],p.get('soft')) for p in r['parts'] if not p['name'].startswith('cloth_')]
    for name in ['mara','mara_lod1','mara_lod2']:
        assert body_controls(rigs[0][name])==body_controls(rigs[1][name])
    with np.load(Path(__file__).with_name(style+'.npz'),allow_pickle=False) as f:
        assert len(f.files)>30 and not any('scarf' in k for k in f)
        for k in f:
            a=f[k];assert np.isfinite(a).all(),k
            if k.endswith('_v'):
                assert a.shape[1]==9,k
                np.testing.assert_allclose(np.linalg.norm(a[:,3:6],axis=1),1,atol=2e-5,err_msg=k)
    print(style, 'original head UVs, rig controls and atlas slots; changed:', sorted(expected))

if __name__=='__main__':verify(Path(sys.argv[1]),Path(sys.argv[2]),*sys.argv[3:])

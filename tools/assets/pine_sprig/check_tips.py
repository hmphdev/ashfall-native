"""CPU-only pine regression test. Measure bark tips to *opaque* sprigs, not card bounds.
Usage: python check_tips.py app/src/main/assets (NumPy, SciPy, texture2ddecoder).
"""
import sys
from pathlib import Path
import numpy as np
from scipy.spatial import cKDTree
import texture2ddecoder
from refit import paths, MAT  # also puts the shared asset tools on sys.path
from merge_pak import read_texture_header, read_mesh_pak


def gaps(mesh, layer, alpha, tips):
    n=alpha.shape[0]; v=mesh['verts']; t=mesh['idx'].reshape(-1,3)
    t=t[v['layer'][t[:,0]]==layer]
    # Barycentric sampling at 1/64 triangle increments; even a single far card
    # is several metres long. Not a measure of on-screen coverage or frame cost.
    w=np.array([(i/64,j/64,1-(i+j)/64) for i in range(65) for j in range(65-i)])
    cloud=[]
    for tri in np.array_split(t,12):
        uv=np.floor((w@v['uv'][tri])*n).astype(int)%n
        cover=alpha[uv[:,:,1],uv[:,:,0]]>=128
        cloud.append((w@v['p'][tri])[cover])
    return cKDTree(np.vstack(cloud)).query(tips)[0]


def check(directory):
    tex=directory/'pine_sprig.pak'; header=read_texture_header(tex); n=header['size']; layer=header['entries'][0]; assert layer['name']==MAT
    o=layer['ao']; pixels=texture2ddecoder.decode_etc2a8(tex.read_bytes()[o:o+n*n],n,n)
    alpha=np.frombuffer(pixels,dtype=np.uint8).reshape(n,n,4)[:,:,3]
    old=read_mesh_pak(directory/'tree_meshes.pak'); new=read_mesh_pak(directory/'pine_boughs.pak'); assert new['names']==[MAT]
    src=next(m for m in old['meshes'] if m['name']=='af_pine_0'); tips=np.stack([path[-1] for path in paths(src,old['names'])]); assert len(tips)==61
    before=gaps(src,old['names'].index(MAT),alpha,tips)
    for m in new['meshes']:
        after=gaps(m,0,alpha,tips); print(f"{m['name']}: median {np.median(after)*100:.1f} cm; p90 {np.quantile(after,.90)*100:.1f} cm (old full: {np.median(before)*100:.1f} cm median)")
        assert np.quantile(after,.90)<.06, m['name']

if __name__=='__main__': check(Path(sys.argv[1]))

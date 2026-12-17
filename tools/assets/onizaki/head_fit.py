"""Seat the source face, scalp, eyes and mouth together under the retained hairstyles."""
from pathlib import Path

import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.spatial import cKDTree
import rig


def _ramp(x):
    q = np.clip(x, 0., 1.)
    return q*q*(3-2*q)


def head_primitives(v, body):
    with np.load(Path(__file__).with_name('base.npz'), allow_pickle=False) as src:
        mt = src['material_name'].tolist().index('Head Skin')
        take, idx = np.unique(src['i'][src['material']==mt].ravel(),return_inverse=True)
        tri = idx.reshape(-1,3); p = src['p'][take].astype(float)
        ids = src['source_vertex'][take]; n = src['n'][take].astype(float)
        uv = src['uv'][take].astype(float); uv[:,1]=1-uv[:,1]
        # Authored relative keys, applied to the actual shape and its overlays,
        # not approximated by flattening the head or scaling its eyelids separately.
        for key,w in [('Eye Shape Tight',.78),('Eye Edge Lift',.63),('Eye Bottom Lift',.37),('Jaw Width',-.20)]:
            k = src['shape_name'].tolist().index(key)
            p += w*src['shape_delta'][k,take]
    by = p[:,1].copy()
    scale = np.array([.775,.833,.79]); p *= scale; p += [0,1.443-1.744*scale[1],-.012]
    # Neck/body meet at twelve original vertices. Interpolate their exact
    # offsets AND rig weights across the lower neck; keep the jaw head-rigid.
    _,h,b = np.intersect1d(ids,body['source_vertex'],return_indices=True)
    if len(h)!=12: raise ValueError(f'Expected one original neck ring, found {len(h)}')
    dist,k = cKDTree(p[h]).query(p,k=4)
    coeff = 1 / np.maximum(dist,1e-8)**3; coeff /= coeff.sum(1,keepdims=True)
    near = (1-_ramp((by-1.5993)/.046))[:,None]
    p += near * np.einsum('ij,ijk->ik',coeff,(body['pos'][b]-p[h])[k])
    pal = body['skin_joints']; head = pal.index(v.bones['head'])
    ring = np.zeros((len(b),len(pal)))
    np.add.at(ring,(np.arange(len(b))[:,None],body['joints'][b]),body['weights'][b])
    dense = near*np.einsum('ij,ijk->ik',coeff,ring[k]);dense[:,head]+=1-near[:,0]
    joints=np.argsort(-dense,axis=1,kind='stable')[:,:4];weights=np.take_along_axis(dense,joints,axis=1)
    weights/=weights.sum(1,keepdims=True)
    for sid,bi in zip(ids[h],b):
        seam = ids == sid
        p[seam],joints[seam],weights[seam] = body['pos'][bi],body['joints'][bi],body['weights'][bi]
    n=n/scale; n/=np.maximum(np.linalg.norm(n,axis=1,keepdims=True),1e-9)
    # The main connected component is the head surface, including eye sockets
    # and the neck. Every disconnected lash, iris, tooth and lip is retained,
    # with its original split normals and UV set, without a second ink shell.
    verts,inv = np.unique(ids,return_inverse=True); src_tri=inv[tri]
    edges=coo_matrix((np.ones(src_tri.size),(src_tri.ravel(),src_tri[:,[1,2,0]].ravel())),shape=(len(verts),)*2)
    _,cc=connected_components(edges,directed=False); components=cc[src_tri[:,0]]
    outer=components==np.bincount(components).argmax()
    if min(outer.sum(), (~outer).sum())<100: raise ValueError('Head surface / detail split failed')
    node=np.asarray(pal)[joints];head_w=(weights*np.isin(node,v.subtree(v.bones['head']))).sum(1)
    body_w=(weights*np.isin(node,v.subtree(v.bones['chest']))).sum(1)
    prims=[]
    for is_detail,mask in [(False,outer),(True,~outer)]:
        use, idx=np.unique(tri[mask].ravel(),return_inverse=True)
        pr=dict(mesh='OnizakiHead',mat='Face_Detail' if is_detail else 'Face_Onizaki',tex=9,targets={},
                face_detail=is_detail,outline_width=0. if is_detail else .75,pos=p[use],nrm=n[use],uv=uv[use],
                idx=idx.ravel(),joints=joints[use],weights=weights[use],skin_joints=pal,ibm=body['ibm'],
                head_w=head_w[use],body_w=body_w[use],source_vertex=ids[use])
        if is_detail:
            # Separate eyelash UV island in Character_Face, before atlas packing.
            pr['lashes'] = (uv[use, 0] < .219) & (uv[use, 1] < .205)
        pr['part']=rig.prim_parts(v,pr);prims.append(pr)
    return prims

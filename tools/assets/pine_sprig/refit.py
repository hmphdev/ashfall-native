#!/usr/bin/env python3
"""Refit the existing needle atlas to the actual living pine limbs. No new texture."""
from pathlib import Path
import sys
import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import common
from merge_pak import read_mesh_pak

UP=np.array([0.,1.,0.]); MAT='pine_sprig'

def unit(a): return a/np.linalg.norm(a)

def paths(mesh,names):
    v=mesh['verts']; t=mesh['idx'].reshape(-1,3)
    t=t[v['layer'][t[:,0]]==names.index('bark_pine')]
    # UV.v is arc length along a woody limb. The four vertices of each ring retain
    # that value even when the exporter splits them by material, face normal or UV.
    p,inv=np.unique(v['p'][t].reshape(-1,3),axis=0,return_inverse=True); f=inv.reshape(-1,3)
    g=coo_matrix((np.ones(f.size,'B'),(f.ravel(),np.roll(f,1,axis=1).ravel())),shape=(len(p),)*2)
    count,l=connected_components(g,directed=False); limbs=[]; trunks=0
    for i in range(count):
        if sum(l==i)>20: trunks+=1; continue
        ids=t[l[f[:,0]]==i].ravel(); vv=v[ids]; rows=[]
        for u in np.unique(vv['uv'][:,1]):
            ring=np.unique(vv['p'][vv['uv'][:,1]==u],axis=0)
            if len(ring)==4: rows.append(ring.mean(axis=0,dtype='d'))
        assert len(rows)==4; limbs.append(np.array(rows))
    assert len(limbs)==61 and trunks==1
    return sorted(limbs,key=lambda path:tuple(path[0])+tuple(path[-1]))

def existing(mesh, names, keep):
    v=mesh['verts']; t=mesh['idx'].reshape(-1,3)
    t=t[(v['layer'][t[:,0]]==names.index(MAT)) & keep(v,t)]
    ids,idx=np.unique(t,return_inverse=True); verts=v[ids].copy(); verts['layer']=0
    return verts,idx.ravel().astype('<u4')

def sections(mesh,path,k,tier):
    direction=unit((path[-1]-path[0])*[1,0,1]); side=np.cross(direction,UP)
    L=np.linalg.norm((path[-1]-path[0])*[1,0,1]); hand=(-1)**k
    def axis(t):
        j=max(0,min(2,int(t*3))); return path[j]+(path[j+1]-path[j])*(t*3-j)
    def spray(a,b,offset,span,primary):
        # Hang from the axis instead of floating a flat strip above it. The crease
        # follows the wood; tips extend past its end by more than the atlas gutter.
        along=[0,.52,1] if primary and tier==0 else [0,1]
        split=primary and tier<2; across=[-1,0,1] if split else [-1,1]
        pts=[]; normals=[]; uvs=[]; colors=[]; winds=[]; ids=[]
        turn=unit(direction*(b-a)+side*offset); wing=np.cross(turn,UP)
        for j,t in enumerate(along):
            p=axis(a+(b-a)*t)+side*offset*L*t+UP*L*((.025 if primary else .012)-(.028 if primary else .105)*t*t)
            if primary and tier>0:
                # Two-row LODs interpolate a straight chord. Seat that chord on the
                # last wood ring rather than passing below the bend of the bough.
                end_t=(1-a)/(b-a)
                chord=(axis(a)+UP*L*.025)*(1-end_t)+(axis(b)-UP*L*.003)*end_t
                p[1]+=(path[-1,1]-chord[1])*t/end_t
            if not primary: p+=direction*(.04*L*np.sin(np.pi*t))
            for s in across:
                # A shallow tent, not one plane. At distance use a pitched card so
                # upper and lower branches don't all disappear at the same angle.
                width=span*L*(.66+.34*np.sin(np.pi*(.20+.74*t)))
                fall=(abs(s)*(.34+.25*t) if split else s*(.44*hand if primary else .63*np.sign(offset)))
                pts.append(p + wing*(s*width) - UP*width*fall)
                normals.append(unit(direction*.36 + UP*(.70-.18*t) + wing*s*.63))
                uvs.append((t,.35+.34*s)); shade=(.73+.20*t if primary else .83+.16*t) + .018*np.sin(k*3.4)
                colors.append(np.array([1.01,.99,.92])*shade); winds.append(.19+.38*t)
            if j:
                for i in range(len(across)-1):
                    n=(j-1)*len(across)+i; m=n+len(across); ids.extend([n,m,n+1,n+1,m,m+1])
        mesh.add(pts,np.array(normals),uvs,ids,MAT,color=colors,wind=winds,rough=.94)
    spray(.11,1.20,.018*hand,.50 if tier<2 else .60,True)
    if tier<2:
        spray(.32,1.01,.31*hand,.34,False)
        if tier==0 or k%2==0: spray(.44,1.06,-.29*hand,.32,False)
        if tier==0: spray(.63,1.24,-.07*hand,.26,False)

def bake(src,dest):
    p=read_mesh_pak(src); orig={r['name']:r for r in p['meshes']}; names=p['names']; limbs=paths(orig['af_pine_0'],names)
    out=[]; levels=['','mid_','far_']
    for tier,suffix in enumerate(levels):
        m=common.Mesh('study_pine_'+suffix+'0'); m.layer_index(MAT)
        # A light interior skirt gives each whorl volume behind the real fingers.
        # Reuse already-coarsened rings to spend the vertex budget at the outside.
        sk,si=existing(orig['af_pine_'+levels[min(2,tier+1)]+'0'],names,lambda v,t: (v['uv'][t,1]>.73).all(axis=1))
        # The outer fingers define the edge; bring the skirt slightly inside them.
        skirt_edge=(sk['uv'][:,1]-.745)/.25
        sk['p'][:,::2]*=(1-.085*skirt_edge[:,None]);sk['p'][:,1]+=.085*skirt_edge
        sk['c'][:,:3]=np.clip(sk['c'][:,:3]*np.array([1.00,.90,.78]),0,255)
        m.parts.append((sk,si))
        # The uppermost narrow spire has no horizontal extent; keep the three
        # crossed vertical cards. All boughs stop well below the tip of the spire.
        old=orig['af_pine_'+suffix+'0'];top=old['hi'][1]
        tv,ti=existing(old,names,lambda v,t: (v['uv'][t,1]<.72).all(axis=1)&(v['p'][t,1]>.81*top).all(axis=1)&(np.ptp(v['p'][t,1],axis=1)>.055*top))
        assert len(si)>0 and len(ti)//3==(12 if tier==0 else 6)
        m.parts.append((tv,ti))
        for k,path in enumerate(limbs): sections(m,path,k,tier)
        v,_=m.merged(); src_tri=old['idx'].reshape(-1,3); old_n=np.count_nonzero(old['verts']['layer'][src_tri[:,0]]==names.index(MAT));assert m.tris()<=old_n,(m.name,m.tris(),old_n)
        assert np.isfinite(v['p']).all() and np.max(v['p'][:,1])<=top+.01 and np.min(v['p'][:,1])>0
        print(f'{m.name}: {len(limbs)} wood-anchored boughs, {m.tris()} vs {old_n} needle triangles');out.append(m)
    Path(dest).parent.mkdir(parents=True,exist_ok=True);common.write_mesh_pak(Path(dest),out)

if __name__=='__main__': bake(*sys.argv[1:])

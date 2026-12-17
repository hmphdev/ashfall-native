"""Mara's tailored base and opaque stockings, cut on her actual Onizaki surface.

Each source triangle belongs to one material. At a hem we interpolate its
crossings, including UVs and weights, rather than leaving a second skin shell.
"""
from copy import copy
import numpy as np
from PIL import Image


def silhouette(p):
    x,y,z = p.T
    ax = abs(x); sign = np.sign(x)
    bell = lambda centre,width: np.exp(-((y-centre)/width)**2)
    hip = .050*bell(.876,.087); waist = .122*bell(1.045,.086)
    # Below the crotch, shape around each femur, not the midline. Do not
    # translate either knee, any weight, or the skeleton to fake a wider pose.
    leg = .08*bell(.748,.095) - .038*bell(.52,.070)
    dx = x*(hip-waist) + (x - sign*.077*np.clip((.85-y)/.10,0,1))*leg
    dz = (z-.014)*(hip*.8-waist*.55+leg*.7)
    # Stop below the shoulders and above the shafts: the neck seam, all ten
    # fingers, ankle anchors and original face keep the exact same bind points.
    fade=np.clip((1.206-y)/.060,0,1)*np.clip((y-.27)/.05,0,1)
    return p + fade[:,None]*np.column_stack((dx,np.zeros_like(x),dz))


def fitted(v):
    new = copy(v); new.prims = list(v.prims)
    k=next(k for k,pr in enumerate(new.prims) if pr['mat'].startswith('Body'))
    b=dict(new.prims[k]); p=b['pos']; h=.00005
    # Push normals by the inverse transpose of the smooth shaping map. UV,
    # skin joints, part indices and all non-body primitives remain identical.
    J=np.stack([(silhouette(p+a*h)-silhouette(p-a*h))/(2*h) for a in np.eye(3)],axis=2)
    n=np.einsum('nij,ni->nj',np.linalg.inv(J),b['nrm'])
    b['pos']=silhouette(p);b['nrm']=n/np.maximum(np.linalg.norm(n,axis=1,keepdims=True),1e-12)
    new.prims[k]=b
    return new


# Two material swatches in the retired iris area of Mara's private hair atlas.
# The hair paint and its filtering gutter occupy rows 0..112 of 512.
SUIT=(.280,.645); HOSE=(.684,.981)


def cloth_atlas(image):
    im=image.copy(); w,h=im.size
    for rows,stocking in [(SUIT,False),(HOSE,True)]:
        lo,hi=[round(v*h) for v in rows]; gutter=6
        t=np.clip((np.arange(lo-gutter,hi+gutter+1)[:,None]-lo)/(hi-lo),0.,1.)
        u=(np.arange(w)[None,:]+.5)/w; a=(u-.5)*2*np.pi
        def color(hx):return np.frombuffer(bytes.fromhex(hx),np.uint8)
        if stocking:
            # Broad charcoal front, muted plum outer leg and an oxblood welt.
            f=(.5+.5*np.cos(a-.32))**2
            c=color('373043')*(1-f[...,None])+color('605463')*f[...,None]
            edge=np.exp(-((abs(a-.12)-1.35)/.035)**2)
            c=c+edge[...,None]*[32,25,24]
            band=(1/(1+np.exp(np.clip((t-.064)/.006,-50,50))))[...,None]; c=c*(1-band)+color('322939')*band
            stroke=np.exp(-((t-.069)/.004)**2);c=c+stroke[...,None]*[54,32,32]
        else:
            # Two inset princess seams follow the front panel into the waist;
            # satin centre and low-lustre side panels, not a flat black swimsuit.
            seam=.73+.19*np.cos(2*np.pi*(t+.05)); d=abs(a)-seam
            panel=(1/(1+np.exp(np.clip(d/.05,-50,50))))[...,None]
            c=color('342d42')*(1-panel)+color('52405a')*panel
            c=c+np.exp(-(d/.024)**2)[...,None]*[91,59,47]
            c=c+np.exp(-((abs(a)-2.35)/.030)**2)[...,None]*[44,32,39]
            c=c+np.exp(-(a/.022)**2)[...,None]*[62,45,48]
        weave=(1.6*np.cos(2*np.pi*48*u)+.9*np.cos(2*np.pi*65*t))[...,None]
        im.paste(Image.fromarray(np.clip(c+weave,0,255).astype(np.uint8)),(0,lo-gutter))
    return im


def cuts(bind):
    x,y,z=bind.T; ax=abs(x)
    # Neckline falls slightly towards the front; below the armscye the base is
    # continuous into boyshorts. Use original bind x so neither hand is painted.
    shoulder=np.clip((ax-.059)/.083,0,1); shoulder*=shoulder*(3-2*shoulder)
    neckline=1.302-.086*shoulder-.044*np.clip((z+.012)/.089,0,1)
    suit=np.minimum(y-(.779+.009*np.cos(x*22)),neckline-y)
    hose=.716-.009*np.cos(x*28)-y
    return np.column_stack((suit,hose))


def _pieces(tri, field):
    """Clip triangles to the positive side of every column of field."""
    d=field.reshape(len(field),-1)[tri]; keep=d>=0; full=keep.all(axis=(1,2)); eye=np.eye(3)
    alltri=[tri[full]]; allw=[np.broadcast_to(eye,(full.sum(),3,3))]
    # A long lateral thigh triangle can cross both garment hems. Clip those
    # in succession, using barycentric coordinates of the ORIGINAL corners.
    edge=keep.any(axis=1).all(axis=1)&~full; tt=[];ww=[]
    for ids,planes in zip(tri[edge],d[edge]):
        poly=list(eye)
        for plane in planes.T:
            new=[]
            for j,q in enumerate(poly):
                a=poly[j-1]; fa,fb=a@plane,q@plane
                if (fa>=0)!=(fb>=0):
                    t=fa/(fa-fb);new.append(a*(1-t)+q*t)
                if fb>=0:new.append(q)
            poly=new
        for j in range(1,len(poly)-1):tt.append(ids);ww.append([poly[0],poly[j],poly[j+1]])
    if tt: alltri.append(np.asarray(tt));allw.append(np.asarray(ww))
    return np.concatenate(alltri),np.concatenate(allw)


def emit_body(out, pr, P,N, lname,skin, fabric_name,fabric,rider=False):
    b=pr['pos']; tri=pr['idx'].reshape(-1,3)
    if rider:
        from . import rider_cloth
        field=rider_cloth.cuts(b)
    else: field=cuts(b)
    # Stockings and shorts are disjoint; the intervening skin is clipped at
    # both hems, including on triangles with no original vertex in that strip.
    visible=b[:,1]>.147  # shins terminate well inside the boot shafts
    for material,f in [('suit',field[:,0]),('hose',field[:,1]),('skin',-field)]:
        if rider and material=='skin':
            # The linen and joined hose share an internal waist cut. Skin is
            # only above the neckline; do not create degenerate skin along the join.
            f=np.column_stack((-field[:,0],b[:,1]-1.0))
        sel,W=_pieces(tri[visible[tri].any(1)],f)
        def mix(a):return np.einsum('tik,tkd->tid',W,a[sel])
        p=mix(P);n=mix(N);n/=np.maximum(np.linalg.norm(n,axis=2,keepdims=True),1e-10)
        bind=mix(b); x,y,z=bind.transpose(2,0,1)
        if material=='skin':uv=mix(pr['uv']);layer,img=lname,skin
        else:
            suit=material=='suit';rows=SUIT if suit else HOSE
            # Shorts and torso share the outer panel; stockings turn about each
            # shin's own axis. Keep triangles crossing the rear UV seam local.
            cx=0 if suit else np.sign(x.mean(1))[:,None]*.077
            cz=np.interp(y,[.15,.40,.52,.72,.87,1.04,1.22,1.32],[-.037,-.040,-.008,-.002,0,.020,.012,-.028])
            u=np.arctan2(x-cx,z-cz)/(2*np.pi)+.5
            seam=np.ptp(u,axis=1)>.5;u+=seam[:,None]&(u<.5)
            t=np.clip((1.30-y)/.53 if suit else (.72-y)/.58,0,1)
            uv=np.stack((u,rows[0]+t*(rows[1]-rows[0])),axis=2);layer,img=fabric_name,fabric
        part=pr['part'][np.take_along_axis(sel,W.argmax(2),axis=1)]
        # Deduplicate generated corners before packing; include UV and part so
        # split source seams and animation boundaries survive decimation.
        attrs=np.concatenate((p,n,uv,mix(pr['head_w'][:,None]),mix(pr['body_w'][:,None]),part[:,:,None]),axis=2)
        _,ix,idx=np.unique(np.round(attrs.reshape(-1,11),8),axis=0,return_index=True,return_inverse=True)
        a=attrs.reshape(-1,11)[ix];out.emit(a[:,:3].copy(),a[:,3:6].copy(),a[:,6:8],idx.ravel(),layer,img,'#ffffff',a[:,8],True,
                 body_w=a[:,9],part=a[:,10].astype(np.uint8),claim=True,rough={'skin':1.,'suit':.94 if rider else .66,'hose':.94 if rider else .83}[material])

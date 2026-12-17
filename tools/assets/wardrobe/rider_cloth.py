"""Pigment and microsurface for linen, fulled wool and worn hide. All swatches
stay in Mara's private 512² strand atlas, away from portrait and hair UVs."""
import numpy as np
from PIL import Image
from .stage_suit import SUIT, HOSE


GRAIN=(.234,.263)
PALETTE=dict(oxblood='#853e43',rose='#ae6252',plum='#69535c',ink='#434449',ivory='#dfcfac',
             brass='#c39959',leather='#75513a',sole='#463629',wool='#71665c',binding='#b79769')
ROUGH=dict(oxblood=.96,rose=.92,plum=.95,ink=.91,ivory=.91,brass=.39,leather=.61,sole=.88,wool=.97,binding=.85)


def _grain(w,y,n):
    # Taper yarn at each crossing. No white regular grid in the lower mips.
    u=(np.arange(w)[None,:]+.5)/w
    t=(np.arange(n)[:,None]+.5)/max(1,n)
    warp=np.cos(2*np.pi*(37*u+.19*np.sin(2*np.pi*(2*u+t))))
    weft=np.cos(2*np.pi*(3*t+.09*np.sin(2*np.pi*(3*u-t))))
    slub=np.sin(2*np.pi*(6*u+.21*np.sin(2*np.pi*t)))**5
    return .461*warp+.31*weft+.22*warp*weft+.17*slub


def atlas(im):
    out=im.copy();w,h=out.size
    for rows,pigment,amp in [(GRAIN,[240,237,232],9),(SUIT,[207,190,158],9),(HOSE,[80,75,74],7)]:
        lo,hi=[round(q*h) for q in rows];pad=2 if rows==GRAIN else 5
        grain=_grain(w,lo,hi-lo+1)
        rgb=np.array(pigment)+amp*grain[:,:,None]
        tile=np.pad(np.uint8(np.clip(rgb,0,255)),((pad,pad),(0,0),(0,0)),mode='edge')
        out.paste(Image.fromarray(tile),(0,lo-pad))
    return out


def surface(layer):
    h,w=layer.alpha.shape
    for rows in (GRAIN,SUIT,HOSE):
        lo,hi=[round(q*h) for q in rows];g=_grain(w,lo,hi-lo+1)
        layer.alpha[lo:hi+1]=np.clip(.97+.028*g,.90,1)
        layer.normal[lo:hi+1,:,0]=-.038*(np.roll(g,-1,axis=1)-np.roll(g,1,axis=1))
        layer.normal[lo:hi+1,:,1]=-.031*np.gradient(g,axis=0)


def mapped_uv(uv):
    # DCC seams carry split vertices. Maintain a continuous horizontal phase
    # on each piece instead of wrapping a material strip per vertex.
    return np.column_stack((uv[:,0],GRAIN[0]+.002+np.clip(uv[:,1],0,1)*(GRAIN[1]-GRAIN[0]-.004)))


def front_depth(triangles,xy):
    """Frontmost triangle Z at projected XY points; -inf if no triangle covers one."""
    a,b,c=triangles.transpose(1,0,2); ab=b-a; ac=c-a
    det=ab[:,0]*ac[:,1]-ab[:,1]*ac[:,0]
    keep=abs(det)>1e-10; a,ab,ac,det=(t[keep] for t in (a,ab,ac,det))
    result=np.full(len(xy),-np.inf)
    if len(det):
        for i,(x,y) in enumerate(xy):
            dx=x-a[:,0];dy=y-a[:,1]
            u=(dx*ac[:,1]-dy*ac[:,0])/det; w=(dy*ab[:,0]-dx*ab[:,1])/det
            hits=(u>=-1e-8)&(w>=-1e-8)&(u+w<=1+1e-8)
            if hits.any():result[i]=np.max((a[:,2]+u*ab[:,2]+w*ac[:,2])[hits])
    return result


def cuts(p):
    x,y,z=p.T
    # The linen underdress and full wool hose meet underneath the skirt. The
    # knee and thigh remain covered through the split even in a walking pose.
    armscye=np.clip((abs(x)-.07)/.080,0,1)
    neck=1.322-.080*armscye-.039*np.clip((z+.018)/.082,0,1)
    seam=.861
    return np.column_stack((np.minimum(y-seam,neck-y),seam-y))

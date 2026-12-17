"""Medieval Mara: fit and light the same Onizaki portrait, not a second head.
A smooth bind-space map is shared by the skin, eye sockets, lashes and the iris.
Units: metres. +Z faces forward; the neck ring and scalp are outside the map.
"""
from copy import copy
import numpy as np


def ramp(x):
    t=np.clip(x,0.,1.);return t*t*(3.-2.*t)


def shape(p):
    x,y,z=p.T; ax=abs(x);side=np.sign(x)
    front=ramp((z-.014)/.040)*ramp((y-1.348)/.026)*ramp((1.525-y)/.031)
    orbit=(ramp((ax-.009)/.013)*ramp((.083-ax)/.019)*ramp((y-1.406)/.027)*ramp((1.497-y)/.022))
    # Compress the whole orbit about its centre, keeping the two-dimensional eye
    # painting, lid line and raised catchlights registered in the three-quarter view.
    dx=-.115*(ax-.041)*side*orbit
    dy=-.175*(y-1.444)*orbit
    bridge=np.exp(-(x/.010)**2-((y-1.425)/.022)**2)
    nose=np.exp(-(x/.012)**2-((y-1.410)/.009)**2)
    cheek=np.exp(-((ax-.050)/.020)**2-((y-1.415)/.015)**2)
    jaw=np.exp(-((ax-.028)/.026)**2-((y-1.369)/.012)**2)
    mouth=np.exp(-(x/.021)**2-((y-1.387)/.008)**2)
    dx+=.0019*side*jaw;dy-=.0014*jaw
    dz=.0027*bridge+.0039*nose+.0019*cheek+.0012*mouth
    return p+front[:,None]*np.column_stack((dx,dy,dz))


def fitted(v):
    new=copy(v); new.prims=[]
    for src in v.prims:
        if src['mesh']!='OnizakiHead':new.prims.append(src);continue
        pr=dict(src);p=src['pos']; h=.000030
        J=np.stack([(shape(p+h*a)-shape(p-h*a))/(2*h) for a in np.eye(3)],axis=2)
        n=np.einsum('nij,ni->nj',np.linalg.inv(J),src['nrm'])
        pr['pos']=shape(p);pr['nrm']=n/np.maximum(np.linalg.norm(n,axis=1,keepdims=True),1e-9)
        new.prims.append(pr)
    return new


def complexion(p):
    x,y,z=p.T; a=abs(x);front=ramp((z-.024)/.041)
    cheek=np.exp(-((a-.047)/.025)**2-((y-1.413)/.016)**2)
    socket=np.exp(-((a-.040)/.023)**2-((y-1.457)/.011)**2)
    nose=np.exp(-(x/.012)**2-((y-1.410)/.010)**2)
    lip=np.exp(-(x/.016)**4-((y-1.387)/.0035)**2)
    return 1-front[:,None]*(cheek[:,None]*[.012,.084,.074]+socket[:,None]*[.056,.084,.071]
                            +nose[:,None]*[.013,.090,.077]+lip[:,None]*[.035,.235,.170])


def support(p,detail):
    """Strength of the sky-facing lighting normal, not a replacement for the geometric normal."""
    x,y,z=p.T;front=ramp((z-.008)/.046)*ramp((y-1.358)/.037)
    # Reserve more of the actual surface normal around the bridge, cheek and
    # lips. The old all-up normal erased their shape in front daylight.
    nose=np.exp(-(x/.017)**2-((y-1.419)/.026)**2)
    cheek=np.exp(-((abs(x)-.048)/.022)**2-((y-1.417)/.022)**2)
    if detail:return .46+front*.07
    return front*(.48-.25*nose-.14*cheek)

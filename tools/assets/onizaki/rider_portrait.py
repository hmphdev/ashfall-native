"""Shared fit and lighting from Mara's Onizaki rider portrait.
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


def fit_fringe(pr, p):
    """Ease the stock Twist fringe over the slightly fuller Onizaki forehead."""
    x, y, z = p.T
    p[:, 2] += .004*ramp((z-.022)/.032)*ramp((y-1.455)/.035)*ramp((1.6-y)/.04)


def express(p, morph, lashes=None):
    """Translate Twist expression cues to the fitted head, including its overlays.

    The source has no expression keys. Work on the per-actor copy in bind space,
    not the cached head. The neck seam and scalp are outside these fields.
    """
    x, y, z = p.T.copy()
    a = abs(x)
    front = ramp((z-.020)/.028)
    joy = morph.get('Fcl_ALL_Joy', 0.)
    smile = joy + morph.get('Fcl_MTH_Fun', 0.) - morph.get('Fcl_MTH_Angry', 0.)
    mouth = front*np.exp(-((y-1.387)/.017)**2-(x/.026)**4)
    p[:, 1] += .005*smile*mouth*np.minimum((x/.014)**2, 1.)
    p[:, 0] += .22*smile*mouth*x
    jaw = front*np.exp(-((y-1.383)/.034)**2)
    p[:, 0] += .095*(morph['jaw']-.32)*jaw*x

    angry = morph.get('Fcl_EYE_Angry', 0.)
    squint = .23*angry + .15*morph.get('Fcl_EYE_Natural', 0.) + .18*morph.get('Fcl_EYE_Fun', 0.)
    squint += .22*(morph['lid_plane']-.48)
    # Strong joy closes both eyes into an arc; Mika winks on her right only.
    closed = np.maximum(ramp((joy-.47)/.34), morph.get('Fcl_EYE_Joy_R', 0.)*(x < 0))
    squint = (squint+.22*joy)*(1-closed) + .96*closed
    orbit = front*ramp((a-.006)/.011)*ramp((.083-a)/.016)*ramp((y-1.400)/.023)*ramp((1.482-y)/.021)
    arch = .005 - .004*np.minimum(((a-.041)/.022)**2, 1.)
    p[:, 1] += orbit*(squint*(1.444-y) + .14*angry*(a-.041) + arch*closed)
    if lashes is not None:
        # The lid closes to a line, but the ink ribbon must retain thickness.
        # Use the original lash island only, not the iris or the brow above it.
        stroke = closed*lashes
        p[:, 1] += .35*stroke*(y-1.453)
        p[:, 2] += .003*stroke
    brow = morph.get('Fcl_BRW_Angry', 0.) - morph.get('Fcl_BRW_Sorrow', 0.)
    arc = front*ramp((a-.006)/.013)*np.exp(-((y-1.478)/.009)**2)
    p[:, 1] += arc*(.28*brow*(a-.045) + .003*(joy+morph.get('Fcl_BRW_Joy', 0.)))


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

"""Grow leaf-only boughs in the coordinate system of the actual shipped branch tips."""
from dataclasses import dataclass
import math
import random

import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components

import common
from sprays import MATERIAL, bez

UP = np.array([0., 1., 0.])


def unit(vec):
    return vec / np.linalg.norm(vec)


@dataclass
class Anchor:
    center: np.ndarray
    axes: np.ndarray
    limb: np.ndarray


def anchors(mesh, names, variant):
    """Weld only for topology identification. Don't rely on object/triangle output order."""
    v = mesh['verts']
    triangles = mesh['idx'].reshape(-1,3)
    material = v['layer'][triangles]
    if not (material == material[:,:1]).all():
        raise ValueError('mixed-layer source triangle')
    foliage = material[:,0] == names.index('anime_leaf_clump')
    pos = v['p'][triangles].astype(np.float64)
    bark = pos[material[:,0] == names.index('bark_oak_surplus')]
    points, inv = np.unique(pos[foliage].reshape(-1,3),axis=0,return_inverse=True)
    f = inv.reshape(-1,3)
    i, j = f.ravel(), np.roll(f,1,axis=1).ravel()
    graph = coo_matrix((np.ones(len(i),np.uint8),(i,j)),shape=(len(points),)*2)
    count, labels = connected_components(graph,directed=False)
    ntri = np.bincount(labels[f[:,0]],minlength=count)
    faces = [points[labels==k] for k in range(count)]
    cores = [p for p,n in zip(faces,ntri) if len(p)==12 and n==20]
    cards = np.array([p.mean(0) for p,n in zip(faces,ntri) if len(p)==9 and n==8])
    if len(cores) != (16,12)[variant] or len(cards) != 20*len(cores):
        raise ValueError(f"{mesh['name']}: expected full-detail reference oak foliage")
    result = []
    for core in cores:
        # Each irregular icosahedron retains four vertices on each median plane.
        center = np.median(core,axis=0)
        approx = np.ptp(core,axis=0) / (2*.72*.85065)
        q = (cards-center)/approx
        ring = cards[(abs(q[:,1]-.025)<.003) & (abs(np.linalg.norm(q[:,::2],axis=1)-.72)<.045)]
        if len(ring)!=8:
            raise ValueError('could not recover the eight old outer card centers')
        # The ring samples cos/sin at eight equal steps: RMS recovers rx,rz independent of phase.
        axes = np.sqrt(np.mean((ring-center)**2,axis=0)) * (math.sqrt(2)/.72,40,math.sqrt(2)/.72)
        dist = np.linalg.norm(bark-center,axis=-1)
        end = dist < dist.min()*1.01
        tube = bark[end.any(axis=1)]
        begin = np.unique(tube[~end[end.any(axis=1)]],axis=0)
        tip = np.unique(bark[end],axis=0)
        if len(begin)!=6 or len(tip)!=6 or np.linalg.norm(tip.mean(0)-center)>1.e-4:
            raise ValueError('core center is not seated on a terminal bark hexagon')
        result.append(Anchor(center, axes, unit(center-begin.mean(0))))
    return sorted(result,key=lambda anchor: tuple(anchor.center))


@dataclass
class Spray:
    tile: object
    base: np.ndarray
    growth: np.ndarray
    across: np.ndarray
    camber: np.ndarray

    def at(self,x,y):
        root = self.tile.spine[0]
        # Offset at the crease is zero at the heel and crown. Linear on each side of it.
        t = (y-root.imag)/(1-root.imag)
        dip = 1-abs(2*t-1)
        return self.base+(x-root.real)*self.across+t*self.growth+dip*self.camber

    def fork(self,t):
        z = bez(*self.tile.spine,t)
        return self.at(z.real,z.imag)


def draw(mesh, anchor, tiles, seed, lod):
    """Stable armature. Parents are attached along the last section of the real limb;
    daughters start on the inked axis of a parent, rather than at its quad center.
    """
    rng = random.Random(seed)
    c, axes = anchor.center, anchor.axes
    limb = unit(anchor.limb/axes)  # work in units of this clump's three semiaxes
    fore = unit(limb*(1,0,1))
    side = np.cross(fore,UP)
    hand = rng.choice((-1,1))
    rake = rng.uniform(-.22,.22)
    fore,side = math.cos(rake)*fore+math.sin(rake)*side, -math.sin(rake)*fore+math.cos(rake)*side
    order = list(range(4)); rng.shuffle(order)
    pigment = rng.uniform(-.035,.025)
    branches = []

    def shoot(base, aim, width, rank):
        # rank controls removal of small twigs, never the RNG stream of the retained ones.
        tile = tiles[order[len(branches)%4]]
        delta = aim-base
        axis = unit(delta)
        cross = unit(np.cross(axis,UP))
        roll = rng.uniform(.22,1.17)*rng.choice((-1,1))
        cross = math.cos(roll)*cross+math.sin(roll)*np.cross(axis,cross)
        cross *= width*rng.choice((-1,1))*(1,1.08,1.14)[lod]
        # Remove the paper branch's sideways lean from its overall heading.
        travel = delta - (tile.spine[2].real-tile.spine[0].real)*cross
        ridge = unit(np.cross(cross,axis))
        if ridge[1]<0: ridge *= -1
        spr = Spray(tile,base,travel,cross, ridge*rng.uniform(.045,.117)*(lod==0))
        branches.append(spr)
        light = pigment + rng.uniform(-.055,.045)
        warm = rng.uniform(-.032,.032)
        # A mature bough has shaded interior wood and a lighter outer flush;
        # upward normals everywhere turned the whole crown into pale backlit lace.
        shelter = np.clip(.52 + .45*aim[1] + .14*np.dot(aim,fore), 0, 1)
        tint = (np.array([.935+warm,.966,.962-warm*.65])+light)*(.78+.22*shelter)
        facing = (.25+.28*shelter)*UP + .39*ridge + .45*axis + .40*unit(aim+.12*UP)
        if lod <= rank:
            rows = [0, (1+tile.spine[0].imag)*.5, 1] if lod==0 else [0,1]
            pos,nrm,uv,col,wind,tri = [],[],[],[],[],[]
            for j,y in enumerate(rows):
                for x in (0,1):
                    p = spr.at(x,y)
                    pos.append(c+p*axes)
                    nrm.append(unit(facing+.18*p+.13*(x-.5)*unit(cross)))
                    uv.append(tile.uv(x,y))
                    col.append(np.clip(tint*(.965+.035*y),0,1))
                    wind.append(.18+.36*y)
                if j:
                    a = 2*(j-1)
                    tri.extend([a,a+1,a+2,a+1,a+3,a+2])
            mesh.add(pos,np.array(nrm),uv,tri,MATERIAL,color=col,wind=wind,rough=.92)
        return spr

    # Seven ends of an uneven hand, not a ring of cards tangent to a spherical envelope.
    # Each tuple = station on the real limb, tip forward / to side / up, and leaf spread.
    fingers = [(-.84,-.32,-.84,-.03,1.05),(-.62,-.43,.84,.22,1.05),
               (-.50,.60,.64,-.26,1.08),(-.32,.48,-.76,.37,.98),
               (-.23,.18,.58,.96,1.12),(-.14,.06,-.39,1.21,1.08),(-.06,1.08,.17,.32,1.06)]
    for k,(station,x,z,h,w) in enumerate(fingers):
        base = station*limb
        aim = fore*(x+rng.uniform(-.12,.12)) + side*hand*(z+rng.uniform(-.12,.12))
        aim += UP*(h+rng.uniform(-.13,.13))
        parent = shoot(base,aim,w*rng.uniform(.85,1.13),2)
        axis = unit(aim-base)
        wing = unit(np.cross(axis,UP)) * hand*(-1)**k
        # Long side flush, opposing shorter one, then a fine tip. Coarse LODs keep all seven
        # main arms and an alternating subset of these subordinate sprays without re-seeding.
        for j,(t,splay,length) in enumerate(((.43,.81,.89),(.65,-.83,.75),(.29,-.96,.64))):
            b = parent.fork(t+rng.uniform(-.075,.075))
            direct = unit(.59*axis+wing*(splay+rng.uniform(-.16,.16))+UP*rng.uniform(-.62,.80))
            target = b+direct*length*rng.uniform(.82,1.24)
            rank = 2 if j==0 or (j==1 and k%2==0) else (1 if j==1 or k==2 else 0)
            shoot(b,target,rng.uniform(.68,.97)*length,rank)


def crowns(pak,tiles):
    by_name = {m['name']: m for m in pak['meshes']}
    records = []
    for variant in range(2):
        tips = anchors(by_name[f'af_oak_{variant}'],pak['names'],variant)
        for lod,label in enumerate(('', '_mid','_far')):
            mesh = common.Mesh(f'study_oak{label}_{variant}')
            for i,tip in enumerate(tips):
                draw(mesh,tip,tiles,18471+variant*77777+i*349,lod)
            v,idx = mesh.merged()
            records.append(dict(name=mesh.name,verts=v,idx=idx,layers=mesh.layers,lo=None,hi=None))
    return records

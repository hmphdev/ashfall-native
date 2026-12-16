"""Original flushing oak shoots. Coordinates are across/up the paper, NOT engine UVs."""
import math
import random
from dataclasses import dataclass

import numpy as np
from PIL import Image, ImageDraw
from scipy.ndimage import distance_transform_edt, gaussian_filter

import common

MATERIAL = 'trail_oak_spray'
TILE = 256
SS = 3


def bez(a, b, c, t):
    return (1-t)**2*a + 2*(1-t)*t*b + t*t*c


def unit(z):
    return z / abs(z)


def rgb(a):
    return tuple(int(v) for v in np.round(np.clip(a, 0, 255)))


class Ink:
    def __init__(self):
        self.polys = []

    def patch(self, pts, color):
        self.polys.append((np.asarray(pts), rgb(color)))

    def stroke(self, path, w0, w1, color):
        path = np.asarray(path)
        across = unit(np.gradient(path)) * 1j * np.linspace(w0, w1, len(path)) / 2
        self.patch(np.r_[path+across, (path-across)[::-1]], color)


def leaf(ink, rng, stem, direction, length, pigment):
    """A single simple leaf: short petiole, offset sinuses and rounded, forward lobes."""
    side = direction * 1j
    start = stem + direction * (.09*length)
    ink.stroke([stem-.001*direction, start+.02*length*direction], .005, .003, (127, 132, 80))
    curve = rng.uniform(-.16, .16)
    half = rng.uniform(.26, .355) * rng.uniform(.73, 1)  # foreshortened blades intermixed
    folds = rng.choice((3, 4, 4, 5))
    albedo = pigment + np.array([1, .84, .64])*rng.uniform(-12, 12)
    # Flanks are drawn separately; a soft fold and asymmetric apex break up reflected light.
    def point(x, y):
        return start + length*(direction*x + side*(curve*x*x + y))

    for s in (-1, 1):
        edge = [point(0, 0), point(.04, .043*s)]
        veins = []
        for i in range(folds):
            t = .12 + .73*(i+rng.uniform(-.12,.12))/folds
            ht = half * (math.sin(math.pi*t)**.65) * (.75 + .45*t) * rng.uniform(.89, 1.08)
            # Two quadratics form the rounded shoulder and the deep, narrow sinus below it.
            notch = point(t, s*ht*.54)
            shoulder = point(t+.08, s*ht)
            prev = edge[-1]
            edge.extend(bez(prev, point(t-.07, s*ht), shoulder, f) for f in (.25,.5,.75,1))
            edge.extend(bez(shoulder, point(t+.15, s*ht*1.02), point(t+.074, s*ht*.67), f)
                        for f in (.3,.6,1))
            veins.append((point(max(.04, t-.12), 0), notch, shoulder))
        prev = edge[-1]
        edge.extend(bez(prev, point(.98, s*half*.61), point(1, 0), f) for f in (.25,.5,.75,1))
        edge.extend(point(t, 0) for t in np.linspace(.95, 0, 12))
        color = albedo * (1.047 if s > 0 else .953)
        ink.patch(edge, color)
        for a,b,c in veins:
            ink.stroke([bez(a,b,c,t) for t in (0,.3,.6,.88)], length*.015, length*.003, color+5)
    ink.stroke([point(t,0) for t in np.linspace(0,.93,9)], length*.030, length*.005,
               albedo + (15, 14, 6))


@dataclass
class Tile:
    index: int
    # Main woody axis in normalized tile coordinates, y up (after fitting the ink into its gutter).
    spine: tuple

    def uv(self, x, y):
        return ((self.index%2+x)*.5, (self.index//2+1-y)*.5)


def draw_tile(index):
    rng = random.Random(574839 + 1021*index)
    wood, blades = Ink(), []
    lean = (-.13,.16,-.21,.09)[index]
    spine = (0j, complex(-lean*.6,.48), complex(lean, .89))
    wood.stroke([bez(*spine,t) for t in np.linspace(0,1,20)], .022,.005, (117,108,79))
    # Colour is correlated within a flush, not salt-and-pepper leaf noise.
    palette = np.array([(72,101,78),(80,108,76),(65,91,71),(84,108,84),(75,100,69)])
    def flush(curve, length, count):
        a,b,c = curve
        wood.stroke([bez(a,b,c,t) for t in np.linspace(0,1,9)], .012,.0035, (124,122,82))
        sheet = Ink()
        pigment = palette[rng.randrange(len(palette))]
        sign = rng.choice((-1,1))
        for i in range(count):
            t = np.clip(.09 + .78*(i+rng.uniform(-.22,.22))/(count-1), 0,1)
            d = unit((1-t)*(b-a) + t*(c-b))
            angle = sign * (-1)**i * rng.uniform(.58,1.40)
            direction = d * complex(math.cos(angle),math.sin(angle))
            leaf(sheet,rng,bez(a,b,c,t),direction,length*rng.uniform(.88,1.23),pigment)
        leaf(sheet,rng,c,unit(c-b),length*.86,pigment)
        blades.append(sheet)

    # Long paired forks, with different insertion heights and broken ends, not a radial rosette.
    sign = (-1)**index
    for i in range(7):
        s = sign*(-1)**i
        t = .075+.116*i+rng.uniform(-.028,.028)
        a = bez(*spine,t)
        reach = (1-.50*t)*rng.uniform(.34,.47)
        c = a + complex(s*reach,rng.uniform(.14,.32))
        b = a + complex(s*reach*.56, (c-a).imag*rng.uniform(.02,.40))
        if i < 5:
            q = bez(a,b,c,rng.uniform(.42,.67))
            end = q+complex(s*rng.uniform(.07,.16), rng.uniform(.12,.22))
            flush((q, q+(end-q)*complex(.45,.07*s), end), rng.uniform(.105,.143), 4)
        flush((a,b,c),rng.uniform(.125,.177),rng.randrange(6,9))
    a = bez(*spine,.74)
    flush((a,(a+spine[2])*.5,spine[2]),.141,6)
    # Leaf groups overlap on top of wood in depth order; no ambient black outlines.
    rng.shuffle(blades)
    polys = wood.polys+[p for group in blades for p in group.polys]
    pts = np.concatenate([p for p,_ in polys]); low = complex(pts.real.min(),pts.imag.min())
    span = complex(np.ptp(pts.real),np.ptp(pts.imag)); pad = 5/TILE
    def fit(z):
        d = z-low
        return pad*(1+1j)+(1-2*pad)*(d.real/span.real+1j*d.imag/span.imag)
    dim = TILE*SS
    im = Image.new('RGBA', (dim,dim))
    draw = ImageDraw.Draw(im)
    for pts, color in polys:
        p = fit(pts)
        coords = np.rint(np.c_[p.real,1-p.imag]*dim).astype(np.int32)
        draw.polygon(coords.ravel().tolist(), fill=(*color,255))
    # BOX integrates straight colour with coverage (Pillow premultiplies RGBA to resize).
    arr = np.asarray(im.resize((TILE,TILE),Image.Resampling.BOX),np.float32)/255
    alpha = arr[:,:,3]
    donors = distance_transform_edt(alpha < .5,return_distances=False,return_indices=True)
    col = arr[:,:,:3].copy()
    col[alpha < .5] = col[tuple(donors[:,alpha < .5])]
    noise = np.random.default_rng(2166+index).normal(size=alpha.shape)
    bloom = gaussian_filter(noise, 4)*.15 + gaussian_filter(noise, 1)*.042
    col *= (1+bloom)[:,:,None]
    return Tile(index,tuple(fit(z) for z in spine)), col, alpha


def atlas():
    if common.LAYER_SIZE != 2*TILE:
        raise ValueError('expected 512px texture array')
    tiles, rgb, alpha = [], np.empty((512,512,3),np.float32), np.empty((512,512),np.float32)
    for i in range(4):
        tile,col,mask = draw_tile(i)
        x,y = i%2*TILE, i//2*TILE
        rgb[y:y+TILE,x:x+TILE], alpha[y:y+TILE,x:x+TILE] = col, mask
        tiles.append(tile)
    return tiles, common.Layer(MATERIAL,rgb,alpha,cutout=True)

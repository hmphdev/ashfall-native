"""Trail-edge plants, in metres (XZ ground, Y sky). Each part is one rooted shoot.

Layout is in crowns rather than uniformly scattered roots. The retained landmarks
are the *same shoots* in the mid: fewer neighbours, slightly fuller shoulders,
no new random poses, colours or wind phases on a switch.
"""
from math import cos, radians, sin
from random import Random

import numpy as np

import common


# Display-space pigment. Sedge has translucent-looking pale upper edges, not a
# yellow tint on the entire plant. Herbs are darker and cooler under that canopy.
GRASS = (
    ((55, 55, 34), (116, 124, 67), (172, 163, 98)),  # green sheath, hay lip
    ((53, 59, 36), (108, 126, 69), (146, 157, 87)),
    ((64, 59, 37), (139, 132, 77), (187, 162, 103)),  # curing
    ((51, 54, 37), (94, 109, 66), (142, 145, 85)),
)
HERB = (
    ((50, 53, 34), (80, 101, 58), (102, 117, 69)),
    ((53, 57, 38), (90, 111, 67), (112, 126, 77)),
    ((58, 56, 35), (98, 107, 58), (140, 131, 77)),  # older outer leaf
)


class Shoot:
    def __init__(self, seed, root, heading):
        r = self.r = Random(seed)
        a = radians(heading + r.uniform(-4., 4.))
        self.ray = np.array((cos(a), 0., sin(a)))
        self.side = np.array((-sin(a), 0., cos(a)))
        self.root = np.array((root[0]+r.uniform(-.005, .005), -.003, root[1]+r.uniform(-.005, .005)))
        self.phase = -1.-r.random()
        self.p, self.n, self.c, self.flex = [], [], [], []

    def point(self, along, across, rise, rgb, light, cant, roll, flex):
        pos = self.root + self.ray*along + self.side*across
        pos[1] += rise
        self.p.append(pos)
        # Two-sided FIXED_BLADE keeps one sky-facing normal, even under a bent
        # leaf. Vary it across the fold without blackening a back-facing strip.
        normal = cant*self.ray + roll*self.side
        normal[1] = 1.
        self.n.append(normal)
        self.c.append(np.asarray(rgb)*light/255.)
        self.flex.append(flex)

    def append(self, mesh, tris):
        mesh.add(self.p, np.asarray(self.n), (0., self.phase), tris, 'flat',
                 color=self.c, wind=self.flex)


def blade(mesh, seed, root, angle, reach, height, width, paint, mid, elbow=False, stalk=False):
    s = Shoot(seed, root, angle)
    value = s.r.uniform(.91, 1.05)
    sweep = s.r.uniform(-.18, .18)*reach
    twist = s.r.uniform(-.47, .47)
    bank = s.r.uniform(-.27, .27)
    heel, body, lip = GRASS[paint]
    if stalk:
        # Slender peduncle, pinched neck, then a small lopsided oat-like spikelet
        # and awn. Five triangles including the stem, not a separate floating seed.
        stations = [(0., 0., .45, heel), (.59, .79, .30, body),
                    (.82, .89, 1., (167, 148, 87)), (1., 1., 0., (194, 170, 106))]
        peak_flex = .33
    else:
        # Near-vertical sheaths open sideways *above* the shared crowns. Both
        # edges survive to the arch, with a long narrow whip on the falling side.
        end = s.r.uniform(.63, .90) if reach > .105 else s.r.uniform(.92, 1.08)
        stations = [(0., 0., .68, heel), (.48, .84, 1., body)]
        if elbow and not mid:
            stations.append((.76, 1., .64, tuple((2*b+t)/3 for b,t in zip(body, lip))))
        stations.append((1., end, 0., lip))
        peak_flex = min(.46, height*2.3)
    width *= 1.19 if mid else 1.
    for t, lift, girth, rgb in stations:
        theta = twist*t
        for side in ((-1, 1) if girth else (0,)):
            w = side*girth*width*.5
            s.point(reach*t*(.28+.72*t) - w*sin(theta), sweep*t*t+w*cos(theta),
                    lift*height+w*bank*t, rgb, value*(1.+side*.052), .16, .11*side,
                    peak_flex*t**1.6)
    tris = []
    for a in range(0, len(s.p)-3, 2):
        tris.extend(((a, a+1, a+2), (a+2, a+1, a+3)))
    tris.append((len(s.p)-3, len(s.p)-2, len(s.p)-1))
    s.append(mesh, tris)


def leaf(mesh, seed, root, angle, reach, height, width, paint, mid, simple):
    s = Shoot(seed, root, angle)
    # Broad leaves in the reference read beneath the straw, not as yellow floor tiles.
    shaded, face, lip = (np.asarray(c)*(.75,.87,.92) for c in HERB[paint])
    twist = s.r.uniform(-.23, .23)
    bias = s.r.uniform(-.14, .14)
    value = s.r.uniform(.91, 1.06)
    droop = s.r.uniform(.40, .79) if reach > .10 else s.r.uniform(.76, .99)
    width *= .91 if mid else .81
    # One long keeled midrib, with thin, rolled, asymmetric margins. Octagonal
    # in profile would be wasteful here: spend six triangles on two shoulders
    # per flank; four on a little folded bud. Never flatten the fold at mid LOD.
    flex = min(.28, height*1.7)
    s.point(0, 0, 0, shaded, value, -.13, 0, 0)  # buried petiole
    for side in (-1, 1):
        if mid or simple:
            outline = ((.50+.04*side, 1., .85),)
        else:
            outline = ((.36+.035*side, .82, .74), (.69+.043*side, .88, .87))
        for t, girth, lift in outline:
            w = side*.5*width*girth*(1.+side*bias)
            s.point(reach*t-w*twist*t, reach*bias*t*t+w, lift*height+w*twist,
                    face, value*(.87 if side == -1 else 1.035), -.13, side*.24,
                    flex*t**1.45)
    tip = len(s.p)
    s.point(reach, reach*bias, droop*height, lip, value, .27, bias, flex)
    rib = len(s.p)
    s.point(reach*.53, reach*bias*.22, height, face, value*1.13, -.04, 0, flex*.53**1.45)
    perimeter = (0, 1, tip, 2) if tip == 3 else (0, 1, 2, tip, 4, 3)
    # ray x side points down in XZ; wind the upper surface skyward.
    s.append(mesh, [(b, a, rib) for a,b in zip(perimeter, perimeter[1:]+perimeter[:1])])


# Leaf descriptions: crown, compass, horizontal run, keel height, shoulder span,
# pigment, small bud, retain at mid. Heights and reaches are independent (low
# older leaves spread beyond short, nearly upright young ones at the heart).
HERB_LEAVES = (
    (0, 195, .160, .085, .076, 0, False, True),
    (0, 268, .142, .101, .067, 2, False, True),
    (0, 332, .119, .128, .060, 0, False, False),
    (0, 109, .094, .148, .064, 1, False, True),
    (0,  42, .056, .120, .042, 0, True, False),
    (1,  14, .147, .094, .072, 1, False, True),
    (1,  80, .132, .111, .073, 0, False, True),
    (1, 172, .091, .133, .056, 0, False, False),
    (1, 276, .064, .121, .048, 1, True, False),
    (2, 142, .098, .079, .052, 0, False, True),
    (2, 223, .074, .080, .041, 2, True, False),
)
MIX_LEAVES = (
    (0, 154, .135, .088, .069, 0, False, True),
    (0, 234, .123, .113, .065, 1, False, True),
    (0, 335, .088, .139, .057, 0, False, False),
    (0,  59, .066, .102, .043, 1, True, False),
    (1,  43, .141, .080, .069, 2, False, True),
    (1, 117, .087, .108, .053, 0, True, False),
)


# Fan axes and crown offsets are authored as a little bank of sedge with bent
# hairgrass growing through it, not 15 equiangular copies from one origin.
# Each fan includes one long low skirt blade and shorter, more erect inner ones.
GRASS_FANS = (
    ((-.047, -.018), (205, 265, 152, 289, 105)),
    (( .049, -.024), (341,  23, 279, 307,  85)),
    (( .010,  .048), ( 82, 137,  33, 109, 189)),
)
MIX_FANS = (
    (( .031, -.037), (315,  30, 254, 350, 280)),
    ((-.022,  .042), ( 89, 157,  51, 124)),
)


def patch(kind, mid=False):
    mesh = common.Mesh(f'study_tuft_{"mid_" if mid else ""}{kind}')
    if kind in (1, 2):
        roots = ((-.042,-.023),(.065,.032),(-.058,.053)) if kind == 1 else ((-.060,-.010),(.042,.028))
        for j, (c, a, reach, h, w, pigment, small, keep) in enumerate(HERB_LEAVES if kind == 1 else MIX_LEAVES):
            if not mid or keep:
                leaf(mesh, 611+kind*251+j*83, roots[c], a, reach, h, w, pigment, mid, small)
    if kind in (0, 2):
        fans = GRASS_FANS if kind == 0 else MIX_FANS
        for c, (root, headings) in enumerate(fans):
            for j, a in enumerate(headings):
                if mid and j not in (0, 1):
                    continue
                seed = 8017+kind*3037+c*401+j*73
                r = Random(seed+19)
                run = (.166,.142,.103,.083,.057)[j]*r.uniform(.93,1.04)
                h = (.134,.168,.150,.193,.176)[j]*r.uniform(.91,1.09)
                if kind == 2 and c == 0 and j == 1:
                    h += .053  # a single retained leader above the mixed rosette
                # The two broader outer sedges join up below the fine comb of tips.
                w = (.017,.015,.009,.010,.009)[j]*r.uniform(.91,1.09)
                blade(mesh, seed, root, a, run, h, w, (c+j)%4, mid, kind == 0 and c != 1 and j == 0)
        if kind == 0:
            blade(mesh, 9217, fans[0][0], 121, .082, .273, .012, 2, mid, stalk=True)
            if not mid:
                blade(mesh, 9239, fans[1][0], 46, .092, .238, .011, 0, mid, stalk=True)
    return mesh

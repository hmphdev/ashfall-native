"""Two fixed deadfalls, in metres, Z up. Broken ends at -X, gallery side +Y.

The tables are the model: stations along the wood, sections across it, and
painted pieces pinned to those sections. Both LODs use the same landmarks.
Only build()'s caller knows about Blender.
"""
from bisect import bisect_right
from math import sqrt


def _sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def _cross(a, b):
    x, y, z = a
    u, v, w = b
    return (y*w-z*v, z*u-x*w, x*v-y*u)


def _unit(v):
    length = sqrt(sum(x*x for x in v))
    return tuple(x / length for x in v)


class _Piece:
    def __init__(self):
        self.v, self.f, self.c = [], [], []

    def point(self, xyz, rgb):
        self.v.append(xyz)
        self.c.append(rgb)
        return len(self.v) - 1

    def bridge(self, a, b, triangles=False):
        # Rings turn CCW looking back down the stem from its growing tip.
        for i in range(len(a)):
            j = (i + 1) % len(a)
            if triangles:
                self.f.extend(((a[i], a[j], b[j]), (a[i], b[j], b[i])))
            else:
                self.f.append((a[i], a[j], b[j], b[i]))

    def fan(self, ring, tip, start=False):
        for i, p in enumerate(ring):
            q = ring[(i + 1) % len(ring)]
            self.f.append((q, p, tip) if start else (p, q, tip))

    def emit(self, part, label):
        part(label, self.v, self.f, self.c, smooth=False)


class _Skin:
    """Exterior edit cage; also gives a bark-relative address to each appliqué."""
    def __init__(self, piece, rows, stations, spokes, period, triangles=False):
        self.piece, self.rows, self.stations = piece, rows, stations
        self.spokes = (*spokes, period)
        for a, b in zip(rows, rows[1:]):
            piece.bridge(a, b, triangles=triangles)

    def at(self, s, k, height):
        # Barycentric on the actual LOD triangle (including its torn end).
        # k is a spoke in the master drawing, NOT a reduced ring index.
        def interval(keys, value):
            i = min(bisect_right(keys, value) - 1, len(keys) - 2)
            return i, (value - keys[i]) / (keys[i+1] - keys[i])

        i, u = interval(self.stations, s)
        j, w = interval(self.spokes, k % self.spokes[-1])
        h = (j + 1) % len(self.rows[0])
        lo, hi = self.rows[i:i+2]
        ids, weights = ((lo[j], lo[h], hi[h]), (1-w, w-u, u)) if w >= u else (
            (lo[j], hi[h], hi[j]), (1-u, w, u-w))
        a, b, c = (self.piece.v[idx] for idx in ids)
        normal = _unit(_cross(_sub(b, a), _sub(c, a)))
        return tuple(a[d]*weights[0] + b[d]*weights[1] + c[d]*weights[2]
                     + normal[d]*height for d in range(3))


def _inlay(part, name, skin, strokes, arch, pigment, depth=.70):
    """Closed sliver of material. Two points pinch off the ends; its keel
    sits in the bark. Each station gives (length, near edge, far edge, rise).
    arch lists (fraction across the strip, relative height, pigment index).
    """
    p = _Piece()
    first, last = strokes[0], strokes[-1]
    toe = p.point(skin.at(first[0], first[1], .0005), pigment[0])
    previous = None
    for s, a, b, rise in strokes[1:-1]:
        row = [p.point(skin.at(s, a + t*(b-a), amp*rise), pigment[index])
               for t, amp, index in arch]
        row.append(p.point(skin.at(s, (a+b)*.5, -rise*depth), pigment[0]))
        if previous is None:
            p.fan(row, toe, start=True)
        else:
            p.bridge(previous, row)
        previous = row
    heel = p.point(skin.at(last[0], last[1], .0005), pigment[0])
    p.fan(previous, heel)
    p.emit(part, name)


# Cross sections of the fork: uneven flattened underside, high shoulder on
# the viewer's side. swatch order runs from the near cheek over the crown.
_LIMB = ((1,.08), (.80,.64), (.35,.94), (-.32,1), (-.76,.65),
         (-1,.09), (-.83,-.54), (-.36,-.88), (.38,-.91), (.86,-.54))
_BARK = ((88,64,47),(111,87,64),(125,104,77),(101,87,72),(105,80,59),
         (79,61,51),(71,55,46),(65,50,43),(75,58,48),(96,71,52))
_WOOD = ((177,137,92),(215,174,118),(202,164,114),(230,194,139),(185,147,99),
         (168,125,83),(190,148,103),(152,112,77),(211,168,115),(188,141,94))

# Main sweep continues THROUGH the crotch, dips and kicks back up. The
# fracture offsets pull individual fibres out of the butt instead of putting
# a planar saw-cut across it. Stations: XYZ, horizontal & vertical radii.
_SHAFT = (
    (-.715,.248,.083, .079,.077),     # naked split end
    (-.606,.212,.085, .090,.090),     # torn limit of the bark
    (-.480,.170,.089, .083,.095),     # weight on the underside here
    (-.288,.073,.117, .074,.083),
    (-.061,-.009,.143, .069,.074),
    (.153,-.101,.173, .084,.080),     # swollen saddle
    (.307,-.118,.164, .060,.059),
    (.423,-.103,.151, .048,.050),     # dropped knuckle
    (.530,-.140,.180, .040,.043),
    (.650,-.212,.218, .033,.033),
    (.735,-.226,.246, .022,.024),
    (.820,-.247,.261, .012,.014),
)
_TEAR = (-.021,.011,-.076,-.041,.030,-.022,.009,-.085,-.054,.018)
_PEEL = (.011,-.019,.039,.020,-.037,.016,-.008,.021,.035,-.016)
_BACK_FINGER = (
    (.092,-.087,.160, .060,.055), (.172,-.133,.207, .066,.060),
    (.234,-.185,.275, .043,.046), (.265,-.213,.315, .034,.035),
    (.308,-.241,.376, .031,.030), (.360,-.278,.407, .020,.021),
    (.400,-.285,.427, .012,.014),
)
_THUMB_NAIL = ((.223,-.174,.264,.028,.024), (.212,-.169,.298,.019,.018),
               (.205,-.179,.325,.009,.012))
_HOOK = ((.365,-.109,.163,.046,.042), (.427,-.090,.134,.043,.037),
         (.450,-.078,.105,.023,.024), (.447,-.066,.096,.015,.016))
_OUTER_NAIL = ((.629,-.195,.208,.031,.027), (.694,-.188,.201,.021,.018),
               (.733,-.173,.192,.014,.012))


def _limb(part, name, stations, kept, spokes, butt=False, bevel=True):
    p = _Piece()
    rows = []
    for j, i in enumerate(kept):
        x, y, z, ry, rz = stations[i]
        tangent = _unit(_sub(stations[kept[min(len(kept)-1, j+1)]][:3],
                             stations[kept[max(0, j-1)]][:3]))
        lateral = _unit((-tangent[1], tangent[0], 0))
        crown = _cross(tangent, lateral)
        row = []
        for k in spokes:
            u, v = _LIMB[k]
            push = 0
            if butt and i in (0, 1):
                push = (_TEAR if i == 0 else _PEEL)[k]
            elif i == len(stations)-1:
                push = ry * (.9*u - .55*v)  # snapped obliquely, never pointed cones
            point = tuple(a + ry*u*b + rz*v*c + push*d for a, b, c, d in
                          zip((x,y,z), lateral, crown, tangent))
            chipped = len(spokes) == 3 and i == len(stations)-1
            pigment = _WOOD[k] if (butt and i == 0) or chipped else _BARK[k]
            row.append(p.point(point, pigment))
        rows.append(row)
    skin = _Skin(p, rows, kept, spokes, len(_LIMB), triangles=butt)
    if butt:
        # A darker checked fold running into the end grain. The recess and
        # outer fibre ends survive even on the five-sided reduced shaft.
        end = p.point((-.670,.228,.074), (130,90,56))
        p.fan(rows[0], end, start=True)
    else:
        p.f.append(tuple(reversed(rows[0])))
    # Very short wood bevel allows a sharp bark/sapwood boundary with POINT
    # colours, without splitting the editable bark vertices at a colour seam.
    end = stations[-1][:3]
    if bevel:
        tip_ring = []
        for idx, k in zip(rows[-1], spokes):
            tip_ring.append(p.point(tuple(a + .83*(b-a) + .003*c for a,b,c in
                                          zip(end, p.v[idx], tangent)), _WOOD[k]))
        p.bridge(rows[-1], tip_ring)
        p.f.append(tuple(tip_ring))
    elif len(spokes) == 3:
        p.f.append(tuple(rows[-1]))  # one light triangular chip at scatter distance
    else:
        p.fan(rows[-1], p.point(tuple(a+.003*b for a,b in zip(end,tangent)), _WOOD[1]))
    p.emit(part, name)
    return skin


_LEAF_SECTION = ((0,.08,0), (.48,1,1), (1,.14,2))
_SCUFF = ((132,101,69),(196,163,116),(166,136,98))
_LICHEN = ((108,108,79),(159,157,121),(137,138,102))


def _fork(part, mid):
    shaft = (0,1,3,5,7,9,11) if mid else range(len(_SHAFT))
    skin = _limb(part, 'Fork | checked heel and long finger', _SHAFT, shaft,
                 (0,2,4,7,9) if mid else range(10), butt=True, bevel=not mid)
    fingers = (0,3,5,8) if mid else (0,1,3,5,7,9)
    _limb(part, 'Fork | raised back finger', _BACK_FINGER,
          (0,2,4,6) if mid else range(7), fingers, bevel=not mid)
    _limb(part, 'Fork | knuckle spur', _HOOK, (0,2,3) if mid else range(4),
          (0,4,7) if mid else (0,2,4,6,8), bevel=False)
    for label, nail in (('nail at high elbow', _THUMB_NAIL), ('spur beneath fingertip', _OUTER_NAIL)):
        _limb(part, 'Fork | '+label, nail, (0,2) if mid else range(3),
              (0,4,7) if mid else (0,3,5,8), bevel=False)
    # A pale dragged stripe, wide toward the broken foot then interrupted
    # before the saddle. It follows the shaft, not an axis-aligned decal.
    scuff = ((.69,1.50,1.50,0), (1.12,1.06,2.11,.0045), (1.8,1.43,2.05,.005),
             (2.52,1.04,1.96,.005), (3.18,1.35,1.74,.004), (3.72,1.19,1.19,0))
    _inlay(part, 'Fork | peeled sapwood stripe', skin,
           (scuff[0],scuff[1],scuff[3],scuff[-1]) if mid else scuff,
           _LEAF_SECTION, _SCUFF)
    if not mid:
        _inlay(part, 'Fork | trailing fleck of sapwood', skin,
               ((3.80,1.15,1.15,0),(4.14,.92,1.57,.004),(4.47,1.28,1.28,0)),
               _LEAF_SECTION, _SCUFF)
        for label, stations in (
            ('heel', ((1.51,2.8,2.8,0),(1.70,2.21,3.32,.006),(2.05,2.65,2.65,0))),
            ('shoulder', ((2.64,.36,.36,0),(2.83,-.05,.72,.005),(3.08,.16,.16,0))),
            ('saddle', ((4.52,2.2,2.2,0),(4.84,1.61,2.56,.006),(5.12,1.9,1.9,0))),
        ):
            _inlay(part, 'Fork | lichen on '+label, skin, stations, _LEAF_SECTION, _LICHEN)


# Log section: cheek at spoke 0, crown at 4, floor between 11 and 12.
# These are facet corners, not equally spaced points on a circle.
_LOG = ((1,.05),(.95,.46),(.74,.79),(.38,.96),(.02,1),(-.35,.95),
        (-.69,.80),(-.90,.51),(-.99,.10),(-.94,-.37),(-.71,-.75),
        (-.34,-.98),(.21,-.98),(.66,-.78),(.93,-.43))
# Longitudinal offsets in metres. The viewer's cheek is bitten back;
# the roof and floor project over and under the hole like broken shingles.
_MOUTH = (.206,.157,.034,-.120,-.062,-.098,.043,-.032,.100,
          .162,.010,-.069,-.133,-.018,.094)
_TAIL = (-.060,.024,-.099,.064,.120,.043,.090,-.088,.042,
         -.072,.037,.102,-.008,.079,.010)
_FLUTES = ((97,65,48),(123,85,58),(147,104,68),(121,87,62),(118,92,70),
           (137,103,74),(105,77,58),(94,66,51),(113,83,64),(87,65,53),
           (74,53,44),(82,60,48),(89,63,49),(100,72,55),(82,58,47))
# x, y, z, half width, half height, extra twist of the shoulders (Y shear).
_TRUNK = ((-1.00,.103,.344,.365,.350,-.015),(-.62,.055,.341,.374,.347,.016),
          (-.12,.018,.343,.356,.345,.029),(.49,-.058,.337,.336,.343,-.013),
          (.99,-.098,.334,.320,.337,-.025))


def _hollow(part, mid):
    p = _Piece()
    spokes = (0,3,4,6,8,10,12,14) if mid else range(len(_LOG))

    def ring(i, radius=1, dy=0, dz=0, inset=0, tint=None):
        x,y,z,ry,rz,lean = _TRUNK[i]
        edge = _MOUTH if i == 0 else _TAIL if i == 4 else None
        ids = []
        for k in spokes:
            u,v = _LOG[k]
            tear = edge[k] if edge else 0
            # Inner edge does not mimic the outline of the bark exactly.
            # Thick lower sill, off-centre thin roof and a skewed throat.
            xx = x + tear*(.70+.30*radius) + inset
            ids.append(p.point((xx, y+dy+radius*(ry*u+lean*v), z+dz+radius*rz*v),
                               _FLUTES[k] if tint is None else tint[k % len(tint)]))
        return ids

    keep = (0,2,4) if mid else range(5)
    rows = [ring(i) for i in keep]
    skin = _Skin(p, rows, keep, spokes, len(_LOG), triangles=True)
    # Return along the inside in the opposite direction. Annular end-grain
    # faces only: no disk, inset cap, black card or hidden plug in the bore.
    torn = ((169,123,79),(187,143,92),(210,166,108),(182,134,87),(153,109,72))
    lip = ((142,97,62),(164,115,73),(147,103,67),(171,121,77))
    rot = ((66,46,35),(82,55,41),(73,50,37),(64,45,36),(89,62,44))
    throat = [(4,.72,.011,.018,-.027,torn)]
    if not mid:
        throat += [(3,.65,-.008,.021,.18,rot)]
    throat += [(2,.60,-.019,.016,0,rot)]
    if not mid:
        throat += [(1,.71,.014,.022,-.15,rot)]
    throat += [(0,.73,.025,.019,.032,lip)]
    if not mid:
        throat += [(0,.88,.012,.008,-.012,torn)]
    prev = rows[-1]
    for args in throat:
        curr = ring(*args)
        p.bridge(prev, curr)
        prev = curr
    p.bridge(prev, rows[0])
    p.emit(part, 'Log | splintered shell and heart-rot passage')

    # Low moss cushion. Its near edge descends abruptly over one shoulder,
    # pulls back into a notch, then widens again on the far half of the roof.
    moss = ((.12,4.30,4.30,0),(.30,2.91,5.17,.026),
            (1.18,1.64,5.81,.051),(1.49,1.93,5.49,.045),(1.79,2.74,5.34,.036),
            (2.25,2.41,6.21,.047),(2.85,2.04,6.02,.054),(3.27,2.76,5.73,.040),
            (3.71,3.62,5.54,.027),(3.93,4.72,4.72,0))
    greens = ((64,68,42),(91,105,60),(119,126,69),(83,101,60))
    moss_arch = ((0,.04,0),(.20,.72,1),(.48,1,2),(.78,.79,3),(1,.06,0))
    if mid:
        moss = tuple(moss[k] for k in (0,1,2,4,6,8,9))
        moss_arch = ((0,.04,0),(.48,1,2),(1,.06,3))
    _inlay(part, 'Log | moss mantle', skin, moss, moss_arch, greens, depth=1.8)

    amber = ((111,77,57),(159,116,80),(126,88,62))
    umber = ((84,61,48),(129,93,67),(104,72,53))
    # Relief on the cheek runs WITH the grain. Individual loose plates have
    # long backs, a ridge and one short upturned end, not tiled bark scales.
    plates = (
        ('lifted cheek scale', ((.05,.51,.51,0),(.23,.14,1.16,.019),
                               (1.08,.49,1.31,.026),(1.81,1.20,1.20,0)), amber),
        ('split near the foot', ((.02,13.2,13.2,0),(.30,12.99,13.82,.018),
                                (1.32,13.28,13.61,.015),(1.73,13.63,13.63,0)), umber),
        ('high tail flake', ((2.28,1.34,1.34,0),(2.85,1.12,2.01,.017),
                             (3.78,1.38,2.34,.025),(3.99,1.92,1.92,0)), amber),
        ('back seam', ((.44,7.20,7.20,0),(.61,6.81,7.69,.020),
                       (1.78,7.27,8.10,.017),(2.47,7.73,7.73,0)), umber),
    )
    for label, stroke, pigment in plates[:1] if mid else plates:
        if mid or label == 'back seam':
            stroke = (stroke[0],stroke[1],stroke[-1])
        _inlay(part, 'Log | '+label, skin, stroke, _LEAF_SECTION, pigment)
    if not mid:
        _inlay(part, 'Log | low moss island', skin,
               ((1.62,14.10,14.10,0),(1.98,13.48,14.36,.016),
                (2.33,13.90,14.63,.020),(2.52,14.56,14.56,0)), _LEAF_SECTION,
               ((83,79,49),(117,119,61),(100,102,58)))


def build(specimen, lod, part):
    """Emit named editable mesh parts, with one sRGB byte triple per vertex."""
    if specimen not in (0, 1) or lod not in (0, 1):
        raise ValueError('deadwood expects specimen 0 (fork) or 1 (log), lod 0 or 1')
    (_fork if specimen == 0 else _hollow)(part, mid=(lod == 1))

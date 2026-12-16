"""Four hand-set woodland specimens, in Blender metres (Z up).

build(specimen, lod, part) calls part(name, verts, faces, colors, smooth=...).
Colors are display-sRGB bytes. Laminae and corollas are open surfaces; do not
solidify, duplicate backfaces, or recalculate their normals in the importer.
"""
from math import cos, pi, radians, sin, sqrt


def _add(a, b):
    return tuple(x + y for x, y in zip(a, b))


def _sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def _mul(v, k):
    return tuple(x * k for x in v)


def _dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def _cross(a, b):
    x, y, z = a
    i, j, k = b
    return y*k-z*j, z*i-x*k, x*j-y*i


def _unit(v):
    return _mul(v, 1 / sqrt(_dot(v, v)))


def _mix(a, b, t):
    return tuple(round(x + (y-x)*t) for x, y in zip(a, b))


def _basis(axis, guide=None):
    """Oriented radial plane: u cross v points along axis."""
    if guide is None or abs(_dot(axis, guide)) > .97:
        guide = (1, 0, 0) if abs(axis[0]) < .82 else (0, 1, 0)
    u = _unit(_sub(guide, _mul(axis, _dot(axis, guide))))
    return u, _cross(axis, u)


class _Mesh:
    def __init__(self):
        self.v, self.f, self.c = [], [], []

    def point(self, xyz, color):
        i = len(self.v)
        self.v.append(xyz)
        self.c.append(color)
        return i

    def face(self, *indices):
        self.f.append(indices)

    def emit(self, part, name, smooth=False):
        part(name, self.v, self.f, self.c, smooth=smooth)


def _ring(m, p, u, v, r, count, phase, color):
    ids = []
    for j in range(count):
        a = phase + 2*pi*j/count
        rim = _add(_mul(u, r*cos(a)), _mul(v, r*sin(a)))
        ids.append(m.point(_add(p, rim), color(j)))
    return ids


def _wall(m, lower, upper):
    for i in range(len(lower)):
        j = (i+1) % len(lower)
        m.face(lower[i], lower[j], upper[j], upper[i])


def _end(m, ring, tip, reverse=False):
    for i, a in enumerate(ring):
        b = ring[(i+1) % len(ring)]
        if reverse:
            m.face(b, a, tip)
        else:
            m.face(a, b, tip)


# (old/shaded, new/exposed, cool side). Mid draws through the same knots;
# concealed stem ends may taper into a socket rather than carry an end cap.
_RUSSET = ((112, 62, 59), (158, 100, 77), (95, 57, 64))
_STIPE = ((97, 69, 71), (116, 149, 99), (79, 92, 77))
_SCAPE = ((72, 96, 75), (124, 152, 100), (88, 91, 97))
_WOOD = ((103, 66, 65), (162, 106, 82), (81, 53, 62))
_TWIG = ((135, 82, 72), (139, 136, 92), (98, 68, 79))


def _shoot(m, path, n, paint, pointed=False):
    """Ring sweep along (x, y, z, radius) knots; remap frame at each elbow."""
    previous = guide = None
    for i, knot in enumerate(path):
        p, r = knot[:3], knot[3]
        t = i / (len(path)-1)
        col = _mix(paint[0], paint[1], t)
        if pointed and i == len(path)-1:
            _end(m, previous, m.point(p, col))
            break
        back = path[max(0, i-1)][:3]
        ahead = path[min(i+1, len(path)-1)][:3]
        u, v = _basis(_unit(_sub(ahead, back)), guide)
        guide = u
        ring = _ring(m, p, u, v, r, n, .32,
                     lambda j: _mix(col, paint[2], .35 if j == 0 else .06))
        if previous is not None:
            _wall(m, previous, ring)
        previous = ring


def _rail(path, keep):
    """Map omitted sockets onto the simplified centreline; no floating leaves."""
    stations = list(path)
    for a, b in zip(keep, keep[1:]):
        chord = _sub(path[b][:3], path[a][:3])
        for j in range(a+1, b):
            t = _dot(_sub(path[j][:3], path[a][:3]), chord) / _dot(chord, chord)
            stations[j] = _add(path[a][:3], _mul(chord, t)) + path[j][3:]
    return stations


def _frame(yaw, pitch, bank):
    a, b, c = map(radians, (yaw, pitch, bank))
    long = (cos(a)*cos(b), sin(a)*cos(b), sin(b))
    across = (-sin(a), cos(a), 0)
    across = _add(_mul(across, cos(c)), _mul(_cross(long, across), sin(c)))
    return long, across, _cross(long, across)


# Lamina palettes: petiole, shade-side margin, other margin, satin midrib.
_SORREL = (
    ((83, 97, 72), (71, 118, 81), (102, 148, 87), (119, 157, 97)),
    ((93, 87, 74), (78, 110, 86), (91, 137, 99), (109, 145, 108)),
    ((96, 108, 78), (87, 133, 86), (119, 157, 96), (135, 169, 111)),
)
_OVAL = (
    ((94, 85, 65), (72, 105, 78), (102, 134, 78), (125, 150, 95)),
    ((102, 89, 73), (89, 119, 81), (116, 148, 88), (138, 161, 101)),
    ((83, 84, 71), (61, 98, 81), (82, 123, 89), (102, 139, 99)),
)
_CAMP_LEAF = (
    ((73, 92, 73), (68, 110, 82), (94, 142, 92), (112, 153, 99)),
    ((81, 99, 70), (82, 120, 86), (104, 146, 91), (126, 161, 99)),
)


def _lamina(m, origin, frame, length, half, paint, kind, mid):
    """Each boundary runs from the hinge to the far end on one side of the rib.
    On the sorrel the rib ENDS IN THE CLEFT; both lobes project well past it.
    Coarse leaves keep the cleft, not just a triangular hull of the leaf.
    """
    long, across, up = frame
    heart = kind in ('heart', 'small_heart')
    tip_t = .73 if heart else 1

    def point(t, w, h, col):
        if kind == 'basal':
            # Ground rosette: a bowed blade pulled over sideways by its tip.
            h += .78*t*(1-t) - .085*t*t
            w -= .36*t*t
        return m.point(_add(origin, _add(_mul(long, t*length),
                       _add(_mul(across, w*half), _mul(up, h*length)))), col)

    root = point(0, 0, 0, paint[0])
    end = point(tip_t, .015 if heart else -.045, -.018 if heart else -.065, paint[3])
    if mid and kind in ('basal', 'oval_wide'):
        # Two cross-sections keep a round shoulder (or a basal blade's arch).
        a, b = (.37, .72) if kind == 'basal' else (.31, .66)
        lo, hi = point(a, -.92, .02, paint[1]), point(a, .97, .03, paint[2])
        tip_lo, tip_hi = point(b, -.76, .005, paint[1]), point(b, .79, .01, paint[2])
        m.face(root, lo, hi)
        m.face(lo, tip_lo, tip_hi, hi)
        m.face(tip_lo, end, tip_hi)
        return
    if not mid:
        spine = point(.42, .02, .035 if heart else .095, paint[3])
    if heart:
        edge = ((.65, .91), (.98, .58)) if mid else (
            (.32, .52), (.66, .96), (.89, .93), (1.00, .60), (.96, .31))
        if kind == 'small_heart':
            edge = ((.96, .71),) if mid else ((.47, .74), (.81, .95), (1, .53))
    elif kind in ('oval', 'oval_wide'):
        edge = ((.49, 1),) if mid else ((.23, .70), (.53, 1), (.76, .77))
    else:  # lance, widest nearer the lower third
        edge = ((.38, 1),) if mid else ((.21, .80), (.40, 1), (.70, .57))

    for sign, color in ((-1, paint[1]), (1, paint[2])):
        line = []
        for t, w in edge:
            # A little raised rim on the sorrel; a convex blade on the other two.
            h = (.10*w - .04*t) if heart else (.035*w - .040*t*t)
            line.append(point(t*(1 if sign < 0 else .968), sign*w, h, color))
        line.append(end)
        if mid:
            strip, fan = line, root
        else:
            strip, fan = [root] + line, spine
        for a, b in zip(strip, strip[1:]):
            m.face(fan, a, b) if sign < 0 else m.face(fan, b, a)


def _daisy(m, center, normal, radius, roll, lobed, mid, depth=0):
    """Five spoon petals seated at the edge of a recessed eye. For campion the
    last vertex on the midline is the V cut between the two rose-coloured toes.
    """
    axis = _unit(normal)
    u, v = _basis(axis, (1, 0, 0))
    if lobed:
        heel, shadow, rim, eye = (131, 68, 98), (172, 88, 132), (215, 131, 169), (119, 77, 89)
    else:
        heel, shadow, rim, eye = (177, 158, 137), (201, 192, 180), (229, 220, 202), (181, 142, 78)
    poses = ((0, .96, .06), (72, 1.02, .13), (145, .92, .09),
             (215, 1.00, .15), (287, .97, .07))
    for degrees, reach, cup in poses:
        a = radians(degrees + roll)
        along = _add(_mul(u, cos(a)), _mul(v, sin(a)))
        across = _cross(axis, along)

        def pt(t, w, h, color):
            d = _add(_mul(along, reach*t), _add(_mul(across, w), _mul(axis, h)))
            return m.point(_add(center, _mul(d, radius)), color)

        base = pt(.08, 0, .015, heel)
        cup += depth
        if lobed:
            edge = ((.58, .27), (.99, .21)) if mid else (
                (.38, .15), (.68, .32), (.92, .33), (1.00, .21), (.97, .10))
            apex = pt(.68, 0, cup*.48, shadow)
        else:
            edge = ((.44, .20), (.68, .35), (.92, .25)) if not mid else ((.67, .34),)
            apex = pt(1, .025, cup, rim)
        # Split above the claw so the fan stays inside the cleft outline.
        fan = base if mid else pt(.48, 0, cup*.27+.04, _mix(heel, shadow, .57))
        for s in (-1, 1):
            indices = [] if mid else [base]
            indices.extend(pt(t, s*w, cup*t*t+.06*w, rim if t > .75 else
                              _mix(shadow, rim, .27 if s < 0 else .58)) for t, w in edge)
            indices.append(apex)
            for j, k in zip(indices, indices[1:]):
                m.face(fan, j, k) if s < 0 else m.face(fan, k, j)
        if lobed and not mid:
            # Five tiny upturned scales surround the wine-red eye.
            ankle = _mix(heel, rim, .5)
            m.face(pt(.17, -.054, .041, ankle), pt(.29, .01, .19, (220, 163, 178)),
                   pt(.17, .054, .041, ankle))
    # Low five-sided button masks the petal insertions.
    disk = _ring(m, center, u, v, radius*.16, 5, radians(roll), lambda j: eye)
    if mid and not lobed:
        m.face(*disk)
    else:
        _end(m, disk, m.point(_add(center, _mul(axis, radius*.135)), _mix(eye, rim, .45)))


# Left and right arms of the same rhizome meet below the middle crown.
_RUNNING = (
    ((0, 0, -.004, .006), (-.084, -.016, .016, .005), (-.149, .035, .031, .0047),
     (-.209, .052, .020, .004), (-.265, .011, .040, .0033)),
    ((0, 0, -.004, .006), (.083, .023, .029, .0052), (.155, -.031, .041, .0047),
     (.218, -.028, .025, .004), (.274, .023, .041, .003)),
)
# Runner arm / socket, stalk elbow, crown hinge, leaflet length, pigment,
# then three unequal (heading, lift, roll, scale) poses about that hinge.
_CROWNS = (
    (0, 4, (-.290, .006, .057), (-.303, -.004, .088), .052, 1,
     ((170, 8, -13, 1), (42, 23, 16, .89), (-77, -13, -23, .94))),
    (0, 2, (-.170, .065, .090), (-.184, .072, .154), .082, 2,
     ((133, 31, 18, 1.04), (18, -9, -22, .96), (-104, -31, 11, 1))),
    (0, 1, (-.094, -.068, .070), (-.082, -.100, .115), .076, 0,
     ((-161, 18, 22, .94), (76, 9, -17, 1), (-43, -35, 28, 1.05))),
    (1, 0, (.001, .062, .110), (.016, .091, .175), .083, 0,
     ((158, 28, 10, 1), (34, 32, -26, .93), (-86, -27, -12, 1.02))),
    (1, 2, (.141, -.058, .075), (.126, -.072, .099), .065, 1,
     ((-174, 5, -18, .91), (67, 30, 21, .99), (-62, -24, -8, 1))),
    (1, 4, (.293, .051, .056), (.300, .056, .090), .053, 2,
     ((23, 17, -20, 1.03), (-95, -26, 16, .91), (142, 12, 22, 1))),
)


def _sorrel(mid, part):
    runner, stalks, leaves, flower = (_Mesh() for _ in range(4))
    rails = []
    for arm, coarse in zip(_RUNNING, ((0, 2, 3, 4), (0, 2, 4))):
        keep = coarse if mid else tuple(range(len(arm)))
        rail = _rail(arm, keep)
        rails.append(rail)
        _shoot(runner, [rail[k] for k in keep], 3 if mid else 4, _RUSSET, mid)
    # The left rail throws off a low, rooting whip with a small seventh crown.
    heel, knuckle, tip = rails[0][2][:3], (-.207, -.074, .017), (-.244, -.125, .041)
    whip = (heel+(.0030,), knuckle+(.0026,), tip+(.0017,))
    _shoot(runner, (whip[0], whip[-1]) if mid else whip, 3, _RUSSET, True)
    for yaw, pitch, bank, size in ((-135, 11, 22, .036), (91, 27, -14, .031), (-21, 9, -18, .034)):
        _lamina(leaves, tip, _frame(yaw, pitch, bank), size, .60*size,
                _SORREL[1], 'small_heart', mid)
    for arm, socket, bend, hub, length, tint, poses in _CROWNS:
        foot = rails[arm][socket][:3]
        path = (foot+(.0033,), bend+(.0028,), hub+(.0020,))
        _shoot(stalks, (path[0], path[-1]) if mid else path, 3, _STIPE, mid)
        for yaw, pitch, roll, scale in poses:
            _lamina(leaves, hub, _frame(yaw, pitch, roll), scale*length*1.23,
                    scale*length*.62, _SORREL[tint], 'heart', mid)
    center = (.097, .071, .222)
    scape = (rails[1][1][:3]+(.0034,), (.086, .047, .132, .003), center+(.0023,))
    _shoot(stalks, (scape[0], scape[-1]) if mid else scape, 3, _STIPE, mid)
    _daisy(flower, center, (.22, -.78, .68), .030, 14, False, mid)
    runner.emit(part, 'Sorrel_Russet_runner', True)
    stalks.emit(part, 'Sorrel_Petioles_and_scape', True)
    leaves.emit(part, 'Sorrel_Threefold_leaves')
    flower.emit(part, 'Sorrel_Ivory_flower')


# Strap-leaf stations are XYZ, half width. Each leaf has its own fold, crest,
# and falling tip. The silhouette is the path itself, not a bent upright card.
_STRAPS = (
    (179, -12, ((-.008, .003, -.002, .006), (-.033, .006, .103, .018),
                (-.111, .027, .234, .019), (-.164, .035, .259, .012), (-.204, .026, .246, 0))),
    (-134, 18, ((-.011, -.006, -.002, .007), (-.041, -.024, .090, .020),
                (-.086, -.070, .150, .016), (-.110, -.111, .147, .009), (-.125, -.136, .116, 0))),
    (99, -21, ((.002, .009, 0, .006), (.012, .043, .135, .020),
               (.036, .089, .204, .017), (.046, .109, .216, .009), (.041, .146, .194, 0))),
    (28, 16, ((.007, .009, -.003, .007), (.045, .038, .109, .022),
              (.114, .085, .167, .020), (.207, .112, .142, .013), (.272, .122, .078, 0))),
    (-16, -18, ((.012, -.003, -.002, .008), (.048, -.022, .096, .022),
                (.110, -.049, .132, .017), (.170, -.063, .098, .010), (.194, -.074, .045, 0))),
    (-78, 19, ((.001, -.012, -.002, .005), (.008, -.049, .077, .018),
               (.040, -.100, .116, .015), (.072, -.150, .101, .010), (.077, -.184, .053, 0))),
    (62, 22, ((-.004, .004, -.002, .006), (-.009, .030, .098, .016),
              (-.007, .053, .179, .013), (.020, .074, .222, .009), (.045, .081, .240, 0))),
)


def _strap(m, path, yaw, bank, mid):
    if mid:
        path = (path[0], path[2], path[3], path[4])
    previous = None
    for k, p in enumerate(path):
        t = k/(len(path)-1)
        if k == len(path)-1:
            tip = m.point(p[:3], (113, 147, 104))
            for a, b in zip(previous, previous[1:]):
                m.face(b, a, tip)
            break
        axis = _unit(_sub(path[k+1][:3], path[max(0, k-1)][:3]))
        a = radians(yaw + bank*t)
        side = _unit(_cross(axis, _cross((-sin(a), cos(a), 0), axis)))
        normal = _cross(axis, side)
        row = []
        for s in ((-1, 1) if mid else (-1, 0, 1)):
            banked = _add(_mul(side, s*p[3]), _mul(normal, p[3]*(.23*s - (.31 if s == 0 else 0))))
            col = _mix((64, 87, 69), ((87, 125, 87), (109, 146, 91), (101, 138, 83))[s+1], .12+.88*t)
            row.append(m.point(_add(p[:3], banked), col))
        if previous is not None:
            for j in range(len(row)-1):
                m.face(previous[j], row[j], row[j+1], previous[j+1])
        previous = row


# The three pedicels leave the OUTSIDE of this arch at different heights.
_ARCH = ((0, .002, -.005, .0057), (-.030, .014, .140, .005),
         (-.021, .035, .267, .0046), (.021, .037, .350, .0042),
         (.072, .026, .408, .0038), (.130, .009, .430, .0035),
         (.175, -.009, .414, .0031), (.199, -.026, .375, .0027))
_BELLS = (
    ((.072, .026, .408), (.076, -.004, .403), (.075, -.027, .378),
     (.09, -.29, -.95), .078, .031, -18),
    ((.130, .009, .430), (.135, .031, .428), (.143, .042, .408),
     (.48, .21, -.85), .070, .027, 11),
    (None, None, (.199, -.026, .375), (.48, -.32, -.81), .074, .029, 35),
)


def _corolla(m, socket, direction, length, radius, roll, mid):
    axis = _unit(direction)
    u, v = _basis(axis, (1, 0, 0))
    phase, n = radians(roll), 6
    at = lambda t: _add(socket, _mul(axis, length*t))
    apex = m.point(socket, (98, 98, 135))
    profile = ((.27, .56), (.79, .71)) if mid else ((.15, .42), (.33, .57), (.66, .59), (.80, .72))
    prev = None
    for t, r in profile:
        tint = _mix((95, 98, 146), (128, 119, 178), t)
        ring = _ring(m, at(t), u, v, r*radius, n, phase,
                     lambda j: _mix(tint, (138, 145, 191), .30 if j in (1, 4) else .05))
        if prev is None:
            _end(m, ring, apex, True)
        else:
            _wall(m, prev, ring)
        prev = ring
    for j, (reach, turn) in enumerate(((1, .97), (.92, 1), (.98, .96), (1.04, .93), (.97, 1), (1.03, .95))):
        a = phase + (j+.5)*2*pi/n
        radial = _add(_mul(u, cos(a)), _mul(v, sin(a)))
        edge = (prev[j], prev[(j+1) % n])
        tip = m.point(_add(at(turn), _mul(radial, radius*reach)), (159, 147, 198))
        if mid:
            m.face(*edge, tip)
        else:
            # Curled lip: a pair of knuckles dips below the reflexed tip.
            across = _cross(axis, radial)
            knee = _add(at(turn+.055), _mul(radial, radius*reach*.82))
            lo = m.point(_add(knee, _mul(across, -radius*.19)), (130, 119, 172))
            hi = m.point(_add(knee, _mul(across, radius*.17)), (145, 135, 187))
            m.face(*edge, hi, lo)
            m.face(lo, hi, tip)
    if not mid:
        # Short pale style catches light inside the open mouth, not across it.
        p = _add(at(.71), _mul(u, .0018))
        _shoot(m, (at(.17)+(.0028,), p+(.0029,), at(.77)+(.0015,)), 4,
               ((117, 108, 140), (181, 166, 167), (102, 98, 137)), True)


def _bluebells(mid, part):
    fan, stem = _Mesh(), _Mesh()
    for i, (yaw, bank, path) in enumerate(_STRAPS):
        if not mid or i != 6:
            _strap(fan, path, yaw, bank, mid)
    path = tuple(_ARCH[i] for i in (0, 2, 4, 5, 7)) if mid else _ARCH
    _shoot(stem, path, 3 if mid else 5, _SCAPE, mid)
    for idx, (node, elbow, socket, direction, length, radius, roll) in enumerate(_BELLS):
        if node:
            path = (node+(.0031,), elbow+(.0029,), socket+(.0027,))
            _shoot(stem, (path[0], path[-1]) if mid else path, 3, _SCAPE, mid)
        bell = _Mesh()
        _corolla(bell, socket, direction, length, radius, roll, mid)
        bell.emit(part, 'Bluebell_' + ('Lower_pendant', 'High_pendant', 'Terminal_pendant')[idx], True)
    fan.emit(part, 'Bluebell_Folded_strap_fan')
    stem.emit(part, 'Bluebell_Bent_raceme', True)


# Bilberry scaffold. Forks are knotted to specific stations, not a shell
# around the crown. The upright behind the leader and the low forward spur
# keep their own space when the specimen is viewed end-on.
_LEADER = ((0, 0, -.010, .028), (.076, -.008, .203, .024), (.183, -.053, .409, .018),
           (.295, -.084, .565, .015), (.458, -.075, .685, .011),
           (.571, -.047, .756, .008), (.623, -.008, .810, .0035))
_LEFT = (_LEADER[1][:3]+(.017,), (-.040, .039, .353, .013), (-.226, .070, .461, .011),
         (-.380, .111, .521, .008), (-.511, .097, .608, .0035))
_BACK = (_LEADER[2][:3]+(.016,), (.125, .059, .600, .012), (.034, .176, .752, .009),
         (-.050, .232, .858, .006), (-.080, .222, .926, .003))
_CANDLE = (_LEADER[3][:3]+(.010,), (.271, -.028, .691, .008),
           (.328, .029, .806, .005), (.315, .052, .875, .0025))
_SPUR = (_LEADER[2][:3]+(.011,), (.262, -.192, .406, .008), (.372, -.261, .476, .0035))
_LEFT_TIP = (_LEFT[2][:3]+(.008,), (-.252, .117, .551, .005), (-.237, .138, .631, .0025))
_SPRAYS = (_LEADER, _LEFT, _BACK, _CANDLE, _SPUR, _LEFT_TIP)
# On a numbered branch segment: fraction, yaw/pitch/bank, length, half-width,
# paint, keep at mid. Leaves alternate from the twig, not from a single pivot.
_BILBERRY_LEAVES = (
    ((3,.67,-55,-17,28,.119,.042,2,0), (4,.14,157,41,-16,.113,.040,1,1),
     (4,.44,-34,-29,31,.145,.052,0,1), (4,.76,69,47,18,.134,.048,1,1),
     (5,.14,-19,12,-26,.136,.047,0,1), (5,.49,109,44,24,.096,.040,2,0),
     (5,.74,29,33,-19,.123,.043,1,2)),
    ((1,.67,172,39,22,.126,.042,1,1), (1,.83,-71,-5,-26,.111,.038,2,0),
     (2,.31,120,48,11,.119,.042,1,0), (2,.55,-124,-13,37,.122,.049,0,1),
     (3,.17,57,61,-14,.110,.042,1,0), (3,.55,139,48,19,.124,.045,0,1),
     (3,.84,-162,16,-18,.133,.048,1,2)),
    ((1,.41,-148,9,22,.126,.041,2,0), (1,.73,42,36,-13,.119,.042,0,1),
     (2,.20,156,12,29,.125,.049,0,1), (2,.49,-52,38,-26,.098,.037,2,0),
     (2,.82,171,22,18,.119,.044,1,1), (3,.38,58,39,-23,.119,.045,0,1),
     (3,.82,124,66,20,.105,.040,1,2)),
    ((1,.23,29,-3,36,.107,.037,0,0), (1,.63,132,31,-14,.112,.044,1,1),
     (2,.23,24,36,-27,.118,.041,0,1), (2,.75,99,66,19,.091,.036,1,0)),
    ((0,.74,143,13,26,.107,.042,2,0), (1,.22,-79,-26,18,.119,.045,0,1),
     (1,.50,87,34,-25,.093,.034,2,0), (1,.79,-13,24,26,.113,.046,1,1)),
    ((0,.58,165,8,-20,.092,.035,0,0), (1,.25,25,36,24,.102,.037,1,1),
     (1,.72,130,57,17,.093,.034,0,0)),
)


def _on(path, seg, t):
    a, b = path[seg][:3], path[seg+1][:3]
    return _add(a, _mul(_sub(b, a), t))


# Fruit hangs by its own fine pedicel. Socket = hanging point on that twig;
# offset = position of the berry's navel relative to socket (top of fruit).
_FRUIT = (
    (0,4,.79, (.015,-.035,-.042), .044, 15, False),
    (0,5,.38, (.027, .026,-.062), .038, 48, True),
    (1,3,.61, (-.027,-.022,-.037), .040, 31, True),
    (1,3,.24, (.008,-.039,-.058), .035, -8, False),
    (2,2,.67, (-.022,.014,-.051), .040, 59, True),
)


def _berry(m, navel, r, phase, mid):
    # Local pole points down and a little towards the exposed blossom scar.
    axis = _unit((.14, -.28, -.95))
    u, v = _basis(axis)
    foot = lambda t: _add(navel, _mul(axis, t*r))
    apex = m.point(navel, (72, 75, 98))
    profiles = ((.86, 1, (63, 63, 86)),) if mid else (
        (.39, .82, (85, 88, 113)), (.96, 1, (66, 65, 91)), (1.55, .66, (49, 48, 68)),
        (1.72, .31, (73, 68, 84)))
    prev = None
    # The two smaller berries have five facets around the bloom, not six.
    sides = 4 if mid else (5 if r < .040 else 6)
    for t, w, c in profiles:
        ring = _ring(m, foot(t), u, v, w*r, sides, radians(phase),
                     lambda j: _mix(c, (107, 110, 133), .16 if j in (0, 1) else 0))
        if prev is None:
            _end(m, ring, apex, True)
        else:
            _wall(m, prev, ring)
        prev = ring
    _end(m, prev, m.point(foot(1.76 if mid else 1.60), (46, 43, 57)))


def _bilberry(mid, part):
    forks, twigs, pedicels, fruit = (_Mesh() for _ in range(4))
    leaf_groups = [_Mesh() for _ in range(3)]
    rails = []
    for i, (path, leaves) in enumerate(zip(_SPRAYS, _BILBERRY_LEAVES)):
        # Keep the leader sockets and the high points of each arch. Relocate
        # intermediate petioles to the actual reduced twig, not the old curve.
        coarse = ((0,1,2,3,5,6), (0,2,4), (0,2,4), (0,3), (0,1,2), (0,2))[i]
        keep = coarse if mid else tuple(range(len(path)))
        rail = _rail(path, keep)
        rails.append(rail)
        _shoot(forks if i < 3 else twigs, [rail[k] for k in keep],
               3 if mid or i > 2 else 4, _WOOD if i < 3 else _TWIG, True)
        for seg, t, yaw, pitch, roll, length, half, tint, keep_leaf in leaves:
            if not mid or keep_leaf:
                shape = 'oval_wide' if keep_leaf == 2 else 'oval'
                _lamina(leaf_groups[(0,1,2,0,0,1)[i]], _on(rail, seg, t),
                        _frame(yaw, pitch, roll), length*1.16, half*1.34, _OVAL[tint], shape, mid)
    for branch, seg, t, offset, r, phase, keep in _FRUIT:
        if mid and not keep:
            continue
        p = _on(rails[branch], seg, t)
        q = _add(p, offset)
        _shoot(pedicels, (p+(.0042,), q+(.003,)), 3, _TWIG, mid)
        _berry(fruit, q, r, phase, mid)
    forks.emit(part, 'Bilberry_Arched_wood', True)
    twigs.emit(part, 'Bilberry_Side_shoots', True)
    for m, name in zip(leaf_groups, ('Leader', 'Low_fork', 'Back_fork')):
        m.emit(part, 'Bilberry_' + name + '_leaves')
    pedicels.emit(part, 'Bilberry_Fruit_stalks', True)
    fruit.emit(part, 'Bilberry_Dusky_fruit', True)


# Rose campion. The front flower is seen almost face-on, the smaller one in
# profile. Between them is a third, uninterrupted silhouette: a closed bud.
_CAMP_MAIN = ((0, 0, -.004, .006), (-.012, -.005, .085, .005),
              (-.041, -.017, .215, .0041), (-.077, -.023, .309, .0036),
              (-.104, -.024, .367, .0033))
_CAMP_SIDE = ((_CAMP_MAIN[1][:3]+(.0049,)), (.030, .018, .224, .0042),
              (.062, .033, .305, .0038), (.104, .051, .355, .0033),
              (.146, .055, .350, .003))
_CAMP_BUD = (_CAMP_SIDE[1][:3]+(.0035,), (.032, .032, .320, .0031),
             (.026, .052, .377, .0028))
# Position, bearing/elevation/roll, size. Low opposite blades spread wide;
# the pairs at the stem joints are narrower and clear of the two corollas.
_CAMP_POSES = (
    ((-.003,-.006,.005), -143, 30, 25, .197, .040),
    ((.005,.003,.006), 25, 31, -21, .180, .040),
    ((-.004,.009,.012), 144, 45, -15, .135, .031),
    ((.001,-.007,.010), -66, 17, 27, .145, .039),
    (_CAMP_MAIN[2][:3], 159, 21, -17, .078, .014),
    (_CAMP_MAIN[2][:3], -13, 49, 28, .057, .012),
    (_CAMP_SIDE[1][:3], 21, 26, -20, .072, .013),
    (_CAMP_SIDE[1][:3], -145, 40, 17, .051, .011),
)


def _calyx(m, heel, axis, length, r, mid, bud=False):
    """Ribbed, inflated sepal tube. On the bud the rose tip is still furled."""
    axis = _unit(axis)
    u, v = _basis(axis)
    at = lambda t: _add(heel, _mul(axis, t*length))
    prev = None
    apex = m.point(heel, (100, 105, 77))
    levels = ((.44, 1), (.76, .83)) if bud else ((.44, 1), (1, .80))
    if mid and bud:
        levels = ((.68, 1),)
    for t, w in levels:
        n = 4 if mid else 8
        ring = _ring(m, at(t), u, v, w*r, n, .25,
                     lambda j: _mix((102, 128, 85), (138, 79, 91), .7 if j % 2 else .14))
        if prev is None:
            _end(m, ring, apex, True)
        else:
            _wall(m, prev, ring)
        prev = ring
    if bud:
        _end(m, prev, m.point(at(1.14), (197, 109, 148)))
    return at(1)


def _campion(mid, part):
    stem, leaves, sepals, bud = (_Mesh() for _ in range(4))
    for p, keep in ((_CAMP_MAIN, (0,1,2,4)), (_CAMP_SIDE, (0,1,3,4)), (_CAMP_BUD, (0,2))):
        _shoot(stem, [p[k] for k in keep] if mid else p, 3 if mid else 4, _SCAPE, mid)
    for i, (p, yaw, pitch, roll, length, half) in enumerate(_CAMP_POSES):
        _lamina(leaves, p, _frame(yaw, pitch, roll), length, half,
                _CAMP_LEAF[int(i in (1,4,7))], 'basal' if i < 4 else 'lance', mid)
    for p, direction, length, r, radius, roll, name in (
            (_CAMP_MAIN[-1][:3], (-.18, -.56, .81), .026, .009, .057, 9, 'Open_flower'),
            (_CAMP_SIDE[-1][:3], (.91, .23, -.34), .030, .008, .038, 31, 'Profile_flower')):
        flower = _Mesh()
        center = _calyx(sepals, p, direction, length, r, mid)
        _daisy(flower, center, direction, radius, roll, True, mid,
               depth=.40 if name == 'Profile_flower' else .08)
        flower.emit(part, 'Campion_' + name)
    _calyx(bud, _CAMP_BUD[-1][:3], (.27, .16, .95), .041, .010, mid, True)
    stem.emit(part, 'Campion_Forked_stalks', True)
    leaves.emit(part, 'Campion_Opposite_leaves')
    sepals.emit(part, 'Campion_Ribbed_calyces', True)
    bud.emit(part, 'Campion_Furled_bud', True)


def build(specimen, lod, part):
    """Emit sorrel (0), bluebells (1), bilberry (2) or campion (3); LOD 0/1."""
    if specimen not in (0, 1, 2, 3) or lod not in (0, 1):
        raise ValueError('expected specimen 0..3 and lod 0 (full) or 1 (mid)')
    (_sorrel, _bluebells, _bilberry, _campion)[specimen](lod == 1, part)

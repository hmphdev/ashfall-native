"""Three fixed trail stones. Metres, Blender Z up; the display side is +Y.

The station numbers are landmarks, not subdivision counts. Keep their numbers
when pulling a corner in Edit Mode: the simplifications follow the same cuts.
Pigment islands are inset *in* the surface, with a narrow rim of host colour.
There are no floating decals, intersecting shells or texture dependencies.
"""

from math import hypot


def _rgb(value):
    return tuple(bytes.fromhex(value))


def _mix(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def _tint(a, b, t):
    return tuple(round(v) for v in _mix(a, b, t))


class _Stone:
    def __init__(self):
        self.verts, self.faces, self.colors = [], [], []

    def vertex(self, p, c):
        i = len(self.verts)
        self.verts.append(tuple(p))
        self.colors.append(c)
        return i

    def station(self, points, colors, keep):
        return {k: self.vertex(points[k], colors[k]) for k in keep}

    def stitch(self, lo, hi):
        # Equal landmarks give editable quads. When a corner dies out, carry
        # its last triangle to the next common landmark, including at wrap.
        keys = sorted(lo.keys() | hi.keys())
        i, j = lo[keys[0]], hi[keys[0]]
        for k in keys[1:] + keys[:1]:
            a, b = lo.get(k, i), hi.get(k, j)
            if a == i:
                self.faces.append((i, b, j))
            elif b == j:
                self.faces.append((i, a, j))
            else:
                self.faces.append((i, a, b, j))
            i, j = a, b

    def island(self, face, sides, rim_color, fill_color, mid):
        """Paint a lobed island on a named quad. Each stroke is drawn in its UV
        square; UV here is only a pencil coordinate, not an exported attribute.
        Ear-clip the four gaps outside the stroke so bays remain stone-coloured.
        """
        self.faces.remove(face)
        corners = ((0, 0), (1, 0), (1, 1), (0, 1))
        path = tuple(p for side in sides for p in (side[:1] if mid else side))
        anchors = [sum(map(len, sides[:i])) for i in range(4)] if not mid else list(range(4))
        host = [self.verts[i] for i in face]
        shades = [self.colors[i] for i in face]

        def across(c, u, v):
            return _mix(_mix(c[0], c[1], u), _mix(c[3], c[2], u), v)

        # Parallel inset, rather than scaling about the centre (which can
        # cross the outlines at re-entrant corners of the moss).
        outside, inside, inset = [], [], []
        for k, (u, v) in enumerate(path):
            outside.append(self.vertex(across(host, u, v), tuple(round(x) for x in across(shades, u, v))))
            a, b = path[k-1], path[(k+1) % len(path)]
            ab, bc = hypot(u-a[0], v-a[1]), hypot(b[0]-u, b[1]-v)
            nx, ny = (a[1]-v)/ab, (u-a[0])/ab
            mx, my = (v-b[1])/bc, (b[0]-u)/bc
            w = .018 / (1 + nx*mx + ny*my)
            s, t = u + w*(nx+mx), v + w*(ny+my)
            inset.append((s, t))
            inside.append(self.vertex(across(host, s, t), rim_color))
        uv = dict(zip(face, corners))
        uv.update(zip(outside, path))
        for k, start in enumerate(anchors):
            end = anchors[k + 1] if k < 3 else len(path)
            arc = [outside[n % len(path)] for n in range(start, end + 1)]
            poly = [face[k], face[(k + 1) % 4], *reversed(arc)]
            self.faces.extend(_ears(poly, uv))
        for i in range(len(path)):
            j = (i + 1) % len(path)
            self.faces.append((outside[i], outside[j], inside[j], inside[i]))
        # A small value shift across the cushion, not confetti on its facets.
        for i, (u, v) in zip(inside, path):
            self.colors[i] = _tint(rim_color, fill_color, .23 + .60 * v)
        uv.update(zip(inside, inset))
        self.faces.extend(_ears(inside, uv))

    def emit(self, name, part, dx, dy):
        # Use the master footprint's centre for both LODs.
        verts = [(x + dx, y + dy, z) for x, y, z in self.verts]
        part(name, verts, self.faces, self.colors, smooth=True)


def _ears(poly, uv):
    def cross(a, b, c):
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])

    poly = list(poly)
    while len(poly) > 3:
        for i, b in enumerate(poly):
            a, c = poly[i - 1], poly[(i + 1) % len(poly)]
            pa, pb, pc = uv[a], uv[b], uv[c]
            if cross(pa, pb, pc) <= 1e-10:
                continue
            if any(min(cross(pa, pb, uv[p]), cross(pb, pc, uv[p]), cross(pc, pa, uv[p])) >= -1e-10
                   for p in poly if p not in (a, b, c)):
                continue
            yield a, b, c
            poly.pop(i)
            break
        else:
            raise ValueError('Stroke folds across its panel')
    yield tuple(poly)


def _palette(**colors):
    return {k: _rgb(v) for k, v in colors.items()}


def _paint(palette, keys):
    return [palette[k] for k in keys.split()]


# SLATE. Three independent cleavages, not scaled copies of one footprint.
# Walk from the back of the toe CCW, round the blunt high end, back to the toe.
_LOW = (
    (-1.26,-.34,.085),(-1.03,-.71,.13),(-.63,-.89,.20),(-.19,-1.00,.25),
    (.38,-.96,.33),(.94,-.83,.42),(1.24,-.46,.46),(1.27,.01,.49),
    (1.16,.60,.45),(.99,.84,.44),(.51,.96,.36),(.01,1.00,.28),
    (-.54,.87,.23),(-1.01,.63,.17),(-1.24,.28,.11),(-1.29,-.06,.07))
_MIDDLE = (
    (-1.02,-.34,.22),(-.91,-.58,.25),(-.53,-.81,.35),(-.17,-.86,.43),
    (.28,-.89,.51),(.87,-.76,.65),(1.16,-.44,.67),(1.20,.03,.72),
    (1.12,.58,.76),(.94,.73,.71),(.41,.86,.60),(-.03,.87,.49),
    (-.49,.76,.39),(-.81,.53,.32),(-1.06,.24,.25),(-1.13,-.05,.20))
_BROW = (
    (-.79,-.30),(-.62,-.53),(-.39,-.64),(-.13,-.74),(.17,-.76),(.93,-.68),
    (1.17,-.41),(1.22,-.03),(1.12,.42),(.98,.62),(.32,.70),(-.03,.64),
    (-.33,.60),(-.59,.45),(-.77,.20),(-.87,-.04))

_SLATE = _palette(mud='6c6967', toe='a09382', coal='515760', deep='646972',
                  violet='777884', lead='818793', steel='969fa6', flint='a5acaf',
                  bed='8a8c91', sun='adb3b0', wet='747d86', herb='959952', ochre='bcad60')

# The long moss raft tracks the up-dip edge, leaving the downhill table bare.
_RAFT = (((.10,.39),(.24,.34),(.32,.37),(.45,.29),(.52,.31)),
         ((.83,.22),(.90,.25),(.86,.31),(.95,.32)),
         ((.88,.43),(.76,.47),(.71,.44),(.59,.52),(.52,.49)),
         ((.26,.58),(.22,.54),(.12,.56),(.16,.49),(.06,.48)))


def _slate(mid, part):
    rock = _Stone()
    all_keys = tuple(range(16))
    rim = (0, 2, 5, 6, 7, 9, 11, 13, 15)
    few = (0, 3, 6, 8, 11, 14)
    last = None

    def layer(points, paint, sparse, near_only=False):
        nonlocal last
        if near_only and mid:
            return
        s = rock.station(points, _paint(_SLATE, paint), sparse if mid else all_keys)
        if last is None:
            rock.faces.append(tuple(reversed(s.values())))
        else:
            rock.stitch(last, s)
        last = s

    soil = 'toe mud mud mud mud wet wet mud mud mud wet mud mud toe toe toe'
    edges = 'toe bed bed steel flint lead lead steel bed bed steel flint steel bed toe toe'
    crack = 'bed wet deep coal deep deep violet wet deep coal deep deep wet bed bed toe'
    light = 'bed steel steel flint sun steel lead steel flint steel sun steel flint steel bed bed'
    crown = 'bed steel flint flint steel steel steel sun sun flint flint steel steel flint steel bed'
    layer([(x * .88, y * .88, -.08) for x, y, z in _LOW], soil, (0, 1, 3, 5, 8, 11, 14))
    layer([(x * .986, y * .981, z - .045) for x, y, z in _LOW], soil, (), True)
    layer(_LOW, edges, (0, 1, 3, 5, 6, 7, 8, 9, 11, 13, 15))
    # Hollowed returns follow the *next* blade, leaving ledges at both toes.
    layer([(x * .84 + .045, y * .86, z + .016) for x, y, z in _LOW], crack, few)
    layer([(x * .98, y * .98, z - .046) for x, y, z in _MIDDLE], crack, (), True)
    layer(_MIDDLE, edges, (0, 2, 5, 7, 8, 10, 13, 15))
    layer([(x * .93 + .014, y * .91, z + .022) for x, y, z in _MIDDLE], light, (), True)
    layer([(x * .80 + .064, y * .76, z + .042) for x, y, z in _MIDDLE], crack, few)
    lip = [(x, y, .637 + .37*x - .044*y) for x, y in _BROW]
    layer([(x * .97, y * .97, .78*z + .22*(m[2]+.042))
           for (x, y, z), m in zip(lip, _MIDDLE)], crack, (), True)
    layer(lip, light, rim)
    cap = [(x * .94 + .016, y * .90, 0) for x, y in _BROW]
    cap = [(x, y, .695 + .37*x - .044*y) for x, y, _ in cap]
    layer(cap, crown, (0, 4, 5, 7, 9, 10, 14))
    pairs = [(i, 14 - i) for i in range(7) if i in last]
    if 15 in last:
        rock.faces.append((last[14], last[15], last[0]))
    for (a, b), (c, d) in zip(pairs, pairs[1:]):
        rock.faces.append((last[a], last[c], last[d], last[b]))
    a, b = pairs[-1]
    rock.faces.append((last[a], last[7], last[b]))
    rock.island(tuple(last[k] for k in (4, 5, 9, 10)), _RAFT, _SLATE['herb'], _SLATE['ochre'], mid)
    rock.emit('Slate | three dipping beds', part, .01, 0)


# ERRATIC. A transverse section through *one* stone; the two knuckles share
# the recessed floor of the break. Y/Z coordinates trace a rubbed end in
# profile. The last and first vertices are the heel and toe of the flat sole.
_RUBBED = ((.62,0),(.84,.075),(.97,.23),(1,.45),(.94,.67),(.77,.84),
           (.48,.95),(.16,1),(-.21,.99),(-.56,.91),(-.81,.77),(-.97,.55),
           (-1,.31),(-.91,.14),(-.69,0))
# x at the sole, pitch of that section towards the right, front & rear radii,
# centre shift in Y, sole elevation, crown elevation.
_KNUCKLES = (
    (-1.18, .035, .33,.28, .08,.28,.83),
    (-1.07, .035, .68,.59, .04,.07,1.10),
    (-.81,  .015, .90,.83, .04,-.08,1.37),
    (-.48,  .040, 1.0,.97, .015,-.08,1.46),
    (-.36,  .235, .96,.97, .00,-.08,1.40),
    (-.30,  .48,  .88,.85, .015,-.075,1.20),  # ragged lip of tall half
    (-.255, .48,  .63,.58,-.015,-.08,.76),    # shadow deep inside fissure
    (-.205, .49,  .87,.82, .005,-.08,1.155),
    (-.12,  .48,  .97,.92,-.005,-.08,1.24),
    (.21,   .30, 1.02,.98,-.02,-.08,1.265),
    (.67,   .12,  .97,.87,-.04,-.08,1.19),
    (1.02,  .055, .69,.65,-.01,.035,1.01),
    (1.16,  .035, .33,.26, .04,.20,.77))
_ERRATIC = _palette(earth='766e69', umber='827872', dun='918680', ash='9b928a',
                    plum='8c8386', mist='a9a09a', wash='b4aba0', joint='504c4c',
                    deep='605957', moss='96954f', gold='b6aa69')
_FLECK = (((.17,.45),(.36,.32),(.42,.37)), ((.71,.32),(.65,.43),(.76,.44)),
          ((.67,.54),(.51,.54),(.37,.65)), ((.23,.63),(.30,.53),(.14,.57)))
_ROUND_STROKE = (((.14,.40),(.24,.32),(.28,.36),(.39,.22)),
                 ((.63,.20),(.65,.27),(.80,.26),(.76,.40)),
                 ((.85,.51),(.71,.59),(.66,.53),(.56,.67)),
                 ((.37,.71),(.29,.64),(.18,.66),(.21,.53)))


def _erratic(mid, part):
    rock = _Stone()
    # Keep both lips, the furrow and the two crown elevations at distance.
    end = (0, 4, 7, 11, 14)
    broad = (0, 3, 5, 7, 10, 12, 14)
    seam = (0, 3, 7, 11, 14)
    sparse = {0:end, 2:broad, 3:(0, 1, 3, 5, 7, 9, 10, 12, 14), 5:seam, 6:seam, 7:seam,
              9:broad, 10:broad, 11:broad, 12:end}
    main = 'earth umber dun ash dun ash mist mist mist ash plum plum dun umber earth'
    left = 'earth dun ash plum plum ash wash mist ash dun dun plum ash dun earth'
    right = 'earth dun ash ash mist mist ash wash ash ash dun dun umber umber earth'
    fissure = 'deep joint joint deep deep joint deep deep joint joint deep joint deep deep deep'
    lip = 'earth umber umber dun dun ash ash mist ash plum plum dun umber umber earth'
    last = None
    stations = {}
    for i, (x, pitch, fore, aft, off, sole, peak) in enumerate(_KNUCKLES):
        if mid and i not in sparse:
            continue
        points = []
        for y, h in _RUBBED:
            z = sole + h * (peak - sole)
            # The fracture also rakes across the back; the facing lips have
            # identical rake so the dark slot does not scissor shut at a corner.
            depth = off + y * (fore if y > 0 else aft)
            rake = (.085 if 4 <= i <= 8 else .022) * depth
            points.append((x + pitch * (z+.08)/1.265 + rake, depth, z))
        paint = fissure if i == 6 else lip if i in (5, 7) else left if i < 5 else right if i < 11 else main
        keep = sparse[i] if mid else (0, 2, 4, 6, 7, 9, 11, 13, 14) if i in (0, 12) else range(15)
        ring = rock.station(points, _paint(_ERRATIC, paint), keep)
        stations[i] = ring
        if last is None:
            rock.faces.append(tuple(reversed(ring.values())))
        else:
            rock.stitch(last, ring)
        last = ring
    rock.faces.append(tuple(last.values()))
    if not mid:
        # The moss catches on two rubbed flats, not in a belt around each dome.
        for a, b, j, stroke in ((2, 3, 5, _ROUND_STROKE), (9, 10, 6, _FLECK)):
            lo, hi = stations[a], stations[b]
            rock.island((lo[j], lo[j+1], hi[j+1], hi[j]), stroke,
                        _ERRATIC['moss'], _ERRATIC['gold'], False)
    else:
        # Single paint handles on the retained crown flats, no little cards.
        rock.colors[stations[2][5]] = _ERRATIC['moss']
        rock.colors[stations[9][7]] = _tint(_ERRATIC['wash'], _ERRATIC['gold'], .65)
    rock.emit('Erratic | raking cleft', part, -.0073, -.0075)


# GRANITE. Landmarks 10 and 11 are the two arrises of the impact scar. They
# climb diagonally from the toe to the little chisel edge at the summit.
_GROUND = ((-1.07,-.48),(-.66,-.85),(-.18,-.98),(.49,-.83),(.95,-.57),
           (1.15,-.12),(1.18,.29),(.93,.68),(.47,.91),(-.13,.99),
           (-.64,.91),(-.99,.70),(-1.17,.32),(-1.18,-.09))
_ANKLE = ((-1.04,-.46,.20),(-.65,-.85,.31),(-.15,-1.0,.29),(.48,-.86,.24),
          (.98,-.60,.18),(1.17,-.13,.13),(1.16,.31,.16),(.91,.71,.22),
          (.44,.93,.28),(-.16,.995,.30),(-.64,.90,.23),(-.96,.71,.18),
          (-1.13,.34,.17),(-1.15,-.08,.16))
_BREAK = ((-.88,-.34,.72),(-.59,-.66,.75),(-.17,-.77,.74),(.38,-.66,.60),
          (.77,-.51,.48),(.98,-.15,.39),(.96,.26,.42),(.76,.54,.48),
          (.32,.74,.58),(-.19,.73,.67),(-.52,.64,.72),(-.80,.53,.67),
          (-.93,.29,.59),(-.95,-.03,.60))
_BROW_LINE = ((-.67,-.23,1.13),(-.50,-.40,1.19),(-.15,-.52,1.12),(.26,-.49,.92),
              (.51,-.38,.76),(.67,-.13,.67),(.65,.12,.68),(.48,.31,.80),
              (.13,.43,.94),(-.15,.42,1.02),(-.34,.32,1.12),(-.50,.27,1.17),
              (-.68,.15,1.07),(-.71,-.03,1.05))
_PEAK = {0:(-.49,-.15,1.42), 2:(-.37,-.24,1.46), 4:(-.18,-.22,1.35),
         6:(-.14,-.105,1.31), 8:(-.26,.025,1.36), 10:(-.385,.045,1.45),
         11:(-.46,.04,1.47), 12:(-.52,-.035,1.43)}
_GRANITE = _palette(root='796f6a', iron='887b74', smoke='958a82', plum='8c8281',
                    grey='9f958c', clay='aca094', salt='bcaa96', scar='ccb8a1',
                    new='d4c2a9', rind='96945e', ivory='c5bf87')
# Separate crusts: one lobed pale rosette, one longer broken chain below it.
_ROSETTE = (((.12,.31),(.23,.25),(.31,.31),(.36,.18),(.48,.22)),
            ((.61,.19),(.64,.31),(.76,.30),(.73,.42),(.88,.47)),
            ((.81,.61),(.69,.57),(.66,.74),(.55,.70),(.46,.82)),
            ((.33,.74),(.34,.62),(.19,.64),(.23,.51),(.10,.48)))
_CHAIN = (((.16,.30),(.27,.24),(.34,.31),(.40,.26)),
          ((.67,.34),(.66,.41),(.83,.44),(.79,.52)),
          ((.87,.64),(.76,.72),(.67,.64),(.61,.72),(.48,.64)),
          ((.25,.60),(.28,.53),(.14,.51),(.20,.42)))


def _granite(mid, part):
    rock = _Stone()
    foot = [(x*.95, y*.95, -.08) for x, y in _GROUND]
    stations = []
    paint = ('iron root root iron iron root root root root iron salt clay iron root',
             'iron smoke plum plum iron iron smoke iron smoke smoke scar salt iron iron',
             'smoke grey grey smoke iron smoke iron grey plum smoke new scar iron smoke',
             'grey smoke clay clay grey smoke smoke grey clay grey scar new grey smoke',
             'grey grey clay grey salt clay smoke grey grey clay salt new smoke grey')
    keep = ((0, 2, 4, 5, 7, 9, 11, 12), (0, 2, 4, 5, 6, 7, 8, 9, 10, 11, 13),
            (0, 2, 5, 6, 7, 8, 9, 10, 11, 12), (0, 2, 5, 6, 7, 8, 9, 10, 11, 12),
            (0, 2, 6, 10, 11))
    for i, pts in enumerate((foot, _ANKLE, _BREAK, _BROW_LINE, _PEAK)):
        ids = keep[i] if mid else sorted(pts) if i == 4 else range(14)
        ring = rock.station(pts, _paint(_GRANITE, paint[i]), ids)
        if not stations:
            rock.faces.append(tuple(reversed(ring.values())))
        else:
            rock.stitch(stations[-1], ring)
        stations.append(ring)
    rock.faces.append(tuple(stations[-1].values()))
    lo, hi = stations[2:4]
    # An angular flake lost from the broad slant face. The lip throws a short
    # shadow onto the fresh pale plane; the scar tapers out toward the summit.
    panel = (lo[10], lo[11], hi[11], hi[10])
    a, b, c, d = (rock.verts[k] for k in panel)
    flake = ((.06,.16,'salt'), (.94,.035,'scar'), (.91,.69,'new'), (.63,.985,'new'), (.13,.89,'scar'))
    inner = []
    for u, v, pigment in (flake[:2] if mid else flake):
        x, y, z = _mix(_mix(a, b, u), _mix(d, c, u), v)
        inner.append(rock.vertex((x+.012, y-.041, z-.014), _GRANITE[pigment]))
    rock.faces.remove(panel)
    a, b, c, d = panel
    p, q = inner[:2]
    rock.faces.append((a, b, q, p))
    if mid:
        rock.faces.extend(((b, c, q), (q, c, d, p), (p, d, a)))
    else:
        r, s, t = inner[2:]
        rock.faces.extend(((b, c, r, q), (c, d, t, s, r), (d, a, p, t), tuple(inner)))
    for lower, j, stroke in ((1, 7, _CHAIN), (2, 8, _ROSETTE)):
        lo, hi = stations[lower:lower+2]
        rock.island((lo[j], lo[j+1], hi[j+1], hi[j]), stroke,
                    _GRANITE['rind'], _GRANITE['ivory'], mid)
    rock.emit('Granite | spalled shoulder', part, -.01, .0025)


def build(specimen, lod, part):
    """Emit the requested editable stone, without gallery or instance transforms."""
    if specimen not in (0, 1, 2) or lod not in (0, 1):
        raise ValueError('expected stone 0..2 and LOD 0..1')
    (_slate, _erratic, _granite)[specimen](bool(lod), part)

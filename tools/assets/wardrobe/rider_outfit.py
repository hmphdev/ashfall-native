"""Mara's riding kirtle, in Onizaki/Twist bind millimetres (+X left, +Y up,
+Z front). Only the bake callback boundary is in metres. The fitted body
supplies the linen underdress and opaque hose; don't put a second skin over it.
"""
from math import cos, pi, sin

import numpy as np


_TAU = 2*pi
_SIDES = ((1, 'L'), (-1, 'R'))


def _unit(v):
    v = np.asarray(v, float)
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-10)


def _mirror(s, points):
    return np.asarray(points) * (s, 1, 1)


def _angles(n):
    return np.arange(n)*(_TAU/n)


def bake(loft, oval, blade, strap, panel):
    def piece(name, rings, shade=None):
        loft(name, np.asarray(rings, float)*.001, shade)

    def cloth(name, face, normals, depth=2.5, lining=None):
        # Double back down the inside of the pattern. The loft caps only the
        # cloth thickness, never the armscye, the neck or the space between legs.
        face = np.asarray(face, float)
        inner = face - depth*np.asarray(normals)
        if lining is not None:
            inner = inner[:, lining]
        piece(name, np.concatenate((face, inner[:, ::-1]), axis=1),
              lambda i,j,t,u: .97 if j < face.shape[1] else .82)

    def cord(name, path, radius, aim, n=5):
        p = np.asarray(path, float)
        tangent = _unit(np.gradient(p, axis=0))
        across = _unit(np.cross(tangent, aim))
        out = np.cross(across, tangent)
        piece(name, [[c + radius*(u*cos(a) + v*sin(a)) for a in _angles(n)]
                     for c,u,v in zip(p,across,out)])

    _kirtle(piece, cloth, cord)
    _linen_arms(piece)
    _riding_skirt(cloth)
    _girdle(piece, cloth, cord, strap)
    _turnshoes(piece)


# The belt, waist seam and upper skirt all use the same girth. Front and back
# depths are separate: the waist curves forward above the seat. At the knee
# the wool hangs from the hip instead of continuing to expand like a bell.
# y, half-width, side z, front z, back z (mm)
_GIRTH = np.array([
    (450,171,-13,91,-118), (530,174,-10,92,-111), (660,169,-6,102,-108),
    (750,167,-2,109,-117), (817,166,0,118,-129), (868,164,5,119,-132),
    (914,154,17,118,-111), (952,138,26,119,-82), (982,119,25,123,-70),
    (1005,105,23,123,-61), (1025,95,21,118,-55), (1046,89,19,113,-53),
    (1076,86,18,111,-52), (1113,88,19,111,-53),
], float)


def _girth(y, a):
    rx, cz, front, back = [np.interp(y, _GIRTH[:,0], c) for c in _GIRTH[:,1:].T]
    c = cos(a)
    depth = front-cz if c >= 0 else cz-back
    return np.array([rx*sin(a), y, cz + depth*np.sign(c)*abs(c)**.86])


def _radial(a):
    return np.array([sin(a), 0., cos(a)])


# Each seven-point crosscut runs from the laced opening (or centre back) to
# the side seam. Above the bust, the inner edge turns out to a broad, shallow
# square neck. Full length to the belt: no bolero or cutaway at the waist.
_FRONT = (
    (1140, ((8,101),(31,106),(56,106),(75,94),(87,71),(94,45),(96,18))),
    (1171, ((10,107),(33,111),(57,113),(79,102),(93,79),(101,48),(106,19))),
    (1194, ((12,103),(34,109),(60,109),(81,97),(95,72),(104,44),(112,16))),
    (1209, ((13,96),(35,103),(59,102),(80,91),(95,67),(103,41),(110,15))),
    (1228, ((14,88),(34,92),(53,92),(73,83),(87,65),(97,44),(103,24))),
    (1241, ((16,80),(31,83),(48,83),(65,77),(82,63),(93,43),(102,24))),
    (1248, ((45,77),(55,74),(66,68),(78,58),(88,45),(95,32),(101,21))),
    (1274, ((54,51),(63,46),(72,39),(82,30),(90,24),(96,20),(102,15))),
    (1296, ((51,29),(61,24),(70,19),(80,12),(90,7),(97,4),(103,0))),
)
_BACK = (
    (1296, ((15,-79),(32,-80),(50,-80),(66,-76),(82,-70),(94,-63),(103,-55))),
    (1276, ((0,-82),(21,-83),(42,-84),(62,-82),(78,-79),(92,-76),(103,-72))),
    (1248, ((0,-82),(23,-83),(45,-83),(66,-82),(82,-81),(94,-80),(102,-76))),
    (1228, ((0,-80),(23,-81),(45,-82),(68,-79),(84,-77),(96,-73),(103,-65))),
    (1216, ((0,-78),(24,-79),(49,-78),(72,-71),(90,-57),(103,-36),(109,-16))),
    (1209, ((0,-77),(26,-78),(52,-77),(77,-68),(97,-49),(108,-19),(110,15))),
    (1194, ((0,-75),(25,-75),(53,-73),(78,-62),(97,-43),(108,-15),(112,16))),
    (1171, ((0,-69),(23,-69),(48,-66),(70,-56),(90,-38),(102,-12),(106,19))),
    (1140, ((0,-61),(21,-61),(43,-57),(63,-47),(81,-31),(92,-9),(96,18))),
)
_CROWN = (
    ((47,1324,2),(55,1320,1),(64,1316,-2),(75,1310,-5),
     (86,1307,-9),(96,1306,-12),(104,1305,-14)),
    ((44,1340,-33),(53,1336,-34),(63,1329,-35),(74,1322,-35),
     (85,1315,-34),(95,1310,-33),(105,1308,-32)),
    ((39,1330,-63),(50,1328,-62),(61,1323,-60),(73,1317,-58),
     (85,1310,-55),(96,1306,-52),(104,1304,-48)),
    ((31,1316,-75),(45,1316,-74),(58,1315,-72),(71,1311,-68),
     (84,1307,-63),(95,1303,-59),(104,1301,-54)),
)


def _kirtle(piece, cloth, cord):
    def lower(y, back):
        angles = np.linspace(pi if back else .077, pi/2, 7)
        section = np.array([_girth(y,a) for a in angles])
        if not back:
            # Ease across the lower bust, not at the waist or the opening.
            section[:,2] += 10*np.clip((y-1076)/37,0,1)*np.sin(2*angles)**2
        return section

    def row(y, xz):
        return [(x,y,z) for x,z in xz]

    levels = (983,1005,1025,1046,1076,1113)
    front = [lower(y,False) for y in levels] + [row(*r) for r in _FRONT]
    back = [row(*r) for r in _BACK] + [lower(y,True) for y in reversed(levels)]
    f = np.asarray([*front, *_CROWN, *back], float)
    normals = _unit(np.cross(np.gradient(f, axis=1), np.gradient(f, axis=0)))
    # The square neck, front opening and back neck have one continuous narrow
    # madder facing. It shares the seat delta, not a separate fit-to-skin pass.
    end = len(front) + len(_CROWN) + 2
    facing = np.stack((f[:end,0]+1.3*normals[:end,0],
                       f[:end,0]+.42*(f[:end,1]-f[:end,0])+1.7*normals[:end,0]), axis=1)
    # A little linen socket occupies the WHOLE scye (especially the axilla).
    # Its inner rim is under the wool. Its domed end stays under the rotating
    # sleeve head, not halfway down the humerus on a stationary torso bone.
    under = next(i for i,r in enumerate(front) if r[-1][1] == 1209)
    close = len(front) + len(_CROWN) + next(i for i,r in enumerate(back) if r[-1][1] == 1209)
    scye = f[under:close,-1]
    for s,side in _SIDES:
        cloth('torso_oxblood_seatBodice'+side, _mirror(s,f), _mirror(s,normals),
              3, lining=(0,2,4,6))
        cloth('torso_rose_seatFacing'+side, _mirror(s,facing),
              _mirror(s,normals[:end,:2]), 2)
        socket = []
        for dx, scale in [(-8,.98),(1,1.015),(10,.93),(18,.65)]:
            rim = scye.copy()
            rim[:,0] += dx
            rim[:,1:] = [1261,-26] + scale*(scye[:,1:] - [1261,-26])
            socket.append(_mirror(s,rim))
        piece('torso_ivory_ShiftGusset'+side, socket)

    # Linen gathered onto a shallow neckband. The last few millimetres on
    # each side disappear beneath the kirtle shoulders. No floating collar.
    bib = []
    for t in (0.,.54,1.):
        section = []
        for u in np.linspace(-1.,1.,17):
            x = (51+7*t)*u
            y = 1237 + 55*t + (5+9*t)*u*u
            z = np.interp(y,[1237,1248,1276,1292,1306],[82,76,58,48,31])
            z -= (6+7*t)*u*u
            z += (2.3-1.4*t)*cos(6*pi*u+.24*t) - 5*(1-t)**3
            section.append((x,y,z))
        bib.append(section)
    cloth('torso_ivory_seatGatheredNeck', bib, [0,0,1], 2.2)
    lip = np.asarray(bib[-1])
    cord('torso_ivory_seatNeckRoll', lip+[0,-1,1], 2.6, [0,0,1])

    # Madder underlap behind the spiral lacing. Derive the awl holes and the
    # facing depth from the same cut edge; the visible cord crosses only air
    # or the recessed underlap. The return runs inside the dress, not as Xs.
    edge = np.asarray(front)[:len(levels)+6,0]
    lipz = lambda y: np.interp(y, edge[:,1], edge[:,2])
    half = lambda y: np.interp(y, edge[:,1], edge[:,0])
    placket = [[(u*(x+3),y,z-2.5+.8*(1-u*u)) for u in (-1,0,1)] for x,y,z in edge]
    cloth('torso_rose_seatUnderlap', placket, [0,0,1], 2.4)
    for i,y in enumerate((1043,1072,1101,1130,1159,1188,1217)):
        path = []
        for t in (0.,.13,.50,.87,1.):
            h = y+17*t
            path.append(((2*t-1)*(half(h)+4),h,lipz(h)+1.8+3*sin(pi*t)))
        cord('torso_binding_seatSpiral'+str(i), path, 2.15, [0,0,1])


def _linen_arms(piece):
    # Ease at the crown, elbow and wrist, not a ball hanging from the forearm.
    # Elbow at |x|=328: a smaller elbow dome turns INSIDE a fuller coat of
    # linen. Quiet bias flutes run into the fitted, self-fabric wristband.
    def sleeve(name, s, cuts, n=14):
        angles = _angles(n)
        rings = []
        for x,y,z,ry,rz,fold,phase in cuts:
            ring = []
            for a in angles:
                ease = 1 + fold*(.78*cos(4*a+phase)+.22*cos(3*a-.4))
                ring.append((x, y+ry*cos(a)*ease, z+rz*sin(a)*ease))
            rings.append(_mirror(s,ring))
        piece(name, rings, lambda i,j,t,u: .95+.032*cos(4*_TAU*u+.9*t))

    for s,side in _SIDES:
        sleeve('upperarm'+side+'_ivory_ShiftSleeve',s,[
            (79,1269,-27,25,26,.015,0),(94,1267,-26,37,41,.025,0),
            (112,1265,-26,48,51,.035,.1),(140,1265,-26,52,50,.052,.3),
            (183,1266,-26,50,46,.070,.5),(241,1269,-25,45,42,.065,.7),
            (294,1270,-25,41,39,.047,.9),(322,1272,-25,39,38,.055,1.1),
            (338,1273,-25,37,36,.040,1.25)])
        sleeve('forearm'+side+'_ivory_ShiftLower',s,[
            (305,1274,-25,27,27,.016,0),(324,1273,-25,34,33,.028,.1),
            (347,1272,-25,39,38,.050,.3),(389,1270,-25,41,40,.063,.5),
            (442,1271,-25,38,37,.078,.8),(482,1272,-25,33,33,.084,1.),
            (503,1274,-26,32,31,.088,1.1),(515,1276,-26,25,26,.033,1.3),
            (522,1276,-26,24,25,0,0)])
        sleeve('forearm'+side+'_ivory_Wristband',s,[
            (511,1276,-26,28,29,.012,0),(515,1276,-26,28,29,.01,0),
            (536,1277,-26,25,27,0,0),(539,1277,-26,24,26,0,0)], n=10)


def _riding_skirt(cloth):
    # Cut on the straight grain at centre front; most surplus width is pleated
    # behind the hips. Front and back vents run all the way out of the hem.
    # The diagonal piecing at the high thigh hides the hip/thigh hand-off.
    def fall(s, a, y, tuck):
        drop = np.clip((891-y)/420,0,1)
        p = _girth(y,a)
        # Bias the lower warp towards its own knee. The free edges separate,
        # but the lateral breadth stays nearly constant rather than conical.
        p[0] += drop * (32*(1-sin(a)) + 5*sin(2*a))
        ease = np.clip((1024-y)/174,0,1)
        fold = 3*cos(3*a-.45) + 5*cos(7*a+.58*drop) + 2*cos(11*a-.4)
        n = _radial(a)
        p += n*(ease*(4+fold) + tuck)
        return _mirror(s,p), _mirror(s,n)

    for s,side in _SIDES:
        # Left laps right at the fly. The back laps the other way. These are
        # open sheets, not two closed trouser legs with red cylinders on top.
        front = -.24 if s == 1 else -.07
        back = pi+.07 if s == 1 else pi+.23
        # Cut each gore from belt to hem. A separate hips shell over the moving
        # thighs produced a hard horizontal ledge, especially mid-step.

        # A wine forepart, a madder side-back gore and a wine hindpart. Give
        # each gore a turned edge and a narrow actual seam allowance; the
        # separate thigh anchors let the rider step without a rigid skirt.
        cuts = [('Forefall','oxblood', (front,1.70), (front,1.37), 13),
                ('Godet','rose', (1.68,1.84), (1.35,2.48), 7),
                ('Hindfall','oxblood', (1.82,back), (2.46,back), 10)]
        for label,dye,root,foot,count in cuts:
            f,n = [],[]
            for t in (0.,.045,.12,.20,.27,.31,.35,.39,.45,.59,.79,1.):
                row,ns = [],[]
                a0,a1 = (1-t)*np.asarray(root) + t*np.asarray(foot)
                for a in np.linspace(a0,a1,count):
                    # The inner front corner is cut back more than the side
                    # or rear hem. Open to stride; don't expose a short hem.
                    hem = 462 + 24*cos(a) + 27*max(0.,cos(a))**5 + 6*cos(3*a+.35)
                    y = 1024*(1-t) + hem*t
                    vent=np.clip((.91-y*.001)/.42,0,1)
                    b = a + .29*vent*max(0.,cos(a))**3 - .14*vent*max(0.,-cos(a))**3
                    lap = s*4*cos(b)**5 + (2.8 if label=='Godet' else 0.)
                    p,v = fall(s,b,y,tuck=lap+2*(1-t))
                    row.append(p); ns.append(v)
                f.append(row); n.append(ns)
            cloth('thigh'+side+'_'+dye+'_'+label, np.swapaxes(f,0,1), np.swapaxes(n,0,1),
                  3.8, lining=(0,2,4,5,6,7,8,9,11))


def _girdle(piece, cloth, cord, strap):
    # Narrow plain strap follows the waist seam, dropping a little at the
    # pouch hip. Sweep its backed section around the waist, not a capped disc.
    def belt(a,dy=0.,proud=0.):
        y = 1018 + 3*sin(a) - 2*cos(a) + dy
        return _girth(y,a) + (8+proud)*_radial(a)
    girdle = []
    for a in np.linspace(-.10,_TAU+.10,29):
        # Skive the two ends past one another under the buckle hinge.
        lap = 2.4*np.clip((.14-a)/.12,0,1) - 2.4*np.clip((a-_TAU+.14)/.12,0,1)
        girdle.append([belt(a,dy,d+lap) for dy,d in
                       ((9,-2),(9,1),(7,2),(-7,2),(-9,1),(-9,-2))])
    piece('hips_leather_Girdle',girdle)
    x,y,z = belt(.065,proud=4)
    # Bowed D-frame, open between the two buried hinge ends. The tongue
    # remains visible through the frame instead of a gold-coloured rectangle.
    frame = [(-12,1),(-12,10),(-9,12),(3,12),(12,8),(15,2),(14,-5),
             (8,-11),(1,-12),(-9,-12),(-12,-10),(-12,-1)]
    cord('hips_brass_DBuckle', [(x+dx,y+dy,z+.8*cos(dx/14)) for dx,dy in frame],
         2.8,[0,0,1],6)
    cord('hips_brass_BucklePin',[(x-12,y,z),(x-6,y+1,z+3),(x+5,y+1,z+3),
                                 (x+14,y,z+1)],2.1,[0,0,1])
    # The end returns down through the girdle rather than forming a bow.
    strap('hips_leather_BeltEnd', (np.array([
        (x+23,y+5,z-3,6,2),(x+23,y-8,z-1,6,2),(x+20,y-22,z+4,5.7,2),
        (x+16,y-40,z+11,4.8,1.9),(x+15,y-45,z+12,2.6,1.6)])*.001).tolist())

    # A gusseted purse hangs forward of the right hip, clear of the elbow.
    # Construct in its own tangent plane; even the back and hangers follow
    # the increasing girth below the belt instead of sinking into the skirt.
    a = -.86
    normal = _radial(a)
    across = np.array([cos(a),0,-sin(a)])
    def pouch(u,y,d):
        return _girth(y,a) + normal*(12+d) + across*u
    for i,offset in enumerate((-21,21)):
        loop = [[pouch(offset+u,h,d) for u in (-5,5)] for h,d in
                ((1010,-8),(1025,-7),(1027,-1),(1020,3),(1000,6),(971,8))]
        normal_loop = _unit(np.cross(np.gradient(loop,axis=0), np.gradient(loop,axis=1)))
        cloth('hips_leather_PurseLoop'+str(i),loop,normal_loop,2.8)
    profile = ((-.78,0),(.78,0),(1,.20),(1,.66),(.86,.89),(.49,1),
               (-.46,1),(-.84,.89),(-1,.67),(-1,.20))
    piece('hips_leather_Purse', [[pouch(u*w,h,v*d) for u,v in profile]
          for h,w,d in ((977,30,20),(968,37,29),(941,43,42),(911,41,40),
                        (902,34,33),(898,24,24))])
    flap = []
    for h,w,d in ((969,31,-1),(979,33,3),(980,36,15),(974,38,27),
                  (963,39,35),(945,34,43),(937,21,45),(929,10,46)):
        flap.append([pouch(u*w,h-2*(1-u*u),d-5*u*u) for u in (-1,0,1)])
    lid_normal = _unit(np.cross(np.gradient(flap,axis=0),np.gradient(flap,axis=1)))
    cloth('hips_leather_PurseLid',flap,lid_normal,2.8)
    piece('hips_brass_PurseStud',[[pouch(4.2*r*cos(q),939+4.8*r*sin(q),d)
          for q in _angles(8)] for d,r in ((43,1),(46.5,1),(48,.65))])


def _turnshoes(piece):
    # An asymmetric almond last; turn the upper seam INSIDE a single thin
    # outsole. The heel cup and vamp are one piece right up into the shaft.
    # Ordered around the left foot from the heel, over the outer ball to toe.
    last = np.array([(0,-89),(21,-85),(32,-70),(34,-38),(33,-9),(40,30),
                     (49,63),(45,92),(35,116),(18,139),(-3,148),(-20,136),
                     (-36,114),(-44,86),(-44,51),(-36,18),(-30,-15),
                     (-31,-51),(-25,-77)], float)
    dx,z = last.T
    toe = np.clip(z/148,0,1)
    # The stations crowd the toe and heel more densely than the waist. Map
    # them to corresponding rays on the ankle, not to a shrinking toe box.
    a = np.arctan2(dx/42, (z+32)/np.where(z>=-32,180,57))
    for s,side in _SIDES:
        foot,shin = 'foot'+side+'_', 'shin'+side+'_'
        def on_last(y,scale):
            return _mirror(s, np.column_stack((77+scale*dx, y+6*toe**3,
                                               -32+scale*(z+32))))
        piece(foot+'sole_Turnsole',[on_last(2,.98),on_last(4,1.012),on_last(8,1)])
        vamp = [on_last(7,.993)]
        for t,h,dip in ((.04,21,4),(.19,48,13),(.43,77,18),(.73,99,13),(1.,122,0)):
            x = (1-t)*(77+dx) + t*(78+31*np.sin(a))
            depth = (1-t)*z + t*(-35+40*np.cos(a))
            vamp.append(_mirror(s,np.column_stack((x,h-dip*toe,depth))))
        piece(foot+'leather_TurnVamp',vamp)

        def shaft(h,cx,cz,rx,rz,pitch=0.):
            return _mirror(s,[(cx+rx*sin(q),h+pitch*(cos(q)+.45*sin(q)),cz+rz*cos(q))
                              for q in _angles(16)])
        # The front quarter climbs over the instep; at the heel its lower
        # edge is down at 75 mm. The vamp continues to 122 mm beneath it.
        # A single folded mouth, cut higher outside, rather than a platform,
        # separate heel block or gaiter strapped over another shoe.
        piece(shin+'leather_Quarter', [shaft(*r) for r in (
            (87,77,-31,36,49,11),(102,77,-33,35,47,5),(124,78,-35,33,44,0),
            (155,79,-38,34,44,0),(205,81,-41,39,48,1),(256,82,-43,44,50,3),
            (290,83,-44,49,54,6),(300,83,-44,50,55,7),
            (299,83,-44,46,51,7),(246,82,-43,38,43,2))],
              lambda i,j,t,u: .80 if i>=8 else .94+.035*sin(_TAU*u))

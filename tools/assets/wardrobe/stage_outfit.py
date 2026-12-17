"""Mara's outer clothes only. Pattern dimensions below are in bind millimetres:
+x = character left, +y up, +z forward. The bake helpers receive metres.

Only torso details beginning with 'seat' belong to the close-fitted bolero.
Apply the same local fit displacement to its cloth, facings and hardware;
projecting each to the same surface would erase their relief.
"""
from math import cos, pi, sin

import numpy as np


_TAU = 2*pi


def bake(loft, oval, blade, strap, panel):
    def piece(name, rows, shade=None):
        loft(name, np.asarray(rows, float)*.001, shade)

    def angles(n):
        return np.arange(n)*(_TAU/n)

    def unit(v):
        return v / np.linalg.norm(v, axis=-1, keepdims=True)

    def mirror(s, points):
        return np.asarray(points)*[s, 1, 1]

    def strip(name, face, normals, depth=2.5, lining=None):
        # The lining returns around the cut edge. Don't cap a jacket or skirt
        # with a disc across its opening; loft the thin cloth section instead.
        inside = face - depth*normals
        if lining is not None:
            inside = inside[:, lining]
        piece(name, np.concatenate([face, inside[:, ::-1]], axis=1),
              lambda i,j,t,u: .98 if j < face.shape[1] else .82)

    def stud(name, center, normal, w, h):
        # Clipped cabochon with a bevel, facing the actual garment surface.
        normal = unit(np.array(normal, float))
        across = unit(np.cross([0, 1, 0], normal))
        up = np.cross(normal, across)
        piece(name, [[center + r*(across*w*cos(a) + up*h*sin(a)) + normal*d
                      for a in angles(6)] for d,r in [(-1,1),(3,.80)]])

    def cord(name, points, radius, aim, n=5):
        # Section normal to its path (also works on sloping shoulder/sole lines).
        p = np.asarray(points, float)
        side = unit(np.cross(np.gradient(p, axis=0), aim))
        front = unit(np.cross(side, np.gradient(p, axis=0)))
        piece(name, [[c + radius*(v*cos(a)+w*sin(a)) for a in angles(n)]
                     for c,v,w in zip(p,side,front)])

    def plaque(name, rows):
        # Supplied beveled strap is ideal for short, camera-facing tabs.
        strap(name, (np.asarray(rows, float)*.001).tolist())

    _bolero(piece, strip, stud, cord, mirror, unit)
    _sleeves(piece, stud, angles, mirror)
    _ruffles(piece, plaque, stud, angles)
    _suspenders(piece, stud, angles, mirror)
    _platforms(piece, stud, cord, angles, mirror)


# A single pattern travels from one front skirt-point, over the shoulder and
# down the back. The last column is the side seam below the armscye and its
# cut edge above. Deltoids are NOT wrapped in a rigid torso-bound cylinder.
# (height, x,z pairs from cutaway/centre back towards the armhole.)
_FRONT = [
    (1117, [(53,88),(63,81),(72,71),(80,61),(84,48),(85,36),(86,23)]),
    (1140, [(37,101),(57,98),(73,88),(85,72),(88,53),(91,35),(93,17)]),
    (1165, [(27,105),(50,107),(72,100),(87,84),(93,63),(97,42),(103,22)]),
    (1190, [(23,101),(48,107),(71,100),(87,82),(93,58),(100,37),(111,16)]),
    (1208, [(22,94),(45,100),(67,95),(82,79),(92,59),(99,39),(107,19)]),
    (1224, [(19,86),(32,89),(46,90),(59,87),(72,76),(86,53),(99,22)]),
    (1248, [(22,71),(34,72),(46,72),(58,66),(70,55),(82,36),(94,14)]),
    (1276, [(28,53),(39,51),(50,45),(62,38),(73,28),(84,20),(95,14)]),
    (1297, [(36,32),(46,27),(57,22),(67,13),(77,7),(88,1),(98,-3)]),
]
_BACK = [
    (1297, [(1,-77),(16,-78),(33,-79),(49,-78),(65,-72),(82,-65),(98,-55)]),
    (1276, [(1,-79),(16,-80),(32,-81),(48,-81),(63,-78),(79,-77),(95,-73)]),
    (1248, [(1,-79),(16,-80),(31,-80),(47,-80),(63,-80),(78,-78),(94,-75)]),
    (1224, [(1,-77),(16,-78),(33,-78),(50,-78),(66,-75),(82,-72),(99,-65)]),
    (1208, [(1,-75),(24,-76),(51,-75),(81,-66),(103,-43),(107,-11),(107,18)]),
    (1190, [(1,-72),(23,-73),(49,-71),(74,-60),(95,-41),(107,-14),(111,15)]),
    (1165, [(1,-66),(23,-67),(47,-62),(71,-51),(89,-31),(101,-6),(103,21)]),
    (1140, [(1,-59),(20,-58),(42,-55),(62,-45),(79,-29),(91,-7),(93,16)]),
    (1117, [(1,-50),(19,-50),(39,-46),(59,-37),(74,-21),(83,0),(86,22)]),
]


def _bolero(piece, strip, stud, cord, mirror, unit):
    def row(y, xz):
        return [[x,y,z] for x,z in xz]
    # Bias-cut shoulder over the sloping trapezius; the inner neck sits higher
    # than the outside edge and the rear neckline sweeps down to centre back.
    crown = [
        [(39,1329,1),(49,1322,-1),(59,1315,-3),(68,1309,-6),
         (78,1304,-9),(89,1303,-12),(99,1303,-15)],
        [(39,1344,-34),(49,1340,-35),(60,1332,-35),(70,1326,-35),
         (80,1317,-35),(90,1310,-34),(100,1308,-32)],
        [(29,1335,-66),(41,1332,-64),(54,1326,-62),(65,1319,-59),
         (77,1310,-56),(88,1305,-54),(99,1303,-49)],
        [(1,1325,-74),(19,1325,-74),(38,1324,-73),(56,1317,-72),
         (72,1309,-67),(85,1303,-61),(99,1300,-53)],
    ]
    shell = np.array([row(*r) for r in _FRONT] + crown + [row(*r) for r in _BACK],float)
    # A swallow-point at either opening; the back finishes higher at centre.
    shell[0,:,1] += [-8,-7,-4,0,2,4,5]
    shell[-1,:,1] += [12,10,8,6,5,5,5]
    norm = unit(np.cross(np.gradient(shell,axis=1), np.gradient(shell,axis=0)))
    for s,side in [(1,'L'),(-1,'R')]:
        f, n = mirror(s,shell), mirror(s,norm)
        strip('torso_oxblood_seatBolero'+side, f, n, 3.2, lining=(0,2,3,4,6))
        # Rose silk reverse, pressed flat except for the roll. Its notch is
        # cut into the outer edge; no second torso-sized jacket underneath.
        widths = [.12,.46,.67,.71,.75,1.58,.68,1.80,1.76,1.48,1.03,.82,.44]
        facing, ns = [], []
        for i,w in enumerate(widths):
            j = int(w); d = w-j
            end = (1-d)*f[i,j]+d*f[i,j+1]
            ne = unit((1-d)*n[i,j]+d*n[i,j+1])
            a, b = f[i,0]+1.3*n[i,0], end+1.5*ne
            facing.append([a, .54*a+.46*b+2.8*n[i,0], b])
            ns.append([n[i,0], n[i,0], ne])
        strip('torso_rose_seatRevers'+side, np.array(facing), np.array(ns), 2)
        cord('torso_ivory_seatCord'+side, [r[0] for r in facing[:10]], 2.2, [s,0,0])
        # Brass doublet buttons below the break line, not a row at the neck.
        for k,i in enumerate([1,2,3]):
            c = f[i,1]*.72+f[i,2]*.28
            stud('torso_brass_seatButton'+side+str(k), c+n[i,1]*1.5, n[i,1], 4.8,5.2)
        # Back yoke chevrons catch the light below the ponytail.
        back = f[len(_FRONT)+len(crown):]
        path = [back[3,0],back[3,2],.5*(back[2,4]+back[3,4]),back[2,5],back[1,6]]
        cord('torso_rose_seatYoke'+side, np.array(path)-[0,0,1.3], 2.6, [0,1,0])


def _sleeves(piece, stud, angles, mirror):
    # Elbow pivot is x=328. Insert the narrow cap of the lantern *inside* the
    # upper sleeve end. It can swivel without stretching the big forearm puff.
    for s,side in [(1,'L'),(-1,'R')]:
        upper, lower = 'upperarm'+side+'_', 'forearm'+side+'_'

        def sleeve(name, rows, n, flutes=0):
            def ring(x,y,z,h,d,gather,phase):
                return mirror(s, [(x,y+h*cos(a)*(1+gather*cos(flutes*a+phase)),
                                   z+d*sin(a)*(1+gather*cos(flutes*a+phase))) for a in angles(n)])
            piece(name,[ring(*r) for r in rows],lambda i,j,t,u:.94+.045*cos(flutes*_TAU*u+.6*t))

        sleeve(upper+'plum_Glovelet',[(167,1269,-26,39,36,0,0),
               (221,1274,-25,33,34,0,0),(282,1275,-24,30,31,0,0),
               (321,1274,-25,29,29,0,0),(337,1274,-26,32,31,0,0)],10)
        sleeve(upper+'oxblood_Armlet',[(162,1269,-26,41,38,0,0),(179,1270,-26,42,38,0,0),
               (186,1270,-26,39,36,0,0)],10)
        sleeve(upper+'brass_ArmletLip',[(163,1269,-26,40,37,0,0),(167,1269,-26,43,39,0,0)],10)
        # Swept flutes grow from the elbow dart, roll out over the wrist,
        # then gather into the dark gauntlet. More cloth hangs under the arm.
        sleeve(lower+'ivory_Lantern',[(316,1274,-25,27,27,0,.1),(332,1274,-25,31,31,.02,.2),
               (400,1272,-25,42,41,.09,.7),
               (453,1269,-25,53,48,.10,1.1),(482,1268,-25,55,51,.12,1.3),
               (496,1271,-26,48,45,.13,1.4),(507,1276,-26,28,28,.08,1.4)],15,5)
        sleeve(lower+'ink_Cuff',[(498,1275,-26,34,34,0,0),(504,1275,-26,35,34,0,0),
               (510,1277,-26,29,29,0,0),(540,1276,-26,24,27,0,0)],10)
        sleeve(lower+'rose_CuffBinding',[(531,1277,-26,26,28,0,0),(536,1277,-26,27,28,0,0)],10)
        stud(lower+'brass_Cufflink', np.array([s*519,1278,3]), [0,.12,1],5.5,6.5)


def _ruffles(piece, plaque, stud, angles):
    # Low bias waistband cut to the broadened hips (not the nipped waist).
    # A broad back depth bridges the glute cleft without denting the cloth.
    def waist(a, y, rx, front, back, cz):
        return [rx*sin(a), y+7*sin(a)-3*cos(a), cz+(front if cos(a)>0 else back)*cos(a)]
    piece('hips_ink_Basque', [[waist(a,*r) for a in angles(20)] for r in [
        (953,134,78,103,33),(950,138,79,105,33),(929,145,86,111,27),(919,149,89,116,24)]])
    piece('hips_rose_BasqueLip', [[waist(a,*r) for a in angles(20)] for r in [
        (951,136,80,105,33),(946,140,82,108,32)]])

    def fabric(a, upper, t, lap=0):
        # Hem swings up on the left front and drops behind the right hip.
        # The two tiers counter-rotate their folds: troughs never form a
        # single continuous channel from the belt down to the petticoat.
        drift = sin(a+.56)
        wave = cos((9 if upper else 11)*a + (1 if upper else -1)*1.1*t + .52*sin(2*a))
        ripple = .5+.5*wave
        if upper:
            y = (934+6*sin(a))*(1-t)+(868+28*drift+6*cos(a)+5*wave)*t
            rx = (142*(1-t)+191*t)+t*(11*wave+4*sin(pi*t))
            rz = (91*(1-t)+136*t)+t*12*wave
        else:
            y = (919+5*sin(a))*(1-t)+(840+22*drift+7*cos(a)+6*wave)*t
            rx = (148*(1-t)+195*t)+t*(10*wave+2*sin(pi*t))
            rz = (95*(1-t)+135*t)+t*12*wave
        cz = 25*(1-t)+3*t
        rz += (9 if cos(a)<0 else 0)*(1-t)
        return np.array([(rx+lap)*sin(a), y, cz+(rz+lap)*cos(a)]), ripple

    def gore(upper, k, count, n, material):
        # Loft ALONG each bias-cut gore. Caps close only its radial seam, so
        # even the underside has an open centre. Feather one edge over the next.
        tag = ('Fly' if upper else 'Petticoat')+str(k)
        start = (-.84 if upper else -.34)+_TAU*k/count
        cloth, selvage, shadows = [], [], []
        for j in range(n+1):
            a = start+(_TAU/count+.042)*j/n
            lap = 2.8*(1-j/n)**6-2.8*(j/n)**6
            outward = np.array([sin(a),0,cos(a)])
            p0,_ = fabric(a,upper,0,lap)
            pm,_ = fabric(a,upper,.52,lap)
            p1,r = fabric(a,upper,1,lap)
            # Doubled turnback at the hem; a thinner lining runs to the seam.
            cloth.append([p0,pm,p1,p1-4*outward+[0,1,0],p0-6*outward])
            shadows.append(.92+.08*r)
            if not upper:
                pt = p1*.85+pm*.15
                selvage.append([pt+outward,p1+1.4*outward,p1-1.2*outward])
        piece('hips_'+material+'_'+tag,cloth,lambda i,j,t,u: shadows[i] if j<3 else .80)
        if selvage:
            piece('hips_rose_Selvage'+str(k),selvage)

    for k in range(3):
        gore(False,k,3,15,'plum')
    for k in range(3):
        gore(True,k,3,13,'oxblood' if k==0 else 'ink')

    # The raised left-hand fly is gathered into a rosette instead of adding
    # a third skirt. Two unequal ribbon ends point down the bias of the gore.
    plaque('hips_rose_RibbonFall', [(103,946,84,7,2),
                                    (114,914,98,12,3),(126,897,105,6,2)])
    plaque('hips_plum_RibbonFold', [(98,947,88,6,2),
                                    (84,921,108,14,3),(78,908,117,8,2)])
    for k,(x,y,z,w) in enumerate([(87,937,98,12),(110,949,84,13)]):
        plaque('hips_rose_Rosette'+str(k),[(x+4,y+8,z-1,w*.6,2),(x,y+3,z,w,4),
                                           (x-2,y-8,z+3,w*.70,2)])
    stud('hips_brass_RosetteHeart',np.array([100,943,93]),[.50,.04,.86],7.5,8)


def _suspenders(piece, stud, angles, mirror):
    # Stocking edge .720, shorts edge .790. Put the upper tab UNDER the
    # short hem and the lower jaw OVER the stocking binding. Each whole
    # assembly moves with its own thigh; never bridge the hip pivot here.
    for s,side in [(1,'L'),(-1,'R')]:
        pre = 'thigh'+side+'_'
        def band(y,rx,rz):
            return mirror(s,[(79+rx*sin(a), y+2.5*sin(a), -2+rz*cos(a)) for a in angles(18)])
        piece(pre+'ink_StockingGarter',[band(711,73.5,69),band(714,74,70),band(726,75,71)])
        for back in (False,True):
            sign = -1 if back else 1
            rows = []
            for y,a,cz,rx,rz,w in [(803,.54,3,79,77,5),(781,.51,2,78,75,5),
                    (749,.43,0,76,73,5),(729,.37,-1,75,72,5),(716,.35,-2,75,72,6.5)]:
                # Flat tape follows the oblique surface, not a plane at max z.
                c = np.array([79+rx*sin(a), y, cz+sign*rz*cos(a)])
                u = np.array([cos(a),0,-sign*sin(a)])
                v = np.array([sin(a),0,sign*cos(a)])
                rows.append(mirror(s,[c+w*u+v,c-w*u+v,c-w*u-1.8*v,c+w*u-1.8*v]))
            piece(pre+'leather_'+('BackStay' if back else 'FrontStay'),rows)
            if not back:
                stud(pre+'brass_Clip',mirror(s,c)+mirror(s,3*v),mirror(s,v),7,8)
        # Floating bar above the stocking clip reads even in shadow.
        stud(pre+'rose_Slide',mirror(s,[112,754,67]),mirror(s,[.44,.02,.9]),7,3.7)


def _platforms(piece, stud, cord, angles, mirror):
    # Shoe last, right-to-left asymmetric across the ball and cut back at the
    # waist. From the heel around the OUTSIDE to the big toe (mm offsets).
    last = [(0,-88),(22,-84),(31,-68),(31,-10),(40,26),(48,59),
            (46,86),(37,112),(21,132),(-3,138),(-23,131),(-37,112),
            (-42,53),(-36,28),(-29,0),(-30,-46),(-25,-76)]
    for s,side in [(1,'L'),(-1,'R')]:
        foot, shin = 'foot'+side+'_', 'shin'+side+'_'
        def shoe(y, scale, toe, heel, lift=0):
            return mirror(s,[(77+dx*scale, y+lift*max(0,(z-89)/49)**2,
                              z*(toe if z>=0 else heel)) for dx,z in last])
        # Beveled platform with a shallow arch cut in the midfoot, a welt and
        # toe spring. Encloses the actual foot, NOT the donor's shoe mesh.
        bottom = shoe(1,.96,.98,.98,5)
        for p,(_,z) in zip(bottom,last):
            p[1] += 8*max(0,1-abs(z+6)/34)
        piece(foot+'sole_Platform',[bottom,shoe(30,1.03,1,1,5),shoe(38,1.02,1,1,4)])
        piece(foot+'oxblood_Welt',[shoe(34,1.04,1.008,1.008,4),shoe(40,1.04,1.008,1.008,4)])
        # Roll the last UP and BACK to the ankle. The vamp loses height
        # towards the toes; at its top it tucks inside the separate shaft.
        instep = shoe(67,.88,.91,.95)
        for p,(_,z) in zip(instep,last):
            p[1] -= 14*max(0,z/138)
        neck = mirror(s,[(78+dx*.60,115,-35+(z+17)*(37/(155 if z>=-17 else 71))) for dx,z in last])
        piece(foot+'leather_Upper',[shoe(39,1,.996,.995,4),shoe(47,.98,.976,.98,5),instep,neck])
        def shaft(y,cx,cz,rx,rz,slope=0):
            return mirror(s,[(cx+rx*sin(a),y+slope*(cos(a)+.65*sin(a)),cz+rz*cos(a)) for a in angles(12)])
        piece(shin+'leather_Shaft',[shaft(*r) for r in [
            (87,76,-30,34,47),(100,77,-33,33,44),(119,78,-35,30,42),
            (193,81,-40,34,44),(244,82,-43,37,44,6)]])
        piece(shin+'oxblood_Spat',[shaft(*r) for r in [
            (223,82,-42,36,43,6),(226,82,-42,40,48,7),
            (247,82,-43,41,50,9),(250,82,-43,39,47,9)]])
        piece(shin+'ink_AnkleStrap',[shaft(130,79,-36,32,44,-3),shaft(144,80,-37,33,44,-3)])
        # Lacquered shield tongue, crossed ivory boot braid and brass keeper.
        rows = []
        for y,x,z,w in [(127,79,8,13),(149,80,7,15),
                         (220,82,4,17),(240,82,9,13),(252,82,9,5)]:
            rows.append(mirror(s,[(x-w,y,z-2),(x,y,z+3),(x+w,y,z-2),
                                  (x+w,y,z-5),(x,y,z),(x-w,y,z-5)]))
        piece(shin+'plum_Tongue',rows)
        for k in range(2):
            pts = [(81+(1 if (i+k)%2 else -1)*13,150+i*22,8+(i%2)*1.5+k*3) for i in range(5)]
            cord(shin+'ivory_Braid'+str(k),mirror(s,pts),3.0,[0,0,1],n=4)
        # Bent-wire keeper. Leave the split at the top for the strap return;
        # the tongue stays visible through the frame instead of a solid plaque.
        frame = [(2,8),(8,8),(11,5),(11,-5),(8,-8),(-8,-8),(-11,-5),
                 (-11,5),(-8,8),(-2,8)]
        cord(shin+'brass_Keeper',mirror(s,[(80+x,138+y,12) for x,y in frame]),
             2.7,[0,0,1],n=4)
        stud(shin+'brass_CuffSeal',mirror(s,[83,240,13]),[0,0,1],6.4,6.4)

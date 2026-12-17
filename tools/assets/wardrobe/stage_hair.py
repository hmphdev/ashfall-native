"""Mara's head pieces for the private wardrobe bake. Coordinates are bind metres,
+y up, +z towards the face. Call bake(loft, oval, blade) instead of mara_hair().
Only loft is needed: each cross section is closed, ordered, and has real thickness.
No bpy import, rig transform, file I/O, wardrobe or scarf in this module.
"""
from math import acos, cos, pi, sin

import numpy as np


# A broad face, small bevels and a much flatter return. U=0..1/2 crosses
# the exposed face, the second half comes back underneath. Not an ellipse.
_FACE = np.array([(-1, 0), (-.93, .46), (-.48, .94), (.30, 1), (.94, .42),
                  (1, 0), (.94, -.36), (.30, -.54), (-.48, -.55), (-.93, -.35)])
_SMALL = np.array([(-1, 0), (-.89, .63), (.13, 1), (.93, .49),
                   (1, 0), (.91, -.39), (.13, -.55), (-.90, -.37)])
_C = np.array([0., 1.482, -.026])
_R = np.array([.110, .131, .121])


def _scalp(a, b, lift=0.):
    # Move the whorl, not the face: the shift dies out above the temples.
    direction = np.array([sin(b)*sin(a), cos(b), sin(b)*cos(a)])
    return _C + direction*(_R+lift) + [.026*max(0., cos(b))**3, 0., 0.]


def _spline(points, t):
    """Interpolating cubic. Use explicit stations for the bends and final tips."""
    p = np.asarray(points)
    f = t*(len(p)-1); i = min(int(f), len(p)-2); f -= i
    a, b = p[i:i+2]
    da = (b-p[max(i-1, 0)])*.5 if i else b-a
    db = (p[i+2]-a)*.5 if i+2<len(p) else b-a
    return (1-f)**2*((1+2*f)*a + f*da) + f*f*((3-2*f)*b + (f-1)*db)


def _width(t, knot=.69):
    return np.interp(t, [0, .17, .42, knot, .83, .94, 1],
                     [.43, .80, 1, .96, .74, .36, .016])


def _free(loft, name, controls, width, depth, facing, rows, small=False, knot=.69,
          arch=False):
    """Swept flattened lock. 'facing' is a surface normal, not a width axis.
    The outward row is kept perpendicular to the tangent even on the pony's arch.
    """
    shape = _SMALL if small else _FACE
    points = np.asarray(controls); rings = []
    for t in np.linspace(0., 1., rows):
        center = _spline(points,t)
        tangent = _spline(points,min(1., t+.001)) - _spline(points,max(0., t-.001))
        tangent /= np.linalg.norm(tangent)
        across = np.cross(tangent, facing(t)); across /= np.linalg.norm(across)
        out = np.cross(across, tangent)
        w = _width(t, knot)
        if arch:
            # Keep the inside bend narrower than its radius. The fan opens
            # below the high turn, not while it is still leaving the ferrule.
            w *= np.interp(t, [0,.13,.23,.36,1], [.64,.45,.66,1,1])
        rings.append(center + shape[:, :1]*(w*width)*across
                     + shape[:, 1:]*(depth*w)*out)
    loft('head_hair_'+name, rings, lambda i,j,t,u: .925+.06*sin(pi*t)**.65)


def _crown(loft):
    # Seam is at the nape. The cap is recessed only at the hairline; the rest
    # is a continuous mass under the petals, never a flat horizontal bob edge.
    rings = []
    for t, lift in [(0,0),(.16,0),(.33,0),(.49,0),(.62,.0008),(.74,.0008),
                    (.85,.0005),(.94,0),(1,-.0004),(1,-.005)]:
        ring = []
        for a in pi - np.arange(40)*(2*pi/40):
            hem = 2.08-.63*cos(a)-.13*sin(2*a)-.04*cos(3*a)
            ring.append(_scalp(a, .022+t*(hem-.022), lift))
        rings.append(ring)
    # Turn inside the head before closing. A big nonplanar n-gon here would
    # cut straight across the exposed temples on some triangulations.
    rings.append(_C + .06*(np.asarray(rings[-1])-_C))
    loft('head_hair_crown', rings, lambda i,j,t,u: .96 if i<9 else .89)


def _fringe(loft):
    # (tip azimuth, tip height, angular half-width, taper onset, tip drift).
    # Eight oblique petals make the main cut. They lie ON the sphere across
    # their whole width, so neighbours share the crown's normal field instead
    # of each catching light as an independent cylinder.
    cut = [(-1.34,1.428,.34,.64,-.08),(-.96,1.451,.39,.72,-.13),
           (-.45,1.458,.38,.68,-.12),(-.22,1.468,.34,.75,-.18),
           (.09,1.474,.29,.62,-.08),(.52,1.480,.36,.69,.11),
           (.96,1.464,.41,.64,.14),(1.39,1.432,.32,.72,.10)]
    # Short underlaps: their roots are hidden and only a few asymmetric split
    # ends break the edge. Do not repeat eighteen grooves from part to brow.
    splits = [(-1.18,1.448,.23),(-.81,1.466,.26),(-.63,1.464,.19),
              (-.38,1.465,.24),(-.13,1.471,.22),(.01,1.477,.18),
              (.31,1.480,.23),(.62,1.484,.21),(.79,1.472,.25),(1.18,1.458,.27)]
    for k,(end,tip,width,knot,hook) in enumerate(cut + [(a,y,w,.65,0.) for a,y,w in splits]):
        primary = k<len(cut)
        lift = (.0035,.0075,.0053,.009,.0065,.0055,.008,.0045)[k] if primary else .0018
        b1 = acos((tip-_C[1])/(_R[1]+lift))
        # The heavier bank sweeps LEFT from the right-of-centre split; the
        # short bank sweeps right. Carry the drift into the cut, not the roots.
        sweep = (.34-end)*.62
        rings = []; shape = _FACE if primary else _SMALL
        for t in np.linspace(0., 1., 13 if primary else 7):
            s = t if primary else .44+.56*t
            b = .14 + (b1-.14)*s
            a = end + sweep*(1-s**1.25) + hook*(s**3-s)
            taper = np.interp(t,[0,.20,.48,knot,.87,.95,1],
                              [.53,.82,1,1,.73,.36,.015] if primary else [.25,.65,1,.98,.77,.4,.02])
            ring = []
            for x,h in shape:
                # Bias the diagonal cut independently of taper. Inner and outer
                # edges of a petal don't reach their widest point on one line.
                bx = b + .090*x*taper*s**1.4*(1 if end<.27 else -1)
                ax = a - x*width*taper + hook*.55*t**4
                surface = lift*(.54+.46*sin(s*pi*.80)) + .0013*x*taper
                surface -= (lift+.002)*max(0.,1.-s/.19)**2  # roots bed into the whorl
                ring.append(_scalp(ax,bx,surface+.0024*h*taper))
            rings.append(ring)
        loft('head_hair_bang%02d'%k, rings,
             lambda i,j,t,u: .954+.035*sin(t*pi) if primary else .908+.043*sin(t*pi))


def _nape(loft):
    # A single low-backed crescent, not a fan of disconnected blades. The
    # curved shoulders of the sheet emerge below the ears, then retreat behind
    # both shoulder caps. Its turned underside reads as one warm shadow.
    stations = [(1.522,.090,-.038,.081,0), (1.490,.105,-.036,.101,0),
                (1.455,.113,-.035,.108,0), (1.410,.118,-.038,.104,0),
                (1.365,.132,-.054,.092,0), (1.317,.151,-.078,.077,0),
                (1.278,.157,-.100,.063,.12),(1.249,.155,-.120,.049,.44),
                (1.211,.144,-.131,.041,1)]
    rings = []
    for i,(y,rx,z,rz,cut) in enumerate(stations):
        outer=[]; inner=[]
        for a in np.linspace(-1.46,1.46,17):
            # Three broad unequal points; outer slips extend beyond this hem.
            tip = np.interp(a,[-1.46,-1.08,-.72,-.41,-.05,.27,.62,1.08,1.46],
                            [.018,-.020,.021,-.031,.017,.028,-.018,.025,.041])
            lean = (1-i/(len(stations)-1))*.002 - .010*cut
            point = np.array([rx*sin(a)+lean, y+cut*tip, z-rz*cos(a)])
            radial = np.array([sin(a),0.,-cos(a)])
            outer.append(point)
            inner.append(point-radial*(.0011+.0075*(1-cut)))
        # As rows go down, increasing x winds outward on the rear (-Z) side.
        rings.append(outer+inner[::-1])
    loft('head_hair_gather00', rings, lambda i,j,t,u: .95 if j<17 else .88)

    # The two flanks skirt the shoulders; only four folds over the whole back.
    # Vary their lengths, angle and depth, with no center part down the nape.
    slips = [(-1,.103,.124,.149,.164,.156,1.146,-.040,-.111),
             (-1,.061,.076,.096,.109,.124,1.122,-.127,-.172),
             ( 1,.030,.038,.054,.063,.081,1.169,-.141,-.177),
             ( 1,.095,.112,.132,.144,.152,1.204,-.066,-.132)]
    for j,(side,x0,x1,x2,x3,x4,y4,z0,z4) in enumerate(slips):
        ctrl=[(side*x0,1.499,z0), (side*x1,1.416,z0-.010),
              (side*x2,1.330,(z0+z4)*.5-.009), (side*x3,1.258,z4), (side*x4,y4,z4+.008)]
        _free(loft,'gather%02d'%(j+1),ctrl,(.025,.041,.046,.028)[j],.0029,
              lambda t: [side*(.72 if j in (0,3) else .38),0,-1],11,True)


def _temples(loft):
    # Cheek pieces flank the lashes. The outer backs are largely tucked, and
    # the long inner pieces swing away from the face instead of framing a bob.
    for side in (-1,1):
        for j,(x,z,w,h) in enumerate([(.110,.061,.022,1.298),(.121,.038,.028,1.261),
                                      (.115,.011,.021,1.335)]):
            end = h+(.017 if side==1 else -.005)
            bend = 1.446+.47*(end-1.446)
            p=[(side*(x-.053),1.575,z-.030),(side*(x-.012),1.514,z+.004),
               (side*x,1.446,z+.004),(side*(x+.013),bend,z-.004),
               (side*(x+.013-.002*j), (bend+end)*.5, z-.006),
               (side*(x+.008-.004*j),end,z-.005)]
            _free(loft,'temple%02d'%((side+1)//2*3+j),p,w,.0029,
                  lambda t:[side*(.74+.22*t),0,1],12,True,knot=.64)


def _pony(loft):
    def neck(name, sections):
        rings=[]
        for x,y,z,ry,rz in sections:
            # Looking along the lateral axis, rings run from up towards +z.
            rings.append([(x,y+ry*cos(q),z+rz*sin(q)) for q in np.arange(14)*(2*pi/14)])
        loft(name,rings)
    neck('head_hair_gather05',[(.065,1.552,-.077,.029,.036),(.084,1.562,-.077,.028,.030),
                               (.103,1.566,-.075,.022,.025),(.128,1.568,-.072,.016,.020)])
    neck('head_brass_keeper',[(.103,1.566,-.075,.022,.026),(.105,1.566,-.075,.024,.028),
                              (.118,1.568,-.073,.022,.026),(.121,1.568,-.073,.019,.023)])
    # One high lateral bunch, broken into a front wing, side and rear returns.
    # Their positions describe the volume; the individual pieces remain THIN.
    # Roots have a short overlap inside the keeper. Ends flick sideways, not up.
    falls = [ # lateral spread, depth offset, end x/y, half-width, presentation
        (-.006,-.022,.191,1.173,.031,-.64), (.011,-.010,.239,1.191,.039,.91),
        (-.012,.004,.187,1.142,.035,-.72), (.001,.018,.217,1.160,.041,.11),
        (.013,.010,.255,1.208,.027,.80)]
    for j,(s,z,xe,ye,w,turn) in enumerate(falls):
        ctrl=[(.118,1.568,-.072+z*.43),(.153+s*.33,1.586+s*.18,-.070+z*.82),
              (.185+s*.68,1.557+s*.5,-.069+z),(.198+s,1.462,-.066+z),
              (.190+s,1.359,-.074+z),(.194+s*1.35,1.272,-.082+z),
              (.65*xe+.35*(.194+s),ye+.038,-.074+z),(xe,ye,-.061+z)]
        _free(loft,'pony%02d'%j,ctrl,w,.0037,lambda t:[turn*(.6+.4*t),0,1],18,knot=.72,arch=True)


def bake(loft, oval, blade):
    """Emit head_hair_{crown,bangNN,templeNN,gatherNN,ponyNN,wisp_crown}
    and head_brass_keeper into the supplied wardrobe loft sink. gather00 is
    the nape backing, gather01..04 its long folds, gather05 the pony tie neck.
    """
    _crown(loft)
    _nape(loft)
    _fringe(loft)
    _temples(loft)
    _pony(loft)
    _free(loft, 'wisp_crown',[(.018,1.607,-.027),(.027,1.629,-.031),
          (.015,1.641,-.029),(-.014,1.633,-.022),(-.037,1.630,-.017),
          (-.048,1.636,-.014)],.0068,.0016,lambda t:[0,0,1],14,True)

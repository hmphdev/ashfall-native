"""Private CI only. Blender 4.0: blender -b -noaudio --factory-startup --python-exit-code 1 -P bake.py

Profiles are drawn in VRM bind metres (+y up, +z front); Blender receives (+x,+z,+y).
Every piece is a closed loft. Shared ring vertices carry smooth normals; only UV seams
split at export. The first texture coordinate crosses the locks, the second follows them.
"""
import os
from pathlib import Path
from math import sin, cos, pi, exp

if os.environ.get('GITHUB_ACTIONS') != 'true' or os.environ.get('GITHUB_REPOSITORY_OWNER') != 'hmphdev' or os.environ.get('REPO_PRIVATE') != 'true':
    raise RuntimeError('Bake only in private hmphdev GitHub Actions')
import bpy
import bmesh
import numpy as np

TAU = 2*pi
pack = {}


def loft(name, rings, ao=None, flow=1):
    """Skin closed cross-sections, finish the ends, then let Blender triangulate."""
    rows = np.asarray(rings)
    m, n, _ = rows.shape
    faces = [(i*n+j, i*n+(j+1)%n, (i+1)*n+(j+1)%n, (i+1)*n+j)
             for i in range(m-1) for j in range(n)]
    faces += [tuple(reversed(range(n))), tuple(range((m-1)*n,m*n))]
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(rows.reshape(-1,3)[:,[0,2,1]].tolist(), [], faces)
    bm = bmesh.new(); bm.from_mesh(mesh)
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces)); bm.to_mesh(mesh); bm.free()
    mesh.update(); mesh.calc_loop_triangles()
    V, I, keys = [], [], {}
    for tri in mesh.loop_triangles:
        ids = list(tri.vertices)
        seam = min(v%n for v in ids)==0 and max(v%n for v in ids)==n-1
        for v in (ids[0],ids[2],ids[1]):
            i,j = divmod(v,n)
            u = (n if seam and j==0 else j)/n
            key = (v,u)
            if key not in keys:
                t = i/(m-1)
                normal = mesh.vertices[v].normal
                shade = ao(i,j,t,u) if ao else .97
                keys[key] = len(V)
                V.append([*rows[i,j],normal.x,normal.z,normal.y,u*flow,t,shade])
            I.append(keys[key])
    pack[name+'_v'] = np.array(V,dtype='<f4')
    pack[name+'_i'] = np.array(I,dtype='<u2')
    bpy.data.meshes.remove(mesh)


def oval(x,y,z,rx,rz,n=32,dy=lambda a:0,dr=lambda a:1):
    return [(x+sin(a)*rx*dr(a),y+dy(a),z+cos(a)*rz*dr(a)) for a in np.arange(n)*TAU/n]


def blade(name, stations, n=8, flow=1):
    """Flattened swept diamond with a rounded spine. Width axis follows the scalp."""
    rings=[]
    for x,y,z,w,d,a in stations:
        rings.append([(x+w*cos(q)*cos(a)+d*sin(q)*sin(a), y,
                       z-w*cos(q)*sin(a)+d*sin(q)*cos(a)) for q in np.arange(n)*TAU/n])
    loft(name,rings,lambda i,j,t,u:.76+.22*sin(pi*t)**.55+.03*sin(TAU*u),flow)


def mara_hair():
    """Close swept scalp, a brow-length feather cut, and a high lateral waterfall.
    Each closed lock uses U around its section, V continuously root to tip.
    Modelled in Twist bind metres: top of the upper lash is y=1.465."""
    def scalp(a,b,relief=0):
        return np.array([(.109+relief)*sin(b)*sin(a),1.482+(.129+relief)*cos(b),
                         -.026+(.119+relief)*sin(b)*cos(a)])

    def arc(ctrl,t):
        pts=np.asarray(ctrl,float)
        while len(pts)>1:
            pts=pts[:-1]*(1-t)+pts[1:]*t
        return pts[0]

    def ribbon(label,center,width,depth,aim,rows=17,n=10):
        # Longitudinal frame: the broad side follows the skull normal on bangs,
        # or faces the portrait on falling lengths. No flipped width axes at bends.
        rings=[]
        for t in np.linspace(0,1,rows):
            c=center(t); tangent=center(min(1,t+.001))-center(max(0,t-.001))
            tangent/=np.linalg.norm(tangent)
            side=np.cross(tangent,aim(t)); side/=np.linalg.norm(side)
            outward=np.cross(side,tangent)
            rings.append([c+width(t)*cos(q)*side+depth(t)*sin(q)*outward
                          for q in np.arange(n)*TAU/n])
        loft('head_hair_'+label,rings,lambda i,j,t,u:.88+.10*sin(pi*t)**.6)

    def backed(a):
        # High under the brows, low on the nape. No second hanging bob underneath.
        return 2.08-.71*cos(a)-.10*sin(2*a)
    angles=np.arange(42)*TAU/42
    loft('head_hair_crown',[[scalp(a,.018+(backed(a)-.018)*t,r) for a in angles]
         for t,r in [(0,0),(.12,.001),(.26,.001),(.39,.002),(.51,.002),(.64,.002),
                     (.76,.002),(.88,.001),(.97,0),(1,-.001),(1,-.005)]],
         lambda i,j,t,u:.9+.08*sin(t*pi)**.6)

    # A part slightly to the right of centre. Angular layout is denser on the
    # far side; paired lengths interleave along an uneven *common* edge. Keep
    # the body shallow (not leaves) and round its cut before tapering the tips.
    ends=[-1.19,-1.05,-.94,-.78,-.68,-.54,-.41,-.30,-.16,-.05,.08,.22,.37,.51,.70,.91,1.12,1.28]
    # Nearly one contour across each brow, with only three fine ends below it.
    # Bind-space metres. The heavier left side brushes the upper lashes.
    ys=[1.451,1.459,1.463,1.465,1.464,1.465,1.461,1.464,1.461,1.465,
        1.469,1.474,1.476,1.478,1.476,1.473,1.466,1.452]
    for k,(end,y) in enumerate(zip(ends,ys)):
        start=.47+.59*(end-.47)
        tip=np.arccos((y-1.482)/.132)
        def ang(t):
            # Feather in small groups instead of separating every neighbouring tip.
            curl=.035 if k in (5,6,7,14,15) else -.025
            return start+(end-start)*t+(.10 if end<.5 else -.05)*sin(pi*t)+curl*t**4
        def bang(t):
            b=.20+(tip-.20)*t
            return scalp(ang(t),b,.003+.0018*cos(2.1*k)*sin(pi*t))
        def normal(t):
            a=ang(t); b=.20+(tip-.20)*t
            return np.array([sin(a)*sin(b),cos(b),cos(a)*sin(b)])
        # Keep the terminal sections shingled nearly to the edge; on the outer
        # forehead they also cover the wedge-shaped holes beside the temples.
        broad=.0115+.0015*cos(k*2.2)+.004*abs(end)**2
        fine=k in (1,6,11)
        def bw(t):
            return broad*np.interp(t,[0,.19,.46,.73,.88,.95,1],
                                   [.13,.50,.93,1,.95,.74,.10] if fine else
                                   [.13,.50,.93,1,.99,.96,.68])
        # Thin the turned edge independently of its width: a soft broad hem,
        # not a thick blunt cap. The small sidewise slope joins adjacent cuts.
        ribbon('bang%02d'%k,bang,bw,lambda t:(.001+.20*bw(t))*(1-.88*t**8),normal)

    # Scalp grooves fan *towards* the keeper; leave the lower back of the head
    # smooth. These are shallow ridges, not a second row of dangling ends.
    for k in range(5):
        def gathered(t):
            a=(2.68+.23*k)*(1-t)+1.98*t; b=(2.47-.29*k)*(1-t)+.85*t-.14*sin(pi*t)
            return scalp(a,b,.0015+.003*sin(t*pi))
        ribbon('gather%02d'%k,gathered,lambda t:.013*(.18+.82*sin(t*pi)**.65),
               lambda t:.001+.002*sin(pi*t),lambda t:gathered(t)-[0,1.482,-.026],rows=13,n=8)

    # One small soft kink above the part; flattening out as it descends.
    cow=[(.013,1.604,-.029),(.038,1.638,-.036),(.012,1.654,-.027),
         (-.023,1.624,-.017),(-.047,1.637,-.018)]
    ribbon('wisp_crown',lambda t:arc(cow,t),lambda t:.0055*(.32+.68*sin(pi*t)**.7)*(1-.87*t**3),
           lambda t:.0018*(1-.87*t**3),lambda t:[0,0,1],rows=15,n=8)

    # Cheek strands run down alongside the ear, not in front of the iris.
    # Alternate fore/aft placement so the three lengths don't form a jaw cuff.
    for side in (-1,1):
        for j,(length,w,z) in enumerate([(.239,.0115,.060),(.282,.009,.047),(.215,.008,.030)]):
            ctrl=[(side*(.059+.009*j),1.571,z-.014),(side*(.10+.011*j),1.529,z+.012),
                  (side*(.111+.010*j),1.423,z+.006),(side*(.110+.012*j),1.571-length+.037,z-.003),
                  (side*(.091+.013*j),1.571-length,z+.007)]
            ribbon('temple%02d'%((side+1)//2*3+j),lambda t:arc(ctrl,t),
                   lambda t:w*np.interp(t,[0,.16,.46,.72,.9,1],[.36,.86,1,.78,.48,.045]),
                   lambda t:.0038*(.28+.72*sin(pi*t)**.6)*(1-.82*t**3),
                   lambda t:[.72*side,0,.83],rows=16,n=8)

    # Pony starts OUTSIDE the skull, like the reference's tied bunch. The
    # short gathering neck and brass ferrule run laterally, along the same axis.
    def neckring(x,y,z,ry,rz):
        return [(x,y+ry*cos(q),z+rz*sin(q)) for q in np.arange(18)*TAU/18]
    loft('head_hair_gather05',[neckring(*q) for q in [(.062,1.55,-.078,.027,.035),
         (.082,1.558,-.079,.03,.029),(.103,1.565,-.075,.022,.025),(.128,1.565,-.070,.017,.022)]])
    loft('head_brass_keeper',[neckring(*q) for q in [(.103,1.563,-.075,.022,.026),
         (.105,1.564,-.074,.025,.028),(.117,1.565,-.072,.023,.026),(.121,1.565,-.071,.019,.023)]])

    # A single narrow drop divided into five flowing sections. Grouped at the
    # root and along the stem, they separate only as the ends turn outwards.
    for j,(xend,yend,zoff,w) in enumerate([(.226,1.193,-.020,.021),(.209,1.167,.002,.019),
                (.246,1.212,-.005,.020),(.194,1.145,.014,.016),(.224,1.164,.028,.015)]):
        drift=(j-2)*.006
        ctrl=[(.116,1.564,-.071+zoff*.45),(.150+drift,1.594,-.062+zoff),
              (.169+drift,1.516,-.057+zoff),(.163+drift,1.386,-.061+zoff),
              (.153+drift,1.250,-.050+zoff),(xend-.030,yend-.004,-.041+zoff),
              (xend,yend,-.046+zoff)]
        def pw(t):
            return w*np.interp(t,[0,.11,.28,.54,.76,.90,1],[.48,.88,1,.94,.82,.48,.045])
        ribbon('pony%02d'%j,lambda t:arc(ctrl,t),pw,lambda t:.62*pw(t),
               lambda t:[.09*(j-2)+.12*sin(pi*t),0,1],rows=21)


def hair(style):
    if style=='mara':
        return mara_hair()
    seed = style=='hobb'
    cx,cy,cz=0,1.455 if seed else 1.485,.004 if seed else -.026
    rx,ry,rz=(.113,.13,.122) if seed else (.11,.131,.119)
    def scalp(a,b,s=1):
        return np.array([cx+s*rx*sin(b)*sin(a),cy+s*ry*cos(b),cz+s*rz*sin(b)*cos(a)])
    def hem(a):
        return 2.15-.76*cos(a)+.09*sin(3*a+.4)
    def undercut(a):
        if style=='rook':
            return 0
        # Recess the backing from brow through temple; leave the nape intact.
        # Stagger the backing between clumps rather than exposing a straight rim.
        return min(1,max(0,(cos(a)+.7)*1.5))*(.39+.075*cos((8 if seed else 7)*a+.2))
    angles=np.arange(36)*TAU/36
    loft('head_hair_crown',[[scalp(a, .018+(hem(a)-undercut(a)-.018)*t,s) for a in angles]
         for t,s in [(0,1),(.18,1),(.4,1),(.6,1.01),(.78,1.015),(.92,1),(1,.99),(.995,.92)]],
         lambda i,j,t,u: .82+.16*sin(t*pi)**.6, 6)
    # From the off-centre whorl: short choppy wedges for Hobb, swept curtains for Mara,
    # a steep diagonal fringe and a long wind-combed train for Rook.
    count={'hobb':16,'mara':14,'rook':15}[style]
    for k in range(count):
        a=(k+.17)*TAU/count; front=max(0,cos(a)); side=abs(sin(a)); back=max(0,-cos(a))
        sweep={'hobb':.46+.17*sin(k*2),'mara':.85,'rook':.70}[style]
        end=hem(a)+.08+.16*sin(3.7*k)
        if style=='rook':end+=.19*front*sin(a)
        stations=[]
        for t,w,d in [(0,.008,.004),(.18,.024,.008),(.42,.031,.012),(.66,.03,.013),(.84,.022,.011),(1,.0012,.0018)]:
            th=a-sweep*(1-t)**1.4; b=.26+(end-.26)*t
            if style=='rook':
                p=scalp(th,b,1.035+.035*sin(t*pi))
                p[1]-=t**3*(.29*back+.09*side)
                p+=t**3*back*np.array([.077,0,-.068])
            else:
                # Carry the part sideways *through* the brow, not radially down the skull.
                # The tips peel clear of the undercut and narrow early to open slivers of skin.
                brow = front**2
                th += brow*((1.12 if seed else .78)*t-.52)*t
                b += (.10+.09*sin(2.4*k))*brow*t*t
                p = scalp(th,b,1.035+.048*sin(t*pi))
                flare = ((.017+.015*sin(2.7*k))*side if seed else .010*side)*t**2
                p += np.array([sin(th),0,cos(th)])*flare
                p[1] -= t**3*((.014 if seed else .043)*side)
                # Arch the ginger forelock over the brow ridge; lateral wisps can hang lower.
                floor = (1.466 if seed else 1.470)-max(0,abs(p[0])-.072)*1.75
                if front>.25: p[1]=max(p[1],floor)
                w *= 1-.30*max(0,(t-.6)/.4)
            stations.append((*p,w*(.9+.12*cos(k)),d,th))
        blade('head_hair_lock%02d'%k,stations)
    if seed:
        # High, side-parted quiff. Its end hooks out from the adjacent wedges.
        blade('head_hair_forelock',[(-.066,1.548,.043,.012,.006,-.6),(-.051,1.560,.077,.023,.009,-.4),
              (-.026,1.551,.098,.027,.011,-.22),(.002,1.53,.122,.024,.012,0),
              (.026,1.51,.13,.017,.008,.22),(.046,1.493,.118,.008,.005,.36),(.062,1.478,.110,.0015,.002,.48)])
        for sign in (-1,1):
            blade('head_hair_wisp'+str(sign),[(sign*x,y+.006*sign,z,w,d,sign*1.35) for x,y,z,w,d in [
                  (.095,1.513,.039,.014,.006),(.113,1.492,.05,.021,.009),(.12,1.467,.053,.016,.007),
                  (.128,1.446,.054,.009,.005),(.137,1.437,.043,.0014,.0018)]])
    if style=='rook':
        # Gather the rear sections into a tapered, off-centre fall.
        blade('head_hair_fall',[(.02,1.459,-.13,.029,.025,0),(.034,1.415,-.156,.041,.028,-.22),
              (.059,1.31,-.161,.046,.031,-.44),(.09,1.22,-.176,.033,.024,-.65),(.092,1.115,-.175,.003,.003,-.7)],12,2)


def strap(name,coords):
    # Eight-corner section: flat face, two bevels, side wall and a backed underside.
    profile=[(-.82,1),(.82,1),(1,.6),(1,-.6),(.82,-1),(-.82,-1),(-1,-.6),(-1,.6)]
    loft(name,[[(x+w*u,y,z+d*v) for u,v in profile] for x,y,z,w,d in coords],
         lambda i,j,t,u:(.85 if j in (3,4,5) else .99)*(.89 if i==0 else 1))


def mara():
    wave=lambda a:.011*cos(a+.3)+.009*sin(2*a)
    loft('torso_scarf_wrap',[oval(0,y,-.02,x,z,32,lambda a:w*wave(a)) for y,x,z,w in [
        (1.28,.066,.066,1),(1.278,.08,.077,1),(1.292,.083,.079,1),(1.3,.077,.073,1),
        (1.307,.082,.079,.8),(1.332,.072,.069,.6),(1.335,.067,.065,.6),(1.331,.061,.059,.6)]],
         lambda i,j,t,u:.76 if i in (0,3,7) else .98)
    strap('scarf_scarf_tail',[(.047,1.301,.043,.018,.01),(.054,1.28,.058,.027,.01),(.061,1.248,.09,.023,.007),
          (.065,1.2,.124,.023,.006),(.079,1.15,.137,.021,.005),(.09,1.098,.145,.023,.005),(.096,1.087,.143,.013,.004)])
    blade('torso_scarf_knot',[(.046,1.311,.044,.013,.014,.5),(.056,1.301,.052,.025,.021,.5),(.055,1.282,.059,.015,.015,.5)])
    loft('hips_leather_girdle',[oval(0,y,.005,rx,rz,32,lambda a:.011*sin(a)) for y,rx,rz in [(.979,.148,.132),(.975,.157,.138),(.936,.166,.142),(.932,.16,.139)]])
    strap('hips_brass_clasp',[(.015,.976,.144,.014,.003),(.015,.967,.145,.023,.005),(.015,.943,.146,.022,.005),(.015,.938,.146,.014,.003)])


def panel(name,rows,a0,a1,hem,fold,n=18):
    """Front opening and hem are solid turnbacks, not a double-sided card."""
    rings=[]
    for i,(y,rx,rz,cz) in enumerate(rows):
        t=i/(len(rows)-1); outer=[];inner=[]
        for j,a in enumerate(np.linspace(a0,a1,n)):
            f=1+t*fold*cos(a*8+.6*t)
            dy=t**1.6*hem(a)
            outer.append([sin(a)*rx*f,y+dy,cz+cos(a)*rz*f]);inner.append([sin(a)*(rx*f-.006),y+dy+.003,cz+cos(a)*(rz*f-.006)])
        rings.append(outer+inner[::-1])
    loft(name,rings,lambda i,j,t,u:.80 if j>=n else .94+.045*cos((a0+(a1-a0)*j/(n-1))*8+.6*t))


def hobb():
    rows=[(1.274,.065,.058,-.009),(1.246,.145,.09,-.005),(1.195,.158,.104,.005),
          (1.119,.153,.112,.008),(.995,.149,.12,.009),(.917,.165,.123,0),(.807,.185,.139,-.003),(.754,.197,.145,-.009)]
    for s in (-1,1):
        panel('coat_coat_body'+str(s),rows,s*.19,s*(pi-.025),lambda a:.014*cos(2*a),.016)
        strap('torso_lapel_facing'+str(s),[(s*.039,1.268,.046,.018,.006),(s*.073,1.222,.082,.031,.008),
              (s*.059,1.196,.101,.019,.007),(s*.076,1.19,.1,.021,.007),(s*.032,1.115,.119,.013,.005),(s*.016,1.087,.122,.003,.003)])
        strap('hips_lapel_pocket'+str(s),[(s*.098,.932,.101,.029,.006),(s*.1,.918,.108,.035,.008),(s*.103,.895,.111,.031,.007),(s*.103,.884,.114,.017,.005)])
    strap('torso_leather_sling',[(.097,1.247,.061,.018,.006),(.079,1.208,.097,.018,.006),(.044,1.16,.12,.018,.006),
          (-.012,1.088,.128,.018,.006),(-.083,.994,.12,.019,.006),(-.115,.95,.105,.022,.007)])
    strap('torso_brass_slide',[(.043,1.175,.127,.018,.005),(.036,1.166,.13,.024,.006),(.026,1.153,.13,.018,.005)])


def boots():
    # Twist shin sections measured in bind metres. Fold a sloping oxblood cuff
    # over the shaft; leave its top edge standing proud of the calf.
    for s,role in [(1,'shinL'),(-1,'shinR')]:
        slope = lambda a: .012*cos(a)+s*.009*sin(a)
        def ring(y, rx, rz, w):
            return oval(s*.078, y, -.036, rx, rz, 16, lambda a:w*slope(a))
        loft(role+'_leather_shaft',[ring(*q) for q in [(.086,.034,.056,0),(.096,.034,.054,0),
             (.117,.032,.043,0),(.151,.031,.04,.15),(.189,.034,.044,.6),(.215,.037,.045,1)]])
        loft(role+'_trim_cuff',[ring(*q) for q in [(.19,.035,.045,.6),(.19,.04,.049,.6),
             (.195,.041,.05,.7),(.216,.042,.05,1),(.22,.04,.048,1),(.218,.033,.04,1)]],
             lambda i,j,t,u:.82 if i in (0,5) else .98)
        strap(role+'_brass_rivet',[(s*.085,.222,.014,.003,.002), (s*.085,.217,.015,.006,.003),
                                  (s*.085,.212,.014,.003,.002)])


def rook():
    boots()
    # One heavy shoulder and a cut-away sword arm. Each panel retains its coat swing chain.
    rows=[(1.324,.061,.065,-.023),(1.294,.13,.093,-.019),(1.252,.187,.123,-.005),
          (1.194,.208,.142,.002),(1.143,.221,.148,.002),(1.10,.227,.154,.002)]
    hem=lambda a:.103*sin(a)-.095*(1-cos(a))*.5
    for k,(a,b) in enumerate([(.26,2.19),(2.19,4.12),(4.12,TAU-.43)]):
        panel('mantle%d_mantle_panel'%k,rows,a,b,hem,.025)
        # Ox-blood bound edge shares the lower part of the same chain.
        y,rx,rz,z=rows[-1]; pts=[]
        for dy,off in [(.017,.002),(.014,.005),(.001,.004)]:
            section=[]
            for ang in np.linspace(a,b,18):
                f=1+.025*cos(ang*8+.6);section.append([sin(ang)*(rx*f+off),y+hem(ang)+dy,z+cos(ang)*(rz*f+off)])
            pts.append(section+[[x*.979,h+.001,zv*.979] for x,h,zv in section[::-1]])
        loft('binding%d_trim_welt'%k,pts)
    strap('torso_leather_bridge',[(-.068,1.261,.087,.012,.006),(-.035,1.25,.113,.015,.006),(.004,1.238,.124,.016,.006),(.061,1.221,.12,.015,.006)])
    strap('torso_brass_brooch',[(.062,1.239,.119,.008,.005),(.062,1.227,.125,.016,.007),(.062,1.213,.126,.01,.006),(.062,1.209,.124,.004,.003)])


only = os.environ.get('WARDROBE_ONLY')
if only not in ('mara_stage','mara_rider'):
    for style, dress in [('mara',mara),('hobb',hobb),('rook',rook)]:
        pack.clear(); hair(style); dress()
        np.savez_compressed(Path(__file__).with_name(style+'.npz'), **pack)

# Rebuild this style from its own art recipe, not from the retired cloak/scarf.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))
import stage_hair, stage_outfit, rider_outfit
for style,pattern in [('mara_stage',stage_outfit),('mara_rider',rider_outfit)]:
    if only and style!=only: continue
    pack.clear(); stage_hair.bake(loft,oval,blade); pattern.bake(loft,oval,blade,strap,panel)
    np.savez_compressed(Path(__file__).with_name(style+'.npz'), **pack)

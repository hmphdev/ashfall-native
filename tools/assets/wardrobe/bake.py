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


def mara_wisps():
    """Sparse elliptical ribbons. Keep the body broadside to the portrait even
    where the cowlick hooks horizontally. Width falls away before the last bend."""
    def strand(label, controls, width, sections=13):
        rings=[]
        for t in np.linspace(0,1,sections):
            points=np.asarray(controls,float)
            while len(points)>2:  # de Casteljau; last pair gives the tangent too
                points=(1-t)*points[:-1]+t*points[1:]
            tangent=points[1]-points[0]; tangent/=np.linalg.norm(tangent)
            across=np.cross(tangent,[0,0,1]); across/=np.linalg.norm(across)
            deep=np.cross(tangent,across)
            p=(1-t)*points[0]+t*points[1]
            w=width*np.interp(t,[0,.22,.45,.68,.85,1],[.48,.94,1,.78,.41,.055])
            rings.append([p+w*(cos(a)*across+.45*sin(a)*deep) for a in np.arange(7)*TAU/7])
        loft('head_hair_wisp_'+label,rings,lambda i,j,t,u:.83+.15*sin(pi*t)**.55)

    # The reference's single bent sprout: buried gather, an arch, then a
    # shallow upswept flick. No parallel antenna or upright spike.
    strand('crown',[(.012,1.610,-.031),(.038,1.652,-.037),(.014,1.670,-.025),
                    (-.035,1.618,-.018),(-.061,1.651,-.012)],.0068,16)
    # Off the cheek ribbons, not the eyes. Shorter on the pony side.
    strand('temple_L',[(-.099,1.506,.064),(-.129,1.482,.071),(-.137,1.414,.065),
                       (-.122,1.380,.062),(-.111,1.374,.060)],.0045)
    strand('temple_R',[(.103,1.491,.060),(.124,1.468,.074),(.132,1.415,.066),
                       (.117,1.396,.058)],.0039)
    # Split the outer tips of the high pony along its fall, never radially.
    strand('pony_outer',[(.135,1.380,-.128),(.151,1.344,-.135),(.142,1.313,-.115),
                         (.171,1.285,-.104),(.187,1.290,-.103)],.0072)
    strand('pony_inner',[(.115,1.342,-.129),(.124,1.319,-.124),(.113,1.281,-.090),
                         (.145,1.253,-.087)],.0065)
    # Fine paired ends on the covered half, to either side of the lid, with
    # roots threaded into the curtain. Nothing extends over the open eye.
    strand('fringe_outer',[(-.074,1.496,.071),(-.085,1.473,.068),(-.085,1.443,.065),
                           (-.073,1.431,.064)],.0046)
    strand('fringe_inner',[(-.045,1.482,.091),(-.044,1.461,.096),(-.025,1.447,.097),
                           (-.026,1.437,.093)],.0035)


def mara_fringe():
    mara_wisps()
    # One turned-under curtain, not a comb of overlapping cones. Its lower edge
    # follows the lids in a shallow S and drops again beside the open temple.
    def curtain(u,t):
        end=-1.19+2.48*u
        theta=end*(.63+.37*t)+.17*(1-t)-.19*sin(pi*t)+.053*sin(2*pi*t+.8*u)*t
        edge=(1.454-.012*exp(-((u-.40)/.13)**2)+.020*exp(-((u-.73)/.20)**2)
              -.028*exp(-((u-.99)/.09)**2)+.0028*sin(8*pi*u+.8))
        b=.44+(np.arccos((edge-1.485)/.130)-.44)*t
        # Soft grouping in the volume and normals rather than a slit at each lock.
        ridge=(.0028*cos(11*pi*u+.6)+.0012*cos(17*pi*u))*sin(pi*t*.89)**.65
        return np.array([(.113+ridge)*sin(b)*sin(theta),1.485+.130*cos(b),
                         -.026+(.124+ridge)*sin(b)*cos(theta)]),theta
    us=np.linspace(0,1,47); rings=[]
    for t in np.linspace(0,1,13):
        outer=[]; inner=[]
        for u in us:
            p,a=curtain(u,t); outer.append(p)
            inner.append(p-np.array([.004*sin(a),-.001,.004*cos(a)]))
        rings.append(outer+inner[::-1])
    loft('head_hair_curtain',rings,lambda i,j,t,u:.94+.045*sin(pi*t)**.6,4)
    # Pairs of pencil-fine tips peel off the shared mass. Give each a different
    # crossing and curl; the three temple wisps fill the high corner, not the eye.
    for k,(end,sweep,drop,width) in enumerate([(.09,.09,.011,.007),(.28,.12,.012,.008),
            (.39,.07,.009,.005),(.50,-.10,.014,.007),(.63,-.14,.008,.006),
            (.74,-.09,.006,.005),(.84,-.14,.007,.006),(.94,-.11,.016,.005)]):
        rows=[]
        for t in np.linspace(0,1,11):
            u=end+sweep*(1-t)-.032*sin(2*pi*t+.4*k)*sin(pi*t)
            p,a=curtain(u,.36+.64*t)
            h=t*t*(3-2*t); p+=np.array([sin(a)*.001*h,-drop*t**2,cos(a)*.002*h])
            w=width*(.40+.60*sin(pi*t)**.8)*(1-.93*t**2)
            rows.append((*p,w,.52*w,a+.15*t))
        blade('head_hair_lock%02d'%(30+k),rows)
    # Nested cheek ribbons: wrap the ear, then kick a thin tip back towards the chin.
    for s in (-1,1):
        for k in (0,1):
            rows=[]
            for t in np.linspace(0,1,11):
                bow=sin(pi*t)
                x=s*(.062+.027*t+.028*bow+.012*k)
                y=1.569-(.21+.045*k+.012*s)*t
                z=.062-.037*k+.013*bow+.011*t
                width=(.018+.004*k)*(.22+.85*sin(pi*t)**.7)*(1-.8*t**4)
                rows.append((x,y,z,width,.50*width,s*(.65+.34*bow)))
            blade('head_hair_lock%02d'%(40+(s+1)+k),rows)
    # High side pony behind the open temple; the tie is narrow and the fall
    # splits at shoulder height. Keep it head-rigid like the former chignon.
    for k in range(4):
        a=k*TAU/4; rows=[]
        for t in np.linspace(0,1,12):
            bow=sin(pi*t)
            x=.068+.080*t+.039*sin(1.5*pi*t)+.014*cos(a)*bow+.038*t**4
            y=1.558-(.275+.014*sin(a+.6))*t+.026*sin(2*pi*t)*(1-t)
            z=-.088-.061*bow-.016*t+.018*sin(a)*bow
            w=(.014+.024*sin(pi*t)**.65)*(1-.93*t**4)
            rows.append((x,y,z,w,.68*w,a+.46*t))
        blade('head_hair_lock%02d'%(44+k),rows)
    # Honey brass keeper seats at the gather, not above the visible crown.
    loft('head_brass_keeper',[oval(.077,y,-.098,r,r*.82,12) for y,r in
         [(1.537,.022),(1.539,.027),(1.551,.025),(1.553,.021)]])


def hair(style):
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
        if style=='mara' and cos(a)>-.25:
            continue  # the hand-parted fringe and cheek ribbons replace these radial bangs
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
    if style=='mara':
        mara_fringe()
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


for style, dress in [('mara',mara),('hobb',hobb),('rook',rook)]:
    pack.clear(); hair(style); dress()
    np.savez_compressed(Path(__file__).with_name(style+'.npz'), **pack)

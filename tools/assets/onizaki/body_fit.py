"""Build-time female body retarget. All fit coordinates are metres, y up, +z forward.

Geometry belongs to the Onizaki intake. Twist contributes bind pivots, the clothing
fit target and a skin palette, never vertices or triangle indices to the output.
"""
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

import rig


_BASE = Path(__file__).with_name('base.npz')


def _source():
    with np.load(_BASE, allow_pickle=False) as src:
        mat = src['material_name'].tolist().index('Body Skin')
        faces = src['i'][src['material'] == mat]
        take, tri = np.unique(faces.ravel(), return_inverse=True)
        return (src['p'][take].astype(float), tri.reshape(-1, 3),
                src['uv'][take].astype(float), src['source_vertex'][take])


def _ramp(x, lo, hi):
    t = np.clip((x - lo) / (hi - lo), 0., 1.)
    return t*t*(3. - 2.*t)


def _unit(a):
    return a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1.e-15)


def _fit(v, p):
    """Piecewise landmark cage for the adult Basis. Mirror the cage, not the mesh."""
    def pivot(b):
        return v.rest[v.bones[b]][:3, 3]

    x, y, z = p.T
    side = np.where(x < 0, -1., 1.)
    x = np.abs(x)
    ankle, knee, hip = [pivot('left'+b) for b in ('Foot', 'LowerLeg', 'UpperLeg')]
    shoulder, elbow, wrist = [pivot('left'+b) for b in ('UpperArm', 'LowerArm', 'Hand')]
    # The ankles and shoulders come from group boundary rings. The knee and
    # elbow are the middle of the closely spaced bend loops, not limb midpoints.
    ys = [0, .121, .620, 1.026, 1.10, 1.225, 1.352, 1.432, 1.511, 1.584, 1.61]
    yd = [.020, ankle[1], knee[1], .832, hip[1]+.005, 1.012, 1.091,
          1.171, shoulder[1], 1.334, 1.354]
    by = np.interp(y, ys, yd)
    # Tuck the inner and rear crotch up into the bifurcation of the shorts.
    by += .020*_ramp(y, .90, .995)*(1-_ramp(y, 1.045, 1.20))*(1-_ramp(x, .055, .135))
    # Leg sections have independent centres down to the crotch. Don't scale
    # around x=0 there: that draws the knees together and shifts the soles.
    h = [0., .121, .42, .620, .96, 1.026, 1.10, 1.23, 1.35, 1.43, 1.51, 1.584]
    xs = np.interp(y, h, [.073, .063, .080, .077, .097, .097, .095, .087, .08, .08, .08, 0])
    xd = np.interp(y, h, [ankle[0], ankle[0], .082, knee[0], hip[0], hip[0], .077, .072, .065, .063, .061, 0])
    xs_m = np.interp(y, h, [.93, .92, .82, .73, .82, .82, .80, .78, .80, .82, .83, .76])
    # Centre offsets must die smoothly at the midline where the two legs join.
    # Below mid-thigh the legs are disjoint: use the full centre translation.
    midline = 1 - _ramp(y, .78, .96)*(1-_ramp(x, 0., .044))
    bx = x*xs_m + (xd-xs*xs_m)*midline*(1-_ramp(y, 1.016, 1.09))
    zs = np.interp(y, h, [.0, -.029, -.018, .025, .034, .026, .011, .030, .032, .034, .003, -.0125])
    zd = np.interp(y, h, [0., ankle[2]-.001, -.045, knee[2]-.007, .0, .0, -.001, .025, .015, .015, -.009, -.028])
    zs_m = np.interp(y, h, [.92, .95, .83, .79, .82, .82, .85, .79, .78, .79, .81, .76])
    bz = (z-zs)*zs_m + zd
    body = np.column_stack((bx, by, bz))

    # Rotate out of the A-pose before looking up Twist weights. Use an axial
    # coordinate in the arm plane so loops stay perpendicular to the humerus.
    # Source wrist centre from Arms ∩ Hands, elbow at t=-.234, shoulder=-.505.
    c, s = _unit(np.array([.837, .547]))
    t = c*(x-.508) - s*(y-1.195)
    r = s*(x-.508) + c*(y-1.195)
    t0 = [-.65, -.505, -.234, 0., .19]
    ax = np.interp(t, t0, [shoulder[0]-.120, shoulder[0], elbow[0], wrist[0], wrist[0]+.19*.834])
    ry = r - np.interp(t, t0, [.05, .045, .023, .0, .0])
    rz = z - np.interp(t, t0, [-.037, -.037, -.042, -.032, -.032])
    arm = np.column_stack((ax, wrist[1]+.84*ry, wrist[2]+.84*rz))
    # Resting hand has a slight fan and dropped thumb. Preserve the fingers'
    # own shape; align the palm plane and its width with the target metacarpals.
    palm = _ramp(t, -.023, .063)
    arm[:, 1] += palm*.0075
    arm[:, 2] += palm*(.002 - .10*rz + .015*_ramp(rz, .022, .061))
    # The arm's swept radial support excludes the hip, the breast and the
    # upper neck even when their frontal projections overlap the A-pose.
    radial = np.hypot(ry, rz)
    blend = (_ramp(x, .065, .155)*(1-_ramp(radial, .072, .13)))[:, None]
    fit = body + blend*(arm-body)
    # Seat the upper deltoid below the short sleeve's shoulder seam. Taper
    # in both directions; moving the whole shoulder would lower the elbow.
    cap = _ramp(fit[:, 0], .049, .088)*(1-_ramp(fit[:, 0], .115, .197))
    fit[:, 1] -= .012*cap*_ramp(fit[:, 1], 1.274, 1.311)
    fit[:, 2] += .005*cap*_ramp(fit[:, 1], 1.275, 1.3)*(1-_ramp(fit[:, 2], -.056, -.029))
    neck = (1-_ramp(x, .0451, .087))*_ramp(y, 1.531, 1.570)
    rim = np.column_stack((x*.76, (y-1.584)*.76+1.334, (z+.0125)*.76-.028))
    fit += neck[:, None]*(rim-fit)
    fit[:, 0] *= side
    return fit


def _normals(p, tri):
    a, b, c = (p[tri[:, i]] for i in range(3))
    face = np.cross(b - a, c - a)
    acc = np.zeros_like(p)
    for col in tri.T:
        np.add.at(acc, col, face)
    return _unit(acc)


def _near_weights(p, d, pool, dense):
    """Local inverse-distance interpolation on a specific anatomical donor region.

    Weld UV-seam samples before the query, so the cut in the donor's atlas has
    no effect on the support of the interpolation. Blend by *palette index*, not
    by slot number: a joint need not be in the same slot on two nearby vertices.
    """
    _, unique = np.unique(d['pos'][pool], axis=0, return_index=True)
    src = pool[unique]
    dist, ix = cKDTree(d['pos'][src]).query(p, k=6)
    a = 1. / np.maximum(dist, .0001)**2
    return np.einsum('ij,ijk->ik', a / a.sum(1, keepdims=True), dense[src[ix]])


def _finger_weights(v, d, src, p, dense, w):
    # After rotating the hand, nearest in 3D alone can still cross the web
    # between digits. Beyond their webs the source fingers occupy disjoint z
    # bands (ordered from the little finger towards the thumb). Only sample
    # the corresponding donor chain, blending into the original palm field.
    boundaries = np.array([-.0625, -.042, -.0195, .011])
    fingers = np.array(['Little', 'Ring', 'Middle', 'Index', 'Thumb'])
    digit = np.digitize(src[:, 2], boundaries)
    t = .837*(np.abs(src[:, 0])-.508) - .547*(src[:, 1]-1.195)
    for s, sign in [('left', 1), ('right', -1)]:
        for k, name in enumerate(fingers):
            thumb = name == 'Thumb'
            blend = _ramp(t, .037 if thumb else .077, .062 if thumb else .095)
            m = (digit == k) & (blend > 0) & (sign*src[:, 0] > .50) & (src[:, 1] > 1.)
            family = v.subtree(v.bones[s+name+('Metacarpal' if thumb else 'Proximal')])
            chain = np.isin(d['skin_joints'], family)
            pool = np.flatnonzero(dense[:, chain].sum(1) > .5)
            fw = _near_weights(p[m], d, pool, dense)
            # Tiny overlapping influences already exist on the donor web.
            # Keep its palm and this finger; never curl an adjacent finger.
            hand = np.asarray(d['skin_joints']) == v.bones[s+'Hand']
            fw[:, ~(chain | hand)] = 0
            fw /= fw.sum(1, keepdims=True)
            w[m] += blend[m, None]*(fw-w[m])


def _skin(v, d, p, src):
    nodes = np.asarray(d['skin_joints'])
    joint = {b: d['skin_joints'].index(j) for b, j in v.bones.items() if j in d['skin_joints']}
    dense = np.zeros((len(d['pos']), len(nodes)))
    np.add.at(dense, (np.arange(len(dense))[:, None], d['joints']), d['weights'])
    dp = d['pos']
    w = np.empty((len(p), len(nodes)))
    # The inner thighs touch near the crotch. At that seam query only the
    # ipsilateral leg; wrists and fingers must already be in the bind T-pose.
    leg = p[:, 1] < .83
    for side in (-1, 1):
        m = leg & ((p[:, 0] >= 0) == (side > 0))
        w[m] = _near_weights(p[m], d, np.flatnonzero(dp[:, 0]*side >= 0), dense)
    w[~leg] = _near_weights(p[~leg], d, np.arange(len(dp)), dense)

    # Twist lacks the whole skin panel below its neckline. Extend the adjacent
    # chest weights across that hole, fading them to the shoulder samples only
    # as we approach the sleeve. A global nearest query here grabs the armpit.
    x, y, _ = p.T
    gate = (_ramp(y, 1.098, 1.13) * (1. - _ramp(y, 1.224, 1.267)) *
            (1. - _ramp(np.abs(x), .120, .174)))
    chest = _ramp(y, 1.096, 1.184)
    w *= (1.-gate[:, None])
    w[:, joint['upperChest']] += gate * (.50 + .50*chest)
    w[:, joint['chest']] += gate * (.50 - .50*chest)
    _finger_weights(v, d, src, p, dense, w)
    return w


def _primitive(v, donor, p, tri, uv, w):
    # Keep the top four after mixing all donors; derive the two animation masks
    # and the rigid part from the *same* final weights that Vrm.skin will use.
    joints = np.argsort(-w, axis=1, kind='stable')[:, :4]
    weights = np.take_along_axis(w, joints, axis=1)
    weights /= weights.sum(1, keepdims=True)
    skin_joints = list(donor['skin_joints'])
    nodes = np.asarray(skin_joints)[joints]

    def mask(*bones):
        family = set().union(*(v.subtree(v.bones[b]) for b in bones))
        return (weights * np.isin(nodes, list(family))).sum(1)

    # Keep distinct per-loop UVs; weld positions only while accumulating normals.
    unique, inv = np.unique(p, axis=0, return_inverse=True)
    uv = uv.copy()
    uv[:, 1] = 1. - uv[:, 1]
    pr = dict(mesh=donor['mesh'], mat=donor['mat'], tex=0, targets={},
              pos=p, nrm=_normals(unique, inv[tri])[inv], uv=uv, idx=tri.ravel(),
              joints=joints, weights=weights, skin_joints=skin_joints, ibm=donor['ibm'].copy(),
              head_w=mask('head'), body_w=mask('chest', 'upperChest'))
    pr['part'] = rig.prim_parts(v, pr)
    return pr


def primitive(v, donor):
    """Replacement for the single Twist Body primitive; does not alter the donor.

    UVs retain the split source loops, flipped once to top-left. source_vertex
    maps each returned vertex to the original Blender ID (also on the head rim).
    """
    src, tri, uv, ids = _source()
    p = _fit(v, src)
    pr = _primitive(v, donor, p, tri, uv, _skin(v, donor, p, src))
    pr['source_vertex'] = ids
    return pr

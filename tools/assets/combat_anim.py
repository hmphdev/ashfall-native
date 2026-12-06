#!/usr/bin/env python3
"""Baked attack clips for the rigid-part duel rigs (the engine's loc[] contract).

One clip = per frame, per rig slot: a 3x3 world rotation in character space (+Z forward,
+X the character's left, sword side -X), a hips root offset, and the sword blade capsule
(fighter space: x mirrored, ready{} guard matches swordPose() bit for bit). Rotation-only
data composes for every character: evalRig applies each slot about its own pivot, so the
clips are pivot-independent; only the blade needs a reference skeleton (pivots averaged
from rig.json).

Authoring model: body joints take euler keys (degrees); both arms are IK-solved — the right
from authored tip + blade-direction keys (the grip is derived as tip - dir*GRIP_TO_TIP; same
law-of-cosines + pole construction as weapon_arm::aim), the left from a seat on the handle
below the right grip, sliding on for the strike and releasing for the guard return. So the
cut is authored as the blade's path and it reads as a two-handed, body-driven strike.

Outputs (run anywhere; no bpy needed):
  app/src/main/cpp/engine/combat_clips.h   generated checked-in data
  tools/assets/combat_clips.npz            per-frame FK for preview_combat.py / blender_combat.py

Segments follow kAttacks (combat.cpp): light = windup 13, active 7, recovery 17 ticks at
60 fps; full timeline frames 0..36, split at 13 (active) and 20 (recovery).
"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rig  # PARTS / PARENT (numpy only)

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

# ---------------------------------------------------------------- small linalg
def rmat(axis, deg):
    a = np.asarray(axis, float)
    a = a / np.linalg.norm(a)
    t = np.radians(deg)
    c, s = np.cos(t), np.sin(t)
    x, y, z = a
    C = 1 - c
    return np.array([
        [c + x * x * C, x * y * C - z * s, x * z * C + y * s],
        [y * x * C + z * s, c + y * y * C, y * z * C - x * s],
        [z * x * C - y * s, z * y * C + x * s, c + z * z * C]])

def rxyz(deg):
    """Extrinsic XYZ euler: world X first, then Y, then Z."""
    return rmat([0, 0, 1], deg[2]) @ rmat([0, 1, 0], deg[1]) @ rmat([1, 0, 0], deg[0])

def quat_of(R):
    t = np.trace(R)
    if t > 0:
        s = np.sqrt(t + 1.0) * 2
        w = 0.25 * s
        x, y, z = (R[2, 1] - R[1, 2]) / s, (R[0, 2] - R[2, 0]) / s, (R[1, 0] - R[0, 1]) / s
    elif R[0, 0] > R[1, 1] and R[0, 0] > R[2, 2]:
        s = np.sqrt(1 + R[0, 0] - R[1, 1] - R[2, 2]) * 2
        w, x, y, z = (R[2, 1] - R[1, 2]) / s, 0.25 * s, (R[0, 1] + R[1, 0]) / s, (R[0, 2] + R[2, 0]) / s
    elif R[1, 1] > R[2, 2]:
        s = np.sqrt(1 + R[1, 1] - R[0, 0] - R[2, 2]) * 2
        w, x, y, z = (R[0, 2] - R[2, 0]) / s, (R[0, 1] + R[1, 0]) / s, 0.25 * s, (R[1, 2] + R[2, 1]) / s
    else:
        s = np.sqrt(1 + R[2, 2] - R[0, 0] - R[1, 1]) * 2
        w, x, y, z = (R[1, 0] - R[0, 1]) / s, (R[0, 2] + R[2, 0]) / s, (R[1, 2] + R[2, 1]) / s, 0.25 * s
    q = np.array([w, x, y, z])
    return q / np.linalg.norm(q)

def R_of(q):
    w, x, y, z = q / np.linalg.norm(q)
    return np.array([
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])

def slerp(qa, qb, t):
    d = np.dot(qa, qb)
    if d < 0:
        qb, d = -qb, -d
    if d > 0.9995:
        q = qa + t * (qb - qa)
        return q / np.linalg.norm(q)
    th = np.arccos(np.clip(d, -1, 1))
    return (np.sin((1 - t) * th) * qa + np.sin(t * th) * qb) / np.sin(th)

def smooth(t):
    t = min(max(t, 0.0), 1.0)
    return t * t * (3 - 2 * t)

def frame(x, y_hint):
    """Orthonormal frame with X along x, Y as close to y_hint as possible (weapon_arm.h frame())."""
    x = np.asarray(x, float)
    x = x / np.linalg.norm(x)
    z = np.cross(x, np.asarray(y_hint, float))
    if np.dot(z, z) < 1e-8:
        z = np.cross(x, [0, 1, 0] if abs(x[1]) < .8 else [1, 0, 0])
    z = z / np.linalg.norm(z)
    y = np.cross(z, x)
    return np.stack([x, y, z], axis=1)  # columns are the axes

def inv_rot(R):
    return R.T

# ---------------------------------------------------------------- reference skeleton
RIG_JSON = os.path.join(ROOT, "app/src/main/assets/rig.json")
SLOTS = [n for n, _, _ in rig.PARTS]  # hips..foot_R, the 15 humanoid slots

def _avg_pivots():
    acc = {}
    with open(RIG_JSON) as f:
        data = json.load(f)
    for entry in data.values():
        d = {p["name"]: p["pivot"] for p in entry["parts"]}
        if all(n in d for n in SLOTS):
            for n in SLOTS:
                acc.setdefault(n, []).append(d[n])
    return {n: np.mean(v, axis=0) for n, v in acc.items()}

PIVOT = _avg_pivots()
PARENT = {n: p for n, p, _ in rig.PARTS}

# ---------------------------------------------------------------- the clip timeline
# kAttacks light: windup 13, active 7, recovery 17. Full timeline 0..36.
WINDUP, ACTIVE, RECOVERY = 13, 7, 17
FRAMES = WINDUP + ACTIVE + RECOVERY
ACTIVE_AT, RECOVERY_AT = WINDUP, WINDUP + ACTIVE

# blade constants: the solved hand is weapon_arm's palm frame — locals are expressed in the
# REST palm frame (frame(down, z), down = forearm direction), whose axes are fingers (+X),
# palm normal (+Y) and the thumb line (+Z); the fist maps fingers -> palmDir, palm normal ->
# cross(palmDir, dir) and the thumb line -> -dir, so the palm centre rides rest +X and the
# blade -rest +Z; aim()'s inverseRotation(restPalm) cancels these.
BLADE_LEN = 1.28  # matches kBladeLen in combat.cpp: a real curved sabre, guard-to-tip
GRIP_TO_BASE = .086  # drawSword's grip centre sits .086 below the guard along the blade
_PALM_LEN = .075

# ready{} from combat.cpp, in character space (fighter x mirrored; fighter +z = forward):
#   guard_f (.31, 1.09, .30), dir_f (sin yaw cosP, sinP, cos yaw cosP) with yaw .56 pitch .96
READY_GUARD = np.array([-.31, 1.09, .30])
READY_DIR = np.array([-np.sin(.56) * np.cos(.96), np.sin(.96), np.cos(.56) * np.cos(.96)])
READY_GRIP = READY_GUARD - READY_DIR * GRIP_TO_BASE
GRIP_TO_TIP = GRIP_TO_BASE + BLADE_LEN
READY_TIP = READY_GRIP + READY_DIR * GRIP_TO_TIP

def norm(v):
    v = np.asarray(v, float)
    return v / np.linalg.norm(v)

# rest palm frame from the raw forearm direction (constant — pivots never rotate)
_DOWN = norm(PIVOT["hand_R"] - PIVOT["forearm_R"])
_REST_PALM = frame(_DOWN, [0, 0, 1])
GRIP_LOCAL = _REST_PALM[:, 0] * _PALM_LEN
DIR_LOCAL = -_REST_PALM[:, 2]

# authored keys (character space): GRIP_KEYS place the blade BASE (the guard point; the palm
# centre hangs GRIP_TO_BASE below it along the blade), DIR_KEYS the blade direction
# (unit vectors, slerp-spaced with a hand-tuned turn profile). A heavy two-handed kesa-giri:
# the hands rise into a deep chamber beside the right shoulder while the hips/torso coil away
# (f3-13, slow — anticipation), then the uncoil fires: the blade rounds over the shoulder and
# whips down the wide diagonal with turn-rate and tip speed PEAKING exactly at the f16 contact
# crossing (edge leading), carries through to a forward-low follow-through (overshoot, the
# shoulder pulled), and wraps back up-left to ready. Frame 0 and the last frame reproduce the
# shipped procedural ready pose, so entering and leaving a clip does not pop.
GRIP_KEYS = [
    (0, [-.31, 1.09, .30]),
    (3, [-.34, 1.06, .30]), (6, [-.35, 1.16, .24]),
    (9, [-.35, 1.26, .20]), (12, [-.34, 1.34, .16]),
    (13, [-.34, 1.34, .16]),  # == f12: the chamber holds dead still across the state hand-off
    (14, [-.24, 1.50, .26]), (15, [-.12, 1.42, .44]),
    (16, [-.02, 1.34, .62]),  # hands cross face height on the diagonal
    (17, [.18, 1.18, .66]), (18, [.28, 1.06, .62]),
    (19, [.26, 1.00, .50]), (20, [.26, 1.00, .50]),  # == f19, in arm's reach: the brake bottoms out
    (22, [.28, .98, .55]), (24, [.20, 1.00, .52]),
    (27, [.02, 1.00, .48]), (30, [-.16, 1.02, .40]),
    (33, [-.27, 1.02, .32]), (36, [-.31, 1.09, .30]),
]
# unit blade directions: coil ready->chamber (42 deg, tip above the head — kesa cock), whip
# chamber->contact (137 deg, ~46 deg/frame flat so tip speed peaks AT f16), carry contact->follow
# (braking), settle follow->ready
DIR_KEYS = [
    (0, [-.3042, .8197, .4854]),
    (3, [-.3343, .8593, .3872]), (6, [-.3679, .8958, .2493]),
    (9, [-.4075, .9132, -.0032]), (12, [-.4202, .8804, -.2201]),
    (13, [-.4202, .8804, -.2201]),
    (14, [-.5062, .6589, .5564]), (15, [-.2796, .0452, .9590]),
    (16, [.0999, -.5793, .8090]),  # contact crossing: fastest frame
    (17, [.1804, -.4693, .8644]), (18, [.2378, -.3808, .8935]),
    (19, [.2758, -.3171, .9074]), (20, [.2758, -.3171, .9074]),  # == f19 at the hand-off
    (22, [.2451, -.1510, .9577]), (24, [.1382, .0836, .9869]),
    (27, [-.0371, .4201, .9067]), (30, [-.1951, .6764, .7103]),
    (33, [-.2790, .7898, .5462]), (36, [-.3042, .8197, .4854]),
]
ROOT_KEYS = [
    (0, [0, 0, 0]), (2, [0, -.01, -.02]), (6, [0, -.02, -.04]),
    (10, [-.02, -.04, -.06]), (13, [-.02, -.04, -.06]),
    (15, [0, -.07, .08]), (17, [.03, -.11, .28]), (18, [.03, -.11, .30]),
    (20, [.02, -.10, .28]), (24, [.01, -.05, .12]), (31, [0, 0, 0]), (36, [0, 0, 0]),
]
# per key-pair easing: the whip is authored frame-by-frame (linear spacing through the strike
# so the authored speed profile survives the bake); everything else smoothsteps
STRIKE_SPANS = {(13, 14), (14, 15), (15, 16), (16, 17), (17, 18), (18, 19)}

BODY_KEYS = {
    # staggered kinetic chain: the coil loads hips-then-torso through f12, the uncoil snaps
    # hips first (f15-17), torso whips through f17-21 and OVERSHOOTS before settling (the
    # heavy follow-through pull), the head counter-rotates to keep the eyes on the target
    "hips":   {"y": [(0, 0), (5, -4), (9, -14), (12, -20), (13, -20), (15, -6), (17, 14), (19, 18), (22, 14), (26, 8), (31, 3), (36, 0)]},
    "torso":  {"y": [(0, 0), (7, 10), (10, 24), (12, 30), (13, 31), (15, 22), (17, -26), (19, -34), (21, -36), (24, -28), (28, -16), (32, -6), (36, 0)],
               "x": [(0, 0), (10, 4), (12, 8), (15, 12), (17, 18), (19, 16), (24, 10), (31, 3), (36, 0)]},
    "head":   {"y": [(0, 0), (12, 10), (16, 5), (19, -2), (26, -4), (36, 0)]},
    "upperarm_L": {"x": [(0, -26), (9, -58), (16, -34), (26, -40), (36, -26)],
                   "z": [(0, 7), (9, 16), (16, 8), (36, 7)]},
    "forearm_L":  {"x": [(0, -54), (9, -86), (16, -62), (26, -62), (36, -54)]},
    # legs: start and end in the shipped duel-idle bend (thigh_R -18, thigh_L -2, shin 15.5, foot -5.5);
    # the root takes a ~30cm step INTO the cut (peak with the contact crossing, not after it):
    # the back leg loads through the coil, then the drive fires with the uncoil
    "thigh_R": {"x": [(0, -18), (6, -12), (12, -4), (16, 26), (19, 30), (24, 16), (30, 8), (36, -18)]},
    "thigh_L": {"x": [(0, -2), (12, -14), (16, -32), (20, -30), (26, -18), (36, -2)]},
    "shin_R":  {"x": [(0, 15.5), (12, 8), (16, 28), (19, 30), (28, 12), (36, 15.5)]},
    "shin_L":  {"x": [(0, 15.5), (12, 24), (16, 36), (22, 26), (30, 18), (36, 15.5)]},
    "foot_R":  {"x": [(0, -5.5), (16, -18), (24, -8), (36, -5.5)]},
    "foot_L":  {"x": [(0, -5.5), (12, -12), (16, -20), (24, -10), (36, -5.5)]},
}

# two-hand grip: seat of the left hand on the handle, elbow-lift poles per arm, and the
# slide-on / release windows
LEFT_GRIP_OFF = .16
POLE_R = (-1, -.55, -.22)
POLE_L = (.4, -.55, .8)

def grip_weight(f):
    """0 = free left hand, 1 = gripping the handle (f8-11 slides on, f26-30 lets go)."""
    return smooth((f - 8) / 3) * (1 - smooth((f - 26) / 4))

def track_value(keys, f, spans=()):
    """Piecewise-eased scalar track; pairs in `spans` interpolate linearly."""
    if f <= keys[0][0]:
        return keys[0][1]
    for (f0, v0), (f1, v1) in zip(keys, keys[1:]):
        if f <= f1:
            t = 0.0 if f1 == f0 else (f - f0) / (f1 - f0)
            if (f0, f1) not in spans:
                t = smooth(t)
            return v0 + (v1 - v0) * t
    return keys[-1][1]

def vec_track(keys, f, spans=()):
    return np.array([track_value([(a, float(b[i])) for a, b in keys], f, spans) for i in range(3)])

def body_rotation(part, f):
    axes = BODY_KEYS.get(part, {})
    return rxyz([track_value(axes.get(k, [(0, 0)]), f) for k in "xyz"])

# ---------------------------------------------------------------- right-arm IK (weapon_arm.h in numpy)
def aim_arm(S, E, W, grip_target, blade_dir, pole=(-1, -.55, -.22), palm_sign=1):
    """Torso-space rotations (upper, fore, hand) placing the palm centre at `grip_target` —
    WHICH IS SHOULDER-RELATIVE, exactly like weapon_arm::aim's `target` (blade.base −
    parent.point(S) pulled through inv.dir) — with the blade along `blade_dir`. palm_sign=-1
    wraps a second (left) hand around the handle from the far side; `pole` is the elbow-lift
    hint. S/E/W are used only for their differences (limb lengths, rest frames, rest palm)."""
    a = np.linalg.norm(E - S)
    b = np.linalg.norm(W - E)
    palm_len = .075
    base_dir = norm(blade_dir)
    grip = np.asarray(grip_target, float)
    # palmDir: as close to (+/-)forward as the grip plane allows (aim projects the swing vector)
    palm_dir = palm_sign * norm(np.cross(norm(np.cross(base_dir, [0, 0, 1])), base_dir))
    want_wrist = grip - palm_dir * palm_len
    reach_vec = want_wrist
    d = np.linalg.norm(reach_vec)
    aim_dir = reach_vec / max(d, 1e-6)
    down = norm(W - E)
    bend = frame(aim_dir, pole)
    dd = min(max(d, abs(a - b)), a + b)
    along = (dd * dd + (a - b) * (a + b)) / (2 * dd)
    height = np.sqrt(max(0.0, a * a - along * along))
    upper = bend @ np.array([along, height, 0.0])
    wrist = aim_dir * dd
    fore = wrist - upper
    hinge = bend @ np.array([0, 0, -1])
    U = frame(upper, hinge) @ inv_rot(frame(E - S, np.cross(E - S, [0, 0, 1])))
    F = frame(fore, hinge) @ inv_rot(frame(W - E, np.cross(W - E, [0, 0, 1])))
    rest_palm = frame(down, [0, 0, 1])
    # closed fist: fingers wrap across the blade, grip plane across the palm, thumb to the tip
    H = frame(palm_dir, norm(np.cross(palm_dir, base_dir))) @ inv_rot(rest_palm)
    return U, F, H

# ---------------------------------------------------------------- forward kinematics
def fk(R_local, root):
    """World rotation + joint position per part. Rest pivots are already character-space world
    positions (the engine maps a vertex as G_parent @ T(pivot) @ local @ T(-pivot)), so each
    joint's world point is its parent's world point rotated parent-first, and the root offset
    rides along as pure translation (the engine applies it through the body matrix)."""
    R_w, p_w, t_w = {}, {}, {}
    for n in SLOTS:
        p = PARENT[n]
        piv = PIVOT[n]
        if p is None:
            R_w[n] = R_local[n]
            p_w[n] = R_w[n] @ piv + root
        else:
            R_w[n] = R_w[p] @ R_local[n]
            p_w[n] = R_w[p] @ piv + t_w[p]
        t_w[n] = p_w[n] - R_w[n] @ piv
    return R_w, p_w

def parent_world_of(n, R_w, p_w):
    """World (R, point) of the part's parent chain root frame (identity for root parts)."""
    p = PARENT[n]
    if p is None:
        return np.eye(3), np.zeros(3)
    return R_w[p], p_w[p]

def sample(f):
    """Full-timeline frame f -> (R_local per slot, root, blade base/tip char space, diagnostics)."""
    # body joints (identity for the solved arm chains)
    R_local = {n: np.eye(3) for n in SLOTS}
    authored = {n: body_rotation(n, f) for n in BODY_KEYS}
    for n in BODY_KEYS:
        R_local[n] = authored[n]
    root = vec_track(ROOT_KEYS, f)

    # first pass FK for the torso chain (parent of both arms)
    R_w, p_w = fk(R_local, root)
    Rt, pt = R_w["torso"], p_w["torso"]
    inv_t = inv_rot(Rt)
    # weapon_arm::aim's exact frame mixing: pivots stay RAW (parent-frame constants), only the
    # targets are pulled into torso space via the inverse torso rotation
    t_t = pt - Rt @ PIVOT["torso"]  # translation part of the accumulated torso xf
    # right arm: blade base rides the authored guard path, direction the authored unit keys
    # (authored SEPARATELY, not derived tip-base, so the swing tangent — the edge — tracks the
    # cut through the contact crossing); the palm centre hangs GRIP_TO_BASE below the base
    # along the blade, and that is what the IK seats on the authored path
    S, E, W = PIVOT["upperarm_R"], PIVOT["forearm_R"], PIVOT["hand_R"]
    shoulder_world = Rt @ S + t_t
    dir_world = norm(vec_track(DIR_KEYS, f, STRIKE_SPANS))
    base_world = vec_track(GRIP_KEYS, f, STRIKE_SPANS)
    grip_world = base_world - dir_world * GRIP_TO_BASE
    palm_R_world = norm(np.cross(norm(np.cross(dir_world, [0, 0, 1])), dir_world))
    wrist_R_world = grip_world - palm_R_world * _PALM_LEN
    reach_R = max(0.0, np.linalg.norm(wrist_R_world - shoulder_world)
                  - (np.linalg.norm(E - S) + np.linalg.norm(W - E)))
    U_r, F_r, H_r = aim_arm(S, E, W, inv_t @ (grip_world - shoulder_world), inv_t @ dir_world, pole=POLE_R)
    # locals compose parent-first: forearm local rides under the upper arm, hand under the
    # forearm (weapon_arm stores inv(U)*F and inv(F)*palm for exactly this composition)
    R_local["upperarm_R"] = U_r
    R_local["forearm_R"] = inv_rot(U_r) @ F_r
    R_local["hand_R"] = inv_rot(F_r) @ H_r

    # left arm joins the handle for the cut: IK to the seat below the right grip, palm wrapped
    # from the far side (palm_sign -1), blended over the slide-on / release windows
    reach_deficit = 0.0
    w = grip_weight(f)
    if w > 0:
        SL, EL, WL = PIVOT["upperarm_L"], PIVOT["forearm_L"], PIVOT["hand_L"]
        seat_world = grip_world - dir_world * LEFT_GRIP_OFF
        shoulder_L_world = Rt @ SL + t_t
        palm_L_world = -norm(np.cross(norm(np.cross(dir_world, [0, 0, 1])), dir_world))
        wrist_L_world = seat_world - palm_L_world * _PALM_LEN
        arm_len = np.linalg.norm(EL - SL) + np.linalg.norm(WL - EL)
        reach_deficit = max(0.0, np.linalg.norm(wrist_L_world - shoulder_L_world) - arm_len)
        UL, FL, HL = aim_arm(SL, EL, WL, inv_t @ (seat_world - shoulder_L_world), inv_t @ dir_world,
                             pole=POLE_L, palm_sign=-1)
        # store proper locals (right-arm pattern): each frame rides under its parent
        L_UL, L_FL, L_HL = UL, inv_rot(UL) @ FL, inv_rot(FL) @ HL
        R_local["upperarm_L"] = R_of(slerp(quat_of(authored["upperarm_L"]), quat_of(L_UL), w))
        R_local["forearm_L"] = R_of(slerp(quat_of(authored["forearm_L"]), quat_of(L_FL), w))
        R_local["hand_L"] = R_of(slerp(quat_of(R_local["hand_L"]), quat_of(L_HL), w))

    # final FK with both solved arms; blade = hand palm frame (DIR_LOCAL rides the thumb line)
    R_w, p_w = fk(R_local, root)
    hand_R, hand_p = R_w["hand_R"], p_w["hand_R"]
    grip = hand_p + hand_R @ GRIP_LOCAL
    base = grip + norm(hand_R @ DIR_LOCAL) * GRIP_TO_BASE
    tip = base + norm(hand_R @ DIR_LOCAL) * BLADE_LEN

    diag = dict(wrist=hand_p, base=base, tip=tip, leftReach=reach_deficit, rightReach=reach_R)
    return R_local, root, base, tip, diag

def quat_from_two(a, b):
    v = np.cross(a, b)
    c = float(np.dot(a, b))
    if c < -0.99999:
        axis = np.cross(a, [1, 0, 0])
        if np.linalg.norm(axis) < 1e-6:
            axis = np.cross(a, [0, 0, 1])
        axis = axis / np.linalg.norm(axis)
        return np.array([0.0, *axis])
    q = np.array([1 + c, *v])
    return q / np.linalg.norm(q)

# ---------------------------------------------------------------- bake
def bake():
    frames = []
    for f in range(FRAMES):
        R_local, root, base, tip, diag = sample(f)
        frames.append((R_local, root, base, tip, diag))
    return frames

def fighter(v):
    """character space -> fighter space (mirror x)"""
    return np.array([-v[0], v[1], v[2]])

def write_header(frames, path):
    def rot9(R):
        # engine Mat4 is column-major (m[col*4+row]); loc[s] is a pure rotation
        return [float(R[r][c]) for c in range(3) for r in range(3)]

    lines = [
        "// GENERATED by tools/assets/combat_anim.py - edit the keyframes there, not here.",
        "// Baked attack clips for the rigid-part rigs: per frame, 15 slot rotations (9 floats each,",
        "// column-major 3x3 world rotation in character space, matching evalRig's loc[] contract),",
        "#pragma once",
        "namespace ash {",
        "",
        "struct CombatClipFrameData { float rot[15][9]; float root[3]; float blade[6]; };",
        "",
    ]
    segs = [("Windup", 0, WINDUP), ("Active", ACTIVE_AT, RECOVERY_AT), ("Recovery", RECOVERY_AT, FRAMES)]
    decls = []
    for name, a, b in segs:
        n = b - a
        lines.append(f"inline constexpr CombatClipFrameData kClipLight{name}[{n}] = {{")
        for f in range(a, b):
            R_local, root, base, tip, _ = frames[f]
            vals = []
            for i, part in enumerate(SLOTS):
                vals.extend(rot9(R_local[part]))
            vals += [root[0], root[1], root[2]]
            fb, ft = fighter(base), fighter(tip)
            vals += [fb[0], fb[1], fb[2], ft[0], ft[1], ft[2]]
            rows = ", ".join(f"{v:.5f}f" for v in vals)
            lines.append(f"    {{{rows}}},")
        lines.append("};")
        lines.append("")
        decls.append(f"kClipLight{name}")
    lines += [
        f"// segment offsets into the timeline: windup {WINDUP}, active {ACTIVE_AT}, recovery {RECOVERY_AT}",
        "inline constexpr int kClipLightFrames[3] = {%d, %d, %d};" % (WINDUP, ACTIVE, RECOVERY),
        "",
        "}  // namespace ash",
        "",
    ]
    with open(path, "w") as fh:
        fh.write("\n".join(lines))
    print(f"wrote {path} ({os.path.getsize(path)} bytes)")

def write_npz(frames, path):
    R = np.stack([[frames[f][0][n] for n in SLOTS] for f in range(FRAMES)])     # F x 15 x 3 x 3
    t = np.stack([frames[f][1] for f in range(FRAMES)])
    base = np.stack([frames[f][2] for f in range(FRAMES)])
    tip = np.stack([frames[f][3] for f in range(FRAMES)])
    np.savez_compressed(path, R=R, root=t, base=base, tip=tip,
                        slots=np.array(SLOTS), pivots=np.array([PIVOT[n] for n in SLOTS]),
                        segments=np.array([WINDUP, ACTIVE_AT, RECOVERY_AT, FRAMES]))
    print(f"wrote {path}")
    # plain-text twin for numpy-free consumers (Blender's bundled python has no numpy)
    txt = os.path.splitext(path)[0] + ".txt"
    with open(txt, "w") as fh:
        fh.write(f"N {FRAMES}\n")
        for f in range(FRAMES):
            R_local, root, base, tip, _ = frames[f]
            fh.write(f"R {root[0]:.6f} {root[1]:.6f} {root[2]:.6f}\n")
            for n in SLOTS:
                Rm = R_local[n]
                fh.write("S " + n + " " + " ".join(f"{Rm[r][c]:.6f}" for r in range(3) for c in range(3)) + "\n")
            fh.write("B " + " ".join(f"{v:.6f}" for v in (*base, *tip)) + "\n")
    print(f"wrote {txt}")

def report(frames):
    print("\n-- blade diagnostics (character space) --")
    print(" f  state     tip                       |tip|  tipY   speed  Rgap   Lgap   elbow_L")
    prev = None
    for f in range(FRAMES):
        R_local, root, base, tip, diag = frames[f]
        R_w, p_w = fk(R_local, root)
        eL = p_w["forearm_L"]
        state = "windup" if f < ACTIVE_AT else ("active" if f < RECOVERY_AT else "recovery")
        sp = np.linalg.norm(tip - prev) if prev is not None else 0
        prevTip, prevElbow = tip, p_w["forearm_L"]
        sp_e = np.linalg.norm(eL - prevElbow) if prevElbow is not None else 0
        prev = tip
        print(f"{f:2d}  {state:8s} ({tip[0]:6.2f},{tip[1]:5.2f},{tip[2]:5.2f})  {np.linalg.norm(tip):5.2f}  {tip[1]:5.2f}  {sp:5.2f}  {diag['rightReach']:.3f}  {diag['leftReach']:.3f}   ({eL[0]:5.2f},{eL[1]:5.2f},{eL[2]:5.2f}) {sp_e:.2f}")
    for a, b in ((ACTIVE_AT - 1, ACTIVE_AT), (RECOVERY_AT - 1, RECOVERY_AT)):
        d = np.linalg.norm(frames[b][3] - frames[a][3])
        print(f"boundary f{a}->f{b}: tip delta {d:.4f}")
    # handoff checks: frame 0 and last frame vs ready{} blade (fighter space)
    for f, label in ((0, "entry"), (FRAMES - 1, "exit")):
        _, _, base, tip, _ = frames[f]
        print(f"{label}: base_f {np.round(fighter(base), 3)} tip_f {np.round(fighter(tip), 3)}")
    print(f"ready guard_f {READY_GUARD}")

if __name__ == "__main__":
    frames = bake()
    write_header(frames, os.path.join(ROOT, "app/src/main/cpp/engine/combat_clips.h"))
    write_npz(frames, os.path.join(HERE, "combat_clips.npz"))
    report(frames)

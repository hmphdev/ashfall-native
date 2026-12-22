#!/usr/bin/env python3
"""Baked attack clips for the rigid-part duel rigs (the engine's loc[] contract).

One clip = per frame, per rig slot: a 3x3 world rotation in character space (+Z forward,
+X the character's left, sword side -X), a hips root offset, and the sword blade capsule
(fighter space: x mirrored, ready{} guard matches swordPose() bit for bit). Rotation-only
data composes for every character: evalRig applies each slot about its own pivot, so the
clips are pivot-independent; only the blade needs a reference skeleton (pivots averaged
from rig.json).

Authoring model: body joints take Euler keys (degrees). The blade follows authored guard
and direction tracks. Both arms are IK-solved onto the same handle through the cut, low
finish, and first part of the lift. The support hand blends back to the NPC's idle pose at
the very end; the first-person viewmodel keeps both hands on the grip.

Outputs (run anywhere; no bpy needed):
  app/src/main/cpp/engine/combat_clips.h   generated checked-in data
  tools/assets/combat_clips.npz            per-frame FK for preview_combat.py / blender_combat.py

Segments follow kAttacks (combat.cpp): light = windup 13, active 7, recovery 17 ticks at
60 fps; full timeline frames 0..36, split at 13 (active) and 20 (recovery). Heavy =
windup 25, active 9, recovery 27; frames 0..60, split at 25/34.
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
#   guard_f (.31, 1.32, .28), dir_f (sin yaw cosP, sinP, cos yaw cosP) with yaw .56 pitch .78
READY_GUARD = np.array([-.31, 1.32, .28])
READY_DIR = np.array([-np.sin(.56) * np.cos(.78), np.sin(.78), np.cos(.56) * np.cos(.78)])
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

# Kesa-giri (not overhead): the sword loads up at the sword-side shoulder, then cuts
# diagonally down across the front to a low left finish. Character space has the
# sword-side shoulder at -X. The guard travels with the body, not just the tip.
HEAVY_WINDUP, HEAVY_ACTIVE, HEAVY_RECOVERY = 25, 9, 27
GRIP_KEYS = [
    (0, READY_GUARD), (3, [-.30, 1.27, .26]), (6, [-.32, 1.30, .19]),
    (9, [-.33, 1.36, .13]), (12, [-.33, 1.38, .10]), (13, [-.33, 1.38, .10]),
    (14, [-.30, 1.39, .18]), (15, [-.18, 1.34, .36]), (16, [-.01, 1.27, .48]),
    (17, [.09, 1.15, .50]), (18, [.19, 1.05, .45]), (19, [.25, .99, .38]),
    (20, [.25, .99, .38]), (22, [.25, 1.00, .36]),  # weight settles before the pickup
    (24, [.23, 1.16, .34]), (26, [.17, 1.28, .35]),  # hands lift while the tip still hangs
    (30, [-.05, 1.19, .40]), (33, [-.24, 1.08, .34]), (36, READY_GUARD),
]
DIR_KEYS = [
    (0, READY_DIR), (3, [-.36, .80, .49]), (6, [-.42, .87, .32]),
    (9, [-.47, .89, .12]), (12, [-.47, .89, -.02]), (13, [-.47, .89, -.02]),
    # slice: the edge leads forward while the blade crosses, speed peaks mid-cut (f16)
    # and bleeds out into the low finish instead of stopping dead on the floor.
    (14, [-.38, .72, .38]), (15, [-.20, .45, .72]), (16, [.08, -.02, .90]),
    (17, [.30, -.30, .82]), (18, [.48, -.58, .58]), (19, [.55, -.75, .36]),
    (20, [.55, -.75, .36]), (22, [.52, -.77, .33]),
    (24, [.47, -.76, .44]), (26, [.30, -.68, .62]),
    (30, [.02, -.02, .94]), (33, [-.24, .55, .75]), (36, READY_DIR),
]
ROOT_KEYS = [
    (0, [0, 0, 0]), (4, [-.01, -.035, -.04]), (12, [-.035, -.055, -.06]),
    (13, [-.035, -.055, -.06]), (16, [0, -.075, .06]),
    (19, [.075, -.15, .20]), (22, [.075, -.16, .20]),
    (25, [.05, -.09, .13]), (31, [0, -.015, .025]), (36, [0, 0, 0]),
]

BODY_KEYS = {
    # Hips pull first; chest and shoulders follow the cut down and stay there as it settles.
    "hips":   {"y": [(0, 0), (6, 7), (12, 16), (13, 15), (16, -7), (19, -19), (22, -19), (29, -5), (36, 0)]},
    "torso":  {"y": [(0, 0), (8, 8), (12, 20), (14, 20), (17, -6), (19, -18), (22, -20), (29, -8), (36, 0)],
               "x": [(0, 0), (6, 7), (12, 0), (15, 6), (18, 20), (21, 28), (23, 28), (27, 13), (36, 0)],
               "z": [(0, 0), (12, 7), (16, 0), (20, -12), (23, -12), (28, -3), (36, 0)]},
    "head":   {"y": [(0, 0), (12, -18), (16, -4), (20, 24), (26, 14), (36, 0)],
               "x": [(0, 0), (18, -8), (22, -12), (29, -4), (36, 0)]},
    "upperarm_L": {"x": [(0, -26), (9, -58), (16, -34), (26, -40), (36, -26)],
                   "z": [(0, 7), (9, 16), (16, 8), (36, 7)]},
    "forearm_L":  {"x": [(0, -54), (9, -86), (16, -62), (26, -62), (36, -54)]},
    # Back leg bears the lift, front knee catches the cut, both straighten during the pickup.
    "thigh_R": {"x": [(0, -18), (7, -22), (12, -14), (16, -7), (20, 11), (23, 11), (29, -7), (36, -18)]},
    "thigh_L": {"x": [(0, -2), (12, -10), (16, -26), (20, -41), (23, -39), (29, -18), (36, -2)]},
    "shin_R":  {"x": [(0, 15.5), (12, 24), (16, 19), (20, 27), (23, 27), (30, 17), (36, 15.5)]},
    "shin_L":  {"x": [(0, 15.5), (12, 19), (16, 33), (20, 46), (23, 44), (30, 25), (36, 15.5)]},
    "foot_R":  {"x": [(0, -5.5), (12, -6), (20, -12), (23, -12), (36, -5.5)]},
    "foot_L":  {"x": [(0, -5.5), (12, -8), (20, -9), (23, -9), (36, -5.5)]},
}

# Overhead chop: the whole sword rises overhead and holds, then chops down the centre
# to a low finish. Same timing as the procedural Heavy DuelPose it replaces.
GRIP_KEYS_HEAVY = [
    (0, READY_GUARD), (6, [-.28, 1.30, .24]), (12, [-.24, 1.45, .17]),
    (18, [-.20, 1.66, .12]), (22, [-.19, 1.70, .10]), (26, [-.19, 1.70, .10]),
    (27, [-.18, 1.68, .16]), (28, [-.08, 1.38, .42]), (29, [-.16, 1.23, .54]),
    (30, [-.12, 1.09, .51]), (31, [-.10, .99, .50]), (32, [-.09, 1.00, .48]),
    (33, [-.08, .99, .48]), (34, [-.08, .99, .48]),  # low centre finish, held
    (38, [-.06, 1.00, .46]), (44, [-.12, 1.16, .40]), (50, [-.20, 1.22, .34]),
    (55, [-.27, 1.17, .31]), (60, READY_GUARD),
]
DIR_KEYS_HEAVY = [
    (0, READY_DIR), (6, [-.40, .82, .44]), (12, [-.30, .94, .18]),
    (18, [-.12, .98, -.08]), (22, [-.07, .98, -.18]), (25, [-.07, .98, -.20]),
    # fall: eased keys every frame through the chop, no single-frame teleport
    (26, [-.07, .95, .05]), (27, [-.07, .80, .45]), (28, [-.08, .55, .75]),
    (29, [-.10, .42, .82]), (30, [-.04, .12, .95]), (31, [.04, -.22, .95]),
    (32, [.09, -.48, .85]), (33, [.11, -.77, .63]), (34, [.11, -.77, .63]),
    (38, [.10, -.72, .65]), (44, [.02, -.30, .95]), (50, [-.18, .25, .95]),
    (55, [-.28, .60, .74]), (60, READY_DIR),
]
ROOT_KEYS_HEAVY = [
    (0, [0, 0, 0]), (12, [-.015, -.03, -.05]), (22, [-.03, -.05, -.07]),
    (25, [-.03, -.05, -.07]), (29, [0, -.07, .05]), (33, [.02, -.13, .16]),
    (36, [.02, -.14, .16]), (44, [.01, -.06, .09]), (52, [0, -.02, .03]),
    (60, [0, 0, 0]),
]
BODY_KEYS_HEAVY = {
    "hips":   {"y": [(0, 0), (14, 6), (22, 16), (26, 16), (29, -4), (34, -16), (40, -16), (52, -4), (60, 0)],
               "x": [(0, 0), (22, 8), (26, 8), (34, 16), (44, 6), (60, 0)]},
    "torso":  {"y": [(0, 0), (18, 10), (22, 22), (26, 22), (30, -6), (34, -18), (40, -18), (50, -6), (60, 0)],
               "x": [(0, 0), (12, 10), (22, 18), (26, 18), (30, 26), (34, 30), (42, 14), (60, 0)],
               "z": [(0, 0), (22, 8), (26, 8), (30, -6), (34, -10), (50, -3), (60, 0)]},
    "head":   {"y": [(0, 0), (22, -10), (26, -10), (34, 10), (60, 0)],
               "x": [(0, 0), (30, -6), (36, -10), (60, 0)]},
    "upperarm_L": {"x": [(0, -26), (18, -45), (30, -38), (60, -26)],
                   "z": [(0, 7), (18, 12), (60, 7)]},
    "forearm_L":  {"x": [(0, -54), (18, -70), (30, -60), (60, -54)]},
    "thigh_R": {"x": [(0, -18), (14, -24), (25, -14), (30, -6), (34, 8), (40, 8), (52, -6), (60, -18)]},
    "thigh_L": {"x": [(0, -2), (18, -12), (25, -8), (30, -22), (34, -34), (40, -32), (52, -14), (60, -2)]},
    "shin_R":  {"x": [(0, 15.5), (25, 22), (34, 26), (52, 17), (60, 15.5)]},
    "shin_L":  {"x": [(0, 15.5), (25, 18), (30, 30), (34, 42), (40, 40), (52, 22), (60, 15.5)]},
    "foot_R":  {"x": [(0, -5.5), (25, -6), (34, -11), (60, -5.5)]},
    "foot_L":  {"x": [(0, -5.5), (25, -7), (34, -9), (60, -5.5)]},
}

# two-hand grip: seat of the left hand on the handle, elbow-lift poles per arm, and the
# slide-on / release windows
LEFT_GRIP_OFF = .16
POLE_R = (-1, -.55, -.22)
POLE_L = (.4, -.55, .8)

def grip_weight(f):
    return smooth((f - 2) / 6) * (1 - smooth((f - 31) / 5))

def grip_weight_heavy(f):
    return smooth((f - 3) / 8) * (1 - smooth((f - 50) / 8))

def track_value(keys, f):
    """Monotone cubic: carry speed between keys without overshooting holds or reversals."""
    def tangent(i):
        if i == 0 or i == len(keys) - 1:
            return 0.0
        (fa, a), (fb, b), (fc, c) = keys[i - 1:i + 2]
        da, db = (b - a) / (fb - fa), (c - b) / (fc - fb)
        if da * db <= 0:
            return 0.0
        wa, wb = (fb - fa) + 2 * (fc - fb), 2 * (fb - fa) + (fc - fb)
        return (wa + wb) / (wa / da + wb / db)

    if f <= keys[0][0]:
        return keys[0][1]
    for i, ((f0, v0), (f1, v1)) in enumerate(zip(keys, keys[1:])):
        if f <= f1:
            dt = f1 - f0
            t = (f - f0) / dt
            return (v0 + (v1 - v0) * smooth(t) + dt * t * (1 - t) *
                    ((1 - t) * tangent(i) - t * tangent(i + 1)))
    return keys[-1][1]

def vec_track(keys, f):
    return np.array([track_value([(a, float(b[i])) for a, b in keys], f) for i in range(3)])

def body_rotation(part, f, body_keys=None):
    axes = (body_keys or BODY_KEYS).get(part, {})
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

CLIPS = {
    "light": dict(windup=WINDUP, active=ACTIVE, recovery=RECOVERY,
                  grip=GRIP_KEYS, dir=DIR_KEYS, root=ROOT_KEYS, body=BODY_KEYS,
                  gripw=grip_weight),
    "heavy": dict(windup=HEAVY_WINDUP, active=HEAVY_ACTIVE, recovery=HEAVY_RECOVERY,
                  grip=GRIP_KEYS_HEAVY, dir=DIR_KEYS_HEAVY, root=ROOT_KEYS_HEAVY,
                  body=BODY_KEYS_HEAVY, gripw=grip_weight_heavy),
}

def sample(f, clip="light"):
    """Full-timeline frame f -> (R_local per slot, root, blade base/tip char space, diagnostics)."""
    spec = CLIPS[clip]
    # body joints (identity for the solved arm chains)
    R_local = {n: np.eye(3) for n in SLOTS}
    authored = {n: body_rotation(n, f, spec["body"]) for n in spec["body"]}
    for n in spec["body"]:
        R_local[n] = authored[n]
    root = vec_track(spec["root"], f)

    # first pass FK for the torso chain (parent of both arms)
    R_w, p_w = fk(R_local, root)
    Rt, pt = R_w["torso"], p_w["torso"]
    inv_t = inv_rot(Rt)
    # weapon_arm::aim's exact frame mixing: pivots stay RAW (parent-frame constants), only the
    # targets are pulled into torso space via the inverse torso rotation
    t_t = pt - Rt @ PIVOT["torso"]  # translation part of the accumulated torso xf
    # The palm sits below the guard along the blade axis. Match the IK palm projection
    # here when measuring reach: its forward hint is torso-forward, not world-forward.
    S, E, W = PIVOT["upperarm_R"], PIVOT["forearm_R"], PIVOT["hand_R"]
    shoulder_world = Rt @ S + t_t
    dir_world = norm(vec_track(spec["dir"], f))
    base_world = vec_track(spec["grip"], f)
    grip_world = base_world - dir_world * GRIP_TO_BASE
    palm_R_world = norm(np.cross(norm(np.cross(dir_world, Rt[:, 2])), dir_world))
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
    w = spec["gripw"](f)
    if w > 0:
        SL, EL, WL = PIVOT["upperarm_L"], PIVOT["forearm_L"], PIVOT["hand_L"]
        seat_world = grip_world - dir_world * LEFT_GRIP_OFF
        shoulder_L_world = Rt @ SL + t_t
        palm_L_world = -palm_R_world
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
def bake(clip="light"):
    spec = CLIPS[clip]
    n = spec["windup"] + spec["active"] + spec["recovery"]
    frames = []
    for f in range(n):
        R_local, root, base, tip, diag = sample(f, clip)
        frames.append((R_local, root, base, tip, diag))
    return frames

def bake_all():
    return {name: bake(name) for name in CLIPS}

def fighter(v):
    """character space -> fighter space (mirror x)"""
    return np.array([-v[0], v[1], v[2]])

def write_header(all_frames, path):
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
    decls = []
    for clip in ("light", "heavy"):
        spec = CLIPS[clip]
        frames = all_frames[clip]
        w, a, r = spec["windup"], spec["active"], spec["recovery"]
        total = w + a + r
        title = clip.capitalize()
        segs = [("Windup", 0, w), ("Active", w, w + a), ("Recovery", w + a, total)]
        for name, lo, hi in segs:
            n = hi - lo
            lines.append(f"inline constexpr CombatClipFrameData kClip{title}{name}[{n}] = {{")
            for f in range(lo, hi):
                R_local, root, base, tip, _ = frames[f]
                vals = []
                for i, part in enumerate(SLOTS):
                    vals.extend(rot9(R_local[part]))
                vals += [root[0], root[1], root[2]]
                fb, ft = fighter(base), fighter(tip)
                vals += [fb[0], fb[1], fb[2], ft[0], ft[1], ft[2]]
                row = ", ".join(f"{v:.5f}f" for v in vals)
                lines.append(f"    {{{row}}},")
            lines.append("};")
            lines.append("")
            decls.append(f"kClip{title}{name}")
        lines += [
            f"// segment offsets into the timeline: windup {w}, active {w}, recovery {w + a}",
            f"inline constexpr int kClip{title}Frames[3] = {{ {w}, {a}, {r} }};",
            "",
        ]
    lines += [
        "}  // namespace ash",
        "",
    ]
    with open(path, "w") as fh:
        fh.write("\n".join(lines))
    print(f"wrote {path} ({os.path.getsize(path)} bytes)")

def write_npz(all_frames, path):
    # light stays the default R/root/base/tip for existing preview/Blender consumers;
    # heavy gets its own prefixed arrays alongside.
    frames = all_frames["light"]
    R = np.stack([[frames[f][0][n] for n in SLOTS] for f in range(len(frames))])
    t = np.stack([frames[f][1] for f in range(len(frames))])
    base = np.stack([frames[f][2] for f in range(len(frames))])
    tip = np.stack([frames[f][3] for f in range(len(frames))])
    heavy = all_frames["heavy"]
    Rh = np.stack([[heavy[f][0][n] for n in SLOTS] for f in range(len(heavy))])
    th = np.stack([heavy[f][1] for f in range(len(heavy))])
    bh = np.stack([heavy[f][2] for f in range(len(heavy))])
    tph = np.stack([heavy[f][3] for f in range(len(heavy))])
    np.savez_compressed(path, R=R, root=t, base=base, tip=tip,
                        R_heavy=Rh, root_heavy=th, base_heavy=bh, tip_heavy=tph,
                        slots=np.array(SLOTS), pivots=np.array([PIVOT[n] for n in SLOTS]),
                        segments=np.array([WINDUP, ACTIVE_AT, RECOVERY_AT, FRAMES]),
                        segments_heavy=np.array([HEAVY_WINDUP, HEAVY_WINDUP + HEAVY_ACTIVE,
                                                 HEAVY_WINDUP + HEAVY_ACTIVE,
                                                 HEAVY_WINDUP + HEAVY_ACTIVE + HEAVY_RECOVERY]))
    print(f"wrote {path}")
    # plain-text twin for numpy-free consumers (Blender's bundled python has no numpy):
    # light frames first, then a heavy block under its own header line.
    txt = os.path.splitext(path)[0] + ".txt"
    with open(txt, "w") as fh:
        fh.write(f"N {len(frames)}\n")
        for f in range(len(frames)):
            R_local, root, b, tp, _ = frames[f]
            fh.write(f"R {root[0]:.6f} {root[1]:.6f} {root[2]:.6f}\n")
            for n in SLOTS:
                Rm = R_local[n]
                fh.write("S " + n + " " + " ".join(f"{Rm[r][c]:.6f}" for r in range(3) for c in range(3)) + "\n")
            fh.write("B " + " ".join(f"{v:.6f}" for v in (*b, *tp)) + "\n")
        fh.write(f"N_HEAVY {len(heavy)}\n")
        for f in range(len(heavy)):
            R_local, root, b, tp, _ = heavy[f]
            fh.write(f"R {root[0]:.6f} {root[1]:.6f} {root[2]:.6f}\n")
            for n in SLOTS:
                Rm = R_local[n]
                fh.write("S " + n + " " + " ".join(f"{Rm[r][c]:.6f}" for r in range(3) for c in range(3)) + "\n")
            fh.write("B " + " ".join(f"{v:.6f}" for v in (*b, *tp)) + "\n")
    print(f"wrote {txt}")

def report(frames, clip="light"):
    spec = CLIPS[clip]
    w, a, r = spec["windup"], spec["active"], spec["recovery"]
    total = w + a + r
    at, rt = w, w + a
    print(f"\n-- blade diagnostics ({clip}, character space) --")
    print(" f  state     tip                       |tip|  tipY   speed  Rgap   Lgap   elbow_L")
    prev = prev_elbow = None
    for f in range(total):
        R_local, root, base, tip, diag = frames[f]
        R_w, p_w = fk(R_local, root)
        eL = p_w["forearm_L"]
        state = "windup" if f < at else ("active" if f < rt else "recovery")
        sp = np.linalg.norm(tip - prev) if prev is not None else 0
        sp_e = np.linalg.norm(eL - prev_elbow) if prev_elbow is not None else 0
        prev, prev_elbow = tip, eL
        print(f"{f:2d}  {state:8s} ({tip[0]:6.2f},{tip[1]:5.2f},{tip[2]:5.2f})  {np.linalg.norm(tip):5.2f}  {tip[1]:5.2f}  {sp:5.2f}  {diag['rightReach']:.3f}  {diag['leftReach']:.3f}   ({eL[0]:5.2f},{eL[1]:5.2f},{eL[2]:5.2f}) {sp_e:.2f}")
    for x, y in ((at - 1, at), (rt - 1, rt)):
        d = np.linalg.norm(frames[y][3] - frames[x][3])
        print(f"boundary f{x}->f{y}: tip delta {d:.4f}")
    # handoff checks: frame 0 and last frame vs ready{} blade (fighter space)
    for f, label in ((0, "entry"), (total - 1, "exit")):
        _, _, base, tip, _ = frames[f]
        print(f"{label}: base_f {np.round(fighter(base), 3)} tip_f {np.round(fighter(tip), 3)}")
    print(f"ready guard_f {READY_GUARD}")

if __name__ == "__main__":
    all_frames = bake_all()
    write_header(all_frames, os.path.join(ROOT, "app/src/main/cpp/engine/combat_clips.h"))
    write_npz(all_frames, os.path.join(HERE, "combat_clips.npz"))
    for clip in ("light", "heavy"):
        report(all_frames[clip], clip)

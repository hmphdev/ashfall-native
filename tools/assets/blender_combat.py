#!/usr/bin/env python3
"""Blender (bpy) authoring + bake for the combat swings (light + heavy) — runs INSIDE Blender.

This script *is* the authoring tool (no numpy anywhere: Blender's bundled Python has none):

- The swing solver (Euler body tracks, monotone-cubic grip/direction/root tracks, two-hand
  2-bone IK onto the handle, FK) is pure-stdlib math below, ported 1:1 from the old numpy
  combat_anim.py, so a keyframe edit here reproduces the shipped clips bit-for-bit.
- It builds an armature at the rig pivots (tools/assets/rig.py contract, averaged from
  rig.json), keys each clip frame-by-frame as quaternion pose keys (linear, 60 fps) into
  Blender actions `LightSwing` / `HeavySwing`, and keys a blade mesh onto the baked capsule.
  Open the .blend and scrub / retime the swing in the GUI.
- Export mode also writes the engine data from the same baked frames:
    app/src/main/cpp/engine/combat_clips.h   (checked-in generated header)
    tools/assets/combat_clips.npz / .txt      (preview_combat.py / debug consumers)

Runs in CI only (BLENDER_CI_RENDERING.md: never run Blender locally):

    blender -b --factory-startup --python-exit-code 1 -P tools/assets/blender_combat.py -- \
        --blend out/combat_light.blend

Export-only (plain python3, no Blender needed — used to check the header by hand):

    python3 tools/assets/blender_combat.py --export-only
"""

import argparse
import json
import math
import os
import struct
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

# ------------------------------------------------------------------ small linalg
# Pure python 3-tuples / 3x3 row-tuples; mirrors combat_anim.py exactly (incl. its
# quat_of branch choices) so baked values match the numpy original to ~1e-14.
def norm(v):
    l = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    return (v[0] / l, v[1] / l, v[2] / l)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def add(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def mul(a, s):
    return (a[0] * s, a[1] * s, a[2] * s)


def length(v):
    return math.sqrt(dot(v, v))


def col(M, j):
    return (M[0][j], M[1][j], M[2][j])


def mv(M, v):
    return (M[0][0] * v[0] + M[0][1] * v[1] + M[0][2] * v[2],
            M[1][0] * v[0] + M[1][1] * v[1] + M[1][2] * v[2],
            M[2][0] * v[0] + M[2][1] * v[1] + M[2][2] * v[2])


def mm(A, B):
    return tuple(tuple(A[i][0] * B[0][j] + A[i][1] * B[1][j] + A[i][2] * B[2][j]
                       for j in range(3)) for i in range(3))


def mt(A):
    return ((A[0][0], A[1][0], A[2][0]), (A[0][1], A[1][1], A[2][1]), (A[0][2], A[1][2], A[2][2]))


I3 = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0))


def rmat(axis, deg):
    a = norm(axis)
    t = math.radians(deg)
    c, s = math.cos(t), math.sin(t)
    C = 1 - c
    x, y, z = a
    return ((c + x * x * C, x * y * C - z * s, x * z * C + y * s),
            (y * x * C + z * s, c + y * y * C, y * z * C - x * s),
            (z * x * C - y * s, z * y * C + x * s, c + z * z * C))


def rxyz(d):
    """Extrinsic XYZ euler: world X first, then Y, then Z."""
    return mm(mm(rmat((0, 0, 1), d[2]), rmat((0, 1, 0), d[1])), rmat((1, 0, 0), d[0]))


def norm4(q):
    l = math.sqrt(sum(x * x for x in q))
    return (q[0] / l, q[1] / l, q[2] / l, q[3] / l)


def quat_of(R):
    t = R[0][0] + R[1][1] + R[2][2]
    if t > 0:
        s = math.sqrt(t + 1.0) * 2
        w = .25 * s
        x, y, z = (R[2][1] - R[1][2]) / s, (R[0][2] - R[2][0]) / s, (R[1][0] - R[0][1]) / s
    elif R[0][0] > R[1][1] and R[0][0] > R[2][2]:
        s = math.sqrt(1 + R[0][0] - R[1][1] - R[2][2]) * 2
        w, x, y, z = (R[2][1] - R[1][2]) / s, .25 * s, (R[0][1] + R[1][0]) / s, (R[0][2] + R[2][0]) / s
    elif R[1][1] > R[2][2]:
        s = math.sqrt(1 + R[1][1] - R[0][0] - R[2][2]) * 2
        w, x, y, z = (R[0][2] - R[2][0]) / s, (R[1][0] + R[0][1]) / s, .25 * s, (R[1][2] + R[2][1]) / s
    else:
        s = math.sqrt(1 + R[2][2] - R[0][0] - R[1][1]) * 2
        w, x, y, z = (R[1][0] - R[0][1]) / s, (R[0][2] + R[2][0]) / s, (R[1][2] + R[2][1]) / s, .25 * s
    return norm4((w, x, y, z))


def R_of(q):
    w, x, y, z = norm4(q)
    return ((1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)),
            (2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)),
            (2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)))


def slerp(qa, qb, t):
    d = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3]
    if d < 0:
        qb = (-qb[0], -qb[1], -qb[2], -qb[3])
        d = -d
    if d > .9995:
        return norm4(tuple(qa[i] + t * (qb[i] - qa[i]) for i in range(4)))
    th = math.acos(max(-1.0, min(1.0, d)))
    s = math.sin(th)
    return norm4(tuple((math.sin((1 - t) * th) * qa[i] + math.sin(t * th) * qb[i]) / s
                       for i in range(4)))


def smooth(t):
    t = min(max(t, 0.0), 1.0)
    return t * t * (3 - 2 * t)


def frame(x, y_hint):
    """Orthonormal frame with X along x, Y as close to y_hint as possible (weapon_arm.h frame())."""
    x = norm(x)
    z = cross(x, tuple(y_hint))
    if dot(z, z) < 1e-8:
        z = cross(x, (0, 1, 0) if abs(x[1]) < .8 else (1, 0, 0))
    z = norm(z)
    y = cross(z, x)
    return ((x[0], y[0], z[0]), (x[1], y[1], z[1]), (x[2], y[2], z[2]))  # columns are the axes


def fighter(v):
    """character space -> fighter space (mirror x)"""
    return (-v[0], v[1], v[2])


# ------------------------------------------------------------------ reference skeleton
SLOTS = ["hips", "torso", "head", "upperarm_L", "forearm_L", "hand_L",
         "upperarm_R", "forearm_R", "hand_R", "thigh_L", "shin_L", "foot_L",
         "thigh_R", "shin_R", "foot_R"]
PARENT = {"hips": None, "torso": "hips", "head": "torso",
          "upperarm_L": "torso", "forearm_L": "upperarm_L", "hand_L": "forearm_L",
          "upperarm_R": "torso", "forearm_R": "upperarm_R", "hand_R": "forearm_R",
          "thigh_L": "hips", "shin_L": "thigh_L", "foot_L": "shin_L",
          "thigh_R": "hips", "shin_R": "thigh_R", "foot_R": "shin_R"}


def avg_pivots(rig_json):
    acc = {}
    with open(rig_json) as fh:
        data = json.load(fh)
    for entry in data.values():
        d = {p["name"]: p["pivot"] for p in entry["parts"]}
        if all(n in d for n in SLOTS):
            for n in SLOTS:
                acc.setdefault(n, []).append(d[n])
    return {n: tuple(sum(float(v[i]) for v in vs) / len(vs) for i in range(3))
            for n, vs in acc.items()}


PIVOT = avg_pivots(os.path.join(ROOT, "app/src/main/assets/rig.json"))

# ------------------------------------------------------------------ the clip timeline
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
READY_GUARD = (-.31, 1.32, .28)
READY_DIR = norm((-math.sin(.56) * math.cos(.78), math.sin(.78), math.cos(.56) * math.cos(.78)))
READY_TIP = tuple(READY_GUARD[i] + READY_DIR[i] * BLADE_LEN for i in range(3))

# rest palm frame from the raw forearm direction (constant — pivots never rotate)
_DOWN = norm(sub(PIVOT["hand_R"], PIVOT["forearm_R"]))
_REST_PALM = frame(_DOWN, (0, 0, 1))
GRIP_LOCAL = mul(col(_REST_PALM, 0), _PALM_LEN)
DIR_LOCAL = mul(col(_REST_PALM, 2), -1.0)

# Kesa-giri (not overhead): the sword loads up at the sword-side shoulder, then cuts
# diagonally down across the front to a low left finish. Character space has the
# sword-side shoulder at -X. The guard travels with the body, not just the tip.
HEAVY_WINDUP, HEAVY_ACTIVE, HEAVY_RECOVERY = 25, 9, 27
GRIP_KEYS = [
    (0, READY_GUARD), (3, [-.30, 1.27, .26]), (6, [-.32, 1.30, .19]),
    (9, [-.33, 1.36, .13]), (12, [-.33, 1.38, .10]), (13, [-.33, 1.38, .10]),
    # asymmetric ease-in snap: the hands creep out of the chamber (f14-15), accelerate
    # through contact (f16-17), brake into the finish (f19), overshoot in the
    # follow-through (f20) and rebound (f21) before the pickup.
    (14, [-.32, 1.38, .14]), (15, [-.27, 1.36, .24]), (16, [-.12, 1.30, .44]),
    (17, [.05, 1.20, .50]), (18, [.19, 1.06, .46]), (19, [.25, .99, .38]),
    (20, [.27, .95, .35]), (21, [.26, .98, .37]), (22, [.24, 1.01, .35]),
    (24, [.23, 1.16, .34]), (26, [.17, 1.28, .35]),  # hands lift while the tip still hangs
    (30, [-.05, 1.19, .40]), (33, [-.24, 1.08, .34]), (36, READY_GUARD),
]
DIR_KEYS = [
    (0, READY_DIR), (3, [-.36, .80, .49]), (6, [-.42, .87, .32]),
    (9, [-.47, .89, .12]), (12, [-.47, .89, -.02]), (13, [-.47, .89, -.02]),
    # wrist lag: the blade trails the hands out of the chamber, whips through contact
    # (f17), is still travelling at the active end (f19) and only reaches the floor in
    # the follow-through (f20), then settles back off it.
    (14, [-.46, .89, .04]), (15, [-.40, .80, .26]), (16, [-.18, .45, .82]),
    (17, [.00, .18, .88]), (18, [.30, -.32, .80]), (19, [.52, -.72, .40]),
    (20, [.58, -.72, .30]), (21, [.54, -.70, .36]), (22, [.50, -.74, .42]),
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
    # off-hand drop: the left hand leaves the handle as the cut peaks (grip_weight
    # releases at f31-36 in the timeline; GAME frames end at f19/20) and falls away
    # down-back through the finish instead of riding the blade to the floor.
    "upperarm_L": {"x": [(0, -26), (9, -58), (16, -34), (19, -18), (22, -8), (26, -34), (30, -28), (36, -26)],
                   "z": [(0, 7), (9, 16), (16, 8), (19, 22), (22, 30), (26, 18), (36, 7)]},
    "forearm_L":  {"x": [(0, -54), (9, -86), (16, -62), (19, -38), (22, -26), (26, -52), (36, -54)]},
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
    # diagonal chop, not straight down the centre: the hands drive down-left out of
    # the overhead chamber, creep (.26-.27), snap through contact (.28-.31), brake
    # into a low-left finish, overshoot a frame further (f35) and rebound (f36).
    (26.5, [-.19, 1.69, .13]), (27, [-.17, 1.66, .24]), (28, [-.10, 1.50, .40]),
    (29, [-.01, 1.33, .50]), (30, [.06, 1.16, .52]), (31, [.10, 1.03, .50]),
    (32, [.13, .97, .47]), (33, [.14, .95, .45]), (34, [.14, .95, .45]),
    (35, [.15, .99, .43]), (36, [.13, .96, .45]),
    (38, [.10, .99, .46]), (44, [.02, 1.12, .42]), (50, [-.14, 1.22, .35]),
    (55, [-.24, 1.17, .31]), (60, READY_GUARD),
]
DIR_KEYS_HEAVY = [
    (0, READY_DIR), (6, [-.40, .82, .44]), (12, [-.30, .94, .18]),
    (18, [-.12, .98, -.08]), (22, [-.07, .98, -.18]), (25, [-.07, .98, -.20]),
    # wrist lag + diagonal: the edge trails the hands out of the chamber and swings
    # across the body (right -> centre -> left) as it falls to a low-left finish.
    (26, [-.07, .97, -.06]), (27, [-.08, .88, .30]), (28, [-.09, .66, .62]),
    (29, [-.08, .48, .80]), (30, [-.04, .22, .92]), (31, [.02, -.08, .94]),
    (32, [.08, -.34, .90]), (33, [.13, -.56, .80]), (34, [.20, -.70, .62]),
    (35, [.26, -.62, .48]), (36, [.21, -.69, .60]),
    (38, [.14, -.68, .66]), (44, [.02, -.30, .95]), (50, [-.18, .25, .95]),
    (55, [-.28, .60, .74]), (60, READY_DIR),
]
ROOT_KEYS_HEAVY = [
    (0, [0, 0, 0]), (12, [-.015, -.03, -.05]), (22, [-.03, -.05, -.07]),
    (25, [-.03, -.05, -.07]), (29, [-.01, -.07, .05]), (33, [-.02, -.13, .16]),
    (35, [-.03, -.14, .17]), (36, [-.02, -.14, .16]), (44, [.01, -.06, .09]),
    (52, [0, -.02, .03]),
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
    # off-hand drop: leaves the handle as the chop peaks and trails down-back while
    # the sword hand drives through the low-left finish.
    "upperarm_L": {"x": [(0, -26), (18, -45), (30, -38), (33, -22), (36, -8), (44, -26), (60, -26)],
                   "z": [(0, 7), (18, 12), (30, 12), (33, 24), (36, 30), (44, 16), (60, 7)]},
    "forearm_L":  {"x": [(0, -54), (18, -70), (30, -60), (33, -42), (36, -28), (44, -48), (60, -54)]},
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
    # slide-on from f2; release inside the cut (f17-19) so the authored off-hand drop
    # carries the arm away as the blade finishes, instead of the hand riding the finish.
    return smooth((f - 2) / 6) * (1 - smooth((f - 17) / 2.5))


def grip_weight_heavy(f):
    # release at the chop's peak (f30-33), long before the pickup.
    return smooth((f - 3) / 8) * (1 - smooth((f - 30) / 3))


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
    return tuple(track_value([(a, float(b[i])) for a, b in keys], f) for i in range(3))


def body_rotation(part, f, body_keys=None):
    axes = (body_keys or BODY_KEYS).get(part, {})
    return rxyz([track_value(axes.get(k, [(0, 0)]), f) for k in "xyz"])


# ------------------------------------------------------------------ right-arm IK (weapon_arm.h port)
def aim_arm(S, E, W, grip_target, blade_dir, pole=POLE_R, palm_sign=1):
    """Torso-space rotations (upper, fore, hand) placing the palm centre at `grip_target` —
    WHICH IS SHOULDER-RELATIVE, exactly like weapon_arm::aim's `target` (blade.base −
    parent.point(S) pulled through inv.dir) — with the blade along `blade_dir`. palm_sign=-1
    wraps a second (left) hand around the handle from the far side; `pole` is the elbow-lift
    hint. S/E/W are used only for their differences (limb lengths, rest frames, rest palm)."""
    a = length(sub(E, S))
    b = length(sub(W, E))
    palm_len = .075
    base_dir = norm(blade_dir)
    grip = tuple(grip_target)
    # palmDir: as close to (+/-)forward as the grip plane allows (aim projects the swing vector)
    palm_dir = mul(norm(cross(norm(cross(base_dir, (0, 0, 1))), base_dir)), palm_sign)
    want_wrist = sub(grip, mul(palm_dir, palm_len))
    reach_vec = want_wrist
    d = length(reach_vec)
    aim_dir = mul(reach_vec, 1.0 / max(d, 1e-6))
    down = norm(sub(W, E))
    bend = frame(aim_dir, pole)
    dd = min(max(d, abs(a - b)), a + b)
    along = (dd * dd + (a - b) * (a + b)) / (2 * dd)
    height = math.sqrt(max(0.0, a * a - along * along))
    upper = mv(bend, (along, height, 0.0))
    wrist = mul(aim_dir, dd)
    fore = sub(wrist, upper)
    hinge = mv(bend, (0, 0, -1))
    U = mm(frame(upper, hinge), mt(frame(sub(E, S), cross(sub(E, S), (0, 0, 1)))))
    F = mm(frame(fore, hinge), mt(frame(sub(W, E), cross(sub(W, E), (0, 0, 1)))))
    rest_palm = frame(down, (0, 0, 1))
    # closed fist: fingers wrap across the blade, grip plane across the palm, thumb to the tip
    H = mm(frame(palm_dir, norm(cross(palm_dir, base_dir))), mt(rest_palm))
    return U, F, H


# ------------------------------------------------------------------ forward kinematics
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
            p_w[n] = add(mv(R_w[n], piv), root)
        else:
            R_w[n] = mm(R_w[p], R_local[n])
            p_w[n] = add(mv(R_w[p], piv), t_w[p])
        t_w[n] = sub(p_w[n], mv(R_w[n], piv))
    return R_w, p_w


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
    R_local = {n: I3 for n in SLOTS}
    authored = {n: body_rotation(n, f, spec["body"]) for n in spec["body"]}
    for n in spec["body"]:
        R_local[n] = authored[n]
    root = vec_track(spec["root"], f)

    # first pass FK for the torso chain (parent of both arms)
    R_w, p_w = fk(R_local, root)
    Rt, pt = R_w["torso"], p_w["torso"]
    inv_t = mt(Rt)
    # weapon_arm::aim's exact frame mixing: pivots stay RAW (parent-frame constants), only the
    # targets are pulled into torso space via the inverse torso rotation
    t_t = sub(pt, mv(Rt, PIVOT["torso"]))  # translation part of the accumulated torso xf
    # The palm sits below the guard along the blade axis. Match the IK palm projection
    # here when measuring reach: its forward hint is torso-forward, not world-forward.
    S, E, W = PIVOT["upperarm_R"], PIVOT["forearm_R"], PIVOT["hand_R"]
    shoulder_world = add(mv(Rt, S), t_t)
    dir_world = norm(vec_track(spec["dir"], f))
    base_world = vec_track(spec["grip"], f)
    grip_world = sub(base_world, mul(dir_world, GRIP_TO_BASE))
    palm_R_world = norm(cross(norm(cross(dir_world, col(Rt, 2))), dir_world))
    wrist_R_world = sub(grip_world, mul(palm_R_world, _PALM_LEN))
    reach_R = max(0.0, length(sub(wrist_R_world, shoulder_world))
                  - (length(sub(E, S)) + length(sub(W, E))))
    U_r, F_r, H_r = aim_arm(S, E, W, mv(inv_t, sub(grip_world, shoulder_world)),
                            mv(inv_t, dir_world), pole=POLE_R)
    # locals compose parent-first: forearm local rides under the upper arm, hand under the
    # forearm (weapon_arm stores inv(U)*F and inv(F)*palm for exactly this composition)
    R_local["upperarm_R"] = U_r
    R_local["forearm_R"] = mm(mt(U_r), F_r)
    R_local["hand_R"] = mm(mt(F_r), H_r)

    # left arm joins the handle for the cut: IK to the seat below the right grip, palm wrapped
    # from the far side (palm_sign -1), blended over the slide-on / release windows
    reach_deficit = 0.0
    w = spec["gripw"](f)
    if w > 0:
        SL, EL, WL = PIVOT["upperarm_L"], PIVOT["forearm_L"], PIVOT["hand_L"]
        seat_world = sub(grip_world, mul(dir_world, LEFT_GRIP_OFF))
        shoulder_L_world = add(mv(Rt, SL), t_t)
        palm_L_world = mul(palm_R_world, -1.0)
        wrist_L_world = sub(seat_world, mul(palm_L_world, _PALM_LEN))
        arm_len = length(sub(EL, SL)) + length(sub(WL, EL))
        reach_deficit = max(0.0, length(sub(wrist_L_world, shoulder_L_world)) - arm_len)
        UL, FL, HL = aim_arm(SL, EL, WL, mv(inv_t, sub(seat_world, shoulder_L_world)),
                             mv(inv_t, dir_world), pole=POLE_L, palm_sign=-1)
        # store proper locals (right-arm pattern): each frame rides under its parent
        L_UL, L_FL, L_HL = UL, mm(mt(UL), FL), mm(mt(FL), HL)
        R_local["upperarm_L"] = R_of(slerp(quat_of(authored["upperarm_L"]), quat_of(L_UL), w))
        R_local["forearm_L"] = R_of(slerp(quat_of(authored["forearm_L"]), quat_of(L_FL), w))
        R_local["hand_L"] = R_of(slerp(quat_of(R_local["hand_L"]), quat_of(L_HL), w))

    # final FK with both solved arms; blade = hand palm frame (DIR_LOCAL rides the thumb line)
    R_w, p_w = fk(R_local, root)
    hand_R, hand_p = R_w["hand_R"], p_w["hand_R"]
    grip = add(hand_p, mv(hand_R, GRIP_LOCAL))
    base = add(grip, mul(norm(mv(hand_R, DIR_LOCAL)), GRIP_TO_BASE))
    tip = add(base, mul(norm(mv(hand_R, DIR_LOCAL)), BLADE_LEN))

    diag = dict(wrist=hand_p, base=base, tip=tip, leftReach=reach_deficit, rightReach=reach_R)
    return R_local, root, base, tip, diag


def bake(clip="light"):
    spec = CLIPS[clip]
    n = spec["windup"] + spec["active"] + spec["recovery"]
    return [sample(f, clip) for f in range(n)]


def bake_all():
    return {name: bake(name) for name in CLIPS}


# ------------------------------------------------------------------ export: C++ header
def write_header(all_frames, path):
    def rot9(R):
        # engine Mat4 is column-major (m[col*4+row]); loc[s] is a pure rotation
        return [float(R[r][c]) for c in range(3) for r in range(3)]

    lines = [
        "// GENERATED by tools/assets/blender_combat.py - edit the keyframes there, not here.",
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
                for part in SLOTS:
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


# ------------------------------------------------------------------ export: npz + txt (stdlib zipfile)
_FMT = {'<f8': 'd', '<f4': 'f', '<i8': 'q', '<i4': 'i'}


def _npy_bytes(arr, dtype='<f8'):
    def shape(a):
        if isinstance(a, (list, tuple)):
            return (len(a),) + (shape(a[0]) if a else ())
        return ()

    shp = shape(arr)
    flat = []

    def fl(a):
        if isinstance(a, (list, tuple)):
            for x in a:
                fl(x)
        else:
            flat.append(float(a))

    fl(arr)
    fmt = _FMT[dtype]
    flat = [int(x) if fmt in ('q', 'i') else float(x) for x in flat]
    data = struct.pack('<%d%s' % (len(flat), fmt), *flat)
    hdr = "{'descr': '%s', 'fortran_order': False, 'shape': %s, }" % (
        dtype, '(' + ', '.join(str(s) for s in shp) + (',' if len(shp) == 1 else '') + ')')
    pad = (64 - (10 + len(hdr) + 1) % 64) % 64
    hdr = hdr + ' ' * pad + '\n'
    return b'\x93NUMPY\x01\x00' + struct.pack('<H', len(hdr)) + hdr.encode('latin1') + data


def _npy_str_bytes(strs):
    n = max(len(s) for s in strs)
    hdr = "{'descr': '<U%d', 'fortran_order': False, 'shape': (%d,), }" % (n, len(strs))
    pad = (64 - (10 + len(hdr) + 1) % 64) % 64
    hdr = hdr + ' ' * pad + '\n'
    out = b'\x93NUMPY\x01\x00' + struct.pack('<H', len(hdr)) + hdr.encode('latin1')
    for s in strs:
        out += s.encode('utf-32-le').ljust(n * 4, b'\x00')
    return out


def write_npz_txt(all_frames, path):
    # light stays the default R/root/base/tip for existing preview/Blender consumers;
    # heavy gets its own prefixed arrays alongside.
    frames = all_frames["light"]
    heavy = all_frames["heavy"]

    def stack(clip_frames, idx):
        if idx == 0:
            return [[fr[0][n] for n in SLOTS] for fr in clip_frames]
        return [fr[idx] for fr in clip_frames]

    arrays = {
        'R': (stack(frames, 0), '<f8'), 'root': (stack(frames, 1), '<f8'),
        'base': (stack(frames, 2), '<f8'), 'tip': (stack(frames, 3), '<f8'),
        'R_heavy': (stack(heavy, 0), '<f8'), 'root_heavy': (stack(heavy, 1), '<f8'),
        'base_heavy': (stack(heavy, 2), '<f8'), 'tip_heavy': (stack(heavy, 3), '<f8'),
        'pivots': ([list(PIVOT[n]) for n in SLOTS], '<f8'),
        'segments': ([WINDUP, WINDUP, WINDUP + ACTIVE, FRAMES], '<i8'),
        'segments_heavy': ([HEAVY_WINDUP, HEAVY_WINDUP + HEAVY_ACTIVE,
                            HEAVY_WINDUP + HEAVY_ACTIVE,
                            HEAVY_WINDUP + HEAVY_ACTIVE + HEAVY_RECOVERY], '<i8'),
    }
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        for name, (arr, dtype) in arrays.items():
            z.writestr(name + '.npy', _npy_bytes(arr, dtype))
        z.writestr('slots.npy', _npy_str_bytes(SLOTS))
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
        sp = length(sub(tip, prev)) if prev is not None else 0
        sp_e = length(sub(eL, prev_elbow)) if prev_elbow is not None else 0
        prev, prev_elbow = tip, eL
        print(f"{f:2d}  {state:8s} ({tip[0]:6.2f},{tip[1]:5.2f},{tip[2]:5.2f})  {length(tip):5.2f}  {tip[1]:5.2f}  {sp:5.2f}  {diag['rightReach']:.3f}  {diag['leftReach']:.3f}   ({eL[0]:5.2f},{eL[1]:5.2f},{eL[2]:5.2f}) {sp_e:.2f}")
    for x, y in ((at - 1, at), (rt - 1, rt)):
        d = length(sub(frames[y][3], frames[x][3]))
        print(f"boundary f{x}->f{y}: tip delta {d:.4f}")
    # handoff checks: frame 0 and last frame vs ready{} blade (fighter space)
    for f, label in ((0, "entry"), (total - 1, "exit")):
        _, _, base, tip, _ = frames[f]
        print(f"{label}: base_f {fighter(base)} tip_f {fighter(tip)}")
    print(f"ready guard_f {READY_GUARD}")


# ------------------------------------------------------------------ Blender scene (bpy only)
def build_blender_scene(all_frames, blend_path):
    import bpy
    from mathutils import Matrix, Vector

    # character space (+Z forward, +X left, +Y up) -> blender (+Y forward, -X right, +Z up):
    # swap y and z. Rotations conjugate by the same permutation (a reflection flips the rotation
    # sense, which the conjugation performs automatically).
    P = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))

    def to_bl(v):
        return Vector((v[0], v[2], v[1]))

    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete()

    def _make_rig(suffix):
        arm_data = bpy.data.armatures.new(f"combat_rig_{suffix}")
        arm_obj = bpy.data.objects.new(f"combat_rig_{suffix}", arm_data)
        bpy.context.collection.objects.link(arm_obj)
        bpy.context.view_layer.objects.active = arm_obj
        bpy.ops.object.mode_set(mode="EDIT")
        bones = {}
        for name in SLOTS:
            b = arm_data.edit_bones.new(name)
            head = to_bl(PIVOT[name])
            b.head = head
            b.tail = head + Vector((0, 0.12, 0))  # straight up: rest frame stays world-aligned
            parent = PARENT[name]
            if parent in bones:
                b.parent = bones[parent]
                b.use_connect = False
            bones[name] = b
        bpy.ops.object.mode_set(mode="OBJECT")
        return arm_obj

    def _make_blade(suffix):
        mesh = bpy.data.meshes.new(f"blade_{suffix}")
        L, r = 1.06, .035
        ring = [(math.cos(2 * math.pi * i / 8) * r, math.sin(2 * math.pi * i / 8) * r) for i in range(8)]
        verts = [(-0.086, 0, 0)] + [(x, y, 0) for x, y in ring] + \
                [(-0.086, L, 0)] + [(x, y, L) for x, y in ring]
        faces = [[0, 1 + i, 1 + (i + 1) % 8] for i in range(8)]
        faces += [[9, 10 + (i + 1) % 8, 10 + i] for i in range(8)]
        faces += [[1 + i, 1 + (i + 1) % 8, 10 + (i + 1) % 8, 10 + i] for i in range(8)]
        mesh.from_pydata([tuple(v) for v in verts], [], faces)
        blade = bpy.data.objects.new(f"blade_{suffix}", mesh)
        bpy.context.collection.objects.link(blade)
        return blade

    # ---------------------------------------------------------------- pose keys (one rig per clip)
    # Each clip gets its OWN armature + blade (combat_rig_light / _heavy): sharing one
    # object across two slotted actions lets keyframe_insert reuse the same slot and
    # overwrite the first clip's keys. Light at timeline offset 0, heavy at offset 100;
    # hide the unused rig in the outliner to scrub one swing at a time.
    scene = bpy.context.scene
    scene.render.fps = 60
    scene.frame_start, scene.frame_end = 1, 161

    for clip in ("light", "heavy"):
        suffix = clip
        arm_obj = _make_rig(suffix)
        blade = _make_blade(suffix)
        frames = all_frames[clip]
        offset = 0 if clip == "light" else 100
        # one Action per object per clip (armature pose, armature root travel, blade):
        # a single shared Action slot cannot hold two objects' fcurves in Blender 4.x
        # slotted actions, so each clip gets LightSwing/HeavySwing rig + blade actions.
        def _anim(obj, name):
            act = bpy.data.actions.new(name=name)
            obj.animation_data_create()
            obj.animation_data.action = act
            # slotted actions (Blender >= 4.4): pin the slot explicitly or the
            # assignment may leave the object non-animated
            try:
                obj.animation_data.action_slot = obj.animation_data.action_suitable_slots[0]
            except Exception:
                pass
            return act

        rig_action = _anim(arm_obj, f"{clip.capitalize()}SwingRig")
        blade_action = _anim(blade, f"{clip.capitalize()}SwingBlade")

        for fi, frame in enumerate(frames):
            R_local, root, base, tip, _ = frame
            # root offset rides the armature object (the engine puts it in the body matrix,
            # not in any bone); the hips bone stays at its pivot so nothing double-applies.
            arm_obj.animation_data.action = rig_action
            arm_obj.location = to_bl(root)
            arm_obj.keyframe_insert("location", frame=offset + fi + 1)
            for name in SLOTS:
                pb = arm_obj.pose.bones[name]
                pv = to_bl(PIVOT[name])
                Rm = R_local[name]
                r = Matrix((Rm[0], Rm[1], Rm[2])).to_4x4()
                r_bl = P @ r @ P  # blender space (conjugated)
                pb.matrix = Matrix.Translation(pv) @ r_bl @ Matrix.Translation(-pv)
                pb.keyframe_insert("rotation_quaternion", frame=offset + fi + 1)

            blade.animation_data.action = blade_action

            b = to_bl(base)
            t = to_bl(tip)
            dvec = t - b
            q = Vector((0, 0, 1)).rotation_difference(
                dvec.normalized() if dvec.length > 1e-5 else Vector((0, 0, 1)))
            blade.matrix_world = Matrix.Translation(b) @ q.to_matrix().to_4x4() @ \
                Matrix.Diagonal((1, 1, max(dvec.length, 1e-5), 1))
            blade.keyframe_insert("location", frame=offset + fi + 1)
            blade.keyframe_insert("rotation_quaternion", frame=offset + fi + 1)
            blade.keyframe_insert("scale", frame=offset + fi + 1)
            bpy.context.view_layer.update()

        # linear interpolation: exact replay of the baked frames between keys.
        # Blender 4.4+ slotted actions: fcurves live on channelbags (per slot), not
        # directly on the Action (legacy act.fcurves proxy removed in 5.0).
        for act in (rig_action, blade_action):
            fcurves = getattr(act, "fcurves", None)
            if fcurves is None:
                fcurves = []
                for layer in act.layers:
                    for strip in layer.strips:
                        for slot in act.slots:
                            cb = strip.channelbag(slot)
                            if cb is not None:
                                fcurves.extend(cb.fcurves)
            for fc in fcurves:
                for kp in fc.keyframe_points:
                    kp.interpolation = 'LINEAR'

    # a ground reference so the root motion reads
    bpy.ops.mesh.primitive_plane_add(size=6, location=(0, 0, 0))
    sun = bpy.data.lights.new("sun", 'SUN')
    sun.energy = 4
    sun_obj = bpy.data.objects.new("sun", sun)
    sun_obj.rotation_euler = (0.9, 0.2, 0.6)
    bpy.context.collection.objects.link(sun_obj)

    os.makedirs(os.path.dirname(os.path.abspath(blend_path)) or ".", exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(blend_path))
    print("wrote", blend_path)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument("--blend", default=None)
    ap.add_argument("--header", default=os.path.join(ROOT, "app/src/main/cpp/engine/combat_clips.h"))
    ap.add_argument("--npz", default=os.path.join(HERE, "combat_clips.npz"))
    ap.add_argument("--export-only", action="store_true",
                    help="bake + write header/npz/txt without Blender (plain python3)")
    ap.add_argument("--skip-export", action="store_true",
                    help="build the .blend only, do not touch the checked-in data files")
    args = ap.parse_args(argv)

    all_frames = bake_all()
    if not args.skip_export:
        write_header(all_frames, args.header)
        write_npz_txt(all_frames, args.npz)
    for clip in ("light", "heavy"):
        report(all_frames[clip], clip)

    if args.export_only:
        return
    if "bpy" not in sys.modules:
        print("blender_combat: not running inside Blender; bake/export done, "
              "re-run under blender for the .blend (see module docstring)", file=sys.stderr)
        return
    blend = args.blend or os.path.join("out", "combat_light.blend")
    build_blender_scene(all_frames, blend)


if __name__ == "__main__":
    main()

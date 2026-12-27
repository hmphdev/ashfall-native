#!/usr/bin/env python3
"""Hand-keyframed sword swings with a solved off-hand grip.

The sword arm, torso, legs and root are hand-keyed per joint (Euler XYZ degrees
at breakdown frames, smoothstep-eased in the plain-python bake, real Bezier
keys in the .blend). The off-hand is solved onto the handle during the grip
window: two circles (upper-arm + forearm lengths) place the elbow, the palm
wraps to oppose the sword palm with anti-parallel thumblines, and the solved
pose blends into the authored drop keys on slide-on / release.

How to work with this file:
  * KEYS below are (frame, [x, y, z]) Euler degrees per bone (extrinsic XYZ,
    the rig's convention — see rxyz). Edit a number = move that joint's key.
  * GRIP_OFF / grip_weight / the two-circle solver control the off-hand.
  * Everything else (armature build, blade mesh, export to combat_clips.h /
    npz / txt) is unchanged plumbing.

Runs in CI only (never locally):
    blender -b --factory-startup --python-exit-code 1 -P tools/assets/blender_combat.py -- \
        --blend out/combat_light.blend
Export-only / verify committed clips (plain python3, no Blender needed):
    python3 tools/assets/blender_combat.py --export-only
    python3 tools/assets/blender_combat.py --verify

TIMELINE (60 fps, same as combat.cpp attackFrames):
  light: windup 13 (f0-12), active 7 (f13-19), recovery 17 (f20-36)  -> 37 frames
  heavy: windup 25 (f0-24), active 9 (f25-33), recovery 27 (f34-60)  -> 61 frames
Frame 0 and the last frame are the READY guard pose (see READY below): the swing
must start and end there exactly, or the engine's clip blend pops.

ROTATION CONVENTIONS (character space: +X left, +Y up, +Z forward, metres):
  * x rotation pitches a bone forward/back (negative = forward raise for arms/legs
    hanging down, matching the old BODY_KEYS signs).
  * y rotation turns (yaw), z rolls sideways.
  * The right arm holds the sword. R-arm keys are the sword arm; L-arm is the
    off-hand: it grips the handle through the windup and contact, then lets go and
    drops away during the follow-through (watch upperarm_L / forearm_L).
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
# Pure python 3-tuples / 3x3 row-tuples (kept from the old solver file so the
# export/bake plumbing works unchanged; the swing itself is hand-keyframed below).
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
    """Extrinsic XYZ euler: world X first, then Y, then Z — the edit convention."""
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
        w, x, y, z = (R[0][2] - R[2][0]) / s, (R[1][2] + R[2][1]) / s, .25 * s, (R[1][2] + R[2][1]) / s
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

# ------------------------------------------------------------------ blade constants
# The blade is parented to the right hand: the hand's world frame carries the grip
# offset GRIP_LOCAL (palm centre, rest-frame) and the blade direction DIR_LOCAL
# (thumb line). GRIP_TO_BASE is the guard distance below which the palm rides.
_WINDUP, _ACTIVE, _RECOVERY = 13, 7, 17
FRAMES = _WINDUP + _ACTIVE + _RECOVERY
ACTIVE_AT, RECOVERY_AT = _WINDUP, _WINDUP + _ACTIVE

BLADE_LEN = 1.28  # matches kBladeLen in combat.cpp: a real curved sabre, guard-to-tip
GRIP_TO_BASE = .086  # drawSword's grip centre sits .086 below the guard along the blade
_PALM_LEN = .075

# rest palm frame from the raw forearm direction (constant — pivots never rotate)
_DOWN = norm(sub(PIVOT["hand_R"], PIVOT["forearm_R"]))
_REST_PALM = frame(_DOWN, (0, 0, 1))
GRIP_LOCAL = mul(col(_REST_PALM, 0), _PALM_LEN)
DIR_LOCAL = mul(col(_REST_PALM, 2), -1.0)

# Off-hand grip: left palm sits GRIP_OFF below the sword palm along the blade.
_REST_PALM_L = frame(norm(sub(PIVOT["hand_L"], PIVOT["forearm_L"])), (0, 0, 1))
GRIP_LOCAL_L = mul(col(_REST_PALM_L, 0), _PALM_LEN)
DIR_LOCAL_L = mul(col(_REST_PALM_L, 2), -1.0)
GRIP_OFF = .16
_U1 = norm(sub(PIVOT["forearm_L"], PIVOT["upperarm_L"]))
_U2 = norm(sub(PIVOT["hand_L"], PIVOT["forearm_L"]))
_L1 = length(sub(PIVOT["forearm_L"], PIVOT["upperarm_L"]))
_L2 = length(sub(PIVOT["hand_L"], PIVOT["forearm_L"]))

# READY guard in character space (fighter guard (.31,1.32,.28) mirrored; yaw .56 pitch .78).
READY_GUARD = (-.31, 1.32, .28)
READY_DIR = norm((-math.sin(.56) * math.cos(.78), math.sin(.78), math.cos(.56) * math.cos(.78)))
READY_TIP = tuple(READY_GUARD[i] + READY_DIR[i] * BLADE_LEN for i in range(3))

# ==================================================================
# THE HAND-KEYFRAMED POSES.
#
# Each bone is posed independently at breakdown frames: (frame, [x,y,z] degrees).
# Frame 0 and the last frame of every clip are READY (the pose the engine blends
# in/out of); they are written explicitly below so you can see and tweak them.
#
# LIGHT — kesa-giri diagonal cut (37 frames):
#   f0        ready guard, sword up-right, blade high
#   f4-6      anticipation dip: knees load, weight sinks back
#   f9-13     chamber: hands draw up to the right shoulder, blade cocked back
#   f14-15    the cut starts slow (hands creep out of the chamber)
#   f16-17    whip through contact (tip low-left finish begins, root drives in)
#   f18-20    follow-through: tip reaches the floor at f20, overshoot
#   f21-22    rebound/settle in the low finish
#   f24-36    pickup: hands lift, blade rises back to ready
#
# HEAVY — overhead chop (61 frames):
#   f0        ready guard
#   f6-25     long windup: sword rises overhead, both hands up, blade near-vertical
#   f26-27    chop starts (creep out of the chamber)
#   f28-31    snap down through contact, diagonal across the body
#   f32-35    low finish, tip to the floor at f34, overshoot f35, rebound f36
#   f38-60    slow pickup back to ready
#
# The left (off) hand grips the handle through the windup and the cut, lets go at
# the peak of the follow-through, and drops away down-back — pose it by eye.
# ==================================================================

# READY: sword arm posed so the blade capsule lands on READY_GUARD/READY_TIP.
# Off-hand rests low (its old idle pose), legs in the duel stance.
READY = {
    "hips":        (0,   (0.0, 0.0, 0.0)),
    "torso":       (0,   (0.0, 0.0, 0.0)),
    "head":        (0,   (0.0, 0.0, 0.0)),
    "upperarm_R":  (0,   (-19.1, -29.1, -43.3)),
    "forearm_R":   (0,   (-97.5, 17.7, -24.4)),
    "hand_R":      (0,   (-175.5, 19.9, -146.2)),
    "upperarm_L":  (0,   (-26.0, 0.0, 7.0)),
    "forearm_L":   (0,   (-54.0, 0.0, 0.0)),
    "hand_L":      (0,   (0.0, 0.0, 0.0)),
    "thigh_L":     (0,   (-2.0, 0.0, 0.0)),
    "shin_L":      (0,   (15.5, 0.0, 0.0)),
    "foot_L":      (0,   (-5.5, 0.0, 0.0)),
    "thigh_R":     (0,   (-18.0, 0.0, 0.0)),
    "shin_R":      (0,   (15.5, 0.0, 0.0)),
    "foot_R":      (0,   (-5.5, 0.0, 0.0)),
}
READY_ROOT = (0, (0.0, 0.0, 0.0))

# ---- LIGHT swing -------------------------------------------------
# hips/torso/head: load back, twist into the chamber, unwind through the cut,
# roll down into the low finish, then settle back to ready.
LIGHT_BODY = {
    "hips": [
        (0,  (0, 0, 0)), (4,  (0, -1, 0)), (6,  (0, 4, 0)), (9,  (0, 8, 0)),
        (12, (0, 16, 0)), (13, (0, 15, 0)), (15, (0, 8, 0)), (16, (0, -7, 0)),
        (19, (0, -19, 0)), (22, (0, -19, 0)), (29, (0, -5, 0)), (36, (0, 0, 0)),
    ],
    "torso": [
        (0,  (0, 0, 0)), (4,  (0, 2, 0)), (8,  (0, 8, 0)), (12, (0, 20, 0)),
        (14, (0, 20, 0)), (15, (6, 12, 0)), (17, (10, -6, -6)), (19, (20, -18, -12)),
        (22, (20, -20, -12)), (23, (20, -20, -12)), (27, (13, -8, -3)),
        (29, (-8, -8, 0)), (36, (0, 0, 0)),
    ],
    "head": [
        (0,  (0, 0, 0)), (9,  (0, -9, 0)), (12, (-8, -18, 0)), (16, (-4, -4, 0)),
        (18, (-8, 8, 0)), (20, (-12, 24, 0)), (22, (-12, 24, 0)), (26, (0, 14, 0)),
        (36, (0, 0, 0)),
    ],
    # off-hand: rides up to the handle in the windup (two-handed), then lets go
    # and drops away through the finish.
    "upperarm_L": [
        (0, (-26, 0, 7)), (6, (-90, -40, 70)), (9, (-140, -55, 90)),
        (12, (-148, -62, 98)), (13, (-150, -65, 100)), (14, (-140, -80, 70)),
        (15, (-60, -80, -30)), (16, (-30, -70, -40)), (17, (-5, -45, -40)),
        (19, (-18, 0, 22)),
        (22, (-8, 0, 30)), (26, (-34, 0, 18)), (30, (-28, 0, 12)),
        (36, (-26, 0, 7)),
    ],
    "forearm_L": [
        (0, (-54, 0, 0)), (6, (-75, 0, 0)), (9, (-60, 0, 0)),
        (12, (-60, -5, 0)), (13, (-60, -5, 0)), (14, (-35, -2, 0)),
        (15, (5, 0, 0)), (16, (-10, 0, 0)), (17, (-35, 0, 0)), (19, (-38, 0, 0)),
        (22, (-26, 0, 0)), (26, (-52, 0, 0)), (36, (-54, 0, 0)),
    ],
    # wrist wrap: left thumblines anti-parallel to the right, palms opposed
    # (both hands wrap the same handle). Unwinds on release f17-19.
    "hand_L": [
        (0, (0, 0, 0)), (9, (-20, 20, 120)), (13, (-40, 20, 80)),
        (14, (-65, 35, 85)), (15, (-40, 55, 135)), (16, (-60, 20, 180)),
        (17, (-105, 35, -155)), (19, (0, 0, 0)), (36, (0, 0, 0)),
    ],
    # sword arm: one shoulder arc. Raise the upper arm (x: 0 -> -110) to chamber
    # with the elbow cocked back and the wrist lagging behind it; then drive the
    # shoulder down through the cut (x -> +20), straighten the elbow (x -> -5),
    # and let the wrist whip last (x -175 -> -60). Recovery reverses the arc.
    "upperarm_R": [
        (0, (-19.1, -29.1, -43.3)), (4, (-55, -18, -28)), (9, (-95, -8, 6)),
        (12, (-108, -5, 30)), (13, (-110, -5, 32)), (14, (-105, -4, 26)),
        (15, (-88, 0, 8)), (16, (-62, 4, 2)), (17, (-28, 10, 6)),
        (18, (-2, 14, 4)), (19, (12, 17, 7)), (20, (14, 18, 8)),
        (21, (12, 17, 7)), (22, (8, 15, 5)), (24, (-45, 0, -2)),
        (26, (-55, -2, -4)), (30, (-58, -12, -12)), (33, (-30, -22, -26)),
        (36, (-19.1, -29.1, -43.3)),
    ],
    "forearm_R": [
        (0, (-97.5, 17.7, -24.4)), (4, (-92, 15, -20)), (9, (-84, 13, -14)),
        (12, (-95, 12, -11)), (13, (-95, 12, -10)), (14, (-88, 11, -9)),
        (15, (-58, 8, -5)), (16, (-38, 0, 2)), (17, (-20, -8, 6)),
        (18, (-10, -11, 5)), (19, (-3, -12, 6)), (20, (-1, -12, 6)),
        (21, (-3, -12, 6)), (22, (-6, -10, 5)), (24, (-24, -4, 4)),
        (26, (-35, 2, -2)), (30, (-68, 8, -10)), (33, (-88, 15, -20)),
        (36, (-97.5, 17.7, -24.4)),
    ],
    "hand_R": [
        (0, (-175.5, 19.9, -146.2)), (4, (-170, 16, -138)), (9, (-176, 12, -126)),
        (12, (-178, 10, -121)), (13, (-178, 10, -120)), (14, (-174, 9, -116)),
        (15, (-156, 4, -102)), (16, (-122, -8, -72)), (17, (-88, -12, -20)),
        (18, (-55, -12, -12)), (19, (-35, -12, -6)), (20, (-33, -12, -6)),
        (21, (-35, -12, -6)), (22, (-45, -12, -10)), (24, (-10, 10, 10)),
        (26, (20, 20, 20)), (30, (-152, 6, -108)), (33, (-168, 16, -134)),
        (36, (-175.5, 19.9, -146.2)),
    ],
    # legs: back leg bears the load, front knee catches the cut, both straighten up.
    "thigh_R": [
        (0, (-18, 0, 0)), (7, (-22, 0, 0)), (12, (-14, 0, 0)), (16, (-7, 0, 0)),
        (20, (11, 0, 0)), (23, (11, 0, 0)), (29, (-7, 0, 0)), (36, (-18, 0, 0)),
    ],
    "thigh_L": [
        (0, (-2, 0, 0)), (12, (-10, 0, 0)), (16, (-26, 0, 0)), (20, (-41, 0, 0)),
        (23, (-39, 0, 0)), (29, (-18, 0, 0)), (36, (-2, 0, 0)),
    ],
    "shin_R": [
        (0, (15.5, 0, 0)), (12, (24, 0, 0)), (16, (19, 0, 0)), (20, (27, 0, 0)),
        (23, (27, 0, 0)), (30, (17, 0, 0)), (36, (15.5, 0, 0)),
    ],
    "shin_L": [
        (0, (15.5, 0, 0)), (12, (19, 0, 0)), (16, (33, 0, 0)), (20, (46, 0, 0)),
        (23, (44, 0, 0)), (30, (25, 0, 0)), (36, (15.5, 0, 0)),
    ],
    "foot_R": [
        (0, (-5.5, 0, 0)), (12, (-6, 0, 0)), (20, (-12, 0, 0)), (23, (-12, 0, 0)),
        (36, (-5.5, 0, 0)),
    ],
    "foot_L": [
        (0, (-5.5, 0, 0)), (12, (-8, 0, 0)), (20, (-9, 0, 0)), (23, (-9, 0, 0)),
        (36, (-5.5, 0, 0)),
    ],
}
LIGHT_ROOT = [
    (0, (0, 0, 0)), (4, (-.01, -.035, -.04)), (12, (-.035, -.02, -.06)),
    (13, (-.035, -.02, -.06)), (16, (0, -.075, .06)), (19, (.075, -.102, .20)),
    (20, (.08, -.107, .205)), (22, (.075, -.114, .20)), (25, (.05, -.07, .13)),
    (31, (0, -.015, .025)), (36, (0, 0, 0)),
]

# ---- HEAVY swing (overhead chop, 61 frames) ----------------------
HEAVY_BODY = {
    "hips": [
        (0, (0, 0, 0)), (6, (0, 2, 0)), (14, (0, 6, 0)), (22, (0, 16, 0)),
        (26, (0, 16, 0)), (27, (0, 12, 0)), (29, (0, -4, 0)), (34, (16, -16, 0)),
        (40, (16, -16, 0)), (52, (0, -4, 0)), (60, (0, 0, 0)),
    ],
    "torso": [
        (0, (0, 0, 0)), (6, (4, 4, 2)), (12, (10, 10, 4)), (18, (16, 16, 6)),
        (22, (-10, 10, 0)), (26, (-10, 10, 0)), (27, (-2, 8, -2)), (30, (15, -6, -6)),
        (34, (35, -18, -10)), (40, (35, -18, -10)), (44, (14, -10, -4)),
        (50, (-6, -6, -3)), (60, (0, 0, 0)),
    ],
    "head": [
        (0, (0, 0, 0)), (12, (-4, -5, 0)), (22, (-10, -10, 0)), (26, (-10, -10, 0)),
        (30, (-6, 0, 0)), (34, (-10, 10, 0)), (40, (0, 6, 0)), (60, (0, 0, 0)),
    ],
    "upperarm_L": [
        (0, (-26, 0, 7)), (12, (-100, -15, 70)), (18, (-140, -25, 80)),
        (22, (-148, 10, 90)), (25, (-150, 25, 90)), (26, (-135, 15, 90)),
        (27, (-130, -60, 50)), (28, (-10, -70, -90)), (29, (-20, -35, -75)),
        (30, (-26, -20, -50)),
        (33, (-22, 0, 24)), (36, (-8, 0, 30)), (44, (-26, 0, 16)), (60, (-26, 0, 7)),
    ],
    "forearm_L": [
        (0, (-54, 0, 0)), (12, (-70, 0, 0)), (18, (-60, 0, -5)),
        (22, (-40, 0, 10)), (25, (-30, 0, 20)), (26, (-45, 0, 10)),
        (27, (-20, 0, 0)), (28, (0, 0, 0)), (29, (10, -5, 0)), (30, (-25, 0, 0)),
        (33, (-42, 0, 0)), (36, (-28, 0, 0)), (44, (-48, 0, 0)), (60, (-54, 0, 0)),
    ],
    # wrist wrap: thumblines anti-parallel, palms opposed (as light), through
    # the overhead chamber/contact; unwinds as the hand lets go f28-33.
    "hand_L": [
        (0, (0, 0, 0)), (12, (-90, 80, -10)), (18, (180, 160, -20)),
        (22, (-115, -145, -35)), (25, (-100, -140, -40)), (26, (-140, -150, -30)),
        (27, (-165, 140, -45)), (28, (-70, -70, 90)), (29, (45, -40, 45)),
        (33, (0, 0, 0)),
        (60, (0, 0, 0)),
    ],
    # sword arm rises overhead (shoulder x -> -120, elbow cocked -60, wrist
    # lagging at -165 so the blade stands near-vertical), holds f22-26, then
    # chops: shoulder drives down to +18, elbow extends to -8, wrist whips to
    # -55 for the low floor finish. Recovery walks the arc back up.
    "upperarm_R": [
        (0, (-19.1, -29.1, -43.3)), (6, (-55, -18, -24)), (12, (-92, -10, -14)),
        (18, (-118, -6, -8)), (22, (-132, -45, -5)), (25, (-132, -45, -5)),
        (26, (-128, -40, -4)), (27, (-112, -30, -2)), (28, (-82, -10, 0)),
        (29, (-52, 2, 4)), (30, (-18, 10, 8)), (31, (4, 15, 7)),
        (32, (14, 17, 8)), (33, (18, 18, 8)), (34, (19, 18, 8)),
        (35, (21, 18, 8)), (36, (18, 18, 8)), (38, (6, 14, 5)),
        (41, (-14, 10, 2)), (44, (-32, 4, -4)), (50, (-66, -8, -12)),
        (55, (-34, -20, -28)), (60, (-19.1, -29.1, -43.3)),
    ],
    "forearm_R": [
        (0, (-97.5, 17.7, -24.4)), (6, (-94, 15, -20)), (12, (-84, 13, -14)),
        (18, (-58, 12, -9)), (22, (-32, 11, -6)), (25, (-28, 11, -5)),
        (26, (-36, 10, -4)), (27, (-44, 9, -3)), (28, (-34, 4, 0)),
        (29, (-16, -4, 0)), (30, (-20, -8, 2)), (31, (-30, -10, 4)),
        (32, (-38, -11, 5)), (33, (-45, -11, 5)), (34, (-45, -11, 5)),
        (35, (-42, -10, 5)), (36, (-45, -11, 5)), (38, (-32, -10, 5)),
        (44, (-38, 0, -2)), (50, (-62, 8, -12)), (55, (-84, 14, -20)),
        (60, (-97.5, 17.7, -24.4)),
    ],
    "hand_R": [
        (0, (-175.5, 19.9, -146.2)), (6, (-172, 17, -140)), (12, (-166, 14, -128)),
        (18, (-158, 12, -108)), (22, (-150, 12, -100)), (25, (-150, 12, -100)),
        (26, (-148, 11, -98)), (27, (-140, 8, -88)), (28, (-116, -2, -30)),
        (29, (-95, -10, -18)), (30, (-80, -12, -12)), (31, (-60, -12, -8)),
        (32, (-48, -12, -8)), (33, (-42, -12, -8)), (34, (-42, -12, -8)),
        (35, (-39, -11, -6)), (36, (-43, -12, -10)), (38, (-58, -10, -14)),
        (41, (-72, -8, -28)), (44, (-104, -4, -70)), (50, (-140, 6, -100)),
        (55, (-160, 14, -126)),
        (60, (-175.5, 19.9, -146.2)),
    ],
    "thigh_R": [
        (0, (-18, 0, 0)), (14, (-24, 0, 0)), (25, (-14, 0, 0)), (30, (-6, 0, 0)),
        (34, (8, 0, 0)), (40, (8, 0, 0)), (52, (-6, 0, 0)), (60, (-18, 0, 0)),
    ],
    "thigh_L": [
        (0, (-2, 0, 0)), (18, (-12, 0, 0)), (25, (-8, 0, 0)), (30, (-22, 0, 0)),
        (34, (-34, 0, 0)), (40, (-32, 0, 0)), (52, (-14, 0, 0)), (60, (-2, 0, 0)),
    ],
    "shin_R": [
        (0, (15.5, 0, 0)), (25, (22, 0, 0)), (34, (26, 0, 0)), (52, (17, 0, 0)),
        (60, (15.5, 0, 0)),
    ],
    "shin_L": [
        (0, (15.5, 0, 0)), (25, (18, 0, 0)), (30, (30, 0, 0)), (34, (42, 0, 0)),
        (40, (40, 0, 0)), (52, (22, 0, 0)), (60, (15.5, 0, 0)),
    ],
    "foot_R": [
        (0, (-5.5, 0, 0)), (25, (-6, 0, 0)), (34, (-11, 0, 0)), (60, (-5.5, 0, 0)),
    ],
    "foot_L": [
        (0, (-5.5, 0, 0)), (25, (-7, 0, 0)), (34, (-9, 0, 0)), (60, (-5.5, 0, 0)),
    ],
}
HEAVY_ROOT = [
    (0, (0, 0, 0)), (12, (-.015, -.03, -.05)), (22, (-.03, .03, -.07)),
    (25, (-.03, .07, -.07)), (26, (-.028, .05, -.06)), (29, (-.01, -.07, .32)),
    (33, (-.02, -.055, .30)), (34, (-.025, -.057, .32)), (35, (-.03, -.06, .33)),
    (36, (-.02, -.055, .30)), (38, (-.015, -.03, .267)), (41, (0.0, -.015, .16)),
    (44, (.01, -.05, .09)), (52, (0, -.02, .03)), (60, (0, 0, 0)),
]


def _keys_with(f, clip_keys, nf):
    """Full per-bone key list: READY at f0/last (if the clip doesn't key them),
    then the clip's own hand keys. Clip keys win on ties at 0/last."""
    out = {}
    for n in SLOTS:
        ks = [(0, READY[n][1])] + list(clip_keys.get(n, [])) + [(nf, READY[n][1])]
        # de-dupe by frame, later wins (clip keys override the READY bookends)
        by_f = {}
        for fr, e in ks:
            by_f[fr] = e
        out[n] = sorted(by_f.items())
    return out


def _bezier(keys, f):
    """Evaluate one bone's Euler track at integer frame f by cubic Bezier
    interpolation between neighbouring pose keys (Blender's default easing).
    Returns the rotation matrix rxyz(euler). Quaternion slerp between keys is
    what Blender does for quaternions; Euler-XYZ channels with auto handles
    land in the same place for these small ranges, and the exported bake is
    what matters — Blender gets the same keys as quaternions in build_blender_scene."""
    if f <= keys[0][0]:
        return rxyz(keys[0][1])
    if f >= keys[-1][0]:
        return rxyz(keys[-1][1])
    for i in range(len(keys) - 1):
        f0, v0 = keys[i]
        f1, v1 = keys[i + 1]
        if f0 <= f <= f1:
            if f1 == f0:
                return rxyz(v1)
            t = (f - f0) / (f1 - f0)
            # smoothstep easing (Bezier with auto handles ≈ smoothstep per segment)
            s = t * t * (3 - 2 * t)
            e = tuple(v0[c] + (v1[c] - v0[c]) * s for c in range(3))
            return rxyz(e)
    return rxyz(keys[-1][1])


def _root_at(root_keys, f):
    if f <= root_keys[0][0]:
        return tuple(root_keys[0][1])
    if f >= root_keys[-1][0]:
        return tuple(root_keys[-1][1])
    for i in range(len(root_keys) - 1):
        f0, v0 = root_keys[i]
        f1, v1 = root_keys[i + 1]
        if f0 <= f <= f1:
            t = (f - f0) / max(f1 - f0, 1e-9)
            s = t * t * (3 - 2 * t)
            return tuple(v0[c] + (v1[c] - v0[c]) * s for c in range(3))
    return tuple(root_keys[-1][1])


CLIPS = {
    "light": dict(windup=13, active=7, recovery=17, body=LIGHT_BODY, root=LIGHT_ROOT, n=37),
    "heavy": dict(windup=25, active=9, recovery=27, body=HEAVY_BODY, root=HEAVY_ROOT, n=61),
}

# Off-hand slide-on / release: full grip through light f8-16 and heavy f16-26,
# blending into the authored drop keys on either side of those windows.
GRIP_WINDOWS = {
    "light": (2, 6, 16, 3),
    "heavy": (3, 13, 26, 4),
}


def _smooth(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3 - 2 * t)


def grip_weight(clip, f):
    a, b, c, d = GRIP_WINDOWS[clip]
    return _smooth((f - a) / b) * (1 - _smooth((f - c) / d))


def _align(a, b):
    """Smallest world-space rotation taking direction a to direction b."""
    a, b = norm(a), norm(b)
    c = cross(a, b)
    s, d = length(c), dot(a, b)
    if s < 1e-8:
        return I3 if d > 0 else rmat((0, 1, 0), 180.0)
    return rmat(c, math.degrees(math.atan2(s, d)))


def _euler_of(R):
    """Inverse of rxyz() (extrinsic XYZ degrees)."""
    sb = max(-1.0, min(1.0, -R[2][0]))
    beta = math.asin(sb)
    if abs(math.cos(beta)) > 1e-6:
        alpha, gamma = math.atan2(R[2][1], R[2][2]), math.atan2(R[1][0], R[0][0])
    else:
        alpha, gamma = math.atan2(-R[1][2], R[1][1]), 0.0
    return tuple(math.degrees(v) for v in (alpha, beta, gamma))


def solve_off_hand(clip, f, R_local, root):
    """Place the left palm on the handle by intersecting two circles around the
    shoulder (upper-arm length) and the target wrist (forearm length), then wrap
    the wrist to oppose the sword palm. Returns updated R_local and diagnostics."""
    w = grip_weight(clip, f)
    R_w, p_w = fk(R_local, root)
    diag = dict(gripWeight=w, seatDist=0.0, palmOpp=0.0, thumb=0.0,
                leftReach=0.0, rightReach=0.0)
    if w > 0:
        d = norm(mv(R_w["hand_R"], DIR_LOCAL))
        grip = add(p_w["hand_R"], mv(R_w["hand_R"], GRIP_LOCAL))
        seat = sub(grip, mul(d, GRIP_OFF))
        pR = norm(mv(R_w["hand_R"], col(_REST_PALM, 0)))
        # Left palm faces the same way as the sword palm (opposed palms, anti-parallel
        # thumblines) and its thumb line runs against the blade.
        z = norm(d)
        x = norm(sub(pR, mul(z, dot(pR, z))))
        y = cross(z, x)
        P = ((x[0], y[0], z[0]), (x[1], y[1], z[1]), (x[2], y[2], z[2]))
        H_L = mm(P, mt(_REST_PALM_L))
        wrist_t = sub(seat, mv(H_L, GRIP_LOCAL_L))
        S = p_w["upperarm_L"]
        v = sub(wrist_t, S)
        dist = length(v)
        u = norm(v)
        diag["leftReach"] = max(0.0, dist - (_L1 + _L2))
        dd = min(max(dist, abs(_L1 - _L2) + 1e-4), _L1 + _L2 - 1e-4)
        along = (dd * dd + _L1 * _L1 - _L2 * _L2) / (2 * dd)
        h = math.sqrt(max(0.0, _L1 * _L1 - along * along))
        # Bend plane follows the authored elbow so "elbow down/out" stays continuous.
        pole = sub(p_w["forearm_L"], S)
        pole = sub(pole, mul(u, dot(pole, u)))
        pole = norm(pole) if length(pole) > 1e-5 else (.4, -.55, .8)
        E = add(add(S, mul(u, along)), mul(pole, h))
        R_ua = mm(_align(mv(R_w["upperarm_L"], _U1), sub(E, S)), R_w["upperarm_L"])
        R_fa = mm(_align(mv(R_w["forearm_L"], _U2), sub(wrist_t, E)), R_w["forearm_L"])
        solved = {
            "upperarm_L": mm(mt(R_w["torso"]), R_ua),
            "forearm_L": mm(mt(R_ua), R_fa),
            "hand_L": mm(mt(R_fa), H_L),
        }
        for name, R in solved.items():
            R_local[name] = R_of(slerp(quat_of(R_local[name]), quat_of(R), w))
    diag.update(grip_diag(R_local, root))
    return R_local, diag


def grip_diag(R_local, root):
    """Measure the off-hand's seat distance, palm opposition and thumb alignment."""
    R_w, p_w = fk(R_local, root)
    d = norm(mv(R_w["hand_R"], DIR_LOCAL))
    grip = add(p_w["hand_R"], mv(R_w["hand_R"], GRIP_LOCAL))
    seat = sub(grip, mul(d, GRIP_OFF))
    palm = add(p_w["hand_L"], mv(R_w["hand_L"], GRIP_LOCAL_L))
    pL = norm(mv(R_w["hand_L"], col(_REST_PALM_L, 0)))
    pR = norm(mv(R_w["hand_R"], col(_REST_PALM, 0)))
    tL = norm(mv(R_w["hand_L"], DIR_LOCAL_L))
    return dict(seatDist=length(sub(palm, seat)), palmOpp=dot(pL, pR), thumb=-dot(tL, d))


def sample(f, clip="light"):
    """Full-timeline frame f -> (R_local per slot, root, blade base/tip char space, diagnostics).
    Hand-posed sword arm/body + solved off-hand grip, evaluated by forward kinematics."""
    spec = CLIPS[clip]
    n = spec["n"]
    keys = _keys_with(f, spec["body"], n - 1)
    R_local = {slot: _bezier(keys[slot], f) for slot in SLOTS}
    root = _root_at(spec["root"], f)
    R_local, diag = solve_off_hand(clip, f, R_local, root)
    R_w, p_w = fk(R_local, root)
    hand_R, hand_p = R_w["hand_R"], p_w["hand_R"]
    grip = add(hand_p, mv(hand_R, GRIP_LOCAL))
    base = add(grip, mul(norm(mv(hand_R, DIR_LOCAL)), GRIP_TO_BASE))
    tip = add(base, mul(norm(mv(hand_R, DIR_LOCAL)), BLADE_LEN))
    diag.update(wrist=hand_p, base=base, tip=tip)
    return R_local, root, base, tip, diag


def bake(clip="light"):
    spec = CLIPS[clip]
    return [sample(f, clip) for f in range(spec["n"])]


def bake_all():
    return {name: bake(name) for name in CLIPS}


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


# ------------------------------------------------------------------ export: C++ header
def write_header(all_frames, path):
    def rot9(R):
        # engine Mat4 is column-major (m[col*4+row]); loc[s] is a pure rotation
        return [float(R[r][c]) for c in range(3) for r in range(3)]

    lines = [
        "// GENERATED by tools/assets/blender_combat.py - hand-keyed sword arm, solved off-hand.",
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
        'segments': ([13, 13, 20, 37], '<i8'),
        'segments_heavy': ([25, 34, 34, 61], '<i8'),
    }
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        for name, (arr, dtype) in arrays.items():
            z.writestr(name + '.npy', _npy_bytes(arr, dtype))
        z.writestr('slots.npy', _npy_str_bytes(SLOTS))
    print(f"wrote {path}")
    txt = os.path.splitext(path)[0] + ".txt"
    with open(txt, "w") as fh:
        fh.write(f"N {len(frames)}\n")
        for f in range(len(frames)):
            R_local, root, b, tp, _ = frames[f]
            fh.write(f"R {root[0]:.6f} {root[1]:.6f} {root[2]:.6f}\n")
            for n in SLOTS:
                Rm = R_local[n]
                fh.write("S " + n + " " + " ".join(f"{Rm[r][c]:.6f}" for r in range(3) for c in range(3)) + "\n")
            fh.write("B " + " ".join(f"{v:.6f} {v:.6f}" for v in (*b, *tp)) + "\n")
        fh.write(f"N_HEAVY {len(heavy)}\n")
        for f in range(len(heavy)):
            R_local, root, b, tp, _ = heavy[f]
            fh.write(f"R {root[0]:.6f} {root[1]:.6f} {root[2]:.6f}\n")
            for n in SLOTS:
                Rm = R_local[n]
                fh.write("S " + n + " " + " ".join(f"{Rm[r][c]:.6f}" for r in range(3) for c in range(3)) + "\n")
            fh.write("B " + " ".join(f"{v:.6f} {v:.6f}" for v in (*b, *tp)) + "\n")
    print(f"wrote {txt}")


def report(frames, clip="light"):
    spec = CLIPS[clip]
    w, a, r = spec["windup"], spec["active"], spec["recovery"]
    total = w + a + r
    at, rt = w, w + a
    print(f"\n-- blade diagnostics ({clip}, character space) --")
    print(" f  state     tip                       |tip|  tipY   speed  Rgap   Lgap   seat   opp   thumb  elbow_L")
    prev = prev_elbow = None
    for f in range(total):
        R_local, root, base, tip, diag = frames[f]
        R_w, p_w = fk(R_local, root)
        eL = p_w["forearm_L"]
        state = "windup" if f < at else ("active" if f < rt else "recovery")
        sp = length(sub(tip, prev)) if prev is not None else 0
        sp_e = length(sub(eL, prev_elbow)) if prev_elbow is not None else 0
        prev, prev_elbow = tip, eL
        print(f"{f:2d}  {state:8s} ({tip[0]:6.2f},{tip[1]:5.2f},{tip[2]:5.2f})  {length(tip):5.2f}  {tip[1]:5.2f}  {sp:5.2f}  {diag['rightReach']:.3f}  {diag['leftReach']:.3f}  "
              f"{diag['seatDist']:.3f} {diag['palmOpp']:+.2f} {diag['thumb']:+.2f}   ({eL[0]:5.2f},{eL[1]:5.2f},{eL[2]:5.2f}) {sp_e:.2f}")
    for x, y in ((at - 1, at), (rt - 1, rt)):
        d = length(sub(frames[y][3], frames[x][3]))
        print(f"boundary f{x}->f{y}: tip delta {d:.4f}")
    for f, label in ((0, "entry"), (total - 1, "exit")):
        _, _, base, tip, _ = frames[f]
        print(f"{label}: base_f {fighter(base)} tip_f {fighter(tip)}")
    print(f"ready guard_f {READY_GUARD}")


# ------------------------------------------------------------------ Blender scene (bpy only)
def build_blender_scene(all_frames, blend_path):
    import bpy
    from mathutils import Matrix, Vector

    # character space (+Z forward, +X left, +Y up) -> blender (+Y forward, -X right, +Z up):
    # swap y and z. Rotations conjugate by the same permutation.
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

    # One rig + blade per clip, hand pose keys live in the actions: open the
    # .blend, select the rig, scrub — the keys below are real pose keys you can
    # drag in the graph editor (Bezier). The per-frame bake above is exported.
    scene = bpy.context.scene
    scene.render.fps = 60
    scene.frame_start, scene.frame_end = 1, 161

    for clip in ("light", "heavy"):
        suffix = clip
        arm_obj = _make_rig(suffix)
        blade = _make_blade(suffix)
        frames = all_frames[clip]
        offset = 0 if clip == "light" else 100
        spec = CLIPS[clip]
        keys = _keys_with(0, spec["body"], spec["n"] - 1)
        root_keys = spec["root"]

        def _anim(obj, name):
            act = bpy.data.actions.new(name=name)
            obj.animation_data_create()
            obj.animation_data.action = act
            try:
                obj.animation_data.action_slot = obj.animation_data.action_suitable_slots[0]
            except Exception:
                pass
            return act

        rig_action = _anim(arm_obj, f"{clip.capitalize()}SwingRig")
        blade_action = _anim(blade, f"{clip.capitalize()}SwingBlade")

        # hand pose keys for the sword arm/body; the off-hand gets one solved key
        # per grip frame so the .blend replays the baked pose exactly.
        solved_bones = ("upperarm_L", "forearm_L", "hand_L")
        for name in SLOTS:
            by_f = {fr: rxyz(eul) for fr, eul in keys[name]}
            if name in solved_bones:
                for fi, frame in enumerate(frames):
                    if grip_weight(clip, fi) > 0:
                        by_f[fi] = frame[0][name]
            pb = arm_obj.pose.bones[name]
            pb.rotation_mode = 'QUATERNION'
            for fr, R in sorted(by_f.items()):
                q = quat_of(R)
                pb.rotation_quaternion = (q[0], q[1], q[2], q[3])
                pb.keyframe_insert("rotation_quaternion", frame=offset + fr + 1)
        # root travel keys on the armature object
        for fr, rv in root_keys:
            arm_obj.location = to_bl(rv)
            arm_obj.keyframe_insert("location", frame=offset + fr + 1)
        # blade keys ride the baked capsule so the .blend matches the export
        for fi, frame in enumerate(frames):
            R_local, root, base, tip, _ = frame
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

        # Bezier interpolation on the pose keys (the hand-authored easing);
        # blade keys stay LINEAR so the .blend replays the baked frames exactly.
        for act in (rig_action,):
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
                    kp.interpolation = 'BEZIER'
                    kp.handle_left_type = 'AUTO_CLAMPED'
                    kp.handle_right_type = 'AUTO_CLAMPED'
        for act in (blade_action,):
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

    bpy.ops.mesh.primitive_plane_add(size=6, location=(0, 0, 0))
    sun = bpy.data.lights.new("sun", 'SUN')
    sun.energy = 4
    sun_obj = bpy.data.objects.new("sun", sun)
    sun_obj.rotation_euler = (0.9, 0.2, 0.6)
    bpy.context.collection.objects.link(sun_obj)

    os.makedirs(os.path.dirname(os.path.abspath(blend_path)) or ".", exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(blend_path))
    print("wrote", blend_path)


def _rot_angle(A, B):
    tr = sum(A[i][j] * B[i][j] for i in range(3) for j in range(3))
    return math.degrees(math.acos(max(-1.0, min(1.0, (tr - 1.0) / 2.0))))


def verify(all_frames):
    """Hard numeric checks on the baked off-hand grip and pose continuity.
    Fails (exit 1) instead of trusting the solver by eye."""
    problems = []
    for clip in ("light", "heavy"):
        frames = all_frames[clip]
        n = CLIPS[clip]["n"]
        assert len(frames) == n, (clip, len(frames), n)
        grip_f = max_seat = max_elbow = max_rot = 0
        min_opp = min_thumb = 1.0
        prev_elbow = prev_R = None
        for f, (R_local, root, base, tip, diag) in enumerate(frames):
            R_w, p_w = fk(R_local, root)
            grip = diag.get("gripWeight", grip_weight(clip, f))
            gd = grip_diag(R_local, root)
            seat, opp, thumb = gd["seatDist"], gd["palmOpp"], gd["thumb"]
            eL = p_w["forearm_L"]
            if prev_elbow is not None:
                step = length(sub(eL, prev_elbow))
                max_elbow = max(max_elbow, step)
                if step > .32:
                    problems.append(f"{clip} f{f}: elbow jumped {step:.3f} m")
            if prev_R is not None:
                for name in ("upperarm_L", "forearm_L", "hand_L"):
                    ang = _rot_angle(prev_R[name], R_local[name])
                    max_rot = max(max_rot, ang)
                    if ang > 145.0:
                        problems.append(f"{clip} f{f}: {name} rotated {ang:.1f} deg in one frame")
            prev_elbow, prev_R = eL, R_local
            for name in SLOTS:
                R = R_local[name]
                for c in range(3):
                    col_v = col(R, c)
                    if abs(length(col_v) - 1.0) > .002 or abs(dot(col_v, col(R, (c + 1) % 3))) > .002:
                        problems.append(f"{clip} f{f}: {name} is not a pure rotation")
            if abs(length(sub(tip, base)) - BLADE_LEN) > 1e-4:
                problems.append(f"{clip} f{f}: blade length {length(sub(tip, base)):.5f}")
            if f in (0, n - 1):
                for name in SLOTS:
                    if _rot_angle(R_local[name], rxyz(READY[name][1])) > .01:
                        problems.append(f"{clip} f{f}: {name} is not in the READY pose")
            if grip >= .999:
                grip_f += 1
                max_seat = max(max_seat, seat)
                min_opp = min(min_opp, opp)
                min_thumb = min(min_thumb, thumb)
                # If the right hand itself is past arm reach, the left hand can only
                # get as close as the reach deficit — never accept a bigger gap.
                limit = max(.030, diag.get("leftReach", 0.0) + .005)
                if seat > limit:
                    problems.append(f"{clip} f{f}: off-hand {seat:.3f} m off the seat (limit {limit:.3f})")
                if opp < .95:
                    problems.append(f"{clip} f{f}: palms not opposed ({opp:+.3f})")
                if thumb < .95:
                    problems.append(f"{clip} f{f}: thumblines not anti-parallel ({thumb:+.3f})")
        print(f"verify {clip}: {grip_f} grip frames, worst seat {max_seat:.4f} m, "
              f"min palmOpp {min_opp:+.3f}, min thumb {min_thumb:+.3f}, "
              f"max elbow step {max_elbow:.3f} m, max joint step {max_rot:.1f} deg")
    if problems:
        for p in problems[:30]:
            print("FAIL:", p, file=sys.stderr)
        if len(problems) > 30:
            print(f"FAIL: ... and {len(problems) - 30} more", file=sys.stderr)
        raise SystemExit(1)
    print("verify ok")


def _read_npz_frames(path):
    """Read the checked-in baked arrays with stdlib only (no numpy inside Blender)."""
    def npy(name):
        with zipfile.ZipFile(path) as z:
            raw = z.read(name + ".npy")
        assert raw[:6] == b"\x93NUMPY" and raw[6] == 1, name
        hlen = struct.unpack("<H", raw[8:10])[0]
        hdr = raw[10:10 + hlen].decode("latin1")
        shape = tuple(int(x) for x in hdr.split("'shape': (")[1].split(")")[0].split(",") if x.strip())
        count = 1
        for d in shape:
            count *= d
        vals = struct.unpack("<%dd" % count, raw[10 + hlen:])
        out, k = [], 0
        def build(dims):
            nonlocal k
            if len(dims) == 1:
                r = list(vals[k:k + dims[0]])
                k += dims[0]
                return r
            return [build(dims[1:]) for _ in range(dims[0])]
        return build(shape)

    def frames_for(suffix):
        R, root, base, tip = (npy(n + suffix) for n in ("R", "root", "base", "tip"))
        return [({slot: tuple(tuple(row) for row in R[f][i]) for i, slot in enumerate(SLOTS)},
                 tuple(root[f]), tuple(base[f]), tuple(tip[f]), {}) for f in range(len(R))]
    return {"light": frames_for(""), "heavy": frames_for("_heavy")}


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
    ap.add_argument("--verify", action="store_true",
                    help="check the checked-in baked clips only (do not rewrite)")
    args = ap.parse_args(argv)

    if args.verify:
        verify(_read_npz_frames(args.npz))
        return

    all_frames = bake_all()
    verify(all_frames)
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

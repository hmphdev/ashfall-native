#!/usr/bin/env python3
"""Baked attack clips for the rigid-part duel rigs (the engine's loc[] contract).

One clip = per frame, per rig slot: a 3x3 world rotation in character space (+Z forward,
+X the character's left, sword side -X), a hips root offset, and the sword blade capsule
(fighter space: x mirrored, ready{} guard matches swordPose() bit for bit). Rotation-only
data composes for every character: evalRig applies each slot about its own pivot, so the
clips are pivot-independent; only the blade needs a reference skeleton (pivots averaged
from rig.json).

Authoring model: body joints take euler keys (degrees); the right arm is IK-solved from
authored wrist + blade-direction keys (same law-of-cosines + pole construction as
weapon_arm::aim), so the cut itself is authored as the blade's path. Frame 0 and the last
recovery frame reproduce the shipped procedural ready pose, so entering and leaving a
clip does not pop.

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
# REST palm frame (frame(down, z), down = forearm direction), so the palm centre rides the
# rest palm's +X and the blade its +Y; aim()'s inverseRotation(restPalm) cancels these.
BLADE_LEN = 1.06
GRIP_TO_BASE = .086  # drawSword's grip centre sits .086 below the guard along the blade
_PALM_LEN = .075

# ready{} from combat.cpp, in character space (fighter x mirrored; fighter +z = forward):
#   guard_f (.31, 1.09, .30), dir_f (sin yaw cosP, sinP, cos yaw cosP) with yaw .56 pitch .96
READY_GUARD = np.array([-.31, 1.09, .30])
READY_DIR = np.array([-np.sin(.56) * np.cos(.96), np.sin(.96), np.cos(.56) * np.cos(.96)])
READY_GRIP = READY_GUARD - READY_DIR * GRIP_TO_BASE

def norm(v):
    v = np.asarray(v, float)
    return v / np.linalg.norm(v)

# rest palm frame from the raw forearm direction (constant — pivots never rotate)
_DOWN = norm(PIVOT["hand_R"] - PIVOT["forearm_R"])
_REST_PALM = frame(_DOWN, [0, 0, 1])
GRIP_LOCAL = _REST_PALM[:, 0] * _PALM_LEN
DIR_LOCAL = _REST_PALM[:, 1]

# grip-centre keys (character space) and blade-direction keys; eased between, dirs renormalised.
# Timeline: 0..12 windup (coil, blade high over the right shoulder), 13..19 active (the cut),
# 20..36 recovery (follow-through low, return to ready). The blade must be still at every
# state hand-off (the rig test enforces < 1cm across windup/active/recovery boundaries), so
# the chamber holds through f13 and the follow-through settles before f20; the whip itself is
# a 5-tick burst inside Active.
GRIP_KEYS = [
    (0, READY_GRIP), (4, [-.30, 1.06, .12]), (8, [-.33, 1.22, -.02]),
    (12, [-.32, 1.30, -.10]), (13, [-.32, 1.30, -.10]),
    (14, [-.31, 1.28, -.02]), (15, [-.18, 1.14, .36]), (16, [-.06, 1.12, .50]),
    (17, [.00, 1.05, .48]), (18, [.03, .94, .46]),
    (19, [.04, .90, .44]), (20, [.04, .90, .44]),
    (22, [.12, .88, .40]), (26, [.16, .90, .32]), (31, [-.10, .97, .27]),
    (36, READY_GRIP),
]
DIR_KEYS = [
    (0, READY_DIR), (4, [-.35, .72, .60]), (8, [-.28, .90, -.05]),
    (12, [-.15, .92, -.36]), (13, [-.15, .92, -.36]),
    (14, [-.16, .82, .10]), (15, [-.10, .42, .90]), (16, [-.03, .12, .99]),
    (17, [.08, -.12, .99]), (18, [.22, -.28, .93]),
    (19, [.30, -.32, .89]), (20, [.30, -.32, .89]),
    (22, [.42, -.08, .90]), (26, [.44, .15, .88]), (31, [-.06, .60, .79]),
    (36, READY_DIR),
]
ROOT_KEYS = [
    (0, [0, 0, 0]), (8, [0, -.02, -.04]), (12, [0, -.04, -.07]),
    (16, [-.05, -.07, .19]), (19, [-.05, -.08, .21]), (24, [-.01, -.04, .07]),
    (31, [0, 0, 0]), (36, [0, 0, 0]),
]
# per key-pair easing: linear whip through the strike, smooth everywhere else
LINEAR_SPANS = {(14, 16), (16, 18)}

BODY_KEYS = {
    "hips":   {"y": [(0, 0), (12, -14), (16, 14), (19, 10), (28, 2), (36, 0)]},
    "torso":  {"y": [(0, 0), (8, 6), (12, 22), (16, -24), (19, -18), (27, -6), (36, 0)],
               "x": [(0, 0), (12, 4), (16, 11), (20, 8), (30, 2), (36, 0)]},
    "head":   {"y": [(0, 0), (12, 9), (16, -7), (26, -2), (36, 0)]},
    "upperarm_L": {"x": [(0, -26), (12, -68), (16, -30), (26, -38), (36, -26)],
                   "z": [(0, 7), (12, 20), (16, 10), (36, 7)]},
    "forearm_L":  {"x": [(0, -54), (12, -84), (16, -58), (26, -60), (36, -54)]},
    # legs: start and end in the shipped duel-idle bend (thigh_R -18, thigh_L -2, shin 15.5, foot -5.5)
    "thigh_R": {"x": [(0, -18), (12, -4), (16, 22), (20, 24), (28, 8), (36, -18)]},
    "thigh_L": {"x": [(0, -2), (12, -14), (16, -26), (24, -18), (36, -2)]},
    "shin_R":  {"x": [(0, 15.5), (12, 8), (16, 26), (20, 28), (30, 10), (36, 15.5)]},
    "shin_L":  {"x": [(0, 15.5), (12, 24), (16, 32), (24, 20), (36, 15.5)]},
    "foot_R":  {"x": [(0, -5.5), (16, -14), (24, -8), (36, -5.5)]},
    "foot_L":  {"x": [(0, -5.5), (12, -10), (16, -16), (24, -10), (36, -5.5)]},
}

def track_value(keys, f):
    """Piecewise-eased scalar track."""
    if f <= keys[0][0]:
        return keys[0][1]
    for (f0, v0), (f1, v1) in zip(keys, keys[1:]):
        if f <= f1:
            t = 0.0 if f1 == f0 else (f - f0) / (f1 - f0)
            if (f0, f1) not in LINEAR_SPANS:
                t = smooth(t)
            return v0 + (v1 - v0) * t
    return keys[-1][1]

def vec_track(keys, f):
    return np.array([track_value([(a, float(b[i])) for a, b in keys], f) for i in range(3)])

def body_rotation(part, f):
    axes = BODY_KEYS.get(part, {})
    return rxyz([track_value(axes.get(k, [(0, 0)]), f) for k in "xyz"])

# ---------------------------------------------------------------- right-arm IK (weapon_arm.h in numpy)
def aim_arm(S, E, W, grip_target, blade_dir):
    """Torso-space rotations (upper, fore, hand) placing the grip centre at `grip_target` —
    WHICH IS SHOULDER-RELATIVE, exactly like weapon_arm::aim's `target` (blade.base −
    parent.point(S) pulled through inv.dir) — with the blade along `blade_dir`. S/E/W are used
    only for their differences (limb lengths, rest frames, rest palm)."""
    a = np.linalg.norm(E - S)
    b = np.linalg.norm(W - E)
    palm_len = .075
    base_dir = norm(blade_dir)
    grip = np.asarray(grip_target, float)
    # palmDir: as close to forward (+Z) as the grip plane allows (aim projects the swing vector)
    palm_dir = norm(np.cross(norm(np.cross(base_dir, [0, 0, 1])), base_dir))
    want_wrist = grip - palm_dir * palm_len
    reach_vec = want_wrist
    d = np.linalg.norm(reach_vec)
    aim_dir = reach_vec / max(d, 1e-6)
    down = norm(W - E)
    bend = frame(aim_dir, [-1, -.55, -.22])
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
    H = frame(palm_dir, base_dir) @ inv_rot(rest_palm)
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
    # body joints (identity for the solved right chain)
    R_local = {n: np.eye(3) for n in SLOTS}
    for n in BODY_KEYS:
        R_local[n] = body_rotation(n, f)
    root = vec_track(ROOT_KEYS, f)

    # first pass FK for the torso chain (parents of the arm)
    R_w, p_w = fk(R_local, root)
    Rt, pt = R_w["torso"], p_w["torso"]
    inv_t = inv_rot(Rt)
    # weapon_arm::aim's exact frame mixing: pivots stay RAW (parent-frame constants), only the
    # targets are pulled into torso space via the inverse torso rotation
    S, E, W = PIVOT["upperarm_R"], PIVOT["forearm_R"], PIVOT["hand_R"]
    t_t = p_w["torso"] - Rt @ PIVOT["torso"]  # translation part of the accumulated torso xf
    shoulder_world = Rt @ S + t_t             # parent.point(S)
    grip_t = inv_t @ (vec_track(GRIP_KEYS, f) - shoulder_world)
    dir_t = inv_t @ norm(vec_track(DIR_KEYS, f))
    U_l, F_l, H_l = aim_arm(S, E, W, grip_t, dir_t)
    # locals compose parent-first: forearm local rides under the upper arm, hand under the
    # forearm (weapon_arm stores inv(U)*F and inv(F)*palm for exactly this composition)
    R_local["upperarm_R"] = U_l
    R_local["forearm_R"] = inv_rot(U_l) @ F_l
    R_local["hand_R"] = inv_rot(F_l) @ H_l

    # final FK with the solved arm; blade = hand palm frame (DIR_LOCAL rides the palm's +Y)
    R_w, p_w = fk(R_local, root)
    hand_R, hand_p = R_w["hand_R"], p_w["hand_R"]
    grip = hand_p + hand_R @ GRIP_LOCAL
    base = grip + norm(hand_R @ DIR_LOCAL) * GRIP_TO_BASE
    tip = base + norm(hand_R @ DIR_LOCAL) * BLADE_LEN

    diag = dict(wrist=hand_p, base=base, tip=tip)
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
    print(" f  state     tip                       |tip|  tipY   speed")
    prev = None
    for f in range(FRAMES):
        _, _, base, tip, _ = frames[f]
        state = "windup" if f < ACTIVE_AT else ("active" if f < RECOVERY_AT else "recovery")
        sp = np.linalg.norm(tip - prev) if prev is not None else 0
        prev = tip
        print(f"{f:2d}  {state:8s} ({tip[0]:6.2f},{tip[1]:5.2f},{tip[2]:5.2f})  {np.linalg.norm(tip):5.2f}  {tip[1]:5.2f}  {sp:5.2f}")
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

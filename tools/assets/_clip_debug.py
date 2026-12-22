#!/usr/bin/env python3
"""Debug stick-figure views of the baked combat clip (no GPU needed).
Draws the FK skeleton (bones between pivots) + blade capsule for chosen frames,
from 3 angles. Output: _clip_debug.png (contact sheet)."""
import os
import sys
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyArrow

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import rig
from blender_combat import PIVOT, PARENT, SLOTS, fk, sample, READY_GUARD, READY_TIP  # noqa: E402 (same solver, stdlib)

data = np.load(os.path.join(HERE, "combat_clips.npz"), allow_pickle=False)
R, root, base, tip = data["R"], data["root"], data["base"], data["tip"]
seg = data["segments"]
FRAMES = len(R)

# bones: parent -> child pairs worth drawing
BONES = [
    ("hips", "torso"), ("torso", "head"),
    ("torso", "upperarm_L"), ("upperarm_L", "forearm_L"), ("forearm_L", "hand_L"),
    ("torso", "upperarm_R"), ("upperarm_R", "forearm_R"), ("forearm_R", "hand_R"),
    ("hips", "thigh_L"), ("thigh_L", "shin_L"), ("shin_L", "foot_L"),
    ("hips", "thigh_R"), ("thigh_R", "shin_R"), ("shin_R", "foot_R"),
]

def skeleton(f):
    R_local = {n: R[f, i] for i, n in enumerate(SLOTS)}
    Rw, pw = fk(R_local, root[f])
    return pw

def blade_pts(f):
    b, t = base[f], tip[f]
    mids = [b + (t - b) * s for s in (0.09, 0.12)]  # grip/guard hints
    return b, t, mids

KEY = [0, 6, 11, 13, 14, 15, 16, 17, 18, 19, 22, 26, 30, 36]

def draw_frame(ax, f, azim, elev):
    pw = skeleton(f)
    for a, b in BONES:
        pa, pb = pw[a], pw[b]
        ax.plot([pa[0], pb[0]], [pa[2], pb[2]], [pa[1], pb[1]], "-o", ms=2, lw=1.6,
                color="#4477aa")
    b0, t0, mids = blade_pts(f)
    ax.plot([b0[0], t0[0]], [b0[2], t0[2]], [b0[1], t0[1]], lw=3, color="#dd4444")
    # ground square + facing line (+Z forward)
    ax.plot([-0.4, 0.4, 0.4, -0.4, -0.4], [-0.4, -0.4, 0.4, 0.4, -0.4], [0]*5, color="#999")
    ax.plot([0, 0], [0, 0.6], [0, 0], color="#2a2")
    state = "wind" if f < seg[1] else ("act" if f < seg[2] else "rec")
    ax.set_title(f"f{f} {state}", fontsize=8)
    ax.set_box_aspect((1, 1, 1))
    ax.set_xlim(-1.3, 1.3); ax.set_ylim(-1.3, 1.3); ax.set_zlim(0, 2.5)
    ax.view_init(elev=elev, azim=azim)
    ax.set_axis_off()

fig = plt.figure(figsize=(3.2 * len(KEY), 3.2 * 3))
views = [(20, 8, "front-right"), (-70, 8, "right side"), (90, 4, "from +X (left)")]
for r, (az, el, name) in enumerate(views):
    for c, f in enumerate(KEY):
        ax = fig.add_subplot(3, len(KEY), r * len(KEY) + c + 1, projection="3d")
        draw_frame(ax, f, az, el)
fig.suptitle("baked light clip: blue = body bones, red = blade, green = facing", y=0.995)
fig.tight_layout()
fig.savefig(os.path.join(HERE, "_clip_debug.png"), dpi=90)
print("wrote", os.path.join(HERE, "_clip_debug.png"))

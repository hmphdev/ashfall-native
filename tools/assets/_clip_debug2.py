#!/usr/bin/env python3
"""Bigger single-view views of the whip frames + tip speed/height plots."""
import os
import sys
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from blender_combat import PIVOT, fk, sample, READY_GUARD, READY_TIP  # noqa: E402 (same solver, stdlib)
import rig  # noqa

data = np.load(os.path.join(HERE, "combat_clips.npz"), allow_pickle=False)
R, root, base, tip = data["R"], data["root"], data["base"], data["tip"]
seg = data["segments"]
SLOTS = [str(s) for s in data["slots"]]
FRAMES = len(R)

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

# --- 1. big side view, whip frames f12..f20 ----------------------------------
KEY = [12, 13, 14, 15, 16, 17, 18, 19, 20, 22]
fig = plt.figure(figsize=(3.6 * len(KEY), 4.0))
for c, f in enumerate(KEY):
    ax = fig.add_subplot(1, len(KEY), c + 1, projection="3d")
    pw = skeleton(f)
    for a, b in BONES:
        pa, pb = pw[a], pw[b]
        ax.plot([pa[0], pb[0]], [pa[2], pb[2]], [pa[1], pb[1]], "-o", ms=2.5, lw=2, color="#4477aa")
    b0, t0 = base[f], tip[f]
    ax.plot([b0[0], t0[0]], [b0[2], t0[2]], [b0[1], t0[1]], lw=4, color="#dd4444")
    # tip trail up to this frame
    tr = tip[: f + 1]
    ax.plot(tr[:, 0], tr[:, 2], tr[:, 1], lw=1, color="#dd4444", alpha=.4)
    ax.plot([0, 0], [0, .7], [0, 0], color="#2a2", lw=2)
    st = "wind" if f < seg[1] else ("act" if f < seg[2] else "rec")
    ax.set_title(f"f{f} {st}", fontsize=9)
    ax.set_box_aspect((1, 1, 1))
    ax.set_xlim(-1.2, 1.2); ax.set_ylim(-1.2, 1.2); ax.set_zlim(0, 2.5)
    ax.view_init(elev=6, azim=-80)   # near-pure right-side view
    ax.set_axis_off()
fig.suptitle("strike frames, right side (facing +Z to the right)", y=0.99)
fig.tight_layout()
fig.savefig(os.path.join(HERE, "_clip_whip.png"), dpi=100)
print("wrote _clip_whip.png")

# --- 2. speed + height + lateral curves --------------------------------------
sp = np.linalg.norm(np.diff(tip, axis=0), axis=1)
fig, axs = plt.subplots(3, 1, figsize=(10, 8), sharex=True)
x = np.arange(FRAMES)
axs[0].plot(x, np.concatenate([[0], sp]), lw=2)
for s in seg: axs[0].axvline(s, color="k", ls=":", lw=1)
axs[0].set_ylabel("tip speed\n(m/frame)")
axs[0].set_title("blade tip speed — a strike should peak AT/RIGHT AFTER contact, not trail off")
axs[1].plot(x, tip[:, 1], lw=2)
for s in seg: axs[1].axvline(s, color="k", ls=":", lw=1)
axs[1].set_ylabel("tip height (m)")
axs[1].set_title("tip height")
axs[2].plot(x, tip[:, 0], lw=2, label="tip x (left-right)")
axs[2].plot(x, tip[:, 2], lw=2, label="tip z (fwd/back)")
for s in seg: axs[2].axvline(s, color="k", ls=":", lw=1)
axs[2].set_ylabel("tip lateral (m)"); axs[2].legend()
axs[2].set_xlabel("frame  (windup 0-12 | active 13-19 | recovery 20-36)")
fig.tight_layout()
fig.savefig(os.path.join(HERE, "_clip_speed.png"), dpi=100)
print("wrote _clip_speed.png")

# --- 3. top view of tip arc ---------------------------------------------------
fig = plt.figure(figsize=(6, 6))
ax = fig.add_subplot(projection="3d")
tr = tip
ax.plot(tr[:, 0], tr[:, 2], tr[:, 1], lw=2, color="#dd4444")
ax.scatter(*tr[0], color="g", s=40); ax.scatter(*tr[-1], color="b", s=40)
ax.scatter(*tr[seg[1]], color="k", s=40); ax.scatter(*tr[seg[2]], color="r", s=40)
ax.set_box_aspect((1, 1, 1.2)); ax.set_xlabel("x"); ax.set_ylabel("z"); ax.set_zlabel("y")
ax.set_title("tip path, green=start black=active red=recovery blue=end")
fig.savefig(os.path.join(HERE, "_clip_arc.png"), dpi=100)
print("wrote _clip_arc.png")

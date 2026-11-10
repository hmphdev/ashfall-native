#!/usr/bin/env python3
"""Soft-body chest pipeline test (task 3 of the soft-chest feature).

Builds mara, odile, kai and nell the way build_assets.py does and checks the asset-side
contract the engine consumes (tasks 1-2): rig parts soft_L/soft_R (parent: the torso, a
`soft` float field), the region's vertexPart re-pointed at them, and the geometry morphed
by the recipe's bust size — while bust=0 and seed-base characters stay untouched.

    cd tools/assets && python3 test_soft_chest.py
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import anime  # noqa: E402
import lod  # noqa: E402
import rig  # noqa: E402

TORSO = rig.PART["torso"]
HEIGHT = {n: anime.RECIPES[n].get("height", 1.0) for n in ("mara", "odile", "nell")}
BUST = {n: anime.RECIPES[n]["bust"] for n in ("mara", "odile", "nell")}


def main():
    gen = anime.Generator()
    meshes = {n: gen.build(n, anime.RECIPES[n]) for n in ("mara", "odile", "kai", "nell")}
    entries = {n: rig.entry(meshes[n][0]) for n in meshes}
    ok = []

    # ---- 1. mara/odile: soft parts exist, carry the soft field, sit on the chest front
    for name in ("mara", "odile"):
        e, size, soft = entries[name], BUST[name][0], BUST[name][1]
        names = [p["name"] for p in e["parts"]]
        torso_pv = np.array(e["parts"][TORSO]["pivot"])
        for side in ("soft_L", "soft_R"):
            assert side in names, f"{name}: no {side} part ({names})"
            p = e["parts"][names.index(side)]
            assert p["parent"] == TORSO, f"{name}.{side}: parent {p['parent']} != torso"
            assert abs(p["soft"] - soft) < 1e-9, f"{name}.{side}: soft field {p['soft']} != {soft}"
            pv = np.array(p["pivot"])
            assert pv[2] > torso_pv[2], f"{name}.{side}: pivot z {pv[2]} not in front of the torso"
            assert 0.05 * HEIGHT[name] < pv[1] - torso_pv[1] < 0.35 * HEIGHT[name], \
                f"{name}.{side}: pivot y {pv[1]} outside the chest band"
            assert abs(pv[0]) < 0.16 * HEIGHT[name], f"{name}.{side}: pivot x {pv[0]} off the chest"
        iL, iR = names.index("soft_L"), names.index("soft_R")
        assert np.array(e["parts"][iL]["pivot"])[0] * np.array(e["parts"][iR]["pivot"])[0] < 0, \
            f"{name}: soft pivots not on opposite sides"
        assert len(e["parts"]) <= 64, f"{name}: {len(e['parts'])} parts, over the engine budget"
        ok.append(f"{name}: soft_L/soft_R ok (soft={soft}, {len(e['parts'])} parts)")

        # every part has vertices (verify_rig parity), region verts point at the soft parts
        vp = np.array(e["vertexPart"])
        P = meshes[name][0].merged()[0]["p"]
        assert len(vp) == len(P)
        counts = np.bincount(vp, minlength=len(e["parts"]))
        assert counts.min() > 0, f"{name}: part {counts.argmin()} has no vertices"
        side_stats = {s["name"]: s for s in anime.SOFT_STATS[name]["sides"]}
        for i, side in ((iL, "soft_L"), (iR, "soft_R")):
            pv, rad = np.array(e["parts"][i]["pivot"]), side_stats[side]["radius"] * HEIGHT[name]
            d = np.linalg.norm(P - pv, axis=1)
            core = (d < 0.6 * rad) & (vp == TORSO)  # torso verts inside the support: must be soft verts
            assert (vp[core] == i).all(), f"{name}.{side}: {int((vp[core] != i).sum())} core verts not on the soft part"
            near = vp == i
            assert near.sum() >= 30, f"{name}.{side}: only {near.sum()} soft verts"
            assert d[near].max() < rad * max(size, 1.0) * 1.35, f"{name}.{side}: soft verts stray from the pivot"
            ok.append(f"{name}.{side}: {int(near.sum())} verts, radius {rad:.3f}")

    # ---- 2. the morph: odile (size 1.25) vs her bust=0 twin, and vs mara (size 1.0 = pre-morph)
    o0 = gen.build("odile0", dict(anime.RECIPES["odile"], bust=0))[0]
    Pm, P0 = meshes["odile"][0].merged()[0]["p"], o0.merged()[0]["p"]
    assert len(Pm) == len(P0), "odile: the morph changed the vertex count"
    disp = np.linalg.norm(Pm - P0, axis=1)
    assert disp.max() > 0.008, f"odile: max displacement {disp.max():.4f} m, morph not applied"
    assert (disp > 0.001).sum() > 300, f"odile: only {int((disp > 0.001).sum())} verts moved"
    ok.append(f"odile: morph applied, max {disp.max() * 100:.1f} cm, {int((disp > 0.001).sum())} verts moved")

    m0 = gen.build("mara0", dict(anime.RECIPES["mara"], bust=0))[0]
    dm = np.linalg.norm(meshes["mara"][0].merged()[0]["p"] - m0.merged()[0]["p"], axis=1)
    assert dm.max() < 1e-6, f"mara: size 1.0 moved verts by {dm.max()}"  # mara = the pre-morph body

    def mean_d(name):
        e, P = entries[name], meshes[name][0].merged()[0]["p"]
        names = [p["name"] for p in e["parts"]]
        return [np.linalg.norm(P[np.array(e["vertexPart"]) == names.index(s)] - np.array(e["parts"][names.index(s)]["pivot"]),
                               axis=1).mean() for s in ("soft_L", "soft_R")]

    mo, ma = mean_d("odile"), mean_d("mara")
    assert mo[0] > ma[0] and mo[1] > ma[1], f"odile's region verts {mo} not farther than mara's {ma}"
    ok.append(f"odile region verts farther from the pivots than mara's: {[round(x, 4) for x in mo]} vs {[round(x, 4) for x in ma]}")

    # ---- 2b. cloth fit: the Tops/Bottoms shells seat on the skin (pulled in by mm-cm), never blown out
    orig_fit = anime._Out.cloth_fit
    anime._Out.cloth_fit = lambda self, P, part, tri=None, n=None: part
    try:
        nofit = gen.build("mara_nofit", anime.RECIPES["mara"])[0]
    finally:
        anime._Out.cloth_fit = orig_fit
    seat = np.linalg.norm(meshes["mara"][0].merged()[0]["p"] - nofit.merged()[0]["p"], axis=1)
    assert seat.max() > 0.004, f"mara: the cloth fit moved nothing (max {seat.max()})"
    assert (seat > 0.002).sum() > 200, f"mara: only {int((seat > 0.002).sum())} verts seated"
    assert seat.max() < 0.05, f"mara: the cloth fit moved verts by {seat.max()} m, too far"
    ok.append(f"mara: cloth seated on the body, max {seat.max() * 1000:.0f} mm, {int((seat > 0.002).sum())} verts")

    # ---- 3. kai (seed base) and nell (bust=0): no soft parts, unmorphed
    for name in ("kai", "nell"):
        e = entries[name]
        names = [p["name"] for p in e["parts"]]
        assert "soft_L" not in names and "soft_R" not in names, f"{name}: unexpected soft parts {names}"
        assert not any("soft" in p for p in e["parts"]), f"{name}: unexpected soft field"
        assert name not in anime.SOFT_STATS, f"{name}: soft region was detected"
        assert np.array(e["vertexPart"]).max() < len(rig.PARTS), \
            f"{name}: vertexPart beyond the base rig"
        ok.append(f"{name}: no soft parts ({len(names)} parts)")

    # a real LOD: mara's _lod1 rig must carry the same part list (the engine's build guard requires
    # equal part counts/order) and its own vertexPart must still reference the soft handles
    lod1, _ = lod.lods(meshes["mara"][0])
    e1 = rig.entry(lod1)
    names1 = [p["name"] for p in e1["parts"]]
    assert len(names1) == len(entries["mara"]["parts"]), \
        f"mara_lod1: {len(names1)} parts vs the full rig's {len(entries['mara']['parts'])}"
    for side in ("soft_L", "soft_R"):
        assert side in names1, f"mara_lod1: no {side} part ({names1})"
        i = names1.index(side)
        count = int((np.array(e1["vertexPart"]) == i).sum())
        assert count > 0, f"mara_lod1: no vertices reference {side}"
        ok.append(f"mara_lod1.{side}: {count} verts")

    print("\n".join(f"  {x}" for x in ok))
    print("soft chest: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

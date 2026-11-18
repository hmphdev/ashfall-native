#!/usr/bin/env python3
"""Checks rig manifests produced by tools/assets against their mesh packs.

    python3 tools/verify_rig.py [--assets app/src/main/assets]

Exit code 0 if every rig entry is structurally valid, 1 otherwise. This is the contract the engine
consumes: one byte per vertex in pak order, a valid parent tree, pivots inside the mesh. It does not
judge whether the deformation looks good — preview_rig.py does that.
"""
import argparse
import json
import math
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read_mesh_index(path):
    """name -> (vertex count, lo, hi) from an ASHM v1 pak, without reading the vertex data."""
    out = {}
    with open(path, "rb") as f:
        magic, ver, n_mesh, n_layer = struct.unpack("<4sIII", f.read(16))
        if magic != b"ASHM" or ver != 1:
            raise SystemExit(f"{path}: not an ASHM v1 mesh pak")
        for _ in range(n_layer):
            (n,) = struct.unpack("<B", f.read(1))
            f.read(n)
        for _ in range(n_mesh):
            (n,) = struct.unpack("<B", f.read(1))
            name = f.read(n).decode()
            nv, ni = struct.unpack("<II", f.read(8))
            lo = struct.unpack("<3f", f.read(12))
            hi = struct.unpack("<3f", f.read(12))
            out[name] = (nv, lo, hi)
            f.seek(nv * 32 + ni * 4, os.SEEK_CUR)
    return out


def check_entry(name, entry, meshes, problems):
    def bad(msg):
        problems.append(f"{name}: {msg}")

    if name not in meshes:
        bad(f"mesh {name!r} is not in meshes.pak")
        return None
    nv, lo, hi = meshes[name]

    parts = entry.get("parts")
    if not isinstance(parts, list) or not parts:
        bad("parts is missing or empty")
        return None
    if len(parts) > 64:
        bad(f"{len(parts)} parts; the engine budget is 64")

    names, parents, roots = set(), [], 0
    for i, p in enumerate(parts):
        pn = p.get("name")
        if not isinstance(pn, str) or not pn:
            bad(f"part {i} has no name")
        elif pn in names:
            bad(f"duplicate part name {pn!r}")
        else:
            names.add(pn)
        parent = p.get("parent", 0)
        if not isinstance(parent, int) or parent < -1 or parent >= len(parts) or parent == i:
            bad(f"part {i} ({pn}) has bad parent {parent!r}")
        if parent == -1:
            roots += 1
        parents.append(parent)
        pivot = p.get("pivot")
        if not (isinstance(pivot, list) and len(pivot) == 3 and all(
                isinstance(v, (int, float)) and math.isfinite(v) for v in pivot)):
            bad(f"part {i} ({pn}) has bad pivot {pivot!r}")
            continue
        # a joint should sit inside the mesh; allow a little slack for clothing
        for axis in range(3):
            if pivot[axis] < lo[axis] - 0.25 or pivot[axis] > hi[axis] + 0.25:
                bad(f"part {i} ({pn}) pivot {pivot} is outside the mesh bounds {lo}..{hi}")

    if roots != 1:
        bad(f"{roots} roots; expected exactly one (parent -1)")
    else:
        for i in range(len(parts)):
            seen, j = set(), i
            while j != -1:
                if j in seen:
                    bad(f"parent cycle at part {i} ({parts[i].get('name')})")
                    break
                seen.add(j)
                j = parents[j]
                if j < -1 or j >= len(parts):
                    break

    vp = entry.get("vertexPart")
    if not isinstance(vp, list):
        bad("vertexPart is missing")
        return None
    if len(vp) != nv:
        bad(f"vertexPart has {len(vp)} entries, mesh has {nv} vertices")
        return None
    counts = [0] * len(parts)
    for vi, pid in enumerate(vp):
        if not isinstance(pid, int) or pid < 0 or pid >= len(parts):
            bad(f"vertex {vi} has part id {pid!r} (parts: 0..{len(parts) - 1})")
            return None
        counts[pid] += 1
    for i, n in enumerate(counts):
        if n == 0:
            bad(f"part {i} ({parts[i].get('name')}) has no vertices")

    return counts


def check_viewmodel(names, meshes, problems):
    for name in ("vm_sword", "vm_axe"):
        if name not in meshes:
            problems.append(f"viewmodel: {name} is missing from meshes.pak")
            continue
        nv, lo, hi = meshes[name]
        # camera space: +X right, +Y up, -Z forward, origin at the eye, metres
        if not (lo[2] < 0.0 and hi[2] < 0.5):
            problems.append(f"{name}: bounds {lo}..{hi} are not in front of the camera (-Z)")
        if not (-1.5 < lo[1] and hi[1] < 0.5):
            problems.append(f"{name}: bounds {lo}..{hi} look far from the eye in Y")
        if nv == 0:
            problems.append(f"{name}: empty mesh")
    return [n for n in ("vm_sword", "vm_axe") if n in meshes]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--assets", default=os.path.join(ROOT, "app", "src", "main", "assets"))
    args = ap.parse_args()

    rig_path = os.path.join(args.assets, "rig.json")
    pak_path = os.path.join(args.assets, "meshes.pak")
    for p in (rig_path, pak_path):
        if not os.path.isfile(p):
            raise SystemExit(f"missing {p}")

    with open(rig_path) as f:
        rig = json.load(f)
    meshes = read_mesh_index(pak_path)
    problems = []

    wolf_pak = os.path.join(args.assets, "wolf.pak")
    wolf_rig = os.path.join(args.assets, "wolf_rig.json")
    if os.path.isfile(wolf_pak) and os.path.isfile(wolf_rig):
        override = read_mesh_index(wolf_pak)
        with open(wolf_rig) as f:
            override_rig = json.load(f)
        if set(override) == set(override_rig) == {"wolf"}:
            meshes.update(override)
            rig.update(override_rig)
        else:
            problems.append("wolf.pak and wolf_rig.json must each contain only the wolf")
    elif os.path.isfile(wolf_pak) or os.path.isfile(wolf_rig):
        problems.append("wolf.pak and wolf_rig.json must be shipped together")

    print(f"{len(rig)} rig entries, {len(meshes)} meshes")
    for name in sorted(rig):
        counts = check_entry(name, rig[name], meshes, problems)
        if counts:
            print(f"  {name:12s} {len(counts):2d} parts, {sum(counts):5d} verts  "
                  + " ".join(f"{rig[name]['parts'][i].get('name')}={n}" for i, n in enumerate(counts)))

    vms = check_viewmodel(None, meshes, problems)
    if vms:
        print(f"  viewmodels: {', '.join(vms)}")

    if problems:
        print(f"\n{len(problems)} problem(s):")
        for p in problems:
            print(f"  - {p}")
        return 1
    print("\nrig ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Build supplemental tree ASHM/ASHT packs from the checked-in CI outputs."""
import argparse
import hashlib
import os
from pathlib import Path
import sys
import tempfile

# Imports of the native helpers must not create __pycache__ in the repository.
sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ASSETS = HERE.parent
REPO = ASSETS.parent.parent
SOURCE = HERE / "source"
BASE_TEXTURES = REPO / "app/src/main/assets/textures.pak"
sys.path.insert(0, str(ASSETS))

import numpy as np
from PIL import Image
import common
from merge_pak import read_mesh_pak, read_texture_header, write_mesh_pak_merged

BARK = "bark_oak_surplus"
BASE_SHA256 = "64b41d7efa3f29b5441b99c55f0416bb2df4643c153fdcf32aef9d38a2554eb1"
BASE_LAYERS = {"anime_leaf_clump": 3, "bark_pine": 2, "anime_pine_clump": 3}
KINDS = ("oak_a", "oak_b", "pine_a")
OUTPUTS = ("tree_meshes.pak", "tree_textures.pak")


def source_path(lod, kind):
    return SOURCE / f"lod{lod}" / f"ashfall_trees_{kind}.pak"


def output_name(lod, kind):
    prefix = ("af_oak", "af_oak", "af_pine")[KINDS.index(kind)]
    suffix = ("0", "1", "0")[KINDS.index(kind)]
    return f"{prefix}{('', '_mid', '_far')[lod]}_{suffix}"


def sha256(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_inputs():
    expected = {"bark_oak_surplus.png", "bark_oak_surplus.md"}
    expected.update(str(source_path(lod, kind).relative_to(SOURCE))
                    for lod in range(3) for kind in KINDS)
    checksums = {}
    for line in (SOURCE / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
        digest, name = line.split("  ", 1)
        if name in checksums or name not in expected or len(digest) != 64:
            raise ValueError(f"invalid source checksum entry: {line}")
        checksums[name] = digest
    if checksums.keys() != expected:
        raise ValueError("source checksum manifest is incomplete")
    for name, digest in checksums.items():
        if sha256(SOURCE / name) != digest:
            raise ValueError(f"source checksum mismatch: {name}")
    if sha256(BASE_TEXTURES) != BASE_SHA256:
        raise ValueError(f"unexpected base texture pack checksum: {BASE_TEXTURES}")
    base = read_texture_header(BASE_TEXTURES)
    entries = base["entries"]
    names = [entry["name"] for entry in entries]
    if (base["size"], base["levels"], len(names), len(set(names))) != (512, 10, 157, 157):
        raise ValueError("unexpected base texture pack format, count or duplicate names")
    flags = {entry["name"]: entry["flags"] for entry in entries}
    if BARK in flags or any(flags.get(name) != flag for name, flag in BASE_LAYERS.items()):
        raise ValueError("base texture pack is missing required layers or contains surplus bark")


def bark_layer():
    # Same source orientation, float RGB, roughness and neutral normal as
    # hmphdev/ashfall-house-render:bark_image_layer.py.
    path = SOURCE / "bark_oak_surplus.png"
    with Image.open(path) as im:
        if im.size != (common.LAYER_SIZE, common.LAYER_SIZE):
            raise ValueError(f"{path}: expected {common.LAYER_SIZE}x{common.LAYER_SIZE}")
        rgb = np.asarray(im.convert("RGB"), dtype=np.float32) / 255.0
    roughness = np.full(rgb.shape[:2], 0.95, dtype=np.float32)
    return common.Layer(BARK, rgb, roughness, normal=None, cutout=False)


def mesh_records():
    records, names = [], []
    allowed = set(BASE_LAYERS) | {BARK}
    for lod in range(3):
        for kind in KINDS:
            source = read_mesh_pak(source_path(lod, kind))
            if len(source["meshes"]) != 1:
                raise ValueError(f"{kind} LOD{lod}: expected one source mesh")
            mesh = source["meshes"][0]
            if mesh["name"] != f"ashfall_trees_{kind}_lod{lod}":
                raise ValueError(f"unexpected source mesh name: {mesh['name']}")
            local = source["names"]
            if (len(local) != len(set(local)) or not set(local) <= allowed or
                    not len(local) or np.any(mesh["verts"]["layer"] >= len(local))):
                raise ValueError(f"{kind} LOD{lod}: invalid source layer table")
            # The tree geometry and UVs are unchanged. Only these pine exports use
            # the new atlas; firs/redwoods in the base mesh pack keep their own look.
            if kind == "pine_a":
                local = ["pine_sprig" if name == "anime_pine_clump" else name for name in local]
            for name in local:
                if name not in names:
                    names.append(name)
            records.append({"name": output_name(lod, kind), "verts": mesh["verts"],
                            "idx": mesh["idx"], "lo": mesh["lo"], "hi": mesh["hi"],
                            "layers": local})
    return records, names


def build(out_dir):
    out_dir = Path(out_dir).resolve()
    # Never write app assets, source files, other repo files, or symlink aliases to them.
    if out_dir == REPO or REPO in out_dir.parents:
        raise ValueError("--out-dir must be outside the repository")
    if any(os.path.lexists(out_dir / name) for name in OUTPUTS):
        raise FileExistsError("refusing to overwrite an existing output pack")
    verify_inputs()
    records, names = mesh_records()
    out_dir.mkdir(parents=True, exist_ok=True)
    # No output is published until both packs have been written successfully.
    with tempfile.TemporaryDirectory(prefix=".tree-build-", dir=out_dir) as temp:
        temp = Path(temp)
        write_mesh_pak_merged(temp / OUTPUTS[0], records, names)
        common.write_texture_pak(temp / OUTPUTS[1], [bark_layer()])
        # Exclusive creation protects existing outputs, including links.
        published = []
        try:
            for name in OUTPUTS:
                os.link(temp / name, out_dir / name)
                published.append(out_dir / name)
        except OSError:
            for path in published:
                path.unlink()
            raise
    for name in OUTPUTS:
        path = out_dir / name
        print(f"{path}: {path.stat().st_size} bytes, sha256 {sha256(path)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", required=True, help="new output pack location outside this repository")
    args = parser.parse_args()
    try:
        build(args.out_dir)
    except (OSError, ValueError) as exc:
        parser.exit(1, f"error: {exc}\n")


if __name__ == "__main__":
    main()

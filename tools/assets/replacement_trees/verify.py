#!/usr/bin/env python3
"""Verify built tree packs, repeat the build, and detect asset-tree changes."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import build
import common
from merge_pak import read_mesh_pak, read_texture_header
import numpy as np
from PIL import Image

# Independent expectations from the CI source exports, by LOD 0/1/2.
TRIANGLES = {"oak_a": (3467, 1190, 953), "oak_b": (2639, 926, 739),
             "pine_a": (3148, 1583, 593)}
CUTOUT_TRIANGLES = {"oak_a": (2880, 768, 640), "oak_b": (2160, 576, 480),
                    "pine_a": (1272, 602, 260)}
NAMES = {"oak_a": ("af_oak_0", "af_oak_mid_0", "af_oak_far_0"),
         "oak_b": ("af_oak_1", "af_oak_mid_1", "af_oak_far_1"),
         "pine_a": ("af_pine_0", "af_pine_mid_0", "af_pine_far_0")}
LAYER_NAMES = ["bark_oak_surplus", "anime_leaf_clump", "bark_pine", "pine_sprig"]


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def asset_snapshot():
    """Contents and paths of existing game and tool assets, excluding this new directory."""
    roots = (build.REPO / "app/src/main/assets", build.ASSETS, build.REPO / "tools/audio")
    result = {}
    for root in roots:
        for directory, dirs, files in os.walk(root, followlinks=False):
            parent = Path(directory)
            if parent == build.ASSETS:
                dirs[:] = [name for name in dirs if name != build.HERE.name]
            for name in list(dirs):
                path = parent / name
                if path.is_symlink():
                    result[str(path)] = ("link", os.readlink(path))
                    dirs.remove(name)
            for name in files:
                path = parent / name
                result[str(path)] = (("link", os.readlink(path)) if path.is_symlink()
                                     else ("file", build.sha256(path)))
    return result


def run_builder(out_dir, success):
    command = [sys.executable, "-B", str(build.HERE / "build.py"), "--out-dir", str(out_dir)]
    proc = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    require((proc.returncode == 0) == success,
            f"builder exit {proc.returncode} (expected success={success}): {proc.stdout} {proc.stderr}")
    return proc


def check_meshes(out_dir, base, supplemental):
    path = out_dir / "tree_meshes.pak"
    pak = read_mesh_pak(path)  # also rejects truncated data, invalid magic and trailing bytes
    names = pak["names"]
    require(names == LAYER_NAMES and len(names) == len(set(names)), "invalid mesh layer table")
    available = {e["name"]: bool(e["flags"] & 1) for e in base["entries"]}
    available.update({e["name"]: bool(e["flags"] & 1) for e in supplemental["entries"]})
    sprig = read_texture_header(build.REPO / "app/src/main/assets/pine_sprig.pak")
    require((sprig["size"], sprig["levels"]) == (512, 10) and len(sprig["entries"]) == 1, "sprig format")
    pine = sprig["entries"][0]
    require(pine["name"] == "pine_sprig" and (pine["flags"] & 1), "missing pine cutout")
    available[pine["name"]] = True
    require(set(names) <= available.keys(), "unresolved texture names")
    meshes = pak["meshes"]
    actual_names = [m["name"] for m in meshes]
    wanted_names = [NAMES[kind][lod] for lod in range(3) for kind in TRIANGLES]
    require(len(meshes) == 9 and len(set(actual_names)) == 9 and set(actual_names) == set(wanted_names),
            "missing, duplicate or unexpected mesh names")
    by_name = {m["name"]: m for m in meshes}
    for lod in range(3):
        for kind in TRIANGLES:
            label = NAMES[kind][lod]
            source = read_mesh_pak(build.source_path(lod, kind))
            require(len(source["meshes"]) == 1, f"{label}: bad source mesh count")
            src, dst = source["meshes"][0], by_name[label]
            require(src["name"] == f"ashfall_trees_{kind}_lod{lod}", f"{label}: source name")
            verts, idx = dst["verts"], dst["idx"]
            require(len(verts) > 0 and len(idx) == TRIANGLES[kind][lod] * 3, f"{label}: triangle count")
            require(np.all(idx < len(verts)), f"{label}: out-of-range index")
            require(np.all(verts["layer"] < len(names)), f"{label}: out-of-range layer")
            require(np.isfinite(verts["p"]).all() and np.isfinite(verts["uv"]).all(), f"{label}: non-finite vertex")
            require(np.isfinite(dst["lo"]).all() and np.isfinite(dst["hi"]).all(), f"{label}: non-finite bbox")
            require(np.all(dst["lo"] <= dst["hi"]) and
                    np.all(verts["p"] >= dst["lo"] - 1e-5) and
                    np.all(verts["p"] <= dst["hi"] + 1e-5), f"{label}: invalid bbox")
            require(src["lo"].tobytes() == dst["lo"].tobytes() and
                    src["hi"].tobytes() == dst["hi"].tobytes(), f"{label}: bbox bytes changed")
            require(src["idx"].tobytes() == idx.tobytes(), f"{label}: index bytes changed")
            expected = src["verts"].copy()
            require(np.all(expected["layer"] < len(source["names"])), f"{label}: bad source layer")
            remap = np.array([names.index("pine_sprig" if kind == "pine_a" and n == "anime_pine_clump" else n)
                              for n in source["names"]], dtype=np.uint8)
            expected["layer"] = remap[expected["layer"]]
            require(expected.tobytes() == verts.tobytes(), f"{label}: vertex bytes differ after layer remap")
            triangle_layers = verts["layer"][idx.reshape(-1, 3)]
            # World::place dispatches triangles by their first vertex; mixed triangles would be wrong.
            flags = np.array([available[n] for n in names], dtype=bool)[triangle_layers]
            require(np.all(flags == flags[:, :1]), f"{label}: triangle crosses cutout boundary")
            cut = int(flags[:, 0].sum())
            require(cut == CUTOUT_TRIANGLES[kind][lod] and 0 < cut < len(flags),
                    f"{label}: unexpected cutout triangle count {cut}")
            print(f"  {label}: {len(flags)} triangles, {cut} cutout, exact vertices/indices/bbox")


def check_textures(out_dir):
    base = read_texture_header(build.BASE_TEXTURES)
    supp_path = out_dir / "tree_textures.pak"
    supp = read_texture_header(supp_path)
    base_names = [e["name"] for e in base["entries"]]
    entries = supp["entries"]
    require((base["size"], base["levels"], len(base_names)) == (512, 10, 157), "base texture format")
    require(len(set(base_names)) == 157 and build.BARK not in base_names, "base texture duplicate/bark")
    flags = {e["name"]: e["flags"] for e in base["entries"]}
    require(all(flags.get(n) == f for n, f in build.BASE_LAYERS.items()), "base names or cutout flags")
    require((supp["size"], supp["levels"]) == (512, 10), "supplement resolution/mips")
    require(len(entries) == 1 and entries[0]["name"] == "bark_oak_surplus", "supplement layer count/names")
    require(len(base_names) + len(entries) == 158, "combined texture layer count")
    entry = entries[0]
    require(entry["flags"] == 0 and entry["reserved"] == 1, "bark flags or reserved layer count")
    sizes = [max(1, (max(1, 512 >> n) + 3) // 4) ** 2 * 16 for n in range(10)]
    length = sum(sizes)
    directory_size = 16 + 1 + len(entry["name"].encode()) + 24
    require(entry["ao"] == directory_size and entry["al"] == length and
            entry["no"] == directory_size + length and entry["nl"] == length and
            supp_path.stat().st_size == directory_size + length * 2,
            "bad texture offsets, mip dimensions, or length")

    # Independent reconstruction of the authoring layer and checks on actual encoder inputs.
    with Image.open(build.SOURCE / "bark_oak_surplus.png") as im:
        require(im.size == (512, 512) and im.mode == "RGB", "source image resolution/mode")
        source_rgb = np.asarray(im.convert("RGB"), np.float32) / 255.0
    reference = common.Layer("bark_oak_surplus", source_rgb,
                             np.full((512, 512), 0.95, np.float32), normal=None, cutout=False)
    constructed = build.bark_layer()
    require(constructed.name == reference.name and not constructed.cutout and constructed.normal is None and
            np.array_equal(constructed.albedo, reference.albedo) and
            np.array_equal(constructed.alpha, reference.alpha), "bark layer differs from authoring formula")
    original_albedo, original_normal = common.etc2_rgba, common.eac_rg
    albedo_inputs, normal_inputs = [], []
    def capture_albedo(img):
        albedo_inputs.append(img.copy())
        return b""
    def capture_normal(img):
        normal_inputs.append(img.copy())
        return b""
    try:
        common.etc2_rgba, common.eac_rg = capture_albedo, capture_normal
        reference.compress()
    finally:
        common.etc2_rgba, common.eac_rg = original_albedo, original_normal
    require(len(albedo_inputs) == len(normal_inputs) == 10, "incorrect number of mips")
    for level, (alb, normal) in enumerate(zip(albedo_inputs, normal_inputs)):
        size = max(1, 512 >> level)
        require(alb.shape == (size, size, 4) and normal.shape == (size, size, 2),
                f"mip {level}: incorrect alpha/normal dimensions")
        require(np.all(alb[..., 3] == 242) and np.all(normal == 128),
                f"mip {level}: incorrect roughness or neutral normal")
    require(np.array_equal(albedo_inputs[0][..., :3], (source_rgb * 255 + 0.5).astype(np.uint8)),
            "mip 0: RGB source or image orientation changed")
    expected_alb, expected_nrm = reference.compress()
    require([len(x) for x in expected_alb] == sizes and [len(x) for x in expected_nrm] == sizes,
            "encoder output dimensions")
    with supp_path.open("rb") as f:
        f.seek(entry["ao"])
        require(f.read(entry["al"]) == b"".join(expected_alb), "encoded albedo/alpha differs from authoring")
        f.seek(entry["no"])
        require(f.read(entry["nl"]) == b"".join(expected_nrm), "encoded neutral normal differs from authoring")
    print("  textures: 157 base + 1 supplemental = 158; 512x512, 10 mips, RGB/alpha/normal verified")
    return base, supp


def exercise_build(out_dir):
    require(all((out_dir / n).is_file() for n in build.OUTPUTS), "missing output packs")
    before_outputs = {n: build.sha256(out_dir / n) for n in build.OUTPUTS}
    with tempfile.TemporaryDirectory(prefix="ashfall-tree-test-") as tmp:
        temp = Path(tmp)
        repeat = temp / "repeat"
        run_builder(repeat, True)
        require(sorted(p.name for p in repeat.iterdir()) == sorted(build.OUTPUTS), "builder created extra files")
        require({n: build.sha256(repeat / n) for n in build.OUTPUTS} == before_outputs,
                "second build is not byte reproducible")
        run_builder(repeat, False)
        require({n: build.sha256(repeat / n) for n in build.OUTPUTS} == before_outputs,
                "builder overwrote existing output")
        run_builder(build.SOURCE, False)
        run_builder(build.REPO / "app/src/main/assets", False)
        alias = temp / "repo-alias"
        alias.symlink_to(build.REPO, target_is_directory=True)
        run_builder(alias / "app/src/main/assets", False)
        links = temp / "links"
        links.mkdir()
        (links / build.OUTPUTS[0]).symlink_to(build.source_path(0, "oak_a"))
        run_builder(links, False)
    print("  repeat build: byte identical; source, repo, existing output and symlink guards passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", required=True, type=Path, help="directory containing built packs")
    parser.add_argument("--build", action="store_true",
                        help="build first, inside the before/after asset-integrity snapshot")
    args = parser.parse_args()
    snapshot = asset_snapshot()
    try:
        if args.build:
            proc = run_builder(args.out_dir, True)
            print(proc.stdout, end="")
        build.verify_inputs()
        base, supp = check_textures(args.out_dir)
        check_meshes(args.out_dir, base, supp)
        exercise_build(args.out_dir)
    finally:
        after = asset_snapshot()
        changes = sorted(set(snapshot) ^ set(after) | {p for p in snapshot.keys() & after.keys() if snapshot[p] != after[p]})
        if changes:
            raise AssertionError("existing asset files changed during verification: " + ", ".join(changes))
    print(f"  existing asset files: {len(snapshot)} unchanged (game assets, asset tools, audio)")
    print("PASS")


if __name__ == "__main__":
    main()

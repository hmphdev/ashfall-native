#!/usr/bin/env python3
"""Re-paint only the tiling ground layers and merge them into the world paks.

These four layers (plus the handful of terrain surfaces that share the fault) are the ground under
everything, so they cover more screen than any prop - and they are the only layers whose tiling the
player stares at for minutes at a time. A full build_assets.py rebuild regenerates every model and
every vegetation layer to change four 512x512 images, which takes long enough that it discourages
iterating on exactly the thing that matters most. This repaints them, compresses them, and merges them
into copies of the shipped paks with merge_pak, which stream-copies the ~107 MB of untouched blobs.

    python3 tools/assets/rebuild_grounds.py \\
        app/src/main/assets/meshes.pak app/src/main/assets/textures.pak out/paks
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import biome_surfaces  # noqa: E402
import merge_pak  # noqa: E402
import stylized_surfaces  # noqa: E402

# Every layer the terrain shader can put on the ground. Anything here is seen edge-on from a distance,
# repeated every 2.6-3 m, so patch contrast has to stay low or the plain reads as a chessboard.
GROUND_LAYERS = (
    # name, builder
    ("ground_grass", stylized_surfaces.ground_grass),
    ("ground_forest", stylized_surfaces.ground_forest),
    ("path_dirt", stylized_surfaces.path_dirt),
    ("ground_mud", biome_surfaces.ground_mud),
)


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    mesh_in, tex_in, out_dir = argv[1:]

    layers = []
    for name, build in GROUND_LAYERS:
        layer = build()
        if layer.name != name:
            raise SystemExit(f"{build.__name__} produced {layer.name!r}, expected {name!r}")
        alb = layer.albedo
        print(f"  {name:14s} mean {alb.mean(axis=(0, 1)).round(3)}  patch-std {alb.mean(axis=2).std():.3f}")
        layers.append(layer)

    os.makedirs(out_dir, exist_ok=True)
    tex_out = os.path.join(out_dir, "textures.pak")
    merge_pak.merge_textures(tex_in, tex_out, layers)
    print(f"textures -> {tex_out} ({os.path.getsize(tex_out)} B)")

    # meshes are untouched, but the build copies them through so the output directory is a complete,
    # droppable pair and nothing downstream has to know which paks did and did not change.
    mesh_out = os.path.join(out_dir, "meshes.pak")
    merge_pak.merge_meshes(mesh_in, mesh_out, [])
    print(f"meshes   -> {mesh_out} ({os.path.getsize(mesh_out)} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
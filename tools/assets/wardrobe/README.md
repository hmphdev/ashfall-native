# Atelier wardrobe bakes

Current Mara: [medieval rider](../../../art/reference/mara-medieval-rider/README.md). Her [modern stage costume](../../../art/reference/mara-stage-outfit/README.md) is a separate study. The earlier [feathered hair study](../../../art/reference/mara-feathered-pony/README.md) remains available for comparison.

Mara and Rook use the Onizaki base fitted to the Twist skeleton; Hobb uses Seed-san. The positions are bind-pose metres. Each named indexed component has position, smooth normal, strand/cloth UV and root/crease shade. The component prefix chooses a rigid anchor or cloth chain. The material selects vertex tint and packed roughness; no new texture layers.

Normal builds use checked-in NPZs and do not launch Blender. Mara now uses `mara_rider.npz`; `mara_stage.npz` and `mara.npz` are retained for the earlier studies. To rebake, use **private hmphdev Actions only** (see ../BLENDER_CI_RENDERING.md). Verify private visibility with gh before pushing; guard the job on both github.repository_owner and github.event.repository.private. On ubuntu-24.04 install the distro blender and python3-numpy. With REPO_PRIVATE=true in that guarded job, run:

    blender -b --factory-startup --python-exit-code 1 -P tools/assets/wardrobe/bake.py

The script writes one NPZ per style alongside itself, without fetching a VRM or rendering. For just the new wardrobe, set `WARDROBE_ONLY=mara_rider` and download `mara_rider.npz`. Private Blender bakes: [Rook's shin-bound cuffs](https://github.com/hmphdev/ashfall-house-render/actions/runs/49969120732), [Mara and Hobb's revised fringe and side locks](https://github.com/hmphdev/ashfall-house-render/actions/runs/49971771896). The full-cast CI checks the checked-in baked buffers against a fresh Blender 4 build before packing. Mara's later [copper curtain fringe and side pony study](../../../art/reference/mara-portrait/README.md) supersedes her silver chignon; [final face-study bake](https://github.com/hmphdev/ashfall-house-render/actions/runs/49975706180).

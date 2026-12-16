# Mossy rock: one forest variant

Only forest scatter variant 2 is retextured. It uses its own 512×512 atlas (formerly one cell of a shared 512² sheet); the other five variants still resolve their original UVs and material. The rock's vertices, normals, tint, bounds and triangle indices, and the forest's scatter order and footprint are unchanged. No additional draw or runtime moss shader is needed.

In private CI run `python -B tools/assets/mossy_rock/build.py --out-dir /tmp/rockbuild` (empty directory; numpy, Pillow, etcpak). The script verifies the sources, takes the original shape's UV crop from the 2k scan and remaps the UVs without stretching. Moss comes from a second photo, projected over X/Z with a mask of upward-facing surfaces and height. The engine normal and roughness maps accompany the material; the grain and moss are visible even without normal maps. ETC2 output can differ bytewise between SIMD architectures: the Android build and matched captures must use the same CI artifact.

CC0 sources: [Poly Haven Rock Moss Set 01](https://polyhaven.com/a/rock_moss_set_01) (2k diffuse, ARM, normal), [ambientCG Rock 046 S](https://ambientcg.com/a/Rock046S) (1k colour). Original JPEGs in source/ are hash checked.

# Mara · feathered fringe and high side pony

These sheets document `0b6024f`. For this hairstyle on Mara’s subsequent head and body, see the [female-base fit](../mara-female-base/README.md).

Compare with `0cd933f` (the previous strand study), not the original silver Mara. Adding lines inside the old bob didn't change its silhouette: one eye was still hidden and the pony was behind the head. The target is the supplied Cissia photo. Its tiny face crop supports matching groups of strands, not counting individual hairs.

The new [private Blender bake](https://github.com/hmphdev/ashfall-house-render/actions/runs/49980719897) replaces the curtain with 18 overlapping bangs. A first native test exposed a high, scalloped edge; this bake widens the tips and lowers the left half into a softer sweep. Six slim cheek locks frame the ears. Five longer pony sections share a high lateral tie and turn out near their tips. Each section has a continuous root-to-tip UV. The face, expression, and outfit recipes are unchanged.

The two user-supplied Blender references were [Kythera’s ZZZ Shader setup](https://github.com/Jideeh1/Kytheras-ZZZ-Shader/tree/43f2f7198f030bbf158577877b7d1e752cf61536) and [Gacha Setup’s ZZZ materials](https://github.com/PaoloESAN/gacha-setup/tree/f2efa801e6b83b1778e2d4e495264ae023e22d58/setup_wizard/shaders/zzz). They set up materials on a supplied model; they don't generate this haircut. The useful distinction is between the colour texture, material data, and masked outline. Here those are authored for Ashfall: rose-copper lock colours, a separate fibre-aligned roughness/normal pattern in Mara’s existing atlas, and lighter ink on inner bangs than on the outside of the pony. No third-party shader, add-on, model, or texture is installed or shipped; no change to runtime shaders.

David Onizaki’s [Genshin-style female base mesh](https://sketchfab.com/3d-models/genshin-style-anime-female-base-mesh-for-blender-c2d6727e8c9742feb9a4a3bccac6e0e0) is a separate body/face reference. The listing shows a hairless base with editable proportions ([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)); it was not imported or used to replace Mara's rig.

`fringe-at-native-resolution.png` shows the original framebuffer pixels at 1:1, without sharpening or resampling. `hair-strands-before-after.jpg` shows matched native captures from the verified packs (front daylight, stock backlight, rear and full figure). To regenerate from the private `private/mara-lock-study` CI bundle, run `python3 tools/assets/portrait_sheet.py shots out --wide-hair`. The reference comparison is local to the device. No supplied reference pixels are included in this folder.

### Verification

[Private native comparison and pack checks](https://github.com/hmphdev/ashfall-house-render/actions/runs/49981127489). Mara: 33,366 / 11,610 / 3,414 triangles (LOD0/1/2). The texture pack size is unchanged. Only `mara_t8` changed; the ETC2 colour/roughness and EAC normal blocks in its eye region match the previous pack at 512, 256 and 128. All 276 other mesh records are unchanged.

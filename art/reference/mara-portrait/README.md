# Mara · Cissia portrait study

These portraits record `38eb758`. For the subsequent hair-only pass, see the [strand and silhouette comparison](../mara-hair/README.md).

The target is the **face in the user's 335×597 `images (2).jpeg`**, not the outfit and not a generated concept sheet. The frontal face is about 50 pixels wide. Use the cheek-to-eye spacing, eyelid cant, value grouping and fringe overlap as the evidence; hidden profile geometry and fine iris markings are interpretations. The source image is kept on the device, not redistributed in this repo.

The previous studio preview made Mara appear better lit than she was in the native renderer. Both rows in `native-portrait-study.jpg` are actual native captures: previous atelier pass `ba59adc` above, new Mara below. The camera, stock plains atmosphere, render settings and mesh pose are held constant in each column. No preview shader, exposure change or post-capture color correction is used. `native-lighting-check.jpg` also shows the previous and new mesh under the same front daylight (sun azimuth rotated 180° on **both** revisions). That separate diagnostic is not the default plains lighting.

- **Eyes:** move each orbit 5 mm toward the bridge; narrow the vertical opening and lift the outer corner. Lower the brows; build the wing from the existing upper lash ribbon. Carry the whites and iris through the same warp. Paint a wine-red iris and two registered catchlights on the moving iris layer.
- **Complexion:** palette, soft under-eye and nose pigment, smooth authored normals tilted toward the sky on the front of the head. The lower jaw and side of the face retain their shape. No glow or engine shader edits.
- **Hair:** warm copper, overlapping curved fringe, cheek wisps, and a side pony in place of the silver bun. The first native pass still had a blunt fringe and a rectangular gap over the open brow; the [second Blender bake](https://github.com/hmphdev/ashfall-house-render/actions/runs/49975706180) replaces that edge with a curved, turned-under curtain and eight tapered strands. The scarf and the rest of Mara's outfit were not redesigned.

For another matched study, use the private `private/mara-portrait-study` CI branch. The workflow downloads the exact `ba59adc` pack release, replaces only Mara and her LODs, checks the rig and the original pack budget, and captures three stock-light angles plus the front daylight test for both versions. Download the result and run `python3 tools/assets/portrait_sheet.py shots out`. To compose a local three-panel reference / previous / new image, add `--reference '/sdcard/Download/images (2).jpeg'`.

### Capture

[Native CI run and budget checks](https://github.com/hmphdev/ashfall-house-render/actions/runs/49975954590). Mara: 27,742 / 9,510 / 2,864 triangles at LOD0/1/2. No new texture layers. The other 276 mesh records, their referenced textures and other rig entries are unchanged.

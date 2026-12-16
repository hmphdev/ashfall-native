# Balanced forest frame budget

Design targets: roughly 100–250 driver draw calls and 100k–300k submitted triangles per displayed frame. The upper bounds are regression gates; do not add work to hit a lower bound. Counts include post-processing, cutout passes, outlines, effects, the first-person view, water and shadow-map redraws. They are not unique mesh triangles or measured phone FPS.

The private `private-forest-frame-budget.yml` replay uses the previous oak-fix native camera sequence plus two extra orientations. It compares the same executable with the budget path off and on. Each camera is measured with the retained shadow map and with one forced rebuild, without advancing simulation. The outside control must be byte-identical. Values for both conditions are written to `review/counts.txt`, including any failures; full images remain in each capture directory.

Build the experiment with `ASH_FOREST_BUDGET=ON`, `ASH_TRAIL_LIGHT_STUDY=ON`, and `ASH_WOODLAND_KIT=ON`. It affects the Balanced preset in the existing seed-12345 review area only. Normal builds, High, and other biomes/seeds are not a claim of budget compliance. The test does not lower capture resolution, trim the number of spawned objects or change gameplay to pass.

For repeat testing use `python3 tools/headless/forest_frame_budget.py <capture-root>` on the baseline/balanced capture artifact. Profile representative hardware before treating the counts as a frame-time or battery-life improvement: a single alpha-tested pass submits fewer triangles but trades some early depth rejection for shader work.

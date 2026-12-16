#!/usr/bin/env bash
# Private CI only. Never substitute a single binary or asset directory for the two revisions.
set -euo pipefail
[[ $# == 5 ]] || { echo "Usage: $0 before-bin before-assets after-bin after-assets out-dir" >&2; exit 2; }
[[ ${GITHUB_ACTIONS:-} == true ]] || { echo 'Run the private preview workflow, not a local render.' >&2; exit 2; }
before_bin=$1 before_assets=$2 after_bin=$3 after_assets=$4 out=$5
[[ -x $before_bin && -x $after_bin && ! $before_bin -ef $after_bin ]]
[[ ! -e $before_assets/fir_lod.pak && -s $after_assets/fir_lod.pak ]]
mkdir -p "$out"
mkdir "$out/before" "$out/after"  # refuse stale captures

export EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=4 LC_ALL=C
export ASH_SEED=12345 ASH_TIME=12 ASH_WEATHER=1 ASH_DEBUG_FLAGS=0 ASH_FRAMES=1
# Balanced (level 1), native 720p, no dynamic scaling. Use 1x aniso on llvmpipe like the rock preview.
export ASH_RENDER_SHORT=720 ASH_DYN_FPS=0 ASH_UPSCALER=0 ASH_FXAA=1 ASH_ANISO=1
# ASH_SHOTS takes offsets from seed 12345's spawn (-791.944, 2028.378), not world coordinates.
offset=-7279.056:-5352.378  # world (-8071, -3324)
pitch=-0.02                 # fresh phone camera pitch
# Settle the world for 12 fixed sim ticks, then turn in place without advancing the sim clock.
# No phone yaw was supplied; choose north (0 rad) for its fresh save and cover all four headings.
ASH_SHOTS="settle:$offset:2.356194:$pitch:0.2"
for heading in north:0 east:-1.570796 south:3.141593 west:1.570796; do
    ASH_SHOTS+=";${heading%:*}:$offset:${heading#*:}:$pitch:0"
done
export ASH_SHOTS
printf 'world=(-8071,-3324) seed=%s noon clear balanced 1560x720\nASH_SHOTS=%s\n' "$ASH_SEED" "$ASH_SHOTS" | tee "$out/camera.txt"

for rev in before after; do
    bin=$before_bin assets=$before_assets
    if [[ $rev == after ]]; then bin=$after_bin assets=$after_assets; fi
    log="$out/$rev.log"
    ASH_ASSETS="$assets" "$bin" "$out/$rev" 1560 720 1 > "$log" 2>&1 || { tail -100 "$log" >&2; exit 1; }
    if grep -Ei 'shader compile failed|program link failed|engine init failed|required .*failed to load|references missing texture|bad (mesh|texture) pak' "$log"; then exit 1; fi
    for pack in tree_textures trail_textures pine_sprig rock_forest_textures; do
        grep -F "appended 1 layers from $pack.pak" "$log"
    done
    for pack in tree_meshes rock_forest_meshes; do grep -F "after $pack.pak (parse" "$log"; done
    if [[ $rev == after ]]; then grep -F 'after fir_lod.pak (parse' "$log"; fi
    rm "$out/$rev/settle.ppm"
done

python3 - "$out" <<'PY'
import os
from pathlib import Path
import re
import sys
from PIL import Image, ImageDraw, ImageStat

out = Path(sys.argv[1])
logs = {rev: (out / f'{rev}.log').read_text() for rev in ('before', 'after')}
rows = ['heading\tyaw_rad\tbefore_draws\tbefore_tris_k\tafter_draws\tafter_tris_k']
for shot in os.environ['ASH_SHOTS'].split(';')[1:]:  # omit settle
    name, _, _, yaw, _, _ = shot.split(':')
    panel = Image.new('RGB', (3120, 768), '#19201d')
    pen = ImageDraw.Draw(panel)
    row = [name, yaw]
    for i, (rev, log) in enumerate(logs.items()):
        # Check the actual harness-reported location and clock. frameStats reports thousands of tris.
        match = re.search(rf'^{name}\s+at\s+-8071\s+-3324\s+.*?time\s+12\.00h\s+FOREST\|.*?'
                          r'\| draws ([1-9]\d*), tris ([1-9]\d*)k\b', log, re.M)
        if not match:
            sys.exit(f'{rev}/{name}: missing native forest shot or frame stats; see {rev}.log')
        draws, tris_k = match.groups()
        row.extend((draws, tris_k))
        src = out / rev / f'{name}.ppm'
        with Image.open(src) as im:
            if im.size != (1560, 720) or sum(ImageStat.Stat(im).stddev) < 5:
                sys.exit(f'{src}: wrong size or blank capture')
            im.save(src.with_suffix('.png'))
            panel.paste(im, (i * 1560, 48))
        src.unlink()
        pen.text((i * 1560 + 12, 8), f'{rev} | {name} (yaw {yaw}) | draws {draws}, tris {tris_k}k',
                 fill='white', font_size=24)
    panel.save(out / f'{name}-comparison.png')
    rows.append('\t'.join(row))
summary = '\n'.join(rows) + '\n'
(out / 'stats.tsv').write_text(summary)
print(summary, end='')
PY

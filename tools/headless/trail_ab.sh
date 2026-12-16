#!/usr/bin/env bash
# Native material A/B; pass the two engine executables and the shared asset root.
set -euo pipefail
before=$1 after=$2 assets=$3 out=$4
mkdir -p "$out"/{before,after}
export EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=4
export ASH_ASSETS="$assets" ASH_SEED=12345 ASH_WEATHER=1 ASH_TIME=12 ASH_ANISO=1 ASH_FRAMES=1
# 11.7 m from a real forest junction; the world point is (-8056.481, -3331.590),
# converted here to the native capture harness's spawn-relative coordinates.
export ASH_SHOTS='forest:-7264.537:-5359.968:-1.3122:-0.12:0.4;detail:-7264.537:-5359.968:-1.3122:-0.77:0.4'
for rev in before after; do
    bin="$before"; if [[ $rev == after ]]; then bin="$after"; fi
    "$bin" "$out/$rev" 1280 720 1 > "$out/$rev.log" 2>&1 || { tail -100 "$out/$rev.log"; exit 1; }
    if grep -Ei 'shader compile failed|program link failed|engine init failed|required .*failed to load' "$out/$rev.log"; then exit 1; fi
done
grep -F 'appended 1 layers from trail_textures.pak' "$out/after.log"
python3 - "$out" <<'PY'
from pathlib import Path
from PIL import Image, ImageDraw, ImageChops, ImageStat, ImageFont
import sys
p=Path(sys.argv[1]); w,h=1280,720
try: font=ImageFont.truetype('DejaVuSans.ttf',30)
except OSError: font=ImageFont.load_default()
for name in ['forest','detail']:
    frames=[]
    for rev in ['before','after']:
        src=p/rev/(name+'.ppm')
        im=Image.open(src).convert('RGB'); assert im.size==(w,h) and sum(ImageStat.Stat(im).stddev)>5
        im.save(src.with_suffix('.png')); src.unlink(); frames.append(im)
    box=(450,435,920,710)
    diff=ImageChops.difference(frames[0].crop(box),frames[1].crop(box)).convert('L')
    changed=sum(diff.histogram()[5:])/(diff.width*diff.height)
    print(name,'fraction of ground changing >=5 luma levels',round(changed,3)); assert changed>.035
    panel=Image.new('RGB',(w*2,h+54),'#1b1d1c'); draw=ImageDraw.Draw(panel)
    for i,(label,img) in enumerate(zip(['Before','After'],frames)):
        panel.paste(img,(w*i,54)); draw.text((w*i+17,6),label,font=font,fill='white')
    panel.save(p/(name+'-comparison.png'))
PY

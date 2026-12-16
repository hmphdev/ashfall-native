#!/usr/bin/env bash
# A/B the actual in-world replacement pine at the previous trail camera. Both sides
# use the same executable and the same baked trail; only tree_meshes.pak points at a
# different cutout atlas. The pine pack is loaded on both sides to keep slice IDs equal.
set -euo pipefail
bin=$1 assets=$2 original_trees=$3 out=$4
[[ -x $bin && -s $original_trees && -s $assets/pine_sprig.pak ]]
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cp -as "$assets/." "$tmp/"
rm "$tmp/tree_meshes.pak"; ln -s "$original_trees" "$tmp/tree_meshes.pak"
mkdir -p "$out"/{before,after}
export EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=4
export ASH_SEED=12345 ASH_WEATHER=1 ASH_TIME=12 ASH_ANISO=1 ASH_FRAMES=1
# The nearby pine root is (-8054.536, 11.706, -3328.546); its lowest branch
# tips reach west across the trail. Coordinates here are relative to gen.spawn().
# Start facing away to let the player's companion settle outside the image.
export ASH_SHOTS='settle:-7265.056:-5360.378:1.20:0:0.4;bough:-7265.056:-5360.378:-2.75:0.41:0.4;canopy:-7265.71:-5360.87:-2.55:0.28:0.4;trail:-7264.537:-5359.968:-1.3122:0.09:0.4;pine:-7264.0:-5365.0:-2.91:0.26:0.4;overhead:-7264.51:-5359.08:-2.98:0.85:0.4'
for rev in before after; do
    export ASH_ASSETS=$assets; if [[ $rev == before ]]; then export ASH_ASSETS=$tmp; fi
    "$bin" "$out/$rev" 1280 720 1 > "$out/$rev.log" 2>&1 || { tail -100 "$out/$rev.log"; exit 1; }
    if grep -Ei 'shader compile failed|program link failed|references missing texture|required .*failed to load' "$out/$rev.log"; then exit 1; fi
    grep -Fq 'appended 1 layers from pine_sprig.pak' "$out/$rev.log"
    rm "$out/$rev/settle.ppm"
done
python3 - "$out" <<'PY'
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFont, ImageStat
import sys
p=Path(sys.argv[1]); size=(1280,720)
try: font=ImageFont.truetype('DejaVuSans.ttf',30)
except OSError: font=ImageFont.load_default()
for name in ('bough','canopy','trail','pine','overhead'):
    pics=[]
    for rev in ('before','after'):
        src=p/rev/(name+'.ppm'); im=Image.open(src).convert('RGB'); assert im.size==size and sum(ImageStat.Stat(im).stddev)>5
        im.save(src.with_suffix('.png')); src.unlink(); pics.append(im)
    hist=ImageChops.difference(*pics).convert('L').histogram(); changed=sum(hist[5:])/(size[0]*size[1]); print(name,'changed fraction',round(changed,3))
    if name in ('bough','canopy'): assert changed>.045,'camera missed the pine: '+name
    sheet=Image.new('RGB',(2560,774),'#19201d'); draw=ImageDraw.Draw(sheet)
    for i,title in enumerate(('Before','After')):
        sheet.paste(pics[i],(1280*i,54)); draw.text((18+1280*i,6),title,fill='white',font=font)
    sheet.save(p/(name+'-comparison.png'))
PY

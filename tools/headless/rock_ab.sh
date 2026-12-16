#!/usr/bin/env bash
# Same executable, seeded world, lighting and texture table. Only variant 2's
# UVs and material assignment change; other five variants still use original stone.
set -euo pipefail
bin=$1 assets=$2 out=$3
[[ -x $bin && -s $assets/pine_sprig.pak && -s $assets/rock_forest_textures.pak ]]
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
cp -as "$assets/." "$tmp/"
rm "$tmp/rock_forest_meshes.pak"
python3 -B tools/assets/mossy_rock/make_baseline.py "$tmp/rock_forest_meshes.pak"
mkdir -p "$out"/{before,after}
export EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=4
export ASH_SEED=12345 ASH_WEATHER=1 ASH_TIME=12 ASH_ANISO=1 ASH_FRAMES=1
# Same forest trail as the pine pass. Exact rock_moss_2 centre is at
# (-8062.655, -3324.952), 10 m from that old viewpoint. Headless coordinates
# are offsets from spawn (-791.944, 2028.378).
export ASH_SHOTS='settle:-7270.456:-5357.578:1.20:0:0.4;rock:-7270.456:-5357.578:3.08:-0.24:0.4;side:-7274.156:-5354.278:-1.84:-0.24:0.4;trail:-7264.537:-5359.968:-1.3122:0.09:0.4'
for rev in before after; do
    export ASH_ASSETS=$assets; if [[ $rev == before ]]; then export ASH_ASSETS=$tmp; fi
    "$bin" "$out/$rev" 1280 720 1 > "$out/$rev.log" 2>&1 || { tail -100 "$out/$rev.log"; exit 1; }
    if grep -Ei 'shader compile failed|program link failed|references missing texture|required .*failed to load' "$out/$rev.log"; then exit 1; fi
    grep -Fq 'appended 1 layers from rock_forest_textures.pak' "$out/$rev.log"
    rm "$out/$rev/settle.ppm"
done
python3 - "$out" <<'PY'
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFont, ImageStat
import sys
p=Path(sys.argv[1]); size=(1280,720)
try: font=ImageFont.truetype('DejaVuSans.ttf',30)
except OSError: font=ImageFont.load_default()
for name in ('rock','side','trail'):
    pics=[]
    for rev in ('before','after'):
        src=p/rev/(name+'.ppm'); im=Image.open(src).convert('RGB')
        assert im.size==size and sum(ImageStat.Stat(im).stddev)>5
        im.save(src.with_suffix('.png')); src.unlink(); pics.append(im)
    diff=ImageChops.difference(*pics).convert('L'); changed=sum(diff.histogram()[5:])/(size[0]*size[1])
    print(name,'changed fraction',round(changed,4))
    if name=='rock': assert changed>.003,'camera did not capture a changed rock'
    sheet=Image.new('RGB',(2560,774),'#19201d'); draw=ImageDraw.Draw(sheet)
    for i,title in enumerate(('Before','After')):
        sheet.paste(pics[i],(1280*i,54)); draw.text((18+1280*i,6),title,fill='white',font=font)
    sheet.save(p/(name+'-comparison.png'))
    if name=='rock':
        # Same native pixels, cropped (no resampling) so the texture is legible on a phone.
        box=(431,175,895,537); w,h=box[2]-box[0],box[3]-box[1]
        detail=Image.new('RGB',(w*2,h+46),'#19201d'); pen=ImageDraw.Draw(detail)
        for i,title in enumerate(('Before','After')):
            detail.paste(pics[i].crop(box),(i*w,46)); pen.text((12+i*w,5),title,fill='white',font=font)
        detail.save(p/'detail-comparison.png')
PY

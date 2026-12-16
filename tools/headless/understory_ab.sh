#!/usr/bin/env bash
set -euo pipefail
[[ $# == 5 && ${GITHUB_ACTIONS:-} == true && ${GITHUB_REPOSITORY:-} == hmphdev/ashfall-house-render ]]
before_bin=$1 before_paks=$2 after_bin=$3 after_paks=$4 out=$5
[[ -x $before_bin && -x $after_bin && ! $before_bin -ef $after_bin ]]
[[ ! -e $before_paks/forest_ferns.pak && -s $after_paks/forest_ferns.pak ]]
mkdir -p "$out"; mkdir "$out/before" "$out/after"
export EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=4 LC_ALL=C
export ASH_SEED=12345 ASH_TIME=12 ASH_WEATHER=1 ASH_FRAMES=1 ASH_DEBUG_FLAGS=0 ASH_RENDER_SHORT=720 ASH_DYN_FPS=0 ASH_UPSCALER=0 ASH_ANISO=4 ASH_FXAA=1
# Spawn delta (-791.944, 2028.378). The first pair is the performance report spot;
# second: actual fern at (-8065.555,-3324.093), 3 m from moss rock variant 2.
export ASH_SHOTS='settle:-7279.056:-5352.378:1:0:0.2;forest:-7279.056:-5352.378:-1.570796:-0.02:0;ferns:-7276.256:-5353.678:-1.997:-0.44:0.2;grass:-7252.056:-5371.378:-1.88:-0.4:0.2;trail:-7264.537:-5359.968:-1.3122:0.025:0.2'
printf '%s\n' "$ASH_SHOTS" > "$out/cameras.txt"
for rev in before after; do
    bin=$before_bin paks=$before_paks
    if [[ $rev == after ]]; then bin=$after_bin paks=$after_paks; fi
    log="$out/$rev.log"; ASH_ASSETS="$paks" "$bin" "$out/$rev" 1560 720 1 > "$log" 2>&1 || { tail -80 "$log"; exit 1; }
    if grep -Ei 'shader compile failed|program link failed|engine init failed|required .*failed to load|references missing texture' "$log"; then exit 1; fi
    grep -Fq 'after fir_lod.pak (parse' "$log"
    if [[ $rev == after ]]; then
        grep -Fq 'appended 1 layers from forest_frond.pak' "$log"; grep -Fq 'appended 2 layers from forest_floor.pak' "$log"
        for pak in forest_grass forest_ferns; do grep -Fq "after $pak.pak (parse" "$log"; done
    fi
    rm "$out/$rev/settle.ppm"
done
python3 - "$out" <<'PY'
from pathlib import Path
import re,sys
from PIL import Image, ImageChops, ImageStat, ImageDraw
p=Path(sys.argv[1]); rows=['view\tbefore_draws\tbefore_tris_k\tafter_draws\tafter_tris_k\tchanged_fraction'];
for name in ('forest','ferns','grass','trail'):
    row=[name]; sig=[]; pics=[]
    panel=Image.new('RGB',(3120,766),'#202520'); d=ImageDraw.Draw(panel)
    for j,rev in enumerate(('before','after')):
        src=p/rev/(name+'.ppm'); im=Image.open(src).convert('RGB'); assert im.size==(1560,720) and sum(ImageStat.Stat(im).stddev)>5
        log=(p/(rev+'.log')).read_text(); m=re.search(r'^'+name+r'\s+at\s+(-?\d+\s+-?\d+)\s+.*?time\s+(12\.\d\dh)\s+FOREST\|.*?\| draws (\d+), tris (\d+)k\b',log,re.M); assert m,(rev,name)
        sig.append(m.groups()[:2]); row+=list(m.groups()[2:]); im.save(src.with_suffix('.png')); src.unlink();pics.append(im)
        panel.paste(im,(1560*j,46)); d.text((1560*j+12,6), f'{rev.title()} | {name} | {row[-2]} draws, {row[-1]}k triangles',fill='white',font_size=24)
    assert sig[0]==sig[1],sig
    diff=ImageChops.difference(*pics).convert('L'); frac=sum(diff.histogram()[7:])/(1560*720); assert frac>.008,(name,frac)
    row.append(f'{frac:.3f}'); rows.append('\t'.join(row));panel.save(p/(name+'-comparison.png'))
(p/'stats.tsv').write_text('\n'.join(rows)+'\n'); print('\n'.join(rows))
PY

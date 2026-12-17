#!/bin/sh
# On device: ASH_ASSETS=/path/to/unpacked/packs sh balanced_720.sh ./headless new-dir
# Bench current BALANCED at 2x *output* MSAA, not compare_perf.sh's FXAA-only surface.
set -eu
[ "$#" -eq 2 ] && [ -x "$1" ] || { echo 'usage: balanced_720.sh headless new-output-dir' >&2; exit 2; }
: "${ASH_ASSETS:?point ASH_ASSETS at unpacked packs}"
exe=$1; out=$2
# Refuse ambient overrides: a stray ASH_WALK or ASH_FXAA changes the workload.
other=$(env | grep '^ASH_' | grep -v '^ASH_ASSETS=' || true)
[ -z "$other" ] || { echo 'unset other ASH_* variables before benchmarking' >&2; exit 2; }
mkdir "$out"
export ASH_EGL_DEFAULT=1 ASH_SAMPLES=2 ASH_SEED=20251029 ASH_WEATHER=1 ASH_TIME=8 ASH_FRAMES=45 ASH_STREAM_TIMEOUT=150 ASH_DEBUG_FLAGS=0
export ASH_SHOTS='spawn:0:0:0:-0.02:0.4;fire:-2:-20.5:0.9:-0.2:0.4;village:0:-16:0.3:-0.05:0.4;@village-near:0:-16:0.3:-0.05:0.4;@city:0:75:0:0.05:0.4;@jungle:0:0:0:0.02:0.4'
for i in warm 1 2 3; do
    d=$out/$i; mkdir "$d"
    if [ "$i" != warm ]; then
        ASH_STREAMTEST=1 "$exe" "$d" 1280 720 1 >"$d/stream.log" 2>&1
        for text in 'gpu: Adreno (TM) 610' 'surface msaa: 2' 'render: 1280x720  quality level 1' 'ASH_STREAMTEST passed'; do
            grep -Fqx "$text" "$d/stream.log" || { echo "missing: $text" >&2; exit 1; }
        done
        ASH_MAPBENCH=1 "$exe" >"$d/map.log" 2>&1
    fi
    "$exe" "$d" 1280 720 1 >"$d/frames.log" 2>&1
    for scene in spawn fire village village-near city jungle; do test -s "$d/$scene.ppm"; done
    test "$(grep -Fc 'scene: 1280x720 (dynamic scale 1.00)' "$d/frames.log")" = 6
    grep -E 'ms/frame|actual_calls=|scene:' "$d/frames.log"
done

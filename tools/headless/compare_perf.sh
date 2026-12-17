#!/bin/sh
# Run on the benchmark host (Android shell or Linux). Build both binaries with the same
# compiler/flags and THIS headless.cpp. ASH_ASSETS must point at the same unpacked packs.
set -eu
if [ "$#" -ne 3 ]; then
    echo "usage: ASH_ASSETS=/path/to/assets sh $0 /path/to/baseline /path/to/candidate new-output-dir" >&2
    exit 2
fi
base=$1; candidate=$2; out=$3
[ -x "$base" ] && [ -x "$candidate" ] || { echo 'need both executables' >&2; exit 2; }
mkdir "$out" # don't silently mix runs from different builds
export ASH_SEED=${ASH_SEED:-20251029} ASH_WEATHER=1 ASH_TIME=8 ASH_SAMPLES=0 ASH_STREAM_TIMEOUT=150
export ASH_SHOTS='spawn:0:0:0:-0.02:0.4;fire:-2:-20.5:0.9:-0.2:0.4' ASH_FRAMES=45
# Fresh process per test; balance the run order. Use a warmed driver and filesystem cache
# for BOTH builds. Change only these dimensions for a desktop software-renderer smoke run.
w=${WIDTH:-1280}; h=${HEIGHT:-720}
for run in before1 after1 after2 before2 before3 after3; do
    case "$run" in before*) exe=$base;; *) exe=$candidate;; esac
    dir=$out/$run; mkdir "$dir"
    ASH_STREAMTEST=1 "$exe" "$dir" "$w" "$h" 1 >"$dir/stream.log" 2>&1
    ASH_MAPBENCH=1 "$exe" >"$dir/map.log" 2>&1
    "$exe" "$dir" "$w" "$h" 1 >"$dir/frames.log" 2>&1
    echo "$run"
    grep -E 'surface to first|fast travel:|gpu:|passed' "$dir/stream.log"
    grep -E 'setup|map (first|redraw)' "$dir/map.log"
    grep 'ms/frame' "$dir/frames.log"
done

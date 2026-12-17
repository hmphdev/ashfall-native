#!/bin/sh
# Run on the benchmark host (Android shell or Linux). Build both binaries with the same
# compiler/flags and equivalent harness workloads. Use each revision's app seed entry point.
# ASH_ASSETS must point at the same unpacked packs.
set -eu
if [ "$#" -ne 3 ]; then
    echo "usage: ASH_ASSETS=/path/to/assets sh $0 /path/to/baseline /path/to/candidate new-output-dir" >&2
    exit 2
fi
base=$1; candidate=$2; out=$3
[ -x "$base" ] && [ -x "$candidate" ] || { echo 'need both executables' >&2; exit 2; }
mkdir "$out" # don't silently mix runs from different builds
if [ "${ASH_TEST_FIRST_USE:-0}" = 1 ] && [ ! -d "${ASH_CACHE_DIR:-}" ]; then
    echo 'first-use comparison also needs ASH_CACHE_DIR pointing at the primed return-launch cache' >&2
    exit 2
fi
export ASH_SEED=${ASH_SEED:-20251029} ASH_WEATHER=1 ASH_TIME=8 ASH_SAMPLES=0 ASH_STREAM_TIMEOUT=150
export ASH_SHOTS='spawn:0:0:0:-0.02:0.4;fire:-2:-20.5:0.9:-0.2:0.4' ASH_FRAMES=${ASH_FRAMES:-45}
# Fresh process per test; balance the run order. Use a warmed driver and filesystem cache
# for BOTH builds. Change only these dimensions for a desktop software-renderer smoke run.
w=${WIDTH:-1280}; h=${HEIGHT:-720}
for run in before1 after1 after2 before2 before3 after3; do
    case "$run" in before*) exe=$base;; *) exe=$candidate;; esac
    dir=$out/$run; mkdir "$dir"
    ASH_STREAMTEST=1 "$exe" "$dir" "$w" "$h" 1 >"$dir/stream.log" 2>&1
    # Optional: score a fresh app-cache directory as well, including the cost of
    # persisting new entries. Keep the normal return-launch directory primed.
    if [ "${ASH_TEST_FIRST_USE:-0}" = 1 ]; then
        mkdir "$dir/empty-cache"
        ASH_CACHE_DIR="$dir/empty-cache" ASH_STREAMTEST=1 "$exe" "$dir" "$w" "$h" 1 >"$dir/first-use.log" 2>&1
        grep -q 'ASH_STREAMTEST passed' "$dir/first-use.log"
    fi
    ASH_MAPBENCH=1 "$exe" >"$dir/map.log" 2>&1
    "$exe" "$dir" "$w" "$h" 1 >"$dir/frames.log" 2>&1
    if [ "${ASH_CHECK_IMAGES:-0}" = 1 ]; then
        for shot in spawn fire; do
            test -s "$dir/$shot.ppm"
            cmp "$out/before1/$shot.ppm" "$dir/$shot.ppm"
        done
    fi
    echo "$run"
    grep -E 'surface to first|fast travel:|gpu:|passed' "$dir/stream.log"
    grep -E 'setup|map (first|redraw)' "$dir/map.log"
    grep 'ms/frame' "$dir/frames.log"
done

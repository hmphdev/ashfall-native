#!/bin/sh
# CPU only: ASH_MAPBENCH exits before EGL, audio, assets or chunk streaming.
# Run from Linux (including the phone chroot), with BOTH Android binaries on the same device.
set -eu
if [ "$#" != 3 ]; then
    echo "usage: QUIET_CPU=2 sh $0 baseline candidate new-output-dir" >&2
    exit 2
fi
before=$1; after=$2; out=$3
[ -x "$before" ] && [ -x "$after" ] || { echo 'need executable baseline and candidate' >&2; exit 2; }
for tool in chrt ionice taskset; do command -v "$tool" >/dev/null; done
mkdir "$out" # do not mix experiments or accidentally reuse a previous cache
export ASH_MAPBENCH=1 ASH_SEED=${ASH_SEED:-20251029}
unset ASH_CACHE_DIR
core=${QUIET_CPU:-2} # a LITTLE core on the Redmi Note 8; choose an allowed core on other hosts
timed() { ionice -c 3 taskset -c "$core" chrt -i 0 "$@"; }
printf 'seed=%s cpu=%s scheduling=SCHED_IDLE io=idle\n' "$ASH_SEED" "$core" > "$out/settings.txt"
# Separate processes, identical scheduling. Reverse the order in the middle block.
for run in before1 after1 after2 before2 before3 after3; do
    case "$run" in before*) exe=$before;; *) exe=$after;; esac
    timed "$exe" >"$out/$run.log" 2>&1
done
# Separately verify a cold cache and a subsequent process using it.
mkdir "$out/cache"
export ASH_CACHE_DIR="$out/cache"
for run in miss hit; do timed "$after" >"$out/$run.log" 2>&1; done
grep -q 'river raster cache: miss (stored)' "$out/miss.log"
grep -q 'river raster cache: hit' "$out/hit.log"
# Every output must have both timings, and first/redraw hashes must match across all runs.
awk '/^seed [0-9]+: setup / {setup[FILENAME]++} /^map (first|redraw) / {if (!h) h=$NF; if ($NF!=h) bad=1; n[FILENAME]++} END {for (i=1;i<ARGC;i++) if (setup[ARGV[i]]!=1 || n[ARGV[i]]!=2) bad=1; exit bad}' "$out"/*.log
for log in "$out"/*.log; do printf '\n%s\n' "$log"; grep -E '^seed |^map |^river raster cache:' "$log"; done

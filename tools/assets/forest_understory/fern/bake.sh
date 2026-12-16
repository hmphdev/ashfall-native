#!/usr/bin/env bash
# Private Ubuntu CI. Nothing is installed into the game.
set -euo pipefail
if [[ $# != 1 || -z $1 ]]; then
    printf 'usage: %s OUTPUT_DIR\n' "$0" >&2
    exit 2
fi
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
mkdir -p -- "$1"
out=$(cd -- "$1" && pwd -P)
work=$(mktemp -d -- "$out/.forest-fern.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
export PYTHONDONTWRITEBYTECODE=1
python=${PYTHON:-python3}
blender=${BLENDER:-/usr/bin/blender}

"$python" -B "$here/frond.py" "$work"
"$blender" -b --factory-startup --python-exit-code 1 -P "$here/author.py" -- "$work"
# Export from the SAVED scene in a new process. A failed reopen/invalid packed
# image must fail the job, not ship the stream from the construction process.
"$blender" -b "$work/forest_ferns.blend" --python-exit-code 1 -P "$here/author.py" -- "$work"
"$python" -B "$here/finish.py" "$work"
for file in forest_ferns.pak forest_frond.pak forest_ferns.blend forest_frond.png forest_ferns.checks.json; do
    mv -fT -- "$work/$file" "$out/$file"
done
printf 'Verified forest fern family in %s\n' "$out"

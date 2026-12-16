#!/usr/bin/env bash
# Private GitHub Actions only. This job builds assets; it never installs or renders them.
set -euo pipefail
if [[ $# != 1 || -z $1 ]]; then printf 'usage: %s OUTPUT_DIR\n' "$0" >&2; exit 2; fi
if [[ ${GITHUB_ACTIONS:-} != true ]]; then
    printf 'Bake only on the private GitHub Actions runner.\n' >&2; exit 2
fi
python3 -c 'import json, sys
with open(sys.argv[1]) as event:
    if json.load(event)["repository"]["private"] is not True:
        sys.exit("Refusing to bake outside a private repository.")' "${GITHUB_EVENT_PATH:?private GitHub Actions event required}"
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
mkdir -p -- "$1"
out=$(cd -- "$1" && pwd -P)
work=$(mktemp -d -- "$out/.forest-grass.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
export PYTHONDONTWRITEBYTECODE=1
blender -b --factory-startup --python-exit-code 1 -P "$here/author.py" -- "$work/forest_grass.blend"
test -s "$work/forest_grass.blend"
blender -b --factory-startup "$work/forest_grass.blend" --python-exit-code 1 -P "$here/pack.py" -- "$work/forest_grass.pak"
python3 -B "$here/verify.py" "$work/forest_grass.pak"
mv -f -- "$work/forest_grass.blend" "$work/forest_grass.pak" "$out/"

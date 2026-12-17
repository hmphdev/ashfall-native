#!/usr/bin/env bash
# Only for the isolated private CI checkout. No Blender or rendering on the host.
set -eu -o pipefail
[[ ${GITHUB_ACTIONS:-} == true && ${GITHUB_REPOSITORY:-} == hmphdev/ashfall-house-render ]]
here="$(cd "$(dirname "$0")" && pwd)"
zip="$GITHUB_WORKSPACE/intake-source/genshin-style-anime-female-base-mesh-for-blender.zip"
tmp="$RUNNER_TEMP/onizaki"
mkdir -p "$tmp/out"
cd "$tmp"
printf '%s  %s\n' ac53901b9ea9683ebf09ab0aaab4c16e6e53ccd977badfc625f9d6fd0e1ac729 "$zip" | sha256sum --check
unzip -p "$zip" source/animebasecharacterfemale.rar > source.rar
printf '%s  %s\n' bb857aed47a5ea6c36c0ddd72ced8ed1edb8c435df9c3720edc27f7d265119bf source.rar | sha256sum --check
bsdtar -tf source.rar
bsdtar -xOf source.rar 'Anime Base Female.blend' > 'Anime Base Female.blend'
for atlas in Character_Face.png Character_Body.png; do
  unzip -p "$zip" "textures/$atlas" > "out/$atlas"
done
(cd out && sha256sum -c <<'HASHES'
72f7301db197c3777a483a2ea3a52548ca8aef58c0f4b1c788487c48ab063558  Character_Face.png
7acbdcb106029ec3f8564b0f27f259b171d53e98497f13b90f3d4e97d0eb3e81  Character_Body.png
HASHES
)
args=(-b --factory-startup --disable-autoexec 'Anime Base Female.blend' --python-exit-code 1)
blender "${args[@]}" -P "$here/inventory.py" -- "$tmp/out/inventory.json"
blender "${args[@]}" -P "$here/export.py" -- "$tmp/out"
/usr/bin/python3 "$here/verify.py" "$tmp/out"
(cd out && sha256sum base.npz base.json Character_Face.png Character_Body.png > SHA256SUMS)

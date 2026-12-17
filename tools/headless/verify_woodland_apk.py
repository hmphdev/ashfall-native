#!/usr/bin/env python3
"""Offline content check for a single Ashfall woodland APK (Python 3, stdlib only).

Compare against a trusted app/src/main/assets from the intended revision. No Git,
LFS downloads, extraction, installation, graphics, or execution of APK code.
This checks all three compiled gates and asset identity, not signing, runtime
placement, rendering, or the measured frame budget.
"""

import argparse
from collections import Counter
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib


# Engine::loadAssets, app/src/main/cpp/engine/engine.cpp. Keep the manifest
# independent of the input directory: a file missing on BOTH sides must fail.
# ASHT: expected opaque and cutout names respectively (flag bit 0, not flags == 1).
TEXTURES = {
    'textures': ('flat ground_forest ground_grass path_dirt bark_pine rock_moss rock_cliff', 'anime_leaf_clump anime_pine_clump'),
    'tree_textures': ('bark_oak_surplus', ''),
    'pine_sprig': ('', 'pine_sprig'),
    'rock_forest_textures': ('rock_forest_photo', ''),
    'forest_frond': ('', 'forest_frond'),
    'oak_sprays': ('', 'trail_oak_spray'),
    'study_cover_tex': ('', 'study_cover_imp'),
    'study_tree_imp_tex': ('', 'study_tree_imp'),
    'woodland_kit_tex': ('woodland_mineral woodland_rind', 'woodland_imp_0 woodland_imp_1'),
}


def geometry():
    """ASHM pack -> required mesh -> material names actually used by its vertices."""
    packs = {}

    def family(pack, prefixes, count, materials):
        meshes = packs.setdefault(pack, {})
        for prefix in prefixes.split():
            for i in range(count):
                meshes[prefix + str(i)] = set(materials.split())

    fir = 'bark_pine anime_pine_clump'
    family('meshes', 'fir_ fir_far_', 2, fir)
    family('fir_lod', 'fir_mid_', 2, fir)
    family('tree_meshes', 'af_oak_ af_oak_mid_ af_oak_far_', 2, 'bark_oak_surplus anime_leaf_clump')
    family('tree_meshes', 'af_pine_ af_pine_mid_ af_pine_far_', 1, 'bark_pine pine_sprig')
    family('forest_ferns', 'fern_forest_', 3, 'forest_frond')
    family('forest_grass', 'grass_forest_ grass_forest_far_ grass_forest_low_ grass_forest_low_far_', 5, 'flat')
    family('rock_forest_meshes', 'rock_moss_forest_', 6, 'rock_moss')
    packs['rock_forest_meshes']['rock_moss_forest_2'] = {'rock_forest_photo'}
    # Optional for engine startup, but supplies regional boulder roots for the kit.
    family('regions', 'region_moss_ region_moss_far_', 1, 'rock_cliff')
    family('oak_crowns', 'study_oak_ study_oak_mid_ study_oak_far_', 2, 'trail_oak_spray')
    family('pine_boughs', 'study_pine_ study_pine_mid_ study_pine_far_', 1, 'pine_sprig')
    family('study_cover', 'study_tuft_ study_tuft_mid_', 3, 'flat')
    family('study_cover', 'study_tuft_imp_ study_fern_imp_', 3, 'study_cover_imp')
    family('study_tree_imp_mesh', 'imp_af_oak_ imp_fir_', 2, 'study_tree_imp')
    family('study_tree_imp_mesh', 'imp_af_pine_', 1, 'study_tree_imp')
    kit = packs['woodland_kit'] = {}
    for i in range(9):
        surface = 'woodland_mineral' if i < 3 else 'woodland_rind' if i in (6, 7) else 'flat'
        for tier in ('near', 'mid'):
            kit[f'kit_{tier}_{i}'] = {surface}
        kit[f'kit_imp_{i}'] = {'woodland_imp_0' if i < 6 else 'woodland_imp_1'}
    return packs


MESHES = geometry()
LIB = 'lib/arm64-v8a/libashfall.so'  # NativeEngine.kt: System.loadLibrary("ashfall")
# Only Engine::loadAssets contains these literals in the Android native sources.
# Short std::string arguments may become immediate operands; the long failure
# messages passed to Android logging are better fallback witnesses in that case.
PROBES = {
    'ASH_TRAIL_LIGHT_STUDY': (b'oak_crowns.pak', b'required study oak foliage failed to load'),
    'ASH_WOODLAND_KIT': (b'woodland_kit_tex.pak', b'required authored woodland kit failed to load'),
    'ASH_FOREST_BUDGET + study + kit': (b'woodland walk: original forest ground and dirt path, grass, ferns, crowns, boughs, 9 kit models and tree impostors loaded; Balanced budget compiled',),
}
BLOCK = 1024 * 1024


class Invalid(ValueError):
    pass


def require(ok, reason):
    if not ok:
        raise Invalid(reason)


def reference(path):
    with path.open('rb') as f:
        prefix = f.read(1024)
        if prefix.startswith(b'version '):
            pointer = re.fullmatch(
                rb'version https://git-lfs.github.com/spec/v1\r?\n(?:ext-[^\r\n]+\r?\n)*'
                rb'oid sha256:([0-9a-f]{64})\r?\nsize ([0-9]+)(?:\r?\n)?', prefix)
            require(pointer and not f.read(1), f'malformed Git LFS pointer: {path}')
            return int(pointer[2]), pointer[1].decode('ascii'), 'LFS oid'
        digest = hashlib.sha256(prefix)
        size = len(prefix)
        for block in iter(lambda: f.read(BLOCK), b''):
            digest.update(block)
            size += len(block)
        return size, digest.hexdigest(), 'blob'


class Pak:
    """Forward-only ZIP reader; hash headers AND payload, with bounded allocations."""
    def __init__(self, stream, size):
        self.stream = stream
        self.size = size
        self.pos = 0
        self.digest = hashlib.sha256()

    def read(self, n):
        require(0 <= n <= self.size - self.pos, f'out-of-bounds field at byte {self.pos}')
        data = self.stream.read(n)
        require(len(data) == n, f'truncated at byte {self.pos}')
        self.pos += n
        self.digest.update(data)
        return data

    def blocks(self, n):
        require(n <= self.size - self.pos, f'truncated payload at byte {self.pos}')
        while n:
            block = self.read(min(BLOCK, n))
            n -= len(block)
            yield block

    def skip(self, n):
        for _ in self.blocks(n):
            pass

    def fields(self, fmt):
        return struct.unpack(fmt, self.read(struct.calcsize(fmt)))

    def name(self):
        return self.read(self.read(1)[0]).decode('ascii')


def texture_table(p, stem, layers):
    # assets.cpp: parseTextures. ASHT v1 ends the directory at the first albedo offset.
    size, levels = p.fields('<II')
    require(size > 0 and 1 <= levels <= 32, 'invalid texture dimensions or mip count')
    chain = sum(((max(1, size >> m) + 3) // 4) ** 2 * 16 for m in range(levels))
    end = p.size
    found = {}
    normal_offsets = []
    while p.pos < end:
        name = p.name()
        flags, _, ao, al, no, nl = p.fields('<6I')
        require(name and name not in found and name not in layers, f'empty or duplicate layer {name!r}')
        require(len(found) + len(layers) < 256, 'too many texture array layers')
        require(al == nl == chain and max(ao, no) + chain <= p.size, f'invalid mip chains: {name}')
        end = min(end, ao)
        normal_offsets.append(no)
        found[name] = bool(flags & 1)
    require(found and p.pos == end and min(normal_offsets) >= end, 'invalid ASHT directory boundary')
    for cutout, names in enumerate(TEXTURES[stem]):
        for name in names.split():
            require(found.get(name) == bool(cutout), f'missing layer or wrong cutout bit: {name} (want {cutout})')
    layers.update(found)
    p.skip(p.size - p.pos)
    return size, levels


def mesh_table(p, stem, layers):
    # assets.cpp: MeshPak::load; mesh.h: 32-byte Vertex, local layer at +28.
    count, nmat = p.fields('<II')
    require(count > 0 and 0 < nmat <= 256, 'invalid mesh/material count')
    materials = [p.name() for _ in range(nmat)]
    for name in materials:
        require(name in layers, f'unresolved mesh material: {name}')
    wanted = MESHES[stem]
    seen = set()
    for _ in range(count):
        name = p.name()
        nv, ni = p.fields('<II')
        p.read(24)  # bounding box
        require(name and name not in seen and nv and ni and ni % 3 == 0, f'invalid mesh record: {name!r}')
        seen.add(name)
        if name not in wanted:
            p.skip(nv * 32 + ni * 4)
            continue
        used = set()
        for block in p.blocks(nv * 32):  # BLOCK is a multiple of the vertex stride
            used.update(block[28::32])
        require(max(used) < nmat, f'{name}: invalid material index')
        actual = {materials[i] for i in used}
        require(actual == wanted[name], f'{name}: layers {sorted(actual)}, expected {sorted(wanted[name])}')
        if 'imp_' in name:
            require(ni == 12, f'{name}: expected 12 impostor indices, got {ni}')
        for block in p.blocks(ni * 4):
            require(all(i < nv for (i,) in struct.iter_unpack('<I', block)), f'{name}: invalid vertex index')
    missing = wanted.keys() - seen
    require(not missing, f'missing geometry: {", ".join(sorted(missing))}')
    require(p.pos == p.size, 'trailing ASHM data')


def native(apk):
    # Never scan the enclosing ZIP, other ABIs, debug sections, or bytes appended to the .so.
    info = apk.getinfo(LIB)
    require(info.file_size <= 128 * BLOCK, f'{LIB}: oversized for this build')
    data = apk.read(info)
    require(len(data) >= 64 and data[:7] == b'\x7fELF\x02\x01\x01', f'{LIB}: expected little-endian ELF64')
    kind, arch, ver, _, phoff, _, _, ehsize, entsize, count = struct.unpack_from('<HHIQQQIHHH', data, 16)
    require((kind, arch, ver, ehsize, entsize) == (3, 183, 1, 64, 56), f'{LIB}: not an AArch64 ET_DYN image')
    require(64 <= phoff and phoff + count * entsize <= len(data), f'{LIB}: invalid program header table')
    readable = []
    executable = dynamic = False
    for i in range(count):
        typ, flags, off, _, _, size, mem, _ = struct.unpack_from('<II6Q', data, phoff + i * entsize)
        require(typ != 3, f'{LIB}: unexpected executable interpreter')
        if typ == 2 and size:
            dynamic = True
        if typ == 1:
            require(size <= mem and off + size <= len(data), f'{LIB}: invalid PT_LOAD range')
            executable |= bool(flags & 1 and size)
            if flags & 4 and size:
                readable.append((off, off + size))
    require(dynamic and executable, f'{LIB}: missing dynamic or executable segment')

    def contains(s):
        return any(data.find(s + b'\0', lo, hi) >= 0 for lo, hi in readable)

    require(contains(b'Java_com_ashfall_game_NativeEngine_preload'), f'{LIB}: missing NativeEngine JNI marker')
    for feature, choices in PROBES.items():
        hits = [s.decode('ascii') for s in choices if contains(s)]
        require(hits, f'{LIB}: no {feature} loader evidence (expected {choices!r})')
        print(f'OK {LIB} {feature}: {", ".join(hits)}')


def package_id(apk_path, aapt, expected):
    if not aapt and expected is None:
        print('SKIP application ID (not requested)')
        return
    aapt = aapt or shutil.which('aapt') or shutil.which('aapt2')
    require(aapt, 'application ID check requires a host-runnable aapt/aapt2; pass --aapt or set AAPT')
    result = subprocess.run([aapt, 'dump', 'badging', str(apk_path.resolve())], capture_output=True,
                            encoding='utf-8', errors='replace', timeout=60)
    require(result.returncode == 0, f'{aapt} dump badging failed ({result.returncode}): {result.stderr.strip()}')
    ids = re.findall(r"^package: name='([^'\r\n]+)'", result.stdout, re.M)
    require(len(ids) == 1, 'cannot identify a unique package name in AAPT badging')
    require(expected is None or ids[0] == expected, f'application ID {ids[0]!r}, expected {expected!r}')
    print(f'OK application ID: {ids[0]}')


def verify(path, assets, aapt, expected):
    layers = {}
    dims = None
    with zipfile.ZipFile(path) as apk:
        counts = Counter(apk.namelist())
        # Reject by entry name, not payload: even an LFS pointer is a packaging regression.
        for entry in counts:
            require(entry.rsplit('/', 1)[-1] not in ('forest_floor.pak', 'trail_textures.pak'),
                    f'{entry}: obsolete woodland pack')
        for key in ['AndroidManifest.xml', LIB] + [f'assets/{s}.pak' for s in (*TEXTURES, *MESHES)]:
            require(counts[key] == 1, f'{key}: expected one APK entry, found {counts[key]}')
        native(apk)
        for stem in (*TEXTURES, *MESHES):
            name = stem + '.pak'
            entry = 'assets/' + name
            size, sha, source = reference(assets / name)
            info = apk.getinfo(entry)
            require(info.file_size == size, f'{entry}: size {info.file_size}, expected {size} ({source})')
            magic = b'ASHT' if stem in TEXTURES else b'ASHM'
            with apk.open(info) as stream:
                p = Pak(stream, size)
                try:
                    require(p.fields('<4sI') == (magic, 1), f'expected {magic.decode()} v1 (not a pointer or stub)')
                    if stem in TEXTURES:
                        actual = texture_table(p, stem, layers)
                        require(dims is None or dims == actual, 'texture dimensions differ from base pack')
                        dims = actual
                    else:
                        mesh_table(p, stem, layers)
                except (ValueError, zipfile.BadZipFile) as exc:
                    raise Invalid(f'{entry}: {exc}') from exc
            got = p.digest.hexdigest()
            require(got == sha, f'{entry}: SHA256 {got}, expected {sha} ({source})')
            print(f'OK {entry} {magic.decode()} v1  {got}  ({source})')
    package_id(path, aapt, expected)
    print(f'PASS: arm64 woodland loader markers, {len(TEXTURES) + len(MESHES)} matching PAKs, '
          f'{len(layers)} texture layers, {sum(map(len, MESHES.values()))} required geometry names.')
    print('Static content check only; not a signature, runtime, visual or forest-budget test.')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('apk', type=Path, help='single APK containing both arm64 code and assets')
    parser.add_argument('assets', type=Path, help='trusted repo app/src/main/assets (blobs or LFS v1 pointers)')
    parser.add_argument('--expected-application-id', '--application-id', metavar='ID', help='require this exact manifest package')
    parser.add_argument('--aapt', default=os.environ.get('AAPT'), help='aapt/aapt2 executable (default: $AAPT; search PATH if ID requested)')
    args = parser.parse_args()
    try:
        verify(args.apk, args.assets, args.aapt, args.expected_application_id)
    except (ValueError, OSError, EOFError, RuntimeError, zipfile.BadZipFile, zlib.error, subprocess.TimeoutExpired) as exc:
        print(f'FAIL {args.apk}: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())

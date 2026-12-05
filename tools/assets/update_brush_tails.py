#!/usr/bin/env python3
"""Splice 4 x 3 authored brush tails into the pinned shipped APK, without rebuilding characters.

    python3 tools/assets/update_brush_tails.py --apk /root/apks/app-release.apk  # validate only
    python3 tools/assets/update_brush_tails.py --apk /root/apks/app-release.apk --apply

--apply installs only meshes.pak and rig.json after checking the staged pair. It requires a
working git-lfs clean filter and caches the old and new mesh objects locally. No git add/push.
"""
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

import anime
import catfolk
from common import Mesh
from merge_pak import read_mesh_pak, write_mesh_pak_merged

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
APP = ROOT / 'app/src/main/assets'
sys.path.insert(0, str(HERE.parent))
import verify_rig

HASH = {'meshes.pak': '321e53b8e29eded2eaf9a377eaa2f48f5eef016d62ed2edb08218e754e1b0e2e',
        'rig.json': '4e8ee7a95af27229c5b726b2f54a45f9cb6ce413255de02b50a6759ef5f9eeb9'}
CHARACTERS = ('mika', 'yuki', 'ren', 'sora')
SUFFIX = ('', '_lod1', '_lod2')
TARGETS = {name + suffix for name in CHARACTERS for suffix in SUFFIX}
BONES = [f'tail_{i}' for i in range(8)]


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def baseline(apk, directory):
    with zipfile.ZipFile(apk) as z:
        for name, expected in HASH.items():
            p = directory / name
            with z.open('assets/' + name) as src, p.open('wb') as dst:
                shutil.copyfileobj(src, dst)
            require(digest(p) == expected, f'{apk}: wrong baseline {name}')


def run_bounds(mask):
    hits = np.flatnonzero(mask)
    require(len(hits) and hits[-1] - hits[0] + 1 == len(hits), 'expected one contiguous tail run')
    return hits[0], hits[-1] + 1


def split(mesh, entry, fur):
    """Find independent tail vertex and triangle runs. Never select geometry by material alone."""
    parts = entry['parts']
    names = [p['name'] for p in parts]
    ids = np.array([names.index(b) for b in BONES])
    require([parts[i]['parent'] for i in ids] == [names.index('hips'), *ids[:-1]], 'wrong tail chain')
    vp = np.asarray(entry['vertexPart'])
    v = mesh['verts']
    tri = mesh['idx'].reshape(-1, 3)
    require(len(v) == len(vp) and tri.max() < len(v), 'mesh/rig mismatch')
    tail = np.isin(vp, ids)
    require(np.all(v['layer'][tail] == fur), 'unexpected tail material')
    corners = tail[tri]
    require(np.array_equal(corners.any(1), corners.all(1)), 'mixed body/tail triangle')
    return ids, run_bounds(tail), run_bounds(corners.all(1))


def donor(recipe, lod, load):
    fur = np.asarray(anime.hex2(recipe.get('fur', recipe['hair'])))
    tip = np.asarray(anime.hex2(recipe['fur_tip'])) if recipe.get('fur_tip') else fur * .62
    p, n, uv, idx, col, bones, joints = map(np.asarray, load(fur, tip, recipe.get('tabby'), lod=lod))
    nv = len(p)
    for a, shape in [(p, (nv, 3)), (n, (nv, 3)), (uv, (nv, 2)), (col, (nv, 3)), (joints, (8, 3))]:
        require(a.shape == shape and np.isfinite(a).all(), 'invalid donor coordinates or colors')
    require(nv and (np.linalg.norm(n, axis=1) > 1e-5).all(), 'empty mesh or zero normals')
    require(np.all((col >= 0) & (col <= 1)), 'expected sRGB color triples in [0,1]')
    require(idx.dtype.kind in 'ui' and idx.size and idx.size % 3 == 0 and idx.min() >= 0
            and idx.max() < nv, 'invalid donor indices')
    require(bones.dtype.kind in 'ui' and bones.shape == (nv,) and np.array_equal(np.unique(bones), range(8)),
            'need all eight bone assignments')
    require(np.array_equal(np.unique(bones[idx]), range(8)), 'tail bone missing from rendered triangles')
    require(np.allclose(joints[0], 0, atol=1e-6) and (np.linalg.norm(np.diff(joints, axis=0), axis=1) > 1e-5).all(),
            'expected eight distinct successive pivots relative to root')
    tri = idx.reshape(-1, 3).copy()
    # Same winding convention as anime._Out.emit; common.Mesh.add packs normals and colors once.
    fn = np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])
    flip = (fn * n[tri].sum(1)).sum(1) < 0
    tri[flip] = tri[flip][:, [0, 2, 1]]
    return p, n, uv, tri, col, bones, joints


def splice(m, entry, ids, runs, brush, root, scale, fur, body_weights):
    (a, b), (c, d) = runs
    p, n, uv, tri, col, bones, joints = brush
    p = root + p * scale
    # c.a is a breathing weight, not opacity. Sample the old full tail for all three LODs.
    tree, alpha = body_weights
    fresh = Mesh(m['name'])
    fresh.add(p, n, uv, tri, 'fur', color=col, metal=alpha[tree.query(p)[1]] / 255., outline=1.)
    v, idx = fresh.merged()
    v['layer'] = fur
    oldtri = m['idx'].reshape(-1, 3)
    def rebase(tris):
        t = tris.astype(np.int64)
        t[t >= b] += len(v) - (b - a)
        return t.ravel().astype('<u4')
    vertices = np.concatenate([m['verts'][:a], v, m['verts'][b:]])
    indices = np.concatenate([rebase(oldtri[:c]), idx + np.uint32(a), rebase(oldtri[d:])])
    parts = [p.copy() for p in entry['parts']]
    for i, pivot in zip(ids, root + joints * scale):
        parts[i]['pivot'] = [round(float(x), 5) for x in pivot]
    vp = entry['vertexPart']
    return (dict(m, verts=vertices, idx=indices, lo=None, hi=None),
            dict(entry, parts=parts, vertexPart=vp[:a] + ids[bones].tolist() + vp[b:]))


def build(base, out, load):
    pak = read_mesh_pak(base / 'meshes.pak')
    names = pak['names']
    fur = names.index('fur')
    old = {m['name']: m for m in pak['meshes']}
    require(len(old) == len(pak['meshes']), 'duplicate mesh name')
    rig = json.loads((base / 'rig.json').read_bytes())
    records = old.copy()  # replacing an existing key does not change its slot
    for name in CHARACTERS:
        recipe = anime.RECIPES[name]
        full = rig[name]
        ids, (a, b), _ = split(old[name], full, fur)
        piv = np.array([full['parts'][i]['pivot'] for i in ids])
        # The old tail_1 is five of the 42 ring gaps from the root. The ratio already includes
        # both character height and recipe length relative to the 0.60 m donor (don't scale twice).
        scale = np.linalg.norm(piv[1] - piv[0]) / (5 * .60 / 42)
        require(abs(scale - recipe['height'] * recipe['tail'] / .60) < .002, f'{name}: unexpected tail scale')
        v = old[name]['verts'][a:b]
        weights = cKDTree(v['p']), v['c'][:, 3]
        for lod, suffix in enumerate(SUFFIX):
            key = name + suffix
            entry = rig[key]
            require(entry['parts'] == full['parts'], f'{key}: baseline rig differs across LODs')
            ids, vr, tr = split(old[key], entry, fur)
            brush = donor(recipe, lod, load)
            if lod == 0:
                joints = brush[-1]
            require(np.array_equal(brush[-1], joints), f'{key}: inconsistent authored pivots across LODs')
            records[key], rig[key] = splice(old[key], entry, ids, (vr, tr), brush, piv[0], scale, fur, weights)
            print(f'{key}: {tr[1] - tr[0]} -> {len(brush[3])} tail triangles')
    write_mesh_pak_merged(out / 'meshes.pak', [dict(m, layers=names) for m in records.values()], names)
    (out / 'rig.json').write_text(json.dumps(rig, separators=(',', ':')))


def body_only(m, entry, fur):
    ids, (a, b), (c, d) = split(m, entry, fur)
    body = np.r_[0:a, b:len(m['verts'])]
    tri = m['idx'].reshape(-1, 3)
    idx = np.concatenate([tri[:c], tri[d:]]).astype(np.int64)
    idx[idx >= b] -= b - a
    # Preserve the splice locations too; compare everything except the donor and its eight pivots.
    parts = [({k: v for k, v in p.items() if k != 'pivot'} if i in ids else p) for i, p in enumerate(entry['parts'])]
    return a, c, m['verts'][body].tobytes(), idx.tobytes(), np.asarray(entry['vertexPart'])[body].tolist(), parts


def validate(base, out):
    old, new = [read_mesh_pak(d / 'meshes.pak') for d in (base, out)]
    before, after = [json.loads((d / 'rig.json').read_bytes()) for d in (base, out)]
    require(old['names'] == new['names'] and list(before) == list(after), 'layer table or rig keys changed')
    require([m['name'] for m in old['meshes']] == [m['name'] for m in new['meshes']], 'mesh order changed')
    require(all(before[k] == after[k] for k in before.keys() - TARGETS), 'unrelated rig changed')
    fur = old['names'].index('fur')
    for m, n in zip(old['meshes'], new['meshes']):
        key = m['name']
        if key not in TARGETS:
            require(all(m[f].tobytes() == n[f].tobytes() for f in ('verts', 'idx', 'lo', 'hi')), f'{key}: changed')
        else:
            meta = lambda entry: {k: v for k, v in entry.items() if k not in ('parts', 'vertexPart')}
            require(meta(before[key]) == meta(after[key]), f'{key}: rig metadata changed')
            require(body_only(m, before[key], fur) == body_only(n, after[key], fur), f'{key}: non-tail change')
            require(after[key]['parts'] == after[key.split('_')[0]]['parts'], f'{key}: LOD rig mismatch')
            p = n['verts']['p']
            require(np.array_equal(n['lo'], p.min(0)) and np.array_equal(n['hi'], p.max(0)), f'{key}: bad bounds')
    meshes = verify_rig.read_mesh_index(out / 'meshes.pak')
    problems = []
    for k, entry in after.items():
        verify_rig.check_entry(k, entry, meshes, problems)
    verify_rig.check_viewmodel(None, meshes, problems)
    require(not problems, '; '.join(problems))
    print(f'Validated {len(TARGETS)} tail splices, {len(meshes)-len(TARGETS)} untouched meshes, {len(after)} rigs.')


def install(base, out):
    # Refuse to clobber pending asset edits. A rerun from the same APK/donor is safe.
    for name in HASH:
        dest = APP / name
        expected = {HASH[name], digest(out / name)}
        if name == 'meshes.pak' and dest.stat().st_size < 1024:
            pointer = (f'version https://git-lfs.github.com/spec/v1\noid sha256:{HASH[name]}\n'
                       f'size {(base / name).stat().st_size}\n')
            require(dest.read_bytes() == pointer.encode(), f'unknown LFS pointer: {dest}')
        elif digest(dest) not in expected:
            # A previous brush bake is fine too, but prove that its changes were
            # confined to these tails before replacing either member of the pair.
            validate(base, APP)
            break
    clean = subprocess.check_output(['git', 'config', '--get', 'filter.lfs.clean'], cwd=ROOT, text=True).strip()
    require(clean == 'git-lfs clean -- %f', 'configure the local filter with git lfs install --local --skip-repo')
    # clean stores the object and prints the pointer, without touching the index or the remote.
    for directory in (base, out):
        with (directory / 'meshes.pak').open('rb') as f:
            # No path argument: the worktree may still hold a 133-byte pointer. LFS must
            # size the streamed object, not infer its size from the worktree path.
            pointer = subprocess.check_output(['git', 'lfs', 'clean'], cwd=ROOT, stdin=f)
        require(f'oid sha256:{digest(directory / "meshes.pak")}'.encode() in pointer, 'LFS clean failed')
    # Two renames cannot be atomic as a pair. Keep the original mesh inode for rollback
    # if the second rename fails (including when the original is just the LFS pointer).
    backup = out / 'original-mesh'
    backup.hardlink_to(APP / 'meshes.pak')
    (out / 'meshes.pak').replace(APP / 'meshes.pak')
    try:
        (out / 'rig.json').replace(APP / 'rig.json')
    except BaseException:
        backup.replace(APP / 'meshes.pak')
        raise
    print(f'Installed meshes.pak and rig.json in {APP}; nothing staged.')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--apk', type=Path, required=True)
    ap.add_argument('--apply', action='store_true', help='install verified files; default is validation only')
    args = ap.parse_args()
    missing = [f'brush_tail{s}.npz' for s in SUFFIX if not (HERE / f'brush_tail{s}.npz').is_file()]
    require(not missing, 'missing authored assets: ' + ', '.join(missing))
    require(hasattr(catfolk, 'brush_mesh'), 'need catfolk.brush_mesh')
    # Stage on the destination filesystem for atomic replacement of each individual file.
    with tempfile.TemporaryDirectory(dir=APP if args.apply else None) as tmp:
        base, out = Path(tmp) / 'base', Path(tmp) / 'out'
        base.mkdir(); out.mkdir()
        baseline(args.apk, base)
        build(base, out, catfolk.brush_mesh)
        validate(base, out)
        if args.apply:
            install(base, out)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError, zipfile.BadZipFile) as e:
        sys.exit(str(e))

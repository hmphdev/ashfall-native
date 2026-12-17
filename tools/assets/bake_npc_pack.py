#!/usr/bin/env python3
"""Targeted NPC bake. Never builds textures or writes into the app's assets.

From an immutable copy of the generator sources (install numpy, scipy, pillow, trimesh,
pymeshlab; use identical versions across shards):

  python tools/assets/bake_npc_pack.py build --out /tmp/shards --names yuki tobin
  # Run build on disjoint name lists concurrently on separate workers, or omit --names for all.
  # Collect the per-NPC subdirectories under one root, without mixing source snapshots.
  python tools/assets/bake_npc_pack.py merge --shards /tmp/shards --out /tmp/new-pair
  python tools/assets/bake_npc_pack.py verify --pair /tmp/new-pair

merge/verify take --base (default: installed assets at the pinned pre-fit revision).
For a rehearsal ONLY, pass the same explicit --names subset to build, merge and verify.
No app packs are needed on the build workers. Shards are intermediates, not game assets.
"""
import argparse
import hashlib
import importlib.metadata
import json
import os
from pathlib import Path
import platform
import sys
import tempfile

import numpy as np

import common
import merge_pak
import rig

HERE = Path(__file__).resolve().parent
APP = HERE.parents[1] / 'app/src/main/assets'
sys.path.insert(0, str(HERE.parent))
import verify_rig

# The post-brush-tail installed pair, NOT update_brush_tails.HASH (pre-brush APK).
BASE = {'meshes.pak': 'cdf7e2c2fb5dbe493af91343f66744c2f4eac6e35b6797243af342472582b928',
        'rig.json': 'ac2282b826d4f4f1e3ff8f816470cf8ef5f0454a9f88d7dba566c5c5b79810ba'}
TEXTURES = '64b41d7efa3f29b5441b99c55f0416bb2df4643c153fdcf32aef9d38a2554eb1'
VRMS = {'Seed-san.vrm': '624d0d554bc205bbdc33e22a68a2c3c20edebb3e573011ead8878a65e5329b23',
        'VRM1_Constraint_Twist_Sample.vrm': '12c2b97e95e700783a6a550dc0eee2d7880aeedccef9ae67bc4c5a2f0f2631a2'}
NPCS = ('mara pip rook sael kai tobin corvin dorrin bram lucan hobb osric odile ysolde ines lyra '
        'tamsin brigid nell bandit_1 bandit_2 bandit_3 bandit_4 soldier_1 soldier_2 cultist_1 '
        'mika yuki ren sora').split()
CATS = {'mika', 'yuki', 'ren', 'sora'}
SUFFIX = ('', '_lod1', '_lod2')
BONES = [f'tail_{i}' for i in range(8)]


def need(ok, msg):
    if not ok:
        raise ValueError(msg)


def sha(p):
    with p.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def compact(value):
    return json.dumps(value, separators=(',', ':'), allow_nan=False).encode()


def sources():
    files = ['anime.py', 'catfolk.py', 'common.py', 'lod.py', 'models.py', 'textures.py', 'merge_pak.py',
             'rig.py', 'update_brush_tails.py', '../verify_rig.py', Path(__file__).name,
             *['brush_tail' + s + '.npz' for s in SUFFIX]]
    files += [f for f in ('garment_fit.py', 'cloth_shell.py') if (HERE / f).is_file()]
    return {f: sha(HERE / f) for f in files}


def check_base(base):
    for f, h in BASE.items():
        need(sha(base / f) == h, f'{base / f}: need the original post-brush baseline (real LFS bytes)')
    # An isolated baseline may contain just the pair. If textures are installed, check the real file.
    if (base / 'textures.pak').exists():
        need(sha(base / 'textures.pak') == TEXTURES, 'installed texture pack does not match baseline')


def compact_rig(p):
    raw = p.read_bytes()
    entries = json.loads(raw)
    # This property makes equality of compact(non-NPC entry) a byte-for-byte guarantee,
    # including field order and number spelling, not just structural equality of JSON objects.
    need(compact(entries) == raw, f'{p}: expected canonical compact JSON')
    return entries


def tail_free(full):
    """Remove only generated tail parts, before any LOD operation. Return the dynamic insertion slot.

    lod_parts precedes BOTH hidden detail and joint caps; don't infer it from a fixed cap count.
    The full mesh and each decimated body carry their own matching list of vertexPart arrays.
    """
    r = full.rig
    vp = r['vertexPart']
    need(len(vp) == len(full.parts) and all(len(a) == len(v) for a, (v, _) in zip(vp, full.parts)),
         f'{full.name}: bad part lengths')
    need(0 <= full.lod_parts <= len(full.parts) - len(r['caps']), f'{full.name}: bad LOD cutoff')
    if full.name not in CATS:
        return None
    names = [n for n, parent in r['parts']]
    ids = [names.index(n) for n in BONES]
    slots = []
    for k, (weights, (v, idx)) in enumerate(zip(vp, full.parts)):
        hit = np.isin(weights, ids)
        if hit.any():
            need(hit.all() and (v['layer'] == full.layers.index('fur')).all(), 'mixed body/tail part')
            slots.append(k)
    need(slots and slots == list(range(slots[0], slots[-1] + 1)) and slots[-1] < full.lod_parts,
         f'{full.name}: no isolated generated tail before LOD cutoff')
    a, b = slots[0], slots[-1] + 1
    del full.parts[a:b]
    full.rig['vertexPart'] = vp[:a] + vp[b:]
    full.lod_parts -= b - a
    return a


def build(out, names):
    import anime
    import lod
    need(set(NPCS) == set(anime.RECIPES), 'recipe roster changed; audit target list')
    # Pin downloaded inputs even on a cold worker. No VRM binaries in the shard/repo.
    for file, url in zip(VRMS, (anime.SEED_URL, anime.BASE_URL)):
        need(sha(Path(common.fetch(url, 'vrm/' + file))) == VRMS[file], f'{file}: wrong source')
    provenance = dict(source=sources(), vrm=VRMS, python=platform.python_version(), machine=platform.machine(),
                      packages={p: importlib.metadata.version(p) for p in
                                ('numpy', 'scipy', 'pillow', 'trimesh', 'pymeshlab')})
    gen = anime.Generator()
    out.mkdir(exist_ok=True, parents=True)
    for name in names:
        dest = out / name
        need(not dest.exists(), f'stale shard: {dest}')
        full = gen.build(name, anime.RECIPES[name])[0]
        caps = full.rig['caps']
        slot = tail_free(full)
        meshes = [full, *lod.lods(full)]  # body budget excludes the entire authored tail
        entries, slots = {}, {}
        for s, m in zip(SUFFIX, meshes, strict=True):
            need(m.name == name + s, 'unexpected LOD name')
            if s:
                need(not m.rig['caps'] and len(m.parts) == full.lod_parts, f'{m.name}: wrong LOD parts')
            entries[m.name] = rig.entry(m)
            if slot is not None:
                # Offsets in THIS body's vertex/index streams. They can differ at every level.
                slots[m.name] = [sum(len(v) for v, _ in m.parts[:slot]),
                                 sum(len(i) for _, i in m.parts[:slot])]
        with tempfile.TemporaryDirectory(dir=out) as tmp:
            stage = Path(tmp) / name
            stage.mkdir()
            common.write_mesh_pak(stage / 'body.pak', meshes)
            (stage / 'rig.json').write_bytes(compact(entries))
            info = dict(npc=name, provenance=provenance, tail_slots=slots, caps=caps,
                        files={f: sha(stage / f) for f in ('body.pak', 'rig.json')})
            (stage / 'shard.json').write_bytes(compact(info))
            stage.rename(dest)
        print(f'{name}: {len(caps)} joint caps; staged {dest}', flush=True)


def part_desc(parts, i):
    p = parts[i]
    return dict(p, parent=parts[p['parent']]['name'] if p['parent'] >= 0 else None)


def tail(record, entry, fur):
    # Same chain/material/closed triangle-run checks as the authored-tail installer.
    from update_brush_tails import split
    ids, (a, b), (c, d) = split(record, entry, fur)
    desc = [part_desc(entry['parts'], i) for i in ids]
    labels = np.asarray(entry['vertexPart'])[a:b]
    return (record['verts'][a:b], record['idx'][3*c:3*d] - np.uint32(a),
            np.asarray([list(ids).index(i) for i in labels]), desc)


def graft(m, entry, old, old_entry, fur, slot):
    v, idx, labels, desc = tail(old, old_entry, fur)
    parts = entry['parts']
    names = [p['name'] for p in parts]
    ids = [names.index(n) for n in BONES]
    need(not np.isin(entry['vertexPart'], ids).any(), f"{m['name']}: body still has tail labels")
    for i, p in zip(ids, desc):
        current = part_desc(parts, i)
        need(current['parent'] == p['parent'], f"{m['name']}: changed tail parent")
        need(np.linalg.norm(np.subtract(p['pivot'], current['pivot'])) < .002,
             f"{m['name']}: old tail would detach; check generator pose/scale")
        parts[i] = dict(p, parent=names.index(p['parent']))
    a, c = slot
    nv, ni = len(m['verts']), len(m['idx'])
    need(0 <= a <= nv and 0 <= c <= ni and c % 3 == 0, 'invalid tail insertion offsets')
    need((m['idx'][:c] < a).all() and (m['idx'][c:] >= a).all(), 'insertion crosses mesh parts')
    m['verts'] = np.concatenate([m['verts'][:a], v, m['verts'][a:]])
    m['idx'] = np.concatenate([m['idx'][:c], idx + np.uint32(a), m['idx'][c:] + np.uint32(len(v))])
    entry['vertexPart'][a:a] = np.asarray(ids)[labels].tolist()


def table(pak):
    rows = {m['name']: m for m in pak['meshes']}
    need(len(rows) == len(pak['meshes']), 'duplicate mesh name')
    return rows


def assemble(base, shards, out, names):
    pak = merge_pak.read_mesh_pak(base / 'meshes.pak')
    rows, layers = table(pak), pak['names']
    entries = compact_rig(base / 'rig.json')
    src, provenance = sources(), None
    for name in names:
        d = shards / name
        info = json.loads((d / 'shard.json').read_bytes())
        need(info['npc'] == name and info['provenance']['source'] == src and info['provenance']['vrm'] == VRMS,
             f'{name}: wrong source snapshot or stale shard')
        provenance = provenance or info['provenance']
        need(info['provenance'] == provenance, f'{name}: mixed build environments')
        for f in ('body.pak', 'rig.json'):
            need(sha(d / f) == info['files'][f], f'{d / f}: digest mismatch')
        local = merge_pak.read_mesh_pak(d / 'body.pak')
        rigs = compact_rig(d / 'rig.json')
        keys = [name + s for s in SUFFIX]
        need(list(table(local)) == list(rigs) == keys, f'{name}: incomplete LOD triplet')
        need(set(info['tail_slots']) == (set(keys) if name in CATS else set()), f'{name}: wrong tail slots')
        remap = np.array([layers.index(n) for n in local['names']], np.uint8)  # unknown layers are errors
        for m in local['meshes']:
            k = m['name']
            need(k in rows and k in entries, f'missing baseline record {k}')
            m['verts']['layer'] = remap[m['verts']['layer']]
            entry = rigs[k]
            if name in CATS:
                graft(m, entry, rows[k], entries[k], layers.index('fur'), info['tail_slots'][k])
            rows[k] = dict(m, lo=None, hi=None)
            entries[k] = entry
        print(f'{name}: {len(info["caps"])} full-only caps; tris', *(len(rows[k]['idx'])//3 for k in keys))
    merge_pak.write_mesh_pak_merged(out / 'meshes.pak', [dict(m, layers=layers) for m in rows.values()], layers)
    (out / 'rig.json').write_bytes(compact(entries))


def validate(base, pair, names):
    old, new = [merge_pak.read_mesh_pak(d / 'meshes.pak') for d in (base, pair)]
    before, after = [compact_rig(d / 'rig.json') for d in (base, pair)]
    a, b = table(old), table(new)
    need(old['names'] == new['names'] and list(a) == list(b) and list(before) == list(after), 'table order changed')
    keys = {n+s for n in names for s in SUFFIX}
    need(keys <= a.keys() and keys <= after.keys(), 'missing target records')
    for k in before.keys() - keys:
        need(compact(before[k]) == compact(after[k]), f'{k}: unrelated rig bytes changed')
    for k in a.keys() - keys:
        need(all(a[k][f].tobytes() == b[k][f].tobytes() for f in ('verts', 'idx', 'lo', 'hi')),
             f'{k}: unrelated mesh bytes changed')
    fur = old['names'].index('fur')
    tails = 0
    for name in names:
        for s, tri_limit in zip(SUFFIX, (1, .40, .12)):
            k = name + s
            m = b[k]
            verts, idx = m['verts'], m['idx']
            p = verts['p']
            need(len(idx) and len(idx) % 3 == 0 and idx.max() < len(p), f'{k}: bad index buffer')
            need(np.isfinite(p).all() and np.isfinite(verts['uv']).all() and verts['layer'].max() < len(old['names']),
                 f'{k}: invalid vertex')
            need(np.array_equal(m['lo'], p.min(0)) and np.array_equal(m['hi'], p.max(0)), f'{k}: bad bounds')
            need(len(idx) <= len(b[name]['idx']) * tri_limit, f'{k}: over {tri_limit:.0%} LOD budget')
            need(after[k]['parts'] == after[name]['parts'], f'{k}: inconsistent LOD skeleton')
            if name in CATS:
                src, dst = tail(a[k], before[k], fur), tail(m, after[k], fur)
                need(all(x.tobytes() == y.tobytes() for x, y in zip(src[:3], dst[:3])) and src[3] == dst[3],
                     f'{k}: authored geometry, winding, vertex weights or tail chain changed')
                tails += 1
    meshes = verify_rig.read_mesh_index(pair / 'meshes.pak')
    errors = []
    for k, entry in after.items():
        verify_rig.check_entry(k, entry, meshes, errors)
    verify_rig.check_viewmodel(None, meshes, errors)
    need(not errors, '\n'.join(errors))
    print(f'Validated {len(keys)} NPC records, {tails} authored tails, {len(a)-len(keys)} unchanged meshes, '
          f'{len(before)-len(keys)} unchanged rigs; all {len(after)} rigs pass.')
    for f in BASE:
        print(f'{sha(pair / f)}  {pair / f}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    for cmd in ('build', 'merge', 'verify'):
        s = sub.add_parser(cmd)
        s.add_argument('--names', nargs='+', choices=NPCS, default=NPCS)
        if cmd != 'build':
            s.add_argument('--base', type=Path, default=APP)
        if cmd != 'verify':
            s.add_argument('--out', type=Path, required=True)
        if cmd == 'merge':
            s.add_argument('--shards', type=Path, required=True)
        if cmd == 'verify':
            s.add_argument('--pair', type=Path, required=True)
    args = ap.parse_args()
    need(len(set(args.names)) == len(args.names), 'duplicate NPC selection')
    if args.cmd == 'build':
        need(args.out.resolve() != APP.resolve(), 'build outside installed assets')
        build(args.out, args.names)
        return
    check_base(args.base)
    if args.cmd == 'verify':
        validate(args.base, args.pair, args.names)
        return
    dest = args.out.resolve()
    need(not dest.exists() and dest != APP.resolve(), '--out must be a new staging directory')
    dest.parent.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        stage = Path(tmp) / 'pair'
        stage.mkdir()
        assemble(args.base, args.shards, stage, args.names)
        validate(args.base, stage, args.names)
        stage.rename(dest)


if __name__ == '__main__':
    main()

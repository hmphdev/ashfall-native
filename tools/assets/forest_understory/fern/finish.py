"""External CI Python. Pack Blender's indexed strips; inspect the finished bytes."""
import json
from pathlib import Path
import struct
import sys

import numpy as np
from PIL import Image

from form import LANE, ROOT, SIZE, SPAN, STATIONS, axis, half_uv, row

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import common

LAYER = 'forest_frond'
NAMES = tuple(f'fern_forest_{j}' for j in range(3))


def need(ok, message):
    if not ok:
        raise ValueError(message)


def pack_meshes(out):
    meshes = []
    with np.load(out/'ribbons.npz', allow_pickle=False) as src:
        for name in NAMES:
            p, n, uv, tri, color, wind = (src[name+'_'+k] for k in ('p','n','uv','tri','tint','wind'))
            m = common.Mesh(name)
            m.add(p, n, uv, tri, LAYER, color=color, rough=.86, wind=wind)
            meshes.append(m)
    common.write_mesh_pak(out/'forest_ferns.pak', meshes)


def label(data, pos):
    length = data[pos]
    return data[pos+1:pos+1+length].decode('ascii'), pos+1+length


def magnitude(a):
    return np.linalg.norm(a, axis=-1)


def check_crown(name, v, idx, bounds, count):
    def check(ok, why):
        need(ok, f'{name}: {why}')
    tri = idx.reshape(-1, 3)
    p, uv = v['p'], v['uv']
    n = v['n'][:, :3].astype(float)/127
    check(np.isfinite(p).all() and np.isfinite(uv).all(), 'non-finite vertex')
    check(np.allclose(bounds, [*p.min(0), *p.max(0)], atol=1.e-6), 'stale bounds')
    check((idx < len(v)).all() and len(np.unique(idx)) == len(v), 'index range / unused vertex')
    check((v['layer'] == 0).all() and (v['emis'] == 0).all() and (v['n'][:,3] == 0).all(), 'layer / emission / ink')
    check((abs(magnitude(n)-1) < .012).all(), 'non-unit normals')
    a, b, c = p[tri].transpose(1,0,2)
    faces = np.cross(b-a, c-a)
    check((magnitude(faces) > 1.e-6).all(), 'zero-area triangle')
    check(((faces * n[tri].mean(axis=1)).sum(axis=1) > 0).all(), 'reversed winding')
    check(len(p) == count*8 and len(tri) == count*6, 'strip budget')
    check((tri[:, :1]//8 == tri//8).all(), 'bridged fronds')
    check((np.bincount(tri[:,0]//8, minlength=count) == 6).all(), 'incomplete frond')
    edges = p.reshape(count, 4, 2, 3)
    mid = edges.mean(axis=2)
    across = edges[:,:,1] - edges[:,:,0]
    across /= magnitude(across)[...,None]
    plan = mid[:,:,[0,2]]
    check((magnitude(plan[:,0]) < .06).all() and (magnitude(plan[:,-1]) > .24).all(), 'floating or detached at base')
    check(-.06 < p[:,1].min() < 0 and .56 <= p[:,1].max() <= .78, 'ground seating or height')
    ray = mid[:,-1] - mid[:,0]
    lift = magnitude(np.cross(mid[:,1:3]-mid[:,:1], ray[:,None,:])) / magnitude(ray)[:,None]
    twist = np.degrees(np.arccos(np.clip((across[:,0]*across[:,-1]).sum(1), -1, 1)))
    check((lift.max(1) > .045).all() and np.median(twist) > 14, 'flat or untwisted ribbons')
    angles = np.sort(np.arctan2(plan[:,-1,1], plan[:,-1,0]))
    check(max(np.diff(np.r_[angles, angles[0]+2*np.pi])) < 2.7, 'one-sided / empty crown')
    flex = v['wind'].reshape(count, 4, 2).astype(int)
    check((flex[:,0] == 0).all() and (np.diff(flex,axis=1) > 0).all(), 'roots must stay still, tips must flex')
    # The heel is the bottom of the PNG, the spear is at the top, and an entire
    # ribbon must stay in one lane. No upside-down or cross-lane sampling.
    tex = uv.reshape(count,4,2,2)*SIZE
    check(((uv >= 0) & (uv <= 1)).all(), 'UV range')
    check(np.allclose(tex[:,:,:,1], np.array([row(t) for t in STATIONS])[None,:,None], atol=.01), 'flipped V')
    lane_id = (tex[...,0]//LANE).astype(int)
    check((lane_id == lane_id[:,:1,:1]).all() and len(np.unique(lane_id)) == 2, 'bad or missing frond lane')
    for blade, lane in zip(tex, lane_id[:,0,0]):
        for j, t in enumerate(STATIONS):
            x = axis(t, lane)
            check(np.allclose(blade[j,:,0], [x-half_uv(t), x+half_uv(t)], atol=.01), 'UV sleeve misplaced')
    return dict(name=name, fronds=count, vertices=len(p), triangles=len(tri),
                top_m=round(float(p[:,1].max()), 3), span_xz_m=np.ptp(plan[:,-1], axis=0).round(3).tolist(),
                median_blade_turn_deg=round(float(np.median(twist)), 1))


def check_meshes(out):
    b = (out/'forest_ferns.pak').read_bytes()
    need(struct.unpack_from('<4sIII', b) == (b'ASHM', 1, 3, 1), 'ASHM header')
    name, pos = label(b, 16)
    need(name == LAYER, 'unresolved ASHM material')
    report = []
    for count, expected in enumerate(NAMES, 6):
        name, pos = label(b, pos)
        need(name == expected, f'unexpected mesh {name}')
        nv, ni, *bbox = struct.unpack_from('<II6f', b, pos)
        pos += 32
        v = np.frombuffer(b, common.VERTEX, nv, pos)
        pos += nv*32
        idx = np.frombuffer(b, '<u4', ni, pos)
        pos += ni*4
        report.append(check_crown(name, v, idx, bbox, count))
    need(pos == len(b), 'trailing ASHM bytes')
    need(sum(r['triangles'] for r in report) <= 3*42 and sum(r['vertices'] for r in report) <= 3*56,
         'exceeds measured fern_ mean')
    return report


# Khronos ETC2 RGBA8: the first eight bytes of each block are EAC alpha.
# Decode just this channel, directly from ASHT, independently of the encoder.
NEG = np.array([[-3,-6,-9,-15], [-3,-7,-10,-13], [-2,-5,-8,-13], [-2,-4,-6,-13],
                [-3,-6,-8,-12], [-3,-7,-9,-11], [-4,-7,-8,-11], [-3,-5,-8,-11],
                [-2,-6,-8,-10], [-2,-5,-8,-10], [-2,-4,-8,-10], [-2,-5,-7,-10],
                [-3,-4,-7,-10], [-1,-2,-3,-10], [-4,-6,-8,-9], [-3,-5,-7,-9]], np.int16)
MODS = np.concatenate([NEG, -NEG-1], axis=1)


def decode_alpha(payload, w):
    nb = max(1, w//4)
    blocks = np.frombuffer(payload, np.uint8).reshape(-1, 16)
    selectors = np.zeros(len(blocks), dtype=np.uint64)
    for col in blocks[:,2:8].T:
        selectors = (selectors << 8) | col
    shifts = 45 - 3*np.arange(16, dtype=np.uint64)
    ids = ((selectors[:,None] >> shifts) & 7).astype(int)
    step = MODS[(blocks[:,1] & 15)[:,None], ids]
    a = blocks[:,0,None].astype(np.int16) + (blocks[:,1,None] >> 4)*step
    # Block stream in row order, selectors within a block in column order.
    return np.clip(a, 0, 255).reshape(nb,nb,4,4).transpose(0,3,1,2).reshape(nb*4,nb*4)[:w,:w]


def check_art(mask, level):
    """Measure interior teeth and gaps at actual GPU alpha-test threshold."""
    w = len(mask)
    shrink = 1 << level
    y = (np.arange(w)+.5)*shrink
    t = (ROOT-y)/SPAN
    metrics = []
    for lane in range(2):
        ax = np.array([axis(v, lane) for v in t])
        # Sample two parallel tracks along the mid-blade, away from both the
        # continuous rachis and the empty exterior. Pinnae must alternate with sky.
        rows = (.19 < t) & (t < .79)
        runs = []
        for side in (-1, 1):
            col = ((ax+side*48)/shrink).astype(int)
            wing = mask[np.arange(w), col][rows]
            runs.append(int(np.count_nonzero(wing & ~np.r_[False,wing[:-1]])))
            need(.12 < wing.mean() < .89, f'lane {lane}, mip {level}: solid or absent wing')
        need(min(runs) >= (3 if level < 4 else 2), f'lane {lane}, mip {level}: paired pinnae merged')
        blade = mask[:, lane*(w//2):(lane+1)*(w//2)]
        coverage = float(blade.mean())
        need(.16 < coverage < .63, f'lane {lane}, mip {level}: area drift ({coverage:.1%})')
        metrics.append(dict(coverage=round(coverage, 4), left_right_teeth=runs))
    return metrics


def check_texture(out):
    b = (out/'forest_frond.pak').read_bytes()
    need(struct.unpack_from('<4sIII', b) == (b'ASHT', 1, SIZE, 10), 'ASHT header')
    name, pos = label(b, 16)
    flags, count, ao, al, no, nl = struct.unpack_from('<6I', b, pos)
    sizes = [max(1, (SIZE >> level)//4)**2 * 16 for level in range(10)]
    need(name == LAYER and flags == common.Layer.CUTOUT and count == 1, 'ASHT directory / flags')
    need(ao == pos+24 and al == nl == sum(sizes) and no == ao+al and no+nl == len(b), 'ASHT mip extents')
    with Image.open(out/'forest_frond.png') as im:
        need(im.mode == 'RGBA' and im.size == (SIZE,SIZE), 'expected 512 straight RGBA')
        rgba = np.asarray(im).astype(np.float32)/255
    rgb, alpha = rgba[:,:,:3], rgba[:,:,3]
    ts = (ROOT-(np.arange(SIZE)+.5))/SPAN
    warmth = []
    for lane in range(2):
        ax = np.array([axis(t,lane) for t in ts])
        spine = alpha[np.arange(SIZE), ax.astype(int)]
        need((spine[(.012 < ts) & (ts < .978)] > .5).mean() > .99, 'disconnected midrib')
        # The artwork must actually fit the drawn (linear-sided) UV sleeve.
        mids = np.interp(ts, STATIONS, [axis(t,lane) for t in STATIONS])
        widths = np.interp(ts, STATIONS, [half_uv(t) for t in STATIONS])
        cols = np.arange(lane*LANE, (lane+1)*LANE)+.5
        inside = (abs(cols[None,:]-mids[:,None]) <= widths[:,None]) & (ts[:,None] >= 0) & (ts[:,None] <= 1)
        leaf = alpha[:,lane*LANE:(lane+1)*LANE] > .5
        need((leaf & ~inside).sum() <= leaf.sum()*.002, 'UV sleeve clips leaf')
        samples = rgb[:,lane*LANE:(lane+1)*LANE][leaf]
        g = samples[:,1]
        need(np.percentile(g, 90)-np.percentile(g, 10) > .095, 'washed-out pigment')
        warmth.append(np.median(samples[:,0]/np.maximum(g, .01)))
    need(warmth[1]-warmth[0] > .045, 'lost warm / shade lane contrast')
    need(not alpha[[0,-1]].any() and not alpha[:,[0,LANE-1,LANE,SIZE-1]].any(), 'cutout has no gutter')
    need(rgb[:,:,1].min() > .20, 'transparent black will bleed into the mips')
    report = {}
    mips = common.Layer(name, rgb, alpha, cutout=True).mips()
    for level, size in enumerate(sizes):
        w = SIZE >> level
        payload = b[ao:ao+size]
        ao += size
        decoded = decode_alpha(payload, w)
        mask = decoded >= 128
        rgb_mip, want, _ = mips[level]
        if level == 3:
            # Compare a full colour+alpha mip to the PNG-derived reference,
            # not just the alpha half of each compressed block.
            ref = np.uint8(np.dstack((rgb_mip, want))*255 + .5)
            need(payload == common.etc2_rgba(ref), '64px colour mip mismatch')
        if w >= 32:
            need(np.abs(decoded/255.-want).mean() < .055, f'mip {level}: alpha payload != source')
        if level in (0, 2, 3, 4):
            need(abs(mask.mean()-(alpha > .5).mean()) < .08, f'mip {level}: cutout coverage drift')
            report[w] = check_art(mask, level)
            # Smaller mips need broad, warm/cool faces, not just a speckled base map.
            g = mips[level][0][:,:,1][mask]
            need(np.percentile(g,90)-np.percentile(g,10) > .06, f'mip {level}: flat pigment')
    return report


def finish(out):
    pack_meshes(out)
    crowns = check_meshes(out)
    atlas = check_texture(out)
    with (out/'forest_ferns.blend').open('rb') as f:
        need(f.read(7) == b'BLENDER', 'missing uncompressed editable Blender scene')
    report = json.dumps(dict(crowns=crowns, decoded_mips=atlas), indent=2)
    (out/'forest_ferns.checks.json').write_text(report+'\n', encoding='utf-8')
    print(report)


if __name__ == '__main__':
    finish(Path(sys.argv[1]))

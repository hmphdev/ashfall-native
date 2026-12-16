"""Private CI, external Python. Top-down sample coverage from the Blender meshes."""
from pathlib import Path
import sys

import numpy as np
from PIL import Image

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common

SIZE = 512
SS = 4
CACHE = '.pine_sprig_geometry.npz'
# Extra texels above the sampled crown act as a gutter. Never tile in V.
HEM_START = 370


def read_scene(cache):
    positions, colors, low, high = [], [], [], []
    with np.load(cache, allow_pickle=False) as data:
        for name, y0, y1 in [('bough', 0, 354), ('hem', HEM_START, SIZE)]:
            pos, rgb = data[name], data[name+'_rgb']
            if (pos.ndim != 3 or pos.shape[1:] != (3, 3) or rgb.shape != (len(pos), 3)
                    or not len(pos) or not np.isfinite(pos).all() or not np.isfinite(rgb).all()):
                raise ValueError(f'invalid {name} triangle stream')
            left, right = pos[:,:,0].min(1), pos[:,:,0].max(1)
            copies = (0,)
            if name == 'hem':
                copies = range(int(np.ceil(-right.max()/SIZE)), int(np.floor(1-left.min()/SIZE))+1)
            for k in copies:
                keep = (right+k*SIZE > 0) & (left+k*SIZE < SIZE)
                placed = pos[keep]
                placed[:,:,0] += k*SIZE
                positions.append(placed)
                colors.append(rgb[keep])
                low.append(np.full(len(placed), y0*SS, np.int32))
                high.append(np.full(len(placed), y1*SS, np.int32))
    return tuple(np.concatenate(seq) for seq in (positions, colors, low, high))


def intervals(start, stop):
    """Expand many half-open integer intervals to (source index, sample coord)."""
    n = np.maximum(0, stop-start)
    j = np.repeat(np.arange(len(n), dtype=np.int32), n)
    offsets = np.cumsum(n, dtype=np.int32) - n
    coord = np.arange(len(j), dtype=np.int32) + (start-offsets)[j]
    return j, coord


def safe_ratio(a, b):
    return np.divide(a, b, out=np.zeros_like(a), where=b != 0)


def project(positions, colors, row_min, row_stop):
    """Scan-convert triangle spans. Highest actual interpolated Z wins each sample.

    Batching *spans*, rather than allocating an image/mask per fine needle or
    drawing in centroid order, keeps both the workload and crossings tractable.
    """
    res = SIZE * SS
    depth = np.full(res*res, -np.inf, np.float32)
    face = np.full(res*res, -1, np.int32)
    normal = np.cross(positions[:,1]-positions[:,0], positions[:,2]-positions[:,0])
    normal /= np.maximum(1.e-12, np.linalg.norm(normal, axis=1))[:,None]
    normal *= np.where(normal[:,2:] < 0, -1, 1)
    # A little facet modelling in the albedo, not a hard baked cast shadow.
    light = np.maximum(0, normal @ np.array([-.31, -.48, .82], np.float32))
    colors = colors * (.77 + .28*light[:,None])
    for first in range(0, len(positions), 512):
        sl = slice(first, first+512)
        q = positions[sl].astype(np.float64)
        q[:,:,:2] = q[:,:,:2]*SS - .5  # sample centres now have integer coordinates
        q = np.take_along_axis(q, np.argsort(q[:,:,1], axis=1)[:,:,None], axis=1)
        (x0,y0,z0), (x1,y1,z1), (x2,y2,z2) = q.transpose(1,2,0)
        det = (x1-x0)*(y2-y0) - (y1-y0)*(x2-x0)
        dx = safe_ratio((z1-z0)*(y2-y0) - (z2-z0)*(y1-y0), det)
        dy = safe_ratio((x1-x0)*(z2-z0) - (x2-x0)*(z1-z0), det)
        start = np.maximum(np.ceil(y0).astype(np.int32), row_min[sl])
        stop = np.minimum(np.floor(y2).astype(np.int32)+1, row_stop[sl])
        tri, y = intervals(start, np.where(np.abs(det) > 1.e-9, stop, start))
        if not len(y):
            continue
        # Intersect the scanline with the long edge and one of the short edges.
        # Flat tops use the upper segment; flat bottoms use the lower segment.
        bottom = (y >= y1[tri]) & (y2[tri] > y1[tri])
        long_x = x0[tri] + (y-y0[tri]) * safe_ratio(x2-x0, y2-y0)[tri]
        short_x = np.where(bottom,
                           x1[tri] + (y-y1[tri])*safe_ratio(x2-x1, y2-y1)[tri],
                           x0[tri] + (y-y0[tri])*safe_ratio(x1-x0, y1-y0)[tri])
        a = np.maximum(0, np.ceil(np.minimum(long_x, short_x)).astype(np.int32))
        b = np.minimum(res, np.floor(np.maximum(long_x, short_x)).astype(np.int32)+1)
        span, x = intervals(a, b)
        tri, y = tri[span], y[span]
        z = (z0[tri] + dx[tri]*(x-x0[tri]) + dy[tri]*(y-y0[tri])).astype(np.float32)
        dest = y*res + x
        np.maximum.at(depth, dest, z)
        visible = (depth[dest] == z)
        # Increasing batch IDs: higher ID also resolves exact coplanar ties.
        np.maximum.at(face, dest[visible], first+tri[visible])

    ids = face.reshape(SIZE, SS, SIZE, SS)
    # ID -1 indexes an appended black/zero-mass entry. Integrate *covered*
    # linear samples, divide by their mass, and keep fractional alpha separately.
    colors = np.vstack([colors, np.zeros((1,3), np.float32)])
    count = (ids >= 0).sum(axis=(1,3), dtype=np.int32)
    total = np.zeros((SIZE, SIZE, 3), np.float32)
    for j in range(SS):
        for i in range(SS):
            total += colors[ids[:,j,:,i]]
    return total / np.maximum(count, 1).astype(np.float32)[:,:,None], count.astype(np.float32)/(SS*SS)


def edge_colors(rgb, alpha):
    """Spread straight foreground colour, NOT opacity. Wrap hem donors across U."""
    field = np.dstack([rgb*alpha[...,None], alpha])
    for _ in range(8):
        pad = np.pad(field, ((1,1),(1,1),(0,0)))
        pad[HEM_START+1:-1,0] = field[HEM_START:,-1]
        pad[HEM_START+1:-1,-1] = field[HEM_START:,0]
        near = pad[1:-1,:-2] + pad[1:-1,2:] + pad[:-2,1:-1] + pad[2:,1:-1]
        near += .707*(pad[:-2,:-2] + pad[:-2,2:] + pad[2:,:-2] + pad[2:,2:])
        grow = (field[:,:,3] == 0) & (near[:,:,3] > 0)
        # Unit mass after growth, preserving the original fractional seed weights.
        field[grow] = near[grow] / near[grow,3,None]
    mass = field[:,:,3]
    straight = field[:,:,:3] / np.maximum(mass, 1.e-12)[:,:,None]
    return common.dilate_color(straight, mass)  # push-pull for distant empty texels


def fraction(mask, v0, v1):
    h = mask.shape[0]
    return mask[int(np.ceil(h*v0-.5)):int(np.ceil(h*v1-.5))].mean()


def require(label, value, lo, hi):
    if not lo <= value <= hi:
        raise ValueError(f'{label}: got {value:.3f}, expected {lo:.3f}..{hi:.3f}')


def check_cutout(layer):
    # Use the packer's real coverage-preserving mip chain, not resized PNGs.
    mips = layer.mips()
    for level in (0, 2, 3):
        mask = mips[level][1] > .5
        branch = fraction(mask, .01, .69)
        crown = fraction(mask, .745, .847)
        fringe = fraction(mask, .901, .970)
        print(f'mip {level}, alpha > .5: bough {branch:.1%}, crown {crown:.1%}, fringe {fringe:.1%}')
        require('bough cover / sky', branch, .12, .70)
        require('connected crown cover', crown, .34, 1)
        require('scalloped fringe cover / sky', fringe, .035, .79)
        require('crown fuller than hanging edge', crown-fringe, .12, 1)
    mask = layer.alpha > .5
    require('empty region gutter', mask[354:HEM_START].mean(), 0, 0)
    require('attached along the bough', mask[155:203,:465].any(axis=0).mean(), .995, 1)
    rgb = layer.albedo[176:182,:18]
    require('brown exposed heel', (mask[176:182,:18] & (rgb[:,:,0] > rgb[:,:,1]*1.12)).mean(), .75, 1)
    # Windows and masses inside the branch, not just transparent outer margins.
    blocks = mask[80:280,80:448].reshape(25,8,46,8).mean((1,3))
    require('open bough windows (8x8)', (blocks < .10).mean(), .05, .85)
    require('bough masses (8x8)', (blocks > .68).mean(), .08, .90)
    tufts = mask[463:496].reshape(33,32,16).mean((0,2))
    require('deep notches vs. pendant tips', np.percentile(tufts,90)-np.percentile(tufts,10), .22, 1)
    coarse = mips[3][1][:44] > .5
    pad = np.pad(coarse, 1)
    neighbors = pad[1:-1,:-2] | pad[1:-1,2:] | pad[:-2,1:-1] | pad[2:,1:-1]
    require('mip 3 connected bough texels', neighbors[coarse].mean(), .93, 1)


def main():
    if len(sys.argv) != 2:
        raise SystemExit('usage: pack.py <outdir>')
    out = Path(sys.argv[1]).resolve()
    if common.LAYER_SIZE != SIZE:
        raise ValueError('expected a 512x512 engine texture array')
    cache = out / CACHE
    rgb, alpha = project(*read_scene(cache))
    rgb = common.linear_to_srgb(edge_colors(rgb, alpha))
    layer = common.Layer('pine_sprig', rgb, alpha, cutout=True)
    check_cutout(layer)
    rgba = np.uint8(np.dstack([layer.albedo, layer.alpha])*255 + .5)
    Image.fromarray(rgba).save(out / 'pine_sprig.png')
    common.write_texture_pak(out / 'pine_sprig.pak', [layer])
    cache.unlink()  # leave just the editable source, true RGBA atlas and ASHT pack


if __name__ == '__main__':
    main()

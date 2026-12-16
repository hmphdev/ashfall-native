"""One orthographic frame is shared by the bake, the atlas rect and the actual quad."""
from dataclasses import dataclass
import math

import numpy as np

from sources import common, MATERIAL, SIZE, Tree

# +Z camera with +X to the right; +X camera with -Z to the right. Both are Y-up.
RIGHT = np.array([[1., 0., 0.], [0., 0., -1.]])
FRONT = np.array([[0., 0., 1.], [1., 0., 0.]])
ALIGN = 16   # disjoint integer slot rectangles through mip 4
GUTTER = 8   # transparent texels beyond each sampled rectangle, on EVERY side


@dataclass
class Frame:
    tree: Tree
    view: int
    left: float
    right: float
    bottom: float
    top: float
    x: int       # slot, including gutter; ASHT row 0 is V=0
    y: int
    sw: int
    sh: int
    w: int       # image inside slot
    h: int

    @property
    def rect(self):
        x = self.x + (self.sw - self.w) // 2
        y = self.y + (self.sh - self.h) // 2
        return x, y, x + self.w, y + self.h

    def slot(self, level):
        d = 1 << level
        return (slice(self.y // d, (self.y + self.sh) // d),
                slice(self.x // d, (self.x + self.sw) // d))

    def screen(self, xyz):
        return np.stack([(xyz @ RIGHT[self.view] - self.left) * self.w / (self.right - self.left),
                         (self.top - xyz[..., 1]) * self.h / (self.top - self.bottom)], axis=-1)


def layout(trees):
    # Widest-first balanced shelves. Maximise common pixel height without stretching a
    # tree relative to its projection. Round only the image width, never the mesh AABB.
    specs = []
    for tree in trees:
        lo, hi = tree.lo, tree.hi
        for view, (left, right) in enumerate(((lo[0], hi[0]), (-hi[2], -lo[2]))):
            specs.append((tree, view, left, right, lo[1], hi[1]))
    for sh in range(SIZE, 63, -ALIGN):
        h = sh - 2 * GUTTER
        frames = []
        for tree, view, left, right, bot, top in specs:
            w = max(1, round(h * float(right-left) / float(top-bot)))
            sw = math.ceil((w + 2 * GUTTER) / ALIGN) * ALIGN
            frames.append(Frame(tree, view, left, right, bot, top, 0, 0, sw, sh, w, h))
        ends = [0] * (SIZE // sh)
        for f in sorted(frames, key=lambda f: -f.sw):
            row = ends.index(min(ends))
            f.x, f.y = ends[row], row * sh
            ends[row] += f.sw
        if max(ends) <= SIZE:
            return frames
    raise ValueError(f'cannot fit {len(specs)} guttered views in the 512px atlas')


def make_mesh(frames):
    f0, f1 = frames
    if f0.view != 0 or f1.view != 1 or f0.tree is not f1.tree:
        raise ValueError('expected two views of the same tree in 0/90 order')
    tree = f0.tree
    mesh = common.Mesh(tree.name)
    for f in frames:
        # Intersect the planes on the original local Y axis, not the AABB centre.
        # Positions include the below-ground bark. The root may be off-centre in UV.
        horiz = np.array([f.left, f.right, f.right, f.left])
        pos = horiz[:, None] * RIGHT[f.view]
        pos[:, 1] = [f.bottom, f.bottom, f.top, f.top]
        x0, y0, x1, y1 = f.rect
        uv = np.array([[x0, y1], [x1, y1], [x1, y0], [x0, y0]]) / SIZE
        # Radial crown normals with a gentle upward bias. The centre of either
        # card lights up, rather than flipping to a dark face as the viewer moves.
        radial = horiz / max(abs(f.left), abs(f.right))
        norm = radial[:, None] * RIGHT[f.view]
        norm[:, 1] = [.52, .52, .98, .98]
        mesh.add(pos, norm, uv, [0, 1, 2, 0, 2, 3], MATERIAL,
                 rough=1., wind=2/255, outline=0.)
    return mesh


def check_mesh(v, idx, frames):
    tree = frames[0].tree
    # Exact source union, not the (different) near combined oak/pine mesh's bounds.
    if (len(v) != 8 or not np.array_equal(idx, [0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7])
            or not np.array_equal(v['p'].min(0), tree.lo)
            or not np.array_equal(v['p'].max(0), tree.hi)):
        raise ValueError(f'{tree.name}: invalid crossing geometry or bounds')
    if (v['n'][:, 3].any() or not (v['wind'] == 2).all() or v['layer'].any()
            or not (v['c'][:, :3] == 255).all() or v['c'][:, 3].any() or v['emis'].any()):
        raise ValueError(f'{tree.name}: not a neutral polygon foliage mesh')
    for i, f in enumerate(frames):
        p = v['p'][i*4:i*4+4]
        uv = v['uv'][i*4:i*4+4]
        # Check the mapping after writing float32 UV and positions. This catches a
        # recentered tree, swapped views, a Y-flip or a mirrored side projection.
        if (np.any(p @ FRONT[i] != 0.) or not np.allclose(
                uv * SIZE, f.screen(p) + f.rect[:2], atol=.001, rtol=0)):
            raise ValueError(f'{tree.name}/{i*90}: baked frame and mesh UV disagree')

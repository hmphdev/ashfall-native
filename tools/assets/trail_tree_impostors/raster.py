"""Supersampled orthographic cutout rasterizer. No environment, lights, camera or GL state."""
import json
import math
import os
from pathlib import Path

import numpy as np

from cards import FRONT

SS = 4


def private_ci():
    # Match the repository.private gate used by the study workflows. Fail closed
    # (including on missing event data); there is deliberately no local override.
    if os.environ.get('GITHUB_ACTIONS') == 'true' and os.environ.get('GITHUB_EVENT_PATH'):
        event = json.loads(Path(os.environ['GITHUB_EVENT_PATH']).read_text())
        repo = event.get('repository', {})
        name = os.environ.get('GITHUB_REPOSITORY')
        if name and repo.get('private') is True and repo.get('full_name') == name:
            return
    raise SystemExit('Tree projection is restricted to private GitHub Actions (repository.private must be true).')


def sample(tex, uv):
    """GL_REPEAT, texel-centred bilinear sampling. RGB already linear, A linear coverage."""
    n = tex.shape[0]
    st = uv * n - .5
    base = np.floor(st).astype(np.int32)
    fu, fv = (st - base).astype(np.float32).T[:, :, None]
    u, v = base.T % n
    r, b = (u + 1) % n, (v + 1) % n
    return ((1 - fv) * ((1 - fu) * tex[v, u] + fu * tex[v, r]) +
            fv * ((1 - fu) * tex[b, u] + fu * tex[b, r]))


def project(f, materials):
    private_ci()
    h, w = f.h * SS, f.w * SS
    depth = np.full((h, w), -np.inf, np.float32)
    surface = np.zeros((h, w), np.uint8)  # 0 sky, 1 bark, 2 leaves (for sanity checks)
    color = np.zeros((h, w, 3), np.float32)
    for label, part in enumerate((f.tree.bark, f.tree.crown), 1):
        xy = f.screen(part.pos) * SS - .5  # sample centres have integer coordinates
        z = (part.pos @ FRONT[f.view]).astype(np.float32)  # larger = nearer
        tex = materials[part.material]
        for face, tri in enumerate(xy):
            ax, ay = tri[0]
            (bx, by), (cx, cy) = tri[1:] - tri[0]
            det = bx * cy - by * cx
            # Image Y points down. Cull backfaces of opaque bark only. Skirts and
            # sprays are actual two-sided input polygons, not reconstructed crowns.
            if abs(det) < 1.e-8 or (label == 1 and det > 0):
                continue
            x0, y0 = np.ceil(tri.min(0)).astype(int)
            x1, y1 = np.floor(tri.max(0)).astype(int)
            x0, y0, x1, y1 = max(0, x0), max(0, y0), min(w-1, x1), min(h-1, y1)
            if x0 > x1 or y0 > y1:
                continue
            x = np.arange(x0, x1+1) - ax
            y = (np.arange(y0, y1+1) - ay)[:, None]
            u = (cy*x - cx*y) / det
            v = (bx*y - by*x) / det
            iy, ix = np.nonzero((u >= 0) & (v >= 0) & (u+v <= 1))
            if not len(ix):
                continue
            u, v = u[iy, ix], v[iy, ix]
            weights = np.column_stack([1-u-v, u, v]).astype(np.float32)
            zz = (weights * z[face]).sum(1)
            iy += y0
            ix += x0
            front = zz > depth[iy, ix]
            if not front.any():
                continue
            iy, ix, weights, zz = iy[front], ix[front], weights[front], zz[front]
            rgba = sample(tex, weights @ part.uv[face])
            keep = rgba[:, 3] >= .5  # do NOT write Z for holes; allow wood/leaves behind them
            iy, ix = iy[keep], ix[keep]
            depth[iy, ix] = zz[keep]
            surface[iy, ix] = label
            color[iy, ix] = rgba[keep, :3] * (weights[keep] @ part.tint[face])

    visible = surface != 0
    if not (np.any(surface == 1) and np.any(surface == 2)):
        raise ValueError(f'{f.tree.name}/{f.view*90}: missing bark or foliage in projection')
    # Assert actual wood at the projected source root, not just an arbitrary
    # surviving bark pixel in the crown. Allow one pixel around the base ring.
    bp = f.tree.bark.pos.reshape(-1, 3)
    foot = bp[bp[:, 1] <= f.bottom + .01]
    fx = f.screen(foot)[:, 0] * SS
    root = surface[-2*SS:, max(0, math.floor(fx.min())-SS):math.ceil(fx.max())+SS]
    if not np.any(root == 1):
        raise ValueError(f'{f.tree.name}/{f.view*90}: no projected trunk foot')
    alpha = visible.reshape(f.h, SS, f.w, SS).mean((1, 3), dtype=np.float32)
    rgb = color.reshape(f.h, SS, f.w, SS, 3).mean((1, 3)) / np.maximum(alpha[..., None], 1.e-8)
    mask = alpha >= .5
    iy, ix = np.nonzero(mask)
    if (not .04 < mask.mean() < .89 or np.ptp(iy) < .82*f.h or np.ptp(ix) < .70*f.w
            or not np.any((alpha > 0) & (alpha < 1))):
        raise ValueError(f'{f.tree.name}/{f.view*90}: empty, clipped, solid or mis-scaled cutout')
    print(f'{f.tree.name}/{f.view*90}: atlas {f.rect}, {f.w}x{f.h}px, '
          f'cutoff cover {mask.mean():.1%}, visible bark {(surface == 1).mean():.1%}')
    return rgb, alpha

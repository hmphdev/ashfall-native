"""Two real orthographic silhouettes per crown, in one CUTOUT array layer.

Only the private-CI bake calls the pixel pipeline. The coordinate used to project
an axis is also the coordinate used to construct that card: no fit-to-plant
rescale, recenter, V flip on upload, shared view, or camera-facing dab flag.
"""
from dataclasses import dataclass
import json
import os
from pathlib import Path

import numpy as np

import common
import merge_pak


MATERIAL = 'study_cover_imp'
SOURCE_LAYER = 'forest_frond'
TILE = 128
GUTTER = 8
INNER = TILE-2*GUTTER
SUPER = 4
SIZE = common.LAYER_SIZE
assert SIZE == 4*TILE


def private_ci():
    event = os.environ.get('GITHUB_EVENT_PATH')
    if (os.environ.get('GITHUB_ACTIONS') != 'true' or not event or
            json.loads(Path(event).read_text()).get('repository', {}).get('private') is not True):
        raise SystemExit('The cover texture bake requires private GitHub Actions (repository.private).')


def fern_sources(assets):
    packed = merge_pak.read_mesh_pak(assets/'forest_ferns.pak')
    crowns = []
    for k in range(3):
        name = f'fern_forest_{k}'
        m, = (r for r in packed['meshes'] if r['name'] == name)
        if not np.all(m['verts']['layer'] == packed['names'].index(SOURCE_LAYER)):
            raise ValueError(f'{name}: unexpected material; cannot project this fern')
        crowns.append((m['verts'], m['idx']))
    return crowns


def decode_albedo(payload, size):
    # Decoder returns BGRA in ETC block-stream row order; engine V=0 is row 0.
    import texture2ddecoder
    raw = texture2ddecoder.decode_etc2a8(payload, size, size)
    return np.frombuffer(raw, np.uint8).reshape(size, size, 4)[..., [2, 1, 0, 3]]


def fern_texture(assets):
    path = assets/'forest_frond.pak'
    header = merge_pak.read_texture_header(path)
    entry, = (e for e in header['entries'] if e['name'] == SOURCE_LAYER)
    size = header['size']
    if not (entry['flags'] & common.Layer.CUTOUT) or size != SIZE:
        raise ValueError(f'{path}: expected cutout, {SIZE}px')
    with path.open('rb') as f:
        f.seek(entry['ao'])
        rgba = decode_albedo(f.read(size*size), size).astype(np.float32)/255.
    rgba[..., :3] = common.srgb_to_linear(rgba[..., :3])
    return rgba


@dataclass(frozen=True)
class View:
    axis: int        # card horizontal is +X or +Z; other dimension is constant 0
    tile_x: int
    tile_y: int
    left: float
    right: float
    bottom: float
    top: float

    def add_quad(self, mesh, flex):
        # 4 distinct verts so normals, UVs and winding don't span the two cuts.
        p = np.zeros((4, 3), np.float32)
        p[:, self.axis] = (self.left, self.right, self.right, self.left)
        p[:, 1] = (self.bottom, self.bottom, self.top, self.top)
        corner = np.array([(0,1), (1,1), (1,0), (0,0)])
        uv = ((self.tile_x*TILE+GUTTER, self.tile_y*TILE+GUTTER) + INNER*corner)/SIZE
        n = np.tile((0., 1., 0.), (4,1))
        n[:, self.axis] = (-.22, .22, .22, -.22)
        mesh.add(p, n, uv, (0,1,2, 0,2,3), MATERIAL, wind=(0,0,flex,flex))


def views(p, specimen):
    """12 tiles in a 4x4 grid. Each pair has its own source bounds and UV rect."""
    lo, hi = p.min(axis=0), p.max(axis=0)
    for j, axis in enumerate((0, 2)):
        slot = 2*specimen+j
        yield View(axis, slot%4, slot//4, lo[axis], hi[axis], lo[1], hi[1])


def sample(image, uv):
    """Source frond material: normalized GL UVs, linear filtering, repeat wrap."""
    xy = uv*np.array(image.shape[1::-1])-.5
    ij = np.floor(xy).astype(int)
    fx, fy = (xy-ij).T[:, :, None]
    x, y = ij.T
    h, w = image.shape[:2]
    top = image[y%h, x%w]*(1-fx) + image[y%h, (x+1)%w]*fx
    bot = image[(y+1)%h, x%w]*(1-fx) + image[(y+1)%h, (x+1)%w]*fx
    return top*(1-fy)+bot*fy


def project(view, verts, idx, texture):
    """Depth-test the double-sided source triangles, including frond alpha.

    texels store unlit albedo, not a screenshot with baked sunlight/shadows;
    the runtime shades the cards. Resolve *covered linear light* separately
    from coverage, so a subpixel awn has the pigment of straw, not black.
    """
    size = INNER*SUPER
    p = verts['p'].astype(float)
    x = (p[:, view.axis]-view.left)*size/(view.right-view.left)
    y = (view.top-p[:, 1])*size/(view.top-view.bottom)
    # +Z observer looks along -Z with +X right; -X observer has +Z right.
    depth = p[:, 2] if view.axis == 0 else -p[:, 0]
    zbuf = np.full((size, size), -np.inf)
    light = np.zeros((size, size, 3), np.float32)
    # FIXED_BLADE and generic VS both decode vertex pigment before interpolation.
    pigment = (verts['c'][:, :3].astype(np.float32)/255.)**2
    uv = verts['uv']
    for tri in idx.reshape(-1, 3):
        a,b,c = tri
        x0, x1 = max(0, int(np.floor(x[tri].min()))), min(size, int(np.ceil(x[tri].max())))
        y0, y1 = max(0, int(np.floor(y[tri].min()))), min(size, int(np.ceil(y[tri].max())))
        bx, by, cx, cy = x[b]-x[a], y[b]-y[a], x[c]-x[a], y[c]-y[a]
        det = bx*cy-by*cx
        if abs(det) < 1.e-10 or x0 >= x1 or y0 >= y1:
            continue
        gy, gx = np.ogrid[y0:y1, x0:x1]
        sx, sy = gx+.5-x[a], gy+.5-y[a]
        wb, wc = (sx*cy-sy*cx)/det, (bx*sy-by*sx)/det
        wa = 1.-wb-wc
        z = wa*depth[a]+wb*depth[b]+wc*depth[c]
        iy, ix = np.nonzero((wa >= 0) & (wb >= 0) & (wc >= 0) & (z > zbuf[y0:y1, x0:x1]))
        if not len(ix):
            continue
        weights = np.column_stack((wa[iy,ix], wb[iy,ix], wc[iy,ix]))
        rgb = weights @ pigment[tri]
        if texture is not None:
            tex = sample(texture, weights @ uv[tri])
            keep = tex[:, 3] >= .5  # rejected leaf gaps must NOT update the depth buffer
            iy, ix, rgb = iy[keep], ix[keep], rgb[keep]*tex[keep, :3]
        zbuf[iy+y0, ix+x0] = z[iy, ix]
        light[iy+y0, ix+x0] = rgb
    hit = np.isfinite(zbuf)
    if not hit.any():
        raise ValueError(f'empty projection: {view}')
    # Give every silhouette an inset of two ETC blocks, OUTSIDE the sampled UV
    # rect. Gutters do not enlarge the card or shrink the original metre scale.
    alpha = hit.reshape(INNER, SUPER, INNER, SUPER).mean(axis=(1,3)).astype(np.float32)
    premul = light.reshape(INNER, SUPER, INNER, SUPER, 3).mean(axis=(1,3))
    tile = np.zeros((TILE, TILE, 4), np.float32)
    inside = tile[GUTTER:-GUTTER, GUTTER:-GUTTER]
    inside[..., :3], inside[..., 3] = premul, alpha
    return tile


def coverage_alpha(raw, fraction):
    """Choose the cutoff between the two central ranks for the requested area.
    Mip from raw coverage, never recursively from the coverage-adjusted alpha.
    """
    count = round(fraction*raw.size)
    if not count or not raw.any():
        return np.zeros_like(raw)
    values = np.sort(raw.ravel())[::-1]
    above = values[count-1]
    below = values[count] if count < raw.size else 0.
    cutoff = max(.06, float(above+below)*.5)
    return np.clip(raw*(.5/cutoff), 0., 1.)


class CoverAtlas(common.Layer):
    """Provides the normal engine pack writer with tile-isolated alpha-test mips."""
    def __init__(self, tiles):
        self.tiles = tiles
        self.name, self.cutout, self.normal = MATERIAL, True, None

    def compress(self):
        # etcpak builds differ on the input R/B order. Test the installed
        # encoder against an independent decoder before feeding it our pigments.
        swatch = np.full((4, 4, 4), (209, 77, 31, 255), dtype=np.uint8)
        test = decode_albedo(common.etc2_rgba(swatch), 4)[0, 0]
        order = [2, 1, 0, 3] if test[2] > test[0] else [0, 1, 2, 3]
        alb, nrm = [], []
        for rgb, a, _ in self.mips():
            rgba = (np.dstack((rgb, a))*255+.5).astype(np.uint8)
            alb.append(common.etc2_rgba(rgba[..., order]))
            nrm.append(common.eac_rg(np.full(a.shape+(2,), 128, dtype=np.uint8)))
        return alb, nrm

    def mips(self):
        from scipy.ndimage import distance_transform_edt
        tiles = self.tiles
        target = {ij: (tile[..., 3] >= .5).mean() for ij,tile in tiles.items()}
        assert all(0. < cov < 1. for cov in target.values()), 'blank or fully opaque impostor'
        dim = TILE
        while True:
            size = 4*dim
            atlas = np.zeros((size, size, 4), np.float32)
            for (x,y), tile in tiles.items():
                a = tile[..., 3]
                # Downsample premultiplied color with unadjusted alpha, unweight
                # once here. Nearest covered color fills even fully clear gutters.
                rgb = tile[..., :3] / np.maximum(a[..., None], 1.e-12)
                if np.any(a == 0):
                    iy, ix = distance_transform_edt(a == 0, return_distances=False, return_indices=True)
                    rgb = rgb[iy, ix]
                out = atlas[y*dim:(y+1)*dim, x*dim:(x+1)*dim]
                out[..., :3] = rgb
                out[..., 3] = a if dim == TILE else coverage_alpha(a, target[x,y])
            # Nearest covered row colour for the unused bottom row (alpha stays 0).
            atlas[3*dim:, :, :3] = atlas[3*dim-1:3*dim, :, :3]
            yield common.linear_to_srgb(atlas[..., :3]), atlas[..., 3], None
            if dim == 1:
                break
            dim //= 2
            tiles = {k: common.box_down(v) for k,v in tiles.items()}
        # Tile identity no longer exists below 4px. Don't let an unrelated
        # crown paint a solid square in the subpixel mip tail.
        while size > 1:
            atlas = common.box_down(atlas)
            atlas[..., 3] = 0
            yield common.linear_to_srgb(atlas[..., :3]), atlas[..., 3], None
            size //= 2


def card_meshes(sources):
    meshes = []
    for i, (v, _) in enumerate(sources):
        fern = i >= 3
        mesh = common.Mesh(f'study_{"fern" if fern else "tuft"}_imp_{i%3}')
        # Generic cutout wind hashes individual corners, unlike FIXED_BLADE;
        # keep this bend small relative to width and pin the whole bottom edge.
        flex = .20 if fern else .09
        for view in views(v['p'], i):
            view.add_quad(mesh, flex)
        meshes.append(mesh)
    return meshes


def bake_atlas(sources, assets):
    private_ci()
    texture = fern_texture(assets)
    tiles = {}
    for i, (v, idx) in enumerate(sources):
        for view in views(v['p'], i):
            tiles[view.tile_x, view.tile_y] = project(view, v, idx, texture if i >= 3 else None)
    return CoverAtlas(tiles)

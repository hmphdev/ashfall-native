"""Texture layer recipes: Poly Haven surfaces and model textures, composited foliage cards,
built-in utility layers and the HDR sky."""
import math
import struct

import numpy as np
from PIL import Image

from common import (LAYER_SIZE, Layer, dilate_color, etc2_rgb, fetch, linear_to_srgb, load_gray, load_rgb,
                    normal_from_map, ph_has, ph_map, resize, srgb_to_linear)

S = LAYER_SIZE


def _key(asset, prefix, kind):
    """Finds the files-API key for a map kind ('diff', 'arm', 'nor_gl', 'alpha', 'rough', 'ao')."""
    names = {"diff": ["diff", "Diffuse"], "arm": ["arm"], "nor_gl": ["nor_gl"], "alpha": ["alpha", "Alpha"],
             "rough": ["rough", "Rough"], "ao": ["ao", "AO"]}[kind]
    for n in names:
        k = prefix + n if prefix else n
        if ph_has(asset, k):
            return k
    return None


def kuwahara(img, radius=3):
    """Painterly filter: each texel takes the mean of whichever of its four neighbouring quadrants is
    flattest. Photo noise turns into brush-like patches while edges stay sharp. Tiles seamlessly."""
    r = radius
    H, W = img.shape[:2]
    pad = np.pad(img, ((r, r), (r, r), (0, 0)), mode="wrap")
    lum = pad @ np.array([0.299, 0.587, 0.114], np.float32)

    def box(a):
        c = np.cumsum(np.cumsum(np.pad(a, ((1, 0), (1, 0)) + ((0, 0),) * (a.ndim - 2)), 0), 1)
        k = r + 1
        return (c[k:, k:] - c[:-k, k:] - c[k:, :-k] + c[:-k, :-k]) / (k * k)
    mean_c, mean_l, mean_l2 = box(pad), box(lum), box(lum * lum)
    var = mean_l2 - mean_l ** 2
    best, out = None, None
    for oy, ox in ((0, 0), (0, r), (r, 0), (r, r)):
        v = var[oy:oy + H, ox:ox + W]
        m = mean_c[oy:oy + H, ox:ox + W]
        if best is None:
            best, out = v, m.copy()
        else:
            sel = v < best
            best = np.where(sel, v, best)
            out[sel] = m[sel]
    return out


def pbr_layer(name, asset, prefix="", tint=(1, 1, 1), ao_strength=0.7, rough_scale=1.0, cutout=False,
              saturation=1.0, brightness=1.0, paint=True, contrast=1.0):
    """A layer straight from a Poly Haven texture set (tileable surface or model atlas)."""
    alb = load_rgb(ph_map(asset, _key(asset, prefix, "diff")), S)
    ak = _key(asset, prefix, "arm")
    if ak:
        arm = load_rgb(ph_map(asset, ak), S)
        ao, rough = arm[..., 0], arm[..., 1]
    else:
        rk, ok = _key(asset, prefix, "rough"), _key(asset, prefix, "ao")
        rough = load_gray(ph_map(asset, rk), S) if rk else np.full((S, S), 0.9, np.float32)
        ao = load_gray(ph_map(asset, ok), S) if ok else np.ones((S, S), np.float32)
    lin = srgb_to_linear(alb) * (1 - ao_strength + ao_strength * ao)[..., None]
    lum = (lin * [0.2126, 0.7152, 0.0722]).sum(-1, keepdims=True)
    lin = (lum + (lin - lum) * saturation) * np.asarray(tint, np.float32) * brightness
    alb = linear_to_srgb(lin)
    nrm = normal_from_map(ph_map(asset, _key(asset, prefix, "nor_gl")), S)
    if paint:
        # anime-world look: painted patches instead of photo grain, a touch more colour, softer bumps
        alb = kuwahara(alb, 3)
        l = (alb * [0.299, 0.587, 0.114]).sum(-1, keepdims=True)
        alb = np.clip(l + (alb - l) * 1.18, 0, 1)
        if contrast != 1.0:
            m = alb.reshape(-1, 3).mean(0)
            alb = np.clip(m + (alb - m) * contrast, 0, 1)
        nrm = nrm * 0.55
    if cutout:
        alpha = load_gray(ph_map(asset, _key(asset, prefix, "alpha")), S)
        alb = dilate_color(alb, alpha)
        return Layer(name, alb, alpha, nrm, cutout=True)
    return Layer(name, alb, np.clip(rough * rough_scale, 0, 1), nrm)


# ---------------------------------------------------------------- composited foliage cards

def _load_atlas(asset, prefix, res="2k"):
    d = load_rgb(ph_map(asset, _key(asset, prefix, "diff"), res))
    a = load_gray(ph_map(asset, _key(asset, prefix, "alpha"), res))
    n = normal_from_map(ph_map(asset, _key(asset, prefix, "nor_gl"), res), None)
    return d, a, n


def _crop(src, box, keep=None, min_frac=0.02):
    """Crops (rgb, a, n). keep='largest' keeps only the biggest opaque island; otherwise islands
    smaller than min_frac of the opaque area are dropped (UV-atlas debris from other parts)."""
    from scipy import ndimage
    d, a, n = src
    x0, y0, x1, y1 = box
    d, a, n = d[y0:y1, x0:x1], a[y0:y1, x0:x1].copy(), n[y0:y1, x0:x1]
    lab, count = ndimage.label(a > 0.1, structure=np.ones((3, 3)))
    if count:
        sizes = ndimage.sum(np.ones_like(a), lab, range(1, count + 1))
        good = (sizes == sizes.max()) if keep == "largest" else (sizes >= sizes.sum() * min_frac)
        mask = np.concatenate([[False], good])[lab]
        mask = ndimage.binary_dilation(mask, iterations=2)
        a *= mask
    return d, a, n


def _blit(canvas, item, x, y, w, h):
    """Alpha-over blit of (rgb, a, n) resized to w x h at x, y (top-left) onto canvas."""
    cd, ca, cn = canvas
    d, a, n = item
    w, h = max(1, int(round(w))), max(1, int(round(h)))
    d, a, n = resize(d, w, h), resize(a, w, h), resize(n * 0.5 + 0.5, w, h) * 2 - 1
    H, W = ca.shape
    x0, y0 = int(round(x)), int(round(y))
    sx0, sy0 = max(0, -x0), max(0, -y0)
    ex, ey = min(w, W - x0), min(h, H - y0)
    if ex <= sx0 or ey <= sy0:
        return
    sl = (slice(y0 + sy0, y0 + ey), slice(x0 + sx0, x0 + ex))
    aa = a[sy0:ey, sx0:ex][..., None]
    cd[sl] = d[sy0:ey, sx0:ex] * aa + cd[sl] * (1 - aa)
    cn[sl] = n[sy0:ey, sx0:ex] * aa + cn[sl] * (1 - aa)
    ca[sl] = aa[..., 0] + ca[sl] * (1 - aa[..., 0])


def _rotated(item, deg, scale):
    """Rotates an (rgb, a, n) sprite by deg (counter-clockwise on screen) and scales it."""
    d, a, n = item
    h, w = a.shape
    nw, nh = max(2, int(w * scale)), max(2, int(h * scale))
    out = []
    for arr, fill in ((d, 0.0), (a[..., None], 0.0), (n * 0.5 + 0.5, 0.5)):
        chans = []
        for c in range(arr.shape[2]):
            im = Image.fromarray(arr[..., c].astype(np.float32), "F").resize((nw, nh), Image.BILINEAR)
            im = im.rotate(deg, resample=Image.BILINEAR, expand=True, fillcolor=fill)
            chans.append(np.asarray(im, np.float32))
        out.append(np.stack(chans, -1))
    rd, ra, rn = out[0], out[1][..., 0], out[2] * 2 - 1
    # tangent-space normals rotate with the image (image y points down: flip the angle)
    t = math.radians(-deg)
    x, y = rn[..., 0], rn[..., 1]
    rn = np.stack([x * math.cos(t) - y * math.sin(t), x * math.sin(t) + y * math.cos(t)], -1)
    return rd, np.clip(ra, 0, 1), rn


def _canvas(px):
    return [np.zeros((px, px, 3), np.float32), np.zeros((px, px), np.float32), np.zeros((px, px, 2), np.float32)]


def _finish_card(name, canvas, tint=(1, 1, 1)):
    d, a, n = canvas
    big = d.shape[0]
    if big != S:
        d, a, n = resize(d, S, S), resize(a, S, S), resize(n * 0.5 + 0.5, S, S) * 2 - 1
    d = linear_to_srgb(srgb_to_linear(d) * np.asarray(tint, np.float32))
    return Layer(name, dilate_color(d, a), a, n, cutout=True)


def grass_cards():
    """Grass clump cards cut from grass_medium_01. Returns (layer, [card rects]) where each rect is
    (u0, v0, u1, v1, aspect) with v0 at the top of the card (blade tips) and v1 at the base."""
    src = _load_atlas("grass_medium_01", "")
    boxes = [(400, 1530, 1000, 1800), (1200, 1540, 1690, 1790), (40, 1770, 410, 2048),
             (500, 1790, 1030, 2048), (1170, 1750, 1610, 2048)]
    px = 1024
    canvas = _canvas(px)
    rects = []
    rows = [[0, 1], [2, 3], [4]]
    rh = px // 3
    for r, row in enumerate(rows):
        x = 0
        widths = []
        for b in row:
            x0, y0, x1, y1 = boxes[b]
            widths.append((x1 - x0) / (y1 - y0) * (rh - 8))
        scale = min(1.0, (px - 8 * len(row)) / sum(widths))
        for b, w in zip(row, widths):
            x0, y0, x1, y1 = boxes[b]
            ww, hh = w * scale, (rh - 8) * scale
            yy = r * rh + (rh - 4 - hh)
            _blit(canvas, _crop(src, boxes[b], min_frac=0.03), x + 4, yy, ww, hh)
            rects.append((x / px, yy / px, (x + ww + 8) / px, (yy + hh) / px, (x1 - x0) / (y1 - y0)))
            x += ww + 8
    return _finish_card("grass_cards", canvas, tint=(0.92, 0.95, 0.85)), rects


def pine_branch():
    """A dense conifer branch card: real pine sprigs stamped along a twig (base at u=0, tip at u=1,
    v=0.5 on the twig)."""
    src = _load_atlas("pine_sapling_medium", "twig_")
    sprig = _crop(src, (70, 90, 450, 905), keep="largest")  # vertical sprig, base at the bottom
    px = 1024
    canvas = _canvas(px)
    rng = np.random.default_rng(7)
    # twig
    d, a, n = canvas
    for x in range(20, px - 40):
        t = x / px
        thick = 9 * (1 - t) + 2
        y0 = px / 2 + math.sin(t * 3) * 6
        ys = slice(int(y0 - thick), int(y0 + thick) + 1)
        d[ys, x] = [0.23, 0.17, 0.12]
        a[ys, x] = 1
        yy = np.arange(ys.start, ys.stop) - y0
        n[ys, x, 1] = np.clip(yy / max(thick, 1), -1, 1) * 0.8
    # sprigs along both sides, longer near the base; the sprig's natural "up" points outward
    for i in range(56):
        t = 0.03 + 0.9 * (i / 55) ** 0.9
        side = 1 if i % 2 else -1
        ang = side * rng.uniform(42, 68)  # degrees from the twig direction
        scale = (1.0 - 0.55 * t) * rng.uniform(0.85, 1.1) * 0.5
        rot = _rotated(sprig, -90 + ang, scale)  # sprig points up; -90 turns it along +x
        h, w = rot[1].shape
        x = t * (px - 120)
        y = px / 2 + math.sin(t * 3) * 6
        # anchor the sprig base (bottom-centre before rotation) on the twig: a counter-clockwise
        # screen rotation by phi moves the offset (0, h/2) to (h/2 sin phi, h/2 cos phi)
        phi = math.radians(-90 + ang)
        half = sprig[1].shape[0] * scale / 2
        _blit(canvas, rot, x - w / 2 - half * math.sin(phi), y - h / 2 - half * math.cos(phi), w, h)
    tip = _rotated(sprig, -90, 0.55)
    _blit(canvas, tip, px - 120 - tip[1].shape[1] * 0.3, px / 2 - tip[1].shape[0] / 2, tip[1].shape[1], tip[1].shape[0])
    return _finish_card("pine_branch", canvas, tint=(0.82, 0.92, 0.8))


def leaf_cluster():
    """A broadleaf branchlet card built from individual tree_small_02 leaves (base at u=0)."""
    src = _load_atlas("tree_small_02", "leaves_")
    d0, a0, n0 = src
    leaves = []
    for (x0, y0, x1, y1) in [(130, 100, 420, 290), (70, 370, 380, 580), (120, 640, 440, 840), (530, 830, 820, 1030),
                             (500, 1100, 860, 1290), (1150, 330, 1390, 560)]:
        d, a, n = _crop(src, (x0, y0, x1, y1), keep="largest")
        h, w = a.shape
        yy, xx = np.mgrid[0:h, 0:w]
        ell = ((xx - w / 2) / (w * 0.48)) ** 2 + ((yy - h / 2) / (h * 0.42)) ** 2
        pale = (d.min(-1) > 0.55).astype(np.float32)  # petiole stubs baked bright in the atlas
        leaves.append((d, a * (ell < 1) * (1 - pale), n))
    px = 1024
    canvas = _canvas(px)
    rng = np.random.default_rng(11)
    d, a, n = canvas
    # stem
    for x in range(10, px - 160):
        t = x / px
        thick = 6 * (1 - t) + 2
        y0 = px * 0.55 - math.sin(t * 2.4) * 40
        ys = slice(int(y0 - thick), int(y0 + thick) + 1)
        d[ys, x] = [0.24, 0.2, 0.13]
        a[ys, x] = 1
    for i in range(70):
        t = rng.uniform(0.08, 0.95)
        x = t * (px - 160)
        y = px * 0.55 - math.sin(t * 2.4) * 40 + rng.normal(0, 70) * (0.4 + t)
        leaf = leaves[rng.integers(len(leaves))]
        ang = rng.uniform(-60, 60) + (25 if y < px * 0.5 else -25)
        rot = _rotated(leaf, ang, rng.uniform(0.42, 0.62) * (1.1 - 0.3 * t))
        h, w = rot[1].shape
        _blit(canvas, rot, x - w * 0.15, y - h / 2, w, h)
    return _finish_card("leaf_cluster", canvas, tint=(0.95, 1.0, 0.9))


def fern_fronds():
    src = _load_atlas("fern_02", "")
    boxes = [(170, 210, 490, 1960), (630, 30, 950, 1560), (1470, 210, 1730, 1850)]
    px = 1024
    canvas = _canvas(px)
    rects = []
    cw = px / 3
    for i, (x0, y0, x1, y1) in enumerate(boxes):
        _blit(canvas, _crop(src, (x0, y0, x1, y1), keep="largest"), i * cw + 2, 2, cw - 4, px - 4)
        rects.append((i / 3 + 2 / px, 2 / px, (i + 1) / 3 - 2 / px, 1 - 2 / px, (x1 - x0) / (y1 - y0)))
    return _finish_card("fern_fronds", canvas, tint=(0.9, 0.95, 0.85)), rects


# ---------------------------------------------------------------- built-in layers

def flat_layer():
    return Layer("flat", np.ones((S, S, 3), np.float32), np.ones((S, S), np.float32))


def soft_layer():
    yy, xx = np.mgrid[0:S, 0:S]
    d = np.hypot(xx + 0.5 - S / 2, yy + 0.5 - S / 2) / (S / 2)
    rng = np.random.default_rng(3)
    # billowy smoke puff: radial falloff broken up by a few octaves of noise
    noise = np.zeros((S, S), np.float32)
    for oct_, amp in ((8, 0.5), (16, 0.3), (32, 0.2)):
        g = rng.random((oct_, oct_)).astype(np.float32)
        noise += amp * resize(g, S, S)
    a = np.clip(1 - d, 0, 1) ** 1.6 * (0.55 + 0.6 * noise)
    a = np.clip(a * 1.25, 0, 1) * (d < 1)
    return Layer("soft", np.ones((S, S, 3), np.float32), a, cutout=True)


def hair_layer():
    """Hair strands texture: anisotropic streaks along V with clumped tone variation (cutout edges)."""
    rng = np.random.default_rng(5)
    base = rng.random((1, S)).astype(np.float32)
    streak = resize(base, S, 1)[0]
    fine = rng.random((S // 4, S)).astype(np.float32)
    fine = resize(fine, S, S)
    tone = 0.55 + 0.3 * streak[None, :] + 0.25 * (fine - 0.5)
    col = np.array([0.20, 0.13, 0.085], np.float32)
    rgb = np.clip(col * tone[..., None] * 1.25, 0, 1)
    # tips get ragged in the lower 15% (used for the fringe / bun edge)
    yy = np.mgrid[0:S, 0:S][0] / S
    alpha = np.where(yy > 0.85, (fine > (yy - 0.85) / 0.15 * 0.9).astype(np.float32), 1.0)
    n = np.zeros((S, S, 2), np.float32)
    n[..., 0] = (np.gradient(streak)[None, :] * 40).clip(-0.6, 0.6)
    return Layer("hair", rgb, alpha, n, cutout=True)


def fur_layer():
    """Animal fur (the catfolk tails): fine strands running along V, in clumps that read as separate locks
    when the mesh wraps it around a tube. Roughness is high (fur is matte); the normal bends the toon
    terminator along the strands so a flat vertex-coloured tube still catches light like fur, and the
    shingled tufts' silhouette does the rest (catfolk.py). Grey-ish mid value: vertex colour does the
    tinting, this only supplies the streak structure."""
    rng = np.random.default_rng(17)
    # strand direction: a few degrees of jitter, so the strands are not ruler-straight
    ang = resize((rng.random((S // 2, S)) - 0.5).astype(np.float32), S, S)
    yy, xx = np.mgrid[0:S, 0:S]
    vv = (yy + ang * S * 0.35 + rng.random((S, S)) * 2.0) / S
    # clumps: broad lobes with a hard-ish boundary, the fur's locks seen up close
    lobes = np.zeros((S, S), np.float32)
    for oct_, amp in ((3, 0.5), (7, 0.3), (14, 0.2)):
        g = resize(rng.random((oct_, oct_)).astype(np.float32), S, S)
        lobes += amp * g
    clump = np.clip((lobes - 0.45) / 0.25, 0, 1)
    # fine strand striping: many thin bright lines with dark gaps between them
    strand_ph = (vv * 26 + lobes * 5) * math.pi
    strand = 0.5 + 0.5 * np.cos(strand_ph)
    strand = strand ** 1.6
    fine = resize(rng.random((S // 4, S // 4)).astype(np.float32), S, S)
    tone = 0.62 + 0.30 * clump + 0.22 * strand + 0.14 * (fine - 0.5)
    rgb = np.clip(np.stack([tone * 1.02, tone, tone * 0.96], -1), 0, 1)
    rough = np.clip(0.92 - 0.10 * clump - 0.05 * strand, 0.75, 1.0)
    # normal: the strands tilt along their own direction (a groove down each one)
    n = np.zeros((S, S, 2), np.float32)
    n[..., 0] = (np.clip(np.gradient(strand, axis=1) * 6, -1, 1) * 0.7).astype(np.float32)
    n[..., 1] = (np.clip(np.gradient(tone, axis=0) * 6, -1, 1) * 0.7).astype(np.float32)
    return Layer("fur", rgb, rough.astype(np.float32), n)


def eye_layer():
    """Eyeball texture for a sphere mapped with u = longitude, v = latitude; the iris is at v=0 (front)."""
    yy, xx = np.mgrid[0:S, 0:S] / S
    theta = yy * math.pi  # 0 at the front pole
    rng = np.random.default_rng(9)
    sclera = np.array([0.80, 0.76, 0.70])
    rgb = np.ones((S, S, 3), np.float32) * sclera
    veins = resize(rng.random((16, 64)).astype(np.float32), S, S)
    rgb *= (1 - 0.08 * (veins > 0.7))[..., None] * np.array([1.0, 0.94, 0.92])
    r_iris = 0.42
    iris_noise = resize(rng.random((8, 128)).astype(np.float32), S, S)
    ang = xx * 2 * math.pi
    radial = 0.6 + 0.4 * (0.5 + 0.5 * np.sin(ang * 60 + iris_noise * 6))
    iris_col = np.array([0.27, 0.20, 0.11]) * (0.75 + 0.5 * iris_noise[..., None]) * radial[..., None]
    t = theta / r_iris
    iris_col = iris_col * (1.0 - 0.5 * np.clip(t - 0.75, 0, 1)[..., None] * 4)  # dark limbal ring
    in_iris = (theta < r_iris)[..., None]
    rgb = np.where(in_iris, iris_col, rgb)
    rgb = np.where((theta < 0.17)[..., None], np.array([0.02, 0.02, 0.02]), rgb)
    rgb = rgb * (1 - 0.35 * np.clip((theta - 1.2) / 1.0, 0, 1))[..., None]
    rough = np.full((S, S), 0.15, np.float32)
    return Layer("eye", linear_to_srgb(np.clip(rgb, 0, 1) ** 1.0), rough)


def glow_cracks_layer():
    """Emissive lava/ember fissure mask for the ash dimension (rgb = heat colour, a = roughness)."""
    rng = np.random.default_rng(21)
    n = np.zeros((S, S), np.float32)
    for oct_, amp in ((4, 0.5), (8, 0.25), (16, 0.15), (32, 0.1)):
        g = rng.random((oct_, oct_)).astype(np.float32)
        g = np.tile(g, (2, 2))
        n += amp * resize(g, S * 2, S * 2)[:S, :S]
    ridge = 1 - np.abs(n - 0.5) * 2
    crack = np.clip((ridge - 0.9) / 0.1, 0, 1) ** 2
    heat = np.stack([crack, crack ** 2 * 0.45, crack ** 4 * 0.1], -1)
    return Layer("glow_cracks", np.clip(heat, 0, 1), np.full((S, S), 1.0, np.float32))


# ---------------------------------------------------------------- sky

def read_hdr(path):
    """Minimal Radiance .hdr (RGBE, new-style RLE) reader -> float32 HxWx3 linear."""
    with open(path, "rb") as f:
        data = f.read()
    pos = 0
    while True:
        end = data.index(b"\n", pos)
        line = data[pos:end]
        pos = end + 1
        if line.startswith(b"-Y") or line.startswith(b"+Y"):
            parts = line.split()
            h, w = int(parts[1]), int(parts[3])
            break
    buf = np.frombuffer(data, np.uint8)
    out = np.zeros((h, w, 4), np.uint8)
    for y in range(h):
        if buf[pos] == 2 and buf[pos + 1] == 2:
            pos += 4
            for c in range(4):
                x = 0
                row = out[y, :, c]
                while x < w:
                    cnt = int(buf[pos]); pos += 1
                    if cnt > 128:
                        cnt -= 128
                        row[x:x + cnt] = buf[pos]; pos += 1
                    else:
                        row[x:x + cnt] = buf[pos:pos + cnt]; pos += cnt
                    x += cnt
        else:
            out[y] = buf[pos:pos + w * 4].reshape(w, 4); pos += w * 4
    e = out[..., 3].astype(np.int32)
    scale = np.where(e > 0, np.ldexp(1.0, e - 136), 0.0)
    return out[..., :3].astype(np.float32) * scale[..., None]


def build_sky(name, hdri, out_path, width=2048, tint=(1, 1, 1), contrast=1.0, ground=(0.10, 0.09, 0.08)):
    """Converts a Poly Haven HDRI into the engine sky: a sRGB ETC2 equirect, pre-divided by its own
    scale so that 1.0 in the texture = `scale` in scene units, plus measured lighting hints."""
    files = __import__("common").ph_files(hdri)
    url = files["hdri"]["2k"]["hdr"]["url"]
    hdr = read_hdr(fetch(url, f"polyhaven/{hdri}/{hdri}_2k.hdr"))
    h, w = hdr.shape[:2]
    lum = hdr @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    # sun: the brightest region (blurred so a hot pixel does not win)
    small = resize(np.clip(lum / lum.max(), 0, 1), 256, 128)
    sy, sx = np.unravel_index(np.argmax(small), small.shape)
    sun_u, sun_v = (sx + 0.5) / 256, (sy + 0.5) / 128
    sun_az = (sun_u - 0.5) * 2 * math.pi
    sun_el = (0.5 - sun_v) * math.pi
    # exposure normalisation: map the sky (minus the sun) so its 99th percentile lands near 0.8
    upper = lum[: h // 2]
    ref = np.percentile(upper, 99.0)
    sky = hdr * (0.8 / ref) * np.asarray(tint, np.float32)
    sky = np.power(np.maximum(sky, 0), contrast)
    # below the horizon blend to a dark ground colour (hills and fog cover it anyway)
    v = (np.arange(h) + 0.5) / h
    below = np.clip((v - 0.5) / 0.04, 0, 1)[:, None, None]
    sky = sky * (1 - below) + np.asarray(ground, np.float32) * below
    rgb = linear_to_srgb(np.clip(sky, 0, 1))
    out_h = width // 2
    rgb = resize(rgb, width, out_h)
    # lighting hints measured from the (normalised) sky
    zen = sky[: h // 6].reshape(-1, 3).mean(0)
    hor = sky[int(h * 0.44): h // 2].reshape(-1, 3).mean(0)
    data = etc2_rgb((rgb * 255 + 0.5).astype(np.uint8))
    with open(out_path, "wb") as f:
        f.write(struct.pack("<4sIII", b"ASHS", 1, width, out_h))
        f.write(struct.pack("<8f", sun_az, sun_el, *zen, *hor))
        f.write(data)
    print(f"  sky {name}: sun az {math.degrees(sun_az):.1f} el {math.degrees(sun_el):.1f} zenith {zen} horizon {hor}")

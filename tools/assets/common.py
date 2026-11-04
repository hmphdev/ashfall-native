"""Shared helpers for the offline asset pipeline: downloads, image maths and the pack formats.

Everything here runs on a desktop at build time. The app only ever sees the finished packs:
ETC2/EAC compressed texture layers and meshes already in the engine's 32-byte vertex layout.
"""
import json
import os
import struct
import time
import urllib.request

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(ROOT, ".cache")
UA = {"User-Agent": "ashfall-asset-pipeline/1.0"}

LAYER_SIZE = 512  # every layer in the world texture array is this size (mip 0)


# ---------------------------------------------------------------- downloads

def fetch(url, rel, tries=3):
    """Download url into the cache (once) and return the local path."""
    path = os.path.join(CACHE, rel)
    for attempt in range(tries):
        if os.path.exists(path):
            return path
        os.makedirs(os.path.dirname(path), exist_ok=True)
        req = urllib.request.Request(url, headers=UA)
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                data = r.read()
            with open(path + ".part", "wb") as f:
                f.write(data)
            os.replace(path + ".part", path)
            return path
        except OSError:
            if attempt == tries - 1:
                raise
            time.sleep(3 * (attempt + 1))  # raw.githubusercontent.com stalls now and then
    return path


def ph_files(asset):
    path = fetch(f"https://api.polyhaven.com/files/{asset}", f"polyhaven/{asset}/files.json")
    with open(path) as f:
        return json.load(f)


def ph_map(asset, key, res="1k", fmt="png"):
    """Path to one Poly Haven texture map (key as in the files API: Diffuse, arm, nor_gl, Alpha, ...)."""
    files = ph_files(asset)
    if key not in files:
        lower = {k.lower(): k for k in files}
        key = lower.get(key.lower(), key)
    entry = files[key][res]
    entry = entry.get(fmt) or entry.get("jpg") or entry.get("png")
    url = entry["url"]
    return fetch(url, f"polyhaven/{asset}/{os.path.basename(url)}")


def ph_has(asset, key):
    files = ph_files(asset)
    return key in files or key.lower() in {k.lower() for k in files}


def ph_gltf(asset, res="1k"):
    """Downloads a Poly Haven model's glTF with its buffers and textures; returns the .gltf path."""
    files = ph_files(asset)
    g = files["gltf"][res]["gltf"]
    main = fetch(g["url"], f"polyhaven/{asset}/gltf_{res}/{os.path.basename(g['url'])}")
    for rel, inc in g["include"].items():
        fetch(inc["url"], f"polyhaven/{asset}/gltf_{res}/{rel}")
    return main


# ---------------------------------------------------------------- image maths

def load_rgb(path, size=None):
    im = Image.open(path).convert("RGB")
    if size and im.size != (size, size):
        im = im.resize((size, size), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0


def load_gray(path, size=None, channel=None):
    im = Image.open(path)
    if channel is not None:
        im = im.convert("RGB").split()[channel]
    else:
        im = im.convert("L")
    if size and im.size != (size, size):
        im = im.resize((size, size), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0


def resize(arr, w, h):
    """Lanczos resize of a float HxWxC (or HxW) array in 0..1."""
    chans = 1 if arr.ndim == 2 else arr.shape[2]
    out = []
    for c in range(chans):
        ch = arr if arr.ndim == 2 else arr[..., c]
        im = Image.fromarray(ch.astype(np.float32), mode="F").resize((w, h), Image.LANCZOS)
        out.append(np.asarray(im, np.float32))
    res = out[0] if arr.ndim == 2 else np.stack(out, -1)
    return np.clip(res, 0, 1)


def srgb_to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(c, 1 / 2.4) - 0.055)


def dilate_color(rgb, alpha, iterations=64):
    """Push-pull fill: transparent texels take the colour of nearby opaque ones so that
    mips and bilinear filtering never bleed the (meaningless) background into the edges."""
    a = (alpha > 0.02).astype(np.float32)
    levels = []
    c, w = rgb * a[..., None], a.copy()
    while c.shape[0] > 1:
        levels.append((c, w))
        h2, w2 = c.shape[0] // 2, c.shape[1] // 2
        c = c[: h2 * 2, : w2 * 2].reshape(h2, 2, w2, 2, 3).sum((1, 3))
        w = w[: h2 * 2, : w2 * 2].reshape(h2, 2, w2, 2).sum((1, 3))
    filled = c / np.maximum(w, 1e-6)[..., None]
    for c, w in reversed(levels):
        up = np.repeat(np.repeat(filled, 2, 0), 2, 1)[: c.shape[0], : c.shape[1]]
        own = c / np.maximum(w, 1e-6)[..., None]
        filled = np.where((w > 0)[..., None], own, up)
    return np.where((a > 0)[..., None], rgb, filled)


def box_down(arr):
    h, w = arr.shape[0] // 2, arr.shape[1] // 2
    if arr.ndim == 2:
        return arr[: h * 2, : w * 2].reshape(h, 2, w, 2).mean((1, 3))
    return arr[: h * 2, : w * 2].reshape(h, 2, w, 2, arr.shape[2]).mean((1, 3))


# ---------------------------------------------------------------- compression

def _etc(fn, img_u8):
    import etcpak
    h, w = img_u8.shape[:2]
    if h < 4 or w < 4:  # tiny mips: compress a 4x4 block holding the replicated texels
        pad = np.zeros((4, 4, img_u8.shape[2]), np.uint8)
        pad[:, :] = img_u8[np.arange(4) % h][:, np.arange(4) % w]
        img_u8, w, h = pad, 4, 4
    return fn(np.ascontiguousarray(img_u8).tobytes(), w, h)


def etc2_rgba(img_u8):
    import etcpak
    return _etc(etcpak.compress_etc2_rgba, img_u8)


def etc2_rgb(img_u8):
    import etcpak
    rgba = np.concatenate([img_u8[..., :3], np.full(img_u8.shape[:2] + (1,), 255, np.uint8)], -1)
    return _etc(etcpak.compress_etc2_rgb, rgba)


def eac_rg(img_u8):
    import etcpak
    rgba = np.zeros(img_u8.shape[:2] + (4,), np.uint8)
    rgba[..., :2] = img_u8[..., :2]
    rgba[..., 3] = 255
    return _etc(etcpak.compress_eac_rg, rgba)


# ---------------------------------------------------------------- texture layers

class Layer:
    """One texture-array layer: sRGB albedo + alpha (roughness, or opacity for cutouts) and a
    tangent-space normal (RG, +Y = +V). Built at LAYER_SIZE, mipped and compressed by finish()."""

    CUTOUT = 1
    HAS_NORMAL = 2

    def __init__(self, name, albedo, alpha, normal=None, cutout=False):
        self.name = name
        self.albedo = np.clip(albedo, 0, 1).astype(np.float32)  # HxWx3 sRGB
        self.alpha = np.clip(alpha, 0, 1).astype(np.float32)    # HxW
        self.normal = normal  # HxWx2 in -1..1 (x, y) or None
        self.cutout = cutout

    def mips(self):
        """Linear-light albedo mips; coverage-preserving alpha for cutouts; renormalised normals."""
        lin = srgb_to_linear(self.albedo)
        a = self.alpha
        n = self.normal
        ref_cov = (a > 0.5).mean() if self.cutout else None
        out = []
        while True:
            out.append((linear_to_srgb(lin), a, n))
            if lin.shape[0] <= 1:
                break
            lin = box_down(lin)
            a = box_down(a)
            if self.cutout and ref_cov > 0:
                # scale alpha so the fraction of texels above the 0.5 cutoff stays the same,
                # otherwise distant foliage dissolves (the classic alpha-test mip problem)
                lo, hi = 0.25, 4.0
                for _ in range(14):
                    mid = (lo + hi) / 2
                    if (np.clip(a * mid, 0, 1) > 0.5).mean() < ref_cov:
                        lo = mid
                    else:
                        hi = mid
                a = np.clip(a * ((lo + hi) / 2), 0, 1)
            if n is not None:
                n3 = np.concatenate([n, np.sqrt(np.clip(1 - (n ** 2).sum(-1, keepdims=True), 0, 1))], -1)
                n3 = box_down(n3)
                n3 /= np.maximum(np.linalg.norm(n3, axis=-1, keepdims=True), 1e-6)
                n = n3[..., :2]
        return out

    def compress(self):
        alb, nrm = [], []
        for rgb, a, n in self.mips():
            img = np.concatenate([rgb, a[..., None]], -1)
            alb.append(etc2_rgba((img * 255 + 0.5).astype(np.uint8)))
            if n is None:
                n = np.zeros(rgb.shape[:2] + (2,), np.float32)
            nrm.append(eac_rg(((n * 0.5 + 0.5) * 255 + 0.5).clip(0, 255).astype(np.uint8)))
        return alb, nrm


def normal_from_map(path, size, flip_green=True):
    """Poly Haven nor_gl (+Y up in the image) to our convention (+Y towards +V = down the image)."""
    rgb = load_rgb(path, size)
    n = rgb[..., :2] * 2 - 1
    if flip_green:
        n[..., 1] = -n[..., 1]
    return n


def write_texture_pak(path, layers):
    """ASHT v1: directory of named layers, each a full mip chain of ETC2 RGBA8 (sRGB) + EAC RG11."""
    blobs = []
    entries = []
    offset = 0
    header_size = 16 + sum(1 + len(l.name.encode()) + 4 + 4 + 8 * 2 for l in layers)
    for l in layers:
        alb, nrm = l.compress()
        a_bytes = b"".join(alb)
        n_bytes = b"".join(nrm)
        flags = (Layer.CUTOUT if l.cutout else 0) | (Layer.HAS_NORMAL if l.normal is not None else 0)
        entries.append((l.name, flags, header_size + offset, len(a_bytes), header_size + offset + len(a_bytes), len(n_bytes)))
        blobs += [a_bytes, n_bytes]
        offset += len(a_bytes) + len(n_bytes)
    levels = int(np.log2(LAYER_SIZE)) + 1
    with open(path, "wb") as f:
        f.write(struct.pack("<4sIII", b"ASHT", 1, LAYER_SIZE, levels))
        for name, flags, ao, al, no, nl in entries:
            nb = name.encode()
            f.write(struct.pack("<B", len(nb)) + nb)
            f.write(struct.pack("<II", flags, len(entries)))  # second field reserved (layer count)
            f.write(struct.pack("<IIII", ao, al, no, nl))
        assert f.tell() == header_size, (f.tell(), header_size)
        for b in blobs:
            f.write(b)


# ---------------------------------------------------------------- meshes

VERTEX = np.dtype([
    ("p", "<f4", 3), ("n", "i1", 4), ("c", "u1", 4), ("uv", "<f4", 2),
    ("layer", "u1"), ("rough", "u1"), ("emis", "u1"), ("wind", "u1"),
])
assert VERTEX.itemsize == 32


class Mesh:
    """A named mesh in engine vertex layout. `layers` are texture names; vertex.layer indexes it."""

    def __init__(self, name):
        self.name = name
        self.layers = []
        self.parts = []  # (verts structured array, indices uint32)

    def layer_index(self, tex):
        if tex not in self.layers:
            self.layers.append(tex)
        return self.layers.index(tex)

    def add(self, pos, nrm, uv, idx, tex, color=None, rough=1.0, emis=0.0, wind=None, metal=0.0, outline=0.0):
        n = len(pos)
        v = np.zeros(n, VERTEX)
        v["p"] = pos
        nn = nrm / np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-8)
        v["n"][:, :3] = np.round(nn * 127).astype(np.int8)
        v["n"][:, 3] = int(round(np.clip(outline, 0, 1) * 127))  # ink outline width
        col = np.ones((n, 3), np.float32) if color is None else np.broadcast_to(np.asarray(color, np.float32), (n, 3))
        v["c"][:, :3] = np.clip(np.round(col * 255), 0, 255).astype(np.uint8)
        v["c"][:, 3] = np.clip(np.round(np.broadcast_to(np.asarray(metal, np.float32), (n,)) * 255), 0, 255).astype(np.uint8)
        v["uv"] = uv
        v["layer"] = self.layer_index(tex)
        v["rough"] = int(round(rough * 255))
        v["emis"] = int(round(np.clip(emis, 0, 1) * 255))
        w = np.zeros(n, np.float32) if wind is None else np.broadcast_to(np.asarray(wind, np.float32), (n,))
        v["wind"] = np.clip(np.round(w * 255), 0, 255).astype(np.uint8)
        self.parts.append((v, np.asarray(idx, np.uint32).reshape(-1)))
        return self

    def merged(self):
        verts, idx, base = [], [], 0
        for v, i in self.parts:
            verts.append(v)
            idx.append(i + base)
            base += len(v)
        return np.concatenate(verts), np.concatenate(idx)

    def tris(self):
        return sum(len(i) for _, i in self.parts) // 3


def write_mesh_pak(path, meshes):
    """ASHM v1: string table of texture names, then meshes (32-byte vertices, u32 indices)."""
    names = []
    for m in meshes:
        for t in m.layers:
            if t not in names:
                names.append(t)
    assert len(names) < 256
    with open(path, "wb") as f:
        f.write(struct.pack("<4sIII", b"ASHM", 1, len(meshes), len(names)))
        for t in names:
            tb = t.encode()
            f.write(struct.pack("<B", len(tb)) + tb)
        for m in meshes:
            v, i = m.merged()
            remap = np.array([names.index(t) for t in m.layers], np.uint8)
            v = v.copy()
            v["layer"] = remap[v["layer"]]
            nb = m.name.encode()
            lo, hi = v["p"].min(0), v["p"].max(0)
            f.write(struct.pack("<B", len(nb)) + nb)
            f.write(struct.pack("<II6f", len(v), len(i), *lo, *hi))
            f.write(v.tobytes())
            f.write(i.astype("<u4").tobytes())

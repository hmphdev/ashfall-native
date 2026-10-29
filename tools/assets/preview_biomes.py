#!/usr/bin/env python3
"""Standalone previews of the extra biomes (no engine needed): scatters the new meshes over the new ground
layers under the biome's proposed light and painted sky, with the same cel shader as stylized_vegetation's
preview. Writes PNGs to /tmp/claude-0/ashfall_wf/biome_art/ (or argv[1]).

    python3 tools/assets/preview_biomes.py [outdir] [biome ...]       # swamp savanna coast cherry badlands jungle far lineup

Mesh/layer building takes ~1 min; results are cached in the scratch dir.
"""
import math
import os
import pickle
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import biome_surfaces  # noqa: E402
import biome_vegetation  # noqa: E402
import stylized_sky  # noqa: E402
import stylized_surfaces  # noqa: E402
import stylized_vegetation as SV  # noqa: E402
from common import VERTEX, Mesh  # noqa: E402

OUT = "/tmp/claude-0/ashfall_wf/biome_art"
CACHE = "/tmp/claude-0/ashfall_wf/biome_cache.pkl"
W_, H_ = 1280, 720

# proposed biome light (mirrors the numbers in the spec): sky, sun elevation, sun colour, intensity, ambient sky/ground,
# exposure, grade, ground layers, tiles, tints, and the scatter rules
V3 = lambda *a: np.array(a, np.float32)  # noqa: E731
BIOMES = {
    "swamp": dict(
        sky="murk", skyscale=1.0, el=26, sun=(0.96, 0.9, 0.72), sun_i=2.4, amb=1.5, ambg=0.6, expo=1.35, grade=(0.98, 1.02, 0.96),
        A="ground_mud", B="ground_forest", tileA=2.8, tileB=3.0, tintA=(1, 1, 1), tintB=(0.75, 0.88, 0.62),
        scatter=[("willow_", 26, 8, 55, 0.9, 1.3, (0.9, 0.95, 0.85), (1.05, 1.05, 1.0), 0.0),
                 ("willow_far_", 70, 55, 95, 1.0, 1.4, (0.9, 0.95, 0.85), (1.0, 1.0, 1.0), 0.0),
                 ("deadtree_", 8, 8, 55, 0.7, 1.1, (0.6, 0.62, 0.55), (0.8, 0.8, 0.7), 0.0),
                 ("reed_", 110, 3, 40, 0.8, 1.3, (0.85, 0.95, 0.8), (1.05, 1.1, 0.9), 0.07),
                 ("bush_", 26, 5, 45, 0.7, 1.2, (0.55, 0.7, 0.45), (0.8, 0.9, 0.6), 0.1),
                 ("fern_", 80, 3, 40, 0.7, 1.2, (0.7, 0.85, 0.6), (0.9, 1.0, 0.8), 0.1),
                 ("grass_", 700, 2.5, 38, 0.7, 1.1, (0.55, 0.65, 0.4), (0.8, 0.9, 0.55), 0.1)],
        cam=dict(x=0, z=0, yaw=-90, far=False)),
    "savanna": dict(
        sky="golden", skyscale=1.05, el=34, sun=(1.0, 0.86, 0.62), sun_i=3.4, amb=1.25, ambg=0.65, expo=1.3, grade=(1.03, 1.0, 0.95),
        A="ground_savanna", B="dry_earth", tileA=2.8, tileB=3.0, tintA=(1, 1, 1), tintB=(1, 0.95, 0.9),
        scatter=[("acacia_", 12, 10, 60, 0.9, 1.3, (0.95, 1.0, 0.9), (1.1, 1.05, 1.0), 0.0),
                 ("acacia_far_", 40, 55, 95, 1.0, 1.4, (0.95, 1.0, 0.9), (1.05, 1.05, 1.0), 0.0),
                 ("tallgrass_", 900, 2.5, 44, 0.8, 1.3, (0.95, 0.82, 0.45), (1.05, 0.95, 0.6), 0.08),
                 ("scrub_", 24, 5, 55, 0.9, 1.3, (0.8, 0.7, 0.55), (1.0, 0.9, 0.7), 0.0),
                 ("bush_", 14, 6, 50, 0.7, 1.1, (0.8, 0.85, 0.5), (1.0, 0.95, 0.65), 0.1)],
        cam=dict(x=0, z=0, yaw=-90, far=False)),
    "coast": dict(
        sky="tropic", skyscale=1.0, el=48, sun=(1.0, 0.95, 0.84), sun_i=3.4, amb=1.35, ambg=0.8, expo=1.25, grade=(1.0, 1.0, 1.0),
        A="beach_sand", B="shingle", tileA=3.0, tileB=2.6, tintA=(1.0, 0.98, 0.94), tintB=(1, 1, 1),
        scatter=[("palm_", 16, 8, 55, 0.9, 1.25, (0.95, 1.0, 0.9), (1.05, 1.05, 1.0), 0.0),
                 ("palm_far_", 40, 55, 95, 1.0, 1.3, (0.95, 1.0, 0.9), (1.05, 1.05, 1.0), 0.0),
                 ("beachgrass_", 250, 2.5, 44, 0.8, 1.3, (0.62, 0.78, 0.55), (0.82, 0.92, 0.7), 0.1),
                 ("bush_", 12, 8, 50, 0.6, 0.9, (0.75, 1.0, 0.7), (0.95, 1.05, 0.85), 0.1)],
        cam=dict(x=0, z=0, yaw=-90, far=False)),
    "cherry": dict(
        sky="blossom", skyscale=1.0, el=30, sun=(1.0, 0.9, 0.8), sun_i=3.1, amb=1.4, ambg=0.6, expo=1.35, grade=(1.02, 1.0, 1.0),
        A="ground_petals", B="ground_grass", tileA=2.4, tileB=2.4, tintA=(1, 1, 1), tintB=(0.95, 1.0, 0.9),
        scatter=[("cherry_", 30, 7, 55, 0.9, 1.3, (0.97, 0.97, 0.97), (1.05, 1.03, 1.03), 0.0),
                 ("cherry_far_", 80, 55, 95, 1.0, 1.4, (0.97, 0.97, 0.97), (1.0, 1.0, 1.0), 0.0),
                 ("oak_", 6, 14, 55, 0.9, 1.2, (0.95, 1.0, 0.9), (1.05, 1.05, 1.0), 0.0),
                 ("bush_", 24, 5, 45, 0.7, 1.1, (0.95, 1.0, 0.9), (1.05, 1.05, 1.0), 0.1),
                 ("grass_", 1200, 2.5, 40, 0.7, 1.2, (0.9, 1.0, 0.85), (1.05, 1.1, 0.95), 0.1),
                 ("fern_", 30, 4, 40, 0.7, 1.1, (0.9, 1.0, 0.85), (1.05, 1.1, 0.95), 0.1)],
        cam=dict(x=0, z=0, yaw=-90, far=False)),
    "badlands": dict(
        sky="arid", skyscale=1.0, el=46, sun=(1.0, 0.9, 0.76), sun_i=3.6, amb=1.1, ambg=0.8, expo=1.2, grade=(1.03, 1.0, 0.95),
        A="terracotta", B="mesa_rock", tileA=9.0, tileB=4.0, tintA=(1, 1, 1), tintB=(1, 1, 1),
        scatter=[("hoodoo_", 14, 9, 70, 0.8, 1.7, (0.92, 0.92, 0.92), (1.08, 1.05, 1.02), 0.0),
                 ("sage_", 45, 5, 55, 0.8, 1.3, (0.75, 0.8, 0.55), (0.95, 0.95, 0.7), 0.1),
                 ("scrub_", 30, 5, 55, 0.8, 1.4, (0.85, 0.7, 0.6), (1.0, 0.85, 0.7), 0.0),
                 ("cactus_", 8, 10, 60, 0.7, 1.1, (0.9, 0.95, 0.85), (1.0, 1.0, 0.95), 0.0),
                 ("grass_", 200, 3, 40, 0.5, 0.9, (0.7, 0.55, 0.3), (0.9, 0.72, 0.4), 0.1)],
        cam=dict(x=0, z=0, yaw=-90, far=False)),
    "jungle": dict(
        sky="tropic", skyscale=1.0, el=58, sun=(1.0, 0.95, 0.82), sun_i=3.0, amb=1.6, ambg=0.6, expo=1.35, grade=(0.99, 1.01, 0.98),
        A="ground_jungle", B="ground_forest", tileA=2.6, tileB=2.6, tintA=(1, 1, 1), tintB=(0.6, 0.85, 0.55),
        scatter=[("jungle_", 40, 8, 55, 0.9, 1.25, (0.9, 0.95, 0.9), (1.05, 1.05, 1.0), 0.0),
                 ("jungle_far_", 90, 55, 95, 1.0, 1.4, (0.9, 0.95, 0.9), (1.0, 1.0, 1.0), 0.0),
                 ("palm_", 6, 10, 55, 0.9, 1.1, (0.9, 1.0, 0.85), (1.0, 1.05, 0.95), 0.0),
                 ("monstera_", 120, 3, 40, 0.8, 1.4, (0.7, 0.85, 0.7), (0.95, 1.0, 0.9), 0.06),
                 ("giantfern_", 60, 3, 40, 0.8, 1.3, (0.75, 0.9, 0.75), (0.95, 1.0, 0.9), 0.06),
                 ("fern_", 140, 3, 40, 0.8, 1.3, (0.75, 0.9, 0.75), (1.0, 1.0, 0.9), 0.08),
                 ("bush_", 20, 5, 45, 0.7, 1.2, (0.6, 0.8, 0.6), (0.8, 0.95, 0.7), 0.1)],
        cam=dict(x=0, z=0, yaw=-90, far=False)),
}

_VS = SV._VS
_FS = SV._FS


def build_all():
    if os.path.exists(CACHE):
        with open(CACHE, "rb") as f:
            return pickle.load(f)
    layers = {}
    layers.update(stylized_surfaces.surface_layers(only=["bark_oak", "bark_pine", "bark_charred", "ground_grass", "ground_forest",
                                                         "sand", "cactus", "bark_redwood", "rock_cliff"]))
    layers.update(biome_surfaces.biome_layers())
    meshes, vl = SV.build_vegetation()
    layers.update(vl)
    bm, bl = biome_vegetation.build_biome_vegetation()
    layers.update(bl)
    out = ({m.name: m for m in meshes + bm}, layers)
    os.makedirs(os.path.dirname(CACHE), exist_ok=True)
    with open(CACHE, "wb") as f:
        pickle.dump(out, f)
    return out


def bake(instances, layer_names):
    """Merge instances [(mesh, (x, y, z), yaw, scale, tint)] into one Mesh with the transform applied."""
    out = Mesh("baked")
    out.layers = list(layer_names)
    for mesh, pos, yaw, sc, tint in instances:
        c, s = math.cos(yaw), math.sin(yaw)
        R = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]], np.float32)
        for v, idx in mesh.parts:
            nv = v.copy()
            nv["p"] = (v["p"] @ R.T) * sc + np.array(pos, np.float32)
            n = v["n"][:, :3].astype(np.float32) @ R.T
            nv["n"][:, :3] = np.round(n).astype(np.int8)
            nv["c"][:, :3] = np.clip(v["c"][:, :3] * np.array(tint, np.float32), 0, 255).astype(np.uint8)
            nv["layer"] = np.array([layer_names.index(mesh.layers[i]) for i in range(len(mesh.layers))], np.uint8)[v["layer"]]
            out.parts.append((nv, idx.copy()))
    return out


def scatter_instances(meshes, spec, seed, avoid=(3.5,), clearing=2.5):
    rng = np.random.default_rng(seed)
    inst = []
    for fam, count, rmin, rmax, smin, smax, tlo, thi, clus in spec["scatter"]:
        names = sorted(n for n in meshes if n.startswith(fam) and n[len(fam):].isdigit())
        if not names:
            print("  no meshes for", fam)
            continue
        n_att = int(count * 1.0)
        # density is tuned on the old 110 m map; we preview a 100 m disc so use the count as is
        noise = rng.uniform(0, 1000, 2)
        for _ in range(n_att):
            r = math.sqrt(rng.uniform(rmin * rmin, rmax * rmax))
            a = rng.uniform(0, 2 * math.pi)
            x, z = math.cos(a) * r, math.sin(a) * r
            if clus:
                v = 0.5 + 0.5 * math.sin(x * 0.11 + noise[0]) * math.sin(z * 0.13 + noise[1])
                if v < 0.5:
                    continue
            if fam in ("willow_", "acacia_", "palm_", "cherry_", "jungle_", "oak_") and math.hypot(x, z - 18) < 4:
                continue
            tint = np.array(tlo) + (np.array(thi) - np.array(tlo)) * rng.uniform()
            inst.append((meshes[names[int(rng.integers(len(names)))]], (x, 0, z), rng.uniform(0, 2 * math.pi),
                         rng.uniform(smin, smax), tint))
    return inst


class Scene:
    def __init__(self, pv):
        self.pv = pv


def ground_mesh(layer, size, tile, tint, y=0.0, x0=-1e9, x1=1e9):
    m = Mesh("g")
    a, b = max(-size, x0), min(size, x1)
    pos = np.array([[a, y, -size], [b, y, -size], [b, y, size], [a, y, size]], np.float32)
    uv = np.column_stack([pos[:, 0] / tile, pos[:, 2] / tile])
    m.add(pos, np.array([[0, 1, 0]] * 4), uv, np.array([0, 2, 1, 0, 3, 2]), layer, color=tint)
    return m


_sky_cache = {}


def sky_view(style, yaw_deg, pitch_deg, fov, w, h):
    if style not in _sky_cache:
        p = f"/tmp/claude-0/ashfall_wf/sky/{style}.npz"
        if os.path.exists(p):
            z = np.load(p)
            _sky_cache[style] = (z["rgb"], dict(sun_az=float(z["sun_az"]), sun_el=float(z["sun_el"]), zenith=z["zenith"], horizon=z["horizon"]))
        else:
            os.makedirs(os.path.dirname(p), exist_ok=True)
            rgb, info = stylized_sky.build_painted_sky(style, f"/tmp/claude-0/ashfall_wf/sky/sky_{style}.sky", style)
            np.savez(p, rgb=rgb, sun_az=info["sun_az"], sun_el=info["sun_el"], zenith=info["zenith"], horizon=info["horizon"])
            _sky_cache[style] = (rgb, info)
    rgb, info = _sky_cache[style]
    return stylized_sky.render_view(rgb, info, style, yaw_deg, pitch_deg, fov=fov, w=w, h=h, hills=False), info


def render(pv, spec, instances, path, eye, yaw_deg, pitch_deg, fov=62, fog=0.004, W=W_, H=H_, extra_ground=True):
    import moderngl as mgl
    ctx = pv.ctx
    sky, info = sky_view(spec["sky"], yaw_deg, pitch_deg, fov, W, H)
    names = pv.names
    items = [(ground_mesh(spec["A"], 400, spec["tileA"], np.array(spec["tintA"]), 0.0), None)]
    if extra_ground:
        # groundB as big patches (blobs of 14 m) so both layers show
        rng = np.random.default_rng(7)
        for k in range(10):
            cx, cz = rng.uniform(-40, 40), rng.uniform(-55, 15)
            r = rng.uniform(4, 9)
            m = Mesh("p")
            ang = np.linspace(0, 2 * math.pi, 14, endpoint=False)
            rr = r * (1 + 0.25 * np.sin(ang * 3 + k))
            pts = np.array([[cx + math.cos(a) * q, 0.015, cz + math.sin(a) * q] for a, q in zip(ang, rr)] + [[cx, 0.015, cz]], np.float32)
            idx = []
            for i in range(14):
                idx += [14, (i + 1) % 14, i]
            m.add(pts, np.array([[0, 1, 0]] * 15), np.column_stack([pts[:, 0] / spec["tileB"], pts[:, 2] / spec["tileB"]]),
                  np.array(idx), spec["B"], color=np.array(spec["tintB"]))
            items.append((m, None))
    baked = bake(instances, names)
    items.append((baked, False))
    eye = np.array(eye, float)
    f = np.array([math.cos(math.radians(yaw_deg)) * math.cos(math.radians(pitch_deg)), math.sin(math.radians(pitch_deg)),
                  math.sin(math.radians(yaw_deg)) * math.cos(math.radians(pitch_deg))])
    VP = SV._persp(fov, W / H, 0.1, 500) @ SV._look_at(eye, eye + f)
    fbo = ctx.simple_framebuffer((W, H), samples=4)
    fbo.use()
    fbo.clear(0, 0, 0, 0)
    ctx.enable(mgl.DEPTH_TEST)
    pr = pv.prog
    pr["uVP"].write(VP.T.astype("f4").tobytes())
    pr["uCam"].value = tuple(eye)
    el = math.radians(spec["el"])
    pr["uSunDir"].value = (math.cos(el), math.sin(el), 0.0)  # sky sun is at azimuth 0
    pr["uSunCol"].value = tuple(np.array(spec["sun"]) * spec["sun_i"])
    z, h_ = np.array(info["zenith"]), np.array(info["horizon"])
    sky_amb = (z * 0.55 + h_ * 0.45) * spec["skyscale"]
    pr["uHemiSky"].value = tuple(sky_amb * spec["amb"] * math.pi)
    pr["uHemiGround"].value = tuple(np.array([0.22, 0.2, 0.15]) * spec["ambg"] * math.pi)
    pr["uFog"].value = tuple(h_ * spec["skyscale"])
    pr["uExposure"].value = spec["expo"]
    pr["uFogDensity"].value = fog
    pv.tex.use(0)
    pv.nrm.use(1)
    pr["uTex"].value, pr["uNrm"].value = 0, 1
    draws = []
    for mesh, char in items:
        for cut, vao in pv._vao(mesh, char if char is not None else False):
            draws.append((cut, vao, char))
    ctx.disable(mgl.CULL_FACE)
    pr["uOff"].value = (0, 0, 0)
    for cut, vao, char in draws:
        if cut:
            continue
        pr["uMode"].value, pr["uOutline"].value = 0, 0.0
        vao.render()
        if char is None:
            continue
        ctx.enable(mgl.CULL_FACE)
        ctx.cull_face = "front"
        pr["uMode"].value, pr["uOutline"].value = 6, 0.0008
        vao.render()
        ctx.disable(mgl.CULL_FACE)
        ctx.cull_face = "back"
    for cut, vao, char in draws:
        if cut:
            pr["uMode"].value, pr["uOutline"].value = 2, 0.0
            vao.render()
    res = ctx.simple_framebuffer((W, H))
    ctx.copy_framebuffer(res, fbo)
    img = np.frombuffer(res.read(components=4), np.uint8).reshape(H, W, 4)[::-1].astype(np.float32) / 255.0
    a = img[..., 3:4]
    out = img[..., :3] * a + sky * (1 - a)
    # mild vignette / grade like the engine finalize is baked in the sky; apply the same to the scene part (already tone mapped)
    Image.fromarray((np.clip(out, 0, 1) * 255 + 0.5).astype(np.uint8)).save(path)
    for _, vao, _ in draws:
        vao.release()
    fbo.release()
    res.release()


def main():
    out = sys.argv[1] if len(sys.argv) > 1 and os.path.isdir(sys.argv[1]) else OUT
    want = [a for a in sys.argv[1:] if a in BIOMES or a in ("far", "lineup")]
    os.makedirs(out, exist_ok=True)
    meshes, layers = build_all()
    flat = dict(layers)
    pv = SV._Preview(flat)
    # characters for scale are skipped (no anime build here); a 1.7 m marker pole is not needed: trees read fine
    for bname, spec in BIOMES.items():
        if want and bname not in want:
            continue
        inst = scatter_instances(meshes, spec, hash(bname) % 1000)
        # spawn-like view at (0,18) looking -z (yaw -90)
        render(pv, spec, inst, os.path.join(out, f"{bname}_ground.png"), (0, 1.65, 18), -90, -4, fov=66, fog=0.004)
        render(pv, spec, inst, os.path.join(out, f"{bname}_wide.png"), (0, 5.5, 34), -90, -6, fov=60, fog=0.006)
        render(pv, spec, inst, os.path.join(out, f"{bname}_side.png"), (-12, 1.65, 10), -35, 2, fov=70, fog=0.004)
        print("rendered", bname)
    if not want or "lineup" in want:
        fam = [("willow_0", "willow_far_0"), ("acacia_0", "acacia_far_0"), ("palm_1", "palm_far_1"), ("cherry_1", "cherry_far_1"),
               ("jungle_1", "jungle_far_1"), ("oak_1", "oak_far_1"), ("fir_1", "fir_far_1"), ("deadtree_0", "deadtree_far_0"),
               ("cactus_0", "cactus_far_0")]
        spec = BIOMES["savanna"]
        spec = dict(spec, A="ground_savanna", B="dry_earth")
        inst = []
        for i, (a, b) in enumerate(fam):
            x = -30 + i * 7.5
            inst.append((meshes[a], (x, 0, -12), 0.5, 1.0, (1, 1, 1)))
            inst.append((meshes[b], (x, 0, -30), 0.5, 1.0, (1, 1, 1)))
        for i, n in enumerate(["reed_0", "reed_1", "tallgrass_0", "tallgrass_2", "beachgrass_1", "monstera_0", "monstera_1", "giantfern_0",
                               "sage_0", "hoodoo_0", "lily_0", "lily_1"]):
            inst.append((meshes[n], (-18 + i * 3.2, 0, 4), 0.3, 1.0, (1, 1, 1)))
        small = [i for i in inst if i[1][2] == 4]
        inst = [i for i in inst if i[1][2] != 4]
        render(pv, spec, inst, os.path.join(out, "lineup_near_far.png"), (0, 2.2, 14), -90, 3, fov=64, fog=0.0, extra_ground=False)
        sm = []
        for k, (m_, pos, yw, sc, t_) in enumerate(small):
            sm.append((m_, (-7.5 + k * 1.35, 0, 0), yw, 1.0, t_))
        render(pv, spec, sm, os.path.join(out, "lineup_small.png"), (0, 1.1, 5.0), -90, -4, fov=56, fog=0.0, extra_ground=False)
        # far variants seen from 70 m next to the full version
        inst = []
        for i, (a, b) in enumerate(fam):
            inst.append((meshes[a], (-40 + i * 9, 0, -80), 0.5, 1.0, (1, 1, 1)))
            inst.append((meshes[b], (-36 + i * 9, 0, -80), 0.5, 1.0, (1, 1, 1)))
        render(pv, spec, inst, os.path.join(out, "lineup_far_pairs.png"), (0, 3.0, 10), -90, 3, fov=40, fog=0.003, extra_ground=False)
        print("rendered lineup")


if __name__ == "__main__":
    main()

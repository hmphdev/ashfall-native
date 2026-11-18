#!/usr/bin/env python3
"""
render_wolf.py
==============
Ashfall-style wolf showcase plus a neutral shape review.

The showcase uses the lighting shaders from `render_showcase.py`. Matching
studio views use only the exported normals and coat colors under a neutral key,
so lighting and background do not obscure the shape review.

    xvfb-run -a python3 render_wolf.py --scene bpy_scene.npz --outdir renders
"""

import argparse
import ctypes
import math
import os

import moderngl
import numpy as np
from PIL import Image

import common
import stylized_surfaces as ss
import stylized_sky as ssky
from render_showcase import (
    SHADOW_VS, SHADOW_FS, SKY_VS, SKY_FS, LIT_VS, LIT_FS,
    look_at, perspective, ortho, mesh_to_vdata,
)


S = common.LAYER_SIZE

# Deliberately independent of the game shaders: no textures, tone map or rim light.
STUDIO_VS = """#version 330
uniform mat4 uVP;
in vec3 aPos;
in vec3 aNrm;
in vec3 aColor;
out vec3 vNrm;
out vec3 vColor;
void main() {
    vNrm = aNrm;
    vColor = aColor;
    gl_Position = uVP * vec4(aPos, 1.0);
}
"""
STUDIO_FS = """#version 330
uniform vec3 uKey;
in vec3 vNrm;
in vec3 vColor;
out vec4 outColor;
void main() {
    float diffuse = max(dot(normalize(vNrm), uKey), 0.0);
    outColor = vec4(clamp(vColor * sqrt(0.30 + 0.95 * diffuse), 0.0, 1.0), 1.0);
}
"""


def _mesh_plane(name, size, tex, tile=2.4):
    m = common.Mesh(name)
    pos = np.array([[-size, 0.0, -size], [-size, 0.0, size],
                    [size, 0.0, size], [size, 0.0, -size]], np.float32)
    nrm = np.tile(np.array([0.0, 1.0, 0.0], np.float32), (4, 1))
    uv = np.array([[p[0] / tile, p[2] / tile] for p in pos], np.float32)
    idx = np.array([0, 1, 2, 0, 2, 3], np.uint32)
    m.add(pos, nrm, uv, idx, tex, color=(1.0, 1.0, 1.0), rough=0.98, outline=0.0)
    return m


def _mesh_disc(name, radius, tex, segs=40, tile=1.1):
    m = common.Mesh(name)
    pos = [(0.0, 0.004, 0.0)]
    nrm = [(0.0, 1.0, 0.0)]
    uv = [(0.0, 0.0)]
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        x, z = math.cos(a) * radius, math.sin(a) * radius
        pos.append((x, 0.004, z))
        nrm.append((0.0, 1.0, 0.0))
        uv.append((x / tile, z / tile))
    idx = []
    for i in range(segs):
        a = 1 + i
        b = 1 + (i + 1) % segs
        idx.extend((0, b, a))  # +Y winding
    m.add(np.array(pos, np.float32), np.array(nrm, np.float32),
          np.array(uv, np.float32), np.array(idx, np.uint32),
          tex, color=(1.0, 1.0, 1.0), rough=0.98, outline=0.0)
    return m


def _make_lit_vao(ctx, prog_lit, prog_shadow, vdata, idata):
    vbo = ctx.buffer(vdata.tobytes())
    ibo = ctx.buffer(idata.tobytes())
    vao_lit = ctx.vertex_array(
        prog_lit,
        [(vbo, "3f 4f 4f 2f 4f", "aPos", "aNrm", "aCol", "aUV", "aPrm")],
        ibo,
    )
    vao_sh = ctx.vertex_array(
        prog_shadow,
        [(vbo, "3f 16x 16x 2f 4f", "aPos", "aUV", "aPrm")],
        ibo,
    )
    return vao_lit, vao_sh


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--scene", default="bpy_scene.npz")
    parser.add_argument("--outdir", default="renders")
    args = parser.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    print("[wolf 1/4] Painted surface layers and sky...")
    layers = {
        "flat": common.Layer(
            "flat",
            np.ones((S, S, 3), np.float32),
            np.ones((S, S), np.float32),
            normal=np.zeros((S, S, 2), np.float32),
            cutout=False,
        )
    }
    for name in ("ground_grass", "path_dirt"):
        layers[name] = ss.RECIPES[name]()
    layer_names = list(layers.keys())
    layer_map = {n: i for i, n in enumerate(layer_names)}

    print("[wolf 2/4] Loading bpy creature archive...")
    npz = np.load(args.scene, allow_pickle=True)
    records = npz["objects"]
    if "kind" in npz.files:
        print(f"    subject: {npz['subject']}  kind: {npz['kind']}")

    wolf_v, wolf_i = [], []

    def append_batch(v_list, i_list, vdata, idx):
        offset = sum(len(x) for x in v_list)
        v_list.append(vdata)
        i_list.append(idx + offset)

    for rec in records:
        pos, nrm, uv, col = rec["pos"], rec["nrm"], rec["uv"], rec["col"]
        lname = rec["layer"] if rec["layer"] in layer_map else "flat"
        n_v = len(pos)
        vdata = np.zeros(n_v, dtype=[
            ("p", "f4", 3), ("n", "f4", 4), ("c", "f4", 4), ("uv", "f4", 2), ("prm", "f4", 4)
        ])
        vdata["p"] = pos
        vdata["n"][:, :3] = nrm
        vdata["n"][:, 3] = rec["outline"]
        vdata["c"][:, :3] = col
        vdata["c"][:, 3] = rec["metal"]
        vdata["uv"] = uv
        vdata["prm"][:, 0] = layer_map[lname] / 255.0
        vdata["prm"][:, 1] = rec["rough"]
        vdata["prm"][:, 2] = rec["emissive"]
        vdata["prm"][:, 3] = rec["wind"]
        append_batch(wolf_v, wolf_i, vdata, np.arange(n_v, dtype=np.uint32))

    wolf_vdata = np.concatenate(wolf_v, axis=0)
    wolf_idata = np.concatenate(wolf_i, axis=0)
    wolf_tris = len(wolf_idata) // 3
    faces = wolf_vdata[wolf_idata.reshape(-1, 3)]
    for field in ("n", "c"):
        values = faces[field][..., :3]
        if not np.allclose(values, values[:, :1], rtol=0.0, atol=1e-6):
            raise ValueError(f"Faceted wolf export has interpolated {field} values")
    print(f"    wolf: {wolf_tris:,} triangles with flat normals and colors")

    stage_meshes = [
        _mesh_plane("wolf_stage_grass", 42.0, "ground_grass", tile=2.6),
        _mesh_disc("wolf_stage_dirt", 1.18, "path_dirt", segs=44, tile=1.15),
    ]
    stage_v = [[], []]
    stage_i = [[], []]
    for k, mesh in enumerate(stage_meshes):
        vd, idxs = mesh_to_vdata(mesh, layer_map)
        append_batch(stage_v[k], stage_i[k], vd, idxs)
    stage_vdata = [np.concatenate(v, axis=0) for v in stage_v]
    stage_idata = [np.concatenate(i, axis=0) for i in stage_i]

    print("[wolf 3/4] OpenGL context, texture array, shaders...")
    try:
        ctx = moderngl.create_standalone_context(backend="egl")
    except Exception:
        ctx = moderngl.create_standalone_context()

    prog_shadow = ctx.program(vertex_shader=SHADOW_VS, fragment_shader=SHADOW_FS)
    prog_sky = ctx.program(vertex_shader=SKY_VS, fragment_shader=SKY_FS)
    prog_lit = ctx.program(vertex_shader=LIT_VS, fragment_shader=LIT_FS)

    n_layers = len(layer_names)
    chains = [layers[k].mips() for k in layer_names]
    levels = len(chains[0])
    tex_arr = ctx.texture_array((S, S, n_layers), 4, dtype="f1")
    nrm_arr = ctx.texture_array((S, S, n_layers), 2, dtype="f1")
    tex_arr.build_mipmaps()
    nrm_arr.build_mipmaps()

    try:
        gl = ctypes.CDLL("libOpenGL.so.0")
    except OSError:
        gl = ctypes.CDLL("libGL.so.1")
    gl.glPixelStorei(0x0CF5, 1)
    for t_obj, comps in ((tex_arr, 4), (nrm_arr, 2)):
        t_obj.use(0)
        for lv in range(levels):
            if comps == 4:
                arr = np.stack([
                    np.concatenate([common.srgb_to_linear(c[lv][0]), c[lv][1][..., None]], -1)
                    for c in chains
                ])
                arr = (arr * 255.0 + 0.5).clip(0, 255).astype(np.uint8)
            else:
                arr = np.stack([
                    c[lv][2] if c[lv][2] is not None else np.zeros(c[lv][1].shape + (2,))
                    for c in chains
                ])
                arr = ((arr * 0.5 + 0.5) * 255.0 + 0.5).clip(0, 255).astype(np.uint8)
            arr = np.ascontiguousarray(arr)
            h_mip, w_mip = arr.shape[1:3]
            gl.glTexSubImage3D(
                0x8C1A, lv, 0, 0, 0, w_mip, h_mip, n_layers,
                0x1908 if comps == 4 else 0x8227, 0x1401,
                arr.ctypes.data_as(ctypes.c_void_p)
            )
    for t_obj in (tex_arr, nrm_arr):
        t_obj.filter = (moderngl.LINEAR_MIPMAP_LINEAR, moderngl.LINEAR)
        t_obj.repeat_x = t_obj.repeat_y = True
        t_obj.anisotropy = 4.0

    rgb, sun_vec, _ = ssky.paint_sky("day")
    lin = ssky.srgb_to_linear(rgb)
    lum = lin[: ssky.H // 2] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    ref = float(np.percentile(lum, 99.5))
    lin = lin * (0.8 / max(ref, 1e-4)) if ref > 0.8 else lin
    lin = np.clip(lin, 0.0, 1.0).astype(np.float32)
    zen = lin[: ssky.H // 6].reshape(-1, 3).mean(0)
    hor = lin[int(ssky.H * 0.44): ssky.H // 2].reshape(-1, 3).mean(0)
    sun_az0 = math.atan2(float(sun_vec[2]), float(sun_vec[0]))
    sky_tex = ctx.texture((ssky.W, ssky.H), 3, data=np.ascontiguousarray(lin).tobytes(), dtype="f4")
    sky_tex.filter = (moderngl.LINEAR, moderngl.LINEAR)
    sky_tex.repeat_x = True
    sky_tex.repeat_y = False

    vao_wolf, sh_wolf = _make_lit_vao(ctx, prog_lit, prog_shadow, wolf_vdata, wolf_idata)
    vao_grass, sh_grass = _make_lit_vao(ctx, prog_lit, prog_shadow, stage_vdata[0], stage_idata[0])
    vao_dirt, sh_dirt = _make_lit_vao(ctx, prog_lit, prog_shadow, stage_vdata[1], stage_idata[1])
    sky_quad = ctx.buffer(np.array([-1, -1, 3, -1, -1, 3], dtype="f4").tobytes())
    vao_sky = ctx.vertex_array(prog_sky, [(sky_quad, "2f", "aPos")])

    SH_SIZE = 2048
    sh_depth = ctx.depth_texture((SH_SIZE, SH_SIZE))
    sh_depth.filter = (moderngl.LINEAR, moderngl.LINEAR)
    sh_depth.repeat_x = sh_depth.repeat_y = False
    sh_fbo = ctx.framebuffer(depth_attachment=sh_depth)

    prog_studio = ctx.program(vertex_shader=STUDIO_VS, fragment_shader=STUDIO_FS)
    studio_data = np.concatenate((wolf_vdata["p"], wolf_vdata["n"][:, :3], wolf_vdata["c"][:, :3]), axis=1)
    vao_studio = ctx.vertex_array(prog_studio, [
        (ctx.buffer(studio_data.tobytes()), "3f 3f 3f", "aPos", "aNrm", "aColor")
    ], ctx.buffer(wolf_idata.tobytes()))

    def save_frame(fbo, filename, w_out, h_out):
        W, H = fbo.size
        raw = fbo.read(components=3)
        img = Image.frombytes("RGB", (W, H), raw).transpose(Image.FLIP_TOP_BOTTOM)
        img = img.resize((w_out, h_out), Image.LANCZOS)
        out_file = os.path.join(args.outdir, filename)
        img.save(out_file)
        print(f"  -> Saved {out_file} ({w_out}x{h_out})")
        fbo.release()
        return img

    def render_studio(filename, eye, target, fov, w_out=1920, h_out=1080):
        W, H = w_out * 2, h_out * 2
        fbo = ctx.simple_framebuffer((W, H))
        fbo.use()
        ctx.viewport = (0, 0, W, H)
        fbo.clear(0.125, 0.13, 0.145, 1.0, depth=1.0)
        ctx.enable(moderngl.DEPTH_TEST | moderngl.CULL_FACE)
        ctx.cull_face = "back"
        view, _, _, _ = look_at(eye, target, (0.0, 1.0, 0.0))
        vp = perspective(fov, W / H, 0.06, 90.0) @ view
        prog_studio["uVP"].write(vp.T.astype("f4").tobytes())
        # Keep the key high and in front of the muzzle in both studio views.
        key = np.array([0.52 if eye[0] > 0 else -0.52, 0.80, 0.30])
        prog_studio["uKey"].value = tuple(key / np.linalg.norm(key))
        vao_studio.render()
        save_frame(fbo, filename, w_out, h_out)

    def render_shot(filename, eye, target, fov=38.0, w_out=1920, h_out=1080, sun_heading=39.0):
        W, H = w_out * 2, h_out * 2
        fbo = ctx.simple_framebuffer((W, H), samples=0)

        sun_az = math.radians(sun_heading)
        sun_el = math.radians(43.0)
        sky_lift = math.radians(4.0)
        sky_scale = 1.0
        sky_sat = 1.62
        sun_col = np.array([1.0, 0.91, 0.76], np.float32) * 3.95
        ambient_sky = 0.98
        ambient_ground = 0.44
        ground_bounce = np.array([0.22, 0.24, 0.15], np.float32)
        exposure = 1.30
        grade = (1.04, 1.00, 0.88)
        fog_tint = np.array([1.0, 1.0, 1.0], np.float32)

        sun_dir = np.array([
            math.cos(sun_az) * math.cos(sun_el),
            math.sin(sun_el),
            math.cos(sun_el) * math.sin(sun_az),
        ], np.float32)
        sky_sun_dir = np.array([
            math.cos(sun_az) * math.cos(sun_el + sky_lift),
            math.sin(sun_el + sky_lift),
            math.cos(sun_el + sky_lift) * math.sin(sun_az),
        ], np.float32)

        sky_avg = (zen * 0.6 + hor * 0.4) * sky_scale
        hemi_sky = sky_avg * (ambient_sky * math.pi)
        hemi_ground = ground_bounce * (ambient_ground * math.pi)
        fog_col = hor * fog_tint * sky_scale
        l_fog = float(fog_col @ np.array([0.2126, 0.7152, 0.0722], np.float32))
        fog_col = np.maximum(l_fog + (fog_col - l_fog) * sky_sat, 0.0)
        fog_sun_col = fog_col * np.array([1.7, 1.2, 0.8], np.float32)
        sun_disc = sun_col * (1.6 / max(1.0, float(sun_col.max())))

        sh_half = 4.2
        view_light, _, _, _ = look_at(sun_dir * 14.0, (0.0, 0.45, 0.0), (0.0, 1.0, 0.0))
        proj_light = ortho(-sh_half, sh_half, -sh_half, sh_half, 2.0, 34.0)
        light_vp = proj_light @ view_light
        bias_mat = np.array([
            [0.5, 0.0, 0.0, 0.5],
            [0.0, 0.5, 0.0, 0.5],
            [0.0, 0.0, 0.5, 0.5],
            [0.0, 0.0, 0.0, 1.0],
        ], dtype=np.float64)
        shadow_vp = bias_mat @ light_vp

        sh_fbo.use()
        ctx.viewport = (0, 0, SH_SIZE, SH_SIZE)
        sh_fbo.clear(depth=1.0)
        ctx.enable(moderngl.DEPTH_TEST)
        tex_arr.use(0)
        prog_shadow["uTex"].value = 0
        prog_shadow["uLightVP"].write(light_vp.T.astype("f4").tobytes())
        prog_shadow["uOff"].value = (0.0, 0.0, 0.0)
        prog_shadow["uCutout"].value = 0
        ctx.enable(moderngl.CULL_FACE)
        ctx.cull_face = "back"
        sh_wolf.render()

        fbo.use()
        ctx.viewport = (0, 0, W, H)
        fbo.clear(0.04, 0.04, 0.05, 1.0, depth=1.0)

        V_mat, _, _, _ = look_at(eye, target, (0.0, 1.0, 0.0))
        P_mat = perspective(fov, W / H, 0.06, 90.0)
        VP_mat = P_mat @ V_mat
        inv_VP = np.linalg.inv(VP_mat)

        ctx.disable(moderngl.DEPTH_TEST)
        ctx.disable(moderngl.CULL_FACE)
        sky_tex.use(3)
        prog_sky["uSky"].value = 3
        prog_sky["uInvVP"].write(inv_VP.T.astype("f4").tobytes())
        prog_sky["uCam"].value = tuple(eye)
        prog_sky["uSkyRot"].value = float((sun_az0 - sun_az) / (2.0 * math.pi))
        prog_sky["uSkyLift"].value = float(sky_lift)
        prog_sky["uSkyScale"].value = float(sky_scale)
        prog_sky["uSkySat"].value = float(sky_sat)
        prog_sky["uSkySunDir"].value = tuple(sky_sun_dir)
        prog_sky["uSunDiscCol"].value = tuple(sun_disc)
        prog_sky["uFogCol"].value = tuple(fog_col)
        prog_sky["uFogSunCol"].value = tuple(fog_sun_col)
        prog_sky["uExposure"].value = float(exposure)
        prog_sky["uGrade"].value = tuple(grade)
        prog_sky["uInvRes"].value = (1.0 / W, 1.0 / H)
        vao_sky.render()

        ctx.enable(moderngl.DEPTH_TEST)
        tex_arr.use(0)
        nrm_arr.use(1)
        sh_depth.use(2)
        prog_lit["uTex"].value = 0
        prog_lit["uNrm"].value = 1
        prog_lit["uShadow"].value = 2
        prog_lit["uShadowTexel"].value = 1.0 / SH_SIZE
        prog_lit["uVP"].write(VP_mat.T.astype("f4").tobytes())
        prog_lit["uShadowVP"].write(shadow_vp.T.astype("f4").tobytes())
        prog_lit["uOff"].value = (0.0, 0.0, 0.0)
        prog_lit["uCam"].value = tuple(eye)
        prog_lit["uSunDir"].value = tuple(sun_dir)
        prog_lit["uSunCol"].value = tuple(sun_col)
        prog_lit["uSkySunDir"].value = tuple(sky_sun_dir)
        prog_lit["uHemiSky"].value = tuple(hemi_sky)
        prog_lit["uHemiGround"].value = tuple(hemi_ground)
        prog_lit["uPLPos"].value = [(0.0, -100.0, 0.0, 0.0), (0.0, -100.0, 0.0, 0.0)]
        prog_lit["uPLCol"].value = [(0.0, 0.0, 0.0), (0.0, 0.0, 0.0)]
        prog_lit["uFogCol"].value = tuple(fog_col)
        prog_lit["uFogSunCol"].value = tuple(fog_sun_col)
        prog_lit["uHaze"].value = (15.0, 42.0, 24.0, 46.0)
        prog_lit["uTerrainL"].value = (0.0, 0.0, 0.0, 0.0)
        prog_lit["uTerrainT"].value = (1.0, 1.0, 1.0, 1.0)
        prog_lit["uExposure"].value = float(exposure)
        prog_lit["uGrade"].value = tuple(grade)
        prog_lit["uInvRes"].value = (1.0 / W, 1.0 / H)

        # ground (both sides of the plane are visible)
        ctx.disable(moderngl.CULL_FACE)
        prog_lit["uMode"].value = 0
        prog_lit["uOutline"].value = 0.0
        vao_grass.render()
        vao_dirt.render()

        # wolf: opaque, then inverted-hull ink outlines
        ctx.enable(moderngl.CULL_FACE)
        ctx.cull_face = "back"
        vao_wolf.render()
        ctx.cull_face = "front"
        prog_lit["uMode"].value = 6
        prog_lit["uOutline"].value = 0.00115
        vao_wolf.render()
        ctx.cull_face = "back"

        return save_frame(fbo, filename, w_out, h_out)

    print("[wolf 4/4] Rendering showcase and studio comparison...")
    hero_camera = dict(eye=(2.65, 1.24, 2.22), target=(0.0, 0.56, 0.05), fov=32.0)
    side_camera = dict(eye=(-3.3, 0.76, 0.06), target=(0.0, 0.57, -0.085), fov=31.0)
    hero = render_shot("wolf_hero.png", **hero_camera)
    side = render_shot("wolf_side.png", **side_camera, sun_heading=147.0)
    front = render_shot("wolf_front.png", eye=(0.08, 0.97, 3.56), target=(0.0, 0.58, 0.18), fov=33.0)
    head = render_shot("wolf_head.png", eye=(1.04, 1.08, 1.71), target=(0.0, 0.87, 0.57), fov=30.0)
    render_studio("wolf_studio_side.png", **side_camera)
    render_studio("wolf_studio_hero.png", **hero_camera)

    quad = Image.new("RGB", (1920, 1080))
    for i, im in enumerate((hero, side, front, head)):
        quad.paste(im.resize((960, 540), Image.LANCZOS), ((i % 2) * 960, (i // 2) * 540))
    quad.save(os.path.join(args.outdir, "wolf_showcase_sheet.png"))
    print(f"  -> Saved {os.path.join(args.outdir, 'wolf_showcase_sheet.png')}")


if __name__ == "__main__":
    main()

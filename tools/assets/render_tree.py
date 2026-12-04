#!/usr/bin/env python3
"""
render_tree.py
==============
Renders `bpy`-built trees (blender_tree.py or blender_birches.py) on a meadow hillside
using Ashfall's exact GLSL cel-shading pipeline (texture-array surfaces, painted sky domes,
4-tap PCF shadow maps, inverted-hull ink outlines, two-sided cutout foliage with translucent
wrap lighting, ACES tonemapping, 2x SSAA).

    xvfb-run -a python3 render_tree.py --scene bpy_scene.npz --outdir renders
"""

import argparse
import ctypes
import math
import os
import sys

import moderngl
import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import common
import stylized_surfaces as ss
import stylized_vegetation as sv
import stylized_sky as ssky
import grass_lush as glush

# ==========================================================================
# GLSL SHADERS (direct port of app/src/main/cpp/engine/shaders.h)
# ==========================================================================

SHADOW_VS = """#version 330
in vec3 aPos;
in vec2 aUV;
in vec4 aPrm;
uniform mat4 uLightVP;
uniform vec3 uOff;
out vec3 vUVL;
void main() {
    vUVL = vec3(aUV, floor(aPrm.x * 255.0 + 0.5));
    gl_Position = uLightVP * vec4(aPos + uOff, 1.0);
}"""

SHADOW_FS = """#version 330
in vec3 vUVL;
uniform sampler2DArray uTex;
uniform int uCutout;
void main() {
    if (uCutout == 1 && texture(uTex, vUVL).a < 0.5) discard;
}"""

SKY_VS = """#version 330
in vec2 aPos;
out vec2 vNDC;
void main() {
    vNDC = aPos;
    gl_Position = vec4(aPos, 0.9999, 1.0);
}"""

ACES_BODY = """
vec3 aces(vec3 color) {
    const mat3 inMat = mat3(
        0.59719, 0.07600, 0.02840,
        0.35458, 0.90834, 0.13383,
        0.04823, 0.01566, 0.83777);
    const mat3 outMat = mat3(
        1.60475, -0.10208, -0.00327,
       -0.53108,  1.10813, -0.07276,
       -0.07367, -0.00605,  1.07602);
    vec3 v = inMat * (color * (uExposure / 0.6));
    vec3 a = v * (v + 0.0245786) - 0.000090537;
    vec3 b = v * (0.983729 * v + 0.4329510) + 0.238081;
    return clamp(outMat * (a / b), 0.0, 1.0);
}
vec3 finalizeColor(vec3 col) {
    vec2 uv = gl_FragCoord.xy * uInvRes;
    vec2 d = uv - 0.5;
    col *= 0.74 + 0.26 * smoothstep(0.86, 0.22, length(d));
    float lum = dot(col, vec3(0.299, 0.587, 0.114));
    col = mix(col, vec3(lum), 0.06);
    col *= uGrade;
    return sqrt(aces(max(col, vec3(0.0))));
}"""

SKY_FS = """#version 330
in vec2 vNDC;
out vec4 oColor;
uniform mat4 uInvVP;
uniform vec3 uCam;
uniform sampler2D uSky;
uniform float uSkyRot;
uniform float uSkyLift;
uniform float uSkyScale;
uniform float uSkySat;
uniform vec3 uSkySunDir;
uniform vec3 uSunDiscCol;
uniform vec3 uFogCol;
uniform vec3 uFogSunCol;
uniform float uExposure;
uniform vec3 uGrade;
uniform vec2 uInvRes;
""" + ACES_BODY + """
void main() {
    vec4 wp = uInvVP * vec4(vNDC, 1.0, 1.0);
    vec3 d = normalize(wp.xyz / wp.w - uCam);
    float el0 = asin(clamp(d.y, -1.0, 1.0));
    float az = atan(d.z, d.x) * 0.15915494 + 0.5;
    float el = el0 - uSkyLift * cos(el0);
    vec3 col = texture(uSky, vec2(az + uSkyRot, 0.5 - el * 0.31830989)).rgb * uSkyScale;
    col = max(mix(vec3(dot(col, vec3(0.2126, 0.7152, 0.0722))), col, uSkySat), 0.0);
    float s = max(dot(d, uSkySunDir), 0.0);
    col += uSunDiscCol * (pow(s, 900.0) * 6.0 + pow(s, 60.0) * 0.35);
    float haze = 1.0 - smoothstep(-0.02, 0.22, d.y);
    col = mix(col, mix(uFogCol, uFogSunCol, pow(s, 6.0)), haze * haze * 0.9);
    oColor = vec4(finalizeColor(col), 1.0);
}"""

LIT_VS = """#version 330
in vec3 aPos;
in vec4 aNrm;   // xyz = normal, w = outline weight (0..1)
in vec4 aCol;   // rgb = sRGB vertex color, a = metalness
in vec2 aUV;
in vec4 aPrm;   // x = layer/255, y = rough, z = emissive, w = wind
uniform mat4 uVP;
uniform mat4 uShadowVP;
uniform vec3 uOff;
uniform vec3 uCam;
uniform float uOutline;
out vec3 vWorld;
out vec3 vShadow;
out vec3 vNrm;
out vec3 vUVL;
out vec4 vCol;
out vec3 vPrm;
void main() {
    vec3 wp = aPos + uOff;
    vec3 n = normalize(aNrm.xyz);
    if (uOutline > 0.0) {
        float dist = length(uCam - wp);
        wp += n * (uOutline * aNrm.w * clamp(dist, 0.6, 25.0));
    }
    vec4 sc = uShadowVP * vec4(wp + n * 0.05, 1.0);
    vWorld = wp;
    vShadow = sc.xyz / sc.w;
    vNrm = n;
    vUVL = vec3(aUV, floor(aPrm.x * 255.0 + 0.5));
    vCol = vec4(aCol.rgb * aCol.rgb, aCol.a);
    vPrm = vec3(aPrm.y, aPrm.z, aPrm.w);
    gl_Position = uVP * vec4(wp, 1.0);
}"""

LIT_FS = """#version 330
in vec3 vWorld;
in vec3 vShadow;
in vec3 vNrm;
in vec3 vUVL;
in vec4 vCol;
in vec3 vPrm;
out vec4 oColor;
uniform sampler2DArray uTex;
uniform sampler2DArray uNrm;
uniform sampler2D uShadow;
uniform float uShadowTexel;
uniform int uMode;       // 0=opaque, 2=cutout, 5=terrain, 6=ink outline, 9=blade
uniform vec3 uCam;
uniform vec3 uSunDir;
uniform vec3 uSunCol;
uniform vec3 uSkySunDir;
uniform vec3 uHemiSky;
uniform vec3 uHemiGround;
uniform vec4 uPLPos[2];
uniform vec3 uPLCol[2];
uniform vec3 uFogCol;
uniform vec3 uFogSunCol;
uniform vec4 uHaze;
uniform vec4 uTerrainL;
uniform vec4 uTerrainT;
uniform float uExposure;
uniform vec3 uGrade;
uniform vec2 uInvRes;
const float PI = 3.14159265;

float shadowAt(vec3 s) {
    if (s.x <= 0.002 || s.x >= 0.998 || s.y <= 0.002 || s.y >= 0.998 || s.z >= 0.999) return 1.0;
    float o = uShadowTexel * 0.85;
    float bias = 0.0018;
    float sum = 0.0;
    sum += (s.z - bias <= texture(uShadow, s.xy + vec2(-o, -o)).r) ? 1.0 : 0.0;
    sum += (s.z - bias <= texture(uShadow, s.xy + vec2( o, -o)).r) ? 1.0 : 0.0;
    sum += (s.z - bias <= texture(uShadow, s.xy + vec2(-o,  o)).r) ? 1.0 : 0.0;
    sum += (s.z - bias <= texture(uShadow, s.xy + vec2( o,  o)).r) ? 1.0 : 0.0;
    return sum * 0.25;
}

vec3 perturb(vec3 N, vec2 nxy, vec2 uv) {
    vec3 dp1 = dFdx(vWorld), dp2 = dFdy(vWorld);
    vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, N), dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float m = max(dot(T, T), dot(B, B));
    if (m < 1e-20 || dot(nxy, nxy) < 1e-5) return N;
    float inv = inversesqrt(m);
    float nz = sqrt(max(1.0 - dot(nxy, nxy), 0.0));
    return normalize((T * inv) * nxy.x + (B * inv) * nxy.y + N * nz);
}

float specGGX(vec3 N, vec3 V, vec3 L, float rough, float f0) {
    vec3 H = normalize(V + L);
    float nh = max(dot(N, H), 0.0);
    float nv = max(dot(N, V), 0.02);
    float nl = max(dot(N, L), 0.02);
    float vh = max(dot(V, H), 0.0);
    float a = rough * rough;
    float a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * d * d);
    float gv = nl * sqrt(nv * nv * (1.0 - a2) + a2);
    float gl = nv * sqrt(nl * nl * (1.0 - a2) + a2);
    float vis = 0.5 / max(gv + gl, 1e-3);
    float F = f0 + (1.0 - f0) * exp2((-5.55473 * vh - 6.98316) * vh);
    return F * min(D * vis, 60.0);
}
""" + ACES_BODY + """
void main() {
    vec4 tex = vec4(1.0);
    if (uMode != 5 && uMode != 9) {
        tex = texture(uTex, vUVL);
    }
    if (uMode == 2 && tex.a < 0.5) discard;

    vec3 N = normalize(vNrm);
    float foliage = vPrm.z;
    if (!gl_FrontFacing && foliage == 0.0) N = -N;

    vec3 albedo;
    float rough;
    vec2 nxy = vec2(0.0);

    if (uMode == 5) {
        vec2 uvw = vUVL.xy;
        float w0 = vCol.a, w1 = vPrm.x, w2 = vPrm.y;
        float w3 = max(1.0 - w0 - w1 - w2, 0.0);
        vec3 u0 = vec3(uvw / uTerrainT.x, uTerrainL.x);
        vec3 u1 = vec3(uvw / uTerrainT.y, uTerrainL.y);
        vec3 u2 = vec3(uvw / uTerrainT.z, uTerrainL.z);
        vec3 u3 = vec3(uvw / uTerrainT.w, uTerrainL.w);
        vec4 t0 = texture(uTex, u0);
        vec4 t1 = texture(uTex, u1);
        vec4 t2 = texture(uTex, u2);
        vec4 t3 = texture(uTex, u3);
        vec4 acc = t0 * w0 + t1 * w1 + t2 * w2 + t3 * w3;
        nxy = (texture(uNrm, u0).rg * w0 + texture(uNrm, u1).rg * w1 +
               texture(uNrm, u2).rg * w2 + texture(uNrm, u3).rg * w3) * 2.0 - 1.0;
        albedo = vCol.rgb * acc.rgb;
        rough = acc.a;
        float grassy = smoothstep(1.10, 1.40, albedo.g / max(albedo.r, 0.02));
        albedo *= mix(1.0, 0.80, grassy);
        if (grassy > 0.0) {
            vec2 gp = vWorld.xz;
            float gw = sin(dot(gp, vec2(0.16, 0.05))) + 0.55 * sin(dot(gp, vec2(0.07, -0.11)) + 1.7);
            albedo *= 1.0 + grassy * gw * 0.06;
        }
    } else if (uMode == 9) {
        albedo = vCol.rgb;
        rough = 0.95;
    } else {
        albedo = vCol.rgb * tex.rgb;
        rough = (uMode == 0) ? vPrm.x * tex.a : vPrm.x * 0.85;
        nxy = texture(uNrm, vUVL).rg * 2.0 - 1.0;
    }

    vec3 toCam = uCam - vWorld;
    float dist = length(toCam);
    vec3 V = toCam / max(dist, 1e-4);
    if (uMode != 9 && dist < 55.0) {
        N = perturb(N, nxy * (uMode == 5 ? 0.75 : 0.95), (uMode == 5) ? vUVL.xy / uTerrainT.x : vUVL.xy);
    }

    float emis = (uMode == 5 || uMode == 9) ? 0.0 : vPrm.y;
    vec3 col;

    if (uMode == 6) {
        col = albedo * mix(uHemiGround, uHemiSky, 0.5) * 0.11 + vec3(0.004, 0.002, 0.003);
    } else if (emis > 0.995) {
        col = mix(albedo, vec3(1.0, 0.85, 0.55), 0.35) * 1.65;
    } else {
        rough = max(rough, 0.22);
        bool spec = (uMode == 0) && (rough < 0.75);
        vec3 Ld = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5);
        vec3 Ls = vec3(0.0);

        float ndl = dot(N, uSunDir);
        float wrap = (foliage > 0.0 || uMode == 9) ? 0.45 : 0.0;
        float cel = smoothstep(-0.02 - wrap, 0.07 - wrap, ndl) * (0.45 + 0.30 * clamp(ndl, 0.0, 1.0));
        float sh = shadowAt(vShadow);
        float shc = smoothstep(0.35, 0.65, sh);

        Ld *= vec3(0.92, 0.86, 1.04);
        Ld += uSunCol * (cel * shc);
        if (spec && ndl > 0.0) {
            Ls += uSunCol * (specGGX(N, V, uSunDir, rough, 0.04) * (ndl * sh));
        }
        if (foliage > 0.0 || uMode == 9) {
            float back = pow(max(dot(-V, uSunDir), 0.0), 4.0);
            Ld += uSunCol * (back * (uMode == 9 ? 0.35 : 0.85) * shc);
        }

        // warm point lights (kept so the uniform block matches shaders.h exactly)
        for (int i = 0; i < 2; ++i) {
            vec3 dl = uPLPos[i].xyz - vWorld;
            float d2 = dot(dl, dl);
            float cutoff = uPLPos[i].w;
            if (d2 < cutoff * cutoff) {
                float d = sqrt(d2);
                vec3 l = dl / max(d, 1e-4);
                float r = d / cutoff;
                float fall = clamp(1.0 - r * r * r * r, 0.0, 1.0);
                float att = fall * fall / max(d * d, 1.0);
                float nl = max(dot(N, l), 0.0);
                if (foliage > 0.0) nl = nl * 0.6 + 0.4;
                nl = smoothstep(0.0, 0.15, nl) * 0.7;
                Ld += uPLCol[i] * (att * nl);
            }
        }

        col = albedo * Ld * (1.0 / PI) + Ls;
        col += albedo * (emis * 4.0);

        if (uMode != 5) {
            float rim = pow(1.0 - max(dot(N, V), 0.0), 4.0) * smoothstep(-0.4, 0.3, dot(N, uSunDir));
            col += uSunCol * albedo * (rim * 0.35);
        }
    }

    float hz = smoothstep(uHaze.x, uHaze.y, dist);
    if (hz > 0.0) {
        float sv = pow(max(dot(-V, uSkySunDir), 0.0), 6.0);
        col = mix(col, mix(uFogCol, uFogSunCol, sv), hz);
    }
    oColor = vec4(finalizeColor(col), 1.0);
}"""

GLOW_VS = """#version 330
in vec3 aPos;
in vec2 aCorner;
in float aSize;
in vec4 aColor;
uniform mat4 uVP;
uniform vec3 uCam;
uniform vec3 uRight;
uniform vec3 uUp;
out vec2 vUV;
out vec3 vCol;
void main() {
    vec3 p = aPos;
    if (aSize > 0.0) {
        vec3 toCam = uCam - p;
        float dist = length(toCam);
        p += (toCam / max(dist, 1e-4)) * min(0.38, dist * 0.5);
        p += (uRight * aCorner.x + uUp * aCorner.y) * aSize;
    }
    vCol = aColor.rgb * aColor.a;
    vUV = aCorner;
    gl_Position = uVP * vec4(p, 1.0);
}"""

GLOW_FS = """#version 330
in vec2 vUV;
in vec3 vCol;
out vec4 oColor;
void main() {
    float r2 = dot(vUV, vUV);
    float a = max(1.0 - r2, 0.0);
    a = a * a * (0.35 + 0.65 * a);
    oColor = vec4(vCol * a, 0.0);
}"""


# ==========================================================================
# camera utils
# ==========================================================================

def look_at(eye, target, up=(0.0, 1.0, 0.0)):
    eye = np.asarray(eye, dtype=np.float64)
    target = np.asarray(target, dtype=np.float64)
    up = np.asarray(up, dtype=np.float64)
    f = target - eye
    f /= np.linalg.norm(f)
    s = np.cross(f, up)
    s /= np.linalg.norm(s)
    u = np.cross(s, f)
    M = np.eye(4, dtype=np.float64)
    M[0, :3], M[1, :3], M[2, :3] = s, u, -f
    M[:3, 3] = -M[:3, :3] @ eye
    return M, s, u, f


def perspective(fov_deg, aspect, near, far):
    t = 1.0 / math.tan(math.radians(fov_deg) * 0.5)
    M = np.zeros((4, 4), dtype=np.float64)
    M[0, 0] = t / aspect
    M[1, 1] = t
    M[2, 2] = (far + near) / (near - far)
    M[2, 3] = (2.0 * far * near) / (near - far)
    M[3, 2] = -1.0
    return M


def ortho(l, r, b, t, n, f):
    M = np.eye(4, dtype=np.float64)
    M[0, 0] = 2.0 / (r - l)
    M[1, 1] = 2.0 / (t - b)
    M[2, 2] = -2.0 / (f - n)
    M[0, 3] = -(r + l) / (r - l)
    M[1, 3] = -(t + b) / (t - b)
    M[2, 3] = -(f + n) / (f - n)
    return M


def rot_y(yaw):
    c, s = math.cos(yaw), math.sin(yaw)
    return np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]], dtype=np.float32)


# ==========================================================================
# meadow terrain under the tree
# ==========================================================================

def terrain_height(x, z):
    """A flat yard around the tree, gentle hills further out, a soft rise behind (-Z)."""
    d = math.hypot(x, z)
    flat = np.clip((d - 12.0) / 16.0, 0.0, 1.0)
    flat = flat * flat * (3.0 - 2.0 * flat)
    hill = (math.sin(x * 0.05 + 0.6) * math.cos(z * 0.045 - 0.4) * 3.2
            + math.sin(x * 0.11 - z * 0.07) * 0.9)
    rise = max(0.0, (-z - 12.0) * 0.14)
    return (hill + rise) * flat


def build_terrain_batch(layer_map):
    N, SPAN = 110, 75.0
    xs = np.linspace(-SPAN, SPAN, N)
    zs = np.linspace(-SPAN, SPAN, N)
    X, Z = np.meshgrid(xs, zs)
    pos = np.zeros((N, N, 3), dtype=np.float32)
    for j in range(N):
        for i in range(N):
            pos[j, i] = (float(X[j, i]), terrain_height(float(X[j, i]), float(Z[j, i])), float(Z[j, i]))

    nrm = np.zeros_like(pos)
    dx = np.roll(pos, -1, axis=1) - np.roll(pos, 1, axis=1)
    dz = np.roll(pos, -1, axis=0) - np.roll(pos, 1, axis=0)
    nrm = np.cross(dz, dx)
    nrm /= np.maximum(np.linalg.norm(nrm, axis=-1, keepdims=True), 1e-6)

    n_verts = N * N
    vdata = np.zeros(n_verts, dtype=[
        ("p", "f4", 3), ("n", "f4", 4), ("c", "f4", 4), ("uv", "f4", 2), ("prm", "f4", 4)
    ])
    vdata["p"] = pos.reshape(-1, 3)
    vdata["n"][:, :3] = nrm.reshape(-1, 3)
    vdata["n"][:, 3] = 0.0
    vdata["uv"] = pos[:, :, [0, 2]].reshape(-1, 2)

    for iv in range(n_verts):
        x, y, z = vdata["p"][iv]
        # a worn bare-earth patch right under the trunk
        bare = float(np.clip(1.0 - (math.hypot(x, z) - 1.3) / 2.4, 0.0, 1.0)) * 0.85
        noise_v = 0.5 + 0.5 * math.sin(x * 0.19 + z * 0.17)
        w0 = (1.0 - bare) * (0.72 + 0.22 * noise_v)
        w1 = bare
        c_rgb = np.array([0.86, 1.10, 0.50], np.float32) * (1.0 - bare) + np.array([1.02, 0.94, 0.78], np.float32) * bare
        vdata["c"][iv] = (c_rgb[0], c_rgb[1], c_rgb[2], w0)
        vdata["prm"][iv] = (w1, 0.0, 0.0, 0.0)

    tris = []
    for j in range(N - 1):
        for i in range(N - 1):
            a = j * N + i
            b, c, d = a + 1, a + N, a + N + 1
            tris.extend([a, c, b, b, c, d])
    return vdata, np.array(tris, dtype=np.uint32)


# ==========================================================================
# main
# ==========================================================================

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--scene", default="bpy_scene.npz")
    parser.add_argument("--outdir", default="renders")
    parser.add_argument("--grove", action="store_true", help="Frame the birch lineup instead of a single oak")
    args = parser.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    print("[1/5] Generating Ashfall painted surface & vegetation textures...")
    layers = {}
    S = common.LAYER_SIZE
    layers["flat"] = common.Layer(
        "flat", np.ones((S, S, 3), dtype=np.float32), np.ones((S, S), dtype=np.float32),
        normal=np.zeros((S, S, 2), dtype=np.float32), cutout=False)
    for name in ("ground_grass", "path_dirt", "bark_oak", "bark_pine", "stone_wall"):
        layers[name] = ss.RECIPES[name]()
    veg_meshes, veg_layers = sv.build_vegetation()
    layers.update(veg_layers)
    veg_by_name = {m.name: m for m in veg_meshes}
    lush_blades = glush.build()

    layer_names = list(layers.keys())
    layer_map = {n: i for i, n in enumerate(layer_names)}

    print("[2/5] Loading Blender (bpy) tree geometry archive...")
    with np.load(args.scene, allow_pickle=True) as npz:
        bpy_objects = npz["objects"]

    opaque_v, opaque_i, cutout_v, cutout_i, blade_v, blade_i = [], [], [], [], [], []

    def append_batch(v_list, i_list, vdata, idx):
        offset = sum(len(x) for x in v_list)
        v_list.append(vdata)
        i_list.append(idx + offset)

    for rec in bpy_objects:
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
        idx = np.arange(n_v, dtype=np.uint32)
        if layers[lname].cutout:
            append_batch(cutout_v, cutout_i, vdata, idx)
        else:
            append_batch(opaque_v, opaque_i, vdata, idx)

    print("[3/5] Adding background pines, bushes, ferns & lush grass...")
    # a small backdrop of ordinary Ashfall trees, kept clear of the hero oak
    backdrop = [
        ("pine_0", (-13.0, -9.5), 0.4, 1.05, (1.0, 1.0, 1.0)),
        ("pine_1", (12.5, -11.0), 1.3, 1.15, (1.0, 1.0, 1.0)),
        ("oak_0", (-11.5, 6.0), 0.8, 0.85, (0.94, 1.02, 0.80)),
        ("oak_2", (12.0, 5.5), 2.2, 0.92, (1.05, 0.96, 0.72)),
        ("bush_0", (-4.8, 3.6), 0.2, 1.0),
        ("bush_1", (4.6, 3.9), 1.6, 0.95),
        ("fern_0", (-3.4, 3.2), 0.5, 1.0),
        ("fern_1", (3.6, 3.4), 1.9, 1.0),
    ]

    if args.grove:
        # Keep background trees clear of the lineup's silhouette.
        backdrop = [("pine_0", (-16.0, -11.0), 0.4, 0.80),
                    ("pine_1", (14.0, -11.5), 1.3, 0.82)]

    def mesh_to_vdata(mesh, xform=None, tint=(1.0, 1.0, 1.0), force_outline=None):
        v, idx = mesh.merged()
        n_v = len(v)
        pos = v["p"].astype(np.float32)
        nrm = (v["n"][:, :3].astype(np.float32)) / 127.0
        out_w = (v["n"][:, 3].astype(np.float32)) / 127.0
        if force_outline is not None:
            out_w[:] = force_outline
        if xform is not None:
            R, T, S_s = xform
            pos = (pos * S_s) @ R.T + T
            nrm = nrm @ R.T
            nrm /= np.maximum(np.linalg.norm(nrm, axis=-1, keepdims=True), 1e-6)
        lay_indices = np.array([layer_map.get(n, layer_map["flat"]) for n in mesh.layers], dtype=np.float32)
        vd = np.zeros(n_v, dtype=[
            ("p", "f4", 3), ("n", "f4", 4), ("c", "f4", 4), ("uv", "f4", 2), ("prm", "f4", 4)
        ])
        vd["p"] = pos
        vd["n"][:, :3] = nrm
        vd["n"][:, 3] = out_w
        vd["c"][:, :3] = (v["c"][:, :3].astype(np.float32) / 255.0) * np.asarray(tint, np.float32)[None, :]
        vd["c"][:, 3] = v["c"][:, 3].astype(np.float32) / 255.0
        vd["uv"] = v["uv"].astype(np.float32)
        lay_col = lay_indices[v["layer"]] / 255.0
        vd["prm"] = np.column_stack([
            lay_col,
            v["rough"].astype(np.float32) / 255.0,
            v["emis"].astype(np.float32) / 255.0,
            v["wind"].astype(np.float32) / 255.0,
        ])
        return vd, idx.astype(np.uint32)

    def split_and_append_veg(mesh, xform, tint=(1.0, 1.0, 1.0)):
        vd, idxs = mesh_to_vdata(mesh, xform=xform, tint=tint)
        tris = idxs.reshape(-1, 3)
        tri_layers = (vd["prm"][tris[:, 0], 0] * 255.0 + 0.5).astype(np.int64)
        is_cut = np.array([layers[layer_names[l]].cutout for l in tri_layers], dtype=bool)
        if np.any(~is_cut):
            vd_o = vd.copy()
            vd_o["n"][:, 3] = 1.0
            append_batch(opaque_v, opaque_i, vd_o, tris[~is_cut].reshape(-1))
        if np.any(is_cut):
            vd_c = vd.copy()
            vd_c["n"][:, 3] = 0.0
            append_batch(cutout_v, cutout_i, vd_c, tris[is_cut].reshape(-1))

    for entry in backdrop:
        name, (tx, tz), tyaw, tscale = entry[0], entry[1], entry[2], entry[3]
        tint = entry[4] if len(entry) > 4 else (1.0, 1.0, 1.0)
        tm = veg_by_name[name]
        ty = terrain_height(tx, tz)
        split_and_append_veg(tm, (rot_y(tyaw), np.array([tx, ty, tz], np.float32), tscale), tint=tint)

    rng = np.random.default_rng(2027)
    for _ in range(1400):
        gx, gz = rng.uniform(-24.0, 24.0), rng.uniform(-20.0, 20.0)
        if math.hypot(gx, gz) < 2.0:  # keep the bare earth patch clear
            continue
        gy = terrain_height(gx, gz)
        gm = lush_blades[int(rng.integers(0, len(lush_blades)))]
        gyaw = rng.uniform(0.0, 2.0 * math.pi)
        gscale = rng.uniform(0.7, 1.15) * (0.68 if args.grove else 1.0)
        gtint = (rng.uniform(0.92, 1.06), rng.uniform(0.95, 1.08), rng.uniform(0.86, 1.02))
        if args.grove:
            gtint = tuple(t * gain for t, gain in zip(gtint, (0.82, 0.88, 0.93)))
        vd, idxs = mesh_to_vdata(
            gm, xform=(rot_y(gyaw), np.array([gx, gy, gz], np.float32), gscale),
            tint=gtint, force_outline=0.0)
        append_batch(blade_v, blade_i, vd, idxs)

    opaque_vdata = np.concatenate(opaque_v, axis=0)
    opaque_idata = np.concatenate(opaque_i, axis=0)
    cutout_vdata = np.concatenate(cutout_v, axis=0)
    cutout_idata = np.concatenate(cutout_i, axis=0)
    blade_vdata = np.concatenate(blade_v, axis=0)
    blade_idata = np.concatenate(blade_i, axis=0)
    terr_vdata, terr_idata = build_terrain_batch(layer_map)
    if args.grove:
        terr_vdata["c"][:, :3] *= (0.82, 0.86, 0.96)
    print(f"    Opaque tris : {len(opaque_idata) // 3:,}")
    print(f"    Cutout tris : {len(cutout_idata) // 3:,}")
    print(f"    Blade tris  : {len(blade_idata) // 3:,}")
    print(f"    Terrain tris: {len(terr_idata) // 3:,}")

    print("[4/5] Initializing headless OpenGL (EGL) & uploading texture arrays + painted skies...")
    try:
        ctx = moderngl.create_standalone_context(backend="egl")
    except Exception:
        ctx = moderngl.create_standalone_context()

    prog_shadow = ctx.program(vertex_shader=SHADOW_VS, fragment_shader=SHADOW_FS)
    prog_sky = ctx.program(vertex_shader=SKY_VS, fragment_shader=SKY_FS)
    prog_lit = ctx.program(vertex_shader=LIT_VS, fragment_shader=LIT_FS)
    prog_glow = ctx.program(vertex_shader=GLOW_VS, fragment_shader=GLOW_FS)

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

    skies_gpu = {}
    for sky_style in ("day", "dusk"):
        rgb, sun_vec, st = ssky.paint_sky(sky_style)
        lin = ssky.srgb_to_linear(rgb)
        lum = lin[: ssky.H // 2] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
        ref = float(np.percentile(lum, 99.5))
        lin = lin * (0.8 / max(ref, 1e-4)) if ref > 0.8 else lin
        lin = np.clip(lin, 0.0, 1.0).astype(np.float32)
        zen = lin[: ssky.H // 6].reshape(-1, 3).mean(0)
        hor = lin[int(ssky.H * 0.44): ssky.H // 2].reshape(-1, 3).mean(0)
        sun_az = math.atan2(float(sun_vec[2]), float(sun_vec[0]))
        sun_el = math.asin(float(sun_vec[1]))
        sky_tex = ctx.texture((ssky.W, ssky.H), 3, data=np.ascontiguousarray(lin).tobytes(), dtype="f4")
        sky_tex.filter = (moderngl.LINEAR, moderngl.LINEAR)
        sky_tex.repeat_x = True
        sky_tex.repeat_y = False
        skies_gpu[sky_style] = {"tex": sky_tex, "zenith": zen, "horizon": hor,
                                "sun_az": sun_az, "sun_el": sun_el}

    def make_lit_vao(vdata, idata):
        vbo = ctx.buffer(vdata.tobytes())
        ibo = ctx.buffer(idata.tobytes())
        vao_lit = ctx.vertex_array(
            prog_lit, [(vbo, "3f 4f 4f 2f 4f", "aPos", "aNrm", "aCol", "aUV", "aPrm")], ibo)
        vao_sh = ctx.vertex_array(
            prog_shadow, [(vbo, "3f 16x 16x 2f 4f", "aPos", "aUV", "aPrm")], ibo)
        return vao_lit, vao_sh

    vao_opaque, sh_opaque = make_lit_vao(opaque_vdata, opaque_idata)
    vao_cutout, sh_cutout = make_lit_vao(cutout_vdata, cutout_idata)
    vao_blade, _ = make_lit_vao(blade_vdata, blade_idata)
    vao_terr, sh_terr = make_lit_vao(terr_vdata, terr_idata)

    sky_quad = ctx.buffer(np.array([-1, -1, 3, -1, -1, 3], dtype="f4").tobytes())
    vao_sky = ctx.vertex_array(prog_sky, [(sky_quad, "2f", "aPos")])

    # no lanterns in this scene: two tiny far-off glows only, for the dusk mood
    glow_points = [
        ((-9.5, 1.8, -14.0), (1.0, 0.72, 0.38), 0.0, 0.0),
        ((9.0, 1.6, -15.0), (1.0, 0.72, 0.38), 0.0, 0.0),
    ]
    glow_v, glow_i = [], []
    corners = [(-1.0, -1.0), (1.0, -1.0), (1.0, 1.0), (-1.0, 1.0)]
    for gi, (gpos, gcol, gsize, gint) in enumerate(glow_points):
        b_idx = gi * 4
        for cx, cy in corners:
            glow_v.append((gpos[0], gpos[1], gpos[2], cx, cy, gsize, gcol[0], gcol[1], gcol[2], gint))
        glow_i.extend([b_idx, b_idx + 1, b_idx + 2, b_idx, b_idx + 2, b_idx + 3])
    vao_glow = ctx.vertex_array(
        prog_glow,
        [(ctx.buffer(np.array(glow_v, dtype="f4").tobytes()), "3f 2f 1f 4f", "aPos", "aCorner", "aSize", "aColor")],
        ctx.buffer(np.array(glow_i, dtype="u4").tobytes()),
    )

    SH_SIZE = 2048
    sh_depth = ctx.depth_texture((SH_SIZE, SH_SIZE))
    sh_depth.filter = (moderngl.LINEAR, moderngl.LINEAR)
    sh_depth.repeat_x = sh_depth.repeat_y = False
    sh_fbo = ctx.framebuffer(depth_attachment=sh_depth)

    def render_shot(filename, eye, target, fov=46.0, mode="day", w_out=1920, h_out=1080):
        W, H = w_out * 2, h_out * 2
        fbo = ctx.simple_framebuffer((W, H), samples=0)

        sky_info = skies_gpu["day" if mode == "day" else "dusk"]
        if mode == "day":
            sun_az = math.radians(52.0)
            sun_el = math.radians(40.0)
            sky_lift = math.radians(4.0)
            sky_scale = 1.0
            sky_sat = 1.65
            sun_col = np.array([1.0, 0.90, 0.74], np.float32) * 3.85
            ambient_sky = 0.95
            ambient_ground = 0.42
            ground_bounce = np.array([0.22, 0.24, 0.14], np.float32)
            exposure = 1.25
            grade = (1.04, 1.00, 0.88)
            fog_tint = np.array([1.0, 1.0, 1.0], np.float32)
            if args.grove:
                # Warm front light and a brighter neutral bounce keep paper bark and leaf edges legible.
                sun_az, sun_el = math.radians(122.0), math.radians(38.0)
                sun_col = np.array([1.0, 0.95, 0.82], np.float32) * 3.2
                sky_sat = 1.26
                ambient_sky, ambient_ground = 1.18, 0.65
                ground_bounce = np.array([0.31, 0.33, 0.28], np.float32)
                grade = (1.04, 1.01, 0.97)
        else:
            sun_az = math.radians(125.0)
            sun_el = math.radians(24.0)
            sky_lift = math.radians(6.0)
            sky_scale = 1.22
            sky_sat = 1.30
            sun_col = np.array([1.0, 0.64, 0.34], np.float32) * 3.35
            ambient_sky = 1.15
            ambient_ground = 0.48
            ground_bounce = np.array([0.16, 0.12, 0.09], np.float32)
            exposure = 1.42
            grade = (1.02, 1.00, 0.96)
            fog_tint = np.array([1.0, 0.95, 0.90], np.float32)

        sun_dir = np.array([
            math.cos(sun_az) * math.cos(sun_el),
            math.sin(sun_el),
            math.cos(sun_el) * math.sin(sun_az)], dtype=np.float32)
        sky_sun_dir = np.array([
            math.cos(sun_az) * math.cos(sun_el + sky_lift),
            math.sin(sun_el + sky_lift),
            math.cos(sun_el + sky_lift) * math.sin(sun_az)], dtype=np.float32)

        zen, hor = sky_info["zenith"], sky_info["horizon"]
        sky_avg = (zen * 0.6 + hor * 0.4) * sky_scale
        hemi_sky = sky_avg * (ambient_sky * math.pi)
        hemi_ground = ground_bounce * (ambient_ground * math.pi)
        fog_col = hor * fog_tint * sky_scale
        l_fog = float(fog_col @ np.array([0.2126, 0.7152, 0.0722], np.float32))
        fog_col = np.maximum(l_fog + (fog_col - l_fog) * sky_sat, 0.0)
        fog_sun_col = fog_col * np.array([1.7, 1.2, 0.8], np.float32)
        sun_disc = sun_col * (1.6 / max(1.0, float(sun_col.max())))

        # 1. Shadow pass (the oak gets a much tighter shadow frustum than the village scene)
        sh_half = 11.0
        view_light, _, _, _ = look_at(sun_dir * 60.0, (0.0, 3.0, 0.0), (0.0, 1.0, 0.0))
        proj_light = ortho(-sh_half, sh_half, -sh_half, sh_half, 5.0, 130.0)
        light_vp = proj_light @ view_light
        bias_mat = np.array([
            [0.5, 0.0, 0.0, 0.5],
            [0.0, 0.5, 0.0, 0.5],
            [0.0, 0.0, 0.5, 0.5],
            [0.0, 0.0, 0.0, 1.0]], dtype=np.float64)
        shadow_vp = bias_mat @ light_vp

        sh_fbo.use()
        ctx.viewport = (0, 0, SH_SIZE, SH_SIZE)
        sh_fbo.clear(depth=1.0)
        ctx.enable(moderngl.DEPTH_TEST)
        ctx.enable(moderngl.CULL_FACE)
        ctx.cull_face = "back"
        tex_arr.use(0)
        prog_shadow["uTex"].value = 0
        prog_shadow["uLightVP"].write(light_vp.T.astype("f4").tobytes())
        prog_shadow["uOff"].value = (0.0, 0.0, 0.0)
        prog_shadow["uCutout"].value = 0
        sh_opaque.render()
        sh_terr.render()
        ctx.disable(moderngl.CULL_FACE)
        prog_shadow["uCutout"].value = 1
        sh_cutout.render()

        # 2. Main scene pass
        fbo.use()
        ctx.viewport = (0, 0, W, H)
        fbo.clear(0.04, 0.04, 0.05, 1.0, depth=1.0)

        V_mat, cam_right, cam_up, _ = look_at(eye, target, (0.0, 1.0, 0.0))
        P_mat = perspective(fov, W / H, 0.15, 260.0)
        VP_mat = P_mat @ V_mat
        inv_VP = np.linalg.inv(VP_mat)

        ctx.disable(moderngl.DEPTH_TEST)
        ctx.disable(moderngl.CULL_FACE)
        sky_info["tex"].use(3)
        prog_sky["uSky"].value = 3
        prog_sky["uInvVP"].write(inv_VP.T.astype("f4").tobytes())
        prog_sky["uCam"].value = tuple(eye)
        prog_sky["uSkyRot"].value = float((sky_info["sun_az"] - sun_az) / (2.0 * math.pi))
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
        prog_lit["uPLPos"].value = [(-9.5, 1.8, -14.0, 0.0), (9.0, 1.6, -15.0, 0.0)]
        prog_lit["uPLCol"].value = [(0.0, 0.0, 0.0), (0.0, 0.0, 0.0)]
        prog_lit["uFogCol"].value = tuple(fog_col)
        prog_lit["uFogSunCol"].value = tuple(fog_sun_col)
        prog_lit["uHaze"].value = (55.0, 145.0, 35.0, 50.0)
        prog_lit["uTerrainL"].value = (
            float(layer_map["ground_grass"]),
            float(layer_map["path_dirt"]),
            float(layer_map["stone_wall"]),
            float(layer_map["ground_grass"]))
        prog_lit["uTerrainT"].value = (2.4, 2.8, 1.8, 2.4)
        prog_lit["uExposure"].value = float(exposure)
        prog_lit["uGrade"].value = tuple(grade)
        prog_lit["uInvRes"].value = (1.0 / W, 1.0 / H)

        # A. opaque (bark, terrain-independent): flat lighting
        ctx.enable(moderngl.CULL_FACE)
        ctx.cull_face = "back"
        prog_lit["uMode"].value = 0
        prog_lit["uOutline"].value = 0.0
        vao_opaque.render()

        # B. terrain
        prog_lit["uMode"].value = 5
        prog_lit["uOutline"].value = 0.0
        vao_terr.render()

        # C. inverted-hull ink outlines on bark & backdrop trunks
        ctx.cull_face = "front"
        prog_lit["uMode"].value = 6
        prog_lit["uOutline"].value = 0.00105
        vao_opaque.render()
        ctx.cull_face = "back"
        prog_lit["uOutline"].value = 0.0

        # D. two-sided cutout foliage (the oak's leaves + interior mass + grass blades)
        ctx.disable(moderngl.CULL_FACE)
        prog_lit["uMode"].value = 9
        vao_blade.render()
        prog_lit["uMode"].value = 2
        vao_cutout.render()

        raw = fbo.read(components=3)
        img = Image.frombytes("RGB", (W, H), raw).transpose(Image.FLIP_TOP_BOTTOM)
        img = img.resize((w_out, h_out), Image.LANCZOS)
        out_file = os.path.join(args.outdir, filename)
        img.save(out_file)
        print(f"  -> Saved {out_file} ({w_out}x{h_out})")
        fbo.release()
        return img

    print("[5/5] Rendering tree showcase camera angles...")
    if args.grove:
        render_shot("birch_grove.png", eye=(2.1, 4.6, 18.3), target=(-0.55, 4.5, 0), fov=37)
        render_shot("birch_grove_dusk.png", eye=(-2.5, 3.5, 18.5), target=(-0.4, 4.3, 0),
                    fov=37, mode="dusk")
        render_shot("birch_bark_detail.png", eye=(-7.8, 1.9, 4.6), target=(-4.85, 2.5, 0), fov=38)
        render_shot("birch_leaf_detail.png", eye=(-8.6, 5.1, 6.1), target=(-4.8, 4.8, 0), fov=36)
        return

    # 1. hero beauty shot, sunlit from the front-left (shows leaf detail + trunk character)
    img_day = render_shot("tree_hero_day.png", eye=(-7.6, 3.2, 11.4), target=(-0.2, 4.1, 0.0),
                          fov=44.0, mode="day")
    # 2. warm dusk silhouette from the front-right (translucent leaf backfire, long shadows)
    img_dusk = render_shot("tree_hero_dusk.png", eye=(8.6, 2.6, 10.8), target=(0.1, 3.9, 0.0),
                           fov=44.0, mode="dusk")
    # 3. canopy close-up: individual leaves, creases, autumn accents
    img_canopy = render_shot("tree_canopy_closeup.png", eye=(-3.2, 4.6, 5.8), target=(0.6, 5.6, 0.3),
                             fov=42.0, mode="day")
    # 4. low-angle trunk character shot (roots, buttresses, bark)
    img_trunk = render_shot("tree_trunk_lowangle.png", eye=(-3.4, 0.9, 4.6), target=(-0.1, 3.4, -0.2),
                            fov=46.0, mode="day")

    quad = Image.new("RGB", (1920, 1080))
    for idx_q, im in enumerate((img_day, img_dusk, img_canopy, img_trunk)):
        thumb = im.resize((960, 540), Image.LANCZOS)
        quad.paste(thumb, ((idx_q % 2) * 960, (idx_q // 2) * 540))
    quad_path = os.path.join(args.outdir, "tree_showcase_sheet.png")
    quad.save(quad_path)
    print(f"  -> Saved 2x2 showcase sheet {quad_path}")


if __name__ == "__main__":
    main()

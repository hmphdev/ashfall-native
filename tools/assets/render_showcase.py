#!/usr/bin/env python3
"""
render_showcase.py
==================
Renders the `bpy`-generated Ashfall 3D House (`bpy_scene.npz`) surrounded by
Ashfall's authentic village environment (terrain splatting, cobblestone path,
procedural oak/pine trees, bushes, ferns, knee-high grass blades, barrels,
crates, market basket, and painted anime sky dome) using Ashfall's exact GLSL
cel-shading, normal-mapping, 4-tap PCF shadow mapping, inverted-hull ink
outlines, additive warm window/lantern halos, and ACES tonemapping.
"""

import argparse
import ctypes
import math
import os
import sys

import moderngl
import numpy as np
from PIL import Image

import common
import stylized_surfaces as ss
import biome_surfaces as bs
import stylized_vegetation as sv
import stylized_sky as ssky
import props as sprops
import farkit as fk
import grass_lush as glush


# ==============================================================================
# 1. GLSL SHADERS (Direct port of app/src/main/cpp/engine/shaders.h)
# ==============================================================================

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
}
"""

SHADOW_FS = """#version 330
in vec3 vUVL;
uniform sampler2DArray uTex;
uniform int uCutout;
void main() {
    if (uCutout == 1 && texture(uTex, vUVL).a < 0.5) discard;
}
"""

SKY_VS = """#version 330
in vec2 aPos;
out vec2 vNDC;
void main() {
    vNDC = aPos;
    gl_Position = vec4(aPos, 0.9999, 1.0);
}
"""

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
}

void main() {
    vec4 wp = uInvVP * vec4(vNDC, 1.0, 1.0);
    vec3 d = normalize(wp.xyz / wp.w - uCam);
    float el0 = asin(clamp(d.y, -1.0, 1.0));
    float az = atan(d.z, d.x) * 0.15915494 + 0.5;
    float el = el0 - uSkyLift * cos(el0);
    // Equirect texture is linear RGB in 0..1
    vec3 col = texture(uSky, vec2(az + uSkyRot, 0.5 - el * 0.31830989)).rgb * uSkyScale;
    col = max(mix(vec3(dot(col, vec3(0.2126, 0.7152, 0.0722))), col, uSkySat), 0.0);
    float s = max(dot(d, uSkySunDir), 0.0);
    col += uSunDiscCol * (pow(s, 900.0) * 6.0 + pow(s, 60.0) * 0.35);
    float haze = 1.0 - smoothstep(-0.02, 0.22, d.y);
    col = mix(col, mix(uFogCol, uFogSunCol, pow(s, 6.0)), haze * haze * 0.9);
    oColor = vec4(finalizeColor(col), 1.0);
}
"""

LIT_VS = """#version 330
in vec3 aPos;
in vec4 aNrm;   // xyz = normal, w = outline weight (0..1)
in vec4 aCol;   // rgb = sRGB vertex color, a = metalness or terrain weight 0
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
    // sRGB -> linear (gamma 2 approximation matching shaders.h)
    vCol = vec4(aCol.rgb * aCol.rgb, aCol.a);
    vPrm = vec3(aPrm.y, aPrm.z, aPrm.w);
    gl_Position = uVP * vec4(wp, 1.0);
}
"""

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
uniform vec4 uHaze;      // x=hazeStart, y=hazeEnd, z=shStart, w=shEnd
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
}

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
        // Ink outline: dark warm version of the surface colour lit by ambient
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

        Ld *= vec3(0.92, 0.86, 1.04);  // anime shadows lean cool/violet
        Ld += uSunCol * (cel * shc);
        if (spec && ndl > 0.0) {
            Ls += uSunCol * (specGGX(N, V, uSunDir, rough, 0.04) * (ndl * sh));
        }
        if (foliage > 0.0 || uMode == 9) {
            float back = pow(max(dot(-V, uSunDir), 0.0), 4.0);
            Ld += uSunCol * (back * (uMode == 9 ? 0.35 : 0.85) * shc);
        }

        // Warm point lights (lanterns / windows)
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

        // Rim light from the sun side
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
}
"""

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
}
"""

GLOW_FS = """#version 330
in vec2 vUV;
in vec3 vCol;
out vec4 oColor;
void main() {
    float r2 = dot(vUV, vUV);
    float a = max(1.0 - r2, 0.0);
    a = a * a * (0.35 + 0.65 * a);
    oColor = vec4(vCol * a, 0.0);
}
"""


# ==============================================================================
# 2. MATRIX & CAMERA UTILITIES
# ==============================================================================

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


# ==============================================================================
# 3. WORLD & TERRAIN BUILDER AROUND THE BPY HOUSE
# ==============================================================================

def terrain_height(x, z):
    """Gentle rolling meadow hills behind the flat village yard around the house."""
    dist_yard = math.hypot(x, z - 1.0)
    flat = np.clip((dist_yard - 9.5) / 14.0, 0.0, 1.0)
    flat = flat * flat * (3.0 - 2.0 * flat)
    hill = (
        math.sin(x * 0.055 + 0.4) * math.cos(z * 0.048 - 0.3) * 3.8
        + math.sin(x * 0.12 - z * 0.09) * 1.1
    )
    # Rise gently behind the house (-Z) to frame the horizon like village.ppm
    back_rise = max(0.0, (-z - 10.0) * 0.16)
    return (hill + back_rise) * flat


def road_distance(x, z):
    """Distance to the curved village dirt/cobble road passing in front of the house (+Z)."""
    # Main village road runs roughly along Z = 8.2 + 1.4*sin(x*0.09), plus a path to the door (0, 3.2..8.2)
    z_road = 8.2 + 1.4 * math.sin(x * 0.085)
    d_main = abs(z - z_road) / 2.2
    # Branch path from road to front steps (x=0, z=3.2..8.2)
    t = np.clip((z - 3.2) / (z_road - 3.2), 0.0, 1.0)
    px = 0.0
    pz = 3.2 + t * (z_road - 3.2)
    d_branch = math.hypot(x - px, z - pz) / 1.35
    return min(d_main, d_branch)


def build_terrain_batch(layer_map):
    """Build the 4-layer splatted terrain mesh around the house."""
    N = 110
    SPAN = 75.0
    xs = np.linspace(-SPAN, SPAN, N)
    zs = np.linspace(-SPAN, SPAN, N)
    X, Z = np.meshgrid(xs, zs)
    pos = np.zeros((N, N, 3), dtype=np.float32)
    for j in range(N):
        for i in range(N):
            x, z = float(X[j, i]), float(Z[j, i])
            pos[j, i] = (x, terrain_height(x, z), z)

    # Compute smooth vertex normals
    nrm = np.zeros_like(pos)
    dx = np.roll(pos, -1, axis=1) - np.roll(pos, 1, axis=1)
    dz = np.roll(pos, -1, axis=0) - np.roll(pos, 1, axis=0)
    nrm = np.cross(dz, dx)
    nrm /= np.maximum(np.linalg.norm(nrm, axis=-1, keepdims=True), 1e-6)

    # Flatten into vertex buffer matching LIT_VS
    n_verts = N * N
    vdata = np.zeros(n_verts, dtype=[
        ("p", "f4", 3), ("n", "f4", 4), ("c", "f4", 4), ("uv", "f4", 2), ("prm", "f4", 4)
    ])
    vdata["p"] = pos.reshape(-1, 3)
    vdata["n"][:, :3] = nrm.reshape(-1, 3)
    vdata["n"][:, 3] = 0.0  # no outline on terrain
    vdata["uv"] = pos[:, :, [0, 2]].reshape(-1, 2)

    # Weights: w0=ground_savanna (tints to lush lime-green), w1=path_dirt, w2=stone_wall, w3=ground_grass
    for idx_v in range(n_verts):
        x, y, z = vdata["p"][idx_v]
        rd = road_distance(x, z)
        hd = max(abs(x) - 3.1, abs(z) - 2.9)  # distance to house plinth
        # Under/near house or road -> dirt & cobble
        w_dirt = float(np.clip(1.0 - smoothstep_scalar(0.65, 1.55, rd), 0.0, 1.0))
        w_dirt = max(w_dirt, float(np.clip(1.0 - smoothstep_scalar(0.0, 1.8, hd), 0.0, 1.0)) * 0.75)
        w_stone = float(np.clip(1.0 - smoothstep_scalar(0.25, 0.75, rd), 0.0, 1.0)) * 0.38
        rem = max(0.0, 1.0 - w_dirt - w_stone)
        noise_v = 0.5 + 0.5 * math.sin(x * 0.19 + z * 0.17)
        w0 = rem * (0.65 + 0.25 * noise_v)
        w1 = w_dirt
        w2 = w_stone
        # Tint: lush sunlit meadow green on grass, warm ochre on path
        grass_tint = np.array([0.88, 1.12, 0.52], dtype=np.float32)
        dirt_tint = np.array([1.05, 0.98, 0.84], dtype=np.float32)
        c_rgb = grass_tint * (1.0 - w_dirt) + dirt_tint * w_dirt
        vdata["c"][idx_v] = (c_rgb[0], c_rgb[1], c_rgb[2], w0)
        vdata["prm"][idx_v] = (w1, w2, 0.0, 0.0)

    tris = []
    for j in range(N - 1):
        for i in range(N - 1):
            a = j * N + i
            b = a + 1
            c = a + N
            d = c + 1
            tris.extend([a, c, b, b, c, d])

    return vdata, np.array(tris, dtype=np.uint32)


def smoothstep_scalar(e0, e1, x):
    t = np.clip((x - e0) / max(e1 - e0, 1e-6), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def mesh_to_vdata(mesh, layer_map, xform=None, tint=(1.0, 1.0, 1.0), force_outline=None):
    """Convert a `common.Mesh` (from props.py / stylized_vegetation.py / grass_lush.py) into LIT_VS arrays."""
    v, idx = mesh.merged()
    n_v = len(v)
    pos = v["p"].astype(np.float32)
    nrm = (v["n"][:, :3].astype(np.float32)) / 127.0
    out_w = (v["n"][:, 3].astype(np.float32)) / 127.0
    if force_outline is not None:
        out_w[:] = force_outline

    if xform is not None:
        R, T, S_scale = xform
        pos = (pos * S_scale) @ R.T + T
        nrm = nrm @ R.T
        nrm /= np.maximum(np.linalg.norm(nrm, axis=-1, keepdims=True), 1e-6)

    lay_indices = np.array([layer_map.get(name, layer_map["flat"]) for name in mesh.layers], dtype=np.float32)
    lay_col = lay_indices[v["layer"]]

    vdata = np.zeros(n_v, dtype=[
        ("p", "f4", 3), ("n", "f4", 4), ("c", "f4", 4), ("uv", "f4", 2), ("prm", "f4", 4)
    ])
    vdata["p"] = pos
    vdata["n"][:, :3] = nrm
    vdata["n"][:, 3] = out_w
    vdata["c"][:, :3] = (v["c"][:, :3].astype(np.float32) / 255.0) * np.asarray(tint, dtype=np.float32)[None, :]
    vdata["c"][:, 3] = v["c"][:, 3].astype(np.float32) / 255.0
    vdata["uv"] = v["uv"].astype(np.float32)
    vdata["prm"] = np.column_stack([
        lay_col / 255.0,
        v["rough"].astype(np.float32) / 255.0,
        v["emis"].astype(np.float32) / 255.0,
        v["wind"].astype(np.float32) / 255.0,
    ])
    return vdata, idx.astype(np.uint32)


def rot_y(yaw):
    c, s = math.cos(yaw), math.sin(yaw)
    return np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]], dtype=np.float32)


# ==============================================================================
# 4. MAIN RENDERING PIPELINE
# ==============================================================================

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--scene", default="bpy_scene.npz", help="Input .npz from blender_house.py")
    parser.add_argument("--outdir", default="renders", help="Output directory for PNG renders")
    args = parser.parse_args()

    os.makedirs(args.outdir, exist_ok=True)

    print("[1/5] Generating Ashfall painted surface & vegetation textures...")
    layers = {}
    # Flat white fallback
    S = common.LAYER_SIZE
    layers["flat"] = common.Layer(
        "flat",
        np.ones((S, S, 3), dtype=np.float32),
        np.ones((S, S), dtype=np.float32),
        normal=np.zeros((S, S, 2), dtype=np.float32),
        cutout=False,
    )
    layers["anime_white"] = layers["flat"]
    for name in ("plaster", "beam", "planks", "shingles", "stone_wall",
                 "ground_grass", "path_dirt", "bark_pine", "bark_oak", "linen", "leather"):
        layers[name] = ss.RECIPES[name]()
    b_layers = bs.biome_layers()
    layers["ground_savanna"] = b_layers["ground_savanna"]
    layers["mesa_rock"] = b_layers["mesa_rock"]
    layers["rock_cliff"] = ss.rock_cliff()
    layers["boulder"] = ss.stone_wall()
    layers["rock_set"] = ss.rock_cliff()

    veg_meshes, veg_layers = sv.build_vegetation()
    layers.update(veg_layers)
    veg_by_name = {m.name: m for m in veg_meshes}

    far_meshes, _ = fk.build()
    for m in far_meshes:
        veg_by_name[m.name] = m

    lush_blades = glush.build()
    prop_list = sprops.build([
        "prop_barrel", "prop_crate", "prop_produce_basket", "prop_cart",
        "prop_well", "prop_signpost", "prop_banner", "prop_chest"
    ])
    prop_by_name = {m.name: m for m in prop_list}

    layer_names = list(layers.keys())
    layer_map = {n: i for i, n in enumerate(layer_names)}

    print("[2/5] Loading Blender (bpy) house geometry archive...")
    with np.load(args.scene, allow_pickle=True) as npz:
        bpy_objects = npz["objects"]
        regions = "showcase" in npz and npz["showcase"].item() == "regions"

    opaque_v, opaque_i = [], []
    cutout_v, cutout_i = [], []
    blade_v, blade_i = [], []

    def append_batch(v_list, i_list, vdata, idx):
        offset = sum(len(x) for x in v_list)
        v_list.append(vdata)
        i_list.append(idx + offset)

    for rec in bpy_objects:
        pos = rec["pos"]
        nrm = rec["nrm"]
        uv = rec["uv"]
        col = rec["col"]
        lname = rec["layer"] if rec["layer"] in layer_map else "plaster"
        lid = layer_map[lname]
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
        vdata["prm"][:, 0] = lid / 255.0
        vdata["prm"][:, 1] = rec["rough"]
        vdata["prm"][:, 2] = rec["emissive"]
        vdata["prm"][:, 3] = rec["wind"]
        idx = np.arange(n_v, dtype=np.uint32)
        if layers[lname].cutout:
            append_batch(cutout_v, cutout_i, vdata, idx)
        else:
            append_batch(opaque_v, opaque_i, vdata, idx)

    print("[3/5] Scattering Ashfall village props, oaks, pines, bushes, ferns & lush grass blades...")
    # Place handcrafted Ashfall props around the house yard
    yard_props = [
        ("prop_barrel", (-3.35, 1.95), 0.4, 1.05),
        ("prop_barrel", (-3.85, 1.45), 1.7, 0.96),
        ("prop_crate",  (-3.55, 0.72), 0.25, 1.0),
        ("prop_produce_basket", (-2.95, 2.35), 0.8, 1.15),
        ("prop_produce_basket", (-3.25, 2.65), 2.1, 1.0),
        ("prop_barrel", (3.15, 2.25), 1.1, 1.02),
        ("prop_crate",  (3.45, 1.45), -0.4, 0.95),
        ("prop_cart",   (-5.45, 5.85), 0.55, 1.0),
        ("prop_signpost", (2.55, 6.25), -0.35, 1.0),
        ("prop_banner", (-4.85, 4.35), 0.2, 0.92),
        ("prop_chest",  (-2.25, 2.75), 0.15, 0.95),
    ]
    if regions:
        yard_props = [("prop_cart", (-5.4, 5.5), 0.58, 1.0),
                      ("prop_barrel", (-4.4, 2.2), 0.6, 0.88),
                      ("prop_crate", (2.75, 2.6), -0.36, 0.9)]
    for pname, (px, pz), pyaw, pscale in yard_props:
        pm = prop_by_name[pname]
        py = terrain_height(px, pz)
        vd, idxs = mesh_to_vdata(pm, layer_map, xform=(rot_y(pyaw), np.array([px, py, pz], np.float32), pscale))
        append_batch(opaque_v, opaque_i, vd, idxs)

    # Place boulders & rock sets framing the yard and hills
    rock_spots = [
        ("rock_set_far_0", (-6.8, 2.5), 0.4, 1.25),
        ("rock_set_far_1", (6.9, 3.2), 1.9, 1.35),
        ("boulder_far_0",  (-8.2, -3.5), 0.8, 1.5),
        ("boulder_far_0",  (8.4, -2.8), 2.4, 1.4),
        ("rock_set_far_0", (4.8, 5.8), 1.1, 0.95),
    ]
    for rname, (rx, rz), ryaw, rscale in ([] if regions else rock_spots):
        rm = veg_by_name[rname]
        ry = terrain_height(rx, rz)
        vd, idxs = mesh_to_vdata(rm, layer_map, xform=(rot_y(ryaw), np.array([rx, ry, rz], np.float32), rscale))
        append_batch(opaque_v, opaque_i, vd, idxs)

    # Place stylized oaks, autumn-tinted oaks, and pines framing the cottage (without blocking the front or rear cameras)
    tree_spots = [
        ("oak_0",  (-9.6, -1.8), 0.3, 1.15, (0.95, 1.05, 0.72)),
        ("oak_1",  (10.2, -0.8), 1.8, 1.20, (1.06, 0.98, 0.70)),
        ("oak_2",  (-8.4, -7.8), 2.5, 1.10, (0.92, 1.04, 0.74)),
        ("oak_0",  (11.8, -8.5), 0.9, 1.18, (1.12, 0.82, 0.55)),  # warm golden-autumn oak
        ("pine_0", (-13.5, -10.5), 0.4, 1.15, (1.0, 1.0, 1.0)),
        ("pine_1", (14.0, -11.5), 1.2, 1.20, (1.0, 1.0, 1.0)),
        ("pine_2", (-4.5, -15.5), 2.1, 1.10, (1.0, 1.0, 1.0)),
        ("pine_0", (2.5, -16.2),  0.7, 1.15, (1.0, 1.0, 1.0)),
        ("oak_1",  (-13.5, 4.5),  1.5, 1.15, (0.95, 1.04, 0.72)),
        ("oak_2",  (13.8, 5.2),   2.8, 1.12, (0.98, 1.02, 0.74)),
    ]

    if regions:
        tree_spots = [t for t in tree_spots if t[1][1] < -7.0]

    def split_and_append_veg(mesh, xform, tint=(1.0, 1.0, 1.0)):
        """Split a vegetation mesh into opaque bark/trunk and cutout leaf cards, just like World::place."""
        vd, idxs = mesh_to_vdata(mesh, layer_map, xform=xform, tint=tint)
        tris = idxs.reshape(-1, 3)
        tri_layers = (vd["prm"][tris[:, 0], 0] * 255.0 + 0.5).astype(np.int64)
        is_cut = np.array([layers[layer_names[l]].cutout for l in tri_layers], dtype=bool)
        if np.any(~is_cut):
            # Trunk/bark gets outline=1.0
            vd_o = vd.copy()
            vd_o["n"][:, 3] = 1.0
            append_batch(opaque_v, opaque_i, vd_o, tris[~is_cut].reshape(-1))
        if np.any(is_cut):
            vd_c = vd.copy()
            vd_c["n"][:, 3] = 0.0
            append_batch(cutout_v, cutout_i, vd_c, tris[is_cut].reshape(-1))

    for tname, (tx, tz), tyaw, tscale, ttint in tree_spots:
        tm = veg_by_name[tname]
        ty = terrain_height(tx, tz)
        split_and_append_veg(tm, (rot_y(tyaw), np.array([tx, ty, tz], np.float32), tscale), tint=ttint)

    # Bushes & ferns along the stone plinth, fence line, and well
    bush_spots = [
        ("bush_0", (-3.4, 3.1), 0.2, 0.85),
        ("bush_1", (3.3, 3.2), 1.4, 0.82),
        ("bush_2", (5.4, 2.2), 2.1, 0.90),
        ("bush_0", (-5.2, -2.4), 0.8, 0.95),
        ("bush_1", (5.2, -2.5), 1.9, 0.90),
        ("bush_2", (-6.2, 3.8), 0.5, 0.88),
        ("fern_0", (-2.4, 3.3), 0.4, 0.95),
        ("fern_1", (2.4, 3.3), 1.7, 0.95),
        ("fern_0", (3.8, 3.4), 2.3, 0.90),
        ("fern_1", (-4.8, 1.2), 1.1, 1.00),
    ]
    if regions:
        bush_spots = [("fern_0", (-9.5, 3.3), 1.1, 0.9),
                      ("fern_1", (-2.5, 3.3), 2.2, 0.95),
                      ("bush_1", (3.4, -1.5), 1.2, 0.87)]
    for bname, (bx, bz), byaw, bscale in bush_spots:
        bm = veg_by_name[bname]
        by = terrain_height(bx, bz)
        split_and_append_veg(bm, (rot_y(byaw), np.array([bx, by, bz], np.float32), bscale))

    # Scatter knee-high lush meadow grass tufts (`grass_l0..4`) across the lawn and hills
    rng = np.random.default_rng(2026)
    pads = ((-7.5, 0.35, 3.2, 3.0), (0, 0.45, 2.4, 3.5), (7, 1.25, 2.6, 2.6)) if regions else ((0, 0, 3.45, 3.15),)
    for _ in range(1800):
        gx = rng.uniform(-28.0, 28.0)
        gz = rng.uniform(-24.0, 24.0)
        # Keep off the house footprint and off the center of the dirt road
        if any(abs(gx-x) < w and abs(gz-z) < d for x, z, w, d in pads):
            continue
        if road_distance(gx, gz) < 0.72:
            continue
        gy = terrain_height(gx, gz)
        gm = lush_blades[int(rng.integers(0, len(lush_blades)))]
        gyaw = rng.uniform(0.0, 2.0 * math.pi)
        gscale = rng.uniform(0.75, 1.22)
        gtint = (rng.uniform(0.92, 1.06), rng.uniform(0.95, 1.08), rng.uniform(0.86, 1.02))
        vd, idxs = mesh_to_vdata(
            gm, layer_map,
            xform=(rot_y(gyaw), np.array([gx, gy, gz], np.float32), gscale),
            tint=gtint, force_outline=0.0
        )
        append_batch(blade_v, blade_i, vd, idxs)

    opaque_vdata = np.concatenate(opaque_v, axis=0)
    opaque_idata = np.concatenate(opaque_i, axis=0)
    cutout_vdata = np.concatenate(cutout_v, axis=0)
    cutout_idata = np.concatenate(cutout_i, axis=0)
    blade_vdata = np.concatenate(blade_v, axis=0)
    blade_idata = np.concatenate(blade_i, axis=0)
    terr_vdata, terr_idata = build_terrain_batch(layer_map)

    print(f"    Opaque tris : {len(opaque_idata) // 3:,}")
    print(f"    Cutout tris : {len(cutout_idata) // 3:,}")
    print(f"    Blade tris  : {len(blade_idata) // 3:,}")
    print(f"    Terrain tris: {len(terr_idata) // 3:,}")

    # ==========================================================================
    # 5. INITIALIZE HEADLESS OPENGL CONTEXT & UPLOAD TEXTURE ARRAYS
    # ==========================================================================
    print("[4/5] Initializing OpenGL context & uploading mipmapped texture arrays + painted skies...")
    try:
        ctx = moderngl.create_standalone_context(backend="egl")
    except Exception:
        ctx = moderngl.create_standalone_context()

    prog_shadow = ctx.program(vertex_shader=SHADOW_VS, fragment_shader=SHADOW_FS)
    prog_sky = ctx.program(vertex_shader=SKY_VS, fragment_shader=SKY_FS)
    prog_lit = ctx.program(vertex_shader=LIT_VS, fragment_shader=LIT_FS)
    prog_glow = ctx.program(vertex_shader=GLOW_VS, fragment_shader=GLOW_FS)

    # Upload 2D texture array with coverage-preserving mips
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
                # Store linear RGB in the f1 texture array just like GL_SRGB8_ALPHA8 hardware decode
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

    # Paint both "day" (PLAINS golden-blue sky) and "dusk" (warm sunset village sky)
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
        skies_gpu[sky_style] = {
            "tex": sky_tex,
            "zenith": zen,
            "horizon": hor,
            "sun_az": sun_az,
            "sun_el": sun_el,
        }

    # Upload geometry VAOs
    def make_lit_vao(vdata, idata):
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

    vao_opaque, sh_opaque = make_lit_vao(opaque_vdata, opaque_idata)
    vao_cutout, sh_cutout = make_lit_vao(cutout_vdata, cutout_idata)
    vao_blade, _ = make_lit_vao(blade_vdata, blade_idata)
    vao_terr, sh_terr = make_lit_vao(terr_vdata, terr_idata)

    sky_quad = ctx.buffer(np.array([-1, -1, 3, -1, -1, 3], dtype="f4").tobytes())
    vao_sky = ctx.vertex_array(prog_sky, [(sky_quad, "2f", "aPos")])

    # Build warm window & lantern glow billboards (`kGlowVS`/`kGlowFS`)
    glow_points = [
        # (pos_xyz_ashfall, color_rgb, radius, intensity)
        ((-0.92, 2.34, 2.94), (1.0, 0.72, 0.38), 0.60, 0.30),   # front door wall lantern
        ((-2.39, 2.34, 4.65), (1.0, 0.72, 0.38), 0.70, 0.34),   # street lamp by front gate
        ((-1.58, 2.00, 2.75), (1.0, 0.68, 0.32), 0.52, 0.16),   # GF left window
        (( 1.58, 2.00, 2.75), (1.0, 0.68, 0.32), 0.52, 0.16),   # GF right window
        ((-1.50, 4.48, 2.95), (1.0, 0.68, 0.32), 0.50, 0.15),   # UF left window
        (( 0.00, 4.48, 2.95), (1.0, 0.68, 0.32), 0.54, 0.16),   # UF center window
        (( 1.50, 4.48, 2.95), (1.0, 0.68, 0.32), 0.50, 0.15),   # UF right window
        (( 0.00, 6.36, 1.95), (1.0, 0.68, 0.32), 0.45, 0.14),   # Roof dormer window
    ]
    if regions:
        glow_points = [(tuple(rec["pos"].mean(axis=0) + (0, 0, 0.08)), (1.0, 0.68, 0.32), 0.39, 0.13)
                       for rec in bpy_objects if rec["name"].startswith("Glass")]
    glow_v = []
    glow_i = []
    corners = [(-1.0, -1.0), (1.0, -1.0), (1.0, 1.0), (-1.0, 1.0)]
    for gi, (gpos, gcol, gsize, gint) in enumerate(glow_points):
        b_idx = gi * 4
        for cx, cy in corners:
            glow_v.append((gpos[0], gpos[1], gpos[2], cx, cy, gsize, gcol[0], gcol[1], gcol[2], gint))
        glow_i.extend([b_idx, b_idx + 1, b_idx + 2, b_idx, b_idx + 2, b_idx + 3])
    glow_v_arr = np.array(glow_v, dtype="f4")
    glow_i_arr = np.array(glow_i, dtype="u4")
    vao_glow = ctx.vertex_array(
        prog_glow,
        [(ctx.buffer(glow_v_arr.tobytes()), "3f 2f 1f 4f", "aPos", "aCorner", "aSize", "aColor")],
        ctx.buffer(glow_i_arr.tobytes()),
    )

    # Shadow map FBO (2048x2048)
    SH_SIZE = 2048
    sh_depth = ctx.depth_texture((SH_SIZE, SH_SIZE))
    sh_depth.filter = (moderngl.LINEAR, moderngl.LINEAR)
    sh_depth.repeat_x = sh_depth.repeat_y = False
    sh_fbo = ctx.framebuffer(depth_attachment=sh_depth)

    # Render function supporting supersampled anti-aliasing (SSAA 2x -> Lanczos downsample)
    def render_shot(filename, eye, target, fov=46.0, mode="day", w_out=1920, h_out=1080):
        # Render at 2x internal resolution for razor-sharp ink outlines and foliage cards
        W, H = w_out * 2, h_out * 2
        fbo = ctx.simple_framebuffer((W, H), samples=0)

        sky_info = skies_gpu["day" if mode == "day" else "dusk"]
        if mode == "day":
            # Exact PLAINS biome lighting from biome.cpp (sun in front-left at az +52 deg so both front & side are sunlit)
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
        else:
            # Warm Golden/Dusk Village atmosphere (sun in front-right at az +125 deg)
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
            math.cos(sun_el) * math.sin(sun_az),
        ], dtype=np.float32)
        sky_sun_dir = np.array([
            math.cos(sun_az) * math.cos(sun_el + sky_lift),
            math.sin(sun_el + sky_lift),
            math.cos(sun_el + sky_lift) * math.sin(sun_az),
        ], dtype=np.float32)

        zen = sky_info["zenith"]
        hor = sky_info["horizon"]
        sky_avg = (zen * 0.6 + hor * 0.4) * sky_scale
        hemi_sky = sky_avg * (ambient_sky * math.pi)
        hemi_ground = ground_bounce * (ambient_ground * math.pi)
        fog_col = hor * fog_tint * sky_scale
        l_fog = float(fog_col @ np.array([0.2126, 0.7152, 0.0722], np.float32))
        fog_col = np.maximum(l_fog + (fog_col - l_fog) * sky_sat, 0.0)
        fog_sun_col = fog_col * np.array([1.7, 1.2, 0.8], np.float32)
        sun_disc = sun_col * (1.6 / max(1.0, float( sun_col.max() )))

        # 1. Shadow Pass
        sh_half = 24.0
        view_light, _, _, _ = look_at(sun_dir * 60.0, (0.0, 2.5, 0.0), (0.0, 1.0, 0.0))
        proj_light = ortho(-sh_half, sh_half, -sh_half, sh_half, 5.0, 130.0)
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

        # 2. Main Scene Pass
        fbo.use()
        ctx.viewport = (0, 0, W, H)
        fbo.clear(0.04, 0.04, 0.05, 1.0, depth=1.0)

        V_mat, cam_right, cam_up, _ = look_at(eye, target, (0.0, 1.0, 0.0))
        P_mat = perspective(fov, W / H, 0.15, 260.0)
        VP_mat = P_mat @ V_mat
        inv_VP = np.linalg.inv(VP_mat)

        # Draw Sky Dome first with depth write off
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

        # Setup Lit Shader Uniforms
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
        # Warm point lights from the front door lantern & street lamp
        prog_lit["uPLPos"].value = [
            (-0.92, 2.34, 2.94, 9.5),
            (-2.39, 2.34, 4.65, 10.5),
        ]
        pl_mult = 1.15 if mode == "day" else 1.85
        prog_lit["uPLCol"].value = [
            (1.0 * pl_mult, 0.68 * pl_mult, 0.36 * pl_mult),
            (1.0 * pl_mult, 0.68 * pl_mult, 0.36 * pl_mult),
        ]
        prog_lit["uFogCol"].value = tuple(fog_col)
        prog_lit["uFogSunCol"].value = tuple(fog_sun_col)
        prog_lit["uHaze"].value = (55.0, 145.0, 35.0, 50.0)
        prog_lit["uTerrainL"].value = (
            float(layer_map["ground_savanna"]),
            float(layer_map["path_dirt"]),
            float(layer_map["stone_wall"]),
            float(layer_map["ground_grass"]),
        )
        prog_lit["uTerrainT"].value = (2.4, 2.8, 1.8, 2.4)
        prog_lit["uExposure"].value = float(exposure)
        prog_lit["uGrade"].value = tuple(grade)
        prog_lit["uInvRes"].value = (1.0 / W, 1.0 / H)

        # Pass A: Opaque Geometry (House, timber beams, roof tiles, plinth, props, tree trunks)
        ctx.enable(moderngl.CULL_FACE)
        ctx.cull_face = "back"
        prog_lit["uMode"].value = 0
        prog_lit["uOutline"].value = 0.0
        vao_opaque.render()

        # Pass B: Terrain
        prog_lit["uMode"].value = 5
        prog_lit["uOutline"].value = 0.0
        vao_terr.render()

        # Pass C: Inverted-Hull Ink Outlines on Opaque Architecture & Props
        ctx.cull_face = "front"
        prog_lit["uMode"].value = 6
        prog_lit["uOutline"].value = 0.00105
        vao_opaque.render()
        ctx.cull_face = "back"
        prog_lit["uOutline"].value = 0.0

        # Pass D: Two-sided Cutout Foliage Cards & Lush Grass Blades
        ctx.disable(moderngl.CULL_FACE)
        prog_lit["uMode"].value = 9
        vao_blade.render()
        prog_lit["uMode"].value = 2
        vao_cutout.render()

        # Pass E: Additive Warm Glow Halos on Windows & Lanterns
        ctx.enable(moderngl.BLEND)
        ctx.blend_func = (moderngl.ONE, moderngl.ONE)
        gl.glDepthMask(0)
        prog_glow["uVP"].write(VP_mat.T.astype("f4").tobytes())
        prog_glow["uCam"].value = tuple(eye)
        prog_glow["uRight"].value = tuple(cam_right)
        prog_glow["uUp"].value = tuple(cam_up)
        vao_glow.render()
        gl.glDepthMask(1)
        ctx.disable(moderngl.BLEND)

        raw = fbo.read(components=3)
        img = Image.frombytes("RGB", (W, H), raw).transpose(Image.FLIP_TOP_BOTTOM)
        img = img.resize((w_out, h_out), Image.LANCZOS)
        out_file = os.path.join(args.outdir, filename)
        img.save(out_file)
        print(f"  -> Saved {out_file} ({w_out}x{h_out})")
        fbo.release()
        return img

    print("[5/5] Rendering showcase camera angles...")
    if regions:
        render_shot("regions_lineup.png", eye=(0.4, 5.8, 25.0), target=(0, 2.9, 0), fov=37)
        render_shot("regions_inn.png", eye=(-4.5, 3.8, 9.4), target=(-7.6, 3.3, 0.6), fov=49)
        render_shot("regions_marsh.png", eye=(4.6, 3.1, 9.2), target=(0, 2.5, 0.3), fov=42)
        render_shot("regions_reeds.png", eye=(10.4, 2.9, 9.2), target=(7.65, 2.15, 1.9), fov=46)
        return
    # 1. Hero 3/4 Front-Left Beauty Shot (Sunny PLAINS Day - matches village.ppm)
    img_hero_day = render_shot(
        "house_hero_day.png",
        eye=(-7.2, 3.65, 10.6),
        target=(-0.15, 3.05, 0.2),
        fov=45.0,
        mode="day",
        w_out=1920,
        h_out=1080,
    )

    # 2. Hero 3/4 Front-Right Beauty Shot (Warm Golden Dusk - shows glowing windows, chimney & well)
    img_hero_dusk = render_shot(
        "house_hero_dusk.png",
        eye=(8.4, 3.55, 10.2),
        target=(0.35, 3.05, 0.0),
        fov=45.0,
        mode="dusk",
        w_out=1920,
        h_out=1080,
    )

    # 3. Architectural Close-up (Porch, arched oak door, hanging tavern sign, merchant awning, barrels & jetty)
    img_closeup = render_shot(
        "house_closeup_porch.png",
        eye=(-3.15, 2.32, 6.35),
        target=(0.05, 2.38, 1.95),
        fov=42.0,
        mode="day",
        w_out=1920,
        h_out=1080,
    )

    # 4. Elevated Front-Right Architectural View (Stone chimney stack, terracotta pots, coursed roof, well & gable trusses)
    img_chimney = render_shot(
        "house_rear_chimney.png",
        eye=(8.2, 5.2, 6.4),
        target=(0.2, 3.3, -0.2),
        fov=44.0,
        mode="day",
        w_out=1920,
        h_out=1080,
    )

    # Build a 2x2 quad showcase sheet
    quad = Image.new("RGB", (1920, 1080))
    for idx_q, im in enumerate((img_hero_day, img_hero_dusk, img_closeup, img_chimney)):
        thumb = im.resize((960, 540), Image.LANCZOS)
        quad.paste(thumb, ((idx_q % 2) * 960, (idx_q // 2) * 540))
    quad_path = os.path.join(args.outdir, "house_showcase_sheet.png")
    quad.save(quad_path)
    print(f"  -> Saved 2x2 showcase sheet {quad_path}")


if __name__ == "__main__":
    main()

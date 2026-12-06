// GLSL ES 3.00 shaders. Everything is a single forward pass straight into the window surface:
// tone mapping, fog, vignette and grading run in the material shaders, so there is no full-screen
// post chain (cheap on tilers like Adreno 6xx).
#pragma once

namespace ash::shaders {

// Shared colour pipeline: exposure + ACES (three.js fit) + grade + sRGB + dither.
inline const char* kFinalize = R"(
uniform float uExposure;
uniform vec3 uGrade;
uniform highp vec2 uInvRes;

// Narkowicz' ACES fit: the same curve as the two-matrix version above within a couple of LSBs,
// at a fraction of the cost. This runs per fragment on every blade, so the ALU here is fill rate.
vec3 acesFilmic(vec3 color) {
    vec3 x = color * (uExposure * 0.60 / 0.6);
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

vec3 finalizeColor(vec3 c) {
    vec2 uv = gl_FragCoord.xy * uInvRes;
    float d = distance(uv, vec2(0.5));
    c *= mix(0.74, 1.0, smoothstep(0.86, 0.22, d));
    float lum = dot(c, vec3(0.299, 0.587, 0.114));
    c = mix(c, vec3(lum), 0.06);
    c *= uGrade;
    c = acesFilmic(c);
    c = sqrt(c);  // ~sRGB encode, cheaper than pow on mobile
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    return c + (n - 0.5) / 255.0;
}
)";

inline const char* kLitVS = R"(#version 300 es
invariant gl_Position;  // the foliage prepass and colour pass must produce identical depths
layout(location = 0) in highp vec3 aPos;
layout(location = 1) in mediump vec4 aNrm;
layout(location = 2) in mediump vec4 aCol;
layout(location = 3) in highp vec2 aUV;
layout(location = 4) in mediump vec4 aPrm;

uniform highp mat4 uViewProj;
uniform highp mat4 uModel;
uniform highp mat4 uModel2;   // head matrix for skinned characters
uniform mediump mat3 uNrmMat;
uniform mediump mat3 uNrmMat2;
// Like the fragment stage, each program bakes its switches in (Renderer::buildLit): FIXED_SKIN for the
// character programs, FIXED_PUSH for the blade program, FIXED_MODE 6 for the ink pass. A world vertex
// used to run the character, grass and outline paths' code size and registers on every draw (and
// on Adreno twice: the binning pass runs the position part again).
#ifdef FIXED_SKIN
#define uSkin FIXED_SKIN
#else
uniform int uSkin;            // 1: character program (rig palette + head weight + breathing)
#endif
uniform highp mat4 uBreath;   // skinned characters: local-space breathing, weighted by aCol.a (upper body)
#if defined(FIXED_SKIN) && FIXED_SKIN == 1
uniform highp mat4 uRig[16];  // local-space rigid-part transforms, indexed by aPrm.y (0..15)
uniform highp int uRigOn;     // 1: apply uRig[part] before uBreath and uModel/uModel2
#endif
uniform highp mat4 uShadowVP;
uniform highp float uTime;
uniform highp vec3 uCam;
#ifdef FIXED_PUSH
#define uPush FIXED_PUSH
#else
uniform highp float uPush;     // > 0.5: blade draw (part around the camera, vertex-colour albedo)
#endif
uniform float uOutline;       // > 0: inverted-hull ink pass (per-vertex width in the normal's w)
// Clutter LOD: y > 0 enables it; each instance's cull distance is its vertex alpha * 510 m (scaled by
// x, the quality preset). Beyond it the vertex is thrown outside the clip volume, so the whole
// instance vanishes before rasterisation: distant grass and clutter cost vertices, never pixels.
uniform highp vec2 uFade;
// Blade lighting is evaluated per vertex (see below): these are the same uniforms the fragment
// stage uses, so a day/night cycle still moves the light, it just costs vertex cycles instead.
uniform mediump vec3 uSunDir;
uniform mediump vec3 uSunCol;
uniform mediump vec3 uHemiSky;
uniform mediump vec3 uHemiGround;
uniform mediump float uToon;
uniform mediump int uShadowTaps;  // must match the fragment stage's precision
uniform mediump sampler2DShadow uShadow;

// Outputs packed into full vectors: Mali stores every vertex's outputs to memory between the
// vertex and fragment stages, a slot per output, and that store was the vertex stage's bottleneck
// (Mali-G52: 21 -> 15 cycles per vertex). Same values, fewer slots.
out highp vec4 vA;     // world position xyz, uv.x
out highp vec4 vB;     // shadow-map coordinate xyz, uv.y
out mediump vec4 vC;   // normal xyz, texture layer
out mediump vec4 vCol;
out mediump vec3 vPrm;
#if FIXED_BLADE
out mediump vec3 vBlade;   // blades only: the finished pre-tonemap colour, computed per vertex
#endif

void main() {
    highp vec4 wp;
    mediump vec3 n;
    mediump float wind = aPrm.w;
    if (uSkin == 1) {
        highp vec4 lp = vec4(aPos, 1.0);
        mediump vec3 ln = aNrm.xyz;
#if defined(FIXED_SKIN) && FIXED_SKIN == 1
        if (uRigOn == 1) {
            int rIdx = clamp(int(floor(aPrm.z * 255.0 + 0.5)), 0, 15);
            highp mat4 R = uRig[rIdx];
            lp = R * lp;
            ln = mat3(R) * ln;
        }
#endif
        lp.xyz = mix(lp.xyz, (uBreath * lp).xyz, aCol.a);
        wp = mix(uModel * lp, uModel2 * lp, wind);
        n = normalize(mix(uNrmMat * ln, uNrmMat2 * ln, wind));
        wind = 0.0;
    } else {
        wp = uModel * vec4(aPos, 1.0);
        n = normalize(uNrmMat * aNrm.xyz);
        if (wind > 0.0) {
            // One world-space wind field for everything that moves: a low-frequency travelling gust
            // front plus two cross waves. Every wind-weighted mesh samples the same field, so a gust
            // rolls through grass, leaves and reeds together instead of each thing moving on its own.
            highp vec2 p = wp.xz;
            highp float gust = 0.55 + 0.45 * sin(dot(p, vec2(0.031, 0.012)) - uTime * 0.33);
            highp float wave = sin(dot(p, vec2(0.16, 0.05)) - uTime * 1.1)
                             + 0.55 * sin(dot(p, vec2(0.07, -0.11)) - uTime * 0.7 + 1.7);
            // per-blade phase from a position hash: blades in one tuft don't move as a single sheet
            highp float bh = fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
            highp float bend = (wave * 0.7 + 0.3 * sin(uTime * 2.1 + bh * 6.2832)) * gust;
            wp.xz += vec2(0.85, 0.53) * (bend * wind * 0.14);
            wp.y -= abs(bend) * wind * 0.025;  // tips dip as they bend
        }
        if (uPush > 0.5 && aNrm.w > 0.5) {
            // ring tufts: sink to their base at the 12 m rim instead of switching on. The ring is
            // rebuilt every 1.5 m, so a tuft that enters at the rim is at zero height and grows in.
            highp float rim = smoothstep(12.0, 9.0, distance(wp.xz, uCam.xz));
            wp.y = mix(aUV.x, wp.y, rim);
        }
        if (uPush > 0.5) {
            // grass parts around the player (never fades): push the upper blade away and down
            highp vec2 away = wp.xz - uCam.xz;
            highp float pd = length(away);
            highp float k = max(1.0 - pd * 0.55, 0.0);
            k *= k;
            wp.xz += (away / max(pd, 0.05)) * (k * wind * 0.5);
            wp.y -= k * wind * 0.32;
        }
    }
#if !defined(FIXED_MODE) || FIXED_MODE == 6
    if (uOutline > 0.0) {
        // constant on-screen width: grow with distance, scaled per vertex (0 for eyes, brows, mouth)
        highp float dist = length(uCam - wp.xyz);
        wp.xyz += n * (uOutline * aNrm.w * clamp(float(dist), 0.6, 25.0));
    }
#endif
    highp vec3 shadowCoord = (uShadowVP * vec4(wp.xyz + n * 0.06, 1.0)).xyz;
    vA = vec4(wp.xyz, aUV.x);
    vB = vec4(shadowCoord, aUV.y);
    vC = vec4(n, floor(aPrm.x * 255.0 + 0.5));
    // sRGB -> linear (gamma 2 approximation); characters' alpha is a body weight, not metalness
    vCol = vec4(aCol.rgb * aCol.rgb, uSkin == 1 ? 0.0 : aCol.a);
    vPrm = vec3(aPrm.y, uSkin == 1 ? 0.0 : aPrm.z, wind);
    // A blade is 1-3 px wide, so per-fragment lighting is detail nobody can see, paid at fill rate.
    // The sun and hemisphere terms only need the vertex normal; shadows are one fetch per vertex.
#if FIXED_BLADE
    {
        mediump vec3 N = n;
        mediump vec3 V = normalize(uCam - wp.xyz);
        mediump float ndl = dot(N, uSunDir);
        mediump float cel = smoothstep(-0.47, -0.38, ndl) * (0.45 + 0.3 * clamp(ndl, 0.0, 1.0));
        mediump float back = max(dot(-V, uSunDir), 0.0);
        back *= back;
        back *= back;
        mediump float sh = 1.0;
        if (uShadowTaps > 0 && (cel > 0.0 || back > 0.0) &&
            shadowCoord.x > 0.0 && shadowCoord.x < 1.0 &&
            shadowCoord.y > 0.0 && shadowCoord.y < 1.0 && shadowCoord.z < 1.0)
            sh = texture(uShadow, shadowCoord);
        sh = mix(sh, smoothstep(0.35, 0.65, sh), uToon);
        mediump vec3 Ld = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5) + uSunCol * (cel * sh);
        Ld += uSunCol * (back * 0.3 * sh);
        vBlade = aCol.rgb * aCol.rgb * Ld * 0.31830989;  // 1/pi
    }
#endif
    gl_Position = uViewProj * wp;
    if (uFade.y > 0.0 && aCol.a > 0.0 && length(uCam - wp.xyz) > aCol.a * 510.0 * uFade.x)
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
}
)";

inline const char* kLitFSHead = R"(#version 300 es
precision mediump float;
precision mediump sampler2DArray;
precision mediump sampler2DShadow;

in highp vec4 vA;     // packed: see the vertex stage
in highp vec4 vB;
in mediump vec4 vC;
#define vWorld vA.xyz
#define vShadow vB.xyz
#define vNrm vC.xyz
#define vUVL vec3(vA.w, vB.w, vC.w)
in mediump vec4 vCol;
in mediump vec3 vPrm;
#if FIXED_BLADE
in mediump vec3 vBlade;
#endif

uniform sampler2DArray uTex;   // sRGB albedo, alpha = roughness (opaque) or coverage (cutout)
uniform sampler2DArray uNrm;   // RG = tangent-space normal xy
uniform sampler2DShadow uShadow;
uniform highp vec3 uCam;
// Compile-time switches (set per program by Renderer::buildLit). A switch that is a uniform still
// costs registers for its unused side, and Mali/Adreno size every thread for the worst path, so
// fewer pixels run at once. As defines, the dead side folds away and the rest is the same maths.
#ifdef FIXED_PUSH
#define uPush FIXED_PUSH       // 1.0 only in the blade program
#else
uniform highp float uPush;     // > 0.5: blade draw, albedo is the vertex ramp (no texture)
#endif
#ifndef Q_SHADOW_TAPS
#define Q_SHADOW_TAPS 4        // the preset's tap count (0 = off, 1 or 4)
#endif
#ifndef Q_NORMAL_MAP
#define Q_NORMAL_MAP 1         // 0: the preset has normal maps off
#endif
#ifndef FIXED_SPEC
#define FIXED_SPEC 1           // 0: matte terrain, whose layers never get below the specular cutoff
#endif
uniform vec3 uSunDir;
uniform vec3 uSunCol;
uniform vec3 uHemiSky;
uniform vec3 uHemiGround;
uniform highp vec4 uPLPos[2];
uniform vec3 uPLCol[2];
uniform vec3 uFogCol;
uniform vec3 uFogSunCol;
uniform vec3 uSkySunDir;
uniform float uFogDensity;
uniform highp float uShadowTexel;
// 0 opaque, 1 cutout A2C, 2 cutout alpha test, 3 decal, 4 additive fx, 5 terrain, 6 ink outline,
// 7 cutout depth prepass, 8 cutout colour after the prepass (depth EQUAL, no discard).
// Each mode is compiled as its own program (FIXED_MODE): the dead paths fold away at compile time,
// so e.g. the prepass is a texture fetch and a compare, and no mode pays the register pressure of the
// others (one uber-shader with runtime branches measured ~24 ms of a 40 ms frame on an Adreno 610).
#ifdef FIXED_MODE
#define uMode FIXED_MODE
#else
uniform int uMode;
#endif
#ifdef FIXED_TOON
#define uToon FIXED_TOON  // every biome is fully cel-lit: the smooth side folds away
#else
uniform float uToon; // 0 = smooth (PBR-ish) lighting, 1 = anime cel lighting
#endif
uniform float uFxAlpha;
uniform highp float uTime;   // same world clock as the vertex stage: ground waves must match blade sway
#ifdef FIXED_DEBUG
#define uDebug FIXED_DEBUG  // the perf probe bits, baked in (the programs are rebuilt when they change)
#else
uniform highp int uDebug;   // highp: the probe bits go past 16 bits, where mediump ints are not guaranteed
#endif
uniform int uShadowTaps;
uniform int uNormalMap;
// Terrain: up to four ground layers per chunk. Weights per vertex: layer 0 in colour alpha, 1 in the
// roughness byte, 2 in the emissive byte, 3 is what's left. UVs are world metres.
uniform highp vec4 uTerrainL;  // the four layers' texture slices
uniform highp vec4 uTerrainT;  // their tile sizes (metres per repeat)
uniform vec4 uTerrain;         // x: which layer has glowing cracks (-1 none), y: crack slice, z: glow strength
uniform highp vec4 uHaze;      // x, y: distance haze start / full; z, w: shadow fade start / end
uniform vec4 uWeather;         // x: wetness 0..1, y: rain, z: lightning flash, w: unused
uniform vec3 uGlowCol;

out vec4 oColor;
)";

inline const char* kLitFSBody = R"(
const float PI = 3.14159265;

float shadowAt(highp vec3 s) {
#if Q_SHADOW_TAPS == 0
    return 1.0;  // shadows switched off in the settings
#endif
    if (uShadowTaps < 1) return 1.0;  // far chunk: the haze has already faded shadows to nothing
    if (s.x <= 0.0 || s.x >= 1.0 || s.y <= 0.0 || s.y >= 1.0 || s.z >= 1.0) return 1.0;
    if ((uDebug & 128) != 0 || uShadowTaps < 2 || Q_SHADOW_TAPS < 2) return texture(uShadow, s);
    highp float o = uShadowTexel * 0.85;
    float sum = texture(uShadow, vec3(s.xy + vec2(-o, -o), s.z))
              + texture(uShadow, vec3(s.xy + vec2( o, -o), s.z))
              + texture(uShadow, vec3(s.xy + vec2(-o,  o), s.z))
              + texture(uShadow, vec3(s.xy + vec2( o,  o), s.z));
    return sum * 0.25;
}

// Cel lighting has no metals, so f0 is the 0.04 dielectric grey in all three channels: one scalar
// Fresnel is the same numbers. As vec3 the compiler can't prove that (mix(0.04, albedo, 0.0) isn't
// folded under IEEE rules), and the three copies held across both point lights pushed the opaque
// shader from 31 to 49 registers on Mali-G52, which halves how many pixels run at once.
#ifdef FIXED_TOON
#define F0T float
#else
#define F0T vec3
#endif
F0T specGGX(vec3 N, vec3 V, vec3 L, float rough, F0T f0) {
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
    F0T F = f0 + (1.0 - f0) * exp2((-5.55473 * vh - 6.98316) * vh);
    return F * min(D * vis, 60.0);
}

// Normal mapping without stored tangents: the cotangent frame from screen-space derivatives.
vec3 perturb(vec3 N, vec2 nxy, highp vec2 uv) {
    highp vec3 dp1 = dFdx(vWorld), dp2 = dFdy(vWorld);
    highp vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
    highp vec3 dp2perp = cross(dp2, N), dp1perp = cross(N, dp1);
    highp vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    highp vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    highp float m = max(dot(T, T), dot(B, B));
    if (m < 1e-20) return N;
    highp float inv = inversesqrt(m);
    float nz = sqrt(max(1.0 - dot(nxy, nxy), 0.0));
    return normalize(vec3(T * inv) * nxy.x + vec3(B * inv) * nxy.y + N * nz);
}

void main() {
    // Terrain blends its four layers below, so the single base fetch here was pure waste on the
    // largest surface in the frame. uMode is a compile-time define, so mode 5 drops it entirely.
    vec4 tex = vec4(1.0);
    if (uMode != 5 && uPush < 0.5) tex = texture(uTex, vUVL);
    float alpha = tex.a;
    // The discards are removed by the preprocessor, not just behind a constant-false `if`: Mali's
    // compiler flags any shader containing `discard` as coverage-modifying, which turns off early
    // depth writes and Forward Pixel Kill for every opaque draw (the whole world was shaded with
    // its overdraw). Only modes 2 and 7 really cut out.
#if !defined(FIXED_MODE) || FIXED_MODE == 2
    if (uMode == 2 && alpha < 0.5) discard;
#endif
    if (uMode == 3) alpha = vCol.a;
    if ((uDebug & 8192) != 0 && uMode != 3 && uMode != 4) {  // probe: raw pixel cost, no shading
        oColor = vec4(sqrt(vCol.rgb * tex.rgb), uMode == 1 ? alpha : 1.0);
        return;
    }

#if FIXED_BLADE
    {  // blade: the vertex stage already lit it
        highp vec3 toCam = uCam - vWorld;
        highp float dist = length(toCam);
        vec3 c = vBlade;
        float hz = smoothstep(uHaze.x, uHaze.y, float(dist));
        if (hz > 0.0) {
            vec3 V = toCam / max(dist, 1e-3);
            float sv = pow(max(dot(-V, uSkySunDir), 0.0), 6.0);
            c = mix(c, mix(uFogCol, uFogSunCol, sv), hz);
        }
        oColor = vec4(finalizeColor(c), 1.0);
        return;
    }
#endif
    if (uMode == 7) {  // foliage depth prepass: only the cutout test, colour writes are masked off
#if !defined(FIXED_MODE) || FIXED_MODE == 7
        if (alpha < 0.5) discard;
#endif
        oColor = vec4(0.0);
        return;
    }
    vec3 N = normalize(vNrm);
    float foliage = vPrm.z;
    // two-sided cloth flips its normal; foliage keeps its rounded crown normals on both sides
    if (!gl_FrontFacing && foliage == 0.0) N = -N;

    vec3 albedo;
    float rough;
    vec2 nxy = vec2(0.0);
#if Q_NORMAL_MAP
    bool useNm = uNormalMap == 1 && distance(uCam, vWorld) < 45.0;
#else
    const bool useNm = false;
#endif
    vec3 glow = vec3(0.0);
    if (uMode == 5) {
        highp vec2 uvw = vUVL.xy;
        float w0 = vCol.a, w1 = vPrm.x, w2 = vPrm.y;
        float w3 = max(1.0 - w0 - w1 - w2, 0.0);
        highp vec3 u0 = vec3(uvw / uTerrainT.x, uTerrainL.x);
        vec4 acc = texture(uTex, u0) * w0;
        if (useNm) nxy = texture(uNrm, u0).rg * w0;
        if (w1 > 0.004) {
            highp vec3 u1 = vec3(uvw / uTerrainT.y, uTerrainL.y);
            acc += texture(uTex, u1) * w1;
            if (useNm) nxy += texture(uNrm, u1).rg * w1;
        }
        if (w2 > 0.004) {
            highp vec3 u2 = vec3(uvw / uTerrainT.z, uTerrainL.z);
            acc += texture(uTex, u2) * w2;
            if (useNm) nxy += texture(uNrm, u2).rg * w2;
        }
        if (w3 > 0.004) {
            highp vec3 u3 = vec3(uvw / uTerrainT.w, uTerrainL.w);
            acc += texture(uTex, u3) * w3;
            if (useNm) nxy += texture(uNrm, u3).rg * w3;
        }
        float wsum = max(w0 + w1 + w2 + w3, 1e-3);
        acc /= wsum;
        if (useNm) nxy = nxy / wsum * 2.0 - 1.0;
        albedo = vCol.rgb * acc.rgb;
        rough = acc.a;
        // A field reads as grass from a distance because of the wind rolling over it, not because you
        // can count blades. Reuse the blade wind field on the ground itself (same directions and
        // speeds as the vertex stage) so the waves and the blade sway are one movement.
        float grassy = smoothstep(1.10, 1.40, albedo.g / max(albedo.r, 0.02));
        // Grass shades its own ground: without that the gaps between blades are as bright as the
        // blades, so a dense field still reads as bright dirt with tufts on it.
        albedo *= mix(1.0, 0.78, grassy);
        if (grassy > 0.0) {
            highp vec2 gp = vWorld.xz;
            float gw = sin(dot(gp, vec2(0.16, 0.05)) - uTime * 1.1)
                     + 0.55 * sin(dot(gp, vec2(0.07, -0.11)) - uTime * 0.7 + 1.7);
            albedo *= 1.0 + grassy * gw * 0.07;
            nxy += grassy * vec2(gw, gw * 0.6) * 0.25;
            // Grain on the ground itself, so the meadow does not read as flat blocks where the
            // blades thin out. It has to be fine (0.11 m): the same sample at 0.4 m showed its own
            // repeat as a checkerboard across the whole field, because a fixed tile is a fixed
            // world grid. At this scale it mips away before the repeat is legible.
            float det = texture(uTex, vec3(uvw * 9.0, uTerrainL.x)).g;
            albedo *= 1.0 + grassy * (det - 0.35) * 0.30;
        }
        if (uTerrain.x >= 0.0) {
            // glowing cracks in the ash, fading out where other ground takes over
            int gs = int(uTerrain.x + 0.5);
            float gw = gs == 0 ? w0 : (gs == 1 ? w1 : (gs == 2 ? w2 : w3));
            highp float gt = gs == 0 ? uTerrainT.x : (gs == 1 ? uTerrainT.y : (gs == 2 ? uTerrainT.z : uTerrainT.w));
            vec3 cr = texture(uTex, vec3(uvw / gt * 0.33, uTerrain.y)).rgb;
            float m = smoothstep(0.55, 1.0, gw);
            glow = cr * uGlowCol * (uTerrain.z * m * m);
        }
    } else {
        albedo = vCol.rgb * tex.rgb;
        rough = (uMode == 0) ? vPrm.x * tex.a : vPrm.x * 0.85;
        if (useNm && uMode != 3) nxy = texture(uNrm, vUVL).rg * 2.0 - 1.0;
    }
    // The view vector and distance come after the texture fetches on purpose: computed at the top,
    // Mali-G52 kept the camera vector live across all four ground fetches (+11 registers on the
    // terrain program, which halved its occupancy). Same maths, later.
    highp vec3 toCam = uCam - vWorld;
    highp float dist = length(toCam);
    vec3 V = vec3(toCam / dist);
    if (useNm) N = perturb(N, nxy * (uMode == 5 ? 0.8 : 1.0), (uMode == 5) ? vUVL.xy / uTerrainT.x : vUVL.xy);

    float emis = uMode == 5 ? 0.0 : vPrm.y;
    // rain: ground and up-facing surfaces darken as they soak (characters and foliage barely)
    if (uMode == 0 || uMode == 5) albedo *= 1.0 - uWeather.x * 0.32 * clamp(N.y + 0.3, 0.0, 1.0);
    vec3 col;
    if (uMode == 6) {
        // ink: a dark, slightly warm version of the surface colour, lit only by the ambient
        col = albedo * mix(uHemiGround, uHemiSky, 0.5) * 0.12 + vec3(0.004, 0.002, 0.003);
    } else if (emis > 0.995) {
        col = albedo;  // unlit
    } else {
        float metal = (uMode == 3 || uMode == 5 || uToon > 0.99) ? 0.0 : vCol.a;
        rough = max(rough, 0.2);
        vec3 diff = albedo * (1.0 - metal);
#ifdef FIXED_TOON
        float f0 = 0.04;
#else
        vec3 f0 = mix(vec3(0.04), albedo, metal);
#endif
        // specular only on smooth materials: on matte ones (most of the world) it's invisible but costly
        bool spec = FIXED_SPEC == 1 && (uDebug & 64) == 0 && rough < 0.75;

        vec3 Ld = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5);
        vec3 Ls = vec3(0.0);
        float ndl = dot(N, uSunDir);
        float wrap = foliage > 0.0 ? 0.45 : 0.0;
        float lambert = clamp((ndl + wrap) / (1.0 + wrap), 0.0, 1.0);
        // cel: a hard (slightly soft) terminator and two-tone shadows instead of a smooth falloff
        // (keeps roughly the energy of the smooth falloff: the lit side is flat, not brighter)
        float cel = smoothstep(-0.02 - wrap, 0.07 - wrap, ndl) * (0.45 + 0.3 * clamp(ndl, 0.0, 1.0));
        float sunLit = mix(lambert, cel, uToon);
        float shFade = smoothstep(uHaze.z, uHaze.w, float(dist));
        float sh = ((uDebug & 256) != 0 || shFade >= 1.0 || (sunLit <= 0.0 && foliage <= 0.0))
                       ? 1.0
                       : mix(shadowAt(vShadow), 1.0, shFade);
        float shc = mix(sh, smoothstep(0.35, 0.65, sh), uToon);
        Ld *= mix(vec3(1.0), vec3(0.92, 0.86, 1.04), uToon);  // anime shadows lean cool/violet
        Ld += uSunCol * (sunLit * shc);
        if (spec && ndl > 0.0) Ls += uSunCol * (specGGX(N, V, uSunDir, rough, f0) * (ndl * sh));
        if (foliage > 0.0) {
            float back = max(dot(-V, uSunDir), 0.0);
            back *= back;
            back *= back;
            Ld += uSunCol * (back * (uPush > 0.5 ? 0.3 : 0.9) * sh * min(foliage * 2.0, 1.0));
        }
        for (int i = 0; i < 2; ++i) {
            highp vec3 dl = uPLPos[i].xyz - vWorld;
            highp float d2 = dot(dl, dl);
            highp float cutoff = uPLPos[i].w;
            if (d2 < cutoff * cutoff) {
                float d = sqrt(float(d2));
                vec3 l = vec3(dl) / d;
                float r = d / float(cutoff);
                float fall = clamp(1.0 - r * r * r * r, 0.0, 1.0);
                float att = fall * fall / max(d * d, 1.0);  // no hot spot right next to the flame
                float nl = max(dot(N, l), 0.0);
                if (foliage > 0.0) nl = nl * 0.6 + 0.4;
                nl = mix(nl, smoothstep(0.0, 0.15, nl) * 0.7, uToon);
                Ld += uPLCol[i] * (att * nl);
                if (spec) Ls += uPLCol[i] * (specGGX(N, V, l, rough, f0) * (att * nl));
            }
        }
        col = diff * Ld * (1.0 / PI) + Ls;
        col += albedo * (emis * 4.0) + glow;
        // rim light from the sun side: separates characters and props from the background
        float rim = 1.0 - max(dot(N, V), 0.0);
        rim *= rim;
        rim *= rim * smoothstep(-0.4, 0.3, dot(N, uSunDir));
        col += uSunCol * albedo * (rim * 0.35 * uToon);
    }

    // distance haze: the far edge of the streamed world melts into the sky's horizon colour
    float hz = smoothstep(uHaze.x, uHaze.y, float(dist));
    if (hz > 0.0) {
        float sv = pow(max(dot(-V, uSkySunDir), 0.0), 6.0);
        if (uMode == 4) col *= 1.0 - hz;
        else col = mix(col, mix(uFogCol, uFogSunCol, sv), hz);
    }

    // probe: skip vignette, grade, ACES and dither to read their share off the fps chip
    vec3 outc = (uDebug & 0x40000) != 0 ? sqrt(max(col, 0.0)) : finalizeColor(col);
    if (uMode == 1) {
        float a = (alpha - 0.5) / max(fwidth(alpha), 1e-3) + 0.5;
        oColor = vec4(outc, clamp(a, 0.0, 1.0));
    } else if (uMode == 3) {
        oColor = vec4(outc * alpha, alpha);  // premultiplied
    } else if (uMode == 4) {
        oColor = vec4(outc * uFxAlpha, 0.0);  // additive
    } else {
        oColor = vec4(outc, 1.0);
    }
}
)";

// Fullscreen triangle from gl_VertexID: no buffers, no attributes.
inline const char* kFxaaVS = R"(#version 300 es
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// FXAA 3.11 (console variant). Thin grass blades are exactly the content MSAA was paying for, and
// this is one cheap pass over an already tonemapped buffer. Screen-space sun shafts ride along in
// the same pass: they read the scene, so a tree or a hill crossing the sun cuts them off for free.
inline const char* kFxaaFS = R"(#version 300 es
// Colour maths in mediump (fp16 runs at twice the rate on Adreno/Mali and is far finer than the
// 8-bit target); only the texture coordinates need highp, so taps land on exactly the same texels.
precision mediump float;
uniform sampler2D uScene;
uniform highp vec2 uTexel;
// Dynamic resolution draws the scene into the bottom-left part of its buffer: uUvScale is that
// part's size in uv, and taps are clamped to its last texel centre (the same result as
// CLAMP_TO_EDGE when the whole buffer is used, so the full-size image is unchanged).
uniform highp vec2 uUvScale;
uniform highp vec2 uUvMax;
uniform highp vec2 uSunUV;     // sun position in screen uv (may be outside 0..1)
uniform vec3 uRayCol;    // sun colour, already scaled by intensity
uniform float uRays;     // 0 when the sun is behind the camera
out vec4 oColor;
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

vec3 tap(highp vec2 uv) { return texture(uScene, min(uv, uUvMax)).rgb; }

vec3 godRays(highp vec2 uv) {
    if (uRays <= 0.0) return vec3(0.0);
    highp vec2 delta = (uSunUV * uUvScale - uv) * (0.9 / 6.0);
    highp vec2 p = uv;
    vec3 acc = vec3(0.0);
    float w = 1.0;
    for (int i = 0; i < 6; ++i) {
        p += delta;
        vec3 s = texture(uScene, clamp(p, vec2(0.002) * uUvScale, vec2(0.998) * uUvScale)).rgb;
        acc += max(s - 0.62, 0.0) * w;
        w *= 0.80;
    }
    return acc * (1.0 / 6.0) * (uRays * 0.55);
}

void main() {
    highp vec2 uv = gl_FragCoord.xy * uTexel;
    vec3 m  = texture(uScene, uv).rgb;
#ifdef NO_FXAA  // anti-aliasing switched off: only the sun shafts
    oColor = vec4(m + godRays(uv) * uRayCol, 1.0);
    return;
#endif
    vec3 nw = tap(uv + vec2(-1.0, -1.0) * uTexel);
    vec3 ne = tap(uv + vec2( 1.0, -1.0) * uTexel);
    vec3 sw = tap(uv + vec2(-1.0,  1.0) * uTexel);
    vec3 se = tap(uv + vec2( 1.0,  1.0) * uTexel);
    float lM = luma(m), lNW = luma(nw), lNE = luma(ne), lSW = luma(sw), lSE = luma(se);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    if (lMax - lMin < max(0.0312, lMax * 0.125)) {
        oColor = vec4(m + godRays(uv) * uRayCol, 1.0);
        return;
    }
    vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float reduce = max((lNW + lNE + lSW + lSE) * 0.03125, 0.0078125);
    highp vec2 d = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), vec2(-8.0), vec2(8.0)) * uTexel;
    vec3 a = 0.5 * (tap(uv + d * (1.0 / 3.0 - 0.5)) + tap(uv + d * (2.0 / 3.0 - 0.5)));
    vec3 b = a * 0.5 + 0.25 * (tap(uv - d * 0.5) + tap(uv + d * 0.5));
    float lB = luma(b);
    vec3 outc = (lB < lMin || lB > lMax) ? a : b;
    oColor = vec4(outc + godRays(uv) * uRayCol, 1.0);
}
)";

// Upscale to the window: the scene (after FXAA) was drawn smaller than the window, at a fixed
// render resolution and/or a dynamic one. uSrcScale is the drawn part of the source in uv.
//
// SGSR: edge-adaptive single-pass spatial upscaling after Snapdragon Game Super Resolution v1
// (Copyright (c) 2023, Qualcomm Innovation Center, Inc., BSD-3-Clause), written out again here
// for GLES with explicit gather corners. Flat areas take one bilinear tap. Where the 2x2 under the
// pixel disagrees, a 12-texel Lanczos-2 fit of the luma (green) is made, sharpened and clamped to
// the 2x2's range, and its difference added to the bilinear colour. With GLES 3.1, 4 textureGather
// calls fetch the 12 texels; on 3.0 they are 12 texelFetch calls.
inline const char* kUpscaleFS = R"(
precision mediump float;
uniform sampler2D uSrc;
uniform highp vec4 uSrcInfo;   // 1 / texture size, texture size (the whole allocation)
uniform highp vec2 uSrcScale;  // the drawn part of the source, in uv
uniform highp vec2 uInvOut;    // 1 / window size
out vec4 oColor;

#ifdef SGSR
const float kEdgeThreshold = 8.0 / 255.0;
const float kEdgeSharpness = 2.0;
#ifdef HAS_GATHER
// the 2x2 texels around integer texel corner c: x (c.x-1, c.y), y (c.x, c.y), z (c.x, c.y-1), w (c.x-1, c.y-1)
#define GATHER(c) textureGather(uSrc, (c) * uSrcInfo.xy, 1)
#else
vec4 GATHER(highp vec2 c) {
    ivec2 i = ivec2(c);
    return vec4(texelFetch(uSrc, i + ivec2(-1, 0), 0).g, texelFetch(uSrc, i, 0).g,
                texelFetch(uSrc, i + ivec2(0, -1), 0).g, texelFetch(uSrc, i + ivec2(-1, -1), 0).g);
}
#endif
float lanczos2(float x) {  // the SGSR polynomial: (x - 1)(x - 4)^2 on x = squared distance
    float a = x - 4.0;
    float b = x * a - a;
    return b * a * a;
}
vec2 wY(vec2 d, float c, float std) {
    float w = lanczos2(dot(d, d) * 0.55 + clamp(abs(c) * std, 0.0, 1.0));
    return vec2(w, w * c);
}
#endif

void main() {
    highp vec2 uv = gl_FragCoord.xy * uInvOut * uSrcScale;
    vec3 col = textureLod(uSrc, uv, 0.0).rgb;
#ifdef SGSR
    highp vec2 p = uv * uSrcInfo.zw - 0.5;
    highp vec2 b = floor(p);
    vec2 f = vec2(p - b);
    // texel offsets below are from b: the sample sits between (0,0) and (1,1)
    // corners stay inside the drawn part (its border texels repeat, like CLAMP_TO_EDGE)
    highp vec2 cMax = uSrcInfo.zw * uSrcScale - 1.0;
#define G(o) GATHER(clamp(b + o, vec2(1.0), cMax))
    vec4 L = G(vec2(0.0, 1.0));  // x (-1,1) y (0,1) z (0,0) w (-1,0)
    float edgeVote = abs(L.z - L.y) + abs(col.g - L.y) + abs(col.g - L.z);
    if (edgeVote > kEdgeThreshold) {
        vec4 R = G(vec2(2.0, 1.0));  // x (1,1) y (2,1) z (2,0) w (1,0)
        vec4 U = G(vec2(1.0, 2.0));  // x (0,2) y (1,2)
        vec4 D = G(vec2(1.0, 0.0));  // w (0,-1) z (1,-1)
        float mean = (L.y + L.z + R.x + R.w) * 0.25;
        L -= mean; R -= mean; U -= mean; D -= mean;
        float cY = col.g - mean;
        float sum = abs(L.x) + abs(L.y) + abs(L.z) + abs(L.w) + abs(R.x) + abs(R.y) + abs(R.z) + abs(R.w)
                  + abs(U.x) + abs(U.y) + abs(D.z) + abs(D.w);
        float std = 2.181818 / max(sum, 1e-4);
        vec2 a = wY(vec2(-1.0, 1.0) - f, L.x, std);
        a += wY(vec2(0.0, 1.0) - f, L.y, std);
        a += wY(vec2(0.0, 0.0) - f, L.z, std);
        a += wY(vec2(-1.0, 0.0) - f, L.w, std);
        a += wY(vec2(1.0, 1.0) - f, R.x, std);
        a += wY(vec2(2.0, 1.0) - f, R.y, std);
        a += wY(vec2(2.0, 0.0) - f, R.z, std);
        a += wY(vec2(1.0, 0.0) - f, R.w, std);
        a += wY(vec2(0.0, 2.0) - f, U.x, std);
        a += wY(vec2(1.0, 2.0) - f, U.y, std);
        a += wY(vec2(1.0, -1.0) - f, D.z, std);
        a += wY(vec2(0.0, -1.0) - f, D.w, std);
        float y = a.y / a.x;
        float hi = max(max(L.y, L.z), max(R.x, R.w));
        float lo = min(min(L.y, L.z), min(R.x, R.w));
        y = clamp(kEdgeSharpness * y, lo, hi);
        col = clamp(col + clamp(y - cY, -23.0 / 255.0, 23.0 / 255.0), 0.0, 1.0);
    }
#endif
    oColor = vec4(col, 1.0);
}
)";

inline const char* kShadowVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;
layout(location = 3) in highp vec2 aUV;
layout(location = 4) in mediump vec4 aPrm;
uniform highp mat4 uLightVP;
uniform highp mat4 uModel;
out highp vec3 vUVL;
void main() {
    vUVL = vec3(aUV, floor(aPrm.x * 255.0 + 0.5));
    gl_Position = uLightVP * (uModel * vec4(aPos, 1.0));
}
)";

inline const char* kShadowFS = R"(#version 300 es
void main() {}
)";

// Cutout casters (leaves, needles, grass) test their coverage so the shadows have holes.
inline const char* kShadowCutFS = R"(#version 300 es
precision mediump float;
precision mediump sampler2DArray;
uniform sampler2DArray uTex;
in highp vec3 vUVL;
void main() { if (texture(uTex, vUVL).a < 0.5) discard; }
)";

inline const char* kSkyVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;
uniform highp mat4 uViewProjRot;
out highp vec3 vDir;
void main() {
    vDir = aPos;
    highp vec4 p = uViewProjRot * vec4(aPos, 1.0);
    gl_Position = p.xyww;
}
)";

inline const char* kSkyFSHead = R"(#version 300 es
precision mediump float;
in highp vec3 vDir;
uniform sampler2D uSky;
uniform highp float uSkyRot;
uniform highp float uSkyLift;   // radians the painted horizon is pushed down (lifts the sun)
uniform float uSkyScale;
uniform float uSkySat;          // saturation (Biome::skySat)
uniform sampler2D uSky2;        // the sky being faded to as you walk into another biome
uniform highp vec3 uSky2Prm;    // its rotation, lift and scale
uniform float uSkyMix;          // 0: all uSky .. 1: all uSky2
uniform vec3 uSkySunDir;
uniform vec3 uSunDiscCol;
uniform vec3 uFogCol;
uniform vec3 uFogSunCol;
uniform vec4 uOvercast;   // rgb: storm-cloud colour, a: how overcast (rain / snow)
uniform float uFlash;     // lightning
out vec4 oColor;
)";

inline const char* kSkyFSBody = R"(
void main() {
    highp vec3 d = normalize(vDir);
    highp float el0 = asin(clamp(d.y, -1.0, 1.0));
    highp float az = atan(d.z, d.x) * 0.15915494 + 0.5;
    highp float el = el0 - uSkyLift * cos(el0);
    vec3 col = texture(uSky, vec2(az + uSkyRot, 0.5 - el * 0.31830989)).rgb * uSkyScale;
    if (uSkyMix > 0.001) {
        highp float el2 = el0 - uSky2Prm.y * cos(el0);
        vec3 c2 = texture(uSky2, vec2(az + uSky2Prm.x, 0.5 - el2 * 0.31830989)).rgb * uSky2Prm.z;
        col = mix(col, c2, uSkyMix);
    }
    col = max(mix(vec3(dot(col, vec3(0.2126, 0.7152, 0.0722))), col, uSkySat), 0.0);
    float s = max(dot(vec3(d), uSkySunDir), 0.0);
    col += uSunDiscCol * (pow(s, 900.0) * 6.0 + pow(s, 60.0) * 0.35);
    // the horizon melts into the same fog the distant terrain uses, so hills never cut a hard edge
    float haze = 1.0 - smoothstep(-0.02, 0.22, d.y);
    col = mix(col, mix(uFogCol, uFogSunCol, pow(s, 6.0)), haze * haze * 0.9);
    if (uOvercast.a > 0.0) {
        // a grey deck rolls over: the painted clouds still show through as soft value shapes
        float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
        vec3 storm = uOvercast.rgb * (0.55 + 0.9 * lum / (lum + 0.35));
        col = mix(col, storm, uOvercast.a * 0.88);
        col += vec3(0.75, 0.8, 1.0) * uFlash * (0.4 + 0.6 * smoothstep(-0.05, 0.4, d.y));
    }
    oColor = vec4(finalizeColor(col), 1.0);
}
)";

inline const char* kGlowVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;
layout(location = 1) in vec2 aCorner;
layout(location = 2) in float aSize;
layout(location = 3) in mediump vec4 aColor;
layout(location = 4) in float aFlicker;
uniform highp mat4 uViewProj;
uniform highp vec3 uCam;
uniform vec3 uRight;
uniform vec3 uUp;
uniform vec3 uFlick;
out mediump vec2 vUV;
out mediump vec3 vCol;
void main() {
    highp vec3 p = aPos;
    float fade = 1.0;
    if (aSize > 0.0) {
        highp vec3 toCam = uCam - p;
        highp float dist = length(toCam);
        p += toCam / dist * min(0.4, dist * 0.5);   // pull out of the wall it sits on
        p += (uRight * aCorner.x + uUp * aCorner.y) * aSize;
        fade = smoothstep(0.6, 3.5, float(dist));
    }
    float k = aFlicker < 0.5 ? uFlick.x : (aFlicker < 1.5 ? uFlick.y : uFlick.z);
    vCol = aColor.rgb * (aColor.a * k * fade);
    vUV = aCorner;
    gl_Position = uViewProj * vec4(p, 1.0);
}
)";

inline const char* kGlowFS = R"(#version 300 es
precision mediump float;
in mediump vec2 vUV;
in mediump vec3 vCol;
out vec4 oColor;
void main() {
    float r2 = dot(vUV, vUV);
    float a = max(1.0 - r2, 0.0);
    a = a * a * (0.35 + 0.65 * a);
    oColor = vec4(vCol * a, 0.0);
}
)";

inline const char* kParticleVS = R"(#version 300 es
layout(location = 0) in highp vec4 aPosSize;
layout(location = 1) in mediump vec4 aColor;
layout(location = 2) in float aMode;
uniform highp mat4 uViewProj;
uniform float uPointScale;
uniform float uMaxPointSize;
uniform float uFogDensity;
out mediump vec4 vCol;
out mediump float vMode;
void main() {
    highp vec4 clip = uViewProj * vec4(aPosSize.xyz, 1.0);
    gl_Position = clip;
    float dist = max(float(clip.w), 0.2);
    gl_PointSize = clamp(aPosSize.w * uPointScale / dist, 1.5, uMaxPointSize);
    float fd = uFogDensity * dist;
    vCol = aColor;
    vCol.a *= mix(0.35, 1.0, exp(-fd * fd));
    vMode = aMode;
}
)";

inline const char* kParticleFS = R"(#version 300 es
precision mediump float;
precision mediump sampler2DArray;
uniform sampler2DArray uTex;
uniform float uSoftLayer;
in mediump vec4 vCol;
in mediump float vMode;
out vec4 oColor;
void main() {
    float a = texture(uTex, vec3(gl_PointCoord, uSoftLayer)).a * vCol.a;
    oColor = vec4(vCol.rgb * a, vMode > 0.5 ? 0.0 : a);  // premultiplied; mode 1 = additive
}
)";

// Water: lakes and rivers. The surface reflects the painted sky (fresnel), shows the lake bed's
// colour shallow -> deep, scrolls two layers of painted ripple lines along the flow, catches the sun
// as a hard toon glint, and draws an anime foam line at the shore (depth baked per vertex).
inline const char* kWaterVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;
layout(location = 2) in mediump vec4 aCol;
layout(location = 3) in highp vec2 aUV;
uniform highp mat4 uViewProj;
out highp vec3 vWorld;
out highp vec2 vUV;
out mediump float vDepth;
out mediump float vFlow;
void main() {
    vWorld = aPos;
    vUV = aUV;
    vDepth = aCol.r * 3.5 - 0.5;
    vFlow = aCol.g * 2.0;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

inline const char* kWaterFSHead = R"(#version 300 es
precision mediump float;
precision mediump sampler2DArray;
in highp vec3 vWorld;
in highp vec2 vUV;
in mediump float vDepth;
in mediump float vFlow;
uniform sampler2DArray uTex;
uniform sampler2DArray uNrm;
uniform sampler2D uSky;
uniform float uRipple;          // texture slice of the ripple pattern
uniform highp float uTime;
uniform highp vec3 uCam;
uniform vec3 uSunDir;
uniform vec3 uSunCol;
uniform vec3 uHemiSky;
uniform vec3 uShallow;
uniform vec3 uDeep;
uniform highp float uSkyRot;
uniform highp float uSkyLift;
uniform float uSkyScale;
uniform vec4 uOvercast;
uniform vec4 uWeather;          // y: rain (ripple rings)
uniform highp vec4 uHaze;       // x, y: distance haze start / full
uniform vec3 uFogCol;
out vec4 oColor;
)";

inline const char* kWaterFSBody = R"(
void main() {
    highp vec3 toCam = uCam - vWorld;
    highp float dist = length(toCam);
    vec3 V = vec3(toCam / dist);
    // flow: rivers scroll along uv.y (metres downstream); lakes drift slowly
    highp vec2 uv = vUV;
    highp vec2 drift = vec2(0.0, -uTime * vFlow);
    highp vec2 uvA = uv * 0.16 + drift * 0.16 + vec2(uTime * 0.011, uTime * 0.004);
    highp vec2 uvB = uv * vec2(-0.23, 0.23) + drift * 0.23 + vec2(-uTime * 0.006, uTime * 0.013);
    vec4 a = texture(uTex, vec3(uvA, uRipple));
    vec4 b = texture(uTex, vec3(uvB, uRipple));
    vec2 nxy = (texture(uNrm, vec3(uvA * 1.7, uRipple)).rg - 0.5) * 2.0;
    vec3 N = normalize(vec3(nxy.x * 0.18, 1.0, nxy.y * 0.18));

    // rain: expanding rings in a jittered grid of 1.1 m cells
    float rings = 0.0;
    if (uWeather.y > 0.01) {
        highp vec2 g = vWorld.xz / 1.1;
        highp vec2 cell = floor(g);
        highp vec2 f = g - cell;
        highp float h = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);
        highp float t = fract(uTime * 0.9 + h);
        highp vec2 c = vec2(fract(h * 7.13), fract(h * 3.71)) * 0.6 + 0.2;
        float r = float(length(f - c));
        rings = smoothstep(0.05, 0.0, abs(r - t * 0.45)) * (1.0 - t) * step(h, uWeather.y * 0.9 + 0.1);
    }

    vec3 R = reflect(-V, N);
    R.y = abs(R.y);
    highp float ry = clamp(R.y, 0.0, 1.0);
    highp float el = asin(ry);
    el -= uSkyLift * sqrt(1.0 - ry * ry);  // cos(asin(y)), without the second transcendental
    highp float su = atan(R.z, R.x) * 0.15915494 + 0.5 + uSkyRot;
    vec3 sky = texture(uSky, vec2(su, 0.5 - el * 0.31830989)).rgb * uSkyScale;
    if (uOvercast.a > 0.0) sky = mix(sky, uOvercast.rgb * 0.8, uOvercast.a * 0.85);

    float depth = vDepth;
    vec3 body = mix(uShallow, uDeep, smoothstep(0.0, 1.8, depth));
    body *= uHemiSky * 0.3 + uSunCol * (max(uSunDir.y, 0.0) * 0.25);
    float ndv = max(dot(N, V), 0.0);
    float t1 = 1.0 - ndv;
    float t2 = t1 * t1;
    float fres = 0.04 + 0.86 * t2 * t2 * t1;
    vec3 col = mix(body, sky, fres);
    // painted ripple lines: where the two scrolling layers cross, plus a faint single layer
    float lines = smoothstep(1.15, 1.45, a.r + b.r) * 0.75 + smoothstep(0.55, 0.85, a.r) * 0.18;
    lines *= 0.6 + 0.4 * b.g;
    col += (uHemiSky * 0.12 + uSunCol * 0.05) * (lines + rings * 1.5) * (1.0 - fres * 0.5);
    // sun glint: hard-edged toon sparkle
    float glint = smoothstep(0.986, 0.993, dot(R, uSunDir)) * (1.0 - uOvercast.a);
    col += uSunCol * glint * (1.5 + 2.0 * a.r);
    // shore foam: a solid band hugging the edge and a thin second line that breathes in and out
    float wob = (a.g - 0.5) * 0.12;
    float foam = 1.0 - smoothstep(0.08, 0.12, depth + wob);
    float line2 = 1.0 - smoothstep(0.0, 0.035, abs(depth - 0.28 - 0.06 * sin(uTime * 1.3 + a.g * 6.0) + wob));
    float fm = max(foam, line2 * 0.85);
    vec3 foamCol = (uHemiSky * 0.35 + uSunCol * 0.3) * 0.9 + 0.05;
    col = mix(col, foamCol, fm);
    float alpha = mix(0.6, 0.94, smoothstep(0.0, 1.0, depth));
    alpha = max(alpha, fm) * smoothstep(-0.02, 0.04, depth);
    float hz = smoothstep(uHaze.x, uHaze.y, length(uCam - vWorld));
    col = mix(col, uFogCol, hz);
    vec3 outc = finalizeColor(col);
    oColor = vec4(outc * alpha, alpha);
}
)";

// ---- GPU-resident grass + flowers (docs/gpu-grass-port.md §1/§3/§4) ----
// Port of the WebGL system's grass.js/air.js. Every blade is one instance of a tiny strip mesh;
// where it stands, how tall it is, what green, and which way it leans is worked out per frame in
// the vertex shader from a seed attribute and two CPU-baked ground maps (tGrassKind/tGrassHeight)
// that follow the camera. Standalone programs like the water pair, not a kLitVS mode: the
// seed/instance plumbing and the tile wrap replace nearly all of the lit uber-vertex-shader.

// Shared by the three vertex shaders (inserted after their #version line, like buildLit's defines).
// PLACE/LEAN are the source's snippets minus what our world has no mechanic for (ride, flood, gust
// fronts, shock rings, whirls). The wind is the source's own gust noise (see grassLean): the
// terrain and chunk blades keep kLitVS's field, so only the GPU grass rolls the source's way.
inline const char* kGrassLib = R"(
uniform highp mat4 uViewProj;
uniform highp vec3 uCam;
uniform highp float uTime;
uniform highp vec2 uTile;         // x: the side of the square the seeds are laid in (metres)
uniform highp vec4 uFade;         // x, y: fade out from..to; z: raggedness; w: inner edge (off: -100)
uniform highp vec4 uWind;         // xy: direction, z: strength
uniform highp vec4 uPush[4];      // xy: position, z: radius, w: strength (0 = off; slot 0 = player)
uniform highp vec4 uGrassMap;     // baked ground rect: x0, z0, 1/size, size (world metres)
uniform mediump vec4 uScorch;     // x ash-pale, y charred, z dried, w grass-gone
uniform mediump vec4 uWeather;    // x: wetness (blades soak, like the terrain)
uniform mediump vec3 uSunDir;
uniform mediump vec3 uSunCol;
uniform mediump vec3 uHemiSky;
uniform mediump vec3 uHemiGround;
uniform mediump vec3 uG1, uG2, uG3, uG4;  // the meadow's greens: fresh, yellow, straw, lush
uniform mediump vec3 uAsh;
uniform mediump vec3 uFrost;
uniform mediump vec4 uPLPos[2];
uniform mediump vec3 uPLCol[2];
uniform highp mat4 uShadowVP;
uniform mediump int uShadowTaps;
uniform mediump float uToon;
uniform mediump sampler2DShadow uShadow;
uniform mediump sampler2D uTGrassKind;    // r presence, g flower density, b scorch, a frost
uniform highp sampler2D uTGrassHeight;    // r exact ground height (vertex texture fetch)

// value noise (air.js): the meadow's patches and the flower drifts live on it
float aHash(highp vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float aNoise(highp vec2 p) {
    highp vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(aHash(i), aHash(i + vec2(1.0, 0.0)), f.x),
               mix(aHash(i + vec2(0.0, 1.0)), aHash(i + vec2(1.0, 1.0)), f.x), f.y);
}

// PLACE: wrap the blade's tile-local seed to the nearest repeat of its tile around the camera,
// sample the ground, and fade in and out with its own ragged edge, so there is never a line where
// the grass stops and nothing pops when the camera crosses a half-tile boundary.
void grassPlace(vec4 seed, out highp vec2 gW, out highp float gDist, out highp float gY,
                out mediump vec4 gKind, out mediump float gKeep) {
    highp vec2 gCell = seed.xy * uTile.x;
    gW = gCell + floor((uCam.xz - gCell) / uTile.x + 0.5) * uTile.x;
    gDist = distance(gW, uCam.xz);
    highp vec2 gUv = (gW - uGrassMap.xy) * uGrassMap.z;
    gY = texture(uTGrassHeight, gUv).r;
    gKind = texture(uTGrassKind, gUv);
    gKeep = 1.0 - smoothstep(uFade.x, uFade.y, gDist + (seed.z - 0.5) * uFade.z);
    gKeep *= smoothstep(uFade.w - 2.0, uFade.w + 2.0, gDist + (seed.w - 0.5) * 3.0);
}

// LEAN: the seed's own lean, the wind over it, and whoever is standing in it. Frost holds it
// stiff. Clamped to 1.5, like the source. The wind is the source's own (grass.js): a noise field
// drifting downwind, squared so gusts are rare and lay it flat - that is what makes their meadow
// visibly roll. The terrain and chunk blades keep kLitVS's travelling-wave field (a shared front
// by a different trick); only the GPU grass moves on this one.
vec2 grassLean(vec2 gW, vec4 seed, float frost, out highp float gust) {
    highp float gAng = seed.z * 18.85;
    vec2 gFace = vec2(cos(gAng), sin(gAng)), gOwn = vec2(-gFace.y, gFace.x);
    gust = aNoise(gW * 0.055 - uWind.xy * uTime * 0.85);
    gust *= gust;
    highp float flutter = sin(uTime * (2.3 + seed.w * 1.7) + seed.z * 40.0 + gW.x * 0.7);
    vec2 gLean = gFace * (0.16 + 0.26 * seed.w) + uWind.xy * uWind.z * (0.22 + 0.95 * gust)
               + gOwn * flutter * 0.06 * uWind.z;
    // and it bends away from whoever is in it
    for (int i = 0; i < 4; i++) {
        vec2 dv = gW - uPush[i].xy;
        highp float dl = length(dv);
        gLean += (dv / max(dl, 0.05)) * (1.0 - smoothstep(0.0, uPush[i].z, dl)) * uPush[i].w;
    }
    gLean *= 1.0 - 0.7 * frost;
    highp float gLL = length(gLean);
    if (gLL > 1.5) gLean *= 1.5 / gLL;
    return gLean;
}

// the meadow's colour at a place (air.js meadow): noise picks between the four greens and the
// root is the tip's shadow; then the ground map's scorch and frost channels char it or rime it.
void meadowGrass(vec2 gW, vec4 seed, vec4 gKind, out mediump vec3 gTip, out mediump vec3 gRoot) {
    float a = aNoise(gW * 0.03 + 3.0) * 0.65 + aNoise(gW * 0.09 + 31.0) * 0.35;
    float lush = aNoise(gW * 0.07 + 17.0), dry = aNoise(gW * 0.016 + 40.0);
    gTip = mix(uG1, uG2, smoothstep(0.3, 0.72, a));
    gTip = mix(gTip, uG3, smoothstep(0.6, 0.86, dry) * 0.45);
    gTip = mix(gTip, uG4, smoothstep(0.58, 0.9, lush) * 0.6);
    gTip *= 0.8 + 0.4 * seed.w;
    gTip = mix(gTip, uG3 * 1.05, step(0.94, seed.z) * 0.7);  // occasional pale stalks
    gRoot = gTip * vec3(0.2, 0.42, 0.5);
    float gChar = max(gKind.b, uScorch.y);
    gTip = mix(gTip, uAsh, gChar);
    gRoot = mix(gRoot, uAsh * 0.6, gChar);
    gTip = mix(gTip, uFrost * 0.94, gKind.a * 0.85);
    gRoot = mix(gRoot, vec3(0.24, 0.42, 0.78), gKind.a * 0.8);
}

// Per-vertex blade lighting (the FIXED_BLADE block's math, folded in as a function): a blade is
// 1-3 px, so the sun and hemisphere terms only need the vertex, the shadow is one fetch, and the
// source's translucent back-light and two point lights ride along here too - the fragment stage
// is then only haze, glitter and finalize. GRASS_CHEAP (the far layer, compiled from the same
// source with a #define) is the source's own fragment philosophy instead: no shadow, no lamps,
// no cel detail - a hemi mix by N.y plus a sun cel and the back-light, which is 3 ALU ops but a
// big part of their look. Same signature and varyings either way, so the FS is shared unchanged.
#ifndef GRASS_CHEAP
void bladeLit(vec3 alb, vec3 N, highp vec3 world, float t, out mediump vec3 col, out mediump float sun) {
    alb *= 1.0 - 0.3 * uWeather.x;
    mediump vec3 V = normalize(uCam - world);
    mediump float ndl = dot(N, uSunDir);
    mediump float cel = smoothstep(-0.47, -0.38, ndl) * (0.45 + 0.3 * clamp(ndl, 0.0, 1.0));
    mediump float back = max(dot(-V, uSunDir), 0.0);
    back *= back;  // the source's pow2 (kLitVS squares twice: these blades are thinner than tufts)
    highp vec3 shadowCoord = (uShadowVP * vec4(world + N * 0.06, 1.0)).xyz;
    mediump float sh = 1.0;
    if (uShadowTaps > 0 && (cel > 0.0 || back > 0.0) &&
        shadowCoord.x > 0.0 && shadowCoord.x < 1.0 &&
        shadowCoord.y > 0.0 && shadowCoord.y < 1.0 && shadowCoord.z < 1.0)
        sh = texture(uShadow, shadowCoord);
    sh = mix(sh, smoothstep(0.35, 0.65, sh), uToon);
    // like the source's lit(): sun reaches the top of the blade, sky its root
    mediump vec3 Ld = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5) * (0.3 + 0.7 * t)
                    + uSunCol * (cel * sh * (0.5 + 0.5 * t));
    col = alb * Ld * 0.31830989;  // 1/pi
    // against the sun a blade is lit through
    col += alb * uSunCol * vec3(0.85, 1.0, 0.3) * (back * sh * t * 0.3);
    for (int i = 0; i < 2; ++i) {  // the two point lights (fires, lanterns)
        highp vec3 dl = uPLPos[i].xyz - world;
        highp float d2 = dot(dl, dl), cutoff = uPLPos[i].w;
        if (d2 < cutoff * cutoff) {
            highp float d = sqrt(d2);
            vec3 l = vec3(dl) / d;
            float r = d / cutoff;
            float fall = clamp(1.0 - r * r * r * r, 0.0, 1.0);
            float att = fall * fall / max(d * d, 1.0);
            float nl = max(dot(N, l), 0.0) * 0.6 + 0.4;  // a blade has no dark side
            col += alb * (uPLCol[i] * (att * nl) * (0.35 + 0.65 * t));
        }
    }
    sun = cel * sh;
}
#else
void bladeLit(vec3 alb, vec3 N, highp vec3 world, float t, out mediump vec3 col, out mediump float sun) {
    alb *= 1.0 - 0.3 * uWeather.x;
    mediump vec3 V = normalize(uCam - world);
    mediump float ndl = dot(N, uSunDir);
    sun = smoothstep(-0.47, -0.38, ndl) * (0.45 + 0.3 * clamp(ndl, 0.0, 1.0));
    mediump vec3 Ld = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5) * (0.3 + 0.7 * t)
                    + uSunCol * (sun * (0.5 + 0.5 * t));
    col = alb * Ld * 0.31830989;  // 1/pi
    // against the sun a blade is lit through
    mediump float back = max(dot(-V, uSunDir), 0.0);
    back *= back;
    col += alb * uSunCol * vec3(0.85, 1.0, 0.3) * (back * t * 0.3);
}
#endif
)";

// One blade strip, instanced. Outputs are packed like kLitVS's: two vec4s + a vec3.
inline const char* kGrassVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;   // the strip: x -1..1 across, y 0..1 up the blade
layout(location = 5) in highp vec4 aSeed;  // per instance: xy tile-local place, z/w its character
uniform highp vec3 uSize;      // x half width, y height, z how much wider with distance

out highp vec4 vA;        // world position xyz, t up the blade
out mediump vec4 vBlade;  // the finished pre-tonemap colour (lit per vertex)
out mediump vec3 vAux;    // frost, the sun that reached it, spare

void main() {
    highp vec2 gW; highp float gDist, gY; mediump vec4 gKind; mediump float gKeep;
    grassPlace(aSeed, gW, gDist, gY, gKind, gKeep);
    highp float gust;
    vec2 gLean = grassLean(gW, aSeed, gKind.a, gust);
    highp float gLL = min(length(gLean), 1.5);
    // growth from the ground's presence channel, height and width from the seed
    float gGrow = smoothstep(0.35, 0.6, gKind.r);
    float gH = uSize.y * (0.5 + 0.8 * aSeed.w * aSeed.w + 0.25 * aSeed.z) * gGrow * gKeep
             * (0.75 + 0.6 * aNoise(gW * 0.06 + 9.0));
    // scorched: four blades in five are gone, in drifts, and what is left is short
    gH *= 1.0 - uScorch.w * mix(0.45, 1.0, step(fract(aSeed.z * 7.31 + aSeed.w * 3.7),
                                               0.55 + 0.4 * aNoise(gW * 0.21 + 4.0)));
    highp float gWd = uSize.x * (0.7 + 0.6 * aSeed.z) * (1.0 + gDist * uSize.z) * step(0.001, gH);
    highp float gT = aPos.y;
    // its width is turned mostly square to the eye: a blade is never seen edge-on
    vec2 gToEye = normalize(uCam.xz - gW + 1e-4), gSq = vec2(-gToEye.y, gToEye.x);
    highp float gAng = aSeed.z * 18.85;
    vec2 gOwn = vec2(-sin(gAng), cos(gAng));
    vec2 gAcross = normalize(mix(gOwn * sign(dot(gOwn, gSq) + 1e-4), gSq, 0.6));
    highp vec3 world = vec3(gW.x, gY - 0.03, gW.y);
    world.xz += gLean * gT * gT * gH + gAcross * aPos.x * gWd * pow(1.0 - gT, 0.7);
    world.y += gH * gT * (1.0 - 0.3 * gLL * gLL * gT);
    // colour root..tip, then per-vertex light (the FIXED_BLADE philosophy, see kGrassLib)
    mediump vec3 gTip, gRoot;
    meadowGrass(gW, aSeed, gKind, gTip, gRoot);
    mediump vec3 alb = mix(gRoot, gTip, smoothstep(0.0, 0.85, gT));
    mediump vec3 N = normalize(vec3(gAcross.x * 0.4, 1.0, gAcross.y * 0.4));
    mediump vec3 col;
    mediump float sun;
    bladeLit(alb, N, world, gT, col, sun);
    // the crest of the gust the lean rode catches the sun (the source's vGust sparkle)
    vBlade = vec4(col + uSunCol * (0.07 * sun * gust * gT * gT), 1.0);
    vA = vec4(world, gT);
    vAux = vec3(gKind.a, sun, 0.0);
    gl_Position = uViewProj * vec4(world, 1.0);
}
)";

inline const char* kGrassFSHead = R"(#version 300 es
precision mediump float;
precision mediump sampler2DShadow;
in highp vec4 vA;
in mediump vec4 vBlade;
in mediump vec3 vAux;
#define vWorld vA.xyz
uniform highp vec3 uCam;
uniform highp float uTime;
uniform mediump vec4 uHaze;      // x, y: distance haze start / full
uniform mediump vec3 uFogCol;
uniform mediump vec3 uFogSunCol;
uniform mediump vec3 uSkySunDir;
out vec4 oColor;
float aHash(highp vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
)";

inline const char* kGrassFSBody = R"(
void main() {
    vec3 c = vBlade.rgb;
    highp vec3 toCam = uCam - vWorld;
    highp float dist = length(toCam);
    // distance haze: the same melt into the horizon colour the blade path uses
    float hz = smoothstep(uHaze.x, uHaze.y, float(dist));
    if (hz > 0.0) {
        vec3 V = vec3(toCam / max(dist, 1e-3));
        float sv = pow(max(dot(-V, uSkySunDir), 0.0), 6.0);
        c = mix(c, mix(uFogCol, uFogSunCol, sv), hz);
    }
    // rimed, it glitters: here and there a crystal catches the sun, never the same one for long
    if (vAux.x > 0.03) {
        highp vec2 gq = floor(vWorld.xz * 46.0 + vWorld.y * 23.0);
        highp float gh = aHash(gq);
        c += vec3(1.3, 1.6, 2.0) * vAux.x
           * step(0.95, aHash(gq + floor(uTime * 3.0 + gh * 5.0)))
           * (0.3 + 0.7 * vA.w) * (0.4 + 0.6 * vAux.y);
    }
    oColor = vec4(finalizeColor(c), 1.0);
}
)";

// Flower stems: a 5-vertex strip, the same PLACE/LEAN/FLOWER code, lit per vertex and drawn opaque
// with the grass (the source's stems are a uG4 ramp; flowers stand in the same tiling as grass).
inline const char* kFlowerStemVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;   // the strip: x -1..1 across, y 0..1 up the stem
layout(location = 5) in highp vec4 aSeed;

out highp vec4 vA;
out mediump vec4 vBlade;
out mediump vec3 vAux;

void main() {
    highp vec2 gW; highp float gDist, gY; mediump vec4 gKind; mediump float gKeep;
    grassPlace(aSeed, gW, gDist, gY, gKind, gKeep);
    highp float gGust;  // unused here: stems don't sparkle
    vec2 gLean = grassLean(gW, aSeed, gKind.a, gGust);
    highp float gLL = min(length(gLean), 1.5);
    // FLOWER: which flower grows here, and whether one does (kinds keep to their own drifts)
    float fZone = aNoise(gW * 0.045 + 70.0), fPick = fract(aSeed.z * 7.13 + aSeed.w * 3.7);
    float fKind = fZone < 0.34 ? (fPick < 0.7 ? 0.0 : 3.0) : fZone < 0.52 ? (fPick < 0.75 ? 1.0 : 2.0)
               : fZone < 0.7 ? (fPick < 0.65 ? 2.0 : 4.0) : (fPick < 0.6 ? 3.0 : 1.0);
    float fThere = step(aSeed.w, min(1.0, gKind.g * 1.15)) * gKind.r * gKeep
                 * (1.0 - smoothstep(0.1, 0.5, gKind.b)) * (1.0 - 0.7 * gKind.a);
    float fTall = (fKind < 0.5 ? 0.46 : fKind < 1.5 ? 0.42 : fKind < 2.5 ? 0.34 : fKind < 3.5 ? 0.3 : 0.38)
                * (0.75 + 0.5 * aSeed.z) * fThere;
    highp float fT = aPos.y;
    // billboard the stem's width around the view axis, lean its whole length
    vec2 fToEye = normalize(uCam.xz - gW + 1e-4), fSq = vec2(-fToEye.y, fToEye.x);
    highp vec3 world = vec3(gW.x, gY - 0.02, gW.y);
    world.xz += gLean * 0.42 * fTall * fT * fT + fSq * aPos.x * 0.007 * step(0.001, fTall);
    world.y += fTall * (1.0 - 0.12 * gLL * gLL) * fT;
    // the uG4 green ramp, lit per vertex like the blades
    mediump vec3 N = normalize(vec3(fSq.x * 0.4, 1.0, fSq.y * 0.4));
    mediump vec3 col;
    mediump float sun;
    bladeLit(uG4 * (0.55 + 0.5 * fT), N, world, fT, col, sun);
    vA = vec4(world, fT);
    vBlade = vec4(col, 1.0);
    vAux = vec3(0.0, sun, 0.0);  // stems don't glitter
    gl_Position = uViewProj * vec4(world, 1.0);
}
)";

// Flower heads: a quad at the stem top, expanded in view space (the source's project_vertex
// replace) so heads stay square to the eye - the only billboard-style expansion in the engine.
inline const char* kFlowerHeadVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;   // the quad: xy -1..1
layout(location = 5) in highp vec4 aSeed;
uniform highp mat4 uView;
uniform highp mat4 uProj;
uniform mediump vec3 uPetal[5];

out mediump vec2 vC;              // the quad's -1..1: the petal SDF's domain
flat out mediump vec3 vKind;      // petal count, seed.z, the head's half-size
out mediump vec3 vCol;
out highp vec4 vA;                // world position (the stem top)

void main() {
    highp vec2 gW; highp float gDist, gY; mediump vec4 gKind; mediump float gKeep;
    grassPlace(aSeed, gW, gDist, gY, gKind, gKeep);
    highp float gGust;  // unused here: heads don't sparkle
    vec2 gLean = grassLean(gW, aSeed, gKind.a, gGust);
    highp float gLL = min(length(gLean), 1.5);
    float fZone = aNoise(gW * 0.045 + 70.0), fPick = fract(aSeed.z * 7.13 + aSeed.w * 3.7);
    float fKind = fZone < 0.34 ? (fPick < 0.7 ? 0.0 : 3.0) : fZone < 0.52 ? (fPick < 0.75 ? 1.0 : 2.0)
               : fZone < 0.7 ? (fPick < 0.65 ? 2.0 : 4.0) : (fPick < 0.6 ? 3.0 : 1.0);
    float fThere = step(aSeed.w, min(1.0, gKind.g * 1.15)) * gKind.r * gKeep
                 * (1.0 - smoothstep(0.1, 0.5, gKind.b)) * (1.0 - 0.7 * gKind.a);
    float fTall = (fKind < 0.5 ? 0.46 : fKind < 1.5 ? 0.42 : fKind < 2.5 ? 0.34 : fKind < 3.5 ? 0.3 : 0.38)
                * (0.75 + 0.5 * aSeed.z) * fThere;
    highp vec3 fTop = vec3(gW.x, gY, gW.y);
    fTop.xz += gLean * 0.42 * fTall;
    fTop.y += fTall * (1.0 - 0.12 * gLL * gLL);
    float fSize = (fKind < 0.5 ? 0.085 : fKind < 1.5 ? 0.06 : fKind < 2.5 ? 0.055 : fKind < 3.5 ? 0.04 : 0.07)
                * (0.8 + 0.4 * aSeed.w) * step(0.001, fTall);
    vC = aPos.xy;
    vKind = vec3(fKind < 0.5 ? 4.0 : fKind < 1.5 ? 8.0 : fKind < 2.5 ? 13.0 : fKind < 3.5 ? 5.0 : 1.0,
                 aSeed.z, fSize);
    vCol = uPetal[int(fKind)] * (0.82 + 0.36 * aSeed.w);
    vA = vec4(fTop, 1.0);
    // expand in view space, after the stem has been put where it stands
    highp vec4 mv = uView * vec4(fTop, 1.0);
    mv.xy += aPos.xy * fSize;
    gl_Position = uProj * mv;
}
)";

inline const char* kFlowerHeadFSHead = R"(#version 300 es
precision mediump float;
in mediump vec2 vC;
flat in mediump vec3 vKind;
in mediump vec3 vCol;
in highp vec4 vA;
#define vWorld vA.xyz
uniform highp vec3 uCam;
uniform mediump vec4 uScorch;     // y charred, z dried
uniform mediump vec3 uSunDir;
uniform mediump vec3 uSunCol;
uniform mediump vec3 uHemiSky;
uniform mediump vec3 uHemiGround;
uniform mediump vec4 uHaze;      // x, y: distance haze start / full
uniform mediump vec3 uFogCol;
uniform mediump vec3 uFogSunCol;
uniform mediump vec3 uSkySunDir;
out vec4 oColor;
)";

inline const char* kFlowerHeadFSBody = R"(
void main() {
    // the shape of a head, by how many petals it has (grass.js HEAD, verbatim): fR is 0 at the
    // petal's middle and 1 at its edge
    float fN = vKind.x, fRad = length(vC), fAng = atan(vC.y, vC.x), fR, fEye = 0.0, fTone = 0.0;
    if (fN < 1.5) {
        // a tuft: several small florets, each its own hashed place and tone (hashes in highp:
        // the sin*43758 trick is meaningless at mediump's 10-bit mantissa)
        fR = 2.0;
        for (int i = 0; i < 6; i++) {
            float fi = float(i);
            highp vec2 h = fract(sin(vec2(fi * 12.9898 + vKind.y * 91.7, fi * 78.233 + vKind.y * 47.3)) * 43758.5453);
            float r = length(vC - (h - 0.5) * 1.1) / 0.42;
            if (r < fR) { fR = r; fTone = h.x * 2.0 - 1.0; }
        }
    } else {
        // petals: a radial SDF with a rotationally repeating angular term
        float turn = fAng / 6.2832 * fN + vKind.y, k = abs(fract(turn) - 0.5) * 2.0;
        highp float hl = fract(sin(floor(turn) * 91.3 + vKind.y * 7.0) * 437.5);
        float L = fN > 9.5 ? 0.78 + 0.2 * hl : 0.72 + 0.26 * sqrt(1.0 - k * k);
        float wide = fN > 9.5 ? 0.7 * sin(3.1416 * clamp(fRad / L, 0.0, 1.0)) + 0.1 : 2.0;
        fR = max(fRad / L, k / wide);
        fTone = k * 2.0 - 1.0;
        fEye = step(fRad, fN > 9.5 ? 0.3 : 0.2);
        if (fEye > 0.5) fR = fRad;
    }
    float fAA = fwidth(fR) + 1e-4, fA = 1.0 - smoothstep(1.0 - fAA, 1.0 + fAA, fR);
    if (fA < 0.03) discard;
    vec3 fAlb = vCol * (1.0 + 0.16 * fTone);
    // scorched: dried to straw first, then charred
    fAlb = mix(fAlb, vec3(dot(fAlb, vec3(0.35, 0.5, 0.15))) * vec3(1.5, 1.05, 0.4), uScorch.z * 0.7);
    fAlb = mix(fAlb, vec3(0.04, 0.03, 0.025), uScorch.y);
    // the eye's colour, fixed per kind (13 petals orange, 8 dark, 5 amber, 4 near-black)
    fAlb = mix(fAlb, fN > 9.5 ? vec3(0.9, 0.5, 0.03) : fN > 6.5 ? vec3(0.03, 0.03, 0.2)
                     : fN > 4.5 ? vec3(0.75, 0.38, 0.02) : vec3(0.02, 0.015, 0.03), fEye);
    // heads face the eye, so they light like a camera-facing card, plus the source's back-light
    highp vec3 toCam = uCam - vWorld;
    highp float dist = length(toCam);
    vec3 fV = vec3(toCam / max(dist, 1e-3));
    float ndl = dot(fV, uSunDir);
    float cel = smoothstep(-0.47, -0.38, ndl) * (0.45 + 0.3 * clamp(ndl, 0.0, 1.0));
    float back = max(dot(-fV, uSunDir), 0.0);
    back *= back;
    vec3 Ld = mix(uHemiGround, uHemiSky, 0.75) + uSunCol * (cel);
    vec3 fC = fAlb * Ld * 0.31830989 + fAlb * uSunCol * (back * 0.5);
    float hz = smoothstep(uHaze.x, uHaze.y, float(dist));
    if (hz > 0.0) {
        float sv = pow(max(dot(fV, uSkySunDir), 0.0), 6.0);
        fC = mix(fC, mix(uFogCol, uFogSunCol, sv), hz);
    }
    // premultiplied: drawn after the opaque grass, blended, depth test on
    oColor = vec4(finalizeColor(fC) * fA, fA);
}
)";

// Rain: thin streak lines (GL_LINES), premultiplied colour per vertex.
inline const char* kLineVS = R"(#version 300 es
layout(location = 0) in highp vec3 aPos;
layout(location = 1) in mediump vec4 aColor;
uniform highp mat4 uViewProj;
out mediump vec4 vCol;
void main() {
    vCol = aColor;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

inline const char* kLineFS = R"(#version 300 es
precision mediump float;
in mediump vec4 vCol;
out vec4 oColor;
void main() { oColor = vec4(vCol.rgb * vCol.a, vCol.a); }
)";

}  // namespace ash::shaders

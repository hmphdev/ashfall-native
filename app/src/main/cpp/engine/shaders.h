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
#ifdef FAST_CEL_CUTOUT
uniform highp vec4 uPLPos[2];
uniform mediump vec3 uPLCol[2];
uniform mediump vec3 uSkySunDir;
#endif

// Outputs packed into full vectors: Mali stores every vertex's outputs to memory between the
// vertex and fragment stages, a slot per output, and that store was the vertex stage's bottleneck
// (Mali-G52: 21 -> 15 cycles per vertex). Same values, fewer slots.
out highp vec4 vA;     // world position xyz, uv.x
out highp vec4 vB;     // shadow-map coordinate xyz, uv.y
out mediump vec4 vC;   // normal xyz, texture layer
out mediump vec4 vCol;
out mediump vec3 vPrm;
#if defined(FIXED_MODE) && FIXED_MODE == 5
out mediump vec2 vGroundWaves;
#endif
#if FIXED_BLADE
out mediump vec3 vBlade;   // blades only: the finished pre-tonemap colour, computed per vertex
#endif

void main() {
    highp vec4 wp;
    mediump vec3 n;
    mediump float wind = aPrm.w;
    // Both terrain variants consume the chunk grid directly in world space. Its normal
    // matrix is identity, wind byte zero and distance fade disabled on every draw.
#if defined(FIXED_MODE) && FIXED_MODE == 5
    wp = vec4(aPos, 1.0);
    n = normalize(aNrm.xyz);
    wind = 0.0;
    // Static brightness swells span tens of metres. Interpolate them on the 2/4 m
    // grid instead of evaluating eight highp sines on every ground pixel.
    highp vec2 fg = sin(aPos.xz * vec2(0.0861, 0.0713) + vec2(0.0, 1.7))
                  * sin(aPos.xz * vec2(-0.0647, 0.0931) + vec2(3.1, 0.0));
    highp vec2 fg2 = sin(aPos.xz * vec2(0.2317, -0.1709) + vec2(5.2, 0.9))
                   * sin(aPos.xz * vec2(0.1409, 0.2877) + vec2(0.0, 2.3));
    vGroundWaves = vec2(fg.x * fg.y, fg2.x * fg2.y);
#else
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
        // These non-skinned passes only draw vertices already in world space:
        // foliage (including its depth pass), blades, street decals and hulls.
        // Mode 0 is shared with moving embers; flames and characters move too.
#if defined(FIXED_MODE) && !FIXED_SKIN && (FIXED_BLADE || FIXED_MODE == 1 || FIXED_MODE == 2 || FIXED_MODE == 3 || FIXED_MODE == 6 || FIXED_MODE == 7 || FIXED_MODE == 8)
        wp = vec4(aPos, 1.0);
        n = normalize(aNrm.xyz);
#else
        wp = uModel * vec4(aPos, 1.0);
        n = normalize(uNrmMat * aNrm.xyz);
#endif
        if (wind > 0.0) {
            // One world-space wind field for everything that moves: a low-frequency travelling gust
            // front plus two cross waves. Every wind-weighted mesh samples the same field, so a gust
            // rolls through grass, leaves and reeds together instead of each thing moving on its own.
            highp vec2 p = wp.xz;
            highp float gust = 0.55 + 0.45 * sin(dot(p, vec2(0.031, 0.012)) - uTime * 0.33);
            highp float wave = sin(dot(p, vec2(0.16, 0.05)) - uTime * 1.1)
                             + 0.55 * sin(dot(p, vec2(0.07, -0.11)) - uTime * 0.7 + 1.7);
            // per-blade phase from a position hash: blades in one tuft don't move as a single sheet
            // Fine-grass ribbons encode one negative UV.y phase per whole blade.
            // Hashing the two edges separately can pull them centimetres apart in wind.
#if FIXED_BLADE
            highp float bh = aUV.y < -0.5 ? -1.0 - aUV.y : fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
#else
            highp float bh = fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
#endif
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
#endif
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
#ifdef FAST_CEL_CUTOUT
    // Same pre-billboard sample point as the full material. Pack the unshadowed and
    // shadowable light separately so a card still receives fine shadow silhouettes.
    highp vec3 toCam = uCam - wp.xyz;
    highp float dist = length(toCam);
    mediump vec3 V = toCam / max(dist, 0.001);
    mediump vec3 N = n;
    // Approximate two-sided static cards; wind-weighted crowns keep their authored normals.
    if (wind == 0.0 && dot(N, V) < 0.0) N = -N;
    mediump float ndl = dot(N, uSunDir);
    mediump float wrap = wind > 0.0 ? 0.45 : 0.0;
    mediump float cel = smoothstep(-0.02 - wrap, 0.07 - wrap, ndl) * (0.45 + 0.3 * max(ndl, 0.0));
    mediump float back = max(dot(-V, uSunDir), 0.0);
    back *= back;
    cel += back * back * 0.9 * min(wind * 2.0, 1.0);
    mediump vec3 fill = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5) * vec3(0.92, 0.86, 1.04);
    for (int i = 0; i < 2; ++i) {
        highp vec3 dl = uPLPos[i].xyz - wp.xyz;
        highp float d2 = dot(dl, dl), r2 = uPLPos[i].w * uPLPos[i].w;
        if (d2 < r2) {
            mediump float q = d2 / r2;
            mediump float fall = 1.0 - q * q;
            mediump float nl = max(dot(N, dl * inversesqrt(max(d2, 1e-6))), 0.0);
            if (wind > 0.0) nl = nl * 0.6 + 0.4;
            fill += uPLCol[i] * (0.7 * smoothstep(0.0, 0.15, nl) * fall * fall / max(d2, 1.0));
        }
    }
    mediump float rim = 1.0 - max(dot(N, V), 0.0);
    rim *= rim;
    mediump vec3 tint = vCol.rgb;
    vCol.rgb = tint * (fill * 0.31830989 + uSunCol * (rim * rim * smoothstep(-0.4, 0.3, ndl) * 0.35) + aPrm.z * 4.0);
    vPrm = tint * uSunCol * (cel * 0.31830989);
    if (aPrm.z > 0.995) { vCol.rgb = tint; vPrm = vec3(0.0); }
    vA.x = dist;
    vCol.a = pow(max(dot(-V, uSkySunDir), 0.0), 6.0);
#endif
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
#if !defined(FIXED_MODE) || (FIXED_MODE >= 1 && FIXED_MODE <= 2) || FIXED_MODE == 7 || FIXED_MODE == 8
    // ---- leaf dabs ---- (cutout programs only: trunks/cards in the other modes carry their ink
    // outline width in aNrm.w, and must never be billboarded)
    // aNrm.w is 0 for every card; a dab quad marks itself with its half-size there (byte/127 * 0.508 m).
    // The crown normal (aNrm.xyz) lights it as the round mass it belongs to, and the four corners
    // share the dab's centre position, so the wind above moves the whole touch.
    // Billboarding is cylindrical in world space: no view/projection uniform split needed, and it
    // comes out upright (cameras and leaves both live under steep angles).
    if (aNrm.w > 0.0) {
        highp vec3 toCam = uCam - wp.xyz;
        // upright cylindrical billboard; swap the reference axis when the view is near-vertical
        highp vec3 ref = abs(normalize(toCam).y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        highp vec3 bR = normalize(cross(ref, toCam));
        highp vec3 bU = normalize(cross(toCam, bR));
        // stable per-dab spin (all four corners hash the same centre)
        highp float hsh = fract(sin(dot(wp.xz + wp.y, vec2(12.9898, 78.233))) * 43758.5453);
        highp float ba = hsh * 6.2832, cs = cos(ba), sn = sin(ba);
        highp vec2 c = aUV * 2.0 - 1.0;
        c = vec2(c.x * cs - c.y * sn, c.x * sn + c.y * cs);
        wp.xyz += (bR * c.x + bU * c.y) * (aNrm.w * 0.508);
    }
#endif
    gl_Position = uViewProj * wp;
#if !defined(FIXED_MODE) || FIXED_MODE != 5
    if (uFade.y > 0.0 && aCol.a > 0.0 && length(uCam - wp.xyz) > aCol.a * 510.0 * uFade.x)
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
#endif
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
#if defined(FIXED_MODE) && FIXED_MODE == 5
in mediump vec2 vGroundWaves;
#endif
#if FIXED_BLADE
in mediump vec3 vBlade;
#endif

// The anti-tiling UV displacement is compiled out by the preview harness only (see the uMode == 5
// terrain branch); the shipped renderer never defines it, so this default keeps production on.
#ifndef ANTI_TILE_OFF
#define ANTI_TILE_OFF 0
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
uniform sampler2D uSnowMask;   // footprints: r pressed depth, gb slope x/z, a rim
uniform highp vec4 uSnowRect;  // xy centre xz, z 1/span, w strength (0 = off)
#ifndef Q_PROCEDURAL
#define Q_PROCEDURAL 0
#endif
#ifndef Q_ALPHA_MASK
#define Q_ALPHA_MASK 0  // 1: AA-smoothed cutout edges (see the mode 2/7 tests below)
#endif
#ifndef Q_PCSS
#define Q_PCSS 0  // 1: PCSS - blocker search + penumbra PCF against the depth map (see shadowAt)
#endif
#ifndef Q_GTAO
#define Q_GTAO 0  // 1: GTAO - ambient scaled by the half-res AO buffer (see the lighting tail)
#endif
#if Q_PCSS
uniform sampler2D uShadowRaw;   // PCSS moments: blurred E[d], E[d^2] half-res depth map (unit 6)
uniform highp vec4 uPcssParams; // xy: blocker-search radius in texels (x = sharp map, y = moments map), z: sun radius (m), w: unused
#endif
#if Q_GTAO
uniform sampler2D uAo;          // GTAO ambient-occlusion texture (unit 7); white = no occlusion
uniform highp vec4 uAoParams;   // x: ao strength, yz: 1/sceneMax uv scale, w unused
#endif
uniform sampler2DArray uProc;  // procedural detail: grey height, alpha matte roughness
uniform sampler2DArray uProcN; // procedural tangent-space normals (rg = xy)
uniform highp vec3 uDispCentre;  // procedural detail fade centre (shadow centre, or camera)
uniform vec3 uGlowCol;
// LOD crossfade. Only the dedicated dither variants declare it (uLodAlpha >= 0 keeps that
// fraction of pixels; negative means keep the complementary fraction, so the two tiers tile
// the screen exactly). Normal programs have no discard at all.
#ifdef LOD_DITHER
uniform float uLodAlpha;
#endif

out vec4 oColor;
)";

inline const char* kLitFSBody = R"(
const float PI = 3.14159265;

#if Q_PCSS
float shadowAt(highp vec3 s) {
#if Q_SHADOW_TAPS == 0
    return 1.0;  // shadows switched off in the settings
#endif
    if (uShadowTaps < 1) return 1.0;
    if (s.x <= 0.0 || s.x >= 1.0 || s.y <= 0.0 || s.y >= 1.0 || s.z >= 1.0) return 1.0;
    if ((uDebug & 128) != 0 || uPcssParams.w < 0.5) return texture(uShadow, s);  // probe, or moments not captured yet
    {
        // Blocker search on the blurred moments map (half res): E[d] is sampled at
        // offsets in MOMENTS texels (uPcssParams.y), converted from the sharp texel.
        float avgBlocker = 0.0; int samples = 0;
        highp float rawTexel = uShadowTexel * 2.0;  // moments map is half the shadow size
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                vec2 sd = texture(uShadowRaw, s.xy + vec2(dx, dy) * rawTexel * uPcssParams.y * 0.5).rg;
                if (sd.r < s.z) { avgBlocker += sd.r; ++samples; }
            }
        if (samples == 0) return 1.0;
        avgBlocker /= float(samples);
        float penumbra = (s.z - avgBlocker) / max(avgBlocker, 1e-4);
        // Radius in SHARP texels (uPcssParams.x is the sun-radius scale, kept for parity
        // with the search radius): the similar-triangles penumbra scaled to texels.
        float radius = clamp(uPcssParams.z * penumbra * 24.0, 0.5, 12.0);
        float sum = texture(uShadow, s) * 0.5;
        vec2 off = vec2(uShadowTexel) * radius;
        sum += 0.125 * (texture(uShadow, vec3(s.xy + vec2( off.x, 0.0), s.z))
                      + texture(uShadow, vec3(s.xy + vec2(-off.x, 0.0), s.z))
                      + texture(uShadow, vec3(s.xy + vec2(0.0,  off.y), s.z))
                      + texture(uShadow, vec3(s.xy + vec2(0.0, -off.y), s.z)));
        return sum;
    }
}
#else
float shadowAt(highp vec3 s) {
#if Q_SHADOW_TAPS == 0
    return 1.0;  // shadows switched off in the settings
#endif
    if (uShadowTaps < 1) return 1.0;  // far chunk: the haze has already faded shadows to nothing
    if (s.x <= 0.0 || s.x >= 1.0 || s.y <= 0.0 || s.y >= 1.0 || s.z >= 1.0) return 1.0;
#ifdef FAST_CEL_CUTOUT
    return texture(uShadow, s);  // one filtered comparison on the fill-limited presets
#else
    if ((uDebug & 128) != 0 || uShadowTaps < 2 || Q_SHADOW_TAPS < 2) return texture(uShadow, s);
    highp float o = uShadowTexel * 0.85;
    float sum = texture(uShadow, vec3(s.xy + vec2(-o, -o), s.z))
              + texture(uShadow, vec3(s.xy + vec2( o, -o), s.z))
              + texture(uShadow, vec3(s.xy + vec2(-o,  o), s.z))
              + texture(uShadow, vec3(s.xy + vec2( o,  o), s.z));
    return sum * 0.25;
#endif
}
#endif  // Q_PCSS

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
#ifdef LOD_DITHER
    // The same screen-space hash as finalizeColor(): stable per pixel, so the prepass and the
    // colour pass (and both LOD tiers) agree on the exact same coverage. Discard runs before
    // any texture fetch or lighting; the branch folds away entirely when uLodAlpha is 1.
    if (uLodAlpha != 1.0) {
        float cut = uLodAlpha >= 0.0 ? uLodAlpha : 1.0 + uLodAlpha;
        float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        if (uLodAlpha >= 0.0 ? n >= cut : n < cut) discard;
    }
#endif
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
#if Q_ALPHA_MASK
    // Alpha masking: the hard 0.5 test aliases at grazing angles and under
    // minification. Widen the cutoff by half the screen-space alpha slope so
    // edge texels blend out over ~1 pixel instead of popping; the discard
    // itself stays (early-Z / depth write), only its threshold moves. The
    // clamp is load-bearing: fwidth is a SUM of |dFdx|+|dFdy|, so a binary
    // silhouette edge routinely gives fw >= 1 and an unclamped widening would
    // disable the test there (alpha~0 texels drawing solid). Mode 8 (the
    // colour pass after the mode 7 prepass below) never discards: its
    // coverage agrees with the prepass through depth + GL_EQUAL, so the
    // prepass below uses this identical clamped test.
#ifndef LOD_DITHER
    if (uMode == 2 && alpha < max(0.5 - 0.5 * fwidth(alpha), 0.25)) discard;
#else
    if (uMode == 2 && alpha < 0.5) discard;  // dither discard above makes fwidth undefined here
#endif
#else
    if (uMode == 2 && alpha < 0.5) discard;
#endif
#endif
    if (uMode == 3) alpha = vCol.a;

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
#if Q_ALPHA_MASK
#ifndef LOD_DITHER
        if (alpha < max(0.5 - 0.5 * fwidth(alpha), 0.25)) discard;  // same widened test as mode 2
#else
        if (alpha < 0.5) discard;  // dither discard above makes fwidth undefined here
#endif
#else
        if (alpha < 0.5) discard;
#endif
#endif
        oColor = vec4(0.0);
        return;
    }
#ifdef FAST_CEL_CUTOUT
    highp float dist = vA.x;
    float sh = 1.0;
#if Q_SHADOW_TAPS > 0 && (FIXED_DEBUG & 256) == 0
    if (dist < uHaze.w) {
        float fade = smoothstep(uHaze.z, uHaze.w, dist);
        sh = smoothstep(0.35, 0.65, mix(shadowAt(vShadow), 1.0, fade));
    }
#endif
    vec3 col = tex.rgb * (vCol.rgb + vPrm * sh);
    float hz = smoothstep(uHaze.x, uHaze.y, dist);
    col = mix(col, mix(uFogCol, uFogSunCol, vCol.a), hz);
#else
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
    // Procedural detail (terrain only): a world-space tileable noise layer that
    // breaks up the pack textures' repeat at close range and fades with
    // distance. Its UV is world metres, so no new attribute is needed; the
    // samplers are bound by the renderer and the blend is distance-gated here.
    vec2 procNxy = vec2(0.0);
    vec3 glow = vec3(0.0);
    float snowD = 0.0, snowR = 0.0;
    vec2 snowN = vec2(0.0);
    if (uMode == 5) {
        highp vec2 uvw = vUVL.xy;
        float w0 = vCol.a, w1 = vPrm.x, w2 = vPrm.y;
        float w3 = max(1.0 - w0 - w1 - w2, 0.0);
        // Anti-tiling. Every layer repeats on its own fixed world grid, so one 2.6-4 m tile stamps the
        // same plaid across a whole plain: from ~100 m out the eye reads the lattice, not the painting.
        //
        // The fix is to WARP the UV, not to add a second grid. Two copies of the same image at different
        // pitches and angles still lay down two regular lattices and still read as lattice - measured:
        // blending a 0.18x rotated copy of the dominant layer in at 0.40 left a 176 px repeat at 0.216
        // autocorrelation, and at 0.75 it got WORSE (0.241). Displacement is what removes a repeat,
        // because no straight line of the tile survives at any scale.
        //
        // One coarse sample does two jobs: it displaces the UV here, and it supplies the meadow's wind
        // phase below. Sampled from the PRE-warp UV, so the wind field stays world-locked. Amplitude
        // grows with distance: close up the tile is read as material and stays crisp; far out a metre of
        // wobble is invisible as wobble but fatal to a lattice.
        //
        // ANTI_TILE_OFF keeps the same fetch count and skips only the displacement, so the preview can
        // render both and measure the real effect. Judging this by feel produced three wrong attempts.
        highp vec2 puvw = uvw;  // pre-warp, world-locked (see the procedural sample below)
        highp vec3 coarse = texture(uTex, vec3(uvw * 0.034 + vec2(17.3, 41.9), uTerrainL.x)).rgb;
#if !ANTI_TILE_OFF
        highp float warpAmp = smoothstep(16.0, 80.0, distance(uCam, vWorld)) * 0.9;
        uvw += (coarse.gb - 0.5) * warpAmp;
#endif
        highp vec3 u0 = vec3(uvw / uTerrainT.x, uTerrainL.x);
        vec4 acc = texture(uTex, u0);
        acc *= w0;
        // The flat-shading probe (uDebug & 8192) returns vCol.rgb * tex.rgb early, and nothing in the
        // terrain path used to write `tex`, so probing the ground showed a constant splat weight and
        // looked like the texture was flat. Publish the sampled albedo so the probe means what it says.
        tex = acc;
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
        // Procedural world-space detail: multiplies the albedo by tileable
        // noise (1 tile per ~3 m) and nudges roughness; fades out by 45 m so
        // the far field, which the anti-tiling warp already handles, is free.
        // The fade centre is the shadow map centre (the camera when shadows
        // are off): the detail appears in the same disc the shadow map covers,
        // so neither steps in ahead of the other.
#if Q_PROCEDURAL
        {
            highp float dProc = distance(uDispCentre, vWorld);
            float procFade = 1.0 - smoothstep(18.0, 45.0, dProc);
            if (procFade > 0.001) {
                vec4 pd = texture(uProc, vec3(puvw * 0.33, 0.0));
                albedo *= 1.0 + (pd.r - 0.5) * procFade * 0.7;
                rough = mix(rough, pd.a, procFade * 0.25);
#if Q_NORMAL_MAP
                if (useNm) procNxy = (texture(uProcN, vec3(puvw * 0.33, 0.0)).rg * 2.0 - 1.0) * procFade * 0.6;
#endif
            }
        }
#endif
        // Trodden snow: one world-space mask tap darkens and compacts the snow, tilts the normal
        // and lifts the pushed-up rim. Only chunks with a snow layer pay for the fetch.
        if (uSnowRect.w > 0.0 && uTerrain.w >= 0.0) {
            highp vec2 suv = (vWorld.xz - uSnowRect.xy) * uSnowRect.z + 0.5;
            if (suv.x > 0.0 && suv.x < 1.0 && suv.y > 0.0 && suv.y < 1.0) {
                float sw = 0.0;
                if (abs(uTerrainL.x - uTerrain.w) < 0.5) sw = w0;
                else if (abs(uTerrainL.y - uTerrain.w) < 0.5) sw = w1;
                else if (abs(uTerrainL.z - uTerrain.w) < 0.5) sw = w2;
                else if (abs(uTerrainL.w - uTerrain.w) < 0.5) sw = w3;
                sw = sw / wsum * uSnowRect.w;
                if (sw > 0.001) {
                    vec4 smp = texture(uSnowMask, suv);
                    snowD = smp.r * sw;
                    snowR = smp.a * sw;
                    snowN = (smp.gb * 2.0 - 1.0) * (clamp(max(smp.r, smp.a), 0.0, 1.0) * sw);
                    albedo *= mix(vec3(1.0), vec3(0.74, 0.80, 0.92), snowD);
                    albedo *= mix(1.0, 1.14, snowR);
                }
            }
        }
        // THE far-field fix. Past ~80 m one tile is a handful of pixels, a mip of a tiling image is
        // still that image, and the eye resolves the repeat as a diagonal lattice no matter how the UV
        // is warped - displacement hides a repeat only while the displaced detail is still visible.
        // So fade the tile's own variation out with distance and keep only its mean colour, then put
        // a little variation back from world-space noise that has no tile and no period. This is the
        // one thing Minecraft's ground actually does: at range the surface is a colour, not a texture.
        highp float dGround = distance(uCam, vWorld);
        highp float tFade = smoothstep(70.0, 260.0, dGround);
        // Two non-periodic world waves, also used near the camera: a tile that has been flattened enough
        // not to read as a grid reads as one flat colour, so the variation has to come from something
        // that has no tile at all. Different pitches per axis so the product is not separable into a
        // grid the eye can lock onto.
#if defined(FIXED_MODE) && FIXED_MODE == 5
        albedo *= 1.0 + vGroundWaves.x * 0.10 + vGroundWaves.y * 0.045;
        albedo *= 1.0 + vGroundWaves.x * (0.10 * tFade);
#endif
        // A field reads as grass from a distance because of the wind rolling over it, not because you
        // can count blades. Reuse the blade wind field on the ground itself (same directions and
        // speeds as the vertex stage) so the waves and the blade sway are one movement.
        float grassy = smoothstep(1.10, 1.40, albedo.g / max(albedo.r, 0.02));
        // Grass shades its own ground: without that the gaps between blades are as bright as the
        // blades, so a dense field still reads as bright dirt with tufts on it.
        albedo *= mix(1.0, 0.78, grassy);
        if (grassy > 0.0) {
            highp vec2 gp = vWorld.xz;
            // A plane wave sin(dot(gp, k)) has perfectly straight crests, and two of them interfere
            // into a regular 2D lattice - an egg-carton. At a grazing angle that lattice's rows
            // converge on the horizon and the whole far field reads as ploughed furrows. Crossing
            // more waves does not help: it is still a lattice, just a finer one (measured: adding a
            // crossed pair changed under 1% of the frame).
            // The crests have to WANDER, so the low-frequency noise sample bends each wave's phase.
            // That keeps the directional, gusty roll - wind does come from a direction - while no
            // straight crest line survives to converge on the horizon. No extra fetch: this is the
            // same coarse sample the anti-tiling warp already uses.
            float ph = coarse.r;
            float gw = sin(dot(gp, vec2(0.16, 0.05)) - uTime * 1.1 + ph * 6.2831)
                     + 0.55 * sin(dot(gp, vec2(0.07, -0.11)) - uTime * 0.7 + 1.7 + ph * 4.7);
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
    // Flat-shading probe, AFTER the fetches: it used to sit above the terrain branch, which meant it
    // returned before anything had been sampled and the ground rendered as a constant. It reports the
    // texture alone on terrain (vCol there is the splat weight and tint, not an albedo), and the
    // vertex-tinted texture everywhere else.
    if ((uDebug & 8192) != 0 && uMode != 3 && uMode != 4) {
        highp vec3 probe = (uMode == 5) ? albedo / max(vCol.rgb, vec3(0.02)) : vCol.rgb * tex.rgb;
        oColor = vec4(sqrt(clamp(probe, 0.0, 1.0)), uMode == 1 ? alpha : 1.0);
        return;
    }

    // The view vector and distance come after the texture fetches on purpose: computed at the top,
    // Mali-G52 kept the camera vector live across all four ground fetches (+11 registers on the
    // terrain program, which halved its occupancy). Same maths, later.
    highp vec3 toCam = uCam - vWorld;
    highp float dist = length(toCam);
    vec3 V = vec3(toCam / dist);
#if defined(FIXED_MODE) && FIXED_MODE == 5
    if (useNm) { nxy += procNxy; }
#endif
    if (useNm) N = perturb(N, nxy * (uMode == 5 ? 0.8 : 1.0), (uMode == 5) ? vUVL.xy / uTerrainT.x : vUVL.xy);
    if (uMode == 5 && (snowD > 0.0 || snowR > 0.0)) N = normalize(N + vec3(snowN.x, 0.0, snowN.y));

    float emis = uMode == 5 ? 0.0 : vPrm.y;
    // rain: ground and up-facing surfaces darken as they soak (characters and foliage barely)
    // Rain darkens the diffuse a little (wet surfaces scatter less) - but only a little: it used to be
    // 32%, and combined with a dark albedo that just made the ground look dirty. Real wetness reads as
    // a DARKENED diffuse plus a strong specular, and the specular is added separately above.
    if (uMode == 0 || uMode == 5) albedo *= 1.0 - uWeather.x * 0.14 * clamp(N.y + 0.3, 0.0, 1.0);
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
        // WET GROUND. The ground was a pure matte surface: f0 is the 0.04 dielectric constant and the
        // `spec` gate below also requires rough < 0.75, while mud is painted at 0.92 - so the wettest
        // biome in the game had no specular at all, at exactly the angles (looking down at a puddle)
        // where water is supposed to say something. A water film raises f0 toward 0.33 and the gloss
        // has to be allowed through the roughness gate, or a wet surface still shades like dry clay.
        float wetK = (uMode == 5) ? clamp(uWeather.x, 0.0, 1.0) : 0.0;
        f0 = mix(f0, f0 + (1.0 - f0) * 0.30, wetK);
        // specular only on smooth materials: on matte ones (most of the world) it's invisible but costly.
        // Wet ground is the exception - it is matte in roughness but glossy in reality.
        bool spec = FIXED_SPEC == 1 && (uDebug & 64) == 0 && (rough < 0.75 || wetK > 0.25);

        vec3 hemiAmb = mix(uHemiGround, uHemiSky, N.y * 0.5 + 0.5);
#if Q_GTAO
        // GTAO scales ONLY the hemisphere ambient (direct sun/point/specular untouched).
        // The AO buffer is half the scene-max size; the drawn part under dynamic res is
        // sceneW/sceneMax of it, so normalized ao uv = gl_FragCoord/sceneMax — written via
        // uAoParams.yz (1/sceneMaxW, 1/sceneMaxH). Fades OUT by 60 m where the 1.2 m
        // radius is sub-pixel. uAoParams.x = 0 (pass skipped / fallback) is a no-op.
        {
            vec2 aoUv = gl_FragCoord.xy * uAoParams.yz;
            float ao = texture(uAo, aoUv).r;
            float gtaoK = clamp(uAoParams.x, 0.0, 1.0) * (1.0 - smoothstep(45.0, 60.0, float(dist)));
            hemiAmb *= mix(1.0, ao, gtaoK);
        }
#endif
        vec3 Ld = hemiAmb;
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

#endif  // FAST_CEL_CUTOUT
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
    vec3 outc = m;
    if (lMax - lMin >= max(0.0312, lMax * 0.125)) {
        vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
        float reduce = max((lNW + lNE + lSW + lSE) * 0.03125, 0.0078125);
        highp vec2 d = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), vec2(-8.0), vec2(8.0)) * uTexel;
        vec3 a = 0.5 * (tap(uv + d * (1.0 / 3.0 - 0.5)) + tap(uv + d * (2.0 / 3.0 - 0.5)));
        vec3 b = a * 0.5 + 0.25 * (tap(uv - d * 0.5) + tap(uv + d * 0.5));
        float lB = luma(b);
        outc = (lB < lMin || lB > lMax) ? a : b;
    }
    // Run the six common shaft samples together, not in both arms of a divergent edge test.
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
layout(location = 1) in mediump vec4 aNrm;
layout(location = 3) in highp vec2 aUV;
layout(location = 4) in mediump vec4 aPrm;
uniform highp mat4 uLightVP;
uniform highp mat4 uModel;

out highp vec3 vUVL;
void main() {
    vUVL = vec3(aUV, floor(aPrm.x * 255.0 + 0.5));
    highp vec4 wp = uModel * vec4(aPos, 1.0);
#ifdef FIXED_DAB
    // leaf dabs (aNrm.w = half-size): face the LIGHT so a crown's shadow is the mass of marks it
    // would show the light, not a row of edge-on slivers. Cylindrical: light directions are steep.
    // (cutout casters only: opaque ones carry their ink outline width in aNrm.w)
    if (aNrm.w > 0.0) {
        // the light's eye: reconstruct its viewing direction from the view-projection rows
        // (third row of an ortho VP is the scaled back-vector; sign is irrelevant - the cutout
        // shadow pass is two-sided and the projected area is the same either way)
        highp vec3 lDir = vec3(uLightVP[0][2], uLightVP[1][2], uLightVP[2][2]);
        highp vec3 ref = abs(normalize(lDir).y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        highp vec3 bR = normalize(cross(ref, lDir));
        highp vec3 bU = normalize(cross(lDir, bR));
        highp float hsh = fract(sin(dot(wp.xz + wp.y, vec2(12.9898, 78.233))) * 43758.5453);
        highp float ba = hsh * 6.2832, cs = cos(ba), sn = sin(ba);
        highp vec2 c = aUV * 2.0 - 1.0;
        c = vec2(c.x * cs - c.y * sn, c.x * sn + c.y * cs);
        wp.xyz += (bR * c.x + bU * c.y) * (aNrm.w * 0.508);
    }
#endif
    gl_Position = uLightVP * wp;
}
)";

inline const char* kShadowFS = R"(#version 300 es
void main() {}
)";

// PCSS moments capture: writes E[d] / E[d^2] from the shadow map's light-space depth.
// The depth texture is sampled as a plain sampler2D (no compare): the capture program
// binds a second, compare-disabled view of the same depth texture (see makeShadowTarget
// binding a sampler object on the capture pass), so .r is the raw depth, not a PCF result.
inline const char* kShadowMomentsFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uShadow;
in highp vec2 vUv;
out vec4 oColor;
void main() {
    float d = texture(uShadow, vUv).r;
    oColor = vec4(d, d * d, 0.0, 1.0);
}
)";

// Fullscreen triangle VS shared by the GTAO/blur/moments passes (no attributes).
inline const char* kFsTriVS = R"(#version 300 es
out highp vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Separable 5-tap blur for the PCSS moments; direction is a uniform (uDir), so one
// program serves both passes (the H/V program pair below is kept for sampler setup).
inline const char* kBlurFS = R"(#version 300 es
precision mediump float;
uniform sampler2D uTex;
uniform highp vec2 uTexel;
uniform highp vec2 uDir;
in highp vec2 vUv;
out vec4 oColor;
void main() {
    vec2 o = uTexel * uDir;
    vec4 c = texture(uTex, vUv) * 0.227027;
    c += texture(uTex, vUv + o * 1.3846154) * 0.3162162;
    c += texture(uTex, vUv - o * 1.3846154) * 0.3162162;
    c += texture(uTex, vUv + o * 3.2307692) * 0.0702703;
    c += texture(uTex, vUv - o * 3.2307692) * 0.0702703;
    oColor = c;
}
)";

// GTAO (Jimenez et al.): horizon-based ambient occlusion. Reconstructs world position
// and normal from the depth texture, walks one screen direction (both ways) in the
// view plane, and accumulates the horizon angle above the tangent plane. All world
// math is highp (fp16 quantizes metre offsets at world distance). Dynamic resolution
// draws into the bottom-left of the depth texture: depth uv = aoUv * uUvScale, while
// NDC comes from the AO uv itself — the two are kept separate. Direction is a static
// per-texel hash (no time term): temporal noise without accumulation only flickers.
inline const char* kGtaoFS = R"(#version 300 es
precision highp float;
precision highp sampler2D;
uniform sampler2D uDepth;
uniform highp mat4 uViewProj;   // world -> clip (radius probe projection)
uniform highp mat4 uInvVP;
uniform highp vec4 uParams;   // x: strength, y: radius (m), z: falloff, w: unused
uniform highp vec2 uUvScale;  // drawn part of the depth texture, in uv (dynamic res)
uniform highp vec3 uCamRight; // view-plane basis: the walk stays parallel to the screen
uniform highp vec3 uCamUp;
in highp vec2 vUv;
out vec4 oColor;
highp vec3 worldPos(highp vec2 auv) {
    highp vec2 duv = auv * uUvScale;
    highp float d = texture(uDepth, duv).r;
    highp vec4 c = uInvVP * vec4(auv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    return c.xyz / max(c.w, 1e-4);
}
highp vec3 surfNormal(highp vec3 P, highp vec2 auv) {
    // One depth texel step in AO uv (depth texture is sceneMax; AO is half of it, and
    // worldPos scales by uUvScale, so 2/sceneMax in depth uv = 2 texels). Clamped
    // inside the drawn part so edge pixels never sample the unpainted padding.
    highp vec2 texel = vec2(2.0) / vec2(textureSize(uDepth, 0));
    highp vec2 ax = min(auv + vec2(texel.x, 0.0), vec2(1.0));
    highp vec2 ay = min(auv + vec2(0.0, texel.y), vec2(1.0));
    highp vec3 px = worldPos(ax) - P;
    highp vec3 py = worldPos(ay) - P;
    highp vec3 n = cross(px, py);  // +X screen, +Y screen -> faces the camera
    highp float l = length(n);
    return l > 1e-6 ? n / l : vec3(0.0, 1.0, 0.0);
}
void main() {
    highp vec3 P = worldPos(vUv);
    highp vec3 N = surfNormal(P, vUv);
    float strength = uParams.x;
    float radius = uParams.y > 0.0 ? uParams.y : 1.2;
    float falloff = uParams.z > 0.0 ? uParams.z : 0.6;
    const int steps = 4;
    float h = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
    float ang = h * 6.28318;
    vec2 dir2 = vec2(cos(ang), sin(ang));
    float horizon = 0.0;
    int used = 0;
    for (int side = 0; side < 2; ++side) {
        vec2 sdir = side == 0 ? dir2 : -dir2;
        for (int i = 0; i < steps; ++i) {
            float t = (float(i + 1) / float(steps));
            // Reach ~radius*t metres: offset P along sdir in the VIEW plane, project,
            // and sample there (world-XZ probes would miss on walls/ceilings).
            highp vec3 probe = P + (uCamRight * sdir.x + uCamUp * sdir.y) * radius * t;
            highp vec4 pc = uViewProj * vec4(probe, 1.0);
            highp vec2 puv = pc.xy / max(pc.w, 1e-4) * 0.5 + 0.5;  // drawn-viewport uv
            if (puv.x <= 0.0 || puv.x >= 1.0 || puv.y <= 0.0 || puv.y >= 1.0) continue;
            highp vec3 S = worldPos(puv);  // worldPos takes drawn-viewport uv directly
            highp vec3 v = S - P;
            float dist = length(v);
            if (!(dist > 1e-4) || dist > radius * 2.0) continue;
            float w = clamp(1.0 - dist / (radius * (1.0 + falloff)), 0.0, 1.0);
            if (w <= 0.0) continue;  // zero-weight taps must not dilute the average
            highp float vn = dot(v, N);
            highp float vh = length(v - N * vn);
            float hz = max(atan(vn, max(vh, 1e-4)), 0.0);  // below-plane probes don't cancel occlusion
            horizon += hz * w;
            ++used;
        }
    }
    float ao = used > 0 ? clamp(1.0 - horizon / float(used) * strength * 1.6, 0.0, 1.0) : 1.0;
    oColor = vec4(ao, 0.0, 0.0, 1.0);
}
)";

// Cutout casters (leaves, needles, grass) test their coverage so the shadows have holes.
// Q_ALPHA_MASK matches the lit cutout test, so caster holes agree with the edges drawn.
inline const char* kShadowCutFS = R"(#version 300 es
precision mediump float;
precision mediump sampler2DArray;
uniform sampler2DArray uTex;
#ifndef Q_ALPHA_MASK
#define Q_ALPHA_MASK 0
#endif
in highp vec3 vUVL;
void main() {
    float a = texture(uTex, vUVL).a;
#if Q_ALPHA_MASK
    if (a < max(0.5 - 0.5 * fwidth(a), 0.25)) discard;
#else
    if (a < 0.5) discard;
#endif
}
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
    // The horizon melts into the same fog the distant terrain uses, so hills never cut a hard edge.
    //
    // This was the white wall. `smoothstep(-0.02, 0.22, d.y)` fades over elevation 0 to 12.7 deg, which
    // at a 62 deg fov is the ENTIRE band the eye rests on: measured 86% fog at the horizon, 68% at 2
    // deg, still 42% at 4 deg. So the sky above the treeline was not sky, it was fog colour - and the
    // measured frame has 42% of its pixels above V 0.80 with chroma 0.06, against day's 0.15. Narrowed
    // to 0-7.4 deg and squared harder, so the haze is a lip at the horizon line and the painted sky -
    // which is where murk's whole design lives - is actually visible above it.
    float haze = 1.0 - smoothstep(-0.02, 0.13, d.y);
    col = mix(col, mix(uFogCol, uFogSunCol, pow(s, 6.0)), haze * haze * haze * 0.9);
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
out mediump vec3 vFlowDir;   // xy = flow-xz unit dir (encoded), z = flow magnitude (0 = legacy scroll)
void main() {
    vWorld = aPos;
    vUV = aUV;
    vDepth = aCol.r * 3.5 - 0.5;
    // aCol.g/a encode the flow direction in [0,1] (see World::makeWater) and aCol.b the
    // channel magnitude (0 on still water). Chunks rebuild on quality change, so no
    // legacy-byte compatibility path is needed.
    vFlowDir = vec3(aCol.g * 2.0 - 1.0, aCol.a * 2.0 - 1.0, aCol.b);
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

inline const char* kWaterFSHead = R"(#version 300 es
precision mediump float;
precision mediump sampler2DArray;
in highp vec3 vWorld;
in highp vec2 vUV;
in mediump float vDepth;
in mediump vec3 vFlowDir;
uniform sampler2DArray uTex;
uniform sampler2DArray uNrm;
uniform sampler2D uSky;
uniform sampler2D uReflTex;      // planar reflection render target (unit 4)
uniform highp mat4 uReflMat;     // world -> reflection [0,1] uvw (bias baked in); strength in uReflStrength
uniform float uReflStrength;     // 0 = no planar sample; >0 blends by this * fresnel
uniform float uFlowMap;          // 1: vFlowDir drives the scroll; 0: legacy -Z scroll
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
    // Flow: with the flow map on, the ripple UVs scroll ALONG the per-vertex river direction
    // (world xz, from the routed polyline) at a speed set by the channel mask (vFlowDir.z);
    // lakes/sea (mask 0) keep the legacy drift. Layer B mirrors x, so its scroll flips x.
    // Legacy (flow off / still water) reproduces the pre-flow scroll exactly: vFlow was
    // 2*(river*0.3) = 0.6*mask along -z, i.e. drift = (0, -t*0.6*mask) in uv space.
    highp vec2 uv = vUV;
    bool flowOn = uFlowMap > 0.5 && vFlowDir.z > 0.001 && length(vFlowDir.xy) > 1e-4;
    vec2 fdir = flowOn ? normalize(vFlowDir.xy) : vec2(0.0, 1.0);
    float flowSpeed = flowOn ? 0.95 * vFlowDir.z : 0.6 * vFlowDir.z;  // flow-on runs a touch faster than legacy
    highp vec2 drift = flowOn ? fdir * (-uTime * flowSpeed) : vec2(0.0, -uTime * flowSpeed);
    highp vec2 uvA = uv * 0.16 + drift * 0.16 + vec2(uTime * 0.011, uTime * 0.004);
    highp vec2 driftB = vec2(-drift.x, drift.y);
    highp vec2 uvB = uv * vec2(-0.23, 0.23) + driftB * 0.23 + vec2(-uTime * 0.006, uTime * 0.013);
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
    // Planar reflection: project through the mirrored texture matrix (bias baked into
    // uReflMat, distorted by the ripple normal), and blend fresnel-weighted in. The
    // reflection target holds the LIT shader's finalized colour (ACES+sqrt+vignette);
    // undoing ACES exactly is impractical, so square it back toward linear (the sqrt
    // dominates) and let the water's own finalize re-tonemap the blend. Approximation,
    // but keeps reflected geometry in the same range as `body`/`sky`.
    if (uReflStrength > 0.001) {
        vec4 rp = uReflMat * vec4(vWorld + vec3(nxy.x * 0.4, 0.0, nxy.y * 0.4), 1.0);
        vec2 ruv = rp.xy / max(rp.w, 1e-4);
        if (ruv.x > 0.02 && ruv.x < 0.98 && ruv.y > 0.02 && ruv.y < 0.98) {
            vec3 refl = texture(uReflTex, ruv).rgb;
            refl = refl * refl;
            col = mix(col, mix(body, refl, 0.85), fres * uReflStrength * 0.85);
        }
    }
    // painted ripple lines: where the two scrolling layers cross, plus a faint single layer
    float lines = smoothstep(1.15, 1.45, a.r + b.r) * 0.75 + smoothstep(0.55, 0.85, a.r) * 0.18;
    lines *= 0.6 + 0.4 * b.g;
    col += (uHemiSky * 0.12 + uSunCol * 0.05) * (lines + rings * 1.5) * (1.0 - fres * 0.5);
    // sun glint: hard-edged toon sparkle
    float glint = smoothstep(0.986, 0.993, dot(R, uSunDir)) * (1.0 - uOvercast.a);
    col += uSunCol * glint * (1.5 + 2.0 * a.r);
    // Shore foam: a solid band hugging the edge and a thin second line that breathes in and out.
    //
    // These distances were tuned on a lake and they are far too wide for shallow water. The swamp sits
    // at base -0.6 with the sea at 0, so its puddles are 5-25 cm deep - which put the 0.08-0.12 m foam
    // band AND the 0.28 m second line over the whole of every puddle, so the water rendered as an
    // unbroken grey-white sheet instead of water. Depth-scaled instead of fixed: a puddle 10 cm deep
    // gets a foam lip only in its last centimetre, a lake still gets a visible band. The second line is
    // suppressed entirely below 0.45 m, where it has no room to be a ring inside the puddle.
    float wob = (a.g - 0.5) * 0.12;
    float foamW = min(0.10, max(0.015, depth * 0.45));
    float foam = 1.0 - smoothstep(foamW * 0.6, foamW, depth + wob);
    float line2 = (1.0 - smoothstep(0.0, 0.035,
                       abs(depth - 0.28 - 0.06 * sin(uTime * 1.3 + a.g * 6.0) + wob)))
                * smoothstep(0.45, 0.70, depth);
    float fm = max(foam, line2 * 0.85);
    vec3 foamCol = (uHemiSky * 0.35 + uSunCol * 0.3) * 0.9 + 0.05;
    col = mix(col, foamCol, fm);
    // Shallow water has to be SEE-THROUGH, or a 10 cm puddle over mud reads as a solid grey slab.
    // smoothstep(0,1,depth) put a 10 cm puddle at 0.61 opacity, which over dark swamp mud is most of
    // why the water looked like paint. Clear at the edge, opaque only where it is genuinely deep.
    float alpha = mix(0.30, 0.92, smoothstep(0.0, 1.5, depth));
    alpha = max(alpha, fm) * smoothstep(-0.02, 0.04, depth);
    float hz = smoothstep(uHaze.x, uHaze.y, length(uCam - vWorld));
    col = mix(col, uFogCol, hz);
    vec3 outc = finalizeColor(col);
    oColor = vec4(outc * alpha, alpha);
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

// Aurora: additive ribbons at infinity (direction vectors, view rotation only). Drawn as
// distinct vertical brush strokes of light, green base -> teal -> magenta/red upper fringe.
inline const char* kAuroraVS = R"(#version 300 es
layout(location = 0) in highp vec3 aDir;
layout(location = 1) in highp vec3 aUVSheet;
uniform highp mat4 uViewProjRot;
out highp vec3 vDir;
out mediump vec2 vUV;
out mediump float vSheet;
void main() {
    vDir = aDir;
    vUV = aUVSheet.xy;
    vSheet = aUVSheet.z;
    highp vec4 p = uViewProjRot * vec4(aDir, 0.0);
    gl_Position = p.xyww;
}
)";

inline const char* kAuroraFS = R"(#version 300 es
precision mediump float;
in highp vec3 vDir;
in mediump vec2 vUV;
in mediump float vSheet;
uniform highp float uAuroraTime;
uniform float uAuroraStrength;
out vec4 oColor;

float hash11(float p) {
    p = fract(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return fract(p);
}
float noise11(float x) {
    float i = floor(x), f = fract(x);
    float u = f * f * (3.0 - 2.0 * f);
    return mix(hash11(i), hash11(i + 1.0), u);
}

void main() {
    float u = vUV.x;
    float v = vUV.y;
    float t = uAuroraTime;
    float s = vSheet * 17.0;
    float gain = vSheet < 0.2 ? 1.0 : 0.52;

    // Two thin vertical stroke layers, stretched in v and drifting slowly in u.
    float n1 = noise11(u * 38.0 + s + t * 0.018);
    float n2 = noise11(u * 67.0 + s * 2.3 - t * 0.026);
    float rays = smoothstep(0.54, 0.70, n1);
    float fine = smoothstep(0.60, 0.76, n2);

    // Each stroke ends at its own height.
    float cellA = floor(u * 38.0 + s);
    float cellB = floor(u * 67.0 + s * 2.3);
    float reachA = mix(0.42, 0.96, hash11(cellA + 5.0));
    float reachB = mix(0.55, 1.00, hash11(cellB + 9.0));
    float drift = 0.045 * sin(t * 0.21 + u * 9.0 + s);
    float vv = clamp(v + drift * (0.3 + 0.7 * v), 0.0, 1.0);
    float fadeA = 1.0 - smoothstep(reachA * 0.68, reachA, vv);
    float fadeB = 1.0 - smoothstep(reachB * 0.80, reachB, vv);
    float seg = noise11(vv * 3.6 + u * 5.0 + s + t * 0.11);
    float strokes = rays * fadeA * (0.62 + 0.38 * seg) + fine * fadeB * 0.55;

    // Slow brightness shimmer and gentle fold brightening.
    float shimmer = 0.74 + 0.26 * noise11(u * 9.0 + s + t * 0.33) * (0.7 + 0.3 * sin(t * 0.55 + u * 13.0));
    float fold = 0.78 + 0.42 * noise11(u * 11.0 + s * 0.7 + t * 0.07);

    // Altitude band: violet fringe under a bright green base, teal, then magenta/red high.
    vec3 col = vec3(0.14, 0.14, 0.62);
    col = mix(col, vec3(0.16, 1.00, 0.40), smoothstep(0.045, 0.16, v));
    col = mix(col, vec3(0.10, 0.72, 0.66), smoothstep(0.32, 0.46, v));
    col = mix(col, vec3(0.92, 0.16, 0.54), smoothstep(0.54, 0.69, v));
    col = mix(col, vec3(1.00, 0.22, 0.18), smoothstep(0.78, 0.96, v));

    // Sharp-ish bottom edge and soft top fade; fade ribbon ends in u.
    float vMask = smoothstep(0.0, 0.04, v) * (1.0 - smoothstep(0.88, 1.0, v));
    float uEdge = smoothstep(0.0, 0.07, u) * smoothstep(0.0, 0.07, 1.0 - u);
    float a = strokes * vMask * uEdge * gain * fold * shimmer;
    if (a < 0.002) discard;
    oColor = vec4(col * a * uAuroraStrength * 1.5, 0.0);
}
)";

}  // namespace ash::shaders

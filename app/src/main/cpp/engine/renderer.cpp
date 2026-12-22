#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <chrono>
#include <string>

#include "proc_texture.h"
#include "program_cache.h"
#include "shaders.h"
#include "sword_model.h"

namespace {
constexpr GLenum kTimeElapsed = 0x88BF;  // GL_TIME_ELAPSED_EXT
constexpr GLenum kGpuDisjoint = 0x8FBB;  // GL_GPU_DISJOINT_EXT
}  // namespace

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace ash {

// The sun's azimuth at solar noon (it sets behind the far end of the village road). Each biome's
// sky texture is rotated so its own painted sun lines up with this, and the day/night arc centres
// the sun's daily sweep on it. External linkage so engine.cpp can centre that sweep on it too.
extern const float kSunAzimuth = std::atan2(-0.88f, -0.46f);

namespace {

int ditherModeFor(int mode) {
    switch (mode) {
        case 1: return Renderer::kLodCutAMode;
        case 2: return Renderer::kLodCutTestMode;
        case 5: return Renderer::kLodTerrainMode;
        case 6: return Renderer::kLodInkMode;
        case 7: return Renderer::kLodDepthMode;
        case 9: return Renderer::kLodBladeMode;
        case 10: return Renderer::kLodCharMode;
        case 11: return Renderer::kLodCharInkMode;
        case 12: return Renderer::kLodTerrainMatteMode;
        case 8: return Renderer::kLodCutPostMode;
        default: return Renderer::kLodMode;
    }
}

#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC
#define GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC 0x9279
#endif
#ifndef GL_COMPRESSED_RG11_EAC
#define GL_COMPRESSED_RG11_EAC 0x9272
#endif
#ifndef GL_COMPRESSED_SRGB8_ETC2
#define GL_COMPRESSED_SRGB8_ETC2 0x9275
#endif

GLuint compileShader(GLenum type, const std::string& src) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    const char* c = src.c_str();
    glShaderSource(s, 1, &c, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        ASH_LOGE("shader compile failed: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint linkProgram(ProgramCache& cache, const std::string& slot, const std::string& vs, const std::string& fs) {
    uint64_t key = 0;
    if (cache.enabled()) {
        key = cache.key(vs, fs);
        if (GLuint p = cache.load(slot, key)) return p;
    }
    GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    if (!v) return 0;
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!f) { glDeleteShader(v); return 0; }
    GLuint p = glCreateProgram();
    if (!p) { glDeleteShader(v); glDeleteShader(f); return 0; }
    const bool save = cache.enabled() && cache.requestBinary(p);
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        ASH_LOGE("program link failed: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    if (save) cache.store(slot, key, p);
    return p;
}

void setVec3(GLint loc, Vec3 v) { glUniform3f(loc, v.x, v.y, v.z); }

constexpr char kSwordVS[] = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aNormal;
layout(location = 2) in vec4 aColor;
uniform mat4 uVP, uModel;
uniform mat3 uNormal;
uniform vec3 uCam, uSunDir, uSun, uAmbient;
uniform highp vec2 uCue; // first-person, peril pulse
out mediump vec3 vColor;
out highp float vDist;
void main() {
    vec4 world = uModel * vec4(aPos, 1.0);
    vec3 toEye = uCam - world.xyz;
    vec3 n = normalize(uNormal * aNormal.xyz);
    vec3 eye = normalize(toEye);
    float light = mix(0.20, 0.62, smoothstep(0.02, 0.27, dot(n, uSunDir)));
    float rim = 1.0 - max(dot(n, eye), 0.0);
    float shine = smoothstep(0.75, 0.94, dot(n, normalize(uSunDir + eye + vec3(0.0, 0.001, 0.0))));
    vec3 steel = aColor.rgb * aColor.rgb;
    vColor = steel * (uAmbient + uSun * light) + aColor.a *
        (vec3(0.36, 0.54, 0.76) * (0.12 * rim * rim + 0.16 * uCue.x) + uSun * (shine * 0.35));
    vColor += vec3(0.75, 0.015, 0.005) * (uCue.y * (0.12 + 0.44 * aColor.a));
    vDist = length(toEye);
    gl_Position = uVP * world;
}
)";

constexpr char kSwordFS[] = R"(#version 300 es
precision mediump float;
in mediump vec3 vColor;
in highp float vDist;
uniform highp vec2 uFogRange, uCue;
uniform vec3 uFogColor;
out vec4 oColor;
)";
constexpr char kSwordFSBody[] = R"(
void main() {
    // Usually clear by framing alone; a fast swing can still sweep across the reticle.
    if (uCue.x > 0.5) {
        highp vec2 aim = (gl_FragCoord.xy - 0.5 / uInvRes) * uInvRes.y;
        if (dot(aim, aim) < 0.013 * 0.013) discard;
    }
    vec3 color = mix(vColor, uFogColor, smoothstep(uFogRange.x, uFogRange.y, vDist));
    oColor = vec4(finalizeColor(color), 1.0);
}
)";

// Two tiny billboards generated by vertex ID: the bar and (if perilous) a flashing warning seal.
// Their clip Z/W comes from the world anchor, so neither can show through opaque scenery.
constexpr char kCombatMarkVS[] = R"(#version 300 es
uniform vec4 uAnchor, uSizes;
out mediump vec2 vLocal;
flat out mediump int vWarning;
const vec2 kCorners[6] = vec2[6](vec2(-1,-1), vec2(1,-1), vec2(1,1),
                                  vec2(-1,-1), vec2(1,1), vec2(-1,1));
void main() {
    vWarning = gl_VertexID / 6;
    vLocal = kCorners[gl_VertexID % 6];
    vec2 p = vLocal * (vWarning == 0 ? uSizes.xy : uSizes.zw);
    if (vWarning != 0) p.y += uSizes.y + uSizes.w * 1.05;
    gl_Position = uAnchor + vec4(p * uAnchor.w, 0.0, 0.0);
}
)";
constexpr char kCombatMarkFS[] = R"(#version 300 es
precision mediump float;
in mediump vec2 vLocal;
flat in mediump int vWarning;
uniform vec3 uCue; // posture fill, peril pulse, visibility
out vec4 oColor;
void main() {
    vec3 color;
    float alpha;
    if (vWarning == 0) {
        float edge = max(abs(vLocal.x), abs(vLocal.y));
        float aa = max(fwidth(edge), 0.01);
        float border = 1.0 - smoothstep(0.70 - aa, 0.70, abs(vLocal.y));
        float x = clamp(uCue.x, 0.0, 1.0) * 1.88 - 0.94;
        float fill = border * step(0.001, uCue.x) * smoothstep(-0.97, -0.94, vLocal.x) *
            (1.0 - smoothstep(x - aa * 0.35, x + aa * 0.35, vLocal.x));
        float broken = smoothstep(0.70, 1.0, uCue.x);
        vec3 amber = mix(vec3(1.0, 0.69, 0.30), vec3(1.0, 0.11, 0.045), broken);
        color = mix(vec3(0.08, 0.055, 0.07), amber, fill);
        alpha = (1.0 - smoothstep(1.0 - aa, 1.0, edge)) * mix(0.61, 0.88 + broken * 0.12, fill);
    } else {
        float d = abs(vLocal.x) + abs(vLocal.y);
        float aa = max(fwidth(d) * 0.7, 0.01);
        float core = 1.0 - smoothstep(0.56 - aa, 0.56 + aa, d);
        float halo = 1.0 - smoothstep(0.44, 0.98, d);
        float ink = (1.0 - smoothstep(0.067, 0.067 + aa * 0.5, abs(vLocal.x))) *
            (step(0.01, vLocal.y) * step(vLocal.y, 0.29) + (1.0 - smoothstep(0.045, 0.085, abs(vLocal.y + 0.17))));
        color = mix(vec3(1.0, 0.07, 0.035), vec3(1.0, 0.92, 0.75), ink);
        alpha = (core * 0.9 + halo * (1.0 - core) * 0.38) * uCue.y;
    }
    alpha *= uCue.z;
    oColor = vec4(color * alpha, alpha);
}
)";

// Detailed duel sword + open scabbard live in sword_model.cpp (same sword-local
// Y=0 guard .. Y=1 tip, X/Z in metres; drawSword scales Y to the capsule length).

// Sword-local: +Y points to the tip, +Z faces the wielder in the upright pose.
constexpr Vec3 kWrist{.038f, -.115f, .064f};

void addSwordHand(MeshBuilder& mesh) {
    Material hide, iron, edge, brass;
    hide.color = 0x563c39;
    iron.color = 0x53647b; iron.metalness = .43f;
    edge.color = 0x8998a6; edge.metalness = .52f;
    brass.color = 0xbd8950; brass.metalness = .48f;
    auto plate = [&](Vec3 pos, Vec3 size, Vec3 angles, const Material& m) {
        mesh.add(geoRoundedBox(size.x, size.y, size.z, .006f, 1), Mat4::trs(pos, angles), m);
    };
    // Palm to the right of the grip; the back plate runs from knuckles to wrist.
    plate({.036f, -.094f, .012f}, {.047f, .106f, .104f}, {-.13f, 0, 0}, hide);
    plate({.056f, -.092f, .013f}, {.019f, .095f, .087f}, {-.13f, 0, 0}, iron);
    mesh.add(geoSphere(1.f, 8, 6), Mat4::trs(kWrist, {}, {.039f, .042f, .045f}), hide);

    auto digit = [&](Vec3 a, Vec3 b, float radius, const Material& m) {
        const Vec3 d = b - a;
        mesh.add(geoCylinder(radius * .91f, radius, length(d), 6),
                 Mat4::translation((a + b) * .5f) * Mat4::alignY(d), m);
    };
    // Each finger turns two corners around the grip, with a leather joint between plates.
    for (int i = 0; i < 4; ++i) {
        const float y = -.051f - .025f * i, r = .0138f - .0007f * i;
        Vec3 knuckle{.042f, y, -.027f}, bend{-.014f, y - .003f, -.031f};
        Vec3 curl{-.031f, y - .008f, .002f}, tip{-.011f, y - .010f, .027f - .002f * i};
        digit(knuckle, bend, r, hide); digit(bend, curl, r, hide); digit(curl, tip, r, hide);
        digit(knuckle, lerp(knuckle, bend, .86f), r * 1.17f, iron);
        digit(lerp(bend, curl, .10f), lerp(bend, curl, .91f), r * 1.12f, edge);
    }
    // Opposed thumb crosses the curled fingertips on the camera-facing side.
    Vec3 root{.041f, -.101f, .043f}, joint{.009f, -.054f, .034f}, pad{-.025f, -.064f, .022f};
    digit(root, joint, .020f, hide); digit(joint, pad, .017f, hide);
    digit(lerp(root, joint, .11f), lerp(root, joint, .91f), .022f, iron);
    digit(lerp(joint, pad, .09f), lerp(joint, pad, .75f), .018f, brass);
}

// Wrist at 0, elbow at 1. The flared plates overlap the sleeve but leave dark hinge lines.
MeshBuilder makeSwordSleeve() {
    MeshBuilder mesh;
    Material cloth, plate, binding;
    cloth.color = 0x52444b;
    plate.color = 0x64748a; plate.metalness = .46f;
    binding.color = 0xa77749; binding.metalness = .40f;
    auto band = [&](float a, float b, float ra, float rb, const Material& m) {
        mesh.add(geoCylinder(rb, ra, b - a, 8), Mat4::trs({0, (a + b) * .5f, 0}, {}, {1, 1, .88f}), m);
    };
    band(.0f, 1.f, .040f, .101f, cloth);
    band(.016f, .10f, .048f, .055f, plate);
    band(.034f, .052f, .051f, .052f, binding);
    band(.12f, .22f, .056f, .065f, plate);
    band(.24f, .49f, .064f, .082f, plate);
    band(.45f, .48f, .082f, .084f, binding);
    band(.55f, .65f, .084f, .079f, cloth);
    return mesh;
}

float perilPulse(const FrameParams& f) {
    return clampf(f.enemyPeril, 0.f, 1.f) * (0.78f + 0.22f * std::sin(f.time * 28.f));
}

}  // namespace

Renderer::Batch Renderer::uploadMesh(const MeshBuilder& mb) {
    Batch b;
    glGenVertexArrays(1, &b.vao);
    glBindVertexArray(b.vao);
    glGenBuffers(1, &b.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, b.vbo);
    glBufferData(GL_ARRAY_BUFFER, mb.verts.size() * sizeof(Vertex), mb.verts.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &b.ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b.ibo);
    // 16-bit indices whenever they fit: half the index bandwidth
    if (mb.verts.size() <= 65535) {
        // one reused scratch buffer: a chunk upload is a dozen meshes, two chunks a frame
        idx16_.assign(mb.idx.begin(), mb.idx.end());
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx16_.size() * 2, idx16_.data(), GL_STATIC_DRAW);
        b.indexType = GL_UNSIGNED_SHORT;
    } else {
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, mb.idx.size() * 4, mb.idx.data(), GL_STATIC_DRAW);
        b.indexType = GL_UNSIGNED_INT;
    }
    const GLsizei st = sizeof(Vertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, st, (void*)12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, (void*)16);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, st, (void*)20);
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, (void*)28);
    glBindVertexArray(0);
    b.count = (GLsizei)mb.idx.size();
    return b;
}

Renderer::Batch Renderer::uploadGlow(const std::vector<GlowVertex>& v, const std::vector<uint16_t>& idx) {
    Batch b;
    glGenVertexArrays(1, &b.vao);
    glBindVertexArray(b.vao);
    glGenBuffers(1, &b.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, b.vbo);
    glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(GlowVertex), v.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &b.ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * 2, idx.data(), GL_STATIC_DRAW);
    const GLsizei st = sizeof(GlowVertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void*)12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, st, (void*)20);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, (void*)24);
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 1, GL_UNSIGNED_BYTE, GL_FALSE, st, (void*)28);
    glBindVertexArray(0);
    b.count = (GLsizei)idx.size();
    b.indexType = GL_UNSIGNED_SHORT;
    return b;
}


void Renderer::freeBatch(Batch& b) {
    if(b.color.ibo) glDeleteBuffers(1,&b.color.ibo);
    if(b.shadow.ibo) glDeleteBuffers(1,&b.shadow.ibo);
    if (b.vao) glDeleteVertexArrays(1, &b.vao);
    if (b.vbo) glDeleteBuffers(1, &b.vbo);
    if (b.ibo) glDeleteBuffers(1, &b.ibo);
    b = Batch{};
}

// The lit programs: one per mode (+ the blade program), each specialised at compile time on the
// preset (shadow taps, normal maps) and the perf probe bits. Rebuilt when either changes.
// The lowest alpha anywhere in a layer's ETC2 mip chain (or the first one found under `floor`), read from the EAC alpha half of each block
// without decoding the colour. Each block's floor (base + the table's most negative step) is checked
// first; only blocks that might go below are decoded exactly.
static int layerMinAlpha(const TextureLayerData& L, int levels, int floor) {
    static const int8_t kEac[16][8] = {
        {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12},
        {-2, -4, -6, -13, 1, 3, 5, 12}, {-3, -6, -8, -12, 2, 5, 7, 11},  {-3, -7, -9, -11, 2, 6, 8, 10},
        {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10}, {-2, -6, -8, -10, 1, 5, 7, 9},
        {-2, -5, -8, -10, 1, 4, 7, 9},  {-2, -4, -8, -10, 1, 3, 7, 9},  {-2, -5, -7, -10, 1, 4, 6, 9},
        {-3, -4, -7, -10, 2, 3, 6, 9},  {-1, -2, -3, -10, 0, 1, 2, 9},  {-4, -6, -8, -9, 3, 5, 7, 8},
        {-3, -5, -7, -9, 2, 4, 6, 8}};
    int lo = 255;
    for (int m = 0; m < levels && m < (int)L.albedoMips.size(); ++m) {
        const uint8_t* b = L.albedoMips[m];
        for (uint32_t k = 0; k + 16 <= L.albedoSizes[m]; k += 16, b += 16) {
            const int base = b[0], mul = b[1] >> 4;
            const int8_t* t = kEac[b[1] & 15];
            if (base + t[3] * mul >= lo) continue;  // t[3] is each table's most negative step
            uint64_t bits = 0;
            for (int i = 2; i < 8; ++i) bits = bits << 8 | b[i];
            for (int i = 0; i < 16; ++i) {
                const int v = std::clamp(base + t[(bits >> (45 - 3 * i)) & 7] * mul, 0, 255);
                lo = std::min(lo, v);
            }
            if (lo < floor) return lo;  // the caller only asks whether it stays above `floor`
        }
    }
    return lo;
}

bool Renderer::buildLit(int debug) {
    ProgramCache cache;
    // Transactional: stage every new program first and only retire the old
    // ones once all of them linked, so a failed relink (driver bug, OOM)
    // keeps the previous set instead of leaving deleted ids behind.
    LitProgram staged[kLitModes];
    std::string fsHead = shaders::kLitFSHead;
    const size_t afterVersion = fsHead.find('\n') + 1;
    static constexpr int kDitherBase[] = {0, 1, 2, 7, 8, 6, 0, 0, 6, 5, 5};
    for (int m = 0; m < kLitModes; ++m) {
        std::string fs = fsHead;
        const bool dither = m >= kLodMode;
        const bool blade = m == kLodBladeMode || (!dither && m == kBladeMode);
        const bool skin = m == kLodCharMode || m == kLodCharInkMode || (!dither && (m == kCharMode || m == kCharInkMode));
        const int base = dither ? kDitherBase[m - kLodMode]
                                : blade || m == kCharMode ? 0
                                : m == kCharInkMode ? 6 : m == kTerrainMatteMode ? 5 : m;
        // shared by both stages
        std::string common = "#define FIXED_MODE " + std::to_string(base) + "\n";
        common += std::string("#define FIXED_PUSH ") + (blade ? "1.0" : "0.0") + "\n";
        common += std::string("#define FIXED_SKIN ") + (skin ? "1" : "0") + "\n";
        common += std::string("#define FIXED_BLADE ") + (blade ? "1" : "0") + "\n";
        // Displacement lives in the CPU heightfield (no GPU vertex offset),
        // so toggling it needs no shader rebuild at all.
        // The flat texture probe needs the original vertex tint, not the pre-lit colours.
        if (litCel_ && !quality_.normalMaps && !blade && (base == 1 || base == 2 || base == 8) && !(debug & 8192))
            common += "#define FAST_CEL_CUTOUT 1\n";
        std::string vs = shaders::kLitVS;
        vs.insert(vs.find('\n') + 1, common);
        std::string defs = common;
        defs += "#define FIXED_DEBUG " + std::to_string(debug) + "\n";
        defs += "#define Q_SHADOW_TAPS " + std::to_string(quality_.shadowTaps >= 2 ? 4 : quality_.shadowTaps >= 1 ? 1 : 0) + "\n";
        defs += std::string("#define Q_NORMAL_MAP ") + (quality_.normalMaps ? "1" : "0") + "\n";
        defs += std::string("#define Q_PROCEDURAL ") + (quality_.procedural && procAlb_ ? "1" : "0") + "\n";
        defs += std::string("#define Q_ALPHA_MASK ") + (quality_.alphaMasking ? "1" : "0") + "\n";
        defs += std::string("#define Q_PCSS ") + (quality_.pcss ? "1" : "0") + "\n";
        defs += std::string("#define Q_GTAO ") + (quality_.gtao ? "1" : "0") + "\n";
        if (dither) defs += "#define LOD_DITHER 1\n";
        if (litCel_) defs += "#define FIXED_TOON 1.0\n";
        if (m == kTerrainMatteMode || m == kLodTerrainMatteMode) defs += "#define FIXED_SPEC 0\n";
        fs.insert(afterVersion, defs);
        LitProgram& lp = staged[m];
        // A probe can replace the last debug variant, but never the normal return-launch entry.
        const std::string slot = (debug ? "debug-lit-" : "lit-") + std::to_string(m);
        lp.id = linkProgram(cache, slot, vs, fs + shaders::kFinalize + shaders::kLitFSBody);
        if (!lp.id) {
            for (int k = 0; k < m; ++k) if (staged[k].id) glDeleteProgram(staged[k].id);
            // The loop glUseProgram'ed each staged variant for its sampler
            // setup; restore the old current program so a later useLit(mode)
            // early-return (litCur_ unchanged) still draws with the right one.
            glUseProgram(litCur_ >= 0 ? litVar_[litCur_].id : 0);
            return false;  // old set stays live; caller keeps running on it
        }
        GLuint p = lp.id;
        auto U = [&](const char* n) { return glGetUniformLocation(p, n); };
        lp.viewProj = U("uViewProj"); lp.model = U("uModel"); lp.model2 = U("uModel2");
        lp.nrmMat = U("uNrmMat"); lp.nrmMat2 = U("uNrmMat2"); lp.skin = U("uSkin"); lp.breath = U("uBreath");
        lp.rig = U("uRig[0]"); if (lp.rig < 0) lp.rig = U("uRig");
        lp.rigOn = U("uRigOn");
        lp.fade = U("uFade"); lp.push = U("uPush"); lp.lodAlpha = U("uLodAlpha");
        lp.shadowVP = U("uShadowVP"); lp.time = U("uTime"); lp.cam = U("uCam");
        lp.sunDir = U("uSunDir"); lp.sunCol = U("uSunCol"); lp.hemiSky = U("uHemiSky");
        lp.hemiGround = U("uHemiGround"); lp.plPos = U("uPLPos"); lp.plCol = U("uPLCol");
        lp.fogCol = U("uFogCol"); lp.fogSunCol = U("uFogSunCol"); lp.skySunDir = U("uSkySunDir");
        lp.terrainL = U("uTerrainL"); lp.terrainT = U("uTerrainT"); lp.haze = U("uHaze"); lp.shadowTexel = U("uShadowTexel"); lp.mode = U("uMode");
        lp.fxAlpha = U("uFxAlpha"); lp.exposure = U("uExposure"); lp.grade = U("uGrade"); lp.invRes = U("uInvRes");
        lp.tex = U("uTex"); lp.nrm = U("uNrm"); lp.shadow = U("uShadow"); lp.debug = U("uDebug");
        lp.shadowTaps = U("uShadowTaps"); lp.normalMap = U("uNormalMap"); lp.terrain = U("uTerrain");
        lp.glowCol = U("uGlowCol"); lp.toon = U("uToon"); lp.outline = U("uOutline"); lp.weather = U("uWeather");
        lp.snowMask = U("uSnowMask"); lp.snowRect = U("uSnowRect");
        lp.procTex = U("uProc"); lp.procNrm = U("uProcN"); lp.dispCentre = U("uDispCentre");
        lp.pcssParams = U("uPcssParams"); lp.shadowRaw = U("uShadowRaw"); lp.aoTex = U("uAo"); lp.aoParams = U("uAoParams");
        // Sampler assignments belong to the program, not the frame. Binary loads
        // start with default uniforms too, so initialize on both link paths.
        glUseProgram(p);
        if (lp.tex >= 0) glUniform1i(lp.tex, 0);
        if (lp.shadow >= 0) glUniform1i(lp.shadow, 1);
        if (lp.nrm >= 0) glUniform1i(lp.nrm, 2);
        if (lp.snowMask >= 0) glUniform1i(lp.snowMask, 3);
        if (lp.procTex >= 0) glUniform1i(lp.procTex, 4);
        if (lp.procNrm >= 0) glUniform1i(lp.procNrm, 5);
        if (lp.shadowRaw >= 0) glUniform1i(lp.shadowRaw, 6);
        if (lp.aoTex >= 0) glUniform1i(lp.aoTex, 7);
    }
    // All variants linked: retire the old set and publish the new one.
    for (int m = 0; m < kLitModes; ++m) {
        if (litVar_[m].id) glDeleteProgram(litVar_[m].id);
        litVar_[m] = staged[m];
        modelIsIdentity_[m] = false;
        litStamp_[m] = 0;
    }
    lit_ = litVar_[0];
    litCur_ = -1;
    litDebug_ = debug;
    litShadowTaps_ = quality_.shadowTaps;
    litNormalMaps_ = quality_.normalMaps;
    litProcedural_ = quality_.procedural && procAlb_ != 0;
    litAlphaMask_ = quality_.alphaMasking;
    litPcss_ = quality_.pcss;
    litGtao_ = quality_.gtao;
    return true;
}

// The cutout caster program (leaves/needles/grass with coverage holes). The
// vertex stage is the shadow VS with the leaf-dab billboarding compiled in;
// Q_ALPHA_MASK is baked into the FS so caster holes match the lit edges.
bool Renderer::buildShadowCutProgram() {
    ProgramCache cache;
    std::string vs = shaders::kShadowVS;
    vs.insert(vs.find('\n') + 1, "#define FIXED_DAB 1\n");
    std::string fs = shaders::kShadowCutFS;
    fs.insert(fs.find('\n') + 1, std::string("#define Q_ALPHA_MASK ") + (quality_.alphaMasking ? "1" : "0") + "\n");
    GLuint p = linkProgram(cache, "shadow-cut", vs, fs);
    if (!p) return false;
    if (shadowCutProg_) glDeleteProgram(shadowCutProg_);
    shadowCutProg_ = p;
    scLightVP_ = glGetUniformLocation(p, "uLightVP");
    scModel_ = glGetUniformLocation(p, "uModel");
    scTex_ = glGetUniformLocation(p, "uTex");
    return true;
}

// The plain shadow program. Terrain displacement lives in the CPU
// heightfield (see WorldGen::raw), so casters and receivers share one
// geometry and this program never needs a displacement variant.
bool Renderer::buildShadowProgram() {
    ProgramCache cache;
    GLuint p = linkProgram(cache, "shadow", shaders::kShadowVS, shaders::kShadowFS);
    if (!p) return false;
    if (shadowProg_) glDeleteProgram(shadowProg_);
    shadowProg_ = p;
    shLightVP_ = glGetUniformLocation(shadowProg_, "uLightVP");
    shModel_ = glGetUniformLocation(shadowProg_, "uModel");
    return true;
}

// Upload a contiguous range of pack layers, starting at slice zero in the new array.
static GLuint uploadTextureArray(const TexturePak& tex, GLenum format, int first, GLsizei count) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D_ARRAY, id);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, tex.levels, format, tex.size, tex.size, count);
    GLenum err = glGetError();
    if (err == GL_NO_ERROR) {
        const bool normal = format == GL_COMPRESSED_RG11_EAC;
        // GLES accepts tightly packed slices of one mip in a single upload. The
        // pack is layer-major; gather small batches instead of entering the
        // driver for each of ~1,700 subimages (most of them tiny tail mips).
        std::vector<uint8_t> packed;
        for (int m = 0; m < tex.levels; ++m) {
            const int side = std::max(1, tex.size >> m);
            const size_t bytes = tex.layers[first].albedoSizes[m]; // both block formats are 16 bytes
            const GLsizei batch = std::max<size_t>(1, (2u << 20) / bytes);
            for (GLsizei l = 0; l < count; l += batch) {
                const GLsizei n = std::min(batch, count - l);
                auto data = [&](int i) { const auto& layer = tex.layers[first + l + i];
                    return normal ? layer.normalMips[m] : layer.albedoMips[m]; };
                if (n > 1) {
                    packed.resize(n * bytes);
                    for (int i = 0; i < n; ++i) std::memcpy(packed.data() + i * bytes, data(i), bytes);
                }
                glCompressedTexSubImage3D(GL_TEXTURE_2D_ARRAY, m, 0, 0, l, side, side, n, format,
                                          (GLsizei)(n * bytes), n == 1 ? data(0) : packed.data());
            }
        }
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
        err = glGetError();
    }
    if (err != GL_NO_ERROR) {
        ASH_LOGE("texture array 0x%x (%d layers): GL error 0x%x", format, count, err);
        glDeleteTextures(1, &id);
        return 0;
    }
    return id;
}

bool Renderer::ensureFullNormals() {
    if (!pendingNormals_) return true;
    const GLuint full = uploadTextureArray(*pendingNormals_, GL_COMPRESSED_RG11_EAC, 0, (GLsizei)pendingNormals_->layers.size());
    if (!full) return false;  // keep the water array and retry on a later quality change
    glDeleteTextures(1, &nrmArray_);
    nrmArray_ = full;
    pendingNormals_ = nullptr;
    return true;
}

bool Renderer::init(const TexturePak& tex, const Quality& q) {
    quality_ = q;
    chunks_.clear();
    skies_.clear();
    shadowTex_ = shadowFbo_ = 0;
    // PCSS/GTAO/planar targets from a previous context mean nothing here; zero them all
    // so make*Target never deletes a new-context id that happens to collide.
    shadowBlurProg_ = shadowBlurProgH_ = shadowMomentsProg_ = 0;
    rawDepthSampler_ = 0; cutoutSampler_ = 0;
    shadowRawPing_ = shadowRawPong_ = shadowRawPingFbo_ = shadowRawPongFbo_ = 0;
    shadowRawReady_ = false;
    aoProg_ = 0; aoFbo_ = aoTex_ = aoWhiteTex_ = 0; sceneDepthTex_ = 0; aoValid_ = false;
    reflFbo_ = reflTex_ = reflDepth_ = 0; reflValid_ = false; reflW_ = reflH_ = 0;
    procAlb_ = procNrm_ = 0;  // ids of the previous context mean nothing here
    shadowDirty_ = true;
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    hasAniso_ = ext && std::string(ext).find("GL_EXT_texture_filter_anisotropic") != std::string::npos;
    glGetIntegerv(GL_SAMPLES, &samples_);
    {
        const char* r = (const char*)glGetString(GL_RENDERER);
        isAdreno_ = r && std::string(r).find("Adreno (TM) 610") != std::string::npos;
    }
    ASH_LOGI("GL: %s | %s | samples=%d aniso=%d", (const char*)glGetString(GL_RENDERER),
             (const char*)glGetString(GL_VERSION), samples_, hasAniso_ ? 1 : 0);

    // Procedural textures first: buildLit bakes Q_PROCEDURAL from procAlb_, so
    // generating them after the first build would leave HIGH at launch off.
    // Only when the launch preset actually uses them — LOW/BALANCED never pay
    // the generation cost or the VRAM (setQuality generates lazily on demand).
    // Generation is CPU-only and usually already done (Engine publishes the
    // field + amp before the first chunks); this is just the upload, and a
    // failure clears the amp again (see uploadProcTextures).
    if (q.procedural && !uploadProcTextures(procAlb_, procNrm_))
        ASH_LOGE("procedural detail textures unavailable");
    setProcBakeAmp(q.displacement && q.procedural && procAlb_ ? 0.10f : 0.f);
    ProgramCache cache;
    // Link the PCSS/GTAO helper programs BEFORE buildLit, so a link failure clears
    // the flag and the lit set compiles without them (PCF / no AO) instead of
    // baking Q_PCSS=1 with no moments behind it.
    if (q.pcss) {
        shadowMomentsProg_ = linkProgram(cache, "shadow-moments", shaders::kFsTriVS, shaders::kShadowMomentsFS);
        shadowBlurProg_ = linkProgram(cache, "shadow-blur", shaders::kFsTriVS, shaders::kBlurFS);
        shadowBlurProgH_ = linkProgram(cache, "shadow-blur-h", shaders::kFsTriVS, shaders::kBlurFS);
        if (!shadowMomentsProg_ || !shadowBlurProg_ || !shadowBlurProgH_) {
            ASH_LOGE("PCSS program link failed; falling back to PCF");
            quality_.pcss = false;
            // Retire any partially linked helpers so a later retry starts clean.
            if (shadowMomentsProg_) { glDeleteProgram(shadowMomentsProg_); shadowMomentsProg_ = 0; }
            if (shadowBlurProg_) { glDeleteProgram(shadowBlurProg_); shadowBlurProg_ = 0; }
            if (shadowBlurProgH_) { glDeleteProgram(shadowBlurProgH_); shadowBlurProgH_ = 0; }
        } else {
            shMomentsTex_ = glGetUniformLocation(shadowMomentsProg_, "uShadow");
            shBlurTex_ = glGetUniformLocation(shadowBlurProg_, "uTex");
            shBlurTexel_ = glGetUniformLocation(shadowBlurProg_, "uTexel");
            shBlurDir_ = glGetUniformLocation(shadowBlurProg_, "uDir");
            shBlurTexH_ = glGetUniformLocation(shadowBlurProgH_, "uTex");
            shBlurTexelH_ = glGetUniformLocation(shadowBlurProgH_, "uTexel");
            shBlurDirH_ = glGetUniformLocation(shadowBlurProgH_, "uDir");
            makeShadowRawTarget();
        }
    }
    if (q.gtao) {
        aoProg_ = linkProgram(cache, "gtao", shaders::kFsTriVS, shaders::kGtaoFS);
        if (!aoProg_) {
            ASH_LOGE("GTAO program link failed; falling back to no AO");
            quality_.gtao = false;
        } else {
            aoViewProj_ = glGetUniformLocation(aoProg_, "uViewProj");
            aoInvVP_ = glGetUniformLocation(aoProg_, "uInvVP");
            aoParams_ = glGetUniformLocation(aoProg_, "uParams");
            aoUvScale_ = glGetUniformLocation(aoProg_, "uUvScale");
            aoTexLoc_ = glGetUniformLocation(aoProg_, "uDepth");
            aoRight_ = glGetUniformLocation(aoProg_, "uCamRight");
            aoUp_ = glGetUniformLocation(aoProg_, "uCamUp");
            // Targets wait for resize(): sceneMax* is 1 until then (see makeSceneTarget).
        }
    }
    // Planar reflection target likewise waits for resize() (see makeSceneTarget).
    // ---- programs ---- (ids from a previous GL context mean nothing in this one)
    for (auto& lp : litVar_) lp.id = 0;
    shadowProg_ = 0;  // stale id from the old context: never delete it in the new one
    shadowCutProg_ = 0;
    if (!buildLit(0)) return false;
    if (!buildShadowProgram()) return false;
    if (!buildShadowCutProgram()) return false;
    skyProg_ = linkProgram(cache, "sky", shaders::kSkyVS, std::string(shaders::kSkyFSHead) + shaders::kFinalize + shaders::kSkyFSBody);
    for (int v = 0; v < 2; ++v) {
        std::string fs = shaders::kFxaaFS;
        if (v) fs.insert(fs.find('\n') + 1, "#define NO_FXAA\n");
        FxaaProg& P = fxaa_[v];
        P.id = linkProgram(cache, v ? "post" : "post-fxaa", shaders::kFxaaVS, fs);
        if (!P.id) return false;
        auto U = [&](const char* n) { return glGetUniformLocation(P.id, n); };
        P.tex = U("uScene"); P.texel = U("uTexel"); P.uvScale = U("uUvScale"); P.uvMax = U("uUvMax");
        P.sun = U("uSunUV"); P.rayCol = U("uRayCol"); P.rays = U("uRays");
    }
    {
        // textureGather (4 fetches for SGSR's 12 texels instead of 12) is GLES 3.1
        GLint major = 3, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        hasGather_ = major > 3 || (major == 3 && minor >= 1);
        for (int v = 0; v < 2; ++v) {
            const std::string ver = v && hasGather_ ? "#version 310 es\n" : "#version 300 es\n";
            std::string vs = shaders::kFxaaVS;
            vs.replace(0, vs.find('\n') + 1, ver);
            std::string fs = ver + (v ? std::string("#define SGSR\n") + (hasGather_ ? "#define HAS_GATHER\n" : "") : "") +
                             shaders::kUpscaleFS;
            UpProg& P = up_[v];
            P.id = linkProgram(cache, v ? "up-sgsr" : "up-linear", vs, fs);
            if (!P.id) return false;
            P.src = glGetUniformLocation(P.id, "uSrc");
            P.srcInfo = glGetUniformLocation(P.id, "uSrcInfo");
            P.srcScale = glGetUniformLocation(P.id, "uSrcScale");
            P.invOut = glGetUniformLocation(P.id, "uInvOut");
        }
    }
    hasTimer_ = ext && std::string(ext).find("GL_EXT_disjoint_timer_query") != std::string::npos;
    if (hasTimer_) glGenQueries(4, gpuQ_);
    gpuQIssued_ = gpuQRead_ = 0;
    gpuMs_ = 0.f;
    sceneFbo_ = sceneTex_ = sceneDepth_ = postFbo_ = postTex_ = 0;  // ids of a previous context
    glGenVertexArrays(1, &fxaaVao_);
    glBindVertexArray(0);
    glowProg_ = linkProgram(cache, "glow", shaders::kGlowVS, shaders::kGlowFS);
    particleProg_ = linkProgram(cache, "particle", shaders::kParticleVS, shaders::kParticleFS);
    waterProg_ = linkProgram(cache, "water", shaders::kWaterVS, std::string(shaders::kWaterFSHead) + shaders::kFinalize + shaders::kWaterFSBody);
    lineProg_ = linkProgram(cache, "line", shaders::kLineVS, shaders::kLineFS);
    auroraProg_ = linkProgram(cache, "aurora", shaders::kAuroraVS, shaders::kAuroraFS);
    swordProg_.id = linkProgram(cache, "sword", kSwordVS, std::string(kSwordFS) + shaders::kFinalize + kSwordFSBody);
    combatMark_.id = linkProgram(cache, "combat-mark", kCombatMarkVS, kCombatMarkFS);
    if (!shadowProg_ || !shadowCutProg_ || !skyProg_ || !glowProg_ || !particleProg_ || !waterProg_ || !lineProg_ ||
        !auroraProg_ || !swordProg_.id || !combatMark_.id) return false;
    GLuint p = 0;
    auto U = [&](const char* n) { return glGetUniformLocation(p, n); };

    p = skyProg_;
    skyVPR_ = U("uViewProjRot"); skyRot_ = U("uSkyRot"); skyLift_ = U("uSkyLift"); skyScale_ = U("uSkyScale"); skySat_ = U("uSkySat");
    skySun_ = U("uSkySunDir"); skyDisc_ = U("uSunDiscCol"); skyFog_ = U("uFogCol"); skyFogSun_ = U("uFogSunCol");
    skyExposure_ = U("uExposure"); skyGrade_ = U("uGrade"); skyInvRes_ = U("uInvRes");
    skyOvercast_ = U("uOvercast"); skyFlash_ = U("uFlash");
    skyTex1_ = U("uSky"); skyTex2_ = U("uSky2"); skyPrm2_ = U("uSky2Prm"); skyMix_ = U("uSkyMix");
    p = waterProg_;
    wt_.viewProj = U("uViewProj"); wt_.tex = U("uTex"); wt_.nrm = U("uNrm"); wt_.sky = U("uSky"); wt_.ripple = U("uRipple");
    wt_.time = U("uTime"); wt_.cam = U("uCam"); wt_.sunDir = U("uSunDir"); wt_.sunCol = U("uSunCol");
    wt_.hemiSky = U("uHemiSky"); wt_.shallow = U("uShallow"); wt_.deep = U("uDeep"); wt_.skyRot = U("uSkyRot");
    wt_.skyLift = U("uSkyLift"); wt_.skyScale = U("uSkyScale"); wt_.overcast = U("uOvercast"); wt_.weather = U("uWeather");
    wt_.exposure = U("uExposure"); wt_.grade = U("uGrade"); wt_.invRes = U("uInvRes");
    wt_.haze = U("uHaze"); wt_.fogCol = U("uFogCol");
    wt_.reflTex = U("uReflTex"); wt_.reflMat = U("uReflMat"); wt_.reflStrength = U("uReflStrength"); wt_.flowMap = U("uFlowMap");
    p = lineProg_;
    lnVP_ = U("uViewProj");
    p = auroraProg_;
    auroraVPR_ = U("uViewProjRot"); auroraTime_ = U("uAuroraTime"); auroraStrength_ = U("uAuroraStrength");
    p = glowProg_;
    glVP_ = U("uViewProj"); glCam_ = U("uCam"); glRight_ = U("uRight"); glUp_ = U("uUp"); glFlick_ = U("uFlick");
    p = particleProg_;
    ptVP_ = U("uViewProj"); ptScale_ = U("uPointScale"); ptFog_ = U("uFogDensity"); ptTex_ = U("uTex");
    ptMaxSize_ = U("uMaxPointSize"); ptSoft_ = U("uSoftLayer");
    p = swordProg_.id;
    swordProg_.vp = U("uVP"); swordProg_.model = U("uModel"); swordProg_.normal = U("uNormal");
    swordProg_.cam = U("uCam"); swordProg_.sunDir = U("uSunDir"); swordProg_.sun = U("uSun"); swordProg_.ambient = U("uAmbient");
    swordProg_.fog = U("uFogRange"); swordProg_.fogColor = U("uFogColor"); swordProg_.cue = U("uCue");
    swordProg_.exposure = U("uExposure"); swordProg_.grade = U("uGrade"); swordProg_.invRes = U("uInvRes");
    p = combatMark_.id;
    combatMark_.anchor = U("uAnchor"); combatMark_.sizes = U("uSizes"); combatMark_.cue = U("uCue");
    sword_ = uploadMesh(makeDuelSword());
    MeshBuilder hand;
    addSwordHand(hand);
    swordHand_ = uploadMesh(hand);
    swordSleeve_ = uploadMesh(makeSwordSleeve());
    scabbard_ = uploadMesh(makeDuelScabbard());

    {
        MeshBuilder dome;
        dome.add(geoSphere(1.f, 32, 16), Mat4::identity(), Material{});
        skyDome_ = uploadMesh(dome);
    }
    {
        MeshBuilder none;
        tails_ = uploadMesh(none);  // refilled every frame (streamTails)
        tails_.indexType = GL_UNSIGNED_INT;
        tailVCap_ = tailICap_ = 0;
    }
    glGenVertexArrays(1, &particleVao_);
    glBindVertexArray(particleVao_);
    glGenBuffers(1, &particleVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, particleVbo_);
    particleCap_ = 3072;
    glBufferData(GL_ARRAY_BUFFER, particleCap_ * sizeof(PointVertex), nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PointVertex), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PointVertex), (void*)16);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(PointVertex), (void*)20);
    glGenVertexArrays(1, &lineVao_);
    glBindVertexArray(lineVao_);
    glGenBuffers(1, &lineVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
    lineCap_ = 4096;
    glBufferData(GL_ARRAY_BUFFER, lineCap_ * sizeof(LineVertex), nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(LineVertex), (void*)12);
    static_assert(sizeof(AuroraVertex) == 24, "aurora vertex layout");
    glGenVertexArrays(1, &auroraVao_);
    glBindVertexArray(auroraVao_);
    glGenBuffers(1, &auroraVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, auroraVbo_);
    auroraCap_ = 4096;
    glBufferData(GL_ARRAY_BUFFER, auroraCap_ * sizeof(AuroraVertex), nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(AuroraVertex), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(AuroraVertex), (void*)12);
    glBindVertexArray(0);

    // ---- texture arrays ----
    nrmArray_ = 0;  // never reuse or delete a texture name from the previous context
    // Footprint mask on snow: 256x256 RGBA8, uploaded only when the engine stamps or fades a print.
    snowLayer_ = tex.find("snow");
    snowVersion_ = ~0u;
    glGenTextures(1, &snowTex_);
    glBindTexture(GL_TEXTURE_2D, snowTex_);
    {
        const std::vector<uint8_t> zero((size_t)kSnowMaskRes * kSnowMaskRes * 4, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kSnowMaskRes, kSnowMaskRes, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero.data());
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    pendingNormals_ = &tex;
    // Cutout cards overlap heavily and are viewed edge-on. Don't spend the terrain's
    // anisotropic footprint on transparent leaf texels. Filter within the closest authored mip.
    glGenSamplers(1, &cutoutSampler_);
    glSamplerParameteri(cutoutSampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glSamplerParameteri(cutoutSampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    // Raw-depth sampler for the PCSS moments capture: the shadow depth texture stays in
    // compare mode for PCF; this sampler object disables the compare so .r is raw depth.
    glGenSamplers(1, &rawDepthSampler_);
    glSamplerParameteri(rawDepthSampler_, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glSamplerParameteri(rawDepthSampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(rawDepthSampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(rawDepthSampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(rawDepthSampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    texArray_ = uploadTextureArray(tex, GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC, 0, (GLsizei)tex.layers.size());
    if (!texArray_) return false;
    rippleLayer_ = std::max(0, tex.find("water_ripple"));
    quality_.normalMaps = q.normalMaps && ensureFullNormals();
    if (!quality_.normalMaps) {
        // Water samples uRipple from both arrays even with lit normals off. Array sampling clamps
        // the layer to the available slices, so the same uRipple selects slice 0 here.
        nrmArray_ = uploadTextureArray(tex, GL_COMPRESSED_RG11_EAC, rippleLayer_, 1);
        // If the full upload failed, also fall back to the lit programs without normal maps.
        if (!nrmArray_ || (q.normalMaps && !buildLit(0))) {
            glDeleteTextures(1, &nrmArray_);
            glDeleteTextures(1, &texArray_);
            nrmArray_ = texArray_ = 0;
            return false;
        }
    }
    softLayer_ = std::max(0, tex.find("soft"));
    layerMatte_.assign(tex.layers.size(), 0);
    for (size_t l = 0; l < tex.layers.size(); ++l) layerMatte_[l] = layerMinAlpha(tex.layers[l], tex.levels, 192) >= 192;
    ASH_LOGI("matte layers: %d of %zu", (int)std::count(layerMatte_.begin(), layerMatte_.end(), 1), layerMatte_.size());
    // Anisotropy applies to albedo; both normal array sizes keep the original trilinear filter.
    if (hasAniso_) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::max(1.f, q.anisotropy));
    }
    {
        MeshBuilder ember, flames[3];
        buildFireFx(std::max(0, tex.find("flat")), ember, flames);
        ember_ = uploadMesh(ember);
        for (int i = 0; i < 3; ++i) flames_[i] = uploadMesh(flames[i]);
    }
    makeShadowTarget();
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) ASH_LOGE("renderer init: GL error 0x%x", err);
    return err == GL_NO_ERROR;
}

void Renderer::setSkies(const std::vector<SkyData>& skies) {
    for (auto& s : skies_)
        if (s.tex) glDeleteTextures(1, &s.tex);
    skies_.clear();
    for (const SkyData& sky : skies) {
        Sky s;
        if (sky.w > 0) {
            glGenTextures(1, &s.tex);
            glBindTexture(GL_TEXTURE_2D, s.tex);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_SRGB8_ETC2, sky.w, sky.h);
            glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sky.w, sky.h, GL_COMPRESSED_SRGB8_ETC2, (GLsizei)sky.etc2.size(),
                                      sky.etc2.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        s.rotation = (sky.sunAzimuth - kSunAzimuth) / (2 * PI);
        s.sunElevation = sky.sunElevation;
        s.zenith = sky.zenith;
        s.horizon = sky.horizon;
        skies_.push_back(s);
    }
}

void Renderer::addChunk(const World& w, bool replacing, std::unique_ptr<World> old) {
    bool retired = false;
    if (old) {
        auto it = std::find_if(chunks_.begin(), chunks_.end(),
                               [&](const ChunkGpu& c) { return c.w == old.get(); });
        if (it != chunks_.end()) {
            RetiredChunk r;
            r.gpu = std::move(*it);
            r.gpu.treeBlend.fill(0.f);  // group LODs stay fixed during the chunk handover
            r.gpu.swapAlpha = 1.f;
            r.world = std::move(old);
            r.start = frameTime_;
            retiring_.push_back(std::move(r));
            chunks_.erase(it);
            retired = true;
        }
    }
    ChunkGpu c;
    c.w = &w;
    c.swapStart = retired ? frameTime_ : -1.f;
    c.swapAlpha = retired ? 0.f : 1.f;
    c.treeLods.fill(World::TREE_UNSET);
    // Far chunks often have no water, people or clutter. A zero-count batch is
    // already skipped at draw time; don't allocate a VAO and two empty buffers.
    auto resident = [this](const MeshBuilder& m) { return m.idx.empty() ? Batch{} : uploadMesh(m); };
    c.opaque = resident(w.opaque);
    c.foliage = resident(w.foliage);
    c.grass = resident(w.grass);
    c.blades = resident(w.blades);
    c.clutter = resident(w.clutter);
    c.clutterCut = resident(w.clutterCut);
    c.terrain = resident(w.terrain);
    c.terrainMatte = true;
    for (int L : w.terrainLayers)
        c.terrainMatte = c.terrainMatte && L >= 0 && L < (int)layerMatte_.size() && layerMatte_[L];
    c.water = resident(w.water);
    c.decals = resident(w.decals);
    c.characters = resident(w.characters);
    if(!w.budgetCasters.idx.empty()){c.casters=uploadMesh(w.budgetCasters);c.casters.sourceIndices=&w.budgetCasters.idx;}
    c.opaque.sourceIndices=&w.opaque.idx; c.foliage.sourceIndices=&w.foliage.idx;
    c.terrain.sourceIndices=&w.terrain.idx; c.clutter.sourceIndices=&w.clutter.idx;
    c.grass.sourceIndices=&w.grass.idx; c.blades.sourceIndices=&w.blades.idx; c.clutterCut.sourceIndices=&w.clutterCut.idx;
    if (!w.haloIdx.empty()) c.halos = uploadGlow(w.halos, w.haloIdx);
    if (!w.poolIdx.empty()) c.pools = uploadGlow(w.pools, w.poolIdx);
    chunks_.push_back(std::move(c));
    order_.clear();
    // a new chunk that reaches the shadow map's area has to be in it. (Its centre within 120 m used to
    // count, and with every LOD swap that redrew a ~400k-triangle shadow pass several times a minute.)
    if (!replacing && (shadowRenders_ == 0 || onShadowMap(w.lo, w.hi))) shadowDirty_ = true;
}

void Renderer::removeChunk(const World& w) {
    for (size_t i = 0; i < chunks_.size(); ++i)
        if (chunks_[i].w == &w) {
            freeChunk(chunks_[i]);
            chunks_.erase(chunks_.begin() + i);
            break;
        }
    order_.clear();
}

void Renderer::clearChunks() {
    for (auto& c : chunks_) freeChunk(c);
    chunks_.clear();
    for (auto& r : retiring_) freeChunk(r.gpu);
    retiring_.clear();
    freeBatch(nearGrass_);
    nearCells_.clear();nearIndices_.clear();
    order_.clear();
    shadowDirty_ = true;
}

void Renderer::setNearGrass(MeshBuilder& mb, std::vector<World::Cell>&& cells) {
    freeBatch(nearGrass_);
    nearCells_.clear();
    if (mb.idx.empty()) return;
    // One disc, but only a wedge of it is on screen: the tufts come sorted into 4 m cells so the
    // frustum test drops the grass behind the player instead of vertex-shading and binning it.
    nearCells_ = std::move(cells);
    nearGrass_ = uploadMesh(mb);
    nearIndices_.swap(mb.idx); nearGrass_.sourceIndices=&nearIndices_;
}

void Renderer::setMount(const MeshBuilder& mb) {
    freeBatch(mount_);
    if (!mb.idx.empty()) mount_ = uploadMesh(mb);
}

void Renderer::freeChunk(ChunkGpu& c) {
    for (Batch* b : {&c.opaque, &c.foliage, &c.grass, &c.blades, &c.clutter, &c.clutterCut, &c.terrain, &c.water, &c.decals,
                     &c.characters, &c.halos, &c.pools, &c.casters})
        freeBatch(*b);
}

void Renderer::setQuality(const Quality& q) {
    bool rebuild = q.shadowSize != quality_.shadowSize;
    if ((q.shadowTaps > 0) != (quality_.shadowTaps > 0)) shadowDirty_ = true;  // not drawn while off
    const bool resized = q.renderShort != quality_.renderShort || (q.dynFps > 0) != (quality_.dynFps > 0);
    quality_ = q;
    quality_.normalMaps = q.normalMaps && ensureFullNormals();
    if (resized && fxaa_[0].id) {
        updateSceneSize();
        makeSceneTarget();
    }
    // Displacement lifts the terrain into the CPU heightfield (see
    // WorldGen::raw), so it needs the generated height data at collision/query
    // time too. Generating on first ask after launch keeps LOW/BALANCED free
    // of the CPU cost and the VRAM. The field is an immutable snapshot, so
    // worker threads sampling it mid-switch read either the old or the new
    // field, never a half-assigned vector. Loaded chunks built under another
    // amplitude rebuild on the next stream pass via their recorded bakeKey
    // (Engine::stream); until then they differ by at most +-11 cm.
    if (q.procedural && !procAlb_ && !makeProcTextures(procAlb_, procNrm_))
        ASH_LOGE("procedural detail textures unavailable");
    const bool wantProc = q.procedural && procAlb_ != 0;
    const bool wantDisp = q.displacement && q.procedural && procAlb_ != 0;
    // Displacement itself lives in the CPU heightfield, so toggling it needs
    // no program rebuild (and no shadow relink): the atomic amplitude IS the
    // switch (0 = off). Publish it only once the lit programs match the new
    // procedural setting, so a failed buildLit can't leave baked relief the
    // GPU doesn't show.
    bool litOk = true;
    const bool alphaFlip = q.alphaMasking != litAlphaMask_;
    const bool pcssFlip = q.pcss != litPcss_;
    const bool gtaoFlip = q.gtao != litGtao_;
    // Link helper programs BEFORE buildLit, so a failure clears the flag and the lit
    // set compiles without PCSS/GTAO instead of baking Q_PCSS=1 with no moments.
    if (quality_.pcss && pcssFlip) {
        ProgramCache cache;
        if (!shadowMomentsProg_) shadowMomentsProg_ = linkProgram(cache, "shadow-moments", shaders::kFsTriVS, shaders::kShadowMomentsFS);
        if (!shadowBlurProg_) shadowBlurProg_ = linkProgram(cache, "shadow-blur", shaders::kFsTriVS, shaders::kBlurFS);
        if (!shadowBlurProgH_) shadowBlurProgH_ = linkProgram(cache, "shadow-blur-h", shaders::kFsTriVS, shaders::kBlurFS);
        if (!shadowMomentsProg_ || !shadowBlurProg_ || !shadowBlurProgH_) {
            ASH_LOGE("PCSS program link failed; spells off");
            quality_.pcss = false;
            if (shadowMomentsProg_) { glDeleteProgram(shadowMomentsProg_); shadowMomentsProg_ = 0; }
            if (shadowBlurProg_) { glDeleteProgram(shadowBlurProg_); shadowBlurProg_ = 0; }
            if (shadowBlurProgH_) { glDeleteProgram(shadowBlurProgH_); shadowBlurProgH_ = 0; }
        } else {
            shMomentsTex_ = glGetUniformLocation(shadowMomentsProg_, "uShadow");
            shBlurTex_ = glGetUniformLocation(shadowBlurProg_, "uTex");
            shBlurTexel_ = glGetUniformLocation(shadowBlurProg_, "uTexel");
            shBlurDir_ = glGetUniformLocation(shadowBlurProg_, "uDir");
            shBlurTexH_ = glGetUniformLocation(shadowBlurProgH_, "uTex");
            shBlurTexelH_ = glGetUniformLocation(shadowBlurProgH_, "uTexel");
            shBlurDirH_ = glGetUniformLocation(shadowBlurProgH_, "uDir");
            makeShadowRawTarget();
            shadowDirty_ = true;  // freshly built lit set needs a moments capture now
        }
    }
    if (quality_.gtao && gtaoFlip && !aoProg_) {
        ProgramCache cache;
        aoProg_ = linkProgram(cache, "gtao", shaders::kFsTriVS, shaders::kGtaoFS);
        if (!aoProg_) {
            ASH_LOGE("GTAO program link failed; spells off");
            quality_.gtao = false;
        } else {
            aoViewProj_ = glGetUniformLocation(aoProg_, "uViewProj");
            aoInvVP_ = glGetUniformLocation(aoProg_, "uInvVP");
            aoParams_ = glGetUniformLocation(aoProg_, "uParams");
            aoUvScale_ = glGetUniformLocation(aoProg_, "uUvScale");
            aoTexLoc_ = glGetUniformLocation(aoProg_, "uDepth");
            aoRight_ = glGetUniformLocation(aoProg_, "uCamRight");
            aoUp_ = glGetUniformLocation(aoProg_, "uCamUp");
        }
    }
    // GTAO needs the scene depth as a texture; if it was off when makeSceneTarget last ran,
    // rebuild the scene target now (it picks the depth attachment from quality_.gtao).
    if (quality_.gtao && aoProg_ && !sceneDepthTex_ && fxaa_[0].id) makeSceneTarget();
    if (quality_.gtao && aoProg_ && !aoTex_ && fxaa_[0].id) makeAoTarget();
    if (litVar_[0].id && (q.shadowTaps != litShadowTaps_ || quality_.normalMaps != litNormalMaps_ ||
                         wantProc != litProcedural_ || alphaFlip || pcssFlip || gtaoFlip)) litOk = buildLit(litDebug_);
    // Planar reflection needs no lit rebuild (the water program reads a uniform); create its
    // target whenever the flag is on and one is missing or stale-sized (off->resize->on).
    if (quality_.planarReflection && fxaa_[0].id &&
        (!reflTex_ || reflW_ != (float)std::max(1, sceneMaxW_ / 2) || reflH_ != (float)std::max(1, sceneMaxH_ / 2)))
        makeReflTarget();
    // Caster holes must match the lit edges: relink the shadow-cut program on
    // the same toggle (one cheap link; the old id is retired inside). Only
    // once the lit set actually flipped (a failed buildLit leaves both at the
    // old mode, still in agreement).
    if (litOk && alphaFlip && shadowCutProg_ && !buildShadowCutProgram())
        ASH_LOGE("shadow cutout program relink failed");
    setProcBakeAmp(litOk && wantDisp ? 0.10f : 0.f);
    if (hasAniso_) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::max(1.f, q.anisotropy));
    }
    if (rebuild) {
        makeShadowTarget();
        if (quality_.pcss) makeShadowRawTarget();  // moments follow the shadow size
        shadowDirty_ = true;
    }
}

void Renderer::makeShadowRawTarget() {
    // PCSS moments: R = E[d], G = E[d^2] at half shadow resolution, blurred ping-pong.
    // Rebuilt whenever the shadow size changes (setQuality's rebuild path calls this
    // alongside makeShadowTarget); contents are uninitialized until the next capture.
    auto makeTex = [&](GLuint& tex, GLuint& fbo) {
        if (fbo) glDeleteFramebuffers(1, &fbo);
        if (tex) glDeleteTextures(1, &tex);
        tex = fbo = 0;
        const int size = std::max(64, quality_.shadowSize / 2);
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RG16F, size, size);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        GLenum drawBuf = GL_COLOR_ATTACHMENT0;
        glDrawBuffers(1, &drawBuf);
        glReadBuffer(GL_NONE);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) ASH_LOGE("PCSS moments FBO incomplete");
        glBindFramebuffer(GL_FRAMEBUFFER, target_);
    };
    makeTex(shadowRawPing_, shadowRawPingFbo_);
    makeTex(shadowRawPong_, shadowRawPongFbo_);
    shadowRawReady_ = false;  // no capture yet at this size; renderShadows fills it
}

void Renderer::makeAoTarget() {
    // GTAO: half-res R8 AO + a depth texture sharing the scene FBO's depth buffer.
    // The depth texture is re-pointed at the live scene depth every makeSceneTarget;
    // here we allocate the AO color + the GTAO program's uniforms.
    if (aoFbo_) glDeleteFramebuffers(1, &aoFbo_);
    if (aoTex_) glDeleteTextures(1, &aoTex_);
    aoFbo_ = aoTex_ = 0;
    const int w = std::max(1, sceneMaxW_ / 2), h = std::max(1, sceneMaxH_ / 2);
    glGenTextures(1, &aoTex_);
    glBindTexture(GL_TEXTURE_2D, aoTex_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &aoFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, aoFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, aoTex_, 0);
    GLenum drawBuf = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &drawBuf);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) ASH_LOGE("GTAO FBO incomplete");
    // glTexStorage2D contents are undefined: clear to white (no occlusion) so the first
    // frames before a pass completes never darken the scene with garbage.
    glClearColor(1.f, 1.f, 1.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    aoValid_ = false;
    glBindFramebuffer(GL_FRAMEBUFFER, target_);
    // 1x1 white fallback ("no occlusion") for frames/passes where aoTex_ is absent.
    if (!aoWhiteTex_) {
        glGenTextures(1, &aoWhiteTex_);
        glBindTexture(GL_TEXTURE_2D, aoWhiteTex_);
        const uint8_t white = 255;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 1, 1, 0, GL_RED, GL_UNSIGNED_BYTE, &white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

void Renderer::makeReflTarget() {
    // Planar reflection: half-res RGBA8 mirrored scene, rendered before the main pass.
    if (reflFbo_) glDeleteFramebuffers(1, &reflFbo_);
    if (reflTex_) glDeleteTextures(1, &reflTex_);
    if (reflDepth_) glDeleteRenderbuffers(1, &reflDepth_);
    reflFbo_ = reflTex_ = reflDepth_ = 0;
    const int w = std::max(1, sceneMaxW_ / 2), h = std::max(1, sceneMaxH_ / 2);
    glGenTextures(1, &reflTex_);
    glBindTexture(GL_TEXTURE_2D, reflTex_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenRenderbuffers(1, &reflDepth_);
    glBindRenderbuffer(GL_RENDERBUFFER, reflDepth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, w, h);
    glGenFramebuffers(1, &reflFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, reflFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, reflTex_, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, reflDepth_);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        ASH_LOGE("reflection FBO incomplete");
        glDeleteFramebuffers(1, &reflFbo_);
        glDeleteTextures(1, &reflTex_);
        glDeleteRenderbuffers(1, &reflDepth_);
        reflFbo_ = reflTex_ = reflDepth_ = 0;
        reflValid_ = false;
    } else {
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        reflValid_ = false;  // cleared; a pass must complete before sampling is trusted
        reflW_ = (float)w; reflH_ = (float)h;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, target_);
}

void Renderer::makeShadowTarget() {
    if (shadowFbo_) glDeleteFramebuffers(1, &shadowFbo_);
    if (shadowTex_) glDeleteTextures(1, &shadowTex_);
    const int size = quality_.shadowSize;
    glGenTextures(1, &shadowTex_);
    glBindTexture(GL_TEXTURE_2D, shadowTex_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT16, size, size);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glGenFramebuffers(1, &shadowFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTex_, 0);
    GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) ASH_LOGE("shadow FBO incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, target_);
}

// The sun never moves within a frame, and the world is static: the shadow map covers a square around
// the camera and is only redrawn when you've walked away from its centre (or the sun or nearby chunks
// changed), so most frames pay nothing for it.
constexpr float kShadowHalf = 46.f;
// beyond this a chunk's nearest point is past the shadow fade, so its lit pixels need no shadow fetch
constexpr float kShadowCull = kShadowHalf * 0.92f + 1.f;

void Renderer::renderShadows(Vec3 centre) {
    shadowCentre_ = centre;
    shadowSun_ = sunDir_;
    shadowDirty_ = false;
    const int size = quality_.shadowSize;
    // snap the centre to whole shadow texels so standing still never swims
    const float half=shadowReach();
    const float texel=2*half/size;
    Mat4 view0 = lookAt(sunDir_ * 120.f, {0, 0, 0}, {0, 1, 0});
    Vec3 lc = view0.point(centre);
    lc.x = std::floor(lc.x / texel) * texel;
    lc.y = std::floor(lc.y / texel) * texel;
    Mat4 proj = ortho(lc.x - half, lc.x + half, lc.y - half, lc.y + half, -lc.z - 160.f, -lc.z + 160.f);
    lightVP_ = proj * view0;
    shadowVP_ = Mat4::translation({0.5f, 0.5f, 0.5f}) * Mat4::scale({0.5f, 0.5f, 0.5f}) * lightVP_;

    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
    glViewport(0, 0, size, size);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glDisable(GL_BLEND);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, 4.0f);
    // Casters: only what lands on the map (its 92 m square, stretched along the sun by the depth range),
    // cell by cell. Whole chunks within 69 m used to go in, an area up to ~260 m across.
    otherProgram(shadowProg_);
    activeShadowModel_ = shModel_;
    glUniformMatrix4fv(shLightVP_, 1, GL_FALSE, lightVP_.m);
    for (const auto& c : chunks_) {
        if (!onShadowMap(c.w->lo, c.w->hi)) continue;
        if(budgetFrame_ && c.w->balancedBudget) {
            drawShadowCells(c.casters,c.w->casterCells); // buildings, rocks and logs; independent of colour LOD
        } else {
            drawShadowCells(c.opaque,c.w->opaqueCells,&c.treeLods);
            drawShadowCells(c.clutter,c.w->clutterCells);
            drawShadowCells(c.terrain,c.w->terrainCells);
        }
        for (const auto& p : c.w->people) {  // at rest: the shadow map is static; the lightest version will do
            if(budgetFrame_ && std::hypot(p.pos.x-centre.x,p.pos.z-centre.z)>shadowReach()+3.f)continue;
            if (!onShadowMap(p.pos - Vec3{1.f, 0.f, 1.f}, p.pos + Vec3{1.f, 2.2f, 1.f})) continue;
            drawShadowCaster(shModel_, c.characters, Mat4::translation(p.pos) * Mat4::rotY(p.yaw), p.lod2First, p.lod2Count);
        }
    }
    glDisable(GL_CULL_FACE);  // cutout foliage and clutter cards are two-sided
    otherProgram(shadowCutProg_);
    activeShadowModel_ = scModel_;
    glUniformMatrix4fv(scLightVP_, 1, GL_FALSE, lightVP_.m);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
    glUniform1i(scTex_, 0);
    for (const auto& c : chunks_) {
        if (!onShadowMap(c.w->lo, c.w->hi)) continue;
        drawShadowCells(c.foliage, c.w->foliageCells, &c.treeLods);
        drawShadowCells(c.clutterCut, c.w->clutterCutCells);
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindFramebuffer(GL_FRAMEBUFFER, sceneTarget());
    glViewport(0, 0, sceneW_, sceneH_);
    // PCSS moments + blur: capture E[d]/E[d^2] from the fresh depth map, blur twice
    // (ping-pong), and publish the result on unit 6 for the lit shader's blocker search.
    // The capture samples the depth texture through a compare-disabled sampler object
    // so .r is raw depth (the depth texture itself stays in compare mode for PCF).
    if (quality_.pcss && shadowMomentsProg_ && shadowBlurProg_ && shadowBlurProgH_ && shadowTex_) {
        if (!shadowRawPing_) makeShadowRawTarget();
        const int half = std::max(64, quality_.shadowSize / 2);
        // Capture moments into the ping target.
        glBindFramebuffer(GL_FRAMEBUFFER, shadowRawPingFbo_);
        glViewport(0, 0, half, half);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        otherProgram(shadowMomentsProg_);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, shadowTex_);
        glBindSampler(1, rawDepthSampler_);  // raw depth, compare disabled (see init)
        glUniform1i(shMomentsTex_, 1);
        glBindVertexArray(fxaaVao_);
        issueArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        glBindSampler(1, 0);
        // Horizontal blur (ping -> pong) then vertical blur (pong -> ping).
        otherProgram(shadowBlurProg_);
        glBindFramebuffer(GL_FRAMEBUFFER, shadowRawPongFbo_);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, shadowRawPing_);
        glUniform1i(shBlurTex_, 1);
        glUniform2f(shBlurTexel_, 1.f / half, 1.f / half);
        glUniform2f(shBlurDir_, 1.f, 0.f);
        glBindVertexArray(fxaaVao_);
        issueArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        otherProgram(shadowBlurProgH_);
        glBindFramebuffer(GL_FRAMEBUFFER, shadowRawPingFbo_);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, shadowRawPong_);
        glUniform1i(shBlurTexH_, 1);
        glUniform2f(shBlurTexelH_, 1.f / half, 1.f / half);
        glUniform2f(shBlurDirH_, 0.f, 1.f);
        glBindVertexArray(fxaaVao_);
        issueArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        shadowRawReady_ = true;
        glBindFramebuffer(GL_FRAMEBUFFER, sceneTarget());
        glViewport(0, 0, sceneW_, sceneH_);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
    }
}

void Renderer::drawShadowCaster(GLint modelLoc, const Batch& b, const Mat4& model, GLsizei first, GLsizei count) {
    if (!b.count) return;
    shadowTris_ += (count < 0 ? b.count : count) / 3;
    glUniformMatrix4fv(modelLoc, 1, GL_FALSE, model.m);
    glBindVertexArray(b.vao);
    const GLsizei isz = b.indexType == GL_UNSIGNED_INT ? 4 : 2;
    issueElements(GL_TRIANGLES, count < 0 ? b.count : count, b.indexType, (const void*)(intptr_t)(first * isz));
}

bool Renderer::onShadowMap(Vec3 lo, Vec3 hi) const {
    if (lo.x > hi.x) return false;  // empty bounds
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int i = 0; i < 8; ++i) {
        Vec3 q{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
        Vec3 l = lightVP_.point(q);  // orthographic: no divide
        x0 = std::min(x0, l.x), x1 = std::max(x1, l.x), y0 = std::min(y0, l.y), y1 = std::max(y1, l.y);
    }
    return x1 >= -1.f && x0 <= 1.f && y1 >= -1.f && y0 <= 1.f;
}

void Renderer::drawShadowCells(const Batch& b, const std::vector<World::Cell>& cells, const World::TreeChoices* trees) {
    if (!b.count) return;
    GLint modelLoc = activeShadowModel_;
    glUniformMatrix4fv(modelLoc, 1, GL_FALSE, Mat4::identity().m);
    glBindVertexArray(b.vao);
    const GLsizei isz = b.indexType == GL_UNSIGNED_INT ? 4 : 2;
    if(budgetFrame_ && b.sourceIndices && !cells.empty()) {
        spanKey_.clear();
        for(const auto& c:cells){
            // Depth from matched whole silhouettes, not all the boughs twice per refresh.
            if(c.treeGroup>=0 && (!trees || c.treeTier!=World::TREE_FAR))continue;
            if(c.kitTier>=0 && c.kitTier!=2)continue;
            if(!onShadowMap(c.lo,c.hi))continue;
            float dx=std::max({c.lo.x-camPos_.x,0.f,camPos_.x-c.hi.x});
            float dz=std::max({c.lo.z-camPos_.z,0.f,camPos_.z-c.hi.z});
            if(dx*dx+dz*dz>(shadowReach()+16.f)*(shadowReach()+16.f))continue;
            spanKey_.push_back(c.first);spanKey_.push_back(c.count);
        }
        if(!spanKey_.empty())drawSelection(b,b.shadow,true,false,0);
        return;
    }
    GLsizei runFirst = 0, runCount = 0;
    auto flush = [&] {
        if (runCount) issueElements(GL_TRIANGLES, runCount, b.indexType, (const void*)(intptr_t)(runFirst * isz)), shadowTris_ += runCount / 3;
        runCount = 0;
    };
    if (cells.empty()) {  // not split into cells: all of it
        runCount = b.count;
        flush();
        return;
    }
    for (const auto& c : cells) {
        if (c.treeGroup >= 0 && (!trees || (*trees)[c.treeGroup] != c.treeTier)) continue;
        if (!c.showsKit(camPos_.x,camPos_.z) || !onShadowMap(c.lo, c.hi)) { flush(); continue; }
        if (runCount && (GLsizei)c.first == runFirst + runCount) runCount += (GLsizei)c.count;
        else { flush(); runFirst = (GLsizei)c.first; runCount = (GLsizei)c.count; }
    }
    flush();
}

void Renderer::streamTails(const FrameParams& f) {
    tails_.count = 0;
    if (!tails_.vao || !f.tailVerts || !f.tailIdx || f.tailIdx->empty()) return;
    const auto& v = *f.tailVerts;
    const auto& i = *f.tailIdx;
    glBindVertexArray(tails_.vao);
    glBindBuffer(GL_ARRAY_BUFFER, tails_.vbo);
    // Orphan every frame, not only on growth: rewriting a buffer the previous frame's draw still
    // reads makes Mali/Adreno either stall the CPU or copy the whole buffer behind our back.
    if (v.size() > tailVCap_) tailVCap_ = v.size() + v.size() / 2;
    glBufferData(GL_ARRAY_BUFFER, tailVCap_ * sizeof(Vertex), nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 0, v.size() * sizeof(Vertex), v.data());
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tails_.ibo);
    if (i.size() > tailICap_) tailICap_ = i.size() + i.size() / 2;
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, tailICap_ * 4, nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, i.size() * 4, i.data());
    glBindVertexArray(0);
    tails_.count = (GLsizei)i.size();
}

void Renderer::drawCharacters(const FrameParams& f, bool outline) {
    if (!outline) streamTails(f);
    if (f.people.empty() && !(f.mount && mount_.count)) return;
    setToon(1.f);
    setOutline(outline ? inkWidth(1.3f, f) : 0.f);
    const int mode = outline ? kCharInkMode : kCharMode;
    const int ditherMode = outline ? kLodCharInkMode : kLodCharMode;
    auto ss = [](float lo, float hi, float v) {
        const float t = clampf((v - lo) / (hi - lo), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };
    bool shState = true;
    const ChunkGpu* cur = nullptr;
    for (const auto& p : f.people) {
        if (!cur || cur->w != p.chunk) {
            cur = nullptr;
            for (const auto& c : chunks_)
                if (c.w == p.chunk) cur = &c;
            if (!cur) continue;
        }
        if (p.index < 0 || p.index >= (int)cur->w->people.size()) continue;
        const auto& wp = cur->w->people[p.index];
        if (outline && p.dist > kCharacterInkDistance) continue;
        if (!visible(wp.pos - Vec3{1.f, 0.f, 1.f}, wp.pos + Vec3{1.f, 2.2f, 1.f})) continue;
        const bool charSh = p.dist - 1.5f <= kShadowCull;

        // Signed handover weight, same convention as the group LODs: positive toward the next
        // coarser mesh, negative toward the finer one. 18 m uses a wider band: that mesh is
        // already small on screen. A live tail has no lod2 equivalent, so it keeps the hard swap.
        constexpr float kNearBand = 0.75f, kFarBand = 1.5f;
        float w = 0.f;
        if (p.level == 0 && p.dist > kCharacterLodDistance - kNearBand)
            w = ss(kCharacterLodDistance - kNearBand, kCharacterLodDistance + kNearBand, p.dist);
        else if (p.level == 1) {
            if (p.dist < kCharacterLodDistance + kNearBand)
                w = -(1.f - ss(kCharacterLodDistance - kNearBand, kCharacterLodDistance + kNearBand, p.dist));
            else if (!p.tail && !p.soft && !p.cloth && p.dist > kCharacterLod2Distance - kFarBand)
                w = ss(kCharacterLod2Distance - kFarBand, kCharacterLod2Distance + kFarBand, p.dist);
        } else if (p.level == 2 && !p.tail && !p.soft && !p.cloth && p.dist < kCharacterLod2Distance + kFarBand)
            w = -(1.f - ss(kCharacterLod2Distance - kFarBand, kCharacterLod2Distance + kFarBand, p.dist));

        auto emitLevel = [&](int level, float alpha) {
            const int m = alpha == 1.f ? mode : ditherMode;
            useLit(m);
            setSkin(1);
            setLodAlpha(alpha);
            if (!outline) glUniform1i(lit_.shadowTaps, charSh ? quality_.shadowTaps : 0);
            float nm[9];
            p.head.normalMatrix(nm);
            glUniformMatrix4fv(lit_.model2, 1, GL_FALSE, p.head.m);
            glUniformMatrix3fv(lit_.nrmMat2, 1, GL_FALSE, nm);
            glUniformMatrix4fv(lit_.breath, 1, GL_FALSE, p.breath.m);
            if (lit_.rigOn >= 0) glUniform1i(lit_.rigOn, p.rigOn ? 1 : 0);
            if (p.rigOn && lit_.rig >= 0) glUniformMatrix4fv(lit_.rig, 16, GL_FALSE, p.rig[0].m);
            // The static ranges read body, soft, cloth, tail. Both tiers cut the same live
            // regions, so the one streamed batch below is still drawn exactly once.
            if (level == 2) {
                drawLit(cur->characters, p.body, m, wp.lod2First, wp.lod2Count);
                return;
            }
            const bool far = level == 1;
            const uint32_t sSize = far ? wp.lodSoftIdx : wp.softIdx;
            const uint32_t cSize = far ? wp.lodClothIdx : wp.clothIdx;
            const uint32_t tSize = far ? wp.lodTailIdx : wp.tailIdx;
            const uint32_t first = far ? wp.lodFirst : wp.first;
            const uint32_t body = (far ? wp.lodCount : wp.count) - sSize - cSize - tSize;
            uint32_t span[4][2];
            int nspan = 0;
            auto push = [&](uint32_t at, uint32_t n) {
                if (!n) return;
                if (nspan && span[nspan - 1][0] + span[nspan - 1][1] == at) span[nspan - 1][1] += n;
                else { span[nspan][0] = at, span[nspan][1] = n, ++nspan; }
            };
            push(0, body);
            push(body, p.soft ? 0 : sSize);
            push(body + sSize, p.cloth ? 0 : cSize);
            push(body + sSize + cSize, p.tail ? 0 : tSize);
            for (int k = 0; k < nspan; ++k) drawLit(cur->characters, p.body, m, first + span[k][0], span[k][1]);
        };
        if (w == 0.f) {
            emitLevel(p.level, 1.f);
        } else {
            const float a = std::abs(w);
            emitLevel(p.level, 1.f - a);
            emitLevel(p.level + (w > 0.f ? 1 : -1), -a);
        }
        setLodAlpha(1.f);
        if (!outline) shState = charSh;
    }
    if (!shState) glUniform1i(lit_.shadowTaps, quality_.shadowTaps);
    useLit(mode);
    setSkin(1);
    setLodAlpha(1.f);
    if (f.mount && mount_.count) {
        // the horse is drawn in character mode with its own articulated rig matrices
        const Mat4 id = Mat4::identity();
        float nm[9];
        f.mountModel.normalMatrix(nm);
        glUniformMatrix4fv(lit_.model2, 1, GL_FALSE, f.mountModel.m);
        glUniformMatrix3fv(lit_.nrmMat2, 1, GL_FALSE, nm);
        glUniformMatrix4fv(lit_.breath, 1, GL_FALSE, id.m);
        if (lit_.rigOn >= 0) glUniform1i(lit_.rigOn, f.mountRigOn ? 1 : 0);
        if (f.mountRigOn && lit_.rig >= 0) glUniformMatrix4fv(lit_.rig, 16, GL_FALSE, f.mountRig[0].m);
        drawLit(mount_, f.mountModel, mode);
    }
    if (tails_.count) {
        // already in world space: every matrix identity (no head weight, no breathing, no rig on the tail)
        const Mat4 id = Mat4::identity();
        float nm[9];
        id.normalMatrix(nm);
        glUniformMatrix4fv(lit_.model2, 1, GL_FALSE, id.m);
        glUniformMatrix3fv(lit_.nrmMat2, 1, GL_FALSE, nm);
        glUniformMatrix4fv(lit_.breath, 1, GL_FALSE, id.m);
        if (lit_.rigOn >= 0) glUniform1i(lit_.rigOn, 0);
        drawLit(tails_, id, mode);
    }
    if (lit_.rigOn >= 0) glUniform1i(lit_.rigOn, 0);
    setSkin(0);
    setOutline(0.f);
}

bool Renderer::visible(Vec3 lo, Vec3 hi) const {
    for (const auto& p : frustum_) {
        // the box corner furthest along the plane normal; if even that is outside, the box is
        float x = p[0] > 0 ? hi.x : lo.x, y = p[1] > 0 ? hi.y : lo.y, z = p[2] > 0 ? hi.z : lo.z;
        if (p[0] * x + p[1] * y + p[2] * z + p[3] < 0) return false;
    }
    return true;
}

void Renderer::drawCells(const Batch& b, const std::vector<World::Cell>& cells, int mode, float maxDist,
                         bool shadowed, const World::TreeChoices* trees, const World::TreeBlend* blend,
                         int lodPass, float chunkAlpha) {
    if (!b.count) return;
    const int before = tris_;
    struct Tally { Renderer& r; const Batch& b; int before; ~Tally() {
        // which member of a ChunkGpu this batch is: chunks_ is one array, so it's address arithmetic
        // (it used to scan every chunk on each of the few hundred drawCells calls per frame)
        int cat = 7;
        const char* p = reinterpret_cast<const char*>(&b);
        const char* base = reinterpret_cast<const char*>(r.chunks_.data());
        if (!r.chunks_.empty() && p >= base && p < base + r.chunks_.size() * sizeof(ChunkGpu)) {
            const size_t off = (size_t)(p - base) % sizeof(ChunkGpu);
            if (off == offsetof(ChunkGpu, opaque)) cat = 0; else if (off == offsetof(ChunkGpu, clutter)) cat = 1;
            else if (off == offsetof(ChunkGpu, terrain)) cat = 2; else if (off == offsetof(ChunkGpu, foliage)) cat = 3;
            else if (off == offsetof(ChunkGpu, clutterCut)) cat = 4;
            else if (off == offsetof(ChunkGpu, grass) || off == offsetof(ChunkGpu, blades)) cat = 5;
        }
        r.catTris[cat] += r.tris_ - before;
    } } tally{*this, b, before};
    // Cells are built in (x, z) grid order, not view order. Shading them in that order means a far
    // building can be lit before the near one that covers it, so early-Z rejects almost nothing.
    // Sort the visible cells near-to-far; it costs a few extra draw calls (ranges stop merging) but
    // removes the overdraw, which is the expensive side on a tile GPU.
    cellOrder_.clear();
    cellOrder_.reserve(cells.size());
    auto ss = [](float lo, float hi, float v) {
        const float t = clampf((v - lo) / (hi - lo), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };
    // Signed handover weight: positive fades from this tier to the next coarser one,
    // negative toward the finer one. Trees carry their weight from selectTreeLods; kit and
    // cover groups derive it from the same camera distance their hard switch already uses.
    auto cellBlend = [&](const World::Cell& c) {
        if (chunkAlpha != 1.f) return 0.f;  // one dither at a time: chunk swap owns the band
        if (c.treeGroup >= 0) return blend ? (*blend)[c.treeGroup] : 0.f;
        if (c.kitTier >= 0) {
            const float dx = c.coverX - camPos_.x, dz = c.coverZ - camPos_.z;
            const float d = std::sqrt(dx * dx + dz * dz);
            const float a = c.kitLow ? 8.f : 14.f, b = c.kitLow ? 17.f : 34.f;
            const float band = c.kitLow ? 1.5f : 2.5f;
            if (c.kitTier == 0) return ss(a - band, a + band, d);
            if (c.kitTier == 1) {
                if (d < a + band) return -(1.f - ss(a - band, a + band, d));
                if (d > b - band) return ss(b - band, b + band, d);
                return 0.f;
            }
            return -(1.f - ss(b - band, b + band, d));
        }
        if (c.coverTier >= 0) {
            const float dx = c.coverX - camPos_.x, dz = c.coverZ - camPos_.z;
            const float w = ss(16.f, 20.f, std::sqrt(dx * dx + dz * dz));
            return c.coverTier == 0 ? w : -(1.f - w);
        }
        return 0.f;
    };
    auto ownTier = [](const World::Cell& c) {
        if (c.treeGroup >= 0) return (int)c.treeTier;
        if (c.kitTier >= 0) return (int)c.kitTier;
        if (c.coverTier >= 0) return (int)c.coverTier;
        return -1;
    };
    auto chosenTier = [&](const World::Cell& c) {
        if (c.treeGroup >= 0) return trees ? (int)(*trees)[c.treeGroup] : -1;
        return ownTier(c);
    };
    auto lodAlpha = [&](const World::Cell& c) {
        const float w = std::abs(cellBlend(c));
        return lodPass == 1 ? 1.f - w : -w;
    };
    for (const auto& c : cells) {
        const int tier = chosenTier(c);
        const float w = cellBlend(c);
        if (tier < 0) {
            if (lodPass != 0) continue;  // ordinary scenery is never drawn twice
        } else if (lodPass == 0) {
            // A group in a crossfade band is submitted by the two dither passes instead.
            if (w != 0.f) continue;
            if (c.kitTier >= 0 && !c.showsKit(camPos_.x, camPos_.z)) continue;
            if (c.coverTier >= 0) {
                const float cx = c.coverX - camPos_.x, cz = c.coverZ - camPos_.z;
                if ((cx * cx + cz * cz >= 18.f * 18.f) != (c.coverTier == 1)) continue;
            }
            if (c.treeGroup >= 0 && tier != c.treeTier) continue;
        } else {
            if (w == 0.f) continue;
            const int adjacent = tier + (w > 0.f ? 1 : -1);
            const int needed = lodPass == 1 ? tier : adjacent;
            if (needed != ownTier(c)) continue;
        }
        float dx = std::max({c.lo.x - camPos_.x, 0.f, camPos_.x - c.hi.x});
        float dz = std::max({c.lo.z - camPos_.z, 0.f, camPos_.z - c.hi.z});
        float d = std::sqrt(dx * dx + dz * dz);
        bool show = (maxDist <= 0 || d < maxDist) && d < atmos_.hazeEnd + 10.f && visible(c.lo, c.hi);
        if (show) cellOrder_.emplace_back(d, &c);
    }
    if (cellOrder_.empty()) return;  // no program, uniform or VAO changes for an invisible batch
    useLit(mode);
    if (!shadowed) glUniform1i(lit_.shadowTaps, 0);
    if (!modelIsIdentity_[mode]) {
        static constexpr float identity3[] = {1,0,0, 0,1,0, 0,0,1};
        if (lit_.model >= 0) glUniformMatrix4fv(lit_.model, 1, GL_FALSE, Mat4::identity().m);
        if (lit_.nrmMat >= 0) glUniformMatrix3fv(lit_.nrmMat, 1, GL_FALSE, identity3);
        modelIsIdentity_[mode] = true;
    }
    glBindVertexArray(b.vao);
    if (budgetFrame_ && b.sourceIndices) {
        const float limit=shadowReach()*.92f+1.f;
        spanKey_.clear();int nearCount=0;
        // Combine exact visible ranges by uniform state. Keep the vertex buffer static.
        for(int part=0;part<2;++part)for(const auto& e:cellOrder_){
            const bool receives=shadowed && e.first<=limit;
            if(receives!=(part==0))continue;
            spanKey_.push_back(e.second->first);spanKey_.push_back(e.second->count);
            if(receives)nearCount+=e.second->count;
        }
        drawSelection(b,b.color,false,shadowed,nearCount);
        if(!shadowed)glUniform1i(lit_.shadowTaps,quality_.shadowTaps);
        return;
    }
    std::sort(cellOrder_.begin(), cellOrder_.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    const GLsizei isz = b.indexType == GL_UNSIGNED_INT ? 4 : 2;
    // Keep the original near-to-far order and the shadow split. When a static
    // selection keeps recurring, issue its disjoint spans from one index buffer.
    // While moving, draw the original spans immediately instead of uploading
    // a new buffer every frame. Cap both individual and per-frame uploads.
    // Dither passes need a different keep fraction per tree group, so they stay as exact cell
    // ranges; the cached selection buffer only applies to the single-alpha normal pass.
    if (b.sourceIndices && cellOrder_.size() >= 4 && lodPass == 0 && chunkAlpha == 1.f) {
        spanKey_.clear();
        int nearCount = 0, total = 0;
        for (const auto& e : cellOrder_) {
            const auto& c = *e.second;
            if (shadowed && e.first <= kShadowCull) nearCount += c.count;
            total += c.count;
            if (!spanKey_.empty() && spanKey_[spanKey_.size()-2] + spanKey_.back() == c.first)
                spanKey_.back() += c.count;
            else { spanKey_.push_back(c.first); spanKey_.push_back(c.count); }
        }
        if (spanKey_.size() >= 8 && total <= (128 * 1024) / isz) {
            auto& sel = b.color;
            if (sel.key != spanKey_) {
                sel.key = spanKey_;
                sel.uploaded = false;
                sel.stable = 0;
            } else if (sel.uploaded || (++sel.stable >= 3 && uploadBytes_ + total * isz <= 256 * 1024)) {
                drawSelection(b, sel, false, shadowed, nearCount);
                if (!shadowed) glUniform1i(lit_.shadowTaps, quality_.shadowTaps);
                return;
            }
        }
    }
    GLsizei first = 0, count = 0;
    auto flush = [&] {
        if (!count) return;
        issueElements(GL_TRIANGLES, count, b.indexType, (const void*)(intptr_t)(first * isz));
        ++draws_;
        tris_ += count / 3;
        count = 0;
    };
    bool shState = shadowed;
    float alphaState = chunkAlpha != 1.f ? chunkAlpha : 1.f;
    if (chunkAlpha != 1.f) setLodAlpha(chunkAlpha);
    for (const auto& e : cellOrder_) {
        const bool cellSh = shadowed && e.first <= kShadowCull;
        if (cellSh != shState) {
            flush();
            glUniform1i(lit_.shadowTaps, cellSh ? quality_.shadowTaps : 0);
            shState = cellSh;
        }
        if (lodPass != 0) {
            const float a = lodAlpha(*e.second);
            if (a != alphaState) {
                flush();
                setLodAlpha(a);
                alphaState = a;
            }
        }
        // Adjacent ranges in the sorted sequence can share a draw without reordering
        // any geometry (important for coplanar surfaces and the cutout prepass).
        if (count && first + count != (GLsizei)e.second->first) flush();
        if (!count) first = (GLsizei)e.second->first;
        count += e.second->count;
    }
    flush();
    if (!shState) glUniform1i(lit_.shadowTaps, quality_.shadowTaps);
    if (lodPass != 0 || chunkAlpha != 1.f) setLodAlpha(1.f);
}

// Submit the selected triangles from a single VBO. Common contiguous spans need
// no upload; disjoint cells share an IBO until their exact span list changes.
// The original VAO binding is always restored, including for other quality levels.
bool Renderer::drawSelection(const Batch& b,Batch::Selection& cache,bool shadow,bool shadowed,int nearCount) {
    int count=0; bool contiguous=true;
    for(size_t i=0;i<spanKey_.size();i+=2) {
        if(i && spanKey_[i]!=spanKey_[i-2]+spanKey_[i-1])contiguous=false;
        count+=spanKey_[i+1];
    }
    if(!count)return false;
    const bool small=b.indexType==GL_UNSIGNED_SHORT; size_t stride=small?2:4;
    size_t base=contiguous?spanKey_[0]:0;
    if(!contiguous) {
        if(!cache.ibo)glGenBuffers(1,&cache.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,cache.ibo);
        if(!cache.uploaded || cache.key!=spanKey_) {
            const auto& src=*b.sourceIndices;
            auto pack=[&](auto& dst) {dst.clear();dst.reserve(count);
                for(size_t i=0;i<spanKey_.size();i+=2) {
                    auto p=src.begin()+spanKey_[i];dst.insert(dst.end(),p,p+spanKey_[i+1]);
                }
                glBufferData(GL_ELEMENT_ARRAY_BUFFER,count*stride,dst.data(),GL_DYNAMIC_DRAW);
            };
            if(small)pack(packed16_);else pack(packed32_);
            cache.key=spanKey_;cache.uploaded=true;uploadBytes_+=int(count*stride);
        }
    }
    auto issue=[&](int offset,int n) {
        if(!n)return;
        issueElements(GL_TRIANGLES,n,b.indexType,(const void*)(intptr_t)((base+offset)*stride));
        if(shadow)shadowTris_+=n/3;else{++draws_;tris_+=n/3;}
    };
    if(shadow)issue(0,count);
    else {
        issue(0,nearCount);
        if(count>nearCount) {
            if(shadowed)glUniform1i(lit_.shadowTaps,0);
            issue(nearCount,count-nearCount);
            if(shadowed)glUniform1i(lit_.shadowTaps,quality_.shadowTaps);
        }
    }
    if(!contiguous)glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,b.ibo);
    return true;
}

std::string Renderer::budgetStats() const {
    char msg[192];std::snprintf(msg,sizeof msg,"\n    budget active=%d actual_calls=%d actual_tris=%d shadow_calls=%d shadow_tris=%d index_upload=%d", (int)budgetFrame_,apiCalls_,apiTris_,shadowCalls_,shadowTris_,uploadBytes_);return msg;
}

void Renderer::setTarget(GLuint fbo) {
    target_ = fbo;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGetIntegerv(GL_SAMPLES, &samples_);
}

void Renderer::resize(int w, int h) {
    width_ = std::max(1, w);
    height_ = std::max(1, h);
    glViewport(0, 0, width_, height_);
    updateSceneSize();
    makeSceneTarget();
}

// The scene buffer's size from the window and the render resolution. Dynamic resolution then draws
// into part of it, so it never reallocates while you play.
void Renderer::updateSceneSize() {
    const int shortSide = std::min(width_, height_);
    const float s = quality_.renderShort > 0 ? std::min(1.f, quality_.renderShort / (float)shortSide) : 1.f;
    sceneMaxW_ = std::max(1, (int)std::lround(width_ * s));
    sceneMaxH_ = std::max(1, (int)std::lround(height_ * s));
    if (quality_.dynFps <= 0) dynScale_ = 1.f;
    sceneW_ = std::max(1, (int)std::lround(sceneMaxW_ * dynScale_));
    sceneH_ = std::max(1, (int)std::lround(sceneMaxH_ * dynScale_));
}

void Renderer::makeSceneTarget() {
    if (!fxaa_[0].id) return;  // called from resize before init on some paths
    if (sceneFbo_) {
        glDeleteFramebuffers(1, &sceneFbo_);
        glDeleteTextures(1, &sceneTex_);
        glDeleteRenderbuffers(1, &sceneDepth_);
        if (sceneDepthTex_) { glDeleteTextures(1, &sceneDepthTex_); sceneDepthTex_ = 0; }
    }
    if (postFbo_) {
        glDeleteFramebuffers(1, &postFbo_);
        glDeleteTextures(1, &postTex_);
        postFbo_ = postTex_ = 0;
    }
    const int width_ = sceneMaxW_, height_ = sceneMaxH_;  // the scene buffer, not the window
    glGenTextures(1, &sceneTex_);
    glBindTexture(GL_TEXTURE_2D, sceneTex_);
    // immutable storage: Mali (and newer Adreno) only compress render targets reliably (AFBC/UBWC)
    // when the format and size can never change, and this one is written and read every frame
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width_, height_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // GTAO reads the scene depth as a texture; otherwise keep the renderbuffer (cheaper
    // on tilers, and the FXAA pass invalidates depth either way).
    if (quality_.gtao) {
        if (sceneDepthTex_) glDeleteTextures(1, &sceneDepthTex_);
        sceneDepthTex_ = 0;
        glGenTextures(1, &sceneDepthTex_);
        glBindTexture(GL_TEXTURE_2D, sceneDepthTex_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT24, width_, height_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &sceneFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneTex_, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sceneDepthTex_, 0);
    } else {
        // GTAO off: release any scene-depth texture from an earlier GTAO-on build, so a
        // stale non-zero id can neither leak nor fool setQuality's rebuild gate.
        if (sceneDepthTex_) { glDeleteTextures(1, &sceneDepthTex_); sceneDepthTex_ = 0; }
        glGenRenderbuffers(1, &sceneDepth_);
        glBindRenderbuffer(GL_RENDERBUFFER, sceneDepth_);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width_, height_);
        glGenFramebuffers(1, &sceneFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneTex_, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, sceneDepth_);
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        ASH_LOGE("FXAA target incomplete, drawing straight to the surface");
        glDeleteFramebuffers(1, &sceneFbo_);
        glDeleteTextures(1, &sceneTex_);
        glDeleteRenderbuffers(1, &sceneDepth_);
        if (sceneDepthTex_) glDeleteTextures(1, &sceneDepthTex_);
        sceneFbo_ = sceneTex_ = sceneDepth_ = sceneDepthTex_ = 0;
    }
    // smaller than the window (now or under dynamic resolution): FXAA's output, for the upscaler
    if (sceneFbo_ && (sceneMaxW_ != this->width_ || sceneMaxH_ != this->height_ || quality_.dynFps > 0)) {
        glGenTextures(1, &postTex_);
        glBindTexture(GL_TEXTURE_2D, postTex_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, sceneMaxW_, sceneMaxH_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &postFbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, postFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, postTex_, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            ASH_LOGE("upscale target incomplete");
            glDeleteFramebuffers(1, &postFbo_);
            glDeleteTextures(1, &postTex_);
            postFbo_ = postTex_ = 0;
        }
    }
    if (!postFbo_) {  // nothing to upscale from: the scene is the window's size
        sceneMaxW_ = sceneW_ = this->width_;
        sceneMaxH_ = sceneH_ = this->height_;
        dynScale_ = 1.f;
    }
    // Half-res GTAO AO and planar-reflection targets follow the scene size; they are
    // (re)built here so launch (init before resize) and renderShort changes both land.
    if (quality_.gtao && aoProg_ && sceneFbo_) makeAoTarget();
    if (quality_.planarReflection && sceneFbo_) makeReflTarget();
    ASH_LOGI("scene %dx%d into a %dx%d window (%s)", sceneMaxW_, sceneMaxH_, this->width_, this->height_,
             postFbo_ ? (quality_.upscaler ? "SGSR" : "bilinear") : "native");
    glBindFramebuffer(GL_FRAMEBUFFER, target_);
}

// Binds the window and tells a tiler none of its old contents are needed (every pixel is rewritten,
// and the window's depth/stencil are never used: the scene is drawn offscreen).
static void bindWindow(GLuint target, int w, int h) {
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, w, h);
    if (target == 0) {
        const GLenum all[3] = {GL_COLOR, GL_DEPTH, GL_STENCIL};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 3, all);
    } else {
        const GLenum all[2] = {GL_COLOR_ATTACHMENT0, GL_DEPTH_STENCIL_ATTACHMENT};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 2, all);
    }
}

static void windowDone(GLuint target) {  // and nothing but the colour needs to be written back
    const GLenum ds[2] = {GL_DEPTH, GL_STENCIL};
    const GLenum dsFbo[1] = {GL_DEPTH_STENCIL_ATTACHMENT};
    if (target == 0) glInvalidateFramebuffer(GL_FRAMEBUFFER, 2, ds);
    else glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, dsFbo);
}

// The post pass: FXAA and sun shafts over the scene, straight into the window when the scene is the
// window's size; otherwise into postTex_ at the scene's size, then upscaled into the window.
void Renderer::drawFxaa() {
    if (!sceneFbo_) return;  // no offscreen target: the scene is already in the window
    const bool upscale = postFbo_ && (sceneW_ != width_ || sceneH_ != height_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    // fake sun shafts: project the sun to the screen and let the post pass rake the bright pixels
    // towards it. It reads the scene, so occluders cut the shafts without any extra work.
    float sunU = 0.5f, sunV = 0.5f, rays = 0.f;
    if (frame_ && quality_.shafts) {
        const Mat4 vp = frame_->proj * frame_->view;
        const Vec3 p = frame_->camPos + sunDir_ * 500.f;
        const float x = vp.m[0] * p.x + vp.m[4] * p.y + vp.m[8] * p.z + vp.m[12];
        const float y = vp.m[1] * p.x + vp.m[5] * p.y + vp.m[9] * p.z + vp.m[13];
        const float w = vp.m[3] * p.x + vp.m[7] * p.y + vp.m[11] * p.z + vp.m[15];
        if (w > 0.f) {
            sunU = 0.5f * x / w + 0.5f;
            sunV = 0.5f * y / w + 0.5f;
            const float outside = std::max({-sunU, sunU - 1.f, -sunV, sunV - 1.f, 0.f});
            const float vis = 1.f - std::min(1.f, outside * 2.5f);
            rays = vis * std::min(1.f, std::max({sunCol_.x, sunCol_.y, sunCol_.z}) * 1.6f);
        }
    }
    // probe: what the fullscreen pass costs (a blit is near free); otherwise skipped when there is
    // nothing for it to do
    const bool post = !(debug_ & DBG_NO_POST) && (quality_.fxaa || rays > 0.f);
    if (!post && !upscale) {
        bindWindow(target_, width_, height_);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFbo_);
        glBlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, target_);
    } else {
        if (post) {
            if (upscale) {
                glBindFramebuffer(GL_FRAMEBUFFER, postFbo_);
                glViewport(0, 0, sceneW_, sceneH_);
                const GLenum c[1] = {GL_COLOR_ATTACHMENT0};
                glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, c);
            } else {
                bindWindow(target_, width_, height_);
            }
            const FxaaProg& P = fxaa_[quality_.fxaa ? 0 : 1];
            glUseProgram(P.id);
            litCur_ = -1;
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, sceneTex_);
            glUniform1i(P.tex, 0);
            glUniform2f(P.texel, 1.f / sceneMaxW_, 1.f / sceneMaxH_);
            glUniform2f(P.uvScale, (float)sceneW_ / sceneMaxW_, (float)sceneH_ / sceneMaxH_);
            glUniform2f(P.uvMax, (sceneW_ - 0.5f) / sceneMaxW_, (sceneH_ - 0.5f) / sceneMaxH_);
            glUniform2f(P.sun, sunU, sunV);
            glUniform3f(P.rayCol, sunCol_.x * 0.30f, sunCol_.y * 0.30f, sunCol_.z * 0.30f);
            glUniform1f(P.rays, rays);
            glBindVertexArray(fxaaVao_);
            issueArrays(GL_TRIANGLES, 0, 3);
            glBindVertexArray(0);
        }
        if (upscale) drawUpscale(post ? postTex_ : sceneTex_, sceneMaxW_, sceneMaxH_);
        else windowDone(target_);
    }
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

void Renderer::drawUpscale(GLuint tex, int texW, int texH) {
    bindWindow(target_, width_, height_);
    const UpProg& P = up_[quality_.upscaler ? 1 : 0];
    glUseProgram(P.id);
    litCur_ = -1;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(P.src, 0);
    glUniform4f(P.srcInfo, 1.f / texW, 1.f / texH, (float)texW, (float)texH);
    glUniform2f(P.srcScale, (float)sceneW_ / texW, (float)sceneH_ / texH);
    glUniform2f(P.invOut, 1.f / width_, 1.f / height_);
    glBindVertexArray(fxaaVao_);
    issueArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    windowDone(target_);
}

void Renderer::drawLit(const Batch& b, const Mat4& model, int mode, GLsizei first, GLsizei count) {
    if (!b.count) return;
    float nm[9];
    model.normalMatrix(nm);
    useLit(mode);
    // Embers share mode 0 with the static buildings and rocks. Their moving
    // transform must never leak into the next static draw, including next frame.
    modelIsIdentity_[mode] = false;
    if (lit_.model >= 0) glUniformMatrix4fv(lit_.model, 1, GL_FALSE, model.m);
    if (lit_.nrmMat >= 0) glUniformMatrix3fv(lit_.nrmMat, 1, GL_FALSE, nm);
    glBindVertexArray(b.vao);
    const GLsizei isz = b.indexType == GL_UNSIGNED_INT ? 4 : 2;
    issueElements(GL_TRIANGLES, count < 0 ? b.count : count, b.indexType, (const void*)(intptr_t)(first * isz));
    draws_++;
    tris_ += (count < 0 ? b.count : count) / 3;
}

void Renderer::useLit(int mode) {
    if (mode < 0 || mode >= kLitModes) mode = 0;
    if (litCur_ == mode) return;
    lit_ = litVar_[mode];
    glUseProgram(lit_.id);
    litCur_ = mode;
    if (litStamp_[mode] != frameNo_) {
        litStamp_[mode] = frameNo_;
        frameUniforms();
    }
    glUniform1f(lit_.toon, toonV_);
    glUniform1f(lit_.outline, outlineV_);
    glUniform2f(lit_.fade, fadeV_[0], fadeV_[1]);
    glUniform1f(lit_.push, pushV_);
    glUniform1i(lit_.skin, skinV_);
    glUniform1f(lit_.fxAlpha, fxAlphaV_);
    if (lit_.lodAlpha >= 0) glUniform1f(lit_.lodAlpha, lodAlphaV_);
}

// Uniforms that are the same for every draw in a frame (camera, sun, haze, lights, quality).
void Renderer::frameUniforms() {
    const FrameParams& f = *frame_;
    const Atmosphere& a = atmos_;
    // Planar reflection swaps in the mirrored view for its pass (see render()):
    // viewOverrideOn_ makes every lit program use it until the pass restores.
    const Mat4 viewProj = viewOverrideOn_ ? f.proj * viewOverride_ : f.proj * f.view;
    const float invRes[2] = {1.f / sceneW_, 1.f / sceneH_};
    glUniformMatrix4fv(lit_.viewProj, 1, GL_FALSE, viewProj.m);
    glUniformMatrix4fv(lit_.shadowVP, 1, GL_FALSE, shadowVP_.m);
    glUniform1f(lit_.time, f.time);
    setVec3(lit_.cam, f.camPos);
    setVec3(lit_.sunDir, sunDir_);
    setVec3(lit_.sunCol, curSun_);
    setVec3(lit_.hemiSky, curHemiSky_);
    glUniform4f(lit_.weather, f.wet, f.rainAmount, f.flash, 0.f);
    setVec3(lit_.hemiGround, hemiGround_);
    const float plCut = (f.debug & DBG_NO_POINT_LIGHTS) ? 0.f : 1.f;
    float plPos[8], plCol[6];
    for (int i = 0; i < 2; ++i) {
        const auto& l = f.lights[i];
        plPos[i * 4] = l.pos.x; plPos[i * 4 + 1] = l.pos.y; plPos[i * 4 + 2] = l.pos.z;
        // a zero cutoff makes the shader's `d2 < cutoff * cutoff` test fail everywhere
        plPos[i * 4 + 3] = l.radius * plCut;
        plCol[i * 3] = l.color.x; plCol[i * 3 + 1] = l.color.y; plCol[i * 3 + 2] = l.color.z;
    }
    glUniform4fv(lit_.plPos, 2, plPos);
    glUniform3fv(lit_.plCol, 2, plCol);
    setVec3(lit_.fogCol, fogCol_);
    setVec3(lit_.fogSunCol, fogSunCol_);
    setVec3(lit_.skySunDir, skySunDir_);
    glUniform1f(lit_.shadowTexel, 1.f / quality_.shadowSize);
    glUniform4f(lit_.haze, a.hazeStart, a.hazeEnd, shadowReach() * 0.6f, shadowReach() * 0.92f);
    glUniform1f(lit_.exposure, a.exposure);
    setVec3(lit_.grade, a.grade);
    glUniform2fv(lit_.invRes, 1, invRes);
    glUniform1i(lit_.debug, f.debug);
    glUniform1i(lit_.shadowTaps, quality_.shadowTaps);
    glUniform1i(lit_.normalMap, quality_.normalMaps ? 1 : 0);
    glUniform4f(lit_.terrain, -1.f, 0.f, 0.f, -1.f);
    // Fade centre for the procedural detail: normally the shadow map centre,
    // so detail appears in the same disc the shadow map covers; with shadows
    // off the map never redraws, so track the camera or the detail would fade
    // out around a stale 1e9 sentinel.
    if (lit_.dispCentre >= 0) setVec3(lit_.dispCentre, quality_.shadowTaps > 0 ? shadowCentre_ : f.camPos);
    if (lit_.pcssParams >= 0)
        // x: sharp-map search radius (texels, parity only), y: moments-map search radius
        // (moments texels), z: sun-radius scale, w: moments-ready gate (0 until captured).
        glUniform4f(lit_.pcssParams, 6.f, 6.f, 0.35f, shadowRawReady_ ? 1.f : 0.f);
    if (lit_.aoParams >= 0)
        // x: strength (0 disables; also 0 in the soft lab, which skips the pass),
        // yz: 1/sceneMax (AO uv scale, dyn-res correct).
        glUniform4f(lit_.aoParams, quality_.gtao && aoTex_ && aoValid_ && !(f.debug & DBG_SOFT_ONLY) ? 0.85f : 0.f,
                    1.f / std::max(sceneMaxW_, 1), 1.f / std::max(sceneMaxH_, 1), 0.f);
    if (lit_.snowRect >= 0)
        glUniform4f(lit_.snowRect, f.snowCenterX, f.snowCenterZ, 1.f / std::max(f.snowSpan, 0.1f), f.snowStrength);
}

// The frame's light from the blended atmosphere and the two skies it fades between.
void Renderer::lighting(const Atmosphere& a) {
    atmos_ = a;
    auto dirAt = [](float az, float el) { return Vec3{std::cos(az) * std::cos(el), std::sin(el), std::sin(az) * std::cos(el)}; };
    const Sky fallback;
    const Sky& A = a.skyA >= 0 && a.skyA < (int)skies_.size() ? skies_[a.skyA] : fallback;
    const Sky& B = a.skyB >= 0 && a.skyB < (int)skies_.size() ? skies_[a.skyB] : A;
    const float m = clampf(a.skyMix, 0.f, 1.f);
    const float lift = lerpf(a.skyLiftA, a.skyLiftB, m);
    // The day/night cycle supplies the azimuth and elevation; at solar noon they equal the old
    // fixed kSunAzimuth + biome elevation, so midday renders exactly as it did before the cycle.
    skySunDir_ = dirAt(a.sunAzimuth, a.sunElevation + lift);
    sunDir_ = dirAt(a.sunAzimuth, a.sunElevation);
    sunCol_ = a.sunColor;
    const float scale = lerpf(a.skyScaleA, a.skyScaleB, m);
    Vec3 zen = lerp(A.zenith, B.zenith, m), hor = lerp(A.horizon, B.horizon, m);
    Vec3 skyAvg = (zen * 0.6f + hor * 0.4f) * scale;
    hemiSky_ = skyAvg * (a.ambientSky * PI);
    hemiGround_ = a.groundBounce * (a.ambientGround * PI);
    fogCol_ = Vec3{hor.x * a.fogTint.x, hor.y * a.fogTint.y, hor.z * a.fogTint.z} * scale;
    {   // the haze must match the sky it melts into: same saturation
        const float l = fogCol_.x * 0.2126f + fogCol_.y * 0.7152f + fogCol_.z * 0.0722f;
        fogCol_ = Vec3{l, l, l} + (fogCol_ - Vec3{l, l, l}) * a.skySat;
        fogCol_ = Vec3{std::max(fogCol_.x, 0.f), std::max(fogCol_.y, 0.f), std::max(fogCol_.z, 0.f)};
    }
    // Warm face of the haze, toward the sun. Was (1.7, 1.2, 0.8), which pulled a cool fog all the way
    // back to warm: on the swamp's new tinted fog the B/R fell to 0.87. Gentle, so a cool biome keeps
    // its cool haze and a warm one still reads warm.
    fogSunCol_ = Vec3{fogCol_.x * 1.35f, fogCol_.y * 1.15f, fogCol_.z * 0.95f};
    float intensity = std::max(0.001f, std::max({a.sunColor.x, a.sunColor.y, a.sunColor.z}) / 1.f);
    sunDisc_ = a.sunColor * (1.6f / std::max(1.f, intensity));
    Vec3 hz = hor * scale;
    skyLum_ = hz.x * 0.2126f + hz.y * 0.7152f + hz.z * 0.0722f;
}

// The first-person blade is a viewmodel: the world swing kept in the camera's yaw frame,
// anchored low-right, pitched/rolled with the view. Shared by drawSword and the slash echo so
// the trail hangs exactly where the blade sweeps. A live swing adds sway: the hilt lags the
// cut (counter-sway out of the chamber, overshoot through the follow-through) so the
// viewmodel trails the hands instead of pivoting rigidly on them. `sway` is the same
// field drawSword reads for the off-hand drop/fade; 0 outside a swing.
struct ViewModelSpan { Vec3 base, axis; float side, low, depth, sway = 0.f; };
static FrameParams::SwipeInfo swipeInfo(const FrameParams& f, const Capsule& blade) {
    FrameParams::SwipeInfo info{0.f, 0.f, 0.f, false};
    if (blade.radius <= 0.f) return info;
    const Vec3 span = blade.tip - blade.base;
    const float len = length(span);
    if (len < 1e-4f) return info;
    const Vec3 rel = blade.base - f.camPos;
    info.lagX = clampf(dot(rel, f.camRight) * 1.6f, -.35f, .5f);
    info.lagY = clampf(rel.y * 1.2f, -.4f, .3f);
    info.drop = clampf(-rel.y * 1.4f, 0.f, 1.f);
    info.active = length(rel) < 3.5f;
    return info;
}
static ViewModelSpan viewModelMap(const FrameParams& f, const Capsule& blade) {
    const Vec3 span = blade.tip - blade.base;
    const Vec3 back{f.view.m[2], f.view.m[6], f.view.m[10]};
    const Vec3 levelBack = normalize(Vec3{back.x, 0, back.z});
    const Vec3 levelRight{levelBack.z, 0, -levelBack.x};
    const Vec3 rel = blade.base - f.camPos;
    ViewModelSpan vm;
    vm.axis = Vec3{dot(span, levelRight), span.y, dot(span, levelBack)};
    // Both ends stay away from the near plane even if turning mid-swing.
    // Give the downward follow-through room on screen instead of letting the tip drop out
    // of the viewmodel just as it reaches floor height. Echoes use this same framing.
    const float lowCut = smoothstep(.42f, .95f, -vm.axis.y);
    const float highCut = smoothstep(.75f, 1.15f, vm.axis.y);
    // Blade thrust forward through the cut (axis.z < 0, pointing at the eye): pull the
    // hilt back so the tip keeps screen length instead of collapsing into a stub.
    const float fwdPull = smoothstep(.75f, 1.15f, std::max(-vm.axis.z, 0.f));
    vm.depth = std::max(1.38f - .40f * dot(rel, levelBack), .76f + std::max(vm.axis.z, 0.f)) +
               .42f * lowCut + .45f * fwdPull;
    // Hilt rides the guard harder than the old 0.57/0.48 gains: it travels with the body
    // through the cut (chamber high-right, finish low-left) instead of pivoting in place.
    // Idle guard (rel .31,-.36) still lands low-right. Hitbox/enemy clip unaffected.
    vm.side = clampf(.18f + .95f * dot(rel, levelRight) + .08f * highCut, -.30f, .60f * vm.depth / f.proj.m[0]);
    vm.low = clampf(-.59f + .85f * (rel.y + .64f) + .08f * lowCut + .14f * highCut, -1.05f, .28f);
    // Viewmodel sway (first person only; world hitbox untouched): lag the hilt behind
    // the cut around the chamber and let it overshoot past the finish. The echo uses
    // the same map, so its ribbon follows the lagging blade rather than the baked one.
    const FrameParams::SwipeInfo sw = swipeInfo(f, blade);
    vm.sway = sw.active ? sw.lagX : 0.f;
    vm.side += sw.active ? -sw.lagX * .10f : 0.f;
    vm.low += sw.active ? (sw.lagY * .06f - sw.drop * .05f) : 0.f;
    vm.base = f.camPos + f.camRight * vm.side + f.camUp * vm.low - back * vm.depth;
    return vm;
}

// Blade frame: Y along the blade, X across the flat, Z the flat normal (mesh: width along
// local X, flat faces +Z). alignY's minimal rotation whips the flat ~63°/tick mid-cut, so
// settle rolls it onto the view-pinned frame: X (near-)perpendicular to the blade on screen,
// flat facing the camera — the flat leads the cut, no whip. At low settle the blade is aligned
// with the scabbard axis; the roll happens as it leaves the sheath. `axis` is camera-space
// (right/up/back), so the pinned reference is +Z (back).
static Mat4 bladeFrame(Vec3 axis, float settle) {
    const Vec3 ax = normalize(axis);
    const Mat4 base = Mat4::alignY(ax);
    if (settle <= 0.f) return base;
    Vec3 across = cross(ax, Vec3{0, 0, 1});
    const float m = length(across);
    if (m < .06f) return base;  // blade aimed at the eye: width undefined, keep minimal roll
    across *= 1.f / m;
    const Vec3 x0 = base.dir(Vec3{1, 0, 0});
    const float phi = std::atan2(dot(ax, cross(x0, across)), std::max(dot(x0, across), -1.f));
    return base * Mat4::rotY(phi * settle);
}

void Renderer::drawSword(const FrameParams& f, const Mat4& viewProj, const Capsule& blade, bool player) {
    if (blade.radius <= 0.f) return;
    const Vec3 span = blade.tip - blade.base;
    const float len = length(span);
    if (len < 1e-4f) return;
    const Vec3 base = blade.base;
    Mat4 swordPose, sleeveModel[2], scabbardModel;
    const bool held = player && f.playerDraw > 0.f;
    const float settle = smoothstep(.60f, 1.f, f.playerDraw);
    const Mat4 leftHand = Mat4::translation({0, -.13f, 0}) * Mat4::scale({-1, 1, 1});
    if (player) {
        const ViewModelSpan vm = viewModelMap(f, blade);
        const Vec3 back{f.view.m[2], f.view.m[6], f.view.m[10]};
        Mat4 toWorld = Mat4::translation(f.camPos);
        toWorld.m[0] = f.camRight.x; toWorld.m[1] = f.camRight.y; toWorld.m[2] = f.camRight.z;
        toWorld.m[4] = f.camUp.x; toWorld.m[5] = f.camUp.y; toWorld.m[6] = f.camUp.z;
        toWorld.m[8] = back.x; toWorld.m[9] = back.y; toWorld.m[10] = back.z;
        // Left-hip scabbard. First slide straight through its throat, then turn into guard.
        // Sheathing plays the same path backwards, never turning the blade inside the case.
        const Vec3 mouth{-.63f / f.proj.m[0], -.63f / f.proj.m[5], -.95f};
        const Vec3 sheathAxis = normalize(Vec3{-.65f, -.69f, -.31f});
        scabbardModel = toWorld * Mat4::translation(mouth) * Mat4::alignY(sheathAxis) * Mat4::scale({1, len, 1});
        const Vec3 extracted = mouth - sheathAxis * ((len + .05f) * smoothstep(0.f, .60f, f.playerDraw));
        const Vec3 guard{vm.side, vm.low, -vm.depth};
        Vec3 swordBase = lerp(extracted, guard, settle);
        // While turning, stay out in front of the camera even if the hilt has been pulled close.
        swordBase.z -= .40f * 4.f * settle * (1.f - settle);
        const Mat4 grip = bladeFrame(lerp(sheathAxis, normalize(vm.axis), settle), settle);
        swordPose = toWorld * Mat4::translation(swordBase) * grip;
        for (int i = 0; held && i < 2; ++i) {
            Vec3 socket = i == 0 ? kWrist : leftHand.point(kWrist);
            socket.y *= len;
            const Vec3 wrist = swordBase + grip.dir(socket);
            const float depth = std::max(.35f, -.68f * swordBase.z);
            const Vec3 elbow{(i == 0 ? 1.f : -1.f) * std::min(.85f, .90f * depth / f.proj.m[0]),
                             -1.28f * depth / f.proj.m[5], -depth};
            const Vec3 arm = elbow - wrist;
            sleeveModel[i] = toWorld * Mat4::translation(wrist) * Mat4::alignY(arm) * Mat4::scale({1, length(arm), 1});
        }
    } else {
        // Include the pommel behind the base and the swept guard on either side.
        const float r = std::max({.39f * len, .22f, blade.radius});
        if (!visible({std::min(base.x, blade.tip.x) - r, std::min(base.y, blade.tip.y) - r, std::min(base.z, blade.tip.z) - r},
                     {std::max(base.x, blade.tip.x) + r, std::max(base.y, blade.tip.y) + r, std::max(base.z, blade.tip.z) + r})) { haveEnemyFlat_ = false; return; }
        // Rate-limited flat carry (see renderer.h): transport last frame's flat X into
        // this blade's plane, then chase alignY's X by at most ~18deg/frame. The blade
        // axis itself is untouched, so the hitbox/read stays exact; only the roll lags.
        const Vec3 ax = normalize(span);
        Mat4 pose = Mat4::alignY(span);
        Vec3 x0 = pose.dir(Vec3{1, 0, 0});
        if (haveEnemyFlat_) {
            Vec3 ref = prevEnemyFlat_ - ax * dot(prevEnemyFlat_, ax);
            const float m = length(ref);
            if (m > 1e-4f) {
                ref = ref * (1.f / m);
                // Signed angle from the transported flat to alignY's flat, about the blade.
                const float phi = std::atan2(dot(ax, cross(ref, x0)), clampf(dot(ref, x0), -1.f, 1.f));
                // Chase it by at most ~18deg this frame; the rest stays in the reference
                // (prevEnemyFlat_ below stores the placed X), so the flat catches up over
                // the following frames instead of corkscrewing in four ticks.
                const float maxStep = 18.f * PI / 180.f;
                const float step = clampf(phi, -maxStep, maxStep);
                pose = Mat4::alignY(span) * Mat4::rotY(step - phi);
                x0 = pose.dir(Vec3{1, 0, 0});
            }
        }
        prevEnemyFlat_ = normalize(x0);
        haveEnemyFlat_ = true;
        swordPose = Mat4::translation(base) * pose;
    }
    // Radius is a collision tolerance, not the thickness of the steel.
    const Mat4 model = swordPose * Mat4::scale({1, len, 1});
    const auto& p = swordProg_;
    otherProgram(p.id);
    glUniformMatrix4fv(p.vp, 1, GL_FALSE, viewProj.m);
    setVec3(p.cam, f.camPos);
    setVec3(p.sunDir, sunDir_);
    setVec3(p.sun, curSun_);
    setVec3(p.ambient, Vec3{.18f, .20f, .25f} + curHemiSky_ * .37f + hemiGround_ * .2f);
    glUniform2f(p.fog, atmos_.hazeStart, atmos_.hazeEnd);
    setVec3(p.fogColor, fogCol_);
    glUniform2f(p.cue, player ? 1.f : 0.f, player ? 0.f : perilPulse(f));
    glUniform1f(p.exposure, atmos_.exposure);
    setVec3(p.grade, atmos_.grade);
    glUniform2f(p.invRes, 1.f / sceneW_, 1.f / sceneH_);
    auto drawPart = [&](const Batch& b, GLsizei count, const Mat4& xf) {
        float normal[9];
        xf.normalMatrix(normal);
        glUniformMatrix4fv(p.model, 1, GL_FALSE, xf.m);
        glUniformMatrix3fv(p.normal, 1, GL_FALSE, normal);
        glBindVertexArray(b.vao);
        issueElements(GL_TRIANGLES, count, b.indexType, nullptr);
        ++draws_;
        tris_ += count / 3;
    };
    if (player) drawPart(scabbard_, scabbard_.count, scabbardModel);
    drawPart(sword_, sword_.count, model);
    if (held) {
        drawPart(swordHand_, swordHand_.count, model);
        drawPart(swordSleeve_, swordSleeve_.count, sleeveModel[0]);
        const bool offHand = settle > .45f;
        if (offHand) {
            // Off-hand drop: through the cut the left hand leaves the pommel, sinks
            // and drifts out instead of staying welded to the grip through the whole
            // follow-through. drop peaks at the low finish (swipeInfo). The sleeve
            // follows the same sink so the arm trails the hand down.
            const FrameParams::SwipeInfo sw = player ? swipeInfo(f, blade) : FrameParams::SwipeInfo{};
            const float drop = clampf(sw.drop, 0.f, 1.f);
            const float sink = drop * .30f;
            const float slide = drop * .18f;
            const Mat4 handDrop = Mat4::translation({-slide, -sink, 0.f});
            glFrontFace(GL_CW);  // the mirrored hand reverses triangle winding
            drawPart(swordHand_, swordHand_.count, model * leftHand * handDrop);
            glFrontFace(GL_CCW);
            drawPart(swordSleeve_, swordSleeve_.count, sleeveModel[1] * handDrop);
        }
    }
}

// ---------------------------------------------------------------- slash echo
// The white arc behind a live swing: a ribbon swept by the blade's last spans, oldest fading.
// Two strips (0 and 0.5 width) give the arc a hot core and a soft wing, drawn additively.
static void pushEcho(std::vector<LineVertex>& out, const FrameParams::SlashEcho& echo, bool player,
                     const FrameParams& f) {
    constexpr int N = Combatant::kTrailSamples;
    Vec3 base[N], tip[N];
    int live[N], count = 0;
    for (int i = 0; i < N; ++i) {
        if (echo.age[i] <= 0.f || echo.span[i].radius <= 0.f) continue;
        Vec3 b = echo.span[i].base, t = echo.span[i].tip;
        if (player) {
            // the viewmodel blade runs base + toWorld*axis (|axis| is the span length), exactly
            // like drawSword's model matrix: alignY(axis) is the rotation, len the scale
            const ViewModelSpan vm = viewModelMap(f, echo.span[i]);
            const Vec3 back{f.view.m[2], f.view.m[6], f.view.m[10]};
            b = vm.base;
            t = b + f.camRight * vm.axis.x + f.camUp * vm.axis.y + back * vm.axis.z;
        }
        base[count] = b; tip[count] = t; live[count] = i;
        ++count;
    }
    if (count < 2) return;
    auto vert = [&](Vec3 p, float a) {
        const uint8_t v = (uint8_t)clampf(a * 255.f, 0.f, 255.f);
        out.push_back({p.x, p.y, p.z, 255, 255, 255, v});
    };
    // strips between consecutive spans; alpha eases with age (newest = age 10). Tapered
    // ribbon: width (via the mid points) and alpha both fall to a point at the tip and
    // at the base, widest and brightest just off the blade - the slash reads as a cut
    // through the air, not a swept band of constant width.
    for (int k = 1; k < count; ++k) {
        const float young = clampf((echo.age[live[k]] + echo.age[live[k - 1]]) * .5f / 6.f, 0.f, 1.f);
        const float body = young * .34f, core = young * .55f;
        const Vec3* b0 = &base[k - 1]; const Vec3* t0 = &tip[k - 1];
        const Vec3* b1 = &base[k];   const Vec3* t1 = &tip[k];
        // tapered mid points: 72% out along the span lifts the point off the blade
        // towards the tip, so the core quad narrows to nothing AT the tip and at the base
        const Vec3 m0 = lerp(*b0, *t0, .72f);
        const Vec3 m1 = lerp(*b1, *t1, .72f);
        // alpha taper along the span: tip/base fade to the wing level, mid-span is hot
        const float tipA = body * .55f, baseA = 0.f, midA = core;
        // outer wing quad (0-width at base, full at tip)
        vert(*b0, baseA); vert(*t0, tipA); vert(*b1, baseA);
        vert(*b1, baseA); vert(*t0, tipA); vert(*t1, tipA);
        // hot core, two quads: base->mid (bright under the blade) and mid->tip
        vert(*b0, baseA); vert(m0, midA); vert(*b1, baseA);
        vert(*b1, baseA); vert(m1, midA); vert(m0, midA);
        vert(m0, midA); vert(*t0, tipA); vert(m1, midA);
        vert(m1, midA); vert(*t1, tipA); vert(*t0, tipA);
    }
}

void Renderer::drawSlashEcho(const FrameParams& f, const Mat4& viewProj, const FrameParams::SlashEcho& echo, bool player) {
    if (f.debug & DBG_NO_SLASH) return;
    echoVerts_.clear();
    pushEcho(echoVerts_, echo, player, f);
    if (echoVerts_.empty()) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    otherProgram(lineProg_);
    glUniformMatrix4fv(lnVP_, 1, GL_FALSE, viewProj.m);
    glBindVertexArray(lineVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
    const size_t n = std::min(echoVerts_.size(), lineCap_);
    glBufferData(GL_ARRAY_BUFFER, lineCap_ * sizeof(LineVertex), nullptr, GL_STREAM_DRAW);  // orphan
    glBufferSubData(GL_ARRAY_BUFFER, 0, n * sizeof(LineVertex), echoVerts_.data());
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);  // the echo is pure light: never blocks the blade drawn after it
    issueArrays(GL_TRIANGLES, 0, (GLsizei)n);
    glDepthMask(GL_FALSE);
    glEnable(GL_CULL_FACE);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    draws_++;
}

void Renderer::drawCombatMarker(const FrameParams& f, const Mat4& viewProj) {
    const bool bar = f.enemyPosture >= 0.f;
    const bool warning = f.enemyPeril > 0.f;
    if (!bar && !warning) return;
    const Vec3 pos = f.enemyCombatHead + Vec3{0, .24f, 0};
    const float dist = length(pos - f.camPos);
    const float opacity = smoothstep(.55f, 1.f, dist) * (1.f - smoothstep(atmos_.hazeStart, atmos_.hazeEnd, dist));
    if (opacity <= 0.f) return;
    const Vec3 clip = viewProj.point(pos);
    const float* m = viewProj.m;
    const float w = m[3] * pos.x + m[7] * pos.y + m[11] * pos.z + m[15];
    if (w < .08f || clip.z < -w || clip.z > w) return;
    // Size in fractions of scene height, scaled slightly with distance. This keeps the thin bar
    // legible under dynamic resolution without growing across the screen at point-blank range.
    const float scale = clampf(.85f + .25f * f.proj.m[5] / w, .85f, 1.32f);
    const float aspectInv = static_cast<float>(sceneH_) / sceneW_;
    if (std::abs(clip.x) > w * (1.f + .10f * scale * aspectInv) || clip.y < -w * (1.f + .08f * scale) ||
        clip.y > w * (1.f + .01f * scale)) return;
    otherProgram(combatMark_.id);
    glUniform4f(combatMark_.anchor, clip.x, clip.y, clip.z, w);
    glUniform4f(combatMark_.sizes, .077f * scale * aspectInv, bar ? .0068f * scale : 0.f,
                .033f * scale * aspectInv, .033f * scale);
    glUniform3f(combatMark_.cue, clampf(f.enemyPosture, 0.f, 1.f), perilPulse(f), opacity);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(fxaaVao_);  // no vertex inputs
    issueArrays(GL_TRIANGLES, bar ? 0 : 6, bar && warning ? 12 : 6);
    ++draws_;
    tris_ += bar && warning ? 4 : 2;
}

void Renderer::render(const FrameParams& f) {
    if(budgetFrame_!=f.forestBudget)shadowDirty_=true;
    budgetFrame_=f.forestBudget;
    apiCalls_=apiTris_=shadowCalls_=uploadBytes_=0;
    frameTime_ = f.time;
    draws_ = 0;
    tris_ = 0;
    shadowTris_ = 0;
    for (int& c : catTris) c = 0;
    debug_ = f.debug;
    // probes are baked into the lit programs, and so is cel lighting (rebuilt if a biome ever blends below it)
    if (f.debug != litDebug_ || (f.atmos.toon > 0.999f) != litCel_) {
        litCel_ = f.atmos.toon > 0.999f;
        buildLit(f.debug);
    }
    dynamicResolution();
    const bool timing = hasTimer_ && gpuQIssued_ - gpuQRead_ < 4;
    if (timing) glBeginQuery(kTimeElapsed, gpuQ_[gpuQIssued_ % 4]);
    lighting(f.atmos);
    const Atmosphere& atm = atmos_;
    const Mat4 viewProj = f.proj * f.view;
    const float invRes[2] = {1.f / sceneW_, 1.f / sceneH_};
    {
        const float* m = viewProj.m;
        auto row = [&](int i, int k) { return m[k * 4 + i]; };
        for (int p = 0; p < 6; ++p) {
            int i = p / 2;
            float s = (p % 2) ? -1.f : 1.f;  // left/right, bottom/top, near/far
            float n = 0;
            for (int k = 0; k < 4; ++k) frustum_[p][k] = row(3, k) + s * row(i, k);
            n = std::sqrt(frustum_[p][0] * frustum_[p][0] + frustum_[p][1] * frustum_[p][1] + frustum_[p][2] * frustum_[p][2]);
            for (int k = 0; k < 4; ++k) frustum_[p][k] /= std::max(n, 1e-6f);
        }
        camPos_ = f.camPos;
    }
    // A detail swap is a time-based dithered handover, independent of how fast you walk.
    {
        constexpr float kSwapFade = 0.35f;
        for (auto& c : chunks_) if (c.swapStart >= 0.f) {
            const float p = clampf((f.time - c.swapStart) / kSwapFade, 0.f, 1.f);
            c.swapAlpha = -p;  // incoming: keep the complementary screen pixels
            if (p >= 1.f) { c.swapStart = -1.f; c.swapAlpha = 1.f; }
        }
        for (auto it = retiring_.begin(); it != retiring_.end();) {
            const float p = clampf((f.time - it->start) / kSwapFade, 0.f, 1.f);
            if (p >= 1.f) {
                freeChunk(it->gpu);
                it = retiring_.erase(it);
            } else {
                it->gpu.swapAlpha = 1.f - p;  // outgoing
                ++it;
            }
        }
    }
    {
        // weather: overcast dims the sun and turns the sky light flat and grey; lightning lifts it
        const float oc = clampf(f.overcast, 0.f, 1.f);
        curSun_ = sunCol_ * (1.f - 0.75f * oc);
        float l = hemiSky_.x * 0.2126f + hemiSky_.y * 0.7152f + hemiSky_.z * 0.0722f;
        curHemiSky_ = lerp(hemiSky_, Vec3{l * 0.95f, l * 1.0f, l * 1.1f} * 1.05f, oc * 0.85f) +
                      Vec3{0.75f, 0.8f, 1.0f} * (f.flash * 2.5f);
        if (f.auroraStrength > 0.f) {
            // aurora green spill on snow and hills
            const float as = clampf(f.auroraStrength, 0.f, 1.f);
            curHemiSky_ += Vec3{0.07f, 0.34f, 0.20f} * as;
            fogCol_ += Vec3{0.015f, 0.06f, 0.035f} * as;
        }
        storm_ = Vec3{0.86f, 0.9f, 1.0f} * (skyLum_ * 0.9f);
    }
    // Select only resident tiers. One decision for both halves of a tree and all passes;
    // movement doesn't rebuild chunks, upload geometry, or add a draw call per tree.
    unsigned counts[3] = {};
    for (auto& c : chunks_) {
        const auto& w = *c.w;
        counts[World::TREE_FAR] += w.staticFarTrees;
        if (w.lod) continue;
        w.selectTreeLods(camPos_.x, camPos_.z, c.treeLods, c.treeBlend, budgetFrame_);
        // selectTreeLods never names a tier below the resident one; zero the band on budget
        // frames, where matched whole-tree silhouettes already hide the step.
        if (budgetFrame_) c.treeBlend.fill(0.f);
        for (int i = 0; i < World::kTreeGroups; ++i)
            if (w.treeCount[i]) counts[c.treeLods[i]] += w.treeCount[i];
    }
    for (int i = 0; i < 3; ++i) forestModels[i].store(counts[i], std::memory_order_relaxed);
    auto hasTreeBlend = [](const ChunkGpu& c) {
        for (float w : c.treeBlend) if (w != 0.f) return true;
        return false;
    };
    auto swappedMode = [](const ChunkGpu& c, int m) { return c.swapAlpha != 1.f ? ditherModeFor(m) : m; };
    // the moving shadow map: redraw when we've walked off its centre or the sun has turned
    if (quality_.shadowTaps > 0 && (shadowDirty_ || std::hypot(f.camPos.x - shadowCentre_.x, f.camPos.z - shadowCentre_.z) > shadowReach() * 0.3f ||
        length(sunDir_ - shadowSun_) > 0.015f))
        {const int start=apiCalls_;renderShadows(f.camPos);shadowCalls_=apiCalls_-start;++shadowRenders_;}

    // chunks near to far (early-Z rejects what's hidden behind nearer things), only the visible ones
    order_.clear();
    auto place = [&](ChunkGpu& c) {
        const World& w = *c.w;
        float dx = std::max({w.x0() - camPos_.x, 0.f, camPos_.x - (w.x0() + kChunk)});
        float dz = std::max({w.z0() - camPos_.z, 0.f, camPos_.z - (w.z0() + kChunk)});
        c.dist = std::hypot(dx, dz);
        if (c.dist <= atm.hazeEnd + 10.f && visible(w.lo, w.hi)) order_.push_back(&c);
    };
    for (auto& c : chunks_) place(c);
    for (auto& r : retiring_) place(r.gpu);
    std::sort(order_.begin(), order_.end(), [](const ChunkGpu* a, const ChunkGpu* b) { return a->dist < b->dist; });

    glBindFramebuffer(GL_FRAMEBUFFER, sceneTarget());
    glViewport(0, 0, sceneW_, sceneH_);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.04f, 0.04f, 0.05f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);  // full clear = no tile reload
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);

    // ---- lit geometry ----
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, shadowTex_);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, nrmArray_);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, snowTex_);
    if (f.snowMask && f.snowMaskRes == kSnowMaskRes && f.snowStrength > 0.f && f.snowMaskVersion != snowVersion_) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kSnowMaskRes, kSnowMaskRes, GL_RGBA, GL_UNSIGNED_BYTE, f.snowMask);
        snowVersion_ = f.snowMaskVersion;
    }
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D_ARRAY, procAlb_);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D_ARRAY, procNrm_);
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D, shadowRawPing_);  // blurred moments live here after each capture
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, aoTex_ && aoValid_ ? aoTex_ : aoWhiteTex_);  // white = no occlusion
    glActiveTexture(GL_TEXTURE0);
    frame_ = &f;
    ++frameNo_;
    litCur_ = -1;
    setOutline(0.f);
    setToon(atm.toon);
    setSkin(0);
    setFade(0.f, 0.f);
    setFxAlpha(1.f);
    setLodAlpha(1.f);

    // ---- test lab (DBG_SOFT_ONLY): the dynamic batch alone, on a flat background ----
    // Debug view for the soft-chest anatomy film (tools/headless ASH_SOFT_LAB): skip the world, the
    // static people, sky, foliage, particles and post effects, and draw only tails_ - the streamed
    // batch that carries the chest region - so the spring's motion is the only thing in frame. The
    // flat neutral clear also makes the region's silhouette unambiguous in an automated crop check.
    if (f.debug & DBG_SOFT_ONLY) {
        // Draw straight to the target: the post pass would tint the flat background (and a blit into
        // a multisampled target is illegal), and there is no world for FXAA to clean up anyway.
        glBindFramebuffer(GL_FRAMEBUFFER, target_);
        glViewport(0, 0, width_, height_);
        glClearColor(0.11f, 0.11f, 0.12f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDisable(GL_BLEND);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        setToon(1.f);
        setSkin(1);
        streamTails(f);
        if (tails_.count) {
            const Mat4 id = Mat4::identity();
            // the batch is already in world space: every matrix identity, like drawCharacters' tail block
            auto identity = [&] {
                float nm[9];
                id.normalMatrix(nm);
                glUniformMatrix4fv(lit_.model2, 1, GL_FALSE, id.m);
                glUniformMatrix3fv(lit_.nrmMat2, 1, GL_FALSE, nm);
                glUniformMatrix4fv(lit_.breath, 1, GL_FALSE, id.m);
                if (lit_.rigOn >= 0) glUniform1i(lit_.rigOn, 0);
            };
            useLit(kCharMode);
            glUniform1i(lit_.shadowTaps, 0);  // no shadow pass in the lab: sample nothing
            identity();
            drawLit(tails_, id, kCharMode);
            glCullFace(GL_FRONT);
            setOutline(inkWidth(1.3f, f));
            useLit(kCharInkMode);
            glUniform1i(lit_.shadowTaps, 0);
            identity();
            drawLit(tails_, id, kCharInkMode);
            glCullFace(GL_BACK);
            setOutline(0.f);
        }
        setSkin(0);
        {
            const GLenum discard[1] = {GL_DEPTH_STENCIL_ATTACHMENT};
            glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, discard);
        }
        if (timing) {
            glEndQuery(kTimeElapsed);
            gpuQIssued_++;
        }
        return;
    }

    // ---- planar reflection: mirrored scene into reflTex_ (half res, every other frame) ----
    // Renders opaque + terrain + sky from the mirrored camera so the water shader can
    // sample real geometry reflections. Skipped when the flag is off, no target, no
    // visible water this frame, or on alternate frames (the previous frame's texture
    // is reused — reflections at 30 Hz are imperceptible under ripple distortion).
    bool anyWater = false;
    for (auto* c : order_) anyWater |= c->water.count > 0;
    reflWanted_ = anyWater;
    if (quality_.planarReflection && reflFbo_ && anyWater && !(f.debug & DBG_NO_WATER) &&
        !(f.debug & DBG_SOFT_ONLY) && (frameNo_ & 1u) == 0) {
        const int rw = std::max(1, sceneMaxW_ / 2), rh = std::max(1, sceneMaxH_ / 2);
        // Mirrored camera about sea level (y = kSeaLevel = 0): reflect position and view dir.
        Vec3 mc = f.camPos;
        mc.y = 2.f * kSeaLevel - mc.y;
        Vec3 mtarget = f.camPos + Vec3{-f.view.m[8], -f.view.m[9], -f.view.m[10]} * 10.f;
        mtarget.y = 2.f * kSeaLevel - mtarget.y;
        Mat4 mview = lookAt(mc, mtarget, Vec3{0, 1, 0});
        // Save main-pass state, swap in the mirror, draw, restore. frameUniforms
        // honours viewOverrideOn_, so every lit draw below uses the mirrored VP.
        float savedFrustum[6][4];
        std::memcpy(savedFrustum, frustum_, sizeof(frustum_));
        auto setFrustum = [&](const Mat4& vp) {
            const float* m = vp.m;
            auto row = [&](int i, int k) { return m[k * 4 + i]; };
            for (int p = 0; p < 6; ++p) {
                int i = p / 2;
                float s = (p % 2) ? -1.f : 1.f;
                float n = 0;
                for (int k = 0; k < 4; ++k) frustum_[p][k] = row(3, k) + s * row(i, k);
                n = std::sqrt(frustum_[p][0] * frustum_[p][0] + frustum_[p][1] * frustum_[p][1] +
                              frustum_[p][2] * frustum_[p][2]);
                for (int k = 0; k < 4; ++k) frustum_[p][k] /= std::max(n, 1e-6f);
            }
        };
        setFrustum(f.proj * mview);
        glBindFramebuffer(GL_FRAMEBUFFER, reflFbo_);
        glViewport(0, 0, rw, rh);
        glClearColor(fogCol_.x, fogCol_.y, fogCol_.z, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        viewOverride_ = mview;
        viewOverrideOn_ = true;
        litCur_ = -1;  // force frameUniforms (mirrored VP) on the next useLit
        // useLit stamps programs per frame; the mirrored pass must re-run
        // frameUniforms for modes the main pass already stamped (none yet — the
        // reflection runs before the first lit draw — but clear regardless so a
        // future reorder cannot leak the wrong VP either way).
        for (unsigned& s : litStamp_) s = 0;
        {
            // Sky first (far plane, depth-less): gives the painted-sky reflection the
            // water would otherwise lose to the flat fog clear. Mirrored view rotation
            // only, like the main pass's sky dome.
            {
                const Sky fallback;
                const Sky& skyA = atm.skyA >= 0 && atm.skyA < (int)skies_.size() ? skies_[atm.skyA] : fallback;
                const Sky& skyB = atm.skyB >= 0 && atm.skyB < (int)skies_.size() ? skies_[atm.skyB] : skyA;
                const float reflDrift = f.time * 0.0012f;
                const float reflAz = (kSunAzimuth - atm.sunAzimuth) * (1.f / (2.f * PI));
                Mat4 mrot = mview;
                mrot.m[12] = mrot.m[13] = mrot.m[14] = 0;
                Mat4 mvpr = f.proj * mrot;
                glDepthFunc(GL_LEQUAL);
                glDepthMask(GL_FALSE);
                otherProgram(skyProg_);
                glActiveTexture(GL_TEXTURE3);
                glBindTexture(GL_TEXTURE_2D, skyB.tex);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, skyA.tex);
                glUniform1i(skyTex1_, 0);
                glUniform1i(skyTex2_, 3);
                glUniformMatrix4fv(skyVPR_, 1, GL_FALSE, mvpr.m);
                glUniform1f(skyRot_, skyA.rotation + reflDrift + reflAz);
                glUniform1f(skyLift_, atm.skyLiftA);
                glUniform1f(skyScale_, atm.skyScaleA);
                glUniform1f(skySat_, atm.skySat);
                glUniform3f(skyPrm2_, skyB.rotation + reflDrift + reflAz, atm.skyLiftB, atm.skyScaleB);
                glUniform1f(skyMix_, skyA.tex == skyB.tex && atm.skyLiftA == atm.skyLiftB && atm.skyScaleA == atm.skyScaleB
                                        ? 0.f : clampf(atm.skyMix, 0.f, 1.f));
                setVec3(skySun_, skySunDir_);
                setVec3(skyDisc_, sunDisc_ * (1.f - clampf(f.overcast, 0.f, 1.f)));
                setVec3(skyFog_, fogCol_);
                setVec3(skyFogSun_, fogSunCol_);
                glUniform1f(skyExposure_, atm.exposure);
                setVec3(skyGrade_, atm.grade);
                glUniform2fv(skyInvRes_, 1, invRes);
                glUniform4f(skyOvercast_, storm_.x, storm_.y, storm_.z, clampf(f.overcast, 0.f, 1.f));
                glUniform1f(skyFlash_, f.flash);
                glBindVertexArray(skyDome_.vao);
                if (!(f.debug & DBG_NO_SKY)) issueElements(GL_TRIANGLES, skyDome_.count, skyDome_.indexType, nullptr), draws_++;
                glDepthFunc(GL_LESS);
                glDepthMask(GL_TRUE);
                // Restore unit 3 (snow mask for the lit passes) and unit 0's array binding
                // (the sky binds 2D textures; array bindings are a separate target).
                glActiveTexture(GL_TEXTURE3);
                glBindTexture(GL_TEXTURE_2D, snowTex_);
                glActiveTexture(GL_TEXTURE0);
                litCur_ = -1;
            }
            for (auto* c : order_)
                drawCells(c->opaque, c->w->opaqueCells, swappedMode(*c, 0), 0.f, false,
                          &c->treeLods, &c->treeBlend, 0, c->swapAlpha);
            if (!(f.debug & DBG_NO_TERRAIN))
                for (auto* c : order_) {
                    const World& w = *c->w;
                    const int mode = swappedMode(*c, c->terrainMatte ? kTerrainMatteMode : 5);
                    useLit(mode);
                    glUniform4f(lit_.terrainL, (float)w.terrainLayers[0], (float)w.terrainLayers[1], (float)w.terrainLayers[2],
                                (float)w.terrainLayers[3]);
                    glUniform4f(lit_.terrainT, w.terrainTile[0], w.terrainTile[1], w.terrainTile[2], w.terrainTile[3]);
                    glUniform4f(lit_.terrain, w.glowSlot >= 0 ? (float)w.glowSlot : -1.f, (float)w.glowLayer, w.glowStrength,
                                snowLayer_ >= 0 ? (float)snowLayer_ : -1.f);
                    setVec3(lit_.glowCol, w.glowColor);
                    drawCells(c->terrain, w.terrainCells, mode, 0.f, false,
                              nullptr, nullptr, 0, c->swapAlpha);
                }
        }
        viewOverrideOn_ = false;
        reflValid_ = true;
        // Invalidate per-frame stamps so the main pass re-runs frameUniforms with the
        // REAL view (the reflection pass stamped modes with the mirrored VP).
        for (unsigned& s : litStamp_) s = 0;
        std::memcpy(frustum_, savedFrustum, sizeof(frustum_));
        litCur_ = -1;  // force frameUniforms (with the real VP) on the next useLit
        glBindFramebuffer(GL_FRAMEBUFFER, sceneTarget());
        glViewport(0, 0, sceneW_, sceneH_);
    }

    // big occluders first (houses, rocks, trunks), then the ground, then everything that discards
    const float lod = quality_.clutterScale;
    for (auto* c : order_)
        drawCells(c->opaque, c->w->opaqueCells, swappedMode(*c, 0), 0.f, c->dist <= kShadowCull,
                  &c->treeLods, &c->treeBlend, 0, c->swapAlpha);
    // Only the 3 m band around each hysteresis edge pays for two copies and one discard test.
    for (auto* c : order_) if (hasTreeBlend(*c)) {
        drawCells(c->opaque, c->w->opaqueCells, kLodMode, 0.f, c->dist <= kShadowCull,
                  &c->treeLods, &c->treeBlend, 1, c->swapAlpha);
        drawCells(c->opaque, c->w->opaqueCells, kLodMode, 0.f, c->dist <= kShadowCull,
                  &c->treeLods, &c->treeBlend, 2, c->swapAlpha);
    }
    setFade(lod, 1.f);  // clutter LOD: per-instance cull distances (see kLitVS)
    for (auto* c : order_)
        if (c->dist < kClutterFar * lod)
            drawCells(c->clutter, c->w->clutterCells, swappedMode(*c, 0), kClutterFar * lod, c->dist <= kShadowCull,
                      nullptr, nullptr, 0, c->swapAlpha);
    for (auto* c : order_) if (c->dist < kClutterFar * lod)
        for (int pass = 1; pass <= 2; ++pass)
            drawCells(c->clutter, c->w->clutterCells, kLodMode, kClutterFar * lod, c->dist <= kShadowCull,
                      nullptr, nullptr, pass, c->swapAlpha);
    setFade(0.f, 0.f);
    if (!(f.debug & DBG_NO_CHARACTERS)) {
        drawCharacters(f, false);
        drawSword(f, viewProj, f.enemyBlade, false);
    }
    setToon(atm.toon);
    if (!(f.debug & DBG_NO_TERRAIN))
        for (auto* c : order_) {
            const World& w = *c->w;
            const int mode = swappedMode(*c, c->terrainMatte ? kTerrainMatteMode : 5);
            useLit(mode);
            glUniform4f(lit_.terrainL, (float)w.terrainLayers[0], (float)w.terrainLayers[1], (float)w.terrainLayers[2],
                        (float)w.terrainLayers[3]);
            glUniform4f(lit_.terrainT, w.terrainTile[0], w.terrainTile[1], w.terrainTile[2], w.terrainTile[3]);
            glUniform4f(lit_.terrain, w.glowSlot >= 0 ? (float)w.glowSlot : -1.f, (float)w.glowLayer, w.glowStrength,
                        snowLayer_ >= 0 ? (float)snowLayer_ : -1.f);
            setVec3(lit_.glowCol, w.glowColor);
            drawCells(c->terrain, w.terrainCells, mode, 0.f, c->dist <= kShadowCull,
                      nullptr, nullptr, 0, c->swapAlpha);
        }
    if (!(f.debug & DBG_NO_FLAMES))
        for (const auto& fx : f.fires) drawLit(ember_, fx.ember, 0);

    // ink outlines (inverted hull): only the back faces of a slightly grown copy show
    glCullFace(GL_FRONT);
    const bool ink = !(f.debug & DBG_NO_OUTLINES);
    if (ink && !(f.debug & DBG_NO_CHARACTERS)) drawCharacters(f, true);
    if (ink && quality_.outlines) {
        setOutline(0.0008f);
        for (auto* c : order_)
            if (c->dist < 60.f)
                drawCells(c->opaque, c->w->opaqueCells, swappedMode(*c, 6), 70.f, true,
                          &c->treeLods, &c->treeBlend, 0, c->swapAlpha);
        for (auto* c : order_) if (c->dist < 60.f && hasTreeBlend(*c)) {
            drawCells(c->opaque, c->w->opaqueCells, kLodInkMode, 70.f, true,
                      &c->treeLods, &c->treeBlend, 1, c->swapAlpha);
            drawCells(c->opaque, c->w->opaqueCells, kLodInkMode, 70.f, true,
                      &c->treeLods, &c->treeBlend, 2, c->swapAlpha);
        }
        setOutline(0.f);
    }
    glCullFace(GL_BACK);
    setToon(atm.toon);

    glDisable(GL_CULL_FACE);  // cards are two-sided
    // solid thin-blade grass: opaque and two-sided, no alpha test or A2C, so a tile GPU rejects hidden
    // blades before shading. This is the near-field grass; cards and ground take over further out.
    if (!(f.debug & (DBG_NO_FOLIAGE | DBG_NO_BLADES))) {
        setFade(lod, 1.f);
        setPush(1.f);  // blades part around the player
        glUniform1i(lit_.normalMap, 0);  // blades use the flat layer: it has no usable normal map
        if (nearGrass_.count) drawCells(nearGrass_, nearCells_, kBladeMode, 0.f, false);
        const float grassFar = quality_.grassFar * lod;
        for (auto* c : order_)
            if (c->dist < grassFar)
                drawCells(c->blades, c->w->bladeCells, swappedMode(*c, kBladeMode), grassFar, c->dist <= kShadowCull,
                          nullptr, nullptr, 0, c->swapAlpha);
        for (auto* c : order_) if (c->dist < grassFar)
            for (int pass = 1; pass <= 2; ++pass)
                drawCells(c->blades, c->w->bladeCells, kLodBladeMode, grassFar, c->dist <= kShadowCull,
                          nullptr, nullptr, pass, c->swapAlpha);
        glUniform1i(lit_.normalMap, quality_.normalMaps ? 1 : 0);
        setPush(0.f);
        setFade(0.f, 0.f);
    }
    auto cutouts = [&](int mode) {
        for (auto* c : order_)
            drawCells(c->foliage, c->w->foliageCells, swappedMode(*c, mode), 0.f, c->dist <= kShadowCull,
                      &c->treeLods, &c->treeBlend, 0, c->swapAlpha);
        setFade(lod, 1.f);
        for (auto* c : order_) {
            if (c->dist < kClutterFar * lod)
                drawCells(c->clutterCut, c->w->clutterCutCells, swappedMode(*c, mode), kClutterFar * lod,
                          c->dist <= kShadowCull, nullptr, nullptr, 0, c->swapAlpha);
            if (c->dist < quality_.grassFar * lod)
                drawCells(c->grass, c->w->grassCells, swappedMode(*c, mode), quality_.grassFar * lod,
                          c->dist <= kShadowCull, nullptr, nullptr, 0, c->swapAlpha);
        }
        // Same dithered handover for tree, kit and cover cells that the normal pass skipped.
        const int dm = ditherModeFor(mode);
        for (auto* c : order_) {
            for (int pass = 1; pass <= 2; ++pass) {
                drawCells(c->foliage, c->w->foliageCells, dm, 0.f, c->dist <= kShadowCull,
                          &c->treeLods, &c->treeBlend, pass, c->swapAlpha);
                if (c->dist < kClutterFar * lod)
                    drawCells(c->clutterCut, c->w->clutterCutCells, dm, kClutterFar * lod, c->dist <= kShadowCull,
                              nullptr, nullptr, pass, c->swapAlpha);
                if (c->dist < quality_.grassFar * lod)
                    drawCells(c->grass, c->w->grassCells, dm, quality_.grassFar * lod, c->dist <= kShadowCull,
                              nullptr, nullptr, pass, c->swapAlpha);
            }
        }
        setFade(0.f, 0.f);
    };
    const bool skipCards = (f.debug & (DBG_NO_FOLIAGE | DBG_NO_CARDS)) != 0;
    const bool fastCards = !skipCards && !quality_.normalMaps;
    if (fastCards) glBindSampler(0, cutoutSampler_);
    if (skipCards) {
    } else if (samples_ > 1 && !sceneFbo_) {
        // Alpha-to-coverage only works on a multisampled target. samples_ is the window's, but the
        // scene goes to the single-sample FXAA target, where A2C does nothing and the cards would
        // draw as solid quads. So an MSAA window (an MSAA probe, or a sample count saved by an
        // older build) takes the prepass path like everyone else.
        glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        cutouts(1);
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    } else if (budgetFrame_ || (fastCards && isAdreno_) || (f.debug & DBG_NO_PREPASS)) {
        // Skip the duplicate geometry/alpha pass in the woodland budget and on the 610
        // with cheap card shading. Keep the prepass on the normal Mali path: only the
        // depth shader discards there, preserving early depth and Forward Pixel Kill.
        cutouts(2);
    } else {
        // depth first with a one-fetch shader, then shade only the surviving front layer once
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        cutouts(7);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthFunc(GL_EQUAL);
        glDepthMask(GL_FALSE);
        cutouts(8);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
    }

    if (fastCards) glBindSampler(0, 0);

    // ---- sky: drawn after opaque at the far plane so only uncovered pixels pay for it ----
    const Sky fallback;
    const Sky& skyA = atm.skyA >= 0 && atm.skyA < (int)skies_.size() ? skies_[atm.skyA] : fallback;
    const Sky& skyB = atm.skyB >= 0 && atm.skyB < (int)skies_.size() ? skies_[atm.skyB] : skyA;
    const float cloudDrift = f.time * 0.0012f;
    // rotate the painted sky so its baked sun tracks the live day/night azimuth, not just noon's
    const float sunAzDelta = (kSunAzimuth - atm.sunAzimuth) * (1.f / (2.f * PI));
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    otherProgram(skyProg_);
    Mat4 viewRot = f.view;
    viewRot.m[12] = viewRot.m[13] = viewRot.m[14] = 0;
    Mat4 vpr = f.proj * viewRot;
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, skyB.tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, skyA.tex);
    glUniform1i(skyTex1_, 0);
    glUniform1i(skyTex2_, 3);
    glUniformMatrix4fv(skyVPR_, 1, GL_FALSE, vpr.m);
    glUniform1f(skyRot_, skyA.rotation + cloudDrift + sunAzDelta);  // clouds drift slowly
    glUniform1f(skyLift_, atm.skyLiftA);
    glUniform1f(skyScale_, atm.skyScaleA);
    glUniform1f(skySat_, atm.skySat);
    glUniform3f(skyPrm2_, skyB.rotation + cloudDrift + sunAzDelta, atm.skyLiftB, atm.skyScaleB);
    // A settled sky is often bound to both samplers. Skip the duplicate
    // equirectangular fetch when its projection and exposure are identical.
    glUniform1f(skyMix_, skyA.tex == skyB.tex && atm.skyLiftA == atm.skyLiftB && atm.skyScaleA == atm.skyScaleB
                            ? 0.f : clampf(atm.skyMix, 0.f, 1.f));
    setVec3(skySun_, skySunDir_);
    setVec3(skyDisc_, sunDisc_ * (1.f - clampf(f.overcast, 0.f, 1.f)));
    setVec3(skyFog_, fogCol_);
    setVec3(skyFogSun_, fogSunCol_);
    glUniform1f(skyExposure_, atm.exposure);
    setVec3(skyGrade_, atm.grade);
    glUniform2fv(skyInvRes_, 1, invRes);
    glUniform4f(skyOvercast_, storm_.x, storm_.y, storm_.z, clampf(f.overcast, 0.f, 1.f));
    glUniform1f(skyFlash_, f.flash);
    glBindVertexArray(skyDome_.vao);
    if (!(f.debug & DBG_NO_SKY)) issueElements(GL_TRIANGLES, skyDome_.count, skyDome_.indexType, nullptr), draws_++;
    if (f.aurora && !f.aurora->empty() && f.auroraStrength > 0.001f && !(f.debug & DBG_NO_SKY)) {
        otherProgram(auroraProg_);
        glUniformMatrix4fv(auroraVPR_, 1, GL_FALSE, vpr.m);
        glUniform1f(auroraTime_, f.time);
        glUniform1f(auroraStrength_, f.auroraStrength);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glBindVertexArray(auroraVao_);
        glBindBuffer(GL_ARRAY_BUFFER, auroraVbo_);
        const size_t n = f.aurora->size();
        if (n > auroraCap_) {
            auroraCap_ = n;
            glBufferData(GL_ARRAY_BUFFER, auroraCap_ * sizeof(AuroraVertex), nullptr, GL_STREAM_DRAW);
        }
        glBufferSubData(GL_ARRAY_BUFFER, 0, n * sizeof(AuroraVertex), f.aurora->data());
        issueArrays(GL_TRIANGLES, 0, (GLsizei)n);
        draws_++;
        glDepthFunc(GL_LESS);
        glDisable(GL_BLEND);
    }
    glDepthFunc(GL_LESS);

    // ---- transparent: water, street decals, flames, particles, rain, glows ----
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (!(f.debug & DBG_NO_WATER)) {
        bool any = false;
        for (auto* c : order_) any |= c->water.count > 0;
        if (any) {
            otherProgram(waterProg_);
            glUniformMatrix4fv(wt_.viewProj, 1, GL_FALSE, viewProj.m);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D_ARRAY, nrmArray_);
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, skyA.tex);
            glUniform1i(wt_.tex, 0);
            glUniform1i(wt_.nrm, 2);
            glUniform1i(wt_.sky, 3);
            glUniform1f(wt_.ripple, (float)rippleLayer_);
            glUniform1f(wt_.time, f.time);
            setVec3(wt_.cam, f.camPos);
            setVec3(wt_.sunDir, sunDir_);
            setVec3(wt_.sunCol, curSun_);
            setVec3(wt_.hemiSky, curHemiSky_);
            setVec3(wt_.shallow, atm.waterShallow);
            setVec3(wt_.deep, atm.waterDeep);
            glUniform1f(wt_.skyRot, skyA.rotation + cloudDrift + sunAzDelta);
            glUniform1f(wt_.skyLift, atm.skyLiftA);
            glUniform1f(wt_.skyScale, atm.skyScaleA);
            glUniform4f(wt_.overcast, storm_.x, storm_.y, storm_.z, clampf(f.overcast, 0.f, 1.f));
            glUniform4f(wt_.weather, f.wet, f.rainAmount, f.flash, 0.f);
            glUniform1f(wt_.exposure, atm.exposure);
            setVec3(wt_.grade, atm.grade);
            glUniform2fv(wt_.invRes, 1, invRes);
            glUniform4f(wt_.haze, atm.hazeStart, atm.hazeEnd, 0.f, 0.f);
            setVec3(wt_.fogCol, fogCol_);
            // Planar reflection + flow map: reflection texture on unit 4, flow on/off, and
            // the mirror TEXTURE matrix (bias baked in; strength gates the sample).
            glActiveTexture(GL_TEXTURE4);
            if (reflTex_) glBindTexture(GL_TEXTURE_2D, reflTex_);
            glUniform1i(wt_.reflTex, 4);
            glUniform1f(wt_.flowMap, quality_.flowMap ? 1.f : 0.f);
            {
                const bool reflOn = quality_.planarReflection && reflTex_ && reflValid_ && reflWanted_;
                glUniform1f(wt_.reflStrength, reflOn ? 1.f : 0.f);
                Mat4 refl;
                if (reflOn) {
                    Mat4 mirror = Mat4::identity();
                    mirror.m[5] = -1.f;
                    mirror.m[13] = 2.f * kSeaLevel;
                    // world -> mirrored [0,1] uvw: bias * proj * view(mirrored cam) * mirror.
                    // The pass rendered the SAME mirrored view (viewOverride_), so the
                    // sampled uv matches the rendered pixels by construction.
                    Vec3 mc = f.camPos;
                    mc.y = 2.f * kSeaLevel - mc.y;
                    Vec3 target = f.camPos + Vec3{-f.view.m[8], -f.view.m[9], -f.view.m[10]} * 10.f;
                    target.y = 2.f * kSeaLevel - target.y;
                    Mat4 mview = lookAt(mc, target, Vec3{0, 1, 0});
                    Mat4 bias = Mat4::translation({0.5f, 0.5f, 0.5f}) * Mat4::scale({0.5f, 0.5f, 0.5f});
                    refl = bias * f.proj * mview * mirror;
                } else {
                    refl = Mat4{};
                }
                glUniformMatrix4fv(wt_.reflMat, 1, GL_FALSE, refl.m);
            }
            glActiveTexture(GL_TEXTURE0);
            // far to near, so overlapping shores blend in order
            for (auto it = order_.rbegin(); it != order_.rend(); ++it) {
                const Batch& b = (*it)->water;
                if (!b.count) continue;
                glBindVertexArray(b.vao);
                issueElements(GL_TRIANGLES, b.count, b.indexType, nullptr);
                draws_++;
            }
            glActiveTexture(GL_TEXTURE0);
        }
    }
    litCur_ = -1;  // rebound by the next lit draw
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
    if (!(f.debug & DBG_NO_DECALS)) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(0.f, -4.f);  // constant bias only: slope bias pushes decals through props
        for (auto* c : order_)
            if (c->decals.count && c->dist < 90.f) drawLit(c->decals, Mat4::identity(), 3);
        glDisable(GL_POLYGON_OFFSET_FILL);
    }

    glBlendFunc(GL_ONE, GL_ONE);
    setFxAlpha(0.82f);
    // the enemy's slash echo rides just under the additive flames
    drawSlashEcho(f, viewProj, f.enemyEcho, false);
    if (!(f.debug & DBG_NO_FLAMES))
        for (const auto& fx : f.fires)
            for (int i = 0; i < 3; ++i) drawLit(flames_[i], fx.flames[i], 4);

    if (f.particles && !f.particles->empty() && !(f.debug & DBG_NO_PARTICLES)) {
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        otherProgram(particleProg_);
        glUniformMatrix4fv(ptVP_, 1, GL_FALSE, viewProj.m);
        glUniform1f(ptScale_, f.proj.m[5] * sceneH_ * 0.5f);
        glUniform1f(ptFog_, 0.f);
        glUniform1i(ptTex_, 0);
        glUniform1f(ptSoft_, (float)softLayer_);
        glUniform1f(ptMaxSize_, (f.debug & DBG_SMALL_POINTS) ? 32.f : 90.f);
        glBindVertexArray(particleVao_);
        glBindBuffer(GL_ARRAY_BUFFER, particleVbo_);
        size_t n = std::min(f.particles->size(), particleCap_);
        glBufferData(GL_ARRAY_BUFFER, particleCap_ * sizeof(PointVertex), nullptr, GL_STREAM_DRAW);  // orphan
        glBufferSubData(GL_ARRAY_BUFFER, 0, n * sizeof(PointVertex), f.particles->data());
        issueArrays(GL_POINTS, 0, (GLsizei)n);
    }

    if (f.rain && !f.rain->empty() && !(f.debug & DBG_NO_PARTICLES)) {
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        otherProgram(lineProg_);
        glUniformMatrix4fv(lnVP_, 1, GL_FALSE, viewProj.m);
        glBindVertexArray(lineVao_);
        glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
        size_t n = std::min(f.rain->size(), lineCap_) & ~size_t(1);
        glBufferData(GL_ARRAY_BUFFER, lineCap_ * sizeof(LineVertex), nullptr, GL_STREAM_DRAW);  // orphan
        glBufferSubData(GL_ARRAY_BUFFER, 0, n * sizeof(LineVertex), f.rain->data());
        issueArrays(GL_LINES, 0, (GLsizei)n);
        draws_++;
    }

    if (f.creatures && !f.creatures->empty() && !(f.debug & DBG_NO_PARTICLES)) {
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_CULL_FACE);  // wings are seen from both sides
        otherProgram(lineProg_);
        glUniformMatrix4fv(lnVP_, 1, GL_FALSE, viewProj.m);
        glBindVertexArray(lineVao_);
        glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
        size_t n = std::min(f.creatures->size(), lineCap_) / 3 * 3;
        glBufferData(GL_ARRAY_BUFFER, lineCap_ * sizeof(LineVertex), nullptr, GL_STREAM_DRAW);  // orphan
        glBufferSubData(GL_ARRAY_BUFFER, 0, n * sizeof(LineVertex), f.creatures->data());
        issueArrays(GL_TRIANGLES, 0, (GLsizei)n);
        draws_++;
    }

    if (!(f.debug & DBG_NO_GLOWS)) {
        glBlendFunc(GL_ONE, GL_ONE);
        otherProgram(glowProg_);
        glUniformMatrix4fv(glVP_, 1, GL_FALSE, viewProj.m);
        setVec3(glCam_, f.camPos);
        setVec3(glRight_, f.camRight);
        setVec3(glUp_, f.camUp);
        glUniform3f(glFlick_, 1.f, f.fireGlow, f.lanternGlow);
        for (auto* c : order_) {
            if (c->dist > 110.f) continue;
            if (c->pools.count) {
                glBindVertexArray(c->pools.vao);
                issueElements(GL_TRIANGLES, c->pools.count, c->pools.indexType, nullptr);
            }
            if (c->halos.count) {
                glBindVertexArray(c->halos.vao);
                issueElements(GL_TRIANGLES, c->halos.count, c->halos.indexType, nullptr);
            }
        }
    }

    if (!(f.debug & DBG_NO_CHARACTERS)) drawCombatMarker(f, viewProj);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    if (f.playerBlade.radius > 0.f) {
        // Reserve the foreground depth slice for the viewmodel; its own facets still depth-test.
        // The slash echo rides the same slice (an overlay tied to the blade's sweep), drawn
        // first so the steel lands on top of the fading arc.
        glEnable(GL_CULL_FACE);
        glDepthRangef(0.f, .03f);
        glDepthMask(GL_TRUE);
        if (f.playerDraw == 1.f) drawSlashEcho(f, viewProj, f.playerEcho, true);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        drawSword(f, viewProj, f.playerBlade, true);
        glDepthRangef(0.f, 1.f);
    }
    glBindVertexArray(0);

    // GTAO: horizon AO from the scene depth, into the half-res buffer the lit shader
    // samples. Runs after the scene (depth is final) and before FXAA; skipped when
    // the flag is off, the program/targets failed, or the debug lab view is up.
    if (quality_.gtao && aoProg_ && aoTex_ && sceneDepthTex_ && !(f.debug & DBG_SOFT_ONLY)) {
        // AO target is half the scene-max size; render only its drawn sub-rect (dynamic
        // resolution shrinks the drawn part), matching the lit shader's uv*0.5 sample.
        const int aw = std::max(1, sceneMaxW_ / 2), ah = std::max(1, sceneMaxH_ / 2);
        const int dw = std::max(1, sceneW_ / 2), dh = std::max(1, sceneH_ / 2);
        glBindFramebuffer(GL_FRAMEBUFFER, aoFbo_);
        glViewport(0, 0, dw, dh);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        otherProgram(aoProg_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, sceneDepthTex_);
        glUniform1i(aoTexLoc_, 0);
        glUniformMatrix4fv(aoViewProj_, 1, GL_FALSE, (f.proj * f.view).m);
        glUniformMatrix4fv(aoInvVP_, 1, GL_FALSE, [&] {
            Mat4 vp = f.proj * f.view;
            Mat4 inv;
            // invert the 4x4 (affine-ish perspective): Gauss-Jordan on the columns
            float a[4][4] = {}, b[4][4] = {};
            for (int c = 0; c < 4; ++c) for (int rr = 0; rr < 4; ++rr) a[rr][c] = vp.m[c * 4 + rr];
            for (int rr = 0; rr < 4; ++rr) b[rr][rr] = 1.f;
            for (int col = 0; col < 4; ++col) {
                int piv = col;
                for (int r = col + 1; r < 4; ++r) if (std::fabs(a[r][col]) > std::fabs(a[piv][col])) piv = r;
                if (std::fabs(a[piv][col]) < 1e-12f) continue;
                for (int c = 0; c < 4; ++c) { std::swap(a[col][c], a[piv][c]); std::swap(b[col][c], b[piv][c]); }
                float d = a[col][col];
                for (int c = 0; c < 4; ++c) { a[col][c] /= d; b[col][c] /= d; }
                for (int r = 0; r < 4; ++r) if (r != col) {
                    float f2 = a[r][col];
                    for (int c = 0; c < 4; ++c) { a[r][c] -= f2 * a[col][c]; b[r][c] -= f2 * b[col][c]; }
                }
            }
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) inv.m[c * 4 + r] = b[r][c];
            return inv;
        }().m);
        glUniform4f(aoParams_, 0.85f, 1.2f, 0.6f, 0.f);
        glUniform2f(aoUvScale_, (float)sceneW_ / sceneMaxW_, (float)sceneH_ / sceneMaxH_);
        setVec3(aoRight_, f.camRight);
        setVec3(aoUp_, f.camUp);
        glBindVertexArray(fxaaVao_);
        issueArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        aoValid_ = true;  // lit sampling (next frame and below) may now trust aoTex_
        glDepthMask(GL_TRUE);
        glBindFramebuffer(GL_FRAMEBUFFER, sceneTarget());
        glViewport(0, 0, sceneW_, sceneH_);
    }

    // depth/stencil never need to leave the tile memory (kept when GTAO read them:
    // the invalidate below then still applies to the scene FBO, which is fine)
    {
        const GLenum discard[1] = {GL_DEPTH_STENCIL_ATTACHMENT};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, discard);
    }
    drawFxaa();
    if (timing) {
        glEndQuery(kTimeElapsed);
        gpuQIssued_++;
    }
}

// Picks this frame's scene size. Pixels cost roughly with area, so the scale moves by the square root
// of budget / GPU time: down quickly when a frame is over, up slowly, in 1/40 steps.
void Renderer::dynamicResolution() {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (lastFrameT_ > 0) {
        const float ms = (float)std::min(250.0, (now - lastFrameT_) * 1000.0);
        frameMs_ = frameMs_ > 0 ? frameMs_ * 0.9f + ms * 0.1f : ms;
    }
    lastFrameT_ = now;
    if (hasTimer_) {
        GLint disjoint = 0;
        glGetIntegerv(kGpuDisjoint, &disjoint);  // reading it also clears it
        while (gpuQRead_ != gpuQIssued_) {
            const GLuint q = gpuQ_[gpuQRead_ % 4];
            GLuint avail = 0;
            glGetQueryObjectuiv(q, GL_QUERY_RESULT_AVAILABLE, &avail);
            if (!avail) break;
            GLuint ns = 0;
            glGetQueryObjectuiv(q, GL_QUERY_RESULT, &ns);
            gpuQRead_++;
            if (disjoint) continue;  // clocks changed mid-frame: the number is meaningless
            const float ms = ns * 1e-6f;
            gpuMs_ = gpuMs_ > 0 ? gpuMs_ * 0.85f + ms * 0.15f : ms;
        }
    }
    if (quality_.dynFps <= 0 || !postFbo_) {
        dynScale_ = 1.f;
    } else if (++dynCalm_ >= 12) {
        dynCalm_ = 0;
        const float budget = 1000.f / quality_.dynFps * 0.92f;
        float want = dynScale_;
        if (hasTimer_ && gpuMs_ > 0) {
            // Mali overlaps one frame's fragment work with the next frame's vertex work, so the
            // elapsed-time query can span more than a frame (35 ms on frames that come every
            // 23 ms). The GPU can't be slower than the frames it delivers: clip to the interval.
            const float g = frameMs_ > 0 ? std::min(gpuMs_, frameMs_) : gpuMs_;
            want = dynScale_ * std::sqrt(budget / std::max(g, 0.1f));
        } else {
            // only the frame interval: under vsync it can't show headroom, so probe upwards slowly
            if (frameMs_ > budget * 1.12f) want = dynScale_ * 0.95f;
            else if (frameMs_ < budget * 1.04f) want = dynScale_ + 0.025f;
        }
        if (want < dynScale_ - 0.02f) dynScale_ = std::max(want, dynScale_ - 0.1f);
        else if (want > dynScale_ + 0.04f) dynScale_ = std::min(want, dynScale_ + 0.05f);
        dynScale_ = std::clamp(std::round(dynScale_ * 40.f) / 40.f, std::clamp(quality_.dynMin, 0.3f, 1.f), 1.f);
    }
    sceneW_ = std::max(1, (int)std::lround(sceneMaxW_ * dynScale_));
    sceneH_ = std::max(1, (int)std::lround(sceneMaxH_ * dynScale_));
}

}  // namespace ash

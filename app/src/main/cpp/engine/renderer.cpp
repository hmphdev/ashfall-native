#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "shaders.h"

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace ash {

namespace {

#ifndef GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC
#define GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC 0x9279
#endif
#ifndef GL_COMPRESSED_RG11_EAC
#define GL_COMPRESSED_RG11_EAC 0x9272
#endif
#ifndef GL_COMPRESSED_SRGB8_ETC2
#define GL_COMPRESSED_SRGB8_ETC2 0x9275
#endif

// The sun's azimuth in the world (it sets behind the far end of the village road). Each biome's
// sky texture is rotated so its own painted sun lines up with this.
const float kSunAzimuth = std::atan2(-0.88f, -0.46f);

GLuint compileShader(GLenum type, const std::string& src) {
    GLuint s = glCreateShader(type);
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

GLuint linkProgram(const std::string& vs, const std::string& fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, vs), f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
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
    return p;
}

void setVec3(GLint loc, Vec3 v) { glUniform3f(loc, v.x, v.y, v.z); }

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
        std::vector<uint16_t> small(mb.idx.begin(), mb.idx.end());
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, small.size() * 2, small.data(), GL_STATIC_DRAW);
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
    if (b.vao) glDeleteVertexArrays(1, &b.vao);
    if (b.vbo) glDeleteBuffers(1, &b.vbo);
    if (b.ibo) glDeleteBuffers(1, &b.ibo);
    b = Batch{};
}

bool Renderer::init(const TexturePak& tex, const Quality& q) {
    quality_ = q;
    world_ = nullptr;
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    hasAniso_ = ext && std::string(ext).find("GL_EXT_texture_filter_anisotropic") != std::string::npos;
    glGetIntegerv(GL_SAMPLES, &samples_);
    ASH_LOGI("GL: %s | %s | samples=%d aniso=%d", (const char*)glGetString(GL_RENDERER),
             (const char*)glGetString(GL_VERSION), samples_, hasAniso_ ? 1 : 0);

    // ---- programs ----
    std::string fsHead = shaders::kLitFSHead;
    const size_t afterVersion = fsHead.find('\n') + 1;
    for (int m = 0; m < kLitModes; ++m) {
        std::string fs = fsHead;
        fs.insert(afterVersion, "#define FIXED_MODE " + std::to_string(m) + "\n");
        LitProgram& lp = litVar_[m];
        lp.id = linkProgram(shaders::kLitVS, fs + shaders::kFinalize + shaders::kLitFSBody);
        if (!lp.id) return false;
        GLuint p = lp.id;
        auto U = [&](const char* n) { return glGetUniformLocation(p, n); };
        lp.viewProj = U("uViewProj"); lp.model = U("uModel"); lp.model2 = U("uModel2");
        lp.nrmMat = U("uNrmMat"); lp.nrmMat2 = U("uNrmMat2"); lp.skin = U("uSkin"); lp.breath = U("uBreath"); lp.fade = U("uFade");
        lp.shadowVP = U("uShadowVP"); lp.time = U("uTime"); lp.cam = U("uCam");
        lp.sunDir = U("uSunDir"); lp.sunCol = U("uSunCol"); lp.hemiSky = U("uHemiSky");
        lp.hemiGround = U("uHemiGround"); lp.plPos = U("uPLPos"); lp.plCol = U("uPLCol");
        lp.fogCol = U("uFogCol"); lp.fogSunCol = U("uFogSunCol"); lp.skySunDir = U("uSkySunDir");
        lp.fogDensity = U("uFogDensity"); lp.shadowTexel = U("uShadowTexel"); lp.mode = U("uMode");
        lp.fxAlpha = U("uFxAlpha"); lp.exposure = U("uExposure"); lp.grade = U("uGrade"); lp.invRes = U("uInvRes");
        lp.tex = U("uTex"); lp.nrm = U("uNrm"); lp.shadow = U("uShadow"); lp.debug = U("uDebug");
        lp.shadowTaps = U("uShadowTaps"); lp.normalMap = U("uNormalMap"); lp.terrain = U("uTerrain");
        lp.glowCol = U("uGlowCol"); lp.toon = U("uToon"); lp.outline = U("uOutline"); lp.weather = U("uWeather");
        litStamp_[m] = 0;
    }
    lit_ = litVar_[0];
    litCur_ = -1;
    shadowProg_ = linkProgram(shaders::kShadowVS, shaders::kShadowFS);
    shadowCutProg_ = linkProgram(shaders::kShadowVS, shaders::kShadowCutFS);
    skyProg_ = linkProgram(shaders::kSkyVS, std::string(shaders::kSkyFSHead) + shaders::kFinalize + shaders::kSkyFSBody);
    glowProg_ = linkProgram(shaders::kGlowVS, shaders::kGlowFS);
    particleProg_ = linkProgram(shaders::kParticleVS, shaders::kParticleFS);
    waterProg_ = linkProgram(shaders::kWaterVS, std::string(shaders::kWaterFSHead) + shaders::kFinalize + shaders::kWaterFSBody);
    lineProg_ = linkProgram(shaders::kLineVS, shaders::kLineFS);
    if (!shadowProg_ || !shadowCutProg_ || !skyProg_ || !glowProg_ || !particleProg_ || !waterProg_ || !lineProg_)
        return false;
    GLuint p = 0;
    auto U = [&](const char* n) { return glGetUniformLocation(p, n); };

    shLightVP_ = glGetUniformLocation(shadowProg_, "uLightVP");
    shModel_ = glGetUniformLocation(shadowProg_, "uModel");
    scLightVP_ = glGetUniformLocation(shadowCutProg_, "uLightVP");
    scModel_ = glGetUniformLocation(shadowCutProg_, "uModel");
    scTex_ = glGetUniformLocation(shadowCutProg_, "uTex");
    p = skyProg_;
    skyVPR_ = U("uViewProjRot"); skyRot_ = U("uSkyRot"); skyLift_ = U("uSkyLift"); skyScale_ = U("uSkyScale");
    skySun_ = U("uSkySunDir"); skyDisc_ = U("uSunDiscCol"); skyFog_ = U("uFogCol"); skyFogSun_ = U("uFogSunCol");
    skyExposure_ = U("uExposure"); skyGrade_ = U("uGrade"); skyInvRes_ = U("uInvRes");
    skyOvercast_ = U("uOvercast"); skyFlash_ = U("uFlash");
    p = waterProg_;
    wt_.viewProj = U("uViewProj"); wt_.tex = U("uTex"); wt_.nrm = U("uNrm"); wt_.sky = U("uSky"); wt_.ripple = U("uRipple");
    wt_.time = U("uTime"); wt_.cam = U("uCam"); wt_.sunDir = U("uSunDir"); wt_.sunCol = U("uSunCol");
    wt_.hemiSky = U("uHemiSky"); wt_.shallow = U("uShallow"); wt_.deep = U("uDeep"); wt_.skyRot = U("uSkyRot");
    wt_.skyLift = U("uSkyLift"); wt_.skyScale = U("uSkyScale"); wt_.overcast = U("uOvercast"); wt_.weather = U("uWeather");
    wt_.exposure = U("uExposure"); wt_.grade = U("uGrade"); wt_.invRes = U("uInvRes");
    p = lineProg_;
    lnVP_ = U("uViewProj");
    p = glowProg_;
    glVP_ = U("uViewProj"); glCam_ = U("uCam"); glRight_ = U("uRight"); glUp_ = U("uUp"); glFlick_ = U("uFlick");
    p = particleProg_;
    ptVP_ = U("uViewProj"); ptScale_ = U("uPointScale"); ptFog_ = U("uFogDensity"); ptTex_ = U("uTex");
    ptMaxSize_ = U("uMaxPointSize"); ptSoft_ = U("uSoftLayer");

    {
        MeshBuilder dome;
        dome.add(geoSphere(1.f, 32, 16), Mat4::identity(), Material{});
        skyDome_ = uploadMesh(dome);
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
    glBindVertexArray(0);

    // ---- texture arrays: ETC2 RGBA (sRGB) albedo + EAC RG11 normals, uploaded straight from the pack ----
    const GLsizei n = (GLsizei)tex.layers.size(), S = tex.size;
    for (int arr = 0; arr < 2; ++arr) {
        GLuint& id = arr ? nrmArray_ : texArray_;
        GLenum fmt = arr ? GL_COMPRESSED_RG11_EAC : GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC;
        glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D_ARRAY, id);
        glTexStorage3D(GL_TEXTURE_2D_ARRAY, tex.levels, fmt, S, S, n);
        for (GLsizei l = 0; l < n; ++l)
            for (int m = 0; m < tex.levels; ++m) {
                int s = std::max(1, S >> m);
                const auto& L = tex.layers[l];
                glCompressedTexSubImage3D(GL_TEXTURE_2D_ARRAY, m, 0, 0, l, s, s, 1, fmt,
                                          arr ? L.normalSizes[m] : L.albedoSizes[m], arr ? L.normalMips[m] : L.albedoMips[m]);
            }
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    }
    softLayer_ = std::max(0, tex.find("soft"));
    skyTex_ = shadowTex_ = shadowFbo_ = 0;
    quality_ = q;
    if (hasAniso_) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::max(1.f, q.anisotropy));
    }
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) ASH_LOGE("renderer init: GL error 0x%x", err);
    return err == GL_NO_ERROR;
}

void Renderer::setWorld(const World& w, const SkyData& sky) {
    world_ = &w;
    for (Batch* b : {&clutter_, &clutterCut_, &water_, &grass_, &opaque_, &foliage_, &terrain_, &decals_, &npc_, &characters_, &ember_, &flames_[0], &flames_[1], &flames_[2],
                     &halos_, &pools_})
        freeBatch(*b);
    opaque_ = uploadMesh(w.opaque);
    foliage_ = uploadMesh(w.foliage);
    grass_ = uploadMesh(w.grass);
    clutter_ = uploadMesh(w.clutter);
    clutterCut_ = uploadMesh(w.clutterCut);
    terrain_ = uploadMesh(w.terrain);
    water_ = uploadMesh(w.water);
    decals_ = uploadMesh(w.decals);
    npc_ = uploadMesh(w.npc);
    characters_ = uploadMesh(w.characters);
    ember_ = uploadMesh(w.ember);
    for (int i = 0; i < 3; ++i) flames_[i] = uploadMesh(w.flames[i]);
    halos_ = uploadGlow(w.halos, w.haloIdx);
    pools_ = uploadGlow(w.pools, w.poolIdx);

    if (skyTex_) glDeleteTextures(1, &skyTex_);
    glGenTextures(1, &skyTex_);
    glBindTexture(GL_TEXTURE_2D, skyTex_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_SRGB8_ETC2, sky.w, sky.h);
    glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sky.w, sky.h, GL_COMPRESSED_SRGB8_ETC2, (GLsizei)sky.etc2.size(),
                              sky.etc2.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // ---- lighting from the biome and the sky ----
    const Biome& b = *w.biome;
    auto dirAt = [](float az, float el) { return Vec3{std::cos(az) * std::cos(el), std::sin(el), std::sin(az) * std::cos(el)}; };
    skyLiftRad_ = b.skySunLiftDeg * PI / 180.f;
    skySunDir_ = dirAt(kSunAzimuth, sky.sunElevation + skyLiftRad_);
    skyRotation_ = (sky.sunAzimuth - kSunAzimuth) / (2 * PI);
    sunDir_ = dirAt(kSunAzimuth, b.sunElevationDeg * PI / 180.f);
    sunCol_ = b.sunColor * b.sunIntensity;
    Vec3 skyAvg = (sky.zenith * 0.6f + sky.horizon * 0.4f) * b.skyScale;
    hemiSky_ = skyAvg * (b.ambientSky * PI);
    hemiGround_ = b.groundBounce * (b.ambientGround * PI);
    fogCol_ = Vec3{sky.horizon.x * b.fogTint.x, sky.horizon.y * b.fogTint.y, sky.horizon.z * b.fogTint.z} * b.skyScale;
    fogSunCol_ = Vec3{fogCol_.x * 1.7f, fogCol_.y * 1.2f, fogCol_.z * 0.8f};
    sunDisc_ = b.sunColor * 1.6f;
    Vec3 hz = sky.horizon * b.skyScale;
    skyLum_ = hz.x * 0.2126f + hz.y * 0.7152f + hz.z * 0.0722f;
    curSun_ = sunCol_;
    curHemiSky_ = hemiSky_;
    buildShadowMap();
}

void Renderer::setQuality(const Quality& q) {
    bool rebuild = q.shadowSize != quality_.shadowSize;
    quality_ = q;
    if (hasAniso_) {
        glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::max(1.f, q.anisotropy));
    }
    if (rebuild && world_) buildShadowMap();
}

void Renderer::buildShadowMap() {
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

    // The sun never moves, so the shadow map is rendered once per world and costs nothing per frame.
    Vec3 center{0, 0, 1};
    Mat4 view = lookAt(center + sunDir_ * 90.f, center, {0, 1, 0});
    Mat4 proj = ortho(-34, 34, -34, 34, 1, 200);
    lightVP_ = proj * view;
    shadowVP_ = Mat4::translation({0.5f, 0.5f, 0.5f}) * Mat4::scale({0.5f, 0.5f, 0.5f}) * lightVP_;

    glViewport(0, 0, size, size);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, 4.0f);
    otherProgram(shadowProg_);
    glUniformMatrix4fv(shLightVP_, 1, GL_FALSE, lightVP_.m);
    drawShadowCaster(shModel_, opaque_, Mat4::identity());
    drawShadowCaster(shModel_, clutter_, Mat4::identity());
    drawShadowCaster(shModel_, terrain_, Mat4::identity());
    if (world_->hasNpc)
        drawShadowCaster(shModel_, npc_, Mat4::translation(world_->npcPos) * Mat4::rotY(world_->npcYaw));
    for (const auto& p : world_->people)  // at rest: the shadow map is static
        drawShadowCaster(shModel_, characters_, Mat4::translation(p.pos) * Mat4::rotY(p.yaw), p.lodFirst, p.lodCount);
    otherProgram(shadowCutProg_);
    glUniformMatrix4fv(scLightVP_, 1, GL_FALSE, lightVP_.m);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
    glUniform1i(scTex_, 0);
    drawShadowCaster(scModel_, foliage_, Mat4::identity());
    drawShadowCaster(scModel_, clutterCut_, Mat4::identity());
    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindFramebuffer(GL_FRAMEBUFFER, target_);
    glViewport(0, 0, width_, height_);
}

void Renderer::drawShadowCaster(GLint modelLoc, const Batch& b, const Mat4& model, GLsizei first, GLsizei count) {
    if (!b.count) return;
    glUniformMatrix4fv(modelLoc, 1, GL_FALSE, model.m);
    glBindVertexArray(b.vao);
    const GLsizei isz = b.indexType == GL_UNSIGNED_INT ? 4 : 2;
    glDrawElements(GL_TRIANGLES, count < 0 ? b.count : count, b.indexType, (const void*)(intptr_t)(first * isz));
}

void Renderer::drawCharacters(const FrameParams& f, bool outline) {
    const World& w = *world_;
    if (!w.hasNpc && !characters_.count) return;
    setToon(1.f);
    setOutline(outline ? 0.0011f : 0.f);
    const int mode = outline ? 6 : 0;
    useLit(mode);
    // everyone is drawn "skinned": body matrix, head matrix (head weight) and local breathing
    auto pose = [&](const Mat4& head, const Mat4& breath) {
        float nm[9];
        head.normalMatrix(nm);
        glUniformMatrix4fv(lit_.model2, 1, GL_FALSE, head.m);
        glUniformMatrix3fv(lit_.nrmMat2, 1, GL_FALSE, nm);
        glUniformMatrix4fv(lit_.breath, 1, GL_FALSE, breath.m);
    };
    setSkin(1);
    if (w.hasNpc) {
        pose(f.npcHead, f.npcBreath);
        drawLit(npc_, f.npcBody, mode);
    }
    for (size_t i = 0; i < w.people.size() && i < f.people.size(); ++i) {
        const auto& p = f.people[i];
        pose(p.head, p.breath);
        // the light version beyond ~8 m: there the full one is mostly sub-pixel triangles
        const auto& wp = w.people[i];
        if (!visible(wp.pos - Vec3{1.f, 0.f, 1.f}, wp.pos + Vec3{1.f, 2.2f, 1.f})) continue;
        bool far = length(wp.pos - f.camPos) > kCharacterLodDistance;
        drawLit(characters_, p.body, mode, far ? wp.lodFirst : wp.first, far ? wp.lodCount : wp.count);
    }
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

void Renderer::drawCells(const Batch& b, const std::vector<World::Cell>& cells, int mode, float maxDist) {
    if (!b.count) return;
    float nm[9];
    Mat4::identity().normalMatrix(nm);
    useLit(mode);
    glUniformMatrix4fv(lit_.model, 1, GL_FALSE, Mat4::identity().m);
    glUniformMatrix3fv(lit_.nrmMat, 1, GL_FALSE, nm);
    glBindVertexArray(b.vao);
    const GLsizei isz = b.indexType == GL_UNSIGNED_INT ? 4 : 2;
    GLsizei runFirst = 0, runCount = 0;
    auto flush = [&] {
        if (runCount) glDrawElements(GL_TRIANGLES, runCount, b.indexType, (const void*)(intptr_t)(runFirst * isz)), draws_++;
        runCount = 0;
    };
    // Near-to-far rings: everything within the first ring is drawn before the second, and so on, so
    // early-Z rejects what's hidden behind nearer things (overdraw is the Adreno 610's weak spot).
    // Inside a ring, neighbouring cells still merge into one draw.
    static const float kRings[] = {12.f, 28.f, 60.f, 1e9f};
    const int rings = (debug_ & DBG_NO_SORT) ? 1 : 4;
    float prev = -1.f;
    for (int ring = 0; ring < rings; ++ring) {
        const float lim = rings == 1 ? 1e9f : kRings[ring];
        for (const auto& c : cells) {
            // distance from the camera to the cell's box on the ground plane
            float dx = std::max({c.lo.x - camPos_.x, 0.f, camPos_.x - c.hi.x});
            float dz = std::max({c.lo.z - camPos_.z, 0.f, camPos_.z - c.hi.z});
            float d = std::sqrt(dx * dx + dz * dz);
            bool show = d > prev && d <= lim && (maxDist <= 0 || d < maxDist) && visible(c.lo, c.hi);
            if (!show) { flush(); continue; }
            if (runCount && (GLsizei)c.first == runFirst + runCount) runCount += (GLsizei)c.count;
            else { flush(); runFirst = (GLsizei)c.first; runCount = (GLsizei)c.count; }
        }
        flush();
        prev = lim;
    }
    flush();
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
}

void Renderer::drawLit(const Batch& b, const Mat4& model, int mode, GLsizei first, GLsizei count) {
    if (!b.count) return;
    float nm[9];
    model.normalMatrix(nm);
    useLit(mode);
    glUniformMatrix4fv(lit_.model, 1, GL_FALSE, model.m);
    glUniformMatrix3fv(lit_.nrmMat, 1, GL_FALSE, nm);
    glBindVertexArray(b.vao);
    const GLsizei isz = b.indexType == GL_UNSIGNED_INT ? 4 : 2;
    glDrawElements(GL_TRIANGLES, count < 0 ? b.count : count, b.indexType, (const void*)(intptr_t)(first * isz));
    draws_++;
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
    glUniform1i(lit_.skin, skinV_);
    glUniform1f(lit_.fxAlpha, fxAlphaV_);
}

// Uniforms that are the same for every draw in a frame (camera, sun, fog, lights, quality, biome).
void Renderer::frameUniforms() {
    const FrameParams& f = *frame_;
    const World& w = *world_;
    const Biome& b = *w.biome;
    const Mat4 viewProj = f.proj * f.view;
    const float invRes[2] = {1.f / width_, 1.f / height_};
    glUniform1i(lit_.tex, 0);
    glUniform1i(lit_.shadow, 1);
    glUniform1i(lit_.nrm, 2);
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
        plPos[i * 4] = w.lightPos[i].x; plPos[i * 4 + 1] = w.lightPos[i].y; plPos[i * 4 + 2] = w.lightPos[i].z;
        // a zero cutoff makes the shader's `d2 < cutoff * cutoff` test fail everywhere
        plPos[i * 4 + 3] = w.lightKind[i] ? w.lightRadius[i] * plCut : 0.f;
        Vec3 c = w.lightColor[i] * (f.light[i] * w.lightPower[i]);
        plCol[i * 3] = c.x; plCol[i * 3 + 1] = c.y; plCol[i * 3 + 2] = c.z;
    }
    glUniform4fv(lit_.plPos, 2, plPos);
    glUniform3fv(lit_.plCol, 2, plCol);
    setVec3(lit_.fogCol, fogCol_);
    setVec3(lit_.fogSunCol, fogSunCol_);
    setVec3(lit_.skySunDir, skySunDir_);
    glUniform1f(lit_.fogDensity, b.fogDensity);
    glUniform1f(lit_.shadowTexel, 1.f / quality_.shadowSize);
    glUniform1f(lit_.exposure, b.exposure);
    setVec3(lit_.grade, b.grade);
    glUniform2fv(lit_.invRes, 1, invRes);
    glUniform1i(lit_.debug, f.debug);
    glUniform1i(lit_.shadowTaps, quality_.shadowTaps);
    glUniform1i(lit_.normalMap, quality_.normalMaps ? 1 : 0);
    if (w.capLayer >= 0)  // a negative strength switches the terrain shader from glowing cracks to a snow cap
        glUniform4f(lit_.terrain, (float)w.terrainB, b.tileA / b.tileB, (float)w.capLayer, -1.f);
    else
        glUniform4f(lit_.terrain, (float)w.terrainB, b.tileA / b.tileB, (float)w.glowLayer, b.glow.empty() ? 0.f : b.glowStrength);
    setVec3(lit_.glowCol, b.glowColor);

}

void Renderer::render(const FrameParams& f) {
    if (!world_) return;
    draws_ = 0;
    debug_ = f.debug;
    const World& w = *world_;
    const Biome& b = *w.biome;
    const Mat4 viewProj = f.proj * f.view;
    const float invRes[2] = {1.f / width_, 1.f / height_};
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
    {
        // weather: overcast dims the sun and turns the sky light flat and grey; lightning lifts it
        const float oc = clampf(f.overcast, 0.f, 1.f);
        curSun_ = sunCol_ * (1.f - 0.75f * oc);
        float l = hemiSky_.x * 0.2126f + hemiSky_.y * 0.7152f + hemiSky_.z * 0.0722f;
        curHemiSky_ = lerp(hemiSky_, Vec3{l * 0.95f, l * 1.0f, l * 1.1f} * 1.05f, oc * 0.85f) +
                      Vec3{0.75f, 0.8f, 1.0f} * (f.flash * 2.5f);
        storm_ = Vec3{0.86f, 0.9f, 1.0f} * (skyLum_ * 0.9f);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, target_);
    glViewport(0, 0, width_, height_);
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
    frame_ = &f;
    ++frameNo_;
    litCur_ = -1;
    setOutline(0.f);
    setToon(b.toon);
    setSkin(0);
    setFade(0.f, 0.f);
    setFxAlpha(1.f);

    // big occluders first (houses, rocks, trunks), then the ground, then everything that discards
    drawCells(opaque_, w.opaqueCells, 0);
    const float lod = quality_.clutterScale;
    setFade(lod, 1.f);  // clutter LOD: per-instance cull distances (see kLitVS)
    drawCells(clutter_, w.clutterCells, 0, kClutterFar * lod);
    setFade(0.f, 0.f);
    if (!(f.debug & DBG_NO_CHARACTERS)) drawCharacters(f, false);
    setToon(b.toon);
    if (!(f.debug & DBG_NO_TERRAIN)) drawCells(terrain_, w.terrainCells, 5);
    if (w.hasFire) drawLit(ember_, f.ember, 0);

    // ink outlines (inverted hull): only the back faces of a slightly grown copy show
    glCullFace(GL_FRONT);
    const bool ink = !(f.debug & DBG_NO_OUTLINES);
    if (ink && !(f.debug & DBG_NO_CHARACTERS)) drawCharacters(f, true);
    if (ink && quality_.outlines) {
        setOutline(0.0008f);
        drawCells(opaque_, w.opaqueCells, 6);
        setFade(lod, 1.f);
        drawCells(clutter_, w.clutterCells, 6, kClutterFar * lod);
        setFade(0.f, 0.f);
        setOutline(0.f);
    }
    glCullFace(GL_BACK);
    setToon(b.toon);

    glDisable(GL_CULL_FACE);  // cards are two-sided
    if (f.debug & DBG_NO_FOLIAGE) {
    } else if (samples_ > 1) {
        glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        drawCells(foliage_, w.foliageCells, 1);
        setFade(lod, 1.f);
        drawCells(clutterCut_, w.clutterCutCells, 1, kClutterFar * lod);
        drawCells(grass_, w.grassCells, 1, kGrassFar * lod);
        setFade(0.f, 0.f);
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    } else {
        auto cutouts = [&](int mode) {
            drawCells(foliage_, w.foliageCells, mode);
            setFade(lod, 1.f);
            drawCells(clutterCut_, w.clutterCutCells, mode, kClutterFar * lod);
            drawCells(grass_, w.grassCells, mode, kGrassFar * lod);
            setFade(0.f, 0.f);
        };
        if (f.debug & DBG_NO_PREPASS) {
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
    }

    // ---- sky: drawn after opaque at the far plane so only uncovered pixels pay for it ----
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    otherProgram(skyProg_);
    Mat4 viewRot = f.view;
    viewRot.m[12] = viewRot.m[13] = viewRot.m[14] = 0;
    Mat4 vpr = f.proj * viewRot;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, skyTex_);
    glUniformMatrix4fv(skyVPR_, 1, GL_FALSE, vpr.m);
    glUniform1f(skyRot_, skyRotation_ + f.time * 0.0012f);  // clouds drift slowly
    glUniform1f(skyLift_, skyLiftRad_);
    glUniform1f(skyScale_, b.skyScale);
    setVec3(skySun_, skySunDir_);
    setVec3(skyDisc_, sunDisc_ * (1.f - clampf(f.overcast, 0.f, 1.f)));
    setVec3(skyFog_, fogCol_);
    setVec3(skyFogSun_, fogSunCol_);
    glUniform1f(skyExposure_, b.exposure);
    setVec3(skyGrade_, b.grade);
    glUniform2fv(skyInvRes_, 1, invRes);
    glUniform4f(skyOvercast_, storm_.x, storm_.y, storm_.z, clampf(f.overcast, 0.f, 1.f));
    glUniform1f(skyFlash_, f.flash);
    glBindVertexArray(skyDome_.vao);
    if (!(f.debug & DBG_NO_SKY)) glDrawElements(GL_TRIANGLES, skyDome_.count, skyDome_.indexType, nullptr), draws_++;
    glDepthFunc(GL_LESS);

    // ---- transparent: water, path decal, flames, particles, rain, glows ----
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (water_.count && !(f.debug & DBG_NO_WATER)) {
        otherProgram(waterProg_);
        glUniformMatrix4fv(wt_.viewProj, 1, GL_FALSE, viewProj.m);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D_ARRAY, nrmArray_);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, skyTex_);
        glUniform1i(wt_.tex, 0);
        glUniform1i(wt_.nrm, 2);
        glUniform1i(wt_.sky, 3);
        glUniform1f(wt_.ripple, (float)w.rippleLayer);
        glUniform1f(wt_.time, f.time);
        setVec3(wt_.cam, f.camPos);
        setVec3(wt_.sunDir, sunDir_);
        setVec3(wt_.sunCol, curSun_);
        setVec3(wt_.hemiSky, curHemiSky_);
        setVec3(wt_.shallow, b.waterShallow);
        setVec3(wt_.deep, b.waterDeep);
        glUniform1f(wt_.skyRot, skyRotation_ + f.time * 0.0012f);
        glUniform1f(wt_.skyLift, skyLiftRad_);
        glUniform1f(wt_.skyScale, b.skyScale);
        glUniform4f(wt_.overcast, storm_.x, storm_.y, storm_.z, clampf(f.overcast, 0.f, 1.f));
        glUniform4f(wt_.weather, f.wet, f.rainAmount, f.flash, 0.f);
        glUniform1f(wt_.exposure, b.exposure);
        setVec3(wt_.grade, b.grade);
        glUniform2fv(wt_.invRes, 1, invRes);
        glBindVertexArray(water_.vao);
        glDrawElements(GL_TRIANGLES, water_.count, water_.indexType, nullptr);
        draws_++;
        glActiveTexture(GL_TEXTURE0);
    }
    litCur_ = -1;  // rebound by the next lit draw
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texArray_);
    if (!(f.debug & DBG_NO_DECALS) && decals_.count) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(0.f, -4.f);  // constant bias only: slope bias pushes decals through props
        drawLit(decals_, Mat4::identity(), 3);
        glDisable(GL_POLYGON_OFFSET_FILL);
    }

    glBlendFunc(GL_ONE, GL_ONE);
    setFxAlpha(0.82f);
    if (!(f.debug & DBG_NO_FLAMES) && w.hasFire)
        for (int i = 0; i < 3; ++i) drawLit(flames_[i], f.flames[i], 4);

    if (f.particles && !f.particles->empty() && !(f.debug & DBG_NO_PARTICLES)) {
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        otherProgram(particleProg_);
        glUniformMatrix4fv(ptVP_, 1, GL_FALSE, viewProj.m);
        glUniform1f(ptScale_, f.proj.m[5] * height_ * 0.5f);
        glUniform1f(ptFog_, b.fogDensity);
        glUniform1i(ptTex_, 0);
        glUniform1f(ptSoft_, (float)softLayer_);
        glUniform1f(ptMaxSize_, (f.debug & DBG_SMALL_POINTS) ? 32.f : 90.f);
        glBindVertexArray(particleVao_);
        glBindBuffer(GL_ARRAY_BUFFER, particleVbo_);
        size_t n = std::min(f.particles->size(), particleCap_);
        glBufferData(GL_ARRAY_BUFFER, particleCap_ * sizeof(PointVertex), nullptr, GL_STREAM_DRAW);  // orphan
        glBufferSubData(GL_ARRAY_BUFFER, 0, n * sizeof(PointVertex), f.particles->data());
        glDrawArrays(GL_POINTS, 0, (GLsizei)n);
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
        glDrawArrays(GL_LINES, 0, (GLsizei)n);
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
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)n);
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
        if (pools_.count) {
            glBindVertexArray(pools_.vao);
            glDrawElements(GL_TRIANGLES, pools_.count, pools_.indexType, nullptr);
        }
        if (halos_.count) {
            glBindVertexArray(halos_.vao);
            glDrawElements(GL_TRIANGLES, halos_.count, halos_.indexType, nullptr);
        }
    }

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);

    // depth/stencil never need to leave the tile memory
    if (target_ == 0) {
        const GLenum discard[2] = {GL_DEPTH, GL_STENCIL};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 2, discard);
    } else {
        const GLenum discard[1] = {GL_DEPTH_STENCIL_ATTACHMENT};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, discard);
    }
}

}  // namespace ash

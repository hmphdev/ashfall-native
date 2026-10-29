#include "engine.h"

#include <cstdio>

namespace ash {

namespace {
const float kEye = 1.68f;
const float kWalkSpeed = 2.75f;
const float kSprintSpeed = 5.9f;
}  // namespace

Quality Engine::qualityFor(int level) {
    Quality q;
    switch (level) {
        case QUALITY_LOW: q.shadowSize = 1024; q.anisotropy = 1.f; q.shadowTaps = 1; q.normalMaps = false; q.outlines = false;
            q.clutterScale = 0.7f; break;
        case QUALITY_HIGH: q.shadowSize = 2048; q.anisotropy = 4.f; q.shadowTaps = 4; q.normalMaps = true; break;
        // BALANCED (measured on SD665, perf report): painted textures barely show normal maps, and the
        // building outline pass cost ~4 ms of a 43 ms frame; characters keep their outlines
        default: q.shadowSize = 2048; q.anisotropy = 2.f; q.shadowTaps = 1; q.normalMaps = false; q.outlines = false;
            q.clutterScale = 0.85f; break;
    }
    return q;
}

bool Engine::loadAssets() {
    if (assetsLoaded_) return true;
    auto t0 = std::chrono::steady_clock::now();
    if (!textures_.load("textures.pak") || !meshes_.load("meshes.pak", textures_)) return false;
    assetsLoaded_ = true;
    ASH_LOGI("assets loaded in %.0f ms",
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
}

void Engine::buildBiome(int index) {
    const auto& all = biomes();
    index = std::max(0, std::min((int)all.size() - 1, index));
    const Biome& b = all[index];
    auto t0 = std::chrono::steady_clock::now();
    world_.build(b, textures_, meshes_);
    if (!sky_.load("sky_" + b.sky + ".sky")) ASH_LOGE("sky %s failed to load", b.sky.c_str());

    smoke_.clear();
    embers_.clear();
    fireflies_.clear();
    flakes_.clear();
    for (const auto& s : world_.smoke) {
        SmokeSystem sys{s.pos, s.size, {}};
        for (int i = 0; i < 26; ++i)
            sys.seeds.push_back({rng_.next(), rng_.range(0.22f, 0.42f), rng_.range(-0.35f, 0.35f), rng_.range(0.2f, 0.6f)});
        smoke_.push_back(sys);
    }
    embers_.resize(world_.fires.size() * 36 + (b.emberDrift ? 60 : 0));
    for (auto& e : embers_) e.life = e.maxLife = 0;  // spawn on first update, staggered
    if (b.fireflies)
        for (int i = 0; i < 34; ++i) {
            float a = rng_.range(0, PI * 2), r = rng_.range(5, 24);
            Vec3 home{std::cos(a) * r, 0, std::sin(a) * r};
            home.y = world_.height(home.x, home.z) + rng_.range(0.4f, 1.7f);
            fireflies_.push_back({home, rng_.range(0, 10), rng_.range(0.3f, 0.7f), rng_.range(0.4f, 1.4f)});
        }
    if (b.ashFall)
        for (int i = 0; i < 260; ++i)
            flakes_.push_back({{rng_.range(-14, 14), rng_.range(0, 9), rng_.range(-14, 14)}, rng_.range(0, 10),
                               rng_.range(0.25f, 0.6f), rng_.range(0.025f, 0.06f)});

    // weather starts clear (or already raining when forced); the first change comes within a minute
    wx_.rain = wx_.target = weatherMode_.load() == 2 ? 1.f : 0.f;
    wx_.wet = wx_.rain;
    wx_.timer = rng_.range(20, 60);
    wx_.flash = 0;
    drops_.clear();
    snow_.clear();
    splashes_.assign(48, Splash{{0, 0, 0}, 0});

    player_.x = b.spawn.x;
    player_.z = b.spawn.z;
    player_.vx = player_.vz = 0;
    player_.yaw = b.spawnYaw;
    player_.pitch = -0.02f;
    npcYaw_ = world_.npcYaw;
    ambient_.build(world_, (uint32_t)index + 1);
    builtBiome_ = index;
    if (glReady_) renderer_.setWorld(world_, sky_);
    updateInfo();
    ASH_LOGI("biome %s built in %.0f ms", b.id.c_str(),
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

bool Engine::onSurfaceCreated() {
    if (!loadAssets()) return false;
    audio_.start();
    int level = quality_.load();
    glReady_ = renderer_.init(textures_, qualityFor(level));
    appliedQuality_ = level;
    if (!glReady_) return false;
    if (builtBiome_ != biomeWanted_.load()) buildBiome(biomeWanted_.load());
    else renderer_.setWorld(world_, sky_);  // new GL context, same world
    haveLast_ = false;
    {
        std::lock_guard<std::mutex> lock(infoMutex_);
        auto str = [](GLenum e) { const GLubyte* s = glGetString(e); return s ? std::string((const char*)s) : "?"; };
        GLint samples = 0;
        glGetIntegerv(GL_SAMPLES, &samples);
        glInfo_ = "gpu: " + str(GL_RENDERER) + "\ngl: " + str(GL_VERSION) + "\nsurface msaa: " + std::to_string(samples);
    }
    updateInfo();
    return true;
}

void Engine::onSurfaceChanged(int w, int h) {
    width_ = std::max(1, w);
    height_ = std::max(1, h);
    renderer_.resize(width_, height_);
    updateInfo();
}

void Engine::updateInfo() {
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "render: %dx%d  quality level %d\nbiome: %s\nverts: opaque %zu, foliage %zu (%zu tris), terrain %zu, "
                  "npc %zu, people %zu (%zu verts)\nparticles budget: fires %zu, smoke %zu",
                  width_, height_, appliedQuality_, world_.biome ? world_.biome->id.c_str() : "-",
                  world_.opaque.verts.size(), world_.foliage.verts.size(), world_.foliage.idx.size() / 3,
                  world_.terrain.verts.size(), world_.npc.verts.size(), world_.people.size(),
                  world_.characters.verts.size(), world_.fires.size(), world_.smoke.size());
    std::lock_guard<std::mutex> lock(infoMutex_);
    worldInfo_ = buf;
}

std::string Engine::info() {
    std::lock_guard<std::mutex> lock(infoMutex_);
    return glInfo_ + "\n" + worldInfo_;
}

void Engine::onDrawFrame() {
    if (!glReady_) return;
    if (biomeWanted_.load() != builtBiome_) {
        buildBiome(biomeWanted_.load());
        haveLast_ = false;  // don't count the rebuild as a frame
    }
    auto now = std::chrono::steady_clock::now();
    float raw = haveLast_ ? std::chrono::duration<float>(now - last_).count() : 1.f / 60.f;
    last_ = now;
    haveLast_ = true;

    int q = quality_.load();
    if (q != appliedQuality_) {
        renderer_.setQuality(qualityFor(q));
        appliedQuality_ = q;
    }

    if (paused_.load()) haveLast_ = false;  // no catch-up jump after resuming
    else update(std::min(raw, 0.05f));
    renderer_.render(frameParams());
    // CPU time of this frame up to handing it to the driver (the GPU runs asynchronously)
    float cpu = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - now).count();
    cpuMs_.store(cpuMs_.load() * 0.9f + cpu * 0.1f);
    draws_.store(renderer_.drawCalls());

    fpsFrames_++;
    fpsTime_ += raw;
    if (fpsTime_ >= 0.5f) {
        fps_.store(fpsFrames_ / fpsTime_);
        fpsFrames_ = 0;
        fpsTime_ = 0;
    }
    flags_.fetch_or(STATE_READY);
}

// ---------------------------------------------------------------- input

void Engine::setMove(float x, float y) {
    moveX_.store(clampf(x, -1, 1));
    moveY_.store(clampf(y, -1, 1));
}

void Engine::addLook(float dx, float dy) {
    std::lock_guard<std::mutex> lock(lookMutex_);
    lookDX_ += dx;
    lookDY_ += dy;
}

void Engine::setDialogueOpen(bool open) { dialogueOpen_.store(open); }
void Engine::setQuality(int level) { quality_.store(std::max(0, std::min(2, level))); }
void Engine::setPaused(bool paused) {
    paused_.store(paused);
    if (paused) audio_.pause();
    else audio_.resume();
}
void Engine::setBiome(int index) {
    int n = (int)biomes().size();
    index = ((index % n) + n) % n;
    if (index != biomeWanted_.load()) {
        flags_.fetch_and(~STATE_READY);  // the UI shows its loading veil until the new world draws
        biomeWanted_.store(index);
    }
}
int Engine::stateFlags() const { return flags_.load(); }

// ---------------------------------------------------------------- simulation

void Engine::update(float dt) {
    time_ += dt;
    updatePlayer(dt);
    updateNpc(dt);
    updateWeather(dt);
    updateAudio(dt);
    updateParticles(dt);

    float t = time_;
    flicker_ = 0.5f + std::sin(t * 11.3f) * 0.22f + std::sin(t * 6.7f + 1.3f) * 0.16f;
    float flicker2 = 0.5f + std::sin(t * 9.1f + 2.0f) * 0.22f + std::sin(t * 5.3f + 0.4f) * 0.16f;
    for (int i = 0; i < 2; ++i) {
        float f = i == 0 ? flicker_ : flicker2;
        light_[i] = world_.lightKind[i] == 2 ? 12.5f + std::sin(t * 8.1f) * 1.2f + std::sin(t * 13.7f) * 0.7f
                                             : 7.5f + f * 4.5f;
    }
}

void Engine::updatePlayer(float dt) {
    // Talking never freezes you: the world keeps running, you can still look around and walk (walk far
    // enough and the app ends the conversation). Opening one only turns the view towards the speaker.
    {
        std::lock_guard<std::mutex> lock(lookMutex_);
        if (lookDX_ != 0 || lookDY_ != 0) focusT_ = 0;  // looking yourself cancels the auto-turn
        player_.yaw -= lookDX_;
        player_.pitch = clampf(player_.pitch - lookDY_, -1.15f, 1.15f);
        lookDX_ = lookDY_ = 0;
    }
    const bool dlg = dialogueOpen_.load();
    float ix = moveX_.load();
    float iz = moveY_.load();
    float len = std::hypot(ix, iz);
    if (len > 1) { ix /= len; iz /= len; }

    Vec3 fwd{-std::sin(player_.yaw), 0, -std::cos(player_.yaw)};
    Vec3 rgt{std::cos(player_.yaw), 0, -std::sin(player_.yaw)};
    const float px0 = player_.x, pz0 = player_.z;
    // wading slows you down; deeper than the hips you can't go
    const float wade = clampf(world_.waterDepth(player_.x, player_.z), 0.f, 1.f);
    // sprint: only pushing forward, on dry-ish ground, with stamina left (~7 s of running, ~5 s to recover)
    const bool sprinting = sprintWanted_.load() && !dlg && iz > 0.5f && wade < 0.35f && !winded_;
    if (sprinting) {
        stamina_ = std::max(0.f, stamina_ - dt / 7.f);
        if (stamina_ <= 0) winded_ = true;
    } else {
        stamina_ = std::min(1.f, stamina_ + dt / (len > 0.05f ? 6.5f : 4.5f));
        if (winded_ && stamina_ > 0.35f) winded_ = false;
    }
    staminaOut_.store(winded_ ? -stamina_ : stamina_);  // negative = winded (the HUD shows it red)
    sprintK_ = lerpf(sprintK_, sprinting ? 1.f : 0.f, 1 - std::exp(-5 * dt));
    const float topSpeed = lerpf(kWalkSpeed, kSprintSpeed, sprintK_);
    Vec3 want = (fwd * iz + rgt * ix) * (topSpeed * (1.f - 0.45f * wade));
    float k = 1.f - std::exp(-(len > 0.01f ? 10.f : 14.f) * dt);
    player_.vx = lerpf(player_.vx, want.x, k);
    player_.vz = lerpf(player_.vz, want.z, k);
    player_.x += player_.vx * dt;
    player_.z += player_.vz * dt;
    float speed = std::hypot(player_.vx, player_.vz);
    bool moving = speed > 0.15f;
    // longer strides when running: the cadence rises slower than the speed
    if (moving) walkPhase_ += dt * 7.2f * std::pow(speed / kWalkSpeed, 0.6f);

    float dist = std::hypot(player_.x, player_.z);
    if (dist > 55) { player_.x *= 55 / dist; player_.z *= 55 / dist; }
    if (world_.waterDepth(player_.x, player_.z) > 0.85f) {
        player_.x = px0;
        player_.z = pz0;
        player_.vx *= 0.3f;
        player_.vz *= 0.3f;
    }

    for (const auto& c : world_.boxes) {
        const float pad = 0.34f;
        if (player_.x > c.minX - pad && player_.x < c.maxX + pad && player_.z > c.minZ - pad && player_.z < c.maxZ + pad) {
            float dl = player_.x - (c.minX - pad), dr = (c.maxX + pad) - player_.x;
            float db = player_.z - (c.minZ - pad), df = (c.maxZ + pad) - player_.z;
            float m = std::min({dl, dr, db, df});
            if (m == dl) player_.x = c.minX - pad;
            else if (m == dr) player_.x = c.maxX + pad;
            else if (m == db) player_.z = c.minZ - pad;
            else player_.z = c.maxZ + pad;
        }
    }
    for (const auto& c : world_.circles) {
        float dx = player_.x - c.x, dz = player_.z - c.z;
        float d = std::hypot(dx, dz), mn = c.r + 0.3f;
        if (d < mn && d > 0.0001f) {
            player_.x = c.x + dx / d * mn;
            player_.z = c.z + dz / d * mn;
        }
    }

    float bob = moving ? std::sin(walkPhase_) * 0.026f * std::min(speed / kWalkSpeed, 1.6f) : std::sin(time_ * 1.35f) * 0.005f;
    player_.bob = lerpf(player_.bob, bob, 1 - std::exp(-18 * dt));
    player_.roll = lerpf(player_.roll, -ix * 0.012f + (moving ? std::sin(walkPhase_ * 0.5f) * 0.004f : 0.f), 1 - std::exp(-6 * dt));
    camPos_ = {player_.x, world_.height(player_.x, player_.z) + kEye + player_.bob, player_.z};

    if (dlg && !wasDialogue_) activeTalker_ = nearestTalker_;
    if (!dlg) activeTalker_ = -2;
    if (dlg && !wasDialogue_ && activeTalker_ != -2) {
        Vec3 h = talkerHead(activeTalker_);
        float dx = h.x - camPos_.x, dz = h.z - camPos_.z, dy = h.y - camPos_.y;
        focusYaw_ = std::atan2(-dx, -dz);
        focusPitch_ = clampf(std::atan2(dy, std::max(std::hypot(dx, dz), 0.001f)), -0.5f, 0.4f);
        focusT_ = 0.9f;
        focusSettled_ = false;
    }
    wasDialogue_ = dlg;
    if (dlg && focusT_ > 0) {
        focusT_ -= dt;
        player_.yaw = lerpAngle(player_.yaw, focusYaw_, 1 - std::exp(-7 * dt));
        player_.pitch = lerpf(player_.pitch, focusPitch_, 1 - std::exp(-7 * dt));
        if (std::fabs(player_.pitch - focusPitch_) < 0.01f) focusSettled_ = true;
    } else {
        focusSettled_ = dlg;
    }
}

Vec3 Engine::talkerHead(int i) const {
    if (i == -1) return world_.npcPos + Vec3{0, world_.npcHeadPivotY + 0.08f, 0};
    if (i >= 0 && i < (int)world_.people.size()) {
        const auto& p = world_.people[i];
        return p.pos + Vec3{0, p.headPivotY + 0.08f, 0};
    }
    return camPos_;
}

std::string Engine::talkerName(int i) const {
    if (i == -1) return "mara";
    if (i >= 0 && i < (int)world_.people.size()) return world_.people[i].name;
    return "";
}

std::string Engine::talkTarget() {
    std::lock_guard<std::mutex> lock(talkMutex_);
    return talkName_;
}

std::string Engine::nearbyPerson() {
    std::lock_guard<std::mutex> lock(talkMutex_);
    return nearbyName_;
}

// Idle motion, all in the character's local space (feet at the origin, facing +z).
// Weight shift: a slow lean side to side about the feet, with a little twist.
Mat4 Engine::idleSway(float t, float phase) {
    float s = std::sin(t * 0.55f + phase);
    return Mat4::rotZ(s * 0.012f) * Mat4::rotY(std::sin(t * 0.37f + phase * 1.7f) * 0.03f);
}

// Breathing: the upper body (weighted per vertex) rises a few millimetres and the chest swells.
Mat4 Engine::breath(float t, float phase, float chestY) {
    float b = 0.5f + 0.5f * std::sin(t * 1.55f + phase * 2.3f);
    return Mat4::translation({0, chestY + b * 0.006f, 0}) * Mat4::scale({1.f + b * 0.008f, 1.f, 1.f + b * 0.025f}) *
           Mat4::translation({0, -chestY, 0});
}

void Engine::updateNpc(float dt) {
    int f = flags_.load() & STATE_READY;
    const bool dlg = dialogueOpen_.load();
    // nearest person you could talk to (Mara and everyone standing around)
    nearestTalker_ = -2;
    nearestDist_ = 1e9f;
    auto consider = [&](int i, Vec3 p) {
        float d = std::hypot(camPos_.x - p.x, camPos_.z - p.z);
        if (d < nearestDist_) { nearestDist_ = d; nearestTalker_ = i; }
    };
    if (world_.hasNpc) consider(-1, world_.npcPos);
    for (size_t i = 0; i < world_.people.size(); ++i) consider((int)i, world_.people[i].pos);

    if (world_.hasNpc) {
        float dx = camPos_.x - world_.npcPos.x, dz = camPos_.z - world_.npcPos.z;
        float d = std::hypot(dx, dz);
        float worldYaw = std::atan2(dx, dz);
        if (d < 6.5f) npcYaw_ = lerpAngle(npcYaw_, worldYaw, 1 - std::exp(-3.2f * dt));
        float local = worldYaw - npcYaw_;
        local = std::atan2(std::sin(local), std::cos(local));
        local = clampf(local, -0.65f, 0.65f);
        headYaw_ = lerpf(headYaw_, d < 5 ? local : 0.f, 1 - std::exp(-7 * dt));
        float nod = dlg && activeTalker_ == -1 ? std::sin(time_ * 3.1f) * 0.025f + std::sin(time_ * 1.7f) * 0.015f : 0.f;
        headPitch_ = std::sin(time_ * 1.15f) * 0.018f + nod;
    }

    const int reach = nearestDist_ < 3.2f ? nearestTalker_ : -2;
    nearNpc_ = reach != -2 && !dlg;
    if (nearNpc_) f |= STATE_NEAR_NPC;
    if (focusSettled_) f |= STATE_DIALOGUE_FOCUSED;
    flags_.store(f);
    {
        std::lock_guard<std::mutex> lock(talkMutex_);
        talkName_ = dlg ? talkerName(activeTalker_) : talkerName(reach);
        nearbyName_.clear();
        // while talking, report the person you're talking to (the app ends the chat if you walk off)
        int who = dlg && activeTalker_ != -2 ? activeTalker_ : nearestTalker_;
        if (who != -2) {
            Vec3 h = talkerHead(who);
            float d = std::hypot(camPos_.x - h.x, camPos_.z - h.z);
            if (d < 14.f || dlg) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "%s|%.1f", talkerName(who).c_str(), d);
                nearbyName_ = buf;
            }
        }
    }
}

void Engine::updateWeather(float dt) {
    const Biome* b = world_.biome;
    const int mode = weatherMode_.load();
    float rate = 0.06f;  // ~15 s from clear to a full downpour
    if (mode == 1) { wx_.target = 0; rate = 0.35f; }
    else if (mode == 2) { wx_.target = 1; rate = 0.35f; }
    else {
        wx_.timer -= dt;
        if (wx_.timer <= 0) {
            float chance = b ? b->rainChance : 0.f;
            wx_.target = rng_.next() < chance ? rng_.range(0.55f, 1.f) : 0.f;
            wx_.timer = wx_.target > 0 ? rng_.range(50, 110) : rng_.range(40, 120);
        }
    }
    wx_.rain += clampf(wx_.target - wx_.rain, -rate * dt, rate * dt);
    // the ground soaks up within ~20 s and dries over a minute or so
    wx_.wet += wx_.rain > wx_.wet ? std::min(wx_.rain - wx_.wet, dt * 0.05f) : -std::min(wx_.wet - wx_.rain, dt * 0.015f);
    // lightning in heavy rain (never in snow): a double flicker every 8-25 s
    const bool snow = b && b->snow;
    wx_.flash = 0;
    if (!snow && wx_.rain > 0.75f) {
        wx_.flashTimer -= dt;
        if (wx_.flashTimer <= 0) {
            wx_.flashT = 0.0001f;
            wx_.flashTimer = rng_.range(8, 25);
            // thunder follows the flash: the shorter the wait, the nearer and louder the strike
            thunderDelay_ = rng_.range(0.4f, 3.f);
            thunderGain_ = 1.2f - thunderDelay_ * 0.22f;
        }
    }
    if (wx_.flashT > 0) {
        wx_.flashT += dt;
        float t = wx_.flashT;
        wx_.flash = std::max(0.f, 1.f - t / 0.09f) + (t > 0.16f ? std::max(0.f, 0.8f - (t - 0.16f) / 0.25f) : 0.f);
        if (t > 0.5f) wx_.flashT = 0;
    }
    rainNow_.store(wx_.rain);

    // precipitation particles around the camera
    const float amount = wx_.rain;
    if (snow) {
        drops_.clear();
        size_t want = (size_t)(amount * 900);
        while (snow_.size() < want)
            snow_.push_back({{rng_.range(-15, 15), rng_.range(0, 10), rng_.range(-15, 15)}, rng_.range(0, 10),
                             rng_.range(0.5f, 1.1f), rng_.range(0.055f, 0.11f)});
        if (snow_.size() > want) snow_.resize(want);
    } else {
        snow_.clear();
        size_t want = (size_t)(amount * 1100);
        while (drops_.size() < want)
            drops_.push_back({{camPos_.x + rng_.range(-13, 13), camPos_.y + rng_.range(-2, 12), camPos_.z + rng_.range(-13, 13)},
                              rng_.range(9.f, 12.f), rng_.range(0.55f, 0.95f)});
        if (drops_.size() > want) drops_.resize(want);
    }
}

namespace {
// What each biome sounds like when nothing else is happening.
struct SoundProfile { const char* id; float wind, birds, crickets, drone; Surface ground; };
const SoundProfile kSoundProfiles[] = {
    {"plains", 0.35f, 0.8f, 0.1f, 0.f, Surface::Grass},
    {"desert", 0.5f, 0.f, 0.f, 0.f, Surface::Sand},
    {"mountains", 0.6f, 0.35f, 0.f, 0.f, Surface::Grass},
    {"snowy_mountains", 0.75f, 0.f, 0.f, 0.f, Surface::Snow},
    {"forest", 0.2f, 1.f, 0.05f, 0.f, Surface::Grass},
    {"redwood", 0.15f, 0.7f, 0.f, 0.f, Surface::Grass},
    {"village", 0.2f, 0.15f, 0.7f, 0.f, Surface::Grass},
    {"wastes", 0.45f, 0.f, 0.f, 1.f, Surface::Ash},
};
}  // namespace

void Engine::updateAudio(float dt) {
    audio_.poll();
    auto& p = audio_.params;
    const Biome* b = world_.biome;
    SoundProfile prof{"", 0.3f, 0.f, 0.f, 0.f, Surface::Grass};
    if (b)
        for (const auto& sp : kSoundProfiles)
            if (b->id == sp.id) prof = sp;
    const bool snow = b && b->snow;
    const float rain = wx_.rain;
    const float x = camPos_.x, z = camPos_.z;
    // wind picks up with altitude and in storms; birds go quiet when it rains
    float alt = clampf((camPos_.y - 3.f) / 20.f, 0.f, 1.f);
    p.wind.store(clampf(prof.wind + alt * 0.3f + rain * (snow ? 0.4f : 0.25f), 0.f, 1.f));
    p.birds.store(prof.birds * (1.f - 0.9f * rain));
    p.crickets.store(prof.crickets * (1.f - rain));
    p.drone.store(prof.drone);
    p.rain.store(snow ? 0.f : rain);
    p.water.store(1.f - smoothstep(0.f, 22.f, world_.shoreDistance(x, z)));
    float fire = 0;
    for (const auto& f : world_.fires) fire = std::max(fire, 1.f - smoothstep(1.5f, 14.f, std::hypot(f.x - x, f.z - z)));
    p.fire.store(fire);
    p.master.store(soundOn_.load() ? 1.6f : 0.f);

    // a footstep every half walk cycle (the camera bob is sin(walkPhase_))
    int step = (int)std::floor(walkPhase_ / PI);
    if (step != lastStep_) {
        lastStep_ = step;
        Surface s = prof.ground;
        if (world_.waterDepth(x, z) > 0.05f) s = Surface::Water;
        else if (b && !b->path.empty() && world_.pathDistance(x, z) < 1.8f) s = Surface::Dirt;
        float speed = std::hypot(player_.vx, player_.vz) / kWalkSpeed;
        p.stepSurface.store((int)s);
        // quiet when strolling, heavier when running
        p.stepGain.store(0.18f + 0.22f * clampf(speed, 0.f, 1.f) + 0.3f * sprintK_);
        p.steps.fetch_add(1);
    }
    // creature sounds raised by the ambient life last frame
    if (ambientEv_.plops) {
        p.plopGain.store(ambientEv_.plopGain);
        p.plopPan.store(ambientEv_.plopPan);
        p.plops.fetch_add(1);
        ambientEv_.plops = 0;
    }
    if (ambientEv_.cries) {
        p.cryKind.store(ambientEv_.cryKind);
        p.cryGain.store(ambientEv_.cryGain);
        p.cryPan.store(ambientEv_.cryPan);
        p.cries.fetch_add(1);
        ambientEv_.cries = 0;
    }
    if (thunderDelay_ >= 0) {
        thunderDelay_ -= dt;
        if (thunderDelay_ < 0) {
            p.thunderGain.store(clampf(thunderGain_, 0.4f, 1.2f));
            p.thunders.fetch_add(1);
        }
    }
}

void Engine::updateParticles(float dt) {
    const float t = time_;
    points_.clear();

    for (const auto& sys : smoke_) {
        for (size_t i = 0; i < sys.seeds.size(); ++i) {
            const auto& s = sys.seeds[i];
            float life = std::fmod(t * s.speed + s.phase, 1.f);
            Vec3 p = sys.origin + Vec3{std::sin(t * 0.55f + i) * s.sway + s.drift * life + life * life * 0.9f, life * 3.6f,
                                       std::cos(t * 0.42f + i * 1.7f) * s.sway * 0.7f};
            float a = std::sin(life * PI) * 0.26f;
            uint8_t g = (uint8_t)(118 + 20 * (1 - life));
            points_.push_back({p.x, p.y, p.z, sys.size * (0.7f + life * 1.5f), g, g, (uint8_t)(g - 4), (uint8_t)(a * 255), 0});
        }
    }

    // embers rising from each fire; in the wastes some also drift up from the ground around you
    const auto& fires = world_.fires;
    const bool drift = world_.biome && world_.biome->emberDrift;
    for (size_t i = 0; i < embers_.size(); ++i) {
        auto& e = embers_[i];
        e.life -= dt;
        if (e.life <= 0) {
            size_t fi = i / 36;
            e.maxLife = e.life = rng_.range(0.9f, 2.6f);
            if (fi < fires.size()) {
                e.p = fires[fi] + Vec3{rng_.range(-0.25f, 0.25f), rng_.range(0, 0.2f), rng_.range(-0.25f, 0.25f)};
                e.v = {rng_.range(-0.15f, 0.15f), rng_.range(0.7f, 1.6f), rng_.range(-0.15f, 0.15f)};
            } else if (drift) {
                float a = rng_.range(0, PI * 2), r = rng_.range(2, 16);
                Vec3 p{camPos_.x + std::cos(a) * r, 0, camPos_.z + std::sin(a) * r};
                p.y = world_.height(p.x, p.z) + rng_.range(0.0f, 0.5f);
                e.p = p;
                e.v = {rng_.range(-0.2f, 0.2f), rng_.range(0.3f, 0.8f), rng_.range(-0.2f, 0.2f)};
                e.maxLife = e.life = rng_.range(2.5f, 5.0f);
            }
            e.size = rng_.range(0.035f, 0.07f);
        }
        e.v.x += std::sin(t * 2.3f + e.p.y * 3.f) * 0.25f * dt;
        e.v.y *= 1 - 0.25f * dt;
        e.p += e.v * dt;
        float k = e.life / e.maxLife;
        float a = k * (0.65f + 0.35f * std::sin(t * 23.f + e.p.y * 9.f));
        points_.push_back({e.p.x, e.p.y, e.p.z, e.size, 255, (uint8_t)(120 + 90 * k), 50, (uint8_t)(clampf(a, 0, 1) * 255), 1});
    }

    for (const auto& f : fireflies_) {
        float tt = t * f.speed + f.phase;
        Vec3 p = f.home + Vec3{std::sin(tt * 1.1f) * f.radius, std::sin(tt * 1.7f) * 0.25f, std::cos(tt * 0.8f) * f.radius};
        float pulse = std::max(0.f, std::sin(tt * 2.6f + f.phase * 3.f));
        pulse = pulse * pulse * pulse;
        if (pulse < 0.02f) continue;
        points_.push_back({p.x, p.y, p.z, 0.075f, 210, 255, 120, (uint8_t)(pulse * 230), 1});
    }

    // ash snow: a box of flakes that wraps around the camera
    for (auto& fl : flakes_) {
        fl.p.y -= fl.speed * dt;
        fl.p.x += (std::sin(t * 0.7f + fl.phase) * 0.3f + 0.25f) * dt;
        if (fl.p.y < 0) fl.p.y += 9;
        float rx = std::fmod(fl.p.x - camPos_.x + 14 + 2800, 28.f) - 14;
        float rz = std::fmod(fl.p.z - camPos_.z + 14 + 2800, 28.f) - 14;
        Vec3 p{camPos_.x + rx, world_.height(camPos_.x, camPos_.z) + fl.p.y - 1.0f, camPos_.z + rz};
        points_.push_back({p.x, p.y, p.z, fl.size, 150, 144, 140, 170, 0});
    }

    // snowfall: big soft flakes tumbling down in a box that wraps around the camera
    const float ground = world_.height(camPos_.x, camPos_.z);
    for (auto& fl : snow_) {
        fl.p.y -= fl.speed * dt;
        fl.p.x += (std::sin(t * 0.9f + fl.phase) * 0.5f + 0.35f) * dt;
        fl.p.z += std::cos(t * 0.7f + fl.phase * 1.3f) * 0.3f * dt;
        if (fl.p.y < 0) fl.p.y += 10;
        float rx = std::fmod(fl.p.x - camPos_.x + 15 + 3000, 30.f) - 15;
        float rz = std::fmod(fl.p.z - camPos_.z + 15 + 3000, 30.f) - 15;
        Vec3 p{camPos_.x + rx, ground + fl.p.y - 1.5f, camPos_.z + rz};
        points_.push_back({p.x, p.y, p.z, fl.size, 244, 247, 255, 215, 0});
    }

    // rain: streaks fall slanted by the wind; each one that lands leaves a short splash. The ground
    // (or water surface) under the rain box comes from a coarse grid sampled once per frame.
    rainLines_.clear();
    constexpr int G = 9;
    constexpr float span = 28.f, cellSz = span / (G - 1);
    float grid[G][G];
    if (!drops_.empty())
        for (int j = 0; j < G; ++j)
            for (int i = 0; i < G; ++i) {
                float x = camPos_.x - span / 2 + i * cellSz, z = camPos_.z - span / 2 + j * cellSz;
                float level = 0, gy = world_.height(x, z);
                if (world_.shoreDistance(x, z, &level) < 0.f) gy = std::max(gy, level);
                grid[j][i] = gy;
            }
    auto groundAt = [&](float x, float z) {
        float fx = clampf((x - camPos_.x + span / 2) / cellSz, 0.f, G - 1.001f);
        float fz = clampf((z - camPos_.z + span / 2) / cellSz, 0.f, G - 1.001f);
        int i = (int)fx, j = (int)fz;
        float u = fx - i, v = fz - j;
        return lerpf(lerpf(grid[j][i], grid[j][i + 1], u), lerpf(grid[j + 1][i], grid[j + 1][i + 1], u), v);
    };
    const Vec3 wind{0.9f, 0, 0.35f};
    const float lift = 0.5f + 0.5f * clampf(wx_.flash, 0.f, 1.f);
    for (auto& d : drops_) {
        d.p += (Vec3{0, -d.speed, 0} + wind) * dt;
        float gy = groundAt(d.p.x, d.p.z);
        if (d.p.y < gy) {
            if (std::fabs(d.p.x - camPos_.x) < 7 && std::fabs(d.p.z - camPos_.z) < 7 && !splashes_.empty()) {
                splashes_[splashNext_] = {{d.p.x, gy + 0.03f, d.p.z}, 0.22f};
                splashNext_ = (splashNext_ + 1) % splashes_.size();
            }
            d.p = {camPos_.x + rng_.range(-13, 13), camPos_.y + rng_.range(6, 12), camPos_.z + rng_.range(-13, 13)};
        }
        // keep the box centred on the camera as you walk
        if (d.p.x - camPos_.x > 13) d.p.x -= 26; else if (d.p.x - camPos_.x < -13) d.p.x += 26;
        if (d.p.z - camPos_.z > 13) d.p.z -= 26; else if (d.p.z - camPos_.z < -13) d.p.z += 26;
        Vec3 dir = normalize(Vec3{0, -d.speed, 0} + wind);
        Vec3 tail = d.p - dir * d.len;
        uint8_t a = (uint8_t)(clampf(0.42f + 0.35f * lift, 0.f, 1.f) * 255);
        rainLines_.push_back({tail.x, tail.y, tail.z, 190, 205, 225, 0});
        rainLines_.push_back({d.p.x, d.p.y, d.p.z, 210, 222, 240, a});
    }
    creatures_.clear();
    ambient_.update(dt, t, camPos_, player_.yaw, world_, wx_.rain, points_, creatures_, ambientEv_);

    for (auto& sp : splashes_) {
        if (sp.life <= 0) continue;
        sp.life -= dt;
        float k = clampf(sp.life / 0.22f, 0.f, 1.f);
        points_.push_back({sp.p.x, sp.p.y, sp.p.z, 0.05f + 0.07f * (1 - k), 225, 232, 245, (uint8_t)(k * 150), 0});
    }
}

FrameParams Engine::frameParams() {
    FrameParams f;
    float aspect = (float)width_ / height_;
    float fov = (aspect < 0.9f ? 84.f : (aspect > 1.7f ? 62.f : 70.f)) + 5.f * sprintK_;
    f.proj = perspective(fov * PI / 180.f, aspect, 0.05f, 260.f);
    f.view = Mat4::rotZ(-player_.roll) * Mat4::rotX(-player_.pitch) * Mat4::rotY(-player_.yaw) * Mat4::translation(-camPos_);
    f.camPos = camPos_;
    f.camRight = {f.view.m[0], f.view.m[4], f.view.m[8]};
    f.camUp = {f.view.m[1], f.view.m[5], f.view.m[9]};
    f.time = time_;
    f.light[0] = light_[0];
    f.light[1] = light_[1];
    f.fireGlow = light_[0] / 9.75f;
    f.lanternGlow = light_[1] / (world_.lightKind[1] == 2 ? 12.5f : 9.75f);

    const float t = time_;
    Vec3 np = world_.npcPos;
    float pivot = world_.npcHeadPivotY;
    f.npcBody = Mat4::translation(np) * Mat4::rotY(npcYaw_) * idleSway(t, 0.f);
    f.npcHead = f.npcBody * Mat4::translation({0, pivot, 0}) * Mat4::rotY(headYaw_) * Mat4::rotX(headPitch_) *
                Mat4::translation({0, -pivot, 0});
    f.npcBreath = breath(t, 0.f, world_.npcChestPivotY);
    // everyone else: breathing, a slow weight shift, and the head drifts or follows the player nearby
    const float pdt = clampf(t - peopleT_, 0.f, 0.1f);
    peopleT_ = t;
    f.people.resize(world_.people.size());
    peopleHead_.resize(world_.people.size(), Vec3{0, 0, 0});
    for (size_t i = 0; i < world_.people.size(); ++i) {
        const auto& p = world_.people[i];
        float dx = camPos_.x - p.pos.x, dz = camPos_.z - p.pos.z;
        float d = std::hypot(dx, dz);
        Vec3& h = peopleHead_[i];
        const bool talking = activeTalker_ == (int)i && dialogueOpen_.load();
        {
            // the one you're talking to turns their body towards you (h.z: yaw offset from the pose)
            float want = std::atan2(dx, dz) - p.yaw;
            want = std::atan2(std::sin(want), std::cos(want));
            float target = talking ? clampf(want, -1.3f, 1.3f) : 0.f;
            h.z = lerpf(h.z, target, 1 - std::exp(-2.5f * pdt));
        }
        const float bodyYaw = p.yaw + h.z;
        float local = std::atan2(dx, dz) - bodyYaw;
        local = std::atan2(std::sin(local), std::cos(local));
        bool looking = d < 5.5f && std::fabs(local) < 1.6f;
        float ty = looking ? clampf(local, -0.75f, 0.75f) : 0.22f * std::sin(t * 0.21f + p.phase * 3.f);
        float dy = (camPos_.y - (p.pos.y + p.headPivotY + 0.1f));
        float tp = looking ? clampf(-std::atan2(dy, std::max(d, 0.3f)), -0.3f, 0.3f)
                           : 0.04f * std::sin(t * 0.33f + p.phase);
        float k = 1 - std::exp(-(looking ? 4.f : 1.5f) * pdt);
        h.x = lerpf(h.x, ty, k);
        h.y = lerpf(h.y, tp, k);
        float nod = talking ? std::sin(t * 3.1f + p.phase) * 0.025f + std::sin(t * 1.7f) * 0.015f : 0.f;
        auto& o = f.people[i];
        o.body = Mat4::translation(p.pos) * Mat4::rotY(bodyYaw) * idleSway(t, p.phase);
        o.head = o.body * Mat4::translation({0, p.headPivotY, 0}) * Mat4::rotY(h.x) * Mat4::rotX(h.y + nod) *
                 Mat4::translation({0, -p.headPivotY, 0});
        o.breath = breath(t, p.phase, p.chestPivotY);
    }
    f.ember = Mat4::translation(world_.firePos + Vec3{0, 0.36f, 0}) * Mat4::rotY(t * 0.4f) *
              Mat4::scale(Vec3{1, 1, 1} * (0.92f + flicker_ * 0.18f));
    for (int i = 0; i < 3; ++i) {
        float sy = 1 + std::sin(t * (9 + i * 2) + i) * 0.18f;
        float sx = 1 + std::sin(t * (7 + i) + i) * 0.1f;
        Vec3 lp{(i - 1) * 0.1f, 0.55f + i * 0.05f, (i % 2) ? 0.08f : -0.08f};
        f.flames[i] = Mat4::translation(world_.firePos + lp) * Mat4::rotY(t * (0.4f + i * 0.2f)) * Mat4::scale({sx, sy, sx});
    }
    f.particles = &points_;
    f.rain = &rainLines_;
    f.creatures = &creatures_;
    f.overcast = smoothstep(0.f, 0.6f, wx_.rain);
    f.wet = (world_.biome && world_.biome->snow) ? 0.f : wx_.wet;
    f.rainAmount = (world_.biome && world_.biome->snow) ? 0.f : wx_.rain;
    f.flash = wx_.flash;
    f.debug = debugFlags_.load();
    return f;
}

// ---------------------------------------------------------------- testing

void Engine::teleport(float x, float z) { player_.x = x; player_.z = z; player_.vx = player_.vz = 0; }
void Engine::face(float yaw, float pitch) { player_.yaw = yaw; player_.pitch = pitch; }
void Engine::simulate(int frames, float dt) {
    if (biomeWanted_.load() != builtBiome_) buildBiome(biomeWanted_.load());
    for (int i = 0; i < frames; ++i) update(dt);
}
void Engine::renderNow() {
    if (glReady_) renderer_.render(frameParams());
}

}  // namespace ash

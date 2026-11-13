#include "ambient.h"

#include <cmath>

#include "world.h"

namespace ash {

namespace {
const Vec3 kUp{0, 1, 0};
const Vec3 kWind{0.9f, 0, 0.35f};  // same drift as the rain

uint8_t u8(float v) { return (uint8_t)clampf(v * 255.f, 0.f, 255.f); }

// pan 0 (left) .. 1 (right) and a distance falloff, for sound cues
float panFor(Vec3 cam, float yaw, Vec3 p) {
    Vec3 d = normalize(Vec3{p.x - cam.x, 0, p.z - cam.z});
    Vec3 right{std::cos(yaw), 0, -std::sin(yaw)};
    return 0.5f + 0.4f * dot(d, right);
}
}  // namespace

void AmbientLife::tri(std::vector<LineVertex>& out, Vec3 a, Vec3 b, Vec3 c, uint8_t r, uint8_t g, uint8_t bl,
                      uint8_t al) {
    out.push_back({a.x, a.y, a.z, r, g, bl, al});
    out.push_back({b.x, b.y, b.z, r, g, bl, al});
    out.push_back({c.x, c.y, c.z, r, g, bl, al});
}

// A bird is a body wedge and two wings; the wings hinge at the shoulders and their tips swing up and
// down with the flap angle (soaring birds hold them out flat with a slight dihedral).
void AmbientLife::drawBird(std::vector<LineVertex>& out, Vec3 p, Vec3 fwd, float span, float flap, const Bird& b) {
    Vec3 right = normalize(cross(fwd, kUp));
    if (length(right) < 0.5f) right = {1, 0, 0};
    Vec3 up = cross(right, fwd);
    const float len = span * 0.55f;
    Vec3 nose = p + fwd * (len * 0.55f), tail = p - fwd * (len * 0.6f);
    Vec3 tailL = tail - right * (span * 0.09f), tailR = tail + right * (span * 0.09f);
    tri(out, nose, tailL, tailR, b.r, b.g, b.b, 255);
    for (int side = -1; side <= 1; side += 2) {
        Vec3 shoulder = p + fwd * (len * 0.12f);
        Vec3 tip = p + (right * (float)side * std::cos(flap) + up * std::sin(flap)) * span - fwd * (len * 0.35f);
        Vec3 back = p - fwd * (len * 0.25f) + right * (float)side * (span * 0.12f);
        tri(out, shoulder, tip, back, b.r, b.g, b.b, 255);
    }
}

bool AmbientLife::findWater(const World& w, Vec3 cam, float rMin, float rMax, Vec3& out) {
    for (int i = 0; i < 12; ++i) {
        float a = rng_.range(0, PI * 2), r = rng_.range(rMin, rMax);
        float x = cam.x + std::cos(a) * r, z = cam.z + std::sin(a) * r;
        float level = 0;
        if (w.shoreDistance(x, z, &level) < -1.2f && w.waterDepth(x, z) > 0.45f) {
            out = {x, level, z};
            return true;
        }
    }
    return false;
}

// Any dry ground nearby, for a call to come from (an owl's perch is somewhere in the trees).
bool AmbientLife::findNearGround(const World& w, Vec3 cam, float rMin, float rMax, Vec3& out) {
    for (int i = 0; i < 12; ++i) {
        float a = rng_.range(0, PI * 2), r = rng_.range(rMin, rMax);
        float x = cam.x + std::cos(a) * r, z = cam.z + std::sin(a) * r;
        if (w.shoreDistance(x, z) > 0.5f && !w.blocked(x, z, 0.4f)) {
            out = {x, w.height(x, z), z};
            return true;
        }
    }
    return false;
}

void AmbientLife::build(const World& w, const std::string& biome, uint32_t seed) {
    (void)w;
    biome_ = biome;
    rng_ = Rng(seed * 2654435761u + 17);
    birds_.clear();
    bugs_.clear();
    leaves_.clear();
    pollen_.clear();
    motes_.clear();
    drift_.clear();
    fish_.t = -1;
    devil_.t = -1;
    for (auto& r : rings_) r.t = -1;
    fishChance_ = leafRate_ = 0;
    nightChance_ = 0;
    wetGround_ = hasTrees_ = false;
    const std::string& id = biome_;
    tint_ = id == "village" ? Vec3{0.75f, 0.62f, 0.55f} : id == "wastes" ? Vec3{0.8f, 0.55f, 0.45f} : Vec3{1, 1, 1};

    auto flock = [&](int n, Vec3 c, float radius, float height, float span, float speed, uint8_t shade) {
        float phase = rng_.range(0, PI * 2);
        for (int i = 0; i < n; ++i) {
            Bird b;
            b.kind = Fly::Circle;
            b.centre = c;
            b.radius = radius + rng_.range(-2.5f, 2.5f);
            b.speed = speed;
            b.phase = phase + i * 0.11f + rng_.range(-0.05f, 0.05f);
            b.height = height + rng_.range(-1.5f, 1.5f);
            b.span = span * rng_.range(0.85f, 1.15f);
            b.flap = rng_.range(8, 11);
            b.rank = rng_.next();
            b.r = b.g = shade;
            b.b = (uint8_t)std::min(255, shade + 6);
            birds_.push_back(b);
        }
    };
    auto soarer = [&](Vec3 c, float radius, float height, float span, uint8_t shade) {
        Bird b;
        b.kind = Fly::Soar;
        b.centre = c;
        b.radius = radius;
        b.speed = 7.f / radius * (rng_.next() < 0.5f ? 1.f : -1.f);
        b.phase = rng_.range(0, PI * 2);
        b.height = height;
        b.span = span;
        b.flap = 2.2f;
        b.rank = rng_.next() * 0.5f;
        b.r = b.g = shade;
        b.b = shade;
        birds_.push_back(b);
    };
    auto darters = [&](int n, float lo, float hi, uint8_t r, uint8_t g, uint8_t bl) {
        for (int i = 0; i < n; ++i) {
            Bird b;
            b.kind = Fly::Dart;
            b.height = rng_.range(lo, hi);
            b.span = rng_.range(0.22f, 0.3f);
            b.flap = rng_.range(14, 18);
            b.rest = rng_.range(0, 6);
            b.t = 1;
            b.rank = rng_.next();
            b.r = r; b.g = g; b.b = bl;
            birds_.push_back(b);
        }
    };
    auto bats = [&](int n) {
        for (int i = 0; i < n; ++i) {
            Bird b;
            b.kind = Fly::Bat;
            b.centre = {rng_.range(-12, 12), 0, rng_.range(-12, 12)};
            b.radius = rng_.range(3, 7);
            b.speed = rng_.range(1.1f, 1.7f);
            b.phase = rng_.range(0, 20);
            b.height = rng_.range(4, 8);
            b.span = 0.3f;
            b.flap = 15;
            b.rank = rng_.next();
            b.r = 22; b.g = 18; b.b = 22;
            birds_.push_back(b);
        }
    };
    auto butterflies = [&](int n, bool warm) {
        static const uint8_t pal[][3] = {{250, 250, 240}, {255, 214, 70}, {255, 150, 40}, {120, 170, 255}, {250, 250, 240},
                                         {255, 236, 140}};
        for (int i = 0; i < n; ++i) {
            Bug u;
            u.phase = rng_.range(0, 50);
            u.span = rng_.range(0.06f, 0.085f);
            u.rank = rng_.next();
            int k = warm ? (int)(rng_.nextU() % 6) : (rng_.next() < 0.6f ? 0 : 3);
            u.r = pal[k][0]; u.g = pal[k][1]; u.b = pal[k][2];
            u.home = {1e9f, 0, 0};  // placed near the camera on the first update
            bugs_.push_back(u);
        }
    };
    auto dragonflies = [&](int n) {
        for (int i = 0; i < n; ++i) {
            Bug u;
            u.dragonfly = true;
            u.phase = rng_.range(0, 50);
            u.span = 0.05f;
            u.rank = rng_.next();
            bool red = rng_.next() < 0.3f;
            u.r = red ? 200 : 40; u.g = red ? 60 : 150; u.b = red ? 40 : 170;
            u.home = {1e9f, 0, 0};
            bugs_.push_back(u);
        }
    };
    auto specks = [&](std::vector<Speck>& v, int n, float size) {
        for (int i = 0; i < n; ++i) v.push_back({{1e9f, 0, 0}, rng_.range(0, 30), size * rng_.range(0.7f, 1.3f)});
    };

    if (id == "plains") {
        flock(9, {8, 0, -10}, 13, 11, 0.5f, 0.55f, 34);
        flock(6, {-25, 0, 20}, 10, 15, 0.48f, -0.6f, 38);
        soarer({-10, 0, -30}, 22, 42, 1.3f, 40);
        butterflies(16, true);
        dragonflies(5);
        specks(pollen_, 60, 0.02f);
        fishChance_ = 1;
    } else if (id == "desert") {
        soarer({0, 0, 0}, 26, 38, 1.9f, 30);
        soarer({15, 0, -20}, 18, 48, 1.8f, 34);
        dragonflies(2);
        devilTimer_ = rng_.range(6, 14);
        specks(drift_, 90, 0.025f);
        fishChance_ = 0.4f;
        pollenR_ = 214; pollenG_ = 186; pollenB_ = 140;
    } else if (id == "mountains") {
        soarer({0, 0, -10}, 30, 50, 1.6f, 36);
        flock(7, {-15, 0, 10}, 12, 13, 0.48f, 0.6f, 36);
        butterflies(6, false);
        dragonflies(3);
        specks(pollen_, 25, 0.02f);
        fishChance_ = 1;
    } else if (id == "snowy_mountains") {
        flock(2, {0, 0, -8}, 16, 16, 0.75f, 0.35f, 18);  // a pair of ravens
        soarer({20, 0, 10}, 24, 55, 1.5f, 32);
        specks(drift_, 160, 0.03f);
        fishChance_ = 0.3f;
        pollenR_ = 245; pollenG_ = 248; pollenB_ = 255;
    } else if (id == "forest") {
        darters(8, 3, 8, 70, 52, 40);
        flock(5, {10, 0, 5}, 9, 15, 0.45f, 0.7f, 34);
        butterflies(7, true);
        dragonflies(4);
        specks(motes_, 45, 0.016f);
        leafRate_ = 1;
        leafLo_ = {0.35f, 0.55f, 0.2f};
        leafHi_ = {0.9f, 0.62f, 0.18f};
        fishChance_ = 1;
    } else if (id == "redwood") {
        darters(5, 4, 12, 80, 50, 36);
        soarer({0, 0, 0}, 20, 45, 1.2f, 34);
        specks(motes_, 70, 0.018f);
        leafRate_ = 0.7f;
        leafLo_ = {0.42f, 0.24f, 0.12f};
        leafHi_ = {0.7f, 0.42f, 0.2f};
        fishChance_ = 0.8f;
    } else if (id == "village") {
        bats(5);
        specks(motes_, 20, 0.016f);
        leafRate_ = 0.25f;
        leafLo_ = {0.5f, 0.35f, 0.15f};
        leafHi_ = {0.8f, 0.5f, 0.2f};
    } else if (id == "wastes") {
        flock(3, {0, 0, -4}, 9, 11, 0.6f, 0.4f, 14);  // crows over the chapel
    }
    // The night chorus depends on the habitat: owls want trees, frogs want wet ground, and bats are
    // everywhere there are insects.
    nightChance_ = 1.f;
    hasTrees_ = true;
    if (id == "forest" || id == "redwood") {
        nightChance_ = 1.4f;   // deep cover: the owls are close and loud
        wetGround_ = true;
    } else if (id == "plains" || id == "mountains") {
        nightChance_ = 0.8f;
    } else if (id == "desert" || id == "beach" || id == "ocean") {
        nightChance_ = 0.45f;  // dry open ground: few frogs, fewer owls
        hasTrees_ = false;
    } else if (id == "snowy_mountains" || id == "snowfields") {
        nightChance_ = 0.3f;   // the cold keeps things quiet
    } else if (id == "wastes") {
        nightChance_ = 0.15f;  // nothing lives here
        hasTrees_ = false;
    } else if (id == "village") {
        nightChance_ = 0.9f;   // owls in the eaves, frogs in the mill pond
        wetGround_ = true;
    }
    if (leafRate_ > 0)
        for (int i = 0; i < (int)(40 * leafRate_); ++i) {
            Leaf l;
            l.p = {1e9f, 0, 0};
            leaves_.push_back(l);
        }
    cryTimer_ = rng_.range(8, 20);
    fishTimer_ = rng_.range(2, 6);
}

void AmbientLife::update(float dt, float t, Vec3 cam, float yaw, const World& w, float rain, float night,
                         std::vector<PointVertex>& points, std::vector<LineVertex>& tris, AmbientEvents& ev,
                         const std::vector<Vec3>* carcasses) {
    const float ground = w.height(cam.x, cam.z);
    const float birdDensity = 1.f - 0.85f * clampf(rain * 1.4f, 0.f, 1.f);
    const float bugDensity = 1.f - clampf(rain * 2.f, 0.f, 1.f);
    auto shade = [&](uint8_t c, float k) { return (uint8_t)clampf(c * k, 0.f, 255.f); };

    // Nearest fresh carcass within 60 m draws circling crows and soaring raptors.
    bool hasCarcass = false;
    Vec3 carcassPos{0, 0, 0};
    if (carcasses && !carcasses->empty()) {
        float bestD = 65.f;
        for (const Vec3& cp : *carcasses) {
            float d = std::hypot(cp.x - cam.x, cp.z - cam.z);
            if (d < bestD) { bestD = d; carcassPos = cp; hasCarcass = true; }
        }
    }

    // ---- birds
    bool haveSoarer = false, haveCrow = false;
    Vec3 soarerPos{0, 0, 0};
    for (auto& b : birds_) {
        if (b.rank > birdDensity) continue;
        Vec3 p, fwd;
        float flap = 0.f;
        if (b.kind == Fly::Circle || b.kind == Fly::Soar) {
            float th = b.phase + t * b.speed;
            // the centre wanders slowly so the flock doesn't trace one perfect circle; crows gather over carrion
            Vec3 baseCentre = b.centre;
            float baseHeight = b.height;
            float baseRadius = b.radius;
            if (b.kind == Fly::Circle && hasCarcass && b.r < 42) {
                baseCentre = {carcassPos.x, 0, carcassPos.z};
                baseHeight = 7.5f;
                baseRadius = std::min(b.radius, 8.f);
            }
            Vec3 c = baseCentre + Vec3{std::sin(t * 0.031f + b.phase) * (hasCarcass ? 3.f : 12.f), 0,
                                       std::cos(t * 0.027f + b.phase) * (hasCarcass ? 3.f : 12.f)};
            float rad = baseRadius * (1.f + 0.15f * std::sin(t * 0.2f + b.phase * 3.f));
            p = c + Vec3{std::cos(th) * rad, 0, std::sin(th) * rad};
            p.y = std::max(w.height(p.x, p.z), ground) + baseHeight + std::sin(t * 0.4f + b.phase * 2.f) * 1.5f;
            fwd = normalize(Vec3{-std::sin(th) * (b.speed > 0 ? 1.f : -1.f), 0, std::cos(th) * (b.speed > 0 ? 1.f : -1.f)});
            if (b.kind == Fly::Soar) {
                // Raptors occasionally stoop (dive) toward jumping fish or carrion/open ground, then climb back up
                if (b.stoopT < 0 && rain < 0.4f && (fish_.t >= 0 || hasCarcass)) {
                    Vec3 cand = fish_.t >= 0 ? fish_.a : carcassPos;
                    if (std::hypot(cand.x - p.x, cand.z - p.z) < 55.f) {
                        b.stoopT = 0.f;
                        b.stoopTarget = cand + Vec3{0, 0.8f, 0};
                        float d = length(p - cam);
                        ev.cries++;
                        ev.cryKind = 0;
                        ev.cryGain = clampf(18.f / (d + 6.f), 0.1f, 0.65f);
                        ev.cryPan = panFor(cam, yaw, p);
                    }
                }
                if (b.stoopT >= 0) {
                    const float dur = 4.2f;
                    b.stoopT += dt / dur;
                    if (b.stoopT >= 1.f) {
                        b.stoopT = -1.f;
                    } else {
                        float s = b.stoopT;
                        float dive = std::sin(s * PI);  // 0 -> 1 at bottom of stoop -> 0 back in thermal
                        Vec3 prevP = p;
                        p = lerp(p, b.stoopTarget, dive * 0.92f);
                        Vec3 vel = b.stoopTarget - prevP;
                        if (s > 0.5f) vel = prevP - b.stoopTarget;
                        if (length(vel) > 1e-3f) fwd = normalize(vel);
                        flap = s < 0.5f ? -0.55f : std::sin(t * 7.f * PI * 2) * 0.65f;  // folded in dive, flapping climb
                    }
                }
                if (b.stoopT < 0) {
                    // long glides with the wings held in a shallow V, a few slow beats now and then
                    float beat = std::sin(t * 0.37f + b.phase);
                    flap = beat > 0.82f ? 0.15f + std::sin(t * b.flap * PI * 2) * 0.35f : 0.12f;
                }
                haveSoarer = true;
                soarerPos = p;
            } else {
                // flap bursts and short glides, like swallows and crows
                float burst = std::sin(t * 0.9f + b.phase * 5.f);
                flap = burst > -0.2f ? std::sin(t * b.flap * PI * 2 + b.phase * 7.f) * 0.75f : 0.1f;
                if (b.r < 20 || hasCarcass) haveCrow = true;
            }
        } else if (b.kind == Fly::Bat) {
            // erratic loops around a moving point
            float s = t * b.speed + b.phase;
            Vec3 c = b.centre + Vec3{std::sin(s * 0.13f) * 6.f, 0, std::cos(s * 0.11f) * 6.f};
            p = c + Vec3{std::sin(s * 2.1f) * b.radius + std::sin(s * 5.3f) * 0.8f, 0,
                         std::cos(s * 1.7f) * b.radius + std::cos(s * 4.1f) * 0.8f};
            p.y = w.height(p.x, p.z) + b.height + std::sin(s * 3.3f) * 1.2f;
            Vec3 q = c + Vec3{std::sin((s + 0.05f) * 2.1f) * b.radius + std::sin((s + 0.05f) * 5.3f) * 0.8f, 0,
                              std::cos((s + 0.05f) * 1.7f) * b.radius + std::cos((s + 0.05f) * 4.1f) * 0.8f};
            fwd = normalize(Vec3{q.x - p.x, 0, q.z - p.z});
            flap = std::sin(t * b.flap * PI * 2 + b.phase) * 0.9f;
        } else {  // Dart: hop from tree to tree around the player, hidden while perched
            if (b.t >= 1) {
                b.rest -= dt;
                if (b.rest > 0) continue;
                float a = rng_.range(0, PI * 2), r = rng_.range(6, 20);
                b.from = {cam.x + std::cos(a) * r, 0, cam.z + std::sin(a) * r};
                b.from.y = w.height(b.from.x, b.from.z) + b.height;
                float a2 = a + rng_.range(-1.4f, 1.4f) + PI, r2 = rng_.range(5, 18);
                b.to = {cam.x + std::cos(a2) * r2, 0, cam.z + std::sin(a2) * r2};
                b.to.y = w.height(b.to.x, b.to.z) + rng_.range(3, 9);
                b.dur = length(b.to - b.from) / rng_.range(6, 9);
                b.t = 0;
                b.rest = rng_.range(2, 9);
            }
            b.t += dt / std::max(b.dur, 0.3f);
            float k = clampf(b.t, 0.f, 1.f);
            p = lerp(b.from, b.to, k);
            p.y += std::sin(k * PI) * 1.5f - std::fabs(std::sin(k * PI * 4)) * 0.25f;  // bounding flight
            fwd = normalize(Vec3{b.to.x - b.from.x, 0, b.to.z - b.from.z});
            // bounding: wings beat, then fold for a moment
            flap = std::fmod(t * 3.f + b.phase, 1.f) < 0.6f ? std::sin(t * b.flap * PI * 2) * 0.8f : -0.9f;
        }
        if (std::fabs(p.x - cam.x) > 110 || std::fabs(p.z - cam.z) > 110) continue;
        Bird lit = b;
        lit.r = shade(b.r, tint_.x);
        lit.g = shade(b.g, tint_.y);
        lit.b = shade(b.b, tint_.z);
        drawBird(tris, p, fwd, b.span, flap, lit);
    }
    cryTimer_ -= dt;
    if (cryTimer_ <= 0) {
        cryTimer_ = rng_.range(14, 34);
        if ((haveSoarer || haveCrow) && rain < 0.5f) {
            Vec3 src = haveSoarer ? soarerPos : cam + Vec3{rng_.range(-20, 20), 15, rng_.range(-20, 20)};
            float d = length(src - cam);
            ev.cries++;
            ev.cryKind = haveSoarer ? 0 : 1;
            ev.cryGain = clampf(18.f / (d + 6.f), 0.08f, 0.6f);
            ev.cryPan = panFor(cam, yaw, src);
        }
    }

    // ---- night calls: an owl in the trees, frogs on wet ground, bats overhead
    if (nightChance_ > 0.f && night > 0.5f) {
        nightTimer_ -= dt;
        if (nightTimer_ <= 0) {
            nightTimer_ = rng_.range(3, 12) / nightChance_;
            Vec3 src;
            bool ok = false;
            if (wetGround_ && rng_.next() < 0.55f) {
                // frogs: somewhere damp and low, close enough to hear the chorus
                ok = findWater(w, cam, 2, 20, src);
                if (ok) src.y = w.height(src.x, src.z) + 0.2f;
            } else if (hasTrees_ && rng_.next() < 0.7f) {
                // an owl in the canopy above
                ok = findNearGround(w, cam, 8, 26, src);
                if (ok) src.y = w.height(src.x, src.z) + rng_.range(6, 14);
            } else {
                // a bat passing overhead
                src = cam + Vec3{rng_.range(-14, 14), rng_.range(6, 11), rng_.range(-14, 14)};
                ok = true;
            }
            if (ok) {
                float d = length(src - cam);
                ev.cries++;
                ev.cryKind = wetGround_ && rng_.next() < 0.5f ? 8 : (hasTrees_ ? 7 : 9);
                ev.cryGain = clampf(16.f / (d + 5.f), 0.06f, 0.5f);
                ev.cryPan = panFor(cam, yaw, src);
            }
        }
    }

    // ---- butterflies and dragonflies
    for (auto& u : bugs_) {
        if (u.rank > bugDensity) continue;
        float dh = std::hypot(u.home.x - cam.x, u.home.z - cam.z);
        if (dh > 24) {
            // a new home somewhere around the player, over dry grass (or over water for dragonflies);
            // if there's none (no water about), wait a while before looking again
            if ((u.retry -= dt) > 0) continue;
            bool ok = false;
            for (int k = 0; k < 6 && !ok; ++k) {
                float a = rng_.range(0, PI * 2), r = rng_.range(4, 18);
                Vec3 h{cam.x + std::cos(a) * r, 0, cam.z + std::sin(a) * r};
                float level = 0, sd = w.shoreDistance(h.x, h.z, &level);
                if (u.dragonfly ? (sd < 3.f && sd > -6.f) : sd > 1.5f) {
                    h.y = std::max(w.height(h.x, h.z), sd < 0 ? level : -1e9f);
                    u.home = h;
                    ok = true;
                }
            }
            if (!ok) { u.retry = 2.f + rng_.next() * 2.f; continue; }
            u.p = u.prev = u.home;
        }
        float s = t + u.phase;
        Vec3 p;
        if (u.dragonfly) {
            // hover, then dart to a new spot a couple of metres away
            float seg = std::floor(s / 1.6f), f = s / 1.6f - seg;
            auto spot = [&](float n) {
                return u.home + Vec3{std::sin(n * 12.9f) * 2.5f, 0.35f + 0.25f * std::sin(n * 4.1f), std::cos(n * 7.3f) * 2.5f};
            };
            Vec3 a = spot(seg), b = spot(seg + 1);
            float m = smoothstep(0.7f, 0.95f, f);
            p = lerp(a, b, m) + Vec3{0, std::sin(s * 9.f) * 0.02f, 0};
        } else {
            p = u.home + Vec3{std::sin(s * 0.53f) * 1.6f + std::sin(s * 1.37f) * 0.6f,
                              0.55f + 0.4f * std::sin(s * 0.71f) + 0.12f * std::sin(s * 6.1f),
                              std::cos(s * 0.47f) * 1.6f + std::cos(s * 1.21f) * 0.6f};
            p.y = std::max(p.y, w.height(p.x, p.z) + 0.25f);
        }
        Vec3 fwd = p - u.prev;
        fwd.y = 0;
        fwd = length(fwd) > 1e-4f ? normalize(fwd) : Vec3{0, 0, 1};
        u.prev = p;
        Vec3 right = normalize(cross(fwd, kUp));
        if (u.dragonfly) {
            // thin body plus a shimmer of wings
            Vec3 head = p + fwd * 0.035f, tail = p - fwd * 0.05f;
            tri(tris, head, tail + right * 0.005f, tail - right * 0.005f, u.r, u.g, u.b, 255);
            float fl = std::sin(t * 60.f + u.phase) * 0.25f;
            for (int side = -1; side <= 1; side += 2) {
                Vec3 tip = p + (right * (float)side * std::cos(fl) + kUp * std::sin(fl)) * u.span;
                tri(tris, p + fwd * 0.012f, tip, p - fwd * 0.012f, 220, 235, 240, 110);
            }
        } else {
            float fl = std::sin(s * 11.f) * 1.1f + 0.35f;  // wings clap up and open
            for (int side = -1; side <= 1; side += 2) {
                Vec3 out = right * (float)side * std::cos(fl) + kUp * std::sin(fl);
                Vec3 fore = p + out * u.span + fwd * (u.span * 0.6f);
                Vec3 hind = p + out * (u.span * 0.8f) - fwd * (u.span * 0.5f);
                tri(tris, p + fwd * 0.012f, fore, hind, shade(u.r, tint_.x), shade(u.g, tint_.y), shade(u.b, tint_.z), 255);
            }
        }
    }

    // ---- leaves (and redwood needles) spinning down around the player
    for (auto& l : leaves_) {
        if (l.p.x > 1e8f || std::hypot(l.p.x - cam.x, l.p.z - cam.z) > 18) {
            float a = rng_.range(0, PI * 2), r = std::sqrt(rng_.next()) * 15;
            l.p = {cam.x + std::cos(a) * r, 0, cam.z + std::sin(a) * r};
            l.p.y = w.height(l.p.x, l.p.z) + rng_.range(2, 11);
            l.axis = normalize(Vec3{rng_.range(-1, 1), rng_.range(-0.3f, 0.3f), rng_.range(-1, 1)});
            l.spin = rng_.range(2, 6);
            l.size = rng_.range(0.035f, 0.06f);
            l.ground = -1;
            l.sway = rng_.range(0, 10);
            Vec3 c = lerp(leafLo_, leafHi_, rng_.next());
            l.r = u8(c.x * tint_.x); l.g = u8(c.y * tint_.y); l.b = u8(c.z * tint_.z);
        }
        float gy = w.height(l.p.x, l.p.z);
        if (l.ground < 0) {
            l.p.y -= (0.55f + 0.25f * std::sin(t * 1.3f + l.sway)) * dt;
            l.p += (kWind * 0.35f + Vec3{std::sin(t * 1.1f + l.sway) * 0.4f, 0, std::cos(t * 0.9f + l.sway) * 0.3f}) * dt;
            l.angle += l.spin * dt;
            if (l.p.y < gy + 0.02f) { l.p.y = gy + 0.02f; l.ground = 0; }
        } else {
            l.ground += dt;
            if (l.ground > 6) l.p.x = 2e9f;  // gone; respawns next frame
        }
        float fade = l.ground < 0 ? 1.f : clampf(1.f - (l.ground - 4.f) / 2.f, 0.f, 1.f);
        if (fade <= 0) continue;
        // a small diamond rotating about its axis
        Vec3 u = normalize(cross(l.axis, kUp)), v = cross(l.axis, u);
        float ca = std::cos(l.angle), sa = std::sin(l.angle);
        Vec3 e1 = (u * ca + v * sa) * l.size, e2 = (v * ca - u * sa) * (l.size * 0.55f);
        if (l.ground >= 0) { e1 = {l.size, 0, 0}; e2 = {0, 0, l.size * 0.55f}; }
        uint8_t al = u8(fade);
        tri(tris, l.p + e1, l.p + e2, l.p - e1, l.r, l.g, l.b, al);
        tri(tris, l.p - e1, l.p - e2, l.p + e1, l.r, l.g, l.b, al);
    }

    // ---- drifting specks: pollen and seed fluff, sunlit motes, blown snow and sand
    auto wrap = [&](Vec3& p, float half) {
        if (p.x - cam.x > half) p.x -= half * 2; else if (p.x - cam.x < -half) p.x += half * 2;
        if (p.z - cam.z > half) p.z -= half * 2; else if (p.z - cam.z < -half) p.z += half * 2;
    };
    for (auto& s : pollen_) {
        if (s.p.x > 1e8f) s.p = {cam.x + rng_.range(-12, 12), ground + rng_.range(0.3f, 3.f), cam.z + rng_.range(-12, 12)};
        s.p += (kWind * 0.45f + Vec3{std::sin(t * 0.6f + s.phase) * 0.15f, std::sin(t * 0.8f + s.phase * 2.f) * 0.08f, 0}) * dt;
        wrap(s.p, 12);
        float gy = w.height(s.p.x, s.p.z);
        s.p.y = clampf(s.p.y, gy + 0.2f, gy + 3.5f);
        uint8_t a = u8((0.55f + 0.35f * std::sin(t * 1.7f + s.phase)) * bugDensity);
        points.push_back({s.p.x, s.p.y, s.p.z, s.size, pollenR_, pollenG_, pollenB_, a, 0});
    }
    for (auto& s : motes_) {
        if (s.p.x > 1e8f) s.p = {cam.x + rng_.range(-8, 8), ground + rng_.range(0.4f, 4.f), cam.z + rng_.range(-8, 8)};
        s.p += Vec3{std::sin(t * 0.21f + s.phase) * 0.06f, std::sin(t * 0.17f + s.phase * 1.3f) * 0.04f,
                    std::cos(t * 0.19f + s.phase) * 0.06f} * dt * 4.f;
        wrap(s.p, 8);
        float gy = w.height(s.p.x, s.p.z);
        s.p.y = clampf(s.p.y, gy + 0.3f, gy + 4.5f);
        float tw = 0.5f + 0.5f * std::sin(t * 0.9f + s.phase * 4.f);
        uint8_t a = u8(tw * tw * 0.55f * (1.f - rain));
        if (a > 4) points.push_back({s.p.x, s.p.y, s.p.z, s.size, 255, 226, 160, a, 1});
    }
    for (auto& s : drift_) {
        // low streams of snow or sand racing across the ground with the gusts
        float gust = 0.55f + 0.45f * std::sin(t * 0.23f) * std::sin(t * 0.61f + 1.f);
        if (s.p.x > 1e8f) s.p = {cam.x + rng_.range(-14, 14), 0, cam.z + rng_.range(-14, 14)};
        s.p += (kWind * (3.f + 4.f * gust) + Vec3{0, 0, std::sin(t * 2.f + s.phase) * 0.5f}) * dt;
        wrap(s.p, 14);
        float gy = w.height(s.p.x, s.p.z);
        s.p.y = gy + 0.05f + 0.35f * (0.5f + 0.5f * std::sin(t * 3.f + s.phase * 5.f)) * gust;
        uint8_t a = u8((0.25f + 0.35f * gust) * (0.5f + 0.5f * std::sin(t * 1.3f + s.phase)));
        points.push_back({s.p.x, s.p.y, s.p.z, s.size, pollenR_, pollenG_, pollenB_, a, 0});
    }

    // ---- a dust devil wandering across the sand
    if (biome_ == "desert") {
        devilTimer_ -= dt;
        if (devil_.t < 0 && devilTimer_ <= 0) {
            float a = rng_.range(0, PI * 2);
            devil_.p = cam + Vec3{std::cos(a) * rng_.range(14, 30), 0, std::sin(a) * rng_.range(14, 30)};
            devil_.v = normalize(Vec3{rng_.range(-1, 1), 0, rng_.range(-1, 1)}) * rng_.range(1.0f, 2.2f);
            devil_.t = 0;
            devil_.life = rng_.range(10, 18);
        }
        if (devil_.t >= 0) {
            devil_.t += dt;
            devil_.p += devil_.v * dt;
            float life = devil_.t / devil_.life;
            float strength = smoothstep(0.f, 0.15f, life) * (1.f - smoothstep(0.75f, 1.f, life));
            float gy = w.height(devil_.p.x, devil_.p.z);
            for (int i = 0; i < 90; ++i) {
                float k = i / 90.f;
                float h = k * 7.f * strength;
                float a = t * 5.f + i * 2.39996f - h * 0.7f;
                float r = 0.25f + k * 1.6f + 0.15f * std::sin(i * 1.7f);
                Vec3 q = devil_.p + Vec3{std::cos(a) * r + std::sin(t + k * 3.f) * k * 0.6f, gy + h, std::sin(a) * r};
                uint8_t al = u8(strength * (0.42f - 0.32f * k));
                points.push_back({q.x, q.y, q.z, 0.09f + 0.16f * k, 214, 186, 140, al, 0});
            }
            if (devil_.t > devil_.life) {
                devil_.t = -1;
                devilTimer_ = rng_.range(18, 40);
            }
        }
    }

    // ---- fish jumping: an arc out of the water and two splash rings
    if (fishChance_ > 0) {
        fishTimer_ -= dt;
        if (fish_.t < 0 && fishTimer_ <= 0) {
            fishTimer_ = rng_.range(4, 11) / fishChance_;
            Vec3 at;
            if (rain < 0.8f && findWater(w, cam, 4, 26, at)) {
                fish_.a = at;
                fish_.yaw = rng_.range(0, PI * 2);
                fish_.t = 0;
                fish_.len = rng_.range(0.18f, 0.32f);
                rings_[ringNext_] = {at, 0};
                ringNext_ = (ringNext_ + 1) % 4;
                ev.plops++;
                ev.plopGain = clampf(6.f / (length(at - cam) + 3.f), 0.05f, 0.7f) * 0.6f;
                ev.plopPan = panFor(cam, yaw, at);
            }
        }
        if (fish_.t >= 0) {
            const float dur = 0.55f;
            float k = fish_.t / dur;
            Vec3 dir{std::cos(fish_.yaw), 0, std::sin(fish_.yaw)};
            float reach = 0.7f;
            Vec3 p = fish_.a + dir * (reach * k) + Vec3{0, std::sin(k * PI) * 0.42f, 0};
            Vec3 tangent = normalize(dir * reach + Vec3{0, std::cos(k * PI) * PI * 0.42f, 0});
            Vec3 side = normalize(cross(tangent, kUp));
            Vec3 bodyUp = cross(side, tangent);
            Vec3 nose = p + tangent * (fish_.len * 0.5f), tail = p - tangent * (fish_.len * 0.5f);
            Vec3 belly = p - bodyUp * (fish_.len * 0.12f), back = p + bodyUp * (fish_.len * 0.12f);
            tri(tris, nose, back, tail, 150, 160, 165, 255);
            tri(tris, nose, tail, belly, 205, 212, 210, 255);
            tri(tris, tail, tail - tangent * (fish_.len * 0.25f) + bodyUp * (fish_.len * 0.14f),
                tail - tangent * (fish_.len * 0.25f) - bodyUp * (fish_.len * 0.14f), 140, 150, 155, 255);
            fish_.t += dt;
            if (fish_.t > dur) {
                Vec3 land = fish_.a + dir * reach;
                rings_[ringNext_] = {land, 0};
                ringNext_ = (ringNext_ + 1) % 4;
                ev.plops++;
                ev.plopGain = clampf(6.f / (length(land - cam) + 3.f), 0.05f, 0.7f);
                ev.plopPan = panFor(cam, yaw, land);
                fish_.t = -1;
            }
        }
    }
    for (auto& r : rings_) {
        if (r.t < 0) continue;
        r.t += dt;
        if (r.t > 1.4f) { r.t = -1; continue; }
        float rad = 0.08f + r.t * 0.55f;
        uint8_t a = u8((1.f - r.t / 1.4f) * 0.7f);
        for (int i = 0; i < 14; ++i) {
            float ang = i * (PI * 2 / 14);
            points.push_back({r.p.x + std::cos(ang) * rad, r.p.y + 0.02f, r.p.z + std::sin(ang) * rad, 0.05f, 235, 242, 245, a, 0});
        }
        if (r.t < 0.25f)  // the splash itself: droplets thrown up
            for (int i = 0; i < 8; ++i) {
                float ang = i * 0.785f + 0.3f, k = r.t / 0.25f;
                float dr = 0.1f + 0.25f * k;
                points.push_back({r.p.x + std::cos(ang) * dr, r.p.y + std::sin(k * PI) * 0.22f, r.p.z + std::sin(ang) * dr, 0.04f,
                                  240, 245, 250, u8(0.8f * (1 - k)), 0});
            }
    }
}

}  // namespace ash

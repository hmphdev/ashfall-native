#include "worldgen.h"

#include <cmath>
#include <unordered_map>

namespace ash {

namespace {

uint32_t mix32(uint32_t h) {
    h ^= h >> 16; h *= 0x7feb352du;
    h ^= h >> 15; h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}
uint32_t hashCell(uint32_t seed, int grid, int cx, int cz) {
    return mix32(seed ^ mix32((uint32_t)grid * 0x9E3779B1u ^ mix32((uint32_t)cx * 0x85EBCA6Bu ^ mix32((uint32_t)cz * 0xC2B2AE35u))));
}
int64_t cellKey(int grid, int cx, int cz) {
    return ((int64_t)grid << 56) ^ ((int64_t)(uint32_t)cx << 28) ^ (int64_t)(uint32_t)(cz & 0x0FFFFFFF);
}
constexpr float kBigCell = 320.f, kCampCell = 128.f;
float cellSize(int grid) { return grid == 0 ? kBigCell : kCampCell; }

// Stretches 4-octave value noise (which bunches around 0.47) to use most of 0..1.
float stretch(float v, float k = 2.7f) { return clampf((v - 0.47f) * k + 0.5f, 0.f, 1.f); }

std::string makeName(Rng& r, StructureKind k) {
    static const char* a[] = {"Ash", "Bright", "Cold", "Elder", "Fern", "Glen", "Grey", "Hollow", "Iron", "Kings",
                              "Lark", "Mill", "North", "Oak", "Raven", "Red", "Salt", "Silver", "Stone", "Thorn",
                              "West", "Willow", "Wolf", "Amber", "Dun", "Mire", "Hearth", "Pale", "Briar", "Copper"};
    static const char* b[] = {"ford", "wick", "stead", "holm", "by", "ton", "mere", "haven", "fall", "bridge",
                              "gate", "moor", "dale", "crest", "reach", "well", "field", "brook", "hollow", "barrow"};
    std::string n = std::string(a[r.nextU() % (sizeof a / sizeof *a)]) + b[r.nextU() % (sizeof b / sizeof *b)];
    switch (k) {
        case StructureKind::CITY: return n + " " + (r.next() < 0.5f ? "Hold" : "Keep");
        case StructureKind::OUTPOST: return n + " Watch";
        case StructureKind::RUINS: return "Ruins of " + n;
        case StructureKind::OASIS: return n + " Oasis";
        case StructureKind::CAMP: return "a traveller's camp";
        case StructureKind::SHRINE: return "an ember shrine";
        default: return n;
    }
}

}  // namespace

const char* structureKindName(StructureKind k) {
    switch (k) {
        case StructureKind::CAMP: return "camp";
        case StructureKind::VILLAGE: return "village";
        case StructureKind::CITY: return "city";
        case StructureKind::OUTPOST: return "outpost";
        case StructureKind::RUINS: return "ruins";
        case StructureKind::OASIS: return "oasis";
        case StructureKind::SHRINE: return "shrine";
        default: return "";
    }
}

WorldGen::WorldGen(uint32_t seed) : seed_(seed ? seed : 1) {
    Rng r(mix32(seed_ * 2654435761u + 17u));
    for (auto& o : off_) { o[0] = r.range(-4000.f, 4000.f); o[1] = r.range(-4000.f, 4000.f); }
    const auto& all = ash::biomes();
    for (int i = 0; i < (int)all.size(); ++i) {
        switch (all[i].role) {
            case BiomeRole::LOWLAND: lowland_.push_back(i); break;
            case BiomeRole::MOUNTAIN: mountain_.push_back(i); break;
            case BiomeRole::ASH: ash_ = i; break;
            case BiomeRole::OCEAN: ocean_ = i; break;
            case BiomeRole::BEACH: beach_ = i; break;
        }
    }

    // The game starts in a village near the origin: the nearest one in green country if there is one,
    // else any village, else the first dry lowland cell is made into one.
    spawnCell_ = INT64_MIN;
    struct Pick { bool ok = false; int cx = 0, cz = 0; } pick, anyVillage, dry;
    for (int ring = 0; ring <= 10 && !pick.ok; ++ring)
        for (int cz = -ring; cz <= ring; ++cz)
            for (int cx = -ring; cx <= ring; ++cx) {
                if (std::max(std::abs(cx), std::abs(cz)) != ring) continue;
                Structure s = rollCell(0, cx, cz);
                const std::string& id = all[s.biome].id;
                if (s.kind == StructureKind::VILLAGE) {
                    if (!anyVillage.ok) anyVillage = {true, cx, cz};
                    if (!pick.ok && (id == "plains" || id == "forest")) pick = {true, cx, cz};
                }
                if (!dry.ok) {
                    float x = (cx + 0.5f) * kBigCell, z = (cz + 0.5f) * kBigCell;
                    BiomeMix m = biomes(x, z);
                    if (all[m.top()].role == BiomeRole::LOWLAND && raw(x, z, nullptr) > 1.5f) dry = {true, cx, cz};
                }
            }
    Pick at = pick.ok ? pick : anyVillage.ok ? anyVillage : dry;
    spawnCell_ = cellKey(0, at.cx, at.cz);
    spawnVillage_ = rollCell(0, at.cx, at.cz);

    // One ember shrine per ember biome: the nearest empty big cell of that biome at least ~300 m out.
    shrines_.assign(all.size(), Structure{});
    const int scx = (int)std::floor(spawnVillage_.x / kBigCell), scz = (int)std::floor(spawnVillage_.z / kBigCell);
    for (int b = 0; b < (int)all.size(); ++b) {
        if (!all[b].ember) continue;
        bool found = false;
        for (int ring = 1; ring <= 60 && !found; ++ring)
            for (int dz = -ring; dz <= ring && !found; ++dz)
                for (int dx = -ring; dx <= ring && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                    const int cx = scx + dx, cz = scz + dz;
                    const int64_t key = cellKey(0, cx, cz);
                    bool taken = false;
                    for (int64_t k : shrineCells_) taken |= k == key;
                    if (taken || rollCell(0, cx, cz).kind != StructureKind::NONE) continue;
                    Rng rr(hashCell(seed_, 7, cx, cz));
                    for (int t = 0; t < 24; ++t) {
                        float x = (cx + rr.range(0.25f, 0.75f)) * kBigCell, z = (cz + rr.range(0.25f, 0.75f)) * kBigCell;
                        if (biomes(x, z).top() != b) continue;
                        float h = raw(x, z, nullptr);
                        if (h < 1.f) continue;
                        Structure s;
                        s.kind = StructureKind::SHRINE;
                        s.seed = rr.nextU();
                        s.id = key;
                        s.x = x; s.z = z;
                        s.radius = 9.f;
                        s.base = h;
                        s.biome = b;
                        s.ember = b;
                        s.name = "the shrine of the " + all[b].title;
                        shrines_[b] = s;
                        shrineCells_.push_back(key);
                        found = true;
                        break;
                    }
                }
    }
}

float WorldGen::noise(int i, float x, float z, float freq) const {
    return fbm((double)x * freq + off_[i][0], (double)z * freq + off_[i][1]);
}

Climate WorldGen::climate(float x, float z) const {
    Climate c;
    c.temp = stretch(noise(0, x, z, 1.f / 2400.f), 2.1f);
    c.moist = stretch(noise(1, x, z, 1.f / 1800.f));
    c.cont = clampf(stretch(noise(2, x, z, 1.f / 2400.f)) + 0.14f, 0.f, 1.f);
    c.mount = stretch(noise(3, x, z, 1.f / 950.f));
    c.ash = stretch(noise(4, x, z, 1.f / 1300.f), 2.2f);
    return c;
}

BiomeMix WorldGen::biomes(float x, float z) const { return biomes(climate(x, z)); }

BiomeMix WorldGen::biomes(const Climate& c) const {
    const auto& all = ash::biomes();
    float w[32] = {};
    const int n = std::min((int)all.size(), 32);
    // coast: sea, then a strip of beach, then the land proper
    const float land = smoothstep(0.405f, 0.43f, c.cont);
    const float inland = smoothstep(0.445f, 0.47f, c.cont);
    if (ocean_ >= 0) w[ocean_] += 1.f - land;
    if (beach_ >= 0) w[beach_] += land * (1.f - inland);
    float rest = land * inland;
    // the burnt lands where the ash noise peaks
    const float ashK = ash_ >= 0 ? smoothstep(0.86f, 0.9f, c.ash) : 0.f;
    if (ash_ >= 0) w[ash_] += rest * ashK;
    rest *= 1.f - ashK;
    // mountains: the cold ones carry the snow
    const float mtnK = mountain_.empty() ? 0.f : smoothstep(0.655f, 0.7f, c.mount);
    if (!mountain_.empty()) {
        float sum = 0, mw[8] = {};
        for (size_t i = 0; i < mountain_.size() && i < 8; ++i) {
            const Biome& b = all[mountain_[i]];
            float d = (c.temp - b.temp) / 0.12f;
            mw[i] = std::exp(-d * d);
            sum += mw[i];
        }
        for (size_t i = 0; i < mountain_.size() && i < 8; ++i) w[mountain_[i]] += rest * mtnK * mw[i] / std::max(sum, 1e-6f);
    }
    rest *= 1.f - mtnK;
    // lowlands: the nearest climate centre wins, blending over a narrow band where two are equally near
    if (!lowland_.empty()) {
        float d[32], best = 1e9f;
        for (size_t i = 0; i < lowland_.size(); ++i) {
            const Biome& b = all[lowland_[i]];
            float dt = c.temp - b.temp, dm = c.moist - b.moist;
            d[i] = std::sqrt(dt * dt + dm * dm);
            best = std::min(best, d[i]);
        }
        float sum = 0, lw[32];
        for (size_t i = 0; i < lowland_.size(); ++i) {
            lw[i] = std::exp(-(d[i] - best) / 0.012f);
            sum += lw[i];
        }
        for (size_t i = 0; i < lowland_.size(); ++i) w[lowland_[i]] += rest * lw[i] / sum;
    }
    // keep the strongest four
    BiomeMix m;
    for (int k = 0; k < 4; ++k) {
        int bi = -1;
        float bw = 0.004f;
        for (int i = 0; i < n; ++i)
            if (w[i] > bw) { bw = w[i]; bi = i; }
        if (bi < 0) break;
        m.id[m.n] = bi;
        m.w[m.n] = bw;
        m.n++;
        w[bi] = 0;
    }
    if (!m.n) { m.n = 1; m.id[0] = lowland_.empty() ? 0 : lowland_[0]; m.w[0] = 1; }
    float sum = 0;
    for (int i = 0; i < m.n; ++i) sum += m.w[i];
    for (int i = 0; i < m.n; ++i) m.w[i] /= sum;
    return m;
}

float WorldGen::raw(float x, float z, Ground* out) const {
    const auto& all = ash::biomes();
    const Climate c = climate(x, z);
    const BiomeMix m = biomes(c);
    // the shared landform: sea floor rising to the coast, then the land climbing slowly inland
    const float coast = smoothstep(0.30f, 0.43f, c.cont);
    const float inland = smoothstep(0.44f, 0.52f, c.cont);
    float base = lerpf(-18.f, 0.f, coast) + inland * 2.6f + smoothstep(0.5f, 0.9f, c.cont) * 7.f;
    // broad rolling country
    base += (noise(5, x, z, 0.006f) - 0.47f) * 2.f * 6.f * inland;
    float h = base;
    // each biome's own relief (dunes, hills, bumps), blended by weight
    float hills = 0, bumps = 0, lift = 0, riverOk = 0;
    const float n1 = fbm(x * 0.045 + 10 + off_[6][0], z * 0.045 + 10 + off_[6][1]) - 0.5f;
    const float n2 = fbm(x * 0.12 + off_[6][1], z * 0.12 + off_[6][0]) - 0.5f;
    for (int i = 0; i < m.n; ++i) {
        const Biome& b = all[m.id[i]];
        hills += m.w[i] * b.hillAmp * n1;
        bumps += m.w[i] * b.bumpAmp * n2;
        lift += m.w[i] * b.base;
        riverOk += m.w[i] * (b.rivers ? 1.f : 0.f);
    }
    h += hills * (0.35f + 0.65f * inland) + bumps + lift * inland;
    // mountains: ridged noise squared into peaks, rising a little before the biome itself turns
    const float mk = smoothstep(0.52f, 0.74f, c.mount) * smoothstep(0.45f, 0.55f, c.cont);
    if (mk > 0) {
        float r1 = 1.f - std::fabs(noise(7, x, z, 0.0062f) * 2.f - 1.f);
        float r2 = 1.f - std::fabs(noise(5, x, z, 0.019f) * 2.f - 1.f);
        h += mk * (r1 * r1 * 62.f + r2 * r2 * 16.f);
    }
    // rivers: where a slow noise crosses its middle, a channel winds through a shallow valley down to
    // the water level (so the sea level fills it); not in the dry lands, not high in the mountains
    float river = 0;
    const float rk = inland * riverOk * (1.f - smoothstep(0.56f, 0.68f, c.mount));
    if (rk > 0.01f) {
        float rv = std::fabs(noise(3, x + 911.f, z - 377.f, 0.0021f) * 2.f - 1.f);
        float channel = 1.f - smoothstep(0.011f, 0.022f, rv);
        float valley = 1.f - smoothstep(0.022f, 0.085f, rv);
        h = lerpf(h, std::min(h, kSeaLevel + 0.9f), valley * rk);
        h = lerpf(h, kSeaLevel - 1.9f, channel * rk);
        river = channel * rk;
    }
    if (out) {
        out->h = h;
        out->base = base;
        out->river = river;
        out->mix = m;
    }
    return h;
}

Ground WorldGen::ground(float x, float z) const {
    Ground g;
    raw(x, z, &g);
    // flatten under structures
    for (int grid = 0; grid < 2; ++grid) {
        const float cs = cellSize(grid);
        const int cx = (int)std::floor(x / cs), cz = (int)std::floor(z / cs);
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const Structure& s = cellStructure(grid, cx + dx, cz + dz);
                if (s.kind == StructureKind::NONE) continue;
                float d = std::hypot(x - s.x, z - s.z);
                if (d >= s.radius * 1.35f) continue;
                float k = 1.f - smoothstep(s.radius, s.radius * 1.35f, d);
                g.h = lerpf(g.h, s.base, k);
                g.river *= 1.f - k;
            }
    }
    return g;
}

Structure WorldGen::cellStructure(int grid, int cx, int cz) const {
    // each thread keeps its own cache (no locks): structures are pure functions of the cell
    struct Cache { const WorldGen* owner = nullptr; uint32_t seed = 0; std::unordered_map<int64_t, Structure> map; };
    thread_local Cache cache;
    if (cache.owner != this || cache.seed != seed_) {
        cache.map.clear();
        cache.owner = this;
        cache.seed = seed_;
    }
    if (cache.map.size() > 4096) cache.map.clear();
    const int64_t key = cellKey(grid, cx, cz);
    auto it = cache.map.find(key);
    if (it != cache.map.end()) return it->second;
    Structure s = rollCell(grid, cx, cz);
    cache.map.emplace(key, s);
    return s;
}

Structure WorldGen::rollCell(int grid, int cx, int cz) const {
    const auto& all = ash::biomes();
    const int64_t key = cellKey(grid, cx, cz);
    if (grid == 0)
        for (size_t i = 0; i < shrineCells_.size(); ++i)
            if (shrineCells_[i] == key)
                for (const auto& s : shrines_)
                    if (s.id == key) return s;
    const float cs = cellSize(grid);
    Rng rng(hashCell(seed_, grid, cx, cz));
    Structure s;
    s.id = key;
    s.seed = rng.nextU();
    const float margin = grid == 0 ? 75.f : 22.f;
    s.x = cx * cs + margin + rng.next() * (cs - 2 * margin);
    s.z = cz * cs + margin + rng.next() * (cs - 2 * margin);
    const bool forced = grid == 0 && key == spawnCell_;
    const Climate c = climate(s.x, s.z);
    const BiomeMix m = biomes(c);
    s.biome = m.top();
    const Biome& b = all[s.biome];
    const float roll = rng.next();
    StructureKind k = StructureKind::NONE;
    if (grid == 1) {
        if (roll < 0.16f && b.role != BiomeRole::OCEAN) k = StructureKind::CAMP;
    } else if (forced) {
        k = StructureKind::VILLAGE;
    } else {
        switch (b.role) {
            case BiomeRole::MOUNTAIN: if (roll < 0.4f) k = StructureKind::OUTPOST; break;
            case BiomeRole::ASH: if (roll < 0.5f) k = StructureKind::RUINS; break;
            case BiomeRole::LOWLAND:
                if (b.id == "desert") k = roll < 0.35f ? StructureKind::OASIS : StructureKind::NONE;
                else if (roll < 0.1f) k = StructureKind::CITY;
                else if (roll < 0.45f) k = StructureKind::VILLAGE;
                break;
            default: break;
        }
    }
    if (k == StructureKind::NONE) return Structure{};
    switch (k) {
        case StructureKind::CAMP: s.radius = 9.f; break;
        case StructureKind::VILLAGE: s.radius = 32.f; break;
        case StructureKind::CITY: s.radius = 68.f; break;
        case StructureKind::OUTPOST: s.radius = 20.f; break;
        case StructureKind::RUINS: s.radius = 24.f; break;
        case StructureKind::OASIS: s.radius = 22.f; break;
        default: s.radius = 10.f; break;
    }
    // the flat sits at the average height of its ground; nothing is built in (or right above) water
    float sum = raw(s.x, s.z, nullptr), lo = sum;
    int cnt = 1;
    for (int i = 0; i < 8; ++i) {
        float a = i * PI / 4, rr = s.radius * (i % 2 ? 0.6f : 1.f);
        float h = raw(s.x + std::cos(a) * rr, s.z + std::sin(a) * rr, nullptr);
        sum += h;
        lo = std::min(lo, h);
        cnt++;
    }
    s.base = sum / cnt;
    if (!forced && (lo < kSeaLevel + 0.4f || s.base < kSeaLevel + 1.f)) return Structure{};
    s.base = std::max(s.base, kSeaLevel + 1.2f);
    // camps keep clear of the bigger places
    if (grid == 1) {
        const int bx = (int)std::floor(s.x / kBigCell), bz = (int)std::floor(s.z / kBigCell);
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const Structure& o = cellStructure(0, bx + dx, bz + dz);
                if (o.kind != StructureKind::NONE && std::hypot(o.x - s.x, o.z - s.z) < o.radius * 1.35f + s.radius + 25.f)
                    return Structure{};
            }
    }
    s.kind = k;
    s.spawn = forced;
    Rng nr(s.seed);
    s.name = forced ? "Ashfall" : makeName(nr, k);
    return s;
}

void WorldGen::structuresNear(float x, float z, float radius, std::vector<Structure>& out) const {
    for (int grid = 0; grid < 2; ++grid) {
        const float cs = cellSize(grid);
        const int r = (int)std::ceil((radius + 90.f) / cs);
        const int cx = (int)std::floor(x / cs), cz = (int)std::floor(z / cs);
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx) {
                const Structure& s = cellStructure(grid, cx + dx, cz + dz);
                if (s.kind != StructureKind::NONE && std::hypot(s.x - x, s.z - z) < radius + s.radius * 1.35f) out.push_back(s);
            }
    }
}

Vec3 WorldGen::spawn(float* yaw) const {
    const Structure& v = spawnVillage_;
    // stand on the edge of the village, on its south side, looking in
    float x = v.x, z = v.z + v.radius * 0.8f;
    if (yaw) *yaw = 0.f;
    return {x, height(x, z), z};
}

void WorldGen::mapImage(float cx, float cz, float mpp, int size, uint32_t* out) const {
    const auto& all = ash::biomes();
    std::vector<float> hs(size + 1);
    for (int j = 0; j < size; ++j) {
        float prevRow = 0;
        for (int i = 0; i < size; ++i) {
            float x = cx + (i - size / 2) * mpp, z = cz + (j - size / 2) * mpp;
            Ground g = ground(x, z);
            Vec3 col{0, 0, 0};
            for (int k = 0; k < g.mix.n; ++k) col = col + all[g.mix.id[k]].mapColor * g.mix.w[k];
            // hill shading from the slope towards the north-west light
            float hn = i ? prevRow : g.h;
            float shade = clampf(1.f + (g.h - hn) * 0.06f + (g.h - hs[i]) * 0.06f, 0.7f, 1.25f);
            prevRow = g.h;
            hs[i] = g.h;
            col = col * shade * lerpf(0.9f, 1.15f, clampf((g.h - g.base) / 40.f, 0.f, 1.f));
            if (g.h < kSeaLevel) {
                float d = clampf((kSeaLevel - g.h) / 14.f, 0.f, 1.f);
                col = lerp(Vec3{0.32f, 0.62f, 0.78f}, Vec3{0.1f, 0.25f, 0.48f}, d);
            }
            auto byte = [](float v) { return (uint32_t)std::lround(clampf(v, 0.f, 1.f) * 255.f); };
            out[j * size + i] = 0xff000000u | byte(col.x) << 16 | byte(col.y) << 8 | byte(col.z);
        }
    }
}

}  // namespace ash

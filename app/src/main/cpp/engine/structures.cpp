#include "structures.h"

#include <array>
#include <cstring>

#include "build_util.h"
#include "world.h"

namespace ash {

// ---------------------------------------------------------------- the cast

namespace {
// Which roles each character model was made for (words matched against a piece's role). Models not
// listed here can be anyone.
struct CastEntry { const char* mesh; const char* roles; };
const CastEntry kCast[] = {
    {"mara", "keeper elder innkeeper herbalist healer"},
    {"pip", "child apprentice farmer kid"},
    {"sael", "traveller hunter herbalist merchant scout"},
    {"kai", "student scholar apprentice scribe"},
    {"rook", "mercenary hunter watchman"},
    {"tobin", "guard watchman soldier gate"},
    {"corvin", "captain guard soldier commander"},
    {"dorrin", "merchant trader shopkeeper"},
    {"bram", "blacksmith smith miller"},
    {"lucan", "noble lord"},
    {"hobb", "farmer miller weaver"},
    {"osric", "fisher fisherman elder ferryman"},
    {"odile", "innkeeper baker cook"},
    {"ysolde", "priest priestess pilgrim"},
    {"ines", "scholar scribe librarian"},
    {"lyra", "bard wandering minstrel"},
    {"tamsin", "hunter scout traveller"},
    {"brigid", "healer herbalist"},
    {"nell", "street kid child"},
    {"mika", "traveller merchant herbalist"},
    {"ren", "scout hunter traveller"},
    {"yuki", "healer herbalist pilgrim"},
    {"sora", "traveller hunter scout"},
};
}  // namespace

bool characterSuits(const std::string& mesh, const std::string& role) {
    for (const auto& e : kCast) {
        if (mesh != e.mesh) continue;
        // any word of the role appearing in the model's list
        const char* r = role.c_str();
        while (*r) {
            while (*r == ' ') ++r;
            const char* w = r;
            while (*r && *r != ' ') ++r;
            if (r - w >= 3) {
                std::string word(w, r - w);
                if (std::strstr(e.roles, word.c_str())) return true;
            }
        }
        return false;
    }
    return false;
}

// ---------------------------------------------------------------- layouts

namespace {

const float kRots[4] = {0, PI / 2, PI, -PI / 2};
const uint32_t kHeraldry[] = {0xb23a30, 0x2f5fa8, 0x3f8a52, 0x7a3f8f, 0xc08a28, 0x2f8a8a};
const uint32_t kAwnings[] = {0xb04030, 0x2f6f8f, 0xd0a030, 0x4a8a4a, 0x8a4a8a, 0xc86a30};

struct Rect { float x0, x1, z0, z1; };
struct P2 { float x, z; };

float segDist(float px, float pz, float ax, float az, float bx, float bz) {
    float dx = bx - ax, dz = bz - az, l2 = dx * dx + dz * dz;
    float t = l2 > 1e-6f ? clampf(((px - ax) * dx + (pz - az) * dz) / l2, 0.f, 1.f) : 0.f;
    return std::hypot(px - (ax + dx * t), pz - (az + dz * t));
}

// Colours and building style for a place, from its biome.
struct Theme {
    int mode = 0;  // 0 timber and plaster, 1 the same under snow, 2 sandstone and flat roofs
    int houseStyle = 0;  // optional regional model: 5 marsh stilt house, 6 savanna reed house
    std::vector<uint32_t> plaster, roofs;
    uint32_t heraldry = 0xb23a30;
};

Theme makeTheme(const Structure& s, Rng& rng) {
    Theme t;
    const std::string& id = biomes()[s.biome].id;
    t.heraldry = kHeraldry[rng.nextU() % 6];
    if (id == "swamp" || id == "jungle" || id == "beach") {
        t.houseStyle = 5;
    } else if (id == "savanna" || id == "desert" || id == "wastes" || id == "badlands") {
        t.houseStyle = 6;
    }
    if (id == "desert" || id == "wastes" || id == "beach" || id == "badlands") {
        t.mode = 2;
        if (id == "badlands") t.plaster = {0xd88860, 0xe0a070, 0xc87850, 0xe8b080, 0xd09070};
        else t.plaster = {0xe8c898, 0xdcb888, 0xf0d8a8, 0xd8a878, 0xe8d0b0, 0xe0b890};
        t.roofs = {0xe8c898};
    } else if (id == "snowfields" || id == "snowy_mountains") {
        t.mode = 1;
        t.plaster = {0xf0ece4, 0xe6e8ec, 0xe8e0d4, 0xe2e4e0};
        t.roofs = {0xa8b4c8, 0x98a4b8, 0xb4a8a0};
    } else {
        t.plaster = {0xfff4e6, 0xf6e6cf, 0xefdcc0, 0xf2d6bd, 0xe4e0d4, 0xf8eede};
        if (id == "savanna") t.roofs = {0xe0c880, 0xd8b870, 0xc8a860};
        else if (id == "cherry") t.roofs = {0xf0b0c0, 0xe8a0b8, 0xf4c0c8};
        else if (id == "swamp") t.roofs = {0x90a888, 0x88a090, 0x98a880};
        else if (id == "jungle") t.roofs = {0x88b070, 0xa0c080, 0x90b878};
        else
            switch (rng.nextU() % 3) {
                case 0: t.roofs = {0xe8e0d8, 0xd8d8e0, 0xcfd2dc}; break;
                case 1: t.roofs = {0xe8a088, 0xdc8c70, 0xe8b09a}; break;
                default: t.roofs = {0xb8c0a0, 0xd0b890, 0xc4a890}; break;
            }
    }
    return t;
}

struct HouseSpec {
    float w = 4.4f, d = 4.9f, h = 2.8f, roofH = 1.75f;
    uint32_t col = 0, col2 = 0;
    bool lit = true, chimney = true;
    int style = 0;
};

struct Layout {
    const Structure& s;
    std::vector<Piece>& out;
    Rng rng;
    Theme th;
    std::vector<Rect> taken;           // local-space footprints already used
    struct RoadPt { float x, z, half; };
    std::vector<RoadPt> roadPts;       // samples along every street (keeps houses off them)
    std::vector<P2> poly;              // the city wall, local space (empty: a round clearing of radius s.radius)
    int people = 0, maxPeople = 7;

    // ---- pieces
    Piece& add(Piece::Type t, float lx, float lz, float rot = 0) {
        Piece p;
        p.type = t;
        p.x = s.x + lx;
        p.z = s.z + lz;
        p.rot = rot;
        out.push_back(p);
        return out.back();
    }
    Piece& prop(const char* name, float lx, float lz, float rot, float scale = 0.f, float collide = 0.8f) {
        Piece& p = add(Piece::PROP, lx, lz, rot);
        p.name = name;
        p.a = scale;
        p.b = collide;
        return p;
    }
    void lamp(float lx, float lz) { add(Piece::LANTERN, lx, lz); }
    void banner(float lx, float lz, float rot, uint32_t color, float poleH = 4.4f) {
        Piece& p = add(Piece::BANNER, lx, lz, rot);
        p.a = poleH; p.b = 1.1f; p.c = 2.1f; p.color = color;
    }
    void block(const char* kind, float lx, float lz, float rot, float w, float h, float d, uint32_t color = 0, float lift = 0) {
        Piece& p = add(Piece::BLOCK, lx, lz, rot);
        p.name = kind; p.a = w; p.b = h; p.c = d; p.d = lift; p.color = color;
    }
    void fence(float ax, float az, float bx, float bz) {
        Piece& p = add(Piece::FENCE, ax, az);
        p.a = s.x + bx;
        p.b = s.z + bz;
    }
    void person(float lx, float lz, float rot, const char* role, const char* mesh = "") {
        if (people >= maxPeople) return;
        Piece& p = add(Piece::PERSON, lx, lz, rot);
        p.role = role;
        p.name = mesh;
        people++;
    }
    static float faceTo(float x, float z, float tx, float tz) { return std::atan2(tx - x, tz - z); }

    // ---- space
    bool inside(float x, float z, float margin) const {
        if (poly.empty()) return std::hypot(x, z) < s.radius - margin;
        bool in = false;
        const size_t n = poly.size();
        for (size_t i = 0, j = n - 1; i < n; j = i++) {
            const P2 &a = poly[i], &b = poly[j];
            if ((a.z > z) != (b.z > z) && x < (b.x - a.x) * (z - a.z) / (b.z - a.z) + a.x) in = !in;
        }
        if (!in) return false;
        if (margin > 0)
            for (size_t i = 0; i < n; ++i)
                if (segDist(x, z, poly[i].x, poly[i].z, poly[(i + 1) % n].x, poly[(i + 1) % n].z) < margin) return false;
        return true;
    }
    bool freeRect(const Rect& r, float gap = 0.4f, float edge = 3.f) const {
        const float xs[3] = {r.x0, (r.x0 + r.x1) * 0.5f, r.x1}, zs[3] = {r.z0, (r.z0 + r.z1) * 0.5f, r.z1};
        for (float x : xs)
            for (float z : zs)
                if (!inside(x, z, edge)) return false;
        for (const Rect& t : taken)
            if (r.x0 - gap < t.x1 && r.x1 + gap > t.x0 && r.z0 - gap < t.z1 && r.z1 + gap > t.z0) return false;
        for (const RoadPt& p : roadPts)
            if (p.x > r.x0 - p.half - 0.4f && p.x < r.x1 + p.half + 0.4f && p.z > r.z0 - p.half - 0.4f && p.z < r.z1 + p.half + 0.4f)
                return false;
        return true;
    }
    bool claim(float cx, float cz, float hx, float hz, float gap = 0.4f, float edge = 3.f) {
        Rect r{cx - hx, cx + hx, cz - hz, cz + hz};
        if (!freeRect(r, gap, edge)) return false;
        taken.push_back(r);
        return true;
    }
    void reserve(float cx, float cz, float hx, float hz) { taken.push_back({cx - hx, cx + hx, cz - hz, cz + hz}); }

    // ---- streets
    void street(float ax, float az, float bx, float bz, float half = 1.6f, bool cobbles = false) {
        float len = std::hypot(bx - ax, bz - az);
        int n = std::max(1, (int)std::ceil(len / 8.f));
        for (int i = 0; i < n; ++i) {
            float t0 = (float)i / n, t1 = (float)(i + 1) / n;
            Piece& p = add(Piece::STREET, lerpf(ax, bx, t0), lerpf(az, bz, t0));
            p.a = s.x + lerpf(ax, bx, t1);
            p.b = s.z + lerpf(az, bz, t1);
            p.c = half;
            p.d = len * t0;  // continuous dirt UV phase across the 8 m streaming pieces
            p.flag = cobbles;
        }
    }
    void clearance(float ax, float az, float bx, float bz, float half) {
        float len = std::hypot(bx - ax, bz - az);
        int n = std::max(1, (int)std::ceil(len / 0.8f));
        for (int i = 0; i <= n; ++i) roadPts.push_back({lerpf(ax, bx, (float)i / n), lerpf(az, bz, (float)i / n), half});
    }
    void road(float ax, float az, float bx, float bz, float half = 1.7f, bool cobbles = false) {
        street(ax, az, bx, bz, half, cobbles);
        clearance(ax, az, bx, bz, half);
    }
    void wall(float ax, float az, float bx, float bz, float h, float thick, bool landmark) {
        float len = std::hypot(bx - ax, bz - az);
        int n = std::max(1, (int)std::ceil(len / 10.f));
        for (int i = 0; i < n; ++i) {
            float t0 = (float)i / n, t1 = (float)(i + 1) / n;
            Piece& p = add(Piece::WALL, lerpf(ax, bx, t0), lerpf(az, bz, t0));
            p.a = s.x + lerpf(ax, bx, t1);
            p.b = s.z + lerpf(az, bz, t1);
            p.c = h;
            p.d = thick;
            p.flag = true;
            p.landmark = landmark;
        }
    }
    // an axis aligned fence run, split into short pieces
    void fenceRun(float ax, float az, float bx, float bz) {
        float len = std::hypot(bx - ax, bz - az);
        int n = std::max(1, (int)std::ceil(len / 6.f));
        for (int i = 0; i < n; ++i)
            fence(lerpf(ax, bx, (float)i / n), lerpf(az, bz, (float)i / n), lerpf(ax, bx, (float)(i + 1) / n),
                  lerpf(az, bz, (float)(i + 1) / n));
    }

    // ---- houses
    HouseSpec spec(bool tall, bool big) {
        HouseSpec sp;
        const bool adobe = th.mode == 2;
        sp.w = big ? rng.range(5.4f, 6.4f) : tall ? rng.range(4.2f, 5.2f) : rng.range(3.9f, 4.9f);
        sp.d = big ? rng.range(5.4f, 6.2f) : rng.range(4.4f, 5.6f);
        sp.h = tall ? rng.range(5.0f, 5.5f) : rng.range(2.5f, 2.9f);
        sp.roofH = tall ? rng.range(2.1f, 2.9f) : rng.range(1.5f, 1.95f);
        sp.col = th.plaster[rng.nextU() % th.plaster.size()];
        sp.col2 = th.roofs[rng.nextU() % th.roofs.size()];
        sp.lit = rng.next() < 0.65f;
        sp.chimney = rng.next() < 0.55f;
        sp.style = th.houseStyle && rng.next() < 0.82f ? th.houseStyle : th.mode;
        if (th.houseStyle == 0 && big && rng.next() < 0.25f) sp.style = 4;
        if (adobe) { sp.roofH = 0.f; if (tall) sp.h = 4.6f; }
        return sp;
    }
    // Footprint half extents (world axes) of a house with its door towards `side`, roof and steps included.
    static void houseExtent(const HouseSpec& sp, int side, float& ex, float& ez) {
        const bool swap = side & 1;
        ex = (swap ? sp.d : sp.w) / 2 + 0.4f;
        ez = (swap ? sp.w : sp.d) / 2 + 0.4f;
    }
    int placeHouse(float cx, float cz, int side, const HouseSpec& sp, float gap = 0.3f, float edge = 3.5f) {
        float ex, ez;
        houseExtent(sp, side, ex, ez);
        if (!claim(cx, cz, ex, ez, gap, edge)) return -1;
        Piece& p = add(Piece::HOUSE, cx, cz, kRots[side & 3]);
        p.a = sp.w; p.b = sp.d; p.c = sp.h; p.d = sp.roofH;
        p.lit = sp.lit; p.flag = sp.chimney;
        p.color = sp.col; p.color2 = sp.col2;
        p.style = sp.style;
        return (int)out.size() - 1;
    }
    // In front of a placed house, `dist` metres from its door (local space).
    void doorFront(int idx, float dist, float& lx, float& lz) const {
        const Piece& p = out[idx];
        lx = p.x - s.x + std::sin(p.rot) * (p.b / 2 + dist);
        lz = p.z - s.z + std::cos(p.rot) * (p.b / 2 + dist);
    }
    // Houses along a street, doors towards it. `want`: only the side facing that direction (0, 0 = both sides).
    // `prime`: the grander, taller houses of a main street. Returns how many went up.
    int lineHouses(float ax, float az, float bx, float bz, float half, float wantX, float wantZ, float skip, float tallP,
                   float verge = 0.8f, float bigP = 0.f, float edge = 2.8f) {
        const float len = std::hypot(bx - ax, bz - az);
        if (len < 4.f) return 0;
        const float tx = (bx - ax) / len, tz = (bz - az) / len;
        int made = 0;
        for (int sd = -1; sd <= 1; sd += 2) {
            const float nx = -tz * sd, nz = tx * sd;
            if ((wantX != 0 || wantZ != 0) && nx * wantX + nz * wantZ <= 0) continue;
            float u = 1.5f + rng.range(0.f, 2.f);
            int guard = 0;
            while (u < len - 2.f && guard++ < 60) {
                if (rng.next() < skip) { u += rng.range(3.f, 5.f); continue; }
                const bool big = rng.next() < bigP;
                HouseSpec sp = spec(big ? true : rng.next() < tallP, big);
                const float fx = -nx, fz = -nz;
                const int side = std::fabs(fx) > std::fabs(fz) ? (fx > 0 ? 1 : 3) : (fz > 0 ? 0 : 2);
                float ex, ez;
                houseExtent(sp, side, ex, ez);
                const float support = std::fabs(nx) * ex + std::fabs(nz) * ez;
                const float adv = std::fabs(tx) * 2 * ex + std::fabs(tz) * 2 * ez;
                const float uc = u + adv * 0.5f;
                const float cx = ax + tx * uc + nx * (half + verge + support), cz = az + tz * uc + nz * (half + verge + support);
                if (placeHouse(cx, cz, side, sp, 0.25f, edge) >= 0) {
                    made++;
                    u += adv + rng.range(-0.1f, 1.0f);
                } else {
                    u += 2.2f;
                }
            }
        }
        return made;
    }
};

const char* kVillageRoles[] = {"farmer", "innkeeper", "blacksmith", "herbalist", "hunter", "elder", "child",
                               "apprentice", "merchant", "fisher", "weaver", "miller"};
const char* kCityRoles[] = {"merchant", "scholar", "noble", "bard", "baker", "street kid", "healer", "scribe",
                            "merchant", "noble", "street kid", "baker"};
const char* kCampRoles[] = {"traveller", "hunter", "merchant", "pilgrim", "scout", "wandering bard"};

// ---------------------------------------------------------------- villages

// Fenced farm fields around the rim.
void farms(Layout& L, int count) {
    const float R = L.s.radius;
    static const char* crops[] = {"wheat", "greens", "soil", "pumpkin", "wheat"};
    int made = 0;
    for (int t = 0; t < 40 && made < count; ++t) {
        float a = L.rng.range(0.f, 2 * PI), r = L.rng.range(R * 0.42f, R * 0.62f);
        float w = L.rng.range(8.f, 11.f), d = L.rng.range(6.5f, 8.5f);
        if (L.rng.next() < 0.5f) std::swap(w, d);
        float cx = std::cos(a) * r, cz = std::sin(a) * r;
        if (!L.claim(cx, cz, w / 2 + 1.5f, d / 2 + 1.5f, 0.8f, 0.5f)) continue;
        Piece& f = L.add(Piece::FIELD, cx, cz);
        f.a = w; f.b = d;
        f.name = crops[L.rng.nextU() % 5];
        f.flag = L.rng.next() < 0.6f;
        // the fence, with a gate gap on the side facing the middle of the village
        const float x0 = cx - w / 2 - 0.9f, x1 = cx + w / 2 + 0.9f, z0 = cz - d / 2 - 0.9f, z1 = cz + d / 2 + 0.9f;
        const bool gapOnX = std::fabs(cx) > std::fabs(cz);  // gap on the west/east side
        const float gx = cx > 0 ? x0 : x1, gz = cz > 0 ? z0 : z1;
        if (gapOnX) {
            L.fenceRun(x0, z0, x1, z0); L.fenceRun(x0, z1, x1, z1);
            const float xf = gx;
            L.fenceRun(xf, z0, xf, cz - 1.3f); L.fenceRun(xf, cz + 1.3f, xf, z1);
            const float xo = cx > 0 ? x1 : x0;
            L.fenceRun(xo, z0, xo, z1);
        } else {
            L.fenceRun(x0, z0, x0, z1); L.fenceRun(x1, z0, x1, z1);
            const float zf = gz;
            L.fenceRun(x0, zf, cx - 1.3f, zf); L.fenceRun(cx + 1.3f, zf, x1, zf);
            const float zo = cz > 0 ? z1 : z0;
            L.fenceRun(x0, zo, x1, zo);
        }
        if (L.rng.next() < 0.55f) L.person(cx + L.rng.range(-1.f, 1.f), cz + L.rng.range(-1.f, 1.f), L.rng.range(-PI, PI), "farmer");
        made++;
    }
}

void heartOf(Layout& L, float hx, float hz, bool well) {
    L.reserve(hx, hz, 2.6f, 2.6f);
    if (well) {
        L.add(Piece::WELL, hx, hz, L.rng.range(0, PI));
        L.lamp(hx - 3.2f, hz + 1.6f);
        L.prop("bench", hx + 3.0f, hz - 1.2f, -PI / 2 + 0.2f, 0.f, 0.5f);
        L.prop("bucket", hx + 1.6f, hz + 1.1f, 0.5f, 0.f, 0.3f);
    } else {
        L.add(Piece::FIRE, hx, hz).a = 1.3f;
        L.prop("log", hx + 2.3f, hz + 0.4f, 0.4f, 0.75f, 0.4f);
        L.prop("log", hx - 1.9f, hz - 1.7f, 2.2f, 0.75f, 0.4f);
        L.prop("bench", hx - 2.6f, hz + 1.5f, 0.6f, 0.f, 0.5f);
    }
}

void village(Layout& L) {
    const Structure& s = L.s;
    const float R = s.radius;
    Rng& rng = L.rng;
    const int style = s.spawn ? 0 : (int)(rng.nextU() % 4);
    const bool adobe = L.th.mode == 2;
    float hx = 0, hz = 0;  // the heart: well or fire
    bool well = rng.next() < 0.55f;
    struct Run { float ax, az, bx, bz, wx, wz; };
    std::vector<Run> runs;  // where houses go

    if (style == 0) {  // crossroads
        const float e = R * 0.95f;
        L.road(0, -e, 0, e, 1.7f);
        L.road(-e, 0, e, 0, 1.7f);
        runs = {{0, 0, 0, -e, 0, 0}, {0, 0, 0, e, 0, 0}, {0, 0, e, 0, 0, 0}, {0, 0, -e, 0, 0, 0}};
        hx = rng.next() < 0.5f ? 5.f : -5.f; hz = rng.next() < 0.5f ? 5.f : -5.f;
        if (s.spawn) { hx = -4.5f; hz = -4.5f; }
    } else if (style == 1) {  // a winding main street with one lane off it
        const bool vertical = rng.next() < 0.5f;
        const float A = rng.range(3.5f, 6.f), k = rng.range(0.07f, 0.1f), ph = rng.range(0, 6.28f), e = R * 0.95f;
        auto pt = [&](float u, float& x, float& z) {
            float lat = A * std::sin(u * k + ph);
            if (vertical) { x = lat; z = u; } else { x = u; z = lat; }
        };
        float px, pz;
        pt(-e, px, pz);
        for (float u = -e + 5.f; u <= e + 0.1f; u += 5.f) {
            float x, z;
            pt(u, x, z);
            L.road(px, pz, x, z, 1.7f);
            runs.push_back({px, pz, x, z, 0, 0});
            px = x; pz = z;
        }
        // a lane off to one side
        const float u0 = rng.range(-10.f, 10.f), side = rng.next() < 0.5f ? 1.f : -1.f;
        float lx, lz;
        pt(u0, lx, lz);
        const float len = rng.range(16.f, 20.f);
        const float ex2 = vertical ? lx + side * len : lx, ez2 = vertical ? lz : lz + side * len;
        L.road(lx, lz, ex2, ez2, 1.3f);
        runs.push_back({lx, lz, ex2, ez2, 0, 0});
        // the heart across the street from the lane
        float cx, cz;
        pt(rng.range(-8.f, 8.f), cx, cz);
        hx = vertical ? cx - side * 8.5f : cx;
        hz = vertical ? cz : cz - side * 8.5f;
    } else if (style == 2) {  // a Y
        const float th0 = rng.range(0, 6.28f);
        const float jx = rng.range(-4.f, 4.f), jz = rng.range(-4.f, 4.f);
        for (int i = 0; i < 3; ++i) {
            float a = th0 + i * 2.09f + rng.range(-0.25f, 0.25f);
            float len = R * 0.9f - std::hypot(jx, jz) * 0.5f;
            float ex = jx + std::cos(a) * len, ez = jz + std::sin(a) * len;
            L.road(jx, jz, ex, ez, 1.7f);
            runs.push_back({jx, jz, ex, ez, 0, 0});
            if (i == 0) { hx = jx + std::cos(a + 1.05f) * 9.f; hz = jz + std::sin(a + 1.05f) * 9.f; }
        }
    } else {  // a ring road around a green
        const float rr = 11.5f;
        for (int i = 0; i < 12; ++i) {
            float a0 = i * PI / 6, a1 = (i + 1) * PI / 6;
            float ax = std::cos(a0) * rr, az = std::sin(a0) * rr, bx = std::cos(a1) * rr, bz = std::sin(a1) * rr;
            L.road(ax, az, bx, bz, 1.5f);
            float am = (a0 + a1) / 2;
            runs.push_back({ax, az, bx, bz, std::cos(am), std::sin(am)});
        }
        const int n = 2 + (int)(rng.nextU() % 2);
        const float a0 = rng.range(0, 6.28f);
        for (int i = 0; i < n; ++i) {
            float a = a0 + i * (6.28f / n) + rng.range(-0.3f, 0.3f);
            float ex = std::cos(a) * R * 0.95f, ez = std::sin(a) * R * 0.95f;
            L.road(std::cos(a) * rr, std::sin(a) * rr, ex, ez, 1.7f);
            runs.push_back({std::cos(a) * (rr + 1.5f), std::sin(a) * (rr + 1.5f), ex, ez, 0, 0});
        }
        hx = hz = 0;
        well = true;
        // the green: a well in the middle and a fire off to one side
        L.add(Piece::FIRE, 4.3f, 3.f).a = 1.2f;
        L.prop("bench", 6.3f, 3.2f, -PI / 2, 0.f, 0.5f);
        L.prop("log", 4.f, 5.4f, 1.8f, 0.75f, 0.4f);
        L.reserve(5.f, 4.f, 3.f, 3.f);
    }

    // the heart
    if (s.spawn) {
        L.reserve(hx, hz, 3.f, 3.f);
        L.add(Piece::FIRE, -4.5f, -4.5f).a = 1.5f;
        L.person(-2.6f, -3.3f, -2.2f, "keeper of the Ashfall fire", "mara");
        L.prop("bench", -6.8f, -2.9f, 0.25f, 0.f, 0.5f);
        L.lamp(3.4f, 3.2f);
        L.add(Piece::WELL, 6.4f, 5.6f);
        L.reserve(6.4f, 5.6f, 1.6f, 1.6f);
    } else {
        heartOf(L, hx, hz, well);
    }

    // the inn: the biggest house, on the heart
    int inn = -1;
    {
        const int first = (int)(rng.nextU() % 8);
        for (int k = 0; k < 8 && inn < 0; ++k) {
            const float a = (first + k) * PI / 4;
            const float dx = std::cos(a), dz = std::sin(a);
            const int side = std::fabs(dx) > std::fabs(dz) ? (dx > 0 ? 3 : 1) : (dz > 0 ? 2 : 0);  // door towards the heart
            for (float dist : {9.f, 10.5f, 12.f}) {
                HouseSpec sp = L.spec(rng.next() < 0.5f, true);
                inn = L.placeHouse(hx + dx * dist, hz + dz * dist, side, sp, 0.4f, 1.5f);
                if (inn >= 0) { L.out[inn].lit = true; L.out[inn].flag = true; break; }
            }
        }
    }
    if (inn >= 0) {
        float fx, fz;
        L.doorFront(inn, 1.6f, fx, fz);
        L.person(fx, fz, L.out[inn].rot, "innkeeper");
        // a sign on a post and a lantern at the door
        float sx, sz;
        L.doorFront(inn, 1.4f, sx, sz);
        const float rt = L.out[inn].rot;
        L.lamp(sx + std::cos(rt) * 2.1f, sz - std::sin(rt) * 2.1f);
    }

    // fields
    farms(L, adobe ? 1 : L.th.mode == 1 ? 1 + (int)(rng.nextU() % 2) : 1 + (int)(rng.nextU() % 3));

    // houses along the streets
    int houses = 0;
    for (const Run& r : runs) houses += L.lineHouses(r.ax, r.az, r.bx, r.bz, 1.7f, r.wx, r.wz, 0.22f, 0.12f, 1.3f, 0.f, 1.0f);

    // yard things beside the houses, and someone out front of a few
    const char* props[] = {"prop_barrel", "crate", "bucket", "basket"};  // prop_barrel: the wooden one (props.py); "barrel" is a blue steel oil drum
    std::vector<int> idx;
    for (size_t i = 0; i < L.out.size(); ++i)
        if (L.out[i].type == Piece::HOUSE) idx.push_back((int)i);
    int smith = -1;
    for (int i : idx) {
        const Piece h = L.out[i];  // a copy: add() may reallocate
        const float lx = h.x - s.x, lz = h.z - s.z;
        const float sx = std::cos(h.rot), sz = -std::sin(h.rot);  // along the front of the house
        const float side = rng.next() < 0.5f ? 1.f : -1.f;
        const float yw = h.a / 2 + 1.4f;
        const float px = lx + sx * side * yw, pz = lz + sz * side * yw;
        const float r = rng.next();
        if (r < 0.45f && L.claim(px, pz, 0.7f, 0.7f, 0.1f, 1.f)) {
            if (r < 0.15f) L.add(Piece::WOODPILE, px, pz, h.rot + PI / 2);
            else L.prop(props[rng.nextU() % 4], px, pz, rng.range(0, 6), 0.f, 0.8f);
        }
        if (smith < 0 && i != inn && rng.next() < 0.25f) smith = i;
    }
    if (smith >= 0) {  // the smithy: a fire and an anvil out front
        const Piece h = L.out[smith];
        float fx, fz;
        L.doorFront(smith, 2.6f, fx, fz);
        const float sx = std::cos(h.rot), sz = -std::sin(h.rot);
        if (L.claim(fx + sx * 2.f, fz + sz * 2.f, 1.1f, 1.1f, 0.1f, 1.f)) {
            L.add(Piece::FIRE, fx + sx * 2.f, fz + sz * 2.f).a = 0.9f;
            L.block("stone", fx - sx * 0.2f, fz - sz * 0.2f, h.rot, 0.7f, 0.75f, 0.45f, 0x6a6a70);
            L.person(fx + sx * 0.9f, fz + sz * 0.9f, h.rot + PI, "blacksmith");
        }
    }
    // folk standing out front
    for (int tries = 0; tries < (int)idx.size() && L.people < L.maxPeople; ++tries) {
        int i = idx[rng.nextU() % idx.size()];
        if (i == inn || rng.next() > 0.35f) continue;
        float fx, fz;
        L.doorFront(i, 1.9f, fx, fz);
        L.person(fx + rng.range(-0.3f, 0.3f), fz + rng.range(-0.3f, 0.3f), L.out[i].rot + rng.range(-0.4f, 0.4f),
                 kVillageRoles[rng.nextU() % 12]);
    }
    if (!s.spawn && !(style == 3)) {  // a lantern where each street leaves
        for (const Run& r : runs) if (std::hypot(r.bx, r.bz) > R * 0.7f) { L.lamp(r.bx * 0.82f + 2.4f, r.bz * 0.82f); break; }
    }
    (void)houses;
}

// ---------------------------------------------------------------- cities

struct GateInfo {
    int dir = 0;       // 0 north (-z), 1 east, 2 south, 3 west
    float x = 0, z = 0;
    int edge = 0;
    float rot = 0;
};

// Where a ray from the centre leaves the wall polygon.
bool rayHit(const std::vector<P2>& poly, float dx, float dz, float& hx, float& hz, int& edge) {
    float best = 1e9f;
    const size_t n = poly.size();
    for (size_t i = 0; i < n; ++i) {
        const P2 &a = poly[i], &b = poly[(i + 1) % n];
        const float ex = b.x - a.x, ez = b.z - a.z;
        const float den = dx * ez - dz * ex;
        if (std::fabs(den) < 1e-6f) continue;
        const float t = (a.x * ez - a.z * ex) / den, u = (a.x * dz - a.z * dx) / den;
        if (t > 0 && u >= 0 && u <= 1 && t < best) { best = t; edge = (int)i; }
    }
    if (best > 1e8f) return false;
    hx = dx * best; hz = dz * best;
    return true;
}

void city(Layout& L) {
    const Structure& s = L.s;
    Rng& rng = L.rng;
    const float R = s.radius;
    L.maxPeople = 14;
    const uint32_t hue = L.th.heraldry;
    const float PIL = 3.3f;  // corner tower radius

    // ---- the wall
    const int shape = (int)(rng.nextU() % 3);
    std::vector<P2>& poly = L.poly;
    if (shape == 0) {  // a rectangle
        const float hx = R * rng.range(0.66f, 0.72f), hz = R * rng.range(0.62f, 0.72f);
        poly = {{-hx, -hz}, {hx, -hz}, {hx, hz}, {-hx, hz}};
    } else if (shape == 1) {  // an octagon
        const float rv = R - 3.5f;
        for (int i = 0; i < 8; ++i) {
            float a = (i + 0.5f) * PI / 4;
            poly.push_back({std::sin(a) * rv, -std::cos(a) * rv});
        }
    } else {  // an irregular ring
        const float rv = R - 3.5f;
        for (int q = 0; q < 4; ++q) {
            const int n = 2 + (int)(rng.nextU() % 2);
            for (int k = 0; k < n; ++k) {
                float a = (q + (k + 0.5f) / n * 0.72f + 0.14f) * PI / 2;
                float r = rv * rng.range(0.8f, 1.0f);
                poly.push_back({std::sin(a) * r, -std::cos(a) * r});
            }
        }
    }
    const size_t np = poly.size();

    // ---- gates: an opposite pair at least, up to all four
    int gateCount = 2 + (int)((s.seed >> 3) % 3);
    const int d0 = (int)(s.seed % 4);
    const int order[4] = {d0, (d0 + 2) % 4, (d0 + 1) % 4, (d0 + 3) % 4};
    std::vector<GateInfo> gates;
    const float dirX[4] = {0, 1, 0, -1}, dirZ[4] = {-1, 0, 1, 0};
    for (int i = 0; i < gateCount; ++i) {
        GateInfo g;
        g.dir = order[i];
        if (!rayHit(poly, dirX[g.dir], dirZ[g.dir], g.x, g.z, g.edge)) continue;
        g.rot = (g.dir % 2) ? PI / 2 : 0.f;
        gates.push_back(g);
    }
    const float gatePass = 4.6f, gateR = 3.1f, xc = gatePass / 2 + gateR + 0.25f;
    const float wallH = 7.2f, wallT = 2.4f;
    // walls between the corner towers, each broken where a gate sits
    for (size_t i = 0; i < np; ++i) {
        const P2 A = poly[i], B = poly[(i + 1) % np];
        const GateInfo* gate = nullptr;
        for (const GateInfo& g : gates) if (g.edge == (int)i) gate = &g;
        if (gate) {
            const float px = std::cos(gate->rot), pz = -std::sin(gate->rot);
            P2 T1{gate->x + px * xc, gate->z + pz * xc}, T2{gate->x - px * xc, gate->z - pz * xc};
            const float ex = B.x - A.x, ez = B.z - A.z;
            if ((T1.x - A.x) * ex + (T1.z - A.z) * ez > (T2.x - A.x) * ex + (T2.z - A.z) * ez) std::swap(T1, T2);
            if (std::hypot(T1.x - A.x, T1.z - A.z) > 3.f) L.wall(A.x, A.z, T1.x, T1.z, wallH, wallT, true);
            if (std::hypot(B.x - T2.x, B.z - T2.z) > 3.f) L.wall(T2.x, T2.z, B.x, B.z, wallH, wallT, true);
        } else {
            L.wall(A.x, A.z, B.x, B.z, wallH, wallT, true);
            // a small tower half way along a long run
            const float len = std::hypot(B.x - A.x, B.z - A.z);
            if (len > 30.f) {
                Piece& t = L.add(Piece::TOWER, (A.x + B.x) / 2, (A.z + B.z) / 2);
                t.a = 2.5f; t.b = 10.2f; t.flag = false; t.landmark = true; t.rot = rng.range(0, 6);
            }
        }
        Piece& t = L.add(Piece::TOWER, A.x, A.z);
        t.a = PIL; t.b = 12.4f; t.flag = true; t.landmark = true; t.color2 = hue; t.rot = rng.range(0, 6);
    }
    for (const GateInfo& g : gates) {
        Piece& p = L.add(Piece::GATE, g.x, g.z, g.rot);
        p.a = gatePass; p.b = 13.5f; p.c = wallH; p.d = gateR; p.color2 = hue; p.landmark = true; p.flag = false;
        // guards, lanterns and banners inside the gate
        const float ix = -dirX[g.dir], iz = -dirZ[g.dir];  // towards the middle of the city
        const float qx = std::cos(g.rot), qz = -std::sin(g.rot);
        L.person(g.x + ix * 4.2f + qx * 1.7f, g.z + iz * 4.2f + qz * 1.7f, Layout::faceTo(0, 0, -ix, -iz), "gate guard");
        L.lamp(g.x + ix * 5.5f + qx * 2.9f, g.z + iz * 5.5f + qz * 2.9f);
        L.lamp(g.x + ix * 5.5f - qx * 2.9f, g.z + iz * 5.5f - qz * 2.9f);
        L.reserve(g.x + ix * 2.f, g.z + iz * 2.f, 7.f - 5.f * std::fabs(ix), 7.f - 5.f * std::fabs(iz));
        L.reserve(g.x, g.z, 8.f - 5.f * std::fabs(ix) * 0.f, 4.f);
    }

    // ---- the square
    const float pxh = rng.range(10.5f, 12.5f), pzh = rng.range(8.5f, 10.5f);
    const float ox = rng.range(-4.f, 4.f), oz = rng.range(-3.5f, 3.5f);
    L.reserve(ox, oz, pxh, pzh);

    // ---- keep and church first: they want space (the quadrant farthest from the gates' sides is not needed)
    const int kq = (int)((s.seed >> 5) % 4);
    const float qsx = (kq & 1) ? 1.f : -1.f, qsz = (kq & 2) ? 1.f : -1.f;
    const float keepW = 17.f, keepD = 13.f;
    int keepSide = -1;
    float kx = 0, kz = 0;
    for (float f : {0.66f, 0.6f, 0.54f, 0.72f, 0.5f}) {
        for (int flip = 0; flip < 2 && keepSide < 0; ++flip) {
            float cx = qsx * R * f * 0.78f, cz = qsz * R * f * 0.78f;
            // door towards the square along the longer gap
            const float dx = ox - cx, dz = oz - cz;
            int side = std::fabs(dx) * (flip ? 1.f : 0.f) + std::fabs(dz) * (flip ? 0.f : 1.f) > 0
                           ? 0 : 0;
            const bool alongX = flip ? std::fabs(dx) > std::fabs(dz) : std::fabs(dx) <= std::fabs(dz);
            side = alongX ? (dx > 0 ? 1 : 3) : (dz > 0 ? 0 : 2);
            const bool swap = side & 1;
            const float hx = (swap ? keepD : keepW) / 2 + 3.f, hz = (swap ? keepW : keepD) / 2 + 3.f;
            if (L.claim(cx, cz, hx, hz, 0.5f, 5.f)) { keepSide = side; kx = cx; kz = cz; }
        }
        if (keepSide >= 0) break;
    }
    if (keepSide >= 0) {
        Piece& k = L.add(Piece::KEEP, kx, kz, kRots[keepSide]);
        k.a = keepW; k.b = keepD; k.c = 9.5f; k.color2 = hue; k.landmark = true;
        const float fx = std::sin(kRots[keepSide]), fz = std::cos(kRots[keepSide]);
        const float depth = (keepSide & 1) ? keepW / 2 : keepD / 2;
        const float doorX = kx + fx * (depth + 1.6f), doorZ = kz + fz * (depth + 1.6f);
        L.lamp(doorX + fz * 2.6f, doorZ - fx * 2.6f);
        L.lamp(doorX - fz * 2.6f, doorZ + fx * 2.6f);
        L.person(doorX + fx * 1.2f + fz * 1.4f, doorZ + fz * 1.2f - fx * 1.4f, Layout::faceTo(0, 0, fx, fz), "captain");
        L.banner(doorX + fx * 1.5f + fz * 4.f, doorZ + fz * 1.5f - fx * 4.f, kRots[keepSide], hue);
        L.banner(doorX + fx * 1.5f - fz * 4.f, doorZ + fz * 1.5f + fx * 4.f, kRots[keepSide], hue);
        // a cobbled forecourt to the nearest main street
        const bool toX = keepSide & 1;
        const float ex = toX ? ox : doorX, ez = toX ? doorZ : oz;
        L.street(doorX, doorZ, ex, ez, 2.2f, true);
        // keep the lane free so houses stay off it
        L.clearance(doorX, doorZ, ex, ez, 2.2f);
    }
    int churchSide = -1;
    float chx = 0, chz = 0;
    {
        const float cqx = qsx > 0 ? -1.f : 1.f, cqz = (s.seed & 16) ? qsz : -qsz;
        const float churchW = 13.f, churchD = 7.f;
        for (float f : {0.55f, 0.48f, 0.62f, 0.42f}) {
            for (int flip = 0; flip < 2 && churchSide < 0; ++flip) {
                float cx = cqx * R * f * 0.78f, cz = cqz * R * f * 0.78f;
                const float dx = ox - cx, dz = oz - cz;
                const bool alongX = flip ? std::fabs(dx) > std::fabs(dz) : std::fabs(dx) <= std::fabs(dz);
                int side = alongX ? (dx > 0 ? 1 : 3) : (dz > 0 ? 0 : 2);
                const bool swap = side & 1;
                // the tower sits at one end of the nave: leave room for it
                const float hx = (swap ? churchD : churchW) / 2 + 4.f, hz = (swap ? churchW : churchD) / 2 + 4.f;
                if (L.claim(cx, cz, hx, hz, 0.5f, 5.f)) { churchSide = side; chx = cx; chz = cz; }
            }
            if (churchSide >= 0) break;
        }
    }
    if (churchSide >= 0) {
        const float rot = kRots[churchSide];
        Piece& n = L.add(Piece::HOUSE, chx, chz, rot);
        n.a = 13.f; n.b = 7.f; n.c = 6.2f; n.d = 3.8f; n.style = 3; n.lit = true; n.flag = false;
        n.color = 0xe8e2d8; n.color2 = 0xa8b0c0;
        // the bell tower at the left-hand end of the nave
        const float tx = chx - std::cos(rot) * (6.5f + 1.2f), tz = chz + std::sin(rot) * (6.5f + 1.2f);
        Piece& t = L.add(Piece::TOWER, tx, tz);
        t.a = 2.6f; t.b = 15.5f; t.flag = true; t.name = "cross"; t.landmark = true; t.color2 = 0x8a94a8;
        const float fx = std::sin(rot), fz = std::cos(rot);
        const float doorX = chx + fx * (3.5f + 1.8f), doorZ = chz + fz * (3.5f + 1.8f);
        L.person(doorX + fx * 1.2f, doorZ + fz * 1.2f, Layout::faceTo(0, 0, fx, fz), "priest");
        L.lamp(doorX + fz * 2.2f, doorZ - fx * 2.2f);
        const bool toX = churchSide & 1;
        const float ex = toX ? ox : doorX, ez = toX ? doorZ : oz;
        L.street(doorX, doorZ, ex, ez, 1.8f, true);
        L.clearance(doorX, doorZ, ex, ez, 1.8f);
    }

    // ---- main streets, from every gate to the square
    for (const GateInfo& g : gates) {
        const float dx = dirX[g.dir], dz = dirZ[g.dir];
        const bool vertical = g.dir % 2 == 0;
        const float x0 = vertical ? 0.f : g.x * 0.99f, z0 = vertical ? g.z * 0.99f : 0.f;
        const float x1 = vertical ? 0.f : ox - dx * pxh * 0.5f, z1 = vertical ? oz - dz * pzh * 0.5f : 0.f;
        // the street runs along the axis through the gate, into the square
        L.road(x0, z0, x1, z1, 2.3f, true);
        L.street(x0, z0, g.x + dx * 4.f, g.z + dz * 4.f, 2.3f, true);                 // under the gate
        L.street(g.x + dx * 3.f, g.z + dz * 3.f, g.x + dx * 22.f, g.z + dz * 22.f, 1.9f, false);  // the road out
    }
    // the square, cobbled: two overlapping slabs for a crisp edge
    {
        L.street(ox - pxh + 1.f, oz, ox + pxh - 1.f, oz, pzh, true);
        L.street(ox - pxh + 1.f, oz - 1.f, ox + pxh - 1.f, oz - 1.f, pzh - 1.5f, true);
    }
    // lanes parallel to the main streets
    auto lane = [&](float ax, float az, float dx, float dz) {
        float runStart = 1e9f;
        float lastX = 0, lastZ = 0;
        for (float t = -R; t <= R + 0.01f; t += 1.f) {
            const float x = ax + dx * t, z = az + dz * t;
            bool ok = L.inside(x, z, 3.5f);
            for (const Rect& r : L.taken) if (x > r.x0 - 1.f && x < r.x1 + 1.f && z > r.z0 - 1.f && z < r.z1 + 1.f) ok = false;
            if (ok && runStart > 1e8f) runStart = t;
            if (ok) { lastX = x; lastZ = z; }
            if ((!ok || t > R - 0.5f) && runStart < 1e8f) {
                const float t1 = ok ? t : t - 1.f;
                if (t1 - runStart > 7.f) L.road(ax + dx * runStart, az + dz * runStart, ax + dx * t1, az + dz * t1, 1.5f, true);
                runStart = 1e9f;
            }
        }
        (void)lastX; (void)lastZ;
    };
    for (int sd = -1; sd <= 1; sd += 2)
        for (int k = 1; k <= 3; ++k) {
            if (rng.next() < 0.9f) lane(sd * (k * 17.5f), 0, 0, 1);
            if (rng.next() < 0.9f) lane(0, sd * (k * 16.f), 1, 0);
        }

    // ---- the heart of the square
    if (rng.next() < 0.75f) {
        L.add(Piece::FOUNTAIN, ox, oz).a = 2.7f;
    } else {
        L.add(Piece::WELL, ox, oz);
        L.block("stone", ox + 3.3f, oz, 0, 1.6f, 0.45f, 1.6f, 0xc0b8b0);
    }
    // stalls at the four corners, fronts to the middle
    for (int i = 0; i < 4; ++i) {
        const float sx = (i & 1) ? 1.f : -1.f, sz = (i & 2) ? 1.f : -1.f;
        const float cx = ox + sx * (pxh - 4.5f), cz = oz + sz * (pzh - 3.2f);
        Piece& st = L.add(Piece::STALL, cx, cz, sz > 0 ? PI : 0.f);
        st.color = kAwnings[rng.nextU() % 6];
        L.prop(rng.next() < 0.5f ? "crate" : "prop_barrel", cx + sx * 2.1f, cz + sz * 0.2f, rng.range(0, 6), 0.f, 0.8f);
        if (i == 0 || i == 3) L.person(cx, cz + (sz > 0 ? -1.3f : 1.3f), sz > 0 ? 0.f : PI, "merchant");
        L.lamp(ox + sx * (pxh - 0.8f), oz + sz * (pzh - 0.8f));
        L.banner(ox + sx * (pxh - 0.5f), oz - sz * (pzh - 1.5f), (i & 1) ? -PI / 2 : PI / 2, hue, 4.6f);
    }
    L.prop("bench", ox - 5.2f, oz + 1.2f, PI / 2, 0.f, 0.5f);
    L.prop("bench", ox + 5.2f, oz - 1.2f, -PI / 2, 0.f, 0.5f);
    L.person(ox + 3.4f, oz + 3.2f, 2.f, "bard");
    L.person(ox - 3.6f, oz - 2.6f, -1.f, "noble");
    L.person(ox - 1.2f, oz + 4.4f, 3.f, "street kid");

    // ---- houses: around the square first (grand, tall), then along the streets and lanes
    {
        const float m = 1.2f;
        L.lineHouses(ox - pxh - 6.f, oz - pzh - m, ox + pxh + 6.f, oz - pzh - m, 0.f, 0, -1, 0.05f, 0.85f, 0.2f, 0.18f, 4.f);
        L.lineHouses(ox - pxh - 6.f, oz + pzh + m, ox + pxh + 6.f, oz + pzh + m, 0.f, 0, 1, 0.05f, 0.85f, 0.2f, 0.18f, 4.f);
        L.lineHouses(ox - pxh - m, oz - pzh - 5.f, ox - pxh - m, oz + pzh + 5.f, 0.f, -1, 0, 0.05f, 0.85f, 0.2f, 0.15f, 4.f);
        L.lineHouses(ox + pxh + m, oz - pzh - 5.f, ox + pxh + m, oz + pzh + 5.f, 0.f, 1, 0, 0.05f, 0.85f, 0.2f, 0.15f, 4.f);
    }
    // the streets, as the roads recorded (the pieces are one per 8 m: collect each road's line again)
    std::vector<std::array<float, 5>> lines;
    for (const Piece& p : L.out)
        if (p.type == Piece::STREET && p.flag && p.c >= 1.3f && p.c < 3.f) lines.push_back({p.x - s.x, p.z - s.z, p.a - s.x, p.b - s.z, p.c});
    for (const auto& ln : lines) {
        const float cx = (ln[0] + ln[2]) / 2, cz = (ln[1] + ln[3]) / 2;
        const float dist = std::hypot(cx - ox, cz - oz) / R;
        L.lineHouses(ln[0], ln[1], ln[2], ln[3], ln[4], 0, 0, 0.06f, lerpf(0.75f, 0.25f, clampf(dist, 0.f, 1.f)), 0.5f, 0.f, 2.8f);
    }
    // infill: back-lot houses wherever a gap is left, doors towards the nearest street
    for (float gz = -R; gz < R; gz += 2.5f)
        for (float gx = -R; gx < R; gx += 2.5f) {
            const float x = gx + rng.range(0.f, 2.f), z = gz + rng.range(0.f, 2.f);
            if (!L.inside(x, z, 3.f) || rng.next() < 0.1f) continue;
            float bd = 1e9f, bx = 0, bz = 0;
            for (const auto& rp : L.roadPts) {
                const float d = std::hypot(rp.x - x, rp.z - z);
                if (d < bd) { bd = d; bx = rp.x; bz = rp.z; }
            }
            if (bd > 16.f) continue;
            const float fx = bx - x, fz = bz - z;
            const int side = std::fabs(fx) > std::fabs(fz) ? (fx > 0 ? 1 : 3) : (fz > 0 ? 0 : 2);
            const float dist = std::hypot(x, z) / R;
            HouseSpec sp = L.spec(rng.next() < lerpf(0.65f, 0.15f, clampf(dist, 0.f, 1.f)), false);
            L.placeHouse(x, z, side, sp, 0.1f, 3.f);
        }
    // a lantern every so often along the main streets
    {
        int n = 0;
        for (const auto& ln : lines) {
            if (ln[4] < 2.f) continue;
            const float len = std::hypot(ln[2] - ln[0], ln[3] - ln[1]);
            if (len < 6.f) continue;
            const float tx = (ln[2] - ln[0]) / len, tz = (ln[3] - ln[1]) / len;
            if ((n++ & 1) == 0) {
                const float ax = ln[0] + tx * len * 0.5f, az = ln[1] + tz * len * 0.5f;
                const float sd = (n & 2) ? 1.f : -1.f;
                const float lx = ax - tz * sd * 3.1f, lz = az + tx * sd * 3.1f;
                if (L.claim(lx, lz, 0.4f, 0.4f, 0.f, 3.f)) L.lamp(lx, lz);
            }
        }
    }
    // yards: things beside houses
    {
        const char* props[] = {"prop_barrel", "crate", "bucket", "basket"};
        std::vector<int> idx;
        for (size_t i = 0; i < L.out.size(); ++i)
            if (L.out[i].type == Piece::HOUSE && L.out[i].style != 3) idx.push_back((int)i);
        int smithIdx = -1, bakerIdx = -1;
        for (int i : idx) {
            const Piece h = L.out[i];
            const float lx = h.x - s.x, lz = h.z - s.z;
            const float sx = std::cos(h.rot), sz = -std::sin(h.rot);
            const float side = rng.next() < 0.5f ? 1.f : -1.f;
            const float yw = h.a / 2 + 0.9f;
            const float px = lx + sx * side * yw + std::sin(h.rot) * (h.b / 2 + 0.3f), pz = lz + sz * side * yw + std::cos(h.rot) * (h.b / 2 + 0.3f);
            if (rng.next() < 0.4f && L.claim(px, pz, 0.55f, 0.55f, 0.05f, 1.5f)) {
                if (rng.next() < 0.2f) L.add(Piece::WOODPILE, px, pz, h.rot + PI / 2);
                else L.prop(props[rng.nextU() % 4], px, pz, rng.range(0, 6), 0.f, 0.8f);
            }
            if (smithIdx < 0 && h.c < 4.f && std::hypot(lx, lz) > 22.f && rng.next() < 0.2f) smithIdx = i;
            else if (bakerIdx < 0 && h.c < 4.f && rng.next() < 0.1f) bakerIdx = i;
        }
        if (smithIdx >= 0) {
            const Piece h = L.out[smithIdx];
            float fx, fz;
            L.doorFront(smithIdx, 2.3f, fx, fz);
            const float sx = std::cos(h.rot), sz = -std::sin(h.rot);
            if (L.claim(fx + sx * 2.f, fz + sz * 2.f, 1.f, 1.f, 0.05f, 1.f)) {
                L.add(Piece::FIRE, fx + sx * 2.f, fz + sz * 2.f).a = 0.9f;
                L.block("stone", fx - sx * 0.2f, fz - sz * 0.2f, h.rot, 0.7f, 0.75f, 0.45f, 0x6a6a70);
                L.person(fx + sx * 0.9f, fz + sz * 0.9f, h.rot + PI, "blacksmith");
            }
        }
        if (bakerIdx >= 0) {
            float fx, fz;
            L.doorFront(bakerIdx, 1.8f, fx, fz);
            L.person(fx, fz, L.out[bakerIdx].rot, "baker");
        }
    }
    // a second well and a few more folk in the streets
    for (int tries = 0; tries < 14 && L.people < L.maxPeople; ++tries) {
        const float a = rng.range(0, 6.28f), r = rng.range(14.f, R * 0.7f);
        const float x = std::cos(a) * r, z = std::sin(a) * r;
        if (!L.inside(x, z, 6.f)) continue;
        bool onRoad = false;
        for (const auto& p : L.roadPts) if (std::hypot(p.x - x, p.z - z) < p.half + 0.8f) { onRoad = true; break; }
        // stand on a street (people belong on the cobbles)
        float bx = 0, bz = 0, bd = 1e9f;
        for (const auto& p : L.roadPts) {
            const float d = std::hypot(p.x - x, p.z - z);
            if (d < bd) { bd = d; bx = p.x; bz = p.z; }
        }
        (void)onRoad;
        if (bd > 12.f) continue;
        L.person(bx + rng.range(-0.8f, 0.8f), bz + rng.range(-0.8f, 0.8f), rng.range(-PI, PI), kCityRoles[rng.nextU() % 12]);
    }
}

// ---------------------------------------------------------------- the rest

void camp(Layout& L) {
    L.add(Piece::FIRE, 0, 0).a = 1.0f;
    float face = L.rng.range(-PI, PI);
    float sx = -std::sin(face) * 2.0f, sz = -std::cos(face) * 2.0f;
    Piece& log = L.add(Piece::PROP, sx, sz, face + PI / 2);
    log.name = "log"; log.a = 0.75f; log.b = 0.4f;
    float gx = -std::cos(face) * 2.0f, gz = std::sin(face) * 2.0f;
    Piece& basket = L.add(Piece::PROP, gx, gz, face);
    basket.name = "basket"; basket.b = 0.6f;
    if (L.rng.next() < 0.6f) {
        Piece& t = L.add(Piece::TENT, std::sin(face + 2.4f) * 4.5f, std::cos(face + 2.4f) * 4.5f, face);
        t.a = 1.6f;
        t.color = L.rng.next() < 0.5f ? 0xd8c8a8 : 0xa8b8a0;
        t.flag = L.rng.next() < 0.5f;
    }
    L.person(std::sin(face) * 1.7f + std::cos(face) * 1.1f, std::cos(face) * 1.7f - std::sin(face) * 1.1f, face,
             kCampRoles[L.rng.nextU() % 6]);
}

// A mountain watchtower fort: a palisade ring round a stone tower, barracks and a fire.
void outpost(Layout& L) {
    Rng& rng = L.rng;
    const bool snowy = L.th.mode == 1;
    const float H = 12.5f;  // half size of the palisade
    // the palisade: a gap in the south wall for the gate
    const int gateSide = (int)(rng.nextU() % 4);
    const float gap = 2.4f;
    for (int i = 0; i < 4; ++i) {
        const float ax = i == 0 ? -H : i == 1 ? H : i == 2 ? H : -H, az = i == 0 ? -H : i == 1 ? -H : i == 2 ? H : H;
        const float bx = i == 0 ? H : i == 1 ? H : i == 2 ? -H : -H, bz = i == 0 ? -H : i == 1 ? H : i == 2 ? H : -H;
        // side i: 0 north, 1 east, 2 south, 3 west
        const int sideId = i;
        const float len = std::hypot(bx - ax, bz - az);
        const float tx = (bx - ax) / len, tz = (bz - az) / len;
        auto seg = [&](float u0, float u1) {
            float n = std::ceil((u1 - u0) / 8.f);
            for (int k = 0; k < (int)n; ++k) {
                float a0 = u0 + (u1 - u0) * k / n, a1 = u0 + (u1 - u0) * (k + 1) / n;
                Piece& p = L.add(Piece::PALISADE, ax + tx * a0, az + tz * a0);
                p.a = L.s.x + ax + tx * a1;
                p.b = L.s.z + az + tz * a1;
                p.c = rng.range(3.2f, 3.8f);
                p.landmark = false;
            }
        };
        if (sideId == gateSide) {
            seg(0.f, len / 2 - gap);
            seg(len / 2 + gap, len);
            // gate posts with a crossbeam and a banner
            const float mx = (ax + bx) / 2, mz = (az + bz) / 2;
            for (int sd = -1; sd <= 1; sd += 2) {
                L.block("wood", mx + tx * (gap + 0.3f) * sd, mz + tz * (gap + 0.3f) * sd, 0, 0.7f, 5.4f, 0.7f, 0x8a7058);
            }
            L.block("wood", mx, mz, std::atan2(tx, tz) + PI / 2, 0.45f, 0.5f, gap * 2 + 1.2f, 0x7a6048, 4.6f);
            L.banner(mx + tz * -1.6f * 0.f + tx * (gap + 2.4f), mz + tz * (gap + 2.4f), (gateSide & 1) ? PI / 2 : 0.f, L.th.heraldry, 4.2f);
            L.lamp(mx + tx * (gap + 1.6f) + (gateSide & 1 ? (gateSide == 1 ? -1.8f : 1.8f) : 0.f),
                   mz + tz * (gap + 1.6f) + (gateSide & 1 ? 0.f : (gateSide == 2 ? -1.8f : 1.8f)));
        } else {
            seg(0.f, len);
        }
    }
    // lookout towers at two corners (small stone turrets)
    for (int i = 0; i < 2; ++i) {
        Piece& t = L.add(Piece::TOWER, i ? H : -H, i ? H : -H);
        t.a = 1.7f; t.b = 7.5f; t.flag = true; t.landmark = true; t.color2 = L.th.heraldry;
    }
    // the great tower in the middle
    Piece& t = L.add(Piece::TOWER, 0, -2.5f);
    t.a = 3.4f; t.b = 14.f; t.flag = true; t.landmark = true; t.color2 = L.th.heraldry;
    // barracks, a stable-yard and the fire
    HouseSpec sp = L.spec(false, false);
    sp.w = 8.f; sp.d = 4.6f; sp.h = 2.7f; sp.roofH = 2.0f; sp.style = snowy ? 1 : 0; sp.lit = true; sp.chimney = true;
    L.placeHouse(-6.5f, 4.5f, 1, sp, 0.3f, 0.f);
    HouseSpec sp2 = sp;
    sp2.w = 5.5f; sp2.d = 4.4f;
    L.placeHouse(6.f, 5.f, 3, sp2, 0.3f, 0.f);
    L.add(Piece::FIRE, 0, 4.f).a = 1.2f;
    L.prop("log", 2.2f, 4.4f, 0.4f, 0.75f, 0.4f);
    L.prop("log", -2.0f, 5.6f, 2.4f, 0.75f, 0.4f);
    L.add(Piece::WOODPILE, 9.5f, -6.5f, 0.f);
    L.prop("prop_barrel", -9.5f, -7.f, 1.f, 0.f, 0.8f);
    L.prop("crate", -8.6f, -8.2f, 0.3f, 0.f, 0.8f);
    L.prop("prop_barrel", -10.f, -5.6f, 2.f, 0.f, 0.8f);
    // a training dummy and a weapon rack
    L.block("wood", 7.5f, -2.f, 0.f, 0.3f, 1.7f, 0.3f, 0x8a6a4a);
    L.block("wood", 7.5f, -2.f, 0.f, 1.2f, 0.18f, 0.18f, 0x8a6a4a, 1.2f);
    L.person(2.8f, 1.8f, 0.4f, "watchman");
    L.person(-3.4f, 3.4f, 1.2f, "soldier");
    L.person(1.5f, -8.f, 3.14f, "scout");
}

// ---------------------------------------------------------------- ruins

// A burnt chapel with a bell-tower stump and a graveyard.
void ruinChapel(Layout& L) {
    Rng& rng = L.rng;
    const float W = 4.2f, Lh = 7.5f;
    // nave walls (low, ragged), a tall remnant of the east end
    for (int sd = -1; sd <= 1; sd += 2) {
        for (int k = 0; k < 2; ++k) {
            float z0 = -Lh + k * Lh, z1 = z0 + Lh;
            Piece& w = L.add(Piece::RUIN_WALL, sd * W, z0);
            w.a = L.s.x + sd * W; w.b = L.s.z + z1; w.c = rng.range(3.8f, 5.6f); w.d = 0.8f; w.landmark = true;
        }
    }
    {
        Piece& w = L.add(Piece::RUIN_WALL, -W, -Lh);
        w.a = L.s.x + W; w.b = L.s.z - Lh; w.c = 6.4f; w.d = 0.9f; w.landmark = true;
    }
    // the front: two stumps either side of the doorway, and a broken lintel
    for (int sd = -1; sd <= 1; sd += 2) {
        Piece& w = L.add(Piece::RUIN_WALL, sd * 1.3f, Lh);
        w.a = L.s.x + sd * W; w.b = L.s.z + Lh; w.c = rng.range(3.4f, 5.0f); w.d = 0.8f; w.landmark = true;
        L.block("stone", sd * 1.25f, Lh, 0, 0.8f, 3.6f, 0.9f, 0xb8b0a8);
    }
    L.block("stone", -0.6f, Lh, 0, 1.6f, 0.7f, 0.9f, 0xb8b0a8, 3.6f);
    // burnt rafters fallen across the nave
    for (int i = 0; i < 6; ++i) {
        Piece& b = L.add(Piece::BEAM, rng.range(-W, W), rng.range(-Lh + 1.f, Lh - 1.f));
        const float a = rng.range(0, 6.28f), len = rng.range(2.6f, 5.2f);
        b.a = L.s.x + (b.x - L.s.x) + std::cos(a) * len; b.b = L.s.z + (b.z - L.s.z) + std::sin(a) * len;
        b.c = rng.next() < 0.5f ? 0.25f : rng.range(1.2f, 3.0f); b.d = 0.2f; b.name = "char";
    }
    // charred pews, an altar and the fire that never went out
    for (int i = 0; i < 4; ++i)
        L.block("wood", (i & 1) ? 2.0f : -2.0f, -1.5f + (i / 2) * 3.2f, 0.f, 1.6f, 0.45f, 0.45f, 0x2e2824);
    L.block("stone", 0, -Lh + 1.2f, 0, 2.0f, 1.0f, 0.9f, 0xc0b8b0);
    L.add(Piece::FIRE, 0, 0.5f).a = 1.2f;
    // the bell-tower stump
    Piece& t = L.add(Piece::TOWER, -W - 2.6f, Lh - 1.6f);
    t.a = 2.3f; t.b = 7.5f; t.name = "ruin"; t.landmark = true; t.rot = 0.4f;
    // a courtyard wall, mostly gone
    const float C = 17.f;
    const int parts[4][4] = {{-1, -1, 1, -1}, {1, -1, 1, 1}, {1, 1, -1, 1}, {-1, 1, -1, -1}};
    for (int i = 0; i < 4; ++i) {
        float ax = parts[i][0] * C, az = parts[i][1] * C, bx = parts[i][2] * C, bz = parts[i][3] * C;
        for (int k = 0; k < 3; ++k) {
            if (rng.next() < 0.4f) continue;
            float u0 = k / 3.f, u1 = (k + 1) / 3.f - 0.06f;
            Piece& w = L.add(Piece::RUIN_WALL, lerpf(ax, bx, u0), lerpf(az, bz, u0));
            w.a = L.s.x + lerpf(ax, bx, u1); w.b = L.s.z + lerpf(az, bz, u1); w.c = rng.range(2.2f, 3.6f); w.d = 0.7f;
            w.landmark = k == 1;
        }
    }
    // graves south of the chapel
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 4; ++c) {
            if (rng.next() < 0.25f) continue;
            L.block("stone", -6.f + c * 4.f + rng.range(-0.4f, 0.4f), Lh + 5.f + r * 3.2f, rng.range(-0.3f, 0.3f), 0.6f,
                    rng.range(0.8f, 1.3f), 0.18f, 0xa8a098);
        }
    L.prop("deadtree_0", 8.5f, 11.5f, rng.range(0, 6), 1.0f, 0.3f);
    L.prop("deadtree_2", -9.f, 9.5f, rng.range(0, 6), 1.0f, 0.3f);
    for (int i = 0; i < 3; ++i) L.add(Piece::CAIRN, rng.range(-14.f, 14.f), rng.range(-14.f, 14.f)).a = rng.range(0.7f, 1.1f);
    L.person(1.9f, 2.2f, 2.8f, "mercenary");
}

// A burnt fort: four tower stumps, a broken curtain wall and the shell of a keep.
void ruinFort(Layout& L) {
    Rng& rng = L.rng;
    const float C = 15.f;
    for (int i = 0; i < 4; ++i) {
        const float sx = (i & 1) ? 1.f : -1.f, sz = (i & 2) ? 1.f : -1.f;
        Piece& t = L.add(Piece::TOWER, sx * C, sz * C);
        t.a = 2.8f; t.b = rng.range(5.f, 9.f); t.name = "ruin"; t.landmark = true; t.rot = rng.range(0, 6);
    }
    const int parts[4][4] = {{-1, -1, 1, -1}, {1, -1, 1, 1}, {1, 1, -1, 1}, {-1, 1, -1, -1}};
    for (int i = 0; i < 4; ++i) {
        float ax = parts[i][0] * C, az = parts[i][1] * C, bx = parts[i][2] * C, bz = parts[i][3] * C;
        float dx = (bx - ax) / (2 * C), dz = (bz - az) / (2 * C);
        for (int k = 0; k < 4; ++k) {
            if (i == 2 && (k == 1 || k == 2)) continue;  // the gateway
            if (rng.next() < 0.15f) continue;
            float u0 = 3.2f + k * 6.f, u1 = u0 + 5.4f;
            Piece& w = L.add(Piece::RUIN_WALL, ax + dx * u0, az + dz * u0);
            w.a = L.s.x + ax + dx * u1; w.b = L.s.z + az + dz * u1; w.c = rng.range(3.4f, 6.4f); w.d = 1.2f; w.landmark = true;
        }
    }
    // the keep's shell
    const float K = 5.2f;
    for (int i = 0; i < 4; ++i) {
        float ax = parts[i][0] * K, az = parts[i][1] * K, bx = parts[i][2] * K, bz = parts[i][3] * K;
        Piece& w = L.add(Piece::RUIN_WALL, ax, az);
        w.a = L.s.x + bx; w.b = L.s.z + bz; w.c = rng.range(5.f, 8.f); w.d = 1.0f; w.landmark = true;
    }
    for (int i = 0; i < 5; ++i) {
        Piece& b = L.add(Piece::BEAM, rng.range(-K + 1, K - 1), rng.range(-K + 1, K - 1));
        const float a = rng.range(0, 6.28f), len = rng.range(2.6f, 4.8f);
        b.a = b.x + std::cos(a) * len; b.b = b.z + std::sin(a) * len;
        b.c = rng.next() < 0.5f ? 0.25f : rng.range(1.5f, 3.2f); b.d = 0.2f; b.name = "char";
    }
    L.add(Piece::FIRE, 0, 0).a = 1.5f;
    L.add(Piece::CAIRN, 9.f, -4.f).a = 1.1f;
    L.add(Piece::CAIRN, -8.f, 8.f).a = 0.9f;
    L.prop("deadtree_0", 10.f, 10.f, 1.f, 1.0f, 0.3f);
    L.person(1.8f, 2.4f, 2.8f, "mercenary");
}

void ruins(Layout& L) {
    if (L.rng.next() < 0.55f) ruinChapel(L); else ruinFort(L);
}

// ---------------------------------------------------------------- oasis

// A desert caravanserai: a pond ringed with palms, tents, stalls and a sandstone hall.
void oasis(Layout& L) {
    Rng& rng = L.rng;
    const float pr = rng.range(5.f, 6.2f);
    L.add(Piece::POOL, 0, 0).a = pr;
    L.reserve(0, 0, pr + 1.5f, pr + 1.5f);
    for (int i = 0; i < 7; ++i) {
        float a = i * 6.283f / 7 + rng.range(-0.2f, 0.2f), r = pr + rng.range(1.0f, 2.4f);
        L.add(Piece::PALM, std::cos(a) * r, std::sin(a) * r, rng.range(0, 6)).a = rng.range(0.85f, 1.2f);
    }
    // tents on the far side from the hall
    const float hallAngle = rng.range(0, 6.283f);
    const uint32_t cloth[] = {0xe8d8b8, 0xc87850, 0xb0483c, 0x4a7a8a, 0xd8b050};
    for (int i = 0; i < 5; ++i) {
        float a = hallAngle + PI + (i - 2) * 0.62f, r = rng.range(11.f, 13.5f);
        Piece& t = L.add(Piece::TENT, std::cos(a) * r, std::sin(a) * r, a + PI / 2 + rng.range(-0.3f, 0.3f));
        t.a = rng.range(1.9f, 2.5f);
        t.color = cloth[rng.nextU() % 5];
        t.flag = i % 2 == 0;
    }
    // the sandstone hall (adobe, two storeys) with a walled yard
    {
        const float hx = std::cos(hallAngle) * 13.f, hz = std::sin(hallAngle) * 13.f;
        const int side = std::fabs(hx) > std::fabs(hz) ? (hx > 0 ? 3 : 1) : (hz > 0 ? 2 : 0);
        Piece& h = L.add(Piece::HOUSE, hx, hz, kRots[side]);
        h.a = 7.7f; h.b = 7.0f; h.c = 4.8f; h.d = 0; h.style = 6; h.lit = true; h.flag = true; h.color = 0xe8c898;
        L.person(hx + std::sin(kRots[side]) * 4.4f, hz + std::cos(kRots[side]) * 4.4f, kRots[side], "innkeeper");
        L.lamp(hx + std::sin(kRots[side]) * 4.f + std::cos(kRots[side]) * 3.2f, hz + std::cos(kRots[side]) * 4.f - std::sin(kRots[side]) * 3.2f);
    }
    L.add(Piece::FIRE, -3.f * std::cos(hallAngle) + 7.f * std::sin(hallAngle), -3.f * std::sin(hallAngle) - 7.f * std::cos(hallAngle)).a = 1.1f;
    // stalls on the shore
    for (int i = 0; i < 3; ++i) {
        float a = hallAngle + 1.2f + i * 0.9f, r = pr + 4.5f;
        Piece& st = L.add(Piece::STALL, std::cos(a) * r, std::sin(a) * r, -a + PI / 2 + PI);
        st.color = kAwnings[rng.nextU() % 6];
    }
    L.prop("crate", 6.5f, -7.f, 0.4f, 0.f, 0.8f);
    L.prop("prop_barrel", 7.4f, -7.6f, 1.4f, 0.f, 0.8f);
    L.prop("basket", -6.5f, 7.5f, 2.2f, 0.f, 0.8f);
    L.person(2.f, pr + 2.2f, 0.8f, "merchant");
    L.person(-pr - 2.f, 1.f, -2.f, "traveller");
    L.person(pr + 2.5f, -2.f, 1.5f, "pilgrim");
}

void shrine(Layout& L) {
    L.add(Piece::SHRINE, 0, 0, L.rng.range(0, PI));
    for (int i = 0; i < 2; ++i) {
        float a = L.rng.range(0, PI * 2);
        L.add(Piece::CAIRN, std::cos(a) * 6.f, std::sin(a) * 6.f).a = 1.f;
    }
}

}  // namespace

void layoutStructure(const Structure& s, const WorldGen& gen, std::vector<Piece>& out) {
    (void)gen;
    Layout L{s, out, Rng(s.seed ^ 0xA5A5u)};
    L.th = makeTheme(s, L.rng);
    switch (s.kind) {
        case StructureKind::CAMP: camp(L); break;
        case StructureKind::VILLAGE: village(L); break;
        case StructureKind::CITY: city(L); break;
        case StructureKind::OUTPOST: outpost(L); break;
        case StructureKind::RUINS: ruins(L); break;
        case StructureKind::OASIS: oasis(L); break;
        case StructureKind::SHRINE: shrine(L); break;
        default: break;
    }
}

// ---------------------------------------------------------------- piece helpers

namespace {
thread_local bool structureBudget = false;

// At skyline distance keep every merlon, slit, roof and flag in its original position.
// Only the centimetre-scale bevels are invisible. In particular, do NOT put the whole
// tower in GEO_SIMPLE: that would halve the sides of its cone and change the roofline.
struct CastleBox {
    explicit CastleBox(const World& w) : square(structureBudget && w.detail == World::CHUNK_FAR) {}
    bool square;
    Geo operator()(float w, float h, float d, float r, int bands = 2) const {
        return square ? geoBox(w, h, d) : geoRoundedBox(w, h, d, r, bands);
    }
};
}  // namespace

StructureBudgetScope::StructureBudgetScope(bool enabled) : prev_(structureBudget) { structureBudget = enabled; }
StructureBudgetScope::~StructureBudgetScope() { structureBudget = prev_; }

Geo structureWindowBar(float width, float height, float depth) {
    if (!structureBudget || geoDetail() != GEO_SIMPLE) return geoBox(width, height, depth);
    // This frame lies against glass. Keep the original box's visible +Z face, including
    // the slight depth difference where vertical and horizontal bars overlap.
    Geo g;
    const float x = width / 2, y = height / 2, z = depth / 2;
    const Vec3 n{0, 0, 1};
    g.addVertex({-x, -y, z}, n, {0, 0});
    g.addVertex({ x, -y, z}, n, {1, 0});
    g.addVertex({ x,  y, z}, n, {1, 1});
    g.addVertex({-x,  y, z}, n, {0, 1});
    g.tri(0, 1, 2); g.tri(0, 2, 3);
    return g;
}

namespace {

Geo pu(Geo g, float tile, bool rot90 = false) { planarUV(g, tile, rot90); return g; }

// a colour pulled towards white (the shingle texture is dark, so roofs need a lighter tint)
uint32_t lighten(uint32_t c, float t) {
    auto ch = [&](int sh) { float v = (float)((c >> sh) & 255); return (uint32_t)(v + (255.f - v) * t) & 255u; };
    return ch(16) << 16 | ch(8) << 8 | ch(0);
}

void aoCol(Geo& g, float hh, float lo = 0.68f, float reach = 1.2f) {
    g.col.assign(g.p.size(), Vec3{1, 1, 1});
    for (size_t k = 0; k < g.p.size(); ++k) g.col[k] = Vec3{1, 1, 1} * lerpf(lo, 1.f, smoothstep(-hh / 2, reach - hh / 2, g.p[k].y));
}

// A round tower. variant 0 plain, 1 church spire with a cross, 2 broken stump.
void drawTower(World& w, BuildContext& c, float x, float z, float r, float h, bool cone, uint32_t stoneTint, uint32_t roofTint,
               int variant, float rot) {
    const CastleBox castleBox(w);
    const float y = w.height(x, z);
    const Material stone = mat(variant == 2 ? c.L.ruin : c.L.stone, stoneTint);
    const float topH = variant == 2 ? h * 0.62f : h;
    const float bodyH = topH + 0.8f;
    Geo g = geoCylinder(r, r * 1.07f, bodyH, 18, false, 3);
    aoCol(g, bodyH);
    w.opaque.add(planarUV(g, 2.2f), Mat4::translation({x, y - 0.8f + bodyH / 2, z}), stone);
    if (variant != 2) {
        Geo pl = geoCylinder(r * 1.16f, r * 1.2f, 1.1f, 18);
        w.opaque.add(planarUV(pl, 2.2f), Mat4::translation({x, y + 0.15f, z}), stone);
        Geo cb = geoCylinder(r * 1.22f, r * 1.04f, 0.8f, 18);
        w.opaque.add(planarUV(cb, 2.2f), Mat4::translation({x, y + h - 0.1f, z}), stone);
        if (cone) {
            const float ch = variant == 1 ? r * 3.6f : r * 1.9f;
            Geo roof = geoCylinder(0.f, r * 1.38f, ch, 18, false, 1);
            w.opaque.add(planarUV(roof, 1.6f), Mat4::translation({x, y + h + 0.3f + ch / 2, z}), mat(c.L.shingles, lighten(roofTint ? roofTint : 0xb07060, 0.5f)));
            const float top = y + h + 0.3f + ch;
            if (variant == 1) {
                const Material gold = mat(c.L.flat, 0xd8b050, 0.4f, 0.8f);
                w.opaque.add(geoBox(0.12f, 1.1f, 0.12f), Mat4::translation({x, top + 0.45f, z}), gold);
                w.opaque.add(geoBox(0.7f, 0.12f, 0.12f), Mat4::translation({x, top + 0.7f, z}), gold);
                // belfry louvres
                for (int i = 0; i < 4; ++i) {
                    float a = i * PI / 2 + rot;
                    w.opaque.add(castleBox(1.0f, 2.2f, 0.16f, 0.03f),
                                 Mat4::translation({x + std::cos(a) * r * 1.0f, y + h - 2.1f, z + std::sin(a) * r * 1.0f}) * Mat4::rotY(PI / 2 - a),
                                 mat(c.L.flat, 0x171b1e, 0.3f, 0, 0, 0.5f));
                }
            } else {
                const Material iron = mat(c.L.flat, 0x2a2a2a, 0.5f, 0.6f);
                w.opaque.add(geoCylinder(0.035f, 0.035f, 1.6f, 6), Mat4::translation({x, top + 0.7f, z}), iron);
                w.opaque.add(castleBox(0.9f, 0.45f, 0.03f, 0.01f), Mat4::translation({x + 0.46f, top + 1.25f, z}) * Mat4::rotY(rot),
                             mat(c.L.linen, roofTint ? roofTint : 0xb23a30, 1.f, 0.f, 0.f, 0.5f));
            }
        } else {
            const Material st2 = mat(c.L.stone, stoneTint);
            for (int i = 0; i < 12; ++i) {
                float a = i * PI / 6;
                Geo mg = castleBox(0.7f, 0.95f, 0.55f, 0.04f, 1);
                w.opaque.add(planarUV(mg, 1.6f), Mat4::translation({x + std::cos(a) * (r * 1.1f), y + h + 0.45f + 0.3f, z + std::sin(a) * (r * 1.1f)}) * Mat4::rotY(-a + PI / 2), st2);
            }
        }
        // lit arrow slits
        for (int i = 0; i < 3; ++i) {
            float a = rot + i * 2.1f + 0.4f;
            Vec3 wp{x + std::cos(a) * r * 1.03f, y + h * (i % 2 ? 0.7f : 0.45f), z + std::sin(a) * r * 1.03f};
            w.opaque.add(castleBox(0.26f, 1.0f, 0.1f, 0.02f), Mat4::translation(wp) * Mat4::rotY(PI / 2 - a),
                         mat(c.L.flat, 0xffb466, 0.3f, 0, 1.15f, 0.f));
        }
    } else {
        // a ragged crown
        for (int i = 0; i < 10; ++i) {
            float a = i * PI / 5 + rot;
            float hh = c.rand(0.4f, h * 0.38f);
            Geo mg = castleBox(r * 0.62f, hh, 0.9f, 0.06f, 1);
            w.opaque.add(planarUV(mg, 1.8f), Mat4::translation({x + std::cos(a) * r * 0.9f, y + topH + hh / 2 - 0.1f, z + std::sin(a) * r * 0.9f}) * Mat4::rotY(PI / 2 - a), stone);
        }
        for (int i = 0; i < 5; ++i) {
            float a = c.rand(0, 6.28f), d = r + c.rand(0.6f, 2.0f), s2 = c.rand(0.3f, 0.6f);
            Geo bg = castleBox(s2 * 1.5f, s2, s2, 0.06f, 1);
            w.opaque.add(planarUV(bg, 1.8f), Mat4::translation({x + std::cos(a) * d, w.height(x + std::cos(a) * d, z + std::sin(a) * d) + s2 * 0.3f, z + std::sin(a) * d}) * Mat4::rotY(c.rand(0, 3)), stone);
        }
    }
    w.addCircle(x, z, r + 0.2f);
}

// A glazed window with bars, sill and shutters, on the +z face of the frame A (which may be flipped to the back).
void houseWindow(World& w, BuildContext& c, const Mat4& A, float wx, float wy, float faceZ, bool lit) {
    const Material beam = mat(c.L.beam, 0x9c8a78), door = mat(c.L.planks, 0xd8c8b4), stone = mat(c.L.stone);
    const Material winLit = mat(c.L.flat, 0xffb466, 0.3f, 0, 1.15f, 0.f), winDark = mat(c.L.flat, 0x171b1e, 0.18f, 0.25f, 0.f, 0.f);
    auto at = [&](Vec3 p) { return A * Mat4::translation(p); };
    w.opaque.add(geoRoundedBox(0.88f, 0.92f, 0.06f, 0.02f), at({wx, wy, faceZ + 0.03f}), lit ? winLit : winDark);
    const float bars[6][4] = {{wx, wy + 0.5f, 1.04f, 0.09f}, {wx, wy - 0.5f, 1.04f, 0.09f}, {wx - 0.5f, wy, 0.09f, 1.04f},
                              {wx + 0.5f, wy, 0.09f, 1.04f},  {wx, wy, 0.06f, 0.92f},        {wx, wy, 0.92f, 0.06f}};
    for (auto& b : bars) {
        Geo bar = structureWindowBar(b[2], b[3], b[3] > b[2] ? 0.07f : 0.08f);
        w.opaque.add(planarUV(bar, 1.4f), at({b[0], b[1], faceZ + 0.1f}), beam);
    }
    Geo sill = geoRoundedBox(1.16f, 0.08f, 0.22f, 0.02f);
    w.opaque.add(planarUV(sill, 1.4f), at({wx, wy - 0.57f, faceZ + 0.1f}), stone);
    for (float sx : {-1.f, 1.f}) {
        Geo sh = geoRoundedBox(0.46f, 0.98f, 0.05f, 0.015f);
        for (size_t i = 0; i < sh.p.size(); ++i) sh.uv[i] = {sh.p[i].x, -sh.p[i].y};
        w.opaque.add(sh, at({wx + sx * 0.76f, wy, faceZ + 0.06f}) * Mat4::rotY(sx * 0.25f), door);
    }
    if (lit) w.addHalo(A.point({wx, wy, faceZ + 0.25f}), {1.0f, 0.62f, 0.3f}, 0.95f, 0.38f, 0);
}

void snowRoof(World& w, BuildContext& c, const Mat4& G, float hw, float hd, float h, float roofH) {
    const float y0 = 0.42f, over = 0.45f, half = hd / 2, slope = roofH / half;
    for (float s : {-1.f, 1.f}) {
        Vec3 eave{0, y0 + h - over * slope, s * (half + over)}, ridge{0, y0 + h + roofH, 0};
        Vec3 dir = ridge - eave;
        float L2 = length(dir);
        dir = normalize(dir);
        Vec3 nrm = normalize({0, std::fabs(dir.z), s * std::fabs(dir.y)});
        float ang = std::atan2(-dir.y, dir.z);
        Vec3 center = (eave + ridge) * 0.5f + nrm * 0.17f;
        Geo slab = geoRoundedBox(hw + 0.6f, 0.16f, L2 - 0.2f, 0.07f, 1);
        w.opaque.add(slab, G * Mat4::translation(center) * Mat4::rotX(ang), mat(c.L.flat, 0xf2f6fc, 1.f, 0.f, 0.f, 0.7f));
    }
}

void buildAdobe(World& w, BuildContext& c, const Piece& p) {
    const float W = p.a > 0 ? p.a : 4.6f, D = p.b > 0 ? p.b : 4.8f, H = p.c > 0 ? p.c : 2.8f;
    const float y = w.height(p.x, p.z);
    const Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
    const Material sand = mat(c.L.plaster, p.color ? p.color : 0xe8c898), trim = mat(c.L.sandstone, 0xf0e0c8), dark = mat(c.L.planks, 0x6a4a34),
                   beam = mat(c.L.beam, 0x7a5a40);
    const Material winLit = mat(c.L.flat, 0xffb466, 0.3f, 0, 1.15f, 0.f), winDark = mat(c.L.flat, 0x171b1e, 0.18f, 0.25f, 0.f, 0.f);
    const bool two = H > 4.2f;
    const float lowH = two ? 2.8f : H;
    {
        Geo b = geoRoundedBox(W, lowH, D, 0.22f, 3);
        aoCol(b, lowH, 0.6f, 1.0f);
        w.opaque.add(planarUV(b, 1.8f), G * Mat4::translation({0, lowH / 2 - 0.1f, 0}), sand);
    }
    auto parapet = [&](float cw, float cd, float cy, float oz) {
        for (int sd = 0; sd < 4; ++sd) {
            const bool alongX = sd < 2;
            const float s = (sd & 1) ? 1.f : -1.f;
            Geo pg = alongX ? geoRoundedBox(cw + 0.1f, 0.5f, 0.3f, 0.06f, 1) : geoRoundedBox(0.3f, 0.5f, cd + 0.1f, 0.06f, 1);
            w.opaque.add(planarUV(pg, 1.8f), G * Mat4::translation({alongX ? 0.f : s * (cw / 2 - 0.1f), cy + 0.2f, alongX ? oz + s * (cd / 2 - 0.1f) : oz}), trim);
        }
    };
    parapet(W, D, lowH, 0.f);
    float upW = W, upD = D, upZ = 0, topH = lowH;
    if (two) {
        upW = W * 0.74f; upD = D * 0.72f; upZ = -D * 0.12f;
        const float uh = H - lowH;
        Geo b = geoRoundedBox(upW, uh, upD, 0.2f, 3);
        aoCol(b, uh, 0.7f, 1.0f);
        w.opaque.add(planarUV(b, 1.8f), G * Mat4::translation({0, lowH + uh / 2 - 0.1f, upZ}), sand);
        parapet(upW, upD, H, upZ);
        topH = H;
        // upper window and a little balcony awning
        w.opaque.add(geoRoundedBox(0.7f, 0.8f, 0.1f, 0.02f), G * Mat4::translation({0, lowH + 1.0f, upZ + upD / 2 + 0.04f}), p.lit ? winLit : winDark);
        w.opaque.add(geoRoundedBox(1.0f, 0.12f, 0.5f, 0.02f), G * Mat4::translation({0, lowH + 0.55f, upZ + upD / 2 + 0.2f}), beam);
    }
    // roof beams poking through the front wall
    for (int i = 0; i < 5; ++i) {
        const float vx = -W / 2 + 0.7f + i * (W - 1.4f) / 4;
        w.opaque.add(pu(geoCylinder(0.08f, 0.08f, 0.8f, 6), 1.f), G * Mat4::translation({vx, lowH - 0.4f, D / 2 + 0.2f}) * Mat4::rotX(PI / 2), beam);
    }
    // door, lintel, awning, step
    w.opaque.add(geoRoundedBox(1.0f, 1.95f, 0.12f, 0.02f), G * Mat4::translation({0, 0.88f, D / 2 + 0.05f}), dark);
    w.opaque.add(geoRoundedBox(1.5f, 0.2f, 0.22f, 0.03f), G * Mat4::translation({0, 2.0f, D / 2 + 0.08f}), beam);
    w.opaque.add(pu(geoRoundedBox(1.7f, 0.3f, 0.8f, 0.04f), 1.4f), G * Mat4::translation({0, 0.05f, D / 2 + 0.45f}), sand);
    const uint32_t awn[] = {0xb04030, 0x2f6f8f, 0xd0a030, 0x4a8a4a, 0x8a4a8a, 0xc86a30};
    const uint32_t ac = awn[(uint32_t)std::fabs(p.x * 7.f + p.z * 13.f) % 6];
    w.opaque.add(geoRoundedBox(2.0f, 0.06f, 1.3f, 0.02f), G * Mat4::translation({0, 2.45f, D / 2 + 0.6f}) * Mat4::rotX(0.35f), mat(c.L.linen, ac));
    for (float wx : {-W / 2 + 0.95f, W / 2 - 0.95f}) {
        w.opaque.add(geoRoundedBox(0.6f, 0.6f, 0.14f, 0.03f), G * Mat4::translation({wx, 1.6f, D / 2 + 0.03f}), p.lit ? winLit : winDark);
        w.opaque.add(pu(geoRoundedBox(0.85f, 0.12f, 0.2f, 0.02f), 1.4f), G * Mat4::translation({wx, 1.2f, D / 2 + 0.06f}), sand);
        if (p.lit) w.addHalo(G.point({wx, 1.6f, D / 2 + 0.25f}), {1.0f, 0.62f, 0.3f}, 0.85f, 0.34f, 0);
    }
    w.opaque.add(geoRoundedBox(0.14f, 0.6f, 0.6f, 0.03f), G * Mat4::translation({W / 2 + 0.02f, 1.6f, 0}), winDark);
    if (p.flag) {  // a clay oven on the roof
        Geo dome = geoSphere(0.7f, 12, 6, 0, PI * 2, 0, PI / 2);
        w.opaque.add(planarUV(dome, 1.4f), G * Mat4::translation({W / 2 - 1.1f, topH + 0.05f, upZ - upD / 4}), sand);
        w.smoke.push_back({G.point({W / 2 - 1.1f, topH + 0.9f, upZ - upD / 4}), 0.7f});
    }
    const bool swap = std::fabs(std::sin(p.rot)) > 0.5f;
    w.addBox(p.x, p.z, (swap ? D : W) / 2 + 0.15f, (swap ? W : D) / 2 + 0.15f);
}

}  // namespace

// ---------------------------------------------------------------- pieces

void World::buildPiece(BuildContext& c, const Piece& p, const Structure& s) {
    const CastleBox castleBox(*this);
    const float y = height(p.x, p.z);
    switch (p.type) {
        case Piece::HOUSE: {
            if (p.style == 2) { buildAdobe(*this, c, p); break; }
            const float hw = p.a > 0 ? p.a : 4.4f, hd = p.b > 0 ? p.b : 4.9f, hh = p.c > 0 ? p.c : 2.8f, rh = p.d > 0 ? p.d : 1.75f;
            buildHouse(c, p.x, p.z, p.rot, p.lit, p.flag, hw, hd, hh, rh, p.color ? p.color : 0xfff4e6,
                       p.color2 ? p.color2 : 0xe8e0d8, p.style);
            const float y0 = 0.42f;
            const Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
            if (p.style >= 4) break;
            const Material beam = mat(c.L.beam, 0x9c8a78), stone = mat(c.L.stone);
            if (p.style == 3) {  // a church nave: tall glass, buttresses, a grand door, rose windows
                const uint32_t glass[] = {0xffb466, 0x9ec8ff, 0xff9a8a, 0xffd27a};
                int gi = 0;
                for (int back = 0; back < 2; ++back) {
                    const Mat4 S = G * Mat4::rotY(back * PI);
                    for (float wx = -hw / 2 + 1.7f; wx < hw / 2 - 1.0f; wx += 2.7f) {
                        if (!back && std::fabs(wx) < 1.5f) continue;
                        const float wy = y0 + 3.4f;
                        auto at = [&](Vec3 q) { return S * Mat4::translation(q); };
                        opaque.add(geoRoundedBox(0.9f, 2.3f, 0.07f, 0.02f), at({wx, wy, hd / 2 + 0.035f}), mat(c.L.flat, glass[gi++ % 4], 0.3f, 0, 1.0f, 0.f));
                        opaque.add(pu(geoBox(1.1f, 0.1f, 0.12f), 1.4f), at({wx, wy + 1.2f, hd / 2 + 0.08f}), beam);
                        opaque.add(pu(geoBox(1.1f, 0.1f, 0.12f), 1.4f), at({wx, wy - 1.2f, hd / 2 + 0.08f}), stone);
                        opaque.add(pu(geoBox(0.08f, 2.3f, 0.1f), 1.4f), at({wx, wy, hd / 2 + 0.08f}), beam);
                        opaque.add(pu(geoBox(0.9f, 0.08f, 0.1f), 1.4f), at({wx, wy + 0.2f, hd / 2 + 0.08f}), beam);
                        // peaked head
                        opaque.add(pu(geoRoundedBox(0.7f, 0.5f, 0.1f, 0.02f), 1.4f), at({wx, wy + 1.4f, hd / 2 + 0.06f}) * Mat4::rotZ(PI / 4), stone);
                        // buttress between windows
                        opaque.add(pu(geoRoundedBox(0.55f, 4.6f, 0.75f, 0.05f), 1.4f), at({wx + 1.35f, y0 + 2.1f - 0.4f, hd / 2 + 0.3f}), stone);
                    }
                }
                // the grand door
                const Material door = mat(c.L.planks, 0x6a5040);
                opaque.add(geoRoundedBox(2.2f, 3.3f, 0.14f, 0.03f), G * Mat4::translation({0, y0 + 1.65f, hd / 2 + 0.14f}), door);
                for (float sx : {-1.35f, 1.35f}) opaque.add(pu(geoRoundedBox(0.4f, 3.6f, 0.3f, 0.04f), 1.4f), G * Mat4::translation({sx, y0 + 1.8f, hd / 2 + 0.14f}), stone);
                opaque.add(pu(geoRoundedBox(3.2f, 0.5f, 0.3f, 0.04f), 1.4f), G * Mat4::translation({0, y0 + 3.7f, hd / 2 + 0.14f}), stone);
                opaque.add(pu(geoRoundedBox(2.2f, 0.4f, 0.3f, 0.04f), 1.4f), G * Mat4::translation({0, y0 + 4.1f, hd / 2 + 0.14f}) * Mat4::rotZ(0.f), stone);
                opaque.add(pu(geoRoundedBox(3.4f, 0.3f, 1.2f, 0.04f), 1.4f), G * Mat4::translation({0, 0.0f, hd / 2 + 0.7f}), stone);
                // rose windows in the gables
                for (float sx : {-1.f, 1.f})
                    opaque.add(geoCylinder(0.75f, 0.75f, 0.1f, 16), G * Mat4::translation({sx * (hw / 2 + 0.02f), y0 + hh + rh * 0.38f, 0}) * Mat4::rotZ(PI / 2),
                               mat(c.L.flat, sx > 0 ? 0x9ec8ff : 0xffb466, 0.3f, 0, 1.0f, 0.f));
                addHalo(G.point({0, y0 + 2.2f, hd / 2 + 1.2f}), {1.0f, 0.7f, 0.4f}, 1.6f, 0.4f, 0);
            } else if (hh > 4.2f) {  // a second storey: floor band, upper windows
                const float bandY = y0 + 2.95f;
                for (int side = 0; side < 4; ++side) {
                    const float half = (side % 2 == 0) ? hd / 2 : hw / 2, span = (side % 2 == 0) ? hw : hd;
                    opaque.add(pu(geoBox(span + 0.16f, 0.22f, 0.2f), 1.4f), G * Mat4::rotY(side * PI / 2) * Mat4::translation({0, bandY, half + 0.06f}), beam);
                }
                const float wy = y0 + hh - 1.45f;
                for (int back = 0; back < 2; ++back)
                    for (float wx : {-hw / 2 + 1.05f, hw / 2 - 1.05f}) {
                        const Mat4 S = G * Mat4::rotY(back * PI);
                        houseWindow(*this, c, S, wx, wy, hd / 2, back ? false : p.lit);
                    }
                // a hanging shop sign over the door of some
                if (p.lit && p.flag) {
                    opaque.add(pu(geoBox(0.9f, 0.06f, 0.06f), 1.4f), G * Mat4::translation({1.1f, y0 + 2.5f, hd / 2 + 0.5f}), beam);
                    opaque.add(geoRoundedBox(0.7f, 0.5f, 0.05f, 0.01f), G * Mat4::translation({1.1f, y0 + 2.2f, hd / 2 + 0.7f}), mat(c.L.planks, 0xd8b078));
                }
            }
            if (p.style == 1) snowRoof(*this, c, G, hw, hd, hh, rh);
            break;
        }
        case Piece::FENCE: buildFence(c, p.x, p.z, p.a, p.b); break;
        case Piece::FIRE: makeFire(c, {p.x, 0, p.z}, p.a > 0 ? p.a : 1.35f); break;
        case Piece::LANTERN: makeLantern(c, p.x, p.z); break;
        case Piece::WOODPILE: makeWoodpile(c, p.x, p.z, p.rot); break;
        case Piece::PROP: place(c, p.name.c_str(), p.x, p.z, p.rot, p.a > 0 ? p.a : 1.f, p.b); break;
        case Piece::PERSON: {
            std::string mesh = p.name.empty() ? pickCharacter(c.meshes, p.role, c.rng.nextU() ^ s.seed) : p.name;
            if (!mesh.empty()) addCharacter(c, mesh.c_str(), p.x, p.z, p.rot);
            break;
        }
        case Piece::STREET: {
            Vec3 a{p.x, 0, p.z}, b{p.a, 0, p.b};
            Vec3 d = b - a;
            float len = length(d);
            if (len < 0.1f) break;
            Vec3 dir = d * (1.f / len), side{-dir.z, 0, dir.x};
            const float half = p.c > 0 ? p.c : 1.6f;
            const int segs = std::max(1, (int)std::ceil(len / 1.5f));
            const float offs[4] = {-half - 0.4f, -half * 0.55f, half * 0.55f, half + 0.4f};
            const float alph[4] = {0.f, 1.f, 1.f, 0.f};
            Geo g;
            for (int i = 0; i <= segs; ++i) {
                Vec3 q0 = a + d * ((float)i / segs);
                for (int k = 0; k < 4; ++k) {
                    float wob = (fbm(q0.x * 0.6 + k * 3.1, q0.z * 0.6) - 0.5f) * 0.5f;
                    Vec3 q = q0 + side * (offs[k] + (k == 0 ? -wob : k == 3 ? wob : 0));
                    q.y = height(q.x, q.z) + 0.03f;
                    // Paved streets keep their original stone. On dirt lanes keep the packed
                    // centre and litter shoulders aligned with the road, as on wilderness trails.
                    const Vec2 uv = p.flag ? Vec2{q.x / 2.4f, q.z / 2.4f}
                                           : Vec2{0.5f + offs[k] / (2.f * (half + 0.4f)),
                                                  (p.d + len * ((float)i / segs)) / kPackedTrailTile};
                    g.addVertex(q, {0, 1, 0}, uv);
                    g.alpha.push_back(alph[k] * 0.95f);
                }
            }
            for (int i = 0; i < segs; ++i)
                for (int k = 0; k < 3; ++k) {
                    uint32_t ia = i * 4 + k, ib = ia + 1, ic = ia + 5, id = ia + 4;
                    g.tri(ia, ic, id);
                    g.tri(ia, ib, ic);
                }
            decals.add(g, Mat4::identity(), p.flag ? mat(c.L.stone, 0xd8d0c8, 1.f, 0.f, 0.f, 0.f)
                                                   : mat(c.L.trail, 0xffffff, 1.f, 0.f, 0.f, 0.f));
            break;
        }
        case Piece::RUIN_WALL: makeRuinWall(c, {p.x, 0, p.z}, {p.a, 0, p.b}, p.c > 0 ? p.c : 2.f, p.d > 0 ? p.d : 0.6f, p.x * 0.31f); break;
        case Piece::WALL: {
            const Material stone = mat(c.L.stone, p.color ? p.color : 0xf0e8e0);
            Vec3 a{p.x, 0, p.z}, b{p.a, 0, p.b};
            Vec3 d = b - a;
            float len = length(d);
            if (len < 0.1f) break;
            float yaw = std::atan2(d.x, d.z);
            const float h = p.c > 0 ? p.c : 5.f, t = p.d > 0 ? p.d : 1.5f;
            Vec3 mid = (a + b) * 0.5f;
            float gy = std::min(height(a.x, a.z), height(b.x, b.z)) - 0.4f;
            // which side faces away from the middle of the structure
            const float outward = ((std::cos(yaw)) * (mid.x - s.x) + (-std::sin(yaw)) * (mid.z - s.z)) >= 0 ? 1.f : -1.f;
            const Mat4 W = Mat4::translation({mid.x, gy, mid.z}) * Mat4::rotY(yaw);
            Geo g = castleBox(t, h + 0.4f, len + 0.1f, 0.06f, 1);
            aoCol(g, h + 0.4f, 0.72f, 1.f);
            opaque.add(planarUV(g, 2.2f), W * Mat4::translation({0, (h + 0.4f) / 2, 0}), stone);
            Geo pl = castleBox(t + 0.5f, 1.3f, len + 0.1f, 0.06f, 1);
            opaque.add(planarUV(pl, 2.2f), W * Mat4::translation({0, 0.5f, 0}), stone);
            Geo band = castleBox(t + 0.16f, 0.24f, len + 0.1f, 0.05f, 1);
            opaque.add(planarUV(band, 2.2f), W * Mat4::translation({0, h + 0.4f - 1.1f, 0}), stone);
            if (p.flag) {  // a parapet walk: merlons outside, a low rail inside
                const float top = h + 0.4f;
                int m = std::max(1, (int)(len / 1.5f));
                for (int i = 0; i < m; ++i) {
                    float tt = (i + 0.5f) / m - 0.5f;
                    Geo mg = castleBox(0.6f, 1.0f, 0.78f, 0.05f, 1);
                    opaque.add(planarUV(mg, 1.6f), W * Mat4::translation({outward * (t / 2 - 0.3f), top + 0.5f, tt * len}), stone);
                }
                Geo rail = castleBox(0.3f, 0.55f, len + 0.1f, 0.04f, 1);
                opaque.add(planarUV(rail, 1.6f), W * Mat4::translation({-outward * (t / 2 - 0.15f), top + 0.27f, 0}), stone);
            }
            addSegment(a.x, a.z, b.x, b.z, t * 0.5f + 0.1f);
            break;
        }
        case Piece::TOWER:
            drawTower(*this, c, p.x, p.z, p.a > 0 ? p.a : 2.5f, p.b > 0 ? p.b : 9.f, p.flag, p.color ? p.color : 0xf0e8e0, p.color2,
                      p.name == "cross" ? 1 : p.name == "ruin" ? 2 : 0, p.rot);
            break;
        case Piece::GATE: {
            const float pass = p.a > 0 ? p.a : 4.6f, th = p.b > 0 ? p.b : 13.5f, wh = p.c > 0 ? p.c : 7.2f, r = p.d > 0 ? p.d : 3.1f;
            const float xc = pass / 2 + r + 0.25f, gateH = 4.5f, depth = 3.5f;
            const Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
            const Material stone = mat(c.L.stone, 0xf0e8e0), beam = mat(c.L.beam, 0x6a5240), iron = mat(c.L.flat, 0x25272a, 0.5f, 0.8f);
            for (float sx : {-1.f, 1.f}) {
                const Vec3 tp = G.point({sx * xc, 0, 0});
                drawTower(*this, c, tp.x, tp.z, r, th, true, 0xf0e8e0, p.color2 ? p.color2 : 0xb23a30, 0, p.rot + sx);
            }
            // the span over the gate, and piers beside the passage
            const float top = wh + 0.4f;
            Geo span = castleBox(2 * xc, top - gateH, depth, 0.06f, 1);
            aoCol(span, top - gateH, 0.8f, 1.f);
            opaque.add(planarUV(span, 2.2f), G * Mat4::translation({0, (top + gateH) / 2, 0}), stone);
            for (float sx : {-1.f, 1.f}) {
                Geo pier = castleBox(xc - pass / 2, gateH + 0.3f, depth - 0.1f, 0.05f, 1);
                opaque.add(planarUV(pier, 2.2f), G * Mat4::translation({sx * (pass / 2 + (xc - pass / 2) / 2), gateH / 2 - 0.15f, 0}), stone);
                // jamb blocks and a corbel that fakes the arch shoulder
                opaque.add(pu(castleBox(0.5f, gateH, depth + 0.3f, 0.05f), 2.f), G * Mat4::translation({sx * (pass / 2 + 0.05f), gateH / 2, 0}), stone);
                opaque.add(pu(castleBox(0.7f, 0.7f, depth + 0.3f, 0.06f), 2.f), G * Mat4::translation({sx * (pass / 2 - 0.35f), gateH - 0.3f, 0}) * Mat4::rotZ(PI / 4), stone);
            }
            for (int fr = 0; fr < 2; ++fr) {  // an arch frame on each face
                const float fz = (fr ? -1.f : 1.f) * (depth / 2 + 0.1f);
                opaque.add(pu(castleBox(pass + 1.4f, 0.5f, 0.3f, 0.05f), 2.f), G * Mat4::translation({0, gateH + 0.1f, fz}), stone);
                opaque.add(pu(castleBox(pass + 0.2f, 0.28f, 0.35f, 0.04f), 1.4f), G * Mat4::translation({0, gateH - 0.2f, fz * 0.97f}), beam);
            }
            opaque.add(pu(geoBox(pass + 0.4f, 0.3f, depth - 0.2f), 1.4f), G * Mat4::translation({0, gateH - 0.2f, 0}), beam);
            // the portcullis, raised into the arch (or down)
            {
                const float pz = depth / 2 - 0.6f, low = p.flag ? 0.1f : gateH - 1.35f;
                for (float bx = -pass / 2 + 0.3f; bx < pass / 2 - 0.1f; bx += 0.42f) {
                    opaque.add(geoBox(0.07f, gateH - 0.2f - low, 0.07f), G * Mat4::translation({bx, (low + gateH - 0.2f) / 2, pz}), iron);
                    opaque.add(geoCylinder(0.0f, 0.06f, 0.28f, 4), G * Mat4::translation({bx, low - 0.1f, pz}) * Mat4::rotX(PI), iron);
                }
                for (float by = low + 0.4f; by < gateH - 0.3f; by += 0.62f) opaque.add(geoBox(pass - 0.2f, 0.07f, 0.09f), G * Mat4::translation({0, by, pz}), iron);
            }
            // crenellations on both faces of the span, and a banner on the outside
            for (int face = 0; face < 2; ++face) {
                const float fz = (face ? -1.f : 1.f) * (depth / 2 - 0.3f);
                const int m = std::max(2, (int)(2 * xc / 1.5f));
                for (int i = 0; i < m; ++i) {
                    Geo mg = castleBox(0.8f, 1.0f, 0.6f, 0.05f, 1);
                    opaque.add(planarUV(mg, 1.6f), G * Mat4::translation({-xc + (i + 0.5f) * 2 * xc / m, top + 0.5f, fz}), stone);
                }
            }
            for (float fz : {depth / 2 + 0.14f, -depth / 2 - 0.14f}) {
                const float ch = top - gateH - 1.0f;
                opaque.add(pu(geoBox(1.5f, 0.07f, 0.07f), 1.4f), G * Mat4::translation({0, top - 0.5f, fz}), beam);
                opaque.add(castleBox(1.35f, ch, 0.04f, 0.01f), G * Mat4::translation({0, top - 0.55f - ch / 2, fz + (fz > 0 ? 0.03f : -0.03f)}),
                           mat(c.L.linen, p.color2 ? p.color2 : 0xb23a30, 1.f, 0.f, 0.f, 0.5f));
                opaque.add(castleBox(0.55f, ch * 0.3f, 0.05f, 0.01f), G * Mat4::translation({0, top - 0.55f - ch * 0.45f, fz + (fz > 0 ? 0.05f : -0.05f)}),
                           mat(c.L.flat, 0xe8c060, 0.6f, 0.f, 0.f, 0.5f));
            }
            // torchlight under the arch
            lights.push_back({G.point({0, gateH - 0.6f, 0}), {1.0f, 0.62f, 0.34f}, 9.f, 1.f, 2});
            addHalo(G.point({0, gateH - 0.6f, 0}), {1.0f, 0.65f, 0.35f}, 1.3f, 0.5f, 2);
            break;
        }
        case Piece::KEEP: {
            const float w = p.a > 0 ? p.a : 17.f, d = p.b > 0 ? p.b : 13.f, h = p.c > 0 ? p.c : 9.5f;
            const Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
            const Material stone = mat(c.L.stone, 0xf0e8e0), beam = mat(c.L.beam, 0x6a5240);
            const uint32_t hue = p.color2 ? p.color2 : 0xb23a30;
            Geo body = castleBox(w, h + 0.6f, d, 0.1f, 3);
            aoCol(body, h + 0.6f, 0.7f, 1.4f);
            opaque.add(planarUV(body, 2.2f), G * Mat4::translation({0, (h + 0.6f) / 2 - 0.6f, 0}), stone);
            opaque.add(pu(castleBox(w + 0.7f, 1.3f, d + 0.7f, 0.08f), 2.2f), G * Mat4::translation({0, 0.05f, 0}), stone);
            for (float by : {h * 0.48f, h - 1.1f})
                opaque.add(pu(castleBox(w + 0.2f, 0.26f, d + 0.2f, 0.05f), 2.2f), G * Mat4::translation({0, by, 0}), stone);
            // battlements all round
            auto merlons = [&](float cw, float cd, float cy) {
                const int nx = std::max(2, (int)(cw / 1.6f)), nz = std::max(2, (int)(cd / 1.6f));
                for (int i = 0; i < nx; ++i)
                    for (float sz : {-1.f, 1.f})
                        opaque.add(pu(castleBox(0.9f, 1.1f, 0.6f, 0.05f, 1), 1.6f), G * Mat4::translation({-cw / 2 + (i + 0.5f) * cw / nx, cy + 0.55f, sz * (cd / 2 - 0.3f)}), stone);
                for (int i = 1; i < nz - 1; ++i)
                    for (float sx : {-1.f, 1.f})
                        opaque.add(pu(castleBox(0.6f, 1.1f, 0.9f, 0.05f, 1), 1.6f), G * Mat4::translation({sx * (cw / 2 - 0.3f), cy + 0.55f, -cd / 2 + (i + 0.5f) * cd / nz}), stone);
            };
            merlons(w, d, h);
            // the inner donjon with a pyramid roof and a standard
            const float iw = w * 0.5f, id = d * 0.46f, ih = 4.2f;
            Geo inner = castleBox(iw, ih, id, 0.08f, 2);
            aoCol(inner, ih, 0.75f, 1.f);
            opaque.add(planarUV(inner, 2.2f), G * Mat4::translation({0, h + ih / 2, -d * 0.08f}), stone);
            Geo pyr = geoCylinder(0.02f, std::hypot(iw, id) * 0.62f, 3.4f, 4, false, 1);
            opaque.add(planarUV(pyr, 1.6f), G * Mat4::translation({0, h + ih + 1.6f, -d * 0.08f}) * Mat4::rotY(PI / 4 + std::atan2(id, iw) - PI / 4), mat(c.L.shingles, lighten(hue, 0.5f)));
            const float fy = h + ih + 3.2f;
            opaque.add(geoCylinder(0.05f, 0.06f, 3.6f, 6), G * Mat4::translation({0, fy + 1.4f, -d * 0.08f}), mat(c.L.flat, 0x2a2a2a, 0.5f, 0.6f));
            opaque.add(castleBox(2.0f, 1.0f, 0.04f, 0.01f), G * Mat4::translation({1.05f, fy + 2.8f, -d * 0.08f}), mat(c.L.linen, hue, 1.f, 0.f, 0.f, 0.5f));
            // corner turrets
            for (float sx : {-1.f, 1.f})
                for (float sz : {-1.f, 1.f}) {
                    const Vec3 tp = G.point({sx * w / 2, 0, sz * d / 2});
                    drawTower(*this, c, tp.x, tp.z, 2.5f, h + 2.8f, true, 0xf0e8e0, hue, 0, p.rot + sx + sz);
                }
            // the door: stone frame, planked leaves, steps
            const float dz = d / 2;
            opaque.add(castleBox(2.2f, 3.4f, 0.14f, 0.03f), G * Mat4::translation({0, 1.7f, dz + 0.08f}), mat(c.L.planks, 0x6a5040));
            for (float sx : {-1.35f, 1.35f}) opaque.add(pu(castleBox(0.5f, 3.8f, 0.5f, 0.05f), 1.4f), G * Mat4::translation({sx, 1.9f, dz + 0.2f}), stone);
            opaque.add(pu(castleBox(3.4f, 0.6f, 0.55f, 0.05f), 1.4f), G * Mat4::translation({0, 3.9f, dz + 0.2f}), stone);
            for (int i = 0; i < 3; ++i) opaque.add(pu(castleBox(4.6f - i * 0.5f, 0.28f, 1.0f, 0.04f), 1.4f), G * Mat4::translation({0, 0.0f + i * 0.2f - 0.05f, dz + 1.7f - i * 0.45f}), stone);
            opaque.add(pu(geoBox(2.6f, 0.2f, 0.2f), 1.4f), G * Mat4::translation({0, 2.9f, dz + 0.25f}), beam);
            // windows: lit slits and tall panes, front and back, and the sides
            const Material lit = mat(c.L.flat, 0xffb466, 0.3f, 0, 1.15f, 0.f);
            for (int face = 0; face < 4; ++face) {
                const Mat4 S = G * Mat4::rotY(face * PI / 2);
                const float half = (face % 2 == 0) ? d / 2 : w / 2, span = (face % 2 == 0) ? w : d;
                const int n = std::max(2, (int)(span / 4.5f));
                for (int i = 0; i < n; ++i) {
                    const float wx = -span / 2 + (i + 0.5f) * span / n;
                    if (face == 0 && std::fabs(wx) < 2.6f) continue;
                    opaque.add(castleBox(0.8f, 1.5f, 0.12f, 0.03f), S * Mat4::translation({wx, h * 0.72f, half + 0.02f}), lit);
                    opaque.add(pu(castleBox(1.1f, 0.14f, 0.24f, 0.03f), 1.4f), S * Mat4::translation({wx, h * 0.72f - 0.85f, half + 0.06f}), stone);
                    opaque.add(castleBox(0.26f, 1.0f, 0.1f, 0.02f), S * Mat4::translation({wx, h * 0.3f, half + 0.02f}), lit);
                }
            }
            addHalo(G.point({0, 3.2f, dz + 1.2f}), {1.0f, 0.65f, 0.35f}, 1.8f, 0.45f, 0);
            const bool swap = std::fabs(std::sin(p.rot)) > 0.5f;
            addBox(p.x, p.z, (swap ? d : w) / 2 + 0.4f, (swap ? w : d) / 2 + 0.4f);
            break;
        }
        case Piece::BANNER: {
            const float H = p.a > 0 ? p.a : 4.4f, cw = p.b > 0 ? p.b : 1.1f, cl = p.c > 0 ? p.c : 2.1f;
            const Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
            const Material wood = mat(c.L.beam, 0x6a5240), gold = mat(c.L.flat, 0xe0b850, 0.5f, 0.6f);
            opaque.add(pu(geoCylinder(0.05f, 0.07f, H, 6), 1.2f, true), G * Mat4::translation({0, H / 2, 0}), wood);
            opaque.add(pu(geoBox(cw + 0.3f, 0.07f, 0.07f), 1.2f), G * Mat4::translation({0, H - 0.3f, 0}), wood);
            opaque.add(geoRoundedBox(cw, cl, 0.04f, 0.01f), G * Mat4::translation({0, H - 0.35f - cl / 2, 0.02f}), mat(c.L.linen, p.color ? p.color : 0xb23a30, 1.f, 0.f, 0.f, 0.5f));
            opaque.add(geoRoundedBox(cw * 0.45f, cl * 0.22f, 0.05f, 0.01f), G * Mat4::translation({0, H - 0.35f - cl * 0.4f, 0.03f}), gold);
            opaque.add(geoRoundedBox(cw, 0.14f, 0.05f, 0.01f), G * Mat4::translation({0, H - 0.35f - cl + 0.1f, 0.03f}), gold);
            opaque.add(geoSphere(0.09f, 8, 6), G * Mat4::translation({0, H + 0.05f, 0}), gold);
            addCircle(p.x, p.z, 0.15f);
            break;
        }
        case Piece::FIELD: {
            const float w = p.a > 0 ? p.a : 8.f, d = p.b > 0 ? p.b : 7.f;
            const Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
            opaque.add(pu(geoRoundedBox(w, 0.12f, d, 0.04f, 1), 2.4f), G * Mat4::translation({0, 0.0f, 0}), mat(c.L.path, 0x6a4a36, 1.f, 0.f, 0.f, 0.4f));
            const int rows = std::max(2, (int)(w / 0.95f));
            const bool wheat = p.name == "wheat", greens = p.name == "greens", pump = p.name == "pumpkin";
            // Keep the harvest and fence, but let winter beds read as soil and spent vines, not a green slab.
            const bool winterBed = biomes()[s.biome].snow;
            const uint32_t wheatC[] = {0xd8b848, 0xe0c254, 0xc8a640}, greenC[] = {0x5f9f45, 0x78b050, 0x4f8f48},
                           winterC[] = {0x7e7455, 0x877956, 0x6d674c};
            for (int i = 0; i < rows; ++i) {
                const float rx = -w / 2 + 0.55f + i * (w - 1.1f) / std::max(1, rows - 1);
                float hh = wheat ? c.rand(0.8f, 1.05f) : greens ? 0.34f : pump ? 0.2f : 0.2f;
                if (winterBed && !wheat) hh *= 0.52f;
                uint32_t col = wheat ? wheatC[c.rng.nextU() % 3] : (greens || pump) ? (winterBed ? winterC : greenC)[c.rng.nextU() % 3] : 0x5e4130;
                Geo g = geoRoundedBox(wheat ? 0.6f : 0.55f, hh, d - 0.9f, hh * 0.45f, 2);
                aoCol(g, hh, 0.6f, hh);
                opaque.add(g, G * Mat4::translation({rx, 0.04f + hh / 2, 0}), mat(c.L.flat, col, 1.f, 0.f, 0.f, 0.5f));
                if (pump)
                    for (float rz = -d / 2 + 1.0f; rz < d / 2 - 0.8f; rz += 1.3f)
                        opaque.add(geoSphere(0.26f, 8, 6), G * Mat4::translation({rx + c.rand(-0.1f, 0.1f), 0.10f + hh, rz + c.rand(-0.2f, 0.2f)}) * Mat4::scale({1.f, 0.8f, 1.f}), mat(c.L.flat, 0xe8802a, 1.f, 0.f, 0.f, 0.5f));
                if (!wheat && !greens && !pump)
                    for (float rz = -d / 2 + 0.8f; rz < d / 2 - 0.6f; rz += 0.8f)
                        opaque.add(geoRoundedBox(0.2f, 0.12f, 0.2f, 0.04f, 1), G * Mat4::translation({rx, 0.08f + hh, rz}), mat(c.L.flat, winterBed ? 0x8f8669 : 0x6fae48, 1.f, 0.f, 0.f, 0.5f));
            }
            if (p.flag) {  // a scarecrow
                const Material wood = mat(c.L.beam, 0x7a6048), straw = mat(c.L.flat, 0xe0c060, 1.f, 0.f, 0.f, 0.6f);
                opaque.add(pu(geoCylinder(0.04f, 0.05f, 2.1f, 6), 1.2f, true), G * Mat4::translation({0, 1.05f, 0}), wood);
                opaque.add(pu(geoBox(1.5f, 0.07f, 0.07f), 1.2f), G * Mat4::translation({0, 1.65f, 0}), wood);
                opaque.add(geoRoundedBox(0.5f, 0.7f, 0.3f, 0.08f), G * Mat4::translation({0, 1.3f, 0}), mat(c.L.linen, 0x7a8aa8, 1.f, 0.f, 0.f, 0.6f));
                opaque.add(geoSphere(0.2f, 8, 6), G * Mat4::translation({0, 1.95f, 0}), straw);
                opaque.add(geoCylinder(0.02f, 0.34f, 0.16f, 10), G * Mat4::translation({0, 2.18f, 0}), mat(c.L.leather, 0x4a3828, 1.f, 0.f, 0.f, 0.6f));
                opaque.add(geoCylinder(0.0f, 0.2f, 0.3f, 8), G * Mat4::translation({0, 2.35f, 0}), mat(c.L.leather, 0x4a3828, 1.f, 0.f, 0.f, 0.6f));
                addCircle(p.x, p.z, 0.2f);
            }
            break;
        }
        case Piece::FOUNTAIN: {
            const float r = p.a > 0 ? p.a : 2.6f;
            const Material stone = mat(c.L.stone, 0xf0e8e0);
            const Mat4 G = Mat4::translation({p.x, y, p.z});
            opaque.add(pu(geoCylinder(r + 0.7f, r + 0.8f, 0.24f, 20), 2.f), G * Mat4::translation({0, 0.1f, 0}), stone);
            opaque.add(pu(geoCylinder(r, r + 0.08f, 0.85f, 20), 2.f), G * Mat4::translation({0, 0.5f, 0}), stone);
            opaque.add(pu(geoCylinder(r + 0.22f, r + 0.22f, 0.14f, 20), 2.f), G * Mat4::translation({0, 0.95f, 0}), stone);
            opaque.add(geoDisc(r - 0.12f, 20), G * Mat4::translation({0, 0.8f, 0}), mat(c.L.flat, 0x58b8d0, 0.15f, 0.f, 0.22f, 0.3f));
            opaque.add(pu(geoCylinder(0.45f, 0.6f, 1.6f, 12), 1.6f), G * Mat4::translation({0, 1.5f, 0}), stone);
            opaque.add(pu(geoCylinder(1.25f, 0.35f, 0.4f, 16), 1.6f), G * Mat4::translation({0, 2.2f, 0}), stone);
            opaque.add(geoDisc(1.1f, 16), G * Mat4::translation({0, 2.38f, 0}), mat(c.L.flat, 0x58b8d0, 0.15f, 0.f, 0.22f, 0.3f));
            opaque.add(pu(geoCylinder(0.18f, 0.28f, 0.9f, 10), 1.6f), G * Mat4::translation({0, 2.75f, 0}), stone);
            opaque.add(pu(geoSphere(0.3f, 10, 8), 1.6f), G * Mat4::translation({0, 3.3f, 0}), stone);
            // a thin jet of water
            opaque.add(geoCylinder(0.03f, 0.04f, 0.5f, 6), G * Mat4::translation({0, 3.7f, 0}), mat(c.L.flat, 0xbfeaf5, 0.2f, 0.f, 0.4f, 0.f));
            addCircle(p.x, p.z, r + 0.8f);
            break;
        }
        case Piece::POOL: {
            const float r = p.a > 0 ? p.a : 5.f;
            const Material sand = mat(c.L.sandstone, 0xf0e0c0), stone = mat(c.L.stone, 0xf0e8e0);
            const Mat4 G = Mat4::translation({p.x, y, p.z});
            opaque.add(pu(geoCylinder(r + 1.6f, r + 2.2f, 0.1f, 24), 2.4f), G * Mat4::translation({0, 0.0f, 0}), sand);
            const int n = 16;
            for (int i = 0; i < n; ++i) {
                const float a = i * 2 * PI / n;
                Geo bg = geoRoundedBox(2 * PI * r / n + 0.15f, 0.42f + c.rand(0.f, 0.12f), 0.7f, 0.08f, 1);
                opaque.add(pu(bg, 1.8f), G * Mat4::translation({std::cos(a) * r, 0.18f, std::sin(a) * r}) * Mat4::rotY(PI / 2 - a), stone);
            }
            opaque.add(geoDisc(r - 0.1f, 24), G * Mat4::translation({0, 0.2f, 0}), mat(c.L.flat, 0x3fa8c0, 0.15f, 0.f, 0.25f, 0.3f));
            // reeds
            for (int i = 0; i < 9; ++i) {
                const float a = c.rand(0, 6.28f);
                opaque.add(geoCylinder(0.02f, 0.03f, c.rand(0.9f, 1.5f), 5), G * Mat4::translation({std::cos(a) * (r - 0.7f), 0.7f, std::sin(a) * (r - 0.7f)}), mat(c.L.flat, 0x6a9a48, 1.f, 0.f, 0.f, 0.4f));
            }
            addCircle(p.x, p.z, r + 0.3f);
            break;
        }
        case Piece::PALISADE: {
            Vec3 a{p.x, 0, p.z}, b{p.a, 0, p.b};
            const float len = length(b - a), hgt = p.c > 0 ? p.c : 3.4f;
            if (len < 0.2f) break;
            const Vec3 dir = (b - a) * (1.f / len);
            const Material wood = mat(c.L.barkPine, 0xb8a898);
            const int n = std::max(2, (int)std::ceil(len / 0.46f));
            for (int i = 0; i <= n; ++i) {
                const Vec3 q = a + dir * (len * i / n);
                const float hh = hgt * c.rand(0.86f, 1.12f);
                Geo lg = geoCylinder(0.19f, 0.23f, hh, 6);
                const Mat4 T = Mat4::translation({q.x, height(q.x, q.z) + hh / 2 - 0.3f, q.z}) * Mat4::rotY(c.rand(0, 3)) * Mat4::rotZ(c.rand(-0.03f, 0.03f));
                opaque.add(planarUV(lg, 1.2f, true), T, wood);
                Geo tip = geoCylinder(0.0f, 0.19f, 0.55f, 6);
                opaque.add(planarUV(tip, 1.2f, true), T * Mat4::translation({0, hh / 2 + 0.27f, 0}), wood);
            }
            for (float ry : {0.9f, 2.3f}) {
                const Vec3 pa{a.x, height(a.x, a.z) + ry, a.z}, pb{b.x, height(b.x, b.z) + ry, b.z};
                opaque.add(pu(geoBox(0.1f, length(pb - pa), 0.1f), 1.2f, true), Mat4::translation((pa + pb) * 0.5f + Vec3{dir.z, 0, -dir.x} * 0.22f) * Mat4::alignY(pb - pa), mat(c.L.beam, 0x6a5240));
            }
            addSegment(a.x, a.z, b.x, b.z, 0.35f);
            break;
        }
        case Piece::PALM: {
            const float sc = p.a > 0 ? p.a : 1.f;
            const Material bark = mat(c.L.barkOak, 0xb09070), leaf = mat(c.L.flat, 0x4f9a3a, 1.f, 0.f, 0.f, 0.7f), leaf2 = mat(c.L.flat, 0x6ab048, 1.f, 0.f, 0.f, 0.7f);
            const float lean = c.rand(0.1f, 0.22f), la = p.rot;
            Vec3 pos{p.x, y - 0.2f, p.z};
            const int segs = 6;
            const float segH = 1.05f * sc;
            for (int i = 0; i < segs; ++i) {
                const float t = (float)i / segs;
                const Vec3 dir = normalize({std::cos(la) * lean * (1 + t), 1.f, std::sin(la) * lean * (1 + t)});
                Geo sg = geoCylinder(0.2f * sc * (1 - t * 0.35f), 0.23f * sc * (1 - t * 0.35f), segH * 1.08f, 8);
                opaque.add(planarUV(sg, 1.2f, true), Mat4::translation(pos + dir * (segH / 2)) * Mat4::alignY(dir), bark);
                pos = pos + dir * segH;
            }
            const int fronds = 9;
            for (int i = 0; i < fronds; ++i) {
                const float a = i * 2 * PI / fronds + c.rand(-0.2f, 0.2f);
                const float len = c.rand(2.3f, 3.0f) * sc;
                const Mat4 F = Mat4::translation(pos) * Mat4::rotY(PI / 2 - a);
                opaque.add(geoRoundedBox(0.04f, 0.07f, len * 0.5f, 0.01f), F * Mat4::translation({0, 0.35f * sc, len * 0.22f}) * Mat4::rotX(-0.55f), leaf);
                for (float side : {-1.f, 1.f})
                    opaque.add(geoRoundedBox(0.5f * sc, 0.03f, len * 0.5f, 0.01f, 1),
                               F * Mat4::translation({side * 0.12f * sc, 0.5f * sc, len * 0.3f}) * Mat4::rotX(-0.3f) * Mat4::rotZ(side * -0.5f), i % 2 ? leaf : leaf2);
                opaque.add(geoRoundedBox(0.34f * sc, 0.03f, len * 0.55f, 0.01f, 1), F * Mat4::translation({0, 0.12f * sc, len * 0.75f}) * Mat4::rotX(0.95f), i % 2 ? leaf2 : leaf);
            }
            for (int i = 0; i < 3; ++i) opaque.add(geoSphere(0.14f * sc, 8, 6), Mat4::translation(pos + Vec3{c.rand(-0.2f, 0.2f), -0.2f, c.rand(-0.2f, 0.2f)}), mat(c.L.flat, 0x7a5a30, 1.f, 0.f, 0.f, 0.6f));
            addCircle(p.x, p.z, 0.3f * sc);
            break;
        }
        case Piece::BEAM: {
            const Vec3 a{p.x, height(p.x, p.z) + std::max(0.f, p.c), p.z}, b{p.a, height(p.a, p.b) + std::max(0.f, p.d), p.b};
            const float len = length(b - a);
            if (len < 0.1f) break;
            const bool charred = p.name == "char";
            opaque.add(pu(geoBox(0.22f, len, 0.22f), 1.4f, true), Mat4::translation((a + b) * 0.5f) * Mat4::alignY(b - a), mat(c.L.beam, charred ? 0x2e2824 : 0x8a7a68));
            break;
        }
        case Piece::CAIRN: makeCairn(c, p.x, p.z, p.a > 0 ? p.a : 1.f); break;
        case Piece::SHRINE: makeShrine(c, p.x, p.z, p.rot); break;
        case Piece::WELL: {
            const Material stone = mat(c.L.stone, 0xd8d0c8), wood = mat(c.L.beam, 0x8a7a68), roof = mat(c.L.shingles, 0xd8d0c8);
            Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
            Geo ring = geoCylinder(0.95f, 1.0f, 0.8f, 14);
            opaque.add(planarUV(ring, 1.2f), G * Mat4::translation({0, 0.4f, 0}), stone);
            opaque.add(geoDisc(0.8f, 14), G * Mat4::translation({0, 0.62f, 0}), mat(c.L.flat, 0x10181c, 0.2f));
            for (float sx : {-0.85f, 0.85f}) {
                Geo post = geoBox(0.14f, 2.1f, 0.14f);
                opaque.add(planarUV(post, 1.2f), G * Mat4::translation({sx, 1.05f, 0}), wood);
            }
            Geo bar = geoCylinder(0.06f, 0.06f, 1.8f, 8);
            opaque.add(bar, G * Mat4::translation({0, 1.6f, 0}) * Mat4::rotZ(PI / 2), wood);
            for (float s2 : {-1.f, 1.f}) {
                Geo sl = geoRoundedBox(2.3f, 0.08f, 0.9f, 0.02f, 1);
                opaque.add(planarUV(sl, 1.2f), G * Mat4::translation({0, 2.25f, s2 * 0.38f}) * Mat4::rotX(s2 * 0.6f), roof);
            }
            addCircle(p.x, p.z, 1.05f);
            break;
        }
        case Piece::STALL: {
            const Material wood = mat(c.L.beam, 0x9c8a78), cloth = mat(c.L.linen, p.color ? p.color : 0xb04030);
            Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
            for (float sx : {-1.2f, 1.2f})
                for (float sz : {-0.7f, 0.7f}) {
                    Geo post = geoBox(0.1f, sz < 0 ? 2.5f : 2.1f, 0.1f);
                    opaque.add(post, G * Mat4::translation({sx, sz < 0 ? 1.25f : 1.05f, sz}), wood);
                }
            Geo counter = geoRoundedBox(2.6f, 0.9f, 0.7f, 0.03f, 1);
            opaque.add(planarUV(counter, 1.2f), G * Mat4::translation({0, 0.45f, 0.4f}), mat(c.L.planks, 0xc0a888));
            Geo aw = geoRoundedBox(2.9f, 0.06f, 1.9f, 0.02f, 1);
            opaque.add(aw, G * Mat4::translation({0, 2.35f, 0}) * Mat4::rotX(-0.2f), cloth);
            place(c, "basket", p.x + std::cos(p.rot) * 0.6f, p.z - std::sin(p.rot) * 0.6f, p.rot, 0.8f, 0.f, 0.9f);
            addBox(p.x, p.z, 1.4f, 1.4f);
            break;
        }
        case Piece::TENT: {
            const float sz = p.a > 0 ? p.a : 1.6f;
            const Material cloth = mat(c.L.linen, p.color ? p.color : 0xd8c8a8);
            if (p.flag) {  // a long A-frame tent
                const float hw = sz * 1.0f, ridge = sz * 1.2f, len = sz * 2.2f;
                const float slope = std::atan2(ridge, hw), sl = std::hypot(ridge, hw);
                const Mat4 G = Mat4::translation({p.x, y, p.z}) * Mat4::rotY(p.rot);
                for (float sd : {-1.f, 1.f})
                    opaque.add(geoRoundedBox(0.05f, sl + 0.25f, len, 0.02f, 1), G * Mat4::translation({sd * hw / 2, ridge / 2 - 0.05f, 0}) * Mat4::rotZ(-sd * (PI / 2 - slope)), cloth);
                for (float sd : {-1.f, 1.f}) {
                    Geo gb = gablePrism(0.05f, 2 * hw, ridge);
                    opaque.add(gb, G * Mat4::translation({0, 0, sd * len / 2}) * Mat4::rotY(PI / 2), sd > 0 ? mat(c.L.flat, 0x2a2018, 1.f, 0.f, 0.f, 0.6f) : cloth);
                }
                opaque.add(pu(geoCylinder(0.04f, 0.04f, len + 0.6f, 6), 1.2f), G * Mat4::translation({0, ridge, 0}) * Mat4::rotX(PI / 2), mat(c.L.beam, 0x6a5a48));
                addCircle(p.x, p.z, hw * 1.05f);
                break;
            }
            Geo cone = geoCylinder(0.02f, sz * 1.3f, sz * 1.5f, 4, false, 1);
            opaque.add(planarUV(cone, 1.4f), Mat4::translation({p.x, y + sz * 0.75f - 0.05f, p.z}) * Mat4::rotY(p.rot + PI / 4), cloth);
            Geo pole = geoCylinder(0.04f, 0.04f, 0.5f, 6);
            opaque.add(pole, Mat4::translation({p.x, y + sz * 1.5f + 0.2f, p.z}), mat(c.L.beam, 0x6a5a48));
            addCircle(p.x, p.z, sz * 0.95f);
            break;
        }
        case Piece::BLOCK: {
            int layer = c.L.stone;
            if (p.name == "wood") layer = c.L.planks;
            else if (p.name == "plaster") layer = c.L.plaster;
            else if (p.name == "sandstone") layer = c.L.sandstone;
            const float w = p.a > 0 ? p.a : 2.f, h = p.b > 0 ? p.b : 2.f, d = p.c > 0 ? p.c : 2.f;
            Geo g = geoRoundedBox(w, h, d, 0.05f, 1);
            opaque.add(planarUV(g, 2.f), Mat4::translation({p.x, y + p.d + h / 2 - (p.d > 0 ? 0.f : 0.2f), p.z}) * Mat4::rotY(p.rot), mat(layer, p.color ? p.color : 0xffffff));
            if (p.d > 1.0f) break;
            bool swap = std::fabs(std::sin(p.rot)) > 0.5f;
            if (std::fabs(std::sin(p.rot * 2)) < 0.1f) addBox(p.x, p.z, (swap ? d : w) / 2, (swap ? w : d) / 2);
            else addCircle(p.x, p.z, std::max(w, d) * 0.5f);
            break;
        }
    }
}

}  // namespace ash

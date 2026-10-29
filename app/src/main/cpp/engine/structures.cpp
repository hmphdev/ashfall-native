#include "structures.h"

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

struct Layout {
    const Structure& s;
    std::vector<Piece>& out;
    Rng rng;
    Piece& add(Piece::Type t, float lx, float lz, float rot = 0) {
        Piece p;
        p.type = t;
        p.x = s.x + lx;
        p.z = s.z + lz;
        p.rot = rot;
        out.push_back(p);
        return out.back();
    }
    // a street from local a to local b, split into short pieces
    void street(float ax, float az, float bx, float bz, float half = 1.6f, bool cobbles = false) {
        float len = std::hypot(bx - ax, bz - az);
        int n = std::max(1, (int)std::ceil(len / 8.f));
        for (int i = 0; i < n; ++i) {
            float t0 = (float)i / n, t1 = (float)(i + 1) / n;
            Piece& p = add(Piece::STREET, lerpf(ax, bx, t0), lerpf(az, bz, t0));
            p.a = s.x + lerpf(ax, bx, t1);
            p.b = s.z + lerpf(az, bz, t1);
            p.c = half;
            p.flag = cobbles;
        }
    }
    // a wall from local a to local b, split into runs of at most ~10 m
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
    void person(float lx, float lz, float rot, const char* role, const char* mesh = "") {
        Piece& p = add(Piece::PERSON, lx, lz, rot);
        p.role = role;
        p.name = mesh;
    }
    // a house beside a street, its door towards it; side: which way the door faces (0 +z, 1 +x, 2 -z, 3 -x)
    void house(float lx, float lz, int side, bool big = false) {
        static const float rots[4] = {0, PI / 2, PI, -PI / 2};
        Piece& p = add(Piece::HOUSE, lx, lz, rots[side & 3]);
        p.a = big ? rng.range(5.0f, 5.6f) : rng.range(3.9f, 4.8f);
        p.b = big ? rng.range(5.0f, 5.8f) : rng.range(4.3f, 5.2f);
        p.c = big ? 3.0f : rng.range(2.5f, 2.9f);
        p.d = rng.range(1.5f, 1.95f);
        p.lit = rng.next() < 0.7f;
        p.flag = rng.next() < 0.6f;
    }
};

const char* kVillageRoles[] = {"farmer", "innkeeper", "blacksmith", "herbalist", "hunter", "elder", "child",
                               "apprentice", "merchant", "fisher", "weaver", "miller"};
const char* kCityRoles[] = {"merchant", "guard", "scholar", "noble", "priest", "bard", "blacksmith", "innkeeper",
                            "street kid", "healer", "baker", "scribe"};
const char* kCampRoles[] = {"traveller", "hunter", "merchant", "pilgrim", "scout", "wandering bard"};

void village(Layout& L, bool city) {
    const Structure& s = L.s;
    const float R = s.radius;
    // a crossroads: streets out to the edge on all four sides
    L.street(0, -R, 0, R, 1.7f, city);
    L.street(-R, 0, R, 0, 1.7f, city);
    // the heart of the place: a fire (the spawn village keeps the old fire everyone gathers at), or a well
    if (s.spawn) {
        L.add(Piece::FIRE, -4.5f, -4.5f).a = 1.5f;
        L.person(-2.6f, -3.3f, -2.2f, "keeper of the Ashfall fire", "mara");
        L.add(Piece::PROP, -6.8f, -2.9f, 0.25f).name = "bench";
        L.add(Piece::LANTERN, 3.4f, 3.2f);
    } else if (L.rng.next() < 0.5f) {
        L.add(Piece::WELL, 4.2f, 4.2f);
        L.add(Piece::LANTERN, -3.4f, 3.2f);
    } else {
        L.add(Piece::FIRE, 4.6f, -4.6f).a = 1.2f;
        L.add(Piece::PROP, 6.6f, -3.0f, 0.4f).name = "bench";
    }
    // houses along each arm, doors towards the street
    int people = 0;
    const int maxPeople = city ? 9 : 6;
    const float step = city ? 7.5f : 9.f;
    for (int arm = 0; arm < 4; ++arm) {
        for (float d = 9.f; d < R - 3.f; d += step + L.rng.range(-1.f, 1.5f)) {
            for (int side = -1; side <= 1; side += 2) {
                if (L.rng.next() < (city ? 0.08f : 0.3f)) continue;
                float off = 6.6f + L.rng.range(-0.4f, 0.6f);
                float lx, lz;
                int door;
                switch (arm) {
                    case 0: lx = side * off; lz = -d; door = side > 0 ? 3 : 1; break;   // north arm
                    case 1: lx = d; lz = side * off; door = side > 0 ? 2 : 0; break;    // east arm
                    case 2: lx = side * off; lz = d; door = side > 0 ? 3 : 1; break;    // south arm
                    default: lx = -d; lz = side * off; door = side > 0 ? 2 : 0; break;  // west arm
                }
                L.house(lx, lz, door, city && L.rng.next() < 0.3f);
                // a yard thing beside some houses
                float r = L.rng.next();
                float px = lx + (arm % 2 ? L.rng.range(-2.5f, 2.5f) : side * 3.4f);
                float pz = lz + (arm % 2 ? side * 3.4f : L.rng.range(-2.5f, 2.5f));
                if (r < 0.2f) L.add(Piece::WOODPILE, px, pz, (arm % 2) ? 0.f : PI / 2);
                else if (r < 0.4f) { Piece& b = L.add(Piece::PROP, px, pz, L.rng.range(0, 6)); b.name = "barrel"; b.b = 0.9f; }
                else if (r < 0.5f) { Piece& b = L.add(Piece::PROP, px, pz, L.rng.range(0, 6)); b.name = "crate"; b.b = 0.8f; }
                // someone standing out front
                if (people < maxPeople && L.rng.next() < 0.45f) {
                    float fx = lx * 0.62f, fz = lz * 0.62f;
                    if (arm % 2) fz = lz * 0.45f; else fx = lx * 0.45f;
                    const char** roles = city ? kCityRoles : kVillageRoles;
                    L.person(fx + L.rng.range(-0.5f, 0.5f), fz + L.rng.range(-0.5f, 0.5f), L.rng.range(-PI, PI),
                             roles[L.rng.nextU() % 12]);
                    people++;
                }
            }
        }
    }
    // a couple of fences and lanterns where the streets leave
    L.add(Piece::LANTERN, 2.6f, R - 6.f);
    L.add(Piece::LANTERN, -2.6f, -R + 6.f);
    if (!city) {
        L.add(Piece::FENCE, -3.2f, R - 2.f);
        L.out.back().a = s.x - 3.2f; L.out.back().b = s.z + R - 9.f;
        L.add(Piece::FENCE, 3.2f, R - 2.f);
        L.out.back().a = s.x + 3.2f; L.out.back().b = s.z + R - 8.f;
    }
    if (city) {
        // first pass at the walls: a stone ring with towers at the corners and gaps for the streets
        const float W = R - 4.f, gap = 3.2f;
        const float c[4][2] = {{-W, -W}, {W, -W}, {W, W}, {-W, W}};
        for (int i = 0; i < 4; ++i) {
            const float* a = c[i];
            const float* b = c[(i + 1) % 4];
            float mx = (a[0] + b[0]) / 2, mz = (a[1] + b[1]) / 2;
            float dx = (b[0] - a[0]), dz = (b[1] - a[1]);
            float len = std::hypot(dx, dz);
            dx /= len; dz /= len;
            L.wall(a[0], a[1], mx - dx * gap, mz - dz * gap, 6.5f, 1.8f, true);
            L.wall(mx + dx * gap, mz + dz * gap, b[0], b[1], 6.5f, 1.8f, true);
            Piece& t = L.add(Piece::TOWER, a[0], a[1]);
            t.a = 2.8f; t.b = 10.f; t.flag = true; t.landmark = true;
            for (int g = -1; g <= 1; g += 2) {
                Piece& gt = L.add(Piece::TOWER, mx + dx * (gap + 1.2f) * g, mz + dz * (gap + 1.2f) * g);
                gt.a = 1.9f; gt.b = 8.5f; gt.flag = false; gt.landmark = true;
            }
            L.person(mx - dz * 2.2f + dx * 2.4f, mz + dx * 2.2f + dz * 2.4f, std::atan2(dz, -dx), "gate guard");
        }
    }
}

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
    }
    L.person(std::sin(face) * 1.7f + std::cos(face) * 1.1f, std::cos(face) * 1.7f - std::sin(face) * 1.1f, face,
             kCampRoles[L.rng.nextU() % 6]);
}

void outpost(Layout& L) {
    Piece& t = L.add(Piece::TOWER, 0, 0);
    t.a = 3.2f; t.b = 12.f; t.flag = true; t.landmark = true;
    L.house(7.5f, 2.f, 3);
    L.add(Piece::FIRE, 4.f, -6.f).a = 1.1f;
    L.add(Piece::WOODPILE, 9.5f, -4.f, 0.f);
    L.person(2.f, -5.f, 0.4f, "watchman");
    L.person(6.f, -8.f, -2.4f, "scout");
}

void ruins(Layout& L) {
    for (int i = 0; i < 7; ++i) {
        float a = L.rng.range(0, PI * 2), r = L.rng.range(4.f, L.s.radius - 4.f);
        float len = L.rng.range(4.f, 9.f), dir = L.rng.range(0, PI);
        float x = std::cos(a) * r, z = std::sin(a) * r;
        Piece& w = L.add(Piece::RUIN_WALL, x, z);
        w.a = L.s.x + x + std::cos(dir) * len;
        w.b = L.s.z + z + std::sin(dir) * len;
        w.c = L.rng.range(1.6f, 4.f);
        w.d = 0.7f;
        w.landmark = true;
    }
    L.add(Piece::FIRE, 0, 0).a = 1.4f;
    L.person(1.8f, 2.4f, 2.8f, "mercenary");
}

void oasis(Layout& L) {
    for (int i = 0; i < 4; ++i) {
        float a = i * PI / 2 + 0.4f;
        Piece& t = L.add(Piece::TENT, std::cos(a) * 9.f, std::sin(a) * 9.f, a + PI / 2);
        t.a = 2.2f;
        t.color = i % 2 ? 0xe8d8b8 : 0xc87850;
    }
    L.add(Piece::FIRE, 0, 0).a = 1.2f;
    L.add(Piece::WELL, 5.f, -3.f);
    L.add(Piece::STALL, -5.f, 4.f, 0.5f).color = 0x2f6f8f;
    L.person(2.f, 2.f, 0.8f, "merchant");
    L.person(-3.f, -2.f, -2.f, "traveller");
}

void shrine(Layout& L) {
    L.add(Piece::SHRINE, 0, 0, L.rng.range(0, PI)).a = (float)L.s.ember;
    for (int i = 0; i < 2; ++i) {
        float a = L.rng.range(0, PI * 2);
        L.add(Piece::CAIRN, std::cos(a) * 6.f, std::sin(a) * 6.f).a = 1.f;
    }
}

}  // namespace

void layoutStructure(const Structure& s, const WorldGen& gen, std::vector<Piece>& out) {
    (void)gen;
    Layout L{s, out, Rng(s.seed ^ 0xA5A5u)};
    switch (s.kind) {
        case StructureKind::CAMP: camp(L); break;
        case StructureKind::VILLAGE: village(L, false); break;
        case StructureKind::CITY: village(L, true); break;
        case StructureKind::OUTPOST: outpost(L); break;
        case StructureKind::RUINS: ruins(L); break;
        case StructureKind::OASIS: oasis(L); break;
        case StructureKind::SHRINE: shrine(L); break;
        default: break;
    }
}

// ---------------------------------------------------------------- pieces

void World::buildPiece(BuildContext& c, const Piece& p, const Structure& s) {
    const float y = height(p.x, p.z);
    switch (p.type) {
        case Piece::HOUSE:
            buildHouse(c, p.x, p.z, p.rot, p.lit, p.flag, p.a > 0 ? p.a : 4.4f, p.b > 0 ? p.b : 4.9f, p.c > 0 ? p.c : 2.8f,
                       p.d > 0 ? p.d : 1.75f, p.color ? p.color : 0xfff4e6, p.color2 ? p.color2 : 0xe8e0d8);
            break;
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
                    g.addVertex(q, {0, 1, 0}, {q.x / 2.4f, q.z / 2.4f});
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
                                                   : mat(c.L.path, 0xffffff, 1.f, 0.f, 0.f, 0.f));
            break;
        }
        case Piece::RUIN_WALL: makeRuinWall(c, {p.x, 0, p.z}, {p.a, 0, p.b}, p.c > 0 ? p.c : 2.f, p.d > 0 ? p.d : 0.6f, p.x * 0.31f); break;
        case Piece::WALL: {
            const Material stone = mat(c.L.stone, p.color ? p.color : 0xe0d8d0);
            Vec3 a{p.x, 0, p.z}, b{p.a, 0, p.b};
            Vec3 d = b - a;
            float len = length(d);
            if (len < 0.1f) break;
            float yaw = std::atan2(d.x, d.z);
            const float h = p.c > 0 ? p.c : 5.f, t = p.d > 0 ? p.d : 1.5f;
            Vec3 mid = (a + b) * 0.5f;
            float gy = std::min(height(a.x, a.z), height(b.x, b.z)) - 0.4f;
            Geo g = geoRoundedBox(t, h + 0.4f, len + 0.1f, 0.06f, 1);
            g.col.assign(g.p.size(), Vec3{1, 1, 1});
            for (size_t k = 0; k < g.p.size(); ++k)
                g.col[k] = Vec3{1, 1, 1} * lerpf(0.7f, 1.f, smoothstep(-h / 2, 1.f - h / 2, g.p[k].y));
            opaque.add(planarUV(g, 2.2f), Mat4::translation({mid.x, gy + (h + 0.4f) / 2, mid.z}) * Mat4::rotY(yaw), stone);
            if (p.flag) {  // battlements along the outer edge
                int m = std::max(1, (int)(len / 1.3f));
                for (int i = 0; i < m; ++i) {
                    float tt = (i + 0.5f) / m - 0.5f;
                    Geo mg = geoRoundedBox(t * 0.35f, 0.9f, 0.7f, 0.04f, 1);
                    opaque.add(planarUV(mg, 1.6f), Mat4::translation({mid.x, gy + h + 0.4f + 0.45f, mid.z}) * Mat4::rotY(yaw) *
                               Mat4::translation({t * 0.32f, 0, tt * len}), stone);
                }
            }
            addSegment(a.x, a.z, b.x, b.z, t * 0.5f + 0.1f);
            break;
        }
        case Piece::TOWER: {
            const Material stone = mat(c.L.stone, p.color ? p.color : 0xe0d8d0);
            const float r = p.a > 0 ? p.a : 2.5f, h = p.b > 0 ? p.b : 9.f;
            Geo g = geoCylinder(r, r * 1.06f, h + 0.6f, 16, false, 2);
            opaque.add(planarUV(g, 2.2f), Mat4::translation({p.x, y - 0.6f + (h + 0.6f) / 2, p.z}), stone);
            if (p.flag) {
                Geo roof = geoCylinder(0.f, r + 0.55f, r * 1.5f, 16, false, 1);
                opaque.add(planarUV(roof, 1.6f), Mat4::translation({p.x, y + h + r * 0.75f, p.z}), mat(c.L.shingles, p.color2 ? p.color2 : 0xb07060));
            } else {
                for (int i = 0; i < 10; ++i) {
                    float a = i * PI / 5;
                    Geo mg = geoRoundedBox(0.6f, 0.9f, 0.5f, 0.04f, 1);
                    opaque.add(planarUV(mg, 1.6f), Mat4::translation({p.x + std::cos(a) * (r - 0.2f), y + h + 0.45f, p.z + std::sin(a) * (r - 0.2f)}) *
                               Mat4::rotY(-a), stone);
                }
            }
            // a lit arrow-slit window or two
            for (int i = 0; i < 2; ++i) {
                float a = p.rot + i * PI;
                Vec3 wp{p.x + std::cos(a) * r * 1.01f, y + h * 0.6f, p.z + std::sin(a) * r * 1.01f};
                opaque.add(geoRoundedBox(0.3f, 0.9f, 0.1f, 0.02f), Mat4::translation(wp) * Mat4::rotY(PI / 2 - a),
                           mat(c.L.flat, 0xffb466, 0.3f, 0, 1.15f, 0.f));
            }
            addCircle(p.x, p.z, r + 0.15f);
            break;
        }
        case Piece::CAIRN: makeCairn(c, p.x, p.z, p.a > 0 ? p.a : 1.f); break;
        case Piece::SHRINE: makeShrine(c, p.x, p.z, p.rot, (int)p.a); break;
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
            Geo cone = geoCylinder(0.02f, sz * 1.3f, sz * 1.5f, 4, false, 1);
            opaque.add(planarUV(cone, 1.4f), Mat4::translation({p.x, y + sz * 0.75f - 0.05f, p.z}) * Mat4::rotY(p.rot + PI / 4),
                       mat(c.L.linen, p.color ? p.color : 0xd8c8a8));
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
            opaque.add(planarUV(g, 2.f), Mat4::translation({p.x, y + h / 2 - 0.2f, p.z}) * Mat4::rotY(p.rot), mat(layer, p.color ? p.color : 0xffffff));
            bool swap = std::fabs(std::sin(p.rot)) > 0.5f;
            if (std::fabs(std::sin(p.rot * 2)) < 0.1f) addBox(p.x, p.z, (swap ? d : w) / 2, (swap ? w : d) / 2);
            else addCircle(p.x, p.z, std::max(w, d) * 0.5f);
            break;
        }
    }
}

}  // namespace ash

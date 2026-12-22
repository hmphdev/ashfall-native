#include "fractal_tree.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <unordered_map>

#include "platform.h"

namespace ash {
namespace {

// ---------------------------------------------------------------------------
// Growth parameters per family, sized to the pack trees they replace (measured
// heights from tools/assets/stylized_vegetation.py: oak 7.9-8.7 m, pine
// 9-14 m, fir 8.5-11 m, palm 7.7-11.7 m, deadtree 5-8 m, acacia 5.7-9 m,
// redwood 26-38 m, cherry 4.8-7.3 m, snowpine 9-14 m); the pack mesh's
// footprint still drives seating/keep-out/collision, so the collar must
// roughly match. rootDrop buries the base like the pack tubes do (y=-0.3).
// Tier 0 = full recursion, tier 1 = truncated growth, tier 2 = far silhouette.
// ---------------------------------------------------------------------------
enum class LeafKind { Clump, Pine, Palm, None };

struct FractalParams {
    const char* family;
    float trunkH;       // total trunk height (pack-matched)
    float trunkR;       // base radius
    float rootDrop;     // buried root segment length below y=0
    int depth;          // recursion depth (tier 0)
    float branchAng;    // spread angle from parent dir (radians)
    float lenRatio;     // child length / parent length
    float radRatio;     // child radius / parent radius
    int branches;       // children per node
    float leafR;        // grow-card half-size at tips (0 = no grow cards)
    uint32_t barkCol;   // near-white tint: the bark slices are already coloured
    int barkSlice;      // index into FractalLayers bark fields (see kBarkSlices)
    float lean;         // trunk lean amount
    LeafKind kind;      // which cutout leaf machinery to use
    float crownFrac;    // pine: fraction of trunkH where the bough tiers start
    float crownRad;     // acacia: umbrella canopy half-width (0 = grow-driven)
};

enum BarkSlice : int {
    BK_OAK = 0, BK_PINE, BK_REDWOOD, BK_PALM, BK_CHERRY, BK_CHARRED,
};
const int FractalLayers::*kBarkSlices[] = {
    &FractalLayers::barkOak, &FractalLayers::barkPine, &FractalLayers::barkRedwood,
    &FractalLayers::barkPalm, &FractalLayers::barkCherry, &FractalLayers::barkCharred,
};

const FractalParams kParams[] = {
    // family        trunkH trunkR root   depth ang   lenR  radR  br  leafR barkTint  slice      lean  kind         crownF  crownR
    {"af_oak_",      8.0f,  0.27f, 0.30f, 4,    0.50f, 0.66f, 0.60f, 3, 0.85f, 0xf2ead9, BK_OAK,    0.06f, LeafKind::Clump, 0.f,   0.f},
    {"af_pine_",     11.5f, 0.25f, 0.30f, 3,    0.62f, 0.68f, 0.60f, 4, 0.f,   0xf2ead9, BK_PINE,   0.03f, LeafKind::Pine,  0.34f, 0.f},
    {"fir_",         9.8f,  0.24f, 0.30f, 3,    0.62f, 0.66f, 0.58f, 4, 0.f,   0xf2ead9, BK_PINE,   0.02f, LeafKind::Pine,  0.26f, 0.f},
    {"palm_",        9.5f,  0.30f, 0.30f, 0,    0.f,   0.f,   0.f,   0, 0.f,   0xf5efdd, BK_PALM,   0.20f, LeafKind::Palm,  0.f,   0.f},
    {"deadtree_",    6.5f,  0.23f, 0.30f, 3,    0.55f, 0.74f, 0.58f, 4, 0.f,   0xb8b4ac, BK_CHARRED, 0.08f, LeafKind::None,  0.f,   0.f},
    {"acacia_",      7.0f,  0.22f, 0.30f, 2,    0.60f, 0.66f, 0.60f, 4, 0.f,   0xf2ead9, BK_OAK,    0.08f, LeafKind::Clump, 0.f,   3.6f},
    {"redwood_",     32.0f, 1.00f, 0.30f, 3,    0.38f, 0.68f, 0.55f, 4, 0.f,   0xf2ead9, BK_REDWOOD, 0.02f, LeafKind::Pine,  0.52f, 0.f},
    {"cherry_",      5.8f,  0.20f, 0.30f, 4,    0.54f, 0.64f, 0.58f, 3, 0.70f, 0xf2ead9, BK_CHERRY, 0.05f, LeafKind::Clump, 0.f,   0.f},
    {"snowpine_",    11.5f, 0.25f, 0.30f, 3,    0.62f, 0.68f, 0.60f, 4, 0.f,   0xf2ead9, BK_PINE,   0.03f, LeafKind::Pine,  0.34f, 0.f},
};

bool isSnowFamily(const char* f) { return std::string(f) == "snowpine_"; }

const FractalParams* findParams(const std::string& family) {
    for (const auto& p : kParams)
        if (family == p.family) return &p;
    return nullptr;
}

struct TemplateSet {
    // [variant][tier] bark / leaves
    std::array<std::array<PakMesh, 3>, 4> bark, leaves;
    int variants = 0;
};

std::mutex gMutex;
std::unordered_map<std::string, TemplateSet> gSets;
// Per-slice cutout flags recorded at generation time (written once under
// gMutex when a set is built). toPak derives PakMesh::cutout from the slice
// this family actually used, rather than an any-of OR.
bool gCutClump = false, gCutPine = false, gCutSnow = false, gCutCherry = false, gCutFrond = false;

// Rotate `dir` by `angle` around an axis perpendicular to it, with the
// azimuth chosen by the caller.
Vec3 tiltDir(Vec3 dir, float angle, float azimuth) {
    Vec3 ref = std::fabs(dir.y) < 0.95f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    Vec3 u = normalize(cross(dir, ref));
    Vec3 v = cross(dir, u);
    Vec3 side = u * std::cos(azimuth) + v * std::sin(azimuth);
    return normalize(dir * std::cos(angle) + side * std::sin(angle));
}

// Open cylinders: the caps are hidden inside the parent branch (and the base
// cap is underground), so only the side wall is worth its triangles.
void addSegment(MeshBuilder& mb, Vec3 a, Vec3 b, float r0, float r1, bool thin, uint32_t col,
                int layer, float windW) {
    Vec3 d = b - a;
    float len = length(d);
    if (len < 1e-4f) return;
    Geo g = geoCylinder(r1, r0, len, thin ? 4 : 6, /*open=*/true);
    Material m;
    m.layer = layer;
    m.color = col;
    m.roughness = 1.f;
    m.wind = windW;
    Mat4 xf = Mat4::translation((a + b) * 0.5f) * Mat4::alignY(d);
    mb.add(g, xf, m);
}

// A crossed pair of quads (clump kinds). Uniform per-card normals: the pack
// clumps use radial normals, but a flat per-card normal reads fine under the
// toon lighting and keeps `dir` as the card's facing.
void addLeafCard(MeshBuilder& mb, Vec3 pos, Vec3 dir, float r, uint32_t col, int layer, float windW, Rng& rng) {
    if (r <= 1e-4f) return;
    float a1 = rng.range(0.f, PI), a2 = a1 + PI * 0.5f;
    for (float ang : {a1, a2}) {
        Vec3 u{std::cos(ang), 0, std::sin(ang)};
        Vec3 v = normalize(cross(dir, u));
        if (length(v) < 0.01f) v = {0, 1, 0};
        Vec3 uu = normalize(cross(v, dir));
        Geo g;
        Vec3 c0 = pos - uu * r - v * r * 0.4f, c1 = pos + uu * r - v * r * 0.4f;
        Vec3 c2 = pos + uu * r + v * r, c3 = pos - uu * r + v * r;
        uint32_t i0 = g.addVertex(c0, dir, {0, 0}), i1 = g.addVertex(c1, dir, {1, 0});
        uint32_t i2 = g.addVertex(c2, dir, {1, 1}), i3 = g.addVertex(c3, dir, {0, 1});
        g.tri(i0, i1, i2);
        g.tri(i0, i2, i3);
        Material m;
        m.layer = layer;
        m.color = col;
        m.roughness = 1.f;
        m.wind = windW;
        mb.add(g, Mat4::identity(), m);
    }
}

// One drooping bough on a conifer branch: base near the parent branch point
// (offset along the branch dir so it does not start inside the trunk), tip
// following the branch dir with a downward slope capped at the tier spacing.
// UV exactly over the painted bough rect (u: base→tip, v: 0.01..0.69 of
// anime_pine_clump), tipped width axis like the pack boughs. Normals follow
// the card slope (not straight up).
void addBough(MeshBuilder& mb, Vec3 base, Vec3 dir, float len, float wid, float droopMax, uint32_t col,
              int layer, float windW) {
    Vec3 flat = normalize(Vec3{dir.x, 0.f, dir.z});
    if (length(flat) < 1e-4f) flat = {1, 0, 0};
    Vec3 side = normalize(cross(Vec3{0, 1, 0}, flat));
    float droop = std::min(droopMax, 0.30f * len);
    Vec3 nrm = normalize(Vec3{flat.x * 0.35f, 1.f, flat.z * 0.35f});
    Geo g;
    auto corner = [&](float t, float s) {
        float wHalf = wid * 0.5f * (0.45f + 0.55f * std::sin(PI * std::min(1.f, 0.15f + t)));
        // Width axis tipped up alternately (pack: ±15..30°), so cards catch light.
        float tip = (s > 0.f ? 1.f : -1.f) * 0.35f * wHalf;
        return base + dir * (len * t) + side * (wHalf * s) + Vec3{0, -droop * t * t + tip, 0};
    };
    uint32_t i0 = g.addVertex(corner(0.f, -1.f), nrm, {0.f, 0.01f});
    uint32_t i1 = g.addVertex(corner(0.f, 1.f), nrm, {0.f, 0.69f});
    uint32_t i2 = g.addVertex(corner(1.f, -1.f), nrm, {1.f, 0.01f});
    uint32_t i3 = g.addVertex(corner(1.f, 1.f), nrm, {1.f, 0.69f});
    uint32_t i4 = g.addVertex(corner(0.55f, -1.f), nrm, {0.55f, 0.01f});
    uint32_t i5 = g.addVertex(corner(0.55f, 1.f), nrm, {0.55f, 0.69f});
    g.tri(i0, i4, i1); g.tri(i1, i4, i5);
    g.tri(i4, i2, i5); g.tri(i5, i2, i3);
    Material m;
    m.layer = layer;
    m.color = col;
    m.roughness = 1.f;
    m.wind = windW;
    mb.add(g, Mat4::identity(), m);
}

// One arching frond on the palm crown, mapped onto the anime_tropic frond
// rect (u: base→tip, v straddling the rachis at v=0.25). Elevation `el`
// (radians, folded in like the pack palm): young fronds leave upward, old
// ones hang; the last segment tips down past horizontal for the older set.
void addFrond(MeshBuilder& mb, Vec3 base, float az, float el, float len, float wid, uint32_t col,
              int layer, float windW) {
    Vec3 out{std::cos(az), 0, std::sin(az)};
    Vec3 side{-std::sin(az), 0, std::cos(az)};
    Geo g;
    const float ts[3] = {0.f, 0.5f, 1.f};
    const float us[3] = {0.01f, 0.49f, 0.98f};
    for (int k = 0; k < 3; ++k) {
        float t = ts[k];
        Vec3 c = base + out * (len * 0.9f * t * std::cos(el))
               + Vec3{0, len * (t * std::sin(el) - 0.55f * t * t * (0.5f + 0.5f * (1.f - std::sin(el)))), 0};
        float wHalf = wid * 0.5f * (1.f - 0.35f * t);
        float drop = wid * 0.28f * std::pow(std::fabs(t - 0.5f) * 2.f, 1.5f);
        Vec3 nrm = normalize(Vec3{out.x * 0.3f, 1.f, out.z * 0.3f});
        g.addVertex(c - side * wHalf + Vec3{0, -drop, 0}, nrm, {us[k], 0.005f});
        g.addVertex(c + side * wHalf + Vec3{0, -drop, 0}, nrm, {us[k], 0.495f});
        if (k > 0) {
            uint32_t p0 = (uint32_t)(k - 1) * 2, p1 = p0 + 1;
            g.tri(p0, (uint32_t)k * 2, p1);
            g.tri(p1, (uint32_t)k * 2, (uint32_t)k * 2 + 1);
        }
    }
    Material m;
    m.layer = layer;
    m.color = col;
    m.roughness = 1.f;
    m.wind = windW;
    mb.add(g, Mat4::identity(), m);
}

// Leaf tints: near-white variations over the already-coloured cutout slices.
struct LeafLayers {
    int leaf = -1;  // clump or pine slice (snow variant already chosen by caller)
    int frond = -1; // palm only
};

// Murmur fmix32: each node's draws come from a substream seeded by its path,
// decorrelated from sibling seeds before entering the xorshift Rng. Together
// with equalized per-node consumption, truncating depth at a lower tier
// cannot shift draws at kept levels.
inline uint32_t mixPath(uint32_t h) {
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h;
}

// Recursive growth. Each node draws from Rng(mix(seed ^ path)) — `pathHash`
// folds the child index at every level — so the same node has the same draws
// at every tier and only its subtree truncates. `nodeHash` is that node's
// own substream seed. Pine boughs hang off the real branch endpoints.
void grow(MeshBuilder& barkMb, MeshBuilder& leafMb, const FractalParams& p, int tier,
          Vec3 pos, Vec3 dir, float len, float rad, int depth, float windW,
          int barkLayer, const LeafLayers& ll, uint32_t nodeHash, float tierGap) {
    Rng rng(nodeHash ? nodeHash : 0x9E3779B9u);
    Vec3 end = pos + dir * len;
    float topR = std::max(0.015f, rad * (depth <= 1 ? 0.35f : 0.8f));
    addSegment(barkMb, pos, end, rad, topR, depth <= 1, p.barkCol, barkLayer, windW * 0.15f);
    if (depth <= 0) return;
    // Equalize consumption across tiers: the roll is always drawn, and the
    // card path (size, tint, card azimuth) is exactly 3 draws; the else draws
    // the same 3. Truncating depth then cannot shift this node's later draws.
    {
        float roll = rng.next();
        if (p.kind == LeafKind::Clump && p.leafR > 0.f && (depth <= 2 || roll < 0.25f)) {
            float lr = p.leafR * (tier == 2 ? 1.6f : 1.f) * rng.range(0.8f, 1.3f);
            uint32_t col = rng.next() < 0.5f ? 0xf2ead9u : 0xdfe8c8u;
            addLeafCard(leafMb, end, dir, lr, col, ll.leaf, windW, rng);
        } else {
            (void)rng.next(); (void)rng.next(); (void)rng.next();
        }
    }
    if (p.kind == LeafKind::Pine) {
        // Boughs from just above this node's base, following the branch dir.
        // Truncated (depth<=1) nodes fan three around the branch so the far
        // silhouette still carries a full ring of tier cards, not one.
        Vec3 bpos = pos + dir * (len * 0.15f);
        float bl = len * (depth <= 1 ? 2.2f : 1.35f);
        addBough(leafMb, bpos, dir, bl, bl * 0.55f, tierGap, 0xf2ead9u, ll.leaf, windW);
        if (depth <= 1) {
            for (int k = 1; k <= 2; ++k) {
                Vec3 nd = tiltDir(dir, 0.9f, k * 2.39996f);
                addBough(leafMb, bpos, nd, bl * 0.9f, bl * 0.5f, tierGap, 0xf2ead9u, ll.leaf, windW);
            }
        }
    }
    if (depth <= 1) return;
    const float golden = 2.39996f;
    for (int i = 0; i < p.branches; ++i) {
        float az = golden * (float)(rng.nextU() % 1024) + i * golden;
        // Tier 2 branches stay a touch straighter; the per-node substream keeps
        // the draw sequence identical, so only the applied angle differs.
        float ang = p.branchAng * rng.range(0.75f, 1.25f) * (tier == 2 ? 0.8f : 1.f);
        Vec3 nd = tiltDir(dir, ang, az);
        // Geotropism: branches bend back up a little.
        nd = normalize(nd + Vec3{0, 0.18f, 0});
        float nl = len * p.lenRatio * rng.range(0.85f, 1.15f);
        float nr = rad * p.radRatio;
        grow(barkMb, leafMb, p, tier, end, nd, nl, nr, depth - 1, windW, barkLayer, ll,
             mixPath(nodeHash ^ (0x5101u + (uint32_t)i * 0x9E37u)), tierGap);
    }
    // One upward continuation so the crown reads as a tree, not a fan.
    if (rng.next() < 0.7f) {
        Vec3 nd = normalize(dir + Vec3{rng.range(-0.15f, 0.15f), 0.25f, rng.range(-0.15f, 0.15f)});
        grow(barkMb, leafMb, p, tier, end, nd, len * p.lenRatio * 0.95f, rad * 0.7f, depth - 1, windW,
             barkLayer, ll, mixPath(nodeHash ^ 0xC0FFEEu), tierGap);
    }
}

// PakMesh from a builder: bounds recomputed; `cutout` is the actual cutout
// flag of the slice the verts carry (routes tris in World::place).
PakMesh toPak(const MeshBuilder& mb, const std::string& name, bool cutout) {
    PakMesh m;
    m.name = name;
    m.verts = mb.verts;
    m.idx = mb.idx;
    m.cutout = cutout;
    m.lo = {1e9f, 1e9f, 1e9f};
    m.hi = {-1e9f, -1e9f, -1e9f};
    for (const auto& v : m.verts) {
        m.lo = {std::min(m.lo.x, v.px), std::min(m.lo.y, v.py), std::min(m.lo.z, v.pz)};
        m.hi = {std::max(m.hi.x, v.px), std::max(m.hi.y, v.py), std::max(m.hi.z, v.pz)};
    }
    if (m.verts.empty()) { m.lo = {}; m.hi = {}; }
    return m;
}

TemplateSet buildSet(const FractalParams& p, const FractalLayers& layers) {
    const int barkLayer = layers.*kBarkSlices[p.barkSlice];
    LeafLayers ll;
    bool leafCutout = false;
    if (p.kind == LeafKind::Clump) {
        if (std::string(p.family) == "cherry_") { ll.leaf = layers.cherryClump; leafCutout = gCutCherry; }
        else { ll.leaf = layers.leafClump; leafCutout = gCutClump; }
    } else if (p.kind == LeafKind::Pine) {
        if (isSnowFamily(p.family)) { ll.leaf = layers.pineSnow; leafCutout = gCutSnow; }
        else { ll.leaf = layers.pineClump; leafCutout = gCutPine; }
    } else if (p.kind == LeafKind::Palm) {
        ll.frond = layers.tropicFrond; leafCutout = gCutFrond;
    }
    TemplateSet set;
    set.variants = 4;
    for (int variant = 0; variant < 4; ++variant) {
        // One seed per (family, variant): FNV-1a over the family string (the
        // first letter alone would alias af_oak_/af_pine_/acacia_). Every tier
        // replays the same per-node growth from it and only truncates depth.
        uint32_t famHash = 2166136261u;
        for (const char* c = p.family; *c; ++c) famHash = (famHash ^ (uint32_t)(unsigned char)*c) * 16777619u;
        const uint32_t seed = 0x51ab23u + (uint32_t)variant * 7919u + famHash;
        for (int tier = 0; tier < 3; ++tier) {
            Rng rng(seed);
            // Tier 2 keeps depth >= 2 so the far skeleton retains its branch rings
            // (only the finest twigs truncate); per-node substreams keep the kept
            // nodes identical to tier 0.
            const int depth = tier == 0 ? p.depth : tier == 1 ? std::max(2, p.depth - 1) : std::max(2, p.depth - 2);
            MeshBuilder barkMb, leafMb;
            Vec3 dir = normalize(Vec3{rng.range(-p.lean, p.lean), 1.f, rng.range(-p.lean, p.lean)});
            const float windW = 1.f;
            // Trunk runs rootDrop below y=0 and tapers through trunkH*0.45.
            Vec3 root{0, -p.rootDrop, 0};
            Vec3 top = root + dir * (p.trunkH * 0.45f + p.rootDrop);
            addSegment(barkMb, root, top, p.trunkR * 1.25f, p.trunkR * 0.8f, false, p.barkCol, barkLayer, windW * 0.05f);
            Vec3 tip = top;
            if (p.kind == LeafKind::Palm) {
                // Straight leaning trunk to the crown; the fronds hang from its tip.
                addSegment(barkMb, top, top + dir * (p.trunkH * 0.55f), p.trunkR * 0.8f,
                           std::max(0.1f, p.trunkR * 0.45f), false, p.barkCol, barkLayer, windW * 0.05f);
                tip = top + dir * (p.trunkH * 0.55f);
            } else {
                // Bough droop budget: the vertical gap between crown tiers.
                const float tierGap = p.kind == LeafKind::Pine
                    ? (p.trunkH * 0.94f - p.trunkH * p.crownFrac) / 6.f * 0.9f : 0.f;
                grow(barkMb, leafMb, p, tier, top, dir, p.trunkH * 0.45f * p.lenRatio,
                     p.trunkR * 0.8f, depth, windW, barkLayer, ll, mixPath(seed ^ 0x7Au), tierGap);
            }
            if (p.kind == LeafKind::Clump && p.crownRad > 0.f) {
                // Acacia: the umbrella canopy — big flattened clump cards on a
                // wide flat disc at crown height (the pack acacia's silhouette).
                const int ncards = tier == 0 ? 7 : tier == 1 ? 5 : 3;
                for (int i = 0; i < ncards; ++i) {
                    float a = rng.range(0.f, PI * 2);
                    float rr = p.crownRad * rng.range(0.35f, 1.f);
                    Vec3 c{top.x + std::cos(a) * rr, p.trunkH * (0.86f + rng.range(-0.03f, 0.05f)),
                           top.z + std::sin(a) * rr};
                    float lr = p.crownRad * 0.45f * rng.range(0.85f, 1.2f) * (tier == 2 ? 1.3f : 1.f);
                    uint32_t col = rng.next() < 0.5f ? 0xf2ead9u : 0xdfe8c8u;
                    addLeafCard(leafMb, c, {0, 1, 0}, lr, col, ll.leaf, windW, rng);
                }
            } else if (p.kind == LeafKind::Clump) {
                // Crown cap: a few cards along the top segment so the silhouette closes.
                for (int i = 0; i < 3; ++i) {
                    Vec3 tp{dir.x * p.trunkH * (0.5f + 0.15f * i), p.trunkH * (0.62f + 0.12f * i), dir.z * p.trunkH * (0.5f + 0.15f * i)};
                    addLeafCard(leafMb, tp, {0, 1, 0}, p.leafR * 1.4f * (tier == 2 ? 1.6f : 1.f),
                                i % 2 ? 0xdfe8c8u : 0xf2ead9u, ll.leaf, windW, rng);
                }
            } else if (p.kind == LeafKind::Palm) {
                // Crown: arching fronds fanned around the trunk top (golden angle
                // stepping, like the pack palm): young up, old hanging.
                const int nfr = tier == 0 ? 11 : tier == 1 ? 9 : 7;
                const float Lf = p.trunkH * 0.42f;
                float a0 = rng.range(0.f, PI * 2);
                for (int k = 0; k < nfr; ++k) {
                    float a = a0 + k * 2.399f + rng.range(-0.15f, 0.15f);
                    float el = (65.f - 80.f * std::pow((float)k / std::max(1, nfr - 1), 0.8f)) * (PI / 180.f);
                    addFrond(leafMb, tip + Vec3{0, 0.2f, 0}, a, el, Lf * rng.range(0.88f, 1.08f),
                             Lf * 0.52f * rng.range(0.9f, 1.05f), 0xf2ead9u, ll.frond, windW);
                }
            }
            set.bark[variant][tier] = toPak(barkMb, std::string(p.family) + "bark" + std::to_string(variant) + "_" + std::to_string(tier), false);
            set.leaves[variant][tier] = toPak(leafMb, std::string(p.family) + "leaf" + std::to_string(variant) + "_" + std::to_string(tier),
                                              leafCutout && p.kind != LeafKind::None);
        }
    }
    return set;
}

}  // namespace

bool isFractalFamily(const std::string& family) { return findParams(family) != nullptr; }

const std::vector<std::string>& fractalFamilies() {
    static const std::vector<std::string> families = [] {
        std::vector<std::string> v;
        for (const auto& p : kParams) v.emplace_back(p.family);
        return v;
    }();
    return families;
}

FractalLayers resolveFractalLayers(const TexturePak& tex) {
    FractalLayers fl;
    static std::once_flag logged[16];
    int which = 0;
    auto find = [&](const char* n, int fb) {
        int i = tex.find(n);
        if (i < 0) {
            std::call_once(logged[which], [&] {
                ASH_LOGE("fractal layer %s missing from texture pack, using slice %d", n, fb);
            });
            ++which;
            return fb;
        }
        ++which;
        return i;
    };
    fl.barkOak = find("bark_oak", 0); fl.barkPine = find("bark_pine", fl.barkOak);
    fl.barkRedwood = find("bark_redwood", fl.barkPine);
    fl.barkPalm = find("bark_palm", fl.barkOak);
    fl.barkCherry = find("bark_cherry", fl.barkOak);
    fl.barkCharred = find("bark_charred", fl.barkOak);
    fl.leafClump = find("anime_leaf_clump", 0);
    fl.pineClump = find("anime_pine_clump", fl.leafClump);
    fl.pineSnow = find("anime_pine_snow", fl.pineClump);
    fl.cherryClump = find("anime_cherry_clump", fl.leafClump);
    fl.tropicFrond = find("anime_tropic", fl.leafClump);
    return fl;
}

// Runs under gMutex when a set is generated: records the cutout flag of each
// leaf slice the templates use, from the loaded texture pack. tex==nullptr
// (headless counters) leaves every flag false, baking cutout=false forever —
// log once so a real caller forgetting tex is visible.
void recordCutoutFlags(const FractalLayers& layers, const TexturePak* tex) {
    if (!tex) {
        static std::once_flag once;
        std::call_once(once, [&] {
            ASH_LOGE("fractal trees generated without a TexturePak: leaf cutout flags read as false");
        });
        return;
    }
    auto cut = [&](int layer) {
        return layer >= 0 && layer < (int)tex->layers.size() && tex->layers[layer].cutout;
    };
    gCutClump = cut(layers.leafClump);
    gCutPine = cut(layers.pineClump);
    gCutSnow = cut(layers.pineSnow);
    gCutCherry = cut(layers.cherryClump);
    gCutFrond = cut(layers.tropicFrond);
}

void ensureFractalTrees(const std::vector<std::string>& families, const FractalLayers& layers, const TexturePak* tex) {
    // Templates must always build at full primitive detail regardless of the
    // caller's chunk LOD scope: a GEO_SIMPLE first touch would bake the coarse
    // slicing into every tier forever (the scope saves every tree if a future
    // caller generates inside a mid-chunk structure scope).
    GeoDetailScope scope(GEO_FULL);
    std::unique_lock<std::mutex> lock(gMutex);
    for (const std::string& f : families) {
        const FractalParams* p = findParams(f);
        if (!p || gSets.count(f)) continue;
        recordCutoutFlags(layers, tex);
        // Held under gMutex: build+insert must be atomic with the has-check,
        // or two workers could both generate the same set.
        gSets.emplace(f, buildSet(*p, layers));
    }
}

void ensureFractalTrees(const std::string& family, const FractalLayers& layers, const TexturePak* tex) {
    ensureFractalTrees(std::vector<std::string>{family}, layers, tex);
}

FractalPair fractalPair(const std::string& family, int variant, int tier) {
    std::lock_guard<std::mutex> lock(gMutex);
    auto it = gSets.find(family);
    if (it == gSets.end() || variant < 0 || variant >= it->second.variants || tier < 0 || tier > 2) return {};
    const PakMesh& b = it->second.bark[variant][tier], &l = it->second.leaves[variant][tier];
    return {b.verts.empty() ? nullptr : &b, l.verts.empty() ? nullptr : &l};
}

int fractalVariantCount(const std::string& family) {
    std::lock_guard<std::mutex> lock(gMutex);
    auto it = gSets.find(family);
    return it == gSets.end() ? 0 : it->second.variants;
}

}  // namespace ash

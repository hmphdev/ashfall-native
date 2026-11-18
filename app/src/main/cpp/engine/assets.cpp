#include "assets.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "platform.h"

#if defined(__ANDROID__)
#include <android/asset_manager.h>
#endif

namespace ash {

namespace {
AAssetManager* gManager = nullptr;
std::string gDirectory = "assets";

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;
    template <typename T>
    T get() {
        T v{};
        if (p + sizeof(T) > end) { ok = false; return v; }
        std::memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    std::string str() {
        uint8_t n = get<uint8_t>();
        if (p + n > end) { ok = false; return {}; }
        std::string s((const char*)p, n);
        p += n;
        return s;
    }
};
}  // namespace

void AssetSource::setAndroidManager(AAssetManager* mgr) { gManager = mgr; }
void AssetSource::setDirectory(const std::string& dir) { gDirectory = dir; }

bool AssetSource::read(const std::string& name, std::vector<uint8_t>& out) {
    auto t0 = std::chrono::steady_clock::now();
    auto log = [&](bool ok) {
        if (out.size() >= 2'000'000)
            ASH_LOGI("read %s: %.1f MB in %.0f ms", name.c_str(), out.size() / 1e6,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        return ok;
    };
#if defined(__ANDROID__)
    if (gManager) {
        AAsset* a = AAssetManager_open(gManager, name.c_str(), AASSET_MODE_BUFFER);
        if (!a) { ASH_LOGE("asset %s not found", name.c_str()); return false; }
        out.resize((size_t)AAsset_getLength(a));
        int n = AAsset_read(a, out.data(), out.size());
        AAsset_close(a);
        return log(n == (int)out.size());
    }
#endif
    std::string path = gDirectory + "/" + name;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { ASH_LOGE("asset %s not found", path.c_str()); return false; }
    std::fseek(f, 0, SEEK_END);
    out.resize((size_t)std::ftell(f));
    std::fseek(f, 0, SEEK_SET);
    size_t n = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    return log(n == out.size());
}

AssetMap::~AssetMap() {
#if defined(__ANDROID__)
    if (handle) AAsset_close((AAsset*)handle);
#endif
}

bool AssetMap::open(const std::string& name) {
#if defined(__ANDROID__)
    auto t0 = std::chrono::steady_clock::now();
    if (gManager) {
        AAsset* a = AAssetManager_open(gManager, name.c_str(), AASSET_MODE_BUFFER);
        if (!a) { ASH_LOGE("asset %s not found", name.c_str()); return false; }
        const void* buf = AAsset_getBuffer(a);  // null when the entry is compressed
        if (buf) {
            p = (const uint8_t*)buf;
            n = (size_t)AAsset_getLength(a);
            handle = a;  // the pointer stays valid until the asset is closed
            if (n >= 1'000'000)
                ASH_LOGI("map %s: %.1f MB in %.1f ms", name.c_str(), n / 1e6,
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            return true;
        }
        AAsset_close(a);
    }
#endif
    if (!AssetSource::read(name, owned)) return false;
    p = owned.data();
    n = owned.size();
    return true;
}

bool TexturePak::load(const std::string& file) {
    if (!blob.open(file)) return false;
    auto t0 = std::chrono::steady_clock::now();
    Reader r{blob.data(), blob.data() + blob.size()};
    char magic[4];
    for (char& c : magic) c = (char)r.get<uint8_t>();
    if (std::memcmp(magic, "ASHT", 4) != 0 || r.get<uint32_t>() != 1) { ASH_LOGE("bad texture pak"); return false; }
    size = (int)r.get<uint32_t>();
    levels = (int)r.get<uint32_t>();
    // the header doesn't store the layer count up front: entries run until the first data offset
    uint32_t firstData = UINT32_MAX;
    while (r.ok && (uint32_t)(r.p - blob.data()) < firstData) {
        TextureLayerData L;
        L.name = r.str();
        uint32_t flags = r.get<uint32_t>();
        r.get<uint32_t>();
        uint32_t ao = r.get<uint32_t>(), al = r.get<uint32_t>(), no = r.get<uint32_t>(), nl = r.get<uint32_t>();
        if (!r.ok || ao + al > blob.size() || no + nl > blob.size()) { ASH_LOGE("bad texture pak entry"); return false; }
        firstData = std::min(firstData, ao);
        L.cutout = flags & 1;
        // split the mip chains: ETC2 RGBA8 is 16 bytes and EAC RG11 is 16 bytes per 4x4 block
        uint32_t offA = ao, offN = no;
        for (int m = 0; m < levels; ++m) {
            int s = std::max(1, size >> m);
            uint32_t blocks = (uint32_t)((s + 3) / 4) * (uint32_t)((s + 3) / 4);
            L.albedoMips.push_back(blob.data() + offA);
            L.albedoSizes.push_back(blocks * 16);
            L.normalMips.push_back(blob.data() + offN);
            L.normalSizes.push_back(blocks * 16);
            offA += blocks * 16;
            offN += blocks * 16;
        }
        if (offA != ao + al || offN != no + nl) { ASH_LOGE("texture pak size mismatch for %s", L.name.c_str()); return false; }
        index[L.name] = (int)layers.size();
        layers.push_back(std::move(L));
    }
    ASH_LOGI("textures: %zu layers of %d px (%.1f MB, parse %.0f ms)", layers.size(), size, blob.size() / 1e6,
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return r.ok;
}

bool MeshPak::load(const std::string& file, const TexturePak& tex) {
    AssetMap map;
    if (!map.open(file)) return false;
    auto t0 = std::chrono::steady_clock::now();
    Reader r{map.data(), map.data() + map.size()};
    char magic[4];
    for (char& c : magic) c = (char)r.get<uint8_t>();
    if (std::memcmp(magic, "ASHM", 4) != 0 || r.get<uint32_t>() != 1) { ASH_LOGE("bad mesh pak"); return false; }
    uint32_t count = r.get<uint32_t>(), names = r.get<uint32_t>();
    std::vector<int> remap;
    std::vector<bool> cut;
    for (uint32_t i = 0; i < names; ++i) {
        std::string n = r.str();
        int slice = tex.find(n);
        if (slice < 0) { ASH_LOGE("mesh pak references missing texture %s", n.c_str()); slice = 0; }
        remap.push_back(slice);
        cut.push_back(tex.layers[slice].cutout);
    }
    for (uint32_t i = 0; i < count && r.ok; ++i) {
        PakMesh m;
        m.name = r.str();
        uint32_t nv = r.get<uint32_t>(), ni = r.get<uint32_t>();
        m.lo = {r.get<float>(), r.get<float>(), r.get<float>()};
        m.hi = {r.get<float>(), r.get<float>(), r.get<float>()};
        if (r.p + (size_t)nv * sizeof(Vertex) + (size_t)ni * 4 > r.end) { ASH_LOGE("truncated mesh pak"); return false; }
        m.verts.resize(nv);
        std::memcpy(m.verts.data(), r.p, (size_t)nv * sizeof(Vertex));
        r.p += (size_t)nv * sizeof(Vertex);
        m.idx.resize(ni);
        std::memcpy(m.idx.data(), r.p, (size_t)ni * 4);
        r.p += (size_t)ni * 4;
        for (auto& v : m.verts) {
            int l = v.layer < remap.size() ? v.layer : 0;
            m.cutout = m.cutout || cut[l];
            v.layer = (uint8_t)remap[l];
        }
        auto existing = index.find(m.name);
        if (existing == index.end()) {
            index[m.name] = (int)meshes.size();
            meshes.push_back(std::move(m));
        } else {
            meshes[existing->second] = std::move(m);
        }
    }
    ASH_LOGI("meshes: %zu (parse %.0f ms)", meshes.size(),
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return r.ok;
}

namespace {
// Just enough JSON for rig.json: {"<mesh>": {"parts": [{"name", "parent", "pivot", "swing"?...}],
// "vertexPart": [...], ...}}. Unknown keys are skipped; vertexPart goes straight into bytes (a generic
// tree would hold a million numbers).
struct Json {
    const char *p, *end;
    bool ok = true;
    void ws() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool eat(char c) { ws(); if (p < end && *p == c) { ++p; return true; } return false; }
    void need(char c) { if (!eat(c)) ok = false; }
    std::string str() {
        std::string s;
        ws();
        if (p >= end || *p != '"') { ok = false; return s; }
        for (++p; p < end && *p != '"'; ++p) {
            if (*p == '\\' && p + 1 < end) ++p;
            s += *p;
        }
        ++p;
        return s;
    }
    double num() {
        ws();
        char* e = nullptr;
        double v = std::strtod(p, &e);
        if (e == p) ok = false;
        p = e;
        return v;
    }
    // vertexPart is millions of small non-negative ints; strtod dominates rig loading on slow phones.
    uint32_t small() {
        ws();
        uint32_t v = 0;
        const char* s = p;
        while (p < end && *p >= '0' && *p <= '9') v = v * 10 + (uint32_t)(*p++ - '0');
        if (p == s) ok = false;
        return v;
    }
    void skip() {
        ws();
        if (p >= end) { ok = false; return; }
        if (*p == '"') { str(); return; }
        if (*p == '{' || *p == '[') {
            char close = *p == '{' ? '}' : ']';
            ++p;
            if (eat(close)) return;
            do {
                if (close == '}') { str(); need(':'); }
                skip();
            } while (ok && eat(','));
            need(close);
            return;
        }
        while (p < end && *p != ',' && *p != '}' && *p != ']') ++p;  // number, true, false, null
    }
    template <class F> void array(F&& each) {
        need('[');
        if (eat(']')) return;
        do each(); while (ok && eat(','));
        need(']');
    }
    template <class F> void object(F&& each) {
        need('{');
        if (eat('}')) return;
        do { std::string k = str(); need(':'); each(k); } while (ok && eat(','));
        need('}');
    }
};
}  // namespace

bool MeshPak::loadRigs(const std::string& file) {
    AssetMap map;
    if (!map.open(file)) return false;
    auto t0 = std::chrono::steady_clock::now();
    Json j{(const char*)map.data(), (const char*)map.data() + map.size()};
    std::unordered_map<std::string, PakRig> parsed;
    int dropped = 0;
    j.object([&](const std::string& mesh) {
        PakRig rig;
        if (const PakMesh* m = find(mesh)) rig.vertexPart.reserve(m->verts.size());
        j.object([&](const std::string& key) {
            if (key == "parts") {
                j.array([&] {
                    RigPart part;
                    j.object([&](const std::string& f) {
                        if (f == "name") part.name = j.str();
                        else if (f == "parent") part.parent = (int)j.num();
                        else if (f == "swing") part.swing = (float)j.num();
                        else if (f == "soft") part.soft = (float)j.num();
                        else if (f == "pivot") {
                            float v[3] = {};
                            int n = 0;
                            j.array([&] { float x = (float)j.num(); if (n < 3) v[n++] = x; });
                            part.pivot = {v[0], v[1], v[2]};
                        } else j.skip();
                    });
                    rig.parts.push_back(std::move(part));
                });
            } else if (key == "vertexPart") {
                j.array([&] { rig.vertexPart.push_back((uint8_t)j.small()); });
            } else j.skip();
        });
        const PakMesh* m = find(mesh);
        if (m && m->verts.size() == rig.vertexPart.size()) parsed[mesh] = std::move(rig);
        else dropped++;
    });
    if (!j.ok) { ASH_LOGE("%s: parse error at byte %d", file.c_str(), (int)(j.p - (const char*)map.data())); return false; }
    const auto loaded = parsed.size();
    for (auto& entry : parsed) rigs[entry.first] = std::move(entry.second);
    ASH_LOGI("%s: %zu rigs (%d without a matching mesh, parse %.0f ms)", file.c_str(), loaded, dropped,
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
}

std::vector<const PakMesh*> MeshPak::family(const std::string& prefix) const {
    std::vector<const PakMesh*> out;
    for (const auto& m : meshes)
        // prefix + variant number only: "pine_" is pine_0, pine_1 ... but not pine_far_0
        if (m.name.compare(0, prefix.size(), prefix) == 0 &&
            m.name.find_first_not_of("0123456789", prefix.size()) == std::string::npos)
            out.push_back(&m);
    return out;
}

bool SkyData::load(const std::string& file) {
    AssetMap map;
    if (!map.open(file)) return false;
    Reader r{map.data(), map.data() + map.size()};
    char magic[4];
    for (char& c : magic) c = (char)r.get<uint8_t>();
    if (std::memcmp(magic, "ASHS", 4) != 0 || r.get<uint32_t>() != 1) { ASH_LOGE("bad sky %s", file.c_str()); return false; }
    w = (int)r.get<uint32_t>();
    h = (int)r.get<uint32_t>();
    sunAzimuth = r.get<float>();
    sunElevation = r.get<float>();
    zenith = {r.get<float>(), r.get<float>(), r.get<float>()};
    horizon = {r.get<float>(), r.get<float>(), r.get<float>()};
    size_t expect = (size_t)((w + 3) / 4) * ((h + 3) / 4) * 8;
    if (!r.ok || (size_t)(r.end - r.p) < expect) { ASH_LOGE("truncated sky %s", file.c_str()); return false; }
    etc2.assign(r.p, r.p + expect);
    return true;
}

uint8_t rigPartSlot(const std::string& n) {
    if (n == "hips" || n == "body" || n.rfind("cloth_skirt", 0) == 0 || n.rfind("cloth_tabard", 0) == 0)
        return RIG_HIPS;
    if (n == "torso" || n.rfind("soft_", 0) == 0 || n.rfind("cloth_coat", 0) == 0 || n.rfind("cloth_scarf", 0) == 0)
        return RIG_TORSO;
    if (n == "head" || n == "beak" || n.rfind("cloth_hair", 0) == 0 || n.rfind("ear_", 0) == 0)
        return RIG_HEAD;
    if (n == "upperarm_L" || n == "legFL" || n == "wingL") return RIG_UPPERARM_L;
    if (n == "forearm_L" || n == "shinFL") return RIG_FOREARM_L;
    if (n == "hand_L" || n == "footFL") return RIG_HAND_L;
    if (n == "upperarm_R" || n == "legFR" || n == "wingR") return RIG_UPPERARM_R;
    if (n == "forearm_R" || n == "shinFR") return RIG_FOREARM_R;
    if (n == "hand_R" || n == "footFR") return RIG_HAND_R;
    if (n == "thigh_L" || n == "legBL" || n == "legL") return RIG_THIGH_L;
    if (n == "shin_L" || n == "shinBL") return RIG_SHIN_L;
    if (n == "foot_L" || n == "footBL") return RIG_FOOT_L;
    if (n == "thigh_R" || n == "legBR" || n == "legR") return RIG_THIGH_R;
    if (n == "shin_R" || n == "shinBR") return RIG_SHIN_R;
    if (n == "foot_R" || n == "footBR") return RIG_FOOT_R;
    if (n == "tail" || n.rfind("tail_", 0) == 0) return RIG_EXTRA;
    return RIG_HIPS;
}

bool isRigSlotRoot(const std::string& n) {
    return n == "hips" || n == "body" || n == "torso" || n == "head" ||
           n == "upperarm_L" || n == "legFL" || n == "wingL" ||
           n == "forearm_L" || n == "shinFL" || n == "hand_L" || n == "footFL" ||
           n == "upperarm_R" || n == "legFR" || n == "wingR" ||
           n == "forearm_R" || n == "shinFR" || n == "hand_R" || n == "footFR" ||
           n == "thigh_L" || n == "legBL" || n == "legL" ||
           n == "shin_L" || n == "shinBL" || n == "foot_L" || n == "footBL" ||
           n == "thigh_R" || n == "legBR" || n == "legR" ||
           n == "shin_R" || n == "shinBR" || n == "foot_R" || n == "footBR" ||
           n == "tail" || n == "tail_0";
}

void evalRig(const PakRig& rig, const Mat4 local[RIG_SLOTS], Mat4 out[RIG_SLOTS]) {
    for (int s = 0; s < RIG_SLOTS; ++s) out[s] = Mat4::identity();
    Mat4 partG[64];
    bool slotRootSet[RIG_SLOTS] = {};
    bool slotAnySet[RIG_SLOTS] = {};
    const size_t n = std::min<size_t>(rig.parts.size(), 64);
    for (size_t k = 0; k < n; ++k) {
        const auto& pt = rig.parts[k];
        const uint8_t s = rigPartSlot(pt.name);
        const bool isRoot = isRigSlotRoot(pt.name);
        // Only the canonical root part for a slot applies local[s] around its own pivot; rigid child
        // attachments sharing that slot (e.g. beak under head, ear_* under head) inherit their parent's
        // world transform without re-applying local[s] around a child pivot.
        const Mat4 L = isRoot ? (Mat4::translation(pt.pivot) * local[s] * Mat4::translation(-pt.pivot))
                              : Mat4::identity();
        partG[k] = (pt.parent >= 0 && pt.parent < (int)k) ? (partG[pt.parent] * L) : L;
        if (isRoot && !slotRootSet[s]) {
            out[s] = partG[k];
            slotRootSet[s] = true;
            slotAnySet[s] = true;
        } else if (!slotAnySet[s]) {
            out[s] = partG[k];
            slotAnySet[s] = true;
        }
    }
}

void appendMesh(MeshBuilder& mb, const PakMesh& m, const Mat4& xf, Vec3 tint, float windScale, const PakRig* rig) {
    float nm[9];
    xf.normalMatrix(nm);
    uint32_t base = (uint32_t)mb.verts.size();
    uint8_t partSlot[64] = {};
    if (rig && rig->vertexPart.size() == m.verts.size()) {
        for (size_t i = 0; i < rig->parts.size() && i < 64; ++i)
            partSlot[i] = rigPartSlot(rig->parts[i].name);
    } else {
        rig = nullptr;
    }
    for (size_t idx = 0; idx < m.verts.size(); ++idx) {
        Vertex v = m.verts[idx];
        Vec3 p = xf.point({v.px, v.py, v.pz});
        Vec3 n{v.nx / 127.f, v.ny / 127.f, v.nz / 127.f};
        n = normalize({nm[0] * n.x + nm[3] * n.y + nm[6] * n.z, nm[1] * n.x + nm[4] * n.y + nm[7] * n.z,
                       nm[2] * n.x + nm[5] * n.y + nm[8] * n.z});
        v.px = p.x; v.py = p.y; v.pz = p.z;
        v.nx = (int8_t)std::lround(clampf(n.x, -1, 1) * 127);
        v.ny = (int8_t)std::lround(clampf(n.y, -1, 1) * 127);
        v.nz = (int8_t)std::lround(clampf(n.z, -1, 1) * 127);
        v.r = (uint8_t)clampf(v.r * tint.x + 0.5f, 0, 255);
        v.g = (uint8_t)clampf(v.g * tint.y + 0.5f, 0, 255);
        v.b = (uint8_t)clampf(v.b * tint.z + 0.5f, 0, 255);
        if (rig) {
            uint8_t pid = rig->vertexPart[idx];
            v.emis = pid < 64 ? partSlot[pid] : 0;
        }
        v.wind = (uint8_t)clampf(v.wind * windScale + 0.5f, 0, 255);
        mb.verts.push_back(v);
    }
    for (uint32_t i : m.idx) mb.idx.push_back(base + i);
}

}  // namespace ash

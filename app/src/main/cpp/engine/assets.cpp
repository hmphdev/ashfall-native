#include "assets.h"

#include <chrono>
#include <climits>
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
        if (!ok || (size_t)(end - p) < sizeof(T)) { ok = false; return v; }
        std::memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    std::string str() {
        uint8_t n = get<uint8_t>();
        if (!ok || (size_t)(end - p) < n) { ok = false; return {}; }
        std::string s((const char*)p, n);
        p += n;
        return s;
    }
};
}  // namespace

void AssetSource::setAndroidManager(AAssetManager* mgr) { gManager = mgr; }
void AssetSource::setDirectory(const std::string& dir) { gDirectory = dir; }

static bool readAsset(const std::string& name, std::vector<uint8_t>& out, size_t maxBytes, bool optional) {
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
        if (!a) { if (!optional) ASH_LOGE("asset %s not found", name.c_str()); return false; }
        const auto size = AAsset_getLength64(a);
        if (size < 0 || static_cast<uint64_t>(size) > maxBytes) { AAsset_close(a); return false; }
        out.resize(static_cast<size_t>(size));
        int n = AAsset_read(a, out.data(), out.size());
        AAsset_close(a);
        return log(n >= 0 && static_cast<size_t>(n) == out.size());
    }
#endif
    std::string path = gDirectory + "/" + name;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { if (!optional) ASH_LOGE("asset %s not found", path.c_str()); return false; }
    const long size = std::fseek(f, 0, SEEK_END) == 0 ? std::ftell(f) : -1;
    if (size < 0 || static_cast<uint64_t>(size) > maxBytes || std::fseek(f, 0, SEEK_SET)) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(size));
    size_t n = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    return log(n == out.size());
}

bool AssetSource::read(const std::string& name, std::vector<uint8_t>& out) {
    return readAsset(name, out, SIZE_MAX, false);
}

bool AssetSource::readOptional(const std::string& name, std::vector<uint8_t>& out, size_t maxBytes) {
    return readAsset(name, out, maxBytes, true);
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

namespace {
struct ParsedTextures {
    int size = 0, levels = 0;
    std::vector<TextureLayerData> layers;
    std::unordered_map<std::string, int> index;
};

// ASHT v1 has no upfront layer count: the directory ends at the first albedo offset.
// Parse both base and supplemental packs into temporary tables before publishing pointers.
bool parseTextures(const AssetMap& map, const std::string& file, const TexturePak* base, ParsedTextures& out) {
    auto bad = [&](const char* reason) {
        ASH_LOGE("bad texture pak %s: %s", file.c_str(), reason);
        return false;
    };
    if (map.size() < 16) return bad("truncated header");
    const uint8_t* const data = map.data();
    Reader r{data, data + map.size()};
    char magic[4];
    for (char& c : magic) c = (char)r.get<uint8_t>();
    const uint32_t version = r.get<uint32_t>();
    const uint32_t packSize = r.get<uint32_t>(), packLevels = r.get<uint32_t>();
    if (!r.ok || std::memcmp(magic, "ASHT", 4) != 0 || version != 1) return bad("header or version");
    if (!packSize || packSize > INT_MAX || !packLevels || packLevels > 32) return bad("invalid dimensions or mip levels");
    if (base && (packSize != (uint32_t)base->size || packLevels != (uint32_t)base->levels))
        return bad("dimensions or mip levels differ from base");
    out.size = (int)packSize;
    out.levels = (int)packLevels;

    // ETC2 RGBA8 and EAC RG11 each use 16 bytes per 4x4 block. Compute the
    // chain in wide arithmetic before constructing any pointers into the map.
    uint64_t chainSize = 0;
    std::vector<uint32_t> mipSizes;
    for (uint32_t m = 0; m < packLevels; ++m) {
        const uint64_t s = std::max<uint32_t>(1, packSize >> m);
        const uint64_t blocks = (s + 3) / 4;
        const uint64_t bytes = blocks * blocks * 16;
        chainSize += bytes;
        if (chainSize > UINT32_MAX) return bad("mip chain too large");
        mipSizes.push_back((uint32_t)bytes);
    }

    const size_t baseCount = base ? base->layers.size() : 0;
    size_t firstData = map.size();
    while ((size_t)(r.p - data) < firstData) {
        TextureLayerData layer;
        layer.name = r.str();
        const uint32_t flags = r.get<uint32_t>();
        r.get<uint32_t>();  // reserved, as in the original loader
        const uint32_t ao = r.get<uint32_t>(), al = r.get<uint32_t>();
        const uint32_t no = r.get<uint32_t>(), nl = r.get<uint32_t>();
        if (!r.ok) return bad("truncated directory");
        if (layer.name.empty()) return bad("empty layer name");
        if ((base && base->index.count(layer.name)) || out.index.count(layer.name)) return bad("duplicate layer name");
        if (baseCount + out.layers.size() >= 256) return bad("more than 256 layers");
        if (al != chainSize || nl != chainSize) return bad("mip chain size mismatch");
        if ((size_t)ao > map.size() || (size_t)al > map.size() - ao ||
            (size_t)no > map.size() || (size_t)nl > map.size() - no)
            return bad("mip chain outside file");
        firstData = std::min(firstData, (size_t)ao);
        if ((size_t)(r.p - data) > firstData) return bad("directory overlaps texture data");
        layer.cutout = flags & 1;
        size_t offA = ao, offN = no;
        for (uint32_t bytes : mipSizes) {
            layer.albedoMips.push_back(data + offA);
            layer.albedoSizes.push_back(bytes);
            layer.normalMips.push_back(data + offN);
            layer.normalSizes.push_back(bytes);
            offA += bytes;
            offN += bytes;
        }
        out.index.emplace(layer.name, (int)(baseCount + out.layers.size()));
        out.layers.push_back(std::move(layer));
    }
    if (out.layers.empty() || (size_t)(r.p - data) != firstData) return bad("empty or invalid directory");
    for (const auto& layer : out.layers) {
        if ((size_t)(layer.normalMips[0] - data) < firstData) return bad("normal data overlaps directory");
    }
    return true;
}
}  // namespace

bool TexturePak::load(const std::string& file) {
    if (baseOpened) { ASH_LOGE("cannot reopen base texture pak %s", file.c_str()); return false; }
    if (!blob.open(file)) return false;
    baseOpened = true;
    const auto t0 = std::chrono::steady_clock::now();
    ParsedTextures parsed;
    if (!parseTextures(blob, file, nullptr, parsed)) return false;
    size = parsed.size;
    levels = parsed.levels;
    layers = std::move(parsed.layers);
    index = std::move(parsed.index);
    ASH_LOGI("textures: %zu layers of %d px (%.1f MB, parse %.0f ms)", layers.size(), size, blob.size() / 1e6,
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
}

bool TexturePak::append(const std::string& file) {
    if (!baseOpened || size <= 0 || levels <= 0 || levels > 32 || layers.empty() || layers.size() > 256) {
        ASH_LOGE("cannot append texture pak %s without a valid base", file.c_str());
        return false;
    }
    auto map = std::make_unique<AssetMap>();
    if (!map->open(file)) return false;
    const auto t0 = std::chrono::steady_clock::now();
    ParsedTextures parsed;
    if (!parseTextures(*map, file, this, parsed)) return false;

    // Nothing in the existing table or its mappings changes until the whole pack is valid.
    supplementalBlobs.push_back(std::move(map));
    layers.reserve(layers.size() + parsed.layers.size());
    for (auto& layer : parsed.layers) layers.push_back(std::move(layer));
    index.insert(parsed.index.begin(), parsed.index.end());
    ASH_LOGI("textures: appended %zu layers from %s (%zu total, %.0f ms)", parsed.layers.size(), file.c_str(), layers.size(),
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
}

bool MeshPak::load(const std::string& file, const TexturePak& tex, bool strict) {
    AssetMap map;
    if (!map.open(file)) return false;
    if (map.size() < 16) { ASH_LOGE("bad mesh pak %s: truncated header", file.c_str()); return false; }
    auto t0 = std::chrono::steady_clock::now();
    Reader r{map.data(), map.data() + map.size()};
    char magic[4];
    for (char& c : magic) c = (char)r.get<uint8_t>();
    if (std::memcmp(magic, "ASHM", 4) != 0 || r.get<uint32_t>() != 1) { ASH_LOGE("bad mesh pak %s", file.c_str()); return false; }
    uint32_t count = r.get<uint32_t>(), names = r.get<uint32_t>();
    if (!r.ok || names > 256 || names > (size_t)(r.end - r.p) || (strict && count == 0)) {
        ASH_LOGE("bad mesh pak %s: invalid counts", file.c_str()); return false;
    }
    std::vector<int> remap;
    std::vector<bool> cut;
    for (uint32_t i = 0; i < names; ++i) {
        std::string n = r.str();
        if (!r.ok) { ASH_LOGE("bad mesh pak %s: truncated texture names", file.c_str()); return false; }
        int slice = tex.find(n);
        if (slice < 0) {
            ASH_LOGE("mesh pak %s references missing texture %s", file.c_str(), n.c_str());
            if (strict || tex.layers.empty()) return false;
            slice = 0;
        }
        remap.push_back(slice);
        cut.push_back(tex.layers[slice].cutout);
    }
    std::vector<PakMesh> added;
    for (uint32_t i = 0; i < count; ++i) {
        PakMesh m;
        m.name = r.str();
        uint32_t nv = r.get<uint32_t>(), ni = r.get<uint32_t>();
        m.lo = {r.get<float>(), r.get<float>(), r.get<float>()};
        m.hi = {r.get<float>(), r.get<float>(), r.get<float>()};
        const uint64_t vertexBytes = (uint64_t)nv * sizeof(Vertex), indexBytes = (uint64_t)ni * 4;
        if (!r.ok || vertexBytes + indexBytes > (size_t)(r.end - r.p) ||
            (nv && remap.empty()) || (strict && (m.name.empty() || !nv || !ni))) {
            ASH_LOGE("bad or truncated mesh pak %s", file.c_str()); return false;
        }
        m.verts.resize(nv);
        if (vertexBytes) std::memcpy(m.verts.data(), r.p, (size_t)vertexBytes);
        r.p += (size_t)vertexBytes;
        m.idx.resize(ni);
        if (indexBytes) std::memcpy(m.idx.data(), r.p, (size_t)indexBytes);
        r.p += (size_t)indexBytes;
        for (auto& v : m.verts) {
            if (strict && v.layer >= remap.size()) { ASH_LOGE("bad texture index in mesh %s", m.name.c_str()); return false; }
            int l = v.layer < remap.size() ? v.layer : 0;
            m.cutout = m.cutout || cut[l];
            v.layer = (uint8_t)remap[l];
        }
        if (strict) for (uint32_t vertex : m.idx) {
            if (vertex >= nv) { ASH_LOGE("bad vertex index in mesh %s", m.name.c_str()); return false; }
        }
        added.push_back(std::move(m));
    }
    for (auto& m : added) {
        auto existing = index.find(m.name);
        if (existing == index.end()) {
            index[m.name] = (int)meshes.size();
            meshes.push_back(std::move(m));
        } else {
            meshes[existing->second] = std::move(m);
        }
    }
    ASH_LOGI("meshes: %zu after %s (parse %.0f ms)", meshes.size(), file.c_str(),
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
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
        if (m && m->verts.size() == rig.vertexPart.size()) rigs[mesh] = std::move(rig);
        else dropped++;
    });
    if (!j.ok) { ASH_LOGE("rig.json: parse error at byte %d", (int)(j.p - (const char*)map.data())); rigs.clear(); return false; }
    ASH_LOGI("rigs: %zu (%d without a matching mesh, parse %.0f ms)", rigs.size(), dropped,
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

bool MeshPak::prepareTreeLods(const TexturePak& tex) {
    treeParts.clear();
    for (const char* family : {"af_pine_", "af_oak_", "fir_"}) {
        const auto variants = this->family(family);
        if (variants.empty()) return false;
        for (const auto* full : variants) for (const char* suffix : {"", "mid_", "far_"}) {
            const auto name = std::string(family) + suffix + full->name.substr(std::strlen(family));
            const auto* src = find(name);
            if (!src || src->idx.empty() || src->idx.size() % 3) return false;
            auto& parts = treeParts[name];
            std::unordered_map<std::string,uint32_t> lookup[2];
            for (size_t i = 0; i < src->idx.size(); i += 3) {
                const auto first = src->idx[i];
                if (first >= src->verts.size() || src->verts[first].layer >= tex.layers.size()) return false;
                const bool cut = tex.layers[src->verts[first].layer].cutout;
                auto& out = cut ? parts.leaves : parts.bark;
                for (size_t k = i; k < i + 3; ++k) {
                    if (src->idx[k] >= src->verts.size()) return false;
                    const Vertex& v = src->verts[src->idx[k]];
                    if (v.layer >= tex.layers.size() || tex.layers[v.layer].cutout != cut) return false;
                    auto hit = lookup[cut].emplace(std::string(reinterpret_cast<const char*>(&v), sizeof(v)), (uint32_t)out.verts.size());
                    if (hit.second) out.verts.push_back(v);
                    out.idx.push_back(hit.first->second);
                }
            }
            if (parts.bark.idx.empty() || parts.leaves.idx.empty()) return false;
        }
    }
    return true;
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

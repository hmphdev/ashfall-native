// Standalone, non-rendering asset-pack tests (no build-system changes required):
// g++ -std=c++17 -O1 -g -fsanitize=undefined -fno-omit-frame-pointer -Iapp/src/main/cpp/engine -I<directory-containing-GLES3> tools/headless/assets_append_test.cpp app/src/main/cpp/engine/assets.cpp -o /tmp/assets_append_test
// /tmp/assets_append_test [app/src/main/assets [tree-pack-directory]]
#include "assets.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <unistd.h>

namespace {
using namespace ash;
using Bytes = std::vector<uint8_t>;

#define CHECK(expr) do { if (!(expr)) { \
    std::cerr << __func__ << ':' << __LINE__ << ": " << #expr << '\n'; \
    std::exit(EXIT_FAILURE); \
} } while (false)

void u32(Bytes& b, uint32_t n) {
    for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(n >> (8 * i)));
}
void patch(Bytes& b, size_t at, uint32_t n) {
    CHECK(at + 4 <= b.size());
    for (int i = 0; i < 4; ++i) b[at + i] = (uint8_t)(n >> (8 * i));
}
void str(Bytes& b, const std::string& s) {
    CHECK(s.size() <= 255);
    b.push_back((uint8_t)s.size());
    b.insert(b.end(), s.begin(), s.end());
}
Bytes texturePack(const std::vector<std::string>& names, uint32_t size = 8, uint32_t levels = 4) {
    Bytes b{'A', 'S', 'H', 'T'};
    u32(b, 1); u32(b, size); u32(b, levels);
    uint32_t chain = 0, header = 16;
    for (uint32_t m = 0; m < levels; ++m) {
        uint32_t s = std::max(1u, size >> m), blocks = (s + 3) / 4;
        chain += blocks * blocks * 16;
    }
    for (const auto& name : names) header += (uint32_t)(25 + name.size());
    uint32_t offset = header;
    for (const auto& name : names) {
        str(b, name); u32(b, name == "foliage" ? 1 : 0); u32(b, (uint32_t)names.size());
        u32(b, offset); u32(b, chain); offset += chain;
        u32(b, offset); u32(b, chain); offset += chain;
    }
    CHECK(b.size() == header);
    for (size_t i = 0; i < names.size(); ++i) {
        b.insert(b.end(), chain, (uint8_t)(0x20 + i % 32));
        b.insert(b.end(), chain, (uint8_t)(0x80 + i % 32));
    }
    return b;
}
Bytes meshPack(const std::string& texture, const std::string& mesh, uint8_t layer = 0, uint32_t vertexIndex = 0) {
    Bytes b{'A', 'S', 'H', 'M'};
    u32(b, 1); u32(b, 1); u32(b, 1); str(b, texture); str(b, mesh);
    u32(b, 1); u32(b, 1);
    for (int i = 0; i < 6; ++i) u32(b, 0);
    Vertex v{}; v.layer = layer;
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    b.insert(b.end(), p, p + sizeof(v));
    u32(b, vertexIndex);
    return b;
}
struct Fixture {
    std::string dir;
    std::vector<std::string> files;
    Fixture() {
        char name[] = "/tmp/ashfall-assets-XXXXXX";
        char* result = mkdtemp(name);
        CHECK(result != nullptr);
        dir = result;
        AssetSource::setDirectory(dir);
    }
    ~Fixture() {
        for (const auto& name : files) std::remove((dir + "/" + name).c_str());
        rmdir(dir.c_str());
    }
    void put(const std::string& name, const Bytes& bytes) {
        std::ofstream f(dir + "/" + name, std::ios::binary | std::ios::trunc);
        CHECK(f.good());
        f.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
        CHECK(f.good());
        files.push_back(name);
    }
};

void testAppendAndLifetime(Fixture& f) {
    f.put("base.pak", texturePack({"flat", "foliage"}));
    f.put("tree.pak", texturePack({"bark_oak_surplus", "needles"}));
    f.put("extra.pak", texturePack({"moss"}));
    TexturePak tex;
    CHECK(!tex.append("tree.pak"));
    CHECK(tex.load("base.pak"));
    const uint8_t* baseAlbedo = tex.layers[0].albedoMips[0];
    const uint8_t* baseNormal = tex.layers[1].normalMips[3];
    CHECK(*baseAlbedo == 0x20 && *baseNormal == 0x81 && tex.layers[1].cutout);
    CHECK(tex.append("tree.pak"));
    CHECK(tex.layers.size() == 4 && tex.find("bark_oak_surplus") == 2 && tex.find("needles") == 3);
    CHECK(tex.layers[2].albedoSizes == std::vector<uint32_t>({64, 16, 16, 16}));
    CHECK(tex.layers[2].normalSizes == tex.layers[2].albedoSizes);
    const uint8_t* addedAlbedo = tex.layers[2].albedoMips[3];
    const uint8_t* addedNormal = tex.layers[3].normalMips[0];
    CHECK(tex.append("extra.pak"));
    CHECK(tex.find("moss") == 4 && tex.supplementalBlobs.size() == 2);
    CHECK(tex.layers[0].albedoMips[0] == baseAlbedo && *baseAlbedo == 0x20);
    CHECK(tex.layers[1].normalMips[3] == baseNormal && *baseNormal == 0x81);
    CHECK(tex.layers[2].albedoMips[3] == addedAlbedo && *addedAlbedo == 0x20);
    CHECK(tex.layers[3].normalMips[0] == addedNormal && *addedNormal == 0x81);
    CHECK(!tex.load("base.pak"));  // reopening the base must not invalidate existing pointers
    CHECK(tex.layers.size() == 5 && tex.layers[0].albedoMips[0] == baseAlbedo && *baseAlbedo == 0x20);
    CHECK(tex.layers[2].albedoMips[3] == addedAlbedo && *addedAlbedo == 0x20);
    CHECK(!tex.append("tree.pak"));  // an already-appended name is also a duplicate
    CHECK(tex.layers.size() == 5 && tex.supplementalBlobs.size() == 2 && *addedNormal == 0x81);
    Bytes lateFailure = texturePack({"unique", "bad"});
    lateFailure.pop_back();  // first entry is valid, second points past the file
    f.put("late_failure.pak", lateFailure);
    CHECK(!tex.append("late_failure.pak"));
    CHECK(tex.layers.size() == 5 && tex.index.size() == 5 && tex.find("unique") == -1);
    CHECK(tex.supplementalBlobs.size() == 2 && tex.layers[0].albedoMips[0] == baseAlbedo && *baseAlbedo == 0x20);
    CHECK(tex.layers[2].albedoMips[3] == addedAlbedo && *addedAlbedo == 0x20 && *addedNormal == 0x81);

    // A tree mesh resolves the supplemental texture after the base mesh, and replaces by name.
    f.put("base_mesh.pak", meshPack("flat", "oak_0"));
    f.put("tree_mesh.pak", meshPack("bark_oak_surplus", "oak_0"));
    MeshPak meshes;
    CHECK(meshes.load("base_mesh.pak", tex));
    CHECK(meshes.find("oak_0")->verts[0].layer == 0);
    CHECK(meshes.load("tree_mesh.pak", tex, true));
    CHECK(meshes.meshes.size() == 1 && meshes.find("oak_0")->verts[0].layer == 2);
    f.put("unknown_mesh.pak", meshPack("unknown", "oak_0"));
    f.put("bad_layer.pak", meshPack("flat", "oak_0", 1));
    f.put("bad_vertex.pak", meshPack("flat", "oak_0", 0, 1));
    f.put("empty_mesh.pak", Bytes{'A','S','H','M',1,0,0,0,0,0,0,0,0,0,0,0});
    for (const char* name : {"missing_mesh.pak", "unknown_mesh.pak", "bad_layer.pak", "bad_vertex.pak", "empty_mesh.pak"}) {
        CHECK(!meshes.load(name, tex, true));
        CHECK(meshes.meshes.size() == 1 && meshes.find("oak_0")->verts[0].layer == 2);
    }
    Bytes truncated = meshPack("flat", "oak_0"); truncated.pop_back();
    f.put("truncated_mesh.pak", truncated);
    CHECK(!meshes.load("truncated_mesh.pak", tex, true));
    CHECK(meshes.find("oak_0")->verts[0].layer == 2);
}

void testInvalidAppend(Fixture& f) {
    f.put("bad_base.pak", texturePack({"flat"}));
    TexturePak tex;
    CHECK(tex.load("bad_base.pak"));
    const uint8_t* base = tex.layers[0].albedoMips[0];
    auto reject = [&](const char* name, const Bytes& bytes) {
        f.put(name, bytes);
        CHECK(!tex.append(name));
        CHECK(tex.size == 8 && tex.levels == 4 && tex.layers.size() == 1 && tex.index.size() == 1);
        CHECK(tex.supplementalBlobs.empty() && tex.find("flat") == 0 && tex.find("unique") == -1);
        CHECK(tex.layers[0].albedoMips[0] == base && *base == 0x20);
    };
    CHECK(!tex.append("missing.pak"));
    Bytes good = texturePack({"unique"}), x;
    reject("empty.pak", {});
    reject("header.pak", Bytes(good.begin(), good.begin() + 15));
    TexturePak failedBase;
    CHECK(!failedBase.load("header.pak"));
    CHECK(!failedBase.load("bad_base.pak"));  // even a failed parse cannot reopen an owned map
    TexturePak missingBase;
    CHECK(!missingBase.load("does_not_exist.pak"));
    CHECK(missingBase.load("bad_base.pak"));  // a failed open may be retried
    x = good; x[0] = 'X'; reject("magic.pak", x);
    x = good; patch(x, 4, 2); reject("version.pak", x);
    x = good; patch(x, 8, 16); reject("size.pak", x);
    x = good; patch(x, 12, 3); reject("levels.pak", x);
    x = good; x.pop_back(); reject("truncated_data.pak", x);
    x = good; x.resize(17); reject("truncated_entry.pak", x);
    reject("base_duplicate.pak", texturePack({"unique", "flat"}));
    reject("internal_duplicate.pak", texturePack({"unique", "unique"}));
    reject("empty_name.pak", texturePack({""}));
    const size_t entry = 16 + 1 + std::string("unique").size();
    x = good; patch(x, entry + 8, 0xfffffff0u); reject("overflow_offset.pak", x);
    x = good; patch(x, entry + 12, 0xffffffffu); reject("overflow_length.pak", x);
    x = good; patch(x, entry + 16, 0xfffffff0u); reject("overflow_normal_offset.pak", x);
    x = good; patch(x, entry + 20, 0xffffffffu); reject("overflow_normal_length.pak", x);
    x = good; patch(x, entry + 12, 111); reject("bad_chain.pak", x);
    x = good; patch(x, entry + 20, 111); reject("bad_normal_chain.pak", x);
    x = good; patch(x, entry + 8, 16); reject("data_in_directory.pak", x);
    x = good; patch(x, entry + 16, 16); reject("normal_in_directory.pak", x);
    TexturePak malformedBase;
    CHECK(!malformedBase.load("overflow_offset.pak"));
    CHECK(malformedBase.layers.empty() && malformedBase.index.empty() && malformedBase.size == 0);
    CHECK(!malformedBase.append("bad_base.pak"));
    std::vector<std::string> many;
    for (int i = 0; i < 256; ++i) many.push_back("layer" + std::to_string(i));
    reject("too_many.pak", texturePack(many));
    many.pop_back();
    f.put("exact_limit.pak", texturePack(many));
    CHECK(tex.append("exact_limit.pak") && tex.layers.size() == 256 && tex.find("layer254") == 255);
    f.put("over_limit.pak", good);
    CHECK(!tex.append("over_limit.pak") && tex.layers.size() == 256 && tex.find("unique") == -1);
    CHECK(tex.layers[0].albedoMips[0] == base && *base == 0x20);
}

void testRealBase(const std::string& assetDir, const char* treeDir, Fixture& f) {
    AssetSource::setDirectory(assetDir);
    TexturePak tex;
    CHECK(tex.load("textures.pak"));
    CHECK(tex.find("bark_oak_surplus") == -1 && tex.layers.size() < 256);
    const uint8_t* base = tex.layers[0].albedoMips[0];
    const uint8_t firstByte = *base;
    if (treeDir) {
        AssetSource::setDirectory(treeDir);
        CHECK(tex.append("tree_textures.pak"));
    } else {
        f.put("real_tree.pak", texturePack({"bark_oak_surplus"}, tex.size, tex.levels));
        AssetSource::setDirectory(f.dir);
        CHECK(tex.append("real_tree.pak"));
    }
    CHECK(tex.find("bark_oak_surplus") == (int)tex.layers.size() - 1);
    CHECK(tex.layers[0].albedoMips[0] == base && *base == firstByte);
    AssetSource::setDirectory(assetDir);
    MeshPak meshes;
    CHECK(meshes.load("meshes.pak", tex));
    const size_t baseCount = meshes.meshes.size();
    if (treeDir) {
        AssetSource::setDirectory(treeDir);
        CHECK(tex.append("pine_sprig.pak"));
        CHECK(tex.find("pine_sprig") >= 0 && tex.layers.at(tex.find("pine_sprig")).cutout);
        CHECK(meshes.load("tree_meshes.pak", tex, true));
        for (const char* name : {"af_oak_0", "af_oak_1", "af_oak_mid_0", "af_oak_mid_1", "af_oak_far_0", "af_oak_far_1",
                                 "af_pine_0", "af_pine_mid_0", "af_pine_far_0"}) {
            CHECK(meshes.find(name) && !meshes.find(name)->verts.empty());
        }
        for (const char* name : {"af_pine_0", "af_pine_mid_0", "af_pine_far_0"}) {
            bool hasSprig = false;
            for (const auto& v : meshes.find(name)->verts) {
                CHECK(v.layer != tex.find("anime_pine_clump"));
                hasSprig |= v.layer == tex.find("pine_sprig");
            }
            CHECK(hasSprig);
        }
        CHECK(tex.append("rock_forest_textures.pak"));
        CHECK(tex.find("rock_forest_photo") >= 0 && !tex.layers.at(tex.find("rock_forest_photo")).cutout);
        CHECK(meshes.load("rock_forest_meshes.pak", tex, true));
        auto originalRocks = meshes.family("rock_moss_");
        auto forestRocks = meshes.family("rock_moss_forest_");
        CHECK(originalRocks.size() == 6 && forestRocks.size() == 6);
        for (int i = 0; i < 6; ++i) {
            const auto* a = meshes.find("rock_moss_" + std::to_string(i));
            const auto* b = meshes.find("rock_moss_forest_" + std::to_string(i));
            CHECK(a && b && !b->cutout && a->idx == b->idx && a->verts.size() == b->verts.size());
            for (size_t j = 0; j < a->verts.size(); ++j) {
                auto original = a->verts[j];
                auto replacement = b->verts[j];
                CHECK(original.layer == tex.find("rock_moss"));
                if (i == 2) {
                    CHECK(replacement.layer == tex.find("rock_forest_photo"));
                    CHECK(replacement.u == (original.u * 2048.f) / 720.f);
                    CHECK(replacement.v == (original.v * 2048.f - 664.f) / 720.f);
                    original.u = replacement.u; original.v = replacement.v;
                } else CHECK(replacement.layer == original.layer);
                original.layer = replacement.layer;
                CHECK(std::memcmp(&original, &replacement, sizeof(original)) == 0);
            }
        }
        bool usesBark = false;
        for (const auto& v : meshes.find("af_oak_0")->verts) usesBark |= v.layer == tex.find("bark_oak_surplus");
        CHECK(usesBark);
        CHECK(tex.layers[0].albedoMips[0] == base && *base == firstByte);
    }
    AssetSource::setDirectory(assetDir);
    CHECK(meshes.load("regions.pak", tex));
    CHECK(baseCount > 0 && meshes.meshes.size() >= baseCount);
}
}  // namespace

int main(int argc, char** argv) {
    Fixture fixture;
    testAppendAndLifetime(fixture);
    testInvalidAppend(fixture);
    if (argc > 1) testRealBase(argv[1], argc > 2 ? argv[2] : nullptr, fixture);
    std::cout << "asset append tests passed\n";
}

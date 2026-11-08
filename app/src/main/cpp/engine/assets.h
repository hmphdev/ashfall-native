// Loads the packs written by tools/assets/build_assets.py: textures.pak (compressed texture layers),
// meshes.pak (meshes in the engine vertex layout) and sky_<name>.sky (equirect skies).
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "mesh.h"

struct AAssetManager;

namespace ash {

// Where pack files come from: the APK's assets on Android, a directory on desktop.
class AssetSource {
public:
    static void setAndroidManager(AAssetManager* mgr);
    static void setDirectory(const std::string& dir);
    static bool read(const std::string& name, std::vector<uint8_t>& out);
};

// A whole asset, mapped straight out of the APK when it is stored uncompressed (AAsset_getBuffer)
// and read into `owned` when it is not. Android's AAsset_read copies, and for the 106 MB texture
// pack it ran at ~30 MB/s on a phone whose storage reads at ~260 MB/s, so startup used the map.
struct AssetMap {
    AssetMap() = default;
    ~AssetMap();
    AssetMap(const AssetMap&) = delete;
    AssetMap& operator=(const AssetMap&) = delete;
    bool open(const std::string& name);
    const uint8_t* data() const { return p; }
    size_t size() const { return n; }

private:
    const uint8_t* p = nullptr;
    size_t n = 0;
    std::vector<uint8_t> owned;  // fallback when the asset cannot be mapped
    void* handle = nullptr;      // AAsset*, closed with the map
};

struct TextureLayerData {
    std::string name;
    bool cutout = false;
    std::vector<const uint8_t*> albedoMips, normalMips;  // pointers into TexturePak::blob
    std::vector<uint32_t> albedoSizes, normalSizes;
};

struct TexturePak {
    int size = 0, levels = 0;
    AssetMap blob;
    std::vector<TextureLayerData> layers;
    std::unordered_map<std::string, int> index;  // layer name -> array slice

    bool load(const std::string& file);
    int find(const std::string& name) const {
        auto it = index.find(name);
        return it == index.end() ? -1 : it->second;
    }
};

struct PakMesh {
    std::string name;
    std::vector<Vertex> verts;  // layer already remapped to texture array slices
    std::vector<uint32_t> idx;
    Vec3 lo, hi;
    bool cutout = false;  // any vertex uses a cutout layer: goes in the foliage batch
};

// One mesh's rig from rig.json (tools/assets/rig.py): rigid parts rotating about pivots, and the part of
// every vertex in the pack mesh's vertex order. Parts with a `swing` field are loose chains (cloth, tails);
// parts with a `soft` field are soft-body handles (the chest, soft.h).
struct RigPart {
    std::string name;
    int parent = -1;
    Vec3 pivot;
    float swing = -1;  // < 0: not a chain
    float soft = -1;   // >= 0: soft-body handle (softness 0 stiff .. 1 loose); pivot = attachment
};
struct PakRig {
    std::vector<RigPart> parts;
    std::vector<uint8_t> vertexPart;
    int find(const std::string& name) const {
        for (size_t i = 0; i < parts.size(); ++i)
            if (parts[i].name == name) return (int)i;
        return -1;
    }
};

struct MeshPak {
    std::vector<PakMesh> meshes;
    std::unordered_map<std::string, int> index;
    std::unordered_map<std::string, PakRig> rigs;  // by mesh name; empty without rig.json

    bool load(const std::string& file, const TexturePak& tex);
    // rig.json; optional (without it nothing animates beyond the idle). Entries whose vertex count doesn't
    // match their pack mesh are dropped.
    bool loadRigs(const std::string& file);
    const PakRig* rig(const std::string& name) const {
        auto it = rigs.find(name);
        return it == rigs.end() ? nullptr : &it->second;
    }
    const PakMesh* find(const std::string& name) const {
        auto it = index.find(name);
        return it == index.end() ? nullptr : &meshes[it->second];
    }
    // All meshes whose name starts with prefix (e.g. "rock_moss_" -> rock_moss_0..5).
    std::vector<const PakMesh*> family(const std::string& prefix) const;
};

struct SkyData {
    int w = 0, h = 0;
    float sunAzimuth = 0, sunElevation = 0;  // radians, in the texture's own frame
    Vec3 zenith, horizon;                    // linear, as stored in the texture (exposure 1)
    std::vector<uint8_t> etc2;               // GL_COMPRESSED_SRGB8_ETC2

    bool load(const std::string& file);
};

// Appends a pack mesh to a batch with a transform and an optional colour tint.
void appendMesh(MeshBuilder& mb, const PakMesh& m, const Mat4& xf, Vec3 tint = {1, 1, 1}, float windScale = 1.f);

}  // namespace ash

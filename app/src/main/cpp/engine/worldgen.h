// The world generator: one endless, seeded world, Minecraft style. Everything here is a pure function of
// the seed and a position, so any thread can ask about any place at any time, chunks can be built in any
// order on a worker thread, and the same seed always gives the same world.
//
//   climate   five low-frequency noises: temperature, moisture, continent (sea or land), mountains, ash
//   biomes    picked from the climate, with soft weights where they meet (see BiomeMix)
//   height    a shared landform (sea floor, coast, inland rise, mountain ridges, rivers) plus each biome's
//             own relief, blended by weight; flattened under structures
//   water     one sea level: the sea, lakes in hollows and river channels all fill up to it
//   structures villages, walled cities, outposts, ruins, camps and the ember shrines, one candidate per
//             cell of a coarse grid; see structures.h for what gets built
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "biome.h"

namespace ash {

constexpr float kChunk = 64.f;    // metres per streamed chunk
constexpr float kSeaLevel = 0.f;  // the sea, lakes and rivers all stand at this height

struct Climate { float temp, moist, cont, mount, ash; };

// Up to four biomes with weights summing to 1, strongest first.
struct BiomeMix {
    int n = 0;
    int id[4] = {0, 0, 0, 0};
    float w[4] = {0, 0, 0, 0};
    int top() const { return id[0]; }
    float weight(int biome) const {
        for (int i = 0; i < n; ++i)
            if (id[i] == biome) return w[i];
        return 0.f;
    }
};

// Everything the chunk builder wants to know about one spot of ground.
struct Ground {
    float h = 0;      // final height
    float base = 0;   // the landform's base level here (rock and snow thresholds are measured from it)
    float river = 0;  // 0..1: inside a river channel
    BiomeMix mix;
};

enum class StructureKind : int { NONE = 0, CAMP, VILLAGE, CITY, OUTPOST, RUINS, OASIS, SHRINE };

struct Structure {
    StructureKind kind = StructureKind::NONE;
    uint32_t seed = 0;
    int64_t id = 0;          // unique per structure (grid + cell)
    float x = 0, z = 0;      // centre
    float radius = 0;        // the ground is flat within this radius (blending out to 1.35x)
    float base = 0;          // ground height of the flat
    int biome = 0;           // biome at the centre
    int ember = -1;          // SHRINE: index of the biome whose ember rests here
    bool spawn = false;      // the village where the game starts (Ashfall)
    std::string name;
};

const char* structureKindName(StructureKind k);

class WorldGen {
public:
    explicit WorldGen(uint32_t seed);
    uint32_t seed() const { return seed_; }

    Climate climate(float x, float z) const;
    BiomeMix biomes(float x, float z) const;
    BiomeMix biomes(const Climate& c) const;
    float height(float x, float z) const { return ground(x, z).h; }
    Ground ground(float x, float z) const;
    // How deep the water is here (<= 0: dry land).
    float waterDepth(float x, float z) const { return kSeaLevel - height(x, z); }

    // Every structure whose flattened area reaches within `radius` of (x, z).
    void structuresNear(float x, float z, float radius, std::vector<Structure>& out) const;
    // Where the game starts: just outside the spawn village, facing it.
    Vec3 spawn(float* yaw) const;
    const Structure& spawnVillage() const { return spawnVillage_; }
    // The ember shrines, one per biome with `ember` set (empty slots have kind NONE).
    const std::vector<Structure>& shrines() const { return shrines_; }

    // Top-down colours for the world map: `size` x `size` pixels (ARGB) centred on (cx, cz).
    void mapImage(float cx, float cz, float metresPerPixel, int size, uint32_t* out) const;

private:
    uint32_t seed_;
    float off_[8][2];                  // per-noise offsets derived from the seed
    std::vector<int> lowland_;         // LOWLAND biomes
    int ocean_ = -1, beach_ = -1, ash_ = -1;
    std::vector<int> mountain_;        // MOUNTAIN biomes
    int64_t spawnCell_ = 0;
    Structure spawnVillage_;
    std::vector<Structure> shrines_;
    std::vector<int64_t> shrineCells_;

    float raw(float x, float z, Ground* g) const;  // height before structures flatten it
    Structure cellStructure(int grid, int cx, int cz) const;     // grid 0: big (320 m), 1: camps (128 m)
    Structure rollCell(int grid, int cx, int cz) const;          // ...without the cache
    float noise(int i, float x, float z, float freq) const;
};

}  // namespace ash

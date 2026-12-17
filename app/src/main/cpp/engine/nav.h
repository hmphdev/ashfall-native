// Per-chunk 64x64 navigation grid, connected components, and budgeted generation-tagged A*.
//
// Built once on the chunk worker thread at the end of World::build (for LOD-0 chunks with people)
// and read-only on the GL thread during Engine::updateNpc.
#pragma once
#include <cstdint>
#include <vector>

#include "math.h"

namespace ash {

struct World;
struct Vertex;

struct NavGrid {
    static constexpr int kSize = 64;             // 1 m cells across a 64 m chunk
    static constexpr int kCells = kSize * kSize;
    static constexpr float kCellSize = 1.f;
    static constexpr float kAgentRadius = 0.30f; // collider clearance for walkability

    float x0 = 0.f, z0 = 0.f;                    // chunk origin in world space
    std::vector<uint8_t> cost;                   // 0 = blocked, 1 = street/path, 2 = open ground
    std::vector<int32_t> comp;                   // 0 = blocked, >0 = connected component id

    bool empty() const { return cost.empty(); }
    // Optional makeTerrain surface: 33 x 33 near vertices, x varying fastest, before the skirts.
    // Borrowed only during build. Without a mesh (e.g. synthetic worlds), sample World::height.
    void build(const World& w, const std::vector<std::pair<Vec3, Vec3>>& streets,
               const Vertex* nearTerrain = nullptr);

    bool inBounds(int ix, int iz) const { return ix >= 0 && ix < kSize && iz >= 0 && iz < kSize; }
    int index(int ix, int iz) const { return iz * kSize + ix; }
    bool walkable(int ix, int iz) const {
        return !cost.empty() && inBounds(ix, iz) && cost[index(ix, iz)] > 0;
    }
    uint8_t cellCost(int ix, int iz) const {
        return (!cost.empty() && inBounds(ix, iz)) ? cost[index(ix, iz)] : 0;
    }
    int32_t component(int ix, int iz) const {
        return (!comp.empty() && inBounds(ix, iz)) ? comp[index(ix, iz)] : 0;
    }

    // World <-> cell conversions (cell centres are at x0 + ix + 0.5, z0 + iz + 0.5).
    bool worldToCell(float x, float z, int& ix, int& iz) const {
        ix = (int)std::floor((x - x0) / kCellSize);
        iz = (int)std::floor((z - z0) / kCellSize);
        return inBounds(ix, iz);
    }
    Vec2 cellToWorld(int ix, int iz) const {
        return {x0 + (ix + 0.5f) * kCellSize, z0 + (iz + 0.5f) * kCellSize};
    }

    // Nearest walkable cell within `maxRadius` cells (if `wantComp > 0`, restricted to that component).
    bool nearestWalkable(float wx, float wz, int& outIx, int& outIz, int maxRadius = 8,
                         int32_t wantComp = 0) const;

    // Grid line-of-sight (supercover): true if every cell touched between (x0,z0) and (x1,z1) is walkable
    // and orthogonal corners are not cut at diagonal steps.
    bool lineOfSight(int x0, int z0, int x1, int z1) const;
};

// Generation-tagged scratch buffer for A* over a single chunk's 64x64 NavGrid.
// Never clears arrays per search: bumping `gen` invalidates all 4096 nodes in O(1).
struct NavPathfinder {
    static constexpr int kMaxNodes = NavGrid::kCells;
    static constexpr int kDefaultCap = 2000;

    uint32_t gen = 1;
    uint32_t seenGen[kMaxNodes] = {};
    uint32_t closedGen[kMaxNodes] = {};
    float gScore[kMaxNodes] = {};
    int16_t parent[kMaxNodes] = {};

    struct HeapItem {
        float f;
        int16_t idx;
    };
    HeapItem heap[kMaxNodes];
    int heapSize = 0;

    // Finds a smoothed world-space waypoint path from `start` to `goal` inside `grid`.
    // Rejects in O(1) if start and goal are not in the same connected component.
    bool findPath(const NavGrid& grid, Vec2 start, Vec2 goal, std::vector<Vec2>& outPath,
                  int maxExpansions = kDefaultCap);
};

}  // namespace ash

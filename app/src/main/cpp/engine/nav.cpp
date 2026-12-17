#include "nav.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "world.h"

namespace ash {

void NavGrid::build(const World& w, const std::vector<std::pair<Vec3, Vec3>>& streets,
                    const Vertex* nearTerrain) {
    x0 = w.x0();
    z0 = w.z0();
    cost.assign(kCells, 2);  // default walkable open ground (cost 2)
    comp.assign(kCells, 0);

    // 1-cell interior margin on chunk borders (v1 goals stay inside one chunk, so a border margin
    // removes seam cases).
    for (int i = 0; i < kSize; ++i) {
        cost[index(i, 0)] = 0;
        cost[index(i, kSize - 1)] = 0;
        cost[index(0, i)] = 0;
        cost[index(kSize - 1, i)] = 0;
    }

    // Keep the sea-level depth and centred 1 m slope tests. Near shores and steep ground,
    // the mesh can cross a threshold where the continuous generator surface did not (or vice versa).
    auto blockTerrain = [&](float originX, float originZ, auto height) {
        for (int iz = 1; iz < kSize - 1; ++iz) {
            for (int ix = 1; ix < kSize - 1; ++ix) {
                const float x = originX + (ix + 0.5f) * kCellSize;
                const float z = originZ + (iz + 0.5f) * kCellSize;
                if (kSeaLevel - height(x, z) > 0.15f) {
                    cost[index(ix, iz)] = 0;
                    continue;
                }
                const float gx = height(x + 0.5f, z) - height(x - 0.5f, z);
                const float gz = height(x, z + 0.5f) - height(x, z - 0.5f);
                if (std::hypot(gx, gz) > 1.35f) cost[index(ix, iz)] = 0;
            }
        }
    };
    if (nearTerrain) {
        // All probes are inside the chunk (1..63 m), including those next to the border margin.
        static_assert(kSize * kCellSize == kChunk, "nav grid must cover one terrain chunk");
        constexpr int stride = (int)kChunk / kNearTerrainStep + 1;
        auto corner = [&](int i, int j) { return nearTerrain[j * stride + i].py; };
        blockTerrain(0.f, 0.f, [&](float x, float z) { return sampleNearTerrain(x, z, corner); });
    } else {
        blockTerrain(x0, z0, [&](float x, float z) { return w.height(x, z); });
    }

    // Stamp box colliders into occupancy.
    const float pad = kAgentRadius;
    for (const BoxCollider& b : w.boxes) {
        const int ix0 = std::max(1, (int)std::floor((b.minX - pad - x0) / kCellSize));
        const int ix1 = std::min(kSize - 2, (int)std::floor((b.maxX + pad - x0) / kCellSize));
        const int iz0 = std::max(1, (int)std::floor((b.minZ - pad - z0) / kCellSize));
        const int iz1 = std::min(kSize - 2, (int)std::floor((b.maxZ + pad - z0) / kCellSize));
        for (int iz = iz0; iz <= iz1; ++iz) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                const float wx = x0 + (ix + 0.5f) * kCellSize;
                const float wz = z0 + (iz + 0.5f) * kCellSize;
                if (wx > b.minX - pad && wx < b.maxX + pad && wz > b.minZ - pad && wz < b.maxZ + pad)
                    cost[index(ix, iz)] = 0;
            }
        }
    }

    // Stamp circle colliders into occupancy.
    for (const CircleCollider& c : w.circles) {
        const float r = c.r + pad;
        const float r2 = r * r;
        const int ix0 = std::max(1, (int)std::floor((c.x - r - x0) / kCellSize));
        const int ix1 = std::min(kSize - 2, (int)std::floor((c.x + r - x0) / kCellSize));
        const int iz0 = std::max(1, (int)std::floor((c.z - r - z0) / kCellSize));
        const int iz1 = std::min(kSize - 2, (int)std::floor((c.z + r - z0) / kCellSize));
        for (int iz = iz0; iz <= iz1; ++iz) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                const float wx = x0 + (ix + 0.5f) * kCellSize;
                const float wz = z0 + (iz + 0.5f) * kCellSize;
                const float dx = wx - c.x, dz = wz - c.z;
                if (dx * dx + dz * dz < r2) cost[index(ix, iz)] = 0;
            }
        }
    }

    // Street preference: walkable cells within a street's half-width get cost 1.
    for (const auto& s : streets) {
        const Vec3 &a = s.first, &b = s.second;
        const float half = a.y;  // a.y carries the street half-width
        const float half2 = half * half;
        const int ix0 = std::max(1, (int)std::floor((std::min(a.x, b.x) - half - x0) / kCellSize));
        const int ix1 = std::min(kSize - 2, (int)std::floor((std::max(a.x, b.x) + half - x0) / kCellSize));
        const int iz0 = std::max(1, (int)std::floor((std::min(a.z, b.z) - half - z0) / kCellSize));
        const int iz1 = std::min(kSize - 2, (int)std::floor((std::max(a.z, b.z) + half - z0) / kCellSize));
        const float dx = b.x - a.x, dz = b.z - a.z;
        const float len2 = std::max(dx * dx + dz * dz, 1e-6f);
        for (int iz = iz0; iz <= iz1; ++iz) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                const int idx = index(ix, iz);
                if (cost[idx] == 0) continue;
                const float wx = x0 + (ix + 0.5f) * kCellSize;
                const float wz = z0 + (iz + 0.5f) * kCellSize;
                const float t = clampf(((wx - a.x) * dx + (wz - a.z) * dz) / len2, 0.f, 1.f);
                const float px = a.x + dx * t - wx, pz = a.z + dz * t - wz;
                if (px * px + pz * pz <= half2) cost[idx] = 1;
            }
        }
    }

    // Connected components via 8-way BFS (with no-corner-cutting on diagonals, matching A* steps).
    int32_t nextComp = 0;
    int16_t queue[kCells];
    for (int start = 0; start < kCells; ++start) {
        if (cost[start] == 0 || comp[start] != 0) continue;
        const int32_t cid = ++nextComp;
        comp[start] = cid;
        int qHead = 0, qTail = 0;
        queue[qTail++] = (int16_t)start;
        while (qHead < qTail) {
            const int cur = queue[qHead++];
            const int cx = cur % kSize, cz = cur / kSize;
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dz == 0) continue;
                    const int nx = cx + dx, nz = cz + dz;
                    if (!inBounds(nx, nz)) continue;
                    const int nIdx = index(nx, nz);
                    if (cost[nIdx] == 0 || comp[nIdx] != 0) continue;
                    if (dx != 0 && dz != 0) {
                        if (cost[index(cx + dx, cz)] == 0 || cost[index(cx, cz + dz)] == 0) continue;
                    }
                    comp[nIdx] = cid;
                    queue[qTail++] = (int16_t)nIdx;
                }
            }
        }
    }
}

bool NavGrid::nearestWalkable(float wx, float wz, int& outIx, int& outIz, int maxRadius,
                              int32_t wantComp) const {
    if (cost.empty()) return false;
    int cx = (int)std::floor((wx - x0) / kCellSize);
    int cz = (int)std::floor((wz - z0) / kCellSize);
    cx = std::max(1, std::min(kSize - 2, cx));
    cz = std::max(1, std::min(kSize - 2, cz));

    auto matches = [&](int ix, int iz) {
        if (!walkable(ix, iz)) return false;
        return wantComp <= 0 || comp[index(ix, iz)] == wantComp;
    };
    if (matches(cx, cz)) {
        outIx = cx;
        outIz = cz;
        return true;
    }
    int bestIx = -1, bestIz = -1;
    float bestD2 = 1e30f;
    for (int r = 1; r <= maxRadius; ++r) {
        for (int dz = -r; dz <= r; ++dz) {
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                const int ix = cx + dx, iz = cz + dz;
                if (!matches(ix, iz)) continue;
                const Vec2 c = cellToWorld(ix, iz);
                const float d2 = (c.x - wx) * (c.x - wx) + (c.y - wz) * (c.y - wz);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestIx = ix;
                    bestIz = iz;
                }
            }
        }
        if (bestIx >= 0) {
            outIx = bestIx;
            outIz = bestIz;
            return true;
        }
    }
    return false;
}

bool NavGrid::lineOfSight(int x0, int z0, int x1, int z1) const {
    if (!walkable(x0, z0) || !walkable(x1, z1)) return false;
    int dx = std::abs(x1 - x0), dz = std::abs(z1 - z0);
    int sx = x0 < x1 ? 1 : (x0 > x1 ? -1 : 0);
    int sz = z0 < z1 ? 1 : (z0 > z1 ? -1 : 0);
    int x = x0, z = z0;
    int err = dx - dz;
    while (x != x1 || z != z1) {
        int e2 = err * 2;
        bool stepX = e2 > -dz;
        bool stepZ = e2 < dx;
        if (stepX && stepZ) {
            if (!walkable(x + sx, z) || !walkable(x, z + sz)) return false;
            x += sx;
            z += sz;
            err -= dz;
            err += dx;
        } else if (stepX) {
            x += sx;
            err -= dz;
        } else if (stepZ) {
            z += sz;
            err += dx;
        }
        if (!walkable(x, z)) return false;
    }
    return true;
}

bool NavPathfinder::findPath(const NavGrid& grid, Vec2 start, Vec2 goal, std::vector<Vec2>& outPath,
                             int maxExpansions) {
    outPath.clear();
    if (grid.empty()) return false;

    int sx, sz, gx, gz;
    if (!grid.worldToCell(start.x, start.y, sx, sz)) {
        if (!grid.nearestWalkable(start.x, start.y, sx, sz, 4)) return false;
    } else if (!grid.walkable(sx, sz)) {
        if (!grid.nearestWalkable(start.x, start.y, sx, sz, 4)) return false;
    }
    if (!grid.worldToCell(goal.x, goal.y, gx, gz) || !grid.walkable(gx, gz)) return false;

    const int startIdx = grid.index(sx, sz);
    const int goalIdx = grid.index(gx, gz);
    const int32_t startComp = grid.component(sx, sz);
    const int32_t goalComp = grid.component(gx, gz);
    if (startComp <= 0 || startComp != goalComp) return false;  // O(1) connected-component rejection
    if (startIdx == goalIdx) {
        outPath.push_back(grid.cellToWorld(gx, gz));
        return true;
    }

    // Advance generation tag; wrap cleanly if it ever hits UINT32_MAX.
    if (++gen == 0) {
        std::memset(seenGen, 0, sizeof(seenGen));
        std::memset(closedGen, 0, sizeof(closedGen));
        gen = 1;
    }
    const uint32_t tag = gen;

    auto heuristic = [&](int ix, int iz) {
        const float dx = (float)std::abs(ix - gx), dz = (float)std::abs(iz - gz);
        // Octile distance scaled by minimum cell cost (1) so it stays admissible.
        return (dx + dz) + (1.41421356f - 2.f) * std::min(dx, dz);
    };

    heapSize = 0;
    auto push = [&](int16_t idx, float f) {
        int i = heapSize++;
        heap[i] = {f, idx};
        while (i > 0) {
            int p = (i - 1) >> 1;
            if (heap[p].f <= heap[i].f) break;
            std::swap(heap[p], heap[i]);
            i = p;
        }
    };
    auto pop = [&]() -> int16_t {
        int16_t top = heap[0].idx;
        heap[0] = heap[--heapSize];
        int i = 0;
        for (;;) {
            int l = i * 2 + 1, r = l + 1, best = i;
            if (l < heapSize && heap[l].f < heap[best].f) best = l;
            if (r < heapSize && heap[r].f < heap[best].f) best = r;
            if (best == i) break;
            std::swap(heap[i], heap[best]);
            i = best;
        }
        return top;
    };

    seenGen[startIdx] = tag;
    gScore[startIdx] = 0.f;
    parent[startIdx] = -1;
    push((int16_t)startIdx, heuristic(sx, sz));

    int expanded = 0;
    bool found = false;
    while (heapSize > 0) {
        const int cur = pop();
        if (closedGen[cur] == tag) continue;
        closedGen[cur] = tag;
        if (cur == goalIdx) {
            found = true;
            break;
        }
        if (++expanded > maxExpansions) break;

        const int cx = cur % NavGrid::kSize, cz = cur / NavGrid::kSize;
        const float curG = gScore[cur];

        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) continue;
                const int nx = cx + dx, nz = cz + dz;
                if (!grid.inBounds(nx, nz)) continue;
                const int nIdx = grid.index(nx, nz);
                const uint8_t c = grid.cost[nIdx];
                if (c == 0 || closedGen[nIdx] == tag) continue;
                if (dx != 0 && dz != 0) {
                    // No corner cutting: both orthogonal neighbours must be walkable.
                    if (grid.cost[grid.index(cx + dx, cz)] == 0 || grid.cost[grid.index(cx, cz + dz)] == 0)
                        continue;
                }
                const float stepLen = (dx != 0 && dz != 0) ? 1.41421356f : 1.f;
                const float tentativeG = curG + stepLen * (float)c;
                if (seenGen[nIdx] != tag || tentativeG < gScore[nIdx]) {
                    seenGen[nIdx] = tag;
                    gScore[nIdx] = tentativeG;
                    parent[nIdx] = (int16_t)cur;
                    push((int16_t)nIdx, tentativeG + heuristic(nx, nz));
                }
            }
        }
    }

    if (!found) return false;

    // Reconstruct cell chain from goal back to start.
    std::vector<int> raw;
    for (int cur = goalIdx; cur >= 0; cur = parent[cur]) {
        raw.push_back(cur);
        if (cur == startIdx) break;
    }
    std::reverse(raw.begin(), raw.end());

    // Line-of-sight string-pulling to drop redundant intermediate waypoints.
    std::vector<int> smooth;
    smooth.reserve(raw.size());
    size_t anchor = 0;
    while (anchor + 1 < raw.size()) {
        size_t furthest = anchor + 1;
        const int ax = raw[anchor] % NavGrid::kSize, az = raw[anchor] / NavGrid::kSize;
        for (size_t probe = raw.size() - 1; probe > anchor + 1; --probe) {
            const int px = raw[probe] % NavGrid::kSize, pz = raw[probe] / NavGrid::kSize;
            if (grid.lineOfSight(ax, az, px, pz)) {
                furthest = probe;
                break;
            }
        }
        smooth.push_back(raw[furthest]);
        anchor = furthest;
    }
    if (smooth.empty()) smooth.push_back(goalIdx);

    outPath.reserve(smooth.size());
    for (int idx : smooth) {
        const int ix = idx % NavGrid::kSize, iz = idx / NavGrid::kSize;
        outPath.push_back(grid.cellToWorld(ix, iz));
    }
    return true;
}

}  // namespace ash

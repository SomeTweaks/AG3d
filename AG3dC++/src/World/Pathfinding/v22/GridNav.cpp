#include "GridNav.h"
#include "../../Core/Math/AGMath.h"

#include <cmath>
#include <algorithm>
#include <limits>
#include <numeric>

namespace ag3d::world::nav {

// ---------------------------------------------------------------------
// Grid implementation
// ---------------------------------------------------------------------

namespace {

// Pack x and z into a single 32-bit key: z in upper 16 bits, x in lower 16.
[[nodiscard]] std::uint32_t PackCellKey(std::int32_t x, std::int32_t z) noexcept {
    return (static_cast<std::uint32_t>(z) << 16) | (static_cast<std::uint32_t>(x) & 0xFFFF);
}

} // anonymous namespace

Grid::Grid(const GridConfig& cfg) : cfg_(cfg), cells_(cfg.width * cfg.height, GridCell::Obstacle) {}

void Grid::BuildFromRoadGrid(const CityRoadGrid& roadGrid) {
    // Reset all cells to obstacle.
    std::fill(cells_.begin(), cells_.end(), GridCell::Obstacle);

    // For each road segment, mark all cells that the segment passes through
    // as walkable. We use a simple line-DDA over the grid to cover every
    // cell the segment touches, including its width.
    for (const auto& segment : roadGrid.roads) {
        float halfWidth = segment.width * 0.5f;

        // Convert segment endpoints to grid coordinates.
        auto start = WorldToGrid(segment.start.x, segment.start.z);
        auto end = WorldToGrid(segment.end.x, segment.end.z);

        int x0 = start.first;
        int z0 = start.second;
        int x1 = end.first;
        int z1 = end.second;

        // Clamp to grid bounds.
        if (x0 < 0) x0 = 0; if (x0 >= static_cast<int>(cfg_.width)) x0 = cfg_.width - 1;
        if (z0 < 0) z0 = 0; if (z0 >= static_cast<int>(cfg_.height)) z0 = cfg_.height - 1;
        if (x1 < 0) x1 = 0; if (x1 >= static_cast<int>(cfg_.width)) x1 = cfg_.width - 1;
        if (z1 < 0) z1 = 0; if (z1 >= static_cast<int>(cfg_.height)) z1 = cfg_.height - 1;

        int dx = std::abs(x1 - x0);
        int dz = std::abs(z1 - z0);
        int xs = (x0 < x1) ? 1 : (x0 > x1) ? -1 : 0;
        int zs = (z0 < z1) ? 1 : (z0 > z1) ? -1 : 0;

        if (dx >= dz) {
            // X‑dominant line. Interpolate width across Z.
            float fz = static_cast<float>(z0);
            for (int x = x0; x != x1 + xs; x += xs) {
                float t = static_cast<float>(x - x0) / std::max(1, dx);
                float zCenter = z0 + t * (z1 - z0);
                float halfZ = halfWidth * (1.0f - std::abs(1.0f - 2.0f * t));
                int zMin = std::max(0, std::min(static_cast<int>(cfg_.height) - 1,
                    std::int32_t(std::roundf(zCenter - halfZ))));
                int zMax = std::max(0, std::min(static_cast<int>(cfg_.height) - 1,
                    std::int32_t(std::roundf(zCenter + halfZ))));
                for (int z = zMin; z <= zMax; ++z) {
                    cells_[z * cfg_.width + x] = GridCell::Walkable;
                }
            }
        } else {
            // Z‑dominant line. Interpolate width across X.
            float fx = static_cast<float>(x0);
            for (int z = z0; z != z1 + zs; z += zs) {
                float t = static_cast<float>(z - z0) / std::max(1, dz);
                float xCenter = x0 + t * (x1 - x0);
                float halfX = halfWidth * (1.0f - std::abs(1.0f - 2.0f * t));
                int xMin = std::max(0, std::min(static_cast<int>(cfg_.width) - 1,
                    std::int32_t(std::roundf(xCenter - halfX))));
                int xMax = std::max(0, std::min(static_cast<int>(cfg_.width) - 1,
                    std::int32_t(std::roundf(xCenter + halfX))));
                for (int x = xMin; x <= xMax; ++x) {
                    cells_[z * cfg_.width + x] = GridCell::Walkable;
                }
            }
        }
    }
}

void Grid::BuildFromMask(const std::vector<std::uint8_t>& mask) {
    std::size_t expectedBytes = (cfg_.width * cfg_.height + 7) / 8;
    if (mask.size() != expectedBytes) {
        // Size mismatch – leave all cells as obstacle.
        return;
    }
    std::fill(cells_.begin(), cells_.end(), GridCell::Obstacle);

    // Decode: row-major, each row's bits are MSB-first.
    for (std::int32_t z = 0; z < static_cast<std::int32_t>(cfg_.height); ++z) {
        for (std::int32_t x = 0; x < static_cast<std::int32_t>(cfg_.width); ++x) {
            std::size_t byteIdx = static_cast<std::size_t>(z) * ((cfg_.width + 7) / 8) + (x / 8);
            std::uint8_t bit = (mask[byteIdx] >> (7 - (x % 8))) & 1u;
            if (bit) {
                cells_[z * cfg_.width + x] = GridCell::Walkable;
            }
        }
    }
}

bool Grid::IsWalkable(std::uint32_t x, std::uint32_t z) const noexcept {
    if (x >= cfg_.width || z >= cfg_.height) return false;
    return cells_[z * cfg_.width + x] == GridCell::Walkable;
}

std::pair<std::int32_t, std::int32_t> Grid::WorldToGrid(float wx, float wz) const noexcept {
    std::int32_t x = static_cast<std::int32_t>(std::floorf(wx / cfg_.cellSize));
    std::int32_t z = static_cast<std::int32_t>(std::floorf(wz / cfg_.cellSize));
    if (x < 0) x = 0;
    if (x >= static_cast<std::int32_t>(cfg_.width)) x = static_cast<std::int32_t>(cfg_.width) - 1;
    if (z < 0) z = 0;
    if (z >= static_cast<std::int32_t>(cfg_.height)) z = static_cast<std::int32_t>(cfg_.height) - 1;
    return {x, z};
}

Vector3 Grid::GridToWorld(std::uint32_t x, std::uint32_t z) const noexcept {
    return { static_cast<float>(x) * cfg_.cellSize + cfg_.cellSize * 0.5f,
             0.0f,
             static_cast<float>(z) * cfg_.cellSize + cfg_.cellSize * 0.5f };
}

std::uint32_t Grid::FNVHash() const noexcept {
    constexpr std::uint32_t kFNVOffsetBasis = 2166136261u;
    constexpr std::uint32_t kFNVPrime = 16777619u;
    std::uint32_t hash = kFNVOffsetBasis;
    for (std::size_t i = 0; i < cells_.size(); ++i) {
        std::uint8_t cellVal = static_cast<std::uint8_t>(cells_[i]);
        hash ^= cellVal;
        hash *= kFNVPrime;
    }
    return hash;
}

// ---------------------------------------------------------------------
// Grid line-of-sight (DDA ray traversal)
// ---------------------------------------------------------------------

[[nodiscard]] bool GridLineOfSight(const Grid& grid,
                                    std::int32_t x1, std::int32_t z1,
                                    std::int32_t x2, std::int32_t z2) noexcept {
    int dx = std::abs(x2 - x1);
    int dz = std::abs(z2 - z1);
    int xs = (x1 < x2) ? 1 : (x1 > x2) ? -1 : 0;
    int zs = (z1 < z2) ? 1 : (z1 > z2) ? -1 : 0;

    std::int32_t x = x1;
    std::int32_t z = z1;

    // Helper to check current cell.
    auto CheckCell = [&]() -> bool {
        if (!grid.IsWalkable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z))) {
            return false;
        }
        return true;
    };

    // Start cell.
    if (!CheckCell()) return false;

    if (dx >= dz) {
        // X‑dominant traversal.
        float zStep = dz / float(std::max(1, dx));
        float currentZ = float(z1);
        for (int i = 0; i <= dx; ++i) {
            // Advance Z if we've crossed into the next row.
            if (std::floorf(currentZ + 0.5f) != float(z)) {
                z += zs;
                if (z < 0 || z >= grid.Config().height) return false;
            }
            if (!CheckCell()) return false;
            currentZ += zStep;
            x += xs;
            if (x < 0 || x >= grid.Config().width) return false;
        }
    } else {
        // Z‑dominant traversal.
        float xStep = dx / float(std::max(1, dz));
        float currentX = float(x1);
        for (int i = 0; i <= dz; ++i) {
            if (std::floorf(currentX + 0.5f) != float(x)) {
                x += xs;
                if (x < 0 || x >= grid.Config().width) return false;
            }
            if (!CheckCell()) return false;
            currentX += xStep;
            z += zs;
            if (z < 0 || z >= grid.Config().height) return false;
        }
    }

    // End cell already checked in the loop.
    return true;
}

// ---------------------------------------------------------------------
// A* Search with deterministic tie-breaking
// ---------------------------------------------------------------------

namespace {

// Compute octile heuristic: h = max(|dx|,|dz|) + (1.412-1) * min(|dx|,|dz|)
// We encode cost as integer: axis=1, diag=2 (since 1.412 ≈ 2 for int math,
  // and the heuristic factor 0.412 handles the scaling).
[[nodiscard]] int OctileHeuristic(std::int32_t dx, std::int32_t dz) noexcept {
    int adx = std::abs(dx);
    int adz = std::abs(dz);
    int minDim = std::min(adx, adz);
    int maxDim = std::max(adx, adz);
    // h = max + int(0.412 * min)  →  using integer multiply for determinism
    return maxDim + static_cast<int>(0.412f * minDim);
}

// Try to expand one successor in a given direction.
template<typename CostFn>
void TrySuccessor(std::int32_t cx, std::int32_t cz,
                  std::int32_t dx, std::int32_t dz,
                  const Grid& grid,
                  std::vector<std::int32_t>& g,
                  std::vector<std::int32_t>& parent,
                  std::vector<std::int32_t>& open,
                  std::int32_t currentKey,
                  CostFn costFn) {
    std::int32_t nx = cx + dx;
    std::int32_t nz = cz + dz;
    if (nx < 0 || nx >= static_cast<std::int32_t>(grid.Config().width)) return;
    if (nz < 0 || nz >= static_cast<std::int32_t>(grid.Config().height)) return;
    if (!grid.IsWalkable(nx, nz)) return;

    std::int32_t nKey = PackCellKey(nx, nz);
    std::int32_t gThrough = g[currentKey] + costFn(dx, dz);
    if (gThrough < g[nKey]) {
        g[nKey] = gThrough;
        parent[nKey] = currentKey;
        open.push_back(nKey);
    }
}

} // anonymous namespace

std::vector<std::pair<std::int32_t, std::int32_t>> AStarSearch(
    const Grid& grid,
    std::pair<std::int32_t, std::int32_t> start,
    std::pair<std::int32_t, std::int32_t> target,
    DeterministicRng& rng) {

    // Validate start/target are walkable.
    if (!grid.IsWalkable(start.first, start.second) ||
        !grid.IsWalkable(target.first, target.second)) {
        return {};
    }

    constexpr std::int32_t kMaxG = std::numeric_limits<std::int32_t>::max();
    std::size_t numCells = static_cast<std::size_t>(grid.Config().width) * grid.Config().height;
    std::vector<std::int32_t> g(numCells, kMaxG);
    std::vector<std::int32_t> parent(numCells, -1);

    // Open set: simple vector, we select min f each iteration deterministically.
    std::vector<std::int32_t> open;

    auto startKey = PackCellKey(start.first, start.second);
    g[startKey] = 0;

    // Helper to compute f = g + h for a cell key.
    auto ComputeF = [&](std::int32_t key) -> std::int32_t {
        std::int32_t cg = g[key];
        if (cg == kMaxG) return kMaxG;
        std::int32_t x = key % static_cast<std::int32_t>(grid.Config().width);
        std::int32_t z = key / static_cast<std::int32_t>(grid.Config().width);
        int dx = x - target.first;
        int dz = z - target.second;
        int h = OctileHeuristic(dx, dz);
        return cg + h;
    };

    open.push_back(startKey);

    while (!open.empty()) {
        // Deterministically select the open node with minimum f.
        // Tie-break: lower cell-key hash, then RNG.
        std::size_t bestIdx = 0;
        for (std::size_t i = 1; i < open.size(); ++i) {
            std::int32_t aKey = open[i];
            std::int32_t bKey = open[bestIdx];

            std::int32_t af = ComputeF(aKey);
            std::int32_t bf = ComputeF(bKey);
            if (af < bf) { bestIdx = i; continue; }
            if (af > bf) continue;

            // f values equal → deterministic tie-break.
            std::uint32_t ha = static_cast<std::uint32_t>(aKey) * 0x9e3779b9u;
            std::uint32_t hb = static_cast<std::uint32_t>(bKey) * 0x9e3779b9u;
            if (ha != hb) { bestIdx = (ha < hb) ? i : bestIdx; continue; }

            // Final RNG tie-break.
            std::uint32_t ra = rng.NextUInt32();
            std::uint32_t rb = rng.NextUInt32();
            if (ra < rb) bestIdx = i;
        }

        std::int32_t currentKey = open[bestIdx];
        open.erase(open.begin() + bestIdx);

        // Goal test.
        if (currentKey == PackCellKey(target.first, target.second)) {
            // Reconstruct path.
            std::vector<std::pair<std::int32_t, std::int32_t>> path;
            std::int32_t cur = currentKey;
            while (cur != startKey) {
                std::int32_t p = parent[cur];
                if (p == -1) break;
                std::int32_t cx = cur % static_cast<std::int32_t>(grid.Config().width);
                std::int32_t cz = cur / static_cast<std::int32_t>(grid.Config().width);
                path.emplace_back(cx, cz);
                cur = p;
            }
            path.emplace_back(start.first, start.second);
            std::reverse(path.begin(), path.end());
            return path;
        }

        // Expand successors: 4 cardinal + 4 diagonal.
        std::int32_t cx = currentKey % static_cast<std::int32_t>(grid.Config().width);
        std::int32_t cz = currentKey / static_cast<std::int32_t>(grid.Config().width);
        std::int32_t cg = g[currentKey];

        // Cardinal directions (cost 1)
        TrySuccessor(cx, cz, 1, 0, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 1; });
        TrySuccessor(cx, cz, -1, 0, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 1; });
        TrySuccessor(cx, cz, 0, 1, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 1; });
        TrySuccessor(cx, cz, 0, -1, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 1; });

        // Diagonal directions (cost 2, approximating 1.412; heuristic factor 0.412 handles it)
        TrySuccessor(cx, cz, 1, 1, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 2; });
        TrySuccessor(cx, cz, -1, -1, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 2; });
        TrySuccessor(cx, cz, 1, -1, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 2; });
        TrySuccessor(cx, cz, -1, 1, grid, g, parent, open, currentKey,
            [](std::int32_t, std::int32_t) { return 2; });
    }

    // No path found.
    return {};
}

// ---------------------------------------------------------------------
// Path smoothing
// ---------------------------------------------------------------------

namespace ag3d::world::nav {

std::vector<std::pair<std::int32_t, std::int32_t>> SmoothPath(
    const Grid& grid,
    const std::vector<std::pair<std::int32_t, std::int32_t>>& rawPath) {
    if (rawPath.size() <= 2) return rawPath;

    std::vector<std::pair<std::int32_t, std::int32_t>> smoothed;
    smoothed.reserve(rawPath.size());

    std::int32_t i = 0;
    while (i < static_cast<std::int32_t>(rawPath.size())) {
        // Try to jump as far forward as possible from i.
        std::int32_t bestJ = i + 1;
        for (std::int32_t j = static_cast<std::int32_t>(rawPath.size()) - 1; j > i + 1; --j) {
            if (GridLineOfSight(grid,
                                rawPath[i].first, rawPath[i].second,
                                rawPath[j].first, rawPath[j].second)) {
                bestJ = j;
                break;
            }
        }
        smoothed.push_back(rawPath[bestJ]);

        // Advance i to the cell we just jumped to (but start searching from i+1
        // to keep the corridor effect).
        i = bestJ;
    }

    // Ensure start and end are preserved.
    if (!smoothed.empty()) {
        smoothed.front() = rawPath.front();
        smoothed.back() = rawPath.back();
    }
    return smoothed;
}

} // namespace ag3d::world::nav

// ---------------------------------------------------------------------
// PathCache implementation
// ---------------------------------------------------------------------

namespace ag3d::world::nav {

PathCache::PathCache(std::size_t maxEntries) : maxEntries_(maxEntries) {
    cache_.reserve(maxEntries_);
}

const std::vector<std::pair<std::int32_t, std::int32_t>>*
PathCache::Lookup(std::uint32_t pathHash) noexcept {
    for (auto& entry : cache_) {
        if (entry.pathHash == pathHash) {
            hitCount_++;
            return &entry.path;
        }
    }
    missCount_++;
    return nullptr;
}

void PathCache::Insert(std::uint32_t pathHash,
                       const std::vector<std::pair<std::int32_t, std::int32_t>>& path) noexcept {
    // If already present, update.
    for (auto& entry : cache_) {
        if (entry.pathHash == pathHash) {
            entry.path = path;
            entry.accessCount++;
            return;
        }
    }
    // Evict least-recently-used if full.
    if (cache_.size() >= maxEntries_) {
        auto it = std::min_element(cache_.begin(), cache_.end(),
            [](const CacheEntry& a, const CacheEntry& b) {
                return a.accessCount < b.accessCount;
            });
        *it = {pathHash, path, 1};
    } else {
        cache_.push_back({pathHash, path, 1});
    }
}

// ---------------------------------------------------------------------
// High-level FindPath API
// ---------------------------------------------------------------------

namespace {

std::uint32_t PackCellKey(std::int32_t x, std::int32_t z) noexcept {
    return (static_cast<std::uint32_t>(z) << 16) | (static_cast<std::uint32_t>(x) & 0xFFFF);
}

} // anonymous namespace

std::vector<Vector2> FindPath(
    const Grid& grid,
    Vector3 startWorld,
    Vector3 goalWorld,
    DeterministicRng& rng) {

    // Convert world start/goal to grid cells.
    auto startGrid = grid.WorldToGrid(startWorld.x, startWorld.z);
    auto goalGrid = grid.WorldToGrid(goalWorld.x, goalWorld.z);

    // A* search on grid.
    auto rawPath = AStarSearch(grid, startGrid, goalGrid, rng);
    if (rawPath.empty()) return {};

    // Smooth via string-pulling.
    auto smoothed = SmoothPath(grid, rawPath);

    // Convert smoothed grid cells to world Vector2 points.
    std::vector<Vector2> result;
    result.reserve(smoothed.size());
    for (auto [gx, gz] : smoothed) {
        Vector3 world = grid.GridToWorld(gx, gz);
        result.push_back({world.x, world.z});
    }
    return result;
}

std::vector<Vector2> FindPath(
    const CityRoadGrid& roadGrid,
    Vector3 startWorld,
    Vector3 goalWorld,
    DeterministicRng& rng,
    GridConfig cfg) {

    // Build grid from road network.
    Grid grid(cfg);
    grid.BuildFromRoadGrid(roadGrid);

    // Run the core FindPath.
    return FindPath(grid, startWorld, goalWorld, rng);
}

} // namespace ag3d::world::nav
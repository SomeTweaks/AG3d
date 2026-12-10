// GridNav.cpp - deterministic grid navigation (A* + string-pulling + LRU cache).
// Clean-room implementation of the API declared in GridNav.h.
#include "GridNav.h"

#include <cmath>
#include <queue>

namespace ag3d::world::nav {

namespace {

constexpr std::int32_t kInvalidIndex = -1;

[[nodiscard]] std::int32_t CellIndex(const GridConfig& cfg, std::int32_t x, std::int32_t z) noexcept {
    if (x < 0 || z < 0 || x >= static_cast<std::int32_t>(cfg.width) ||
        z >= static_cast<std::int32_t>(cfg.height)) {
        return kInvalidIndex;
    }
    return z * static_cast<std::int32_t>(cfg.width) + x;
}

}  // namespace

std::uint32_t PackCellKey(std::int32_t x, std::int32_t z) noexcept {
    return (static_cast<std::uint32_t>(z) << 16) | (static_cast<std::uint32_t>(x) & 0xFFFFu);
}

// ---------------------------------------------------------------------------
// Grid
// ---------------------------------------------------------------------------

Grid::Grid(const GridConfig& cfg) : cfg_(cfg) {
    cells_.assign(static_cast<std::size_t>(cfg_.width) * cfg_.height, GridCell::Obstacle);
}

void Grid::BuildFromRoadGrid(const ag3d::pcg::CityRoadGrid& roadGrid) {
    cells_.assign(static_cast<std::size_t>(cfg_.width) * cfg_.height, GridCell::Obstacle);
    const float half = 0.5f * cfg_.cellSize;
    for (const ag3d::pcg::CityRoadSegment& seg : roadGrid.roads) {
        const float dx = seg.end.x - seg.start.x;
        const float dz = seg.end.z - seg.start.z;
        const float length = std::sqrt(dx * dx + dz * dz);
        const float radius = 0.5f * seg.width;
        const int steps = std::max(1, static_cast<int>(length / (0.5f * cfg_.cellSize)));
        for (int s = 0; s <= steps; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(steps);
            const float cx = seg.start.x + dx * t;
            const float cz = seg.start.z + dz * t;
            // Mark every cell whose center is within radius+half of the segment.
            const auto [c0x, c0z] = WorldToGrid(cx - radius - half, cz - radius - half);
            const auto [c1x, c1z] = WorldToGrid(cx + radius + half, cz + radius + half);
            for (std::int32_t z = c0z; z <= c1z; ++z) {
                for (std::int32_t x = c0x; x <= c1x; ++x) {
                    const std::int32_t idx = CellIndex(cfg_, x, z);
                    if (idx == kInvalidIndex)
                        continue;
                    const Vector3 center = GridToWorld(static_cast<std::uint32_t>(x),
                                                       static_cast<std::uint32_t>(z));
                    const float ddx = center.x - cx;
                    const float ddz = center.z - cz;
                    if (ddx * ddx + ddz * ddz <= (radius + half) * (radius + half))
                        cells_[static_cast<std::size_t>(idx)] = GridCell::Walkable;
                }
            }
        }
    }
    for (const ag3d::pcg::CityRoadIntersection& inter : roadGrid.intersections) {
        const float radius = 0.5f * std::max(inter.axisUWidth, inter.axisVWidth) + half;
        const auto [c0x, c0z] = WorldToGrid(inter.position.x - radius, inter.position.z - radius);
        const auto [c1x, c1z] = WorldToGrid(inter.position.x + radius, inter.position.z + radius);
        for (std::int32_t z = c0z; z <= c1z; ++z) {
            for (std::int32_t x = c0x; x <= c1x; ++x) {
                const std::int32_t idx = CellIndex(cfg_, x, z);
                if (idx == kInvalidIndex)
                    continue;
                const Vector3 center = GridToWorld(static_cast<std::uint32_t>(x),
                                                   static_cast<std::uint32_t>(z));
                const float ddx = center.x - inter.position.x;
                const float ddz = center.z - inter.position.z;
                if (ddx * ddx + ddz * ddz <= radius * radius)
                    cells_[static_cast<std::size_t>(idx)] = GridCell::Walkable;
            }
        }
    }
}

void Grid::BuildFromMask(const std::vector<std::uint8_t>& mask) {
    const std::size_t cells = static_cast<std::size_t>(cfg_.width) * cfg_.height;
    cells_.assign(cells, GridCell::Obstacle);
    const std::size_t bytes = (cells + 7) / 8;
    if (mask.size() < bytes)
        return;
    for (std::size_t i = 0; i < cells; ++i) {
        const std::uint8_t byte = mask[i / 8];
        const int bit = 7 - static_cast<int>(i % 8);  // MSB = cell 0 of the row
        if ((byte >> bit) & 1u)
            cells_[i] = GridCell::Walkable;
    }
}

bool Grid::IsWalkable(std::uint32_t x, std::uint32_t z) const noexcept {
    if (x >= cfg_.width || z >= cfg_.height)
        return false;
    return cells_[static_cast<std::size_t>(z) * cfg_.width + x] == GridCell::Walkable;
}

std::pair<std::int32_t, std::int32_t> Grid::WorldToGrid(float wx, float wz) const noexcept {
    const float originX = -0.5f * cfg_.width * cfg_.cellSize;
    const float originZ = -0.5f * cfg_.height * cfg_.cellSize;
    const auto x = static_cast<std::int32_t>(std::floor((wx - originX) / cfg_.cellSize));
    const auto z = static_cast<std::int32_t>(std::floor((wz - originZ) / cfg_.cellSize));
    return {std::clamp(x, 0, static_cast<std::int32_t>(cfg_.width) - 1),
            std::clamp(z, 0, static_cast<std::int32_t>(cfg_.height) - 1)};
}

Vector3 Grid::GridToWorld(std::uint32_t x, std::uint32_t z) const noexcept {
    const float originX = -0.5f * cfg_.width * cfg_.cellSize;
    const float originZ = -0.5f * cfg_.height * cfg_.cellSize;
    return Vector3{originX + (static_cast<float>(x) + 0.5f) * cfg_.cellSize, 0.0f,
                   originZ + (static_cast<float>(z) + 0.5f) * cfg_.cellSize};
}

std::uint32_t Grid::FNVHash() const noexcept {
    std::uint32_t hash = 2166136261u;
    for (GridCell cell : cells_) {
        hash ^= static_cast<std::uint32_t>(cell);
        hash *= 16777619u;
    }
    return hash;
}

// ---------------------------------------------------------------------------
// A*
// ---------------------------------------------------------------------------

bool GridLineOfSight(const Grid& grid, std::int32_t x1, std::int32_t z1,
                     std::int32_t x2, std::int32_t z2) noexcept {
    // DDA over the cells the segment passes through.
    const std::int32_t dx = x2 - x1;
    const std::int32_t dz = z2 - z1;
    const std::int32_t steps = std::max(std::abs(dx), std::abs(dz));
    if (steps == 0)
        return grid.IsWalkable(static_cast<std::uint32_t>(x1), static_cast<std::uint32_t>(z1));
    for (std::int32_t i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const auto x = static_cast<std::int32_t>(std::lround(x1 + dx * t));
        const auto z = static_cast<std::int32_t>(std::lround(z1 + dz * t));
        if (!grid.IsWalkable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z)))
            return false;
    }
    return true;
}

std::vector<std::pair<std::int32_t, std::int32_t>> AStarSearch(
    const Grid& grid,
    std::pair<std::int32_t, std::int32_t> start,
    std::pair<std::int32_t, std::int32_t> target,
    DeterministicRng& rng) {
    (void)rng;  // tie-breaking is insertion-order based, fully deterministic.
    const GridConfig cfg = grid.Config();
    const std::int32_t startIdx = CellIndex(cfg, start.first, start.second);
    const std::int32_t targetIdx = CellIndex(cfg, target.first, target.second);
    std::vector<std::pair<std::int32_t, std::int32_t>> empty;
    if (startIdx == kInvalidIndex || targetIdx == kInvalidIndex)
        return empty;
    if (!grid.IsWalkable(static_cast<std::uint32_t>(start.first), static_cast<std::uint32_t>(start.second)) ||
        !grid.IsWalkable(static_cast<std::uint32_t>(target.first), static_cast<std::uint32_t>(target.second)))
        return empty;

    const std::size_t cellCount = static_cast<std::size_t>(cfg.width) * cfg.height;
    std::vector<std::int32_t> gScore(cellCount, std::numeric_limits<std::int32_t>::max());
    std::vector<std::int32_t> parent(cellCount, kInvalidIndex);
    std::vector<bool> closed(cellCount, false);

    // Min-heap of (f, tiebreak, cellIndex); tiebreak = insertion counter for
    // deterministic FIFO ordering among equal f.
    using HeapEntry = std::tuple<std::int32_t, std::int64_t, std::int32_t>;
    std::priority_queue<HeapEntry, std::vector<HeapEntry>, std::greater<HeapEntry>> open;
    std::int64_t counter = 0;

    auto heuristic = [&](std::int32_t idx) {
        const std::int32_t x = idx % static_cast<std::int32_t>(cfg.width);
        const std::int32_t z = idx / static_cast<std::int32_t>(cfg.width);
        const std::int32_t dx = std::abs(x - target.first);
        const std::int32_t dz = std::abs(z - target.second);
        // Admissible octile heuristic (scaled x1000): h = 1000*max + 414*min
        // (D2-2D = sqrt(2)-2 < 0, so the min term must SHRINK, not grow: 1412
        // made it inadmissible and A* returned non-minimal paths).
        return static_cast<std::int32_t>((std::max(dx, dz) * 1000) +
                                          (std::min(dx, dz)) * 414);
    };

    gScore[static_cast<std::size_t>(startIdx)] = 0;
    open.emplace(heuristic(startIdx), counter++, startIdx);

    static constexpr std::int32_t kDirs[8][2] = {
        {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};

    while (!open.empty()) {
        const auto [f, tie, current] = open.top();
        open.pop();
        if (closed[static_cast<std::size_t>(current)])
            continue;
        closed[static_cast<std::size_t>(current)] = true;
        if (current == targetIdx) {
            // Reconstruct.
            std::vector<std::pair<std::int32_t, std::int32_t>> path;
            for (std::int32_t c = current; c != kInvalidIndex; c = parent[static_cast<std::size_t>(c)]) {
                const std::int32_t x = c % static_cast<std::int32_t>(cfg.width);
                const std::int32_t z = c / static_cast<std::int32_t>(cfg.width);
                path.push_back({x, z});
            }
            std::reverse(path.begin(), path.end());
            return path;
        }
        const std::int32_t cx = current % static_cast<std::int32_t>(cfg.width);
        const std::int32_t cz = current / static_cast<std::int32_t>(cfg.width);
        for (const auto& dir : kDirs) {
            const std::int32_t nx = cx + dir[0];
            const std::int32_t nz = cz + dir[1];
            const std::int32_t nIdx = CellIndex(cfg, nx, nz);
            if (nIdx == kInvalidIndex)
                continue;
            if (!grid.IsWalkable(static_cast<std::uint32_t>(nx), static_cast<std::uint32_t>(nz)))
                continue;
            // No corner cutting on diagonals.
            if (dir[0] != 0 && dir[1] != 0) {
                if (!grid.IsWalkable(static_cast<std::uint32_t>(cx + dir[0]), static_cast<std::uint32_t>(cz)) ||
                    !grid.IsWalkable(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cz + dir[1])))
                    continue;
            }
            const std::int32_t stepCost = (dir[0] != 0 && dir[1] != 0) ? 1412 : 1000;
            const std::int32_t tentative = gScore[static_cast<std::size_t>(current)] + stepCost;
            if (tentative < gScore[static_cast<std::size_t>(nIdx)]) {
                gScore[static_cast<std::size_t>(nIdx)] = tentative;
                parent[static_cast<std::size_t>(nIdx)] = current;
                open.emplace(tentative + heuristic(nIdx), counter++, nIdx);
            }
        }
    }
    return empty;
}

// ---------------------------------------------------------------------------
// Smoothing
// ---------------------------------------------------------------------------

std::vector<std::pair<std::int32_t, std::int32_t>> SmoothPath(
    const Grid& grid,
    const std::vector<std::pair<std::int32_t, std::int32_t>>& rawPath) {
    if (rawPath.size() <= 2)
        return rawPath;
    std::vector<std::pair<std::int32_t, std::int32_t>> smoothed;
    smoothed.push_back(rawPath.front());
    std::size_t anchor = 0;
    while (anchor + 1 < rawPath.size()) {
        std::size_t farthest = anchor + 1;
        for (std::size_t j = rawPath.size() - 1; j > anchor + 1; --j) {
            if (GridLineOfSight(grid, rawPath[anchor].first, rawPath[anchor].second,
                                rawPath[j].first, rawPath[j].second)) {
                farthest = j;
                break;
            }
        }
        smoothed.push_back(rawPath[farthest]);
        anchor = farthest;
    }
    if (smoothed.back() != rawPath.back())
        smoothed.push_back(rawPath.back());
    return smoothed;
}

// ---------------------------------------------------------------------------
// PathCache
// ---------------------------------------------------------------------------

PathCache::PathCache(std::size_t maxEntries) : maxEntries_(maxEntries) {
    cache_.reserve(maxEntries_);
}

bool PathCache::Lookup(std::uint32_t pathHash,
                       std::vector<std::pair<std::int32_t, std::int32_t>>& out) noexcept {
    for (auto& entry : cache_) {
        if (entry.pathHash == pathHash) {
            ++hitCount_;
            ++entry.accessCount;
            out = entry.path;  // copy: cache_ may reallocate on later Insert
            return true;
        }
    }
    ++missCount_;
    return false;
}

void PathCache::Insert(std::uint32_t pathHash,
                       const std::vector<std::pair<std::int32_t, std::int32_t>>& path) noexcept {
    for (auto& entry : cache_) {
        if (entry.pathHash == pathHash) {
            entry.path = path;
            ++entry.accessCount;
            return;
        }
    }
    if (cache_.size() >= maxEntries_ && !cache_.empty()) {
        // Evict least-recently-used (lowest accessCount; ties -> oldest).
        auto it = std::min_element(cache_.begin(), cache_.end(),
                                   [](const CacheEntry& a, const CacheEntry& b) {
                                       return a.accessCount < b.accessCount;
                                   });
        *it = {pathHash, path, 1};
        return;
    }
    cache_.push_back({pathHash, path, 1});
}

// ---------------------------------------------------------------------------
// High-level FindPath
// ---------------------------------------------------------------------------

std::vector<Vector2> FindPath(const Grid& grid, Vector3 startWorld, Vector3 goalWorld,
                              DeterministicRng& rng) {
    const auto [sx, sz] = grid.WorldToGrid(startWorld.x, startWorld.z);
    const auto [gx, gz] = grid.WorldToGrid(goalWorld.x, goalWorld.z);
    const std::vector<std::pair<std::int32_t, std::int32_t>> raw =
        AStarSearch(grid, {sx, sz}, {gx, gz}, rng);
    if (raw.empty())
        return {};
    const auto smoothed = SmoothPath(grid, raw);
    std::vector<Vector2> result;
    result.reserve(smoothed.size());
    for (const auto& [cx, cz] : smoothed) {
        const Vector3 world = grid.GridToWorld(static_cast<std::uint32_t>(cx),
                                               static_cast<std::uint32_t>(cz));
        result.push_back(Vector2{world.x, world.z});
    }
    return result;
}

std::vector<Vector2> FindPath(const ag3d::pcg::CityRoadGrid& roadGrid, Vector3 startWorld,
                              Vector3 goalWorld, DeterministicRng& rng, GridConfig cfg) {
    Grid grid(cfg);
    grid.BuildFromRoadGrid(roadGrid);
    return FindPath(grid, startWorld, goalWorld, rng);
}

}  // namespace ag3d::world::nav

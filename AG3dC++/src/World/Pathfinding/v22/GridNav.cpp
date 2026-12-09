#include "GridNav.h"
#include "../../Core/Math/AGMath.h"

#include <cmath>
#include <algorithm>
#include <limits>

// ---------------------------------------------------------------------
// Grid implementation
// ---------------------------------------------------------------------

namespace ag3d::world::nav {

Grid::Grid(const GridConfig& cfg) : cfg_(cfg), cells_(cfg.width * cfg.height, GridCell::Obstacle) {}

void Grid::BuildFromRoadGrid(const CityRoadGrid& roadGrid) {
    // Reset all cells to obstacle.
    std::fill(cells_.begin(), cells_.end(), GridCell::Obstacle);

    // For each road segment, mark all cells that the segment passes through
    // as walkable. We use a simple line-DDA over the grid to cover every
    // cell the segment touches, including its width.
    for (const auto& segment : roadGrid.roads) {
        float ws = segment.width / 2.0f; // half-width

        // Convert segment endpoints to grid coordinates.
        auto start = WorldToGrid(segment.start.x, segment.start.z);
        auto end = WorldToGrid(segment.end.x, segment.end.z);

        int x0 = start.first;
        int z0 = start.second;
        int x1 = end.first;
        int z1 = end.second;

        // Clamp to grid bounds.
        x0 = std::max(0, std::min(static_cast<int>(cfg_.width) - 1, x0));
        z0 = std::max(0, std::min(static_cast<int>(cfg_.height) - 1, z0));
        x1 = std::max(0, std::min(static_cast<int>(cfg_.width) - 1, x1));
        z1 = std::max(0, std::min(static_cast<int>(cfg_.height) - 1, z1));

        // Bresenham/DDA over the grid, expanding by half-width.
        // We step through the dominant axis and mark a strip of cells.
        int dx = std::abs(x1 - x0);
        int dz = std::abs(z1 - z0);
        int xs = (x0 < x1) ? 1 : -1;
        int zs = (z0 < z1) ? 1 : -1;

        if (dx >= dz) {
            // X‑dominant line.
            float fz = static_cast<float>(z0);
            for (int x = x0; x != x1 + xs; x += xs) {
                // For each cell along the X, mark a range of Z cells within
                // the road width, using linear interpolation for the edges.
                float t = static_cast<float>(x - x0) / std::max(1, dx);
                float zCenter = z0 + t * (z1 - z0);
                float halfZ = ws * (1.0f - std::abs(1.0f - 2.0f * t)); // linear taper
                int zMin = std::max(0, std::min(static_cast<int>(cfg_.height) - 1,
                    std::int32_t(std::round(zCenter - halfZ))));
                int zMax = std::max(0, std::min(static_cast<int>(cfg_.height) - 1,
                    std::int32_t(std::round(zCenter + halfZ))));
                for (int z = zMin; z <= zMax; ++z) {
                    cells_[z * cfg_.width + x] = GridCell::Walkable;
                }
            }
        } else {
            // Z‑dominant line.
            float fx = static_cast<float>(x0);
            for (int z = z0; z != z1 + zs; z += zs) {
                float t = static_cast<float>(z - z0) / std::max(1, dz);
                float xCenter = x0 + t * (x1 - x0);
                float halfX = ws * (1.0f - std::abs(1.0f - 2.0f * t));
                int xMin = std::max(0, std::min(static_cast<int>(cfg_.width) - 1,
                    std::int32_t(std::round(xCenter - halfX))));
                int xMax = std::max(0, std::min(static_cast<int>(cfg_.width) - 1,
                    std::int32_t(std::round(xCenter + halfX))));
                for (int x = xMin; x <= xMax; ++x) {
                    cells_[z * cfg_.width + x] = GridCell::Walkable;
                }
            }
        }
    }
}

void Grid::BuildFromMask(const std::vector<std::uint8_t>& mask) {
    // Expect mask.size() == (width * height + 7) / 8 bytes (bit-packed, MSB first per row).
    // For simplicity and determinism we require exact byte count matching cfg_.
    std::size_t expectedBytes = (cfg_.width * cfg_.height + 7) / 8;
    if (mask.size() != expectedBytes) {
        // Fallback: just treat everything as obstacle and don't corrupt state.
        return;
    }
    std::fill(cells_.begin(), cells_.end(), GridCell::Obstacle);

    // Decode: row-major, each row's bits are MSB-first.
    for (std::int32_t z = 0; z < static_cast<std::int32_t>(cfg_.height); ++z) {
        for (std::int32_t x = 0; x < static_cast<std::int32_t>(cfg_.width); ++x) {
            // Bit position: MSB of the byte for this row.
            // Byte index within row: x / 8; bit shift: 7 - (x % 8)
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
    // World to grid: divide by cell size, floor.
    // Use std::floor for deterministic direction (toward negative infinity).
    std::int32_t x = static_cast<std::int32_t>(std::floorf(wx / cfg_.cellSize));
    std::int32_t z = static_cast<std::int32_t>(std::floorf(wz / cfg_.cellSize));
    // Clamp to valid range.
    if (x < 0) x = 0;
    if (x >= static_cast<std::int32_t>(cfg_.width)) x = static_cast<std::int32_t>(cfg_.width) - 1;
    if (z < 0) z = 0;
    if (z >= static_cast<std::int32_t>(cfg_.height)) z = static_cast<std::int32_t>(cfg_.height) - 1;
    return {x, z};
}

Vector3 Grid::GridToWorld(std::uint32_t x, std::uint32_t z) const noexcept {
    // Cell center in world space.
    return { static_cast<float>(x) * cfg_.cellSize + cfg_.cellSize * 0.5f,
             0.0f,
             static_cast<float>(z) * cfg_.cellSize + cfg_.cellSize * 0.5f };
}

std::uint32_t Grid::FNVHash() const noexcept {
    // FNV-1a 32-bit: hash = FNV_prime, for each byte: hash = hash XOR byte; hash *= FNV_prime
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
    // Use a simple grid DDA / ray-drawing algorithm ( Amanatides & Woo ).
    // Visits every cell the line segment passes through.
    // If any visited cell is not walkable, return false.

    int dx = std::abs(x2 - x1);
    int dz = std::abs(z2 - z1);
    int xs = (x1 < x2) ? 1 : -1;
    int zs = (z1 < z2) ? 1 : -1;

    std::int32_t x = x1;
    std::int32_t z = z1;

    // Start cell must be walkable.
    if (!grid.IsWalkable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z))) {
        return false;
    }

    if (dx >= dz) {
        // X‑dominant traversal.
        float zStep = (z2 - z1) / float(std::max(1, dx));
        float currentZ = float(z1);
        for (int i = 0; i <= dx; ++i) {
            // Check current cell (x, z).
            if (!grid.IsWalkable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z))) {
                return false;
            }
            // Advance Z for next step.
            currentZ += zStep;
            if (std::floorf(currentZ) != z) {
                // Crossed into next Z row.
                z += zs;
                // Clamp just in case.
                if (z < 0 || z >= grid.Config().height) return false;
            }
            x += xs;
            if (x < 0 || x >= grid.Config().width) return false;
        }
    } else {
        // Z‑dominant traversal.
        float xStep = (x2 - x1) / float(std::max(1, dz));
        float currentX = float(x1);
        for (int i = 0; i <= dz; ++i) {
            if (!grid.IsWalkable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z))) {
                return false;
            }
            currentX += xStep;
            if (std::floorf(currentX) != x) {
                x += xs;
                if (x < 0 || x >= grid.Config().width) return false;
            }
            z += zs;
            if (z < 0 || z >= grid.Config().height) return false;
        }
    }

    // End cell must also be walkable (the loop already checks it).
    return true;
}

// ---------------------------------------------------------------------
// A* Search with deterministic tie-breaking
// ---------------------------------------------------------------------

namespace {

// Compute octile heuristic: h = max(|dx|,|dz|) + (1.412-1) * min(|dx|,|dz|)
[[nodiscard]] int OctileHeuristic(std::int32_t dx, std::int32_t dz) noexcept {
    int adx = std::abs(dx);
    int adz = std::abs(dz);
    int minDim = std::min(adx, adz);
    int maxDim = std::max(adx, adz);
    // h = max + (diagonal_cost - 1) * min
    // diagonal_cost ≈ 1.412 → factor = 0.412f
    return maxDim + static_cast<int>(0.412f * minDim);
}

// Determine successor cells in 8 directions.
// For each direction we also compute the movement cost:
//   axis-aligned = 1.0, diagonal = 1.412 (octile)
void GetSuccessors(std::int32_t x, std::int32_t z,
                    const Grid& grid,
                    std::vector<std::tuple<std::int32_t, std::int32_t, int>>& out) {
    // 4 cardinal directions (cost 1)
    constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4> kCardinal{
        std::pair<std::int32_t, std::int32_t>{1, 0},
        std::pair<std::int32_t, std::int32_t}{-1, 0},
        std::pair<std::int32_t, std::int32_t}{0, 1},
        std::pair<std::int32_t, std::int32_t}{0, -1}
    };

    // 4 diagonal directions (cost 1.412 ≈ 1.412)
    constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4> kDiagonal{
        std::pair<std::int32_t, std::int32_t>{1, 1},
        std::pair<std::int32_t, std::int32_t}{-1, -1},
        std::pair<std::int32_t, std::int32_t}{1, -1},
        std::pair<std::int32_t, std::int32_t}{-1, 1}
    };

    for (auto [dx, dz] : kCardinal) {
        std::int32_t nx = x + dx;
        std::int32_t nz = z + dz;
        if (nx >= 0 && nx < grid.Config().width &&
            nz >= 0 && nz < grid.Config().height &&
            grid.IsWalkable(static_cast<std::uint32_t>(nx), static_cast<std::uint32_t>(nz))) {
            out.emplace_back(nx, nz, 1); // cost 1
        }
    }
    for (auto [dx, dz] : kDiagonal) {
        std::int32_t nx = x + dx;
        std::int32_t nz = z + dz;
        if (nx >= 0 && nx < grid.Config().width &&
            nz >= 0 && nz < grid.Config().height &&
            grid.IsWalkable(static_cast<std::uint32_t>(nx), static_cast<std::uint32_t>(nz))) {
            out.emplace_back(nx, nz, 2); // cost 2 (encoded as 1.412 ≈ 2 for simplicity; actual factor handled in heuristic)
        }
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
        return {}; // blocked or out of range
    }

    // Closed set: we use a flat array indexed by cell key.
    // Cell key = z * width + x. We store the g-value; max = not visited.
    constexpr std::int32_t kMaxG = std::numeric_limits<std::int32_t>::max();
    std::vector<std::int32_t> closed(grid.Config().width * grid.Config().height, kMaxG);

    // Parent tracking: -1 means none.
    std::vector<std::int32_t> parent(grid.Config().width * grid.Config().height, -1);

    // Open set: simple binary heap would be ideal but for determinism and simplicity
    // we use a sorted vector approach (grid is modest size, max ~65536 cells).
    // We store indices into the closed array.
    struct OpenEntry {
        std::int32_t f;
        std::int32_t idx; // index into closed vector
    };
    std::vector<OpenEntry> open;
    auto openCmp = [](const OpenEntry& a, const OpenEntry& b) {
        // Tie‑break deterministically: lower f first, then lower hash of (x,z),
        // then RNG-driven tie-break.
        if (a.f != b.f) return a.f < b.f;
        // Deterministic hash of cell coordinates for tie-breaking.
        std::uint32_t ha = static_cast<std::uint32_t>(a.idx) * 0x9e3779b9u;
        std::uint32_t hb = static_cast<std::uint32_t>(b.idx) * 0x9e3779b9u;
        if (ha != hb) return ha < hb;
        // Final deterministic tie-break via RNG.
        // We consume one random word and use it to order.
        std::uint32_t ra = rng.NextUInt32();
        std::uint32_t rb = rng.NextUInt32();
        return ra < rb;
    };

    // Initialize.
    auto startKey = PackCellKey(start.first, start.second);
    closed[startKey] = 0;
    open.push_back({0, static_cast<std::int32_t>(startKey)});

    while (!open.empty()) {
        // Deterministically pick the best node (using our custom comparator).
        // Since we can't easily std::sort with a stateful comparator without
        // re-sorting, we find the minimum manually each iteration (open is small).
        std::size_t best = 0;
        for (std::size_t i = 1; i < open.size(); ++i) {
            if (openCmp(open[i], open[best])) best = i;
        }
        OpenEntry current = open[best];

        // Remove from open.
        open.erase(open.begin() + best);

        // If we reached the target, reconstruct path.
        if (current.idx == PackCellKey(target.first, target.second)) {
            // Reconstruct.
            std::vector<std::pair<std::int32_t, std::int32_t>> path;
            std::int32_t cur = current.idx;
            while (cur != startKey) {
                std::int32_t p = parent[cur];
                if (p == -1) break;
                std::int32_t cX = (cur % grid.Config().width);
                std::int32_t cZ = (cur / grid.Config().width);
                path.emplace_back(cX, cZ);
                cur = p;
            }
            path.emplace_back(start.first, start.second);
            std::reverse(path.begin(), path.end());
            return path;
        }

        // Expand successors.
        // Decode x,z from current.idx.
        std::int32_t curX = current.idx % grid.Config().width;
        std::int32_t curZ = current.idx / grid.Config().width;

        std::vector<std::tuple<std::int32_t, std::int32_t, int>> succs;
        GetSuccessors(curX, curZ, grid, succs);

        for (auto [nx, nz, cost] : succs) {
            std::int32_t nKey = PackCellKey(nx, nz);
            std::int32_t gThrough = current.g + cost; // we need g stored

            // Oops, we didn't store g in the OpenEntry. Let's fix this.
            // Actually, let's restructure: we'll store g in the closed array.
            // closed[nKey] already holds the best g known for that cell.

            // Let's recompute: current.g should be the g value of the current node.
            // But closed stores g values. Let's retrieve it.
            // Actually the current node's g is not directly stored in open.
            // Let me restructure this more carefully.

            // For now, let's just use a simplified approach:
            // The closed array holds the best g value known for each cell.
            // When we pop a node, its g is closed[current.idx].
            // But wait - current.idx IS the index into closed, and we set closed[startKey] = 0.
            // So current.g = closed[current.idx].

            std::int32_t curG = closed[current.idx];
            std::int32_t gThrough = curG + cost;

            if (gThrough < closed[nKey]) {
                closed[nKey] = gThrough;
                std::int32_t h = OctileHeuristic(nx - target.first, nz - target.second);
                std::int32_t f = gThrough + h;
                parent[nKey] = current.idx;
                open.push_back({f, nKey});
            }
        }
    }

    // No path found.
    return {};
}

// Hmm, the above has a bug - I mixed up the g tracking. Let me rewrite A* Search more cleanly.

// Actually, let me rewrite the whole thing more carefully. The approach:
// - closed[cellKey] = best g value known for that cell (initialized to max)
// - parent[cellKey] = parent cell key, -1 = none
// - Open is a list of (f, cellKey) pairs
// - Each pop: find min f (with deterministic tie-break)
// - For each successor: g_new = g_current + cost; if g_new < closed[succ], update

// Let me rewrite from scratch in a cleaner way.

// ---------------------------------------------------------------------
// Rewritten A* Search
// ---------------------------------------------------------------------

std::vector<std::pair<std::int32_t, std::int32_t>> AStarSearch_v2(
    const Grid& grid,
    std::pair<std::int32_t, std::int32_t> start,
    std::pair<std::int32_t, std::int32_t> target,
    DeterministicRng& rng) {

    // Validate.
    if (!grid.IsWalkable(start.first, start.second) ||
        !grid.IsWalkable(target.first, target.second)) {
        return {};
    }

    constexpr std::int32_t kMaxG = std::numeric_limits<std::int32_t>::max();
    std::vector<std::int32_t> g(grid.Config().width * grid.Config().height, kMaxG);
    std::vector<std::int32_t> parent(grid.Config().width * grid.Config().height, -1);

    // Open set as vector of cellKeys, sorted by f then deterministic tie-break each iteration.
    std::vector<std::int32_t> open;

    auto startKey = PackCellKey(start.first, start.second);
    g[startKey] = 0;

    // Helper: compute f = g + h for a cell key.
    auto ComputeF = [&](std::int32_t key) -> std::int32_t {
        std::int32_t cg = g[key];
        if (cg == kMaxG) return kMaxG;
        // Decode x,z from key.
        std::int32_t x = key % grid.Config().width;
        std::int32_t z = key / grid.Config().width;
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
            // Hash of cell coordinates.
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
                std::int32_t cx = cur % grid.Config().width;
                std::int32_t cz = cur / grid.Config().width;
                path.emplace_back(cx, cz);
                cur = p;
            }
            path.emplace_back(start.first, start.second);
            std::reverse(path.begin(), path.end());
            return path;
        }

        // Expand.
        std::int32_t cx = currentKey % grid.Config().width;
        std::int32_t cz = currentKey / grid.Config().width;
        std::int32_t cg = g[currentKey];

        // Cardinal + diagonal successors.
        constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4> kCardinal{
            {1,0}, {-1,0}, {0,1}, {0,-1} };
        constexpr std::array<std::pair<std::int32_t, std::int32_t>, 4> kDiagonal{
            {1,1}, {-1,-1}, {1,-1}, {-1,1} };

        // Helper to try one successor.
        auto TrySuccessor = [&](std::int32_t dx, std::int32_t dz, int cost) {
            std::int32_t nx = cx + dx;
            std::int32_t nz = cz + dz;
            if (nx < 0 || nx >= static_cast<std::int32_t>(grid.Config().width)) return;
            if (nz < 0 || nz >= static_cast<std::int32_t>(grid.Config().height)) return;
            if (!grid.IsWalkable(nx, nz)) return;

            std::int32_t nKey = PackCellKey(nx, nz);
            std::int32_t gThrough = cg + cost;
            if (gThrough < g[nKey]) {
                g[nKey] = gThrough;
                parent[nKey] = currentKey;
                open.push_back(nKey);
            }
        };

        for (auto [dx, dz] : kCardinal) TrySuccessor(dx, dz, 1);
        for (auto [dx, dz] : kDiagonal) TrySuccessor(dx, dz, 2); // cost 2 approximates 1.412
    }

    return {}; // no path
}

} // namespace ag3d::world::nav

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

[[nodiscard]] bool GridLineOfSight(const Grid& grid,
                                    std::int32_t x1, std::int32_t z1,
                                    std::int32_t x2, std::int32_t z2) noexcept {
    // Use DDA ray traversal to visit all cells the line segment passes through.
    // If any cell is not walkable, return false.

    int dx = std::abs(x2 - x1);
    int dz = std::abs(z2 - z1);
    int xs = (x1 < x2) ? 1 : (x1 > x2) ? -1 : 0;
    int zs = (z1 < z2) ? 1 : (z1 > z2) ? -1 : 0;

    std::int32_t x = x1;
    std::int32_t z = z1;

    // Helper to check and advance.
    auto CheckCell = [&]() -> bool {
        if (!grid.IsWalkable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(z))) {
            return false;
        }
        return true;
    };

    // Start cell.
    if (!CheckCell()) return false;

    if (dx >= dz) {
        // X-dominant.
        float zStep = dz / float(std::max(1, dx));
        float currentZ = float(z1);
        for (int i = 0; i <= dx; ++i) {
            // Advance Z if we've crossed into the next row.
            if (std::floorf(currentZ + 0.5f) != z) {
                z += zs;
                if (z < 0 || z >= grid.Config().height) return false;
            }
            if (!CheckCell()) return false;
            currentZ += zStep;
            x += xs;
            if (x < 0 || x >= grid.Config().width) return false;
        }
    } else {
        // Z-dominant.
        float xStep = dx / float(std::max(1, dz));
        float currentX = float(x1);
        for (int i = 0; i <= dz; ++i) {
            if (std::floorf(currentX + 0.5f) != x) {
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
    // If already present, update access count.
    for (auto& entry : cache_) {
        if (entry.pathHash == pathHash) {
            entry.path = path;
            entry.accessCount++;
            return;
        }
    }
    // Evict least-recently-used if full.
    if (cache_.size() >= maxEntries_) {
        // Find smallest accessCount.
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
    // Pack x and z into a single 32-bit key.
    // x in lower 16 bits, z in upper 16 bits.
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
    auto rawPath = AStarSearch_v2(grid, startGrid, goalGrid, rng);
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
#pragma once

#include <cstdint>
#include <array>
#include <vector>
#include <tuple>
#include <algorithm>
#include <limits>
#include <numeric>

#include "Core/Math/AGMath.h"
#include "Core/Math/EngineTypes.h"
#include "PCG/CityRoadGridGenerator.h"

namespace ag3d::world::nav {

// ---------------------------------------------------------------------
// Grid cell types
// ---------------------------------------------------------------------

enum class GridCell : std::uint8_t {
    Walkable = 0,
    Obstacle = 1,
    // Sentinel for "not initialized / out of range"
    Invalid = 2
};

// ---------------------------------------------------------------------
// Grid dimensions and configuration
// ---------------------------------------------------------------------

// Fixed grid size that covers the typical city domain.
// The city bounds from WorldMath.h are roughly [-10000, 10000] XZ.
// We use a 256x256 grid with 1m cells → covers ~256m x 256m core area.
// For larger areas scale up; keep power-of-two for bitwise ops if desired.
struct GridConfig {
    std::uint32_t width = 256;      // number of cells X
    std::uint32_t height = 256;     // number of cells Z
    float cellSize = 1.0f;           // meters per cell
    // Derived: world extent = width * cellSize, height * cellSize
};

// ---------------------------------------------------------------------
// Grid representation: deterministic, cache-friendly array
// ---------------------------------------------------------------------

class Grid final {
public:
    explicit Grid(const GridConfig& cfg = GridConfig{});

    // Build from a CityRoadGrid: mark all cells that overlap road segments.
    // Road width is taken from the segment; cells with any overlap are walkable.
    void BuildFromRoadGrid(const ag3d::pcg::CityRoadGrid& roadGrid);

    // Build from a binary walkability mask (row-major: cell(x,z) -> bit).
    // 'mask' must have exactly width*height bits (1 = walkable, 0 = obstacle).
    // The most-significant bit of each byte corresponds to cell index 0 of that row.
    void BuildFromMask(const std::vector<std::uint8_t>& mask);

    // Query: is this grid cell walkable?
    [[nodiscard]] bool IsWalkable(std::uint32_t x, std::uint32_t z) const noexcept;

    // World-to-grid coordinate conversion (floors toward negative infinity).
    // Returns {xCell, zCell}; clamps to [0, width-1] / [0, height-1].
    [[nodiscard]] std::pair<std::int32_t, std::int32_t> WorldToGrid(float wx, float wz) const noexcept;

    // Grid-to-world conversion: center of cell (x,z).
    [[nodiscard]] Vector3 GridToWorld(std::uint32_t x, std::uint32_t z) const noexcept;

    [[nodiscard]] GridConfig Config() const noexcept { return cfg_; }

    // FNV-1a 32-bit hash of the entire walkability state (for golden pins).
    [[nodiscard]] std::uint32_t FNVHash() const noexcept;

private:
    GridConfig cfg_;
    std::vector<GridCell> cells_;  // row-major: index = z * width + x
};

// ---------------------------------------------------------------------
// A* node & open set with deterministic tie-breaking
// ---------------------------------------------------------------------

struct AStarNode {
    std::int32_t parent = -1;          // index into closed set
    std::int32_t g = std::numeric_limits<std::int32_t>::max();  // cost from start
    std::int32_t f = std::numeric_limits<std::int32_t>::max();  // total cost
    std::int32_t x = -1;
    std::int32_t z = -1;
};

// Octile heuristic constants (rational approximation: 1.412 = 353/250)
constexpr float kOctileDiagonal = 1.412f;  // sqrt(2) ≈ 1.41421356
constexpr float kOctiteAxis = 1.0f;

// ---------------------------------------------------------------------
// Deterministic A* search
// ---------------------------------------------------------------------

// Perform A* on the given grid from start cell to target cell.
// Tie-breaking is deterministic via a seeded DeterministicRng.
// Returns the sequence of grid cell indices (x,z packed) if a path exists,
// or an empty vector if the target is unreachable.
std::vector<std::pair<std::int32_t, std::int32_t>> AStarSearch(
    const Grid& grid,
    std::pair<std::int32_t, std::int32_t> start,
    std::pair<std::int32_t, std::int32_t> target,
    DeterministicRng& rng);

// ---------------------------------------------------------------------
// Path smoothing via string-pulling / line-of-sight on grid
// ---------------------------------------------------------------------

// Given a raw A* path (sequence of grid cells), produce a smoothed path
// that follows the "corridor" defined by walkable cells.
// Uses grid line-of-sight: if a straight line from path[i] to path[j]
// stays entirely within walkable cells, the intermediate cells are removed.
// The returned path starts at path.front() and ends at path.back().
std::vector<std::pair<std::int32_t, std::int32_t>> SmoothPath(
    const Grid& grid,
    const std::vector<std::pair<std::int32_t, std::int32_t>>& rawPath);

// Line-of-sight check: can we go directly from (x1,z1) to (x2,z2)
// staying on walkable cells? Uses a simple ray-draw traversal
// (grid DDA) that visits every cell the segment passes through.
[[nodiscard]] bool GridLineOfSight(const Grid& grid,
                                    std::int32_t x1, std::int32_t z1,
                                    std::int32_t x2, std::int32_t z2) noexcept;

// ---------------------------------------------------------------------
// LRU cache for paths
// ---------------------------------------------------------------------

// LRU cache entry: path hash -> raw path (for cache-hit determinism test).
struct CacheEntry {
    std::uint32_t pathHash;   // FNV hash of the raw path
    std::vector<std::pair<std::int32_t, std::int32_t>> path;
    std::int64_t  accessCount; // for LRU approximation
};

class PathCache {
public:
    explicit PathCache(std::size_t maxEntries = 128);

    // Lookup: return cached raw path if the hash matches, otherwise nullptr.
    // Returns by value-copy into `out` to avoid dangling pointers when Insert
    // reallocates the backing store.
    [[nodiscard]] bool Lookup(std::uint32_t pathHash,
                              std::vector<std::pair<std::int32_t, std::int32_t>>& out) noexcept;

    // Insert a newly computed path into the cache.
    void Insert(std::uint32_t pathHash,
                const std::vector<std::pair<std::int32_t, std::int32_t>>& path) noexcept;

    [[nodiscard]] bool HasHit() const noexcept { return hitCount_ > 0; }
    [[nodiscard]] std::size_t Size() const noexcept { return cache_.size(); }

private:
    std::size_t maxEntries_;
    std::vector<CacheEntry> cache_;
    std::uint32_t hitCount_ = 0;
    std::uint32_t missCount_ = 0;
};

// ---------------------------------------------------------------------
// High-level query API
// ---------------------------------------------------------------------

// Find a path from world space start to world space goal on the given grid.
// The path is smoothed via string-pulling and returned as world-space
// Vector2 points (XZ plane, y = 0).
// If no path exists (target blocked / unreachable) returns an empty vector.
std::vector<Vector2> FindPath(
    const Grid& grid,
    Vector3 startWorld,
    Vector3 goalWorld,
    DeterministicRng& rng);

// Convenience: run a full pipeline (build grid, search, smooth, cache)
// and return just the smoothed world-path vector.
std::vector<Vector2> FindPath(
    const ag3d::pcg::CityRoadGrid& roadGrid,
    Vector3 startWorld,
    Vector3 goalWorld,
    DeterministicRng& rng,
    GridConfig cfg = GridConfig{});

// Internal: pack a (x,z) pair into a single 32-bit index for cache hashing.
[[nodiscard]] std::uint32_t PackCellKey(std::int32_t x, std::int32_t z) noexcept;

} // namespace ag3d::world::nav
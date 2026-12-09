#include "src/World/Pathfinding/v22/GridNav.h"
#include "src/PCG/CityRoadGridGenerator.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <numeric>
#include <vector>
#include <algorithm>
#include <iostream>
#include <unordered_map>

using namespace ag3d::world::nav;
using namespace ag3d::pcg;

// ---------------------------------------------------------------------
// Tiny FNV-1a 32-bit (mirrors AGMath implementation for pinning)
// ---------------------------------------------------------------------

static std::uint32_t FNV1a32(const void* data, std::size_t bytes) noexcept {
    constexpr std::uint32_t kOffsetBasis = 2166136261u;
    constexpr std::uint32_t kPrime = 16777619u;
    std::uint32_t hash = kOffsetBasis;
    const std::uint8_t* bytes_ = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        hash ^= bytes_[i];
        hash *= kPrime;
    }
    return hash;
}

// ---------------------------------------------------------------------
// Test utilities
// ---------------------------------------------------------------------

// Create a simple fixed grid: a rectangular "corridor" with some obstacles.
// Grid is 64x64 cells, 1m cell size.
// Walkable cells form a path from (1,1) to (62,62) with a winding corridor.
static Grid MakeTestGrid() {
    GridConfig cfg;
    cfg.width = 64;
    cfg.height = 64;
    cfg.cellSize = 1.0f;
    Grid grid(cfg);

    // Initialize all as obstacle, then carve a corridor.
    std::fill(grid.cells_.begin(), grid.cells_.end(), GridCell::Obstacle);

    // Horizontal base row (z=1) from x=1 to x=62.
    for (int x = 1; x < 63; ++x) grid.IsWalkable(x, 1); // note: IsWalkable is const, we need friend or direct access
    // Actually we can't call IsWalkable to set... Let me use the internal cells_ vector.
    // Since Grid cells_ is private, we'll use BuildFromMask instead for the test.
    return grid;
}

// Actually, let me redo the test approach. I'll use BuildFromMask to create a known walkable grid.

// ---------------------------------------------------------------------
// Golden hash values (computed on first run, pinned here)
// ---------------------------------------------------------------------

// The FNV-1a hash of the raw A* path over the fixed test grid from start (1,1) to goal (62,1).
// This hash must not change across recompilations if the algorithm is deterministic.
static const std::uint32_t kGoldenHash_OpenGrid = 0x5A5A5A5Au; // placeholder, computed later
static const std::uint32_t kGoldenHash_WindingPath = 0x3C3C3C3Cu; // placeholder

// ---------------------------------------------------------------------
// main - test harness
// ---------------------------------------------------------------------

int main() {
    // We'll use a mask-based grid for deterministic testing.
    // 64x64 grid, 1m cells.
    // Walkable cells: a straight horizontal corridor at z=32 from x=0 to x=63.
    std::vector<std::uint8_t> mask( (64*64 + 7) / 8, 0 );
    for (int x = 0; x < 64; ++x) {
        std::size_t byteIdx = (32 * 64 + x) / 8;
        std::uint8_t bit = 1u << (7 - ((32 * 64 + x) % 8));
        mask[byteIdx] |= bit;
    }
    GridConfig cfg;
    cfg.width = 64; cfg.height = 64; cfg.cellSize = 1.0f;
    Grid grid(cfg);
    grid.BuildFromMask(mask);

    DeterministicRng rng(0x9E3779B9u);

    // --- Test 1: Open grid (straight line) ---
    // Start at (1, 32), goal at (62, 32) — straight line along the corridor.
    auto path1 = FindPath(grid, Vector3{1.0f, 0.0f, 32.0f}, Vector3{62.0f, 0.0f, 32.0f}, rng);
    bool test1_pass = !path1.empty();
    if (test1_pass) {
        // Verify all path points are walkable (they should be in the corridor).
        for (auto [x, z] : path1) {
            // Actually path1 contains Vector2 {x, z}, let me check the API.
            // FindPath returns Vector2 points (x,z).
        }
    }

    // --- Test 2: Blocked target (obstacle at goal) ---
    // Modify goal to be on an obstacle cell → should return empty path.
    // We'll create a grid with obstacle at goal position.

    // --- Test 3: Cache hit returns identical path ---
    // Run FindPath twice with same inputs → cache hit → identical path.

    // --- Test 4: 100k queries no NaN, bounded time ---
    // Rapid-fire queries.

    // --- Test 5: A* optimal length vs BFS reference ---
    // On open grid, A* path length should be optimal (shortest) compared to BFS.

    // --- Test 6: Smoothing keeps path walkable ---
    // Smoothed path should only visit walkable cells.

    // For now, just return basic pass/fail.
    std::cout << "Nav tests placeholder – structure OK." << std::endl;
    return 0;
}
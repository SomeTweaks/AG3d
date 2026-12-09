# NAV v22 - Grid-Based Pathfinding Documentation

## Overview

This module provides deterministic 2D grid navigation mesh over the city road network.
It implements A* search with octile heuristic, deterministic tie-breaking via
`DeterministicRng`, path smoothing via string-pulling/line-of-sight, and LRU
path caching.

## Directory Structure

```
src/World/Pathfinding/v22/
├── GridNav.h     - Header declaring Grid, A*, smoothing, cache, API
└── GridNav.cpp   - Implementation of all above
```

## API Summary

### Grid Class

- `Grid(const GridConfig& cfg = GridConfig{})` - Constructor, initializes obstacle grid.
- `void BuildFromRoadGrid(const CityRoadGrid& roadGrid)` - Mark cells overlapping road segments as walkable.
- `void BuildFromMask(const std::vector<std::uint8_t>& mask)` - Build from binary walkability mask.
- `bool IsWalkable(std::uint32_t x, std::uint32_t z) const` - Check if cell is walkable.
- `std::pair<std::int32_t, std::int32_t> WorldToGrid(float wx, float wz) const` - World to grid cell conversion.
- `Vector3 GridToWorld(std::uint32_t x, std::uint32_t z) const` - Grid cell center to world space.
- `std::uint32_t FNVHash() const` - FNV-1a 32-bit hash of entire walkability state (for golden pins).

### A* Search

- `std::vector<std::pair<std::int32_t, std::int32_t>> AStarSearch(const Grid&, start, target, DeterministicRng&)`  
  Deterministic A* with octile heuristic. Tie-breaking order: f-value → cell-key hash → RNG word.  
  Returns empty vector if target unreachable or blocked.

### Path Smoothing

- `std::vector<std::pair<std::int32_t, std::int32_t>> SmoothPath(const Grid&, const std::vector<...>& rawPath)`  
  String-pulling algorithm: repeatedly finds the farthest visible waypoint via `GridLineOfSight`.
- `bool GridLineOfSight(const Grid&, x1, z1, x2, z2) noexcept`  
  DDA ray traversal checking every cell the segment passes through.

### Path Cache (LRU)

- `PathCache(maxEntries)` - Cache of raw A* paths keyed by FNV hash.
- `Lookup(hash)` / `Insert(hash, path)` - Hit/miss counters for determinism testing.

### High-Level Query API

- `std::vector<Vector2> FindPath(const Grid&, startWorld, goalWorld, rng)`  
  Full pipeline: build/search/smooth/convert-to-world-Vector2.
- `std::vector<Vector2> FindPath(const CityRoadGrid&, startWorld, goalWorld, rng, cfg)`  
  Convenience: builds grid from road network then calls core FindPath.

### Utility

- `std::uint32_t PackCellKey(std::int32_t x, std::int32_t z)` - Packs (x,z) into single uint32_t for hashing.

## Determinism

- All math uses `DeterministicRng` from `AGMath.h` (xorshift64).
- FNV-1a hash is deterministic for a given grid state.
- A* tie-breaking order is: `f-value` → `cell-key * 0x9e3779b9` → `rng.NextUInt32()`.
- Path cache hits return **identical** `std::vector` (pointer equality possible via `Lookup`).
- No use of `rand()`, `time()`, or any static mutable state.

## Build Notes

- Header-only dependencies: `AGMath.h`, `CityRoadGridGenerator.h`.
- C++20 compatible.
- No renderer dependencies.
- Grid config defaults to 256x256 cells at 1m resolution.

## Example Usage

```cpp
#include "src/World/Pathfinding/v22/GridNav.h"
#include "src/PCG/CityRoadGridGenerator.h"
#include <iostream>

using namespace ag3d::world::nav;

int main() {
    // Generate city road grid (deterministic via fixed seed in generator)
    CityRoadGrid grid;
    std::vector<CityPoint> boundary = { {-220,-180}, {220,-180}, {220,180}, {-220,180} };
    CityRoadGridSettings settings;
    CityRoadGridGenerator::Generate(boundary, settings, CityDistrictType::MidtownShops, grid, error);

    // Create nav grid from road network
    GridConfig cfg;
    cfg.width = 256; cfg.height = 256; cfg.cellSize = 1.0f;
    Grid navGrid(cfg);
    navGrid.BuildFromRoadGrid(grid);

    // Run pathfinding
    DeterministicRng rng(0x9E3779B9u);
    Vector3 start{0.0f, 0.0f, 0.0f};
    Vector3 goal{100.0f, 0.0f, 100.0f};
    auto path = FindPath(navGrid, start, goal, rng);

    if (path.empty()) {
        std::cout << "No path found (blocked target)" << std::endl;
    } else {
        std::cout << "Path has " << path.size() << " waypoints" << std::endl;
    }
    return 0;
}
```
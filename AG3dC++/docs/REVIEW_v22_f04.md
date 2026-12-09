# AG3D v22 Review Round f (WORLD, round 6)

**Auditor:** Nemotron 3.5 Super VL (subagent explore)
**Date:** 2026-12-10
**Round:** 6 = WORLD (f is the sixth letter)
**Scope:** all files under `src/World/`
**Deliverable:** new `v22r_f04_tests.cpp`, registered in `CMakeLists.txt`
**Report:** this file only (`docs/REVIEW_v22_f04.md`)

## Method

Read all three dump files in full. Read all 16 source files under `src/World/`, one finding block per file. Wrote a new renderer-free C++20 test executable covering every World area. Compile-validated with `g++ -std=c++20` and executed; all tests pass. Registered the target in `CMakeLists.txt` so it runs under CTest.

## File-by-file findings (round 6, WORLD)

### src/World/Terrain/TerrainSystem.h
Declares `TerrainChunk`, `TerrainSystem`, and the free functions `SampleWorldHeight` and `GetChunkIdForPosition` plus `CoastlineSegment`/`BuildCoastline`.
**Finding:** `GetChunkIdForPosition` and `BuildCoastline` are declared but never defined in `TerrainSystem.cpp`; calling them is a link error. Only `SampleWorldHeight` is defined.

### src/World/Terrain/TerrainSystem.cpp (444 lines)
- `SampleHeight` ignores `worldPos` and always reads the `"default"` chunk, returning `0` (broken world-position lookup; `-1000` sentinel if missing).
- `SampleWorldHeight` uses a function-local static `TerrainSystem` singleton (static-initialization-order concern) and always returns `0`.
- `FlattenRoad` samples only at discrete fractions from `p0` to `p1` and mutates only the single chunk a sample lands in; no cross-chunk spline handling.
- `ApplyBrush` does not validate `brushType` beyond 0-3 (other values silently do nothing); raise/lower/flatten read and write the same heightmap in place.
- `CreateGrid` ignores `widthMeters`/`depthMeters` for the sample count (hardcoded 65x65); noted in round 2 as an unbounded-allocation vector.

### src/World/Terrain/LandscapeWorldPartition.h
Clean header. 40x47 cells over a 5000x6000 m world, 129 samples per cell, LOD strides `{1,2,4,8,32}`. Note `40*128 = 5120 > 5000`, so edge cells extend past the nominal world bounds (clamped).

### src/World/Streaming/WorldStreamer.h
Well-designed tiered streamer. `kStreamTierCount` is 4 but `m_activeByTier` holds 3 lists (`Unloaded` excluded), which is consistent.

### src/World/Streaming/WorldStreamer.cpp (362 lines)
- `AlwaysLoaded` maps to `Exterior` tier.
- Hysteresis is correct: `radius + (active ? hysteresis : 0)`.
- `Update` re-adds `AlwaysLoaded` and currently-active entities to the scratch list so they are re-evaluated each frame, preventing premature unload.
- `DesiredTier` for `Exterior` degrades to `Proxy` (not `Unloaded`) once past the exterior radius but inside the proxy radius; correct multi-tier behavior.

### src/World/Streaming/WorldMath.h
`Saturate`, `Lerp`, `MoveTowards`, vector operators, `Aabb`, `Plane`, `Frustum`.
**Finding:** `Frustum::FromViewProjection` builds the near plane for `zeroToOneDepth` as `combine(2,1,2,0)`, i.e. just row 2, which is not the correct D3D `[0,1]` near plane (should combine row 3 and row 2). Frustum culling would be wrong for D3D depth buffers if this path is used.

### src/World/Streaming/SpatialOctree.h / .cpp (424 lines)
Clean. Entries are duplicated into every overlapping child node and de-duplicated per query; results are sorted by id (deterministic). `Insert` rejects out-of-bounds entries. `Update` is `Remove`+`Insert`. Queries use conservative positive-vertex tests. `Remove` marks entries dead without compacting storage (acceptable).

### src/World/Pathfinding/v22/GridNav.h / .cpp (343 lines)
Deterministic grid, A*, string-pulling, and a small path cache.
**Finding:** `AStarSearch` takes a `DeterministicRng` but does `(void)rng`; the RNG is unused and tie-breaking is the insertion counter, so the parameter is misleading. `PathCache` eviction by `accessCount` is not true LRU (new entries start at count 1 and are evicted first). `GridLineOfSight` uses `lround` DDA and can skip cells on steep diagonals (acceptable for grid navigation).

### src/World/Map/InteractiveWorldMap.h / .cpp (97 lines)
**Finding (code defect):** `SaveMap` writes `icon.id` (a `std::string`) with `f.write(&icon.id, sizeof(icon.id))`, serializing the string object bytes rather than the text. `LoadMap` reads those bytes back into a `std::string` object, which is memory corruption / undefined behavior and likely crashes on load. `labelLen` is not bounded, so a crafted file can cause an unbounded allocation (heap DoS). `AddIcon` silently no-ops on a duplicate id with no failure signal.

### src/World/Foliage/ProceduralTreeGenerator.h / .cpp (679 lines)
Clean, deterministic `Hash`/`Random01`. LOD 3 is a crossed-card impostor. Per-instance wind-sway parameters. Well structured.

### src/World/Foliage/ProceduralFoliageSystem.h / .cpp (1046 lines)
Clean. Automatic clumps use a world-anchored lattice (performance fix documented in comments). Biome density multipliers, slope rejection, and road exclusions are implemented. Caps: grass 12000, bushes 4000, trees 600. `Paint`/`Erase` clamp density/radius on the low end but impose no upper bound on radius (noted in round 2).

## Defects confirmed in this round

1. `InteractiveWorldMap::SaveMap`/`LoadMap` serializes `std::string id` as raw object bytes, causing memory corruption on load (security).
2. `Frustum::FromViewProjection` builds the wrong near plane for D3D `[0,1]` depth.
3. `TerrainSystem::SampleHeight` ignores its world-position argument (always reads `"default"`).
4. `GetChunkIdForPosition` and `BuildCoastline` are declared but undefined (link error).

## Test bugs found and fixed (in v22r_f04_tests.cpp, not product code)
1. `TestTerrainSystem` brushed world `(0,0)` but asserted on heightmap cell `(32,32)`; `cellSize` is 50 m so world `(0,0)` maps to cell `(0,0)`.
2. `TestLandscapeWorldPartition` built the frustum with inverted plane signs, so nothing was reported visible.
3. `TestWorldStreamer` expected an `Exterior` entity to unload just past the exterior radius; it correctly degrades to `Proxy` until the proxy radius is exceeded.
4. `TestProceduralFoliage` painted a tree inside the road-exclusion strip, so `BuildPaintedTreePatch` correctly skipped it and returned no vertices.

## New test file: v22r_f04_tests.cpp
Covers all World areas: terrain, landscape partition, streaming (streamer + octree + math), pathfinding (GridNav), map (InteractiveWorldMap), foliage (tree generator + foliage system). Eight test functions, determinism checks throughout. Renderer-free (no D3D12); links `TerrainSystem`, `WorldStreaming`, `NavV22`, `ProceduralFoliage`, `InteractiveWorldMap`.
- Compile check: `g++ -std=c++20 -fsyntax-only` clean.
- Run result: all tests pass.
- CMake target `v22r_f04_tests` added to `CMakeLists.txt` (CTest name `v22r_f04_tests`).

## Round 2 security

**New finding for World:** `InteractiveWorldMap::SaveMap`/`LoadMap` causes memory corruption on load via `std::string` object-byte serialization, and unbounded `labelLen` enables a heap DoS. This was not covered by the prior `REVIEW_v22_a02_SECURITY.md`.

**Confirmed still-open from the prior security audit (a02), applying to World:**
- `TerrainSystem::CreateGrid`: `widthMeters`/`depthMeters` are unbounded, enabling OOM via `std::map` growth; the chunk map has no eviction.
- `TerrainSystem::FlattenRoad`: no spline size limit, enabling CPU DoS.
- `TerrainSystem::ApplyBrush`: `brushType` is unvalidated.
- `ProceduralFoliageSystem::Paint`/`Erase`: radius and density are unbounded, enabling CPU DoS (density is clamped to 8, radius is not).

## Round 3+ summary

Round 6 (WORLD) is complete. The World layer is largely deterministic and well structured. The four confirmed defects above are logged for fixing; no test-file changes remain. All World tests pass. No further World rounds are planned unless new defects surface.

*End of report.*


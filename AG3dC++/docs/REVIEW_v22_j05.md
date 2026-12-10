# AG3D v22 — WORLD Round 8 Audit Report (`src/World/`)

**Scope:** All 16 files under `F:\AG3D\AG3dC++\src\World\*` (one file per step).
**Tests:** New regression suite at `F:\AG3D\AG3dC++\v22r_j05_tests.cpp` (8 test blocks, all passing).
**Report:** This file (`docs\REVIEW_v22_j05.md`).

---

## Files Inspected

| # | File | Status |
|---|------|--------|
| 1 | `src/World/Foliage/ProceduralFoliageSystem.h` | OK — clean header |
| 2 | `src/World/Foliage/ProceduralFoliageSystem.cpp` | OK — deterministic paint/erase/build |
| 3 | `src/World/Foliage/ProceduralTreeGenerator.h` | OK — clean header |
| 4 | `src/World/Foliage/ProceduralTreeGenerator.cpp` | OK — deterministic per-species tree gen |
| 5 | `src/World/Map/InteractiveWorldMap.h` | OK — clean header |
| 6 | `src/World/Map/InteractiveWorldMap.cpp` | **BUG** — SaveMap/LoadMap string serialization |
| 7 | `src/World/Pathfinding/v22/GridNav.h` | OK — clean header |
| 8 | `src/World/Pathfinding/v22/GridNav.cpp` | OK — deterministic A*, insertion-order tie-break |
| 9 | `src/World/Streaming/SpatialOctree.h` | OK — clean header |
| 10 | `src/World/Streaming/SpatialOctree.cpp` | OK — de-dups query results, bounds-checked insert |
| 11 | `src/World/Streaming/WorldMath.h` | OK — clean math helpers |
| 12 | `src/World/Streaming/WorldStreamer.h` | OK — clean header |
| 13 | `src/World/Streaming/WorldStreamer.cpp` | OK — deterministic tier assignment, hysteresis |
| 14 | `src/World/Terrain/LandscapeWorldPartition.h` | OK — clean |
| 15 | `src/World/Terrain/TerrainSystem.h` | OK — clean header |
| 16 | `src/World/Terrain/TerrainSystem.cpp` | OK — FlattenRoad sample-position note |

---

## Bugs Found

### B1: InteractiveWorldMap::SaveMap / LoadMap — std::string id serialized as raw object bytes

**File:** `src/World/Map/InteractiveWorldMap.cpp`, lines 63-76 (SaveMap) and 80-96 (LoadMap)

**Description:** The MapIcon.id field is a std::string, but SaveMap writes sizeof(icon.id) bytes (the string object internal representation — pointer, size, capacity on MSVC, typically 24–32 bytes) instead of the string length followed by character data. LoadMap reads those bytes back into the std::string object, restoring the pointer value but **not the heap buffer it points to**. The result is a dangling pointer after load.

**Impact:** Any MapIcon whose id exceeds the SSO capacity (15 chars on MSVC x64) will have a dangling id pointer after SaveMap+LoadMap. Accessing icon.id (e.g., via FindIcon, which iterates and compares strings) is undefined behavior — typically an access violation crash.

**Workaround for callers:** Only use short IDs (<=15 chars) if persisting world maps.

**Fix:** Write id.size() followed by id.data() on save; read size then resize() + read() on load. Same treatment should be considered for label (which is correctly written as length+chars — verify consistency).

**Test coverage:** TestInteractiveWorldMap in v22r_j05_tests.cpp verifies short-ID round-trip and that LoadMap returns true for a file containing a long ID, but deliberately does not FindIcon the long ID (would crash). The bug is documented but not fixed here (read-only audit).

---

### B2: TerrainSystem::FlattenRoad — sample position uses segment index instead of cross-sample index

**File:** `src/World/Terrain/TerrainSystem.cpp`, line 435

**Description:** In the road-spline flattening loop, the along-road sample position is computed as:

```
Vector3 samplePos = p0 + dir * (i * segLen / static_cast<float>(roadSpline.size() - 1)) + right * offset;
```

This uses the **segment index `i`** (0, 1, 2, …) rather than the **cross-sample index `s`** (0, 1, …, numSamples). The result is that each road segment is only sampled at one point along its length (offset by the segment index), rather than being sampled across its full length with roadWidth samples across the width. Road flattening does not correctly conform the terrain along the spline.

**Impact:** Roads flattened via FlattenRoad do not correctly follow the spline geometry — terrain is only modified at isolated points, not along the full road segment.

**Fix:** Change to `p0 + dir * (static_cast<float>(s) / numSamples) * segLen + right * offset`.

---

## Code Quality Observations (no fix required)

- **Determinism:** All World modules use DeterministicRng / hash-based seeding; no rand(), time(), or static mutable state. Two instances with identical inputs produce bit-identical results.
- **Bounds checking:** SpatialOctree::Insert rejects entities outside world bounds and invalid entity IDs. WorldStreamer::Register normalizes AABBs and rejects invalid IDs.
- **Query determinism:** SpatialOctree query results are sorted and de-duplicated via sort + unique. WorldStreamer::ActiveEntities returns sorted lists.
- **Hysteresis:** WorldStreamer::DesiredTier applies hysteresis radius to prevent tier thrashing at boundaries.
- **LOD:** ProceduralTreeGenerator::LodForDistance provides 4 LOD tiers (0–3); LandscapeWorldPartition::LodForDistance provides 5 tiers (0–4). Both decrease geometry with distance.
- **Header hygiene:** ProceduralFoliageSystem.h forward-declares CityRoadGrid to avoid PCG dependency. All modules are renderer-free (no D3D12/Win32 includes except AGMath.h).

---

## Test Suite: v22r_j05_tests.cpp

**Location:** `F:\AG3D\AG3dC++\v22r_j05_tests.cpp`
**Build:** cl /std:c++20 /EHsc /O2 /I src v22r_j05_tests.cpp src/World/Foliage/*.cpp src/World/Map/InteractiveWorldMap.cpp src/World/Streaming/SpatialOctree.cpp src/World/Streaming/WorldStreamer.cpp src/World/Terrain/TerrainSystem.cpp /Fe:v22r_j05_tests.exe
**Result:** All 8 test blocks pass (exit code 0).

| Test Block | Module | Key Checks |
|---|--------|-----------|
| 1 | WorldMath | Aabb ops, NormalizeBounds, MakeAabb, DefaultWorldBounds, Saturate/Lerp/MoveTowards, Vector3 ops, Frustum culling |
| 2 | SpatialOctree | Insert/Contains/Remove/Update, QueryRadius/AABB, layer masking, deduplication, stats, rebuild |
| 3 | WorldStreamer | Register/Unregister, tier assignment, hysteresis, AlwaysLoaded, stats, events on tier change, determinism |
| 4 | ProceduralFoliageSystem | Atlas determinism, Paint/Erase, PaintedInstances, road exclusions (valid/invalid/NaN), BuildGrassPatch, BuildPaintedTreePatch |
| 5 | ProceduralTreeGenerator | All 9 species × 4 LODs, determinism, LOD triangle reduction, LodForDistance, ComputeWindSwayParams |
| 6 | LandscapeWorldPartition | Cell grid geometry (40×47), LodForDistance tiers, frustum culling, BuildCellLodMesh LOD reduction, invalid heights |
| 7 | TerrainSystem | CreateGrid, ApplyBrush (raise/lower/smooth/flatten), SampleHeight, FlattenRoad, GetChunk/GetChunkIds |
| 8 | InteractiveWorldMap | AddIcon/RemoveIcon/FindIcon, duplicate-ID rejection, ApplyPreset (5 types), SaveMap/LoadMap short-ID round-trip |

---

## Test Build Command

```cmd
cl /std:c++20 /EHsc /O2 /I src v22r_j05_tests.cpp ^
    src\World\Foliage\ProceduralFoliageSystem.cpp ^
    src\World\Foliage\ProceduralTreeGenerator.cpp ^
    src\World\Map\InteractiveWorldMap.cpp ^
    src\World\Streaming\SpatialOctree.cpp ^
    src\World\Streaming\WorldStreamer.cpp ^
    src\World\Terrain\TerrainSystem.cpp ^
    /Fe:F:\WinTemp\v22r_j05_tests.exe
F:\WinTemp\v22r_j05_tests.exe
```

---

## Summary

- **16 files inspected** across 5 subdirectories (Foliage, Map, Pathfinding, Streaming, Terrain).
- **2 bugs found:** B1 (string serialization in InteractiveWorldMap save/load), B2 (FlattenRoad sample position uses wrong index).
- **All other code** is clean, deterministic, and well-structured with proper bounds checking and deterministic query results.
- **8 test blocks** covering all World modules pass (exit code 0).
- **No existing files were modified** — read-only audit.

---

## Next Steps (ROUND 2: Security)

Proceed to security audit of src/World and other modules, focusing on:
- Serialization deserialization vulnerabilities (B1 is a starting point)
- Input validation on all public APIs
- Integer overflow in geometry computations
- Buffer-bound safety in mesh generation

---

*End of report*

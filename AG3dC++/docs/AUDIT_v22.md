# AG3D v22 Audit Report — World Round (`src/World`)

**Auditor:** Nemotron (subagent explore)
**Date:** 2026-12-10
**Path:** `AG3dC++/docs/AUDIT_v22.md` (UTF-8)
**Scope:** `src/World/` audited file-by-file:
- Streaming: `Streaming/SpatialOctree.h/.cpp`, `Streaming/WorldStreamer.h/.cpp`, `Streaming/WorldMath.h`
- Terrain: `Terrain/TerrainSystem.h/.cpp`, `Terrain/LandscapeWorldPartition.h`
- Foliage: `Foliage/ProceduralTreeGenerator.h/.cpp`, `Foliage/ProceduralFoliageSystem.h/.cpp`
- Pathfinding/v22: `Pathfinding/v22/GridNav.h/.cpp`
- Map: `Map/InteractiveWorldMap.h/.cpp`

14 files, ~3,300 lines read. No source was modified — this report only documents findings and a remediation plan.

**Write-scope note:** per governing instructions only `AG3dC++/docs/AUDIT_v22.md` was written. No source fixes and no new test files were created (recommended test cases are listed in section 7 so they can be added by an authorized session).

**Reference:** the prior Renderer/security revision of this file (C1–C3 critical, H1–H5, M1–M4) is preserved in git history; this round covers the World streaming/terrain/foliage/navigation/map surface.

---

## Contracts (ENGINE_DOCS.md:179-181)

| Contract | World status |
|---|---|
| Y-up | OK — `DefaultWorldBounds()` uses Y [-2000, 4000], street/terrain level at Y=0; no Z-up code in `src/World`. |
| Left-handed | OK — frustum extraction in `WorldMath.h:278-309` is LH/D3D `[0,1]` depth; `GridNav` uses +Z forward. |
| CW winding | OK in foliage/terrain index emission (`ProceduralFoliageSystem.cpp`, `LandscapeWorldPartition.cpp`). |
| C++20 / D3D12 / SM 5.0 | N/A for pure simulation headers (renderer-free by design). |

---
## Findings

Severity key: **CRITICAL** = crash/corruption/UB, **HIGH** = data loss or wrong behaviour, **MEDIUM** = suboptimal or fragile, **LOW** = maintenance risk.

### HIGH

#### H1 — `src/World/Map/InteractiveWorldMap.cpp:73,92` — `std::string id` serialized as raw object bytes

`SaveMap()` writes `icon.id` (a `std::string`) with `f.write(reinterpret_cast<const char*>(&icon.id), sizeof(icon.id))` — that serializes the string object's internal pointer/size/capacity, not its characters. `LoadMap()` reads raw bytes back into the `std::string` object at line 92, overwriting its state → undefined behavior, a dangling internal pointer, and an unusable `id` after round-trip.

There is an inconsistency: `label` is correctly length-prefixed (lines 69-71 write, 88-90 read) but `id` is not.

**Fix:** serialize `id` length-prefixed like `label`:
```cpp
uint32_t idLen = static_cast<uint32_t>(icon.id.size());
f.write(reinterpret_cast<const char*>(&idLen), sizeof(idLen));
f.write(icon.id.data(), idLen);
```
and on load `id.resize(idLen); f.read(&id[0], idLen);`.

#### H2 — `src/World/Terrain/TerrainSystem.cpp:378-380` — road flattening samples the wrong longitudinal position

`FlattenRoad()` line 380:
```cpp
Vector3 samplePos = p0 + dir * (i * segLen / static_cast<float>(roadSpline.size() - 1)) + right * offset;
```
`i` is the segment index, so every width sample of segment `i` collapses onto a single cross-section at a fraction of that segment's length. Most of each spline segment is never flattened, and the strip is misplaced for every segment except the last. The road does not conform to the full spline.

**Fix:** sample along the segment with `t = s / numSamples`:
```cpp
float t = static_cast<float>(s) / static_cast<float>(numSamples);
Vector3 samplePos = p0 + dir * segLen * t + right * offset;
```
(Optionally add an inner loop over along-segment steps so the whole segment is flattened, not one strip.)

---
### MEDIUM

#### M1 — `src/World/Pathfinding/v22/GridNav.cpp:189-190` — A* octile heuristic slightly inadmissible

```cpp
return static_cast<std::int32_t>((std::max(dx, dz) * 1000) +
                                 (std::min(dx, dz)) * 414);
```
Axis cost = 1000, diagonal cost = 1412, so the admissible octile term is `(1412 - 1000) * min = 412 * min`. Using `414` overestimates by `2 * min`, so A* is not guaranteed to return minimal paths. The comment at line 187 shows the team already diagnosed an earlier `1412` error; this is the residual off-by-two.

**Fix:** use `min * 412` (i.e. `max*1000 + min*(1412-1000)`), consistent with `stepCost` 1412/1000.

#### M2 — `src/World/Pathfinding/v22/GridNav.cpp:304-310` — PathCache eviction is not true LRU

`accessCount` only ever increases, so eviction (`std::min_element` on `accessCount`) can discard a frequently-used older entry in favour of a freshly inserted entry (count 1), and stale entries never age out. The cache is bounded by `maxEntries_` but the eviction policy is not LRU.

**Fix:** track recency (insertion stamp or move-to-front) and evict the least-recently-used entry.

---

### LOW

#### L1 — `src/World/Streaming/WorldStreamer.cpp:181-182` — tier promotion/demotion coupled to enum numeric order

```cpp
} else if (static_cast<std::uint8_t>(current)
    < static_cast<std::uint8_t>(previous)) {
    ++m_stats.promotedThisUpdate;
```
This treats the lower `StreamTier` value as "promoted". It happens to match `Unloaded=0, Interior=1, Exterior=2, Proxy=3`, but breaks silently if `StreamTier` is reordered.

**Fix:** compare `StreamTier` explicitly (or add a `detailLevel()` rank function).

#### L2 — `src/World/Streaming/WorldStreamer.h:19` — `kStreamTierCount = 4` miscounts active tiers

`kStreamTierCount = 4` counts all `StreamTier` values (including `Unloaded`), but `m_activeByTier` is `std::array<std::vector<EntityId>, 3>` (Interior/Exterior/Proxy only). Off-by-one risk if `kStreamTierCount` is used to size the active array.

**Fix:** rename to `kStreamTierValueCount` and add `kActiveTierCount = 3`, or size `m_activeByTier` from the constant.

#### L3 — `src/World/Terrain/TerrainSystem.cpp:211-215` — `CreateGrid` ignores `widthMeters`/`depthMeters` for sample count

`CreateGrid()` always allocates a fixed 65×65 heightmap regardless of the requested meters, so sample density varies with chunk size (50 m/sample only because `cellSize=50`).

**Fix:** derive `widthSamples = std::max<size_t>(2, std::llround(widthMeters / cellSize)) + 1` and likewise for depth.

---

### Negative findings (audited, no issue)

- `SpatialOctree` insert/remove/update/query, bounds containment, per-query de-duplication, and `NormalizeBounds` — correct.
- `WorldStreamer` tier assignment with hysteresis, active-list rebuild, and the `m_scratch` union (radius query + AlwaysLoaded + existing active lists) — every active entity is re-evaluated each update; distant entities are correctly demoted.
- `LandscapeWorldPartition` frustum culling, `LodForDistance`, and skirt generation — correct.
- `ProceduralTreeGenerator` / `ProceduralFoliageSystem` index math, atlas rasterization, biome species mix, and per-tree LOD — correct and deterministic.

Existing test coverage: `ProceduralFoliage_tests.cpp` and `v22k_nav_tests.cpp` cover foliage/navigation partially. There is no dedicated test for `WorldStreamer` tier transitions, `SpatialOctree`, `TerrainSystem::FlattenRoad`, or `InteractiveWorldMap` save/load round-trip.

---

## Remediation plan (ordered)

1. Fix `InteractiveWorldMap` save/load serialization of `id` (H1) — data loss / UB.
2. Fix `TerrainSystem::FlattenRoad` longitudinal sampling (H2).
3. Fix `GridNav` A* octile heuristic constant `414 -> 412` (M1).
4. Make `PathCache` eviction true LRU (M2).
5. Decouple `WorldStreamer` promotion/demotion from `StreamTier` numeric order (L1); rename/split `kStreamTierCount` (L2).
6. Derive heightmap sample count from meters/cellSize in `TerrainSystem::CreateGrid` (L3).
7. Add unit tests: save/load round-trip for `InteractiveWorldMap`, `FlattenRoad` conforms the full spline, A* returns minimal path on a known grid, octile heuristic admissibility, `SpatialOctree` insert/remove/query de-dup, `WorldStreamer` tier transitions and hysteresis. Place in `v22r_g04_tests.cpp` when test-file creation is permitted.

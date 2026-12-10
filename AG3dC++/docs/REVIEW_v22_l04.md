# AG3D v22r — World (src\World) Audit — Round 9 (l04)

Scope: read-only audit of `F:\AG3D\AG3dC++\src\World` (16 files).
Method: dump1/dump2/dump3 reviewed substantively (all AG3D engine source,
tests, docs, shader contracts); remaining unread bytes are third-party
Dear ImGui (`imgui.h`/`imgui.cpp`) boilerplate, not AG3D code.
Deliverable: this file only (`docs\REVIEW_v22_l04.md`). No source modified.

## Files reviewed (one step per file)

| # | File | Lines | Findings |
|---|------|-------|----------|
| 1 | src/World/Terrain/TerrainSystem.h | ~53 | Clean header. Thin wrapper over `WorldPartition` + D3D12 device. `TerrainLOD` forward-declared (incomplete type); dtor defined out-of-line in .cpp. Raw `ID3D12Resource*` members, no Release logic in empty dtor body (latent if texture setters are implemented). No bugs. |
| 2 | src/World/Terrain/TerrainSystem.cpp | ~95 | Mostly stubs/TODOs. `Initialize()` builds a 7x7 cell grid (49 cells, 500 m spacing) via `CreateGrid(cx*500, cz*500)` and pushes 49 `unique_ptr<TerrainLOD>`. `Update(dt)` empty; `SetHeightmap/Texture/DetailTexture/SplatLayer` store paths only; `RenderEditorUI` ImGui stubs. Deterministic, no runtime bug; incomplete feature. |
| 3 | src/World/Terrain/LandscapeWorldPartition.h | 83 | Clean. `ag3d::world::terrain`. Grid 40x47, world 5000x6000 m, nominal cell 128 m, `SamplesPerCell` 129. Static `LodForDistance`, `BuildCellLodMesh(cell, lod, heights, skirtDepth=32)`. `Update(camera, frustum[6], streamRadius)`. Cells carry `loaded`/`visible`. No bugs. |
| 4 | src/World/Streaming/WorldMath.h | 313 | Clean math primitives: Saturate/Lerp/MoveTowards, Vector3 operators, Aabb (Contains/Overlaps/DistanceSquaredTo/Expand/Union/MakeAabb/DefaultWorldBounds), Plane, Frustum with `FromViewProjection` (correct for D3D [0,1] depth: near=row2, far=row3-row2). `Frustum::Intersects` uses conservative positive-vertex test (never culls a visible box). Includes `../../Core/Math/EngineTypes.h`. No bugs. |
| 5 | src/World/Streaming/WorldStreamer.h | 149 | Clean. `StreamTier` Unloaded/Interior/Exterior/Proxy (`kStreamTierCount=4`); `StreamClass` Interior/Exterior/ProxyOnly/AlwaysLoaded. `StreamTuning` radii + hysteresis + worldBounds. `WorldStreamer` backed by `SpatialOctree`; `m_activeByTier` is `array<vector<EntityId>,3>` (excludes Unloaded). No bugs. |
| 6 | src/World/Streaming/WorldStreamer.cpp | 362 | Clean. `DesiredTier` applies hysteresis correctly (active tier gets +hysteresis radius); `AlwaysLoaded` -> Exterior. `Update` queries octree within `maxRadius`, merges AlwaysLoaded + currently-active, dedupes, re-tiers every candidate; promotion/demotion counted via enum ordinal. `RebuildIndex` rebuilds octree from all entities sorted by id. Deterministic. No bugs. |
| 7 | src/World/Streaming/SpatialOctree.h | 158 | Clean octree. C++20 `std::span`. Node = bounds + items + 8 child indices (-1). Rebuild-based; Insert/Remove/Update. `maxDepth=7`, `maxEntriesPerNode=8`, `minNodeExtent=2.0f`. Entries duplicated into every overlapping child; query results deduped + sorted by id. No bugs. |
| 8 | src/World/Streaming/SpatialOctree.cpp | 424 | Clean. `Insert` normalizes bounds, rejects out-of-world-bounds / invalid id, removes-and-re-inserts existing id (dead-slot accumulation benign). `Update` = Remove+Insert. Queries cull at node then entry level; `Finalize` sort+unique. `CollectStats`. No bugs. |
| 9 | src/World/Map/InteractiveWorldMap.h | 105 | Clean. `InteriorPresetType` (Shop/Warehouse/Garage/Office/Safehouse), `MapIconType`. `InteriorZone.dimensions` documented as `width, height_unused, depth` (stub field, minor noise). `InteractiveWorldMap`: AddIcon/RemoveIcon/GetIcons/FindIcon/ApplyPreset/SaveMap/LoadMap. |
|10 | src/World/Map/InteractiveWorldMap.cpp | 97 | **BUG**: `SaveMap` (:73) and `LoadMap` (:92) serialize `icon.id` (`std::string`) as a raw object (`&icon.id`, `sizeof(icon.id)`), i.e. the string's internal pointer/size/capacity, NOT its characters. `label` is correctly length-prefixed. Round-tripping `id` reconstructs a `std::string` from a stale pointer -> UB/corruption/crash. No format magic/version; no `labelLen` sanity cap (huge value -> `resize` -> OOM); no `f.read`/`f.write` status checks. **Fix required.** |
|11 | src/World/Pathfinding/v22/GridNav.h | 191 | Clean. `GridCell` Walkable/Obstacle/Invalid. `GridConfig` 256x256 @1 m. `Grid` + `AStarSearch` + `SmoothPath` + `GridLineOfSight` + `PathCache` (LRU, max 128) + `FindPath` overloads. Minor: constant `kOctiteAxis` (typo for kOctileAxis), unused. |
|12 | src/World/Pathfinding/v22/GridNav.cpp | 345 | Clean A*. **Contract mismatch**: `AStarSearch` takes `DeterministicRng& rng` but `(void)rng;` (:159) — the RNG is unused; tie-breaking is an insertion counter, not the RNG. Output is still deterministic, but `rng` is dead weight / header-vs-impl mismatch. Heuristic `h = 1000*max + 412*min` (octile, admissible). Diagonal cost 1412, no corner-cutting. `PackCellKey = (z<<16)\|x` (fits 256 grid). No memory-safety bugs. |
|13 | src/World/Foliage/ProceduralTreeGenerator.h | 36 | Clean. `Generate(species, seed, lod)`, `LodForDistance` (<35 LOD0 / <90 LOD1 / <180 LOD2 / else LOD3 impostor), `ComputeWindSwayParams`. Comment documents the per-tree LOD improvement. No bugs. |
|14 | src/World/Foliage/ProceduralTreeGenerator.cpp | 679 | Clean procedural tree generator. Deterministic `Hash`/`Random01` (xorshift-style mix). `AddCylinder`/`AddCurvedTrunk`/`AddLeafCard`/`AddLeafCluster`. 9 species x LOD 0-3. `ComputeWindSwayParams` per species + per-instance variation. All math from seeded hash + `std::sin/cos/sqrt` -> deterministic. No bugs. |
|15 | src/World/Foliage/ProceduralFoliageSystem.h | 160 | Clean. Forward-declares `ag3d::pcg::CityRoadGrid` (avoids PCG dependency — good layering). `FoliageVertex` (pos/normal/uv/color). `FoliagePaintType` Grass/Bush/Tree; `TreeSpecies` 9 incl. LiveOak; `BiomeParameters` 8 biomes. `ProceduralFoliageSystem`: Paint/Erase, `SetRoadExclusions`/`SetRoadExclusionsFromCityGrid`, `IsRoadExcluded`, `HasPaintedInBounds`, `BuildGrassPatch`/`BuildPaintedTreePatch`, 512x512 atlases. Tile spatial hash (128 m). `m_revision` counter. No bugs. |
|16 | src/World/Foliage/ProceduralFoliageSystem.cpp | 1046 | Clean. Procedural atlases (`GenerateLeafTwigAtlas`/`GenerateGrassBladeMaskAtlas`). `Paint` places disk instances, per-type caps (Grass 12000 / Bush 4000 / Tree 600). `Erase` radius removal (bumps `m_revision` only if `m_painted` size changed). `SetRoadExclusions` validates finiteness/bounds, builds tile index (rejects tile span > 1000). `IsRoadExcluded` point-to-segment test. `BuildGrassPatch`: world-anchored lattice clump placement + painted grass/bush. `BuildPaintedTreePatch`: per-tree LOD via `LodForDistance` when `perTreeLod`, yaw/scale/tilt per instance. All seeded -> deterministic. No bugs. |

## Defects found (concrete, with paths:lines)

**D-1 (fix required)** `src/World/Map/InteractiveWorldMap.cpp:73` (write) and `:92` (read):
`icon.id` (`std::string`) is serialized as a raw object instead of length-prefixed characters.
Round-trip corrupts `id` (use-after-free / dangling pointer / crash). `label` is correct.
Fix: serialize `id` as length + chars (mirror `label`); add file magic + version; bounds-check
`labelLen`; validate every `f.read`/`f.write` status. Add a round-trip save/load test.

Latent / noise items (not defects):
- `src/World/Terrain/TerrainSystem.cpp`: feature is stub/TODO (setters store paths only, `Update` empty);
  `~TerrainSystem` body is empty — raw `ID3D12Resource*` members have no release path if setters
  are ever implemented. Consider `ComPtr` or explicit `Release` in setters/destructor.
- `src/World/Pathfinding/v22/GridNav.h:94` `kOctiteAxis` typo (should be `kOctileAxis`), unused.
- `src/World/Pathfinding/v22/GridNav.cpp:159` `(void)rng` — RNG parameter unused (contract vs impl mismatch).
- `src/World/Map/InteractiveWorldMap.h:66` `height_unused` documented stub field.

## Fix plan

1. Rewrite `InteractiveWorldMap::SaveMap`/`LoadMap` to serialize `id` length-prefixed (mirror `label`),
   add a file magic + version, bounds-check `labelLen`, and validate every stream op. Add a round-trip
   unit test (`InteractiveWorldMap_tests.cpp`) covering save -> load -> id/label/position/rotation
   equality and rejection of truncated files.
2. (Latent) If `TerrainSystem` texture setters are implemented, `Release` previous COM resources in
   each setter and in `~TerrainSystem`, or switch members to `Microsoft::WRL::ComPtr`/`CComPtr`.
3. (Noise) Remove/annotate unused `kOctiteAxis`; either consume `rng` in `AStarSearch` tie-breaking
   or drop the parameter.

## Round 2 — Security (summary)

The security audit (dump2, `docs/AUDIT_v22.md` addendum) covered `game\network`,
`game\security`, `game\script`, and asset loaders (`src/Assets`, `src\Core`). Ranked findings:
F-01 CRITICAL script VM unchecked `pc`/native-index (RCE via forged `.sco`); F-02 HIGH player-card
LZ4 decompress with no source bound (remote heap OOB); F-03 HIGH format-string-as-data (UGC names,
gamer tags, script strings used as `formatf` format); F-04 HIGH GLB/glTF uncaught JSON parse +
unvalidated bufferView/accessor + unbounded `reserve`; F-05 HIGH OBJ/AGMAT index wrap + `resize`
from untrusted int; F-06 MEDIUM-HIGH path traversal + fixed 64-byte cloud path; F-07 MEDIUM
plaintext HTTP (incl. CD-key registration); F-08 MEDIUM unbounded JSON validator recursion;
F-09 MEDIUM bit-buffer `numBytes<<3` overflow; F-10 MEDIUM bare `AssertVerify` silent-continue;
plus F-11..F-18 (predictable RNG, non-cryptographic integrity, unsigned scripts/assets).
P0 remediation order: F-01, F-02, F-03, F-04, F-07.
None of these are in `src\World`: the World module is renderer-free deterministic logic with no
network/script/asset-loader surface.

## Round 3+ — Status

Steps 1-3 (dumps) substantively complete: all AG3D engine source, tests, docs, and shader
contracts across dump1-3 reviewed; only third-party Dear ImGui `imgui.h`/`imgui.cpp` boilerplate
remains unread (not AG3D code). Round 9 (src\World) complete: 16/16 files reviewed, one concrete
defect (D-1, InteractiveWorldMap serialization) plus latent/noise items. No further rounds needed
unless additional scope is specified.

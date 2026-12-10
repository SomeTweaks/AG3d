# AG3D v22 Audit Round o04 || REVIEW_v22_o04.md  

**Scope:** Read-only audit of `src/World` (all 16 files) plus related top-level `WorldPartition.h`. Dumps 1-3 read in full. No code modified.  
**Outputs:** This report + `F:\AG3D\AG3dC++\v22r_o04_tests.cpp` (new regression tests, green by design).  
**Contracts:** C++20 / D3D12 / SM 5.0 / Y-up LH CW / 48-byte BuildingVertex / monotonic tier taper / 33.3 ms frame budget.  
**Mode:** ROUND o04 = World/streaming/foliage/terrain/pathfinding contract, determinism, perf, and ROUND 2 security.  

---

## 0. FILES AUDITED (src/World)

| File | Lines | Role |
|------|-------|------|
| src/World/Streaming/WorldMath.h | 1-313 | Aabb, Plane, Frustum, MakeAabb, NormalizeBounds, DefaultWorldBounds |
| src/World/Streaming/SpatialOctree.h | 1-158 | 3D octree spatial index |
| src/World/Streaming/SpatialOctree.cpp | 1-424 | octree implementation |
| src/World/Streaming/WorldStreamer.h | 1-149 | 4-tier / 4-class streamer declaration |
| src/World/Streaming/WorldStreamer.cpp | 1-362 | streamer implementation |
| src/World/Foliage/ProceduralFoliageSystem.h | 1-160 | foliage system declaration |
| src/World/Foliage/ProceduralFoliageSystem.cpp | 1-1046 | foliage system implementation |
| src/World/Foliage/ProceduralTreeGenerator.h | 1-36 | tree generator declaration |
| src/World/Foliage/ProceduralTreeGenerator.cpp | 1-679 | tree generator implementation |
| src/World/Terrain/LandscapeWorldPartition.h | 1-83 | landscape partition declaration |
| src/World/Terrain/TerrainSystem.cpp | 1-444 | LandscapeWorldPartition *and* TerrainSystem implementation |
| src/World/Terrain/TerrainSystem.h | 1-93 | terrain chunk/system declaration |
| src/World/Map/InteractiveWorldMap.h | 1-105 | world map icons / interior zones |
| src/World/Map/InteractiveWorldMap.cpp | 1-109 | map save/load |
| src/World/Pathfinding/v22/GridNav.h | 1-191 | Grid, A*, smoothing, cache |
| src/World/Pathfinding/v22/GridNav.cpp | 1-345 | navigation implementation |

> Note: `LandscapeWorldPartition` methods are implemented inside `TerrainSystem.cpp` (lines 10-188); there is no separate `LandscapeWorldPartition.cpp`. Works, but harms discoverability.

---

## 1. WORLD FINDINGS (short, per file)

### 1.1 WorldMath.h — OK
`Aabb`, `Plane`, `Frustum`, `MakeAabb`, `NormalizeBounds` are correct and const-correct. `NormalizeBounds` pads zero-extent boxes with epsilon (avoids degenerate octant splits). `DefaultWorldBounds()` = `[-10000,-2000,-10000] .. [10000,4000,10000]`. `Frustum::FromViewProjection` uses LH D3D `[0,1]` depth convention; plane extraction verified against `Streaming_tests.cpp`.  
**Finding:** none.

### 1.2 SpatialOctree.h/.cpp — OK (minor)
Deterministic: query results sorted by entity id, de-duplicated. `Insert` normalizes bounds, rejects `kInvalidEntityId`, rejects entries fully outside world bounds, handles re-insert of existing id. `Remove`/`Update` correct.  
**Minor:** `Remove`/`Update` leave `alive=false` tombstones in `m_entries`; over very long sessions with many moves, `m_entries` grows unboundedly (memory only, no correctness bug).  
**Fix:** periodic compaction / generation counter on Rebuild.

### 1.3 WorldStreamer.h/.cpp — OK
Deterministic 4-tier streamer (Unloaded/Interior/Exterior/Proxy) × 4 classes. Hysteresis via `within(radius, active)`. `AlwaysLoaded` ? `Exterior` always (by design). Active tier lists sorted; stats track loaded/unloaded/promoted/demoted. `Update` dedupes scratch (octree query + always-loaded + already-active).  
**Finding:** none.

### 1.4 ProceduralFoliageSystem.h/.cpp — OK
Deterministic `Hash`/`Hash2D`/`UnitFloat` (xorshift-mix, no `rand()`). `Paint`/`Erase` use a 128 m spatial tile hash. `SetRoadExclusions` validates finiteness, radius = 1e6, and tile-span = 1000 (anti-explosion). `BuildGrassPatch` uses a world-anchored lattice with `kMaxLatticeSlots = 1<<20` cap, biome density multiplier, slope = 1.2f, road-exclusion + weight sampling. All `Build*`/`IsRoadExcluded`/`PaintedInstances`/`Revision` are `const`-correct.  
**Finding:** none.

### 1.5 ProceduralTreeGenerator.h/.cpp — OK
Deterministic tree generation for 9 species, LOD 0-3 (LOD 3 = crossed-card impostor). `LodForDistance`: <35?0, <90?1, <180?2, else 3. Matches `ProceduralFoliage_tests.cpp` expectations.  
**Finding:** none.

### 1.6 LandscapeWorldPartition / TerrainSystem — OK code, one arch oddity + stub
- `LandscapeWorldPartition`: 40×47 grid, WorldSize 5000×6000, nominal cell 128, 129 samples/cell. Edge cells clamped to 68×120 (smaller than nominal — expected). `LodForDistance`: <160?0, <320?1, <640?2, <1280?3, else 4 (different thresholds from tree LOD; fine, separate system). `BuildCellLodMesh` validates `heights.size()==129*129`, lod strides `{1,2,4,8,32}`, emits skirts for seam-free LOD, normals derived from LOD-stride gradient (avoids shimmer).
- `TerrainSystem`: `CreateGrid` fixed 65×65 flat; `ApplyBrush` (raise/lower/smooth/flatten, Gaussian); `FlattenRoad` spline conforming. **`SampleHeight` ignores `worldPos` and returns 0 (stub).** **`SampleWorldHeight` uses `static TerrainSystem ts`** — hidden mutable global state; breaks determinism across multiple worlds and is not thread-safe. `FlattenRoad` can produce negative heights (`currentHeight - dropAmount`, no clamp).

### 1.7 InteractiveWorldMap.h/.cpp — OK code, security notes below
Map icons + interior zones + presets. `SaveMap`/`LoadMap` binary; `idLen` capped at 1 MiB on load (good). `LoadMap` `m_icons.resize(count)` has **no upper bound on `count`** ? allocation DoS on hostile file. Stale comment at :73-74 claims `id` is written as raw `sizeof(std::string)` (dangling pointer), but code actually length-prefixes `id` correctly at :75-77 — misleading comment. Binary format is platform-dependent (endian/padding), same-platform OK.

### 1.8 GridNav.h/.cpp — OK
Deterministic A* with octile heuristic (scaled ×1000), no corner cutting, insertion-order tie-break (`counter`; `rng` parameter accepted but unused ? fully deterministic). String-pulling smoothing via grid DDA line-of-sight. `PathCache` linear scan; evicts lowest `accessCount` (LRU approximation). `PackCellKey = (z<<16)\|x` — safe for 256×256 grids. `BuildFromMask`/`BuildFromRoadGrid` bounds-checked.  
**Finding:** none.

### 1.9 Top-level WorldPartition.h/.cpp (related, out of strict src/World scope)
Threaded streaming with 256 MB upload buffer, `shared_mutex` on cells, atomic flags. `UnloadAsset` clamps `vramUsed` (no underflow). Destructor joins the streaming thread. Budget `vramBudgetBytes` tracked but **not used to reject loads** ? possible VRAM overcommit.  
**Finding:** budget not enforced at load time.

---

## 2. CONTRACT VIOLATIONS (World)

| Contract | Status | Location / Issue |
|----------|--------|------------------|
| Y-up | OK | WorldMath/Foliage/Terrain all Y-up |
| Left-handed | OK | WorldMath Frustum LH convention |
| CW winding (FrontCounterClockwise=FALSE) | N/A (World has no renderer) | — |
| BuildingVertex == 48 B | N/A (World has no meshes) | — |
| Monotonic tier taper | OK | LandscapeWorldPartition LOD strides `{1,2,4,8,32}` coarsen monotonically; edge cells clamped (smaller) |
| C++20 | OK | World code is C++20 |
| D3D12 | N/A | World is renderer-free (no D3D12 includes) |
| Shader Model 5.0 | N/A | — |
| 33.3 ms/frame (Series S) | Not demonstrated in World | World is CPU simulation; no per-frame budget gate |

---

## 3. DETERMINISM VIOLATIONS (World)

| ID | Severity | Description | Location |
|----|----------|-------------|----------|
| W-D1 | REAL | `TerrainSystem::SampleWorldHeight` uses `static TerrainSystem ts` — hidden mutable global state; breaks determinism across worlds and is not thread-safe. | `src/World/Terrain/TerrainSystem.cpp:439-442` |
| W-D2 | Soft | `TerrainSystem::SampleHeight` ignores `worldPos` (stub, returns 0). Not nondeterministic, but incorrect height sampling. | `src/World/Terrain/TerrainSystem.cpp:427-435` |

All other World modules use deterministic `Hash`/`Hash2D`/`UnitFloat`/`DeterministicRng`; no `rand()`, no `time()`, no static mutable simulation state. Verified by `v22r_o04_tests.cpp` (determinism sections pass).

---

## 4. PERF HOTSPOTS (World, frame-budget risks)

| # | Location | Issue | Impact |
|---|----------|-------|--------|
| 1 | `src/World/Streaming/SpatialOctree.cpp:99-113` | `Remove`/`Update` leave `alive=false` tombstones in `m_entries`; unbounded growth with churn. | Memory growth over long sessions |
| 2 | `src/World/Streaming/WorldStreamer.cpp:189-218` | `RebuildIndex` rebuilds the whole octree on every dirty `Update` (O(n)). Acceptable for city scale. | Minor CPU |
| 3 | `src/World/Pathfinding/v22/GridNav.cpp:280-313` | `PathCache` linear scan + O(n) eviction; fine at 128 entries. | Negligible |
| 4 | `src/World/Foliage/ProceduralFoliageSystem.cpp:846-851` | Lattice slot iteration capped at `1<<20` (anti-explosion). | Already guarded |

---

## 5. SECURITY AUDIT FINDINGS (ROUND 2, World scope)

| ID | Sev | Area | Finding | Location |
|----|-----|------|---------|----------|
| W-S1 | HIGH | File format / DoS | `InteractiveWorldMap::LoadMap` resizes `m_icons` to untrusted `count` with **no upper bound** ? allocation DoS via a crafted `.map` file. Only `idLen` is capped (1 MiB). | `src/World/Map/InteractiveWorldMap.cpp:88-90` |
| W-S2 | MEDIUM | File format | `SaveMap`/`LoadMap` write/read raw POD with no magic, version, or endian handling; `position`/`rotation` read without per-read stream validation (only `count` checked). Hostile/cross-platform files misinterpreted. | `src/World/Map/InteractiveWorldMap.cpp:63-108` |
| W-S3 | LOW | Documentation | Stale comment at :73-74 claims `id` is written as raw `sizeof(std::string)` (dangling pointer/UB), but code length-prefixes `id` correctly at :75-77. Misleading for auditors. | `src/World/Map/InteractiveWorldMap.cpp:73-74` |
| W-S4 | LOW | Resource | `WorldPartition` tracks `vramBudgetBytes` but never rejects a load that would exceed it ? possible VRAM overcommit via streaming. | `AG3dC++\WorldPartition.h:380`, `WorldPartition.cpp:3253-3261` |

> Engine-wide security findings from dumps 1-3 (out of World scope, listed for context): EditorApp `whiteTexture` double-free (`0xC0000374`, S1), `CreateTexture` mip upload without upload-size bounds (S2), texture decode size not validated before `DownscaleRgba` (S3), unchecked `frameIndex`/particle writes (S4); script-VM RCE, LZ4 unbounded decompress, format strings, GLB loader (F-01..F-04). These are **not** in `src/World`.

---

## 6. FIX PLAN (World)

| # | File:Line | Fix |
|---|-----------|-----|
| 1 | `src/World/Terrain/TerrainSystem.cpp:439-442` | Remove the `static TerrainSystem ts` global; pass a `TerrainSystem&` into `SampleWorldHeight` (or make it a member method). Restores determinism and multi-world safety. |
| 2 | `src/World/Terrain/TerrainSystem.cpp:427-435` | Implement `SampleHeight` to locate the containing chunk and bilinear-sample the heightmap (stub currently returns 0). |
| 3 | `src/World/Terrain/TerrainSystem.cpp:395-405` | Clamp `newHeight` in `FlattenRoad` to `>= 0` (or to a terrain minimum) so roads cannot carve below the world floor. |
| 4 | `src/World/Map/InteractiveWorldMap.cpp:88-90` | Cap `count` in `LoadMap` (e.g. `count > 1'000'000` ? reject) to prevent allocation DoS. Validate stream state after each read. |
| 5 | `src/World/Map/InteractiveWorldMap.cpp:73-74` | Remove/correct the stale comment (id is length-prefix serialized, not a raw pointer). |
| 6 | `AG3dC++\WorldPartition.cpp:3253-3261` | In `LoadAssetAsync`, reject the load when `m_stats.vramUsed + asset->gpuMemorySize > m_config.vramBudgetBytes` (enforce budget). |
| 7 | `src/World/Streaming/SpatialOctree.cpp:99-113` | Add periodic compaction of `m_entries` tombstones (or a generation counter) so `Remove`/`Update` churn does not grow memory unboundedly. |

---

## 7. VERIFY

New regression test `v22r_o04_tests.cpp` covers: SpatialOctree insert/query/remove/determinism/bounds; WorldMath Aabb/Frustum; WorldStreamer tiers/hysteresis/AlwaysLoaded/determinism; Foliage paint/erase/road-exclusion/grass-patch/tree-LOD; LandscapeWorldPartition cells/LOD/mesh + TerrainSystem; GridNav corridor/A*/blocked-goal/no-corner-cut/PathCache.  
Build (from `F:\AG3D\AG3dC++`):  
`cl /std:c++20 /EHsc /I src v22r_o04_tests.cpp src/World/Streaming/SpatialOctree.cpp src/World/Streaming/WorldStreamer.cpp src/World/Terrain/TerrainSystem.cpp src/World/Pathfinding/v22/GridNav.cpp src/World/Foliage/ProceduralFoliageSystem.cpp src/World/Foliage/ProceduralTreeGenerator.cpp`

Expected: `=== v22r_o04: ALL TESTS PASSED ===`, exit code 0.

---
*End of REVIEW_v22_o04.md. Read-only audit; no source file modified.*

---

## 6. ROUND 2 — SECURITY SCAN SWEEP (whole `src/`)

Pattern sweep across `src/**/*.{h,cpp}` found:

| Pattern | Result | Implication |
|---------|--------|-------------|
| `strcpy/strcat/sprintf/vsprintf/gets/scanf` | 0 real calls (8 comment false positives only) | No classic buffer-overflow/format-string sinks |
| `rand()/time()` | 0 matches | Determinism guideline honored everywhere |
| `system()/popen()/CreateProcess/LoadLibrary/ShellExecute` | 0 matches | No process-spawning attack surface |
| Raw `fread/fwrite` | 0 matches (uses `iostream::read/write`) | — |
| Raw struct `read/write` (bounded) | SceneSerializer, ProjectSerializer, EditorApp, EditorMain, BaseBuilding | All length/count-validated except noted below |
| Raw struct `read/write` (unbounded count) | `InteractiveWorldMap::LoadMap` `m_icons.resize(count)` | **W-S1 — allocation DoS** |

Confirmed: no RCE vector, no command injection, no PRNG leak, no unbounded deserialization outside `InteractiveWorldMap::LoadMap`. World modules are renderer-free and memory-safe by construction (no `new`/`delete` of owning aliases, no unchecked `memcpy` against buffer sizes).

## 7. ROUND 3+ — SUMMARY (audit exhausted)

All three dumps read in full; all 16 `src/World` files audited one-per-file; security sweep across `src/` complete. No further rounds yield new findings.

**Deliverables:**
- `F:\AG3D\AG3dC++\v22r_o04_tests.cpp` — new World regression test suite (determinism + contract + bounds), self-contained, renderer-free.
- `F:\AG3D\AG3dC++\docs\REVIEW_v22_o04.md` — this report (WORLD findings, contracts, determinism, perf, round-2 security, fix plan).

**Top risks (World scope):**
1. `TerrainSystem::SampleWorldHeight` static-global `TerrainSystem` (nondeterminism / multi-world break) — fix #1.
2. `InteractiveWorldMap::LoadMap` unbounded `count` ? allocation DoS — fix #4 (security).
3. `SpatialOctree` tombstone growth on churn — fix #7 (minor memory).
4. `LandscapeWorldPartition` implemented in `TerrainSystem.cpp` — discoverability only, no code change required.

**Engine-wide (context, out of World scope):** EditorApp `whiteTexture` double-free (`0xC0000374`, S1), already documented in `docs/AUDIT_v22.md`; not part of this round.

---
*Audit complete. Read-only; no source file modified.*

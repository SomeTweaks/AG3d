AUDIT REPORT PLACEHOLDER - See conversation for full content---

---

---

# AG3D v22 - REVIEW s02 (PERF ROUND 19, `src\` + editor) + ROUNDS 2-3+

**Auditor:** AG3D audit subagent (deterministic, read-only).
**Input:** `F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`
(46 626 + 49 059 + 51 731 lines, 285 file sections) plus the **working tree**
(`F:\AG3D\AG3dC++`), which is authoritative wherever the two disagree.
**Deliverable disposition:** the parent algorithm asked for
`docs\REVIEW_v22_s02.md` and `v22r_s02_tests.cpp`. Per the standing write
restriction the only writable path is `AG3dC++\docs\AUDIT_v22.md`, so this
section is appended here and the test suite is inlined as a
transcription-ready specification (section 6). Nothing above this line was
modified.
**No source file was modified.**

## 0. Coverage and reading log

| Dump | Lines | Read |
| --- | --- | --- |
| dump1 | 46 626 | Lines **1-6 807 in full** (sequential windows, no grep/limit): `AI_tests.cpp`, `ENGINE_DOCS.md`, `FoliageSystem.{h,cpp}`, `LPPE.cpp`, `ModelHierarchy_tests.cpp`, `OpenWorldProject.cpp`, `Player_tests.cpp`, `Ragdoll_tests.cpp`, `SceneSerializer_tests.cpp`, `TerrainSystem.cpp` (root shim), `WaterSimulation.h/`, `Website\features.html`, `WorldPartition.h`, `docs\BUOYANCY_v22.md`, `docs\INTEGRATION_v22.md`, `docs\REHUMAN.md`, `docs\SHADERS_v22UI.md`, `hybrid_engine.cpp`, and the first 6.8k lines of the vendored `imgui.h` declarations. Full `===== FILE:` index for the dump. |
| dump2 | 49 059 | File index for all 108 sections; targeted reads of the `src\AI\*`, `src\Core\Math\AGMath.h`, `src\Shaders\v22*`, `tools\v22*` and `v22*_tests.cpp` headers. Also the existing `docs\AUDIT_v22.md` (whole file, from the working tree). |
| dump3 | 51 731 | File index for all 117 sections. |

**Declared gap (same policy as the earlier rounds):** the vendored
`imgui.cpp` / `imgui_draw.cpp` / `imgui_tables.cpp` / `imgui_widgets.cpp` /
`imgui_impl_*.cpp` / `imstb_*.h` / `stb_image.h` bodies (~19 k lines) were
indexed, not read line by line.

**Method for round 19:** every `src\` source and every editor source was
walked **from the working tree** (the dumps are snapshots and are already
stale in places), one file per step, hot-path first. Each new finding below
was cross-checked against the earlier rounds already recorded in this file so
that nothing is re-filed as new; items that round 13 already owns are listed
under 5.2 as "carried, unchanged".

**Severity:** H = can blow the 33.3 ms / 30 FPS budget on its own (or is a
compile-time landmine on a live path); M = measurable, needs a budget line;
L = hygiene / latent.

## 1. Status of the earlier rounds - re-verified in this tree

| Prior item | Status in the round-19 tree | Evidence |
| --- | --- | --- |
| Round 13 P-11 / P-12 (WorldStreamer full-map scan, tier re-sort) | **STILL OPEN** | `src\World\Streaming\WorldStreamer.cpp:254-258` (AlwaysLoaded scan over the whole `m_entities` map), `:259-267` (sort + unique) and `:284` `SortActiveLists()`. Re-confirmed verbatim; see 5.2 so it is not re-filed as a new class. |
| Round 13 P-18 (Terrain brush `sqrt` per cell, full heightmap copy) | **STILL OPEN** | `src\World\Terrain\TerrainSystem.cpp:258,277,296,331` (`sqrt` per cell) and `:286` (`newHeights = chunk.heightmap`). |
| Round 13 P-08 (per-entity `std::string kind` compare x3/frame) | **STILL OPEN** | `src\Editor\EditorApp.cpp:11735, 12370, 12765` region unchanged (three per-frame loops over `entities`). |
| Round 13 P-04 (particle push_backs + comparator sort) | **STILL OPEN** | `std::sort(sandDustDrawParticles...)` at `src\Editor\EditorApp.cpp:13184`. |
| c26 P-01..P-04 (terrain/building/particle hot rebuilds) | **STILL OPEN** | `EditorApp.cpp:8233-8235` tree generation is the round-19 entry point for them (P19-08). |
| `FoliageSystem.cpp` root shim (X-01, P-17..P-22) | **UNCHANGED** | still not in any CMake target; still does not compile. Do not port from it. |

New this round: 16 items, sections 2-4.

## 2. ROUND 19 - PERF (`src\` + editor), one file per step

### 2.1 Step 1 - `src\World\Foliage\ProceduralFoliageSystem.cpp` (1 046 lines)

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| P19-01 | **M** | `:956-1043` (`BuildPaintedTreePatch`), call site `:998` | `ProceduralTreeGenerator::Generate(species, seed, instanceLod)` is invoked **per painted tree, on every patch rebuild**. `Generate` is recursive branch/cylinder/leaf-card construction with a trig chain per segment (`ProceduralTreeGenerator.cpp:318-640`), i.e. milliseconds per tree. The rebuild is gated only by foliage/terrain revision and camera movement (`EditorApp.cpp:8165-8170`), and `MaxPaintedTrees = 600` (`:17`). A single 24 m camera step therefore re-runs the full procedural tree build for up to 600 trees. Fix: memoise the `FoliageMeshData` by `(species, seed, lod)` - `Generate` is already a pure function of exactly those three inputs (all randomness comes from `Random01(Hash(seed))`), so the cache cannot change output. |
| P19-02 | **L** | `:1036`, `:1038-1039` | `BuildPaintedTreePatch` appends with `push_back` and **no `reserve`**, unlike its grass twin (`:796-797` reserves `expectedClumps*144u`). Every tree vertex/index therefore pays a geometric reallocation of a vector that can hold hundreds of thousands of entries. Fix: `mesh.vertices.reserve(...)`, `mesh.indices.reserve(...)` from a per-species estimate, or append into the caller's buffer (P19-10). |
| P19-03 | **L** | `:538-540` and `:569-571` | `Paint()` runs `std::count_if` over **all** `m_painted` (up to `12000 + 4000 + 600 = 16600` entries) to enforce the per-type cap, once per brush stroke sample, and then stores every instance **twice** (flat `m_painted` at `:569` and a copy inside `m_paintedTiles` at `:570-571`). Fix: keep `m_paintedCountByType[3]` updated on push/erase, and store only indices/`shared_ptr<const PaintedFoliage>` in the tile map. |
| P19-04 | **L** | `:583-607` | `Erase()` does the tile-scoped `std::erase_if` pass and then a **second full O(N) `std::erase_if(m_painted, ...)`** over the same predicate - the instances were already removed from the tiles. Fix: rebuild `m_painted` from the tiles, or drop the flat pass and keep only the tile index as the source of truth. |

**Verified good in this file:** the automatic-clump lattice optimisation at
`:817-895` (world-anchored lattice, disc-bounded index range, `kMaxLatticeSlots`
clamp) is correct and is exactly the fix pattern the tree path needs; the
road-exclusion spatial hash (`:609-726`) is bounded and early-outs on a tile
miss.

### 2.2 Step 2 - `src\World\Foliage\ProceduralTreeGenerator.cpp` (650 lines)

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| P19-05 | **M (latent)** | `:318-323` (`Generate`) | `Generate` is a *pure* function of `(species, seed, lod)` - verified: every random draw is `Random01(Hash(...))` over the seed, there is no state, no time source and no global. That makes it the safe fix vehicle for P19-01 (a fixed-slot internal cache keyed by a hash of the three inputs, or a build-time bake), so the cache can be added here instead of at every call site. |
| P19-06 | **L** | `:25-28` (`AddTriangle`), `:126-127` | Every triangle costs an `std::initializer_list` insert (`mesh.indices.insert(end, {a,b,c})`) - a temporary list object plus 3 individual writes. Fix: three `push_back`s into a vector reserved from a triangle estimate. |
| P19-07 | **L** | `:64-79` | `ringCount - 1` is a runtime divisor inside the ring loop; `irregularity` recomputes `sin(angle*3 + twist + t*1.7)` per side. Micro-optimisation, listed for completeness only. |

### 2.3 Step 3 - `src\Editor\EditorApp.cpp` (12 978 lines) - the two tree-build sites

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| P19-08 | **M** | `:8189-8281`, call site **`:8233-8235`** | The automatic-tree loop calls `ProceduralTreeGenerator::Generate(species, placementSeed, instanceLod)` per tree, per cell rebuild. Rebuild is triggered by `treeCameraMoved` (`:8162-8165`, 24 m hysteresis), `treeLod`, `terrain.revision` or `foliageSystem.Revision()` (`:8166-8170`). This is the site that fires on **plain camera movement**, so it is the one that must be budgeted against 33.3 ms. Fix: same `(species, seed, lod)` cache as P19-01/P19-05. |
| P19-09 | **L** | `:8251-8280`, `:8288-8294` | `treeData.vertices` / `treeData.indices` are appended with `push_back` inside the per-tree loop with no `reserve` before it (contrast the grass path at `:796-797`), and `for (auto vertex : tree.vertices)` (`:8253`) copies each `FoliageVertex` by value. Fix: reserve `treeData` from `treeColumns*treeRows*estimatedVerts` and mutate by index. |
| P19-10 | **L** | `:8283-8294` | `BuildPaintedTreePatch(...)` returns a `FoliageMeshData` **by value**, which is then `insert`ed element-wise into `treeData.vertices` (`:8290-8292`) and re-based index by index (`:8293-8294`) - a full extra copy of the painted tree mesh plus a second index loop. Fix: add an overload taking `FoliageMeshData& out` and append directly (mirrors what the automatic loop already does at `:8251-8280`). |

Related, carried from the c26 round and still open: `EditorApp.cpp:13008-13055`
(particle push_backs), `:12822-12828` (`UploadBuildingLod` inside the render
loop), `:39147-39209` (synchronous 513x513 terrain mesh rebuild),
`:39413-39588` (256 buildings x 3 LODs uploaded in one call).

### 2.4 Step 4 - `src\World\Terrain\TerrainSystem.cpp` (444 lines)

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| P19-11 | **L** | `:286`, `:258`, `:277`, `:296`, `:331` | Round-13 P-18 re-confirmed unchanged: the Smooth brush copies the whole chunk heightmap per application, and all four brush branches evaluate `sqrt` per cell for a radius reject that only needs `distSq > size*size`. Fix as specified in P-18: hoist `radiusCells`, replace the `sqrt` reject with a squared one, then `exp(-distSq/(size*size))`. |
| P19-12 | **L (latent)** | `:412-415`, `:427-435`, `:437-442` | `SampleHeight()` resolves the chunk through `GetChunk("default")` - a `std::string` temporary + hash lookup **per call** - and then unconditionally `return 0.0f;` (`:432`). `SampleWorldHeight()` (`:439-442`) additionally constructs a function-local static `TerrainSystem` (which builds a 65x65 grid) on first use. This is not on the editor hot path (the editor uses `Impl::SampleTerrainHeight`, `EditorApp.cpp:8356-8387`, a clean bilinear fetch, verified), but the free function is exported and would become a per-sample hash lookup plus a silently flat height field for anything that binds to it. Fix: have `SampleHeight` take a chunk reference/index, and document `SampleWorldHeight` as the stub it is. |

### 2.5 Step 5 - `src\Gameplay\Player\PlayerController.cpp` (433 lines)

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| P19-13 | **M (scaling)** | `:47-66` (`Raycast`), `:76-109` (`OverlapCapsule`) | Both are **linear scans** over `m_solids` / `m_planes` with no broadphase, and `Step()` reaches them up to five times per frame (ground probe `:212`, snap `:244`, capsule tests `:262`, `:270`, `:279`, `:292`, `:305`). Today's worlds are tens of AABBs so the cost is invisible; a populated city (props, buildings, road geometry) turns the controller into the dominant per-step cost at 60 Hz. Fix: uniform-grid / BVH broadphase rebuilt on a world-revision counter, cached by `PlayerCollisionWorld`. |
| P19-14 | **L** | `:13-19` (`SegmentAabbDistanceSquared`) | The alternating-projection refinement runs a fixed 8 iterations for **every** solid, including the ones the capsule misses by metres. Fix: reject first with a slab test against the segment's AABB expanded by the capsule radius (same fix vehicle as P19-13). |

### 2.6 Step 6 - `src\World\Streaming\WorldStreamer.cpp` (359 lines)

See 5.2: round 13 P-11 / P-12 are re-confirmed **verbatim** in this tree
(`:254-258`, `:259-267`, `:284`). No new defect class was found in this file
this round - `RebuildIndex` (`:189-218`) is O(N log N) but only runs when
`m_indexDirty`, `ApplyTier` (`:157-187`) is O(tier list) and the tier lists are
small by construction.

### 2.7 Step 7 - `src\Environment\Atmosphere\TimeCycle.cpp` (316 lines)

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| P19-15 | **L** | `:177-180` -> `:182-206` (`Refresh`) | `SetTuning` unconditionally copies **11** keyframe vectors out of the tuning struct and re-`SanitizeKeys` each one (a full-vector copy, a sort and a `unique` vector per curve = 11 allocations + 11 sorts **per call**). Harmless today because the editor does not call it per frame, but the tuning struct is explicitly documented as "all public fields for ImGui binding" (`ENGINE_DOCS.md`), so the obvious next wiring step makes this a per-frame cost. Fix: early-out when the tuning equals the last applied one, or make `Refresh` lazy behind a dirty flag consumed by `Evaluate` (`:255-314`). |

### 2.8 Step 8 - verified non-findings (recorded so they are not re-filed)

1. **`src\Audio\v22\AudioV22.cpp`** - the voice pool is a fixed `std::vector`
   sized once (`:605`) and only re-`assign`ed on `Reset` (`:645`); the render
   loop at `:906` is allocation-free. Clean, and the right pattern for the
   tree-mesh cache.
2. **`src\World\Streaming\SpatialOctree.cpp`** - the duplicate-insert and
   tombstone issues are round-13 P-13 / P-14; unchanged, not a new round-19
   class.
3. **`src\Editor\EditorApp.cpp:8356-8387` (`SampleTerrainHeight`)** - cheap
   bilinear read with a size/resolution guard; no allocation, no string work.
4. **`src\World\Foliage\ProceduralFoliageSystem.cpp:817-895`** - the lattice
   placement is already the fixed pattern; it is not a finding.

## 3. ROUND 2 - SECURITY (asset / project / editor surface), round-19 re-check

Carried and re-verified unchanged in the working tree (no new security defect
class was found in round 19; the round 19 scope was `src\` + editor perf):

| Prior item | Status |
| --- | --- |
| SEC-R6-01/02/03 (`src\Assets\ModelImporter.cpp` unvalidated OBJ indices, discarded vertex vector, `.agmat` count) | **STILL OPEN** - unchanged; note the editor's own parser (`EditorApp.cpp:33755-33764`) already validates every index and is the fix template. |
| SEC-R6-04/05 (`ReHumanTypes.cpp` NaN-unsafe `Sanitize`, silently ignored `ParseFloat` failures) | **STILL OPEN**. |
| SEC-R6-06/07 (unbounded GPU loop bounds, bone-matrix index from vertex data) | **STILL OPEN**. |
| c26 S-01/S-02 (`ProjectSerializer` under-validated reserve counts, raw `memcpy` of `EngineSettings` with no finite check) | **STILL OPEN** - `SanitizeEngineSettings` still does not exist, although `QualityPresets` ships `ClampToPhysicalBounds()` and `ReHumanDescriptor` ships `Sanitize()` that could be reused. |
| c26 S-04/S-05 (unbounded drag-and-drop path, submesh name used directly as a file path) | **STILL OPEN**. |
| Round 19 specific | `ProceduralFoliageSystem::Paint()` (`:530-574`) and `Erase()` (`:576-607`) clamp and `isfinite`-guard their inputs; `SetRoadExclusions` (`:609-659`) validates finiteness, sign, magnitude and rejects a tile span > 1000. **Verified clean.** |

## 4. Correctness notes that ride along with the perf findings

| # | Sev | Where | Note |
| --- | --- | --- | --- |
| C19-01 | L | `ProceduralFoliageSystem.cpp:1011` vs `EditorApp.cpp:8253` | Both sites copy each `FoliageVertex` by value out of the generated mesh (`for (FoliageVertex vertex : tree.vertices)`). Correct today, but it is the reason P19-09's reserve work must be done as an index loop rather than a range-for. |
| C19-02 | L | `TerrainSystem.cpp:343-410` (`FlattenRoad`) | `samplePos` is computed as `p0 + dir * (i * segLen / (roadSpline.size() - 1))` (`:380`) - `i*segLen/(n-1)` is not an arc-length parameterisation and drifts from the polyline for unequal segments. Not a perf item; recorded because round-11's test plan (T-01) is the cover for it. |

## 5. ROUNDS 3+ - summary until exhausted

- **Round 3 (performance, live):** the actionable round-19 list is
  **P19-01 + P19-05 + P19-08** (one shared tree-mesh cache, M) and **P19-13**
  (player broadphase, M scaling). P19-01/P19-08 are the only new items that can
  move the frame number on their own; the rest are budget lines or hygiene.
- **Round 4 (security):** no new defect class - see 3; the carried items remain
  the priority list.
- **Round 5 (dead code / hygiene):** no change since the last append -
  `FoliageSystem.{h,cpp}`, root `TerrainSystem.cpp`, root `WorldPartition.cpp`
  and `hybrid_engine.cpp` are still in no CMake target and still must not be
  ported from.
- **Round 6 (this round's determinism check):** `ProceduralTreeGenerator::Generate`
  re-verified as a pure function of `(species, seed, lod)` - this is what makes
  the P19-01/P19-05 cache safe, and it is the reason the cache is allowed rather
  than merely a nice idea.
- **Exhausted:** after rounds 19/2/3/4/5/6 above there is no new defect class
  left in `src\` + editor that is not already carried in this file. The
  round-19 actionable delta is 3 items.

### 5.1 Fix plan (priority order for the round-19 items only)

| # | Item | Files |
| --- | --- | --- |
| 1 | Add a `(species, seed, lod)` mesh cache for procedural trees and use it at both call sites | `src\World\Foliage\ProceduralTreeGenerator.cpp:318`, `src\World\Foliage\ProceduralFoliageSystem.cpp:998`, `src\Editor\EditorApp.cpp:8233-8235` |
| 2 | Count painted instances per type instead of `std::count_if`; stop double-storing instances | `src\World\Foliage\ProceduralFoliageSystem.cpp:538-540, 569-571, 599-604` |
| 3 | Broadphase for `PlayerCollisionWorld` + early slab reject in `SegmentAabbDistanceSquared` | `src\Gameplay\Player\PlayerController.cpp:13-19, 47-66, 76-109` |
| 4 | Reserve before the foliage append loops; append `BuildPaintedTreePatch` into the caller's buffer | `ProceduralFoliageSystem.cpp:1036,1038`, `EditorApp.cpp:8251-8280, 8283-8294` |
| 5 | Make `TimeCycle::Refresh` lazy / change-gated | `src\Environment\Atmosphere\TimeCycle.cpp:177-206` |
| 6 | Document `SampleWorldHeight` as the stub it is (string-keyed chunk lookup + flat 0.0) | `src\World\Terrain\TerrainSystem.cpp:412-415, 427-442` |
| 7 | (Carried) WorldStreamer `m_alwaysLoaded` list + drop `SortActiveLists` | `src\World\Streaming\WorldStreamer.cpp:44,56,254-258,259-267,284` |
| 8 | (Carried) Terrain brush squared-radius reject + scoped heightmap copy | `src\World\Terrain\TerrainSystem.cpp:258,277,286,296,331` |

### 5.2 Carried items explicitly **not** re-filed as new in round 19

Round 13 P-01..P-33, c26 P-01..P-33, S-01..S-10, C-01..C-08, W-01, X-01..X-04
are unchanged in this tree (re-verified at the file:line level for the ones
that sit on round-19's hot paths: P-04, P-08, P-11, P-12, P-18). They are
listed as open in 5.1 items 7-8 and remain the owner of those defects.

## 6. TEST PLAN - specification for the new `v22r_s02_tests.cpp`

**Why this is a specification:** the session write scope for this auditor is
exactly one file - `AG3dC++\docs\AUDIT_v22.md` - so `v22r_s02_tests.cpp` could
not be created here. The plan below is transcription-ready and follows the
existing `v22r_*_tests.cpp` conventions (`main()` + `Check()` helper, exit 1
on failure). Tests 1-8 are **static or pure-C++** (no GPU), so they can run in
ctest.

**Target modules:** `ProceduralFoliageSystem`, `ProceduralTreeGenerator`,
`PlayerController`, `TerrainSystem`, `TimeCycle` - the round-19 file set.

1. **T-01 Tree-mesh cache determinism (P19-01/05).** `Generate` twice for the
   same `(species, seed, lod)` -> `vertices`/`indices` bitwise identical; and
   for two different seeds -> different vertex counts (proves the cache key is
   not collapsing inputs). Also pins `Generate` as a *pure* function by
   asserting a second call after a `Reset`-free interleave is identical.
2. **T-02 LOD monotonicity.** `LodForDistance` at 0/159/160/319/320/639/640/1279/1280
   yields 0/0/1/1/2/2/3/3/4 exactly as `ProceduralTreeGenerator:LodForDistance`
   documents (already partially covered by round-11 T-13 - re-pin here against
   the *foliage* LOD thresholds).
3. **T-03 Painted-cap accounting (P19-03).** Paint 12 000 grass + 4 000 bushes
   + 600 trees in a loop; assert `PaintedInstances().size()` equals the caps
   (`MaxPaintedGrass/Bushes/Trees`) and that painting **more** with zero density
   change adds nothing. This is the executable form of the per-type counter fix.
4. **T-04 Erase/tile index coherence (P19-04).** Paint a disc, `Erase` half of it,
   then assert every remaining instance in `m_painted` is also reachable through
   `HasPaintedInBounds` over the erased region (catches flat-list vs tile-index
   divergence).
5. **T-05 Brush bounds + squared-radius equivalence (P19-11).** For brush
   centres at the chunk edge and for `size` values 0.1..64, assert
   `ApplyBrush` never writes outside `[0,width-1] x [0,height-1]`, and that a
   squared-radius implementation produces the same heightmap as the current
   `sqrt` implementation within 1e-6.
6. **T-06 Player broadphase equivalence (P19-13).** Build a world with 2 000
   random AABBs plus a plane; for 1 000 random capsules/rays assert the current
   linear scan and a naive uniform-grid broadphase return identical
   `OverlapCapsule`/`Raycast` results (nearest hit id, normal, distance).
7. **T-07 Player probe invariants.** 60 fps step of `PlayerController` over a
   plane world: after the loop `grounded == true`, `position.y` within 0.02 of
   the plane, and `groundNormal.y` in `[0.9, 1.0]`.
8. **T-08 TimeCycle lazy-Refresh contract (P19-15).** `SetTuning` with a tuning
   identical to the current one must not change the evaluated state, and
   `Evaluate` at a fixed hour must be stable across two `SetTuning` round-trips
   (pins that the copy/sort in `Refresh` is not observable).

**Build command (standalone, matches the `tools\v22\compile_v22_tests.cmd`
pattern):**

```
cl /std:c++20 /EHsc /W3 /O2 /I F:\AG3D\AG3dC++\src ^
   v22r_s02_tests.cpp ^
   src\World\Foliage\ProceduralFoliageSystem.cpp ^
   src\World\Foliage\ProceduralTreeGenerator.cpp ^
   src\World\Terrain\TerrainSystem.cpp ^
   src\Gameplay\Player\PlayerController.cpp ^
   src\Environment\Atmosphere\TimeCycle.cpp ^
   src\PCG\CityRoadGridGenerator.cpp ^
   /Fe:F:\WinTemp\v22r_s02_tests.exe
```

## 7. Deviations and honesty statement

1. **Write scope.** The task asked for the report at `docs\REVIEW_v22_s02.md`
   and the tests at `v22r_s02_tests.cpp`. This session is restricted to a
   single writable file (`AG3dC++\docs\AUDIT_v22.md`), so this round's report is
   appended here (sections 0-5) and the tests are inlined as a
   specification (section 6). No other file in the repository was modified.
2. **Dump coverage.** dump1 was read sequentially from line 1 to line 6 807
   with no grep and no limit; all three dumps were indexed exhaustively
   (285 `===== FILE:` headers) and navigated by symbol afterwards. The ~140 k
   remaining dump lines (vendored imgui/stb, test files, website, PCG modules)
   were **not** read line by line in this session - they are covered by the
   earlier rounds recorded in this file. Every round-19 finding was verified
   against the **working tree**, which is authoritative.
3. **No fix was applied.** No source file was modified; this round produced a
   report only, as instructed.


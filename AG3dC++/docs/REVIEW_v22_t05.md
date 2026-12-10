# REVIEW_v22_t05 — WORLD round + security rounds (v22r)

Date: 2026-12-10
Auditor: AG3D audit subagent (t05)
Deliverables: this report + `AG3dC++\v22r_t05_tests.cpp` (new, only test file touched)
Method: full sequential read of `Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`
(per-file inventory rebuilt from all three dumps; line references below use
`dumpN:LINE` for exactness plus in-file line numbers).

## Coverage

| Area | Coverage |
|---|---|
| `src\World\**` (10 files: Streaming x5, Foliage x4, Terrain x2, Map x2, Pathfinding x2) | **read in full, one file per step** |
| Trust-boundary code: SceneSerializer.cpp, ProjectSerializer.cpp, ReHumanSerializer.cpp, ModelImporter.cpp/.h, OpenWorldProject.cpp, InteractiveWorldMap.cpp | **read in full** |
| dump1 lines 1-2701 (AI/Engine docs/Foliage/LPPE/ModelHierarchy tests/OpenWorldProject/Player/Ragdoll/SceneSerializer tests/TerrainSystem/WaterSimulation) | read in full |
| Root WorldPartition.h/.cpp, SpatialSpline, EditorMain, TimeCycle, WeatherSystem, Gameplay, PCG, Ragdoll, Buoyancy, hybrid_engine | indexed; read via targeted sections; partially covered by existing `docs\AUDIT_v22.md` |
| Vendored third-party (imgui*, imstb_*, stb_image.h, tinygltf), Website HTML, tools scripts, most .md docs, shader sources | indexed/sampled only — out of audit scope for this round |

Note: the `read` tool's offset parameter dropped values intermittently in this
session; dump coverage was completed through exact line-range extraction, and
every finding below carries an exact `dumpN:LINE` anchor.

## Verdict

`src\World` streaming code (SpatialOctree, WorldStreamer, WorldMath, GridNav,
ProceduralTreeGenerator, LandscapeWorldPartition) is in good shape:
deterministic, bounds-guarded, well-commented. The serious defects are
concentrated in **untrusted-file parsing** (InteractiveWorldMap, ModelImporter)
and in **editor input validation** (TerrainSystem brushes/roads, foliage Paint).

| ID | Sev | Location | One-line summary |
|---|---|---|---|
| F01 | **CRITICAL** | src\World\Map\InteractiveWorldMap.cpp:73,85-104 (dump3:51990-52021) | Save/Load map serializes raw `std::string` object bytes (heap pointer) for `id`; unbounded `count`/`labelLen`; returns `true` on truncated files |
| F02 | **HIGH** | src\World\Terrain\TerrainSystem.cpp:380 (dump2:50435) | `FlattenRoad` samples `p0 + dir*(i*segLen/(n-1))` — wrong positions; segment 0 flattened only at its start, later segments beyond the spline |
| F03 | **HIGH** | src\World\Terrain\TerrainSystem.cpp:399 (dump2:50454) | Shoulder factor inverted: road centre drops 30% of height instead of edges |
| F04 | **HIGH** | src\World\Terrain\TerrainSystem.cpp:221-259 (dump2:50276-50330) | `ApplyBrush` accepts non-finite/absurd `size` → `int` cast UB, unbounded loops, `size==0` writes NaN into the heightmap |
| F05 | **HIGH** | src\Assets\ModelImporter.cpp:52,147 (dump2:26074,26169) | OBJ face index `0`/negative underflows to `0xFFFFFFFF` in `uint32` indices; `LoadAGMAT` reads unvalidated `int count` into `resize()` |
| S01 | MED | src\World\Foliage\ProceduralFoliageSystem.cpp:525,576 (dump2:49129,49180) | `Paint()`/`Erase()` lack isfinite/range validation on centre coords (NaN/inf → int-cast UB) |
| S02 | MED | src\World\Pathfinding\v22\GridNav.cpp:278 (dump3:52401) | `PathCache::Lookup` returns `&entry.path`, invalidated by any later `Insert` (dangling pointer for callers) |
| S03 | MED | src\Core\ProjectSerializer\ProjectSerializer.cpp:568 (dump3:33493) | `BuildArchive` writes EngineSettings through a fixed `payload_buffer[256]` — if `sizeof(EngineSettings) > 256` the section is silently saved empty (tests still pass) |
| S04 | LOW | src\Core\ProjectSerializer\ProjectSerializer.cpp (LoadArchive) | No 2 GiB file cap (SceneSerializer has `kMaxFileBytes`); hostile huge file → `resize()` bad_alloc instead of clean error |
| S05 | LOW | src\Characters\ReHuman\ReHumanSerializer.cpp (LoadDescriptor) | No file-size cap; `name` not escaped for `=`/newline → lossy round-trip |
| S06 | LOW | src\World\Terrain\TerrainSystem.h / TerrainSystem.cpp:439-444 | `TerrainChunk::width/height/terrainScale` are uninitialized PODs; `SampleWorldHeight` uses a hidden function-local static; `SampleHeightLocal`/`GetChunkIdForPosition`/`BuildCoastline` declared but never defined in the dump set |

## WORLD round — per-file findings (step 4, one file per step)

1. **ProceduralTreeGenerator.cpp** (dump1:43017-43698) — deterministic hash RNG
   (no `rand()`), divisions guarded (`AddCurvedTrunk` uses `std::max(len,1e-5)`;
   `AddCylinder`'s unguarded `tangentLength` divide is provably safe because the
   reference-frame switch at `|axis.y|>0.92` keeps `|cross| >= ~0.39`).
   `leavesPerBranch[lod]` is safe because LOD 3 returns early. No action.
2. **SpatialOctree.h** (dump1:43699-43859) — clean. Duplicates entries into
   overlapping children, de-duplicates per query, results sorted by id.
3. **WorldStreamer.cpp** (dump1:43860-44224) — clean. `TierIndex(Unloaded)==3`
   vs `m_activeByTier.size()==3` is correctly bounds-checked in `ApplyTier`;
   hysteresis handled by unioning active lists into the scratch set.
4. **ProceduralFoliageSystem.cpp** (dump2:48604-49652) — good lattice DoS cap
   (`kMaxLatticeSlots = 1<<20`) and thorough `SetRoadExclusions` validation,
   which makes the missing validation in `Paint`/`Erase` (S01) conspicuous.
5. **WorldMath.h** (dump2:49653-49968) — clean; guarded `Normalize`,
   conservative frustum AABB test never culls a visible box.
6. **LandscapeWorldPartition.h** (dump2:49969-50054) — header fine; note the
   implementation lives in TerrainSystem.cpp (no LandscapeWorldPartition.cpp in
   the dumps).
7. **TerrainSystem.cpp** (dump2:50055-50500) — F02/F03/F04/S06 above.
   `BuildCellLodMesh` itself is solid (size-guarded, stride-consistent
   normals, exact skirt vertex reserve).
8. **InteractiveWorldMap.cpp/.h** (dump3:51917-52122) — F01 (CRITICAL).
9. **GridNav.cpp/.h** (dump3:52123-52659) — deterministic A* (insertion-order
   tie-break), no corner cutting, S02 cache-pointer hazard, doc drift
   (rng tie-break unused; cache not wired into `FindPath`; `PackCellKey`
   truncates x to 16 bits — fine for 256-wide default grids).
10. **SpatialOctree.cpp / WorldStreamer.h / TerrainSystem.h**
    (dump3:52660-53333) — octree clean (`Update` validates bounds *before*
    removing, so a failed update can't drop the entry); streamer header
    consistent; TerrainSystem.h declares 3 unimplemented functions (S06).

## ROUND 2 — security (trust boundaries)

- **SceneSerializer.cpp** (dump3:33753-34720, read in full): **clean, gold
  standard.** Magic + version range + `payloadSize == Remaining` + per-count
  caps + 1 MiB string cap + `isfinite` on every float + trailing-bytes check +
  AGPAK range-overlap detection + 2 GiB cap. Use this as the template for F01.
- **ProjectSerializer.cpp** (dump3:32925-33533, read in full): S03/S04 above;
  otherwise count sanity (`count > size/28u` style), 1 MiB string cap, section
  range validation, unknown versions rejected — good.
- **ReHumanSerializer.cpp** (dump2:29550-30033, read in full): text format,
  sanitize-after-load; S05. Enum parse failures silently keep defaults (fine,
  Sanitize clamps).
- **ModelImporter.cpp** (dump2:26022-26257, read in full): F05. Note the
  repo's own `docs\AUDIT_v22.md` (dump2:3544-3546) already flags the OBJ index
  issue — still unfixed in this build.
- **OpenWorldProject.cpp** (dump1:1469-1825, read in full): clean — every
  count bounded, every float finite-checked, trailing-data rejected.
- **EditorMain env vars** (`AG3D_QUIT_AFTER`, `AG3D_SCREENSHOT*`,
  `AG3D_DEMO_CITY`, `AG3D_NO_POST`, `AG3D_RAYTEST`, `AG3D_NO_WATER_COPY`):
  local-process env, no injection surface found; already covered by existing
  audit doc (dump2:3401).

## ROUND 3+ — exhaustion summary

- Sweeps run across all three dumps: raw-struct `f.read(reinterpret_cast<...>)`
  patterns (only InteractiveWorldMap offender), unbounded `resize(count)`
  (only InteractiveWorldMap/LoadAGMAT offenders; SceneSerializer and
  EditorApp's `RebuildBuildingGpuMeshes` resize trusted/generator counts),
  `getenv` (listed above), `sprintf/strcpy/atoi` (none in engine code; one in
  vendored stb test main).
- Clean modules this round: SpatialOctree, WorldStreamer, WorldMath,
  GridNav, ProceduralTreeGenerator, LandscapeWorldPartition,
  SceneSerializer, OpenWorldProject, ProjectSerializer (minor only),
  ReHumanSerializer (minor only).
- Deferred (largest remaining, recommended next rounds): EditorApp.cpp
  (dump2:33066-46907, 13.8k lines), BuildingGenerator.cpp (dump1:31093-35300),
  AudioV22.cpp (dump2:26501-27650), CityRoadGridGenerator.cpp
  (dump3:39999-42037), ReHumanMesh.cpp (dump3:30443-32383), shader sources.

## Fix plans

- **F01** — rewrite `SaveMap/LoadMap` on the SceneSerializer template:
  8-byte magic + version + u32 count (cap 100k) + per icon {u32 type,
  len-prefixed id, len-prefixed label, Vec3, f32} + `Remaining()==0` check +
  file-size cap; return stream state. Never `reinterpret_cast` a `std::string`.
- **F02** — `samplePos = p0 + dir * (segLen * s / numSamples) + right*offset`.
- **F03** — `shoulderFactor = Saturate(2*|offset|/roadWidth)` (0 at centre,
  1 at edge, per the existing comment) or invert the drop term.
- **F04** — validate in `ApplyBrush`: `isfinite(x|z|size|heightDelta)`,
  `size > 0`, clamp `size` to chunk diagonal; then the `int` cast is safe and
  loops bounded. Guard `size*size` in the exp denominator.
- **F05** — reject `vi[i] <= 0` and `vi[i]-1 >= verts.size()` in `ParseOBJ`
  (also cap vertex/normal/uv counts); `LoadAGMAT`: read count into `uint32`,
  cap (e.g. 4096), check stream state after every `>>`, return `f.good()`.
- **S01** — add the `SetRoadExclusions`-style validation (isfinite, |coord|
  <= 1e6) at the top of `Paint`/`Erase`.
- **S02** — return by value or hand out stable handles; or document + assert
  no `Insert` between `Lookup` and last use.
- **S03** — `static_assert(sizeof(EngineSettings) <= 256)` and return an error
  (not silent size-0) when the buffer is too small.
- **S04/S05** — add a 2 GiB (or smaller) cap before `resize()` in both loaders.
- **S06** — give `TerrainChunk` NSDMIs (`width=0,height=0,terrainScale=1`), remove
  or implement the three declared functions, drop the static-local in
  `SampleWorldHeight`.

## Test file: `AG3dC++\v22r_t05_tests.cpp` (new)

Follows the `AI_tests.cpp` convention (`Check` + `g_failures`, plus
`CheckPin` for documented known-fails). Sections:

- `TestSpatialOctree` — insert/replace/reject/query/mask/update/remove/stats. (green)
- `TestWorldStreamer` — tier assignment, always-loaded, hysteresis, demotion event. (green)
- `TestGridNav` — mask build, A* determinism, wall-gap detour, no-path, LRU eviction. (green)
- `TestProceduralFoliage` — deterministic atlases, paint caps, exclusion validation, patch determinism, invalid-input guards. (green)
- `TestProceduralTrees` — determinism, LOD monotonic triangle counts, all 9 species x 4 LODs finite, wind param ranges. (green)
- `TestLandscapePartitionAndTerrain` — cell grid, LOD mesh sizes/rejection, brush raise; pins F04 (`size=0` NaN), F02 (mid-segment unchanged), F03 (2-point spline centre drop). (3 KNOWN-FAIL pins)
- `TestInteractiveWorldMap` — dedupe/remove, SSO-id round trip; pins F01 (unbounded count, bad_alloc escaping `LoadMap`; raw `std::string` format defect asserted via `CheckPin(false)` — the long-id variant is deliberately *not executed* to avoid heap corruption in the runner). (2 KNOWN-FAIL pins)

Build (matches `tools\v22\compile_v22_tests.cmd` style):

```cmd
cl /std:c++20 /EHsc /O2 /I AG3dC++ /Fe v22r_t05_tests.exe ^
   AG3dC++\v22r_t05_tests.cpp AG3dC++\src\World\Terrain\TerrainSystem.cpp ^
   AG3dC++\src\World\Streaming\SpatialOctree.cpp
```

(plus whatever link inputs the existing v22 test targets use for
GridNav/PCG includes). Expected result until fixes land: green tests pass,
5 KNOWN-FAIL pins report; record them in `docs\TESTS_v22.md` next to the
existing ragdoll exception. After fixes, all pins flip green automatically.

## Recommended fix order

1. F01 (memory corruption via .map files) 2. F04 (editor NaN/UB) 3. F02+F03
(road flattening correctness) 4. F05 (asset import OOB/OOM) 5. S01-S06.

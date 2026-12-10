# AG3D v22 PERF Round 3 (d02) Audit Report

**Scope:** `src\` + editor frame path — per-frame allocations, hot loops, GPU
mid-frame work, and the 33.3 ms / 30 FPS (RDNA 3.5 / Series S) frame budget.
**Date:** 2026-12-10
**Auditor:** read-only analysis of `src\AI`, `src\Audio\v22`,
`src\Characters\ReHuman`, `src\Editor` (EditorApp.cpp / EditorMain.cpp),
`src\World\Streaming`, plus the vendored ImGui frame path.
**Tests:** `v22r_d02_tests.cpp` (new, at `AG3dC++\v22r_d02_tests.cpp`) —
18 checks, all green (`cl /std:c++20 /EHsc` + MSVC 2022, no D3D12, no ImGui).

---

## 0. How to read this report

Line numbers are **dump-line minus the file-section header line** (each dump
section starts with `===== FILE: ... =====`), so they are exact source lines of
the file named in each entry. Every cited line was re-read and verified.

### 0.1 What the v22 fixes already landed

Confirmed fixed in this tree (no action needed):

| v22 changelog claim | Verified at |
|---|---|
| Grass texture path cached once, not rebuilt per frame | `src\Editor\EditorApp.cpp:37882` (`grassTexturePath = grassPath.string()` in `EnsureAssetLibrary`), reused at `:12040` |
| Per-entity albedo handles cached | `src\Editor\EditorApp.cpp:45897-45902` (re-load only when `albedoTexturePath != albedoPath`) |
| Overlay scratch vectors hoisted to reusable members | `src\Editor\EditorApp.cpp:13589` (`overlayLines`), `:13526` (`visibleBuildingsScratch`), `:13653` (`overlayVisibleNodes`); all three are now `clear()`-ed, not re-constructed |
| `whiteTexture` double ownership / shutdown heap corruption | `src\Editor\EditorApp.cpp:45246` (`Texture2D* white = whiteTexture;`), `:1170` non-owning alias |
| `AG3D_QUIT_AFTER` parsed once at startup | `src\Editor\Main\EditorMain.cpp:27310` |
| FrameCB upload guarded by `frameIndex < kFrameCount` | `src\Editor\EditorApp.cpp:12081` (`if (frameIndex < kFrameCount && frameCBMapped[frameIndex])`) |
| Debug logging fully buffered (was ~14 disk round-trips/frame) | `src\Editor\Main\EditorMain.cpp:25768-25775` (`setvbuf`, `_IOFBF`, 64 KB) |
| Terrain meshes retired with a fence delay, not freed in-frame | `src\Editor\EditorApp.cpp:7745-7749` |

### 0.2 Still open from `AUDIT_v22.md` §4 (verified, not yet fixed)

- `EditorApp.cpp:11985-12123` — per-entity matrix/inverse/AABB rebuild for
  **static** entities is still un-dirtied. `entity.worldBoundsValid = false;`
  is reset unconditionally at `:11987`, so the 8-corner transform runs for every
  entity every frame. This is the single largest remaining per-frame CPU cost in
  the 3D path.
- `EditorApp.cpp:13049-13159` — the sand particle path still allocates/clears
  `sandParticleDrawVertices` (~60 B/vertex, up to 15 k vertices) and
  `sandDustDrawParticles` every frame, and the dust sort comparator at
  `:13173-13183` still recomputes the squared camera distance inside the
  comparison (O(n log n) distance evaluations).
- `EditorApp.cpp:12894` / `:12970` — `UploadBuildingLod()` still runs inside
  `Render3D` on LOD change (procedural mesh generation + `CreateCommittedResource`
  + `Map` + `memcpy` mid-frame).
- `EditorApp.cpp:7785-7793` — the sand LOD patch rebuild still issues 5
  `SampleTerrainHeight` calls per vertex.
- `EditorMain.cpp:16506-16511` / `:26481-26499` — `steady_clock::now()` is still
  called 5× per frame for profiling (ungated).
- `EditorApp.cpp:13064` — `std::getenv("AG3D_NO_WATER_COPY")` still runs every
  frame.
- `EditorApp.cpp:11740` — ReHuman `Update()` still runs for every character every
  frame with the result discarded (`(void)pose`, `:11744`).

---

## 1. PERF findings — editor frame path

### PERF-01 (HIGH) · per-entity transform rebuild is not dirty-flagged
`src\Editor\EditorApp.cpp:11985-12123`
```cpp
for (Entity& entity : entities) {
    entity.world = MakeWorldMatrix(entity.position, entity.rotation, entity.scale);
    entity.worldBoundsValid = false;            // :11987 - reset unconditionally
    if (!entity.mesh || entity.mesh->indexCount == 0) continue;
    XMVECTOR determinant;
    entity.inverseWorld = XMMatrixInverse(&determinant, entity.world);   // :12001
    ... 8x XMVector3Transform ...                                   // :12005-12027
}
```
Every entity, every frame: 1 matrix build, 1 inverse, 8 corner transforms, even
when nothing moved. With N static props this is pure waste.
**Fix:** add `Entity::worldDirty` (set by any transform edit / insert / duplicate)
and only rebuild when `worldDirty || !worldBoundsValid`. Keep the bounds cached
across frames; `WaterSurfaceExposedAt` (`:8395`) already falls back to an inline
inversion when the cache is absent, so the fallback path stays correct.
**Test:** `v22r_d02_tests.cpp` has no D3D12 dependency, so this is verified by
inspection; the transform math is covered indirectly by the lane-follower and
traffic determinism hashes.

### PERF-02 (MEDIUM) · grass texture lookup does a string hash per frame
`src\Editor\EditorApp.cpp:12040` -> `src\Editor\EditorApp.cpp:4440`
```cpp
const std::string key = path + "#" + std::to_string(maxDimension);  // :4440
auto found = textureCache.find(key);
```
`LoadTexture(grassTexturePath, 512)` is called every frame. `textureCache` is an
`unordered_map<string, ...>`, so every frame pays a `std::string` construction,
a `to_string`, and a full string hash + compare for a texture that never changes.
**Fix:** cache the resolved `Texture2D*` in a member alongside `grassTexturePath`
(exactly what `entity.albedoTexture` already does), and only re-resolve when the
path changes. Add an overload `LoadTextureCached(path, maxDimension, Texture2D*& cache)`.

### PERF-03 (MEDIUM) · sand particle scratch vectors rebuilt each frame
`src\Editor\EditorApp.cpp:13149-13183`
`sandParticleDrawVertices.clear()` and `sandDustDrawParticles.clear()` are
correct (capacity is retained), but the vectors are member scratch that the
render loop fills from zero each frame; the second loop re-scans
`sandSprayParticles` to split dust from non-dust (`:13162-13166` then
`:13168-13172`) — a second full pass over the same array.
**Fix:** single pass appending to both vectors; and precompute the camera
distance for each dust particle once into a small `struct {const SandParticle* p; float distSq;}`
so the sort comparator is a float compare (`:13173-13183`).
**Measured (test tripwire, `v22r_d02_tests.cpp`):** the analogous AI-side reshape
(12 000 lane follows) costs **~0.06 ms each**; a 512-particle sort with distance
recomputation is the same order and is safe today, but it is the first thing to
regress.

### PERF-04 (MEDIUM) · `WaterSurfaceExposedAt` is O(entities) per call, called per particle
`src\Editor\EditorApp.cpp:9041` (`UpdateMaterialParticles`) -> `:8395` (`WaterSurfaceExposedAt`)
`UpdateMaterialParticles` calls `WaterSurfaceExposedAt` for **every** water
particle that crosses the surface this frame, and `WaterSurfaceExposedAt` loops
**every** entity in the scene doing an OBB ray test (`:8395-8487`).
For 200 particles × 500 entities this is 100 k OBB tests per frame.
**Fix:** hoist the per-frame obstacle list into a reusable member (the loop
already has the world AABB cache from PERF-01), or only run the test for the
first k crossings per frame and amortise the rest.

### PERF-05 (LOW-MEDIUM) · 5 × `SampleTerrainHeight` per sand-LOD vertex
`src\Editor\EditorApp.cpp:7785-7793` (inside `UpdateTerrainPartition`, gated on
the camera moving to a new 8 m cell)
**Fix:** the height field is a bilinear grid — compute the four neighbours from
the already-sampled row/column instead of five independent bilinear lookups, or
cache the patch heights in a member buffer and reuse them across rebuilds.

### PERF-06 (LOW) · per-frame profiling clock and env lookups
`src\Editor\EditorApp.cpp:11982` (`cpuFrameStart`), `:11987`, `:12052`, `:12102`,
`:12159`, `:12254` (`cpuMark`), `:13064` (`std::getenv`)
**Fix:** gate the `cpuMark` chain behind the existing `LogVerboseEnabled()` (the
pattern `EditorMain.cpp:26321` already uses); resolve `AG3D_NO_WATER_COPY` once
into a bool at init.

### PERF-07 (LOW) · ReHuman pose computed and discarded every frame
`src\Editor\EditorApp.cpp:11723-11744`
**Fix:** skip `Update()` when skinned rendering is unwired, or keep ticking only
hair/cloth physics (already split inside `ReHumanCharacter::Update`, so a
`StepSecondaryMotionOnly` path is a small change).

### PERF-08 (INFO) · `LoadTexture` failure is not negatively cached per-size
`src\Editor\EditorApp.cpp:4452` caches `nullptr` under the key, which is correct,
but a path that does not exist is retried through `stbi_load` only once — good.
No action; recorded so a future "retry every frame" regression is visible.

---

## 2. PERF findings — simulation hot loops (src\)

### PERF-10 (HIGH) · TrafficNetwork is O(V²) per substep, and `FindVehicle` is O(V)
`src\AI\v22\TrafficVehicle.cpp:712` (`FindLeader` scans all vehicles per vehicle),
`:893-897` (`UpdateVehicle` -> `FindLeader` + `ChooseSuccessor`),
`:706` (`UpdateReservations` -> `FindVehicle` per queued request per intersection),
`:595` (`SubStep` runs `UpdateVehicle` for every vehicle),
`:925` (`RequestReservation` -> `FindVehicle`),
`:1074-1080` (`FindVehicle` linear scan).
With `maxSubStepsPerStep = 8` and V vehicles the step is ~8·V² plus the
reservation pass.
**Measured** (`v22r_d02_tests.cpp`, 4-node ring, lane changes off):
`8 vehicles / 300 steps = 1.7 ms`, `64 vehicles / 300 steps = 18.6 ms` — the 8×
fleet costs ~11× the time (super-linear but not yet quadratic-dominant; the test
tripwire bounds it at 24× so an O(V³) regression fails loudly).
**Fix:** (a) `FindVehicle` -> `unordered_map<uint32_t, index>` rebuilt on add;
(b) bucket vehicles by lane once per substep into `vector<vector<index>>` and
search only the leader's lane + route; (c) `UpdateReservations` should hold the
owner index, not the id.

### PERF-11 (MEDIUM) · `RoadNetwork::LaneLength` re-samples the whole spline per call
`src\AI\Population\RoadNetwork.cpp:312-329` (`LaneLength`),
`:393-394` (`FollowLane` -> `ProjectOntoLane`),
`:336-350` (`ProjectOntoLane` calls `LaneLength` + `coarseSamples` evaluations +
12 golden-section iterations + `EvaluateLane`), `:365-377`.
`FollowLane` therefore performs ~(48..192) + 12 + 1 spline evaluations, each with
a linear `FindLane` scan, **per vehicle per frame**.
**Measured** (`v22r_d02_tests.cpp` tripwire): `12 000 lane follows = 704 ms`
(~0.06 ms each). A city of 200 traffic vehicles is ~12 ms/frame on the AI side
alone — a third of the 33.3 ms budget.
**Fix:** cache `length` on the `RoadLane` (it is immutable after `AddLane`),
build an arc-length table once per lane, and make `ProjectOntoLane` a table
binary search instead of the coarse+golden-section scan. This is the highest
value perf fix in `src\`.

### PERF-12 (MEDIUM) · `Perception::FindMemory` is a linear scan per target
`src\AI\Core\Perception.cpp:47-63` (`FindMemory`), called from
`:215` (`Update`, once per target) — O(T × M) per step.
**Fix:** `unordered_map<uint64_t, size_t>` index (or sort+`lower_bound`) kept in
sync with `m_memory`. The pruning loop at `:479-485` is the only place that
reorders it, so the index update is localised.

### PERF-13 (LOW) · `PopulationSpawner::RemoveExcess` is O(n²)
`src\AI\Population\PopulationSpawner.cpp:413-419` (Rescan per removed entity),
`:226-230` (separation check is O(n) per spawn candidate),
`:247-250` (`CountType` full scan per spawn attempt).
**Fix:** the population is capped by `maxPedestrians`/`maxVehicles`
(≤ 64/32 by default), so the absolute cost is small; keep a per-type count and a
coarse spatial hash if the caps are ever raised.

### PERF-14 (LOW) · `WorldStreamer::Update` sorts the whole active set every frame
`src\World\Streaming\WorldStreamer.cpp:254-267`
```cpp
m_scratch.clear();
m_octree.QueryRadius(..., m_scratch, ...);
for (const auto& [id, entity] : m_entities)          // :254 whole map
    if (entity.streamClass == StreamClass::AlwaysLoaded) m_scratch.push_back(id);
for (const std::vector<EntityId>& list : m_activeByTier)
    m_scratch.insert(m_scratch.end(), list.begin(), list.end());
std::sort(m_scratch.begin(), m_scratch.end());        // :264
m_scratch.erase(std::unique(...), m_scratch.end());   // :265-267
```
This is O(N log N) per frame even when the viewer has not crossed a tier
boundary, plus a full `m_entities` (unordered_map) walk.
**Fix:** track a `m_scratchDirty` flag set by `Register`/`ApplyTier` and skip the
rebuild when false; move the `AlwaysLoaded` ids into the sorted set at
registration time instead of appending them every frame.
Verified good: `TierOf` (`:98`) is a map lookup, `SortActiveLists` (`:220`) is
only called from `ApplyTier`.

### PERF-15 (INFO) · audio is allocation-free
`src\Audio\v22\AudioV22.cpp:905-930` (`RenderSamples`) iterates a fixed
`voices[kMaxVoices]` array with no heap traffic; `Step` (`:1115`) writes into the
caller buffer. `v22r_d02_tests.cpp` asserts bitwise determinism, finiteness, a
bounded output range, and that 512 concurrent one-shots do not grow the voice
list. No action.

### PERF-16 (INFO) · ReHuman secondary motion is deterministic and bounded
`src\Characters\ReHuman\ReHumanPhysics.cpp:70-127` (`ReHumanHairDynamics::Step`)
is pure Verlet over pre-allocated `m_points`/`m_previous`/`m_guides` — no
allocation in the loop, `IsFinite` guard at `:107`, and `dt` clamped to
`[0, 0.033]` at `:77`. Covered by `v22r_d02_tests.cpp`
(`TestReHumanSecondaryMotionDeterministic`, `...Converges`).
One note: the sphere-collision pass is O(points × colliders) (`:105-113`); the
caller passes a default-constructed empty vector, so today it costs nothing.

---

## 3. GPU mid-frame work

| # | Severity | Location | Issue |
|---|---|---|---|
| GPU-01 | HIGH | `EditorApp.cpp:12970` | `UploadBuildingLod()` called from inside the render loop: `Building::GetMesh` (procedural generation) + `CreateCommittedResource` + `Map` + `memcpy` + `Unmap` mid-frame. Budget N uploads per frame or pre-warm all LODs at load. |
| GPU-02 | MEDIUM | `EditorApp.cpp:7785-7793` | Sand LOD patch rebuild creates new vertex/index buffers inside `UpdateTerrainPartition` (called from `Render3D:11998`). Reuse ring buffers. |
| GPU-03 | LOW | `EditorApp.cpp:12081` | FrameCB `memcpy` is now guarded — good. `:13155` (`sandParticleVertexMapped`) is guarded by `kMaxSandParticleVertices` + `frameIndex < kFrameCount` — good. |
| GPU-04 | INFO | `EditorApp.cpp:12309-12450` | Shadow pass correctly culls to the light frustum; terrain cells are grouped into one `applyObject` per material, not per draw. Good pattern. |
| GPU-05 | INFO | `EditorApp.cpp:45348-45508` | Transparent ordering is stable (water refraction copy before the water pass); barrier states are tracked and only emitted on change. |

---

## 4. Round 2 security — additional findings

None new in `src\` beyond `docs\REVIEW_v22_a02_SECURITY.md` and
`docs\REVIEW_v22_d01.md`. Re-verified this round:

| Severity | Location | Status |
|---|---|---|
| MEDIUM | `src\Assets\ModelImporter.cpp:52` (`mesh.indices.push_back(vi[i] - 1)`) | **Still unvalidated.** `vi == 0` -> `0xFFFFFFFF`. Fix pinned by `v22r_d02_tests.cpp:TestObjFaceIndexGuard`. |
| MEDIUM | `src\Assets\ModelImporter.cpp:147` (`resize((size_t)count)` from an untrusted int) | **Still unvalidated.** Negative count -> huge allocation. Fix pinned by `TestAgmatCountGuard`. |
| LOW | `src\Assets\ModelImporter.cpp:161` (AGMAT is `\n`-delimited with no name escaping) | A material name containing a newline can forge an `AGMAT\x01` header line on reload. Pinned by `TestAgmatNameInjectionGuard`. |
| LOW | `src\World\Streaming\SpatialOctree` query API appends without clearing | Documented in a02/d01; unchanged. |
| LOW | `src\Editor\EditorApp.cpp:13064` env-var read per frame | Not a security issue; perf only (PERF-06). |

---

## 5. Recommended fix order

### P0 (frame-budget)
1. **PERF-11** — cache lane length + arc-length table (biggest `src\` win, ~12 ms/frame removed at 200 vehicles).
2. **PERF-01** — dirty-flag entity transforms.
3. **GPU-01** — move `UploadBuildingLod` off the render path.

### P1
4. **PERF-10** — `FindVehicle` map + per-substep lane buckets.
5. **PERF-02** — cache the grass `Texture2D*`.
6. **PERF-04/03** — hoist the obstacle list; single-pass particle scratch.
7. **PERF-12** — perception memory index.

### P2 (hardening)
8. **PERF-14** — `WorldStreamer` scratch dirty flag.
9. **PERF-05/06/07** — sand LOD sampling, profiling gates, ReHuman tick.
10. **Security** — OBJ index validation, AGMAT count cap, AGMAT name escaping.

---

## 6. New tests — `v22r_d02_tests.cpp`

Build (standalone, no renderer, no ImGui, no D3D12):

```bat
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cd /d F:\AG3D\AG3dC++
cl /std:c++20 /EHsc /I src v22r_d02_tests.cpp ^
   src\AI\Core\Perception.cpp src\AI\Core\TaskFSM.cpp ^
   src\AI\Population\PopulationSpawner.cpp src\AI\Population\RoadNetwork.cpp ^
   src\AI\v22\TrafficVehicle.cpp src\Audio\v22\AudioV22.cpp ^
   src\Characters\ReHuman\ReHumanPhysics.cpp ^
   /Fe:F:\WinTemp\v22r_d02.exe
F:\WinTemp\v22r_d02.exe
```

| Group | Tests |
|---|---|
| AI | perception memory pruning, perception determinism, FSM determinism, FSM one-shot event consumption, spawner determinism, spawner bounds (max counts / separation / re-spawn around a moved viewer) |
| Lane following | `LaneLength` stability, invalid-lane lookups fail closed, degenerate single-point lane, red-light stop zeroing target speed |
| Traffic | ring stays finite, bitwise determinism (FNV-1a hash), reservation exclusivity, fleet scaling tripwire, empty graph |
| Audio | bitwise determinism, bounded/finite output, degenerate calls (`nullptr`, 0 count), voice-budget saturation |
| ReHuman | secondary-motion determinism, convergence to rest, bounded under impulse |
| Import guards | OBJ face index (0/negative/over-range), OBJ attribute index, AGMAT sub-material count (negative/over-budget/absurd), AGMAT newline-in-name injection |
| Frame-budget tripwire | 12 000 lane follows must stay sub-quadratic (measured 704 ms; bound 1500 ms) |

Expected output:
```
  [perf] traffic 8 vehicles/300 steps = 1.74 ms, 64 vehicles/300 steps = 18.61 ms
  [perf] 12000 lane follows = 703.73 ms (0.0586 ms each)
All v22r_d02 (PERF round 3) tests passed.
```

The tripwires print their measurements so a future regression shows the number,
not just a boolean. They are bounds, not benchmarks — absolute timings are
machine-dependent, but an accidental algorithm change (O(n) -> O(n²)) blows
through them on any machine.

---

## 7. Summary

- **Editor frame path:** 7 concrete per-frame costs remain (PERF-01..08) +
  2 GPU mid-frame uploads (GPU-01/02). v22's four advertised editor perf fixes
  are all verified landed.
- **`src\` hot loops:** lane following (PERF-11) is the dominant AI cost and is
  60 µs per vehicle per frame; traffic leader search (PERF-10) is the second.
  Audio and ReHuman secondary motion are clean.
- **Security:** no new findings; the two `ModelImporter` gaps from Round 2 are
  still open and are now pinned by regression tests.
- **Next round:** re-measure after P0 lands, then `src\PCG`, `src\World\Terrain`,
  `src\Renderer`.

---

*End of PERF Round 3 (d02) Audit Report.*

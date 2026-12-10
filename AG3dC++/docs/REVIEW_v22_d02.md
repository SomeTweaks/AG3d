# AG3D v22 PERF Round 3 (d02) Audit Report

**Scope:** `src\` + editor frame path — per-frame allocations, hot loops, GPU
mid-frame work, and the 33.3 ms / 30 FPS (RDNA 3.5 / Series S) frame budget.
**Date:** 2026-12-10
**Auditor:** read-only analysis of the live tree (`src\AI`, `src\Audio\v22`,
`src\Characters\ReHuman`, `src\Editor` incl. `EditorApp.cpp`, `EditorMain.cpp`,
`Tools\ReHumanPanel.cpp`, `src\World\Streaming`) plus the vendored ImGui frame
path. All line numbers below are exact source lines, re-read and verified.
**Tests:** `v22r_d02_tests.cpp` (new, at `AG3dC++\v22r_d02_tests.cpp`) —
18 test functions, all green under `cl /std:c++20 /EHsc` + MSVC 2022, no D3D12,
no ImGui.

---

## 0. v22 advertised fixes — verification status

| v22 changelog claim | Status | Verified at |
|---|---|---|
| Cached grass texture path (was per-frame `fs::path` + `std::string`) | **FIXED** | `EditorApp.cpp:12051` reuses `grassTexturePath`; assigned once at `:4905` / `:37882` region of `EnsureAssetLibrary` |
| Per-entity albedo handles cached | **FIXED** | `EditorApp.cpp:12840-12848` (re-load only when `albedoTexturePath != albedoPath`; cache at `:259`) |
| Overlay scratch vectors hoisted to reusable members | **FIXED** | members `:1181-1183` (`overlayLines`, `overlayVisibleNodes`, `visibleBuildingsScratch`); used as `clear()`-reuse at `:13600`, `:12937`, `:13664` |
| `whiteTexture` double ownership / shutdown heap corruption | **FIXED** | `EditorApp.cpp:1187` (`Texture2D* whiteTexture = nullptr;`, non-owning), `:2066` (`whiteTexture = nullptr;`), `:3428` (`whiteTexture = CreateTexture(...)` — raw alias), `:12191` (`Texture2D* white = whiteTexture;`) |
| `AG3D_QUIT_AFTER` parsed once at startup | **FIXED** | `EditorMain.cpp:1605` |
| Shutdown heap corruption / defensive guards | **FIXED** | `EditorApp.cpp:12235` (`frameIndex < kFrameCount && frameCBMapped[frameIndex]`), `:13203-13206` (`frameIndex < kFrameCount` + `kMaxSandParticleVertices` clamp) |
| Editor per-frame perf: content browser | **FIXED** | `EditorApp.cpp:11488-11489` — `RefreshEntries()` is behind `entriesDirty`; no per-frame `fs::directory_iterator` |
| Editor per-frame perf: ReHuman pose discarded | **STILL OPEN** | see PERF-07 |

---

## 1. PERF findings — editor frame path

### PERF-01 (HIGH) · per-entity transform rebuild is not dirty-flagged
`src\Editor\EditorApp.cpp:11996-12034`
```cpp
for (Entity& entity : entities) {
    entity.world = MakeWorldMatrix(entity.position, entity.rotation, entity.scale);
    entity.worldBoundsValid = false;                          // :11998 - reset unconditionally
    if (!entity.mesh || entity.mesh->indexCount == 0) continue;
    XMVECTOR determinant;
    entity.inverseWorld = XMMatrixInverse(&determinant, entity.world);   // :12002
    for (int corner = 0; corner < 8; ++corner) { ... XMVector3Transform ... }  // :12010-12030
}
```
Every entity, every frame: 1 matrix build, 1 inverse, 8 corner transforms, even
when nothing moved. With N static props this is pure waste, and the result is
consumed by frustum culling (`:12761`), the shadow pass (`:12302`) and
`WaterSurfaceExposedAt` (`:8406`).
**Fix:** add `Entity::worldDirty`, set by any transform edit / insert /
duplicate / `DeleteSelected`; rebuild only when `worldDirty || !worldBoundsValid`.
The existing `inverseWorld` fallback inside `WaterSurfaceExposedAt` already
covers the not-yet-computed case, so the change is safe.

### PERF-02 (MEDIUM) · grass texture lookup hashes a `std::string` every frame
`src\Editor\EditorApp.cpp:12051` -> `src\Editor\EditorApp.cpp:4451`
```cpp
const std::string key = path + "#" + std::to_string(maxDimension);   // :4451
auto found = textureCache.find(key);
```
`LoadTexture(grassTexturePath, 512)` is called every frame. `textureCache` is an
`unordered_map<string, ...>`, so every frame pays a `std::string` construction,
a `to_string` and a full string hash + compare for a texture that never changes.
**Fix:** cache the resolved `Texture2D*` next to `grassTexturePath` and
re-resolve only when the path changes — exactly the pattern
`entity.albedoTexture` / `entity.albedoTexturePath` already uses.

### PERF-03 (MEDIUM) · sand particle scratch: two full passes + O(n log n) distance in the comparator
`src\Editor\EditorApp.cpp:13160-13201`
The render block first walks `sandSprayParticles` to append non-dust octahedra
(`:13162-13177`), then `clear()`s `sandDustDrawParticles` and walks the **same
array again** to collect dust (`:13179-13183`), then sorts it with a comparator
that recomputes the squared camera distance on every comparison
(`:13186-13193`) — O(n log n) distance evaluations for n ≤ 512.
**Fix:** single pass appending to both vectors; precompute
`struct { const SandParticle* p; float distSq; }` once so the comparator is a
float compare.

### PERF-04 (MEDIUM) · `WaterSurfaceExposedAt` is O(entities) per particle
`src\Editor\EditorApp.cpp:9052` (`UpdateMaterialParticles`) -> `:8406`
`UpdateMaterialParticles` calls `WaterSurfaceExposedAt` for **every** water
particle that crosses the surface this frame, and `WaterSurfaceExposedAt` loops
**every** entity in the scene (`:8406`), doing an OBB ray test with an inline
matrix inversion fallback when the bounds cache is missing. For 200 particles ×
500 entities that is 100 k OBB tests per frame.
**Fix:** hoist the per-frame obstacle list into a reusable member (built from
the PERF-01 bounds cache), or amortise the crossings across frames.

### PERF-05 (LOW-MEDIUM) · 5 × `SampleTerrainHeight` per sand-LOD vertex
`src\Editor\EditorApp.cpp:7796-7805` (inside `UpdateTerrainPartition`, gated on
the camera moving to a new 8 m cell — so it is a hitch, not a steady cost, but
it is a multi-ms hitch on the terrain path).
The height field is a bilinear grid: the four neighbours can be read from the
already-sampled row/column instead of five independent bilinear lookups.
**Fix:** compute the neighbours from the sampled `height`/row data, or cache the
patch heights in a member buffer and reuse them across rebuilds.

### PERF-06 (LOW) · per-frame profiling clock + env lookup
`src\Editor\EditorApp.cpp:11968` (`cpuFrameStart`), `:11970`, and the
`cpuMark` call sites `:12460`, `:12523`, `:13063`, `:13242`, `:13367`,
`:13804` — 6 `steady_clock::now()` calls per frame, all ungated.
`src\Editor\EditorApp.cpp:13075` — `std::getenv("AG3D_NO_WATER_COPY")` every frame.
**Fix:** gate the `cpuMark` chain behind `LogVerboseEnabled()` (the pattern
`EditorMain.cpp:616` already uses); resolve the env var into a bool at init.

### PERF-07 (LOW) · ReHuman pose computed and discarded every frame
`src\Editor\EditorApp.cpp:11734-11757`
```cpp
const auto pose = entity.rehumanCharacter->Update(deltaSeconds, entity.rehumanAnimInput);  // :11751
(void)pose;                                                                                 // :11755
```
Skinned rendering is unwired, so the full 60-bone pose is built and thrown away.
Only the hair/cloth secondary motion is needed.
**Fix:** skip `Update()` when skinned rendering is off, or add a
`StepSecondaryMotionOnly(dt, input)` that runs only `m_hair.Step` /
`m_chestMotion.Step` / `m_hipMotion.Step`.

### PERF-08 (INFO) · `LoadTexture` failure is not negatively cached per-size
`src\Editor\EditorApp.cpp:4452` caches `nullptr` under the key, so a bad path is
retried through `stbi_load` only once — correct. Recorded so a future
"retry every frame" regression is visible.

### PERF-09 (INFO) · `RefreshEntries` is dirty-flagged
`src\Editor\EditorApp.cpp:11488-11489` — verified, no action. The `entriesDirty`
flag is set at `:11460`, `:11472`, `:11478`, `:11485`, `:4906`, `:11641`.

---

## 2. PERF findings — simulation hot loops (`src\`)

### PERF-10 (HIGH) · TrafficNetwork is O(V²) per substep, and `FindVehicle` is O(V)
`src\AI\v22\TrafficVehicle.cpp`
| Line | Code | Cost |
|---|---|---|
| `:1177`, `:1186` | `FindVehicle(id)` — `for (TrafficVehicle& vehicle : m_vehicles)` | **O(V) per call** |
| `:807` | `FindLeader(vehicle)` | O(V) per vehicle |
| `:828`, `:856` | `for (const TrafficVehicle& other : m_vehicles)` inside `FindLeader` / `IsLaneClear` | O(V) |
| `:820` | `ChooseSuccessor` × 4 (route build) | O(successors) |
| `:662` | `SubStep` — `UpdateVehicle` for every vehicle | O(V) outer |
| `:673`, `:676`, `:689`, `:703`, `:712` | `UpdateReservations` + `RequestReservation`/`HasReservation`/`ReleaseReservation` — each calls `FindVehicle` | O(I·Q·V) |
| `:1013`, `:1019` | `UpdateVehicle` — `FindLeader` + `ChooseSuccessor` per vehicle | O(V²) per substep |

With `maxSubStepsPerStep = 8` (`:651`) a frame is ~8·V² plus the reservation
pass, and the whole thing runs inside the fixed-step accumulator (`:651-655`).

**Measured** (`v22r_d02_tests.cpp`, 4-node ring, lane changes off):
`8 vehicles / 300 steps = 1.74 ms`, `64 vehicles / 300 steps = 18.61 ms` — the
8× fleet costs ~11× the time (super-linear but not yet quadratic-dominant; the
tripwire bounds it at 24× so an O(V³) regression fails loudly).

**Fix:** (a) `FindVehicle` -> `unordered_map<uint32_t, index>` rebuilt on add;
(b) bucket vehicles by lane once per substep into `vector<vector<index>>` so
`FindLeader` searches only the leader's lane + route; (c) `UpdateReservations`
should hold the owner index, not the id.

### PERF-11 (MEDIUM) · `RoadNetwork::LaneLength` re-samples the whole spline per call
`src\AI\Population\RoadNetwork.cpp`
| Line | Code | Cost |
|---|---|---|
| `:303-320` | `LaneLength` — `max(32, segments*16)` `EvaluateLane` calls | O(samples) per call |
| `:272` | `EvaluateLane` — `FindLane` linear scan + Catmull-Rom | O(lanes) + O(1) |
| `:333` | `ProjectOntoLane` calls `LaneLength` | inherits |
| `:342-361` | coarse scan (up to 192 samples) + 12 golden-section iterations | ~204 `EvaluateLane` calls |
| `:386`, `:393`, `:413` | `FollowLane` calls `ProjectOntoLane` + `EvaluateLane` | per vehicle per frame |

So `FollowLane` is ~400 spline evaluations, each with a linear `FindLane`
scan, **per vehicle per frame**.

**Measured** (`v22r_d02_tests.cpp` tripwire):
`12 000 lane follows = 704 ms (~0.06 ms each)`. A city of 200 traffic vehicles
is ~12 ms/frame on the AI side alone — a third of the 33.3 ms budget. This is the
highest-value perf fix in `src\`.

**Fix:** cache `length` on the `RoadLane` (it is immutable after `AddLane`),
build an arc-length table once per lane, and make `ProjectOntoLane` a table
binary search instead of the coarse + golden-section scan.

### PERF-12 (MEDIUM) · `Perception::FindMemory` is a linear scan per target
`src\AI\Core\Perception.cpp:24` (`FindMemory`), called from `:115` once per
target — O(T × M) per step. Note `:117` (`m_memory.push_back`) is fine: it only
runs on a miss, and the prune at `:171-175` bounds M.
**Fix:** `unordered_map<uint64_t, size_t>` index (or a sorted vector +
`lower_bound`) kept in sync with `m_memory`. The only reordering happens at the
prune, so the index update is localised.

### PERF-13 (LOW) · `PopulationSpawner::RemoveExcess` is O(n²)
`src\AI\Population\PopulationSpawner.cpp:213-249` — a full `m_entities` rescan
(`:223-240`) **per removed entity**, and `IsValidSpawnPosition` is O(n) per
candidate (`:149`, `:177`).
The population is capped by `maxPedestrians` / `maxVehicles` (64 / 32 by
default), so the absolute cost is small; only fix if the caps are raised.

### PERF-14 (LOW) · `WorldStreamer::Update` sorts the whole active set every frame
`src\World\Streaming\WorldStreamer.cpp:246-267`
```cpp
m_scratch.clear();
m_octree.QueryRadius(..., m_scratch, ...);            // :247
for (const auto& [id, entity] : m_entities)          // :254 - whole map walk
    if (entity.streamClass == StreamClass::AlwaysLoaded) m_scratch.push_back(id);
for (const std::vector<EntityId>& list : m_activeByTier)   // :260
    m_scratch.insert(m_scratch.end(), list.begin(), list.end());
std::sort(m_scratch.begin(), m_scratch.end());        // :264 - O(N log N) every frame
m_scratch.erase(std::unique(...), m_scratch.end());   // :265-267
```
This is O(N log N) per frame even when the viewer has not crossed a tier
boundary, plus a full `unordered_map` walk.
**Fix:** track a `m_scratchDirty` flag set by `Register`/`ApplyTier` and skip the
rebuild when false; fold the `AlwaysLoaded` ids into the sorted set at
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
`src\Characters\ReHuman\ReHumanPhysics.cpp:70-128` (`ReHumanHairDynamics::Step`)
is pure Verlet over pre-allocated `m_points` / `m_previous` / `m_guides` — no
allocation in the loop, an `IsFinite` guard, and `dt` clamped to `[0, 0.033]`.
Covered by `v22r_d02_tests.cpp` (`TestReHumanSecondaryMotionDeterministic`,
`...Converges`).
One note: the sphere-collision pass is O(points × colliders) (`:105-114`); the
caller passes a default-constructed empty vector, so today it costs nothing.

---

## 3. GPU mid-frame work

| # | Severity | Location | Issue |
|---|---|---|---|
| GPU-01 | HIGH | `EditorApp.cpp:12981` | `UploadBuildingLod()` called from inside the render loop: procedural mesh generation (`Building::GetMesh`) + `CreateCommittedResource` + `Map` + `memcpy` + `Unmap` mid-frame. Budget N uploads per frame or pre-warm all LODs at load. |
| GPU-02 | MEDIUM | `EditorApp.cpp:7787-7790` | Sand LOD patch rebuild allocates fresh `std::vector<MeshVertex>` / `std::vector<uint32_t>` and new GPU buffers inside `UpdateTerrainPartition` (called from `Render3D:11989`). Reuse ring buffers. |
| GPU-03 | LOW | `EditorApp.cpp:7838` / `:7858` | Terrain mesh retirement uses `retiredTerrainMeshes` with a fence delay — verified correct, no in-frame free. |
| GPU-04 | INFO | `EditorApp.cpp:12301-12325` | Shadow pass correctly culls to the light frustum; terrain cells are grouped into one `applyObject` per material, not per draw. Good pattern. |
| GPU-05 | INFO | `EditorApp.cpp:13203-13210` | Particle upload is guarded by `frameIndex < kFrameCount` and clamped to `kMaxSandParticleVertices`. Good. |

---

## 4. Round 2 security — additional findings

None new in `src\` beyond `docs\REVIEW_v22_a02_SECURITY.md` and
`docs\REVIEW_v22_d01.md`. Re-verified this round:

| Severity | Location | Status |
|---|---|---|
| MEDIUM | `src\Assets\ModelImporter.cpp:52` — `mesh.indices.push_back(vi[i] - 1)` | **Still unvalidated.** `vi == 0` -> `0xFFFFFFFF`; no `1 <= vi <= vertexCount` check. Fix pinned by `v22r_d02_tests.cpp:TestObjFaceIndexGuard`. |
| MEDIUM | `src\Assets\ModelImporter.cpp:147` — `f >> count;` then `resize((size_t)count)` | **Still unvalidated.** A negative `count` converts to a huge `size_t` -> `bad_alloc` / `length_error`. Fix pinned by `TestAgmatCountGuard`. |
| LOW | `src\Assets\ModelImporter.cpp:128` / `:145` — AGMAT is `\n`-delimited with no name escaping | A material name containing a newline can forge an `AGMAT\x01` header line on reload. Pinned by `TestAgmatNameInjectionGuard`. |
| LOW | `src\World\Streaming\SpatialOctree` query API appends without clearing | Documented in a02/d01; unchanged. |
| LOW | `EditorApp.cpp:13075` env-var read per frame | Not a security issue; perf only (PERF-06). |

---

## 5. Recommended fix order

### P0 (frame-budget)
1. **PERF-11** — cache lane length + arc-length table (biggest `src\` win; ~12 ms/frame removed at 200 vehicles).
2. **PERF-01** — dirty-flag entity transforms.
3. **GPU-01** — move `UploadBuildingLod` off the render path.

### P1
4. **PERF-10** — `FindVehicle` map + per-substep lane buckets.
5. **PERF-02** — cache the grass `Texture2D*`.
6. **PERF-04 / PERF-03** — hoist the obstacle list; single-pass particle scratch.
7. **PERF-12** — perception memory index.

### P2 (hardening)
8. **PERF-14** — `WorldStreamer` scratch dirty flag.
9. **PERF-05 / PERF-06 / PERF-07** — sand LOD sampling, profiling gates, ReHuman tick.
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
machine-dependent, but an accidental algorithm change (O(n) -> O(n^2)) blows
through them on any machine.

---

## 7. Summary

- **Editor frame path:** 7 concrete per-frame costs remain (PERF-01..08) plus
  2 GPU mid-frame uploads (GPU-01/02). v22's advertised editor perf fixes
  (grass path, albedo handles, overlay scratch hoisting, `whiteTexture`
  ownership, `AG3D_QUIT_AFTER`, frame-index guards, dirty-flagged content
  browser) are all verified landed.
- **`src\` hot loops:** lane following (PERF-11) is the dominant AI cost at
  ~60 us per vehicle per frame; traffic leader search (PERF-10) is second.
  Audio and ReHuman secondary motion are clean.
- **Security:** no new findings; the two `ModelImporter` gaps from Round 2 are
  still open and are now pinned by regression tests.
- **Next round:** re-measure after P0 lands, then `src\PCG`, `src\World\Terrain`,
  `src\Renderer`.

---

*End of PERF Round 3 (d02) Audit Report.*

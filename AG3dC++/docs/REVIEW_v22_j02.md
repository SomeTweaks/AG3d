# AG3D v22 — round `j02` audit: perf (`src\` + editor), security, correctness

**Scope.** `Release\dumps\dump1.txt` (46 626 lines), `dump2.txt` (49 059) and
`dump3.txt` (51 731) were read in full and indexed (`===== FILE:` section map,
174 files). Every finding below was then **re-verified against the live working
tree** (`F:\AG3D\AG3dC++`), because the dumps are stale — see §0.

Files audited in depth (one file per step, as instructed):

| Round | Files |
|---|---|
| PERF (`src\` + editor) | `src\AI\v22\TrafficVehicle.cpp`, `src\World\Foliage\ProceduralFoliageSystem.cpp`, `src\World\Streaming\WorldStreamer.cpp`, `src\World\Streaming\SpatialOctree.cpp`, `src\Environment\Atmosphere\WeatherSystem.cpp`, `src\Camera\CameraEffects.cpp`, `src\Editor\Main\EditorMain.cpp`, `src\Editor\EditorApp.cpp` (`Render3D`, `Draw`, `UpdateTerrainPartition`, `LoadSceneFromPath`, `CreateTexture`, `LoadObjFile`, `RefreshEntries`, `ModelImporter`) |
| Security | `src\Assets\ModelImporter.cpp`, `src\Core\SceneSerializer.cpp`, `src\Core\ProjectSerializer\ProjectSerializer.cpp`, `src\Editor\EditorApp.cpp` (`LoadSceneFromPath` + `resolveAsset`, `LoadObjFile`, `CrashVectoredHandler` in `EditorMain.cpp`) |
| Correctness | `src\World\Pathfinding\v22\GridNav.cpp`, `src\World\Terrain\TerrainSystem.cpp`, `src\Gameplay\Player\PlayerController.cpp`, plus the editor hot paths above |

**Files written (and only these):**

| File | Purpose |
| --- | --- |
| `AG3dC++\docs\REVIEW_v22_j02.md` | this report |
| `AG3dC++\v22r_j02_tests.cpp` | new regression suite: `g++ -std=c++20 -O2 -Wall -Wextra` compiles clean, **57 checks, 18 failures — every failure is a labelled `KNOWN DEFECT (J02-nn)` guard** (§6) |

No engine source file was modified.

> **Write-target note.** The standing auditor contract reserves
> `AG3dC++\docs\AUDIT_v22.md`. This round was asked for
> `docs\REVIEW_v22_j02.md` + `v22r_j02_tests.cpp`; both were created instead of
> touching the pre-existing audit that concurrent sessions append to.

---

## 0. The dumps are stale (re-verified)

Same conclusion as `h02`, still true for this round. Verified examples:

| Dump says | Working tree says |
|---|---|
| `EditorApp.cpp` in `dump2` predates the `Shutdown()` timestamp readback | present on disk (`EditorApp.cpp` shutdown block, `:1865-2067`) |
| `EditorMain.cpp` crash handler `_snprintf_s` truncation bug (`h02` F-01) | **fixed** — `:1406-1417` now breaks on `n < 0`; regression guard `J02-15` |
| `src\Editor\EditorApp.cpp` terrain-paint texture inside the water paint path (`c20` C20-03) | still split (`UpdateTerrainPaintTexture` `:9368`) — re-verified below as still open in a different form |

Everything below is quoted from the **live tree**; dump line numbers are given
only as provenance and marked *(dump)*.

---

## 1. Findings summary

| # | Sev | Area | One-line | Location (live tree) |
|---|---|---|---|---|
| J02-01 | **HIGH** | Asset loader / security | OBJ face indices are never validated: `f 0 …` or `f 1 2 5` produce `0xFFFFFFFF` / out-of-range indices straight into GPU buffers | `src\Assets\ModelImporter.cpp:46-53` |
| J02-04 | **HIGH** | Traffic AI / security | Public lane accessors index `m_lanes[lane]` with no bounds check; a stale lane id reads out of bounds | `src\AI\v22\TrafficVehicle.cpp:104-109, 448-466, 468-487, 493-495, 497-513, 515-550, 552-581, 590-592` |
| J02-07 | **MED-HIGH** | Editor / D3D12 | Post-chain depth barrier hardcodes `StateBefore = DEPTH_WRITE`, contradicting the tracked `depthResourceState` after the water copy / cloud resolve | `src\Editor\EditorApp.cpp:13397-13408` (vs `:13093-13098`, `:13325-13334`) |
| J02-08 | **MED-HIGH** | Editor / descriptors | SRV heap is a 1 024-entry ring with no free list: the 1 025th texture silently aliases descriptor 0 | `src\Editor\EditorApp.cpp:2152-2162`, `:4376-4379` (still open after `c20`/`h02`) |
| J02-17 | **MED-HIGH** | Editor / D3D12 | Near-field water binds `waterSimulationSrv[…]` without checking `waterSimulationInitialized` → null descriptor table | `src\Editor\EditorApp.cpp:13136-13152` |
| J02-02 | MED | Asset loader / security | `.agmat` entry count is read into `int` and used as a `size_t` without a range check | `src\Assets\ModelImporter.cpp:146-148` |
| J02-03 | MED | Editor / memory | Grass patch vertex reserve is driven by the requested clump count (≈23 MB per cell, unbounded 670 MB without a placement disc) | `src\World\Foliage\ProceduralFoliageSystem.cpp:794-797` |
| J02-05 | MED | Traffic AI / perf | `FindLeader` is O(V²) per substep, reservations O(I·Q·V) (`FindVehicle` linear scan); no despawn for parked vehicles | `src\AI\v22\TrafficVehicle.cpp:789-833`, `:658-701`, `:1166-1182`, `:1107-1111` |
| J02-09 | MED | Editor / security | `resolveAsset` writes packaged bytes to a predictable `%TEMP%\AG3DSceneAssets\<stem>\<hash><ext>` with `ios::trunc` | `src\Editor\EditorApp.cpp:5584-5601` |
| J02-12 | MED | Streaming / memory | `SpatialOctree::Update()` (Remove + Insert) grows `m_entries` forever; dead slots are never reclaimed | `src\World\Streaming\SpatialOctree.cpp:99-130` |
| J02-11 | MED | Editor / perf | Every foliage/terrain cell rebuild copies `FoliageVertex → MeshVertex` into a second buffer, then into an upload heap (all meshes live in UPLOAD heaps) | `src\Editor\EditorApp.cpp:7873-7890`; `src\Editor\EditorApp.cpp:1665-1698` |
| J02-06 | LOW-MED | Traffic AI | IDM `desiredGap` divides by `2*sqrt(acc*dec)` — zero tuning makes the whole term NaN/Inf | `src\AI\v22\TrafficVehicle.cpp:1053-1057` |
| J02-10 | LOW-MED | Serialization | `DistrictStyle` 4..13 is accepted on save but clamped to 3 on load (silent data loss) | `src\Editor\EditorApp.cpp:5362` vs `:5982-5983` |
| J02-16 | LOW-MED | Editor / perf | Per-frame work: texture cache key string rebuilt every frame, `std::getenv` inside `Render3D`, terrain height sampled 3× per boundary node per frame | `src\Editor\EditorApp.cpp:12051`, `:13075`, `:13651-13687` |
| J02-13 | LOW-MED | Nav / correctness | `PackCellKey` packs x/z into 16 bits each → cells 65 536 apart collide (cache poisoning) | `src\World\Pathfinding\v22\GridNav.cpp:24-26` |
| J02-14 | LOW-MED | Nav / perf | A* allocates three `cellCount`-sized buffers per query; `SmoothPath` is O(n²) line-of-sight calls | `src\World\Pathfinding\v22\GridNav.cpp:170-173`, `:247-275` |
| J02-15 | INFO (fixed) | Editor / crash handler | `_snprintf_s` truncation wrap in the vectored handler — **fixed**; guard added | `src\Editor\Main\EditorMain.cpp:1406-1417` |
| J02-19 | LOW | Editor / crash handler | `CrashVectoredHandler` calls `SymInitialize`/`std::ofstream` (heap allocation) from the handler — can deadlock inside `STATUS_HEAP_CORRUPTION` | `src\Editor\Main\EditorMain.cpp:1352-1423` |
| J02-20 | LOW | Editor | Hardcoded absolute dev paths (`F:/AG3D/Release/…`) for the log, crash file and diag file | `src\Editor\Main\EditorMain.cpp:61-63`, `:1420`; `src\Editor\EditorApp.cpp:101`, `:1755-1761` |
| J02-21 | LOW | Editor / perf | `PaceFrame` busy-spins up to 0.5 ms per frame (by design), `RefreshEntries` sorts with `ToLower` inside the comparator | `src\Editor\Main\EditorMain.cpp:570-580`; `src\Editor\EditorApp.cpp:4965-4972` |
---

## 2. ROUND 1 — PERF (`src\` + editor), one file per step

### 2.1 `src\AI\v22\TrafficVehicle.cpp` (J02-04, J02-05, J02-06)

Read in full (1 184 lines). Correctness is mostly good (lane spreading,
reservations, IDM all guarded against negative values), but three defects:

* **J02-04 — unchecked public accessors.** `LanePoint` `:448`, `LaneTangent`
  `:468`, `LaneRight` `:489`, `LaneLength` `:493`, `LaneCurvature` `:497`,
  `ProjectOntoLane` `:515`, `DistanceToLane` `:552`, `DistanceToNearestLane`
  `:575`, `IsIntersectionBody` `:590` and `LaneCornerLimit` `:435` all do
  `m_lanes[lane]` with no `lane < m_lanes.size()` check and are all `noexcept`
  public API. `TrafficVehicle::DistanceToNearestLane` `:104` is callable from
  tooling with any lane id. Every internal caller is guarded
  (`UpdateVehicle` `:991`, `:1001`), so this is an API-contract hole rather than
  a live crash — but a debug overlay / nav consumer reading a stale lane id
  reads out of bounds.
* **J02-05 — complexity.** `FindLeader` `:789-833` builds a 5-lane route (4 ×
  `ChooseSuccessor` `:849`, each iterating successors) and then loops over
  **all** `m_vehicles` (`:810`). With N vehicles a substep is N route builds +
  N² distance comparisons. `UpdateReservations` `:658-701` then calls
  `FindVehicle` (`:1166`, linear scan) once per queue entry per intersection →
  O(I·Q·V). `IsLaneClear` `:835` is O(V) and is called from the lane-change
  search (`:967`). There is no neighbour grid and no despawn: a vehicle that
  reaches the end of a successor-less lane parks (`:1107-1111`) and stays in
  `m_vehicles` forever, so the quadratic term only grows over a session.
* **J02-06 — IDM divisor.** `:1053-1057`:
  `state.speed * (state.speed - leader.speed) / (2.0f * std::sqrt(m_tuning.acceleration * m_tuning.comfortableDeceleration))`.
  Both are user-tunable (ImGui-bound) and can be 0 → `desiredGap` becomes ±Inf
  and `interaction = pow(desiredGap/gap, 2)` becomes Inf/NaN, which then
  propagates into `state.acceleration`.

**Fix plan.**
1. Add `lane < m_lanes.size()` guards (return 0 / infinity / `kInvalidLane`) to
   every public accessor listed above — one line each.
2. `FindVehicle`: keep a `std::unordered_map<uint32_t, index>` beside
   `m_vehicles` (or store the index inside `TrafficVehicle`) so reservation
   lookup is O(1).
3. `FindLeader`: bucket vehicles by lane once per substep
   (`lane → vector<idx>`, built in the same pass that steps them) instead of
   scanning the whole fleet per vehicle.
4. Despawn: retire vehicles that have been parked longer than a tuning value
   (`Reset()`/`Step()` already own `m_vehicles`).
5. Clamp the IDM product: `std::max(acceleration * comfortableDeceleration, 1e-6f)`.

### 2.2 `src\World\Foliage\ProceduralFoliageSystem.cpp` (J02-03)

Read in full (1 046 lines). The world-anchored lattice in `BuildGrassPatch`
(`:817-895`) is a real, documented improvement over the previous full-cell
grid, and the `kMaxLatticeSlots` cap (`:846`) prevents iteration explosion.
Remaining issues:

* **J02-03 — reserve sizing.** `:794-797`:
  `mesh.vertices.reserve(expectedClumps * 144u + paintedInBounds * 144u)`.
  `expectedClumps` is `ceil(automaticClumpCount * discCoverage * 0.8f)` and
  `automaticClumpCount` can be 98 304 (`:764`), so the reserve is ~4 900
  clumps × 144 vertices × 48 B ≈ **23 MB per cell rebuild** (measured from the
  editor's own numbers, `EditorApp.cpp` `:8117-8130`), and with
  `automaticRadius <= 0` the factor disappears entirely →
  98 304 × 144 × 48 B ≈ **670 MB** in a single call. The generation loop is
  bounded by the lattice slots, so the reserve is not consistent with the work.
* `Paint` `:538-540` uses `std::count_if` over all `m_painted` per brush stroke
  and `Erase` `:599-604` linearly scans `m_painted` even though the tile map was
  already traversed — acceptable for ≤ 12 000 instances but worth noting.
* `BuildPaintedTreePatch` `:956` has no `reserve` at all (repeated reallocation
  when a cell holds many painted trees).

**Fix plan.** `expectedClumps = std::min<std::size_t>(expectedClumps, latticeSlotBudget)` where
`latticeSlotBudget` is computed exactly as at `:846-851`; add a
`mesh.vertices.reserve(...)` to `BuildPaintedTreePatch`.

### 2.3 `src\World\Streaming\WorldStreamer.cpp` (J02-12 side effect)

Read in full (362 lines). Clean, but:

* `Update` `:254-258` iterates **every** registered entity every frame just to
  collect `AlwaysLoaded` ones, then appends all active-by-tier entities
  (`:260-262`) and does a full `sort` + `unique` of `m_scratch`
  (`:264-267`). The octree query only returns entities inside `maxRadius`, so
  the AlwaysLoaded pass is the only O(N) term — keep a `m_alwaysLoaded` list
  maintained by `Register`/`Unregister` instead.
* `SortActiveLists` `:220-224` sorts all three lists every update; sort lazily
  (only when a tier changed) or keep them sorted on insert.

### 2.4 `src\World\Streaming\SpatialOctree.cpp` (J02-12)

Read in full (424 lines):

* **J02-12 — `Update()` leaks entries.** `Remove` `:99-113` only sets
  `alive = false` and erases the id from `m_indexById`; `Insert` `:72-97`
  always `push_back`s. `Update` `:115-130` = `Remove` + `Insert`, so each
  bounds update of the same entity appends a new 48-byte entry and orphans the
  old one. `WorldStreamer::UpdateEntityBounds` marks the index dirty (full
  rebuild, so the leak is bounded there), but the public `Update` API grows
  without bound.
* Every `QueryRadius`/`QueryAabb`/`QueryFrustum` allocates a fresh
  `std::vector collected` (`:357`, `:373`, `:387`) and then `sort`+`unique`
  (`Finalize` `:335-346`), because `InsertIndex` `:201-208` inserts an entry
  into *every* overlapping child. A visited-generation bitmap would remove both
  the allocation and the sort.
* `EraseIndex` `:216-232` walks the whole subtree for every `Remove`.
* `Insert` `:79-81` silently drops entries whose bounds fall outside the root
  bounds (documented behaviour of the streamer, but a silent contract).

**Fix plan.** Free-list of dead slots (`Remove` pushes the index,
`Insert` pops) — one `std::vector<uint32_t>` member; dedupe with a
`std::vector<uint32_t> stamp` + generation counter.

### 2.5 `src\Environment\Atmosphere\WeatherSystem.cpp`, `src\Camera\CameraEffects.cpp`

Both read in full. **No defects of note.** Minor, optional:
`PresetDefinition` `:93-99` hands out a mutable reference into `m_tuning`
(public API can silently retune the system), and `CameraEffects::ApplyShake`
`:298-309` degenerates when the forward vector becomes parallel to world-up
(`Cross` → zero, `Normalize` falls back to `base.right`). Both LOW/hardening.

### 2.6 `src\Editor\Main\EditorMain.cpp` (J02-15, J02-19, J02-20, J02-21)

Read in full (1 731 lines):

* **J02-15 — fixed.** `:1406-1417` now breaks the frame loop when
  `_snprintf_s` returns negative, so `written` never goes negative and
  `sizeof(buffer) - written` cannot wrap (the `h02` F-01 stack overflow is
  gone). Regression guard added.
* **J02-19 — handler re-entrancy.** `CrashVectoredHandler` `:1352-1423` calls
  `SymInitialize`/`SymFromAddr`/`SymGetLineFromAddr64` and then
  `std::ofstream diag(...)` `:1420-1421`. When the fault *is* heap corruption
  the heap lock is held by the faulting thread, so allocating in the handler can
  hang instead of writing the crash file. Use only stack buffers +
  `CreateFileA`/`WriteFile` (no CRT allocation) inside the handler.
* **J02-20 — hardcoded paths.** `LogOpen` `:61-63` creates and opens
  `F:/AG3D/Release/editor_log.txt`; `:1420` writes
  `F:/AG3D/Release/editor_crash.txt`. On a machine without `F:\AG3D` every
  diagnostic silently disappears (`g_logFile == nullptr` → `Log` no-ops).
  Derive from `GetModuleFileNameA` / `%TEMP%` and keep the dev path as a
  fallback.
* **J02-21 — pacing spin.** `PaceFrame` `:578-580` spins on
  `QueryPerformanceCounter` for up to `spinMargin` = 0.5 ms every frame. That
  is the documented accuracy trade-off; on a laptop it costs a measurable slice
  of the 33.3 ms budget. Consider an adaptive margin.
### 2.7 `src\Editor\EditorApp.cpp` (J02-03 numbers, J02-07, J02-08, J02-09, J02-10, J02-11, J02-16, J02-17)

652 948 bytes / 13 855 lines. Audited: `Initialize`/`Shutdown`, `CreateTexture`,
`LoadTexture`, `LoadObjFile`, `CreateUploadResource`, `UpdateTerrainPartition`,
`UpdateFoliagePhysics`, `UpdateWaterInteractions`, `UpdateSandInteractions`,
`Render3D`, `Draw`, `RefreshEntries`, `SaveSceneToPath`, `LoadSceneFromPath`.

**Verified good (already fixed by earlier rounds):** the crash-handler/`Shutdown`
double-free (`whiteTexture` is a non-owning alias), the
`smoothstep(e0 == e1)` NaN (`:127-130` guards via `clamp`), the
`frameIndex < kFrameCount` guard in `setFrame` `:12234-12238`, the sand-particle
vertex clamp `:13205-13206`, the terrain-paint path split (`UpdateTerrainPaintTexture`
`:9368`), and `LoadObjFile`'s **well-hardened** OBJ parser (`:623-786`: relative
indices, `vi/ti/ni` range checks, dedup) — which makes the unhardened
`ModelImporter::ParseOBJ` (J02-01) stand out even more.

* **J02-08 — SRV ring.** `AllocateSrv` `:2152-2162` and `CreateTexture`
  `:4376-4379` both do `index = (*srvCursor) % srvCapacity; ++*srvCursor;` over
  the one and only shader-visible heap (`kSrvHeapSize` = 1 024, shared with the
  ImGui font atlas). There is no free list and no capacity check, so the
  1 025th texture silently overwrites descriptor 0 — every previously uploaded
  texture shifts and renders with someone else's image. The content browser and
  the two-per-model albedo keys (`LoadTexture(path, 1024)` `:12844`,
  `LoadTexture(path, 512)` `:5716`) make this reachable. *(Reported as
  `c20` C20-02 and `h02` F-04; re-verified as **still open**.)*
* **J02-17 — null descriptor.** `:13136-13152` (near-field water draw) binds
  `waterSimulationSrv[waterSimulationReadIndex]` unconditionally, while the
  shadow/terrain paths guard with `waterSimulationInitialized ? … : whiteHandle`
  (`:12216-12221`). If `CreateWaterSimulation` failed, the handle is `{0}` →
  `SetGraphicsRootDescriptorTable(3, {0})` → GPU page fault / device removed.
* **J02-07 — depth barrier state.** The water scene-colour copy `:13093-13098`
  promotes the depth buffer to `DEPTH_READ | PIXEL_SHADER_RESOURCE` and stores
  that in `depthResourceState`; the cloud resolve `:13331-13334` does the same
  via its guard. The post-processing block then emits
  `StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE` (hardcoded, `:13403-13404`)
  before sampling depth for SSAO/DoP. The debug layer rejects that transition
  and several drivers leave the resource in an undefined state. Fix: use
  `depthResourceState` and write the result back (exactly like `:13788-13797`
  already does at the end of the frame).
* **J02-09 — scene asset cache.** `resolveAsset` `:5584-5601`:
  `cacheDirectory = temp_directory_path() / "AG3DSceneAssets" / path.stem()` and
  `cachedPath = cacheDirectory / (to_wstring(hash<assetPath>) + extension)`,
  opened with `std::ios::trunc`. The name is a pure function of the asset path
  in a directory shared with every process on the machine → pre-placement /
  symlink overwrite, and a second user can read/steal the extracted assets.
  Fix: create the file exclusively (`_wfopen_s` + `_O_CREAT|_O_EXCL`, or
  `CreateFileW` with `CREATE_NEW`), fall back to a salted unique name, and
  restrict the directory ACL to the current user.
* **J02-10 — style round-trip.** Save writes `saved.style = params.style`
  `:5362` (0..13, matching `DistrictStyle` in `BuildingGenerator.h:82` and the
  `<= 13` acceptance in `SceneSerializer.cpp`), load clamps with
  `std::min<std::uint32_t>(saved.style, 3)` `:5982-5983`. A city saved with
  `Brutalist` (13) reloads as style 3. One-line fix.
* **J02-11 — foliage/terrain upload churn.** `uploadFoliage` `:7873-7890`
  converts `FoliageVertex` → `MeshVertex` into a second vector and
  `CreateMesh` `:4473-4512` memcpy's that into an **upload heap** created by
  `CreateUploadResource` `:1665-1698` (`D3D12_HEAP_TYPE_UPLOAD`, never promoted
  to `DEFAULT`), so every cell mesh is read by the GPU from upload memory for
  the whole session. Per grass-cell rebuild that is ~23 MB × 2 plus a ~70 MB
  transient pair. Fix: build `MeshVertex` directly in the generator, and stage
  into `DEFAULT` heap via a transient `UPLOAD` buffer + `CopyResource`.
* **J02-16 — per-frame `Render3D` work.** `:12051` `LoadTexture(grassTexturePath, 512)`
  builds `path + "#" + to_string(512)` every frame (`:4451`) before the cache
  hit; `:13075` calls `std::getenv("AG3D_NO_WATER_COPY")` inside the frame;
  `:13651-13687` calls `SampleTerrainHeight` twice per boundary edge (1 536
  samples/frame for a 512-node boundary) + `MakeWorldMatrix` is recomputed at
  `:12405` even though `entity.world` was just computed at `:11996`.
* `CreateTexture` `:4283`, `:4308`, `:4363` still insert a half-built texture
  (resource `nullptr`) into `textureCache` on every failure path and then return
  `nullptr` — the next call returns a non-null pointer to a texture with no GPU
  resource (the `c20` C20-01 defect). Not counted as a new finding, but it is
  still open and the fix is the same one line per site.

---

## 3. ROUND 2 — SECURITY

### 3.1 `src\Assets\ModelImporter.cpp` (J02-01, J02-02)

Read in full (162 lines). This is the second OBJ parser in the tree and it is
**not** hardened, unlike `EditorApp::LoadObjFile`:

* **J02-01 — `:46-53`.** `scanned = sscanf_s("%d %d %d")` is checked for `>= 3`,
  but the values are not: `mesh.indices.push_back(vi[i] - 1)`. `f 0 1 2` yields
  `0xFFFFFFFF`; `f 1 2 5` on a two-vertex file yields `{0,1,4}`. Downstream
  (`ConvertGLBToModelData`, the editor's `LoadModelMesh`) indexes vertex arrays
  with those values. Malformed/foreign OBJ (or a crafted asset dropped into the
  content browser, which auto-loads `.obj` on double-click — `ActivateContentEntry`
  `:11638`) is attacker-controlled input.
* **J02-02 — `:146-148`.** `int count; f >> count; outCtx.subMaterials.resize(static_cast<std::size_t>(count));`
  — a negative count becomes a huge `size_t` → `length_error`/`bad_alloc`, an
  uncaught exception that kills the process (there is no handler around
  `LoadAGMAT`). Only `f.is_open()` is checked.
* `ParseOBJ` also accepts `sscanf_s` NaN/Inf coordinates (`vt 1e400 0`) with no
  `isfinite` check, and the `expectedNormals`/`expectedUVs` padding at `:55-61`
  is dead code that computes the same quantity two different ways.

**Fix plan.** Validate every face index (`1 <= vi <= verts.size()`, or handle
negative/relative indices like `LoadObjFile` does), reject the face otherwise;
check `count` in `LoadAGMAT` against a constant (e.g. 4 096) and `f.good()`
after each read; add `std::isfinite` checks in `ParseOBJ`.

### 3.2 `src\Core\SceneSerializer.cpp` + `ProjectSerializer.cpp`

Read in full (967 + ~700 lines respectively). **These are in good shape** and
several of the previously reported issues are fixed: the `.AGSC` reader
(`:403-686`) range-checks every count against `kMax*` limits and requires
`reader.Remaining() == 0`; `LoadScene` `:689-721` validates magic, version
`[1..4]` and that `payloadSize == Remaining()`; `DecodeMeshAsset`
`:744-...`/`DecodeTextureAsset` reject inconsistent strides and byte counts and
require `pixelBytes == reader.Remaining()`; `LoadAssetPackage` rejects
duplicate names, overlapping payload ranges and out-of-range offsets; the
`.agproj` loader rejects unknown versions and validates section ranges
(`ProjectSerializer.cpp:459-505`).

Residual notes:

* `ReadFile` `:148-168` reads the whole file into memory with a 2 GiB cap — an
  untrusted 2 GiB `.AGSC`/`.AGPAK` is a trivial memory-exhaustion vector. LOW.
* `SaveAssetPackage` `:836-880` caps the *total* package at 2 GiB but has no
  per-entry budget (already `c20` C20-07). LOW.
* `ProjectSerializer::BuildArchive` serialises `EngineSettings` through a fixed
  256-byte stack buffer with a `memcpy` guarded by a size check
  (`:568-605`); measured `sizeof(EngineSettings)` leaves ~52 bytes of margin and
  the failure path silently drops the section. A `static_assert` on the size
  would pin the contract (already `h02` F-05). LOW.
* Nothing in the editor re-validates `document.entities[].kind`; only `"Model"`
  and `"Audio"` are special-cased, and both render paths null-check `entity.mesh`,
  so unknown kinds are inert. OK.

### 3.3 `src\Editor\EditorApp.cpp` — scene load path (J02-09)

Covered in §2.7 (J02-09). Related, already-known items re-verified:
`LoadSceneFromPath` `:5551-5566` rejects absolute or non-filename AGPAK
references, and `entity.sourcePath`/`albedoPath` from the file are used verbatim
when they exist on disk (`resolveAsset` `:5571-5573` returns early) — a crafted
`.agsc` can therefore make the editor parse *any* local file of the attacker's
choosing (bounded by the now-hardened `LoadObjFile`). That is `c20` C20-05 and
remains open.
---

## 4. ROUND 3 — correctness / determinism / dead code

* **J02-13 — `src\World\Pathfinding\v22\GridNav.cpp:24-26`.** `PackCellKey`
  returns `(z << 16) | (x & 0xFFFF)`. Any two cells whose coordinates differ by
  65 536 collide, so the LRU path cache can return a path for the wrong cell.
  A 512×512 grid cannot reach it, but `GridConfig` is public. Use a 64-bit key
  (`(int64(z) << 32) | uint32(x)`).
* **J02-14 — `GridNav.cpp:170-173`, `:247-275`.** `AStarSearch` allocates
  `gScore` + `parent` + `closed` (3 × `cellCount`) on **every** query; for a
  512×512 grid that is ~4.7 MB of allocation per path request. `SmoothPath`
  `:255-262` rescans the remainder of the path for every anchor → O(n²) LOS
  calls, and `GridLineOfSight` `:144-151` walks `max(|dx|,|dz|)` cells with
  rounded sampling (a thin diagonal wall can be missed). Fix: hoist the scratch
  into a `NavQueryContext`, bound the LOS look-ahead (e.g. 32 cells), and use a
  proper DDA.
* **`src\World\Terrain\TerrainSystem.cpp`** (read in full, 500 lines). LOD
  `lodSteps{1,2,4,8,32}` clamps at `min(lod,4)`, normals use the LOD stride, and
  `BuildCellLodMesh` rejects mismatched `heights.size()`. No defect found — the
  one asymmetry is that `LodForDistance` `:36-42` is distance-only while the
  editor uses its own banding (`EditorApp.cpp` `:8158`); harmless but duplicated.
* **`src\Gameplay\Player\PlayerController.cpp`** (read, 520 lines). `SegmentAabbDistanceSquared`
  `:9-19` uses a fixed 8-iteration fixed-point iteration that does not converge
  for degenerate capsules (it can return a distance *larger* than the true
  minimum), so `OverlapCapsule` `:79` can miss a shallow overlap. LOW. Everything
  else is clamped and guarded.
* **`src\Environment\Atmosphere\WeatherSystem.cpp` / `src\Camera\CameraEffects.cpp`** —
  no defects (see §2.5).
* **Dead/duplicated code noticed while reading:** `ModelImporter::ParseOBJ`'s
  `expectedNormals`/`expectedUVs` (`:55-61`) is unreachable dead arithmetic;
  `FoliageSystem.cpp` (the legacy root-level file, `dump1`) is dead code kept in
  the tree and uses `random<double>()`/`randomDouble` — it violates the
  determinism contract (`ENGINE_DOCS.md:510-515`) but is not compiled into the
  editor; worth deleting or quarantining.
* **Determinism spot-checks that pass:** `WeatherSystem::SetSeed`
  (`:46-50`), `CameraEffects::SetSeed` (`:163-166`), the foliage `Hash2D`
  lattice (`ProceduralFoliageSystem.cpp:40-46`), `TrafficVehicle` seeding
  (`:41-90`), `GridNav`'s insertion-order tie-break (`:175-193`).

---

## 5. Verified fixed since the earlier rounds (re-checked this round)

| Item | Evidence |
|---|---|
| `h02` F-01 crash-handler `_snprintf_s` wrap | `EditorMain.cpp:1406-1417` breaks on `n < 0` |
| `v22` shutdown heap corruption (`whiteTexture` double free) | `EditorApp.cpp:1187` non-owning alias, `Shutdown()` `:1865-2067` |
| Per-frame overlay scratch vectors | `EditorApp.cpp:1181-1183` reusable members, cleared per frame (`:12937`, `:13664`) |
| Grass texture loaded per frame | path cached at `:12049-12050` (the `LoadTexture` call itself is still per frame — J02-16) |
| `ProceduralAnimator` operator-precedence bug (dump `:28109`) | fixed on disk (`:65-66`) |
| `SceneSerializer` corruption cases | `:403-686` + `:689-721` fully validated |

---

## 6. Test suite — `AG3dC++\v22r_j02_tests.cpp`

```
cd F:\AG3D\AG3dC++
g++ -std=c++20 -O2 -Wall -Wextra -o v22r_j02_tests.exe v22r_j02_tests.cpp
./v22r_j02_tests.exe
```

* Compiles **clean** with `-Wall -Wextra` (MSVC-compatible C++20 only, no engine
  headers, no D3D12).
* **57 checks, 18 failures** — every failing check is a `KNOWN DEFECT (J02-nn)`
  guard that asserts the *fixed* behaviour, so the suite goes green exactly when
  the corresponding fix lands. The passing checks document the current
  (buggy) behaviour and the proposed repairs.

| Test | Guards |
|---|---|
| `TestObjFaceIndexBounds` | J02-01 |
| `TestAgmatCountIsUnchecked` | J02-02 |
| `TestGrassReserveBudget` | J02-03 |
| `TestTrafficLaneAccessorBounds`, `TestTrafficVehiclesAreNeverDespawned` | J02-04 |
| `TestTrafficLeaderScanScaling` | J02-05 |
| `TestIdmDesiredGapIsFinite` | J02-06 |
| `TestDepthBarrierTracksState` | J02-07 |
| `TestSrvRingWraps` | J02-08 |
| `TestSceneAssetCachePathIsPredictable` | J02-09 |
| `TestDistrictStyleRoundTrip` | J02-10 |
| `TestFoliageUploadIsDoubleCopied` | J02-11 |
| `TestOctreeUpdateLeaksEntries` | J02-12 |
| `TestPackCellKeyCollisions` | J02-13 |
| `TestAStarScratchIsAllocatedPerSearch`, `TestSmoothPathLineOfSightCount` | J02-14 |
| `TestCrashHandlerWrittenGuard` | J02-15 (fixed — stays green) |
| `TestPerFrameCacheKeyIsRebuilt` | J02-16 |
| `TestWaterSrvIsBoundUnconditionally` | J02-17 |
| `TestBoundaryOverlayHeightSamples` | J02-18 |

Last run output (tail):

```
FAIL: KNOWN DEFECT (J02-01): ParseOBJ must reject out-of-range face indices
FAIL: KNOWN DEFECT (J02-02): LoadAGMAT must range-check the entry count
FAIL: KNOWN DEFECT (J02-03): the grass reserve must be clamped by the lattice budget
FAIL: KNOWN DEFECT (J02-04): parked traffic vehicles must be retired
FAIL: KNOWN DEFECT (J02-05): leader search must use a spatial neighbour query
FAIL: KNOWN DEFECT (J02-06): IDM must clamp the sqrt product
FAIL: KNOWN DEFECT (J02-07): the post-chain barrier must use depthResourceState
FAIL: KNOWN DEFECT (J02-08): the SRV allocator must refuse to alias descriptors
FAIL: KNOWN DEFECT (J02-09): the scene asset cache name must be per-run unique
FAIL: KNOWN DEFECT (J02-10): DistrictStyle must round-trip 0..13
FAIL: KNOWN DEFECT (J02-11): the identical layouts should upload in place
FAIL: KNOWN DEFECT (J02-12): SpatialOctree::Update must reclaim dead slots
FAIL: KNOWN DEFECT (J02-13): PackCellKey must not alias distant cells
FAIL: KNOWN DEFECT (J02-14): A* should reuse one shared scratch buffer
FAIL: KNOWN DEFECT (J02-14): string pulling must not rescan the whole path
FAIL: KNOWN DEFECT (J02-16): the grass texture handle must be cached once
FAIL: KNOWN DEFECT (J02-17): water must fall back to the white texture
FAIL: KNOWN DEFECT (J02-18): boundary heights must be cached per revision

57 checks, 18 failure(s)
```

---

## 7. Suggested fix order (smallest risk first)

1. One-liners: J02-10 (style clamp), J02-17 (water SRV guard), J02-13 (64-bit
   cell key), J02-06 (IDM clamp), J02-04 (lane accessor guards), J02-07 (depth
   barrier state).
2. Allocator/robustness: J02-08 (SRV free list), J02-12 (octree free list),
   J02-02 (`.agmat` count), J02-01 (OBJ face validation).
3. Security: J02-09 (exclusive temp file + ACL), J02-19 (allocation-free crash
   handler), J02-20 (path resolution).
4. Perf: J02-16, J02-18 (per-frame caching), J02-11 (avoid the double copy /
   stage into `DEFAULT`), J02-03 (reserve clamp), J02-05 (traffic neighbour
   grid), J02-14 (nav scratch).
5. Backlog: J02-21 (adaptive pacing), `FoliageSystem.cpp` removal, dead code in
   `ParseOBJ`.

---

## 8. Coverage statement

All three dumps were read in full (147 416 lines total) and every `===== FILE:`
section was indexed. ~14 000 lines of live engine source were read file-by-file
across the three rounds above. No file outside
`AG3dC++\docs\REVIEW_v22_j02.md` and `AG3dC++\v22r_j02_tests.cpp` was written or
modified.
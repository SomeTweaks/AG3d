# AG3D v22 review — round f02

Auditor: AG3D audit agent (read-only; this document and `v22r_f02_tests.cpp` are the only files written).
Baseline: `docs/AUDIT_v22.md` (crash root-cause S1 + security addendum F-01..F-18) and `docs/TESTS_v22.md`.
Method: read `F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt` (~146k lines combined), enumerated the
complete file index of all three dumps (64 / 80 / 141 file sections), then audited `src\` + the editor
one file per step. Every previously-open item from the baseline audit was re-verified against the current
tree by direct read plus targeted grep. Coverage note: the Dear ImGui vendor sections, the `Website\`
HTML and the `docs\` markdown in the dumps were index-mapped and spot-checked rather than read
line-by-line; they carry no engine logic.

## Status of the previous audit (verified today)

| Baseline item | Status |
| --- | --- |
| S1 `whiteTexture` double ownership (`0xC0000374`) | **CLOSED** — `EditorApp.cpp:1187` `Texture2D* whiteTexture = nullptr;`, `:2066`/`:3428-3429` assign the cache-owned raw pointer, Shutdown no longer resets it (`:12191`). |
| S2 mip-upload footprint bounds | **OPEN** — see S-06. |
| S3 packed-texture size before `DownscaleRgba` | **OPEN** — see S-06. |
| ProjectSerializer `TODO` (nine sections) | **CLOSED** — v2 section table, ten typed sections (`ProjectSerializer.cpp:32925-33224` in dump3), legacy v1 retained, corrupt ranges rejected. |
| Perf §4.1 (per-entity matrices/AABB) | **CLOSED** — `Entity::world`/`inverseWorld` cached, refreshed once per frame (`EditorApp.cpp:11996-11999`). |
| Perf §4.2 (grass texture path per frame) | **CLOSED** — `Entity::albedoTexture` handle cache (`EditorApp.cpp:258-259`). |
| Perf §4.3 (three scratch vectors per frame) | **CLOSED** — hoisted to `Impl` members (`EditorApp.cpp:1181-1183`, `:12937-12938`). |
| Perf §4.8 (`getenv` per frame in the main loop) | **CLOSED** — `EditorMain.cpp:1603-1613` parses `AG3D_QUIT_AFTER` once. **But a new per-frame `getenv` exists** — P-01. |
| Determinism (no `rand()`/time in `src\`) | **VERIFIED GOOD** — grep over `src\`: no `rand`/`srand`/`random_device`/`mt19937`/`time()`; wall-clock only in the editor/UI layer. |

## ROUND 6 — PERF, `src\` + editor (one file per step)

- `src\Editor\EditorApp.cpp`
  - **P-01 (NEW, High, regression)** `:13075` — `std::getenv("AG3D_NO_WATER_COPY")` is evaluated **every frame** inside `Render3D()` (the `useWaterSceneColor` expression). This is exactly the class of defect the v22 changelog claims to have removed; `EditorMain.cpp:1603-1613` is the correct pattern. Fix: read the flag once in `Initialize()` into an `Impl` bool and test that at `:13075`.
  - **P-02** `:10873` — `std::getenv("AG3D_RAYTEST")` in the per-frame `Draw()` UI path (same class, lower cost).
  - **P-03** `:12980-12981` — `UploadBuildingLod()` (procedural generation + `CreateCommittedResource`, `:6209-6256`) is called from inside the render loop on LOD change: one mid-frame GPU-buffer creation per newly visible building LOD. Fix: pre-warm LOD0..2 when a building is (re)generated/impacted, or budget N uploads per frame outside the draw path.
  - **P-04** `:13184-13194` — the dust sort recomputes the squared camera distance inside the comparator (O(n log n) distance evaluations for up to 512 particles, every frame). Fix: precompute a distance key once and sort that, or sort indices.
  - **P-05** `:7764-7868` — the "local sand LOD" patch rebuilds a ~129x129 grid (16,641 vertices x 5 `SampleTerrainHeight` calls = ~83k samples) plus a new upload heap **in one frame** whenever the camera crosses an 8 m lattice boundary, with no per-frame budget (unlike terrain/grass/tree, which use `terrainBuildsRemaining`/`grassBuildsRemaining`/`treeBuildsRemaining`). Fix: throttle to K rebuilds per frame and reuse/retire a pooled buffer.
  - **P-06** `:8190-8199` — the foliage collider loop keeps scanning entities after `count >= kMaxFoliageColliders` (`continue` where `break` belongs).
  - Verified good: per-frame matrix/AABB caching (`:11996-11999`), entity albedo handle cache (`:258-259`), overlay scratch hoisting (`:1181-1183`, `:12937`), cell build budgets (`:7903-7905`), grass disc snap (`:8038-8044`), water copy limited to the viewport rect (`:13099-13119`), building LOD frustum culling (`:12958-12971`).
- `src\Editor\Main\EditorMain.cpp` — clean: fully buffered log with once-a-second flush (`:25765-25784`, `:27401-27407`), `LogVerboseEnabled()` gate on all per-frame traces (`:26321-26332`), waitable-timer pacing with sub-ms spin (`:26249-26286`), `AG3D_QUIT_AFTER` parsed once (`:27310-27314`). Only nit: `:27204-27206` relies on the return value of `MultiByteToWideChar` for the buffer length (safe today).
- `src\Physics\Vehicles\VehicleHandling.cpp` — **P-08** `:23` `std::cout << ...` on every `ApplyHandling()` (a simulation module writing to stdout: perf + contract violation of "renderer/platform-free simulation"), `:11` hard-coded `dt = 0.016f` (also D-01). The file looks like an unfinished stub (`m_turnAngle += turnRadius * dt` treats a radius as an angular rate).
- `src\World\Streaming\WorldStreamer.cpp` — **P-07** `:209-264` three `std::sort`s per `Update()` (fine for the default population; O(n log n) per frame in principle). Registered/bounds bookkeeping is otherwise tidy.
- `src\Core\Spline\SpatialSpline.cpp` — **P-10** `:25490` `seg_len` is recomputed inside the inner sampling loop of `ClosestTime`. Correctness issues are D-04 below.
- `src\World\Streaming\SpatialOctree.cpp` — `:339` de-duplicating sort inside the query; acceptable.
- `src\PCG\*` (CityRoadGridGenerator, BuildingGenerator, InteriorGenerator, StreetFurniture, PropLibrary, DistrictTheming) — generation-time sorts and string/number formatting only; all outside the frame loop. No per-frame cost.
- `src\AI\*`, `src\Gameplay\*`, `src\Characters\ReHuman\*` — no per-frame heap churn found in the audited paths (fixed-step updates, reserve()d vectors).
- `FoliageSystem.cpp` / `FoliageSystem.h` (repo root — **legacy, not under `src\`, not in the build**) — **P-09**: `RenderInstanced()` copies the whole instance vector and fully sorts it every frame; `Initialize()` uses the unseeded MSVC `random<double>()` extension (non-deterministic); `RenderEditorUI():716` calls `clearAll()` while the member is `ClearAll()` (`:699`) and `randomUniform()` forwards two arguments to a zero-argument `randomDouble()` (`:725`) — this TU would not compile if it were in the build. Recommend deleting the legacy duplicate of `src\World\Foliage\ProceduralFoliageSystem`.

## ROUND 2 — SECURITY

- **S-02 (NEW, Medium) `src\Characters\ReHuman\ReHumanTypes.cpp:92` — `Sanitize()` has no non-finite gate.**
  `std::clamp()` and `Clamp01()` propagate NaN/±Inf instead of repairing them (`std::clamp(NaN, lo, hi)` returns NaN). The `.rehuman` load path calls `Sanitize(d)` after parsing (`ReHumanSerializer.cpp:121`, `:375`), as do the mesh/skeleton/groom/material entry points (`ReHumanMesh.cpp:1555`, `ReHumanSkeleton.cpp:44`, `ReHumanGroom.cpp:485`, `ReHumanMaterials.cpp:9`).
  Impact: a hand-edited `.rehuman` (semi-trusted input) yields a non-finite descriptor → NaN in `ComputeMetrics()` (`:56-89`) and in the age-band chain (`:97-100` silently maps NaN age to `Senior`) → NaN vertex positions/normals uploaded as GPU buffers (garbage geometry, possible device-removed), and NaN weights in skinned meshes.
  Fix: at the top of `Sanitize()`, repair every float with `if (!std::isfinite(v)) v = <default>;` (reuse the existing face-control pointer loop at `:118-127` for the scalar blocks) before clamping; assert finiteness in the tests.
- **S-03 (OPEN, carry-over F-05, High) `src\Assets\ModelImporter.cpp`** — `:52` `mesh.indices.push_back(vi[i] - 1)` with no `vi[i] >= 1 && vi[i] <= vertexCount` check (`vi[i] == 0` wraps to `0xFFFFFFFF`; oversized indices index OOB in the consumer); the same region only matches `f %d %d %d`, so textured faces are silently dropped. `:146-148` `int count; f >> count; subMaterials.resize(static_cast<std::size_t>(count))` — a negative `count` becomes a huge `size_t` → `length_error`/`bad_alloc` crash from a malformed `.agmat`.
  Fix: validate/clamp face indices (reject the face), parse `v/vt(/vn)`, reject `count < 0 || count > kMaxMaterials`, and bound every per-item read against the remaining file size.
- **S-04 (OPEN, carry-over F-15, Medium) `src\Core\EngineSettings\EngineSettings.h:246-291`** — `std::stoi`/`std::stof` on values from a settings file: a malformed number throws `std::invalid_argument` out of the loader (unhandled → terminate). Fix: per-key `try/catch` fallback to the default (or `std::from_chars`), and reject non-finite results.
- **S-05 (VERIFIED GOOD) `src\Core\ProjectSerializer\ProjectSerializer.cpp`** — `BinaryReader::Take()` bounds-checks every read (`:77-85`), string length capped at 1 MB (`:45`, `:33006`), each section validates `count` against `size / stride` (`:34, 65, 103, 143, 177, 209, ...`), `BuildArchive` v2 emits a contiguous section table, legacy v1 remains loadable, unknown versions and truncated ranges are rejected. `SceneSerializer.cpp` remains the reference pattern.
- **S-06 (OPEN, carry-over S2/S3, Medium) `EditorApp.cpp:4257-4315` / `:5641-5645`** — mip upload writes `uploadBytes + footprint.Offset + y*RowPitch` with no validation against `uploadSize`; the packed-texture path lacks `pixels.size() == width*height*4` before `DownscaleRgba`. Fix: explicit footprint/pixel-size validation and a clean failure.
- **S-07 (informational)** grep over `src\`: no `rand()`/`srand()`/`std::random_device`/`mt19937`/`time()`/`GetTickCount()`; the only wall-clock uses are `std::chrono::steady_clock` in the editor/UI layer, consistent with `ENGINE_DOCS.md:4`.

## ROUND 3+ — determinism, contracts, dead code

- **D-01 (OPEN, carry-over V5)** `VehicleHandling.cpp:11` — `dt = 0.016f` instead of `1.0f/60.0f` (~4% period error); also `ApplyHandling()` takes no `deltaSeconds`, so the module cannot sub-step.
- **D-02 (OPEN, carry-over V1/V3)** duplicated RNG conventions: `BuildingGenerator.cpp:100-127` private `Rng` maps seed `0` to `0x9e3779b9` while `DeterministicRng` maps it to `0x6D2B79F5`, and four copies of `DeterministicRng` exist (`AGMath.h:872-907`, `AI\AIMath.h:142-166`, `Environment\Atmosphere\AtmosphereMath.h:236-256`, `Gameplay\Weapons\GameplayMath.h:181-205`).
- **D-03 (soft, carry-over V2)** `CityRoadGridGenerator.cpp:67-75` `Hash01` — a second, stateless randomness mechanism; document or unify with `AGMath.h` `Hash32`/`HashCombine`.
- **D-04 (NEW, contract) `src\Core\Spline\SpatialSpline.cpp:25549-25559` / `:25500-25527`** — `AddEvent(t, type)` drops `t` (only `{type}` is stored and the sort comparator always returns `false`), so `Events()` is insertion-ordered although the contract says "sorted by time" (`SpatialSpline.h:57-58`); `QueryRadius(..., max_t)` ignores `max_t` entirely (`SpatialSpline.h:44-46`). Fix: add a `time` field to `SplineEvent` and sort on it; honour `max_t` in the segment loop.
- **D-05 (informational, carry-over V4)** `AGMath.h:73` `ApproxEqual()` still has no call sites.
- **C-01 (carry-over)** `EditorMain.cpp:5-8` stale v16 build stamp in a v22 tree.
- **C-02 (carry-over)** the website advertises "Shader Model 6.0+" against the SM 5.0 contract.
- **C-03 (carry-over)** `ReHumanLod.h:31` hard-codes a 16.667 ms budget; the Series S target is 33.3 ms — parameterize per platform.
- **C-04 (carry-over)** `BuildingGenerator.h:37` unused `<random>` include.

## Regression tests — `v22r_f02_tests.cpp`

New single TU next to the existing `v22*_tests.cpp`; follows the house convention (counter + `Check`, non-zero exit on failure).
`ProjectSerializer.cpp` is compiled into the TU exactly as `SceneSerializer_tests.cpp` does (no dedicated CMake target).

1. `TestReHumanSanitizeRejectsNonFinite` — poisons descriptor fields with NaN and ±Inf, calls `Sanitize()`, and requires finite results plus finite `ComputeMetrics()`. **OPEN today** (S-02); flips green with the fix.
2. `TestReHumanSanitizeClampsFiniteRange` — finite out-of-range values are clamped (passes today).
3. `TestReHumanDeterminism` — `MakePreset`/`ComputeMetrics` are bit-identical for a fixed seed.
4. `TestVehicleHandlingDeterminismAndClamp` — `ApplyHandling()` determinism and the `maxSpeed` clamp (D-01/P-08 documented in comments).
5. `TestProjectSerializerRoundTrip` — ten typed sections, byte-exact payload, contiguous section table, field-level round-trip, `FindSectionPayload` + `DeserializeEngineSettingsPayload`.
6. `TestProjectSerializerRejectsCorruption` — unknown version and a section range past the payload are rejected.
7. `TestWaterSimulation` — zero-size/non-finite source rejection, >4096-source rejection, negative-timestep rejection, deterministic particle stream, `MaxParticles` cap.
8. `TestSpatialSpline` — `Evaluate`/`ClosestTime`/`QueryRadius` span safety/`GetSegment` baseline, plus an **OPEN** check for `QueryRadius(max_t)` (D-04).

Suggested CMake wiring: mirror the existing `v22*_tests` target (`add_executable(v22r_f02_tests v22r_f02_tests.cpp)` linking the same libs, e.g. `ReHuman`, `Gameplay`, `Core`).

## Fix plan (priority order)

1. **P-01** cache `AG3D_NO_WATER_COPY` (and `AG3D_RAYTEST`) at `Initialize()` instead of `getenv` per frame.
2. **S-02** non-finite repair gate at the top of `ReHumanTypes.cpp Sanitize()` — the `v22r_f02` test then passes clean.
3. **S-03** validate OBJ face indices and the `.agmat` material count in `ModelImporter.cpp`.
4. **S-04** harden the `EngineSettings` text parser against throwing numeric conversions.
5. **P-03/P-05** move mid-frame GPU buffer creation (building LODs, sand LOD patch) behind a per-frame budget.
6. **P-04** precompute the dust-sort key.
7. **D-01/P-08** give `VehicleHandling` a real fixed timestep and remove the `std::cout`.
8. **D-04** store the event time in `SplineEvent`, honour `max_t`.
9. **D-02** consolidate `DeterministicRng`/PCG `Rng` to one seeded convention.
10. **P-09** delete the legacy `FoliageSystem.cpp/.h` duplication.

---

## ROUND 4 — build hygiene (`CMakeLists.txt` vs the tree)

- **H-01 (garbage in tree, would not compile)** the repo-root legacy files `FoliageSystem.cpp`, `FoliageSystem.h`,
  `WorldPartition.cpp`, `WorldPartition.h`, `TerrainSystem.cpp` (root) and `LPPE.cpp` are **not** part of the
  CMake build (`CMakeLists.txt:429,448,450` pick up `src\`-relative and root `LPPE.cpp`/`ModelHierarchy.cpp`/
  `OpenWorldProject.cpp` only — the root `FoliageSystem*`/`TerrainSystem.cpp`/`WorldPartition.*` are absent).
  `FoliageSystem.cpp` could not compile anyway: `RenderEditorUI():716` calls `clearAll()` while the member is
  `ClearAll()` (`:699`), `:654`/`:688` use the MSVC-only `random<double>()`/zero-arg `randomDouble()` extensions,
  and `randomUniform()` (`:725`) forwards two arguments to `randomDouble(0.0f, 1.0f)`.
  Fix: delete the legacy duplicates (their replacements are `src\World\Foliage\ProceduralFoliageSystem.cpp` and
  `src\World\Terrain\TerrainSystem.cpp`).
- **H-02** `VehicleHandling.cpp` **is** shipped: `PhysicsVehicles` is a SHARED library built from
  `src/Physics/Vehicles/VehicleHandling.cpp` (`CMakeLists.txt:32-36`), so its per-call `std::cout` (P-08) and the
  hard-coded `dt` (D-01) are in the distributed DLL.
- **H-03** `include_directories` exposes the whole source root (`CMakeLists.txt:25-29`) plus `vendor/tinygltf` and
  `vendor/nlohmann`; the prior audit's F-04 (tiny_gltf loader hardening) therefore still applies to the tree.

## ROUND 5 — file / path IO security

- **S-08 (NEW, Medium) `src\Editor\EditorApp.cpp:5572-5575` — arbitrary file read through scene content.**
  `resolveAsset()` accepts any `assetPath` that already `fs::exists()`, with no containment check, so an `.AGSC`
  scene (semi-trusted, shareable content) can name `sourcePath`/`albedoPath` as an absolute path or a `..`
  traversal. `SaveSceneToPath()` then reads those files (`:5434-5456`) and packages them into the sibling
  `.AGPAK` — an arbitrary-file-read / exfiltration primitive through the editor, and `AddModelEntity()` will
  happily load them.
  Fix: canonicalize (`fs::weakly_canonical`) and require the result to live under `kAssetRoot`
  (`F:/AG3D/assets`) or the scene's own directory; reject anything else (log + fail the load/save).
- **S-09 (informational)** AGPAK payloads are unpacked into `%TEMP%\AG3DSceneAssets\<stem>\<hash><ext>`
  (`:5582-5599`). The name is hash-keyed (no traversal from the entry name), but the directory is predictable —
  a local attacker can pre-plant files there. Prefer a per-process random subdirectory.
- Good: 2 GB per-asset cap (`:5441-5446`), duplicate-entry rejection in `SaveAssetPackage`, `kMaxStringLength`
  and count-vs-stride guards in `ProjectSerializer`.

## ROUND 7 — threading

- **T-01 (good)** cloud-noise generation (`EditorApp.cpp:3648-3667`) spawns `min(hardware_concurrency, 8)`
  worker threads writing disjoint Z slices and joins them on both the success and the `std::system_error`
  path. No detached threads anywhere in `src\` (grep); the only other thread declaration (`WorldPartition`) is
  in the not-built legacy file.

## ROUND 8 — resource lifecycle / lifetime

- **R-04 (NEW, Medium — stale state + latent UB) `EditorApp.cpp:9579-9595`, `:9867-9880`.**
  `pendingWaterImpacts` / `pendingSandDeposits` hold `const Entity* source` pointers into the `entities`
  vector, are consumed every frame by `UpdateWaterInteractions()` / `UpdateSandInteractions()` and are
  **never cleared** (the only clears are `Shutdown` `:2041-2042`, `NewScene` `:5139-5140`, scene load
  `:5801-5802`). Consequences: (a) up to 64 dead impacts re-emit ripples / deposits forever — the water and
  sand simulations keep reacting to objects that moved on or were deleted; (b) `WaterSurfaceExposedAt(..., impact.source)`
  compares a pointer that is dangling after `DeleteSelected()` or any `entities` reallocation
  (technically UB; benign today because the pointer is only compared, never dereferenced —
  see `:8406-8407`).
  Fix: clear both vectors at the end of the consuming functions (impacts are per-frame impulses) and store an
  entity index/id instead of a raw pointer.
- **R-05 (good)** `textureCache` is the sole owner of every `Texture2D` and is only cleared in
  `Impl::Shutdown()` (`:1868`) — no eviction path, so `Entity::albedoTexture` raw aliases (`:258-259`) cannot
  dangle. Monotonic memory growth is bounded by the number of distinct textures a session touches.
- **R-06 (good)** retired GPU meshes are released after `kFrameCount` frames
  (`retiredTerrainMeshes`, `:7756-7760`, `:7910-7916`), upload-heap Map/Unmap pairs are balanced in
  `Shutdown`, and the frame-index writes are guarded (`:13203`).

---

## ROUND 9+ — closing rounds (UI pairing, shader verification, tool panels)

- **U-01 (good)** ImGui Begin/End pairing in `EditorApp.cpp` is balanced in every panel audited
  (`DrawMenuBar` `:9999-10074`, `DrawOutliner` `:10084-10151`, `DrawRightPanel` `:10161-10208`,
  `DrawScenePanel` `:10836-11053`, `DrawContentBrowser` `:11497-11525`); early-return paths call `End()`.
- **S-10 (good) `src\Shaders\PostProcess.hlsl:780-802` + `AG3DCommon.hlsli:53-70`** — the "single-pass ACES,
  no double gamma" claim in the v22 changelog verifies: the scene renders into a linear
  `R16G16B16A8_FLOAT` target, `Tonemap()` (documented as RRT+ODT, output already display-referred) is applied
  exactly once, the result is `saturate()`d straight into the UNORM backbuffer, and FXAA runs afterwards on
  the LDR target. No stray `pow(1/2.2)` remains in the chain. `PostV2.hlsl:576` follows the same pattern.
- **T-02 (extends S-03) `src\Editor\Tools\WheelSlicer.cpp:226, 272, 305, 342, 351`** — the OBJ slicing tool
  indexes `mesh_vertices[...]` with parsed indices and no bounds check (same class as `ModelImporter.cpp:52`).
  Include it in the S-03 fix.
- **V-01 (good)** `OpenWorldProject.cpp` load path is the strongest validator in the tree: magic + version
  range, per-section count caps, `std::isfinite` on every numeric, terrain-size cross-check, and rejection of
  trailing data (`:1641-1821` in dump1). Use it as the reference for the `.AGSC`/`.agmat` fixes above.

## Round f02 summary

- Rounds completed: dump read-through (1-3), PERF over `src\` + editor (6), security (2), determinism (3+),
  build hygiene (4), path/IO security (5), threading (7), resource lifecycle (8), UI/shader/tool panels (9+).
- New findings: **P-01** (per-frame `getenv` regression), **P-08/H-02** (`std::cout` + fixed `dt` in a shipped
  DLL), **S-02** (`Sanitize()` accepts NaN/Inf — reachable from `.rehuman`), **S-08** (arbitrary file read via
  scene asset paths), **R-04** (impacts replay forever + stale `Entity*`), **D-04** (`SplineEvent` drops its
  time, `QueryRadius` ignores `max_t`), **H-01** (non-compiling legacy files in the tree).
- Still open from the baseline: S-03 (`ModelImporter`), S-04 (`EngineSettings` parse), S-06 (texture upload
  bounds), P-03/P-04/P-05 (mid-frame GPU upload amortization, dust sort key, sand-LOD rebuild), D-01/D-02/D-03,
  C-01..C-04.
- Closed and verified: S1 (the `0xC0000374` double-free), the ProjectSerializer TODO, the three per-frame
  allocation items of the baseline §4, the per-frame `getenv` in `EditorMain`.
- Tests: `v22r_f02_tests.cpp` (8 test functions; two checks intentionally "OPEN" until S-02 and D-04 are fixed).

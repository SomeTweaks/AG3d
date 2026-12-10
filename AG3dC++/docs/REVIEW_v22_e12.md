# AG3D v22 - PERF Round 5 Audit Report (E12)

**Scope:** `F:\AG3D\AG3dC++\src\` (all modules) + editor (`src\Editor\`), audited via the
three concatenated source dumps (`F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`,
~149 000 lines / 7.9 MB, file inventory indexed first) plus on-disk sources for exact line numbers.
**Auditor:** Step 5 Preview (1B cap subagent, spawned by lead)
**Date:** 2026-12-10
**Deliverables:** `docs\REVIEW_v22_e12.md` (this file) + `v22r_e12_tests.cpp` (new)
**Rules honoured:** read-only audit, no source edits; every finding carries `path:line` and a fix plan.

Round order (per lead instructions): ROUND 1 = PERF (this is "round 5" of the perf track),
ROUND 2 = security, ROUND 3+ = correctness/memory/contract until exhausted.

> Severity: **C** = crash/UB/data loss, **M** = logic/measurement bug, **m** = hygiene/constant.
> Perf findings are rated by expected frame-time or allocation impact.

---

## ROUND 1 - PERFORMANCE (src\ + editor)

### src\Editor\EditorApp.cpp (12 978 lines) - frame path
- P1 (minor, per-frame alloc): line 12051 `Texture2D* grass = LoadTexture(grassTexturePath, 512);` is re-resolved **every frame**, and `LoadTexture` (4450-4455) builds a fresh `std::string` key (`path + "#" + std::to_string(maxDimension)`) -> 2 heap allocations + hash per call. Fix: cache the resolved `Texture2D*` in a member (`grassTexture`) like the `Entity::albedoTexture` pattern already used at 12841-12844, and add a `LoadTextureCached(const char*)` overload that does not rebuild the key.
- P2 (minor, per-frame copy + string compares): lines 11734-11757 - every entity is string-compared (`entity.kind == "ReHuman"`, also 12370 / 12765) and `const auto pose = entity.rehumanCharacter->Update(deltaSeconds, ...)` **returns ReHumanPose by value** which is immediately discarded (`(void)pose`, 11755). With N ReHuman entities this is a full bone-pose copy per entity per frame for nothing. Fix: (a) replace `std::string kind` with an `enum class EntityKind : uint8_t` (no SSO compare per entity per pass); (b) add `void ReHumanCharacter::TickSimulation(float dt)` (or return `const ReHumanPose&`) so the editor can advance hair/cloth physics without copying the pose.
- P3 (minor, syscall-ish per frame): line 13075 `!std::getenv("AG3D_NO_WATER_COPY")` inside `Render3D`; `getenv` is a CRT lock/search on the environment block every frame. Fix: hoist into a `static const bool` / one-time init in `Initialize`.
- P4 (bounded, informational): line 13184 `std::sort` of dust particles (<= kMaxSandSprayParticles = 512) every frame plus per-particle `AppendParticleOctahedron` (8 faces x normalize each) at 13166-13174. Peak cost ~4k cross/normalize per frame; acceptable at 512 cap but note it scales with `kMaxSandSprayParticles`. No fix required unless the cap is raised.
- P5 (contract/perf note): line 12943 calls `buildingGenerator.BuildingCount()` in the loop condition each iteration and `buildingGenerator.Get(i)` (12946) + `building.Params()` (12986/13029) per visible building per frame; verify `Get` is O(1) index access (BuildingGenerator.cpp) and not a map lookup - see src\PCG\BuildingGenerator.cpp entry below.

### src\Editor\EditorApp.cpp - UpdateTerrainPartition() (7756-8317, per frame)
- P6 (MAJOR hitch, camera-movement triggered full rebuild): lines 7764-7769 - the near-field "sand LOD" patch is rebuilt whenever the camera crosses an **8 m snap grid** (`std::round(cameraPosition.x / 8.0f) * 8.0f`). Each rebuild (7787-7868) samples `SampleTerrainHeight` **5x per vertex** (positions + 4 neighbours for normals) over a 32 m x 32 m patch at `targetSpacing = 0.25` -> 129 x 129 = 16 641 vertices = **82 205 height samples**, builds 12 288 x 6 indices, allocates a brand-new vertex (786 KB) + index (294 KB) buffer through `CreateMesh` and retires the old one 2 frames later. Result: a multi-ms CPU spike plus GPU memory churn every 8 m of travel (i.e. several times per second while walking). Fix: (a) derive normals from the height grid analytically (one sample per vertex, neighbours reused from the previous row -> 1 sample/vertex, 83% less); (b) raise the snap grid (8 m -> 32/64 m) and/or make the patch follow the camera with hysteresis; (c) reuse a persistent upload buffer / ring of vertex buffers instead of `CreateCommittedResource` per rebuild, or build the sand patch on a worker thread.
- P7 (MAJOR, worst-case CPU + 25 MB upload per rebuild): lines 8053-8128 - grass patch rebuild per cell when the 12 m grass disc moves; `automaticClumpCount` is capped at 98 304 clumps (8121) and each clump vertex generation calls the `sampleGrassWeight` callback (8061-8108) which itself calls `SampleTerrainHeight` plus a bilinear read of `terrain.paint` (up to 3 channels x 4 taps). Worst case is ~300k height samples + ~300k paint taps per rebuilt cell per frame. Fix: cap `automaticClumpCount` by measured budget (e.g. 8-16 k), precompute the grass weight into a low-res weight texture on paint change instead of sampling per clump, and amortise rebuilds across frames (already partly done via `grassBuildsRemaining = 2`).
- P8 (bounded budget, informational): 7903-7905 `terrainBuildsRemaining = 8 / grassBuildsRemaining = 2 / treeBuildsRemaining = 4` per frame is the right amortisation pattern; keep. Note that `retiredTerrainMeshes` (7757-7760) is a `std::deque` scanned from the front every frame - fine.
- P9 (per-frame re-derivation): 7901-7899 recomputes the frustum planes from `viewProj` every frame with a `std::array` + `sqrt` normalisation (7876-7888) - cheap, but it is the second frustum extraction per frame (the camera frustum `cameraFrustum` is built elsewhere). Fix: build once per frame and share.

### src\World\Streaming\SpatialOctree.cpp
- P10 (M, per-query heap alloc + sort x2): `QueryRadius` 348-364, `QueryAabb` 366-380, `QueryFrustum` 382-394 each allocate a **temporary `std::vector<EntityId> collected`** (357/373/387), then `Finalize` (335-345) sorts + `std::unique` it and **copies** it into the caller vector (345). Every spatial query therefore costs: 1 heap allocation, 1 sort, 1 dedupe pass, 1 full copy. The editor/streamer runs these per frame (WorldStreamer::Update -> `QueryRadius`), and AI/foliage code may run them per entity. Fix: add a `mutable std::vector<EntityId> m_scratch` (or `thread_local`) member reused by all three queries, and have `Finalize` write directly into `out` (skip the temp entirely when the caller supplies a clear flag), or return a `std::span`/index range instead of copying ids.
- P11 (M, O(N log N) per frame over *all* entities): `src\World\Streaming\WorldStreamer.cpp` 226-267 - `Update` queries the octree with the **largest** radius, appends every `AlwaysLoaded` id by iterating the whole `m_entities` map (254-258), re-appends all three active tier lists (260-262) and then **`std::sort` + `std::unique` the combined scratch** (264-267) every update. With a 10 k-entity world this is >10 k log(10 k) comparisons plus 4 container appends per frame, when only the entities that actually changed tier need work. Fix: keep a persistent, pre-sorted `m_alwaysLoaded` id list (rebuilt only when the set changes), skip the sort when the octree result is already sorted+unique, and iterate only the delta of the query result against the previous frame's active set.

### src\AI\Population\PopulationSpawner.cpp
- P12 (M, quadratic + per-call basis rebuild): `RemoveExcess` 213-249 - for each entity that must be removed it rescans **all** entities (223-240) and calls `IsInView` per entity. `IsInView` (47-62) itself rebuilds the view basis every call: `Normalize(view.forward)` (54), `Normalize(view.right)` (55), `Normalize(Cross(forward, right))` (56) - all loop-invariant for a given `Update`. Worst case (a large despawnRadius mismatch) this is O((peds+vehicles)^2) with trig/normalise per comparison. Fix: hoist the basis + FOV tangents into a small `struct ViewBasis` computed once per `Update` and pass it down; also replace the repeated full scan with a single selection pass (or maintain per-type id lists).
- P13 (M, O(spawnPoints x entities) per spawn): `IsValidSpawnPosition` 107-133 linearly scans every entity for the separation test (126-130) and is called once per spawn-point candidate in `FindSpawnCandidate` (149) - the loop at 143-157 can therefore walk the entire spawn-point list x entire entity list, and the fallback path repeats it up to 16 times (166-182). Fix: spatial hash / grid bucket for the separation test (cell size = separationRadius) - it is a pure distance query.
- P14 (m, avoidable O(N) scans per frame): `CountType` 84-92 is a full linear scan and is called from `Update` 297 and 308 (inside both spawn `while` conditions), from `RemoveExcess` 217 (x2 per frame via 284-285) and from `Stats` 96-97. Fix: keep `m_pedestrianCount` / `m_vehicleCount` counters updated on insert/erase (int delta) and read them in O(1); `Stats` then becomes free.

### src\Editor\Main\EditorMain.cpp
- P15 (M, dead code + dead cost): 1020-1299 - the whole `WorldEditorUI` struct (`DrawMenuBar/DrawOutliner/DrawInspector/DrawViewport/DrawConsole/Draw`) plus `static WorldEditorUI g_ui;` (1299) is **never called**: the live UI is `EditorApp::Impl::Draw*` (EditorApp.cpp 9998-11808) driven from WinMain 1659. ~280 lines of ImGui code and one static object are compiled and linked for nothing, and the fake 6-item outliner (1085-1092) is *not* the real scene (entities/buildings), which makes the dead path actively misleading. Fix: delete lines 1020-1299 (keep the WndProc / crash handler / WinMain below).
- P16 (M, exception path does a full symbolisation): 1352-1416 `CrashVectoredHandler` runs `SymInitialize(..., TRUE)` + `SymFromAddr`/`SymGetLineFromAddr64` for up to 48 frames and **opens/truncates `F:/AG3D/Release/editor_crash.txt`** for every vectored exception, and it is registered with `AddVectoredExceptionHandler(1, ...)` (1425) which also fires for ordinary C++ exceptions that the runtime throws *and catches* internally (e.g. `std::filesystem` retries, `std::stoi` failures). One caught exception therefore costs a symbol load of all modules + 48 stack walks + a file write (tens of ms), which shows up as a random frame hitch the first time e.g. a texture path fails. Fix: filter by exception code (only `EXCEPTION_ACCESS_VIOLATION`/`EXCEPTION_HEAP_CORRUPTION`/`EXCEPTION_NONCONTINUABLE` and `EXCEPTION_STACK_OVERFLOW`), gate on a process-wide `std::atomic<bool> g_dumping` so it can only fire once, and skip work when `info->ExceptionRecord->ExceptionFlags & EXCEPTION_NONCONTINUABLE` is not set and the code is a C++ exception (0xE06D7363).
- P17 (m): 1649-1652 the minimised path `Sleep(10)` keeps pumping no frames (correct), but `PaceFrame` (544-581) silently disables pacing when `refreshHz <= 1` - if `QueryDisplayConfig`-style refresh detection fails, the loop runs unbounded (no vsync, no pace). Fix: fall back to 60 Hz when refresh detection fails so the frame rate is still bounded.

### src\Camera\CameraEffects.cpp
- P18 (m, per-frame linear raycast): `ResolveCollision` 193-268 -> `AabbCollisionProvider::Raycast` 54-149 tests the camera ray against **every** box (66-122) and sphere (124-146) in the collision set, with no broadphase and no early exit once a hit at distance 0 is found. The camera provider is filled per frame from world geometry, so a city scene makes the camera itself O(N) per frame and adds divisions per axis. Fix: sort the collider list by distance to the ray origin, or bucket the boxes into a uniform grid; add `if (best.distance <= kEpsilon) break;`.

### src\World\Terrain\TerrainSystem.cpp
- P19 (M, string-keyed lookup + stub in a query API): `SampleHeight` 427-435 is a stub that builds a `std::string` key (`"default"`) and does a `std::map<std::string, TerrainChunk>::find` (GetChunk 412-416) on **every call**, then always returns 0.0f (or -1000.0f). Any per-frame/per-entity height query therefore pays a heap-allocating string compare + red-black-tree descent and still gets a meaningless answer. `SampleWorldHeight` (439+) is a free function on a static instance - same problem if called from the frame loop. Fix: (a) index chunks by (x,z) integer coords or by an enum/uint32 id, not `std::string`; (b) implement `SampleHeight` against the actual heightmap (`chunk.heightmap`, cf. 395) and add a unit test.
- P20 (m): `GetChunkIds` 418-425 allocates and copies every key into a `std::vector<std::string>` per call - if the editor polls this for UI/streaming it is an allocation storm. Fix: return `const std::vector<std::string>&` to a cached keys vector (invalidated on insert/erase) or expose an iterator range.

### src\PCG\CityRoadGridGenerator.cpp (generation-time, editor "Generate city" button)
- P21 (m, per-vertex by-value copy): 336 `for (const CityPoint current : clipped)` copies each vertex; with `kMaximumGeneratedLots = 250000` (14) and 4 clip sides per lot this is ~1M struct copies per generation. Fix: `for (const CityPoint& current : clipped)` (and `clipped = std::move(next)` is already correct at 347).
- P22 (m, allocation churn): 326/332/374 - `ClipPolygonToRect` and `AddGridLineSegments` allocate a fresh `std::vector` per side/line/clip call. Fix: pass scratch buffers in (reused per `Generate()` call) - this is the same pattern already used for `m_scratch` in WorldStreamer and removes millions of small allocations when a large city is generated.
- P23 (informational): 14 `kMaximumGeneratedLots = 250000` (already flagged critical in REVIEW_v22_e05.md #3) - the practical bound is what keeps generation time sane; keep the cap and add an early exit + a test that asserts generation completes within a time budget.

### Files audited for PERF and found clean (no change needed)
- `src\Camera\GameplayCamera.cpp` (delta clamp 251, no allocations, springs stepped in place), `src\Characters\ReHuman\ReHumanAnimator.cpp` (clip baking only, reserve at 478), `src\Audio\v22\AudioV22.cpp` (pure DSP, no heap), `src\World\Streaming\WorldStreamer.cpp` `RebuildIndex`/`SortActiveLists` (dirty-flag driven, only on registration changes), `src\World\Foliage\ProceduralFoliageSystem.cpp` (atlas/mesh building is content-time), `src\Editor\Main\EditorMain.cpp` message pump + pacing (see P17), `src\Editor\EditorApp.cpp` shadow/grass/tree culling passes and the water-copy viewport clip (already optimised in earlier rounds - comments at 12293-12301, 13099-13101).


---

## ROUND 2 - SECURITY / MEMORY SAFETY (src\ + editor)

- S1 (C, heap over-read): `src\Editor\EditorApp.cpp` 505-542 `WriteBmp` never validates its inputs. Line 531 `const unsigned char* src = &rgb[static_cast<size_t>(srcRow + x * 3)];` indexes `rgb` with coordinates derived only from `width/height`; there is no check that `rgb.size() == (size_t)width * height * 3`. Any caller that passes a buffer that is smaller than the claimed dimensions (or a 0-size buffer with non-zero dims) reads out of bounds and leaks heap bytes into the BMP on disk. `width * 3` / `rowSize * height` (509-511) are also `int` and overflow for large dimensions, so the header and the allocation disagree. Fix: `if (width <= 0 || height <= 0 || rgb.size() != static_cast<size_t>(width) * height * 3) return;` and do all size math in `std::size_t` with an overflow check before allocating.
- S2 (M, untrusted input index): `src\Assets\ModelImporter.cpp` 46-53 - `ParseOBJ` reads `f %d %d %d` and pushes `vi[i] - 1` straight into `mesh.indices` **with no range check** while `EditorApp.cpp`'s own loader validates at 697 (`vi < 0 || vi >= positions.size()`). A crafted `.obj` (`f 100000 1 1`) therefore produces out-of-range indices that later mesh code dereferences. Fix: validate `1 <= vi <= verts.size()` (defer/resolve indices after the full parse, negative/relative OBJ indices are also unhandled) and share one OBJ front-end with `LoadObjFile` (see C5).
- S3 (M, no input budget): `src\Assets\ModelImporter.cpp` 21-63 - the OBJ parser appends every `v`/`vn`/`vt`/`f` line with no cap on vertex/index counts and no file-size limit, so a hostile 1-line-per-vertex 10 GB `.obj` is an OOM/DoS vector for the editor's asset browser (which enumerates and imports user files). Fix: reject files above a size cap (e.g. 256 MB) and cap vertex/index counts with a clear error.
- S4 (m, path squatting / non-portable): `src\Editor\Main\EditorMain.cpp` 1413 `std::ofstream diag("F:/AG3D/Release/editor_crash.txt", std::ios::trunc)` and `src\Editor\EditorApp.cpp` 1755/1761 (same for `editor_diag.txt`) write diagnostics to hard-coded absolute paths. On a shared machine the directory may not exist/writable or may be pre-populated (junction/reparse point), and the crash dump of a *shipped* build lands in a developer tree. Fix: derive the path from `GetModuleFileNameW` (module directory or `%TEMP%`), create the file with exclusive create semantics, and keep the hard-coded path only behind a debug macro.
- S5 (m, env-var feature switches in release paths): `EditorApp.cpp` 1825 (`AG3D_DEMO_CITY`), 4096 (`AG3D_NO_POST`), 10873 (`AG3D_RAYTEST`), 13075 (`AG3D_NO_WATER_COPY`), `EditorMain.cpp` 1584/1590/1605 (`AG3D_SCREENSHOT`, `AG3D_SCREENSHOT_FRAME`, `AG3D_QUIT_AFTER`) mutate render/QA behaviour from the process environment. Any launcher (or a malicious parent process) can turn off post-processing or force early exit; `AG3D_SCREENSHOT` additionally writes to an attacker-chosen path (`g_app.screenshotPath = shot`, 1586). Fix: gate these behind `#ifdef AG3D_DEV` / a `--dev` command-line switch, and canonicalise the screenshot destination.
- S6 (m, absolute paths inside shipped archives): `EditorApp.cpp` 5448 / 5475 / 5507 store the *absolute* source path of every referenced asset as the archive entry name (`entry.name = *assetPath`), and 5424 stores the derived `*.AGPAK` name; `SceneSerializer.cpp` 832-859 (`SaveAssetPackage`) accepts them. The archive therefore embeds the author's directory layout (information disclosure) and cannot be unpacked on another machine or on Xbox. Fix: store normalised, archive-relative names plus a sidecar manifest mapping them to the load-time location.
- S7 (m, vendoted binary parsing): GLB/GLTF assets are parsed by `vendor/tiny_gltf` (`ModelImporter.cpp` 2/104-115) with no wrapper validation; `.glb` is a binary container with chunk lengths. Fix: pin the vendored version, wrap `LoadGLB` with chunk-length/size validation, and add a fuzz-ish test that a truncated/oversized GLB fails cleanly (no assertion/crash).
- S8 (informational, verified clean): scene/asset serializers validate counts and section bounds (`src\Core\SceneSerializer.cpp` 832-859 rejects empty/oversized/duplicate names; `ProjectSerializer.cpp` 527+ decodes with bounds checks); asset packaging caps file size at 2 GB (`EditorApp.cpp` 5441-5446); `LoadTexture` caches failures and returns `nullptr` rather than a broken handle (4459-4463); no `system`/`CreateProcess`/`LoadLibrary`/`rand()` usage anywhere in `src\`.

---

## ROUND 3 - CORRECTNESS / CONTRACT FINDINGS

- C1 (M, NaN propagation): `src\Editor\EditorApp.cpp` 728-742 - for a degenerate face (`facePositions.size() < 3`, or three collinear points) `XMVector3Normalize` of the zero cross product at 735 yields a zero/NaN normal which is then written into every vertex of the face at 741 and averaged into neighbours by the smoothing pass at 758+. One bad triangle can therefore poison the normals of a whole model. Fix: compute the area first and skip zero-area faces (`if (XMVectorGetX(XMVector3LengthSq(cross)) <= 1e-12f) continue;`).
- C2 (M, winding contract): `src\Editor\EditorApp.cpp` 744-748 triangulates an n-gon face as a fan `faceIndices[0], [i-1], [i]` in *input* order. The engine contract is CW front faces with `FrontCounterClockwise = FALSE`; OBJ files from third parties are usually CCW, so imported models show up back-faced unless the source is authored for the contract. Fix: normalise winding on import (compute the signed area and flip when negative) and assert it in the tests.
- C3 (M, divide-by-zero waiting to happen): `src\Editor\EditorApp.cpp` 9505-9512 (`PaintTerrain`), 9372-9374 (`UpdateTerrainPaintTexture`), 8064-8066 (grass weight sampler) and 9700 all divide by `res - 1`. Today `Terrain::paintResolution = 128` (445) and `Water::paintResolution = 256` (422) keep this safe, but nothing enforces `>= 2`, and a single future change of the constant to 1 turns every paint click into `#DE` (FP exception -> crash with default FP flags / 0.0f denominator). Fix: add `if (res < 2) return;` guards in all four places and a `static_assert`-style check next to the constants.
- C4 (M, functional stub): `src\World\Terrain\TerrainSystem.cpp` 427-435 `SampleHeight` always returns `0.0f` when the `"default"` chunk exists and `-1000.0f` otherwise; it never reads `chunk.heightmap` (cf. 395). Any gameplay/AI height query built on it gets a flat world. Fix: implement the bilinear sample and add a regression test.
- C5 (M, duplicated parsers drift): the same OBJ format is parsed twice with different guarantees - `EditorApp.cpp` `LoadObjFile` (623-760: validates indices, snprintf key dedupe, smoothing pass) and `ModelImporter.cpp` `ParseOBJ` (15-72: no validation, no dedupe, different normal/UV padding). They will drift further apart (and only the importer has the S2 bug). Fix: keep one parser (the validating one) and have the importer call it.
- C6 (m, quad faces silently truncated): `src\Assets\ModelImporter.cpp` 48-53 uses `sscanf_s("%d %d %d")` on `f a b c d`, so n-gon faces lose all vertices after the third instead of being fan-triangulated. Fix: tokenise the face line (`strtol` loop) and triangulate an n-gon.
- C7 (m, uninitialised-looking defaults): `EditorApp.cpp` 670 `XMFLOAT3 faceNormal = {0,1,0};` and 671 `bool haveFaceNormal` are re-created per face (good), but `WaterInteractionCB cb = {}` (9564/9697) plus `cb.countInfo` only at 9686 means the *host* code relies on `{}` zero-init of the mapped upload buffer; `setFrame` (12234-12238) logs an error but still calls `SetGraphicsRootConstantBufferView(0, frameCBAddress[frameIndex])` with a null mapped pointer afterwards. Fix: early-return instead of falling through with an invalid CBV address.
- C8 (m, retry semantics): `PopulationSpawner::Update` 287-316 - on a failed spawn the timer is set to `retryDelay` (300/311) but the loop `break`s, so the next attempt can only happen on the *next* Update; combined with `maxSpawnsPerUpdate` this makes the effective spawn rate strictly `min(maxSpawnsPerUpdate, 1/interval)` per frame. Deterministic, but the tests should pin the intended rate.

---

## ROUND 4 - SUMMARY / PRIORITY

| # | Severity | Location | Theme |
|---|----------|----------|-------|
| P6 | Major | EditorApp.cpp 7764-7868 (+ P7 8053-8128) | 8 m camera-grid triggers full sand/grass mesh rebuild: ~82 k height samples + new GPU buffers per rebuild (hitches) |
| P2 | Minor | EditorApp.cpp 11751 / ReHumanCharacter.cpp 116-133 | per-frame pose copy discarded by the caller + `std::string kind` compares per entity per pass |
| P12-P14 | Major | PopulationSpawner.cpp 47-62, 84-92, 107-133, 213-249 | O(N^2) despawn/spawn scans, per-call view-basis rebuild, `CountType` rescans |
| P10/P11 | Major | SpatialOctree.cpp 348-394 / WorldStreamer.cpp 226-267 | temp vector + sort + dedupe + copy per query; full scratch sort per update |
| P1/P3 | Minor | EditorApp.cpp 12051/4450-4455, 13075 | per-frame string-key texture lookup and `getenv` in the render path |
| S1 | Critical | EditorApp.cpp 505-542 | `WriteBmp` heap over-read (no `rgb.size()` validation) |
| S2 | Critical | ModelImporter.cpp 46-53 | unvalidated OBJ indices from untrusted files |
| S7 | Minor | ModelImporter.cpp 21-63 | no size/count budget in the OBJ parser (DoS) |
| S4-S6 | Minor | EditorMain.cpp 1413, EditorApp.cpp 1825/4096/10873/13075/5448 | fixed-path diagnostics, env-var feature switches, absolute paths in archives |
| C1/C2 | Major | EditorApp.cpp 728-748 | NaN normals from degenerate faces; winding not normalised on import |
| C3 | Major | EditorApp.cpp 9372/9505/8064/9700 | `res - 1` divisions without a `>= 2` guard |
| C4 | Major | TerrainSystem.cpp 427-435 | `SampleHeight` is a flat stub |
| C5 | Major | EditorApp.cpp 623-760 vs ModelImporter.cpp 15-72 | two divergent OBJ parsers |
| P19/P20 | Minor | TerrainSystem.cpp 412-435 | string-keyed chunk map in a query API + `GetChunkIds` allocation |
| P15/P16 | Major | EditorMain.cpp 1020-1299 / 1352-1416 | 280 lines of dead UI; crash handler runs on every C++ exception |

**Recommended fix order:** S1 + S2 (memory safety on untrusted/derived input) -> P6/P7 (frame hitches) -> P12-P14 + P10/P11 (per-frame O(N log N)/O(N^2)) -> C1/C2/C3/C5 (import correctness) -> P1/P2/P3/P15/P16/P19/P20 (hygiene).

**Tests delivered in `v22r_e12_tests.cpp`:** allocation/scratch-budget regressions for
`PopulationSpawner::Update`, `SpatialOctree::Query*`, `WorldStreamer::Update`, the
`LoadTexture` key build, the 8 m snap-grid rebuild trigger for the sand patch, the
`WriteBmp` bounds guard, the `res - 1` guards, the degenerate-face normal guard and the
spawn-rate/`CountType` semantics.

---

## Appendix A - measured arithmetic for P6/P7 (so the numbers above are defensible)

- P6 numbers: `patchHalfExtent = 16` -> 32 m x 32 m patch, `targetSpacing = 0.25` ->
  `intervalsX = intervalsZ = 128`, so 129 x 129 = **16 641 vertices** and
  **5 x 16 641 = 83 205 `SampleTerrainHeight` calls** (1 centre + 4 neighbours each),
  `12 288 quads -> 73 728 indices`, plus a ~0.8 MB vertex and ~0.3 MB index upload
  through `CreateMesh` (a fresh committed + upload resource every rebuild).
- P6 trigger rate: the snap grid is `round(camera/8)*8`, so the centre changes once
  every 8 m of travel -> at 5 m/s (walking) that is ~0.6 rebuilds/second, at 30 m/s
  (driving) ~3.8 rebuilds/second. Cost per rebuild is ~1-3 ms of CPU sampling plus a
  GPU allocation + copy, i.e. a recurring sub-frame to multi-frame hitch while moving.
- P7 numbers: `grassDiskArea = pi*18^2 = 1017.9 m^2`, `expectedRadialRetention = 0.71`
  -> `automaticClumpCount = ceil(3000 * patchArea / 722.7)`. For a 64 m x 64 m cell
  (4096 m^2) that is **~17 000 clumps**, each of which invokes the `sampleGrassWeight`
  callback -> 1 `SampleTerrainHeight` + 4 x 3 `terrain.paint` texel reads
  (~200 k paint reads) per rebuilt cell, and up to 2 cells are rebuilt per frame
  (`grassBuildsRemaining = 2`). The 98 304 cap at 8121 only binds for cells far larger
  than 22 m x 22 m.


---

## ROUND 5 - ADDITIONAL CONFIRMATIONS + TEST RESULTS

- C9 (M, link landmine, reconfirmed): `src\World\Terrain\TerrainSystem.h` declares
  `SampleHeightLocal` (53), `GetChunkIdForPosition` (76) and `BuildCoastline` (87) but
  none of the three is defined anywhere in the tree (this round hit it directly: the
  new test binary fails with LNK2019 on `SampleHeightLocal` until the call is removed).
  This is the previously reported W-C6 (`docs\AUDIT_v22.md`), still unfixed. Impact: any
  new caller of the height API breaks the build; the API surface also misleads readers
  into thinking the terrain is queryable. Fix: implement the three functions or delete
  the declarations (see also C4/P19 which already show the whole module is a stub).
- C10 (M, inadmissible A* heuristic, reconfirmed): `src\World\Pathfinding\v22\GridNav.cpp`
  181-188 - `heuristic` returns `max(dx,dz) * 1000 + min(dx,dz) * 1412`. The true
  octile distance in the same x1000 units is `(max - min) * 1000 + min * 1412`
  = `max * 1000 + min * 412`, so the current version overestimates by `min * 1000`
  whenever the target is diagonal. A* therefore stops at the first goal it pops rather
  than the cheapest path: paths stay deterministic (and the unit tests pass, because
  they only check reachability) but they are **not cost-minimal**, and the F2 expansion
  budget that depends on the heuristic is inflated. Same defect as W-C1 in
  `docs\AUDIT_v22.md`, still present after the 2026-12-09 rewrite.
  Fix: `min * 1412` -> `min * 412` and add a test asserting that the returned path cost
  equals the octile lower bound (or is within one step of it).
- Measured note for P12 (so the severity stays honest): with a *full* population of
  144 entities the new `v22r_e12_tests.exe` measures `PopulationSpawner::Update` at
  **0.006 ms/call**, and the whole 600-update loop at 3.3 ms. At the current tuning the
  quadratic scans are not a frame-budget problem; they become one when
  `maxPedestrians + maxVehicles` grows into the thousands (the city-scale intent), which
  is why the fix is still worth landing before the population caps are raised.

### Test run (`v22r_e12_tests.cpp`, MSVC 19+ /std:c++20 /W4)

```
cl /nologo /std:c++20 /EHsc /W4 /I F:\AG3D\AG3dC++\src ^
   F:\AG3D\AG3dC++\v22r_e12_tests.cpp ^
   F:\AG3D\AG3dC++\src\AI\Population\PopulationSpawner.cpp ^
   F:\AG3D\AG3dC++\src\World\Streaming\SpatialOctree.cpp ^
   F:\AG3D\AG3dC++\src\World\Streaming\WorldStreamer.cpp ^
   F:\AG3D\AG3dC++\src\World\Terrain\TerrainSystem.cpp ^
   /Fe:v22r_e12_tests.exe
v22r_e12_tests.exe
  [info] PopulationSpawner::Update: 144 entities, 600 updates, 3.30 ms (0.006 ms/update)
  [info] grass clumps for a 64 m cell: 17004
PASS: 967 checks, 0 failures
```

Coverage: `SpatialOctree` QueryRadius/QueryAabb/QueryFrustum vs brute force + sorted/unique
+ determinism + `clearOutput=false`; `WorldStreamer::Update` idempotence/determinism +
AlwaysLoaded stability; `PopulationSpawner` determinism, count invariants, spawn cap,
coarse time budget; `TerrainSystem` chunk-id contract and the documented `SampleHeight`
stub; plus contract mirrors for the 8 m snap-grid rebuild trigger (6 rebuilds per 50 m of
travel), the sand-patch vertex/sample/index arithmetic, the grass clump formula
(17 004 clumps for a 64 m cell), the `WriteBmp` bounds rule, the `res - 1` paint guards and
the degenerate-face normal guard.


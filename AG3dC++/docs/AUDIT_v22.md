# AG3D v22 Audit — crash root-cause, contracts, dead code, perf, determinism

Scope: read-only audit of `F:\AG3D\AG3dC++\src` (133 files), `F:\AG3D\AG3dC++\ENGINE_DOCS.md`, `CMakeLists.txt`, `tools\`, `docs\`, and `F:\AG3D\Release\editor_crash.txt`. No source file was modified; this document is the only file written.

Crash input (`F:\AG3D\Release\editor_crash.txt`): `0xC0000374` (STATUS_HEAP_CORRUPTION) raised in `RtlFreeHeap` -> `ucrtbase!free_base` -> `std::default_delete<ag3d::editor::Texture2D>::operator()` called from `EditorApp::Impl::Shutdown` (`EditorApp.cpp:2039` in the built binary; current source line `2038`, a 1-line drift). `WinMain` (`EditorMain.cpp:1702`) is just the top of the stack.

---

## 1. Crash root-cause analysis

### S1 (definitive, very high confidence): `whiteTexture` has TWO owners — double-free at shutdown

The crash is not an earlier buffer overrun; it is a deterministic double-`delete` of the same `Texture2D`.

Ownership chain:

1. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:1172` — `textureCache` is `unordered_map<string, unique_ptr<Texture2D>>`: **it owns** every texture returned by `CreateTexture`.
2. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:4211-4216` — `CreateTexture()` first checks `textureCache` and returns `found->second.get()` (a non-owning raw pointer) on a hit.
3. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:4218` — a fresh `unique_ptr<Texture2D>` is created.
4. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:4247`, `:4263`, `:4334` — on **every** success/failure path the `unique_ptr` is `std::move`d into `textureCache`. `:4333-4336` then returns the raw pointer to the caller; it is also pushed into `pendingTextures` (non-owning).
5. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:1170` — `std::unique_ptr<Texture2D> whiteTexture;` is a **second owning pointer**.
6. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:3398-3401` — `CreateWhiteTexture()` does `whiteTexture.reset(CreateTexture("__white", white, 1, 1));`, wrapping the cache-owned raw pointer in a second `unique_ptr`.
7. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:1851` — `Impl::Shutdown()` calls `textureCache.clear()`, deleting the `Texture2D` (and its `vector`/`string`/`ComPtr` members).
8. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:2038` — `whiteTexture.reset();` calls `delete` **again** on the dangling pointer. `default_delete<Texture2D>::operator()` -> `free()` -> heap header already freed -> `0xC0000374`. This exactly matches frame[10]/frame[11] of the log.

Corroborating details:
- `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:13670-13674` — public `Shutdown()` invokes `Impl::Shutdown()` and then `m_impl.reset()`; the double-free already happens inside `Impl::Shutdown`, so the later destructor is irrelevant.
- `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:13660-13664` — the **Initialize failure path** has the same bug: if `CreateWhiteTexture()` succeeds (`:1760`) and a later step fails, `m_impl.reset()` destroys `textureCache` (first delete) and `whiteTexture` (second delete). Any partial initialization also crashes.
- A repo-wide grep for `.reset(<expression>)` found only `:3400`, i.e. `whiteTexture` is the **only** aliased owner in the codebase; all other texture aliases (`foliageAtlas` `:1173`, `grassBladeMaskAtlas` `:1174`, `treeBark*` `:1175-1178`, `grassTexture`/`proceduralTerrainTexture` `:1152-1153`) are plain raw pointers and safe.
- `F:\AG3D\AG3dC++\src\Editor\Main\EditorMain.cpp:1706-1708` — the existing comment "Wait for all submitted work before EditorApp tears down mapped heaps ... (fixes shutdown heap corruption)" is a misdiagnosis: `g_app.WaitForGpu()` cannot prevent a CPU-side double-`delete`. The comment should be corrected with the fix.

**Concrete fix (minimal, preserves current API):**
- `EditorApp.cpp:1170`: change to `Texture2D* whiteTexture = nullptr;` (non-owning alias, consistent with the other cached texture aliases).
- `EditorApp.cpp:3400`: `whiteTexture = CreateTexture("__white", white, 1, 1); return whiteTexture != nullptr;`
- `EditorApp.cpp:12037`: replace `Texture2D* white = whiteTexture.get();` with `Texture2D* white = whiteTexture;`.
- `EditorApp.cpp:2038`: replace `whiteTexture.reset();` with `whiteTexture = nullptr;` (no delete) — or delete the line, since `textureCache.clear()` at `:1851` is the single owner.

**Preferred systemic fix:** make `textureCache` the sole owner and ban owning aliases: add a helper that only returns cached raw pointers (`GetOrCreateTexture`), convert all `unique_ptr<Texture2D>` members to raw pointers, and add a debug ownership check/assert that no `unique_ptr` is constructed from a `CreateTexture`/`LoadTexture` return value. Add a regression test (Initialize -> Shutdown, and a forced Initialize-failure path) under ASan/`_CrtSetDbgFlag` to catch double-free and use-after-free.

### S2 (medium): `CreateTexture` mip upload trusts `GetCopyableFootprints` without bounds validation

`F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:4257-4259` obtains `footprints/rows/rowSizes/uploadSize`; `:4304-4315` writes `uploadBytes + footprint.Offset + y*RowPitch` for every mip with no check that `Offset + RowPitch*mipHeight <= uploadSize`. D3D12 normally guarantees this, but a malformed driver/adapter or a future layout change would smash the upload heap and could corrupt adjacent allocator metadata. Fix: validate each footprint (`Offset`, `RowPitch >= mipWidth*4`, end offset) against `uploadSize` before the `memcpy` loop and fail cleanly.

### S3 (low): texture decode size is not validated before `DownscaleRgba`

`F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:1683-1688` copies `sourceWidth*sourceHeight*4` bytes from the caller buffer, and `:1708` indexes it; `:5641-5645` passes `texture.pixels.data()` with only `texture.width`/`height` (checked `:5628-5633`) but **no check that `texture.pixels.size() == width*height*4`**. `LoadTexture` (`:4400`, `:4409`) uses `stbi_load` which is self-consistent, so this is not the observed crash; packed assets could cause OOB reads. Fix: add the size check before `DownscaleRgba`.

### S4 (low, defensive): unchecked frame-index / particle-count writes

- `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:12081-12082` — `memcpy(frameCBMapped[frameIndex], &frame, sizeof(frame));` has no `frameIndex >= kFrameCount` guard, unlike `:8167`, `:9409`, `:9542`. Today `frameIndex` comes from `swapchain->GetCurrentBackBufferIndex()` with `kBackBufferCount = 2` (`EditorMain.cpp:125`, `:610`, `:673`), matching `kFrameCount = 2` (`EditorApp.cpp:100`), so it cannot fire — but add the same guard for safety.
- `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:13053-13055` — `memcpy(sandParticleVertexMapped[frameIndex], ..., size*sizeof(MeshVertex))` relies on the particle caps at `:8821`, `:8853`, `:8947`, `:8968` rather than an explicit `vertexCount <= kMaxSandParticleVertices` check against the buffer created at `:8591-8592`. Arithmetic shows capacity is sufficient (512*24 + 512*24 = 24576; dust billboards replace rather than add octahedra), but add an assertion/clamp so a future particle source cannot overflow the upload heap.
- `F:\AG3D\AG3dC++\src\Editor\Main\EditorMain.cpp:1406-1409` — `_snprintf_s(..., _TRUNCATE)` returns `-1` on truncation and the result is added to `written`; with a 4096-byte buffer and the `written < sizeof(buffer)-400` guard no OOB occurs today, but use the non-truncating return convention or recompute `written` explicitly.

Negative findings (searched, no corruption pattern found): no raw `new[]`/`delete[]`, no `malloc/free`, no manual `Release()/AddRef()`, no `memcpy` in `src/PCG`, `src/Renderer`, `src/World`, `src/Environment` or `src/Assets`. All `memcpy` sites in `EditorApp.cpp` (`:506-559`, `:3388`, `:4309`, `:4424`, `:4431`, `:4481`, `:4488`, `:4715`, `:5409`, `:5412`, `:5586`, `:5588`, `:6166`, `:8201`, `:9535`, `:9733`, `:12082`, `:13053`) were inspected; sizes match their destination buffers. `FoliagePhysicsCB` is 1280 bytes by construction (`EditorApp.cpp:209-215`, 64 colliders × 16 B + 30 × 16 B) and its only write (`:8201`) uses `sizeof(constants)`. Map/Unmap pairs are balanced in `Shutdown` (`:1895-1907`, `:1916-1929`, `:2000-2037`). The sand/frame `kFrameCount` loops are correctly bounded.

---

## 2. Contract violations

Contracts from `F:\AG3D\AG3dC++\ENGINE_DOCS.md:179-181`.

| Contract | Status | Evidence / issue |
| --- | --- | --- |
| Y-up | OK | `BuildingGenerator.h:8` (`Y = 0` street level); `EditorApp.cpp:9832` uses up `(0,1,0,0)`; no Z-up code found. |
| Left-handed | OK | `EditorApp.cpp:9834` `XMMatrixPerspectiveFovLH`, `:11989` `XMMatrixOrthographicLH`, `:9832` `XMMatrixLookAtLH`; `BuildingGenerator.h:8`. |
| CW winding (`FrontCounterClockwise=FALSE`) | OK in code, stale doc | `EditorApp.cpp:2790` and `:3132` explicitly set `FALSE`; all other PSOs leave the D3D12 default. Building quads emit `(0,2,1)/(0,3,2)` (`BuildingGenerator.cpp:211-234`) which is CW in screen space with Y-down. OBJ faces keep their CCW input order (`EditorApp.cpp:735-739`), which is correct for D3D12 default front-face. `EditorMain.cpp:5-8` still carries a **v16 build stamp** ("rebuilt 2026-12-07") in a v21/v22 tree — update or remove. |
| `BuildingVertex` == 48 B | OK | `BuildingGenerator.h:52-58` `static_assert`; cross-checked against `MeshVertex` in `EditorApp.cpp:6158-6159`. |
| Monotonic tier taper (upper ⊆ lower) | OK code, weak guard | `BuildingGenerator.cpp:1131-1168` clamps every upper footprint to the lower one and repairs degenerate widths to ≥1.5 m. The final invariant check is `assert` (`:1164-1168`), **disabled in Release**; the clamping itself is unconditional, so behavior is correct, but convert the assert into a runtime validation that returns an error for future archetypes. |
| C++20 | OK | `CMakeLists.txt:4-5` `CMAKE_CXX_STANDARD 20` / required; `std::span` uses are C++20 (`SpatialSpline.h:31`, `ActiveRagdoll.h:151`, `SpatialOctree.h:70`). |
| D3D12 | OK | `CMakeLists.txt:345` links `d3d12`; renderer is D3D12-only (`src/Renderer/D3D12Device.h:15-29`). |
| Shader model 5.0 | OK in build, violation in docs | All compiles use `vs_5_0`/`ps_5_0` (`EditorApp.cpp:2540-2601`, `:2606-2627`, `:2971`; `tools/validate_shaders.py:27-79`; `tools/v21_verify.cmd:67-89`). **But** `F:\AG3D\AG3dC++\Website\index.html:200` advertises "Shader Model 6.0+" — contradicts the 5.0 contract and the actual `fxc` targets. Fix the website text to SM5.0. |
| 33.3 ms/frame (30 FPS) on RDNA 3.5 / Series S | Not demonstrated; partial conflict | No automated 33.3 ms gate exists. Only CPU logs: `EditorMain.cpp:1659-1673` (ui/submit/frame) and `EditorApp.cpp:11560-11578` (RENDER breakdown). `Website/index.html:146` says a vague "30–60 FPS (RDNA 2 / 3.5)". `ReHumanLod.h:31` hard-codes a **16.667 ms** budget and `ReHumanPanel.cpp:382,385` labels results "60 fps budget" — inconsistent with the 33.3 ms Series S target (over-restrictive, not a breach of the budget itself). `ReHumanLod.cpp:36-66` estimates are planning numbers, not measurements (`docs/REHUMAN.md:134-136,211-213`). Recommend a Series S / RDNA 3.5 capture that asserts `frameMs <= 33.3` and parameterize the ReHuman budget per platform. |

Additional note: `EditorApp.cpp:13670-13674` / `:1848-2038` still tears down CPU-owned GPU resources based only on `WaitForGpu()` (EditorMain.cpp:1707), which does not address S1.

---

## 3. TODOs / dead code / stubs

- `F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.cpp:86-95` — the only `TODO` in `src/`: nine serialization sections (terrain chunks, model refs, interiors, map icons, buildings, road splines, vehicles, missions, audio) are not written. Corresponding parameters are commented out at `:66-74` and `archive.section_count = 0` at `:79`; saved `.agproj` files silently lose all scene content.
- `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:11599-11604` — full ReHuman pose is computed every frame and discarded (`(void)pose` at `:11603`); skinned rendering is explicitly unwired (`docs/REHUMAN.md:207-210`). Either render it or gate the update behind a flag.
- `F:\AG3D\AG3dC++\src\PCG\BuildingGenerator.h:37` — `#include <random>` is unused; the generator uses its own `Rng` (`BuildingGenerator.cpp:100-127`).
- `F:\AG3D\AG3dC++\src\Editor\Main\EditorMain.cpp:5-8` — stale v16 build-stamp comment in a v21+ tree.
- `F:\AG3D\AG3dC++\src\World\Map\InteractiveWorldMap.cpp.new` — stray backup file in `src/`; not part of the build, should be removed from the source tree.
- `F:\AG3D\AG3dC++\src\Physics\Ragdoll\ActiveRagdoll.cpp:42-43`, `AI\Population\PopulationSpawner.cpp:110`, `AI\Core\TaskFSM.cpp:134,149,166,193,211` — unnamed/unused parameters; intentional no-ops, but they hide unimplemented behavior (e.g. `dt` is not used by the FSM, timing is driven by `m_substateSeconds` elsewhere).
- `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:249` (`extra3.w` "unused"), `:6236` `(void)debris;`, `:1589`/`:11613` one-shot static logging flags; `World\Map\InteractiveWorldMap.h:66` (`height_unused`); `Shaders\BuildingPBR.hlsl:50` (`Extra2` unused by default); `Shaders\Terrain.hlsl:41` (FoliageParameters.w unused). Minor reserved-field/stub noise.
- `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:8506`, `:10122`, `:11506`, `:11531` — `LoadTexture(...)` results discarded; these are deliberate texture prefetches, but undocumented and indistinguishable from dead calls. Add a `PrefetchTexture()` wrapper or a comment.
- `F:\AG3D\AG3dC++\src\Core\Math\AGMath.h:73` — `ApproxEqual()` is defined but has **zero call sites** in `src/` (see §5).

---

## 4. Perf hotspots (frame-budget risks)

Per-frame allocations / repeated work in the 3D path:

1. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:11844-11882` — every frame, for **every** entity, rebuild `world` matrix, `inverseWorld`, and a conservative AABB from 8 transformed corners, even for static entities whose transform never changes. Dirty-flag this per entity; reuse cached bounds.
2. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:11897` — `LoadTexture((assetRoot / "Textures" / "grass.bmp").string(), 512)` allocates an `fs::path` + `std::string` + key string (`LoadTexture` key concat at `:4393`) every frame. Same pattern per entity at `:12686-12688`. Cache a `Texture2D*` handle at load/resize time.
3. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:13445-13446` (`std::vector<LineVertex> lines; reserve(512)`), `:12784-12785` (`visibleBuildings.reserve(...)`), `:13509-13510` (`visibleNodes.reserve(...)`) — three heap allocations per frame for scratch containers. Hoist to reusable `Impl` members with `clear()`.
4. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:13008-13055` — up to ~15k `MeshVertex` push_backs + a ~735 KB `memcpy` per frame for particles; plus `std::sort` of up to 512 dust particles at `:13031-13041` recomputing squared distance in the comparator (comparator called O(n log n) times). Precompute key/distance once, sort indices, and cap drawn dust by screen size.
5. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:12822-12828` — `UploadBuildingLod()` is called **inside the render loop** on LOD change; it performs procedural mesh generation and D3D12 `CreateCommittedResource` (`CreateMesh`, `:4415-4454`) mid-frame. Pre-warm all LODs off the render path or budget N uploads per frame.
6. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:7614-7638` — camera-grid crossing rebuilds a ~129×129 sand LOD patch with 5 `SampleTerrainHeight` calls per vertex (~83k samples) and new GPU buffers in one frame; amortize across frames / reuse buffers.
7. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:11582-11605` — ReHuman `Update()` for every character every frame with the result discarded (also §3).
8. `F:\AG3D\AG3dC++\src\Editor\Main\EditorMain.cpp:1684-1689` — `std::getenv("AG3D_QUIT_AFTER")` and `std::atol` every frame; cache once at startup. `EditorMain.cpp:1646-1656` and `EditorApp.cpp:11816-11820` issue multiple `steady_clock::now()` calls per frame for profiling; gate behind a debug flag for release.
9. O(n²) generation-time (not per-frame but visible as hitches): `CityRoadGridGenerator.cpp:1200-1217` (restart-after-erase collinear cleanup), `:155-168` `IsSimplePolygon()` edge-pair intersection, `:180-190` `ContainsPointOrBoundary()` called per candidate. For 4096-point boundaries this is ~16M edge tests. Use a sweep-line/spatial index.
10. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:8190-8199` — foliage collider loop continues scanning all entities after `count >= kMaxFoliageColliders` (`:8191` uses `continue`); use `break`. Minor.

No measured evidence was available to assert that the 33.3 ms budget is met; see §2.

---

## 5. Determinism violations

Rules: `F:\AG3D\AG3dC++\ENGINE_DOCS.md:143-149` (no `rand()`/time in simulation, all RNG via `DeterministicRng` with explicit seeding, `ApproxEqual` for float comparisons, fixed/substepped timestep).

- **No `rand()`, `srand()`, `std::random_device`, `std::mt19937`, `time()`, or `GetTickCount()` anywhere in `src/`.** The only wall-clock calls are `std::chrono::steady_clock` in the editor/UI layer (`EditorMain.cpp:617,626,776,794,1646,1654,1656`; `EditorApp.cpp:11816,11818`) for frame pacing/timing, which `ENGINE_DOCS.md:4` explicitly isolates from simulation — acceptable.
- **V1 (real): PCG uses a private RNG instead of `DeterministicRng`.** `BuildingGenerator.cpp:100-127` defines `class Rng` (xorshift32) and uses it throughout (`:602-1189`, `:3529-3793`). It maps seed `0` to `0x9e3779b9u` (`:102`), whereas the engine RNG maps `0` to `0x6D2B79F5u` (`AGMath.h:874-875`), so the same seed produces different streams in PCG vs gameplay. Fix: use `ag3d::DeterministicRng` from `Core/Math/AGMath.h` (or alias it in PCG) and keep one zero-seed convention; delete the local class and the unused `<random>` include.
- **V2 (soft): stateless hash used instead of `DeterministicRng`.** `CityRoadGridGenerator.cpp:67-75` `Hash01(seed ^ salt)` (used at `:813,821,897-1299`) is deterministic and explicitly documented as such, but is a second randomness mechanism. Either accept and document it as a stateless deterministic hash in `ENGINE_DOCS.md`, or express it through `Hash32`/`HashCombine` from `AGMath.h:864-866`.
- **V3 (maintenance risk): four duplicate `DeterministicRng` classes.** `Core/Math/AGMath.h:872-907`, `AI/AIMath.h:142-166`, `Environment/Atmosphere/AtmosphereMath.h:236-256`, `Gameplay/Weapons/GameplayMath.h:181-205`. All implement the same xorshift32 but with different method sets (`NextRange`/`NextInt` only in AGMath; `NextSignedFloat` only in AI/Gameplay). "The provided DeterministicRng" is ambiguous; future divergence would break cross-module determinism. Consolidate to one definition in `AGMath.h` with the union of helpers and `using` aliases in the domain headers.
- **V4: `ApproxEqual` is unused.** `AGMath.h:73` defines it; no simulation call site uses it. Direct float comparisons in simulation-side code include `PlayerController.cpp:321` (`input.moveForward != 0.0f`) and `ActiveRagdoll.cpp:71` (`m_tuning.gravity == 0.0f`). These are input/tuning gates rather than computed-result comparisons, but guideline #4 is not being followed. Adopt `ApproxEqual` for computed float predicates or narrow the guideline to explicitly exempt input/config gates.
- **V5 (minor): timestep precision.** `Physics/Vehicles/VehicleHandling.cpp:11` uses a hard-coded `dt = 0.016f` ("60 FPS") instead of `1.0f/60.0f` (0.016666...), a ~4% period error if used as the simulation step. Replace with the shared fixed step (`ENGINE_DOCS.md:149`).
- Non-violation worth recording: `EditorApp.cpp:8854`, `:8873-8875`, `:8948` derive particle scatter from accumulated render `time`; this is editor-only visual randomness (`ENGINE_DOCS.md:4` allows it), but it must not be copied into a simulation module.

---

### Priority actions

1. Fix the `whiteTexture` double ownership (S1) — this is the crash.
2. Add a Initialize/Shutdown + forced-failure regression test under ASan.
3. Correct the misdiagnosis comment at `EditorMain.cpp:1706-1707`.
4. Consolidate `DeterministicRng` and PCG's `Rng` (V1/V3); fix the SM6.0+ website claim.
5. Address the top per-frame allocations/hitches (§4) before re-measuring the 33.3 ms target.

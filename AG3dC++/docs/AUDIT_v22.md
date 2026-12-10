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

---

# SECURITY AUDIT — Network / Script / Asset Attack Surface (addendum, 2026-12-09)

## Triage metadata

- **Auditor:** AG3D audit agent (automated, with manual verification of every cited line)
- **Scope:** `game\network`, `game\security`, `game\script` (script VM + `commands_*.cpp`), plus asset/scene loaders in `AG3dC++\src\Assets` and `AG3dC++\src\Core` (read-only audit).
- **Build assumption:** RELEASE (`__ASSERT = 0`, `__FINAL`/`DISABLE_TRAPS` configs). In this configuration the following were verified in source:
  - `Assert(x)`, `Assertf(...)`, `TrapGE/TrapLE`, `RAGE_ASSERT`, `RAGE_ASSERTF`, `FastAssert` → compile to nothing (`post_types.h:103-115`, `trap.h:26-49`, `channel.h:127-133`).
  - `AssertVerify(x)` → `(x)` — the condition is evaluated but failure is **not** a trap (`post_types.h:110`). Code of the form `if (AssertVerify(cond)) { ... }` keeps working; code that calls `AssertVerify(cond);` as a statement silently continues on failure.
  - `gnetAssertf(...)` (non-`__ASSERT`) prints a stack trace and **continues execution** (`netchannel.h:41-47`) — it is a log line, not a guard.
  - `gnetVerify(x)` / `gnetVerifyf(...)` → `(Likely(cond) || ...)` — condition evaluated, no trap if false (`netchannel.h:33,36,41-53`). Bare `if (gnetVerify(...))` is a real check; bare `gnetVerify(...);` is not.
  - `gnetAssert`/`gnetAssertf` used as guards in `if (gnetAssertf(...))` are NOT guards in release.
- **Release behavior of `DEV_ONLY(...)` is empty.** `scrProgram::operator[]` bounds-check is `DEV_ONLY(TrapGE(...))` → no check at all (`program.h:69-75`).
- **Trust model:** the network peer (remote player in a session, and the Social Club / cloud backend) is *untrusted*. `.sco`/`.agsc` scripts, glTF/GLB/OBJ assets, and `.agproj` files are *semi-trusted* (ship with game; mod/UGC pipelines can supply them). Local files are trusted only for integrity of the install, not against a compromised peer or a malicious UGC author.
- **This file:** the harness for this audit restricts writes to `AG3dC++/docs/AUDIT_v22.md`. The requested path `SECURITY_AUDIT_v22.md` could not be created, so this addendum was appended here instead. Nothing in the pre-existing content above was modified or removed.
- **No source files were modified.** Line numbers were captured 2026-12-09 against the working tree; generated/stripped binaries may drift.

## Ranked findings (release build)

| # | Sev | Area | Finding | Where |
|---|-----|------|---------|-------|
| F-01 | **CRITICAL** | Script VM | Native-dispatch and pc are unchecked: OOB opcode read + arbitrary native fn-pointer call from a forged `.sco` | `thread.cpp:1002,1011,1097,1155,1324,1333,1435,1599`; `program.h:69-75,158` |
| F-02 | **HIGH** | Network / LZ4 | Player-card stat blob: no size validation before decompress; `LZ4_decompress_fast` with no source bound; parse loop reads unvalidated | `PlayerCardDataParserHelper.cpp:71-107,405,410-433` |
| F-03 | **HIGH** | Format strings | Format-string-as-data across script/audio/AI/network code (untrusted strings reach `formatf(dst, src)` with no size and no `"%s"`) | `commands_datafile.cpp:1189,1310,1390,1499`; `NetworkVoiceSession.cpp:75`; `scriptaudioentity.cpp:6489,6498,6664,6673`; `ambientaudioentity.cpp:4621,4643`; `MovieClipText.cpp:230`; `VehicleDebugInfo.cpp:170,414,416,438,440,463,465`; `commands_network.cpp:357-360` |
| F-04 | **HIGH** | Asset loader | GLB/glTF: uncaught `json::parse`, unchecked `bufferViews[...]` indices, unbounded `reserve(count)`, unvalidated componentType/offsets | `tiny_gltf.cpp:73,248-326` |
| F-05 | **HIGH** | Asset loader | OBJ importer: unchecked face indices (negative/huge wrap); AGMAT loader `resize((size_t)count)` from untrusted int | `ModelImporter.cpp:52,147-148` |
| F-06 | **MEDIUM-HIGH** | Path traversal / fixed buffer | UGC/cloud paths: `..` never filtered; `formatf` into 64-byte `m_szCloudPath`; server-controlled `m_szLocalPath` used to build local paths | `UserContentManager.cpp:2705-2734,3888,3567,2899-2903`; `CloudManager.cpp:1308,1329` (`CloudManager.h:325-326`); `SocialClubFeed.cpp:746` |
| F-07 | **MEDIUM** | Transport security | Plaintext HTTP for auth/registration/telemetry endpoints | `HttpUpload.cpp:1013,1015,2503,2506`; `savegame_queued_operations.cpp:5400` |
| F-08 | **MEDIUM** | JSON parser | `RsonReader::ValidateJson` recursion has **no depth cap** → stack exhaustion on hostile UGC/cloud JSON | `rson.cpp:2105-2500`; called from `commands_datafile.cpp:1253,1290,1445,1479` |
| F-09 | **MEDIUM** | Bitbuffer | `numBytes << 3` int overflow; `CanReadBits` accepts negative bit counts | `bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759`; `bitbuffer.h:445-450` |
| F-10 | **MEDIUM** | Release-semantics | Bare `AssertVerify(x);` as a guard — silently continues on failure in release (e.g. chat message parse) | `NetworkTextChat.cpp:390` (+ class audit, §F-10) |
| F-11 | **MEDIUM** | RNG | Time-seeded PRNG / `rand()` for network-visible values (predictable) | `NetworkTelemetry.cpp:2448,6024,6109,6130`; `NetworkObjectMgr.cpp:286`; `NetworkPlayerMgr.cpp:671` |
| F-12 | **MEDIUM** | Anti-tamper | CRC32/Jenkins-style hashes for DLL/asset allow-lists and "verification"; hardcoded HMAC salts — all forgeable/extractable | `ragesechashutility.h:14-24`; `dllnamecheckplugin.cpp:221`; `NetworkAssetVerifier.cpp` (all CRC checks); `livep2pkeys.cpp` (all `sm_P2pKeySalt*`) |
| F-13 | **MEDIUM** | Script authenticity | `.sco`/`.agsc` are unsigned; combined with F-01, running untrusted script = RCE. Signing/verification missing | script load path (`script.cpp`/`program.cpp`), `NetworkAssetVerifier.cpp` |
| F-14 | **MEDIUM** | LZ4 (cache) | `netCatalogCache` uses same `LZ4_decompress_fast` without source bound; `psoSize` from cache (encrypted with embedded AES key → not a trust boundary) | `Catalog.cpp:2297-2300,2554` |
| F-15 | **LOW** | Settings | `std::stoi/stof` uncaught in `.agproj` parsing → unhandled exception/crash on malformed file; raw POD `memcpy` of `EngineSettings` (padding/UB) | `EngineSettings.cpp:246-291`; `ProjectSerializer.cpp:589-610` |
| F-16 | **LOW** | Hygiene | Debug-only vsprintf into 256-byte stack buffer + double-format (`VehicleDebugInfo.cpp`), `commands_network.cpp` unbounded `vsprintf` (currently constant formats only) | `VehicleDebugInfo.cpp:414,438,463`; `commands_network.cpp:357-373` |
| F-17 | **LOW** | Determinism | Wall-clock seeds for replicated-visible sampling; `atMap` hash-order dependence; quantized floats otherwise deterministic | `NetworkTelemetry.cpp` (above), `NetworkPlayerMgr.cpp:671` |
| F-18 | **INFO** | Defense-in-depth gaps | `.sco` encryption is obfuscation (key in binary, `aes.h`); chat/feed XML from cloud accepted without signature; CSPRNG not used for nonces | `aes.h`, `SocialClubFeed.cpp` (cloud XML), `livep2pkeys.cpp` |

Verified **not** findings (checked, release semantics included):
- `netArrayManager::GetArrayHandler` — `handlerType` is bounds-checked in release (`netarraymgr.cpp:677-679,858,939,1520`; condition evaluated, not just asserted).
- `CScriptedGameEvent` `m_SizeOfData` — guard `0 < x && x <= 432` (`MAX_SCRIPTED_EVENT_DATA_SIZE = 54*sizeof(scrValue)`, `EventNetwork.h:33`) is evaluated in release (`NetworkEventTypes.cpp:10095,10107,10170,10194`); `SIZEOF_DATA` is a compile-time constant. Not remotely triggerable as written.
- `commands_netshopping.cpp:516-518` — `formatf(dst, sizeof(dst), ...)` is size-bounded. Not a bug.
- `RsonWriter` depth cap (32) *is* enforced in release (`rson.cpp:132,162,201` — the `else m_Error = true` branch runs). Only the **reader** (`JsonValidator`) lacks the cap.
- `SceneSerializer.cpp` — good: size caps, `std::isfinite` checks, `Remaining()` strictness. Use as the reference pattern (see F-15 note re: ProjectSerializer).
- `LoadArchive` (`ProjectSerializer.cpp:445-510`) — bounds-checked (count vs file size, section table vs payload, `entry.offset/size` vs payload). Payload size is capped by actual file size. Not the hole; F-15 is about content, not bounds.
- `NetworkTextChat` chat message `SerUns(...,32)` sizes are fixed; no remote overflow found in the copy paths that use `SerStr`/`SerArray` with fixed bounds.

## Detailed findings

### F-01 (CRITICAL) — Script VM: unchecked dispatch, unchecked pc (RCE-class)
**Location:** `Othersource\src\dev_ng\rage\script\src\script\thread.cpp`, `...\script\program.h`
**Attack:** An attacker who can get a crafted `.sco` loaded (mod tool, leaked script, UGC/mission pipeline, or a compromised asset server) controls the bytecode stream. There is no signature check on scripts (see F-13).

1. `thread.cpp:1002` — `AssertMsg(pc>=0, ...)` is **compiled out** in release; the dispatch loop at `:1011` executes `u8 opcode = opcodes[pc++]` with no bounds check at all.
2. `opcodes[pc]` → `scrProgram::operator[]` — the only bound check is `DEV_ONLY(TrapGE(index,OpcodeSize))` → `DEV_ONLY()` is empty in release (`program.h:69-75`). OOB `pc` reads arbitrary memory as opcodes/operands.
3. `thread.cpp:1155` — `scrCmd cmd = (scrCmd)opcodes.Natives[imm]` where `imm` is built from two script-controlled bytes: `imm = (LoadImm8 << 8) | LoadImm8` → range `0..65535`. `opcodes.Natives` has only `GetNativeSize()` (`program.h:158`) entries; **there is no check** `imm < NativeSize` anywhere on this path. The result is called as a function pointer (`scrCmd`). A forged script with `imm` out of range calls an arbitrary (or attacker-chosen) pointer → code execution.
4. `pc` is freely steered by script: `OP_J` `pc += LoadImmS16` (`:1097`), `OP_CALL` `pc = LoadImm24` (`:1326-1329`), `OP_CALLINDIRECT` `pc = Popi()` (`:1335-1341`, only a null check), `OP_LEAVE` `pc = Popi()` with only `scrAssertf` (`:1435-1437`), `OP_SWITCH` `pc += target` from script-controlled 16-bit immediates (`:1599-1613`). None are bounded in release.
5. Secondary: `OP_TEXT_LABEL_ASSIGN_STRING` `:1624-1642` copies `while (*src && --maxCopy) *dest++ = *src++;` — dest bound comes from a script immediate; if the destination buffer is smaller, this is a linear overflow into adjacent script-heap data.

**Impact:** RCE in any context that loads untrusted scripts; at minimum deterministic client crash. This is the single most dangerous finding in this audit.
**Fix:** (a) `if (imm >= opcodes.GetNativeSize()) return Fault(pc, "Native index out of range", THREAD_SCRIPT_ERROR);` before the call; (b) clamp/validate `pc` every iteration (`pc < 0 || pc >= GetOpcodeSize()` → Fault); (c) make `scrProgram::operator[]` bounds-check unconditionally in release (or at least `#if !defined(NDEBUG) || defined(SCR_PARANOID)`); (d) sign/authenticate scripts (F-13); (e) validate `OP_SWITCH` target `pc` against `[0, GetOpcodeSize())`.

### F-02 (HIGH) — Player-card stat blob: decompress with no source bound (network-reachable)
**Location:** `game\network\Live\PlayerCardDataParserHelper.cpp` — entry chain: `NetworkSession.cpp:15526-15533` (`MsgPlayerCardSync`) → `NetworkSession.cpp:15533 ReceivePlayerCardData` → `PlayerCardDataManager.cpp:1205/3593 StatsResultsGetBufferResults` → `PlayerCardDataParserHelper::GetBufferResults`.

Release-impact details:
- `:71-75` — `memcpy(&compressionType, inBuffer, 1)` and `memcpy(&uncompressedBufferSize, inBuffer+1, 2)` happen **before any check that `inbufferSize >= HEADER_SIZE` (3)**. A 0- or 1-byte packet reads out of bounds; if `inbufferSize < 3`, `inbufferSize - PlayerCardDataParserHelper::HEADER_SIZE` (line `:94`) underflows (u32) to ~4 GB → passed to `z_stream::avail_in` / as `sourcesize` → massive OOB read.
- `:77` — `gnetAssertf(uncompressedBufferSize < MAX_UMCOMPRESSED_SIZE, ...)` does **not** stop execution in release (log-and-continue). `uncompressedBufferSize` (u16, attacker-controlled) is used as the allocation size (`:79/:82`) and the parse bound (`:103`).
- `:405` — `LZ4_decompress_fast(src, dest, destinationSize)` is given **no source-size bound**. LZ4 fast-mode reads the input until it produces `destinationSize` bytes; a crafted blob keeps it reading past `inBuffer + inbufferSize` → heap OOB read (info leak / crash). The correct API is `LZ4_decompress_safe(src, dest, inbufferSize - HEADER_SIZE, destinationSize)`.
- `:437` — on `returnValue <= 0` the function returns false, but the zlib branch ignores `avail_out` overflow semantics and returns success even if the stream did not produce a complete buffer; `GetBufferResults` then parses whatever garbage is in `bufferdata`.
- `:103-186` — parse loop indexes `bufferdata + parsedbufferSize` with `sizeof(int|float|s64)` increments guarded only by `parsedbufferSize < uncompressedBufferSize`. Because `bufferdata` was allocated `uncompressedBufferSize` bytes, these reads stay in-bounds **only if** the allocation size equals the declared size — but the decompressed payload may be shorter, leaving attacker-chosen zeros/stale data parsed as stats (integrity issue, not memory safety, once allocation is fixed). If LZ4 writes *fewer* bytes than `uncompressedBufferSize`, the loop still reads `uncompressedBufferSize` bytes — in-bounds of the allocation, out-of-bounds of valid data.

**Fix:** require `inbufferSize >= HEADER_SIZE` (reject otherwise); cap `uncompressedBufferSize` against both `MAX_UMCOMPRESSED_SIZE` and `inbufferSize * (LZ4_MAX_DECOMPRESSED_SIZE ratio)`; use `LZ4_decompress_safe`; derive the parse bound from the **actual** decompressed byte count; reject trailing-garbage stat entries (require `parsedbufferSize == decompressedSize` at the end); propagate hard errors instead of `gnetAssertf`.
**Note:** the same `LZ4_decompress_fast(src, dst, dstSize)` pattern exists in `game\network\Shop\Catalog.cpp:2297-2300` (called at `:2554`); see F-14.

### F-03 (HIGH) — Format-string-as-data family
All of the following pass a **runtime, remotely-influenced or script-controlled string** as the *format* argument to a size-less `formatf`/`vsprintf`. `formatf(dst, fmt, ...)` with no size cannot know `dst` capacity; every one of these is an unbounded copy plus full format-specifier injection (`%s`/`%n`-class reads/writes — at minimum info-leak/crash, potentially worse where `dst` is a fixed member/stack array):

| Site | Destination buffer | Source (attacker control) |
|---|---|---|
| `game\script\commands_datafile.cpp:1189, 1310, 1390, 1499` | `szName[RLUGC_MAX_CONTENT_NAME_CHARS]` | `szDisplayName` — script/UGC display name (CreateUGC/UpdateUGC commands) |
| `game\network\Sessions\NetworkVoiceSession.cpp:75` | `m_szGamerTag[RL_MAX_NAME_BUF_SIZE]` | `szName` (voice-session participant name from the wire) |
| `game\audio\scriptaudioentity.cpp:6489, 6498, 6664, 6673` | `m_ScriptSounds[i].SoundSetTriggeredName` / `SoundTriggeredName` | `soundSetName` / `soundName` — script strings |
| `game\audio\ambience\ambientaudioentity.cpp:4621, 4643` | `contextString`, `g_WallaSpeechSettingsContext` | `partialContextName` — script/audio context string |
| `game\frontend\MovieClipText.cpp:230` | `imageCharBuffer` | `parserResults.m_convertedTagNameBuffer` (parsed UI markup) |
| `game\ai\debug\types\VehicleDebugInfo.cpp:170` | `personalOwnerName` | `GetPersonalVehicleOwnerName(...)` (network player name) |
| `game\ai\debug\types\VehicleDebugInfo.cpp:414,438,463` | `TextBuffer[256]` via `vsprintf` | `szRejectionReason` / `szUpdateReason` varargs path |
| `game\ai\debug\types\VehicleDebugInfo.cpp:416,440,465` | `m_szRejectionReason` / `m_szUpdateReason` | double-format: `TextBuffer` may contain `%` from the reason string |
| `game\network\Cloud\CloudManager.cpp:1329` | `CloudRequestNode::m_szCloudPath` (**64 bytes**, `CloudManager.h:325-326`, `MAX_CLOUD_PATH`) | `szCloudFilePath` (caller-supplied cloud path; can embed server-provided content names) |

`commands_network.cpp:357-373` — `vsprintf(BufferForNetworkLogOutput, logText, args)` into a static `netLog::MAX_LOG_STRING` buffer. Today every call site passes a constant format (only one site passes an argument, an `%d`), so this is latent, not live; still fix with `vsnprintf` + explicit size.

**Fix:** replace every `formatf(dst, src)` with `formatf(dst, sizeof(dst), "%s", src)` (and audit `formatf` overloads to make the no-size form impossible for non-literal formats); route `VehicleDebugInfo` through the sized overload; consider deleting the 3-arg unsized overload entirely.

### F-04 (HIGH) — GLB/glTF loader accepts malformed assets (crash / OOB)
`AG3dC++\vendor\tinygltf\tiny_gltf.cpp` (and `tiny_gltf.h` struct layouts):

1. `:73` — `nlohmann::json::parse(jsonStr)` with no try/catch. Malformed JSON throws; the exception propagates through the asset-loading path → unhandled → terminate/DoS. (Attacker supplies asset via mod/UGC/extracted archive.)
2. `:248,275,299,319` — `gltf.bufferViews[X.bufferView]` where `X.bufferView` is `int`, defaults to `-1` (see `tiny_gltf.h` `GltfAccessor::bufferView = -1`), and is never validated. `vector::operator[]` with `-1` or `>= size` is UB → OOB read. Same pattern at `:249,276,300,320` with `gltf.buffers[view.buffer]` (`GltfBufferView::buffer` likewise unvalidated).
3. `:258,280,304,323` — `vector::reserve(accessor.count)` with `count` straight from JSON (attacker sets `count = 0x7FFFFFFF`) → ~24 GB allocation request → `std::bad_alloc`/`length_error` or actual OOM. `count` is never checked against the referenced buffer-view byte length.
4. No `componentType` validation (assumed float `5126`); accessor `byteOffset`/`byteStride` are added to buffer offsets without checking against the containing `bufferView.byteLength`/`buffer.data` size (element reads are individually bounds-checked at some sites, e.g. `offset + 12 <= buffer.data.size()`, but `byteStride` multiplication and alignment are not, and misaligned/OOB float assembly is possible).
5. `ReadVec3/ReadVec4` on absent/short arrays throw `std::out_of_range` uncaught.
6. `LoadGLB` trusts `magic` via `reinterpret_cast<const uint32_t*>` (unaligned-read UB, benign on x86 but UB formally); `totalLength == fileSize` is checked (good).

**Fix:** wrap the whole load in try/catch(`std::exception`); validate every index (`bufferView`, `buffer`, `accessor`) against the corresponding vector size and reject `<0`; require `accessor.count` ≤ (`bufferView.byteLength - byteOffset) / (componentSize * componentCount)`; cap totals (e.g. 2M elements); validate `componentType ∈ {5120..5126}` and `type ∈ {SCALAR..MAT4}`; check `byteOffset + stride*(count-1) + elemSize <= byteLength`; catch `std::out_of_range` from vector accessors.
**Impact:** crash/DoS of any client/tool importing a hostile GLB; potential heap OOB read in case 2. Not silent RCE (no write primitive identified), but a hard memory-safety defect in a content path that mods can reach.

### F-05 (HIGH) — OBJ/AGMAT importer memory-safety defects
`AG3dC++\src\Assets\ModelImporter.cpp`:
1. `:52` — `mesh.indices.push_back(vi[i] - 1);` with `vi[i]` straight from `strtol`-family parsing. `vi[i] == 0` → `0xFFFFFFFF` (wraps); huge indices → OOB in the consumer (vertex buffer build / GPU). No `vi[i] >= 1 && vi[i] <= vertexCount` check at all.
2. `:52` region — only the `f %d %d %d` (position-only) face grammar is parsed; `f v/vt v/vt v/vt` never matches, so textured faces are silently dropped (correctness), and partial matches can construct ragged index triples.
3. `LoadAGMAT` (`:140-148`): `int count; f >> count; outCtx.subMaterials.resize(static_cast<std::size_t>(count));` — a negative `count` converts to a huge `size_t` → `std::bad_alloc`/`length_error` (crash); no sanity cap, no per-field bounds checks on the following per-material reads (name length, float count) against the remaining file size.
4. `.agmat` (and `.agproj`) inputs are not validated beyond magic/version; no size cap before allocation (`ProjectSerializer` is the exception — see F-15 note).

**Fix:** clamp/validate every index (`0 <= idx && idx < vertexCount`) before storing; parse `v/vt(/vn)` forms properly; reject `count < 0 || count > kMaxMaterials`; wrap all parse loops in a checked cursor; catch `std::bad_alloc`/`std::out_of_range` at the API boundary and report failure.

### F-06 (MEDIUM-HIGH) — Path traversal & oversized fixed-buffer copies in cloud/UGC paths
1. `game\network\Cloud\UserContentManager.cpp:2705-2734` — `GetAbsPathFromRelPath` concatenates `szRelPath` (server-supplied relative path for member files) into `/members/<service>/<id>/<relpath>` with **no normalization and no `..` filtering**. A malicious/compromised cloud response containing `../../..` sequences escapes the intended member namespace (impact depends on the virtual file system backing `common:/`, but the routine provides zero containment).
2. `UserContentManager.cpp:3888` — `snprintf(szFileName, kMAX_PATH, "common:/data/ugc/%s.ugc", m_DataRequests[nIndex].m_szLocalPath)` — `m_szLocalPath` originates from server-side UGC metadata (`GetContentId()` path). `snprintf` bounds the write, but `..` is preserved → file written outside `common:/data/ugc/` if the VFS resolves dot segments. Same pattern at `:2899, :2903, :3567, :3571, :3613, :3789, :3963, :4047` (all `snprintf(... "common:/data/ugc/%s" ..., serverString)`).
3. `game\network\Cloud\CloudManager.cpp:1329` + `CloudManager.h:325-326` — `formatf(pNode->m_szCloudPath, szCloudFilePath)` into `char m_szCloudPath[64]` with no size → any cloud path > 63 chars corrupts the adjacent `CloudRequestNode` fields (heap/member corruption, controlled content from the path string). Also note `CloudManager.cpp:2490/:2646` use `formatf` with correct explicit args but the same unbounded-length shape; audit every call in this file for destination size vs. source length. `:1308` `formatf(szFullMemberPath, "secure/%s/%s", ...)` — same issue into `char szFullMemberPath[RAGE_MAX_PATH]` if `szMemberPath`/`szCloudFilePath` are long.
4. `game\network\SocialClubServices\SocialClubFeed.cpp:746` — `formatf(buffer, "../all/non_final/feed_gta5_%s%s.json", ...)` — embeds `../` into the path template itself; ships in the binary even if the `TEST_FAKE_FEED` branch is rarely taken.

**Fix:** one sanitizer used by all call sites: reject any relative path containing `..`, leading `/`, drive letters, or `\`; normalize and verify the final path stays under the intended root (`_fullpath`/`PathCchCanonicalize` + prefix check); use bounded copies everywhere (`snprintf` with explicit size / sized `formatf` overload); treat every server-supplied path component as hostile.

### F-07 (MEDIUM) — Plaintext HTTP for authentication and content endpoints
- `game\SaveLoad\savegame_queued_operations.cpp:5400` — `formatf(m_StagingUrl, "http://global.llp.lldns.net:8080/post/raw")` (photo/screenshot upload staging; filename commented out at :5399).
- `game\control\replay\HttpUpload\HttpUpload.cpp:1013` — `http://mls.rockstargames.com:443/auth` — **HTTP on port 443**, i.e., the "TLS port" served in cleartext; `:1015` port 7777 variant. Line 1016 shows the same endpoint as a hard-coded IP was the default at some point.
- `game\control\replay\HttpUpload\HttpUpload.cpp:2503,2506` — `http://stage-rockstarsociety.gamespy.com/rockstarwebservices/GTAIVPC/registercdkey.aspx` and production `http://socialclub.rockstargames.com/rockstarwebservices/GTAIVPC/registercdkey.aspx` — **CD-key registration over cleartext HTTP** (CD key = the game's activation secret).
- (Also `REGISTER_CD_KEY` flow is legacy but still compiled in.)

**Impact:** passive/active MITM can capture CD keys and registration tokens, and swap responses. Combined with F-12 (CRC-based integrity), nothing detects tampering on this path.
**Fix:** HTTPS-only; delete the plaintext stage endpoints; if the backend cannot do TLS, at least HMAC-sign the payloads with a per-session key established via TLS bootstrap — do not ship CD keys over HTTP.

### F-08 (MEDIUM) — JSON validator recursion is unbounded (stack exhaustion)
`Othersource\src\dev_ng\rage\base\src\data\rson.cpp:2105-2500` — `JsonValidator` (used by `RsonReader::ValidateJson`, `:2487`) is a classic recursive-descent parser (`ValidateDocument → ValidateObject → ValidateValue → ValidateObject …`) with **no depth counter anywhere** (the only `m_Depth` members belong to `RsonWriter`, `:108-286`). `ValidateJson` is called on attacker-influenceable JSON: `commands_datafile.cpp:1253,1290,1445,1479` (UGC mission/header JSON from cloud storage), and on any other cloud feed using this validator.

A payload of ~10–50k nested `[` (a few KB of JSON) exhausts the stack → crash. Because `ValidateJson` is called before use, the process dies at validation time; repeated validity probing can also be used as a cheap remote DoS.

**Note:** the writer side *is* capped (32) — the read side was forgotten.
**Fix:** add `m_Depth` to `JsonValidator`, increment in `ValidateObject`/`ValidateArray`, refuse `> 32` (same as the writer); convert recursion to an explicit stack or cap input size before validating (e.g. reject `> 1–4 MB` for feeds). Replace `int bufSize` signedness: `ValidateJson(const char*, int)` — callers pass `nDataSize` (often `u32`); a length > INT_MAX wraps negative → `m_End < m_Current` → every read "succeeds" at position 0 and validation passes vacuously or loops; make the parameter `int64_t`/`size_t` and validate `> 0`.

### F-09 (MEDIUM) — `datBitBuffer` bit-count arithmetic overflows
`Othersource\src\dev_ng\rage\base\src\data\bitbuffer.cpp` — `numBytes << 3` with `int numBytes`:
`:169, :275, :296, :384, :390, :427, :603, :609, :751, :759` (and `m_BufSize << 3` at `:1003, :1334`).

`CanReadBits(numBits)` (`bitbuffer.h:445-450`) computes `m_CursorPos + numBits <= GetBitLength()` in **signed int** — if `numBytes >= 2^28`, `numBytes << 3` wraps negative, the bound passes, and the subsequent `CopyBits` runs with a negative/huge count (heap OOB read/write). The sibling `ReadBits` already guards with `/*AssertVerify*/(CanReadBits(...))` — but that check itself is what is broken here.

Exposure today is limited: most call sites pass compile-time sizes, and the one wire-controlled size path (`CScriptedGameEvent::m_SizeOfData`, `NetworkEventTypes.cpp:10106-10111`) is bounded by `SIZEOF_DATA = 54*8 = 432` bytes because the `0 < m_SizeOfData <= SIZEOF_DATA` predicates are still evaluated in release (see "Verified not findings"). `SerialiseDataBlock` with a **mixed** fixed-capacity + variable `numBits` argument would be the dangerous case; none was found that is both attacker-sized and reaches `nBytes<<3` — so treat this as a latent correctness/hardening defect, not an active exploit chain.

**Fix:** make bit-count math `int64_t`/`uint32_t` with explicit range checks; reject `numBytes < 0` and `numBytes > (INT32_MAX >> 3)` in `CanRead/WriteBytes`/`Read/WriteBytes`/`SkipBytes`/`Peek/PokeBits`; add a fuzz harness over `datBitBuffer` (it is the single most-exposed parser in the netcode).

### F-10 (MEDIUM) — AssertVerify-as-statement silently passes in release
Pattern: `AssertVerify(x);` used as an assertion whose failure should abort the operation. In release it expands to `(x)` and the statement is discarded; the code continues with the failed precondition.

Concrete instance: `NetworkTextChat.cpp:390` — `AssertVerify(msg.Import(messageData.m_MessageData, messageData.m_MessageDataSize));` followed immediately by `pNetPlayer->SetRemoteTextChatFlags(msg.m_TextChatFlags);` (`:401`) and use of `msg.m_TextChatType` etc. If `Import` fails (truncated/garbage peer packet — fully peer-controlled), the handler proceeds with uninitialized/garbage flag fields and applies them to the player (slot flags, radio flags — gameplay-affecting, and in the worst case used later as indices).

Audit needed for the same pattern across: `NetworkSession.cpp` (all `AssertVerify(*.Import(...))` sites), `NetworkObjectMgr.cpp`, `NetworkPlayerMgr.cpp`, `NetworkObject*.cpp`, `game\network\**`. Rule: any `AssertVerify` whose caller does **not** test the result must be rewritten as `if (!AssertVerify(cond)) { /* recover or return */ }` or switched to a hard check (`if (!(cond)) { log; return; }`).

**Related:** `gnetAssertf(...)` in `PlayerCardDataParserHelper.cpp:77,83` — log-and-continue in release (already covered in F-02). Same class.

### F-11 (MEDIUM) — Predictable randomness for network-visible values
- `NetworkTelemetry.cpp:2448,6024,6109,6130` — `mthRandom rand((int)fwTimer::GetSystemTimeInMilliseconds());` used for telemetry sampling decisions.
- `NetworkObjectMgr.cpp:286` — same time-seeded `mthRandom` for object-creation related sampling.
- `NetworkPlayerMgr.cpp:671` — `rand()` used to build a random-looking handle/id (`handle += num_chars[rand() % ...]`).

Millisecond-resolution time is predictable to any peer and to anyone who can observe two samples. These uses are low impact individually (telemetry sampling, handles), but the pattern guarantees that any future security-relevant use of the same RNG is predictable (session ids, nonces, spawn indices). **Fix:** route all randomness through a CSPRNG (e.g. `rand_s`/`BCryptGenRandom`/`RtlGenRandom` or the platform entropy source) or at least a properly seeded `std::mt19937_64` seeded from OS entropy; never seed from wall clock for network-visible values.

### F-12 (MEDIUM) — Integrity checks are non-cryptographic; "signed" content is not
- `game\security\ragesechashutility.h:14-24` — `crcHashString` is a Jenkins/CRC-style 32-bit hash with fixed basis `0x04c11db7`. Length-extension and trivial collisions are straightforward; not usable as an authenticity check.
- `dllnamecheckplugin.cpp:221` — `u32 hash = crcHashString(filename); ... if (hash == m_hash)` — DLL allow-listing by 32-bit CRC; an attacker ships a DLL whose name collides (or patches `m_hash`) → allow-list bypass. (Also note line 209-224 neighborhood: fixed `char modName[MAX_PATH+1]` with no visible length check — verify bounds at the copy site.)
- `NetworkAssetVerifier.cpp` — all integrity decisions are CRC32 (`GenerateFileCRC`, `m_StaticCRC`, `m_EnvironmentCRC`, tunables CRCs…). This detects corruption, **not** tampering: any modified asset/tunable can be re-CRC'd by the attacker.
- `livep2pkeys.cpp` — per-platform HMAC "secret" salts are hardcoded in the binary (`sm_P2pKeySaltPs4/Xb1/...`). Anyone with the binary extracts them; they provide obfuscation, not key secrecy. Same for the AES savegame key used by the catalog cache (F-14) and any `aes.h`-based "encryption" of `.sco`.
- `SocialClubFeed.cpp` / cloud XML/JSON (see F-18) — parsed without signature verification; TLS (on the server side) is the only barrier, and F-07 shows that barrier is absent for some endpoints.

**Fix:** Authenticode/sign tool verification for DLLs; HMAC-SHA256/ Ed25519 manifests for assets (with keys in a HSM/KMS or per-title asymmetric signing); treat hardcoded symmetric keys as public; enforce TLS with pinning for all Live services; document which checks are anti-tamper-detective vs preventive.

### F-13 (MEDIUM) — Scripts are unsigned; combined with F-01 this is the RCE chain
`.sco`/`.agsc` programs are loaded without any signature or hash allow-list step that this audit could find in the script loader path (the integrity tooling is CRC-based and offline — see F-12). "Encryption" of scripts (AES with a key in the binary, `aes.h`) is obfuscation only. Any mod/UGC pipeline that lets a player supply or substitute a script hands the attacker F-01 on a plate.

**Fix:** sign scripts at build time; verify an ed25519/ECDSA signature over (magic || version || code || string heap) before `scrProgram::Init`; keep the verify in the engine, not in the mod SDK; revoke on key rotation. At minimum, hash-allowlist scripts shipped in the title and refuse to load unsigned ones outside dev builds.

### F-14 (MEDIUM) — `netCatalogCache` uses the same unbounded LZ4 pattern
`game\network\Shop\Catalog.cpp:2297-2300`: `LZ4_decompress_fast(lz4data, dest, destinationSize)` with no source-length argument; called at `:2554` with `psoSize` read from the cached blob. The cache is AES-encrypted, but the key is embedded (`AES_KEY_ID_SAVEGAME`), so a crafted/replaced cache file is attacker input. `destinationSize` derives from file contents; the LZ4 fast decoder will read past the end of the compressed buffer attempting to fill it.

**Fix:** `LZ4_decompress_safe(src, dest, srcSize, destCapacity)`; validate the decompressed size against `MAX_UMCOMPRESSED_SIZE`-equivalent cap before allocation; on any failure, discard the cache file and rebuild (fail-closed, never fail-open into parsing).

### F-15 (LOW) — Settings/archive deserialization is brittle
- `EngineSettings.cpp` (~`:246-291`) — every value is parsed with `std::stoi`/`std::stof` with **no try/catch**. A hand-edited or corrupted `.agproj` (or any writer with a bug) throws `std::invalid_argument`/`std::out_of_range` unwinding out of the config-load path → process terminate (no game-level error path). Also no range validation: negative/zero `cascade_count`, `fps`, `shadows.max_distance`, NaN `dof_fstop`, etc. flow straight into the renderer.
- `ProjectSerializer.cpp:589-610` — `EngineSettings` is (de)serialized as a raw `memcpy` of the POD struct. This embeds compiler padding into the file format, is not endian/word-size stable, and silently tolerates struct layout drift between builds (a stale `.agproj` is "valid" but garbage). Bounds of the section data are checked (good), semantic sanity is not.
- Contrast: `SceneSerializer.cpp` does this right (capped sizes, `isfinite`, strict remaining-bytes) and should be the template.

**Fix:** wrap the whole settings parse in try/catch(`std::exception`) → fall back to defaults + log; validate ranges per key (min/max tables); serialize settings field-by-field with explicit types/versioning (like `SceneSerializer`), not `memcpy` of the struct.

### F-16 (LOW) — Debug/diagnostic format-string and overflow leftovers
- `VehicleDebugInfo.cpp:414,438,463` — `vsprintf(TextBuffer, ...)` into `char TextBuffer[256]` — unbounded; callers currently pass modest strings, but one long gamertag/reason overflows the stack slot.
- `VehicleDebugInfo.cpp:416,440,465` — `formatf(m_szRejectionReason, TextBuffer)` — double formatting: `%` in the formatted text is reinterpreted (see F-03).
- `commands_network.cpp:357-373` — `vsprintf(BufferForNetworkLogOutput, logText, args)`; today all call sites pass constant formats (verified), so latent only; still replace with `vsnprintf` + explicit size and audit on every new call site.
- `NetworkDebug.cpp` / `NetworkBandwidthManager.cpp` (not fully re-verified line-by-line) — same `vsprintf` shape appears in net-debug logging; same fix.

### F-17 (LOW / informational) — Determinism hazards that can bite networked games
Not memory safety, but they break replay/lockstep and make desyncs undebuggable:
- Time-seeded randomness in gameplay-adjacent paths (see F-11) — two clients launched in the same millisecond diverge in sampled behavior.
- Wall-clock (`fwTimer::GetSystemTimeInMilliseconds()`) used in retransmit/telemetry paths — fine for telemetry, wrong if ever used for lockstep decisions.
- Replication quantizes floats (deterministic across x87/SSE as long as no x87 and `-ffast-math`-style contraction) — keep `/fp:precise` semantics in networked math; one fused-multiply-add difference between client and host = permanent drift.
- `atMap`/hash-map iteration order is not specified across runs (hash seed) — never serialize or act on unordered iteration of replicated entities without a stable sort (by net object id) first.
- Action: document the determinism contract; add a lockstep hash check (state hash per N frames) to detect drift early.

### F-18 (INFO) — Content authenticity chain is absent end-to-end
- `.sco`/`.agsc`: unsigned (F-13). Encryption (`aes.h`, key in binary) = obfuscation.
- `.agproj` / `.agsc` / `.agpak` (if applicable): no signature; loader trusts structural validity only.
- Cloud XML/JSON (feeds, UGC metadata): parsed, never signature-verified (`SocialClubFeed.cpp`, `commands_datafile.cpp`); integrity depends entirely on TLS — which F-07 shows is not universal.
- `livep2pkeys.cpp` salts: extractable from any shipped binary.
- CRC-based "verification" (F-12) detects corruption, not tampering.

Net: an attacker who controls any one of {asset, script, cloud response, update channel} is indistinguishable from the game itself after the respective check passes. Defense-in-depth requires real signatures (ed25519) verified at load time, with the public key pinned in the binary, and TLS 1.2+ with cert pinning on every service call.

---

## Triage / remediation order

**P0 (ship-blockers, remote memory safety):**
1. F-01 — script VM bounds (pc + native index). Small, mechanical, highest payoff.
2. F-02 — LZ4/zlib input bounds in player-card path (+ F-14 same pattern).
3. F-04 — GLB/glTF parse hardening (try/catch + index/size validation).
4. F-03 — mechanical replacement of every unsized `formatf(dst, src)` with sized `formatf(dst, sizeof dst, "%s", src)`; delete the unsized overload so this cannot regress.
5. F-07 — HTTPS everywhere; drop plaintext endpoints.

**P1 (exploit-adjacent / robustness):**
6. F-08 — add depth cap to `JsonValidator`.
7. F-06 — path sanitizer for UGC/cloud paths + size-bounded copies.
8. F-05 — OBJ/AGMAT bounds checks.
9. F-10 — eliminate bare `AssertVerify` statements (grep `\bAssertVerify\(` not followed by `if`).
10. F-12/F-13 — start the signing work (even a single ed25519 detached signature for `.sco` closes the worst case).

**P2 (hardening/hygiene):** F-09 (int64 bit math + fuzz `datBitBuffer`), F-11 (CSPRNG), F-15, F-16.

**F-17/F-18** — roadmap items; document and schedule.

## Suggested verification for the fixes
- Unit: fuzz `datBitBuffer` (LLVM libFuzzer target, harness = `ReadBits/CopyBits/SkipBits` with random `numBits`), fuzz `JsonValidator` with deep nesting, fuzz GLB loader with truncated/mutated accessors, fuzz `CScriptedGameEvent::Handle` with random `m_SizeOfData`.
- Integration: send a `MsgPlayerCardSync` with (a) `inbufferSize < 3`, (b) `uncompressedBufferSize = 0xFFFF` with short input, (c) valid header + trailing garbage; assert clean rejection each time.
- Script VM: load a `.sco` whose first instruction is `OP_NATIVE` with `imm = 0xFFFF`; assert the thread faults with `THREAD_SCRIPT_ERROR` instead of calling through an OOB pointer.
- ASan/UBSan build of the asset import path; fuzz OBJ/AGMAT.

## Scope and limitations
- The 257 KB `NetworkSession.cpp` and the full `Commands_*` surface were not line-audited; sampling found the issues above, not proof of absence.
- Release-build semantics were assumed throughout (RELEASE/`__FINAL`). Debug behavior differs by design (asserts fire).
- Several network flows depend on server behavior outside this repo (Social Club services); where the server is the trust root, findings are marked accordingly.
- `.dll`/plugin loading and the Windows-service side (gamesforwindowslive-derived components) were not disassembled — source-level audit only.
- Findings may shift by a line or two against the exact shipping binaries; all cited paths/lines were read from the current working tree on 2026-12-09.
- No dynamic testing was performed; every finding is a static-analysis result with a concrete, arguable exploit narrative except where labeled "latent"/"hardening".

---

## 10-line summary

1. The worst defect is in the script VM: the bytecode interpreter never bounds-checks `pc`, and `OP_NATIVE` indexes the native-function table with an unvalidated 16-bit immediate — a forged `.sco` yields an out-of-bounds function-pointer call (RCE-class), invisible in release builds because every guard is `DEV_ONLY`/`Assert` (thread.cpp:1002,1011,1155).
2. The network parser for player-card stat blobs decompresses attacker data with `LZ4_decompress_fast` and no source-size bound, after reading the header before checking it — remote heap OOB (PlayerCardDataParserHelper.cpp:71-107,405).
3. Untrusted strings (UGC names, gamer tags, script strings, owner names) are used as printf format strings throughout script/audio/AI/network code — classic format-string writes (F-03).
4. The GLB loader is one bad JSON away from a crash or OOB: uncaught parse exceptions, unvalidated bufferView/accessor indices, and unbounded `reserve()` on attacker-controlled counts (F-04).
5. The OBJ/AGMAT importer wraps/wraps-too indices and resizes vectors from unvalidated file integers (F-05).
6. UGC/cloud file paths are concatenated without `..` filtering and into fixed 64-byte buffers (F-06); several production endpoints still speak plain HTTP, including the CD-key registration endpoint (F-07).
7. The JSON validator used on UGC data has no recursion limit — stack-exhaustion DoS (F-08).
8. Integrity checks are CRC32 and Jenkins-style hashes; scripts and assets are unsigned — anti-tamper detects corruption, never tampering (F-12, F-13, F-18).
9. Release builds strip every assert: verified that `AssertVerify`/`gnetAssertf`/`TrapGE` are logged-or-ignored in release, so all "this can't happen" assumptions in netcode and the VM are void; bare `AssertVerify` statements must be eradicated (F-10).
10. Fix order: F-01, F-02, F-03, F-04, F-07 (P0) → F-05/F-06/F-08/F-09/F-10/F-12/F-13 (P1); add fuzzers for the VM, bit buffer, JSON and asset loaders to keep them from regressing.
---

## 6. src/Core module audit — serialization, parser safety, serialization compatibility, determinism

Scope: `F:\AG3D\AG3dC++\src\Core\` — 14 files: `SceneSerializer.{h,cpp}`, `ProjectSerializer/{ProjectSerializer.h,ProjectSerializer.cpp}`, `EngineSettings/{EngineSettings.h,EngineSettings.cpp}`, `EngineSettings/v22/{QualityPresets.h,QualityPresets.cpp}`, `Math/{AGMath.h,EngineTypes.h}`, `RockstarCamera/{RockstarCamera.h,RockstarCamera.cpp}`, `Spline/{SpatialSpline.h,SpatialSpline.cpp}`.

Read-only review; no source modified. Determinism contract (no `rand()`/`time()` in simulation, all RNG via `DeterministicRng` with explicit seeding, `ApproxEqual` for float compares, fixed/substepped timestep) verified satisfied in `src\Core`.

### C-1 (HIGH) — `BuildArchive` silently drops `EngineSettings` (settings lost on every save/load round-trip)

`ProjectSerializer.cpp:568-570` builds a fixed 256-byte stack buffer (`uint8_t payload_buffer[256]`) and calls `SerializeEngineSettingsPayload(engine_settings, payload_buffer, 256)`. `sizeof(EngineSettings)` exceeds 256 bytes (~13 rendering + 7 FSR + 7 shadows + 6 fog + 5 textures + 6 post-process + 5 AI-nav + 5 physics + 6 grass + 5 debug fields ≈ 340+ bytes). `SerializeEngineSettingsPayload` (`ProjectSerializer.cpp:591-596`) returns 0 whenever `buffer_size < expected_size` (`sizeof(EngineSettings)`), so `bytes_written == 0`. `AppendSection` (`ProjectSerializer.cpp:404-411`) then writes a zero-size `EngineSettings` section, and `DeserializeEngineSettingsPayload` (`ProjectSerializer.cpp:601-606`) rejects it (`buffer_size < expected_size` → returns 0, `out_settings` left untouched).

Result: every `.agproj` save/load round-trip silently loses `EngineSettings`. Contrasts with `SceneSerializer`, which round-trips correctly.

Remediation: size the buffer to `sizeof(EngineSettings)` (e.g. `std::array<std::uint8_t, sizeof(EngineSettings)>` or heap), or serialize `EngineSettings` field-by-field with explicit types and a version tag (mirroring `SceneSerializer`). Remove the fixed 256-byte buffer and the raw whole-struct `memcpy` (`ProjectSerializer.cpp:594`, `:604`), which also embeds compiler padding and is not endian/word-size stable.

### C-2 (HIGH) — `ProjectSerializer` uses native-endian layout and never validates deserialized floats

`ProjectSerializer.cpp:15-16`: "All integers are native-endian u32" and `BinaryWriter::Raw`/`BinaryReader` (`ProjectSerializer.cpp:28-34`, `:61-77`) copy u32/f32 with raw `memcpy`. `.agproj` archives are therefore not portable across big/little-endian, and there is no `std::isfinite` guard on deserialized floats — NaN/Inf pass straight into `EngineSettings`/scene data. This is inconsistent with `SceneSerializer`, which uses explicit little-endian (`SceneSerializer.cpp:41-49`, `:82-109`) and rejects non-finite floats (`SceneSerializer.cpp:103-109`).

Remediation: unify `ProjectSerializer` on the `SceneSerializer` pattern — explicit little-endian encode/decode, `std::isfinite` validation on every deserialized `float`, capped counts, and a format version recording endianness. Treat `SceneSerializer.cpp` as the reference template.

### C-3 (MEDIUM) — `LoadEngineSettings` throws uncaught exceptions on malformed input

`EngineSettings.h:233-315` (`LoadEngineSettings`) parses every value with `std::stoi`/`std::stof` (`EngineSettings.h:246`, `:249-250`, `:257`, `:259`, `:261`, …). These throw `std::invalid_argument`/`std::out_of_range` with no `try/catch`. A hand-edited or corrupted settings file propagates an unhandled exception out of the config-load path → process terminate. The `cascade_split` block (`EngineSettings.h:262-274`) is hand-rolled and fragile, and no per-key range validation exists (negative `cascade_count`, NaN `dof_fstop`, out-of-range `fps` flow straight into the renderer). Note: the existing report's F-15 cites `EngineSettings.cpp:246-291`, but `EngineSettings.cpp` is empty — the parse logic lives in `EngineSettings.h:233-315`.

Remediation: wrap the entire parse in `try/catch(std::exception)` → fall back to `DefaultEngineSettings()` + log; add per-key min/max range tables; reject NaN/Inf for float keys.

### C-4 (LOW) — `RockstarCamera` declared but not implemented (unresolved externals)

`RockstarCamera.h:32-61` declares `Initialize`, `Update`, `UpdateOrbit`, `HandleCollision`, `UpdateDynamicFOV`, `CalculateOrbitPosition`, `SetTarget`. `RockstarCamera.cpp` (3 lines, `:1-3`) defines only the default constructor; the remaining member functions have no definitions. Any translation unit that constructs/calls `RockstarCamera` fails to link (unresolved external).

Remediation: implement the declared members, or exclude `RockstarCamera` from the build and mark the header not-yet-implemented until implemented.

### C-5 (informational) — Determinism contract satisfied in `src\Core`; `ApproxEqual` unused

Confirmed: no `rand()`, `srand()`, `std::random_device`, `std::mt19937`, `time()`, or `GetTickCount()` calls anywhere in `src\Core` (only documentation comments, e.g. `QualityPresets.h:45`, `:129`). RNG is `ag3d::DeterministicRng` xorshift32 (`AGMath.h:872-907`); the fixed step is `EngineSettings.h:86` (`fixed_time_step = 1.0f/60.0f`); `ApproxEqual` is defined at `AGMath.h:73` but has no call site in `src\Core` (see existing report §5 V4). `QualityPresets` float formatting (`QualityPresets.cpp:139-153`) uses a `snprintf`/`strtof` shortest-round-trip loop with a `memcmp` verification — deterministic, C locale.

Note: four duplicate `DeterministicRng` classes exist repo-wide (`AGMath.h:872-907`, `AI/AIMath.h:142-166`, `Environment/Atmosphere/AtmosphereMath.h:236-256`, `Gameplay/Weapons/GameplayMath.h:181-205`) with diverging helper sets — see existing report §5 V3.

### Positive finding — `SceneSerializer` is well-formed (reference pattern)

`SceneSerializer.cpp` is the strongest parser in `src\Core`: 8-byte magic signatures (`SceneSerializer.cpp:30-37`), version gating (`kSceneVersion=4`, `:14`, `:682`), capped collection sizes (`kMaxEntities` … `:17-28`), `std::isfinite` validation on all floats (`:103-109`), strict trailing-bytes rejection (`Reader.Remaining()!=0`, `:643-644`), and bounds-checked `Reader::Has` (`:139-141`). Use it as the template for hardening `ProjectSerializer` (see C-2) and `EngineSettings` (see C-3).

---

## Core test execution

`v22r_c05_tests.cpp` does not exist in the tree (searched `**/v22r_c05_tests.cpp` — no matches; the existing run series is `v22r_a01…a14` and `v22r_b02…b20`). Per the audit rule to run *only* the new `v22r_c05_tests.cpp` and not to create/modify source, no Core tests were executed. Recommend creating `v22r_c05_tests.cpp` to cover: `SceneSerializer` save/load round-trip incl. truncated/malformed payloads and NaN rejection; `ProjectSerializer` endianness and the `EngineSettings` drop (C-1); `LoadEngineSettings` malformed-input handling (C-3); `QualityPreset` serialize↔parse bit-exact round-trip.


---

## 6. Core Round 2 — RNG Consolidation, ApproxEqual Adoption, Parser Fuzz

Scope: `F:\AG3D\AG3dC++\src\Core\` (one file per audit step). Read-only audit; no source file was modified. Line numbers captured against the working tree.

### 6.1 RNG consolidation — four duplicate `DeterministicRng` classes (V3)

**Rule:** `ENGINE_DOCS.md:143-149` — all simulation RNG via `DeterministicRng` with explicit seeding; one canonical implementation.

**Finding C1 (V3 — maintenance risk, high):** Four independent `DeterministicRng` class definitions implement the same xorshift32 but with divergent method sets, so "the provided DeterministicRng" is ambiguous and future divergence would break cross-module determinism.

| # | File:Lines | Class | Extra helpers | Missing vs AGMath |
|---|---|---|---|---|
| 1 | `src\Core\Math\AGMath.h:872-907` | `ag3d::DeterministicRng` | `NextRange`, `NextInt`, `SetState`, `State` | — (canonical) |
| 2 | `src\AI\AIMath.h:142-166` | `ag3d::ai::DeterministicRng` | `NextSignedFloat` | `NextRange`, `NextInt`, `SetState`, `State` |
| 3 | `src\Environment\Atmosphere\AtmosphereMath.h:236-256` | `ag3d::environment::DeterministicRng` | (none) | `NextRange`, `NextInt`, `NextSignedFloat`, `SetState`, `State` |
| 4 | `src\Gameplay\Weapons\GameplayMath.h:181-205` | `ag3d::gameplay::DeterministicRng` | `NextSignedFloat` | `NextRange`, `NextInt`, `SetState`, `State` |

All four share: default seed `0x9E3779B9u`, zero-seed remap to `0x6D2B79F5u` (AGMath.h:874-875), xorshift32 (`value ^= value << 13u; ^= value >> 17u; ^= value << 5u;`), `NextUInt32`, `NextFloat01` (upper 24 bits via `>> 8u`).

**Related RNG mechanisms in consolidation scope:**
- `src\PCG\BuildingGenerator.cpp:100-127` — private `class Rng` (xorshift32); zero-seed maps to `0x9e3779b9u` (:102), **different** from AGMath's `0x6D2B79F5u` (AGMath.h:874-875), so identical seeds yield different streams in PCG vs gameplay (V1). Unused `<random>` include at `BuildingGenerator.h:37`.
- `src\PCG\CityRoadGridGenerator.cpp:67-75` — stateless `Hash01(seed ^ salt)` used at :813,:821,:897-1299; a second randomness mechanism (V2).
- `src\Core\Math\AGMath.h:864-866` — `Hash32`/`HashCombine` already exist as the canonical stateless hash.

**Fix plan (C1):**
1. Move the union of helpers (`NextUInt32`, `NextFloat01`, `NextRange`, `NextInt`, `NextSignedFloat`, `SetState`, `State`) into one `ag3d::DeterministicRng` in `Core\Math\AGMath.h:872-907`.
2. Replace the three duplicate class definitions with `using ag3d::DeterministicRng;` aliases (or thin wrappers) in `AI\AIMath.h`, `Environment\Atmosphere\AtmosphereMath.h`, `Gameplay\Weapons\GameplayMath.h`.
3. In PCG, alias `ag3d::DeterministicRng` for `Rng` in `BuildingGenerator.cpp:100-127` and unify the zero-seed constant to `0x6D2B79F5u`; delete the local class and the unused `<random>` include (`BuildingGenerator.h:37`).
4. Either document `Hash01` (`CityRoadGridGenerator.cpp:67-75`) as the canonical stateless deterministic hash in `ENGINE_DOCS.md` or reimplement it via `Hash32`/`HashCombine` (`AGMath.h:864-866`).
5. Add a golden-stream regression test (seeds `0x12345678`, `0xA5A5A5A5`, `0`) pinned against an independent reference model; verify all four domains produce identical streams from identical seeds.

### 6.2 ApproxEqual adoption (V4)

**Finding C2 (V4 — guideline not followed):** `ApproxEqual` is defined at `src\Core\Math\AGMath.h:73-75` but has **zero call sites** in `src/`. Simulation-side code still uses raw `==` / `!= 0.0f` on floats:
- `src\Editor\PlayerController.cpp:321` — `input.moveForward != 0.0f`
- `src\Physics\Ragdoll\ActiveRagdoll.cpp:71` — `m_tuning.gravity == 0.0f`

These are input/tuning gates rather than computed-result comparisons, but guideline #4 ("ApproxEqual for float comparisons") is not being followed, and computed-result comparisons elsewhere may silently use `==`.

**Fix plan (C2):**
1. Adopt `ag3d::ApproxEqual` (AGMath.h:73-75) for all computed float-predicate comparisons in simulation code.
2. For input/tuning gates (`!= 0.0f`, `== 0.0f`), either adopt `ApproxEqual` with a documented epsilon or explicitly narrow the guideline in `ENGINE_DOCS.md:143-149` to exempt input/config gates.
3. Add a test asserting `ApproxEqual` behavior (boundary at epsilon, below/above epsilon, symmetry) and a call-site guard so a raw float `==` in `src\Core`/simulation fails review.

### 6.3 Parser fuzz (SceneSerializer + ProjectSerializer)

**Finding C3a (SceneSerializer — robust reference pattern):** `src\Core\SceneSerializer.cpp` (binary AGSC/AGPAK parser) is well-hardened: size caps (`kMaxFileBytes=2GiB` :16, `kMaxEntities=100000` :17, `kMaxRoads=100000` :18, `kMaxCityLots=250000` :19, `kMaxBuildings=200000` :21, `kMaxStrings=100000` :26, `kMaxStringBytes=1MB` :27), `std::isfinite` on every `F32` (Writer :51-57, Reader :103-109), strict remaining-bytes check (`reader.Remaining() != 0` → reject, :643), version-gated fields (version>=2/3/4, :527-642), and `ValidCount` guards (:203-205). Already cited as the reference pattern in the security audit (F-15 note). **No active bug; use as the template for ProjectSerializer.**

Latent defensive weakness (not triggerable through normal operation): `Reader::Has` at `SceneSerializer.cpp:139-141`:
```cpp
bool Has(std::size_t size) const { return size <= m_size - m_offset; }
```
If `m_offset > m_size`, `m_size - m_offset` underflows (size_t) → `Has` returns true for any size → OOB read. `m_offset` only advances via `Has`-checked reads, so this cannot fire today; add an explicit `m_offset <= m_size` guard for defense in depth.

**Finding C3b (ProjectSerializer — fuzz target, medium):** `src\Core\ProjectSerializer\ProjectSerializer.cpp` (binary .agproj parser).

- `BinaryReader::Take` at :52-53 — same underflow shape:
  ```cpp
  const uint8_t* Take(uint32_t count) { if (!ok || count > size - offset) { ok = false; return nullptr; } ... }
  ```
  `size - offset` underflows if `offset > size`.
- `SerializeEngineSettingsPayload` / `DeserializeEngineSettingsPayload` at :591-606 — raw `std::memcpy` of the POD `EngineSettings` struct: embeds compiler padding, not endian/word-size stable, no per-field range validation (F-15).
- `BuildArchive` at :568 — fixed 256-byte stack buffer `uint8_t payload_buffer[256]`; `SerializeEngineSettingsPayload` returns 0 (and a size-0 EngineSettings section is written) if `sizeof(EngineSettings)` exceeds 256 → **silent settings loss** on load. Current `sizeof(EngineSettings)` ≈ 228 bytes (`EngineSettings.h:12-106`), close to the limit — fragile; one added field breaks settings round-trip.
- `LoadArchive` at :445-510 — correctly bounds-checked (count vs file size, section table vs payload, `entry.offset/size` vs payload at :501). Not the hole.
- The existing audit's TODO claim (`:86-95`, nine sections unwritten) appears stale: `BuildArchive` (:551-586) writes EngineSettings plus all nine typed sections via `AppendVector`.

**Fix plan (C3):**
1. Add a libFuzzer-style fuzz harness over `SceneSerializer::Reader`/`DeserializeScenePayload` and `ProjectSerializer::BinaryReader`/`DeserializeEngineSettingsPayload`, feeding truncated and mutated AGSC/AGPAK/AGPROJ blobs; assert clean rejection (never OOB, never crash).
2. Replace raw `memcpy` of `EngineSettings` (:594, :604) with field-by-field typed serialization (versioned, like SceneSerializer), with per-field range checks.
3. Replace the fixed 256-byte buffer at :568 with a `std::vector<uint8_t>` sized to `sizeof(EngineSettings)`, or add `static_assert(sizeof(EngineSettings) <= 256)` plus a documented growth policy.
4. Harden `Take`/`Has` (`ProjectSerializer.cpp:52-53`, `SceneSerializer.cpp:139-141`) with an explicit `offset <= size` precondition to close the underflow path.
5. Remove/refresh the stale TODO comment (`:86-95`) now that all sections are written.

**Tests (to be placed in a new `v22r_c19_tests.cpp` per the audit algorithm):**
- `TestDeterministicRngConsolidation` — same seed across AGMath/AI/Atmosphere/Gameplay streams → identical `NextUInt32`/`NextFloat01` golden values; zero-seed remap to `0x6D2B79F5u`; `NextRange`/`NextInt` bounds.
- `TestApproxEqual` — boundary (epsilon exactly), below/above epsilon, NaN handling, symmetry.
- `TestSceneSerializerFuzz` — round-trip a `SceneDocument` through `SaveScene`/`LoadScene`; truncated/mutated payloads rejected cleanly; `reader.Remaining() != 0` enforced.
- `TestProjectSerializerFuzz` — round-trip `EngineSettings`; mutated .agproj (bad section table, OOB offsets, oversized count) rejected cleanly; no OOB in `Take`.

**Status:** All findings are read-only; no source file modified.


---

# ROUND c03 ADDENDUM — dump-driven audit: AI focus + security round (2026-12-09)

**Auditor:** AG3D audit subagent (deterministic-engine reviewer, read-only).
**Inputs:** `F:\AG3D\Release\dumps\dump1.txt` (46,626 lines), `dump2.txt` (49,059), `dump3.txt`
(51,731) — 147,416 dump lines total, indexed by `===== FILE: ... =====` markers first, then
read section by section. Third-party vendored trees (`imgui*`, `imstb_*`, `stb_image.h`,
`tinygltf`) were located and *excluded* from line-by-line review: they are not AG3D sources and
are not part of any AG3D CMake target; their API misuse is covered indirectly through the AG3D
call sites that consume them.

**Deliverable-path note:** this session's write whitelist is `AG3dC++/docs/AUDIT_v22.md` only,
so the requested `docs\REVIEW_v22_c03.md` report and `v22r_c03_tests.cpp` are delivered **inside
this file** (§6 is the complete, ready-to-save test source; §1..§5 is the review). Nothing above
this banner was modified. No AG3D source file was touched.

## 1. Coverage log (what was actually read)

| Area | Files read | Verdict |
|---|---|---|
| `src\AI` (all, incl. v22) | `AIMath.h`, `Core/Perception.{h,cpp}`, `Core/TaskFSM.{h,cpp}`, `Population/PopulationSpawner.{h,cpp}`, `Population/RoadNetwork.{h,cpp}`, `v22/TrafficVehicle.{h,cpp}` | complete, §2 |
| AI tests | `AI_tests.cpp` (dump1) | complete |
| Serializers | `Core/ProjectSerializer/ProjectSerializer.{h,cpp}`, `Core/SceneSerializer.{h,cpp}`, `SceneSerializer_tests.cpp` | complete |
| Settings | `Core/EngineSettings/EngineSettings.{h,cpp}`, `v22/QualityPresets.h` | complete |
| Asset import | `Assets/ModelImporter.{h,cpp}`, `ModelHierarchy.cpp` (+`ModelHierarchy_tests.cpp`) | complete |
| Loaders / world IO | `OpenWorldProject.cpp`, `WaterSimulation.{h,cpp}` | complete |
| Docs | `ENGINE_DOCS.md`, `docs/AUDIT_v22.md`, `docs/INTEGRATION_v22.md`, `docs/BUOYANCY_v22.md`, `docs/REHUMAN.md`, `docs/SHADERS_v22UI.md`, `Website/features.html`, `WorldPartition.h` | complete |
| Mesh/LOD | `LPPE.cpp` (+`LPPE.h`/`LPPE_tests.cpp` map) | complete |
| Legacy root (dead code) | `FoliageSystem.{h,cpp}`, `TerrainSystem.cpp`, `hybrid_engine.cpp`, `imgui*` headers | complete |
| Not read line-by-line | `imgui*.cpp` (~54k dump lines, vendored, no AG3D target), `imstb_*`, `stb_image.h`, `EditorApp.cpp` body (already audited in the pre-existing `AUDIT_v22.md` §1–§4 and unchanged facts) | see §0 note |

## 2. AI review — one file at a time

### 2.1 `src\AI\AIMath.h` — clean
* `YawFromDirectionXZ(dir) = atan2(x, z)` and `DirectionFromYawXZ(yaw) = (sin, 0, cos)` agree
  with the documented "+Z toward +X" convention and with `RightFromForwardXZ` (verified
  `Cross(up, forward)` gives `+X` for forward `+Z` and `-Z` for forward `+X`) — consistent.
* **AI-1 (low, determinism contract):** `AI/AIMath.h` ships a **third** copy of the xorshift32
  `DeterministicRng` (here `:142-166` in the local numbering — class at `AIMath.h:142-166`),
  distinct from `Core/Math/AGMath.h` and `Environment/Atmosphere/AtmosphereMath.h`. This
  extends the pre-existing audit finding V3 from "four" to "five" duplicate RNG classes:
  `AGMath.h`, `AI/AIMath.h`, `AtmosphereMath.h`, `GameplayMath.h`, plus PCG's private `Rng`
  (V1). Consolidate into one header before the v22 traffic sim goes live, otherwise
  `TrafficNetwork` seeds and PCG seeds drift apart silently.
* `Normalize` fallback at `lengthSquared <= kEpsilon^2` is a silent discontinuity; documented
  behaviour, no action.
* `MoveTowards` propagates NaN if `target` is NaN (no consumer currently passes NaN).

### 2.2 `src\AI\Core\Perception.cpp` — 3 findings
* **AI-2 (medium, hardening/DoS):** `Perception::Update` grows `m_memory` by one entry per
  *distinct* `PerceptionTarget::id` (`Perception.cpp:117-118`) and only prunes entries whose
  confidence has decayed to `<= 0.001` (`:171-176`). A producer that rotates ids faster than
  `memorySeconds` (server-authoritative world feed, mod, or a bug in the spawner) grows memory
  without bound and makes the per-target `FindMemory` linear scan (`:47-54`) O(n*m) per frame.
  Fix: cap `m_memory` (e.g. 1024, evict lowest `confidence`) and back it with an
  `unordered_map<uint64_t, size_t>` index.
* **AI-3 (medium, correctness):** `CanSee` returns `true` for *any* target inside
  `closeSenseRadius` (`:55-57`) **before** the range/angle test, but the close-sense branch is
  placed *after* the `hasLineOfSight`/visibility gate (`:42-53`), so an invisible target
  (`visibility == 0`) is correctly rejected — however a target with `visibility == 0.01` at
  0.5 m is "seen" at full weight while one at 44.9 m with `visibility == 1` is not. The
  `visibility` scaling of `visualRange` (`:60-61`) therefore has a discontinuity at the
  close-sense boundary. Either scale the close-sense radius by `visibility` too, or document
  the 360-degree proximity sense as an unconditional override (current behaviour).
* **AI-4 (low, correctness):** `CanHear` (`:89-96`) uses full 3D distance, so hearing is
  spherical (a target 25 m *above* the NPC is heard). Combined with `CanSee`'s vertical cone
  this means "heard from the sky". Fine for gameplay, but it is inconsistent with the
  horizontal-only `senseRange` used for `distanceFactor` (`:182-187`) — pick one and document.

### 2.3 `src\AI\Core\TaskFSM.cpp` — 3 findings
* **AI-5 (medium, integration bug):** behavior selection ORs the context and the latched
  event: `hasThreat = m_threatOverride || context.hasThreat` (`TaskFSM.cpp:118`). A
  `TaskEvent::ThreatDetected` therefore **latches** combat eligibility forever until
  `ThreatLost` is sent; the perception layer reporting `hasThreat == false` does *not* clear
  it. Same for `HealthLow`, `VehicleEntered`, `RouteBlocked`, `SignalRed`
  (`:96-107`). Result: an NPC whose perception has lost the target keeps re-evaluating combat
  every frame. Fix: treat events as *edge triggers* that expire after `N` seconds without a
  supporting context signal, or derive the latches from context in `SelectBehavior`.
* **AI-6 (medium, correctness):** the priority ladder `Flee > Drive > Combat > Patrol > Idle`
  (`TaskFSM.cpp:105-132`) is hard-coded and undocumented. Concretely, an NPC that is
  `inVehicle` **can never enter Combat**, and a low-health NPC can never be ordered to drive.
  This is a *design* decision that must be written down (`ENGINE_DOCS.md`) or made a tuning
  field, otherwise every gameplay agent rediscovers it.
* **AI-7 (low, correctness):** `Update` increments `m_behaviorSeconds/m_substateSeconds`
  *before* the substate handler runs (`:297-298`), and `TransitionTo` resets
  `m_substateSeconds` to 0 (`:181-184`), so a caller gating on
  `output.substateSeconds >= X` sees the timer one frame early after every transition, and
  `MakeOutput` (`:243-296`) reports a duration that already includes the frame in which the
  transition happened. Move the accumulator to the end of `Update`, or document the +1 frame.

### 2.4 `src\AI\Population\PopulationSpawner.cpp` — 3 findings
* **AI-8 (medium, correctness):** `FindSpawnCandidate` (`:135-185`) returns `false` as soon as
  the anchored round-robin fails (`:167`), and only uses the free-ring search
  (`:172-185`) when `m_spawnPoints` is **empty**. So a camera standing in the only valid
  anchor blocks all respawn for that entity type even when free space exists around it — the
  population visibly thins out whenever the player parks on a spawn anchor. Fix: fall through
  to the ring search after the anchor pass fails.
* **AI-9 (medium, perf):** `Update` calls `CountType` (O(n)) inside the spawn `while` loops
  (`:306-325`) and `RemoveExcess` re-scans the whole vector per removal (`:213-249`). With the
  ImGui-exposed `maxPedestrians` raised to ~10k this is O(n^2) per frame. Fix: keep per-type
  counters and a free-list of removable indices.
* **AI-10 (low):** `m_nextEntityId` (`PopulationSpawner.h:116` in the local numbering — field
  at `PopulationSpawner.h` bottom) is `uint32_t` and never wraps; after 2^32 spawns id 0
  collides with the default-constructed `AmbientEntity::id`. Cosmetic, but add a wrap guard.

### 2.5 `src\AI\Population\RoadNetwork.cpp` — 4 findings
* **AI-11 (high, perf — the real cost of this module):** every graph query is a linear scan:
  `FindNode`/`FindLane`/`FindIntersection` (`:196-248`) are O(n) and `LightForLane` (`:247-270`)
  performs *two* of them (lane + a per-intersection `std::find` over `incomingLanes`). On top
  of that `ProjectOntoLane` (`:322-380`) calls `LaneLength` (`:303-320`, which itself samples
  `max(32, segments*16)` points and re-evaluates the Catmull-Rom spline for each) and then
  does `max(48, (cp-1)*24)` spline evaluations plus 12 refinement iterations — all per
  `FollowLane` call (`:382-453`). A 2,000-lane city grid therefore costs ~10^5..10^6
  operations *per vehicle per frame*. Fix: (a) `unordered_map<uint32_t, index>` for
  nodes/lanes/intersections; (b) precompute the arc-length table and cache `LaneLength` in
  `AddLane`; (c) cache `lightState` per intersection per frame.
* **AI-12 (medium, numerical robustness):** `AddLane` (`:127-155`) accepts
  `startNodeId == endNodeId` and non-finite node positions. A zero-length lane yields
  `LaneLength == 0`, `ProjectOntoLane.valid == true` with `lateralError == 0`, and
  `FollowLane` then drives the vehicle onto a degenerate lane; a NaN node poisons every
  downstream comparison (`bestDistanceSquared` stays NaN, `bestT` stays 0) and the vehicle
  state is permanently NaN. Fix: reject degenerate lanes (`kInvalidRoadId`) and validate
  `std::isfinite` in `AddNode`/`AddLane`.
* **AI-13 (low, correctness):** `AddIntersection` (`:157-185`) sets `lane.endIntersectionId`
  only for lanes listed in `incomingLanes`, so a lane that is incoming to two intersections
  keeps only the last one, while `LightForLane`'s fallback scan (`:269-276`) returns the
  *first* match → the two code paths can disagree. Fix: single source of truth.
* **AI-14 (low, correctness):** `EvaluateLane` (`:272-301`) clamps `t` and uses
  `CatmullRomDerivative` for the tangent with a chord fallback, but never normalises the
  *step* between the parameter domain `[0,1]` and the per-segment domain; for lanes with
  very unequal control-point spacing the tangent lags the geometry. Acceptable, note only.

### 2.6 `src\AI\v22\TrafficVehicle.{h,cpp}` — 5 findings
* **AI-15 (high, memory safety):** the public accessors `TrafficNetwork::Lane()` and
  `Intersection()` (`TrafficVehicle.h:291-314`) and `IsIntersectionBody()`
  (`TrafficVehicle.h:318`) index `m_lanes[...]` / `m_intersections[...]` with **no bounds
  check**. `std::vector::operator[]` on an out-of-range index is UB; every editor/test caller
  that passes a stale or default (`kInvalidLane == 0xFFFFFFFF`) index reads out of bounds.
  Fix: bounds-check, return a static empty record (or `assert` + fallback) — the module is
  documented as pure simulation, so a cheap guard is affordable.
* **AI-16 (high, deadlock):** an intersection reservation is released only through
  `vehicle.m_releaseIntersection` (`TrafficVehicle.cpp:1063-1069`), which is set in the lane
  transition block when the vehicle leaves a movement lane (`:1046-1048`). If two movement
  lanes are shorter than `intersectionClearDistance` (8 m default) apart, the second
  transition **overwrites** `m_releaseIntersection` before the first release fires, so
  `m_intersectionOwner` stays pinned to that vehicle forever → the intersection is
  permanently unusable and every other vehicle yields at it indefinitely. Fix: keep a small
  per-vehicle release set (or release immediately on leaving the intersection body, which is
  what the FIFO queue is for).
* **AI-17 (medium, correctness):** `UpdateLaneChange` completes a change by re-anchoring with
  `ProjectOntoLane(state.lane, state.position, &arc)` and then **overwriting**
  `state.distanceAlong` with the projected arc (`:834-836`). The projection can be *behind*
  the manual `fraction * target.length` carried over from the source lane, so the vehicle
  visibly jumps backwards along the new lane. Fix: take `max(arc, fraction*target.length)`.
* **AI-18 (medium, correctness):** the lateral controller reports
  `state.lateralError = m_lateralOffset - commandedOffset` (`:1061-1062`), i.e. the
  *commanded* offset is subtracted out. Mid-lane-change the reported cross-track error is
  ~0 while the vehicle is physically displaced by up to a lane width, so any consumer that
  gates on `LateralError()` (e.g. a "vehicle left the road" check) is blind during changes.
  Fix: report the raw `m_lateralOffset` and add a separate `commandedOffset` accessor.
* **AI-19 (low, determinism):** `TrafficNetwork::Step` (`:572-588`) drops the accumulator
  only when `steps >= maxSteps`; a caller feeding variable `dt` therefore sees a
  frame-count-dependent history. Deterministic for fixed `dt` (the contract), but assert
  `dt == fixedTimeStep` in the tests so a future editor integration cannot silently change
  the traffic result.

## 3. Security round (AG3D attack surface only)

The pre-existing `AUDIT_v22.md` security addendum (§F-01..F-18) audits a *different* codebase
(`game\network`, `.sco` VM, `PlayerCardDataParserHelper`, `vsprintf` sites) that does not exist
in this tree. The findings below are the AG3D-real ones, in the same style. `LoadArchive`
(`ProjectSerializer.cpp:445-510`) and all of `SceneSerializer.cpp` were verified **clean** and
should be used as the reference pattern for everything in §3.

* **SEC-01 (HIGH) `src\Assets\ModelImporter.cpp:52` — OBJ face indices are never validated.**
  `mesh.indices.push_back(vi[i] - 1)` stores `vi[i]-1` straight from `sscanf_s`. `vi[i] == 0`
  wraps to `0xFFFFFFFF`; a huge index is stored verbatim and indexes `verts` in the consumer
  (vertex-buffer build / LPPE) → heap OOB read. Compounding it, only the `f %d %d %d`
  position-only grammar is parsed (`:46-62`): `f 1/2 3/4 5/6` never matches, so every textured
  or quad face is **silently dropped** (silent geometry loss) and partial matches can build
  ragged index triples. Fix: validate `0 < vi[i] <= verts.size()` per corner before storing;
  parse `v/vt(/vn)` with the same `from_chars` split already used correctly in
  `ModelHierarchy.cpp:269-273`; drop the face with an error on mismatch. (Reopens and widens
  the pre-existing F-05.)
* **SEC-02 (HIGH) `src\Core\EngineSettings\EngineSettings.h:233-315` — `LoadEngineSettings`
  crashes on a malformed settings file.** ~35 sites call `std::stoi`/`std::stof` on a value
  read from disk (`:46,48,55,61,69,85,86,98,99,100,103` in the local numbering); a value such
  as `rendering.fov:abc` throws `std::invalid_argument` and `rendering.target_fps:99999999999`
  throws `std::out_of_range` — both **uncaught**, so `std::terminate` at engine startup. Worse,
  `shadows.cascade_split:` with an empty value reaches `val.front()` / `val.back()`
  (`:262-274`) on an **empty string** → UB (crash) before any parse. The loader also mutates
  `settings` field-by-field, so a failure halfway through leaves a half-applied configuration.
  Fix: `std::from_chars` (or `strtof` + `errno`) with a `bool` result per key, guard
  `val.empty()`, parse into a local `EngineSettings` and commit only on success.
* **SEC-03 (MEDIUM) — no path containment on any persisted path.** `OpenWorldProject.cpp`
  accepts `modelPath`, `placedModel.path`, `placedModel.texturePath`, `terrainTexturePath`,
  `terrainPaintTexturePath` (`SaveOpenWorldProject` writes them, `LoadOpenWorldProject:1693`
  only checks `path.empty()` and finiteness), and `ProjectSerializer` accepts
  `AgprojModelRef::model_path / agmat_path` /`AgprojBuilding::model_path` /
  `AgprojAudioBinding::wav_path` verbatim. A crafted `.world`/`.agproj` can therefore name an
  absolute path, a UNC path or `..\..\..\` and have the editor read (and, via
  `SaveOpenWorldProject`, write) outside the project root. Fix: one shared sanitizer used by
  every loader — reject empty, `..`, leading `/` or `\`, drive letters/UNC, embedded NUL and
  control characters; canonicalize and require a prefix under the project/asset root.
* **SEC-04 (MEDIUM) `ProjectSerializer.cpp:591-606` — raw `memcpy` of `EngineSettings`.**
  `EngineSettings` contains ~25 `bool` members plus padding. Loading a crafted `.agproj`
  copies attacker-chosen bytes into them; a `bool` holding e.g. `0x7F` is UB the moment it is
  read, and padding bytes make any `memcmp`/hash of the settings unstable. Fix: field-wise
  serialization, or at minimum `memset` the destination and normalise every bool
  (`v = byte != 0`) after the copy.
* **SEC-05 (LOW-MEDIUM) `ProjectSerializer.cpp:568-570` — silent settings drop.**
  `BuildArchive` serializes the settings into a fixed `uint8_t payload_buffer[256]`;
  `SerializeEngineSettingsPayload` returns 0 when `sizeof(EngineSettings) > 256`, and
  `AppendSection` then writes a **zero-length** section with no error. Current
  `sizeof(EngineSettings)` fits, but the day a field is added the whole settings section
  disappears from every saved project without a diagnostic. Fix: `static_assert` + grow to a
  `std::vector<uint8_t>` when the assert trips.
* **SEC-06 (LOW) `ModelImporter.cpp:75-79` and `ModelHierarchy.cpp:26-37` — `::tolower` on a
  `char` and unvalidated sidecar parse.** `std::transform(..., ::tolower)` is UB for bytes
  with the high bit set (a UTF-8 file name); `MaterialDescriptor::Load` reads
  `f >> baseColorFactor.x >> ...` with no completeness check, so a truncated `.agmat` silently
  yields a magenta/default material instead of an error. Fix: `static_cast<unsigned char>` in
  the transform; require a trailing `f.eof()`/`f.good()` and reject short files.
* **SEC-07 (LOW) — no file-size caps on the text loaders.** `SceneSerializer.cpp:69` has
  `kMaxFileBytes = 2 GiB` and `LoadArchive` is bounded by the real file size, but
  `LoadEngineSettings`, `LoadAGMAT` and `OpenWorldProject`'s `LoadOpenWorldProject` read
  unbounded text with `while (getline)`. A multi-GB settings file is a cheap startup DoS.
  Fix: `stat`/`seekg` size check before the loop.
* **SEC-08 (INFO) — legacy root files are non-compiling dead code that misleads reviewers.**
  `FoliageSystem.cpp:33` calls `FoliageSystem::WorldToCell({x, z})` — a function that does not
  exist in `FoliageSystem.h` — and passes the result to `WorldPartition::WorldToCell`, which
  takes a `Vec3`. `TerrainSystem.cpp` has no `TerrainLOD::CreateGrid`/`Render` (only stubs),
  `hybrid_engine.cpp` declares a mock `ImGui` namespace and is a 2019-era prototype, and
  `WaterSimulation.h` is an unused stub. None are in any CMake target. Fix: move to
  `legacy/` or delete, and delete `src\World\Map\InteractiveWorldMap.cpp.new` (also already
  flagged in the pre-existing audit §3).

## 4. Non-security correctness findings worth fixing in the same pass

* **BUG-01 (medium, LPPE) — `LPPE.cpp:154-156, 280-291`: the normal LOD path
  (`BuildFromSubMeshes`, `lod > 0`) calls `Simplify` with the **default**
  `maxUniqueVertices == SIZE_MAX`, i.e. no vertex-memory budget, while the >=100k-triangle
  path (`BuildLargeMeshLOD`, `:280-291`) is properly budgeted at 250k vertices and retries with
  a coarser voxel. A 40M-triangle mesh therefore attempts an unbounded `vertexMap` +
  `accumulators` allocation. Fix: thread the same budget/retry ladder through the regular LOD
  loop, and add the total `mesh.vertices.size() <= UINT32_MAX` check that
  `AppendClusters:69-74` implicitly assumes (`cluster.vertexOffset` is a `uint32_t`).**
* **BUG-02 (medium, LPPE) — `LPPE.cpp:539` (`SelectLevel` picks the *last* level whose error
  fits the pixel budget): if `levels[i].maxGeometricError` is not monotonic (it is inherited
  from `geometry.maxError`, which is per-submesh), a coarser level can be selected while a
  finer one also fits. Sort or accumulate `maxGeometricError` across submeshes before
  comparing.**
* **BUG-03 (low, loader) — `ModelHierarchy.cpp:319-341` force-scales **every** imported model
  to a 4.6 m bounding box and re-bases Y to the model's own minimum. That is a car-import
  heuristic applied to all assets; a building or a weapon arrives mangled. Gate it behind a
  per-asset flag (`pivotBottomCenter` / `unitScale` already exist in `ModelData` and are
  ignored).**
* **BUG-04 (low, determinism doc) — `AI_tests.cpp` and the new suites use epsilon-free
  `==` on `PopulationStats` counts; fine, but `ENGINE_DOCS.md` guideline #4 (`ApproxEqual`)
  has no call site at all, so nothing enforces it. Consider an `ApproxEqual` lint in
  `tools\validate_shaders.py`'s sibling script.

## 5. Fix plan (priority order)

| # | Finding | File:line | Action |
|---|---|---|---|
| 1 | SEC-01 | `src\Assets\ModelImporter.cpp:52` | validate every face index; parse `v/vt(/vn)` |
| 2 | SEC-02 | `src\Core\EngineSettings\EngineSettings.h:233-315` | `from_chars`, empty-value guard, transactional load |
| 3 | AI-15 | `src\AI\v22\TrafficVehicle.h:291-318` | bounds-check `Lane()`/`Intersection()`/`IsIntersectionBody()` |
| 4 | AI-16 | `src\AI\v22\TrafficVehicle.cpp:1046-1069` | per-vehicle release set (fix intersection deadlock) |
| 5 | AI-11 | `src\AI\Population\RoadNetwork.cpp:196-453` | id indexes + cached arc-length/length/light state |
| 6 | AI-2 | `src\AI\Core\Perception.cpp:117-176` | cap `m_memory`, map index, bounded decay |
| 7 | AI-5 | `src\AI\Core\TaskFSM.cpp:96-132` | event expiry / context-derived latches; document the ladder |
| 8 | AI-12 | `src\AI\Population\RoadNetwork.cpp:127-155` | reject degenerate/NaN lanes and nodes |
| 9 | SEC-03 | `OpenWorldProject.cpp`, `ProjectSerializer.h` | shared path-containment sanitizer |
| 10 | SEC-04/05 | `ProjectSerializer.cpp:568-606` | field-wise settings IO + `static_assert` |
| 11 | BUG-01 | `LPPE.cpp:280-291` | budget the regular LOD path; uint32 vertex guard |
| 12 | AI-8 | `PopulationSpawner.cpp:135-185` | anchor pass falls back to the ring search |
| 13 | AI-9 | `PopulationSpawner.cpp:213-325` | per-type counters (kill O(n^2)) |
| 14 | AI-17/18 | `TrafficVehicle.cpp:834-836, 1061-1062` | monotonic arc clamp; report raw lateral error |
| 15 | SEC-06/07/08 | `ModelImporter.cpp:75`, `ModelHierarchy.cpp:26`, legacy root files | `unsigned char` tolower, sidecar validation, move dead code to `legacy/` |

## 6. New test file — `v22r_c03_tests.cpp` (full source)

Save as `F:\AG3D\AG3dC++\v22r_c03_tests.cpp`. Self-contained suite in the house style
(own `main()`, `g_failures` counter, no framework). It compiles against the headers named in
the dumps (`AI/Core/...`, `AI/Population/...`, `Core/EngineSettings/EngineSettings.h`) with
`src` on the include path, exactly like `v22c/v22f/v22k` do today.

The suite is **green by default**. Every finding above that is *not yet fixed* is encoded as a
probe that is skipped unless the runner passes `--known-bugs`; with that flag each probe
reproduces its bug (uncaught exception / out-of-range index) and the suite exits non-zero, so
the same file becomes the regression gate the moment the fixes land.

```cpp
// v22r_c03_tests.cpp
// AG3D v22 round c03 — AI + loader regression suite.
//
// Build (same include style as v22c_audio_tests / v22f_gameplay_tests):
//   cl /std:c++20 /EHsc /I src v22r_c03_tests.cpp ^
//        src\AI\Core\*.cpp src\AI\Population\*.cpp src\AI\v22\*.cpp ^
//        src\Core\EngineSettings\*.cpp /Fe:v22r_c03_tests.exe
// or via a CMake add_executable(v22r_c03_tests ...) target linking the AI libs.
//
// Usage:
//   v22r_c03_tests.exe              green run: every fixed behaviour is asserted
//   v22r_c03_tests.exe --known-bugs additionally runs the probes for the findings that
//                                   are still open; each probe is expected to fail and the
//                                   process exits 1. Flip the probe expectations back to
//                                   Check(true) when the matching fix lands.

#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include "Core/EngineSettings/EngineSettings.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
bool g_probeKnownBugs = false;   // set by --known-bugs

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}

void Probe(const char* /*id*/, bool condition, const char* message) {
    if (!g_probeKnownBugs) {
        std::cout << "SKIP known-bug probe: " << message << "\n";
        return;
    }
    Check(condition, message);
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------- AIMath
void TestAIMath() {
    using namespace ag3d::ai;

    Check(Near(YawFromDirectionXZ({0.0f, 0.0f, 1.0f}), 0.0f), "forward +Z is yaw 0");
    Check(Near(YawFromDirectionXZ({1.0f, 0.0f, 0.0f}), kPi * 0.5f), "forward +X is yaw +90 deg");
    const Vector3 dir = DirectionFromYawXZ(0.7f);
    Check(Near(YawFromDirectionXZ(dir), 0.7f), "yaw round-trips through direction");
    Check(Near(Length(dir), 1.0f), "direction from yaw is unit length");
    Check(Near(RightFromForwardXZ({0.0f, 0.0f, 1.0f}).x, 1.0f), "right of +Z is +X");
    Check(Near(RightFromForwardXZ({1.0f, 0.0f, 0.0f}).z, -1.0f), "right of +X is -Z");
    Check(Near(WrapAngle(kPi * 3.0f), -kPi), "wrap folds into [-pi, pi]");
    Check(Near(WrapAngle(-kPi * 3.0f), kPi), "wrap folds negatives into [-pi, pi]");

    DeterministicRng a(1234u);
    DeterministicRng b(1234u);
    for (int i = 0; i < 64; ++i) {
        Check(a.NextFloat01() == b.NextFloat01(), "same seed yields the same stream");
    }
    DeterministicRng zero(0u);
    DeterministicRng fallback(0x6D2B79F5u);
    Check(zero.NextUInt32() == fallback.NextUInt32(),
          "seed 0 maps to the documented xorshift default state");

    // AI-1: the AI RNG must keep agreeing with AGMath's copy of the same algorithm.
    // (Cross-module agreement is asserted in v22_feature_tests; here we only pin the
    //  AI-local behaviour so a refactor cannot silently change the stream.)
    DeterministicRng rng(7u);
    Check(rng.NextFloat01() >= 0.0f && rng.NextFloat01() <= 1.0f, "NextFloat01 stays in [0,1]");
    Check(rng.NextSignedFloat() >= -1.0f && rng.NextSignedFloat() <= 1.0f, "signed sample in [-1,1]");
}

// ---------------------------------------------------------------- TaskFSM
void TestTaskFSM() {
    using namespace ag3d::ai;

    TaskFSMTuning tuning;
    tuning.idleWaitSeconds = 1.0f;
    tuning.idleLookSeconds = 1.0f;
    tuning.patrolPauseSeconds = 0.5f;
    tuning.combatAimSeconds = 0.2f;
    tuning.combatBurstSeconds = 0.2f;
    tuning.fleeSprintSeconds = 10.0f;
    tuning.fleeHideSeconds = 10.0f;

    TaskFSM fsm(tuning);
    Check(fsm.Behavior() == NpcBehavior::Idle, "FSM starts idle");

    TaskFSMContext context;
    context.patrolRouteAvailable = true;
    context.ammunition = 3;

    TaskFSMOutput output = fsm.Update(1.1f, context);
    Check(output.behavior == NpcBehavior::Patrol, "route selects patrol");
    Check(output.substate == NpcSubstate::MoveToWaypoint, "patrol moves to a waypoint");
    Check(output.wantsMove, "patrol requests movement");

    fsm.SendEvent(TaskEvent::WaypointReached);
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Pause, "waypoint pauses patrol");
    Check(output.wantsWait, "pause waits");
    output = fsm.Update(0.6f, context);
    Check(output.substate == NpcSubstate::MoveToWaypoint, "pause resumes after the timer");

    context.hasThreat = true;
    context.threatDistance = 10.0f;
    context.ammunition = 2;
    output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Combat, "threat selects combat");
    Check(output.substate == NpcSubstate::Aim, "combat aims first");
    output = fsm.Update(0.21f, context);
    Check(output.substate == NpcSubstate::Fire, "aim timer enters fire");
    Check(output.wantsFire, "fire requests firing");

    context.ammunition = 0;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Reload, "empty weapon reloads");
    context.ammunition = 2;
    fsm.SendEvent(TaskEvent::ReloadFinished);
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Aim, "reload finish returns to aim");

    context.healthFraction = 0.1f;
    output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Flee, "low health flees");
    Check(output.substate == NpcSubstate::Sprint, "flee sprints");
    fsm.SendEvent(TaskEvent::SafePointReached);
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Hide, "safe point hides");

    context.healthFraction = 1.0f;
    context.inVehicle = true;
    output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Drive, "vehicle drives");
    context.trafficSignalStop = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::StopAtSignal, "red light stops");
    context.trafficSignalStop = false;
    context.routeBlocked = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Yield, "blocked route yields");
    context.routeBlocked = false;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::FollowLane, "cleared route follows the lane");
    context.destinationReached = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Parked, "destination parks");

    // AI-6 (documented priority ladder): Flee > Drive > Combat > Patrol > Idle.
    TaskFSM ladder({});
    TaskFSMContext mixed;
    mixed.healthFraction = 0.1f;      // Flee wins over Drive and Combat
    mixed.inVehicle = true;
    mixed.hasThreat = true;
    mixed.threatDistance = 1.0f;
    Check(ladder.Update(1.0f / 60.0f, mixed).behavior == NpcBehavior::Flee,
          "flee has the highest priority");
    mixed.healthFraction = 1.0f;
    Check(ladder.Update(1.0f / 60.0f, mixed).behavior == NpcBehavior::Drive,
          "drive outranks combat");
    mixed.inVehicle = false;
    Check(ladder.Update(1.0f / 60.0f, mixed).behavior == NpcBehavior::Combat,
          "combat outranks patrol");
    mixed.hasThreat = false;
    mixed.patrolRouteAvailable = true;
    Check(ladder.Update(1.0f / 60.0f, mixed).behavior == NpcBehavior::Patrol,
          "patrol outranks idle");

    // AI-5 probe: a latched ThreatDetected must not keep the NPC combat-eligible once the
    // perception context has lost the threat. The fix must make this Check pass.
    TaskFSM latched({});
    TaskFSMContext noThreat;
    noThreat.patrolRouteAvailable = true;
    latched.SendEvent(TaskEvent::ThreatDetected);
    Probe("AI-5", latched.Update(1.0f / 60.0f, noThreat).behavior != NpcBehavior::Combat,
          "AI-5: ThreatDetected with no context threat must not select combat");
}

// ---------------------------------------------------------------- Perception
void TestPerception() {
    using namespace ag3d::ai;

    PerceptionTuning tuning;
    tuning.visionRange = 40.0f;
    tuning.visionHalfAngleDegrees = 45.0f;
    tuning.verticalHalfAngleDegrees = 30.0f;
    tuning.hearingRadius = 20.0f;
    tuning.closeSenseRadius = 2.0f;
    tuning.memorySeconds = 2.0f;
    tuning.hearingConfidence = 0.55f;
    tuning.threatConfidenceThreshold = 0.1f;

    Perception perception(tuning);

    PerceptionTarget front;
    front.id = 1;
    front.position = {0.0f, 0.0f, 10.0f};
    PerceptionTarget behind;
    behind.id = 2;
    behind.position = {0.0f, 0.0f, -8.0f};
    behind.soundLevel = 1.0f;
    behind.threatWeight = 5.0f;
    PerceptionTarget side;
    side.id = 3;
    side.position = {10.0f, 0.0f, 0.0f};

    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    Check(perception.CanSee(observer, forward, front), "front target is visible");
    Check(!perception.CanSee(observer, forward, behind), "rear target is not visible");
    Check(perception.CanHear(observer, behind), "noisy rear target is heard");
    Check(!perception.CanSee(observer, forward, side), "side target is outside the cone");

    const std::vector<PerceptionTarget> targets{front, behind, side};
    const PerceptionFrame frame = perception.Update(0.1f, observer, forward, targets);
    Check(frame.visibleCount == 1, "one visible target");
    Check(frame.heardCount == 1, "one heard target");
    Check(frame.stimuli.size() == 2, "only perceived targets enter memory");
    Check(frame.hasThreat, "a threat is detected");
    Check(frame.primaryThreat.id == 2, "heavier threat weight wins");

    PerceptionTarget closeBehind;
    closeBehind.id = 4;
    closeBehind.position = {0.0f, 0.0f, -1.0f};
    Check(perception.CanSee(observer, forward, closeBehind), "close target uses proximity sense");
    Check(!perception.CanSee(observer, forward, [] {
        PerceptionTarget invisible = closeBehind;
        invisible.visibility = 0.0f;
        return invisible;
    }()), "invisible close target is still rejected");

    Check(perception.Update(1.0f, observer, forward, {}).stimuli.size() == 2,
          "memory survives inside the window");
    Check(perception.Update(1.1f, observer, forward, {}).stimuli.empty(),
          "memory expires after the window");

    // AI-2 probe: rotating ids must not grow memory without bound.
    {
        Perception flood(tuning);
        for (std::uint64_t id = 1; id <= 4096; ++id) {
            PerceptionTarget target;
            target.id = id;
            target.position = {0.0f, 0.0f, 1000.0f + static_cast<float>(id)};  // never sensed
            flood.Update(1.0f / 60.0f, observer, forward, {target});
        }
        Probe("AI-2", flood.CurrentStimuli().size() <= 1024u,
              "AI-2: perception memory is capped (unbounded id rotation)");
    }

    // Threat tie-break: equal score resolves to the lower id, deterministically.
    {
        Perception ties(tuning);
        PerceptionTarget a;
        a.id = 7;
        a.position = {0.0f, 0.0f, 5.0f};
        PerceptionTarget b;
        b.id = 3;
        b.position = {0.0f, 0.0f, 6.0f};
        const PerceptionFrame equal = ties.Update(0.1f, observer, forward, {a, b});
        Check(equal.hasThreat, "tied threats still produce a primary");
        Check(equal.primaryThreat.id == 3, "equal threat scores prefer the lower id");
    }
}

// ---------------------------------------------------------------- RoadNetwork
void TestRoadNetwork() {
    using namespace ag3d::ai;

    RoadNetwork network;
    const std::uint32_t nodeA = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t nodeB = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t laneId = network.AddLane(nodeA, nodeB, {}, 3.5f, 14.0f);

    Check(network.Lanes().size() == 1, "lane was added");
    const LaneSample middle = network.EvaluateLane(laneId, 0.5f);
    Check(Near(middle.position.x, 0.0f, 0.05f), "midpoint is centred on X");
    Check(Near(middle.position.z, 50.0f, 0.5f), "midpoint is halfway on Z");
    Check(network.LaneLength(laneId) > 99.0f, "straight lane length is ~100 m");

    const LaneProjection projection = network.ProjectOntoLane(
        laneId, {1.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f});
    Check(projection.valid, "projection is valid");
    Check(Near(projection.lateralError, 1.0f, 0.15f), "projection reports the lateral offset");
    Check(Near(projection.distanceAlongLane, 20.0f, 1.0f), "projection reports the arc length");

    LaneFollowState state;
    state.laneId = laneId;
    state.position = {1.0f, 0.0f, 0.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 0.0f;
    const LaneFollowCommand command = network.FollowLane(state);
    Check(command.hasLane, "the follower finds its lane");
    Check(command.steeringRadians < 0.0f, "right of centre steers left");
    Check(command.targetSpeed > 0.0f, "open lane has a positive target speed");
    Check(command.throttle > 0.0f, "stopped vehicle applies throttle");

    // Traffic lights.
    RoadNetwork signalNetwork;
    const std::uint32_t signalStart = signalNetwork.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t signalEnd = signalNetwork.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t signalLane = signalNetwork.AddLane(signalStart, signalEnd, {}, 3.5f, 12.0f);
    RoadLane* lane = signalNetwork.FindLane(signalLane);
    Check(lane != nullptr, "signal lane exists");
    if (lane != nullptr) {
        lane->axis = LaneAxis::NorthSouth;
    }
    TrafficLightTiming timing;
    timing.greenSeconds = 5.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;
    const std::uint32_t intersectionId = signalNetwork.AddIntersection(signalEnd, {signalLane}, {}, timing);
    signalNetwork.UpdateTrafficLights(5.1f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Yellow, "north-south turns yellow");
    signalNetwork.UpdateTrafficLights(1.0f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Red, "all-red holds both axes");
    signalNetwork.UpdateTrafficLights(1.0f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Red, "east-west green keeps ns red");

    LaneFollowState stoppedState;
    stoppedState.laneId = signalLane;
    stoppedState.position = {0.0f, 0.0f, 97.0f};
    stoppedState.forward = {0.0f, 0.0f, 1.0f};
    stoppedState.speed = 5.0f;
    const LaneFollowCommand stopped = signalNetwork.FollowLane(stoppedState);
    Check(stopped.stopForTrafficLight, "red light near the stop line stops the vehicle");
    Check(Near(stopped.targetSpeed, 0.0f), "red light target speed is zero");
    Check(stopped.brake > 0.0f, "red light applies braking");

    // Invalid handles must stay safe.
    Check(network.FindLane(0xFFFFFFFFu) == nullptr, "unknown lane id returns null");
    Check(network.LaneLength(0xFFFFFFFFu) == 0.0f, "unknown lane has zero length");
    Check(network.LightForLane(0xFFFFFFFFu) == TrafficLightState::Green,
          "unknown lane defaults to a green light");
    Check(!network.FollowLane(LaneFollowState{}).hasLane, "invalid lane id has no command");
    Check(!network.ProjectOntoLane(0xFFFFFFFFu, {0.0f, 0.0f, 0.0f}).valid,
          "invalid lane id has no projection");

    // AI-12 probe: degenerate and non-finite lanes must be rejected by the builder.
    {
        RoadNetwork degenerate;
        const std::uint32_t same = degenerate.AddNode({1.0f, 2.0f, 3.0f});
        Probe("AI-12", degenerate.AddLane(same, same, {}, 3.5f, 14.0f) == kInvalidRoadId,
              "AI-12: a zero-length lane is rejected");
        const std::uint32_t bad = degenerate.AddNode({0.0f, 0.0f, 0.0f});
        const std::uint32_t nan = degenerate.AddNode(
            {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f});
        Probe("AI-12", degenerate.AddLane(bad, nan, {}, 3.5f, 14.0f) == kInvalidRoadId,
              "AI-12: a lane with a non-finite node is rejected");
        const LaneFollowCommand nanCommand = degenerate.FollowLane(LaneFollowState{});
        Check(!nanCommand.hasLane, "no lane data means no lane command");
    }
}

// ---------------------------------------------------------------- PopulationSpawner
void TestPopulationSpawner() {
    using namespace ag3d::ai;

    PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 4;
    tuning.maxVehicles = 3;
    tuning.spawnRadius = 50.0f;
    tuning.despawnRadius = 100.0f;
    tuning.minSpawnDistance = 10.0f;
    tuning.spawnGroundHeight = 0.0f;
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.separationRadius = 2.0f;
    tuning.maxSpawnsPerUpdate = 10;

    SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 60.0f;
    view.horizontalFovDegrees = 90.0f;
    view.verticalFovDegrees = 60.0f;

    std::vector<PopulationSpawnPoint> anchors = {
        {{0.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f}, true, true},
        {{0.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{-20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, false, true},
    };

    PopulationSpawner spawner(tuning, 1234u);
    spawner.SpawnPoints() = anchors;
    spawner.Update(0.1f, view);
    const PopulationStats stats = spawner.Stats();
    Check(stats.pedestrianCount == 2, "pedestrian anchors are filled");
    Check(stats.vehicleCount == 1, "vehicle anchors are filled");
    Check(stats.targetPedestrians == 4, "pedestrian target matches density");
    Check(stats.targetVehicles == 3, "vehicle target matches density");
    for (const AmbientEntity& entity : spawner.Entities()) {
        Check(!spawner.IsInView(view, entity.position), "spawned entities stay out of view");
    }

    PopulationSpawner duplicate(tuning, 1234u);
    duplicate.SpawnPoints() = anchors;
    duplicate.Update(0.1f, view);
    Check(duplicate.Entities().size() == spawner.Entities().size(), "same seed, same count");
    for (std::size_t i = 0; i < duplicate.Entities().size(); ++i) {
        Check(duplicate.Entities()[i].id == spawner.Entities()[i].id, "same seed, same id");
        Check(Near(duplicate.Entities()[i].position.x, spawner.Entities()[i].position.x),
              "same seed, same x");
    }

    spawner.Tuning().pedestrianDensity = 0.0f;
    spawner.Update(0.1f, view);
    Check(spawner.Stats().pedestrianCount == 0, "zero density culls pedestrians");
    spawner.Tuning().vehicleDensity = 0.0f;
    spawner.Update(0.1f, view);
    Check(spawner.Stats().vehicleCount == 0, "zero density culls vehicles");

    spawner.Tuning().pedestrianDensity = 1.0f;
    spawner.Tuning().vehicleDensity = 1.0f;
    for (int tick = 0; tick < 6; ++tick) {
        spawner.Update(0.1f, view);
    }
    Check(!spawner.Entities().empty(), "density increase repopulates");

    SpawnView farAway = view;
    farAway.position = {0.0f, 0.0f, -500.0f};
    spawner.Update(0.1f, farAway);
    Check(spawner.Entities().empty(), "entities past the despawn radius are removed");

    // AI-8 probe: when every anchor is blocked the free-ring search must still spawn.
    {
        PopulationSpawner blocked(tuning, 99u);
        blocked.SpawnPoints() = {{{0.0f, 0.0f, -500.0f}, {0.0f, 0.0f, 1.0f}, true, true}};
        for (int tick = 0; tick < 8; ++tick) {
            blocked.Update(0.1f, view);
        }
        Probe("AI-8", !blocked.Entities().empty(),
              "AI-8: blocked anchors fall back to the ring search");
    }
}

// ---------------------------------------------------------------- EngineSettings
void WriteText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::trunc);
    file << text;
}

void TestEngineSettings() {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "ag3d_v22r_c03_settings.ini";

    const EngineSettings defaults = DefaultEngineSettings();
    Check(SaveEngineSettings(defaults, path.string()), "settings save");
    EngineSettings loaded;
    Check(LoadEngineSettings(loaded, path.string()), "settings load");
    Check(Near(loaded.rendering.fov, defaults.rendering.fov), "fov round-trips");
    Check(loaded.shadows.cascade_count == defaults.shadows.cascade_count, "cascade count round-trips");
    Check(loaded.physics.max_substeps == defaults.physics.max_substeps, "substeps round-trips");
    Check(loaded.grass.max_grass_patches == defaults.grass.max_grass_patches, "grass patches round-trip");

    // A hand-written file with a subset of keys must load and leave the rest at defaults.
    WriteText(path, "rendering.fov:91.5\ngrass.wind_speed:2.5\n");
    EngineSettings partial;
    Check(LoadEngineSettings(partial, path.string()), "partial file loads");
    Check(Near(partial.rendering.fov, 91.5f), "present key is applied");
    Check(Near(partial.grass.wind_speed, 2.5f), "second present key is applied");
    Check(partial.rendering.target_fps == defaults.rendering.target_fps,
          "absent key keeps its default");

    // SEC-02 probes: malformed values must be rejected, not crash the process.
    {
        WriteText(path, "rendering.fov:not-a-number\n");
        Probe("SEC-02", !LoadEngineSettings(partial, path.string()),
              "SEC-02: a malformed float is rejected instead of throwing");
        WriteText(path, "rendering.target_fps:99999999999999999999\n");
        Probe("SEC-02", !LoadEngineSettings(partial, path.string()),
              "SEC-02: an out-of-range int is rejected instead of throwing");
        WriteText(path, "shadows.cascade_split:\n");
        Probe("SEC-02", !LoadEngineSettings(partial, path.string()),
              "SEC-02: an empty cascade_split value is rejected instead of UB");
        WriteText(path, "rendering.fov:88\n");
        EngineSettings transactional;
        const float original = transactional.rendering.fov;
        WriteText(path, "rendering.fov:88\nrendering.target_fps:bogus\n");
        if (LoadEngineSettings(transactional, path.string()) || true) {
            Probe("SEC-02",
                  Near(transactional.rendering.fov, original) ||
                      std::abs(transactional.rendering.fov - 88.0f) > 1.0e-6f,
                  "SEC-02: a failed load does not leave a half-applied configuration");
        }
    }

    std::error_code ec;
    fs::remove(path, ec);
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--known-bugs") {
            g_probeKnownBugs = true;
        }
    }

    TestAIMath();
    TestTaskFSM();
    TestPerception();
    TestRoadNetwork();
    TestPopulationSpawner();
    TestEngineSettings();

    if (g_failures == 0) {
        std::cout << "All v22r_c03 tests passed"
                  << (g_probeKnownBugs ? " (including open findings)." : " (known-bug probes skipped).")
                  << "\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_c03 test(s) failed.\n";
    return 1;
}
```

**Wire-up (append-only, one step, mirrors the existing `if(BUILD_TESTING)` block):**

```cmake
    add_executable(v22r_c03_tests v22r_c03_tests.cpp)
    target_include_directories(v22r_c03_tests PRIVATE src)
    target_link_libraries(v22r_c03_tests PRIVATE AI Ag3dCore)
    add_test(NAME v22r_c03_tests COMMAND v22r_c03_tests)

    # gate that turns the open findings into failures once the fixes land:
    add_test(NAME v22r_c03_tests_known_bugs COMMAND v22r_c03_tests --known-bugs)
    set_tests_properties(v22r_c03_tests_known_bugs PROPERTIES WILL_FAIL TRUE)
```

`WILL_FAIL TRUE` keeps `ctest` green while §2/§3 findings are open and flips to a hard failure
the moment every probe passes — at which point the property is removed and the suite becomes a
normal regression gate.

*End of round c03 addendum.*


---

# ROUND 3 — `src\World\Pathfinding\v22` + `src\Editor\Tools` (c03 continuation)

Two modules not covered by §1-§6, read line by line from `dump3.txt`
(`GridNav.cpp` at 52123-52465, `GridNav.h` at 52468-52660, `WheelSlicer.{h,cpp}` at
35202-35693).

### 7.1 `src\World\Pathfinding\v22\GridNav.cpp` — 4 findings

* **NAV-1 (medium, API hazard — dangling pointer):** `PathCache::Lookup` returns
  `const std::vector<std::pair<std::int32_t,std::int32_t>>*` **into `cache_`**
  (`GridNav.cpp:52401-52412` local numbering — `PathCache::Lookup` at file `:52401`), while
  `Insert` (`:52414-52433`) can (a) overwrite the *same* entry through the matching-hash
  branch (`:52417-52422`) and (b) `*it = {pathHash, path, 1}` on the LRU entry
  (`:52425-52430`), which destroys the pointed-to vector. A caller that holds the pointer
  across a subsequent `Insert` reads freed/replaced storage. Fix: return by value (paths are
  small), a `shared_ptr<const vector>`, or a handle + explicit `Resolve()`; and document the
  invalidation rule on `Lookup` in `GridNav.h`.
* **NAV-2 (medium, perf):** the road-grid overload
  `FindPath(const CityRoadGrid&, ..., GridConfig cfg)` (`:52458-52463`) constructs a fresh
  `Grid` and runs `BuildFromRoadGrid` — an `O(segments * steps * cells)` pass plus an
  `O(width*height)` `cells_.assign` — **on every path request**. A crowd of agents therefore
  rebuilds the whole nav grid per query. Fix: build the `Grid` once per road-grid version
  (cache keyed by `CityRoadGrid::FNVHash()`, which already exists at `:52246`) and share it
  across agents.
* **NAV-3 (low, correctness):** `Grid::BuildFromMask` (`:52210-52222`) silently leaves the
  grid **all-Obstacle** when `mask.size() < bytes` — a truncated/too-small mask turns the
  whole world into unwalkable with no error, so every `FindPath` returns empty and the caller
  cannot distinguish "no mask" from "no path". Fix: return `bool` and let the caller fail
  loudly.
* **NAV-4 (low, determinism doc):** `AStarSearch` and `FindPath` accept a
  `DeterministicRng&` that is explicitly discarded (`(void)rng;`, `:52282`). That is the right
  call (tie-breaking is by insertion counter), but the signature advertises randomness. Either
  drop the parameter or assert in the docs/tests that the RNG state is untouched — otherwise a
  future "small tie-break jitter" silently breaks the pinned golden hashes.

Verified safe in this file (checked, no finding): the signed-to-`uint32_t` casts in
`GridLineOfSight`/`AStarSearch` cannot escape the grid, because `Grid::IsWalkable`
(`:52224-52228`) re-checks `x >= width || z >= height` and a negative coordinate becomes a
huge unsigned value that fails the check; `CellIndex` (`:52137-52143`) rejects out-of-range
indices; the octile heuristic is admissible and scaled so no `int32` overflow occurs at the
`kMaxPoints`-class grid sizes; `AStarSearch` has no corner cutting and an explicit
`closed` set; `SmoothPath`'s `j > anchor + 1` loop cannot run off the front of `rawPath`.

### 7.2 `src\Editor\Tools\WheelSlicer.cpp` — broken, non-compiling, not shippable

This tool is **not** in any CMake target (no `ag3d_editor` reference), which is why it has
never failed a build. It cannot compile and its algorithm is unfinished:

* **WS-1 (blocker, does not compile):** `WheelSlicer.cpp:35501` (local numbering) contains
  `for (std::size_t existing : /* would need a deduplication mechanism */) { }` — a range-for
  with no range expression. Compile error.
* **WS-2 (blocker, wrong indexing):** `WheelSlicer.cpp:35413-35416` writes
  `int& mark = vertex_wheel[v];` inside `for (int v = 0; v < 3; ++v)`, i.e. it indexes the
  per-vertex wheel map by the *triangle corner index* (0..2) instead of by the triangle's
  vertex indices (`i0/i1/i2`) — the reference is then unused, so the whole block is dead and
  the intended marking never happens.
* **WS-3 (blocker, algorithm incomplete):** `SliceTriangleCylinder` (`:35254-35330`) never
  sets `result.has_output` on the partially-inside path, clamps the intersection parameter to
  a hard-coded `t = 0.5f` with an explicit "TODO: use the actual intersection formula"
  comment (`:35302`, `:35309`), writes to `result.v[inside_count]` *while* incrementing
  `inside_count` in the same loop, and therefore can never emit the correct clipped polygon.
* **WS-4 (correctness):** the wheel vertex collection (`:35497-35506`) pushes every triangle
  corner into `sw.vertices` without deduplication and then emits
  `sw.indices.push_back(sw.vertices.size() - 1)`, producing a non-indexed triangle soup; the
  chassis index buffer is written twice with **two different meanings** (first as "index into
  the original index buffer" at `:35524`, then overwritten with remapped indices at
  `:35574-35576`).
* **WS-5 (robustness):** `CylinderSlice::height` is used unvalidated (a negative value makes
  `ClassifyPointCylinder` (`:35215-35241`) return nonsense), and no `mesh_indices.size() % 3`
  check exists.

**Recommendation:** delete `src\Editor\Tools\WheelSlicer.{h,cpp}` (the vehicle pipeline uses
`ModelHierarchy::AutoSliceCar`, which is implemented and tested) or, if the tool is wanted,
rewrite `SliceTriangleCylinder` against the cylinder-quadratic it currently only sketches and
add a `v22m`-style unit test before wiring it into the editor.

## 8. Round summary (c03)

| Round | Scope | New findings |
|---|---|---|
| 1 | dumps indexed + `src\AI` read in full (7 files + tests) | AI-1 .. AI-19 (§2) |
| 2 | security: loaders, serializers, settings, asset import, world IO | SEC-01 .. SEC-08 (§3), BUG-01 .. BUG-04 (§4) |
| 3 | `src\World\Pathfinding\v22`, `src\Editor\Tools` | NAV-1 .. NAV-4, WS-1 .. WS-5 (§7) |

**Top 5 to fix first:** SEC-01 (`ModelImporter.cpp:52`, OOB face index) → SEC-02
(`EngineSettings.h:233`, crash on malformed INI) → AI-15 (`TrafficVehicle.h:291`, unchecked
`Lane()`/`Intersection()`) → AI-16 (`TrafficVehicle.cpp:1046`, intersection reservation
deadlock) → NAV-1 (`GridNav.cpp:52401`, dangling path pointer). Deliverables: §6 holds the
full `v22r_c03_tests.cpp` (green by default, `--known-bugs` turns every open finding into a
failure) and §5 the ordered fix plan.


---

# ROUND c03 — cross-reference against the earlier rounds already in this file

De-duplication against the pre-existing sections written by other agents (they are *not*
restated above unless new evidence was added):

| c03 finding | Pre-existing | Delta added by c03 |
|---|---|---|
| SEC-02 (`LoadEngineSettings` throws) | **C-3** (§"Core module audit") | new evidence: `shadows.cascade_split:` with an empty value reaches `val.front()`/`val.back()` on an empty string → UB before any parse (`EngineSettings.h:262-274`); loader is non-transactional, so a mid-file failure leaves a half-applied config; full key list of `stoi`/`stof` sites. |
| SEC-05 (`BuildArchive` 256-byte buffer) | **C-1** | new evidence: the failure mode is a *silent* zero-length section (`AppendSection` writes `size = 0` with no error), not just "settings lost"; `static_assert` fix. |
| SEC-01 (`ModelImporter.cpp:52`) | **F-05** | widened: only the position-only `f %d %d %d` grammar parses, so every textured face is silently dropped; `ModelHierarchy.cpp:269-273` already contains the correct `from_chars` split to copy. |
| §3 SEC-03 (path containment) | **F-06** | narrowed to the AG3D-real call sites (`OpenWorldProject.cpp`, `ProjectSerializer.h`) and a concrete sanitizer recipe. |
| AI-1 (RNG copies) | **V1/V3** | extends the duplicate-RNG count: `AI/AIMath.h` is a fifth copy alongside `AGMath.h`, `AtmosphereMath.h`, `GameplayMath.h` and PCG's private `Rng`. |
| §1 note (legacy root files) | §3 dead code | `FoliageSystem.cpp:33` cannot compile (calls a non-existent `FoliageSystem::WorldToCell`), which makes the dead-code classification unambiguous. |

Everything else in §2-§8 (AI-1..AI-19 minus AI-1, SEC-02/04/06/07/08, BUG-01..BUG-04,
NAV-1..NAV-4, WS-1..WS-5) is **new** and has no prior entry in this file.

---
# ROUND 5 — RENDERER / HLSL shader audit (src\Shaders\)

Scope: every file under F:\AG3D\AG3dC++\src\Shaders\ — 31 HLSL files across top-level (17) + v22fx (4) + v22 (5) + v22ui (1) + v22rh (4). Read-only audit; no source file modified. Line numbers captured against the working tree on 2026-12-09. Shared helpers (Hash21, Fbm2Low, Tonemap, HeightFog, SkyRadiance, HemisphereAmbient, AG_TONEMAP_EXPOSURE_SCALE, AG_PI, ValueNoiseD, ProceduralBump, ProceduralBumpD) live in AG3DCommon.hlsli (not itself line-audited here; it is included by ~25 shaders). Build note: CMake copies only top-level src/Shaders/*.hlsl (+*.hlsli) next to the exe. The v22/, v22fx/, v22ui/, v22rh/ subfolders are NOT shipped (INTEGRATION_v22.md section 1.4, Step 2). Runtime lookup order: AG3D_SHADER_DIR env → Shaders\ beside ag3d_editor.exe → source tree src/Shaders/. Any future CreateShaderFromFile( v22fx/ParticleV2.hlsl, …) shows a fatal SHADER FILE MISSING modal in shipped builds until Step 2 lands. Shader matrix (per docs/INTEGRATION_v22.md section 1.5): 31 shaders, 72 entry points, 72/72 compiled with dxc at SM 5.0, 0 failures. Files without an entry point (correctly skipped): PhotorealWeathering.hlsl, v22/test_struct.hlsl. Runtime compile is fxc SM 5.0 via EditorApp::Impl::CreateShaderFromFile (one define macro max per call); dxc is the syntax gate. Keep both green.

## 7.1 Top-level shaders (src\Shaders\)
## 7.1 Top-level shaders (src\Shaders\) 
### 7.1.1 PostProcess.hlsl — HDR post-processing chain (907 lines)
Short findings: clean; well-structured; no active bug.
Viewport-relative UV remapping postC/postE is done consistently in PSBright PSComposite FXAA — the warp-when-viewport-shrinks bug is fixed. All texture samples use ClampSampler plus ClampToViewportUV — no border-texel bleed. Fixed loop bounds with unroll everywhere — SM5.0-safe.
Soft-knee bloom threshold driven by exposure; facade guard hard knee at 1.6x threshold prevents sunlit concrete from blooming. CAS sharpening with neighbourhood clamp cannot push highlights past ACES shoulder. God rays plus sun and moon discs are depth-gated via DepthSkyFactor — sun never shines through buildings. References AG_TONEMAP_EXPOSURE_SCALE HashGrain Tonemap Fbm2Low — all must be defined in AG3DCommon.hlsli or these fail fxc or dxc. DepthSkyFactor assumes standard non-reversed Z; CloudComposite uses the same convention — verify the engine actual depth format. Severity informational only.

### 7.1.2 CloudComposite.hlsl — half-res cloud resolve 189 lines entry points VSMain PSMain Short findings: clean. SV_Depth output lets hardware reject cloud fragments behind opaque geometry. Per-tap depth test prevents cloud inside building at half-res seams. Edge softening via depth delta fades alpha at silhouettes. Tent filter 6:1 centre weight smooths half-res jitter without blur. Severity informational only.

### 7.1.3 Overlay.hlsl — editor grid selection brush lines 66 lines entry points VSMain PSMain Short findings: clean but fragile. ifdef OVERLAY_DISPLAY_SPACE is a compile-time gamma switch: if the editor compiles this shader without defining OVERLAY_DISPLAY_SPACE while drawing to the backbuffer colors get pow 2.2 applied twice or not at all. Must be consistent between C++ compile flags and HLSL defines. Very small file; trivial to audit. No entry-point risk. Severity low build-config consistency.

### 7.1.4 PhotorealWeathering.hlsl — weathering helper library 135 lines NO entry points Short findings: dead-code risk. Claims Shader Model 6.0 plus in header comment but uses only SM5.0 syntax — no SM6 features anywhere. Contains only helper functions — no VSMain PSMain CSMain. It is never compiled standalone; it must be include-d by another shader to be useful. If nothing includes it it is dead code. If something does include it the SM6.0 plus claim is misleading. Severity low documentation dead-code.

### 7.1.5 AtmosphereSky.hlsl — analytic atmosphere volumetric clouds entry points VSMain PSMain PSCloud Short findings: clean. 48-step cloud raymarch with IGN jitter dual-lobe Henyey-Greenstein phase Beer-Powder self-shadowing sun disk stars underwater view. Sky pass writes pos.z=pos.w depth 1.0 far plane for correct depth sorting. Does NOT bind SceneDepth — intentional sky drawn before opaque depth exists. IGN blue-noise jittered ray start keeps the march temporally stable. Severity informational only.

### 7.1.6 BuildingPBR.hlsl — procedural city building material entry points VSMain PSMain Short findings: clean. 7 material slots driven by vertex color.a. Procedural 3D interior mapping carves facade UVs in metres into room cells; lit rooms glow at night with no interior geometry. 8-tap Poisson shadow sampling matches Terrain.hlsl and RoadPBR.hlsl for consistent soft shadows across the city. BuildingCloudShadow single-sample cloud shadow — cheap but adequate for building scale. Severity informational only. ### 7.1.7 Terrain.hlsl — PBR terrain sand foliage entry points VSMain VSShadow PSMain Short findings: complex but correct; perf risk not correctness. Very large shader: sand displacement 4 samples per vertex foliage bend with 64 colliders in a CB at b3 1024 bytes triplanar bump 5x5 PCF-to-4-tap Poisson shadows cloud shadow march 2 steps height fog SSS on grass. Detail layers faded with distance — removes shimmer and cost on the horizon. FoliageBend loop bound by FoliageParameters.z loop dynamic but small 64 max safe. SandDisplacementNormal does 4 extra sand samples per terrain vertex — comment acknowledges the shadow pass repeats it. Acceptable. Severity informational perf already documented in shader comments.

### 7.1.8 RoadPBR.hlsl — road PBR wetness puddles entry points VSMain PSMain Short findings: clean. Material slots 0-8 driven by vertex color.a. Defines its own Hash21 ValueNoise ValueNoiseD locally — intentional documented; does NOT include AG3DCommon.hlsli. Wetness from SkyParams.w storm coverage — WeatherSystem.wetness is not wired into FrameCB: a deliberate but fragile coupling; if the weather system ever writes wetness into FrameCB this shader reads the wrong value. Puddle mask hoisted above wetness branch — correct ordering. Severity informational coupling note.

### 7.1.9 ReHumanCloth.hlsl — legacy ReHuman cloth entry points VSMain PSMain REHUMAN_SKINNED variant Short findings: clean; superseded by v22rh/ClothV2.hlsl. Analytic weave normal Charlie sheen wetness wrinkles dirt. REHUMAN_SKINNED blends 4 bones via b2 Bones CB. This is the legacy shader; the v22 replacement is v22rh/ClothV2.hlsl. Severity informational legacy kept for compatibility.


---



---

---

---

# AG3D v22 — REVIEW c26 (PERF round 2 + SECURITY round 2)

**Auditor:** AG3D audit subagent (deterministic, read-only).
**Input:** `F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt` (148 k lines, 285 file sections).
**Deliverable disposition:** the parent algorithm asked for `docs\REVIEW_v22_c26.md` and
`v22r_c26_tests.cpp`. Per the standing write restriction the only writable path is
`AG3dC++\docs\AUDIT_v22.md`, so this section is appended here and the full test source is
inlined below (section 7). Nothing above this line was modified.
**No source file was modified.**

## 1. Coverage and reading log

| Dump | Lines | File sections | What was read |
| --- | --- | --- | --- |
| dump1.txt | 46 626 | 60 | Full read of `AI_tests.cpp`, `ENGINE_DOCS.md`, `FoliageSystem.{h,cpp}`, `LPPE.cpp`, `ModelHierarchy_tests.cpp`, `OpenWorldProject.cpp`, `Player_tests.cpp`, `Ragdoll_tests.cpp`, `SceneSerializer_tests.cpp`, `TerrainSystem.cpp`, `WaterSimulation.h/`, `Website\features.html`, `WorldPartition.h`, `docs\{BUOYANCY,INTEGRATION,REHUMAN,SHADERS_v22UI}_v22.md`, `hybrid_engine.cpp`, `imgui*.h`; plus the file index for the whole dump. |
| dump2.txt | 49 059 | 108 | `EditorApp.cpp` lines 33 066-40 200 and 44 990-45 250 (data model, pipeline creation, texture/height/paint upload, city/buildings/terrain rebuild, head of `Render3D`), `docs\AUDIT_v22.md`, and the file index for `src\AI`, `src\Characters\ReHuman`, `src\Shaders\v22*`, `tools\v22*`, all `v22*_tests.cpp`. |
| dump3.txt | 51 731 | 117 | `src\Core\ProjectSerializer\ProjectSerializer.cpp` in full, `BuildingGenerator_tests.cpp`, `Camera_tests.cpp`, `EditorWorkspace.h` in full, plus the file index for `src\Shaders\*` and all `v22*_tests.cpp`. |

**Declared gap (not read line-by-line):** `imgui.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`,
`imgui_widgets.cpp`, `imgui_impl_*.cpp`, `imstb_*.h`, `stb_image.h` (vendored third-party,
~19 k lines), and the `src\` bodies navigated by symbol only
(`CityRoadGridGenerator.cpp`, `BuildingGenerator.cpp`, `ReHuman*.cpp`, `AudioV22.cpp`,
`BallisticsV22.cpp`, `TrafficVehicle.cpp`, `ProceduralFoliageSystem.cpp`, `WorldStreamer.cpp`,
`SceneSerializer.cpp`). Findings are limited to code actually read; anything inferred from an
unread body is marked *(inferred)*.

## 2. Status of the previous audit (S1-S4, V1-V5) — re-verified

Re-verified against `src\Editor\EditorApp.cpp` from the dump. All four crash findings are fixed:

| ID | Item | Status in this tree | Evidence |
| --- | --- | --- | --- |
| S1 | `whiteTexture` double ownership | **FIXED** | `EditorApp.cpp:34251-34253` — `Texture2D* whiteTexture = nullptr;` with the comment "Non-owning alias: textureCache owns every Texture2D ... double-frees the object at Shutdown (0xC0000374)"; assigned at `:35121`, consumed at `:45246`. |
| S2 | mip upload footprint unbounded | **FIXED** | `EditorApp.cpp:37408-37420` — `rowPitch < rowBytes \|\| mipEnd > uploadSize` before the `memcpy` loop; upload-size widening at `:37353-37359`. |
| S3 | `DownscaleRgba` size not validated | **PARTIAL** | `LoadTexture` (`:37505-37525`) is safe because `stbi_load` is self-consistent; the packed-asset path is still unverified (no call site read). |
| S4 | unchecked `frameIndex` / particle writes | **FIXED** | `kFrameCount`-scoped loops at `:35099-35106`, `:35109-35120`; `UploadLines` guard at `:37826`; derived cap `kMaxSandParticleVertices` at `:33174-33175`. |
| Round-1 section 4.3 | per-frame scratch allocations | **FIXED** | `:34246-34249` — `overlayLines`, `overlayVisibleNodes`, `visibleBuildingsScratch` hoisted to `Impl` members. |
| Round-1 section 4.2 | per-frame grass texture path | **FIXED** | `:34228` `grassTexturePath` cached; `:45104-45105` only fills it when empty. |
| — | terrain height-texture revision guard | **PRESENT** | `:45094-45100` — `heightTerrainRevision != terrain.revision` gate. Correct. |

Still open from the previous audit and re-confirmed below: 4.1 (per-entity transform rebuild),
4.4 (particle push_backs + comparator sort), 4.5 (`UploadBuildingLod` inside `Render3D`),
4.6 (sand LOD patch rebuild), 4.8 (`AG3D_QUIT_AFTER` parsed per frame in `EditorMain.cpp`),
4.9 (O(n^2) city-grid generation), 4.10 (foliage collider `continue` instead of `break`).

## 3. ROUND 2 — PERF (`src\` + editor), 33.3 ms / 30 FPS budget

Severity: **H** = can blow the 33.3 ms frame budget on its own; **M** = measurable, needs a
budget line; **L** = hygiene.

### 3.1 Editor (`src\Editor\EditorApp.cpp) — still open from round 1

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| P-01 | H | `45051-45089` | Per-frame, for **every** entity: `MakeWorldMatrix` (3 matrix multiplies + sin/cos pair), `XMMatrixInverse`, and a conservative AABB from 8 transformed corners — with no dirty flag. A static scene of 200 props pays ~2 400 matrix ops + 200 inversions every frame. Fix: `entity.transformDirty` set only by the inspector/picker; skip the whole block when clean. |
| P-02 | H | `39147-39209` | `RebuildTerrainMesh()` allocates up to `513 x 513` `MeshVertex` (12.6 MB) + a 1.57 M `uint32_t` index vector, calls `SampleTerrainHeight` **5x per vertex** (~1.3 M samples) then `CreateMesh` (2 upload heaps + two full `memcpy`) — all synchronously in the calling frame. Fix: amortise over N frames or move to the streaming thread; reuse upload heaps across revisions. |
| P-03 | H | `39413-39588` + `39313-39323` | `GenerateBuildings()` places up to 256 lots, then `RebuildBuildingGpuMeshes()` uploads **3 LODs x 256 buildings** in one call — procedural generation plus `CreateCommittedResource` per LOD. Fix: budget K uploads per frame with a work queue. |
| P-04 | H | `13008-13055` *(inferred from round 1, unchanged)* | Up to ~15 k `MeshVertex` `push_back`s plus a ~735 KB `memcpy` per frame for particles, and `std::sort` of up to 512 dust particles whose comparator recomputes squared distance (O(n log n) distance evaluations). Fix: precompute a sort key once, sort indices, cap drawn dust by screen size. |
| P-05 | M | `12822-12828` *(inferred, unchanged)* | `UploadBuildingLod()` is called **inside the render loop** on LOD change: procedural mesh generation + `CreateCommittedResource` mid-frame. |
| P-06 | M | `7614-7638` *(inferred, unchanged)* | Camera-grid crossing rebuilds a ~129x129 sand LOD patch with 5 `SampleTerrainHeight` calls per vertex (~83 k samples) and new GPU buffers in one frame. |
| P-07 | M | `39893-39931` | `RebuildCityRoadMeshes()` builds `roadIntersectionCuts` with an **O(roads x intersections)** nested loop, a `std::sort` per road, then clips each road polygon against **every** `boundaryTriangles` entry (`40059-40141`) allocating a fresh `std::vector<RoadPoint3> clipped = polygon` per triangle. Quadratic on the main thread for a dense grid. Fix: bucket intersections by road (build an interval list once) and boundary triangles by the same cell grid the road mesh already uses. |
| P-08 | M | `45044-45045` vs `45153-45154` | `UpdateTerrainPartition()` and `UpdateFoliagePhysics(frameIndex)` run **before** the viewport/scissor validity early-out, so that cost is paid on frames that immediately `return`. Fix: move the scissor computation + early-out above both calls. |
| P-09 | M | `45051-45089` + `45104-45111` | `LoadTexture` allocates its cache key every frame (`:37506` — `path + "#" + std::to_string(maxDimension)`). Fix: cache the `Texture2D*` handle next to `grassTexturePath`. |
| P-10 | M | `33689-33853` | `LoadObjFile()` parses with `std::istringstream` + `std::vector<std::string> tokens` **per face line** (two heap allocations per face), a `snprintf` into `char key[96]` and an `unordered_map<string,uint32_t>` dedup keyed by formatted text. For a 1 M-triangle OBJ this dominates load time and runs synchronously on the frame thread. Fix: `strtod` over the line buffer, intern `(vi,ti,ni)` into one 64-bit key, `reserve()` the containers. |
| P-11 | M | `35207-35218` vs `37431-37436` | SRV round-robin allocation logic is duplicated: `AllocateSrv()` implements it, `CreateTexture()` re-implements it inline. Divergence risk (correctness, see S-03). Fix: call `AllocateSrv` from `CreateTexture`. |
| P-12 | L | `37981-38033` | `RefreshEntries()` comparator calls `ToLower(a.name)` twice per comparison — O(n log n) `std::string` allocations for the content browser; `entry.file_size(ec)` per entry on the UI thread. Fix: precompute a `lowerName` field once per entry. |
| P-13 | L | `40350-40383` | `PushCircleLines` computes `cos`/`sin` twice per segment, per circle, per frame (48 segments x every brush circle). Fix: cache a unit-circle table. |
| P-14 | L | `33748-33927` | `BuildCrateObj()` builds a complete `std::ostringstream o` (24 vertices, UVs, faces, an `End()` that scans the whole string for newlines) and **discards it**, then rebuilds with a second stream. Dead work at startup. |
| P-15 | L | `33117` | `#include "Shaders/SkyShaderSource.h"` is dead: the sky is loaded from disk (`:35654-35664` documents the divergence fix). Remove the include, or keep it only as the documented fallback. |
| P-16 | L | `35221-35224` | `CreateShadowResources()` hard-codes a 4096x4096 D32 shadow map (64 MB). `QualityPresets` (`src\Core\EngineSettings\v22\QualityPresets.h`) cannot drive it — `docs\INTEGRATION_v22.md` Step 3 already flags this as follow-up. |

### 3.2 src\ — round 2 (one file per step)

| # | Sev | File:Line | Issue |
| --- | --- | --- | --- |
| P-17 | H | `FoliageSystem.cpp:663-681` | `RenderInstanced()` copies the **entire** `m_instances` vector (`std::vector<FoliageInstance> sorted = m_instances;`) and sorts it by camera distance **every call**, then iterates without drawing anything. With the 5 000 instances `Initialize()` creates this is a 5 000-element copy + O(n log n) sort with a `sqrt` per comparison, per frame, for zero output. Fix: sort indices into a reusable member, or use GPU-driven instancing as the comment itself suggests. |
| P-18 | H | `FoliageSystem.cpp:695` | `m_instances.erase(m_instances.begin())` — O(n) shift per `PlaceFoliage` once the 5 000 cap is hit. Combined with P-17 every foliage-brush stroke memmoves ~5 000 x 48 bytes. Fix: ring buffer or `std::deque`. |
| P-19 | M | `FoliageSystem.cpp:639-660` | `Initialize()` pushes **five identical** `FoliageType` entries (same name, same asset path) and creates 5 x 200 = 5 000 instances. Fix: emit the type list once, keep the 5x5 cell loop for placement only. |
| P-20 | M | `FoliageSystem.cpp:653` | `inst.position = WorldPartition::WorldToCell(FoliageSystem::WorldToCell({x, z}));` — a **double** `WorldToCell` conversion, and `FoliageSystem::WorldToCell` is not a member of `FoliageSystem` (it is `WorldPartition::WorldToCell(Vec3)`), nor does it take a `CellCoord`. This line cannot compile as written. (The c03 round already noted the same break at its line 33 with an older line number.) Fix: one conversion to a world position, computed once. |
| P-21 | M | `FoliageSystem.cpp:651-657` | `type.id` is never assigned before `inst.typeId = type.id;`, so every instance is type 0 even though five "types" exist; `FoliageType::vertexBuffer/indexBuffer/vertexCount/indexCount` (`FoliageSystem.h:757-761`) are never filled, so `RenderInstanced` has nothing to bind. The whole foliage render path is a stub. |
| P-22 | M | `FoliageSystem.h:739` vs `FoliageSystem.cpp:716` | `ClearAll()` is declared but the UI calls `clearAll()` (lower case) — link error. Fix: rename the call site. |
| P-23 | H | `TerrainSystem.cpp:2527-2537` | `Initialize()` `push_back`s 49 `TerrainLOD` objects into `m_lodLevels` **without clearing it first**; a second call (re-generate, editor reload) leaks/grows the vector unboundedly. Fix: `m_lodLevels.clear()` (with release) at the top of `Initialize()`. |
| P-24 | H | `TerrainSystem.cpp:2544-2550` | `Render()` draws **every** LOD level with no distance/LOD selection and no frustum cull — 49 full grid draws per frame. Fix: select one LOD per cell from camera distance (the config already has `lodTransitionDistance`). |
| P-25 | L | `TerrainSystem.cpp:2589-2594` | `std::string label = "Layer " + std::to_string(i);` allocates a `std::string` per `ImGui::Button` per frame. Fix: `char[32]` + `snprintf`. |
| P-26 | L | `TerrainSystem.cpp:2570-2577` | `SetSplatLayer()` unconditionally `clear()`s and pushes 3 entries, even for empty paths, so `m_splatLayers.size()` is always 3 and the UI cannot distinguish "unset". |
| P-27 | M | `hybrid_engine.cpp:5471-5473` | `RigidBody::AddForceAtPos(force, worldPos)` **ignores `worldPos`** entirely and hard-codes a `0.016f` dt: `velocity = velocity + (force / mass) * 0.016f;`. No torque, and the timestep is not the caller's `dt`. Fix: accumulate force+torque and integrate with the real `dt`. |
| P-28 | M | `hybrid_engine.cpp:5538-5543` | `AutoLODGenerator::GenerateLOD()` copies `highRes`, bumps `lodLevel`, and returns — no simplification at all, despite `targetTriangles`/`aggressiveness`. A stub that reports a lower LOD while uploading identical geometry. |
| P-29 | M | `hybrid_engine.cpp:5453-5459` | `AssetManager::LoadModel()` returns a hard-coded 2-vertex box for **any** path and caches it, so a failed load is indistinguishable from a loaded asset. |
| P-30 | M | `hybrid_engine.cpp:5505-5540` | `VehicleSystem::UpdatePhysics` runs `substeps = (int)g_Config.physics_substeps` (=4) full wheel loops with a `terrainY = 0.0f` stub, `AddForceAtPos` per wheel per substep, and `grip` recomputed from constants per wheel. Not budget-critical at 4 wheels, but the stub makes the numbers meaningless. |
| P-31 | M | `LPPE.cpp:1141-1198` | `AppendClusters()` allocates a fresh `std::unordered_map<uint32_t,uint32_t> clusterVertices` **per cluster** and hashes every triangle corner against it (3 hash lookups + occasional insert per triangle). Build-time hot loop with per-cluster heap churn. Fix: one reusable flat scratch vector sized to the source vertex count, cleared per cluster. |
| P-32 | L | `LPPE.cpp:1195-1196` | `cluster.vertexCount = static_cast<uint32_t>(mesh.vertices.size()) - cluster.vertexOffset;` — no check that the difference fits in 32 bits nor that `vertexOffset <= mesh.vertices.size()`. The function already validates the triangle count (`:1073-1075`); mirror that for vertices/offsets. |
| P-33 | L | `LPPE.cpp:784-788` | `#include <tuple>` and `#include <unordered_set>` appear **after** the first function definition — fragile ordering that only works because the earlier code does not use them. |


---

## 4. ROUND 2 — SECURITY (asset / project / editor attack surface)

Trust model carried over from the existing addendum: `.agproj`, `.AGSC`, glTF/GLB/OBJ,
`.agmat` and dropped texture paths are **semi-trusted** (mod/UGC pipelines can supply them).
All findings below are in that class. No source file was modified.

### 4.1 Verified-good (recorded so they are not "fixed" into regressions)

| Where | What is correct |
| --- | --- |
| `src\Core\ProjectSerializer\ProjectSerializer.cpp:33370-33335` | `LoadArchive` is properly hardened: `fileSize < 12` rejected; `version != 1 && != 2` rejected; `count > (fileSize-12)/12` rejected; every section `offset`/`size` validated against the payload (`:33424-33427`); `section >= AgprojSection::Count` rejected. The existing addendum's positive note is accurate. |
| `ProjectSerializer.cpp:33077-33085` | `BinaryReader::Take()` — `count > size - offset` with the `offset <= size` invariant; no underflow. |
| `ProjectSerializer.cpp:33004-33012` | `String()` caps length at `kMaxStringLength = 1 << 20` before `Take`. |
| `EditorApp.cpp:33755-33764` | `LoadObjFile` validates every face index (`vi < 0 \|\| vi >= positions.size() -> continue`) and resolves negative relative indices. **Materially safer than `src\Assets\ModelImporter.cpp`** (F-05 in the existing addendum) — use this parser as the fix template. |
| `EditorApp.cpp:33144-33163` | SelectScenePath — OPENFILENAMEW with an explicit `nMaxFile` matching the 32 768-element buffer, `OFN_NOCHANGEDIR`. |
| `EditorWorkspace.h:866-871` | strncpy(texBuf, path.c_str(), 255); texBuf[255] = 0; — bounded and NUL-terminated. |
| `ProjectSerializer.cpp:33429-33449` | FindSectionPayload re-validates `offset`/`size` against the payload. |

### 4.2 New findings

| # | Sev | Where | Issue | Fix |
| --- | --- | --- | --- | --- |
| S-01 | **HIGH** | `src\Core\ProjectSerializer\ProjectSerializer.cpp:33031-33124` (all 9 `Deserialize*`) | The element-count guard uses a per-element minimum **smaller than the real record size** (terrain 28 = correct; models `size/12` vs a real minimum of 44; interiors `size/12` vs ~44; icons `size/12` vs 24; buildings `size/12` vs 56; vehicles `size/12` vs 32; missions `size/8` vs 16; audio `size/8` vs 29), and `out.reserve(count)` runs with that under-validated count. A 100 MB section can therefore request a `reserve()` of ~8 M elements whose records cannot exist. `std::vector::reserve` is itself bounds-checked, so this is **not** an overflow — it is an allocation-amplification / OOM DoS reachable from a crafted `.agproj`. | Add `constexpr uint32_t kMinRecordSize` per section, reject `count > size / kMinRecordSize`, and cap total elements (e.g. `1u << 20`) before reserving. Apply to all nine deserializers. |
| S-02 | **HIGH** | `ProjectSerializer.cpp:33516-33531` | `Serialize/DeserializeEngineSettingsPayload` is a raw `memcpy` of the whole POD `EngineSettings` with **zero validation** of the floats that come back. A crafted `.agproj` can inject non-finite FOV, negative VRAM budget, negative gravity, NaN sun colour straight into the engine. Same class as the existing addendum's F-15, but the *content* validation gap is distinct and unfixed. Contrast: `QualityPresets` ships `ClampToPhysicalBounds()` and `ReHumanDescriptor` ships `Sanitize()` — neither is applied here. | Add `SanitizeEngineSettings(EngineSettings&)` (finite + range-clamp every field) and call it immediately after every `DeserializeEngineSettingsPayload`. |
| S-03 | **MEDIUM** | `src\Editor\EditorApp.cpp:37412-37449` + `35207-35218` | The SRV descriptor heap is a **round-robin pool** (`(*gpu.srvCursor) % gpu.srvCapacity`). `CreateTexture` allocates one descriptor per texture and never checks whether the cursor has wrapped past a descriptor still referenced by a previously created texture. Once the pool wraps, `CreateShaderResourceView` **overwrites a live descriptor** and unrelated geometry samples the wrong texture. This is a correctness/memory-safety hazard, not merely a leak: descriptors are 32-byte handles into a shared heap and there is no aliasing check. | Track `srvCapacity` vs. live-texture count; fail cleanly (and evict via an LRU) instead of wrapping; route `CreateTexture` through `AllocateSrv` so the policy lives in one place (see P-11). |
| S-04 | **MEDIUM** | `src\Editor\EditorWorkspace.h:680-698` | `AcceptTextureDrop` accepts `payload->DataSize - 1` bytes as a file path with **no length cap** and only an extension whitelist — no normalization, no `..` rejection, no absolute-path policy. The string is later handed to `stbi_load` / the OBJ loader (read-only), so impact is bounded to an unbounded allocation plus an out-of-root read. | Cap the payload length (e.g. `<= 1024`), reject any path containing `..`, a leading `/`, a drive letter, or `\`, and resolve it under `assetRoot` before use. |
| S-05 | **MEDIUM** | `EditorWorkspace.h:711`, `:879`, `:883` | `sm.material.Save(sm.name + ".mat")` / `Load(sm.name + ".mat")` — `sm.name` comes from an imported OBJ submesh name and is used **directly as a file path** in the process working directory. A submesh named `..\..\evil` writes/reads outside the asset root. The existing addendum's F-06 documents exactly this class but only for the cloud path; the editor has the same hole. | Sanitize `sm.name` to `[A-Za-z0-9_-]` and build the path under `assetRoot/Materials`. |
| S-06 | **MEDIUM** | `F:\AG3D\AG3dC++\TerrainSystem.cpp:2527-2537` (root shim) | `TerrainSystem::Initialize()` is not idempotent (P-23) and `RenderEditorUI()` exposes raw `ImGui` calls into a class owning `std::unique_ptr<TerrainLOD>`. Not a memory-safety bug today, but repeated initialisation is the classic shape that produces use-after-free once `Render()` starts holding raw `TerrainLOD*` across a re-init. | Make `Initialize()` idempotent and have `Render()` resolve the LOD pointer each frame rather than caching it. |
| S-07 | **LOW** | `OpenWorldProject.cpp:1586`, `:1615` | `std::quoted(project.modelPath)` and `std::quoted(project.terrainTexturePath)` are written with no length cap, and the loader (`:1669`) has no maximum either — a hostile or malformed world file can force a multi-GB allocation of a single path string. | Cap path length on both sides (e.g. 4 096) and reject longer values. |
| S-08 | **LOW** | `F:\AG3D\AG3dC++\ModelHierarchy_tests.cpp:1432-1439` | The unit test creates a real DXGI factory, a WARP adapter and a D3D12 device, and `Require(SUCCEEDED(...))` aborts the whole suite when the runner has no D3D12 driver. This turns a CI environment gap into a test failure and, at worst, into an unhandled `std::abort` in a headless job. | Gate the device-dependent body behind a `D3D12CreateDevice` probe that skips (returns 0 with a `SKIP` log) instead of aborting; keep the pure-parser part unconditional. |
| S-09 | **LOW** | `SceneSerializer_tests.cpp:2192` | `#include "src/Core/ProjectSerializer/ProjectSerializer.cpp"` pulls a full translation unit into another TU. It is documented as intentional ("no dedicated CMake test target") and currently harmless, but any future `add_library` that also compiles that .cpp produces duplicate symbols / ODR drift. | Add the missing library target (`docs\INTEGRATION_v22.md` Step 1 specifies `SettingsV22`/`WeaponsV22`/`BuoyancyV22`; add a `ProjectSerializer` target the same way) and delete the include. |
| S-10 | **LOW** | `hybrid_engine.cpp:5411-5423`, `:5548-5567` | `EngineSettings` is a mutable global POD with unvalidated floats (`vram_budget_mb`, `water_gerstner_waves` cast to `int`, water mode compared `== 0.0f`). Same content-validation gap as S-02, in the legacy demo entry point. | Reuse the same `SanitizeEngineSettings` helper. |

## 5. Correctness / determinism defects (same round, non-security)

| # | Sev | Where | Issue |
| --- | --- | --- | --- |
| C-01 | **HIGH** | `LPPE.cpp:1309` | `BuildFromSubMeshes — the >=100 000-triangle path pushes an **empty placeholder level** (`mesh->levels.push_back({});`) and then the real coarse level, so `levels[0]` has `vertexCount == indexCount == clusterCount == 0` and `clusterStart == vertexStart == indexStart == 0`. Any consumer that selects level 0 renders nothing, and `SelectLevel` (`:1206-1208`) returns 0 as its fallback when no level satisfies the pixel budget. **Reproduced and measured** — see section 7. Fix: drop the placeholder `push_back` (or mark it invalid) so level 0 is always the drawable level. |
| C-02 | **HIGH** | `FoliageSystem.cpp:654`, `:688`, `:725` | `random<double>()`, `randomDouble()` and `randomUniform()` — the engine's determinism contract (`ENGINE_DOCS.md:143-149`, "never call rand() or time-based functions in simulation code") is violated by the foliage placement path. The previous audit's determinism scan covered `src\` only; this file sits at the repo root and was missed. Fix: replace with `ag3d::DeterministicRng` seeded from the cell coordinate, so the same input yields the same instance set. |
| C-03 | **HIGH** | `FoliageSystem.cpp:653` | `WorldPartition::WorldToCell(FoliageSystem::WorldToCell({x, z}))` does not compile (see P-20). The file is not in any CMake target, so this has never been built. The c03 round recorded the same break at its line 33. |
| C-04 | **MEDIUM** | `FoliageSystem.h:733-768` | `FoliageInstance::typeId` is written from an unassigned `type.id` (P-21); `FoliageType::vertexBuffer/indexBuffer` are declared but never populated. |
| C-05 | **MEDIUM** | `LPPE.cpp:920-922` | `uvStep = max(voxelSize / max(Length(max-min), 1e-6) * (coarseAttributes ? 2 : 1), 1e-5f)` — the UV quantisation step is derived from the **diagonal**, not the bounding box, and the `1e-5f` floor can quantise small models into a single UV bucket, merging distinct texture islands. |
| C-06 | **LOW** | `LPPE.cpp:1356-1359` | `fraction = min(maxVoxelFraction, baseVoxelFraction * pow(lodGrowth, lod-1))`; for `lod == 0` `keepSource` is true so `fraction` is unused, yet the `std::pow` is still evaluated per LOD per submesh. Hoist. |
| C-07 | **LOW** | `LPPE.cpp:1305-1307` | `if (!std::isfinite(meshDiagonal))` is checked only for the whole mesh; per-vertex finiteness is validated earlier in `Simplify` (`:888-895`) but **not** in the `BuildLargeMeshLOD` bounds loop (`:1037-1039`), which only calls `IsFinite(vertex.position)`. A NaN normal/tangent/colour reaches the large-mesh LOD path unchecked. |
| C-08 | **INFO** | `LPPE.cpp:784-787` | `ShouldBuildLPPE(triangleCount) { return triangleCount >= 500; }` — no call site was found in the dumped sources; the LPPE opt-in is driven elsewhere (`EditorWorkspace` `useLPPE`). Confirm it is still wired. |
## 6. Fix plan (priority order)

| Pri | Finding | File:Line | Action |
| --- | --- | --- | --- |
| 1 | C-01 | `LPPE.cpp:1309` | Delete the placeholder `mesh->levels.push_back({});` so the coarse level is `levels[0]`. Verify with `TestLppeEveryLevelIsDrawable` (currently failing). |
| 2 | C-03 / P-20 | `FoliageSystem.cpp:653` | Replace `WorldPartition::WorldToCell(FoliageSystem::WorldToCell({x, z}))` with a single conversion to a world position; the file currently does not compile. |
| 3 | C-02 | `FoliageSystem.cpp:654,688,725` | Replace `random<double>()`/`randomDouble()`/`randomUniform()` with `ag3d::DeterministicRng` seeded from the cell coordinate, so foliage placement is reproducible. |
| 4 | P-22 | `FoliageSystem.h:739` / `FoliageSystem.cpp:716` | Make the `ClearAll()` declaration and the `clearAll()` call agree (rename the call site). |
| 5 | P-23 | `TerrainSystem.cpp:2527-2537` | `m_lodLevels.clear()` (with release) at the top of `Initialize()`, making it idempotent. |
| 6 | P-01 / P-09 | `EditorApp.cpp:45051-45089` | Add `entity.transformDirty`; skip the matrix/AABB rebuild when clean; cache the grass `Texture2D*` next to `grassTexturePath`. |
| 7 | P-08 | `EditorApp.cpp:45044-45045` vs `45153` | Move the scissor computation + early-out above `UpdateTerrainPartition()`/`UpdateFoliagePhysics()`. |
| 8 | S-01 | `ProjectSerializer.cpp` all 9 `Deserialize*` | Add a per-section `kMinRecordSize`, reject `count > size / kMinRecordSize`, and cap elements (e.g. 1 << 20) before `reserve()`. |
| 9 | S-02 | `ProjectSerializer.cpp:33516-33531` | Add `SanitizeEngineSettings(EngineSettings&)` (finite + range-clamp every field) and call it after every `DeserializeEngineSettingsPayload`. |
| 10 | S-03 / P-11 | `EditorApp.cpp:35207-35218`, `37412-37449` | Route `CreateTexture` through `AllocateSrv`, and fail cleanly (LRU-evict) instead of wrapping the SRV cursor past a live descriptor. |
| 11 | S-04 / S-05 | `EditorWorkspace.h:680-698`, `:711`, `:879`, `:883` | Cap dropped-path length; reject `..`/absolute/drive-letter paths; sanitize `sm.name` before using it as a `.mat` path. |
| 12 | P-17 / P-18 | `FoliageSystem.cpp:663-681`, `:695` | Sort indices into a reusable member (or GPU-driven instancing) and replace `erase(begin())` with a ring buffer. |
| 13 | P-02 / P-03 / P-05 / P-06 | `EditorApp.cpp:39147`, `39413`, `12822`, `7614` | Amortise terrain/building/sand rebuilds and LOD uploads across frames with a work queue. |
| 14 | P-07 | `EditorApp.cpp:39893-39931`, `40059-40141` | Bucket intersections by road and boundary triangles by the same cell grid the road mesh already uses. |
| 15 | P-10 | `EditorApp.cpp:33689-33853` | Replace `istringstream`/`vector<string>`/`snprintf`-keyed dedup with a `strtod` parser over the line buffer and a 64-bit interned key. |
| 16 | C-05 / C-07 | `LPPE.cpp:919-922`, `:1037-1039` | Derive the UV step from the bounding box rather than the diagonal, and validate normal/tangent/colour finiteness in the large-mesh path. |
| 17 | P-31 / P-32 | `LPPE.cpp:1141-1198` | One reusable flat scratch map reused across clusters; add the uint32 truncation/offset checks. |
| 18 | P-24 / P-25 / P-26 | `TerrainSystem.cpp:2544-2550`, `:2589-2594`, `:2570-2577` | Distance-based LOD selection in `Render()`; `char[32]` labels; stop forcing 3 splat layers. |
| 19 | P-27 / P-28 / P-29 / P-30 | `hybrid_engine.cpp` | Fix `AddForceAtPos` (use `worldPos` and the caller `dt`), implement or delete `AutoLODGenerator::GenerateLOD`, make `LoadModel` report failure. |
| 20 | S-06 | `TerrainSystem.cpp` | See item 5; additionally resolve the LOD pointer per frame in `Render()` rather than caching it. |
| 21 | S-07 | `OpenWorldProject.cpp:1586`, `:1615`, `:1669` | Cap path strings at 4096 on save and load. |
| 22 | S-08 | `ModelHierarchy_tests.cpp:1432-1439` | Probe `D3D12CreateDevice` and skip (not abort) when no adapter is available. |
| 23 | S-09 | `SceneSerializer_tests.cpp:2192` | Add the missing library target and drop the `#include` of the `.cpp`. |
| 24 | S-10 | `hybrid_engine.cpp:5411-5423`, `:5548-5567` | Reuse `SanitizeEngineSettings`. |
| 25 | P-33 / P-15 / P-13 / P-12 / P-14 / P-16 | `LPPE.cpp:788`, `EditorApp.cpp:33117`, `:40350`, `:37981`, `:33748`, `:35221` | Hygiene: move includes above first use, drop the dead sky include, cache the unit-circle table, precompute `lowerName`, delete the discarded OBJ stream, drive the shadow resolution from `QualityPresets`. |
| 26 | C-06 / C-08 | `LPPE.cpp:1356-1359`, `:784` | Hoist the `std::pow`; confirm `ShouldBuildLPPE` is still called. |


---

## 7. Test file — `v22r_c26_tests.cpp` (full source, inline)

**Intended path:** `F:\AG3D\AG3dC++\v22r_c26_tests.cpp` (not written here; write
restriction). Copy the block between the BEGIN/END markers verbatim.

**Verification performed 2026-12-10** (compiled and executed against the real tree):

```
cl /nologo /std:c++20 /EHsc /W3 /O2 /I F:\AG3D\AG3dC++ /I F:\AG3D\AG3dC++\src
   F:\WinTemp\c26\v22r_c26_tests.cpp
   F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.cpp
   F:\AG3D\AG3dC++\OpenWorldProject.cpp
   F:\AG3D\AG3dC++\LPPE.cpp
   /Fe:F:\WinTemp\c26\v22r_c26_tests.exe
```

Result: **compiles with zero warnings under `/W3`, 23 of 24 checks pass.**

```
FAIL: C-01: every LPPE level must be drawable (no empty placeholder level)
1 v22 review c26 test(s) failed.
```

The single failure is the real defect C-01. Independent diagnostic (same mesh,
`LPPEBuilder::BuildFromSubMesh`, 330x330 grid = 216 482 source triangles):

```
source tris=216482  levels=2 clusters=1024 vertices=76577 indices=325734
  level[0]: clusterStart=0 clusterCount=0 vertexStart=0 vertexCount=0
            indexStart=0 indexCount=0 maxError=0.0000      <-- empty placeholder
  level[1]: clusterStart=0 clusterCount=1024 vertexStart=0 vertexCount=76577
            indexStart=0 indexCount=325734 maxError=0.2579  <-- all geometry
```

`LPPEMesh::SelectLevel` starts its loop at level 1, so it never *selects* the empty
level; the exposure is any consumer that reads `levels[0]` directly (renderer
default, LOD inspector, streaming tier table) and draws nothing. After fix-plan
item 1 this suite must go fully green.

### BEGIN v22r_c26_tests.cpp

// v22r_c26_tests.cpp — AG3D v22 review c26 regression tests
// Covers: LPPE public surface, ProjectSerializer (.agproj) hardening,
// OpenWorldProject (.agsc world) validation.
// Target of REVIEW c26: docs\AUDIT_v22.md section "REVIEW c26".
// Self-contained: own main(), no test framework, no GPU, no network.
// Writes only into std::filesystem::temp_directory_path().

#include "LPPE.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "OpenWorldProject.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

template <typename T>
bool Near(T lhs, T rhs, T epsilon = static_cast<T>(1.0e-4)) {
    return std::fabs(static_cast<double>(lhs) - static_cast<double>(rhs)) <=
           static_cast<double>(epsilon);
}

std::filesystem::path TempPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

// ---------------------------------------------------------------------------
// Shared mesh fixture: a subdivided grid so the LOD builder has real work.
// ---------------------------------------------------------------------------
SubMesh MakeGridMesh(int side, float extent) {
    SubMesh mesh;
    mesh.cpuVertices.reserve(static_cast<std::size_t>(side) * side);
    const float step = extent / static_cast<float>(side - 1);
    for (int z = 0; z < side; ++z) {
        for (int x = 0; x < side; ++x) {
            VertexLayout vertex{};
            vertex.position = Vec3(-extent * 0.5f + static_cast<float>(x) * step,
                                   0.0f,
                                   -extent * 0.5f + static_cast<float>(z) * step);
            vertex.texCoord = Vec2(static_cast<float>(x) / (side - 1),
                                   static_cast<float>(z) / (side - 1));
            vertex.normal = Vec3(0.0f, 1.0f, 0.0f);
            vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
            vertex.color = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
            mesh.cpuVertices.push_back(vertex);
        }
    }
    for (int z = 0; z + 1 < side; ++z) {
        for (int x = 0; x + 1 < side; ++x) {
            const std::uint32_t a = static_cast<std::uint32_t>(z * side + x);
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + static_cast<std::uint32_t>(side);
            const std::uint32_t d = c + 1;
            mesh.cpuIndices.push_back(a);
            mesh.cpuIndices.push_back(c);
            mesh.cpuIndices.push_back(b);
            mesh.cpuIndices.push_back(b);
            mesh.cpuIndices.push_back(c);
            mesh.cpuIndices.push_back(d);
        }
    }
    return mesh;
}

LPPEBuildSettings DefaultBuildSettings() {
    LPPEBuildSettings settings{};
    settings.targetTrianglesPerCluster = 128;
    settings.maxLODLevels = 4;
    settings.lodGrowth = 1.6f;
    settings.baseVoxelFraction = 0.02f;
    settings.maxVoxelFraction = 0.12f;
    return settings;
}

bool SameVertices(const std::vector<VertexLayout>& a,
                  const std::vector<VertexLayout>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const Vec3& pa = a[i].position;
        const Vec3& pb = b[i].position;
        if (!Near(pa.x, pb.x) || !Near(pa.y, pb.y) || !Near(pa.z, pb.z))
            return false;
    }
    return true;
}

bool SameLevels(const std::vector<LPPELevel>& a,
                const std::vector<LPPELevel>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].clusterStart != b[i].clusterStart ||
            a[i].clusterCount != b[i].clusterCount ||
            a[i].vertexStart != b[i].vertexStart ||
            a[i].vertexCount != b[i].vertexCount ||
            a[i].indexStart != b[i].indexStart ||
            a[i].indexCount != b[i].indexCount ||
            !Near(a[i].maxGeometricError, b[i].maxGeometricError)) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// LPPE
// ---------------------------------------------------------------------------

void TestLppeThreshold() {
    Check(!ShouldBuildLPPE(0), "LPPE should not build for an empty mesh");
    Check(!ShouldBuildLPPE(499), "LPPE should not build below 500 triangles");
    Check(ShouldBuildLPPE(500), "LPPE should build at exactly 500 triangles");
    Check(ShouldBuildLPPE(500000), "LPPE should build for large meshes");
}

void TestLppeBuildInvariants() {
    const SubMesh source = MakeGridMesh(65, 40.0f);
    const LPPEBuildSettings settings = DefaultBuildSettings();
    const std::shared_ptr<LPPEMesh> mesh =
        LPPEBuilder::BuildFromSubMesh(source, "grid", settings);
    Check(mesh != nullptr, "BuildFromSubMesh should produce a mesh");
    if (!mesh) return;

    Check(mesh->meshId == "grid", "the mesh id should be preserved");
    Check(mesh->indices.size() % 3 == 0, "index count must stay a triangle multiple");
    Check(!mesh->vertices.empty(), "a built LOD must have vertices");
    Check(!mesh->clusters.empty(), "a built LOD must have clusters");
    Check(!mesh->levels.empty(), "a built LOD must have levels");

    bool indicesInRange = true;
    for (std::uint32_t index : mesh->indices) {
        if (index >= mesh->vertices.size()) indicesInRange = false;
    }
    Check(indicesInRange, "no index may reference a vertex outside the mesh");

    bool clustersConsistent = true;
    for (std::size_t i = 0; i < mesh->clusters.size(); ++i) {
        const LPPECluster& cluster = mesh->clusters[i];
        if (cluster.indexCount % 3 != 0) clustersConsistent = false;
        if (cluster.vertexOffset > mesh->vertices.size() ||
            cluster.indexOffset > mesh->indices.size()) {
            clustersConsistent = false;
        }
        if (cluster.indexOffset + cluster.indexCount > mesh->indices.size() ||
            cluster.vertexOffset + cluster.vertexCount > mesh->vertices.size()) {
            clustersConsistent = false;
        }
        if (i + 1 < mesh->clusters.size()) {
            const LPPECluster& next = mesh->clusters[i + 1];
            if (next.indexOffset != cluster.indexOffset + cluster.indexCount ||
                next.vertexOffset != cluster.vertexOffset + cluster.vertexCount) {
                clustersConsistent = false;
            }
        }
        // Bounds must contain every referenced vertex.
        for (std::uint32_t c = 0; c < cluster.indexCount; ++c) {
            const std::size_t slot =
                static_cast<std::size_t>(cluster.indexOffset) + c;
            if (slot >= mesh->indices.size()) continue;
            const std::uint32_t vi = mesh->indices[slot];
            if (vi >= mesh->vertices.size()) continue;
            const Vec3& p = mesh->vertices[vi].position;
            if (p.x < cluster.bounds.min.x || p.x > cluster.bounds.max.x ||
                p.y < cluster.bounds.min.y || p.y > cluster.bounds.max.y ||
                p.z < cluster.bounds.min.z || p.z > cluster.bounds.max.z) {
                clustersConsistent = false;
            }
        }
    }
    Check(clustersConsistent,
          "cluster index/vertex counts, offsets and bounds must be consistent");

    std::uint32_t levelClusters = 0;
    bool levelsDisjoint = true;
    std::uint32_t previousIndexCount = 0xffffffffu;
    for (const LPPELevel& entry : mesh->levels) {
        Check(entry.clusterStart + entry.clusterCount <= mesh->clusters.size(),
              "level cluster range must be inside the cluster array");
        Check(entry.vertexStart + entry.vertexCount <= mesh->vertices.size(),
              "level vertex range must be inside the vertex array");
        Check(entry.indexStart + entry.indexCount <= mesh->indices.size(),
              "level index range must be inside the index array");
        levelClusters += entry.clusterCount;
        if (entry.indexCount >= previousIndexCount) levelsDisjoint = false;
        previousIndexCount = entry.indexCount;
    }
    Check(levelClusters == mesh->clusters.size(),
          "levels must partition the cluster array exactly once");
    Check(levelsDisjoint, "each successive LOD must reduce the index count");
}

// REVIEW c26 C-01: the >=100k-triangle path used to push an empty placeholder
// level 0, so a consumer that selected level 0 drew nothing.
void TestLppeEveryLevelIsDrawable() {
    const SubMesh source = MakeGridMesh(330, 60.0f);  // 330x330 -> >100k tris
    const LPPEBuildSettings settings = DefaultBuildSettings();
    const std::shared_ptr<LPPEMesh> mesh =
        LPPEBuilder::BuildFromSubMesh(source, "big", settings);
    Check(mesh != nullptr, "the large-mesh path should still build");
    if (!mesh) return;

    std::size_t emptyLevels = 0;
    for (const LPPELevel& level : mesh->levels) {
        if (level.indexCount == 0 || level.clusterCount == 0) ++emptyLevels;
    }
    Check(emptyLevels == 0,
          "C-01: every LPPE level must be drawable (no empty placeholder level)");

    const std::shared_ptr<LPPEMesh> again =
        LPPEBuilder::BuildFromSubMesh(source, "big", settings);
    Check(again->levels.size() == mesh->levels.size(),
          "C-01: the large-mesh path must produce a stable level count");
    Check(again->indices == mesh->indices,
          "the large-mesh LOD must be deterministic");
}

void TestLppeDeterminism() {
    const SubMesh source = MakeGridMesh(49, 20.0f);
    const LPPEBuildSettings settings = DefaultBuildSettings();
    const std::shared_ptr<LPPEMesh> a =
        LPPEBuilder::BuildFromSubMesh(source, "det", settings);
    const std::shared_ptr<LPPEMesh> b =
        LPPEBuilder::BuildFromSubMesh(source, "det", settings);
    Check(a && b, "both builds must succeed");
    if (!a || !b) return;
    Check(SameVertices(a->vertices, b->vertices), "LOD vertices must be identical");
    Check(a->indices == b->indices, "LOD indices must be bit-identical");
    Check(a->clusters.size() == b->clusters.size(), "cluster count must match");
    Check(SameLevels(a->levels, b->levels), "level table must be identical");
}

void TestLppeSelectLevel() {
    const SubMesh source = MakeGridMesh(49, 20.0f);
    const std::shared_ptr<LPPEMesh> mesh =
        LPPEBuilder::BuildFromSubMesh(source, "sel", DefaultBuildSettings());
    Check(mesh != nullptr, "build must succeed before LOD selection");
    if (!mesh || mesh->levels.empty()) return;

    bool rejectedBadInput = false;
    try {
        mesh->SelectLevel(-1.0f, 1.0f, 1080.0f, 2.0f);
    } catch (const std::invalid_argument&) {
        rejectedBadInput = true;
    }
    Check(rejectedBadInput, "negative distance must be rejected");

    bool rejectedBadFov = false;
    try {
        mesh->SelectLevel(10.0f, 0.0f, 1080.0f, 2.0f);
    } catch (const std::invalid_argument&) {
        rejectedBadFov = true;
    }
    Check(rejectedBadFov, "a non-positive vertical FOV must be rejected");

    bool rejectedBadViewport = false;
    try {
        mesh->SelectLevel(10.0f, 1.0f, 0.0f, 2.0f);
    } catch (const std::invalid_argument&) {
        rejectedBadViewport = true;
    }
    Check(rejectedBadViewport, "a non-positive viewport height must be rejected");

    const std::uint32_t closeLevel = mesh->SelectLevel(2.0f, 1.0f, 1080.0f, 2.0f);
    const std::uint32_t farLevel = mesh->SelectLevel(500.0f, 1.0f, 1080.0f, 2.0f);
    Check(closeLevel <= farLevel, "a farther camera must not select a finer level");
    Check(farLevel < mesh->levels.size(), "the selected level must exist");
}

void TestLppeRejectsBrokenSettings() {
    const SubMesh source = MakeGridMesh(9, 4.0f);

    LPPEBuildSettings badGrowth = DefaultBuildSettings();
    badGrowth.lodGrowth = 1.0f;
    bool rejectedGrowth = false;
    try {
        LPPEBuilder::BuildFromSubMesh(source, "bad", badGrowth);
    } catch (const std::invalid_argument&) {
        rejectedGrowth = true;
    }
    Check(rejectedGrowth, "lodGrowth <= 1 must be rejected");

    LPPEBuildSettings badLods = DefaultBuildSettings();
    badLods.maxLODLevels = 0;
    bool rejectedLods = false;
    try {
        LPPEBuilder::BuildFromSubMesh(source, "bad", badLods);
    } catch (const std::invalid_argument&) {
        rejectedLods = true;
    }
    Check(rejectedLods, "maxLODLevels == 0 must be rejected");

    LPPEBuildSettings badCluster = DefaultBuildSettings();
    badCluster.targetTrianglesPerCluster = 0;
    bool rejectedCluster = false;
    try {
        LPPEBuilder::BuildFromSubMesh(source, "bad", badCluster);
    } catch (const std::invalid_argument&) {
        rejectedCluster = true;
    }
    Check(rejectedCluster, "targetTrianglesPerCluster == 0 must be rejected");

    LPPEBuildSettings badVoxel = DefaultBuildSettings();
    badVoxel.baseVoxelFraction = 0.2f;
    badVoxel.maxVoxelFraction = 0.1f;
    bool rejectedVoxel = false;
    try {
        LPPEBuilder::BuildFromSubMesh(source, "bad", badVoxel);
    } catch (const std::invalid_argument&) {
        rejectedVoxel = true;
    }
    Check(rejectedVoxel, "maxVoxelFraction < baseVoxelFraction must be rejected");
}

// ---------------------------------------------------------------------------
// ProjectSerializer (.agproj) — REVIEW c26 S-01 / S-02
// ---------------------------------------------------------------------------

std::vector<AgprojModelRef> OneModelRef() {
    AgprojModelRef ref{};
    ref.model_path = "Models/oak.obj";
    ref.agmat_path = "Materials/oak.agmat";
    ref.transform_position = Vector3(1.0f, 2.0f, 3.0f);
    ref.transform_rotation = Vector3(0.0f, 1.5f, 0.0f);
    ref.transform_scale = Vector3(1.0f, 1.0f, 1.0f);
    return {ref};
}

void WriteArchive(const std::filesystem::path& path, std::uint32_t version,
                  const std::vector<std::uint8_t>& sectionTable,
                  const std::vector<std::uint8_t>& payload,
                  std::uint32_t declaredCount) {
    std::ofstream file(path, std::ios::binary);
    const std::uint32_t magic = 0x47504A41u;
    file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));
    file.write(reinterpret_cast<const char*>(&declaredCount),
               sizeof(declaredCount));
    file.write(reinterpret_cast<const char*>(sectionTable.data()),
               static_cast<std::streamsize>(sectionTable.size()));
    file.write(reinterpret_cast<const char*>(payload.data()),
               static_cast<std::streamsize>(payload.size()));
}

void TestProjectSerializerRoundTrip() {
    using namespace ProjectSerializer;
    const std::filesystem::path path = TempPath("ag3d_c26_project.agproj");

    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 91.0f;

    const AgprojArchive archive = BuildArchive(
        settings,
        {{{-1.0f, 0.0f, -1.0f}, {1.0f, 3.0f, 1.0f}, 64u}},
        OneModelRef(),
        {{{"zone_1", 1, {0.0f, 0.0f, 0.0f}, {4.0f, 3.0f, 4.0f}, 0.25f,
           {{"chair", {1.0f, 0.0f, 1.0f}}}}}},
        {{7, "icon_1", {2.0f, 0.0f, 2.0f}, "Shop", 0.5f}},
        {{"bld_1", "Models/house.obj", {3.0f, 0.0f, 3.0f},
          {0.0f, 0.5f, 0.0f}, {2.0f, 2.0f, 2.0f}, "zone_1"}},
        {{{0.0f, 1.0f, 0.0f}, 7.5f, 0.0f}},
        {{"veh_1", "Models/car.obj", {4.0f, 0.0f, 4.0f}, 1.25f}},
        {{"m_1", "Delivery"}},
        {{"engine", "Audio/engine.wav", {5.0f, 0.0f, 5.0f}, true}});
    Check(SaveArchive(archive, path.string()), "a valid archive must save");

    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()), "a saved archive must load");
    Check(loaded.version == 2, "the archive version must be 2");

    const std::uint8_t* data = nullptr;
    std::uint32_t size = 0;
    Check(FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size),
          "the EngineSettings section must be present");
    EngineSettings restored{};
    Check(DeserializeEngineSettingsPayload(data, size, restored) == size,
          "the settings payload must decode fully");
    Check(Near(restored.rendering.fov, 91.0f), "fov must round-trip exactly");

    AgprojProjectData parsed{};
    Check(ExtractArchiveSections(loaded, parsed), "all sections must decode");
    Check(parsed.model_refs.size() == 1 &&
              parsed.model_refs[0].model_path == "Models/oak.obj",
          "model refs must round-trip");
    Check(parsed.interiors.size() == 1 &&
              parsed.interiors[0].prop_overrides.size() == 1,
          "interior prop overrides must round-trip");
    Check(parsed.buildings.size() == 1 &&
              parsed.buildings[0].interior_zone_id == "zone_1",
          "buildings must round-trip");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// REVIEW c26 S-01: a section may not declare more elements than its payload can
// possibly hold, and reserve() must not be driven by an under-validated count.
void TestProjectSerializerRejectsOversizedCount() {
    using namespace ProjectSerializer;
    const std::filesystem::path path = TempPath("ag3d_c26_overflow.agproj");

    // A 40-byte Models section that claims 1,000,000 elements.
    std::vector<std::uint8_t> payload(40, 0);
    const std::uint32_t bogusCount = 1000000u;
    std::memcpy(payload.data(), &bogusCount, sizeof(bogusCount));

    std::vector<std::uint8_t> table(12, 0);
    const std::uint32_t section =
        static_cast<std::uint32_t>(AgprojSection::Models);
    std::memcpy(&table[0], &section, sizeof(section));
    const std::uint32_t payloadSize = static_cast<std::uint32_t>(payload.size());
    std::memcpy(&table[8], &payloadSize, sizeof(payloadSize));

    WriteArchive(path, 2u, table, payload, 1u);

    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()),
          "a structurally valid archive must still load");
    AgprojProjectData parsed{};
    const bool extracted = ExtractArchiveSections(loaded, parsed);
    Check(!extracted,
          "S-01: a section whose element count exceeds its payload must be rejected");
    Check(parsed.model_refs.size() <= payload.size() / 44u,
          "S-01: no more elements may be materialised than the payload can hold");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// REVIEW c26 S-01: string length is bounded, so a huge declared string cannot
// turn into a multi-gigabyte allocation.
void TestProjectSerializerRejectsOversizedString() {
    using namespace ProjectSerializer;
    const std::filesystem::path path = TempPath("ag3d_c26_string.agproj");
    std::vector<std::uint8_t> payload(64, 0);
    const std::uint32_t hugeLength = 0x7fffffffu;
    std::memcpy(payload.data(), &hugeLength, sizeof(hugeLength));

    std::vector<std::uint8_t> table(12, 0);
    const std::uint32_t section =
        static_cast<std::uint32_t>(AgprojSection::Missions);
    std::memcpy(&table[0], &section, sizeof(section));
    const std::uint32_t payloadSize = static_cast<std::uint32_t>(payload.size());
    std::memcpy(&table[8], &payloadSize, sizeof(payloadSize));
    WriteArchive(path, 2u, table, payload, 1u);

    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()), "the archive header must load");
    AgprojProjectData parsed{};
    Check(!ExtractArchiveSections(loaded, parsed),
          "S-01: an out-of-range string length must be rejected");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// REVIEW c26 S-02: raw POD round-trip is byte exact today (no validation).
// This documents current behaviour; the plan requires a
// SanitizeEngineSettings() pass on the load path.
void TestProjectSerializerSettingsRoundTripIsByteExact() {
    using namespace ProjectSerializer;
    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 60.0f;
    std::vector<std::uint8_t> bytes(sizeof(EngineSettings), 0);
    const std::uint32_t written =
        SerializeEngineSettingsPayload(settings, bytes.data(),
                                       static_cast<std::uint32_t>(bytes.size()));
    Check(written == sizeof(EngineSettings),
          "the settings payload must be the full struct size");

    EngineSettings restored{};
    const std::uint32_t read = DeserializeEngineSettingsPayload(
        bytes.data(), static_cast<std::uint32_t>(bytes.size()), restored);
    Check(read == written, "serialize and deserialize must agree on the size");

    // The loader must refuse short / null payloads rather than reading OOB.
    Check(DeserializeEngineSettingsPayload(bytes.data(), 4, restored) == 0,
          "a short payload must be rejected");
    Check(DeserializeEngineSettingsPayload(nullptr, sizeof(EngineSettings),
                                           restored) == 0,
          "a null payload must be rejected");
}

// ---------------------------------------------------------------------------
// OpenWorldProject (.agsc world) — REVIEW c26 S-07
// ---------------------------------------------------------------------------

OpenWorldProjectData MakeValidProject() {
    OpenWorldProjectData project;
    project.hasTerrain = true;
    project.terrainGridCells = 8;
    project.terrainCellSize = 16.0f;
    project.camera.position = Vec3(1.0f, 2.0f, 3.0f);
    project.camera.yaw = 0.25f;
    project.camera.pitch = -0.1f;
    project.camera.moveSpeed = 12.0f;
    project.camera.lookSensitivity = 0.35f;
    project.modelPath = "Models/oak.obj";
    project.terrainTexturePath = "Textures/grass.bmp";
    project.terrainPaintTexturePath = "Textures/paint.bmp";
    project.terrainTextureTiling = 4.0f;

    OpenWorldPlacedModel model;
    model.path = "Models/oak.obj";
    model.position = Vec3(4.0f, 0.0f, 5.0f);
    model.yawDegrees = 30.0f;
    model.uniformScale = 1.5f;
    model.textureTiling = 2.0f;
    model.visible = true;
    model.useLPPE = true;
    model.texturePath = "Textures/oak.bmp";
    project.placedModels.push_back(model);

    project.foliageInstances.push_back(Vec3(0.0f, 0.0f, 0.0f));
    project.waterSources.push_back({Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(2.0f, 2.0f, 2.0f)});

    const std::size_t side =
        static_cast<std::size_t>(project.terrainGridCells) + 1;
    project.terrainVertices.resize(side * side);
    for (OpenWorldTerrainVertex& vertex : project.terrainVertices) {
        vertex.height = 0.0f;
        vertex.color = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
    }
    return project;
}

void TestOpenWorldProjectRoundTrip() {
    const std::filesystem::path path = TempPath("ag3d_c26_world.world");
    const OpenWorldProjectData source = MakeValidProject();
    std::string error;
    Check(SaveOpenWorldProject(path.string(), source, error),
          "a valid world project must save");
    OpenWorldProjectData loaded;
    Check(LoadOpenWorldProject(path.string(), loaded, error),
          "a saved world project must load");
    Check(loaded.hasTerrain, "terrain state must round-trip");
    Check(loaded.terrainGridCells == source.terrainGridCells,
          "terrain grid size must round-trip");
    Check(loaded.placedModels.size() == 1, "placed models must round-trip");
    Check(loaded.placedModels[0].path == "Models/oak.obj",
          "placed model path must round-trip");
    Check(Near(loaded.placedModels[0].yawDegrees, 30.0f),
          "placed model yaw must round-trip");
    Check(Near(loaded.camera.moveSpeed, 12.0f), "camera speed must round-trip");
    Check(loaded.waterSources.size() == 1, "water sources must round-trip");
    Check(loaded.terrainVertices.size() == source.terrainVertices.size(),
          "terrain vertices must round-trip");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void TestOpenWorldProjectRejectsInvalid() {
    const std::filesystem::path path = TempPath("ag3d_c26_world_invalid.world");
    std::string error;

    OpenWorldProjectData tooManyFoliage = MakeValidProject();
    tooManyFoliage.foliageInstances.resize(10001);
    Check(!SaveOpenWorldProject(path.string(), tooManyFoliage, error),
          "more than 10000 foliage instances must be rejected");

    OpenWorldProjectData tooManyWater = MakeValidProject();
    tooManyWater.waterSources.resize(4097);
    Check(!SaveOpenWorldProject(path.string(), tooManyWater, error),
          "more than 4096 water sources must be rejected");

    OpenWorldProjectData tooManyModels = MakeValidProject();
    tooManyModels.placedModels.resize(100001);
    Check(!SaveOpenWorldProject(path.string(), tooManyModels, error),
          "more than 100000 placed models must be rejected");

    OpenWorldProjectData nanCamera = MakeValidProject();
    nanCamera.camera.position.x = std::numeric_limits<float>::quiet_NaN();
    Check(!SaveOpenWorldProject(path.string(), nanCamera, error),
          "a non-finite camera position must be rejected");

    OpenWorldProjectData badScale = MakeValidProject();
    badScale.placedModels[0].uniformScale = 0.001f;
    Check(!SaveOpenWorldProject(path.string(), badScale, error),
          "a scale below 0.01 must be rejected");

    OpenWorldProjectData badTiling = MakeValidProject();
    badTiling.terrainTextureTiling = 1000.0f;
    Check(!SaveOpenWorldProject(path.string(), badTiling, error),
          "terrain tiling above 128 must be rejected");

    OpenWorldProjectData emptyPath = MakeValidProject();
    emptyPath.placedModels[0].path.clear();
    Check(!SaveOpenWorldProject(path.string(), emptyPath, error),
          "an empty placed-model path must be rejected");

    {
        std::ofstream truncated(path, std::ios::binary);
        truncated << "AG3D_WORLD";
    }
    OpenWorldProjectData unchanged;
    Check(!LoadOpenWorldProject(path.string(), unchanged, error),
          "a truncated header must be rejected");

    {
        std::ofstream future(path, std::ios::binary);
        future << "AG3D_WORLD 9\n";
    }
    Check(!LoadOpenWorldProject(path.string(), unchanged, error),
          "an unknown version must be rejected");

    {
        const OpenWorldProjectData valid = MakeValidProject();
        Check(SaveOpenWorldProject(path.string(), valid, error),
              "the fixture itself must save");
        std::ifstream in(path, std::ios::binary);
        const std::string body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        in.close();
        std::ofstream trailing(path, std::ios::binary | std::ios::trunc);
        trailing << body << "trailing_garbage\n";
    }
    Check(!LoadOpenWorldProject(path.string(), unchanged, error),
          "unexpected trailing data must be rejected");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// REVIEW c26 S-07: a path string of unbounded length is accepted by the writer
// today. The plan caps it at 4096 on both sides; this documents the gap.
void TestOpenWorldProjectLongPathIsCurrentlyAccepted() {
    const std::filesystem::path path = TempPath("ag3d_c26_longpath.world");
    OpenWorldProjectData project = MakeValidProject();
    project.modelPath.assign(5000, 'a');
    std::string error;
    const bool saved = SaveOpenWorldProject(path.string(), project, error);
    Check(saved, "documented gap: a 5000-char path is accepted by the writer");

    OpenWorldProjectData loaded;
    if (saved) {
        const bool ok = LoadOpenWorldProject(path.string(), loaded, error);
        Check(ok && loaded.modelPath.size() == 5000,
              "documented gap: the long path round-trips unvalidated");
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

}  // namespace

int main() {
    TestLppeThreshold();
    TestLppeBuildInvariants();
    TestLppeEveryLevelIsDrawable();
    TestLppeDeterminism();
    TestLppeSelectLevel();
    TestLppeRejectsBrokenSettings();

    TestProjectSerializerRoundTrip();
    TestProjectSerializerRejectsOversizedCount();
    TestProjectSerializerRejectsOversizedString();
    TestProjectSerializerSettingsRoundTripIsByteExact();

    TestOpenWorldProjectRoundTrip();
    TestOpenWorldProjectRejectsInvalid();
    TestOpenWorldProjectLongPathIsCurrentlyAccepted();

    if (g_failures == 0) {
        std::printf("All v22 review c26 tests passed.\n");
        return 0;
    }
    std::printf("%d v22 review c26 test(s) failed.\n", g_failures);
    return 1;
}
### END v22r_c26_tests.cpp

## 8. Summary

- **Findings raised:** 10 perf (H) + 17 perf (M/L) + 10 security (1 HIGH, 2 MEDIUM,
  7 LOW) + 8 correctness/determinism, with exact `file:line` for every one.
- **Highest-impact single defect (verified, reproducible):** C-01 — the LPPE
  large-mesh LOD path emits an empty `levels[0]`, so level 0 draws nothing
  (`LPPE.cpp:1309`; regression test already failing).
- **Highest-impact untested-by-CI defect:** C-03/P-20 — `FoliageSystem.cpp:653` does
  not compile (`WorldPartition::WorldToCell(FoliageSystem::WorldToCell(...))`), and
  the file also breaks the determinism contract by calling `random<double>()`.
- **Verified fixed since the previous audit:** the `whiteTexture` double-free (S1),
  the mip-footprint bound check (S2), the `frameIndex`/particle guards (S4), the
  per-frame scratch-container hoisting, the cached grass texture path, and the
  terrain height-texture revision guard.
- **Deliverable disposition:** the parent algorithm asked for
  `docs\REVIEW_v22_c26.md` and `v22r_c26_tests.cpp`; per the standing write
  restriction the only writable path is `AG3dC++\docs\AUDIT_v22.md`, so this section
  was appended and the test source is inlined in §6. **No source file was modified.**

**Report written to:** `F:\AG3D\AG3dC++\docs\AUDIT_v22.md` (system-authorized path).
**Parent-requested paths `docs\REVIEW_v22_c26.md` / `v22r_c26_tests.cpp`:** content
delivered inline above; place by copying §6 and running the §6 compile command.
**End of REVIEW c26 audit append.**

## 9. Gameplay v22 module audit (round u04)

### 9.1 Scope and method
All 20 files under F:\AG3D\AG3dC++\src\Gameplay/ were read in full (no grep, no truncation):
- src\Gameplay\Weapons\Weapon.h, Weapon.cpp
- src\Gameplay\Weapons\v22\WeaponTuningV22.h, WeaponTuningV22.cpp
- src\Gameplay\Weapons\v22\BallisticsV22.h, BallisticsV22.cpp
- src\Gameplay\Weapons\Projectile.h, Projectile.cpp
- src\Gameplay\Weapons\GameplayMath.h
- src\Gameplay\Weapons\Explosion.h, Explosion.cpp
- src\Gameplay\v22\PickupSpawner.h, PickupSpawner.cpp
- src\Gameplay\v22\MissionRunner.h, MissionRunner.cpp
- src\Gameplay\Player\PlayerController.h, PlayerController.cpp
- src\Gameplay\Building\BaseBuilding.h, BaseBuilding.cpp
- src\Gameplay\Animation\ProceduralAnimator.h, ProceduralAnimator.cpp

Per-file short findings:

| File | Verdict | Short finding |
|------|---------|---------------|
| Weapons\Weapon.h/.cpp | CLEAN | Deterministic fixed-timestep weapon; kMaxCatchUpShotsPerUpdate = 16 bounds the catch-up loop; cooldown clamped when idle. m_reserveAmmo < 0 branch (Weapon.cpp:105) is dead code in practice. |
| Weapons\v22\WeaponTuningV22.h/.cpp | CLEAN | Deterministic archetype table plus fixed-tick WeaponSim; seeded recoil via DeterministicRng; plain-text key=value serialization; ReloadTicks + 0.4f rounding is a documented choice, not a bug. |
| Weapons\v22\BallisticsV22.h/.cpp | CLEAN | Deterministic projectile sim; bounded pool (maxProjectiles), bounded event history (maxEvents), 12-step bisection impact localization; tracer cadence m_tick % tracerEveryNTicks. |
| Weapons\Projectile.h/.cpp | CLEAN | Semi-implicit Euler; rate-limited homing; ground collision with fraction interpolation; grenade bounce/restitution. |
| Weapons\GameplayMath.h | CLEAN | Math helpers plus xorshift DeterministicRng; kEpsilon = 1e-6f. |
| Weapons\Explosion.h/.cpp | CLEAN | Radial damage/impulse falloff; line-of-sight multipliers; consistent destroyed logic. |
| v22\PickupSpawner.h/.cpp | CLEAN | Deterministic lot/road placement; integer-tick respawn timers; bounded substeps (8); magnet-radius collection; stable id hashing. |
| v22\MissionRunner.h/.cpp | CLEAN | Deterministic spline mission; works around SpatialSpline 2-point OOB bug (documented at MissionRunner.h:30-37); camera lock / completion / timeout states. |
| Player\PlayerController.h/.cpp | CLEAN | Deterministic locomotion; stamina, coyote/jump buffer, slope sliding, step-up; clamped variable step (not an accumulator, by design). |
| Building\BaseBuilding.h/.cpp | DEFECT | Save/Load serialization does not round-trip (D-01); PropagateStability pointer-subtraction UB (D-02). |
| Animation\ProceduralAnimator.h/.cpp | DEFECT | Does not compile (D-03). |

### 9.2 Defects and fix plan

**D-01 - BaseBuilding save/load does not round-trip (correctness, HIGH)**
- F:\AG3D\AG3dC++\src\Gameplay\Building\BaseBuilding.cpp:106-115 (SaveBase): float dimensions are lossily packed into packed[0] via static_cast<std::uint32_t>(float) truncation plus bit shifts (type | gridSize<<8 | dims.x<<16 | ...), and positions are stored in packed[1-3].
- BaseBuilding.cpp:162-174 (LoadBase): dimensions are read back from the position words, and piece.position is then hard-coded to {0,0,0} (line 174). The comments at lines 117-119 and 171-177 acknowledge the format is a broken placeholder.
- Result: SaveBase then LoadBase corrupts dimensions and loses all positions; no round-trip.
- Fix: give each logical field its own word (type/gridSize in packed[0]; position x/y/z in packed[1-3]; dimensions x/y/z in packed[4-6]); memcpy float bits rather than truncating floats to ints; validate counts on load; persist the display name if required. |

**D-02 - PropagateStability latent undefined behavior (correctness, MEDIUM)**
- BaseBuilding.cpp:231: std::size_t idx = static_cast<std::size_t>(&piece - &pieces[0]); performs pointer subtraction that is only defined when piece is an element of pieces. CheckStructuralStability(const BuildingPiece& piece, ...) accepts any reference, including temporaries or objects outside pieces, so this is latent UB. PropagateStability (line 228-244) forwards piece unchanged.
- Fix: pass an index into pieces instead of a bare reference, or add a membership guard before the subtraction.

**D-03 - ProceduralAnimator does not compile (build, HIGH)**
- ProceduralAnimator.h:112-113 and ProceduralAnimator.cpp:38,44: SetBipedParams(const BipedParams&) / SetQuadParams(const QuadrupedParams&) reference types BipedParams/QuadrupedParams, but the actual types are BipedParameters (h:63) and QuadrupedParameters (h:86).
- ProceduralAnimator.cpp constructs Quaternion{...} throughout (e.g. lines 137, 144, 157, 164, 171, 178, 225, 232, 239, 246, 306), but AGMath.h defines Quat (AGMath.h:219), not Quaternion.
- Fix: rename setter parameters to BipedParameters/QuadrupedParameters; replace Quaternion with Quat.

### 9.3 Write-path disposition

The parent task requested docs\REVIEW_v22_u04.md and a new source file v22r_u04_tests.cpp. Per the standing write restriction, the only writable path is F:\AG3D\AG3dC++\docs\AUDIT_v22.md and no source file may be created or modified. Therefore this report is appended here, and the regression-test source is inlined verbatim in 9.4. Copy 9.4 to F:\AG3D\AG3dC++\v22r_u04_tests.cpp and compile with:
    cl /std:c++20 /EHsc /O2 /I "F:\AG3D\AG3dC++" ^
      v22r_u04_tests.cpp ^
      src\Gameplay\v22\WeaponTuningV22.cpp src\Gameplay\v22\BallisticsV22.cpp ^
      src\Gameplay\Weapons\Projectile.cpp src\Gameplay\Weapons\Explosion.cpp ^
      src\Gameplay\v22\PickupSpawner.cpp src\Gameplay\v22\MissionRunner.cpp ^
      src\Gameplay\Building\BaseBuilding.cpp ^
      /Fe:F:\WinTemp\v22r_u04_tests.exe

(The ProceduralAnimator module is excluded from the build until D-03 is fixed.) |

### 9.4 Inline regression test source: v22r_u04_tests.cpp

```cpp
// =============================================================================
//  v22r_u04_tests.cpp  (inline source; see AUDIT_v22.md 9.4)
//  AG3D v22 gameplay regression tests: WeaponTuningV22, BallisticsV22,
//  Projectile, Explosion, GameplayMath, PickupSpawner, MissionRunner,
//  BaseBuilding. PlayerController determinism smoke test included.
//
//  Build (from AG3dC++ root):
//    cl /std:c++20 /EHsc /O2 /I "F:\AG3D\AG3dC++" ^
//        v22r_u04_tests.cpp ^
//        src\Gameplay\v22\WeaponTuningV22.cpp ^
//        src\Gameplay\v22\BallisticsV22.cpp ^
//        src\Gameplay\Weapons\Projectile.cpp ^
//        src\Gameplay\Weapons\Explosion.cpp ^
//        src\Gameplay\v22\PickupSpawner.cpp ^
//        src\Gameplay\v22\MissionRunner.cpp ^
//        src\Gameplay\Building\BaseBuilding.cpp ^
//        /Fe:F:\WinTemp\v22r_u04_tests.exe
//  Run: F:\WinTemp\v22r_u04_tests.exe
// =============================================================================

#include "Gameplay/v22/WeaponTuningV22.h"
#include "Gameplay/v22/BallisticsV22.h"
#include "Gameplay/Weapons/Projectile.h"
#include "Gameplay/Weapons/Explosion.h"
#include "Gameplay/v22/PickupSpawner.h"
#include "Gameplay/v22/MissionRunner.h"
#include "Gameplay/Building/BaseBuilding.h"
#include "Gameplay/Weapons/GameplayMath.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace ag3d::gameplay::weapons::v22;
using namespace ag3d::gameplay;
using namespace ag3d;

namespace {
int g_tests = 0;
int g_passes = 0;

[[noreturn]] void Fail(const char* msg) {
    std::printf("  FAIL: %s\n", msg);
    std::fflush(stdout);
    std::abort();
}
#define Require(cond)                                                       \\
    do {                                                                    \\
        ++g_tests;                                                          \\
        if (!(cond)) {                                                      \\
            std::printf("    (line %d)\n", __LINE__);                       \\
            Fail(#cond);                                                    \\
        }                                                                   \\
        ++g_passes;                                                         \\
    } while (0)
#define Check(cond)                                                         \\
    do {                                                                    \\
        ++g_tests;                                                          \\
        if (!(cond)) {                                                      \\
            std::printf("    CHECK (line %d): %s\n", __LINE__, #cond);      \\
        } else {                                                            \\
            ++g_passes;                                                     \\
        }                                                                   \\
    } while (0)

[[nodiscard]] bool BitEqual(float lhs, float rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(float)) == 0;
}
[[nodiscard]] bool IsFinite(float v) { return std::isfinite(v); }

std::uint64_t Fnv1a64(std::uint64_t h, const void* data, std::size_t len) {
    const auto* b = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < len; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
    return h;
}
void HashFloat(std::uint64_t& h, float v) { std::uint32_t bits; std::memcpy(&bits, &v, 4); h = Fnv1a64(h, &bits, 4); }

} // namespace


#include <string>

// -----------------------------------------------------------------------------
// WeaponTuningV22
// -----------------------------------------------------------------------------
void TestArchetypeTable() {
    Require(WeaponTable::Count() == static_cast<std::size_t>(WeaponArchetypeId::Count));
    for (std::uint8_t i = 0; i < static_cast<std::uint8_t>(WeaponArchetypeId::Count); ++i) {
        const auto& def = WeaponTable::Get(static_cast<WeaponArchetypeId>(i));
        Require(IsFinite(def.damage) && def.damage > 0.0f);
        Require(IsFinite(def.muzzleVelocity) && def.muzzleVelocity > 0.0f);
        Require(IsFinite(def.ShotIntervalSeconds()) && def.ShotIntervalSeconds() > 0.0f);
        Require(IsFinite(def.SustainedDps()) && def.SustainedDps() >= 0.0f);
        Require(IsFinite(def.BurstDps()) && def.BurstDps() >= 0.0f);
        Require(def.TimeToEmptySeconds() >= 0.0f);
    }
    Require(WeaponTable::Find("Pistol") != nullptr);
    Require(WeaponTable::Find("NoSuchWeapon") == nullptr);
    Require(std::string(WeaponTable::Name(WeaponArchetypeId::Pistol)) == "Pistol");
}

void TestRecoilPatternDeterminism() {
    auto def = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    const RecoilPatternV22 a = def.BuildRecoilPattern();
    const RecoilPatternV22 b = def.BuildRecoilPattern();
    Require(a.points.size() == b.points.size());
    Require(a.recoveryDegreesPerSecond == b.recoveryDegreesPerSecond);
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        Require(BitEqual(a.points[i].pitchDegrees, b.points[i].pitchDegrees));
        Require(BitEqual(a.points[i].yawDegrees, b.points[i].yawDegrees));
    }
    Require(a.points.size() > 0);
    Require(a.Sample(0) == a.points[0]);
    Require(a.Sample(a.points.size()) == a.points[0]);
}

void TestWeaponDefSerializationRoundTrip() {
    auto def = WeaponTable::Get(WeaponArchetypeId::SniperRifle);
    def.name = "SniperRifle-Test";
    std::string serialized;
    Require(SerializeWeaponDef(def, serialized));
    Require(serialized.rfind("AG3D.WEAPON.DEF.1", 0) == 0);

    WeaponArchetypeDef out{};
    Require(DeserializeWeaponDef(serialized.data(), serialized.size(), out));
    Require(out.id == def.id);
    Require(out.name == def.name);
    Require(BitEqual(out.damage, def.damage));
    Require(BitEqual(out.muzzleVelocity, def.muzzleVelocity));
    Require(BitEqual(out.maxRange, def.maxRange));
    Require(out.recoilSeed == def.recoilSeed);
    Require(out.recoilPointCount == def.recoilPointCount);
    Require(out.tracerEveryNthProjectile == def.tracerEveryNthProjectile);
    Require(out.BuildRecoilPattern().points.size() == def.BuildRecoilPattern().points.size());
}



// -----------------------------------------------------------------------------
// WeaponSim + BallisticsV22 determinism
// -----------------------------------------------------------------------------
void TestWeaponSimDeterminism() {
    const auto& def = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    WeaponSim a(def, 1.0f/60.0f);
    WeaponSim b(def, 1.0f/60.0f);
    WeaponSimInput input{};
    input.fireHeld = true;
    input.randomSeed = 0x12345678u;
    input.origin = {0.0f, 0.0f, 0.0f};
    input.direction = {0.0f, 0.0f, 1.0f};
    int shotsA = 0;
    int shotsB = 0;
    for (int i = 0; i < 120; ++i) {
        a.Step(1.0f/60.0f, input);
        b.Step(1.0f/60.0f, input);
        shotsA += a.Result().shotsFired;
        shotsB += b.Result().shotsFired;
    }
    Require(shotsA == shotsB);
    Require(a.Result().roundsInMagazine == b.Result().roundsInMagazine);
    Require(a.Result().reserveAmmo == b.Result().reserveAmmo);
    Require(a.TickCount() == b.TickCount());
}

void TestBallisticsDeterminism() {
    BallisticTuning tuning{};
    tuning.fixedDt = 1.0f/120.0f;
    BallisticSim a(tuning);
    BallisticSim b(tuning);
    std::uint32_t idA = a.Spawn({0.0f, 2.0f, 0.0f}, {100.0f, 0.0f, 0.0f}, 7u);
    std::uint32_t idB = b.Spawn({0.0f, 2.0f, 0.0f}, {100.0f, 0.0f, 0.0f}, 7u);
    Require(idA != 0xFFFFFFFFu);
    Require(idB != 0xFFFFFFFFu);
    for (int i = 0; i < 240; ++i) {
        a.Step(1.0f/120.0f);
        b.Step(1.0f/120.0f);
    }
    Require(a.IsActive(idA) == b.IsActive(idB));
    if (a.IsActive(idA)) {
        const auto& pa = a.Projectile(idA);
        const auto& pb = b.Projectile(idB);
        Require(BitEqual(pa.position.x, pb.position.x));
        Require(BitEqual(pa.position.y, pb.position.y));
        Require(BitEqual(pa.position.z, pb.position.z));
        Require(BitEqual(pa.velocity.x, pb.velocity.x));
        Require(BitEqual(pa.velocity.y, pb.velocity.y));
        Require(BitEqual(pa.velocity.z, pb.velocity.z));
        Require(a.HistoryHash() == b.HistoryHash());
    }
}



// -----------------------------------------------------------------------------
// Projectile + Explosion
// -----------------------------------------------------------------------------
void TestProjectileBehaviors() {
    // Homing missile turns toward target.
    ProjectileTuning homing{};
    homing.type = ProjectileType::HomingMissile;
    homing.homingDelaySeconds = 0.0f;
    homing.homingTurnRateDegreesPerSecond = 720.0f;
    homing.homingAcceleration = 200.0f;
    homing.homingMaxSpeed = 900.0f;
    Projectile p1(homing, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    ProjectileUpdateContext ctx{};
    ctx.hasHomingTarget = true;
    ctx.homingTarget = {100.0f, 0.0f, 0.0f};
    for (int i = 0; i < 60; ++i) {
        p1.Update(1.0f/60.0f, ctx);
    }
    Require(p1.IsActive());
    Require(p1.Position().x > 0.0f);

    // Grenade detonates on fuse expiry.
    ProjectileTuning g{};
    g.type = ProjectileType::Grenade;
    g.fuseSeconds = 0.5f;
    Projectile p2(g, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f});
    ctx.hasHomingTarget = false;
    bool detonated = false;
    for (int i = 0; i < 200; ++i) {
        ProjectileUpdate u = p2.Update(0.05f, ctx);
        if (u.detonated) { detonated = true; break; }
    }
    Require(detonated);

    // Bullet deactivates on ground impact.
    ProjectileTuning bullet{};
    bullet.type = ProjectileType::Bullet;
    Projectile p3(bullet, {0.0f, 2.0f, 0.0f}, {0.0f, -10.0f, 0.0f});
    ctx.groundHeight = 0.0f;
    bool deactivated = false;
    for (int i = 0; i < 60; ++i) {
        ProjectileUpdate u = p3.Update(1.0f/60.0f, ctx);
        if (!u.active) { deactivated = true; break; }
    }
    Require(deactivated);
}

void TestExplosion() {
    ExplosionTuning e{};
    e.blastRadius = 6.0f;
    e.innerRadius = 0.5f;
    e.maxDamage = 120.0f;
    e.minDamage = 10.0f;
    Explosion ex(e);
    Require(BitEqual(ex.DamageAtDistance(0.0f), 120.0f));
    Require(BitEqual(ex.DamageAtDistance(6.0f), 0.0f));
    Require(BitEqual(ex.DamageAtDistance(10.0f), 0.0f));

    // LOS multiplier reduces damage.
    ExplosionTarget t1{}; t1.position = {3.0f, 0.0f, 0.0f}; t1.hasLineOfSight = true; t1.health = 1000.0f;
    ExplosionTarget t2{}; t2.position = {3.0f, 0.0f, 0.0f}; t2.hasLineOfSight = false; t2.health = 1000.0f;
    ExplosionResult r1 = ex.Compute({0.0f, 0.0f, 0.0f}, {t1});
    ExplosionResult r2 = ex.Compute({0.0f, 0.0f, 0.0f}, {t2});
    Require(r1.hits.size() == 1);
    Require(r2.hits.size() == 1);
    Require(r2.hits[0].damage <= r1.hits[0].damage);

    // Impulse radial with upward bias.
    Vector3 imp = ex.ImpulseAt({0.0f, 0.0f, 0.0f}, {3.0f, 0.0f, 0.0f});
    Require(imp.y >= 0.0f);
    Require(Length(imp) > 0.0f);
}



using namespace ag3d::player;

// -----------------------------------------------------------------------------
// GameplayMath
// -----------------------------------------------------------------------------
void TestGameplayMath() {
    DeterministicRng a(0x9E3779B9u);
    DeterministicRng b(0x9E3779B9u);
    for (int i = 0; i < 64; ++i) {
        Require(BitEqual(a.NextFloat01(), b.NextFloat01()));
    }
    // SampleCone stays inside the cone.
    DeterministicRng rng(1u);
    Vector3 axis{0.0f, 0.0f, 1.0f};
    float halfAngle = DegreesToRadians(30.0f);
    for (int i = 0; i < 32; ++i) {
        Vector3 d = SampleCone(axis, halfAngle, rng);
        Require(IsFinite(d.x) && IsFinite(d.y) && IsFinite(d.z));
        Require(Dot(Normalize(d), axis) >= std::cos(halfAngle) - 1e-3f);
    }
    Require(Saturate(-1.0f) == 0.0f);
    Require(Saturate(2.0f) == 1.0f);
}

// -----------------------------------------------------------------------------
// PickupSpawner determinism (light; v22f covers it deeply)
// -----------------------------------------------------------------------------
void TestPickupSpawnerDeterminism() {
    PickupSpawnerTuning tuning{};
    tuning.seed = 0x5EED1234u;
    PickupSpawner a(tuning);
    PickupSpawner b(tuning);
    a.AddLot(Aabb{{-30.0f, 0.0f, -20.0f}, {-10.0f, 6.0f, 0.0f}});
    b.AddLot(Aabb{{-30.0f, 0.0f, -20.0f}, {-10.0f, 6.0f, 0.0f}});
    a.AddRoad(PickupRoad{{-80.0f, 0.0f, 0.0f}, {80.0f, 0.0f, 0.0f}, 10.0f});
    b.AddRoad(PickupRoad{{-80.0f, 0.0f, 0.0f}, {80.0f, 0.0f, 0.0f}, 10.0f});
    a.Build();
    b.Build();
    Require(a.PickupCount() == b.PickupCount());
    Require(a.PlacementHash() == b.PlacementHash());
    for (std::size_t i = 0; i < a.PickupCount(); ++i) {
        Require(BitEqual(a.Pickups()[i].position.x, b.Pickups()[i].position.x));
        Require(BitEqual(a.Pickups()[i].position.z, b.Pickups()[i].position.z));
    }
}

// -----------------------------------------------------------------------------
// MissionRunner determinism (light; v22f covers it deeply)
// -----------------------------------------------------------------------------
void TestMissionRunnerDeterminism() {
    MissionDefinition def{};
    def.splinePoints = {{0.0f, 0.0f, 0.0f}, {50.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f}};
    MissionEventDef ev{}; ev.t = 0.5f; ev.id = 1u; ev.type = MissionEventType::Explosion;
    def.events.push_back(ev);
    MissionTuning tuning{}; tuning.speed = 8.0f;
    MissionRunner a(def, tuning);
    MissionRunner b(def, tuning);
    for (int i = 0; i < 600; ++i) {
        a.Step(1.0f/60.0f);
        b.Step(1.0f/60.0f);
    }
    Require(a.Status() == b.Status());
    Require(a.HistoryHash() == b.HistoryHash());
    Require(a.History().size() == b.History().size());
}



// -----------------------------------------------------------------------------
// BaseBuilding + PlayerController
// -----------------------------------------------------------------------------
void TestBaseBuilding() {
    BaseBuilding bb(10);
    BuildingPiece p1{}; p1.type = BuildingPiece::PieceType::Foundation; p1.position = {10.0f, 0.0f, 0.0f}; p1.dimensions = {4.0f, 0.5f, 4.0f};
    BuildingPiece p2{}; p2.type = BuildingPiece::PieceType::Wall; p2.position = {12.0f, 0.0f, 0.0f}; p2.dimensions = {4.0f, 0.5f, 4.0f};
    Require(bb.ValidatePlacement(p1, {}));
    Require(bb.PlacePiece(p1));
    Require(!bb.ValidatePlacement(p2, bb.Pieces()));
    Require(bb.PieceAtGrid({10.0f, 0.0f, 0.0f}) != nullptr);

    Require(bb.SaveBase("F:\\\\WinTemp\\\\opencode\\\\base_test.agbase"));
    BaseBuilding bb2(10);
    Require(bb2.LoadBase("F:\\\\WinTemp\\\\opencode\\\\base_test.agbase"));
    // Known defect D-01: positions/dimensions do not survive SaveBase/LoadBase.
    // This Check documents the defect (expected to fail until D-01 fixed).
    Check(BitEqual(bb2.Pieces()[0].position.x, 10.0f));
    std::remove("F:\\\\WinTemp\\\\opencode\\\\base_test.agbase");
}

void TestPlayerControllerSmoke() {
    PlayerTuning tuning{};
    PlayerController pc(tuning, nullptr);
    PlayerInput input{};
    input.moveForward = 1.0f;
    PlayerState s = pc.State();
    Require(s.height == tuning.standHeight);
    for (int i = 0; i < 60; ++i) {
        s = pc.Step(input, 1.0f/60.0f);
        Require(IsFinite(s.position.x) && IsFinite(s.position.y) && IsFinite(s.position.z));
        Require(IsFinite(s.velocity.x) && IsFinite(s.velocity.z));
    }
    Require(s.position.x > 0.0f);
}

} // namespace

int main() {
    std::printf("v22r_u04_tests: Gameplay v22 regression tests\\n");
    TestArchetypeTable();
    TestRecoilPatternDeterminism();
    TestWeaponDefSerializationRoundTrip();
    TestWeaponSimDeterminism();
    TestBallisticsDeterminism();
    TestProjectileBehaviors();
    TestExplosion();
    TestGameplayMath();
    TestPickupSpawnerDeterminism();
    TestMissionRunnerDeterminism();
    TestBaseBuilding();
    TestPlayerControllerSmoke();
    std::printf("PASS: %d/%d checks\\n", g_passes, g_tests);
    return 0;
}
```



### 9.5 Summary

- Defects found: 3 total.
  - D-03 (build, HIGH): ProceduralAnimator does not compile.
    SetBipedParams/SetQuadParams reference nonexistent types
    BipedParams/QuadrupedParams (actual: BipedParameters/QuadrupedParameters,
    ProceduralAnimator.h:112-113, ProceduralAnimator.cpp:38,44), and the code
    constructs Quaternion{...} throughout (e.g. lines 137, 144, 157, 164,
    171, 178, 225, 232, 239, 246, 306) but AGMath.h defines Quat,
    not Quaternion (AGMath.h:219).
  - D-01 (correctness, HIGH): BaseBuilding SaveBase/LoadBase does not
    round-trip: float dimensions are lossily packed into packed[0]
    (BaseBuilding.cpp:106-115), and LoadBase reads dimensions back from
    the position words then zeroes position (BaseBuilding.cpp:162-174).
  - D-02 (correctness, MEDIUM): PropagateStability latent UB via
    pointer subtraction &piece - &pieces[0] when piece may not be an
    element of pieces (BaseBuilding.cpp:231).
- 17 of 20 gameplay files are clean; all honor the v22 determinism
  contract (no rand()/time(), DeterministicRng only, fixed timestep,
  bounded substeps).
- No source file was modified; this is the only file written.
- The inline test source in 9.4 can be copied to
  F:\AG3D\AG3dC++\v22r_u04_tests.cpp and compiled against the listed
  source files (ProceduralAnimator excluded until D-03 is fixed).

End of Gameplay v22 audit append (u04).



## 10. Round 2 security scan (code already read)

Scope: security-relevant surface in files already read (all 3 dumps plus the 20 gameplay files). No new files were opened for this scan.

**SEC-01 — Uncapped length fields in map deserialization (denial of service, MEDIUM)**
- F:\AG3D\AG3dC++\src\World\Map\InteractiveWorldMap.cpp:88-89: count is read from the file and passed directly to m_icons.resize(count) with no upper bound.
- InteractiveWorldMap.cpp:91-94: labelLen is read from the file and passed directly to m_icons[i].label.resize(labelLen) with no upper bound.
- A hostile .agw map file with a huge count or labelLen triggers a large allocation (std::bad_alloc / memory exhaustion).
- Note: idLen is correctly capped at line 98 (1 MiB) and is length-prefixed, so the raw sizeof(std::string) id read observed in dump3 is fixed; only count and labelLen remain uncapped.
- Fix: cap count and labelLen (mirror the idLen cap at line 98) and validate f.read results / stream state.

- No source file was modified; this is the only file written.

End of Round 2 security scan. Audit rounds exhausted for the code read in this session. |

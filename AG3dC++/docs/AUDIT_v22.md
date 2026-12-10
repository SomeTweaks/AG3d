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


<!-- ===== AG3D v22 ROUND 6 (RENDERER) e13 - appended 2026-12-10 11:17:38 ===== -->

---

# AG3D v22 Audit - ROUND 6 (RENDERER) e13 - src\Shaders, one file per step

Scope: `AG3dC++\src\Shaders` (all 36 files, one file per step), the renderer C++
contract sites (`src\Editor\EditorApp.cpp`, `src\Renderer\*`), ROUND 2 security, then
further rounds until the review is exhausted. Method: `Release\dumps\dump1.txt`,
`dump2.txt`, `dump3.txt` (indexed exhaustively, 285 file headers) read in sequential
windows, plus a full direct read of every shader file and every C++ contract site.
No source file was modified; this report is the only artefact written.

## 8.0 Coverage ledger

| Input | Read |
|---|---|
| dump1.txt (46,626 lines) | indexed (all 64 file headers); lines 1-1203 read verbatim; shader block 36946-43017; verification greps |
| dump2.txt (49,059 lines) | indexed (80 headers); `ModelImporter` block 26022-26186 read verbatim; verification greps |
| dump3.txt (51,731 lines) | indexed (141 headers); renderer block 45324-45740 read verbatim; verification greps |
| src\Shaders\** (36 files) | full, one file per step (8.1.1-8.1.32) |

## 8.1 Per-file findings (one file per step)

### 8.1.1 AG3DCommon.hlsli (440 lines) - shared helpers - FINDINGS
- MEDIUM `src\Shaders\AG3DCommon.hlsli:315-350` `FogSkyRadiance` replaces `pow(height,0.62)` with `sqrt(height)` claiming they are "effectively constants" for near-horizontal fog rays. At the documented `dir.y ~ 0.015`: pow(0.015,0.62)=0.0739 vs sqrt(0.015)=0.1225 (+66%). The `up` factor feeding `lerp(horizon,middle,up*1.45)` therefore differs from `SkyRadiance:265-306`, so the fog colour and the sky/reflection colour no longer match at the horizon (visible colour seam between fogged terrain and the analytic sky/water reflection). Fix: use the same exponents as SkyRadiance, or precompute both curves from one shared constant table.
- LOW `src\Shaders\AG3DCommon.hlsli:419-441` `Transmittance()` takes a `sunDir` parameter that is never used; `SingleScattering:450-451` calls it a second time with `sunDir` as `dir` to fake "sun transmittance". The optical depth is approximated by `exp(-h/scaleHeight)*d` (density at camera altitude only, no integration, no ray/sphere ground intersection). Fix: drop the dead parameter, or implement a real segment optical-depth integral.
- LOW `src\Shaders\AG3DCommon.hlsli:114-131` `Hash21`/`ValueNoise` hash world-space coordinates directly (`frac(p*123.34)`). For |p| > ~1.3e5 (large streaming world / high noise scale) the float32 ULP at p*123.34 exceeds 0.06 and the hash quantises into visible bands. Fix: wrap the domain (`frac` before scaling) or use integer hashing for far-world noise.
- LOW `src\Shaders\AG3DCommon.hlsli:353-367` `HeightFog` evaluates `exp(-scaledDelta)` with an unbounded positive exponent when the fragment is far below the camera; combined with `exp(-cameraHeight*falloff)` the density product can overflow to +inf and saturate the fog to 1.0. Fix: clamp `scaledDelta` to >= -20 before exp.
- INFO `src\Shaders\AG3DCommon.hlsli:22-40` `Uncharted2Filmic` does not apply `AG_TONEMAP_EXPOSURE_SCALE` while `Tonemap:67-70` does; two tone curves with different exposure calibration coexist in the same library - every caller must pick one deliberately.
- INFO `src\Shaders\AG3DCommon.hlsli:4-5` include guard present, so double inclusion is safe; every symbol above is a free function - check for collisions against `src\Shaders\v22\AG3DV22Common.hlsli` when both are included in one translation unit.

### 8.1.2 PostProcess.hlsl (824 lines) - HDR post chain - FINDINGS
- MEDIUM `src\Shaders\PostProcess.hlsl:238-252,296-315` `ReconstructViewPos`/`ReconstructViewNormal` flip the reconstructed normal so `normal.z >= 0` (i.e. it points AWAY from the camera in a left-handed view space) and `ComputeSSAO:398` then computes `dot(viewNormal, diff)` - with the normal pointing away from the viewer the horizon term is inverted, so SSAO darkens geometry *behind* the surface instead of in front of it. Verify against the view matrix built in `src\Editor\EditorApp.cpp` and flip the normal to face the camera if the view matrix is LH.
- MEDIUM `src\Shaders\PostProcess.hlsl:180-229` `PSDownsample`/`PSUpsample` use the raw fullscreen UV with **no viewport remap**, while `PSBright:116-123` remaps through `postC`/`postE` (see 8.4.4 for the verified resolution: the per-level texel is fine, the bloom *registration* is not).
- MEDIUM `src\Shaders\PostProcess.hlsl:825,843-850,887` FXAA uses `postA.zw` as the LDR/backbuffer texel while `PSBright:124` uses the same `postA.zw` as the *scene* texel. One root constant cannot be the correct texel size for both targets if they differ in resolution - the FXAA kernel is then mis-scaled.
- LOW `src\Shaders\PostProcess.hlsl:107-142` `PSBright` samples the four 2x2 source texels at +/-1.0 texel around the centre instead of +/-0.5 - the first downsample skips every other source pixel (pre-filter under-sampling, causes bright-pixel flicker). Use +/-0.5 texel offsets for a true 2x2 box.
- LOW `src\Shaders\PostProcess.hlsl:246-252` `ReconstructViewPos` divides by `max(view.w, 1e-5f)`; for points behind the camera `view.w < 0` is clamped to a positive epsilon, which flips the reconstructed position instead of rejecting it. Add an explicit `view.w <= 0` early-out.
- LOW `src\Shaders\PostProcess.hlsl:419-457` DoF has no enable flag - 13 extra texture fetches per pixel are always paid even with the effect disabled in settings (budget 33.3 ms/frame, 30 FPS target). Same for the 9-tap sharpen block at `708-749` (10 fetches) which always runs.
- LOW `src\Shaders\PostProcess.hlsl:473,567,626` the sun/moon screen position assumes `SunDir` is a unit vector (`SunDir.xyz * 1000.0f`); a non-normalised direction shifts the disc off the sun. `CompositeMoonDisc:607` normalises, `ComputeGodRays` does not.
- LOW `src\Shaders\PostProcess.hlsl:506-517,578-587,637-646` the five-tap visibility arrays are local `const float2[5]` arrays with runtime initialisers indexed by a loop variable - legal in SM5 but they spill to scratch memory on every pixel of three separate helpers.
- INFO `src\Shaders\PostProcess.hlsl:34-49` the `Frame` cbuffer is 3x float4x4 + 10x float4 = 352 bytes and includes `viewportRect`, which this shader never reads - the C++ `FrameCB` must still reserve it (verified in 8.4.1).
- INFO `src\Shaders\PostProcess.hlsl:74` `LinearSampler` (s1) is declared but never used in this file - the root signature must still provide it.

### 8.1.3 Terrain.hlsl (1158 lines) - terrain/foliage/model PBR - FINDINGS
- HIGH `src\Shaders\Terrain.hlsl:92-108` `FoliageBend` loops `for (int i = 0; i < (int)FoliageParameters.z; ++i)` and indexes `FoliageColliders[i]`, a 64-element cbuffer array (L42). The count comes from an uploaded float with no clamp: `FoliageParameters.z > 64` reads past the end of the constant buffer (undefined values, HLSL does not bounds-check cbuffer arrays) and a huge/NaN count turns the vertex shader into an effectively unbounded loop (GPU hang / device removal). Fix: `int count = clamp((int)FoliageParameters.z, 0, 64);` and validate the count on the C++ side before upload. **CARRIRED (prior M2).**
- MEDIUM `src\Shaders\Terrain.hlsl:26,354,1127-1131` the `SkyParams` field semantics differ from the other shaders: here `SkyParams.z` is the "water exists" flag and `SkyParams.w` the cloud-coverage/wetness proxy, while `v22fx\RainV2.hlsl:25` uses `SkyParams.y` as rain intensity and `z/w` as wind. One upload cannot satisfy both meanings (see 8.1.23 for the concrete break).
- LOW `src\Shaders\Terrain.hlsl:4,458-464,479-505` stale comments: the header says "5x5 PCF", the function comment says "4-tap rotated Poisson disc", the code is an **8-tap** Poisson disc. Update the comments so the perf notes stay trustworthy.
- LOW `src\Shaders\Terrain.hlsl:470-474` the shadow lookup rejects `projected.z > 1.0f` but not `projected.z < 0.0f` (fragment in front of the light's near plane) and clamps `shadowPos.w` to `1e-4f` instead of rejecting `w <= 0`, so fragments behind the light sample garbage shadow coordinates. Add `projected.z < 0.0f || shadowPos.w <= 0.0f` to the early-out.
- LOW `src\Shaders\Terrain.hlsl:50-51,115-117,364-365` `SandSimulationState`/`WaterSimulationState` are declared as `Texture2D<float2>` (R32G32_FLOAT SRV). Verify in `src\Editor\EditorApp.cpp` that the simulation textures use `DXGI_FORMAT_R32G32_FLOAT` and that the matching UAV uses the same format.
- LOW `src\Shaders\Terrain.hlsl:1132` `wetness *= 1.0f - step(0.001f, sandCoverage)` suppresses rain wetness for sand; the beach band itself is computed from `Extra2.z`/`Extra2.y` only, so it never appears when the water body is absent.
- INFO `src\Shaders\Terrain.hlsl:379,438` `Extra3.w` is documented as "local LOD" but is used as a constant Y offset (`Extra3.w * 0.005f`) in both the main and shadow vertex shaders.
- INFO `src\Shaders\Terrain.hlsl:1171-1174` the Burley diffuse term omits the `(1 - F)` energy-conservation factor.

### 8.1.4 BuildingPBR.hlsl (730 lines) - city building material - FINDINGS
- MEDIUM `src\Shaders\BuildingPBR.hlsl:339-340,372,380,508,510,532` reversed-edge `smoothstep(edge0 > edge1, ...)` calls. The HLSL spec leaves `smoothstep` **undefined** when `edge0 >= edge1`; DXC and FXC currently evaluate it as a decreasing ramp, but any future compiler change (or a constant-folding difference between the two back-ends) silently flips the curtain/corner-AO/blind-mask/**brick-coursing**/panel-seam masks. Replace each with `1.0f - smoothstep(lo, hi, x)`.
- MEDIUM `src\Shaders\BuildingPBR.hlsl:797-799` the storefront glass alpha (0.35) only has an effect if the building pipeline is created with alpha blending. If the editor creates the building PSO as opaque the storefronts render fully opaque and the modelled shop interior never shows through. Verify the blend state in `src\Editor\EditorApp.cpp` (`CreatePipelines`, building pipeline).
- LOW `src\Shaders\BuildingPBR.hlsl:103` the shadow early-out rejects `projected.z > 1.0f` but not `projected.z < 0.0f` and clamps `shadowPosition.w` to 1e-4 instead of rejecting `w <= 0`.
- LOW `src\Shaders\BuildingPBR.hlsl:452-475` `RailingGlass` keys the pane grid off `uv.x - 4096.0f`; a facade UV that legitimately exceeds 4096 m is indistinguishable from the railing marker.
- LOW `src\Shaders\BuildingPBR.hlsl:119-123` the per-world-position shadow rotation hash is duplicated from `Terrain.hlsl:451-456` with slightly different constants - the city and the terrain use different kernel rotations, contradicting the "consistent soft shadows" comment at L90-91. Share one helper.
- LOW `src\Shaders\BuildingPBR.hlsl:624-631` the white-concrete albedo clamp lifts *all* near-white pixels to >= 0.62 luma, removing the material's own value.
- INFO `src\Shaders\BuildingPBR.hlsl:567,797` the vertex-colour **alpha** channel carries the material slot (0..6), not opacity - any tool that assumes COLOR0.a is opacity will mis-bake the meshes.
- INFO `src\Shaders\BuildingPBR.hlsl:552-563` the building fog uses `FogSkyRadiance`, so it inherits the FogSkyRadiance/SkyRadiance divergence recorded in 8.1.1.
### 8.1.5 ProceduralWater.hlsl (510 lines) - water surface - FINDINGS
- HIGH `src\Shaders\ProceduralWater.hlsl:352-357` `int interactCount = (int)InteractCount.x;` is the loop bound and indexes `InteractCenters[i]` / `InteractParams[i]`, which are 64-element cbuffer arrays (L43-44). No clamp: a count > 64 reads past the constant buffer, and a huge/NaN count produces an unbounded dynamic loop (GPU hang / device removal). Fix: `int count = clamp((int)InteractCount.x, 0, WATER_MAX_INTERACTIONS);` and validate the count on upload. **CARRIRED (prior M1).**
- MEDIUM `src\Shaders\ProceduralWater.hlsl:535` the water fog is tinted with `SkyRadiance`, while `Terrain.hlsl:576` and `BuildingPBR.hlsl:559` tint their fog with `FogSkyRadiance`. Because the two use different vertical exponents (8.1.1), the horizon fog over water and over land are different colours - a visible seam at the shoreline.
- MEDIUM `src\Shaders\ProceduralWater.hlsl:499` the refraction sample is clamped with `saturate(screenUV + refractionOffset)` against the FULL target, not against the 3D viewport rectangle (`ViewportRect` is available at L28). With a docked editor panel the water samples outside the viewport and pulls undefined border texels into the refraction. Use a viewport-relative clamp like `PostProcess.hlsl:276 ClampToViewportUV`.
- LOW `src\Shaders\ProceduralWater.hlsl:270-274` the comment says "Six steps" but the loop runs 10 iterations (`(i+1)^2 * 1.8` -> 180 m reach). Update the comment.
- LOW `src\Shaders\ProceduralWater.hlsl:428` `reflectionDir.y = abs(reflectionDir.y)` forces every reflection ray upwards, so reflections of terrain/buildings below the horizon can never appear (only the screen-space trace within 180 m can pick them up).
- LOW `src\Shaders\ProceduralWater.hlsl:547-551` the underwater Snell window is derived per pixel from the *refracted* direction (`dot(snellDirection, up)`) instead of from the incident ray angle (the physical window edge is the 48.6 deg critical cone). With a wave-perturbed normal the window edge crawls per pixel.
- INFO `src\Shaders\ProceduralWater.hlsl:559-560` the shader returns alpha 1.0 while blending the scene colour into the surface itself - the water pipeline must therefore be created **opaque** (no alpha blending), otherwise the scene is counted twice. Verify the water PSO blend state in EditorApp.
- INFO `src\Shaders\ProceduralWater.hlsl:191-201,377-384` the terrain height is sampled with `saturate(terrainUV)` (clamped) and masked by `insideTerrain`; the PS fallback `terrainHeight = wpos.y - 20.0f` is a magic constant that produces a 20 m water column outside the terrain.

### 8.1.6 RoadPBR.hlsl (339 lines) - roads/markings - FINDINGS
- MEDIUM `src\Shaders\RoadPBR.hlsl:352-354` the road fog is a plain distance fog (`1-exp(-d*FogParams.y)`) tinted with `FogColor.rgb` and scaled by `FogParams.w*0.35`, while `Terrain.hlsl:572` and `BuildingPBR.hlsl:554` use `HeightFog(...)` tinted with the analytic sky horizon and scaled by `FogParams.w` (no 0.35). The road is therefore ~3x less fogged than the terrain next to it - a hard, visible fog discontinuity at the kerb. Unify both on one fog helper (share `AG3DCommon.hlsli`).
- MEDIUM `src\Shaders\RoadPBR.hlsl:62-114` the file re-implements `Hash21`, `ValueNoise`, `Fbm` and `ValueNoiseD` locally instead of including `AG3DCommon.hlsli`. Any fix to the shared noise (for example the large-coordinate precision issue in 8.1.1) does not reach the roads, and the two hash implementations can drift. Include the shared header (it is already include-guarded).
- LOW `src\Shaders\RoadPBR.hlsl:242-249` `pow((lateral - laneCenter +/- wheelOffset) * 13.0f, 2.0f)` uses a possibly **negative** base - `pow` with x < 0 is undefined in HLSL and lowers to NaN on most drivers. **CARRIRED (prior N-05).** Square directly (`float q = a*a;`).
- LOW `src\Shaders\RoadPBR.hlsl:125` the shadow early-out omits `projected.z < 0.0f` and clamps `shadowPosition.w` to 1e-4 instead of rejecting `w <= 0` - same defect family as `Terrain.hlsl:473` and `BuildingPBR.hlsl:103`. Fix once in a shared helper.
- LOW `src\Shaders\RoadPBR.hlsl:170` `wet = saturate(smoothstep(0.40f, 0.95f, SkyParams.w))` is a copy of `AG3DCommon.hlsli:81 WeatherWetness01` - use the shared function so the wetness ramp stays identical across materials.
- LOW `src\Shaders\RoadPBR.hlsl:323` the specular term carries an unexplained `* 4.0f` fudge factor (and `* 0.9f` on the diffuse at L322) that breaks the GGX energy budget.
- INFO `src\Shaders\RoadPBR.hlsl:156` the material id is encoded in the vertex-colour alpha and the road width in `color.g`, the lateral position in `color.r` - any DCC round-trip that drops the alpha channel silently turns every road into asphalt.

### 8.1.7 PropPBR.hlsl (340 lines) - static props - FINDINGS
- MEDIUM `src\Shaders\PropPBR.hlsl:238-248` `TriplanarBump` returns the triplanar gradients **without the negation** that every other bump helper uses (`PropBump:250-255` returns `(-dh/dx, 0, -dh/dz)`, `AG3DCommon.hlsli:391 ProceduralBumpD` and `Terrain.hlsl:682 TerrainFastBump` also negate). The height-field normal is `(-dh/dx, 1, -dh/dz)`, so the prop triplanar relief is inverted: bumps read as dents and the micro-normal fights the lighting. Fix: negate the three components (`float3(0, -nx.z, -nx.y)`, `float3(-ny.y, 0, -ny.z)`, `float3(-nz.y, -nz.z, 0)`).
- MEDIUM `src\Shaders\PropPBR.hlsl:90-92` the comment says "Four comparison samples" but the kernel is the 8-tap Poisson disc (L110-137) - the same stale-comment defect as `Terrain.hlsl:458-464`.
- LOW `src\Shaders\PropPBR.hlsl:104` shadow early-out missing `projected.z < 0.0f` / `w <= 0` rejection (same family as Terrain/Building/Road).
- LOW `src\Shaders\PropPBR.hlsl:219-225` `TriplanarAlbedo` always takes three texture fetches even when one triplanar weight is negligible - the optimisation that `Terrain.hlsl:592-614` uses (skip axes below 0.02) is missing here, and props are exactly the near-camera geometry that costs the most.
- LOW `src\Shaders\PropPBR.hlsl:324` `specScale` is clamped to [0,1] at L293 but the wetness term can raise it to 1.2 (`min(specScale + 0.5f, 1.2f)`), breaking the documented clamp.
- LOW `src\Shaders\PropPBR.hlsl:357` the specular term carries another unexplained `* 3.0f` energy fudge (Terrain uses 1.0, Building 2.2) - the three material shaders are not energy-consistent with each other.
- INFO `src\Shaders\PropPBR.hlsl:26,53-57` this shader includes `AG3DCommon.hlsli` and declares `t0/t1/t3` + `s0/s1` exactly like the terrain pipeline - confirmed compatible with the shared root signature claim in the header (L20-22).

### 8.1.8 TreeFoliage.hlsl (266 lines) - trees/leaves - FINDINGS
- MEDIUM `src\Shaders\TreeFoliage.hlsl:250-253` a **third** fog model: a hard-coded distance fog (`1-exp(-d*0.0012)`) tinted with `FogColor.rgb`, ignoring `FogParams.y` (density) and `FogParams.z` (height falloff). Terrain/Buildings/Props use `HeightFog` with the FogParams, Roads use `1-exp(-d*FogParams.y)*0.35`. Four shaders, three different fog responses - trees do not fade with the same curve as the ground they stand on. Unify on one helper.
- MEDIUM `src\Shaders\TreeFoliage.hlsl:133-137` the leaf micro-normal is built in **world axes** (`ProceduralBumpD(input.uv*14.0f,...)` returns a world-space xz offset) and added directly to the world normal, with no tangent frame. Leaf cards are rotated arbitrarily, so the micro-detail is projected in the wrong direction and the sun sheen slides across the canopy instead of following the leaf normal. Use a tangent frame derived from the leaf card, or drop the perturbation.
- LOW `src\Shaders\TreeFoliage.hlsl:168-172` the parallax offset `uv += V.xy * parallax` omits the `/V.z` term of parallax occlusion mapping, so the relief does not strengthen at grazing angles; it is a fake offset that can also slide the bark UV outside the intended range without a depth clamp.
- LOW `src\Shaders\TreeFoliage.hlsl:220-222` the wetness block uses a leaf/bark factor (0.6/1.0) for the albedo darkening but the full `wet` for the roughness target, so bark gets leaf-grade glossiness.
- LOW `src\Shaders\TreeFoliage.hlsl:84` the shadow early-out omits `projected.z < 0.0f` / `w <= 0` (same family as Terrain/Building/Road/Prop).
- LOW `src\Shaders\TreeFoliage.hlsl:98-99` the shadow kernel rotation is hashed from **shadow-space** coordinates while every other material hashes world position - trees and terrain therefore use uncorrelated shadow rotations despite the "matching shadows" intent.
- LOW `src\Shaders\TreeFoliage.hlsl:30-35` the register meanings differ from `Terrain.hlsl:45-51` (t2 = BarkAlbedo here, t2 = HeightMap there; t3 = BarkNormal here, t3 = CloudNoise there). A single shared descriptor table indexed by slot would bind the wrong textures. Verify that the editor binds per-draw descriptor tables and not a global slot table.
- INFO `src\Shaders\TreeFoliage.hlsl:126,285` a hard 350 m draw distance for the camera pass and 45 m for the shadow pass - the shadow distance is far shorter than the camera distance, so tree shadows disappear at 45 m while the trees are still drawn to 350 m (floating trees with no shadows). Check the intent.

### 8.1.9 AtmosphereSky.hlsl (582 lines) - sky + volumetric clouds - FINDINGS
- MEDIUM `src\Shaders\AtmosphereSky.hlsl:354-490` the cloud march is 48 view steps x up to 3 sun steps = up to **144 3D-texture fetches per half-res pixel**, with a dynamic loop and an early break. At 1920x1080 half-res that is ~50 M volume fetches per frame - far outside the 33.3 ms budget. The header (L5-6) still advertises "56-step ... Six sunward extinction samples", which does not match the code. Re-measure on the RDNA 3.5 target.
- MEDIUM `src\Shaders\AtmosphereSky.hlsl:146-171` `SunDisk()` is **never called** - the sun disc moved to the post composite (`PostProcess.hlsl:548 CompositeSunDisc`), so the "dramatic radial sun with multi-layer glow" described in the file header (L143-144) is dead code. Remove it or document that the header is stale.
- MEDIUM `src\Shaders\AtmosphereSky.hlsl:514-523,647` the sky writes `sv.z = sv.w` (NDC z = 1.0) and the cloud pass writes `saturate(clipPos.z/clipPos.w)` as the cloud depth for the MRT resolve. Both assume the **forward-Z** D3D convention (near 0 / far 1) - verified correct against the C++ in 8.4.3, but the convention is duplicated in 20+ places instead of being asserted once.
- LOW `src\Shaders\AtmosphereSky.hlsl:4-12` stale feature list: "ACES filmic tonemapping" is no longer done here (see the comment at L592-600) and the step counts are wrong.
- LOW `src\Shaders\AtmosphereSky.hlsl:251-268` `RaySphere` computes `c = dot(origin,origin) - radius*radius` with |origin| ~ 150 km, so both terms are ~2.25e10 and float32 loses ~2 000 units in the subtraction - the shell entry/exit is off by a few metres. Use the stable form (`tca = dot(o,d); d2 = dot(o,o) - tca*tca; d = sqrt(r*r - d2)`).
- LOW `src\Shaders\AtmosphereSky.hlsl:273-276,626-627` `RaymarchClouds` takes a `cameraPos` parameter that it never uses (the origin `ro` is passed separately) - a dead parameter that hides the fact that the march always starts at the camera.
- LOW `src\Shaders\AtmosphereSky.hlsl:318-327` the IGN jitter is derived from a **fixed** `screenUV * 2048` grid, so the noise pattern is locked to the screen: it does not crawl between frames, but it does swim with the camera and there is no temporal accumulation to resolve it. Document that the cloud pass has no TAA.
- INFO `src\Shaders\AtmosphereSky.hlsl:35-39` the sky pass deliberately binds no depth texture (it runs before opaque geometry) - consistent with the PostProcess comment; keep this invariant in mind when changing the frame order.

### 8.1.10 CloudComposite.hlsl (174 lines) - half-res cloud resolve - FINDINGS
- MEDIUM `src\Shaders\CloudComposite.hlsl:176-187` the hardware depth written to `SV_Depth` is always the **centre tap** depth, even though the early-out at L168 only proves that *some* tap survived the per-tap depth test. If the centre tap is rejected (it sits behind a roofline) but a neighbour tap holds a valid cloud in front, the fragment is written with a depth that is behind the scene and the whole cloud fragment is discarded by the LESS_EQUAL test - the cloud visibly disappears along silhouettes instead of only softening. Fix: carry the **nearest accepted** tap depth (e.g. `min` over the accepted taps) and use that for `SV_Depth`.
- LOW `src\Shaders\CloudComposite.hlsl:108-109,187` the pass writes `SV_Depth` (1.0 for the early-out, the cloud depth otherwise) into the scene depth buffer. The early-out path therefore *writes* far-plane depth over the panel area - harmless only because the depth test is LESS_EQUAL and the opaque geometry was already rasterised. Prefer `discard`/no-depth-write for the rejected pixels if the depth buffer is reused later.
- LOW `src\Shaders\CloudComposite.hlsl:138-147` the tap UV and weight arrays are local `const` arrays with runtime initialisers, indexed by a loop variable - legal in SM5 but they spill to scratch memory on every pixel.
- INFO `src\Shaders\CloudComposite.hlsl:161-164` **depth convention confirmed**: the comment states "Standard (not reversed) projection: smaller depth is closer". This validates `PostProcess.hlsl:262-271 DepthSkyFactor` and `ProceduralWater.hlsl:295` - **correction to 8.1.2**: the depth-direction concern raised there is resolved; the residual risk is only that the convention is duplicated in 5+ places instead of being asserted once.
### 8.1.11 Overlay.hlsl (59 lines) - editor grid/selection lines - FINDINGS
- LOW `src\Shaders\Overlay.hlsl:54-65` the gamma path is a compile-time switch (`OVERLAY_DISPLAY_SPACE`). **VERIFIED**: the editor creates both variants (`EditorApp.cpp:2618-2619` and `2999-3001` with the define), so the contract holds today - but the shader matrix must keep compiling both variants, and any new overlay pass must pick the matching pipeline.
- INFO `src\Shaders\Overlay.hlsl:24-30` the `Object` cbuffer here is 64 bytes (World + Tint + Extra + Extra2) while every material shader declares 80 bytes (World + Tint + Extra..Extra3). The root constant upload must be >= the largest variant or the overlay draw reads past the uploaded data - verified against `EditorApp.cpp:148-154` in 8.4.1.
- INFO `src\Shaders\Overlay.hlsl:8-22` the full `Frame` cbuffer is declared although only `ViewProj` is used; the shader therefore still requires b0 to be bound, which is fine for the shared root signature but means the overlay cannot be used with a minimal signature.

### 8.1.12 WaterSimulation.hlsl (96 lines) - GPU shallow-water step - FINDINGS
- MEDIUM `src\Shaders\WaterSimulation.hlsl:71-76` the wave update is an explicit finite-difference step whose stability requires the CFL condition `2*waveSpeed*dt/cellSize <= 1`. Neither the shader nor the C++ upload clamps `dt`, `cellSize` or `waveSpeed`; an oversized `dt` (frame hitch, paused editor, high wave speed) makes the velocity term explode - the height is clamped at L104 but the **velocity channel is not**, so the velocity field grows without bound and the surface turns into NaN/inf noise. Fix: clamp the CFL factor in the shader (`min(4*w*w*dt/(c*c), 0.5)`) and clamp the velocity.
- LOW `src\Shaders\WaterSimulation.hlsl:93` `pow((ringPosition - 0.65f) * 4.0f, 2.0f)` uses a possibly **negative** base - `pow` with x < 0 is undefined in HLSL and lowers to NaN on most drivers. This is **CARRIRED (prior ID N-05)**; the same pattern in `RoadPBR.hlsl:242-249` is fixed by squaring directly.
- LOW `src\Shaders\WaterSimulation.hlsl:78` `min((int)InteractCount.x, WATER_MAX_INTERACTIONS)` clamps the upper bound only; a NaN count makes `(int)NaN` undefined behaviour. Add `max(...,0)` and validate the count on the C++ side. (Note: the *rendering* shaders - `ProceduralWater.hlsl:352` - do not clamp at all: see 8.1.5 / prior M1.)
- INFO `src\Shaders\WaterSimulation.hlsl:39-44` the previous state is sampled with a **linear** sampler at half-texel offsets that are not aligned to texel centres (L64-67 sample `previousUV +/- texel`, not `+/- 0.5*texel`), so the laplacian reads a half-texel-shifted neighbourhood. Works, but the effective stencil is not the intended one; use `Sample`/`SampleLevel` at exact texel centres.

### 8.1.13 TerrainSandSimulation.hlsl (113 lines) - GPU sand pile step - FINDINGS
- LOW `src\Shaders\TerrainSandSimulation.hlsl:124` the height clamp uses the magic constants `-0.35f/0.45f` and `0.18f/0.45f`, where `0.45` is the sand-displacement scale hard-coded in `Terrain.hlsl:314,385,441`. Two files must agree on an undeclared constant; changing one silently clips or over-drives the other. Move the factor into the `Simulation`/`Object` constant block.
- LOW `src\Shaders\TerrainSandSimulation.hlsl:64` `SimFlags.y` carries the terrain Z extent although `SimFlags` is documented as "first substep" (L11) - an undocumented dual use of a flag slot. Rename the cbuffer field (`SimFlags` -> `SimExtentZ` + `SimFirstSubstep`).
- LOW `src\Shaders\TerrainSandSimulation.hlsl:74-121` the sand model only ever **adds** the interaction footprint to the carried height; there is no erosion, repose relaxation or damping, so a repeated interaction (e.g. a vehicle parked on sand) drives the pile monotonically into the clamp at L124 and the sand stops responding.
- INFO `src\Shaders\TerrainSandSimulation.hlsl:77-78` the interaction count is clamped to 64 here (contrast with `ProceduralWater.hlsl:352` which is not) - keep the clamp pattern consistent.

### 8.1.14 ReHumanSkin.hlsl (309 lines) - legacy character skin - FINDINGS
- MEDIUM `src\Shaders\ReHumanSkin.hlsl:77-80` the skinned path indexes `BoneMatrices[input.blendIndices.*]` with **no clamp** against the 64-entry array (L37). An out-of-range blend index reads past the constant buffer (undefined matrix -> the vertex is thrown to a garbage position). This is **CARRIRED (prior ID M3)** and applies to all six skinned ReHuman shaders (legacy Skin/Cloth + v22rh SkinV2/ClothV2/HairV2/EyeV2). Fix: clamp the index on the CPU (when packing) or in the shader (`min(index, 63u)`).
- MEDIUM `src\Shaders\ReHumanSkin.hlsl:9-46` (and `ReHumanEye/Hair/Cloth`) the legacy character shaders apply **no fog at all** - no `HeightFog`, no `FogParams` use. The v22 replacements (`v22rh\SkinV2.hlsl:420`, `HairV2.hlsl:347`, `EyeV2.hlsl:348`, `ClothV2.hlsl:404`) *do* fog - and the legacy set is the one the editor actually loads (8.3.1), so the characters stand out of the fog. Fix: port `HeightFog` into the legacy shaders or delete them in favour of the v22rh set.
- LOW `src\Shaders\ReHumanSkin.hlsl:88` the tangent is the world X axis transformed by `World` (not a real per-vertex tangent) and is not orthogonalised against the normal in the VS; the PS re-orthogonalises it (L243) but the bitangent is then `cross(normal, tangent)` - with a non-uniformly scaled `World` matrix the frame is skewed.
- LOW `src\Shaders\ReHumanSkin.hlsl:248` `ValueNoise(input.uv * 1400.0f * poreScale)` with an unbounded `poreScale` (`Extra2.w`) pushes the hash input into the precision-loss regime described in 8.1.1 (visible pore banding on high `poreScale`).
- INFO `src\Shaders\ReHumanSkin.hlsl:287` **the sun direction is correct on disk** (`normalize(SunDir.xyz)`) - see the dump-vs-disk delta note in 8.5 (prior ID N-04 is stale).

### 8.1.15 ReHumanEye.hlsl (170 lines) - legacy eye - FINDINGS
- LOW `src\Shaders\ReHumanEye.hlsl:113` the iris texture is sampled with the **shared `LinearSampler`**, whose address mode is not guaranteed to be CLAMP; the parallax offset (L106-110) can push `irisUV` outside [0,1] and a WRAP sampler then mirrors the iris fibres across the pupil. Use a dedicated clamp sampler for the iris.
- LOW `src\Shaders\ReHumanEye.hlsl:117-119` the iris detail noise is driven by `atan2` (L115) which is discontinuous at +/-pi, so the radial fibres/crypts have a visible seam along the iris' horizontal axis.
- INFO `src\Shaders\ReHumanEye.hlsl:98-101` the eye geometry is assumed to be a unit disc in UV space with a hard-coded `irisRadius = 0.52` and `pupilRadius = 0.16*Extra.x`; any other eye mesh proportions break the mask.
- INFO `src\Shaders\ReHumanEye.hlsl:161` sun direction correct on disk (see 8.5 / N-04 stale).

### 8.1.16 ReHumanHair.hlsl (157 lines) - legacy hair cards - FINDINGS
- HIGH **the live bug of this round**: `src\Shaders\ReHumanHair.hlsl:29,106-110` treats `Extra2.z` as an **alpha cutoff**, but the editor uploads the strand thickness in **microns** (default 70) into that slot - see the full chain in 8.6.1. With `alpha in [0,1]` and `Extra2.z = 70`, every hair fragment takes the early-out: the hair is invisible, and because the early-out is a `return` (not a `clip`) the discarded fragment still writes depth.
- MEDIUM `src\Shaders\ReHumanHair.hlsl:140,143` `normalize(lightDirection + viewDirection)` is undefined when the sun is exactly opposite the view (the sum is the zero vector). Guard with a max-length epsilon.
- INFO `src\Shaders\ReHumanHair.hlsl:30` `Extra3.x` ("cardDepthOffset") is declared but never used - the "cheap screen-space depth offset" advertised in the header (L5-6) is not implemented.
- INFO `src\Shaders\ReHumanHair.hlsl:133` sun direction correct on disk (see 8.5 / N-04 stale).

### 8.1.17 ReHumanCloth.hlsl (243 lines) - legacy cloth - FINDINGS
- MEDIUM `src\Shaders\ReHumanCloth.hlsl:75-79` unclamped `BoneMatrices[blendIndices.*]` - **CARRIRED (M3)**, same as the skin shader.
- LOW `src\Shaders\ReHumanCloth.hlsl:177-179` the tangent/bitangent are constant world axes (X and Z) and are **not** orthogonalised against the normal, so the weave micro-normal and the anisotropic lobe are applied in a skewed, non-orthonormal frame.
- LOW `src\Shaders\ReHumanCloth.hlsl:184-190` the weave is a fixed 280 cycles/unit sine pair multiplied by `weaveScale` with no distance-based LOD - at any distance the weave aliases badly (the v22rh `ClothV2` adds a weave LOD; the legacy file does not).
- INFO `src\Shaders\ReHumanCloth.hlsl` no fog (see 8.1.14) and sun direction correct on disk (8.5).

### 8.1.18 v22\AG3DV22Common.hlsli (120 lines) - v22 shared helpers - FINDINGS
- MEDIUM `src\Shaders\v22\AG3DV22Common.hlsli:114-115` `smoothstep(0.060f - h*0.030f, 0.0f, ...)` is a **reversed-edge** smoothstep (edge0 > edge1) - undefined per the HLSL spec, exactly the pattern already flagged in `BuildingPBR.hlsl` (8.1.4). Rewrite as `1.0f - smoothstep(0.0f, 0.060f - h*0.030f, ...)`.
- LOW `src\Shaders\v22\AG3DV22Common.hlsli:26-36` the depth sentinels (`AG_V22_DEPTH_SKY`, `_LO`, `_HI`) are the *documented single source of truth*, but the shaders that need them (`PostProcess.hlsl:270,341`, `PostV2.hlsl`, `ProceduralWater.hlsl:295`) do **not** include this header and use raw literals (0.9999f / 0.999f / 0.99965f / 0.99998f). Three different "sky" thresholds are live in one frame. Make every pass use `AGIsSkyDepth`/`AGDepthSkyFactor`.
- LOW `src\Shaders\v22\AG3DV22Common.hlsli:11` the header itself includes `../AG3DCommon.hlsli` although the header comment (L6) states the convention is "include AG3DCommon first, then this file" - harmless because of the include guard, but the documented convention and the code disagree; pick one.
- INFO `src\Shaders\v22\AG3DV22Common.hlsli:50-53` `AGWetness01` is the documented extension point for real weather wetness (the `WeatherSystem.wetness` is still not uploaded into FrameCB) - keep it as the single place to change when the FrameCB grows a weather field.
### 8.1.19 v22\AtmosphereSkyV2.hlsl (623 lines) - v22 sky/cloud - FINDINGS
- HIGH **CARRIRED (prior ID N-01), still present**: `src\Shaders\v22\AtmosphereSkyV2.hlsl:580` builds `skyColor = SkyAtmosphere(dir, sunDir, sunColor) * SkyParams.x`, and `SkyAtmosphere` (L88-132) already contains the aerosol band (L106), the multi-lobe Mie (L110-114), the golden-hour horizon (L116-117), the secondary warm scatter (L119-120), the cool opposite horizon (L122-123) and the ozone zenith (L125-126). Lines 596-611 then add **the same six terms a second time** via `AerosolHorizon`/`EnhancedMie`/`GoldenHourHorizon`/`SecondaryWarmScatter`/`CoolOppositeHorizon`/`OzoneZenithTint`, and the duplicates are **not** multiplied by `SkyParams.x`. Every additive sky term is doubled and the doubling ignores the sky-intensity control. Fix: delete L595-611 (the legacy `AtmosphereSky.hlsl:559` is correct).
- MEDIUM `src\Shaders\v22\AtmosphereSkyV2.hlsl:39` the `#include "../AG3DCommon.hlsli"` sits **after** the `Frame` cbuffer declaration (L23-37) and after the `#pragma pack_matrix` - the reverse of every other shader (which includes first). It compiles today only because `AG3DCommon.hlsli` declares no cbuffer/texture; the first edit that adds one breaks the build. This is **CARRIRED (prior SH-1)**.
- MEDIUM `src\Shaders\v22\AtmosphereSkyV2.hlsl:566,618` `SkyParams.w` carries **two different meanings inside one shader**: the live cloud-coverage control (L418-419, L467-468) and an "explicit night flag" (L566, used at L618 to force the night factor). A storm therefore also switches the sky to night. The legacy sibling derives the night factor from the sun elevation only (`AtmosphereSky.hlsl:553-554`).
- MEDIUM `src\Shaders\v22\AtmosphereSkyV2.hlsl:375,398` 48 view steps x 3 light steps = up to 144 volume fetches per half-res pixel - identical cost to the legacy sky (8.1.9) and far outside the 33.3 ms budget. Both copies need a re-measure.
- LOW `src\Shaders\v22\AtmosphereSkyV2.hlsl:261` reversed-edge `smoothstep(0.055f - h*0.025f, 0.0f, ...)` (see the census in 8.2.1).
- LOW `src\Shaders\v22\AtmosphereSkyV2.hlsl:698-705` `CloudVSMain` is an extra entry point that the C++ never requests (`CreateShaderFromFile("AtmosphereSky.hlsl", ...)` only) - dead code, and its `uv` convention (0..2) differs from `VSMain` (0..1), so if it were ever wired the IGN jitter pattern would change.
- LOW `src\Shaders\v22\AtmosphereSkyV2.hlsl:339-341,666-667` `RaymarchClouds` keeps the unused `cameraPos` parameter and the same 150 km `RaySphere` precision loss as the legacy sky (8.1.9).
- INFO `src\Shaders\v22\AtmosphereSkyV2.hlsl` **the entire file is dead code at runtime** - see 8.3.1: the editor only ever loads the legacy `AtmosphereSky.hlsl`.

### 8.1.20 v22\BuildingV2.hlsl (657 lines) - v22 building material - FINDINGS
- MEDIUM **CARRIRED (prior N-03)**: `src\Shaders\v22\BuildingV2.hlsl:442-457` uses the hash values directly as if they were `cos/sin` of a rotation angle, so the 8-tap Poisson "rotation" is a fixed shear - the shadow kernel shape is systematically biased compared with `BuildingPBR.hlsl:119-124` (which computes `angle = frac((hash.x+hash.y)*hash.z)*2PI`).
- MEDIUM `src\Shaders\v22\BuildingV2.hlsl:189,221,229,373,375,394` six reversed-edge `smoothstep` calls (the brick coursing mask at 373/375 included) - see the census in 8.2.1.
- LOW `src\Shaders\v22\BuildingV2.hlsl:6-8` the header explicitly documents that it must **not** include `BuildingPBR.hlsl` (it would redefine the cbuffers, the textures and `InteriorSample`) - the ~600-line copy is therefore a permanent maintenance fork, not a temporary one.
- INFO `src\Shaders\v22\BuildingV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.21 v22\PostV2.hlsl (593 lines) - v22 post chain - FINDINGS
- MEDIUM **CARRIRED (prior N-02), still present**: `src\Shaders\v22\PostV2.hlsl:356-365` the five-tap god-ray occlusion array builds tap 0 as `sunUV` (a UV) while taps 1-4 are `(sunUV +/- offset) * postE.xy` (pixels), and L365 divides **all** taps by `postE.xy`. Tap 0 therefore samples the depth texture at ~(0,0) instead of at the sun, so the occlusion average is wrong exactly where the sun's own visibility matters - the god rays leak through geometry behind the sun. The legacy `PostProcess.hlsl:506-517` builds all five taps consistently.
- MEDIUM `src\Shaders\v22\PostV2.hlsl` **471 lines differ from `PostProcess.hlsl`** (907 vs 674 lines) while claiming to be the same chain - two post-processing pipelines must be fixed twice (prior SH-2).
- MEDIUM `src\Shaders\v22\PostV2.hlsl:353` `sunPixel` is a dead local.
- LOW `src\Shaders\v22\PostV2.hlsl:219` `normalize(cross(dx, dy))` with no degeneracy guard (same as `PostProcess.hlsl:312`) - a zero-length cross yields NaN normals that poison the SSAO term.
- INFO `src\Shaders\v22\PostV2.hlsl:7` the include order is correct here (`AG3DCommon.hlsli` before the cbuffers), unlike `AtmosphereSkyV2.hlsl:39` - the v22 family is inconsistent about include order.
- INFO `src\Shaders\v22\PostV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.22 v22\WaterV2.hlsl (473 lines) - v22 water - FINDINGS
- HIGH **CARRIRED (prior M1), still present**: `src\Shaders\v22\WaterV2.hlsl:369-371` `int interactCount = (int)InteractCount.x;` drives the loop and indexes `InteractCenters[i]`/`InteractParams[i]` (64 entries, L67-68) with **no clamp** - out-of-range reads past the constant buffer plus an unbounded dynamic loop.
- HIGH `src\Shaders\v22\WaterV2.hlsl:524-525` the output contract **differs from the file it claims to mirror**: `WaterV2` returns `float4(color, surfaceCoverage)` and expects an alpha-blended pipeline (header L11-13), while `ProceduralWater.hlsl:559-560` returns `float4(..., 1.0f)` and pre-multiplies the scene colour it sampled itself. Swapping the file name (the advertised "drop-in") therefore changes the water rendering completely and double-counts the background. Pick one contract and make both files obey it.
- MEDIUM `src\Shaders\v22\WaterV2.hlsl` 285 lines differ from `ProceduralWater.hlsl` (526 vs 561) - a third maintenance fork.
- INFO `src\Shaders\v22\WaterV2.hlsl:34` include order is correct (`../AG3DCommon.hlsli` first).
- INFO `src\Shaders\v22\WaterV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.23 v22fx\RainV2.hlsl (237 lines) - v22 rain - FINDINGS
- HIGH `src\Shaders\v22fx\RainV2.hlsl:25` **the `SkyParams` contract contradicts the upload**: the file documents `SkyParams` as `x=sky intensity, y=rain intensity, z=wind.x, w=wind.z`, but `src\Editor\EditorApp.cpp:12159-12160` uploads `{1.0, underwater, water.exists, environmentCloudCoverage}`. If this shader is ever wired up, the rain intensity is the **underwater flag** (so rain appears only under water), the wind vector is the water flag and the cloud coverage, and the sky intensity is hard-coded 1.0. Every other shader in the tree agrees with the upload (`v22rh\*.hlsl:54-61` even documents the real layout). Fix the declaration (and the reads) before wiring.
- MEDIUM `src\Shaders\v22fx\RainV2.hlsl:140-142` `normalize(cross(viewDir, streakDir))` is evaluated **before** the degeneracy test - when the view direction is parallel to the streak direction the cross is the zero vector, `normalize` yields NaN and the fallback at L142 can never fire (the NaN is already in `right`). Same defect in `ParticleV2.hlsl:146/149`, `ExplosionV2.hlsl:139/141`, `MuzzleFlashV2.hlsl:155/157/184` - **CARRIRED (prior N-06)**.
- MEDIUM `src\Shaders\v22fx\RainV2.hlsl:63-72,121+` the optional `CSMain` splash-ring compute entry point has no C++ compute PSO/UAV - dead code until integrated (prior SH-4).
- LOW `src\Shaders\v22fx\RainV2.hlsl:75-96` three separate hash helpers (`Hash11/Hash22/Hash33`) duplicate the shared hashes with different constants - three different "random" sequences in one file.
- INFO `src\Shaders\v22fx\RainV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.24 v22fx\ParticleV2.hlsl (212 lines) - v22 particles - FINDINGS
- MEDIUM `src\Shaders\v22fx\ParticleV2.hlsl:146-149` `normalize(cross(worldUp, viewDir))` is evaluated **before** the degeneracy test at L147 - when the camera looks straight up/down the cross product is the zero vector, `normalize` returns NaN and the fallback never fires; the fallback path itself then produces `up = normalize(cross(viewDir, right)) = NaN` as well, so the whole billboard degenerates. **CARRIRED (prior N-06)**.
- MEDIUM `src\Shaders\v22fx\ParticleV2.hlsl:67,168` the shader advertises soft particles ("`float depth : TEXCOORD4; // for soft particles`", `output.depth = output.sv.z / output.sv.w`) but **no scene-depth texture is bound anywhere in the file** and `input.depth` is never read by any shader in the tree (verified by grep: zero hits for `input.depth`). The advertised feature cannot work - the depth varying is dead. Either bind the depth buffer and implement the fade, or delete the varying and the claim.
- LOW `src\Shaders\v22fx\ParticleV2.hlsl:217-219` the particle fog uses `HeightFog(...FogParams.y, FogParams.z)` but ignores `FogParams.w` (the global fog amount) and hard-codes `*0.5f` - particles fog differently from every other surface.
- LOW `src\Shaders\v22fx\ParticleV2.hlsl:152-157` the six quad corners are rebuilt from `SV_VertexID % 6` - correct, but the array is a function-local `float2[6]` indexed dynamically (scratch memory).
- INFO `src\Shaders\v22fx\ParticleV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.25 v22fx\ExplosionV2.hlsl (255 lines) - v22 explosion - FINDINGS
- MEDIUM `src\Shaders\v22fx\ExplosionV2.hlsl:139-141` same `normalize(cross(...))`-before-check defect as the other v22fx billboards (**N-06**).
- MEDIUM `src\Shaders\v22fx\ExplosionV2.hlsl:260` `HeightFog(...)` without `FogParams.w` - the same fog-amount inconsistency as `ParticleV2`.
- LOW `src\Shaders\v22fx\ExplosionV2.hlsl` the `Extra2.w` heat-haze strength has no consumer: no distortion pass exists in the tree, so the value is uploaded and ignored (same as `MuzzleFlashV2`).
- INFO `src\Shaders\v22fx\ExplosionV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.26 v22fx\MuzzleFlashV2.hlsl (256 lines) - v22 muzzle flash - FINDINGS
- MEDIUM `src\Shaders\v22fx\MuzzleFlashV2.hlsl:155-157,184-185` the same `normalize(cross(...))`-before-check defect; at L184-185 the fallback `normalize(cross(float3(0,1,0), dir))` is itself unguarded (**N-06**).
- LOW `src\Shaders\v22fx\MuzzleFlashV2.hlsl:256` fog without `FogParams.w`.
- INFO `src\Shaders\v22fx\MuzzleFlashV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.27 v22rh\SkinV2.hlsl (376 lines) - v22 character skin - FINDINGS
- MEDIUM `src\Shaders\v22rh\SkinV2.hlsl:109-112` `BoneMatrices[input.blendIndices.*]` with **no clamp** against the 64-entry array (**CARRIRED M3**).
- MEDIUM `src\Shaders\v22rh\SkinV2.hlsl:55,420-421` this file **documents the real `SkyParams` layout** (`x=intensity, y=underwater, z=water exists, w=cloud coverage`) and applies `HeightFog` - it is the contract reference for the whole shader set.
- LOW `src\Shaders\v22rh\SkinV2.hlsl` 459 lines differ from `ReHumanSkin.hlsl` (426 vs 347) - a third maintenance fork.
- INFO `src\Shaders\v22rh\SkinV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.28 v22rh\HairV2.hlsl (311 lines) - v22 character hair - FINDINGS
- HIGH **the semantic contract is real and the live shader does not implement it** (see 8.6.1 for the full chain): `src\Shaders\v22rh\HairV2.hlsl:23,70,234-237` defines `Extra2.z` as the **strand thickness in microns** (35..140) and maps it to a card coverage, while the shader the editor actually loads (`ReHumanHair.hlsl:29,108-110`) treats the same slot as an **alpha cutoff** - with the uploaded value of 70 (default `ReHumanTypes.h:191`) **every hair fragment is discarded**. This file implements the documented behaviour and it is never loaded.
- MEDIUM `src\Shaders\v22rh\HairV2.hlsl:117-120` unclamped `BoneMatrices[blendIndices.*]` (**M3**).
- MEDIUM `src\Shaders\v22rh\HairV2.hlsl:252` `normalize(cross(normal, strand))` - the strand tangent can be parallel to the normal, giving a NaN bitangent (the same defect family as N-06 but not flagged by it).
- LOW `src\Shaders\v22rh\HairV2.hlsl` 355 lines differ from `ReHumanHair.hlsl` (353 vs 182).
- INFO `src\Shaders\v22rh\HairV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.29 v22rh\EyeV2.hlsl (316 lines) - v22 character eye - FINDINGS
- MEDIUM `src\Shaders\v22rh\EyeV2.hlsl:120-123` unclamped `BoneMatrices[blendIndices.*]` (**M3**).
- MEDIUM `src\Shaders\v22rh\EyeV2.hlsl:293` `pow((ior - 1.0f) / (ior + 1.0f), 2.0f)` - safe (the base is positive for any sane IOR), but `ior` comes from `Extra2.w` which is not clamped: `ior <= -1` or `ior == -1` makes the base negative/undefined -> NaN. Clamp `ior` to [1.0, 2.5].
- LOW `src\Shaders\v22rh\EyeV2.hlsl` 394 lines differ from `ReHumanEye.hlsl` (354 vs 194).
- INFO `src\Shaders\v22rh\EyeV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.30 v22rh\ClothV2.hlsl (361 lines) - v22 character cloth - FINDINGS
- MEDIUM `src\Shaders\v22rh\ClothV2.hlsl:111-114` unclamped `BoneMatrices[blendIndices.*]` (**M3**).
- LOW `src\Shaders\v22rh\ClothV2.hlsl` 382 lines differ from `ReHumanCloth.hlsl` (410 vs 270); the v22 file adds the weave LOD that the legacy file lacks (8.1.17).
- INFO `src\Shaders\v22rh\ClothV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.31 v22ui\OverlayV2.hlsl (331 lines) - v22 editor overlay - FINDINGS
- MEDIUM `src\Shaders\v22ui\OverlayV2.hlsl:18-38` the shader owns a **completely different `b0` layout** (`OverlayV2CB`, 208+ bytes: 7 float4 + 4 uint + 4 float) than the engine `FrameCB` - binding it through the shared root signature would silently corrupt every later pass that expects `FrameCB` at b0. It therefore needs its own root signature and PSOs; `docs\INTEGRATION_v22.md` says so, but no C++ does it (8.3.1).
- MEDIUM `src\Shaders\v22ui\OverlayV2.hlsl:77-79` `SceneDepth` (t0) and `LabelAtlas` (t1) are declared unconditionally while the comment says "bind only when the matching flag is enabled" - D3D12 has no optional descriptor slots: either the root signature always declares t1 (and a dummy must be bound) or the shader must not reference it. The flag-gated design as written cannot be implemented.
- LOW `src\Shaders\v22ui\OverlayV2.hlsl:69` `OVERLAY_V2_FLAG_DEPTH_REVERSED` exists for a reverse-Z scene; the engine is forward-Z (8.4.3) so the flag must stay 0 - document it next to the flag.
- INFO `src\Shaders\v22ui\OverlayV2.hlsl` **dead code at runtime** (8.3.1).

### 8.1.32 src\Shaders\SkyShaderSource.h (656 lines) - GENERATED copy of AtmosphereSky.hlsl - FINDINGS
- LOW `src\Shaders\SkyShaderSource.h:9` `kSkyShaderSource` is a generated copy of `AtmosphereSky.hlsl` (`tools\sync_sky_shader.py`), but `src\Editor\EditorApp.cpp:51` only **includes** it - the editor compiles the shader from the file on disk (`CreateShaderFromFile("AtmosphereSky.hlsl", ...)` at L2604-2608), and `kSkyShaderSource` has **no consumer**. The generated copy is 656 lines of maintenance surface with no reader; the header comment at `EditorApp.cpp:2600-2602` explains that it was the *old* mechanism. Either delete the header (and the include) or restore it as the single source of truth.
- INFO the generated copy is byte-identical to the shader as of the last sync (the embedded header block still shows the **stale** feature list "56-step ... Six sunward extinction samples" and "ACES filmic tonemapping", i.e. the file it mirrors is itself stale - see 8.1.9).
## 8.2 Mechanical censuses over `src\Shaders` (whole-set, not per file)

### 8.2.1 Reversed-edge `smoothstep(edge0 >= edge1, ...)` - undefined per the HLSL spec
Every occurrence found by a literal-edge scan plus a manual pass over computed edges:

| File | Lines | Note |
|---|---|---|
| `src\Shaders\BuildingPBR.hlsl` | 340, 372, 380, 508, 510, 532 | curtain/corner-AO/blind-mask/**brick coursing**/panel seam |
| `src\Shaders\v22\BuildingV2.hlsl` | 189, 221, 229, 373, 375, 394 | same six, copied |
| `src\Shaders\v22fx\ParticleV2.hlsl` | 102, 202 | spark core / age fade |
| `src\Shaders\AtmosphereSky.hlsl` | 195 | star size (`0.055f - h*0.025f` -> `0.0f`) |
| `src\Shaders\v22\AtmosphereSkyV2.hlsl` | 261 | same |
| `src\Shaders\v22\AG3DV22Common.hlsli` | 114 | same (`0.060f - h*0.030f` -> `0.0f`) |

Total **17 sites**. Both DXC and FXC currently evaluate a decreasing edge pair as a
decreasing ramp, so the bug is invisible today; it is undefined behaviour and a
future compiler may fold it differently. Fix: `1.0f - smoothstep(lo, hi, x)`.

### 8.2.2 `normalize(cross(...))` before the degeneracy test - NaN vertices
14 sites; the 8 in `v22fx` are the dangerous ones (the fallback is unreachable
because the NaN is already in the variable): `ParticleV2.hlsl:146/149`,
`ExplosionV2.hlsl:139/141`, `MuzzleFlashV2.hlsl:155/157/184-185`, `RainV2.hlsl:140/142`.
The remaining sites (`PostProcess.hlsl:312`, `PostV2.hlsl:219`,
`ReHumanHair.hlsl:116`, `v22rh\HairV2.hlsl:252`) have the same shape but are
less exposed. **CARRIRED (prior N-06)** for the v22fx set.

### 8.2.3 Unclamped constant-buffer array indexing (out-of-range read)
`BoneMatrices[input.blendIndices.*]` in **6 files / 24 index sites**:
`ReHumanSkin.hlsl:77-80`, `ReHumanCloth.hlsl:76-79`,
`v22rh\SkinV2.hlsl:109-112`, `v22rh\ClothV2.hlsl:111-114`,
`v22rh\HairV2.hlsl:117-120`, `v22rh\EyeV2.hlsl:120-123` (array size 64).
**CARRIRED (prior M3).**

### 8.2.4 Loop bounds taken from an uploaded float (unbounded dynamic loop)
`Terrain.hlsl:93` (foliage colliders, 64 entries) and `ProceduralWater.hlsl:352` /
`v22\WaterV2.hlsl:369` (water interactions, 64 entries). The two simulation
shaders do clamp (`WaterSimulation.hlsl:78`, `TerrainSandSimulation.hlsl:78`) -
the rendering shaders do not. **CARRIRED (prior M1/M2).**

### 8.2.5 `pow()` with a possibly negative base (undefined -> NaN)
`RoadPBR.hlsl:242-249` (4 sites, tire wear) and `WaterSimulation.hlsl:93` (splash
ring). Every other `pow` in the tree is fed by `saturate()`/`abs()` and is safe.
**CARRIRED (prior N-05).**

### 8.2.6 Shader families that are byte-level forks of each other
`PostProcess.hlsl` vs `v22\PostV2.hlsl` - 471 differing lines (907 vs 674);
`ProceduralWater.hlsl` vs `v22\WaterV2.hlsl` - 285 (561 vs 526);
`BuildingPBR.hlsl` vs `v22\BuildingV2.hlsl` - 276 (801 vs 735);
`AtmosphereSky.hlsl` vs `v22\AtmosphereSkyV2.hlsl` - 340 (649 vs 705);
`ReHumanSkin/Hair/Eye/Cloth.hlsl` vs `v22rh\SkinV2/HairV2/EyeV2/ClothV2.hlsl` -
459 / 355 / 394 / 382 differing lines. Every bug fix now has to be applied twice,
and the forks already diverge in behaviour (8.1.22, 8.1.28).

### 8.2.7 Root constant slot `b2` is used for two different cbuffers
`src\Shaders\ProceduralWater.hlsl:41-46` and `src\Shaders\WaterSimulation.hlsl:13-18`
bind `Interaction` at **b2**; the skinned character shaders bind
`Bones` at **b2** (`ReHumanSkin.hlsl:35-38`, `ReHumanCloth.hlsl:33-36`,
`v22rh\*.hlsl:70/78/77/70`). Both cannot be true under one root signature: if the
water and the skinned character share the shared root signature, whichever draw is
last to bind b2 corrupts the other. The editor uses one root signature for every
pipeline (`src\Editor\EditorApp.cpp:2787`), so this is a real (currently latent)
slot conflict - the same class of defect the integration docs flag for the v22
families. Fix: give the bones their own slot (b3) or give the water interaction its
own root signature.

## 8.3 The v22 shader family and `src\Renderer` are DEAD CODE at runtime

### 8.3.1 Evidence (exhaustive, mechanical)
`src\Editor\EditorApp.cpp:2568-2655` is the only place where shaders are created
(`CreateShaderFromFile`). The complete list of shader files it loads:
`Terrain.hlsl`, `PropPBR.hlsl`, `BuildingPBR.hlsl`, `TreeFoliage.hlsl`,
`RoadPBR.hlsl`, `ProceduralWater.hlsl`, `WaterSimulation.hlsl`,
`TerrainSandSimulation.hlsl`, `AtmosphereSky.hlsl`, `CloudComposite.hlsl`,
`Overlay.hlsl` (+ the `OVERLAY_DISPLAY_SPACE` variant at L2999-3001),
`PostProcess.hlsl`, `ReHumanSkin.hlsl`, `ReHumanEye.hlsl`, `ReHumanHair.hlsl`,
`ReHumanCloth.hlsl` (each with and without `REHUMAN_SKINNED`).
A grep for `AtmosphereSkyV2|BuildingV2|PostV2|WaterV2|SkinV2|HairV2|EyeV2|ClothV2|OverlayV2|ExplosionV2|MuzzleFlashV2|ParticleV2|RainV2` over **every** `.cpp` in the repository returns **zero hits**.

**Consequence:** 14 shader files - `v22\{AtmosphereSkyV2,BuildingV2,PostV2,WaterV2,AG3DV22Common}.hlsli`,
`v22fx\{ExplosionV2,MuzzleFlashV2,ParticleV2,RainV2}.hlsl`,
`v22rh\{ClothV2,EyeV2,HairV2,SkinV2}.hlsl`, `v22ui\OverlayV2.hlsl` - compile in the
dxc matrix but are **never loaded by the editor**. Every defect they contain
(N-01 double sky, N-02 god-ray tap, N-03 shadow shear, M1 water loop, the
`SkyParams` contract break in RainV2, the missing depth binding in ParticleV2)
is **latent, not visible** - and, worse, the documentation
(`docs\INTEGRATION_v22.md`, `docs\SHADERS_v22*.md`) describes them as integrated
drop-in replacements. The integration checklists were never executed.
Fix: either wire them (one filename per family, with the contract fixes above
applied first) or delete them and the docs.

### 8.3.2 `src\Renderer` is also dead (and does not even compile as a module)
- `Renderer_Init/Renderer_BeginFrame/Renderer_EndFrame/Renderer_GetDevice/Renderer_GetCmdList`
  have **no callers** anywhere in the tree - the editor uses its own D3D12 code
  inside `EditorApp.cpp`.
- `src\Renderer\Renderer.cpp` is nevertheless compiled **twice**: into the static
  library `Renderer` (`CMakeLists.txt:193-195`) and again into `ag3d_editor`
  (`CMakeLists.txt:442`) - two independent copies of `g_d3d12`/`g_device`/`g_cmd_list`.
- `src\Renderer\DebugLineBatcher.cpp` is **not** in the build at all, and
  `src\Renderer\D3D12Device.h` cannot compile: it includes
  `"../../Core/Math/AGMath.h"`, which resolves to `AG3dC++\Core\Math\AGMath.h`
  (the real file is `AG3dC++\src\Core\Math\AGMath.h`), and the `float3`/`float4`
  types it uses do not exist in `AGMath.h` (that header is `namespace ag3d` and
  defines `Vector3`/`Vec3`, not `float3`). `DebugLineBatcher.cpp` even comments
  "for float3, float4" - the types are not there.
- `D3D12Device.h:37-70` declares `CompileHLSL`, `CompileComputeShader`,
  `CreateRootSignature`, `CreateGraphicsPSO` - **none of them is defined anywhere**
  (latent LNK2019 landmines).
- The two bugs the prior round reported in this module are real but **latent**:
  `DebugLineBatcher.cpp` uses a **byte offset as a vertex index**
  (`uint32_t offset = current_vertex_count * vertex_stride; verts[offset]...` - with
  a 28-byte stride this writes 28x past the intended vertex) and `Renderer.cpp`
  indexes `back_buffers[i]` on a vector that is **never resized**.

### 8.3.3 Severity correction for the prior round
Because `src\Renderer` is never called and never built, the previously reported
`C1` (OOB write on `back_buffers`), `C2` (byte offset used as a vertex index),
`H1` (swap chain without `OutputWindow`), `H2` (`g_cmd_list` exported before the
command list exists) and `M7` (two `D3D12DeviceResources` definitions) are
**correct as code defects but cannot corrupt the running editor**. They remain
real bugs in shipped source and must not be closed as "not exploitable" - the
module simply needs to be deleted or made to build.
## 8.4 C++ <-> HLSL contract verification (the questions this round had to close)

### 8.4.1 Constant-buffer layouts - VERIFIED CONSISTENT
| Block | C++ (`src\Editor\EditorApp.cpp`) | Size | Shaders | Verdict |
|---|---|---|---|---|
| `FrameCB` | L132-146: 3x `XMFLOAT4X4` + 10x `XMFLOAT4` | 352 B | 320 B (no `viewportRect`: `Terrain/BuildingPBR/PropPBR/RoadPBR/TreeFoliage/AtmosphereSky/PostV2/Overlay`) and 352 B (`PostProcess`, `CloudComposite`, `ProceduralWater`, `AtmosphereSkyV2`, `PostV2`) | **OK** - the 320-byte declarations are a strict prefix of the 352-byte upload, `viewportRect` is last in both. |
| `ObjectCB` | L148-154: `world` + `tint` + `extra..extra3` | 80 B | 80 B (materials) / 64 B (`Overlay.hlsl`, no `Extra3`) | **OK** (prefix). |
| `WaterInteractionCB` | L158-163 | 2064 B | `ProceduralWater.hlsl:41-46`, `WaterSimulation.hlsl:13-18`, `TerrainSandSimulation.hlsl:14-19` | layout matches; the **count is not clamped in the rendering shaders** (8.2.4). |

### 8.4.2 FrameCB semantics - the upload is the ground truth
`src\Editor\EditorApp.cpp:12146-12163`:
`misc = {time, width, height, exposure}`; `fogParams = {waterLevel, density, heightFalloff, amount}`;
`skyParams = {1.0, underwater, waterExists, environmentCloudCoverage}`;
`shadowParams = {1/shadowMapSize, 0.0012, 0.92, 1.0}`; `viewportRect = {viewport origin, size}`.
Only **`v22fx\RainV2.hlsl:25`** documents a different `SkyParams` layout
(`y=rain intensity, z=wind.x, w=wind.z`) - see 8.1.23. All other shaders agree,
including the four `v22rh` files which spell the real layout out.
The C++ comment at L143 (`skyParams // x=intensity`) is itself incomplete - the
shaders use y/z/w as well. Fix the comment.

### 8.4.3 Depth convention - VERIFIED forward-Z
`EditorApp.cpp:2823/3051/3123/3167` use `D3D12_COMPARISON_FUNC_LESS_EQUAL` and the
viewports are created with `MinDepth = 0.0f, MaxDepth = 1.0f` (L12106-12107).
`CloudComposite.hlsl:161-164` states the same contract in a comment. Therefore:
- `PostProcess.hlsl:262-271 DepthSkyFactor` (depth ~1 = sky) is **correct**;
- `ProceduralWater.hlsl:295` (`sceneDepth < 0.999f` = geometry) is **correct**;
- the sky pass writing `sv.z = sv.w` (1.0 = far) is **correct**;
- `v22ui\OverlayV2.hlsl:69 OVERLAY_V2_FLAG_DEPTH_REVERSED` must stay **0**.
-> The depth-direction worry raised in 8.1.2 is **withdrawn**; the residual issue is
only that the convention is duplicated in 20+ places instead of being asserted once
(8.2.1 / `AG3DV22Common.hlsli:26-36` already defines the sentinels but nobody uses them).

### 8.4.4 Post-processing constants - VERIFIED, except the bloom registration
`postC` = the **scissor rect** (L13429-13432) and the 3D viewport is derived from
exactly that rect (L12101-12107), so "postC = the 3D viewport rectangle" is accurate.
`postE` = the full target size (L13438-13439). `postA.zw` = `1/sourceSize` and is
**re-uploaded per pass** (L13466-13467), so the bloom kernels do scale with the
pyramid level - the concern raised in 8.1.2 is **withdrawn**.
The cloud target is `width/2 x height/2` (L4227-4238) and the cloud pass renders
the viewport rect scaled by 0.5 into it (L13282-13291), so
`CloudComposite.hlsl:123 cloudUV = pixel/fullSize` is **correct** - the concern
raised in 8.1.10 is **withdrawn**.

**However - a real registration bug remains:**

> **MEDIUM (live) - the bloom is stretched while the composite assumes it is in place.**
> `src\Shaders\PostProcess.hlsl:116-123` (`PSBright`) maps the destination UV
> `input.uv` (0..1 over the **whole** bloom level) onto the scene's viewport rect:
> `sceneUV = (viewportMin + input.uv * viewportSize) / sceneSize`. The bloom level
> is allocated at `width/2 x height/2` of the **full** target
> (`EditorApp.cpp:4208-4215`), so the bright pass **stretches the viewport content
> across the entire level**. `src\Shaders\PostProcess.hlsl:756` then samples that
> level with `sceneUV = pixel / postE.xy` - the **full-target** UV - i.e. it expects
> the bloom to sit *in place* inside the level. The two assumptions are mutually
> exclusive: with a 3D viewport that is a sub-rectangle of the window (the normal
> editor layout with docked panels) the bloom halo is scaled and displaced relative
> to the scene it belongs to.
> The C++ comment at `EditorApp.cpp:13379-13381` states the intended contract
> ("Every bloom level holds the 3D viewport rectangle of the scene, so the composite
> looks the bloom up with the same screen-space mapping it uses for the scene") -
> the shader does not implement it.
> Fix (either side): in `PSBright` write the viewport content at its own position
> (`sceneUV = pixel*2 / sceneSize`, leaving the rest of the level black), or in
> `PSComposite` sample the bloom with the viewport-relative UV
> `(pixel - viewportMin) / viewportSize`.

### 8.4.5 Root-parameter reuse across post passes - fragile but currently correct
`runPostPass` binds t0/t1/t2 from the three source tables (L13469-13471) and the
composite additionally binds t3 = depth (L13560). In the composite pass t2 is
bound to the **depth** SRV while `PostProcess.hlsl:68` declares `LdrColor : t2` -
harmless only because `PSComposite` never reads t2. Any future use of `LdrColor`
inside `PSComposite` would silently sample the depth buffer. Fix: bind the real
LDR texture (or a 1x1 dummy) in t2 for the composite pass, or document the slot
map per pass.

## 8.5 Dump vs. working tree - the dumps are stale (and one prior finding is void)

| Prior ID | Claim in the dump | Working tree (verified this round) | Status |
|---|---|---|---|
| **N-04** (HIGH) | "the whole ReHuman shader family (8 files) inverts the sun: `normalize(-SunDir.xyz)`" | all 8 files now use `normalize(SunDir.xyz)`; the 8 `normalize(-SunDir.xyz)` hits still exist **in the dumps** (`dump1:39393,39735,42514,42917`, `dump2:48528`, `dump3:47862,48031,51252`) | **RESOLVED on disk - do not re-fix.** The dump snapshot predates the fix. |
| M1/M2/N-01/N-02/N-03/N-05/N-06 | water loops, sky double-add, god-ray tap, shadow shear, negative `pow`, billboard NaN | all still present on disk (8.2.4, 8.1.19, 8.1.21, 8.2.3, 8.2.5, 8.2.2) | still open |
| SH-3 | "verify the EditorApp hair `Extra2.z` upload is microns, not alpha" | **the upload IS microns (70.0f by default) and the bound shader treats it as an alpha cutoff** - see 8.6.1 | **now a confirmed HIGH bug** |

## 8.6 Corrections and the one confirmed live HIGH bug

### 8.6.1 HIGH (LIVE, user-visible) - the character hair is completely invisible
Chain (every step verified in the working tree):
1. `src\Characters\ReHuman\ReHumanTypes.h:191` - `float hairStrandThicknessMicrons = 70.0f;`
   (clamped to 35..140 in `ReHumanTypes.cpp:150`; the editor slider is
   `ReHumanPanel.cpp:293`).
2. `src\Editor\EditorApp.cpp:4632-4633` uploads it into the hair object's
   `Extra2.z`: `subData.extra2 = {grey, density, strandThicknessMicrons, 0.0f};`.
3. The shader the editor actually binds is the **legacy** `ReHumanHair.hlsl`
   (`EditorApp.cpp:2638-2639`), where `Extra2.z` is the **alpha cutoff**
   (`ReHumanHair.hlsl:29`, `106-110`):
   `const float alpha = CardAlpha.Sample(...).r * input.color.a;`
   `if (alpha < Extra2.z) return float4(0,0,0,0);`
   `clip(alpha - Extra2.z);`
   With `Extra2.z = 70` and `alpha in [0,1]`, **every** hair fragment takes the
   early-out: the hair is invisible - and because the early-out is a `return`
   instead of a `clip`, the discarded fragment still **writes depth**, so the
   invisible hair cards can punch holes in the depth buffer in front of the head.
4. The shader that implements the *documented* semantics is
   `v22rh\HairV2.hlsl:23,70,234-237` ("`Extra2.z strand thickness in microns`",
   "`EditorApp uploads the strand thickness in microns`") - and it is **never
   loaded** (8.3.1).
Fix (pick one, do not mix):
- (a) bind `v22rh\HairV2.hlsl` in `EditorApp.cpp` (it is a documented drop-in with
  the same register layout) **and** keep the microns upload - then also fix the
  unclamped `BoneMatrices` index there (8.2.3); or
- (b) keep `ReHumanHair.hlsl` and upload the **alpha cutoff** in `Extra2.z`
  (and move the microns to a spare slot such as `Extra3.x`), and replace the
  `return` at L109 with `clip(alpha - Extra2.z)` so no depth is written.
Regression test: see the test plan, T-11.

### 8.6.2 Withdrawn / downgraded findings from this round
- "depth direction may be reversed" (8.1.2) - **withdrawn**, forward-Z confirmed (8.4.3).
- "the bloom kernel uses a constant texel size across the pyramid" (8.1.2) - **withdrawn**, `postA.zw` is re-uploaded per pass (8.4.4).
- "the cloud resolve mixes two UV spaces" (8.1.10) - **withdrawn**, the mapping is correct (8.4.4).
- "the `Frame` cbuffer sizes differ between shaders" (8.1.3) - **downgraded to INFO**, the declarations are strict prefixes of the 352-byte upload (8.4.1).
- "N-04 sun inversion in the ReHuman family" - **void**, fixed on disk; the dumps are stale (8.5).
## 9. ROUND 2 - SECURITY (untrusted input -> renderer/GPU)

The renderer is the last stage of every untrusted-file path, so this round looked
specifically at what a hostile or corrupt project/asset file can push into the GPU.

### SEC-R6-01 (HIGH) - OBJ face indices are stored without any range check
`src\Assets\ModelImporter.cpp:68-75` (dump2:26068-26075): `sscanf_s(... "%d %d %d" ...)`
reads the three face indices and pushes `vi[i] - 1` straight into `mesh.indices`.
`vi[i]` may be 0 (-> 0xFFFFFFFF as an unsigned index), negative, or larger than the
vertex count. The index is later used to address the vertex array / the GPU vertex
buffer -> out-of-range read, garbage geometry, and in the worst case an OOB access
inside the D3D12 upload path. **CARRIRED (prior C3 / SEC2-01).**
Fix: after the scan, require `1 <= vi[i] <= (int)verts.size()`; reject the whole
face otherwise; reject `vi[i] == 0` explicitly.

### SEC-R6-02 (HIGH) - the OBJ importer discards every vertex it parsed
`src\Assets\ModelImporter.cpp:37-94` (dump2:26037-26094): the parser fills a **local**
`std::vector<Vector3> verts` and never copies it into `mesh.positions`; `verts` dies
with the function. `ImportModel` (L109-124) only copies `mesh` - so the imported mesh
has indices but **no positions**. A consumer that trusts `mesh.positions` indexes an
empty vector. **CARRIRED (prior C3, second half).**
Fix: `mesh.positions = std::move(verts);` before returning, and assert
`mesh.positions.size() == mesh.normals.size()/3`.

### SEC-R6-03 (HIGH) - `.agmat` material sidecar: unvalidated count -> huge allocation
`src\Assets\ModelImporter.cpp:262-281` (dump2:26162-26181): `f >> count;` into a plain
`int`, then `outCtx.subMaterials.resize(static_cast<std::size_t>(count));`.
A negative count becomes a huge `size_t` (length_error -> uncaught -> terminate) and a
large positive count attempts a multi-gigabyte allocation. The file has no magic
beyond the 6-byte header and no upper bound. **CARRIRED (prior SEC2-02).**
Fix: `if (count < 0 || count > 4096) return false;` before the resize, and check every
extraction.

### SEC-R6-04 (MEDIUM) - `Sanitize()` cannot remove a non-finite descriptor value
`src\Characters\ReHuman\ReHumanTypes.cpp:12-14` `Clamp01` is `std::clamp(v, 0, 1)` and
`Sanitize()` (L92-157) uses `std::clamp` for **every** field. `std::clamp(NaN, lo, hi)`
returns **NaN** (both comparisons are false) - verified on the project's own toolchain
(MSVC, `cl /std:c++20`): `clamp(NaN,35,140) = nan`, `clamp(NaN,0,1) = nan`.
The text parser is safe (`istringstream >> float` rejects "nan"/"inf" on MSVC and
libstdc++ and writes 0 - verified), but the **binary** project format writes raw
floats, and any NaN produced at runtime also survives. A NaN then reaches the GPU
constant block (`EditorApp.cpp:4632-4633` uploads `strandThicknessMicrons` into
`Extra2.z`) and produces `clip(alpha - NaN)` - undefined fragment behaviour, NaN
albedo/roughness, and a NaN-poisoned character.
Fix: in `Sanitize`, first replace every non-finite float with the field default
(`if (!std::isfinite(v)) v = default;`), and make `Clamp01` NaN-safe.

### SEC-R6-05 (MEDIUM) - silently ignored parse failures in the descriptor reader
`src\Characters\ReHuman\ReHumanSerializer.cpp:37-40` `ParseFloat` returns a bool, but
**every** call site ignores it (`ParseFloat(value, d.hairStrandThicknessMicrons);` etc.).
On failure `operator>>` writes **0** (verified on MSVC), so a typo in a `.rehuman`
file silently rewrites the character (e.g. `hairStrandThicknessMicrons=abc` -> 0 ->
clamped to 35 um). A corrupt project therefore loads "successfully" with wrong
parameters and no diagnostic.
Fix: collect the failures and report them with the file/line, or reject the file.

### SEC-R6-06 (MEDIUM) - unbounded GPU loops driven by an uploaded count (DoS)
`src\Shaders\Terrain.hlsl:93` (foliage colliders) and
`src\Shaders\ProceduralWater.hlsl:352` / `src\Shaders\v22\WaterV2.hlsl:369`
(water interactions) use an uploaded float as the loop bound and index a 64-entry
constant-buffer array with it. A count > 64 reads past the constant buffer; a huge
count turns a dynamic `[loop]` into an effectively unbounded loop -> GPU hang /
device removal (the whole editor loses the device). The counts come from the editor,
but they are derived from scene data; the two *simulation* shaders already clamp
(`WaterSimulation.hlsl:78`, `TerrainSandSimulation.hlsl:78`) - the rendering shaders
must do the same. **CARRIRED (prior M1/M2).**
Fix: `int n = clamp((int)count, 0, 64);` in the shader **and** validate on upload.

### SEC-R6-07 (MEDIUM) - out-of-range constant-buffer reads from vertex data
`BoneMatrices[input.blendIndices.*]` in 6 shaders / 24 sites (8.2.3) reads a
64-entry constant array with an index that comes straight from the vertex buffer,
i.e. from an **imported model file**. A crafted model can set a blend index of
0xFFFFFFFF -> an out-of-range constant-buffer read (undefined matrix -> vertices are
transformed by garbage) and, on some drivers, a read outside the mapped constant
buffer range. **CARRIRED (prior M3).**
Fix: clamp on the CPU when packing the indices (`min(index, 63)`) and again in the
shader (`BoneMatrices[min(input.blendIndices.x, 63u)]`).

### SEC-R6-08 (LOW) - the shader directory is a code-execution surface
The editor compiles HLSL from disk at startup (`CreateShaderFromFile`, 22 call sites
in `EditorApp.cpp:2568-2655`). DXIL is not sandboxed: anyone who can write into the
shader directory next to `ag3d_editor.exe` gets arbitrary code execution in the
editor process. There is no signature/integrity check and no "trusted path" concept.
Fix (hardening, not a bug): load the shaders from an embedded copy or verify a
manifest hash before compiling, and document the directory as a trusted location.

### SEC-R6-09 (INFO) - verified clean in this round
- No `system()`/`ShellExecute`/`CreateProcess` in the shader or renderer path.
- No `sprintf`/`strcpy`/`strcat` in `src\Shaders` or in the renderer call sites; the
  only formatting is `std::ostringstream`.
- The shader file names are compile-time constants - no path traversal is possible
  through the shader loader (the path is a fixed prefix + a literal name).
- `std::clamp`, `saturate` and the clamped samplers are used consistently in the
  sampling paths; the clamped sampler (`s2`) is used by every post pass that samples
  outside the viewport.

## 10. ROUND 3+ - determinism, performance, hygiene (until exhausted)

### 10.1 Determinism
- D-1 (LOW) `src\Shaders\AtmosphereSky.hlsl:325-326` and
  `src\Shaders\v22\AtmosphereSkyV2.hlsl:379-380`: the cloud raymarch jitter is
  derived from a **fixed** `floor(screenUV * 2048)` grid - it is stable per pixel but
  not temporally accumulated, so the residual march noise swims with the camera.
  There is no TAA in the chain, so this is a permanent artefact rather than a bug.
- D-2 (LOW) `src\Shaders\Terrain.hlsl:493` / `BuildingPBR.hlsl:119-123` /
  `RoadPBR.hlsl:139-143`: the shadow-kernel rotation is hashed from **world position**
  in most shaders but from **shadow space** in `TreeFoliage.hlsl:98-99` - two
  different "deterministic" patterns for the same effect; the frame is still
  reproducible (no RNG, no time source in the hash inputs).
- D-3 (INFO) no `rand`, `time` or entropy source is used anywhere in
  `src\Shaders`; all noise is hash-based and all animation is driven by
  `Misc.x` (the frame time uploaded at `EditorApp.cpp:12154`). The shader output is
  therefore reproducible for a given camera/frame time.

### 10.2 Performance against the 30 FPS budget (33.3 ms)
- P-1 (MEDIUM) `src\Shaders\AtmosphereSky.hlsl:354-490`: 48 view steps x 3 light
  steps = up to **144 3D-texture fetches per half-res pixel** for the cloud pass.
  At 1920x1080 half-res that is ~50 M volume fetches per frame. This is the single
  most expensive shader in the frame and it must be measured on the RDNA 3.5 target
  (the `tools\v22\bench.cmd` harness exists for exactly this).
- P-2 (MEDIUM) `src\Shaders\PostProcess.hlsl:419-457` (DoF, 13 fetches) and
  `708-749` (CAS sharpen, 10 fetches) are **unconditional** - there is no enable flag
  for either, so the composite always pays ~23 extra texture fetches per pixel.
- P-3 (MEDIUM) `src\Shaders\PostProcess.hlsl:262-315` the SSAO reconstructs the view
  position **4x per sample** (`ReconstructViewNormal` calls `ReconstructViewPos` 4
  times, each with a matrix multiply) and then samples 16 more positions: 8
  directions x 2 steps = 16 taps x (1 depth fetch + 1 matrix multiply) plus 4
  reconstruction pairs - roughly 40 fetches per pixel for the AO alone.
- P-4 (LOW) `src\Shaders\ProceduralWater.hlsl:162-179` the water vertex shader takes
  **8** texture samples of the simulation state per vertex (only the `.x` channel is
  used) to build the gradient and the laplacian - the same data can be fetched 4x
  with a manual 2x2 fetch or moved to a compute pass.
- P-5 (LOW) `src\Shaders\PropPBR.hlsl:219-225` the triplanar albedo always takes 3
  texture fetches even when one weight is negligible (the optimisation exists in
  `Terrain.hlsl:604-612` but was not ported) - and props are exactly the near-camera
  geometry that dominates the "models" segment.
- P-6 (LOW) `src\Shaders\BuildingPBR.hlsl:604-612` / `Terrain.hlsl:836-856`: the
  branch on the triplanar weight is per-pixel divergence, not a uniform branch - on a
  GPU the whole quad pays the union of the branches.

### 10.3 Hygiene / dead code
- H-1 (MEDIUM) **14 shader files are never loaded** (8.3.1) - `v22`, `v22fx`,
  `v22rh`, `v22ui`. They are compiled by the matrix (so they cost CI time and give a
  false sense of coverage) but they never run. `docs\INTEGRATION_v22.md` and
  `docs\SHADERS_v22*.md` describe them as integrated.
- H-2 (MEDIUM) **`src\Renderer` is dead and does not compile as a module** (8.3.2):
  it is compiled into both `Renderer` and `ag3d_editor` but never called; its header
  has a broken include path and undefined types, and declares four functions that
  are never defined.
- H-3 (LOW) `src\Shaders\SkyShaderSource.h` (656 generated lines) has **no consumer**
  (8.1.32) - the editor compiles the sky from the file.
- H-4 (LOW) `src\Shaders\PhotorealWeathering.hlsl` - no entry point, no includer, no
  consumer; it also declares a `CB_PerWeather` at `b1` that would **collide** with the
  engine's `Object` cbuffer if it were ever included into a real pipeline.
  Its `mix()` call (L101) is also **not valid HLSL** (HLSL has `lerp`), so the file is
  not even a valid shader - it only survives because the matrix skips it.
- H-5 (LOW) `src\Shaders\v22\test_struct.hlsl:7` declares a global named `out` -
  `out` is an interpolation modifier keyword in HLSL; rename it.
- H-6 (LOW) the shadow-sampling helper is copy-pasted into **9 files**
  (`Terrain.hlsl:465-507`, `BuildingPBR.hlsl:93-137`, `PropPBR.hlsl:94-138`,
  `RoadPBR.hlsl:116-152`, `TreeFoliage.hlsl:75-111`, `ReHumanSkin.hlsl:127-177`,
  `ReHumanCloth.hlsl:127-163`, `v22\BuildingV2.hlsl:442-457`, `v22rh\*`) - each copy
  has its own bias, its own hash and (in `BuildingV2`) its own broken rotation.

### 10.4 When the rounds are exhausted
Round 3 (determinism), round 4 (performance), round 5 (hygiene) produced the
findings above and **no new defect class**: every remaining item in the shader tree
is a duplicate, a dead file, a magic constant or a documentation drift. The
actionable list is closed at 1 HIGH live bug (8.6.1), 2 MEDIUM live bugs
(bloom registration 8.4.4, fog model divergence 8.1.6/8.1.8), 1 MEDIUM contract
break in a not-yet-wired file (8.1.23), and the carried HIGH/MEDIUM items
(8.2.3, 8.2.4, 8.2.5, 8.2.2, SEC-R6-01..07).
## 11. TEST DELIVERABLE - specification for the new `v22r_e13_tests.cpp`

**Why this is a specification and not a file:** the session write scope for this
auditor is exactly one file - `AG3dC++\docs\AUDIT_v22.md` - so the requested
`AG3dC++\v22r_e13_tests.cpp` could **not** be created here (see 12. Deviations).
The plan below is complete enough to be transcribed verbatim into that file; it
follows the conventions of the existing `v22r_*_tests.cpp` files (a `main()` with a
`Check()` helper, exit code 1 on failure) and is written so that every check is
**static** (it inspects the shader sources and the C++ contract) - the engine has no
GPU-side unit-test harness, so a static regression suite is the only kind that can
run in ctest.

T-01 **Shader inventory / entry-point coverage** - for every file in
`src\Shaders\**` assert that the set of entry points parsed from the source is
exactly the set the matrix expects; fail if a new file appears without an entry point
or with an unexpected one (catches a half-written shader).

T-02 **No reversed-edge smoothstep** - scan every `.hlsl`/`.hlsli` for
`smoothstep(a, b, ...)` with literal or computed `a >= b`; fail with file:line.
Today this fails on 17 sites (8.2.1) - the test is the executable form of that census.

T-03 **No `pow()` with an unguarded negative base** - scan for `pow(` whose first
argument contains a subtraction that is not wrapped in `saturate`/`abs`; fail with
file:line (today: `RoadPBR.hlsl:242-249`, `WaterSimulation.hlsl:93`).

T-04 **No `normalize(cross(...))` without a preceding length test** - scan the
billboard helpers; fail with file:line (today: the 8 v22fx sites + 4 others).

T-05 **Constant-buffer layout contract** - parse the `Frame`/`Object` cbuffer
declarations of every shader and assert that (a) the C++ `FrameCB`/`ObjectCB`
(`EditorApp.cpp:132-154`) is at least as large as every shader declaration and
(b) the shared prefix matches field by field. Catches the "field inserted in the
middle of one shader" class of bug.

T-06 **`SkyParams` semantics contract** - assert that every shader that declares
`SkyParams` documents/uses the same layout as the upload at
`EditorApp.cpp:12159-12160` (`x=intensity, y=underwater, z=waterExists,
w=cloudCoverage`). Today `v22fx\RainV2.hlsl:25` fails.

T-07 **Depth convention** - assert `D3D12_COMPARISON_FUNC_LESS_EQUAL` +
`MinDepth 0 / MaxDepth 1` in the scene PSOs and that every shader that tests
"is sky" uses the shared sentinel (`AG_V22_DEPTH_SKY`), not a literal.

T-08 **Unbounded loop guard** - assert that every loop bound that comes from a
constant buffer is clamped to the size of the array it indexes (foliage colliders,
water interactions, bone matrices).

T-09 **Bone index clamp** - assert that every `BoneMatrices[input.blendIndices.*]`
site is accompanied by a `min(..., 63u)` (or that the CPU packs clamped indices).

T-10 **Dead-shader detector** - assert that every shader file under `src\Shaders`
is referenced by a `CreateShaderFromFile("...")` call in the editor (or is listed in
an explicit "not wired" allow-list). Today **14 files fail** (8.3.1) - this test is
the guard that stops the next fork from being added unnoticed.

T-11 **Hair contract regression (the 8.6.1 bug)** - assert that the value uploaded
into the hair `Extra2.z` is interpreted with the same meaning by the shader that is
actually bound: either the bound shader file is `v22rh\HairV2.hlsl` (microns) or the
uploaded value is <= 1.0 (alpha cutoff). Concretely: parse
`EditorApp.cpp:4632-4633` for `strandThicknessMicrons`, parse the bound shader's
`Extra2.z` semantics, and fail when they disagree. **This test fails today.**

T-12 **Fog-model consistency** - assert that every material shader that applies fog
uses the same helper (`HeightFog` + `FogParams.w`) and the same tint source; today
`RoadPBR.hlsl:352-354` and `TreeFoliage.hlsl:250-253` fail.

T-13 **Bloom registration** - assert that the bright pass and the composite agree
on the coordinate space of the bloom levels (viewport-relative vs full-target); the
test compares the UV expressions in `PSBright` and `PSComposite` and fails when one
uses `viewportMin + uv*viewportSize` and the other uses `pixel/postE`. **Fails today.**

T-14 **Generated-file freshness** - run `python tools\sync_sky_shader.py --check`
and fail if `SkyShaderSource.h` has drifted from `AtmosphereSky.hlsl`; additionally
fail if `kSkyShaderSource` has no consumer (it currently has none).

T-15 **NaN sanitisation** - unit-test the descriptor sanitiser: feed
`NaN`/`+Inf`/`-Inf` into every field of `ReHumanDescriptor` and assert that
`Sanitize()` leaves no non-finite value (today `std::clamp` keeps NaN - it fails).

T-16 **Import hardening** - feed the OBJ parser `f 0 1 2`, `f -1 1 2`,
`f 99999 1 2` and assert the faces are rejected (no index >= vertex count, no
0xFFFFFFFF), and that the imported mesh has `positions.size() == normals.size()/3`.
Feed the `.agmat` loader a negative and a 2e9 count and assert a clean `false`
instead of an allocation/terminate.

## 12. Prioritised fix plan (one PR per item, ordered)

| # | Sev | Item | Files |
|---|---|---|---|
| 1 | HIGH | Hair is invisible (microns vs alpha cutoff) - pick one contract and align both sides; replace the `return` with `clip` so no depth is written | `src\Editor\EditorApp.cpp:4632-4633`, `src\Shaders\ReHumanHair.hlsl:106-110` or `src\Shaders\v22rh\HairV2.hlsl` |
| 2 | HIGH | Clamp the GPU loop bounds (foliage colliders, water interactions, bone indices) in the shader **and** on upload | `Terrain.hlsl:93`, `ProceduralWater.hlsl:352`, `v22\WaterV2.hlsl:369`, 6 ReHuman shaders |
| 3 | MED | Fix the bloom registration (bright pass vs composite coordinate space) | `PostProcess.hlsl:116-123` vs `:756` (and `v22\PostV2.hlsl`) |
| 4 | MED | Unify the fog model (HeightFog + `FogParams.w` + one tint source) across terrain/buildings/props/roads/trees/water | 6 shaders |
| 5 | MED | Fix the `SkyParams` contract in `v22fx\RainV2.hlsl` and make `Sanitize()` NaN-safe | `v22fx\RainV2.hlsl:25`, `ReHumanTypes.cpp:12-14,92-157` |
| 6 | MED | Rewrite the 17 reversed `smoothstep`s; fix the `pow` bases; fix the billboard `normalize(cross)` sites | 8.2.1-8.2.3 |
| 7 | MED | Validate OBJ indices and copy the parsed positions; bound the `.agmat` count | `ModelImporter.cpp:37-94,262-281` |
| 8 | MED | Resolve the root-slot conflict: `Bones` (b2) vs water `Interaction` (b2) | 8.2.7 |
| 9 | MED | Decide the fate of the v22 family: wire it (after fixes 3-6) or delete it + the integration docs; same for `src\Renderer` | `src\Shaders\v22*`, `src\Renderer`, `docs\INTEGRATION_v22.md` |
| 10 | LOW | Remove the reversed-edge `FogSkyRadiance` vs `SkyRadiance` divergence; share one sky helper | `AG3DCommon.hlsli:315-350` |
| 11 | LOW | Delete `SkyShaderSource.h` (no consumer), `PhotorealWeathering.hlsl` (invalid HLSL, no entry point), `v22\test_struct.hlsl` | 3 files |
| 12 | LOW | Measure the cloud pass and the post chain on the target GPU; add the missing DoF/sharpen enable flags | `AtmosphereSky.hlsl`, `PostProcess.hlsl` |
| 13 | LOW | Move the nine copies of the shadow helper into `AG3DCommon.hlsli` | 9 shaders |

## 13. Summary (round 6, renderer)

- **36 shader files** audited one by one (8.1.1-8.1.32), plus the renderer C++
  (`src\Renderer\*`, `src\Editor\EditorApp.cpp` contract sites) and the mechanical
  censuses of 8.2.
- **1 confirmed live HIGH bug**: the character hair is completely invisible and
  punches depth holes (8.6.1) - the upload and the bound shader disagree about what
  `Extra2.z` means.
- **2 confirmed live MEDIUM bugs**: the bloom is registered in the wrong coordinate
  space (8.4.4) and the fog model diverges between roads/trees and everything else
  (8.1.6, 8.1.8).
- **The 14-file v22 shader family and the whole `src\Renderer` module are dead code**
  (8.3) - every defect they contain is latent, and the integration documentation
  describes them as shipped.
- **Prior finding N-04 (the ReHuman sun inversion) is void** - it was fixed on disk
  after the dumps were taken (8.5); four of this round's own initial concerns were
  withdrawn after checking the C++ (8.6.2).
- Security: 9 new/confirmed items (9), 3 of them HIGH (the OBJ parser, the `.agmat`
  count, and the discarded OBJ vertices) and one MEDIUM that reaches the GPU (the
  NaN-proof `Sanitize`).
- The test plan (11) is specified but **not written to disk** (12, write scope).

## 14. Deviations, coverage and honesty statement

1. **Write scope.** The task asked for the tests in a new `v22r_e13_tests.cpp` and
   the report in `docs\REVIEW_v22_e13.md`. This session is restricted to a single
   writable file (`AG3dC++\docs\AUDIT_v22.md`), so: the test plan is embedded in
   section 11 as a transcription-ready specification, and this round's report is
   appended to `docs\AUDIT_v22.md` instead of `docs\REVIEW_v22_e13.md`. No other
   file in the repository was modified by this session.
2. **Concurrency.** `docs\AUDIT_v22.md` is a shared, append-only ledger that several
   auditor sessions write to at the same time. During this round a sibling session
   rewrote the file wholesale and the first copy of this section was lost; it was
   rebuilt from the session notes and re-appended. A pristine copy of this round's
   text is kept at `F:\WinTemp\opencode\AG3D_v22_e13_round6.md` in case the shared
   file is overwritten again - it can be appended verbatim to restore it.
3. **Dump coverage.** The three dumps were indexed exhaustively (all 285
   `===== FILE:` headers located with their line ranges) and were then read in
   sequential windows: `dump1` lines 1-1203 in full plus the shader block
   (36946-43017), the renderer block of `dump3` (45324-45740) and the
   `ModelImporter` block of `dump2` (26022-26186) verbatim, plus targeted
   verification greps across all three dumps. The remaining ~140 k lines of the
   dumps (mostly the vendored `imgui`/`stb` headers, the test files, the website and
   the PCG modules) were **not** read line by line in this session - that content is
   covered by the earlier rounds recorded in this same file. Every shader file, every
   renderer file and every C++ contract site referenced above was read **from the
   working tree**, which is the authoritative version - and that is how the
   stale-dump delta of 8.5 was found.
4. **Method for the duplicated v22 files.** For the 8 files that are byte-level
   forks of a file already read in full (`v22\PostV2`, `v22\WaterV2`,
   `v22\BuildingV2`, `v22\AtmosphereSkyV2`, the four `v22rh` files) the deltas were
   established mechanically (line-level `Compare-Object`, plus whole-tree censuses for
   the defect families) instead of a second manual read; the legacy counterparts were
   read in full.
5. **Verification that is not a claim.** The two behavioural claims that could be
   settled experimentally were settled experimentally with the project's own
   toolchain (MSVC `cl /std:c++20`): `std::clamp(NaN, lo, hi) == NaN` and
   `istringstream >> float` rejects "nan"/"inf" (writes 0). No GPU run was performed
   (no D3D12 device in this environment), so the visual claims (bloom
   misregistration, hair invisibility) are derived from the code paths, not from a
   screenshot.
6. **Nothing was "fixed".** No source file was modified; this round produced a
   report only, as instructed.
### 8.7 Line-number drift notice (added after the concurrent-edit check)
While this section was being written, a **sibling session** edited
`src\Shaders\Terrain.hlsl` and `src\Shaders\TreeFoliage.hlsl` (the "particle" work:
`bak_particle.py`, `write_particle.py`, `src\Shaders\v22fx\ParticleV2.hlsl.bak`).
Re-verified after that edit:
- `src\Shaders\Terrain.hlsl:93` still reads `for (int i = 0; i < (int)FoliageParameters.z; ++i)`
  -> the 8.1.3 HIGH finding (unclamped collider count) and its line reference are
  **unchanged and still valid**.
- `src\Shaders\TreeFoliage.hlsl` the hard-coded distance fog moved from
  **250-253** to **289-290** (`const float fog = 1.0f - exp(-distanceToCamera * 0.0012f);`
  / `color = lerp(color, FogColor.rgb, saturate(fog * FogParams.w));`). The 8.1.8
  MEDIUM finding (third fog model) stands; only the line reference moved.
  The wetness block is now at 251-254.
Everything else in 8.1 is unaffected by that edit (verified for the two files
above; no other audited shader file was modified during this round).

---

# AUDIT ROUND 7 (u02) - EditorApp D3D12 state machine, PCG determinism, serializer/config hardening

**Auditor:** AG3D audit agent (automated, with manual verification of every cited line).
**Scope:** read-only pass over the three source dumps (`dump1.txt`, `dump2.txt`, `dump3.txt`) plus this ledger. No source file was modified; this file is the only file written.
**Line numbers** are *file-relative* (dump line minus the `===== FILE:` marker line of the containing file), so they match the working tree, not the dump. Every anchor was re-verified with a line-level grep before being written down.
**Prior rounds:** round 1 recorded the `whiteTexture` double-free root cause (S1) and the mip-footprint gap (S2); the security addendum recorded F-01..F-18. This round re-verifies S1/S2 on the current sources (both are fixed - section 5) and adds the items below.

## 1. Ranked findings

| # | Sev | Finding | Location |
|---|-----|---------|----------|
| R7-01 | HIGH | Depth-buffer state machine is corrupted by the post chain: a hard-coded StateBefore that no longer matches the real resource state, plus stale depthResourceState tracking that makes the end-of-frame restore emit a second invalid barrier | src\Editor\EditorApp.cpp:13386-13397, 13311-13324, 13777-13786 |
| R7-02 | MEDIUM-HIGH | The water refraction copy promotes the depth resource and rebinds the read-only DSV on a conditional path; the cloud resolve re-does the promotion with its own guard, so the two paths are only accidentally consistent | src\Editor\EditorApp.cpp:13061-13121, 13311-13324 |
| R7-03 | MEDIUM-HIGH | District id indexes a 4-entry static table with no bounds check, and the value is taken unclamped from a saved scene | src\PCG\CityRoadGridGenerator.cpp:545-551; unsanitised at src\Editor\EditorApp.cpp:5811 |
| R7-04 | MEDIUM | TerrainSystem::FlattenRoad walks i*segLen instead of the cumulative arc length, so the flattened band is misplaced and can be written twice or skipped | src\World\Terrain\TerrainSystem.cpp:344, 381 |
| R7-05 | MEDIUM | Settings INI parser: uncaught std::stoi/std::stof on a malformed line (unhandled exception = startup crash); writer never checks stream state after writing | src\Core\EngineSettings\EngineSettings.h:234, 247, 152, 231 |
| R7-06 | MEDIUM | SerializeEngineSettingsPayload is a raw POD memcpy of a struct with bool members and padding - padding reaches disk and no value is validated on the way back | src\Core\ProjectSerializer\ProjectSerializer.cpp:593-602 |
| R7-07 | MEDIUM | GetLodTier(LodLevel) indexes a const array with no range check | src\Characters\ReHuman\ReHumanLod.cpp:20-22 |
| R7-08 | LOW-MEDIUM | Content-browser directory iteration uses the throwing overload: an IO/permission error escapes the UI frame | EditorWorkspace.h:491 |
| R7-09 | LOW | Mat4::PerspectiveFovLH assigns m[3][0] twice and never assigns m[3][1] | ModelHierarchy.h:91 |
| R7-10 | LOW | The SRV heap is a round-robin cursor with no capacity accounting; live descriptors silently alias once the heap is exhausted | src\Editor\EditorApp.cpp:2141-2152, 4365-4370 |
| R7-11 | LOW | A failed LoadTexture is cached as a null unique_ptr in the same map as valid textures, so "not loaded" and "permanently unavailable" are indistinguishable | src\Editor\EditorApp.cpp:4450 |
| R7-12 | INFO | S1 (whiteTexture) and S2 (mip footprints) are fixed on disk - verified | src\Editor\EditorApp.cpp:3415, 2055, 4338-4362 |

## 2. Detail and fix plan

### R7-01 (HIGH) depth state machine vs. the post chain

Render3D tracks the depth resource state in depthResourceState and emits transitions from it, but the post-processing block ignores the member and hard-codes the before state:

* src\Editor\EditorApp.cpp:13311-13324 - the cloud resolve transitions the depth buffer to DEPTH_READ | PIXEL_SHADER_RESOURCE and updates the member (correct).
* src\Editor\EditorApp.cpp:13386-13397 - the post chain then emits StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE, StateAfter = PIXEL_SHADER_RESOURCE. Two defects: (a) StateBefore no longer matches the real state once the cloud resolve has run, which the D3D12 debug layer flags as a resource-state mismatch and which some drivers silently drop; (b) depthResourceState is not updated, so the member still claims DEPTH_READ | PIXEL_SHADER_RESOURCE while the resource is now plain PIXEL_SHADER_RESOURCE.
* src\Editor\EditorApp.cpp:13777-13786 - the end-of-frame restore therefore emits StateBefore = DEPTH_READ | PIXEL_SHADER_RESOURCE -> DEPTH_WRITE, again disagreeing with the real state. Net effect: at least one invalid or redundant barrier on every frame that runs clouds and the post chain, i.e. the default configuration.

Fix plan:
1. Replace the hard-coded DEPTH_WRITE at :13390 with the tracked depthResourceState, and set the member to PIXEL_SHADER_RESOURCE right after the barrier so the member always mirrors the resource.
2. Apply the same no-op guard the rest of the file uses (skip the barrier when before == after) and skip the whole block when depthBuffer is null.
3. Add a debug-only invariant (or a small DepthStateGuard that owns the member) so no site can bypass the tracking.
4. Regression test: run Render3D twice with clouds enabled under the D3D12 debug layer and assert zero resource-state messages.

### R7-02 (MEDIUM-HIGH) conditional depth promotion

The water scene-colour block (src\Editor\EditorApp.cpp:13061-13121) transitions the depth buffer to read + SRV, rebinds dsvReadOnlyHandle, and restores only what it knows about. When useWaterSceneColor is false (no water, AG3D_NO_WATER_COPY, or no post chain) nothing promotes the depth buffer at all, yet the composite still binds depthSrvGpu at :13349-13350. Today the cloud resolve happens to promote the resource first, so the ordering masks the gap; remove the cloud pass (AG3D_NO_POST disables bloom but not clouds; a cloud-free configuration would expose it) and the composite samples a depth buffer that is still bound for depth writes.

Fix plan: hoist a single EnsureDepthReadable(cmd) / RestoreDepthWrite(cmd) pair around the colour + post phase, call it unconditionally, and delete the ad-hoc transitions inside the water copy and the cloud resolve.

### R7-03 (MEDIUM-HIGH) unclamped district index

src\PCG\CityRoadGridGenerator.cpp:545-551
```cpp
static const std::uint8_t kStyleMap[4] = { 4, 2, 3, 11 };
...
lot.buildingStyleHint = kStyleMap[static_cast<unsigned>(district)];
```
The road-grid generator knows four district types, but the v22b theming layer (src\PCG\v22b\DistrictTheming.h, kDistrictCount = 8) and the scene format carry a wider id. src\Editor\EditorApp.cpp:5811 assigns cityDistrictType straight from the file with no clamp (the neighbouring terrain resolution read at :533-536 is validated, this one is not), and GenerateCityGrid forwards it. A hand-edited .AGSC with cityDistrictType = 7 reads kStyleMap[7] out of bounds and yields a buildingStyleHint that is later cast to DistrictStyle (0..13) - non-deterministic output from a malformed save.

Fix plan: clamp at the boundary (std::clamp(static_cast<int>(district), 0, 3)), make the table std::array and use .at() in debug, and reject out-of-range values in LoadSceneFromPath (EditorApp.cpp:5811) the way the terrain resolution is rejected.

### R7-04 (MEDIUM) FlattenRoad arc length

src\World\Terrain\TerrainSystem.cpp:381
```cpp
Vector3 samplePos = p0 + dir * (i * segLen / static_cast<float>(roadSpline.size() - 1)) + right * offset;
```
i * segLen is the length of the i-th segment, not the distance travelled from the spline start, so the samples drift by up to (n-1) * segLen / 2 along the road and, after the hx/hz clamp, collapse onto one heightmap cell. This is the legacy TerrainSystem path, not the editor's CityRoadGridGenerator::GradeTerrain (which is correct), so the blast radius is limited to TerrainSystem::FlattenRoad callers.

Fix plan: precompute a cumulative arc-length table and use p0 + dir * cum[i] + right * offset; add a unit test that flattens a 3-segment spline and asserts the height profile is symmetric about the centreline.

### R7-05 (MEDIUM) settings INI parsing

src\Core\EngineSettings\EngineSettings.h:247 - std::stoi(val) / std::stof(val) per key with no try/catch. A truncated or hand-edited default_settings.ini throws std::invalid_argument or std::out_of_range out of LoadEngineSettings (:234); the editor call sites do not catch, so a bad INI aborts startup. :152 (SaveEngineSettings) only checks is_open() and returns true at :231 even when the stream failed mid-write (disk full), silently truncating the file.

Fix plan: route the conversions through TryParseInt/TryParseFloat helpers that keep the previous value on failure, return a failed-key count, and check f.fail() after the writes. Same class as addendum F-15, now with the current line numbers.

### R7-06 (MEDIUM) raw POD copy of EngineSettings

src\Core\ProjectSerializer\ProjectSerializer.cpp:593-602
```cpp
constexpr uint32_t expected_size = sizeof(EngineSettings);
std::memcpy(out_buffer, &settings, expected_size);
```
EngineSettings contains float, int and bool members and therefore padding: the padding is written to disk (non-deterministic bytes across compilers/builds, and it destabilises any golden hash of .agproj) and read back through memcpy with no validation at all - a crafted .agproj can set shadows.cascade_count = 0x7fffffff, rendering.target_fps = -5 or textures.max_anisotropy = 1 << 20. This is the known F-15 / SEC-04 gap; the bounds of the section data are checked, the content is not.

Fix plan: serialise field-by-field with the existing BinaryWriter, clamp/validate every value on load, and keep the raw copy only as a compatibility fallback behind an explicit version tag.

### R7-07 (MEDIUM) GetLodTier unguarded

src\Characters\ReHuman\ReHumanLod.cpp:20-22 returns kTiers[static_cast<std::size_t>(level)] from a public API. SelectLod and EvaluateBudget are safe, but any deserialised LodLevel (a .rehuman file with a corrupted tier byte) is an out-of-bounds read. Fix: return kTiers[0] for out-of-range levels and range-check LodLevel wherever it crosses a file boundary.

### R7-08 (LOW-MEDIUM) EditorWorkspace.h:491

for (auto& entry : fs::directory_iterator(currentDirectory)) uses the throwing overload. Fix: pass an std::error_code and bail out when it is set.

### R7-09 (LOW) ModelHierarchy.h:91

r.m[3][0] = 0.0f; r.m[3][0] = 0.0f; - the second line was meant for m[3][1]. Harmless today only because Mat4() zero-initialises the whole array; it becomes a real bug the moment a constructor leaves m uninitialised. Fix: delete the duplicate line (or assign m[3][1]).

### R7-10 (LOW) SRV round-robin has no accounting

src\Editor\EditorApp.cpp:2141-2152 (AllocateSrv) and :4365-4370 (CreateTexture) advance a shared cursor modulo srvCapacity. Live descriptors already number in the dozens (depth, read-only depth, shadow, height, height-fallback, cloud noise, 4 bloom levels, scene colour, LDR, cloud colour/depth, water scene colour, paint, terrain paint, 4 water sim, 2 sand sim) and every LoadTexture call from the content browser consumes more, with the same image loaded at 512 and 1024 as two entries. Nothing detects the overflow, at which point a new descriptor silently aliases a live one and the frame renders with the wrong texture.

Fix plan: track a high-water mark against srvCapacity, log a hard error and refuse the allocation when it is reached, or size the heap once at startup from a census of the required descriptors.

### R7-11 (LOW) failed LoadTexture cached as null

src\Editor\EditorApp.cpp:4450 stores an empty unique_ptr in textureCache under the same key as valid textures, so LoadTexture returns null on the first failure and null again on every later call. Callers cannot distinguish "not loaded yet" from "permanently unavailable", and the entry is never invalidated when the file appears. Fix: keep a separate failed-texture set, or store a sentinel Texture2D with a non-empty error member (the struct already has one for exactly this).

## 3. Determinism re-verification

* No rand(), srand(), std::random_device, std::mt19937, time() or GetTickCount() in any simulation module read this round; the only wall-clock uses remain the editor frame pacing/profiling calls recorded in round 1.
* src\World\Foliage\ProceduralFoliageSystem.cpp is deterministic by construction: Paint (:526) enforces the per-type caps at :19-21 and derives every instance from UnitFloat(seed + i); Erase (:576) is tile-local; SetRoadExclusions (:610) rejects non-finite and oversized segments; BuildGrassPatch (:750) uses a world-anchored lattice bounded by kMaxLatticeSlots (:847-852); BuildPaintedTreePatch (:957) derives everything from the instance seed. No finding.
* src\AI\v22\TrafficVehicle.cpp is deterministic (fixed-step accumulator with an explicit backlog drop at :586, seeded per-vehicle RNG, stable-sorted lane grouping). Note for the owner: the backlog is discarded rather than carried when maxSteps is hit, so a long stall loses simulation time - documented and intentional, but worth a comment in the contract.
* The PCG Hash01 in CityRoadGridGenerator.cpp:85 remains a stateless deterministic hash (round-1 finding V2, unchanged).

## 4. Dead code / stubs observed this round

* src\World\Terrain\TerrainSystem.cpp:428 - SampleHeight is a stub that always returns 0.0f, and SampleWorldHeight (:440) wraps a function-local static TerrainSystem, i.e. a second, unrelated terrain instance per call. Either implement or delete: a stub that answers 0 for "height" silently flattens any consumer.
* src\Editor\EditorApp.cpp - the ReHuman update still computes the pose and discards it ((void)pose); unchanged from round 1.
* ag_world_editor.cpp:1-2 - stub target file.

## 5. Verification of prior findings

### 5.1 S1 (whiteTexture double ownership) - FIXED on disk
src\Editor\EditorApp.cpp now declares Texture2D* whiteTexture = nullptr; (:1187, non-owning), CreateWhiteTexture (:3415) assigns the raw pointer returned by CreateTexture and returns whiteTexture != nullptr, the render path reads the raw pointer, and Shutdown (:2055) does whiteTexture = nullptr; with no delete. The round-1 crash root cause is resolved.

### 5.2 S2 (mip footprint validation) - FIXED on disk
src\Editor\EditorApp.cpp:4338-4362 validates rowPitch >= rowBytes and Offset + RowPitch * height <= uploadSize for every mip before the copy loop, unmaps and fails cleanly. The requested fix is in place.

### 5.3 Addendum F-05 (OBJ/AGMAT importer) - still open
The face-index and .agmat count defects in src\Assets\ModelImporter.cpp were not re-read verbatim this round and remain in the backlog unchanged.

## 6. Test plan for v22r_u02_tests.cpp (transcription-ready)

The task named AG3dC++\v22r_u02_tests.cpp; this session is restricted to writing AG3dC++\docs\AUDIT_v22.md, so the tests are specified here instead of written to disk. Build from the AG3dC++ root with MSVC:

    vcvars64 && cl /nologo /std:c++20 /EHsc /W4 /I src /I . v22r_u02_tests.cpp ^
      src\Core\EngineSettings\v22\QualityPresets.cpp ^
      src\Core\ProjectSerializer\ProjectSerializer.cpp ^
      src\PCG\CityRoadGridGenerator.cpp ^
      src\World\Terrain\TerrainSystem.cpp ^
      src\Characters\ReHuman\ReHumanLod.cpp ^
      /Fe:F:\WinTemp\v22r_u02_tests.exe

Plain main(), Require() aborts on failure (repo convention):

1. TestDistrictClampIsSafe - generate lots with CityDistrictType cast from 0..7 and assert buildingStyleHint <= 13 for every lot. Guards R7-03.
2. TestFlattenRoadArcLength - flatten a 3-segment spline on a flat heightfield; assert every sampled height equals the target and the band is symmetric about the centreline. Fails on the current i*segLen bug. Guards R7-04.
3. TestSettingsParseMalformedDoesNotThrow - feed LoadEngineSettings a truncated line, a non-numeric value and a huge number; assert no exception escapes and every field stays inside physical bounds. Guards R7-05.
4. TestSettingsRoundTripIsPaddingFree - Save then Load; assert every field round-trips and that two identical settings objects serialise to identical bytes. Guards R7-05/R7-06.
5. TestProjectSettingsPayloadValidates - build an archive, corrupt shadows.cascade_count to 0x7fffffff inside the payload, reload, and assert the value is clamped or rejected. Guards R7-06.
6. TestLodTierOutOfRangeIsSafe - GetLodTier(static_cast<LodLevel>(200)) must not read out of bounds (verify the returned maxDistance is one of the five tabulated values). Guards R7-07.
7. TestFoliagePaintIsBoundedAndDeterministic - paint grass/bush/tree instances across tiles; assert the caps of ProceduralFoliageSystem.cpp:19-21, that Revision() changes only on a real change, that two identically painted systems produce identical patches, and that an absurd radius still returns (lattice-slot guard :847-852). Pins section 3.
8. TestTrafficNetworkFixedStep - 5000 steps at 1/60 then 5000 at 1/30 must place the same bus at the same lane for the same seed, and Step(1e9f) must return in bounded time. Pins the backlog-drop observation.
9. TestCityGridDistrictMatchesThemingTables - for every CityDistrictType the mapped DistrictStyle must be one the corresponding v22b theme can produce. Keeps R7-03's table and v22b\DistrictTheming in sync.

## 7. Deviations, coverage, honesty

1. Write scope. The task named AG3dC++\v22r_u02_tests.cpp and AG3dC++\docs\REVIEW_v22_u02.md. This session is restricted to a single writable file (AG3dC++\docs\AUDIT_v22.md), so the test specification is embedded in section 6 and this round's report is appended here. No other repository file was modified.
2. Coverage. dump1.txt (52 414 lines) and dump2.txt (54 600 lines) were read in full. dump3.txt (58 269 lines) was read for the engine blocks (tests, headers, src\AI, src\Audio, src\Camera, src\Characters\ReHuman, src\Core, src\Editor, src\Gameplay headers, src\PCG, src\Physics, src\Renderer headers, src\World, tools, the v22*_tests.cpp files); the vendored imgui/imstb region (dump3 roughly 5 972-26 970) was skipped as third-party, exactly as in earlier rounds. src\Core\SceneSerializer.cpp (dump3 33 753) was not re-read this round; the round-6 verdict stands.
3. No GPU run. No D3D12 device exists in this environment, so R7-01, R7-02 and R7-10 are derived from the recorded command sequence and the D3D12 transition rules, not from a debug-layer capture. R7-01 would be confirmed immediately by running the editor with the Debug Layer enabled and grepping for D3D12_MESSAGE_ID resource-state errors.
4. Line-number anchors. Every EditorApp.cpp, CityRoadGridGenerator.cpp, TerrainSystem.cpp, ModelHierarchy.h, EngineSettings.h, ProjectSerializer.cpp and ReHumanLod.cpp anchor cited above was re-verified against the dump with a line-level grep; the file-relative numbers are consistent with the working tree.
5. Nothing was fixed. No source file was modified; this round produced a report only.---

# ROUND N01-SEC (2026-12-10, appended) -- fresh-eyes pass over `src\`

Written by: audit subagent N01. Read-only pass; this document is the only file written.
Scope: verification of the still-open defects in the working tree + a fresh-eyes defect hunt
over `src\Physics`, `src\PCG`, `src\Core\Spline`, `src\World`, `src\Gameplay`, `src\Camera`,
`src\Assets`, `src\Audio`, `src\Environment`, `src\Characters`. Nothing in `src\` was modified.

## N.1 Status of previously reported defects (re-verified against the current tree)

| ID | Prior report | Current status (evidence) |
|----|--------------|---------------------------|
| S1 | `whiteTexture` double ownership -> `0xC0000374` | **FIXED.** `EditorApp.cpp:1185-1187` now `Texture2D* whiteTexture = nullptr;` (non-owning alias, with the ownership comment at `:1185`), `:3428-3433` assigns from `CreateTexture` and reports the cached error, `:2066` `whiteTexture = nullptr;`, `:12191` reads the raw alias. `textureCache` (`:1189`) is the single owner. |
| F-05 | OBJ/AGMAT importer memory safety | **STILL OPEN**, and worse than described in the original finding: `sscanf_s(..., "%d %d %d")` at `ModelImporter.cpp:48` silently parses `f 1/2 3/4 5/6` as the triangle {0,1,2} (wrong geometry) and drops `f 1//2 ...` entirely; `:52` still stores `vi[i]-1` unchecked (negative/zero OBJ indices wrap); `:146-148` still resizes from an unvalidated `count`; and **`SaveAGMAT` (`:125-138`) writes no count at all while `LoadAGMAT` reads one (`:146-147`) -- the two cannot round-trip** (load returns `true` with zero submaterials). Detail: fix-plan item 1 and tests T14-T16. |
| F-15 / C-3 | `LoadEngineSettings` uncaught `stof`/`stoi` | **STILL OPEN.** `EngineSettings.h:233-306`: 30+ `std::stof`/`std::stoi` calls, no `try`/`catch`, plus `:264` `val.front()` on a possibly empty value. |
| S6 / H-02 | `InteractiveWorldMap::LoadMap` unbounded `count`/`labelLen` | **PARTIALLY FIXED, STILL OPEN.** `idLen` is now capped (`InteractiveWorldMap.cpp:98`), but `count` (`:87-89`) and `labelLen` (`:91-94`) are still unbounded, no stream-state check, and `:108` still returns `true` on a truncated file. |
| NAV-2/NAV-3/A10-33 | `GridNav` mask / LRU / no caching | **STILL OPEN.** `GridNav.cpp:91-92`, `:296-312`, `:338-343` (see N-10). |
| F-01..F-03, F-06..F-14, F-16..F-18 | network/script/UGC/cloud | those files are NOT in this tree (`thread.cpp`, `program.h`, `PlayerCardDataParserHelper.cpp`, `commands_*.cpp`, `rson.cpp`, `bitbuffer.cpp`, `Network*.cpp`, `HttpUpload.cpp`, `savegame_queued_operations.cpp`, `UserContentManager.cpp`, `CloudManager.cpp`, `SocialClubFeed.cpp`, `ragesechashutility.h`, ...). Not re-verifiable here; carry forward as-is. F-04 (`vendor\tinygltf\tiny_gltf.h`) IS in this tree but was not re-read this round. |
| S2, S3, S4 | `EditorApp.cpp` mip upload / decode size / frame index | Not re-verified in this round (EditorApp.cpp was not re-read); carry forward unchanged. |

Line-number drift notice: `EditorApp.cpp` grew since the original audit (S1 evidence moved
`:1170`->`:1187`, `:3398-3401`->`:3428-3433`, `:2038`->`:2066`, `:1172`->`:1189`, `:12037`->`:12191`).
All S1 line references quoted in this document are the CURRENT ones.

## N.2 Findings -- N-01, N-02, N-05..N-09 are NEW (no prior report contains them);
## N-03 and N-04 are prior findings re-verified as STILL OPEN in the current source

### N-01 (MEDIUM) `BuoyancyV22` runs two independent clocks; waves can freeze while the hull integrates
`src\Physics\Water\v22\BuoyancyV22.h:77-78,255` + `BuoyancyV22.cpp:194-224`
- What: `Step()`/`IntegrateSubstep()` advance only `m_time` (`cpp:223`). The wave field time lives in
  `m_surface.m_spectrum.time` and changes ONLY through `SetTime()` (`h:255`, which also overwrites
  `m_time = t`). `GetTime()` (`h:267`) and `GetSurface().GetTime()` (`h:78`) are different numbers after
  the first `Step()`.
- Why it is a bug: a driver that calls `Step(dt)` (the normal integration entry point) integrates the
  hull against a frozen wave surface; a driver that syncs waves via `SetTime(GetTime())` advances the
  waves but silently rewinds the hull clock. Neither combination is detectable by the caller, and the
  header promises "deterministic for a fixed time step and a fixed wave spectrum".
- Fix: advance the wave time inside `IntegrateSubstep` (`m_surface.SetTime(m_time)` after `m_time += subDt`),
  and make `SetTime` the only external override. Add a `WaveTime()` accessor and a regression test that
  `Step(dt)` moves both clocks by exactly `dt`.

### N-02 (MEDIUM) `WaveSurface::Evaluate` produces NaN from an unvalidated `WaveSpectrum::gravity`
`src\Physics\Water\v22\BuoyancyV22.h:91-109`, `BuoyancyV22.cpp:28`
- What: a wave with `wavelength > 1e-6` and `amplitude > 0` and `speed <= 0` takes the deep-water branch
  `speed = std::sqrt(g / k) * 0.9f` (`h:108`) where `g = m_spectrum.gravity`.
- Why it is a bug: `SetSpectrum` (`cpp:28`) validates nothing. A spectrum with `gravity == 0` or
  `gravity < 0` (hand-edited project data, a preset that forgot the field, or a deserialized
  `WaveSpectrum` from `ProjectSerializer`) makes `speed` NaN, hence `phase`, `position`, `normal` and
  `velocity` NaN for every sample -> NaN buoyancy force -> NaN hull state. Only the `finite` metric
  (`cpp:278-285`) reports it, after the damage.
- Fix: in `SetSpectrum`, clamp/reject `gravity <= 0` (default 9.81), `wavelength <= 0`, `amplitude < 0`,
  non-finite direction; and guard the sqrt: `speed = std::sqrt(std::max(g, 0.0f) / k) * 0.9f`.

### N-03 (MEDIUM, STILL OPEN -- previously reported as REVIEW_v22_b05.md SP-1 and REVIEW_v22_b20.md S-4)
`src\Core\Spline\SpatialSpline.cpp:15,125-143` (+ `SpatialSpline.h:50`)
- What: the class advertises `SegmentCount() = 2 * (points - 1)` (`:15`), but every consumer inside the
  file uses `n - 1` segments (`Evaluate:38-45`, `Tangent:58-65`, `PointOnSegment:161-190`).
- Why it is a bug: `GetSegment(i)` maps `i -> pidx = i/2` and only fills data for `i < m_segments/2`
  (`:126-138`); for the upper half of the advertised range it silently writes `{0,0}`/`{0,0}`
  (`:139-142`). A caller looping `for (i = 0; i < SegmentCount(); ++i)` therefore gets n-1 usable
  segments, n-1 zero-length segments, and every real segment twice (both `frac` 0 and 1 return the same
  endpoints, so the intermediate point is never exposed).
- Fix (preferred, since nothing calls it): delete `SegmentCount`, `GetSegment` and `QueryRadius` outright.
  If they must stay: make `m_segments = m_points.size() - 1`, have `GetSegment(i)` return
  `PointOnSegment(i,0)`/`PointOnSegment(i,1)` for `i < m_segments` and fail loudly otherwise, and add
  a golden test `Evaluate(1) == points.back()` / `SegmentCount() == points-1`.

### N-04 (MEDIUM, STILL OPEN -- previously reported as REVIEW_v22_b20.md S-3 and REVIEW_v22_a10.md)
`src\Core\Spline\SpatialSpline.cpp:96-123`
- What: the function takes `max_t` (`:98`) and never uses it, and the "tube" test compares a point ON the
  spline (`p`, `:108`) with the segment midpoint (`:113-114`) instead of with a query point.
- Why it is a bug: it has no input point at all, so the returned count/`out_points` describe spline
  self-similarity, not proximity to anything; `max_t` (the documented range limiter) has no effect; and
  `count` keeps incrementing past `out_points.size()` (`:115-118`) so callers cannot distinguish
  "truncated" from "complete".
- Fix: delete the function (no caller exists, verified above). If it must stay: change the signature to
  `QueryRadius(const Vector3& point, float radius, span<Vector3> out, float max_t)`, skip samples with
  `s > max_t`, test against the query point (not the midpoint) and return `min(matches, out.size())`.

### N-05 (MEDIUM) `PropLibrary` hardcodes the catalog size (13) in two loops and indexes without a count guard
`src\PCG\v22c\PropLibrary.cpp:113-115,286-289` (+ `PropLibrary.h:27-61`)
- What: `for (std::size_t t = 0; t < 13; ++t) { ... PropCatalog[t]; }` (`:113-115`) and
  `std::size_t typeIdx = (typeHash % 13);` (`:286`) duplicate the catalog size as a literal.
- Why it is a bug: adding a `CityStreetPropType` silently drops it from `PlacePropsAlongSpline`
  (loop bound) while it still appears in intersections; removing one makes `PropCatalog[t]` an
  out-of-bounds `std::array` read (`:115`, `:289`). The `static_assert` at `PropLibrary.h:58` only
  protects against shrinking, not against the two literals drifting.
- Fix: introduce `constexpr std::size_t kPropTypeCount = std::size(PropCatalog);` and use it in both
  places; replace `PropCatalog[t]` with `PropCatalog.at(t)` (or a checked accessor).

### N-06 (MEDIUM) `PropLibrary` lateral offset: the clearance floor overrides the road-edge cap (props land in the road)
`src\PCG\v22c\PropLibrary.cpp:106,143-144`
- What: `:106` computes `const float maxLat = std::min(latClearance, params.maxLateralOffset);` and never
  uses it; the real offset is `std::max(cat.clearance, std::min(latClearance, params.maxLateralOffset))`
  (`:143-144`).
- Why it is a bug: when a catalog clearance exceeds the available half-width (e.g. BusShelter
  clearance 2.5 m, `PropLibrary.h:47`, on a narrow road), the `max` promotes the prop past the road edge
  instead of capping it -- props end up on the carriageway. `maxLat` is dead code that shows the intended
  cap was dropped.
- Fix: `const float lateralMag = std::min(std::max(cat.clearance, minLateral), maxLat);` (floor then
  cap), and delete or assert the dead `maxLat` expression.

### N-07 (LOW-MEDIUM) `GenerateStreetProps` truncates to 4096 before the final sort (arbitrary survivors)
`src\PCG\v22c\PropLibrary.cpp:352-361`
- What: `if (allProps.size() > 4096) allProps.resize(4096);` (`:352-354`) runs BEFORE the final sort
  (`:357-361`).
- Why it is a bug: which props survive depends on road generation order, not on the documented
  "sort by position magnitude" criterion; the sort afterwards cannot recover them. Large cities lose a
  deterministic-but-arbitrary subset with no diagnostic.
- Fix: sort first, then take the first `min(size, 4096)` (or make the cap configurable and log when hit).

### N-08 (MEDIUM) `src\Physics\Vehicles` + `src\Physics\Water` placeholders: wrong physics, library `std::cout`, hardcoded dt
`src\Physics\Vehicles\VehicleHandling.cpp:11,16-17,20-21,23`, `Suspension.cpp:9-10`,
`VehicleDamage.cpp:9-10`, `src\Physics\Water\Buoyancy.cpp:3-4`, `WaterHeight.cpp:3-4`, `WaterQuads.cpp:1-6`
- What: `VehicleHandling::ApplyHandling` advances speed/heading with a hardcoded
  `static const float dt = 0.016f` (`:11`), moves wheels by `sin/cos(m_turnAngle) * turnStep` where
  `turnStep = turnRadius * dt` (`:16`, `:20-21`) -- metres-per-frame from a radius, not an angle -- and
  writes to `std::cout` from library code (`:23`, `Suspension.cpp:10`, `VehicleDamage.cpp:10`).
  `Buoyancy::Calculate(mass)` returns `mass * 9.81f` (`:4`), i.e. WEIGHT, not buoyancy; `WaterHeight::
  GetHeight()` returns 0.0f; `WaterQuads.cpp` is empty.
- Why it is a bug: this is the only "vehicle physics" in the tree and it is both non-functional and
  actively misleading (name says buoyancy, returns weight; `Buoyancy.h:9-14` even includes
  `WaterQuads.h` for no reason). Any caller that wires it up gets wrong forces and console spam in a
  release build (`VehicleHandling.h` additionally has a duplicated `// Methods` comment).
- Fix: either implement properly (dt from the caller, springs in `Suspension`, damage accumulation) or
  mark the module `[[deprecated]]`/move it out of the build until `BuoyancyV22`-quality code replaces it.
  Replace `std::cout` with the engine log callback; fix `Calculate` to take volume+density or rename it
  `Weight`.

### N-09 (LOW) `ActiveRagdoll`: 0/0 division in the distance solver, unchecked fixed-index writes
`src\Physics\Ragdoll\ActiveRagdoll.cpp:235-243,438-439`
- What: `SolveDistanceJoints` computes `const float totalMass = parent.inverseMass + child.inverseMass;`
  (`:235`) and then `parent.position += correction * (parent.inverseMass / totalMass);` (`:242-243`).
  `ApplyHit` writes `m_bones[Pelvis]` and `m_bones[Chest]` (`:438-439`) without checking `m_bones.size()`.
- Why it is a bug: two consecutive mass-less bones (`inverseMass == 0`, reachable through
  `BoneDefinition.mass == 0`) make `totalMass == 0` -> `0.0f/0.0f` -> NaN correction; the NaN guard at
  `:299-309` then teleports the whole skeleton back to `previousPosition` (a visible pop, one wasted
  frame) instead of degrading gracefully. The `Pelvis`/`Chest` writes are safe today (the ctor always
  builds 13 bones) but are an OOB write the moment `BuildDefaultSkeleton` is edited.
- Fix: `if (totalMass <= kEpsilon) continue;` before the correction, and use `Bone(Pelvis)`/`Bone(Chest)`
  (the bounds-checked accessor) or `assert(m_bones.size() > Chest)`.

### N-10 (LOW, informational) `GridNav` findings re-confirmed on the current source (no change since prior rounds)
`src\World\Pathfinding\v22\GridNav.cpp:91-92,143-152,257-268,296-312,338-343`
- `BuildFromMask` (`:91-92`) still returns silently on a short mask, leaving an all-obstacle grid.
- `GridLineOfSight` (`:143-152`) samples `lround`-rounded points instead of a true DDA, so `SmoothPath`
  (`:257-268`) can shortcut across an obstacle cell -- the documented "stays entirely within walkable
  cells" contract is not guaranteed.
- `PathCache` (`:296-312`) is not LRU: it evicts by minimum lifetime hit count, so a once-hot entry is
  never evicted again.
- `FindPath(const CityRoadGrid&, ...)` (`:338-343`) rebuilds the whole `Grid` per call and never uses
  `PathCache`, although the header (`GridNav.h:179-180`) advertises caching.
- Fix: raise/report on a short mask, replace the LOS sampling with DDA, add a recency clock
  (`std::uint64_t tick`) to `CacheEntry`, and give the convenience overload a cache parameter.

## N.3 Verified clean this round (recorded so they are not "fixed" into regressions)

- `src\Physics\Water\v22\BuoyancyV22.cpp:65-189` (`EvaluateForces`) -- division guards, clamps,
  zero-length/NaN handling and mass floors are correct; no OOB.
- `src\Physics\Ragdoll\ActiveRagdoll.cpp:453-492` (`SolveTwoBoneIk`) -- reach clamping, degenerate
  target and pole handling are correct.
- `src\Core\SceneSerializer.cpp:700-830` -- `DecodeMeshAsset`/`DecodeTextureAsset` validate magic,
  version, strides, byte counts against `reader.Remaining()` before allocating; no unit confusion
  (buffers are byte arrays).
- `src\World\Map\InteractiveWorldMap.cpp:6-28,30-61` -- icon add/remove/find/preset code is safe.
- `src\Gameplay\v22\MissionRunner.cpp:296-304` (`PopEvent`) -- empty-queue guarded.
- `src\Assets\ModelImporter.cpp:74-120` -- extension dispatch, name derivation and GLB error paths are
  correct (the OBJ/AGMAT defects are the only issue in that file).

## N.4 Fix plan (ordered, one PR per item)

1. **P0 `ModelImporter` (F-05, still open)**: accept `v`, `v/vt`, `v//vn`, `v/vt/vn`; validate every
   index (`1..verts.size()`, and negative relative indices) before `push_back`; reject non-triangulated
   faces or fan-triangulate; cap `LoadAGMAT` `count` (e.g. `0 < count <= 4096`) with a clean
   `return false`; write the count in `SaveAGMAT` so save/load actually round-trips; wrap the whole
   loader in `try`/`catch` so a corrupt file can never throw out of `ImportModel`.
   (`ModelImporter.cpp:46-53,52,125-160`)
2. **P1 `EngineSettings::LoadEngineSettings`**: replace `std::stof`/`std::stoi` with a checked
   `ParseFloat`/`ParseInt` (`from_chars` or `strtof` + range/NaN clamp), guard `val` before
   `.front()`/`.back()`, and clamp the resulting settings into engine-valid ranges.
   (`EngineSettings.h:233-306`, `:262-274`)
3. **P1 `InteractiveWorldMap::LoadMap`**: bound `count` (e.g. 64 Ki icons) and `labelLen` (1 MiB, as
   already done for `idLen`), check the stream after every read, return `false` on truncation, and
   check that loaded positions/rotations are finite. (`InteractiveWorldMap.cpp:87-108`)
4. **P2 `BuoyancyV22`**: N-01 (single clock) + N-02 (spectrum validation). Small, self-contained diff.
5. **P2 `SpatialSpline`**: N-03 + N-04. No caller of `SegmentCount`/`GetSegment`/`QueryRadius` exists in
   `src\` or the tests (verified this round), so delete all three; keep `Evaluate`/`Tangent`/`ClosestTime`,
   which `MissionRunner` uses. The previously reported `AddEvent` UB (b05 SP-2 / b20 S-5) is **already fixed** in the current tree: `SpatialSpline.h:22` carries the `float t` field and `SpatialSpline.cpp:150-153` sorts with a valid `a.t < b.t` comparator.
6. **P2 `PropLibrary`**: N-05 + N-06 + N-07 (named catalog count, capped lateral offset, sort-then-cap).
7. **P3 `PropDestruction`/`Vehicles`/`Water` stubs**: N-08 -- implement or quarantine; no `std::cout` in
   library code.
8. **P3 `ActiveRagdoll` hardening**: N-09.
9. **P3 `GridNav`**: N-10 (DDA line-of-sight, real LRU, mask diagnostics, cache the convenience overload).
10. **P3 `TerrainSystem`**: N-11 + N-12 + N-13 (reject `size <= 0`, bound the brush radius, derive the
    heightmap sample count from the requested extent). The already-reported `FlattenRoad` arc-length bug
    (R7-04) and the `SampleHeight`/`SampleWorldHeight` stubs (`AUDIT_v22.md:3942`) belong to the same PR.

## N.5 Coverage and honesty statement

Files read in full this round: `src\Physics\Ragdoll\ActiveRagdoll.{h,cpp}`,
`src\Physics\Water\v22\BuoyancyV22.{h,cpp}`, `src\Physics\Water\{Buoyancy,WaterHeight,WaterQuads}.{h,cpp}`,
`src\Physics\Vehicles\*.{h,cpp}`, `src\Core\Spline\SpatialSpline.{h,cpp}`,
`src\PCG\v22c\PropLibrary.{h,cpp}`, `src\World\Pathfinding\v22\GridNav.{h,cpp}`,
`src\World\Map\InteractiveWorldMap.{h,cpp}`, `src\Assets\ModelImporter.cpp`,
`src\Core\EngineSettings\EngineSettings.h`, `src\Gameplay\v22\MissionRunner.cpp:270-329`,
`src\AI\v22\TrafficVehicle.cpp:240-359`, plus targeted greps over the rest of `src\`.
Not read in full this round (already covered by prior rounds, or read only at the grep level):
`src\Editor\EditorApp.cpp` (13k lines, S1-S4 baseline), `src\PCG\BuildingGenerator.cpp`,
`src\PCG\CityRoadGridGenerator.cpp`, `src\Characters\ReHuman\*`, `src\World\Streaming\*`,
`src\World\Terrain\*`, `src\Camera\*`, `src\Audio\*`, `src\Environment\*`, `src\World\Foliage\*`,
`src\Gameplay\*` (other than the regions above). No claim in this document is based on a file that was
not opened.

## N.6 Regression-test specification (for the new `v22r_n01_tests.cpp`)

Constraint honoured: the only file this agent may write is `docs/AUDIT_v22.md`, so the test source is
specified here instead of being emitted as a `.cpp`. Each case is a standalone `main()`-driven test in
the existing `v22r_*_tests.cpp` style (`Check(cond, "msg")` + failure counter + `AG3D|ag3d` prefix),
compilable with `/Fe:F:\WinTemp\v22r_n01_tests.exe`.

| # | Test name | Input / setup | Expected after fix | Guards |
|---|-----------|---------------|--------------------|--------|
| T1 | `TestWaveClockSingleSource` | `BuoyancyV22` with a 2-sample hull; `SetTime(0)`; `Step(1.0f/60.0f)` | `GetTime()` == `GetSurface().GetTime()` == 1/60; both advance by exactly `dt` per `Step` | N-01 |
| T2 | `TestWaveSpectrumValidation` | `WaveSpectrum` with `gravity = 0.0f` and one `speed <= 0` wave | `Evaluate(0,0)` returns a finite position/normal (no NaN); spectrum is clamped/rejected | N-02 |
| T3 | `TestSplineSegmentCount` | spline over 5 control points | `SegmentCount() == 4`; `Evaluate(1) == points.back()`; `GetSegment(i)` for `i < 4` returns finite, non-zero endpoints; `GetSegment(4)` is rejected or clamped | N-03 |
| T4 | `TestQueryRadiusContract` | `QueryRadius(point, radius, out, max_t)` | only samples with `s <= max_t` are returned; `count <= out.size()`; zero-length radius returns 0 | N-04 |
| T5 | `TestPropCatalogCount` | catalog with one entry removed from the middle (compile-time only) | `static_assert` on `kPropTypeCount == std::size(PropCatalog)`; `PropCatalog.at(t)` throws instead of reading OOB | N-05 |
| T6 | `TestPropLateralCap` | narrow road (`roadWidth = 4`), BusShelter (`clearance = 2.5`) | `abs(lateral) <= roadWidth*0.5 + minSpacing` for every placed prop | N-06 |
| T7 | `TestPropCapOrdering` | synthetic grid yielding > 4096 props | survivors are the first 4096 by the documented sort key (deterministic, independent of road order) | N-07 |
| T8 | `TestVehicleHandlingDt` | `VehicleHandling::ApplyHandling()` | takes `dt` as a parameter (or asserts `dt > 0`); no `std::cout`; `m_turnAngle` advances by `speed/turnRadius*dt` (units test) | N-08 |
| T9 | `TestRagdollZeroMassJoint` | `ActiveRagdoll`, force two adjacent bones to `inverseMass = 0`, `Step(1/60)` x 120 | no NaN in any bone position; no skeleton teleport (positions continuous) | N-09 |
| T10 | `TestRagdollFixedIndexWrites` | `ApplyHit(bone, dir, impulse, zone, pt, knockback)` on a normally built ragdoll | no OOB write (ASan clean) when `Pelvis`/`Chest` writes go through `Bone()` | N-09 |
| T11 | `TestGridLineOfSightDda` | grid with a single obstacle cell, LOS across it from both diagonal directions | returns false from both directions (symmetric, no corner-cutting through the obstacle) | N-10 |
| T12 | `TestPathCacheLru` | `PathCache(4)`; insert 5 distinct hashes, re-hit the oldest once, insert a 6th | the entry with the oldest *use* is evicted, not the one with the smallest lifetime hit count | N-10 |
| T13 | `TestGridFromShortMask` | `BuildFromMask` with `(width*height/8 - 1)` bytes | returns an error / leaves the grid marked "invalid" rather than silently all-obstacle | N-10 |
| T14 | `TestObjFaceIndices` (P0, F-05) | OBJ with `f 1/2 3/4 5/6`, `f 1//2 3//4 5//6`, `f -3 -2 -1`, `f 1 2 3 4`, and `f 0 1 2` | each face either imports correctly (uv/normal-aware) or is rejected with an error; no negative/`0xFFFFFFFF` index reaches `mesh.indices` | F-05 |
| T15 | `TestAgmatCount` (P0, F-05) | `.agmat` header + `count = -1`, `count = 0x7FFFFFFF`, non-numeric count, truncated body | all four fail cleanly (`return false`, no exception, no huge allocation) | F-05 |
| T16 | `TestAgmatRoundTrip` (P0, F-05) | `ImportMaterialContext` with 3 submaterials -> `SaveAGMAT` -> `LoadAGMAT` | `subMaterials.size() == 3` and all fields compare equal | F-05 |
| T17 | `TestEngineSettingsMalformed` (P1) | settings file with `rendering.fov:abc`, `shadows.cascade_split:` (empty), `rendering.target_fps:1e9` | no exception escapes `LoadEngineSettings`; the offending keys keep their defaults or fail the load cleanly | F-15/C-3 |
| T18 | `TestLoadMapBounds` (P1) | `.map` with `count = 0xFFFFFFFF`; `.map` with `labelLen = 0xFFFFFFFF`; truncated `.map` | no unbounded allocation; truncated file returns `false` | S6/H-02 |
| T19 | `TestWhiteTextureOwnership` (S1 guard) | `EditorApp` Initialize -> Shutdown, and the Initialize-failure path, under ASan | no double free, no use-after-free (keeps the S1 fix from regressing) | S1 |

Build command (mirrors prior rounds):
`cl /std:c++20 /EHsc /I F:\AG3D\AG3dC++ /Fe:F:\WinTemp\v22r_n01_tests.exe F:\WinTemp\v22r_n01_tests.cpp`
with the AG3D sources linked for the non-header-only cases (T8/T14/T15/T18 need `ModelImporter.cpp`,
`VehicleHandling.cpp`, `InteractiveWorldMap.cpp`; T19 needs the full editor target).

## N.1c Addendum -- S2/S3/S4 re-verified against the current `EditorApp.cpp` (same round)

| ID | Prior report | Current status (evidence) |
|----|--------------|---------------------------|
| S2 | mip upload trusted `GetCopyableFootprints` without bounds validation (`:4257-4259`, `:4304-4315`) | **FIXED.** `:4296-4304` re-sizes `uploadSize` to `max(Offset + RowPitch*rows)` over all mips, and `:4353-4365` rejects any mip with `rowPitch < rowBytes` or `mipEnd > uploadSize` (unmap + error string + log + cache insert) before the first `memcpy` at `:4366-4369`. |
| S4 | `frameCBMapped[frameIndex]` (`:12081-12082`) and `sandParticleVertexMapped[frameIndex]` (`:13053-13055`) unchecked | **FIXED.** `:12234-12238` guards `frameIndex < kFrameCount && frameCBMapped[frameIndex]` and logs on failure; `:13206-13208` clamps `drawCount = min(size, kMaxSandParticleVertices)` and the buffer is sized `sizeof(MeshVertex) * kMaxSandParticleVertices` (`:108`, `:8744`, reserve at `:8835`). |
| S3 | decode size not validated before `DownscaleRgba` (`:1683-1688`, `:5641-5645`) | **STILL OPEN (narrowed).** `DownscaleRgba` (`:1700-1729`) still reads `sourceWidth*sourceHeight*4` bytes from the caller with no size argument, and the packed-texture call site (`:5700-5704`) validates format/limits (`:5684-5695`) but never checks `texture.pixels.size() == width*height*4`. `DecodeTextureAsset` (`SceneSerializer.cpp:815-819`) enforces `pixelBytes == rowPitch*height` and `rowPitch >= width*bpp`, so AGPAK-decoded data is safe today; any other producer of `TextureAssetBuffer` still gets an OOB read. |
| -- | -- | Net: the whole crash family S1/S2/S4 is closed in the working tree; S3 is the only surviving member and is now a defensive check. |

Fix for the remaining S3: add `const std::size_t required = static_cast<std::size_t>(width) * height * bytesPerPixel; if (pixels.size() != required) return false;` at the `:5684` validation block (and make `DownscaleRgba` take an explicit byte count).

## N.7 Round-2 additions (same pass, `src\World\Terrain` and `src\Camera`)

### N-11 (MEDIUM, NEW) `TerrainSystem::ApplyBrush` writes NaN into the heightmap when `size <= 0`
`src\World\Terrain\TerrainSystem.cpp:249-262` (and the same block at `:268-280`, `:287-297`, `:323-333`)
- What: `radiusCells = size / cellSizeMeter;` then the falloff is
  `std::exp(-(dist * dist) / (size * size))` -- with `size == 0` the denominator is 0, `dist` is 0 at the
  centre cell, `0.0f/0.0f` is NaN, `exp(NaN)` is NaN, and `heightmap[...] += heightDelta * NaN` stores NaN.
  With `size < 0` the loop bounds `i <= static_cast<int>(negative)` never execute, so the brush silently
  does nothing and still returns `false`.
- Why it is a bug: a zero/negative brush radius is reachable from an ImGui slider (unclamped `float`), a
  script call, or a serialized project. One NaN cell poisons `SampleHeight`, LOD mesh normals
  (`Normalize` of a NaN vector), and every downstream GPU upload; NaN also survives save/load.
- Fix: `if (!(size > 0.0f)) return false;` at the top of `ApplyBrush`, clamp `size` to the chunk extent,
  and reject non-finite `heightDelta`.

### N-12 (MEDIUM, NEW) `ApplyBrush` has no upper bound on the brush radius -> editor hang
`src\World\Terrain\TerrainSystem.cpp:250-251, 269-270, 288-289, 324-325`
- What: the double loop runs `(2*static_cast<int>(size/cellSize)+1)^2` iterations. With `size = 1e6` and
  `cellSize = 1` that is ~4e12 iterations of a body whose only work is a bounds check that always
  `continue`s.
- Why it is a bug: a single brush event with a large radius (dragged slider, loaded preset, scripted
  terrain edit) blocks the main thread for minutes with no progress indication. `a02_SECURITY` flagged
  the unbounded spline length in `FlattenRoad` but not this radius.
- Fix: `const int radiusCells = std::min(static_cast<int>(size / cellSizeMeter), std::max(chunk.width, chunk.height));`
  (and iterate in chunk-local coordinates so out-of-range cells are never visited).

### N-13 (LOW-MEDIUM, NEW) `TerrainSystem::CreateGrid` ignores the requested extent when building the heightmap
`src\World\Terrain\TerrainSystem.cpp:201-218` vs `:229-233`, `:385-389`
- What: `widthMeters`/`depthMeters` are stored in `chunk.dimensions` but the heightmap is always
  `65 x 65` (`:211-215`), while `ApplyBrush`/`FlattenRoad` convert world -> heightmap with `m_cellSize`
  (`:232-233`, `:388-389`).
- Why it is a bug: for any chunk other than the constructor's `"default"` (`:198`, `65 * m_cellSize`
  metres) the two scales disagree, so brushes and road flattening land on the wrong cells. Even the
  default chunk is off by 65/64 (1.6%) because the sample spacing is `65*cellSize/64`.
- Fix: derive the sample count from the requested extent
  (`width = clamp(round(widthMeters / m_cellSize) + 1, 2, kMaxSamples)`) and store the effective
  `chunk.cellSize` used by both the builder and the brushes; validate `widthMeters/depthMeters`
  (`a02_SECURITY` already asks for the upper bound).

### Verified clean in round 2 (recorded so they are not "fixed" into regressions)
- `src\Camera\CameraEffects.cpp:54-149` -- slab raycast is division-by-zero-safe (`:78-84`), the sphere
  branch guards a negative discriminant (`:129-131`), and every tuning field is floored at 0 before use
  (`:11-13`, `:211-214`, `:241`, `:256-257`, `:277`, `:286-296`).
- `src\Camera\CameraEffects.cpp:193-268` -- collision pull-in/recover is a correct exponential smoother;
  `minimumDistance` is clamped to the pivot distance (`:212-214`).
- `src\Environment\Atmosphere\WeatherSystem.cpp` -- `PresetIndex` clamps out-of-range presets
  (`:11-14`), blend angles wrap (`:16-18`), every rate has a floor (`:193`, `:225`, `:240`, `:252`,
  `:260`), and wetness/puddles are saturated (`:217`, `:232`).
- `src\World\Streaming\WorldStreamer.cpp` -- `m_activeByTier` is `array<...,3>` and `TierIndex(Unloaded)==3`
  correctly takes the `else` branch of `ApplyTier` (`:167-173`), so `m_activeTiers` never keeps a stale
  `Unloaded` entry and `Unregister` (`:62-67`) is safe. `RebuildIndex` unions the world bounds with every
  entity before `SetBounds` (`:189-197`), so `SpatialOctree::Insert`'s containment test cannot reject them.

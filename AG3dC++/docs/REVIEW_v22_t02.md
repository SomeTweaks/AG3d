# AG3D v22 — REVIEW round t02

**Scope:** read-only review of `F:\AG3D\AG3dC++\src`, `F:\AG3D\AG3dC++\Editor`,
`F:\AG3D\AG3dC++\Shaders`, `F:\AG3D\AG3dC++\tools`, `F:\AG3D\AG3dC++\docs`,
`F:\AG3D\AG3dC++\CMakeLists.txt`, plus the three corpus dumps in
`F:\AG3D\Release\dumps\dump{1,2,3}.txt`.

**Files written:** this report and `F:\AG3D\AG3dC++\v22r_t02_tests.cpp`.
No engine source file was modified. Line numbers were captured against the
current working tree on the review date.

**Method.** The three dumps were read end to end (vendored third-party code —
`imgui*.cpp/h`, `imstb_*.h` — was sampled at both ends rather than line-audited
because it is not engine code). Every finding below was then re-verified against
the live tree with exact `path:line` citations; a finding is only reported when
the line could be read in the current source. Where the prior audit's finding is
now fixed, that is stated explicitly so the lead does not re-fix it.

---

## 1. Test deliverable

`F:\AG3D\AG3dC++\v22r_t02_tests.cpp` — self-contained (inline headers only),
compiles clean with MSVC 2026 `/std:c++20 /EHsc /W3`, 21 checks.

Build/run without CMake:

```
cmd /c ""%VSINSTALLER%\VC\Auxiliary\Build\vcvars64.bat" && cl /nologo /std:c++20 /EHsc /I F:\AG3D\AG3dC++\src F:\AG3D\AG3dC++\v22r_t02_tests.cpp /Fe:v22r_t02.exe" && v22r_t02.exe
```

Recommended CMake wiring (inside `if(BUILD_TESTING)`):

```cmake
add_executable(v22r_t02_tests v22r_t02_tests.cpp)
add_test(NAME v22r_t02_tests COMMAND v22r_t02_tests)
```

Check tags: `[OPEN]` = desired behaviour, **fails today, turns green with the
fix**; `[BUG]` = reproduces a defect, **passes today, starts failing once the
code is fixed**; `[OK]` = pins correct behaviour.

Current result: **21 checks, 4 failures** (`V1-open`, `F15a-open`,
`F15b-open`, `F05a-open`) — i.e. exactly the four open contract violations in
§5/§6 below.

---

## 2. Findings confirmed FIXED since the last audit round

These are listed so they are not re-worked.

| Finding | Status | Evidence |
| --- | --- | --- |
| S1 `whiteTexture` double ownership / `0xC0000374` | **Fixed** | `EditorApp.cpp:1187` `Texture2D* whiteTexture = nullptr;` (non-owning), `:3428` plain assignment, `:12191` no `.get()`, `:2066` `whiteTexture = nullptr;` instead of `reset()`. A repo grep for `.reset(<expr>)` in `src\Editor` no longer finds the aliased owner. |
| S2 mip footprint trusted without bounds check | **Fixed** | `EditorApp.cpp:4299-4304` grows `uploadSize` to the worst aligned row end; `:4353-4365` rejects `rowPitch < rowBytes` or `mipEnd > uploadSize` before every `memcpy`. |
| Editor per-frame scratch allocations | **Fixed** | Scratch containers hoisted to `Impl` members: `overlayLines` `:1181`, `overlayVisibleNodes` `:1182`, `visibleBuildingsScratch` `:1183`, `sandParticleDrawVertices` `:1247`; the render loop reuses them via `.clear()` at `:12937-12938`, `:13161`, `:13600-13601`, `:13664-13665`. |
| Grass texture path rebuilt per frame | **Fixed** | `grassTexturePath` cached once in `EnsureAssetLibrary` (`:4827`), used at `:12049-12051`. |
| Per-entity world matrix / conservative AABB | **Fixed** | Cached `inverseWorld`, `worldBoundsMin/Max`, `worldBoundsValid` are `Entity` members (`:288-295`) rather than per-frame locals. |
| `ProjectSerializer::BuildArchive()` TODO | **Fixed** | No `TODO`/`FIXME` remains anywhere under `src\`; all ten typed sections are count-prefixed (`ProjectSerializer.cpp:566-585`). |
| `v22rh/*.hlsl` were not HLSL | **Fixed** | All four now declare `VSMain`/`PSMain` (`vs_5_0`/`ps_5_0`) and no longer `#include <cstddef>`. |
| Sand / frame index upload guards | **Fixed** | `EditorApp.cpp:13203` guards `frameIndex < kFrameCount`; `:13206` clamps the particle vertex count to `kMaxSandParticleVertices`. |

---

## 3. PERF (frame-budget risks against the 33.3 ms / 30 FPS Series S contract)

No measured GPU capture was available, so every item below is a static
allocation / work-per-frame count, not a profiling result.

| # | Sev | Where | Issue | Fix |
|---|-----|-------|-------|-----|
| P-01 | **Med** | `src\Editor\EditorApp.cpp:13075` | `std::getenv("AG3D_NO_WATER_COPY")` is evaluated **inside the render path every frame** (an environment-block walk plus string compare on the hot path). The same shape is `:10873` `AG3D_RAYTEST`. | Cache all env probes once into `Impl` booleans during `Initialize()`, exactly as was already done for `AG3D_QUIT_AFTER`. |
| P-02 | **Med** | `src\Editor\Main\EditorMain.cpp:1591,1597,1612` | Three `std::getenv` calls per frame despite the comment at `:1610` claiming they are no longer per-frame. | Same one-time probe. |
| P-03 | **Med** | `src\Editor\EditorApp.cpp:7764-7869` | On every 8 m camera-grid crossing the sand LOD patch is rebuilt: `129x129` vertices x **5** `SampleTerrainHeight` calls (`:7796-7804`) = ~83 k height samples, plus a new D3D12 vertex+index buffer, in a single frame. | Hoist the 5 neighbour samples into a reuse loop (cache the row already sampled), or reuse the existing `GpuMesh` via `CreateUploadResource` overwrite instead of `CreateMesh`, and amortise across `terrainBuildsRemaining`-style per-frame budget like the partition cells already do (`:7903-7905`). |
| P-04 | **Med** | `src\Editor\EditorApp.cpp:12980-12981` | `UploadBuildingLod()` is called **inside the render loop**: it runs procedural building-mesh generation and `CreateCommittedResource` mid-frame. | Pre-warm every LOD off the render path (or budget N uploads/frame), as already done for terrain/grass/tree cells. |
| P-05 | Low | `src\Editor\EditorApp.cpp:13184` | `std::sort(sandDustDrawParticles...)` sorts particles with a comparator that recomputes squared distance on each comparison — `O(n log n)` recomputations. | Sort an index array keyed on a distance computed once. |
| P-06 | Low | `src\Editor\EditorApp.cpp:660-673` | OBJ face parsing heap-allocates **three** vectors per face line (`std::vector<std::string> tokens`, `std::vector<uint32_t> faceIndices`, `std::vector<XMFLOAT3> facePositions`). A 1 M-triangle OBJ costs ~3 M allocations at load. | Parse in place over `line.c_str()` with `strtol` (the code at `:678` already switches to that) and reuse members; drop the intermediate `tokens` vector. |
| P-07 | Low | `src\Characters\ReHuman\ReHumanLod.h:31` | `frameBudgetMilliseconds = 16.667f` hard-codes the **60 fps Series X** budget. The published Series S contract is 33.3 ms, so the ReHuman evaluator is over-restrictive by 2x on the minimum target platform. | Make the budget a tuning field (`ReHumanPerformanceBudget` already exists) and set the default per platform; `ReHumanPanel.cpp` labels should stop hard-coding "60 fps budget". |
| P-08 | Info | `src\Editor\Main\EditorMain.cpp:617,626,776,794,1661-1678` | Several `steady_clock::now()` calls per frame for profiling, always on. | Gate behind a debug flag. |

**Note on the budget:** there is still no automated `frameMs <= 33.3` gate.
`docs\TESTS_v22.md` records `gpu 15.6-19.3 ms, cpu ~0.6-1.0 ms` from a
single headless run on the dev GPU, which satisfies the budget on that machine
but is not a Series S / RDNA 3.5 measurement. Add the capture to
`tools\v22_verify.cmd` before claiming the contract.

---

## 4. Dead code / uncompiled translation units (bugs that are not shipping)

These do **not** affect the current build, but they are landmines for whoever
wires them up. Both files are absent from `CMakeLists.txt`.

- **`F:\AG3D\AG3dC++\WorldPartition.cpp` / `.h`** — the file cannot compile as
  written:
  1. `:3170-3181` `RegisterStaticMesh()` calls `GetOrCreateCell()` (which takes
     `std::unique_lock<std::shared_mutex>` on `m_cellsMutex`,
     `WorldPartition.cpp:3011`) and then locks **the same `m_cellsMutex` again**
     at `:3177`. `WorldPartition.h:212` declares a plain non-recursive
     `std::shared_mutex`, so the second lock self-deadlocks.
     `RegisterLPPEMesh()` `:3183-3195` repeats the pattern.
  2. `:2964-2967` releases `m_uploadBuffer`, which is never allocated anywhere
     in the file.
  3. The streaming thread (`:3198-3225`) invokes `request.onComplete(asset)` on
     a background thread while the caller has no way to synchronise with the
     render thread.
  4. `:2947-2951` clamps `loadRadiusCells`/`lodTransitionDistance` but nothing
     validates `vramBudgetBytes`.
- **`F:\AG3D\AG3dC++\FoliageSystem.cpp` / `.h`** — also not in the build and
  full of compile-breaking defects:
  1. `:653` calls `WorldPartition::WorldToCell(FoliageSystem::WorldToCell(...))`
     — `FoliageSystem::WorldToCell` is not declared in the header.
  2. `:654` uses `random<double>()`, `:688` uses `randomDouble(...)`, and
     `:723-726` `randomUniform(min,max)` forwards to `randomDouble(0.0f,1.0f)` —
     none of `random`/`randomDouble`/`randomUniform` exist.
  3. `:716` calls `clearAll()` while the class declares `ClearAll()`.
  4. `:656` reads `type.id` but `FoliageType` never sets it.
  5. `:639-648` pushes **25 identical** `"Grass"` entries (the loop is 5x5) —
     one type per grid cell is clearly unintended.
  6. `:663-671` copies the whole `m_instances` vector and sorts it every call
     (`RenderInstanced`) even though the loop body is empty.
  This file uses `rand`/`random`, so if it is ever compiled it also breaks the
  determinism contract. Recommendation: delete both `WorldPartition.*` and
  `FoliageSystem.*` from the source tree (the live path is
  `src\World\Terrain\LandscapeWorldPartition.*` and
  `src\World\Foliage\ProceduralFoliageSystem.*`), or move them behind a CMake
  option and fix them first.

- `src\World\Map\InteractiveWorldMap.cpp.new` — stray backup file in `src\`
  reported by the earlier audit; confirm it is still absent from the build.
- `src\PCG\BuildingGenerator.h:37` — `#include <random>` is unused (the
  generator uses its own `Rng`), keep it removed once the private RNG is gone.

---

## 5. Security review (round 2)

Trust model: `.agmat` / `.agproj` / `.AGSC` / `.AGPAK` / OBJ / glTF assets are
semi-trusted (they ship with the title but mod/UGC pipelines can supply them);
`.agproj` engine-settings files are user-editable. Everything below is a
memory-safety or integrity defect reachable from a file a user or mod can write.

| # | Sev | Where | Finding | Fix |
|---|-----|-------|---------|-----|
| **F-05a** | **High** | `src\Assets\ModelImporter.cpp:146-148` | `int count; f >> count; subMaterials.resize(static_cast<size_t>(count));` — a negative or absurd `count` becomes a huge `size_t`; `resize` throws `std::length_error`/`bad_alloc` and nothing on the load path catches it. There is also no per-material field-count validation against the remaining file size. | Reject `count < 0 \|\| count > kMaxMaterials`; parse with a checked cursor; wrap the loader in `try/catch(std::exception)` and report failure. |
| **F-05c** | **High** | `src\Assets\ModelImporter.cpp:52` | `mesh.indices.push_back(vi[i] - 1);` with `vi[i]` straight from `strtol`. `vi[i] == 0` wraps to `0xFFFFFFFF`; oversized indices are stored unchecked and consumed later as vertex indices (OOB read on the GPU upload / normal generation loop). Only the `f %d %d %d` grammar is parsed, so `v/vt` faces are silently dropped. | Validate `1 <= vi[i] <= vertexCount` for every index; parse the `v/vt(/vn)` forms. Note `ModelHierarchy.cpp:1548-1552` already does this correctly — reuse it. |
| **F-15a** | **Med-High** | `src\Core\EngineSettings\EngineSettings.h:246-306` | Every value is parsed with `std::stoi`/`std::stof` with **no try/catch**. A hand-edited or corrupted settings file throws `std::invalid_argument`/`out_of_range` straight out of the config-load path → `std::terminate`. | Wrap `LoadEngineSettings` in `try/catch(std::exception)`, fall back to `DefaultEngineSettings()` and log. |
| **F-15b** | **Med** | `src\Core\EngineSettings\EngineSettings.h:246-306` | No range validation: negative `cascade_count`, zero `fixed_time_step`/`max_substeps`, NaN `dof_fstop`, `fov = 1000000` all flow into the renderer and physics fixed step. | Per-key min/max table; clamp or reject; `std::isfinite` every float. |
| **F-15d** | Low | `src\Core\EngineSettings\EngineSettings.h:151-231` | `SaveEngineSettings` writes floats with the default 6-significant-digit stream precision, so `physics.fixed_time_step = 1/90` round-trips to `0.0111111` — a silent ~4e-9 error that becomes a real fixed-step mismatch. | `f << std::setprecision(std::numeric_limits<float>::max_digits10)`. |
| **F-16a** | Low | `src\Core\ProjectSerializer\ProjectSerializer.cpp:591-606` | `EngineSettings` is serialized/deserialized as a raw `std::memcpy` of the POD struct. This embeds compiler padding into the on-disk format, is not endian/word-size stable, and silently tolerates struct-layout drift. | Serialize field by field with explicit types and a version, as `SceneSerializer.cpp` already does (size caps, `std::isfinite`, strict remaining-bytes). |
| **F-16b** | Low | `src\Core\ProjectSerializer\ProjectSerializer.cpp:568-569` | `uint8_t payload_buffer[256]` is filled by `SerializeEngineSettingsPayload(..., sizeof(payload_buffer))` and the return value (`bytes_written`) is **not checked**. If `sizeof(EngineSettings)` ever exceeds 256 the payload is silently truncated to zero bytes and every saved project loses its settings without any error. | Check the return value; size the buffer from `sizeof(EngineSettings)` and `static_assert` the two agree. |
| **S-03** | **Med** | `src\Editor\EditorApp.cpp:1700-1738` and `:5684-5704` | `DownscaleRgba` reads `sourceWidth*sourceHeight*4` bytes from `source`. The `stbi_load` path (`:4459-4467`) is self-consistent, but the AGPAK path passes `texture.pixels.data()` with only `texture.width`/`height` checked — there is **no check that `texture.pixels.size() == width*height*4`** (`:5684-5695`). A hostile/corrupt `.AGPAK` gives a heap over-read. | Assert/validate the buffer size before `DownscaleRgba`, inside `DecodeTextureAsset` or at the call site. |
| **S-04** | **Med** | `src\Editor\EditorApp.cpp:4584-4593` | `BuildReHumanGpuMeshes` indexes `mesh.indices[submesh.indexStart + i]` and `mesh.vertices[idx]` with **no bounds check** on either. If submesh metadata is stale, or a mesh is edited while a character is bound, this is an OOB read feeding a GPU upload. | Explicit range checks (or `.at()`) and `continue`/fail on mismatch. |
| **P-01** | Low (dead) | `AG3dC++\WorldPartition.cpp:3170-3181, 3183-3195` | Non-recursive `std::shared_mutex` re-locked from the same thread → self-deadlock (see §4). | Take the lock once, or use a recursive mutex / restructure so `RegisterStaticMesh` does not call `GetOrCreateCell`. |
| **F-17** | Low | `F:\AG3D\AG3dC++\Website\index.html:146` | Public site advertises "DirectX 12 (SM 6.0+)" while the shipped engine targets `vs_5_0`/`ps_5_0` (`CMakeLists.txt`, `tools\validate_shaders.py`). Not a code vulnerability, but a contract/documentation mismatch that invites a shader-model regression. | Change the site text to SM 5.0. |

Verified **not** findings (checked and clean):
- `src\Core\SceneSerializer.cpp` — size caps, `std::isfinite` on every float,
  strict `Remaining()` checks. This is the reference implementation the other
  loaders should copy.
- `src\Editor\EditorApp.cpp:5684-5695` — the AGPAK texture header *is*
  validated (`bytesPerPixel`, `pixelFormat`, width/height against
  `numeric_limits<int>::max()`); only the pixel-buffer size is unchecked.
- `OpenWorldProject.cpp` `Save/Load` — full `IsValid()` gate with
  `std::isfinite`, `pitch` range, count caps and a strict EOF check.
- No `..` path traversal in any loader under `src\`; all paths come from
  `fs::path` concatenation against a fixed asset root.
- No `rand`, `srand`, `std::random_device`, `std::mt19937`, `time()`, or
  `GetTickCount()` anywhere in `src\`.
- `LPPE.cpp` `Simplify`/`AppendClusters` and `LPPEGpuMesh::Upload` validate
  index counts, cluster ranges and D3D12 input-assembler limits.

---

## 6. Determinism violations (round 3)

Contract: `ENGINE_DOCS.md` "Determinism Guidelines" — no `rand`/time in
simulation, all RNG through `DeterministicRng` explicitly seeded, `ApproxEqual`
for float comparisons, fixed/substepped timestep.

| # | Where | Finding | Fix |
|---|-------|---------|-----|
| **V1** | `src\PCG\BuildingGenerator.cpp:125-128` vs `src\Core\Math\AGMath.h` `NextFloat01` | The PCG private `Rng` extracts the **low** 24 bits (`NextU32() & 0x00ffffff`) while `DeterministicRng::NextFloat01` extracts the **high** 24 bits (`NextUInt32() >> 8`). The underlying xorshift state streams are identical (test `V3d` passes), so **the same seed produces the same integers but different floats** in PCG vs gameplay. | Delete the private class and use `ag3d::DeterministicRng`. Test `V1-open` in `v22r_t02_tests.cpp` fails until this lands. |
| **V2** | `src\PCG\BuildingGenerator.cpp:111-136`, `src\PCG\BuildingGenerator.h:37` | PCG still owns a second RNG implementation, with its own `Range(lo,hi)` **inclusive-inclusive** semantics (vs `DeterministicRng::NextInt(min,max)` half-open) and modulo bias. The unused `#include <random>` is still present. | Same as V1; delete the `<random>` include. |
| **V3** | `src\Core\Math\AGMath.h:872`, `src\AI\AIMath.h:142`, `src\Gameplay\Weapons\GameplayMath.h:181`, `src\Environment\Atmosphere\AtmosphereMath.h:236` | Four identical xorshift32 `DeterministicRng` definitions with different helper sets (`NextRange`/`NextInt` only in AGMath, `NextSignedFloat` only in AI/Gameplay). Currently stream-identical (tests `V3a-d` pass) but a future edit to one class silently breaks cross-module determinism. | Consolidate into one definition in `AGMath.h` with the union of helpers and `using` aliases in the domain headers. |
| **V4** | `src\Core\Math\AGMath.h:73` | `ApproxEqual()` still has **zero** call sites in `src\`; simulation code compares floats directly. | Adopt it for computed-result predicates, or narrow guideline #4 to exempt input/config gates. |
| **V5** | `src\Physics\Vehicles\VehicleHandling.cpp:11` | `static const float dt = 0.016f; // 60 FPS` — a hard-coded period with a ~4 % error against `1/60 s`, used for both acceleration and steering (`:13`, `:16`). | Use the shared fixed step constant. |
| **V6** | `src\World\Pathfinding\v22\GridNav.h:101`, ReHuman groom/mesh | Stateless hash-based randomness is documented and intentional; keep it that way. | Document in `ENGINE_DOCS.md` as an accepted mechanism. |

---

## 7. Contract status

| Contract | Status |
| --- | --- |
| Y-up | OK — no Z-up code found in `src\`. |
| Left-handed | OK — `XMMatrix*LH` throughout the editor. |
| CW winding | OK in code (D3D12 default `FrontCounterClockwise = FALSE`). |
| `BuildingVertex` == 48 B | OK — `static_assert` in `BuildingGenerator.h`. |
| Monotonic tier taper | OK in behaviour, weak guard: the clamping is unconditional but the final invariant is an `assert` (disabled in Release). Convert to a runtime error return. |
| C++20 | OK — `CMAKE_CXX_STANDARD 20`. |
| D3D12 | OK. |
| **Shader model 5.0** | OK in the build; **violated by the website** (`Website\index.html:146`). |
| 33.3 ms / 30 FPS Series S | Not demonstrated; no automated gate (see §3 note). |

---

## 8. Priority fix order

**P0 (memory safety):**
1. F-05a — `.agmat` count validation + `try/catch` (`ModelImporter.cpp:146-148`).
2. F-05c — OBJ/face index validation (`ModelImporter.cpp:52`).
3. S-03 — `DownscaleRgba` source-size check (`EditorApp.cpp:1700`, `5684`).
4. S-04 — ReHuman submesh index bounds (`EditorApp.cpp:4589-4593`).

**P1 (robustness):**
5. F-15a/F-15b — wrap and range-clamp the settings parser
   (`EngineSettings.h:246-306`).
6. F-16a/F-16b — field-wise settings serialization + check the
   `SerializeEngineSettingsPayload` return (`ProjectSerializer.cpp:568,594,604`).
7. F-15d — full float precision on save (`EngineSettings.h:151-231`).
8. Fix or delete `WorldPartition.*` and `FoliageSystem.*` (§4) before anyone
   wires them into CMake.

**P2 (perf / determinism):**
9. P-01/P-02 cache the per-frame `getenv` probes.
10. P-04 pre-warm building LODs; P-03 amortise the sand LOD rebuild.
11. V1/V2 — delete the PCG private RNG so `v22r_t02_tests` goes green.
12. V3 — consolidate `DeterministicRng`; V4 — adopt `ApproxEqual`; V5 — fix
    `VehicleHandling.cpp:11`.
13. P-07 — per-platform ReHuman budget; add the 33.3 ms capture to
    `tools\v22_verify.cmd`; fix `Website\index.html:146`.

---

## 9. Coverage and limitations

- `dump1.txt` (test files, `ENGINE_DOCS.md`, `LPPE.cpp`, `ModelHierarchy.cpp`,
  `OpenWorldProject.cpp`, `docs\AUDIT_v22.md`, `docs\TESTS_v22.md`),
  `dump2.txt` (AI/ReHuman/audio/PCG/editor/shader/tool corpus) and
  `dump3.txt` (world/gameplay/physics serializers + vendor ImGui) were read.
  Vendored Dear ImGui / stb code was sampled at both ends, not line-audited.
- Every reported line was re-read in the working tree; the FIXED table in §2
  reflects what the live source actually does, not the dump contents.
- No dynamic testing, no ASan/ASan run, no GPU capture. Findings are static
  analysis with concrete reproduction in `v22r_t02_tests.cpp` where the unit is
  header-only.
- `src\Editor\EditorApp.cpp` is ~650 KB; the render path was read in detail
  (`:12800-13300`, `:12930-13100`, `:4240-4375`, `:4450-4512`, `:4580-4700`,
  `:5600-5720`, `:7690-8010`). The content-browser, UI panels and shader-source
  regions were sampled rather than line-audited.

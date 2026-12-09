# REVIEW_v22 — B24 Security Audit (Round 2, fresh-eyes)

Date: 2026-12-09. Auditor: B24 (respawned after output cap). Output targets only:
this file and `AG3dC++\v22r_b24_tests.cpp` (new). No existing file was modified.

## Scope & Method

Focus: untrusted-input parsing — OOB, unvalidated indices, format strings,
path traversal, int overflow, uncaught parse exceptions (.agsc/.agproj/OBJ/GLB).

- Dumps `Release\dumps\dump1.txt` (46,626 ln), `dump2.txt` (49,059 ln),
  `dump3.txt` (51,731 ln): dump1 lines 1–3500 read in full; complete file
  manifests of all three dumps extracted (137 files) to guarantee coverage.
- Full per-file reads of every security-relevant parse surface and its
  consumers: `src\Core\SceneSerializer.cpp`, `src\Core\ProjectSerializer\*`,
  `ModelHierarchy.cpp`, `src\Assets\ModelImporter.*`, `vendor\tinygltf\*`,
  `src\Characters\ReHuman\ReHumanMesh.cpp` (parsers + all index consumers),
  `ReHumanSerializer.cpp`, `textureManager.h`, `InteractiveWorldMap.cpp`,
  `GridNav.cpp`, `SoundManager.cpp`, `Audio\v22`, `WorldPartition.cpp`,
  `LPPEGpuMesh.cpp`, `EditorApp.cpp` (load paths + `LoadObjFile`).
- Tests: `v22r_b24_tests.cpp` — **24 checks, 0 failures** (compiled/linked/run
  with MSVC /std:c++20; documents current behavior so fixes flip the marked
  checks). Build line is in the file header.

## Findings

| ID | Sev | Location | Issue |
|----|-----|----------|-------|
| S1 | HIGH | `src\Assets\ModelImporter.cpp:47-53` | `ParseOBJ` pushes `int vi-1` into `vector<uint32_t>` with **zero validation**. `f 0 0 0` → index `0xFFFFFFFF`; `f 1 2 99999` → 99998. Never checked against `positions.size()`. |
| S1a | HIGH | consumers: `ReHumanMesh.cpp:1480-1489`, `:1516-1519`, `EditorApp.cpp:4578-4580` | S1 poison indices reach unchecked `mesh.vertices[ia]` / `in.vertices[index]` / `mesh.vertices[idx]` → host OOB read (clothing shell, LOD decimate, ReHuman GPU build). |
| S2 | HIGH | `src\Assets\ModelImporter.cpp:146-148` | `LoadAGMAT`: `int count` unvalidated → `resize(size_t(count))`. Negative → `length_error`/huge alloc; large → `bad_alloc`. **Uncaught** on crafted `.agmat`. |
| S3 | HIGH | `vendor\tinygltf\tiny_gltf.cpp:73, 17-27, 178, 190, 203` | `nlohmann::json::parse` throws `parse_error`; `ReadVec2/3/4` and `joints/nodes/children` `get<int>()` throw `type_error` — all **uncaught** out of `LoadGLB`. Call path `ReHumanMesh.cpp:1757` (`GenerateFromTemplate`) has no try/catch → editor aborts on malformed `Base_*.glb`. |
| S4 | HIGH | `vendor\tinygltf\tiny_gltf.cpp:251, 275, 299, 319` | `gltf.buffers[posView.buffer]` accepts **negative** index; `gltf.bufferViews[norm/uv/idxAccessor.bufferView]` **never bounds-checked** → OOB `std::vector` reads on crafted GLB. |
| S5 | MED-HIGH | `vendor\tinygltf\tiny_gltf.cpp:258, 280, 304, 323` | `reserve(count)` with JSON-derived count (negative→huge) → uncaught `bad_alloc`. Truncated BIN chunk silently shortens `positions` while indices keep full accessor count → downstream OOB. GLB indices never validated against `positions.size()`. |
| S6 | MED | `src\World\Map\InteractiveWorldMap.cpp:83-94` | `LoadMap`: `count` unbounded → `resize(count)` (≤4.3B icons) uncaught; `labelLen` unbounded (4 GiB string); no stream-state checks — truncated file returns **true** with default-filled icons; positions not finite-checked. |
| S7 | MED | `src\Core\ProjectSerializer\ProjectSerializer.cpp:445-509` | `LoadArchive`: **no file-size cap** (SceneSerializer caps 2 GiB). Count heuristics (`count > size/12`) permit ~357M `reserve`s → uncaught `bad_alloc`. |
| S8 | MED | `src\Core\ProjectSerializer\ProjectSerializer.cpp:591-605` + deserializers | `F32()` accepts NaN/Inf (SceneSerializer rejects). Spline `width`, model `transform_scale`, rotations unvalidated (0/neg/NaN) → degenerate geometry. EngineSettings raw-struct memcpy has no layout/version guard (type confusion across struct changes; uninitialized padding written). |
| S9 | LOW-MED | `ModelHierarchy.cpp:45-49, 147-163, 26-37` | `CreateGPUBuffers` throws `runtime_error` (D3D failure); `LoadFromFile` rethrows; no size caps before parse (OOM on giant OBJ). `MaterialDescriptor::Load` accepts non-finite factors, unvalidated texture path. |
| S10 | LOW | systemic — `textureManager.h:79`, `EditorApp.cpp:4447/5478/5561-5592`, `ProjectSerializer` path strings | Paths from untrusted scenes/projects are opened without canonicalization (`entity.sourcePath`, `albedoPath`, `model_path`, `wav_path`). Editor-only today: arbitrary-file read into GPU cache / package extraction into `%TEMP%\AG3DSceneAssets`. Must be sandboxed before any game-runtime use. |
| S11 | LOW | `src\World\Pathfinding\v22\GridNav.cpp:230, 292` | A* `gScore` int32 overflow possible on grids >~1.5M walkable cells (wrong paths, not memory-unsafe). `PathCache::Insert` is `noexcept` but `push_back` can throw → terminate. |
| S12 | LOW | `src\Assets\ModelImporter.h:3` | Broken relative include `../../Core/Math/AGMath.h` (actual: `src\Core\Math`); compiles only via MSVC include-stack/`/I` fallback. Non-portable. |
| S13 | INFO | `EditorApp.cpp:5630-5645` | Packed-AGPAK meshes uploaded with indices unchecked → GPU-side OOB (device removal risk), host-safe. AGPAK archive names are traversal-guarded (5542-5548) ✅. |

## Verified safe (positives)

- `src\Core\SceneSerializer.cpp` (.AGSC/.AGPAK): bounds-safe Reader, count caps,
  exact trailing check, overflow-free offset math, 2 GiB file cap. ✅
- `EditorApp.cpp:623-787 LoadObjFile`: all face/uv/normal indices range-checked. ✅
- `ReHumanSerializer.cpp`: parse failures → defaults, `Sanitize()` before use;
  ExportObj clamps submesh ranges. ✅
- `LPPEGpuMesh.cpp`: every index/LOD/cluster range validated before upload. ✅
- `textureManager.h`: 16384² cap (rowPitch overflow impossible), SRV bounds,
  self-caught exceptions. ✅ `GridNav` cell indexing, `SoundManager` (stub),
  `AudioV22` (pure DSP, no I/O), `WorldPartition` (manifest stub) — minor
  notes only (non-finite camera → int32 UB cast, WorldPartition.cpp:58-60;
  streaming thread lacks `catch(...)`). ✅
- Format strings: no user-controlled format-string call sites found in src\. ✅

## Fix plan (priority order)

1. **S1/S1a**: mirror `EditorApp::LoadObjFile` validation in
   `ModelImporter::ParseOBJ` (reject `vi<1 || vi>positions.size()`, same for
   ti/ni; reject file on violation). Add a defense-in-depth clamp in
   `ReHumanMesh.cpp:1480/1516` and `EditorApp.cpp:4580`.
2. **S3+S4+S5 (tinygltf)**: use `nlohmann::json::parse(jsonStr, nullptr,
   false)` (no-throw) → return false on error; type-check before `get<>`;
   bounds-check every `accessor.bufferView` and `view.buffer` (≥0 and < size);
   clamp `reserve()` to `buffer.data.size()/componentSize`; post-validate
   `indices < positions.size()`; wrap `LoadGLBTemplate` call in try/catch.
3. **S2**: validate `count` (0..100000), check stream state, catch bad_alloc.
4. **S6**: cap `count`/`labelLen`, require complete reads (`if (!f) return
   false` inside loop), isfinite positions.
5. **S7/S8**: 2 GiB cap in `LoadArchive`, tighter count caps, reject
   NaN/Inf/negative width & scale, version-stamped EngineSettings payload.
6. **S9-S13**: catch-at-boundary for `ModelHierarchy::LoadFromFile`; path
   canonicalization helper shared by all scene asset opens; GridNav int64
   gScore; fix `ModelImporter.h` include path.

## Test artifact

`AG3dC++\v22r_b24_tests.cpp` (new, 24/24 pass) asserts current vulnerable
behavior for S1 (poison values 0xFFFFFFFF / 99998), S2 (soft), S3 (throw
observed), S4-S5 (poison GLB indices via S1 path), S6 (truncated .map
"success"), S8 (NaN spline accepted) — each check flips when its fix lands.
Aborting cases (S2 hard, S5, S6 count=0xFFFFFFFF) are intentionally covered by
the fix plan, not by executable tests, so the suite never crashes.

## Round-2 re-audit (fresh eyes) — additions

- S4 refinement: line 249 checks `posView.buffer >= buffers.size()` but not
  `< 0`; the three later bufferView indexes have **no check at all** —
  re-confirmed against source.
- New S1a sink found in round 2: `EditorApp.cpp:4578-4580` (was missed in
  round 1; third consumer of template indices).
- New S12: the include hazard only surfaced when compiling the new test.
- Re-checked format-string surface (`Log(“%s”, …)` callers pass `.c_str()`).
- Re-checked `SceneSerializer` `Has()` underflow: invariant `m_offset ≤
  m_size` holds on every path (offset only advanced after `Has`) ✅.

## Round 3 — exhaustion sweep

Re-scanned all remaining src\ categories from the dump manifests against the
focus list: PCG generators (CityRoadGridGenerator, BuildingGenerator, v22/v22b/
v22c) operate on internally-generated data only — no untrusted parse, no
unchecked external indices; weapons/gameplay/vehicle/ragdoll/atmosphere/camera
modules take no file input; shaders are compiled assets, not runtime parsers;
imgui/stb are vendored upstreams. No additional untrusted-parse surfaces found.
Audit exhausted; no further rounds required.

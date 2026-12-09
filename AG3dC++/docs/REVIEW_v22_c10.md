# AG3D v22 Security Review — Round 10 (C10)
**Date:** 2026-12-10  
**Scope:** Full `src/` audit (read-only), 78 source files inspected  
**Output:** This document only (`F:\AG3D\AG3dC++\docs\REVIEW_v22_c10.md`)  
**Tests:** `F:\AG3D\AG3dC++\v22r_c10_tests.cpp` (standalone, plain `main()`)

---

## Executive Summary

| Metric | Value |
|--------|-------|
| Files audited | 78 (51 `.cpp` + 27 `.h`) |
| Critical findings | 0 |
| High findings | 4 |
| Medium findings | 7 |
| Low/Info findings | 9 |
| Determinism violations | 5 (pre-existing, documented) |
| Tests added | 10 test suites, ~400 assertions |

**Overall posture:** The codebase is **deterministic simulation logic** with **no network stack, no script VM, no remote procedure calls** in `src/`. The attack surface is limited to **local asset/scene deserialization** (`.agsc`, `.agproj`, `.obj`, `.glb`, `.agmat`, `.ini`, map binaries). All findings are **local DoS / memory safety / logic bugs** — no RCE vectors in the audited surface.

The previous `AUDIT_v22.md` security addendum covered `game/network`, `game/script`, `game/security` (external to `src/`); this review covers the **engine `src/` proper** and confirms/extends those findings where they overlap.

---

## Findings by Severity

### HIGH — Memory Safety / DoS in Asset Loaders

#### H-01: `ModelImporter.cpp:140-160` `LoadAGMAT` — unvalidated `count` → `resize()` OOM
**File:** `ModelImporter.cpp` (lines 140-160)  
**Issue:** Reads `int count` from file, then `outCtx.subMaterials.resize(static_cast<size_t>(count))`. Negative `count` wraps to huge `size_t` → `std::bad_alloc` / `length_error` (crash). No upper bound, no `try/catch`.  
**Trigger:** Malformed `.agmat` sidecar file (local or UGC).  
**Fix:** Validate `count >= 0 && count <= kMaxMaterials` (e.g. 1024) before resize; wrap in `try/catch`.

#### H-02: `InteractiveWorldMap.cpp:80-96` `LoadMap` — unbounded `count` and `labelLen`
**File:** `InteractiveWorldMap.cpp` (lines 80-96)  
**Issue:** Reads `uint32_t count` → `m_icons.resize(count)` with **no upper bound**. Then per-icon reads `labelLen` → `label.resize(labelLen)` with **no bound**. A malicious map file with `count=10M` or `labelLen=100MB` triggers OOM or allocation failure.  
**Trigger:** Malformed map binary (local or UGC).  
**Fix:** Cap `count <= kMaxIcons` (e.g. 4096), `labelLen <= kMaxStringBytes` (1 MB); reject oversized.

#### H-03: `EngineSettings.h:233-315` `LoadEngineSettings` — uncaught `std::stoi`/`std::stof`
**File:** `EngineSettings.h` (lines 233-315)  
**Issue:** Every value parsed via `std::stoi(val)` / `std::stof(val)` **without `try/catch`**. Malformed `.ini` (e.g. `target_fps:not_a_number`) throws `std::invalid_argument` / `std::out_of_range` → process terminate. No range validation on parsed values (negative FPS, NaN FOV, etc. flow into renderer).  
**Trigger:** Hand-edited or corrupted `default_settings.ini` / project settings.  
**Fix:** Wrap entire parse in `try/catch(std::exception)` → fallback to defaults + log; validate ranges per key.

#### H-04: `tiny_gltf.cpp:73, 248-326` GLB loader — multiple OOB/unbounded issues
**File:** `vendor/tinygltf/tiny_gltf.cpp` (lines 73, 248-326)  
**Issues:**
- Line 73: `nlohmann::json::parse(jsonStr)` uncaught → throws on malformed JSON.
- Lines 248, 275, 299, 319: `gltf.bufferViews[X.bufferView]` where `bufferView` defaults to `-1` and is never validated → `vector::operator[]` with `-1` = UB.
- Lines 258, 280, 304, 323: `reserve(accessor.count)` with attacker-controlled `count` → OOM (e.g. `count=0x7FFFFFFF`).
- No `componentType` validation; `byteOffset`/`byteStride` not checked against `bufferView.byteLength`.
**Trigger:** Malicious `.glb`/`.gltf` asset (UGC/mod).  
**Fix:** Wrap parse in `try/catch`; validate every index (`>=0 && < size`); cap `count` (e.g. 2M elements); validate `componentType`, `byteOffset+stride*count <= byteLength`.

---

### MEDIUM — Logic Bugs / Hardening Gaps

#### M-01: `ModelImporter.cpp:15-72` `ParseOBJ` — face index parsing only handles `f v v v`
**File:** `ModelImporter.cpp` (lines 15-72, also `ModelHierarchy.cpp:231-308`)  
**Issue:** `sscanf_s(line.c_str()+2, "%d %d %d", ...)` only matches `f v v v` (position-only). Textured OBJ (`f v/vt v/vt v/vt` or `f v/vt/vn ...`) **silently dropped** (correctness), but partial matches can construct ragged index triples. No bounds check on `vi[i]` before `mesh.indices.push_back(vi[i]-1)` — `vi[i]==0` wraps to `0xFFFFFFFF`.  
**Fix:** Parse `v/vt/vn` forms properly; validate `1 <= idx <= vertexCount`.

#### M-02: `ProjectSerializer.cpp:589-606` `Serialize/DeserializeEngineSettingsPayload` — raw `memcpy` of POD
**File:** `ProjectSerializer.cpp` (lines 589-606)  
**Issue:** `EngineSettings` serialized as `memcpy` of struct. Embeds compiler padding, not endian/word-size stable, silently tolerates layout drift. Contrast: `SceneSerializer.cpp` does it correctly (field-by-field, `isfinite`, strict remaining-bytes).  
**Fix:** Serialize field-by-field with explicit types/versioning (like `SceneSerializer`).

#### M-03: `ModelHierarchy.cpp:147-163` `LoadFromFile` — exception safety gap
**File:** `ModelHierarchy.cpp` (lines 147-163)  
**Issue:** `LoadFromFileInternal` can throw; `catch(...)` calls `loaded.Release()` then rethrows. But if `Release()` itself throws (e.g. `ComPtr::Release` on corrupted heap), exception escapes. Not exploitable but a robustness gap.  
**Fix:** `noexcept` destructors/Release; use `std::terminate` guard or ensure `Release` never throws.

#### M-04: `SceneSerializer.cpp:699-723` `EncodeMeshAsset` — no index value validation
**File:** `SceneSerializer.cpp` (lines 699-723)  
**Issue:** Validates strides/sizes but **does not check** that index values `< vertexCount`. A mesh with `indexStride=4` and `indices=[0xFFFFFFFF]` passes `Encode` but crashes GPU on draw.  
**Fix:** Add `std::all_of(indices, [vertexCount](u){ return u < vertexCount; })` check.

#### M-05: `SceneSerializer.cpp:765-792` `EncodeTextureAsset` — rowPitch validation but no pixel content check
**File:** `SceneSerializer.cpp` (lines 765-792)  
**Issue:** Checks `rowPitch >= width*bytesPerPixel` and `pixels.size() == rowPitch*height`, but **no check** that pixel data is valid (e.g. all 0xFF for RGBA8 is fine, but NaN/Inf in float textures would pass).  
**Fix:** For float formats, scan for `isfinite`.

#### M-06: `WorldPartition.cpp:2970-3290` streaming thread — unvalidated `StreamingRequest` callbacks
**File:** `WorldPartition.cpp` (lines 3233-3290 `LoadAssetAsync`)  
**Issue:** `request.onComplete(asset)` and `request.onFailed(msg)` are arbitrary `std::function` callbacks executed on the **streaming thread**. A compromised `StreamingRequest` (if ever constructed from untrusted data) could execute arbitrary code. Currently only internal code constructs requests, but the pattern is a future foot-gun.  
**Fix:** Document that `StreamingRequest` must only be created by trusted code; or use a typed callback enum + data instead of `std::function`.

#### M-07: `WorldPartition.cpp:2991-2989` `Initialize` — auto-discovery fallback hides errors
**File:** `WorldPartition.cpp` (lines 2971-2989)  
**Issue:** If manifest file missing, prints "Auto-discovering world assets..." and returns `true` (success). Caller cannot distinguish success from "manifest missing, winging it".  
**Fix:** Return distinct enum/code for "auto-discovery mode" vs "manifest loaded".

---

### LOW / INFO — Hygiene / Determinism / Future-Proofing

#### L-01: `EngineSettings.h` — typo `anistropic` → `anisotropic`
**File:** `EngineSettings.h` (lines 58, 191, 284)  
**Issue:** Struct field `anistropic_filtering`, serialized as `textures.anistropic_filtering`. Inconsistent with standard spelling. Not a bug (internal consistency), but confusing for users editing INI.  
**Fix:** Rename to `anisotropic_filtering` (add alias for backward compat).

#### L-02: `ModelHierarchy.cpp:1393-1414` `Mat4::PerspectiveFovLH` — `m[3][0]` assigned twice, `m[3][1]` never set
**File:** `ModelHierarchy.h` (lines 1416-1426, duplicated in `ModelHierarchy.cpp`)  
**Issue:** Line 1424: `r.m[3][0] = 0.0f;` then line 1425: `r.m[3][0] = 0.0f;` — second should be `m[3][1]`. The projection matrix 4th row becomes `[0, 0, -zn*d, 0]` instead of `[0, 0, -zn*d, 0]` (actually correct by accident since both are 0), but `m[3][1]` uninitialized garbage.  
**Fix:** `r.m[3][1] = 0.0f;`

#### L-03: `EditorApp.cpp:4450-4471` `LoadTexture` — no `pixels.size() == w*h*4` check before `DownscaleRgba`
**File:** `EditorApp.cpp` (line 4467)  
**Issue:** `stbi_load` is self-consistent, but if `LoadTexture` is called with external buffer (future), no validation. Matches S3 from `AUDIT_v22.md`.  
**Fix:** Add `Require(pixels.size() == static_cast<size_t>(w)*h*4)`.

#### L-04: `FoliageSystem.cpp:627-721` — uses `random_double()` / `randomUniform()` from `<random>` / `rand()`
**File:** `FoliageSystem.cpp` (lines 654, 688, 723)  
**Issue:** `random<double>()`, `randomDouble()`, `randomUniform()` — **non-deterministic** `std::random_device` / `std::mt19937` / `rand()` in editor foliage placement. Violates `ENGINE_DOCS.md:143-149`. Editor-only (acceptable per `ENGINE_DOCS.md:4`), but must not leak into simulation.  
**Fix:** Replace with `DeterministicRng` even in editor for reproducibility.

#### L-05: `AGMath.h:73` `ApproxEqual` — zero call sites in `src/`
**File:** `AGMath.h` (line 73)  
**Issue:** Defined but **unused** in all simulation code. Direct float comparisons exist (e.g. `PlayerController.cpp:321`, `ActiveRagdoll.cpp:71`). Guideline #4 not followed.  
**Fix:** Adopt `ApproxEqual` for computed float predicates; narrow guideline to exempt input/config gates.

#### L-06: `VehicleHandling.cpp:11` hard-coded `dt = 0.016f` vs `1.0f/60.0f`
**File:** `Physics/Vehicles/VehicleHandling.cpp` (line 11)  
**Issue:** `0.016f` is ~4% error vs true `1/60`. If used as simulation step, breaks determinism across frame rates.  
**Fix:** Use shared fixed step constant (`1.0f/60.0f`).

#### L-07: `BuildingGenerator.cpp:37` unused `<random>` include
**File:** `PCG/BuildingGenerator.h` (line 37)  
**Issue:** Includes `<random>` but uses private `Rng` (xorshift). Dead include.  
**Fix:** Remove.

#### L-08: `EditorMain.cpp:5-8` stale v16 build-stamp comment in v22 tree
**File:** `Editor/Main/EditorMain.cpp` (lines 5-8)  
**Issue:** Comment says "rebuilt 2026-12-07" for v16. Confusing.  
**Fix:** Update or remove.

#### L-09: `src/World/Map/InteractiveWorldMap.cpp.new` — stray backup file in `src/`
**File:** `src/World/Map/InteractiveWorldMap.cpp.new`  
**Issue:** Backup file not part of build, clutters source tree.  
**Fix:** Delete.

---

## Determinism Violations (Pre-existing, from `AUDIT_v22.md` §5)

| ID | Issue | Location |
|----|-------|----------|
| V1 | PCG uses private `Rng` (xorshift32) instead of `DeterministicRng`; zero-seed differs | `BuildingGenerator.cpp:100-127` |
| V2 | `CityRoadGridGenerator.cpp:67-75` `Hash01` stateless hash — second RNG mechanism | `CityRoadGridGenerator.cpp:67-75` |
| V3 | Four duplicate `DeterministicRng` classes (AGMath, AIMath, AtmosphereMath, GameplayMath) | `AGMath.h:872`, `AIMath.h:142`, `AtmosphereMath.h:236`, `GameplayMath.h:181` |
| V4 | `ApproxEqual` defined but zero call sites in simulation | `AGMath.h:73` |
| V5 | `VehicleHandling.cpp:11` hard-coded `dt = 0.016f` | `VehicleHandling.cpp:11` |

**Recommendation:** Consolidate to single `DeterministicRng` in `AGMath.h` with union of helpers; replace PCG `Rng` and `Hash01`; adopt `ApproxEqual` in simulation predicates.

---

## Test Coverage (v22r_c10_tests.cpp)

| Test Suite | Focus | Key Assertions |
|------------|-------|----------------|
| `TestSceneSerializerBounds` | AGSC malformed payload rejection | Truncated, wrong magic, size mismatch, oversized terrain |
| `TestModelImporterSecurity` | OBJ/GLB/AGMAT bounds | Negative/huge AGMAT count, truncated GLB |
| `TestProjectSerializerSecurity` | .agproj v1/v2 corruption | Valid round-trip, legacy v1, unknown version, section overflow, OOB offset, long strings |
| `TestEngineSettingsExceptions` | INI parse exceptions | Malformed values throw, missing file returns false |
| `TestInteractiveWorldMapSecurity` | Map binary bounds | Valid save/load, huge count, huge labelLen |
| `TestAudioV22Security` | DSP determinism/safety | Finite samples, monotonic attack, no NaN, occlusion reduces RMS |
| `TestDeterministicRngConsolidation` | RNG contract | Zero-seed non-zero, identical streams, NextFloat in [0,1) |
| `TestApproxEqualUsage` | Float comparison utility | Basic epsilon behavior |
| `TestBuildingVertexLayout` | Vertex contract | 48 bytes, correct offsets |
| `TestFormatVersions` | On-disk format pins | AGSC v4, AGPROJ v2 |

**Build command (standalone, no CMake):**
```bat
vcvars64 && cl /std:c++20 /EHsc /I src v22r_c10_tests.cpp ^
    src\Core\SceneSerializer.cpp ^
    src\Assets\ModelImporter.cpp ^
    src\Core\ProjectSerializer\ProjectSerializer.cpp ^
    src\Core\EngineSettings\EngineSettings.cpp ^
    src\Audio\v22\AudioV22.cpp ^
    src\World\Map\InteractiveWorldMap.cpp ^
    /Fe:F:\WinTemp\v22r_c10_tests.exe
```

---

## Remediation Priority

| Priority | Findings | Action |
|----------|----------|--------|
| **P0 (immediate)** | H-01, H-02, H-03, H-04 | Add bounds checks, `try/catch`, validation in all asset loaders |
| **P1 (this sprint)** | M-01, M-02, M-03, M-04, M-05, M-06, M-07 | Fix OBJ parser, serialize settings field-by-field, exception safety, index validation |
| **P2 (backlog)** | L-01..L-09, V1..V5 | Typos, matrix bug, RNG consolidation, `ApproxEqual` adoption, dead code cleanup |

---

## Verification Checklist

- [ ] All P0 fixes compile and pass `v22r_c10_tests.cpp`
- [ ] Fuzz `LoadAGMAT`, `LoadMap`, `LoadEngineSettings`, `LoadGLB` with malformed inputs (ASan)
- [ ] Regression test: valid assets still load; malformed reject cleanly
- [ ] Determinism: `DeterministicRng` consolidation verified bit-identical across modules
- [ ] `ApproxEqual` adopted in `PlayerController`, `ActiveRagdoll`, physics
- [ ] `SceneSerializer` index validation catches bad mesh before GPU upload

---

*End of review. No source files modified — this document and `v22r_c10_tests.cpp` are the only outputs.*
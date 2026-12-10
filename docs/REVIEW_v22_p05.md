# AG3D v22r_p05 — Editor & Security Review Report

**Role:** AG3D engine auditor (C++20 / D3D12), read-only.
**Scope:** `src/Editor/**` (round 8, one file per step) + security round 2 on the AG3D loaders/serializers actually present in this repo.
**Rule:** no source file was modified; this document is the only artifact written.

---

## Round 8 — EDITOR `src/Editor/**` (one file per step, short findings)

### 1. `src/Editor/EditorApp.h` — clean
- PIMPL over `Impl`; `GpuServices` shared with the bootstrap (`EditorMain.cpp`).
- `GpuServices.srvCursor` is a raw `UINT*` alias into `App::srvCursor` (a static global in `EditorMain.cpp`). Aliasing is safe only because `App` is static/never-moved — document that invariant; do not make `App` movable/copyable.
- No active findings.

### 2. `src/Editor/EditorMain.h` — clean
- Minimal forward declarations + `WinMain` entry point. No findings.

### 3. `src/Editor/Tools/WheelSlicer.h` — clean
- Data structs (`CylinderSlice`, `SlicedWheel`, `WheelSlicingResult`) are well-formed. No findings.

### 4. `src/Editor/Tools/WheelSlicer.cpp` — findings
- `SliceTriangleCylinder` uses `t = 0.5f` midpoint approximation instead of the true ray/cylinder intersection (lines ~100–107; admitted in comments) ? sliced volumes are imprecise.
- First triangle pass (lines ~159–218) is dead/incomplete: the `vertex_wheel[v]` loop body is empty, `best_class` is computed but unused ? does nothing.
- Wheel vertices appended without deduplication (lines ~302–304; comment "would need a deduplication mechanism") ? duplicate vertices and broken wheel indices.
- `result.chassis_indices.push_back(tri)` (line ~325) stores the raw triangle index, later rebuilt/remapped (lines ~358–380) ? inconsistent intermediate state.
- `ComputeSuspensionAttachmentPoint` averages **all** wheel vertices (line ~389–397) including the top, not the base ring as documented.
- No validation of cylinder `radius > 0` / `height > 0`.

### 5. `src/Editor/Tools/ReHumanPanel.h` — clean
- Opaque `ReHumanPanelState`; avoids pulling engine math into `EditorApp.cpp`. No findings.

### 6. `src/Editor/Tools/ReHumanPanel.cpp` — finding
- `GetReHumanCharacter` (lines ~421–423) does `std::move(state.preview)` ? leaves panel state moved-from; a subsequent `DrawReHumanPanel`/`Build` on a moved-from character is fragile. Make "Create in scene" one-shot or copy the character instead of moving.

### 7. `src/Editor/EditorMain.cpp` — clean (crash fixed)
- Crash root cause documented (lines 1716–1719): `WaitForGpu()` before `Shutdown()`; the `whiteTexture` double-free is fixed by making it a non-owning alias.
- `CrashVectoredHandler`: first `_snprintf_s` return unchecked (line ~1357) but guarded by `written > 0` — acceptable.
- `AG3D_QUIT_AFTER` parsed once at startup (line ~1612) — the old per-frame `getenv` perf issue is fixed.
- No active findings.

### 8. `src/Editor/EditorApp.cpp` — findings
**Crash fixes verified in place:**
- **S1 `whiteTexture` double-free (0xC0000374):** FIXED. `whiteTexture` is now a non-owning raw alias (line ~1187), `textureCache.clear()` is the single owner (Shutdown line ~1868), and Shutdown sets `whiteTexture = nullptr` without deleting (line ~2066).
- **S2 `CreateTexture` mip upload bounds:** FIXED. Defensive `rowPitch < rowBytes || mipEnd > uploadSize` check (line ~4357).
- **S4 frame-index guards:** FIXED. `frameIndex < kFrameCount` guard in `setFrame` (line ~12235); `RunWaterSimulation` (line ~3836) and `RunSandSimulation` (line ~3932) also guard `frameIndex >= kFrameCount`.

**Perf hotspots (frame-budget risks):**
- `Draw()` runs `ReHumanCharacter::Update()` every frame for every ReHuman entity and discards the pose (`(void)pose`, line ~11755) ? wasted skinned-animation CPU every frame.
- `Render3D()` calls `LoadTexture(grassTexturePath, 512)` every frame (line ~12051) ? `fs::path`/`std::string`/cache-key allocation per frame; cache a `Texture2D*` handle after load/resize.
- On grass-load failure, `CreateProceduralTerrainTexture()` regenerates a 1024×1024 noise texture every frame (line ~12054) ? major hitch; gate behind a retry cooldown or cache the result.
- `CreateMesh`/`CreateReHumanMesh` (lines ~4473–4569) create D3D12 committed upload resources — called mid-frame via the `UploadBuildingLod` path ? frame hitches; pre-warm LODs off the render path.
- `Entity::worldBoundsValid = false` is reset each frame (line ~11998) and only recomputed when a mesh exists — correct; entities without meshes are skipped downstream, so no OOB.

---

## Round 2 — SECURITY (AG3D files present in this repo)

> The broader network/script-VM findings in the earlier addendum reference `game\network\...` and `Othersource\src\dev_ng\rage\...`, which are **not part of this repo** (`AG3dC++`). Round 2 below covers the asset/scene loaders that *are* present.

### F-SEC-1: `src/Assets/ModelImporter.cpp` `ParseOBJ` — face index not validated
- `sscanf_s("%d %d %d")` then `mesh.indices.push_back(vi[i] - 1)` (line ~52): no check that `1 <= vi[i] <= verts.size()`. `vi[i] == 0` wraps to `0xFFFFFFFFu`; out-of-range ? out-of-bounds in the consumer (GPU buffer build / draw). OBJ negative (relative) indices are also not handled.
- **Fix:** validate index range before storing; handle OBJ negative indices; reject malformed faces.

### F-SEC-2: `src/Assets/ModelImporter.cpp` `LoadAGMAT` — unvalidated `count`
- `int count; f >> count; outCtx.subMaterials.resize(count)` (lines ~147–148): a negative `count` converts to a huge `size_t` ? `std::bad_alloc`/`std::length_error` crash.
- **Fix:** reject `count < 0 || count > kMaxMaterials`; wrap parse loops in a checked cursor.

### F-SEC-3: `src/Core/ProjectSerializer/ProjectSerializer.cpp` — raw POD `memcpy`
- `SerializeEngineSettingsPayload` / `DeserializeEngineSettingsPayload` use `std::memcpy` of the `EngineSettings` struct (lines ~594, 604): embeds compiler padding, is endian/word-size unstable, and silently tolerates struct-layout drift between builds.
- **Fix:** serialize field-by-field with explicit types and versioning (`SceneSerializer.cpp` is the reference pattern — it uses capped sizes, `isfinite` checks, strict remaining-bytes).

### F-SEC-4: `vendor/tinygltf/tiny_gltf.cpp` — GLB/JSON hardening
- `nlohmann::json::parse(jsonStr)` is uncaught (line ~73) ? malformed JSON throws/terminates the load path.
- `gltf.bufferViews[X.bufferView]` / `gltf.buffers[view.buffer]` use unvalidated indices (lines ~248–324) ? UB / out-of-bounds.
- `result.positions.reserve(accessor.count)` etc. use attacker-controlled `count` (lines ~258, 280, 304, 323) ? multi-gigabyte allocation / OOM.
- **Fix:** wrap the load in `try/catch`; validate every `bufferView`/`buffer`/`accessor` index; cap `count` against the referenced `bufferView.byteLength`; validate `componentType`/`type`; catch `std::out_of_range`.

---

## Round 3+ — summary / exhaustion

**Exhausted.** The v22 shutdown crash (`0xC0000374`, double-free of `whiteTexture`) and all its defensive guards (S1/S2/S4) are resolved in the current tree. No source was modified.

**Remaining bounded work:**
- Editor perf: cache per-frame texture handles, stop regenerating procedural textures each frame, stop discarding the ReHuman pose, pre-warm building LODs off the render path.
- WheelSlicer: real cylinder intersection, dedup wheel vertices, remove the dead first pass, validate cylinder params.
- ReHumanPanel: don't move `state.preview` out of panel state.
- Security: validate OBJ/AGMAT indices and counts; stop `memcpy`-ing `EngineSettings`; harden tiny_gltf JSON/bufferView/reserve.

There is no evidence of an active exploit path in the AG3D sources present in this repo (network, script VM, P2P, and cloud findings from the wider audit belong to a different codebase not shipped here).

**Artifacts:** `F:\AG3D\AG3dC++\v22r_p05_tests.cpp` (new regression suite), this report.

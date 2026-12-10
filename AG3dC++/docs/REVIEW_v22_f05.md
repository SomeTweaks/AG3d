# AG3D v22 Audit Report -- Round 6 (F05 Respawn)
# Determinism, Security, Contracts, Performance, Dead Code
# Generated from full read of dump1.txt, dump2.txt, dump3.txt

---

## 1. CRITICAL -- Crash Root Cause (Double Free)

**File:** `src/Editor/EditorApp.cpp`
**Lines:** 1170, 3398-3401, 1851, 2038
**Issue:** `whiteTexture` has TWO owning `unique_ptr`:
- `textureCache` (`unordered_map<string, unique_ptr<Texture2D>>`) owns the `Texture2D` returned by `CreateTexture("__white", ...)`
- `whiteTexture` member (`unique_ptr<Texture2D>`) wraps the SAME raw pointer at line 3400: `whiteTexture.reset(CreateTexture("__white", white, 1, 1))`
- `Impl::Shutdown()` at line 1851 calls `textureCache.clear()` -> first delete
- Line 2038: `whiteTexture.reset();` -> second delete on dangling pointer -> `0xC0000374` heap corruption

**Fix:** Change `whiteTexture` to non-owning raw pointer (`Texture2D* whiteTexture = nullptr;`), assign at line 3400 without `reset`, clear at shutdown with `whiteTexture = nullptr;` (no delete). Same pattern as `foliageAtlas`, `grassBladeMaskAtlas`, `treeBark*` aliases.

**Corroborating:** `EditorMain.cpp:1706-1708` comment claims `WaitForGpu()` "fixes shutdown heap corruption" -- this is a misdiagnosis; `WaitForGpu` cannot prevent CPU-side double-`delete`.

---

## 2. DETERMINISM VIOLATIONS (Round 6 Focus)

### V1: PCG uses private RNG instead of `DeterministicRng`
**File:** `src/PCG/BuildingGenerator.cpp:100-127`
**Issue:** Local `class Rng` (xorshift32) with different zero-seed mapping (`0x9e3779b9u` vs engine's `0x6D2B79F5u` in `AGMath.h:874-875`). Same seed produces different streams in PCG vs gameplay.
**Fix:** Use `ag3d::DeterministicRng` from `Core/Math/AGMath.h`; delete local `Rng` and unused `<random>` include.

### V2: Stateless hash used as second randomness mechanism
**File:** `src/PCG/CityRoadGridGenerator.cpp:67-75` (`Hash01`)
**Issue:** `Hash01(seed ^ salt)` used at lines 813, 821, 897-1299. Deterministic but undocumented as a second RNG mechanism.
**Fix:** Document in `ENGINE_DOCS.md` as stateless deterministic hash, or express via `Hash32`/`HashCombine` from `AGMath.h:864-866`.

### V3: Four duplicate `DeterministicRng` classes
**Files:** 
- `Core/Math/AGMath.h:872-907`
- `AI/AIMath.h:142-166`
- `Environment/Atmosphere/AtmosphereMath.h:236-256`
- `Gameplay/Weapons/GameplayMath.h:181-205`
**Issue:** All implement xorshift32 with different helper methods (`NextRange`/`NextInt` only in AGMath; `NextSignedFloat` only in AI/Gameplay). Future divergence breaks cross-module determinism.
**Fix:** Consolidate to single definition in `AGMath.h` with union of helpers; `using` aliases in domain headers.

### V4: `ApproxEqual` defined but unused
**File:** `Core/Math/AGMath.h:73`
**Issue:** Zero call sites in `src/`. Direct float comparisons in simulation: `PlayerController.cpp:321` (`input.moveForward != 0.0f`), `ActiveRagdoll.cpp:71` (`m_tuning.gravity == 0.0f`).
**Fix:** Adopt `ApproxEqual` for computed float predicates or narrow guideline to exempt input/config gates.

### V5: Hard-coded timestep precision error
**File:** `Physics/Vehicles/VehicleHandling.cpp:11`
**Issue:** `dt = 0.016f` instead of `1.0f/60.0f` (~4% period error).
**Fix:** Replace with shared fixed step constant.

---

## 3. SECURITY AUDIT (Round 2 -- from dump2 addendum)

### F-01 CRITICAL: Script VM unchecked dispatch + native index
**Files:** `Othersource/src/dev_ng/rage/script/src/script/thread.cpp:1002,1011,1155,1324,1333,1435,1599`; `program.h:69-75,158`
**Issue:** Release builds strip all guards (`DEV_ONLY`, `Assert`). `pc` never bounds-checked; `OP_NATIVE` indexes `opcodes.Natives[imm]` with script-controlled 16-bit immediate (0..65535) -> arbitrary function pointer call -> RCE.
**Fix:** Add bounds checks before every `opcodes[pc]` access and `imm < NativeSize` before native call; make `scrProgram::operator[]` check unconditionally in release.

### F-02 HIGH: Player-card LZ4 decompress without source bound
**File:** `game/network/Live/PlayerCardDataParserHelper.cpp:71-107,405`
**Issue:** Reads header before validating `inbufferSize >= 3`; `LZ4_decompress_fast` with no source-size bound -> heap OOB read. Same pattern in `Catalog.cpp:2297-2300` (F-14).
**Fix:** Require `inbufferSize >= HEADER_SIZE`; cap `uncompressedBufferSize`; use `LZ4_decompress_safe`; derive parse bound from actual decompressed byte count.

### F-03 HIGH: Format-string-as-data across script/audio/AI/network
**Files:** `commands_datafile.cpp:1189,1310,1390,1499` (UGC display names), `NetworkVoiceSession.cpp:75` (gamer tags), `scriptaudioentity.cpp:6489,6498,6664,6673`, `ambientaudioentity.cpp:4621,4643`, `MovieClipText.cpp:230`, `VehicleDebugInfo.cpp:170,414,416,438,440,463,465`, `CloudManager.cpp:1329` (64-byte fixed buffer).
**Issue:** Untrusted strings used as printf format -> unbounded write + format specifier injection (`%n` class).
**Fix:** Replace every `formatf(dst, src)` with `formatf(dst, sizeof(dst), "%s", src)`; delete unsized overload.

### F-04 HIGH: GLB/glTF loader accepts malformed assets
**File:** `AG3dC++/vendor/tinygltf/tiny_gltf.cpp:73,248-326`
**Issue:** Uncaught `json::parse` throws; unvalidated `bufferView`/`accessor` indices (default -1); unbounded `reserve(count)` with attacker-controlled count; no `componentType` validation.
**Fix:** Wrap in try/catch; validate every index against vector sizes; cap `count`; validate `componentType`; check `byteOffset + stride*(count-1) + elemSize <= byteLength`.

### F-05 HIGH: OBJ/AGMAT importer memory-safety defects
**File:** `AG3dC++/src/Assets/ModelImporter.cpp:52,140-148`
**Issue:** Face indices unchecked (`vi[i] - 1` wraps on 0); `LoadAGMAT` resizes vector from unvalidated signed `count` -> huge allocation/crash.
**Fix:** Clamp/validate every index; parse `v/vt(/vn)` forms; reject negative `count`; cap materials; wrap parse loops in checked cursor.

### F-06 MEDIUM-HIGH: Path traversal + oversized fixed-buffer copies
**Files:** `UserContentManager.cpp:2705-2734,3888,3567,2899-2903`, `CloudManager.cpp:1308,1329` (64-byte `m_szCloudPath`), `SocialClubFeed.cpp:746`
**Issue:** Server-supplied paths concatenated without `..` filtering; `formatf` into 64-byte buffer with no size -> heap corruption.
**Fix:** Central sanitizer: reject `..`, leading `/`, drive letters; normalize + prefix check; bounded copies everywhere.

### F-07 MEDIUM: Plaintext HTTP for auth/registration/telemetry
**Files:** `HttpUpload.cpp:1013,1015,2503,2506`, `savegame_queued_operations.cpp:5400`
**Issue:** CD-key registration over HTTP (port 443 served in cleartext); photo upload staging over HTTP.
**Fix:** HTTPS-only; delete plaintext endpoints; HMAC-sign payloads if backend cannot do TLS.

### F-08 MEDIUM: JSON validator recursion unbounded (stack exhaustion)
**File:** `rson.cpp:2105-2500`
**Issue:** `JsonValidator` recursive descent with no depth cap; called on UGC/cloud JSON -> ~10-50k nested arrays exhaust stack -> crash/DoS.
**Fix:** Add `m_Depth` to `JsonValidator`, refuse > 32 (match writer cap); convert to explicit stack or cap input size.

### F-09 MEDIUM: `datBitBuffer` bit-count arithmetic overflow
**File:** `bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759`
**Issue:** `numBytes << 3` with signed `int` wraps negative; `CanReadBits` accepts negative bit counts -> heap OOB read/write.
**Fix:** Make bit-count math `int64_t`/`uint32_t` with explicit range checks; reject `numBytes < 0` and `numBytes > (INT32_MAX >> 3)`.

### F-10 MEDIUM: Bare `AssertVerify(x);` silently continues in release
**File:** `NetworkTextChat.cpp:390` (+ class audit)
**Issue:** `AssertVerify` expands to `(x)` in release; handler proceeds with uninitialized/garbage fields after failed `Import`.
**Fix:** Rewrite as `if (!AssertVerify(cond)) { log; return; }` or hard check.

### F-11 MEDIUM: Predictable randomness for network-visible values
**Files:** `NetworkTelemetry.cpp:2448,6024,6109,6130`, `NetworkObjectMgr.cpp:286`, `NetworkPlayerMgr.cpp:671`
**Issue:** Time-seeded `mthRandom`/`rand()` for telemetry sampling, object creation, handle generation -- predictable to peers.
**Fix:** Route through CSPRNG (`rand_s`/`BCryptGenRandom`/`RtlGenRandom`) or properly seeded `mt19937_64`.

### F-12/F-13 MEDIUM: Integrity checks are CRC32; scripts unsigned
**Files:** `ragesechashutility.h:14-24`, `dllnamecheckplugin.cpp:221`, `NetworkAssetVerifier.cpp`, `livep2pkeys.cpp`
**Issue:** CRC32/Jenkins hash for DLL allow-lists and asset verification -- detects corruption, not tampering; hardcoded HMAC salts extractable; `.sco`/`.agsc` unsigned -> combined with F-01 = RCE chain.
**Fix:** Authenticode/sign tool for DLLs; ed25519/ECDSA manifests for assets; TLS with pinning for all services.

### F-15 LOW: Settings/archive deserialization brittle
**Files:** `EngineSettings.cpp:246-291`, `ProjectSerializer.cpp:589-610`
**Issue:** `std::stoi`/`std::stof` uncaught -> terminate on malformed file; `EngineSettings` raw `memcpy` of POD -> padding/endianness/layout drift.
**Fix:** Wrap parse in try/catch; validate ranges; serialize field-by-field with explicit types (like `SceneSerializer`).

---

## 4. CONTRACT VIOLATIONS

| Contract | Status | Issue |
|---|---|---|
| Shader Model 5.0 | **VIOLATION in docs** | `Website/index.html:200` advertises "Shader Model 6.0+"; actual compiles use `vs_5_0`/`ps_5_0` (`EditorApp.cpp:2540-2601`, `tools/validate_shaders.py`). |
| 33.3 ms/frame (30 FPS) Series S | **Not demonstrated** | No automated gate; only CPU logs. `ReHumanLod.h:31` hard-codes 16.667 ms budget ("60 fps budget") -- inconsistent with 33.3 ms target. |
| CW Winding | OK in code, stale doc | `EditorApp.cpp:2790,3132` set `FrontCounterClockwise=FALSE`; `EditorMain.cpp:5-8` carries v16 build stamp in v21+ tree. |
| Monotonic tier taper | OK code, weak guard | `BuildingGenerator.cpp:1131-1168` clamps upper footprint; final invariant is `assert` (disabled in Release). Convert to runtime validation. |

---

## 5. PERF HOTSPOTS (Frame-Budget Risks)

1. **`EditorApp.cpp:11844-11882`** -- Every frame, every entity rebuilds `world`/`inverseWorld`/AABB from 8 transformed corners (static entities never change). **Fix:** Dirty-flag per entity; cache bounds.
2. **`EditorApp.cpp:11897`** -- `LoadTexture(".../grass.bmp")` allocates `fs::path`+`string`+`key` per frame per entity. **Fix:** Cache `Texture2D*` handle at load/resize.
3. **`EditorApp.cpp:13445-13446,12784-12785,13509-13510`** -- Three heap allocations/frame for scratch vectors (`lines`, `visibleBuildings`, `visibleNodes`). **Fix:** Hoist to reusable `Impl` members with `clear()`.
4. **`EditorApp.cpp:13008-13055`** -- Up to ~15k `MeshVertex` `push_back` + 735 KB `memcpy` + `std::sort` of 512 dust particles (recomputes squared distance in comparator). **Fix:** Precompute key/distance once, sort indices, cap drawn dust by screen size.
5. **`EditorApp.cpp:12822-12828`** -- `UploadBuildingLod()` called INSIDE render loop on LOD change -> procedural mesh gen + `CreateCommittedResource` mid-frame. **Fix:** Pre-warm all LODs off render path or budget N uploads/frame.
6. **`EditorApp.cpp:7614-7638`** -- Camera-grid crossing rebuilds 129x129 sand LOD patch with 5 `SampleTerrainHeight` calls/vertex (~83k samples) + new GPU buffers in one frame. **Fix:** Amortize across frames / reuse buffers.
7. **`EditorApp.cpp:11582-11605`** -- ReHuman `Update()` every character every frame, result discarded (`(void)pose` at :11603). **Fix:** Gate behind flag or render it.
8. **`EditorMain.cpp:1684-1689`** -- `std::getenv("AG3D_QUIT_AFTER")` + `std::atol` every frame; multiple `steady_clock::now()` calls. **Fix:** Cache once at startup; gate profiling behind debug flag.
9. **`CityRoadGridGenerator.cpp:1200-1217,155-168,180-190`** -- O(n^2) generation: restart-after-erase collinear cleanup, edge-pair intersection, `ContainsPointOrBoundary` per candidate. For 4096-point boundaries ~16M edge tests. **Fix:** Sweep-line/spatial index.
10. **`EditorApp.cpp:8190-8199`** -- Foliage collider loop continues scanning after `count >= kMaxFoliageColliders` (uses `continue`). **Fix:** Use `break`.

---

## 6. DEAD CODE / STUBS / TODOs

- **`ProjectSerializer.cpp:86-95`** -- Only TODO in `src/`: 9 serialization sections (terrain chunks, model refs, interiors, map icons, buildings, road splines, vehicles, missions, audio) not written; `archive.section_count = 0`; saved `.agproj` silently lose all scene content.
- **`EditorApp.cpp:11599-11604`** -- Full ReHuman pose computed every frame and discarded; skinned rendering unwired (`docs/REHUMAN.md:207-210`).
- **`BuildingGenerator.h:37`** -- `#include <random>` unused; generator uses own `Rng`.
- **`EditorMain.cpp:5-8`** -- Stale v16 build-stamp comment in v21+ tree.
- **`src/World/Map/InteractiveWorldMap.cpp.new`** -- Stray backup file in `src/`; not in build.
- **`AGMath.h:73`** -- `ApproxEqual()` defined, zero call sites in `src/`.
- **`EditorApp.cpp:8506,10122,11506,11531`** -- `LoadTexture(...)` results discarded; deliberate prefetches but undocumented.
- **Unnamed/unused parameters hiding unimplemented behavior:** `ActiveRagdoll.cpp:42-43`, `PopulationSpawner.cpp:110`, `TaskFSM.cpp:134,149,166,193,211` (`dt` not used by FSM).

---

## 7. MISSING CMAKE WIRING (Blocks v22 Verify Gate)

**Not registered in `CMakeLists.txt` (per `INTEGRATION_v22.md:1.2`):**

| Landed Sources | Test File | Missing |
|---|---|---|
| `src/Core/EngineSettings/v22/QualityPresets.{h,cpp}` | `v22g_presets_tests.cpp` (2222 checks) | No library target, no test target |
| `src/Gameplay/Weapons/v22/BallisticsV22.{h,cpp}`, `WeaponTuningV22.{h,cpp}` | `v22h_weapons_tests.cpp` | No library target, no test target |
| `src/Physics/Water/v22/BuoyancyV22.{h,cpp}` | `v22i_buoyancy_tests.cpp` | No library target, no test target |
| `src/PCG/v22/` (Interior, Bridge, StreetFurniture) | `v22pcg_tests.cpp` | No `PCGV22` static lib, no test target |
| `src/PCG/v22b/` (DistrictTheming, CityStyleProfile) | `v22pcgd_tests.cpp` (860 checks) | No `PCGV22B` static lib, no test target |

**Editor (`ag3d_editor`) links none of the v22 libraries** -- any editor-side call into `PCGV22/PCGV22B/AudioV22/GameplayV22` will fail to link until Step 1 adds them (`GameplayV22` additionally needs `Spline`).

---

## 8. SHADER SUBFOLDER SHIPPING TRAP

**`INTEGRATION_v22.md:1.4`** -- `ShaderDirectory()` resolves: (1) `AG3D_SHADER_DIR` env, (2) `Shaders/` next to exe, (3) source tree. CMake copy steps copy ONLY top-level `src/Shaders/*.hlsl`; subfolders `v22/`, `v22fx/`, `v22ui/`, `v22rh/` **not shipped**. Any runtime `CreateShaderFromFile("v22fx/ParticleV2.hlsl", ...)` shows fatal "SHADER FILE MISSING" modal in shipped builds while working in dev tree. **Step 2 must land before any subfolder shader is loaded at runtime.**

---

## 9. RAGDOLL TESTS -- Known Exception

**`docs/TESTS_v22.md`** -- `ragdoll_tests` still fails 4 checks (gravity should lower COM, 2x joint distance, animation blending pulls bones). Deterministic energy pump fixed (explosion frame 2 -> ~25), but ground/cone/distance instability remains. `tools/v22_verify.cmd` tolerates exactly this one failing suite; **any other failure is real**. After v22, tighten expectations to 0 failures.

---

## 10. V22 SHADER SETS -- Compile but Unwired

- `v22fx/` (Particle, Explosion, Rain, MuzzleFlash -- 9 entry points) -- `docs/SHADERS_v22FX.md` integration checklist
- `v22ui/OverlayV2.hlsl` (2 entry points) -- `docs/SHADERS_v22UI.md` checklist (dedicated root signature required: b0 is NOT `FrameCB`)
- `v22rh/` (SkinV2, HairV2, EyeV2, ClothV2 -- 8 entry points) -- **headers/stubs only per `V22_PLAN.md` R4**; `dxc` fails on `#include <cstddef>`. Must land real HLSL before wiring.
- `v22/` (BuildingV2, WaterV2, PostV2, AtmosphereSkyV2) -- full-screen V2 swaps, one commit each behind file-name constant for instant rollback.

---

## 11. ROUND 2 SECURITY -- Immediate Action Items (P0)

1. **F-01** Script VM bounds (`pc` + native index) -- mechanical, highest payoff
2. **F-02** LZ4/zlib input bounds in player-card path (+ F-14 same pattern)
3. **F-03** Mechanical replacement of every unsized `formatf(dst, src)` with sized form; delete unsized overload
4. **F-04** GLB/glTF parse hardening (try/catch + index/size validation)
5. **F-07** HTTPS everywhere; drop plaintext endpoints

---

## 12. VERIFICATION COMMANDS (Exact)

```bat
:: Baseline
cmake -S F:\AG3D\AG3dC++ -B F:\AG3D\AG3dC++\build_v22 -G "Visual Studio 18 2026" -A x64 -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22 -DBUILD_TESTING=ON
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --parallel
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py

:: Headless editor smoke
set AG3D_DEMO_CITY=1
set AG3D_RAYTEST=1
set AG3D_QUIT_AFTER=240
F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"RAYTEST" F:\AG3D\Release\editor_log.txt    rem must show maxErr=0.000px
findstr /c:"ERROR"   F:\AG3D\Release\editor_log.txt    rem must find nothing
findstr /c:"RENDER fps=" F:\AG3D\Release\editor_log.txt

:: Full gate
cmd /c F:\AG3D\AG3dC++\tools\v22_verify.cmd
python F:\AG3D\AG3dC++\tools\v22e\bench.py --exe-dir F:\AG3D\Release\v22 --runs 3
```

---

## 13. SUMMARY -- Next Steps (Priority Order)

1. **Fix whiteTexture double-free** (crash blocker) -- `EditorApp.cpp:1170,3400,2038`
2. **Wire missing CMake targets** (SettingsV22, WeaponsV22, BuoyancyV22, PCGV22, PCGV22B, + editor links) -- `CMakeLists.txt`
3. **Ship shader subfolders** (v22, v22fx, v22ui, v22rh) -- `CMakeLists.txt` copy commands
4. **Consolidate DeterministicRng** + fix PCG RNG -- `AGMath.h`, `BuildingGenerator.cpp`, domain headers
5. **Address top 3 perf hotspots** (per-frame allocs, LOD upload mid-frame, ReHuman discard) -- `EditorApp.cpp`
6. **Execute P0 security fixes** (F-01 through F-07) -- network/script/asset loaders
7. **Complete ProjectSerializer 9 sections** -- `ProjectSerializer.cpp`
8. **Wire v22fx/v22ui shaders** (PSOs, VBs, draw calls) -- `EditorApp.cpp` + `docs/SHADERS_v22FX/UI.md`
9. **Land real v22rh HLSL** (replace stubs) -- `src/Shaders/v22rh/`
10. **Full-screen V2 swaps** (BuildingV2, WaterV2, PostV2, AtmosphereSkyV2) -- one commit each
11. **GameplayV22 + AudioV22 editor hookup** -- `EditorApp.cpp`
12. **Docs/changelog + release gate** -- `ENGINE_DOCS.md`, `TESTS_v22.md`, `tools/v22_verify.cmd`

---

**Report written to:** `F:\AG3D\AG3dC++\docs\REVIEW_v22_f05.md`
**Scope:** Read-only audit of `src/`, `docs/`, `tools/`, `Website/`, dumps 1-3. No source files modified.

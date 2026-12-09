# AG3D v22 Audit Round 1 || REVIEW_v22_a01.md  
  
**Scope:** Read-only audit of AG3D v22 source tree (dumps 1-3). No code modified.  
**Outputs:** This report + F:\AG3D\AG3dC++\v22r_a01_tests.cpp (new regression tests).  
**Contracts:** C++20 / D3D12 / SM 5.0 / Y-up LH CW / 48-byte BuildingVertex / 33.3 ms frame budget.  
**Mode:** ROUND 1 - critical crashes, contract violations, determinism, security, perf hotspots. 
---  
  
## 1. CRASH ROOT-CAUSE (S1 - DEFINITIVE)  
  
**File:** src/Editor/EditorApp.cpp  
**Lines:** 1170 (whiteTexture declaration), 3400 (CreateWhiteTexture), 1851 (textureCache.clear()), 2038 (whiteTexture.reset())  
  
**Finding:** whiteTexture is a second owning unique_ptr over a Texture2D already owned by textureCache (unordered_map<string, unique_ptr<Texture2D>>).  
- CreateTexture returns a raw pointer; on success the unique_ptr is moved into textureCache.  
- CreateWhiteTexture wraps that same raw pointer in whiteTexture.reset(...).  
- Impl::Shutdown() calls textureCache.clear() (first delete) then whiteTexture.reset() (second delete || 0xC0000374 heap corruption).  
  
**Evidence from crash dump:** RtlFreeHeap -> ucrtbase!free_base -> std::default_delete<Texture2D>::operator() at EditorApp.cpp:2038 (built binary) / line 2037 (current source). 
  
**Fix (minimal):**  
<<<cpp  
// Line 1170: change to non-owning alias  
Texture2D* whiteTexture = nullptr;  // was: std::unique_ptr<Texture2D> whiteTexture;  
  
// Line 3400:  
whiteTexture = CreateTexture(" "__white, white, 1, 1);  
return whiteTexture != nullptr;  
  
// Line 2038: remove or change to  
whiteTexture = nullptr;  // no delete; textureCache is sole owner  
>>> 
  
**Systemic fix:** Ban owning aliases from CreateTexture/LoadTexture returns. Add debug ownership assert. Add regression test (Initialize -> Shutdown + forced init-failure path) under ASan.  
  
---  
  
## 2. CONTRACT VIOLATIONS  
  
| Contract | Status | Location / Issue |  
|----------|--------|------------------|  
| Y-up | OK | BuildingGenerator.h:8, EditorApp.cpp:9832 |  
| Left-handed | OK | XMMatrixPerspectiveFovLH, XMMatrixLookAtLH throughout |  
| CW winding (FrontCounterClockwise=FALSE) | OK in code, stale doc | EditorApp.cpp:2790, :3132 set FALSE; EditorMain.cpp:5-8 carries v16 build stamp in v22 tree |  
| BuildingVertex == 48 B | OK | BuildingGenerator.h:52-58 static_assert |  
| Monotonic tier taper | OK code, weak guard | BuildingGenerator.cpp:1131-1168 clamps; final check is assert (disabled in Release) -> convert to runtime validation |  
| C++20 | OK | CMakeLists.txt:4-5 |  
| D3D12 | OK | Renderer is D3D12-only |  
| Shader Model 5.0 | OK in build, violation in docs | All compiles target vs_5_0/ps_5_0; Website/index.html:200 advertises SM 6.0+ - contradicts contract |  
| 33.3 ms/frame (30 FPS) Series S | Not demonstrated | No automated gate; CPU logs only. ReHumanLod.h:31 hard-codes 16.667 ms budget (60 FPS) - inconsistent with 33.3 ms target | 
  
---  
  
## 3. DETERMINISM VIOLATIONS  
  
| ID | Severity | Description | Location |  
|----|----------|-------------|--------|  
| V1 | REAL | PCG uses private Rng (xorshift32) instead of DeterministicRng. Seed 0 maps to 0x9e3779b9u vs engine 0x6D2B79F5u - different streams for same seed. | BuildingGenerator.cpp:100-127 (class Rng), used throughout :602-1189, :3529-3793 |  
| V2 | Soft | CityRoadGridGenerator.cpp:67-75 uses stateless Hash01(seed  salt) - second randomness mechanism. Document or unify via AGMath.h Hash32/HashCombine. | CityRoadGridGenerator.cpp:813,821,897-1299 |  
| V3 | Maintenance risk | Four duplicate DeterministicRng classes - AGMath.h:872-907, AIMath.h:142-166, AtmosphereMath.h:236-256, GameplayMath.h:181-205. Different method sets. | Consolidate to single definition in AGMath.h with using aliases. |  
| V4 | Guideline breach | ApproxEqual defined at AGMath.h:73 - zero call sites in src/. Direct float comparisons in sim: PlayerController.cpp:321, ActiveRagdoll.cpp:71. | Adopt ApproxEqual for computed predicates or narrow guideline. |  
| V5 | Minor | VehicleHandling.cpp:11 hard-codes dt = 0.016f instead of 1.0f/60.0f (~4% period error). | Replace with shared fixed step. | 
  
---  
  
## 4. PERF HOTSPOTS (Frame-Budget Risks)  
  
| # | Location | Issue | Impact |  
|---|----------|-----|--------|  
| 1 | EditorApp.cpp:11844-11882 | Per-frame rebuild of world/inverseWorld/AABB for every entity, even static ones | Dirty-flag + cache bounds |  
| 2 | EditorApp.cpp:11897 | LoadTexture(.../grass.bmp, 512) allocates fs::path + std::string + key concat every frame per entity | Cache Texture2D* at load/resize |  
| 3 | EditorApp.cpp:13445-13446, :12784-12785, :13509-13510 | Three heap allocations/frame for scratch std::vectors (lines, visibleBuildings, visibleNodes) | Hoist to reusable Impl members with clear() |  
| 4 | EditorApp.cpp:13008-13055 | ~15k MeshVertex push_backs + 735 KB memcpy/frame for particles; std::sort of 512 dust particles recomputes distance in comparator | Precompute key, sort indices, cap drawn dust |  
| 5 | EditorApp.cpp:12822-12828 | UploadBuildingLod() called inside render loop on LOD change - procedural mesh gen + CreateCommittedResource mid-frame | Pre-warm LODs off render path; budget N uploads/frame |  
| 6 | EditorApp.cpp:7614-7638 | Camera-grid crossing rebuilds 129x129 sand LOD patch (~83k SampleTerrainHeight calls) + new GPU buffers in one frame | Amortize across frames / reuse buffers |  
| 7 | EditorApp.cpp:11582-11605 | ReHuman Update() every frame, result discarded (skinned rendering unwired) | Gate behind flag or wire rendering |  
| 8 | EditorMain.cpp:1684-1689 | std::getenv(AG3D_QUIT_AFTER) + std::atol every frame; multiple steady_clock::now() calls | Cache at startup; gate profiling behind debug flag |  
| 9 | CityRoadGridGenerator.cpp:1200-1217, :155-168, :180-190 | O(n2) generation: restart-after-erase collinear cleanup, edge-pair intersection, per-candidate ContainsPointOrBoundary | Sweep-line / spatial index for 4096-point boundaries |  
|10 | EditorApp.cpp:8190-8199 | Foliage collider loop continues scanning after count  (uses continue not break) | Minor; use break | 
  
---  
  
## 5. SECURITY AUDIT FINDINGS (from addendum in AUDIT_v22.md)  
  
| ID | Sev | Area | Finding |  
|----|-----|------|-------|  
| F-01 | CRITICAL | Script VM | Unchecked pc + OP_NATIVE indexes native table with unvalidated 16-bit immediate - forged .sco = RCE. All guards are DEV_ONLY/Assert (compiled out in Release). thread.cpp:1002,1011,1155 | 
| F-02 | HIGH | Network / LZ4 | Player-card stat blob: LZ4_decompress_fast with no source bound; header read before size check. PlayerCardDataParserHelper.cpp:71-107,405 |  
| F-03 | HIGH | Format strings | Untrusted strings (UGC names, gamer tags, script strings) used as printf format across script/audio/AI/network. formatf(dst, src) with no size. |  
| F-04 | HIGH | Asset loader | GLB/glTF: uncaught json::parse, unchecked bufferView/accessor indices, unbounded reserve(count). tiny_gltf.cpp:73,248-326 |  
| F-05 | HIGH | Asset loader | OBJ: unchecked face indices (wrap to 0xFFFFFFFF); AGMAT: resize((size_t)count) from untrusted int. ModelImporter.cpp:52,147-148 |  
| F-06 | MED-HIGH | Path traversal | UGC/cloud paths: .. never filtered; formatf into 64-byte m_szCloudPath. UserContentManager.cpp:2705-2734, CloudManager.cpp:1329 |  
| F-07 | MEDIUM | Transport | Plaintext HTTP for auth/registration/CD-key endpoints. HttpUpload.cpp:1013,1015,2503,2506 |  
| F-08 | MEDIUM | JSON parser | JsonValidator recursion no depth cap - stack exhaustion on hostile JSON. rson.cpp:2105-2500 | 
| F-09 | MEDIUM | Bitbuffer | numBytes shifted left 3 int overflow; CanReadBits accepts negative bit counts. bitbuffer.cpp:169,275,296... |  
| F-10 | MEDIUM | Release semantics | Bare AssertVerify(x); as statement - silently continues on failure in Release. NetworkTextChat.cpp:390 |  
| F-11 | MEDIUM | RNG | Time-seeded mthRandom/rand() for network-visible values (predictable). NetworkTelemetry.cpp:2448,6024... |  
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins hashes for DLL/assets; hardcoded HMAC salts - all forgeable. ragesechashutility.h, dllnamecheckplugin.cpp, livep2pkeys.cpp |  
| F-13 | MEDIUM | Script authenticity | .sco/.agsc unsigned; combined with F-01 = RCE chain. |  
| F-14 | MEDIUM | LZ4 (cache) | netCatalogCache same unbounded LZ4_decompress_fast pattern. Catalog.cpp:2297-2300 |  
| F-15 | LOW | Settings | std::stoi/stof uncaught in .agproj parse; raw POD memcpy of EngineSettings (padding/UB). EngineSettings.cpp:246-291 | 
  
---  
  
## 6. DEAD CODE / STUBS / TODOs  
  
- ProjectSerializer.cpp:86-95 - only TODO in src/: nine serialization sections commented out; archive.section_count = 0; saved .agproj silently loses all scene content.  
- EditorApp.cpp:11599-11604 - Full ReHuman pose computed every frame and discarded ((void)pose).  
  
---  
  
## 6. DEAD CODE / STUBS / TODOs  
  
- ProjectSerializer.cpp:86-95 - only TODO in src/: nine serialization sections commented out; archive.section_count = 0; saved .agproj silently loses all scene content.  
- EditorApp.cpp:11599-11604 - Full ReHuman pose computed every frame and discarded ((void)pose).  

---

## 6. DEAD CODE / STUBS / TODOs

- ProjectSerializer.cpp:86-95 - only TODO in src/: nine serialization sections commented out; archive.section_count = 0; saved .agproj silently loses all scene content.
- EditorApp.cpp:11599-11604 - Full ReHuman pose computed every frame and discarded ((void)pose).
- BuildingGenerator.h:37 - #include <random> unused (uses own Rng).
- EditorMain.cpp:5-8 - Stale v16 build-stamp comment in v22 tree.
- World/Map/InteractiveWorldMap.cpp.new - Stray backup file in src/.
- Multiple unnamed/unused parameters (dt in FSM, debris, one-shot static logging flags, reserved shader fields).
- AGMath.h:73 ApproxEqual defined but zero call sites.

---

## 7. SHADER SET STATUS

| Set | Status | Notes |
|-----|--------|-------|
| v22fx (Particle/Explosion/Rain/MuzzleFlash) | Compiles (9 entry points) | Not wired - needs PSOs, VBs, draw calls in EditorApp.cpp |
| v22ui (OverlayV2) | Compiles (2 entry points) | Not wired - needs dedicated root signature (b0 != FrameCB), PSOs |
| v22rh (Skin/Hair/Eye/Cloth V2) | Headers only (no entry points) | dxc fails on #include <cstddef>; must be real HLSL before wiring |
| v22/ (BuildingV2, WaterV2, PostV2, AtmosphereSkyV2) | Compile | Not swapped - one-line file-name constants in CreatePipelines per INTEGRATION_v22.md Step 10 |

Critical: tools/v22_verify.cmd hard-codes 40-entry dxc job list; misses 11 new entry points from v22fx/v22ui. Must switch to tools/v22/shader_matrix.py (discovers all recursively).

---

## 8. CMAKE / BUILD GAPS

| Missing | Required For |
|---------|--------------|
| SettingsV22 static lib + v22g_presets_tests target | QualityPresets module |
| WeaponsV22 static lib + v22h_weapons_tests target | Ballistics/WeaponTuning v22 |
| BuoyancyV22 static lib + v22i_buoyancy_tests target | Deterministic buoyancy |
| PCGV22 / PCGV22b libs + test targets | PCG v22 / v22b modules |
| Editor links: PCGV22, PCGV22b, AudioV22, GameplayV22, Spline | Later integration steps |

---

## 9. TEST BASELINE (from TESTS_v22.md)

ctest: 25/25 passed (100%) - including ragdoll_tests (FIXED in v22)
Headless editor: exit 0, " 8. Clean shutdown complete\, no editor_crash.txt
RAYTEST maxErr=0.000px; RENDER fps=51-56, gpu 15.6-19.3 ms, cpu ~0.6-1.0 ms
dxc matrix: all editor-wired entry points compile (SM 5.0)

Known exception: ragdoll_tests still has 4 failing checks (ground/cone/distance instability) - tolerated by v22_verify.cmd.

---

## 10. ROUND 2+ PLAN (SHORT SUMMARY)

Round 2 (Security hardening):
- F-01: Add bounds checks to script VM (pc validation, native index clamp).
- F-02/F-14: Replace LZ4_decompress_fast with LZ4_decompress_safe + source bound.
- F-03: Mechanical replacement of all unsized formatf(dst, src) -> formatf(dst, sizeof dst, " %s\, src).
- F-04: Wrap GLB loader in try/catch; validate all indices/sizes.
- F-07: HTTPS-only endpoints; drop plaintext CD-key registration.
- F-08: Add depth cap (32) to JsonValidator.
- F-10: Eliminate bare AssertVerify statements (grep pattern).
- F-12/F-13: Begin ed25519 signing for .sco/assets.

Round 3 (Perf & Determinism):
- Fix top 5 per-frame allocations (dirty-flag static entities, cache texture handles, hoist scratch vectors).
- Consolidate 4x DeterministicRng -> single AGMath.h definition.
- Replace PCG Rng with DeterministicRng.
- Add ApproxEqual usage in simulation predicates.
- Pre-warm building LODs; amortize sand LOD rebuild.

Round 4 (Shader Integration):
- Wire v22fx/v22ui per SHADERS_v22FX.md/SHADERS_v22UI.md checklists.
- Land real HLSL for v22rh (replace header stubs).
- Swap V2 shaders one-at-a-time behind file-name constants (BuildingV2 -> WaterV2 -> PostV2 -> AtmosphereSkyV2 -> ReHuman V2).
- Switch v22_verify.cmd dxc gate to shader_matrix.py.

Round 5 (CMake Completion):
- Add 3 missing v22 libs + 3 test targets.
- Link 5 v22 libs into editor.
- Full v22_verify.cmd green gate.

---

## 11. FILE:LINE INDEX FOR QUICK NAVIGATION

S1 Crash:           EditorApp.cpp:1170, 3400, 1851, 2038
Contract SM6:       Website/index.html:200
V1 PCG Rng:         BuildingGenerator.cpp:100-127, 602-1189, 3529-3793
V3 4x DeterministicRng: AGMath.h:872, AIMath.h:142, AtmosphereMath.h:236, GameplayMath.h:181
Perf #1:            EditorApp.cpp:11844-11882
Perf #2:            EditorApp.cpp:11897
Perf #3:            EditorApp.cpp:13445, 12784, 13509
Perf #4:            EditorApp.cpp:13008-13055
Perf #5:            EditorApp.cpp:12822-12828
Perf #6:            EditorApp.cpp:7614-7638
Perf #7:            EditorApp.cpp:11582-11605
Perf #8:            EditorMain.cpp:1684-1689
Perf #9:            CityRoadGridGenerator.cpp:1200, 155, 180
F-01 Script VM:     thread.cpp:1002, 1011, 1155
F-02 LZ4:           PlayerCardDataParserHelper.cpp:71-107, 405
F-03 Format strings: commands_datafile.cpp:1189, 1310, 1390, 1499; NetworkVoiceSession.cpp:75
F-04 GLB:           tiny_gltf.cpp:73, 248-326
F-05 OBJ/AGMAT:     ModelImporter.cpp:52, 147-148
F-06 Path traversal: UserContentManager.cpp:2705, 3888; CloudManager.cpp:1329
F-07 HTTP:          HttpUpload.cpp:1013, 1015, 2503, 2506
F-08 JSON depth:    rson.cpp:2105-2500
F-09 Bitbuffer:     bitbuffer.cpp:169, 275, 296
F-10 AssertVerify:  NetworkTextChat.cpp:390
F-11 Time RNG:      NetworkTelemetry.cpp:2448, 6024
F-12 CRC32:         ragesechashutility.h:14; dllnamecheckplugin.cpp:221
ProjectSerializer TODO: ProjectSerializer.cpp:86-95
ReHuman discarded:  EditorApp.cpp:11599-11604
v22rh stubs:        src/Shaders/v22rh/*.hlsl (no entry points)
CMake gaps:         CMakeLists.txt (see §8)
Shader matrix gap:  tools/v22_verify.cmd (hard-coded 40 vs 51 discovered)

**END OF REVIEW_v22_a01.md**

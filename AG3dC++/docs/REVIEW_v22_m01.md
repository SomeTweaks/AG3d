# AG3D v22 Audit Review — SECURITY Round 13 + Determinism/Contracts/Perf

**Scope:** Read-only audit of F:\AG3D\AG3dC++\src (133+ files), ENGINE_DOCS.md, CMakeLists.txt, tools/, docs/, and F:\AG3D\Release\editor_crash.txt. No source files modified; this report is the only output.

**Source data:** Release/dumps/dump1.txt, dump2.txt, dump3.txt (full read).

---

## 1. CRASH ROOT-CAUSE (S1 — Definitive)

**File:** src/Editor/EditorApp.cpp

| Line | Issue |
|------|-------|
| 1170 | std::unique_ptr<Texture2D> whiteTexture; — second owning pointer |
| 3398-3401 | CreateWhiteTexture() does whiteTexture.reset(CreateTexture( __white, white, 1, 1)); — wraps cache-owned raw pointer in a second unique_ptr |
| 1851 | Impl::Shutdown() calls textureCache.clear() — first delete |
| 2038 | whiteTexture.reset(); — second delete on dangling pointer -> 0xC0000374 (heap corruption) |

**Corroboration:** The existing comment at EditorMain.cpp:1706-1708 (WaitForGpu fixes heap corruption) is a misdiagnosis — WaitForGpu() cannot prevent CPU-side double-free. Repo-wide grep for .reset(<expr>) finds only this one aliased owner.

**Fix (minimal):**
- Line 1170: change to Texture2D* whiteTexture = nullptr;
- Line 3400: whiteTexture = CreateTexture(__white, white, 1, 1); return whiteTexture != nullptr;
- Line 12037: replace whiteTexture.get() with whiteTexture
- Line 2038: replace whiteTexture.reset(); with whiteTexture = nullptr; (or delete line)

**Systemic fix:** Make textureCache sole owner; ban owning aliases; add GetOrCreateTexture helper; convert all unique_ptr<Texture2D> members to raw pointers; add debug ownership assert; add regression test (Initialize->Shutdown + forced Initialize-failure) under ASan.

---

## 2. SECURITY AUDIT — Ranked Findings (from AUDIT_v22.md addendum)

**Context:** Network peer is *untrusted*. .sco/.agsc scripts, glTF/GLB/OBJ assets, .agproj files are *semi-trusted*. Release build (__ASSERT=0, __FINAL).

| ID | Sev | Area | Finding | Location |
|----|-----|------|---------|----------|
| **F-01** | **CRITICAL** | Script VM | Unchecked pc + OP_NATIVE indexes native table with unvalidated 16-bit immediate -> OOB function-pointer call (RCE-class). All guards are DEV_ONLY/Assert -> compiled out. | thread.cpp:1002,1011,1155,1324,1333,1435,1599; program.h:69-75,158 |
| **F-02** | **HIGH** | Network/LZ4 | Player-card stat blob: LZ4_decompress_fast with no source bound; header read before size check -> heap OOB read. gnetAssertf logs but continues. | PlayerCardDataParserHelper.cpp:71-107,405,410-433 |
| **F-03** | **HIGH** | Format strings | Untrusted strings (UGC names, gamer tags, script strings) used as printf format in formatf(dst, src) with no size -> classic format-string write. 13 sites across script/audio/AI/network. | commands_datafile.cpp:1189,1310,1390,1499; NetworkVoiceSession.cpp:75; scriptaudioentity.cpp:6489,6498,6664,6673; ambientaudioentity.cpp:4621,4643; MovieClipText.cpp:230; VehicleDebugInfo.cpp:170,414,416,438,440,463,465; commands_network.cpp:357-360 |
| **F-04** | **HIGH** | Asset loader | GLB/glTF: uncaught json::parse, unchecked bufferViews[...] indices, unbounded reserve(count), unvalidated componentType/offsets -> crash/OOB. | tiny_gltf.cpp:73,248-326 |
| **F-05** | **HIGH** | Asset loader | OBJ importer: unchecked face indices (negative/huge wrap); AGMAT loader resize((size_t)count) from untrusted int -> OOM/crash. | ModelImporter.cpp:52,147-148 |
| **F-06** | **MED-HIGH** | Path traversal | UGC/cloud paths: .. never filtered; formatf into 64-byte m_szCloudPath; server-controlled m_szLocalPath builds local paths -> write outside sandbox. | UserContentManager.cpp:2705-2734,3888,3567,2899-2903; CloudManager.cpp:1308,1329; SocialClubFeed.cpp:746 |
| **F-07** | **MEDIUM** | Transport | Plaintext HTTP for auth/registration/telemetry (CD-key registration over HTTP). | HttpUpload.cpp:1013,1015,2503,2506; savegame_queued_operations.cpp:5400 |
| **F-08** | **MEDIUM** | JSON parser | RsonReader::ValidateJson recursion has **no depth cap** -> stack exhaustion on hostile UGC/cloud JSON. | rson.cpp:2105-2500; called from commands_datafile.cpp:1253,1290,1445,1479 |
| **F-09** | **MEDIUM** | Bitbuffer | numBytes << 3 int overflow; CanReadBits accepts negative bit counts -> heap OOB. | bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759; bitbuffer.h:445-450 |
| **F-10** | **MEDIUM** | Release-semantics | Bare AssertVerify(x); as guard — silently continues on failure in release. | NetworkTextChat.cpp:390 (+ class audit) |
| **F-11** | **MEDIUM** | RNG | Time-seeded PRNG / rand() for network-visible values (predictable). | NetworkTelemetry.cpp:2448,6024,6109,6130; NetworkObjectMgr.cpp:286; NetworkPlayerMgr.cpp:671 |
| **F-12** | **MEDIUM** | Anti-tamper | CRC32/Jenkins hashes for DLL/asset allow-lists; hardcoded HMAC salts — all forgeable/extractable. | ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221; NetworkAssetVerifier.cpp; livep2pkeys.cpp |
| **F-13** | **MEDIUM** | Script auth | .sco/.agsc unsigned; combined with F-01 = RCE. Signing missing. | script load path, NetworkAssetVerifier.cpp |
| **F-14** | **MEDIUM** | LZ4 (cache) | netCatalogCache uses same unbounded LZ4_decompress_fast; AES key embedded. | Catalog.cpp:2297-2300,2554 |
| **F-15** | **LOW** | Settings | std::stoi/stof uncaught in .agproj parsing -> crash on malformed file; raw POD memcpy of EngineSettings (padding/UB). | EngineSettings.cpp:246-291; ProjectSerializer.cpp:589-610 |
| **F-16** | **LOW** | Hygiene | Debug vsprintf into 256-byte stack buffer; double-format. | VehicleDebugInfo.cpp:414,438,463; commands_network.cpp:357-373 |
| **F-17** | **LOW** | Determinism | Wall-clock seeds for replicated-visible sampling; atMap hash-order dependence. | NetworkTelemetry.cpp, NetworkPlayerMgr.cpp:671 |
| **F-18** | **INFO** | Auth chain | End-to-end content authenticity absent: scripts unsigned, cloud XML no signature, CRC != tampering detection. | aes.h, SocialClubFeed.cpp, livep2pkeys.cpp |

---

## 3. CONTRACT VIOLATIONS (from ENGINE_DOCS.md Determinism Guidelines)

| Contract | Status | Evidence |
|----------|--------|----------|
| Y-up | OK | BuildingGenerator.h:8, EditorApp.cpp:9832 uses up=(0,1,0) |
| Left-handed | OK | XMMatrixPerspectiveFovLH, XMMatrixLookAtLH throughout |
| CW winding (FrontCounterClockwise=FALSE) | OK code, stale doc | EditorApp.cpp:2790,3132 set FALSE; EditorMain.cpp:5-8 carries **v16 build stamp** in v21/v22 tree |
| BuildingVertex == 48 B | OK | BuildingGenerator.h:52-58 static_assert |
| Monotonic tier taper | OK code, weak guard | BuildingGenerator.cpp:1131-1168 clamps; final check is assert (disabled in Release) |
| C++20 | OK | CMakeLists.txt:4-5 CMAKE_CXX_STANDARD 20 |
| D3D12 | OK | Links d3d12; renderer D3D12-only |
| Shader model 5.0 | **VIOLATION in docs** | All compiles use vs_5_0/ps_5_0; **but** Website/index.html:200 advertises Shader Model 6.0+ |
| 33.3 ms/frame (30 FPS) | Not demonstrated | No automated gate; CPU logs only. ReHumanLod.h:31 hard-codes 16.667 ms budget (60 fps budget) — inconsistent with 33.3 ms Series S target. |

---

## 4. DETERMINISM VIOLATIONS

| ID | Issue | Location |
|----|-------|----------|
| **V1** | PCG uses private Rng (xorshift32) instead of DeterministicRng; different zero-seed convention (0x9e3779b9u vs 0x6D2B79F5u) | BuildingGenerator.cpp:100-127; used throughout :602-1189,3529-3793 |
| **V2** | Stateless Hash01 used instead of DeterministicRng (second randomness mechanism) | CityRoadGridGenerator.cpp:67-75,813,821,897-1299 |
| **V3** | **Four duplicate DeterministicRng classes** with different method sets | AGMath.h:872-907, AIMath.h:142-166, AtmosphereMath.h:236-256, GameplayMath.h:181-205 |
| **V4** | ApproxEqual defined but **zero call sites** in src/; direct float comparisons used | AGMath.h:73; PlayerController.cpp:321, ActiveRagdoll.cpp:71 |
| **V5** | Hard-coded dt = 0.016f instead of 1.0f/60.0f (~4% period error) | VehicleHandling.cpp:11 |

---

## 5. PERF HOTSPOTS (Frame-Budget Risks)

| # | Location | Issue |
|---|----------|-------|
| 1 | EditorApp.cpp:11844-11882 | Every frame: rebuild world/inverseWorld/AABB for **every** entity (even static). Dirty-flag needed. |
| 2 | EditorApp.cpp:11897 | LoadTexture(...) allocates fs::path + std::string + key string every frame. Cache Texture2D*. |
| 3 | EditorApp.cpp:13445-13446, 12784-12785, 13509-13510 | Three heap allocations/frame for scratch std::vectors. Hoist to reusable Impl members. |
| 4 | EditorApp.cpp:13008-13055 | ~15k MeshVertex push_backs + 735 KB memcpy/frame for particles; std::sort recomputes distance in comparator. Precompute key, cap by screen size. |
| 5 | EditorApp.cpp:12822-12828 | UploadBuildingLod() called **inside render loop** on LOD change — procedural mesh gen + CreateCommittedResource mid-frame. Pre-warm off render path. |
| 6 | EditorApp.cpp:7614-7638 | Camera-grid crossing rebuilds 129x129 sand LOD (~83k SampleTerrainHeight calls) + new GPU buffers in one frame. Amortize/reuse. |
| 7 | EditorApp.cpp:11582-11605 | ReHuman Update() every frame, result discarded ((void)pose). Gate behind flag. |
| 8 | EditorMain.cpp:1684-1689 | std::getenv(AG3D_QUIT_AFTER) + std::atol every frame; multiple steady_clock::now() calls. Cache once. |
| 9 | CityRoadGridGenerator.cpp:1200-1217,155-168,180-190 | O(n^2) generation: collinear cleanup, IsSimplePolygon() edge-pair intersection, ContainsPointOrBoundary() per candidate. For 4096-point boundary ~16M edge tests. Use sweep-line/spatial index. |
| 10 | EditorApp.cpp:8190-8199 | Foliage collider loop continues scanning after count >= kMaxFoliageColliders (uses continue); should break. |

---

## 6. DEAD CODE / STUBS / TODOs

| Location | Issue |
|----------|-------|
| ProjectSerializer.cpp:86-95 | Only TODO in src/: nine serialization sections (terrain chunks, model refs, interiors, map icons, buildings, road splines, vehicles, missions, audio) **not written**; params commented out; archive.section_count = 0 — saved .agproj files **silently lose all scene content**. |
| EditorApp.cpp:11599-11604 | Full ReHuman pose computed every frame and discarded ((void)pose); skinned rendering unwired. |
| BuildingGenerator.h:37 | #include <random> unused; generator uses own Rng. |
| EditorMain.cpp:5-8 | Stale v16 build-stamp comment in v21+ tree. |
| src/World/Map/InteractiveWorldMap.cpp.new | Stray backup file in src/ — not in build, should be removed. |
| ActiveRagdoll.cpp:42-43, PopulationSpawner.cpp:110, TaskFSM.cpp:134,149,166,193,211 | Unnamed/unused parameters hiding unimplemented behavior (e.g., dt not used by FSM). |
| AGMath.h:73 | ApproxEqual() defined, **zero call sites** in src/. |

---

## 7. SHADER / RENDERER ISSUES

| Issue | Location |
|-------|----------|
| v22rh/*.hlsl are **not HLSL** — contain only comment blocks + #include <cstddef>; dxc fails with fatal error: 'cstddef' file not found. Must be replaced with real HLSL or renamed to .h before wiring. | src/Shaders/v22rh/ |
| Shader matrix discovers 51 entry points (72 in INTEGRATION_v22.md), but tools/v22_verify.cmd hard-codes 40-entry list — misses v22fx/v22ui/v22rh. | tools/v22_verify.cmd |
| CreateShaderFromFile supports **only ONE define** — v22rh skinned variants rely on single REHUMAN_SKINNED macro; adding a second macro breaks it. | EditorApp.cpp helper |
| Runtime shader lookup order: (1) AG3D_SHADER_DIR env, (2) Shaders\ next to exe, (3) source tree. **Subfolders v22/, v22fx/, v22ui/, v22rh/ not shipped** — any runtime load shows fatal SHADER FILE MISSING modal in shipped builds. | EditorApp.cpp:1604, CMakeLists.txt copy commands |
| OverlayV2 CB at b0 != FrameCB — binding it through shared root signature corrupts every later pass. Needs dedicated overlayV2RootSig. | SHADERS_v22UI.md |

---

## 8. CMake / BUILD WIRING GAPS

| Missing | Required by |
|---------|-------------|
| SettingsV22 static lib (QualityPresets.cpp) + test target v22g_presets_tests | v22g_presets_tests.cpp |
| WeaponsV22 static lib (BallisticsV22.cpp, WeaponTuningV22.cpp) + test target v22h_weapons_tests | v22h_weapons_tests.cpp |
| BuoyancyV22 static lib (BuoyancyV22.cpp) + test target v22i_buoyancy_tests | v22i_buoyancy_tests.cpp |
| PCGV22 (InteriorGenerator, BridgeGenerator, StreetFurniture) + test target | v22pcg_tests.cpp |
| PCGV22B (DistrictTheming, CityStyleProfile) + test target | v22pcgd_tests.cpp |
| Editor link: add PCGv22, PCGv22b, AudioV22, GameplayV22, Spline to ag3d_editor | INTEGRATION_v22.md Step 1 |

---

## 9. TEST BASELINE (from TESTS_v22.md)

| Test Suite | v21 Result | v22 Result |
|------------|------------|------------|
| ragdoll_tests | Failed (13 checks) | **Fixed** — energy pump removed; 4 checks still fail (ground/cone/distance instability, documented out of scope) |
| All other 17 suites | Passed | Passed |
| New v22 suites | — | v22_feature_tests, v22pcgd_tests, v22d_streaming_tests, v22e_bench_tests, v22pcg_tests, v22c_audio_tests, v22f_gameplay_tests — all green |
| Headless editor | N/A | Exit 0, RAYTEST maxErr=0.000px, RENDER fps=51-56, gpu 15.6-19.3 ms, cpu ~0.6-1.0 ms (within 33.3 ms budget) |

---

## 10. SECURITY REMEDIATION ORDER

**P0 (Ship-blockers, remote memory safety):**
1. **F-01** — Script VM bounds (pc + native index). Small, mechanical, highest payoff.
2. **F-02** — LZ4/zlib input bounds in player-card path (+ F-14 same pattern).
3. **F-03** — Mechanical replacement of every unsized formatf(dst, src) with formatf(dst, sizeof dst, %s, src); delete unsized overload.
4. **F-04** — GLB/glTF parse hardening (try/catch + index/size validation).
5. **F-07** — HTTPS everywhere; drop plaintext endpoints.

**P1 (Exploit-adjacent / robustness):**
6. **F-08** — Add depth cap to JsonValidator.
7. **F-06** — Path sanitizer for UGC/cloud paths + size-bounded copies.
8. **F-05** — OBJ/AGMAT bounds checks.
9. **F-10** — Eliminate bare AssertVerify statements (grep \bAssertVerify\( not followed by if).
10. **F-12/F-13** — Start signing work (ed25519 detached signature for .sco closes worst case).

**P2 (Hardening/hygiene):** F-09 (int64 bit math + fuzz datBitBuffer), F-11 (CSPRNG), F-15, F-16.

---

## 11. IMMEDIATE ACTION ITEMS (Priority)

| # | Action | File(s) | Effort |
|---|--------|---------|--------|
| 1 | Fix whiteTexture double-free (S1) | EditorApp.cpp:1170,3400,12037,2038 | 15 min |
| 2 | Correct misdiagnosis comment | EditorMain.cpp:1706-1708 | 5 min |
| 3 | Add Initialize/Shutdown + forced-failure regression test under ASan | New test file | 1 hr |
| 4 | Consolidate 4x DeterministicRng -> single in AGMath.h + aliases | AGMath.h, AIMath.h, AtmosphereMath.h, GameplayMath.h | 2 hr |
| 5 | Replace PCG Rng with DeterministicRng; delete <random> include | BuildingGenerator.cpp:100-127 | 1 hr |
| 6 | Fix Website/index.html SM6.0+ claim -> SM5.0 | Website/index.html:200 | 5 min |
| 7 | Wire 3 missing v22 libs + 3 test targets in CMakeLists.txt | CMakeLists.txt | 30 min |
| 8 | Ship shader subfolders (v22*) next to exe via CMake copy commands | CMakeLists.txt | 30 min |
| 9 | Replace v22rh/*.hlsl with real HLSL or rename to .h | src/Shaders/v22rh/ | render-tech |
| 10 | Address top per-frame allocations (items 1-4 in 5) | EditorApp.cpp | 4-8 hr |

---

## 12. ROUND 2 — FRESH-EYES SUMMARY

After the above fixes, re-audit with focus on:
- **Security:** F-01 through F-10 must be closed; verify no regression in script VM, LZ4 paths, format strings.
- **Determinism:** Single DeterministicRng enforced; ApproxEqual adopted for computed float predicates; PCG RNG unified.
- **Crash:** whiteTexture fix verified under ASan + forced Initialize-failure path.
- **Perf:** Top 4 allocations eliminated; bench.py reports mean_frame_ms <= 33.3 ms, p95 <= 33.3 ms on Series S class hardware.
- **Contracts:** Website/index.html corrected; ReHumanLod budget parameterized per platform; monotonic tier taper assert -> runtime validation.

---

## 13. ROUND 3+ — UNTIL EXHAUSTED (Short)

- **Asset loaders:** Fuzz OBJ/AGMAT/GLB with malformed inputs; add size caps, index validation, try/catch.
- **Network:** Enforce TLS 1.2+ with cert pinning on all Live services; remove plaintext endpoints.
- **Script authenticity:** Ed25519 signature verification on .sco/.agsc load; revoke on key rotation.
- **Anti-tamper:** Replace CRC32 allow-lists with Authenticode/sign-tool for DLLs; HMAC-SHA256 manifests for assets.
- **Determinism CI gate:** Lockstep hash check (state hash per N frames) to detect drift early.
- **Perf CI gate:** Promote bench.py budget warning to hard fail in CI (over_budget -> exit 1).

---

**Report written to:** F:\AG3D\AG3dC++\docs\REVIEW_v22_m01.md  
**Auditor:** AG3D audit agent (read-only)  
**Date:** 2026-12-10  
**Source dumps:** Release/dumps/dump1.txt, dump2.txt, dump3.txt (full read)

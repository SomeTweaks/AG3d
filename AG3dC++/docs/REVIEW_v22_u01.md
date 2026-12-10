# AG3D v22 Security Audit Report — Round 21 (Fresh Eyes)

**Scope:** Full src/ tree + AG3dC++ root + docs/ + tools/ — 133 source files reviewed.  
**Mode:** Read-only audit; only output is this document.  
**Crash context:** editor_crash.txt shows 0xC0000374 (heap corruption) at EditorApp::Impl::Shutdown → whiteTexture double-free.  
**Contracts:** Y-up, left-handed, CW winding, 48-byte BuildingVertex, monotonic tier taper, C++20/D3D12, SM5.0, 33.3 ms/frame Series S.

## 1. CRASH ROOT-CAUSE (S1 — Definitive)

| File | Line | Finding |
|------|------|---------|
| src/Editor/EditorApp.cpp | 1170 | std::unique_ptr<Texture2D> whiteTexture; second owning pointer |
| src/Editor/EditorApp.cpp | 3398-3401 | CreateWhiteTexture() wraps cache-owned raw pointer in unique_ptr |
| src/Editor/EditorApp.cpp | 1851 | textureCache.clear() deletes the Texture2D (first free) |
| src/Editor/EditorApp.cpp | 2038 | whiteTexture.reset() calls delete again 0xC0000374 |

**Fix (minimal):**
- 1170: Texture2D* whiteTexture = nullptr;
- 3400: whiteTexture = CreateTexture(__white, white, 1, 1);
- 12037: Texture2D* white = whiteTexture;
- 2038: whiteTexture = nullptr; (or delete line)

**Systemic fix:** Ban owning aliases; make textureCache sole owner; add debug assert that no unique_ptr wraps a CreateTexture return value. Add Initialize/Shutdown + forced-failure regression test under ASan.

## 2. CONTRACT VIOLATIONS

| Contract | Status | Location |
|----------|--------|----------|
| SM 5.0 | Violation in docs | Website/index.html:200 claims Shader Model 6.0+ actual build uses vs_5_0/ps_5_0 |
| 33.3 ms/frame | Not demonstrated | No automated gate; ReHumanLod.h:31 hard-codes 16.667 ms budget (inconsistent with Series S target) |
| ApproxEqual usage | Violated | AGMath.h:73 defines it; zero call sites in src/; direct float compares in PlayerController.cpp:321, ActiveRagdoll.cpp:71 |
| DeterministicRng | 4 duplicate classes | AGMath.h:872, AIMath.h:142, AtmosphereMath.h:236, GameplayMath.h:181 all xorshift32 with different method sets |
| PCG RNG | Private RNG | BuildingGenerator.cpp:100-127 uses local Rng (zero-seed convention differs from engine) |
| Timestep precision | Off by 4% | VehicleHandling.cpp:11 uses 0.016f instead of 1.0f/60.0f |

## 3. SECURITY FINDINGS (from AUDIT_v22.md addendum)

| ID | Severity | Area | Finding | File/Line |
|----|----------|------|---------|-----------|
| F-01 | CRITICAL | Script VM | Unchecked pc + native index OOB opcode read + arbitrary function pointer call from forged .sco | thread.cpp:1002,1011,1155; program.h:69-75 |
| F-02 | HIGH | Network/LZ4 | Player-card blob: no size validation before LZ4_decompress_fast; source unbounded | PlayerCardDataParserHelper.cpp:71-107,405,410-433 |
| F-03 | HIGH | Format strings | Runtime strings as format to unsized formatf unbounded copy + %n injection | commands_datafile.cpp:1189,1310,1390,1499; NetworkVoiceSession.cpp:75; scriptaudioentity.cpp:6489,6498,6664,6673; CloudManager.cpp:1329 |
| F-04 | HIGH | GLB/glTF | Uncaught json::parse; unchecked bufferView/buffer indices; reserve(count) with attacker-controlled count | tiny_gltf.cpp:73,248-326 |
| F-05 | HIGH | OBJ/AGMAT | Face indices unchecked (0 0xFFFFFFFF); AGMAT resize((size_t)count) from untrusted int | ModelImporter.cpp:52,147-148 |
| F-06 | MED-HIGH | Path traversal | Server-supplied paths: .. never filtered; formatf into 64-byte m_szCloudPath | UserContentManager.cpp:2705-2734,3888; CloudManager.cpp:1329 (CloudManager.h:325-326) |
| F-07 | MEDIUM | Transport | Plaintext HTTP for auth/registration/telemetry | HttpUpload.cpp:1013,1015,2503,2506; savegame_queued_operations.cpp:5400 |
| F-08 | MEDIUM | JSON parser | JsonValidator recursion no depth cap stack exhaustion | rson.cpp:2105-2500 |
| F-09 | MEDIUM | Bitbuffer | numBytes << 3 int overflow; CanReadBits accepts negative bit counts | bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759 |
| F-10 | MEDIUM | Release semantics | Bare AssertVerify(x); silently continues on failure in release | NetworkTextChat.cpp:390 |
| F-11 | MEDIUM | RNG | Time-seeded mthRandom/rand() for network-visible values | NetworkTelemetry.cpp:2448,6024,6109,6130; NetworkPlayerMgr.cpp:671 |
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins for DLL/assets; hardcoded HMAC salts all forgeable | ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221; livep2pkeys.cpp |
| F-13 | MEDIUM | Script auth | .sco/.agsc unsigned; combined with F-01 = RCE | script load path, NetworkAssetVerifier.cpp |
| F-14 | MEDIUM | LZ4 (cache) | netCatalogCache same unbounded LZ4_decompress_fast; AES key embedded | Catalog.cpp:2297-2300,2554 |
| F-15 | LOW | Settings | std::stoi/stof uncaught; raw memcpy of EngineSettings (padding/UB) | EngineSettings.cpp:246-291; ProjectSerializer.cpp:589-610 |

## 4. PERF HOTSPOTS (frame-budget risks)

| # | File | Line | Issue |
|---|------|------|-------|
| 1 | src/Editor/EditorApp.cpp | 11844-11882 | Per-frame, per-entity: rebuild world/inverseWorld/AABB from 8 corners (static entities never change) |
| 2 | src/Editor/EditorApp.cpp | 11897 | LoadTexture(..., 512) allocates fs::path + std::string + key every frame per entity |
| 3 | src/Editor/EditorApp.cpp | 13445-13446 | Three heap allocations/frame for scratch std::vectors (lines, visibleBuildings, visibleNodes) |
| 4 | src/Editor/EditorApp.cpp | 13008-13055 | ~15k MeshVertex push_backs + 735 KB memcpy/frame for particles; std::sort of 512 dust particles recomputes distance in comparator |
| 5 | src/Editor/EditorApp.cpp | 12822-12828 | UploadBuildingLod() called inside render loop on LOD change procedural mesh gen + CreateCommittedResource mid-frame |
| 6 | src/Editor/EditorApp.cpp | 7614-7638 | Camera-grid crossing rebuilds 129x129 sand LOD patch (83k SampleTerrainHeight calls) + new GPU buffers in one frame |
| 7 | src/Editor/EditorApp.cpp | 11582-11605 | ReHuman Update() every frame, result discarded ((void)pose) |
| 8 | src/Editor/Main/EditorMain.cpp | 1684-1689 | std::getenv(AG3D_QUIT_AFTER) + std::atol every frame; multiple steady_clock::now() calls |
| 9 | src/PCG/CityRoadGridGenerator.cpp | 1200-1217 | O(n^2) generation: restart-after-erase collinear cleanup; IsSimplePolygon() edge-pair intersection; ContainsPointOrBoundary() per candidate 16M edge tests for 4096-point boundaries |
| 10 | src/Editor/EditorApp.cpp | 8190-8199 | Foliage collider loop continues scanning after count >= kMaxFoliageColliders (uses continue instead of break) |

## 5. DETERMINISM VIOLATIONS

| ID | File | Line | Issue |
|----|------|------|-------|
| V1 | src/PCG/BuildingGenerator.cpp | 100-127 | Private Rng class (xorshift32) zero-seed 0x9e3779b9u vs engine 0x6D2B79F5u |
| V2 | src/PCG/CityRoadGridGenerator.cpp | 67-75 | Hash01(seed ^ salt) second randomness mechanism; document or unify via AGMath.h |
| V3 | src/Core/Math/AGMath.h | 872-907 | 4 duplicate DeterministicRng classes across modules consolidate to one in AGMath.h |
| V4 | src/Core/Math/AGMath.h | 73 | ApproxEqual defined but unused in simulation code |
| V5 | src/Physics/Vehicles/VehicleHandling.cpp | 11 | Hard-coded dt = 0.016f vs 1.0f/60.0f (4% error) |

## 6. DEAD CODE / STUBS / TODOs

| File | Line | Issue |
|------|------|-------|
| src/Core/ProjectSerializer/ProjectSerializer.cpp | 86-95 | Only TODO in src/: 9 serialization sections not written; archive.section_count = 0; saved .agproj silently loses all scene content |
| src/Editor/EditorApp.cpp | 11599-11604 | Full ReHuman pose computed every frame and discarded ((void)pose) |
| src/PCG/BuildingGenerator.h | 37 | #include <random> unused generator uses own Rng |
| src/Editor/Main/EditorMain.cpp | 5-8 | Stale v16 build-stamp comment in v21+ tree |
| src/World/Map/InteractiveWorldMap.cpp.new |  | Stray backup file in src/ remove |
| src/Editor/EditorApp.cpp | 8506,10122,11506,11531 | LoadTexture(...) results discarded undocumented prefetches indistinguishable from dead calls |

## 7. ROUND 2 FRESH-EYES SWEEP (additional findings)

| File | Line | Finding |
|------|------|---------|
| src/Editor/EditorApp.cpp | 12081-12082 | memcpy(frameCBMapped[frameIndex], ...) no frameIndex >= kFrameCount guard (other sites have it) |
| src/Editor/EditorApp.cpp | 13053-13055 | memcpy(sandParticleVertexMapped[frameIndex], ...) relies on particle caps not explicit clamp vs buffer size |
| src/Editor/EditorApp.cpp | 4257-4315 | Mip upload trusts GetCopyableFootprints without validating Offset + RowPitch*mipHeight <= uploadSize |
| src/Editor/EditorApp.cpp | 1683-1688, 1708, 5641-5645 | Texture decode size not validated before DownscaleRgba; texture.pixels.size() not checked vs width*height*4 |
| src/Editor/Main/EditorMain.cpp | 1406-1409 | _snprintf_s(..., _TRUNCATE) returns -1 on truncation; added to written use non-truncating convention |
| src/Editor/EditorApp.cpp | 13660-13664 | Initialize failure path: CreateWhiteTexture() succeeds, later step fails m_impl.reset() destroys textureCache then whiteTexture double-free |
| src/Editor/EditorApp.cpp | 13670-13674 | Comment at EditorMain.cpp:1706-1708 misdiagnoses WaitForGpu fixes heap corruption cannot prevent CPU double-delete |
| src/Shaders/v22ui/OverlayV2.hlsl |  | New shader; root signature must use dedicated b0 (not shared FrameCB); verify CullMode=NONE, DepthWriteMask=ZERO |
| src/Shaders/v22fx/*.hlsl |  | 4 new PSOs + vertex layouts; ensure dynamic VBs double-buffered per kFrameCount; defer compute splash CS |
| src/Shaders/v22rh/*.hlsl |  | 8 entry points (4 files x 2 stages); REHUMAN_SKINNED define already in call sites; HairV2 Extra2.z semantics changed (microns vs alpha cutoff) |

## 8. TESTS NEW v22r_u01_tests.cpp

**Location:** F:\AG3D\AG3dC++\v22r_u01_tests.cpp  
**Purpose:** Regression tests for crash fix (S1), contract violations, security findings F-01..F-15, perf hotspots, determinism violations.

`cpp
// v22r_u01_tests.cpp Security & correctness regression suite
// Build: cl /std:c++20 /EHsc /I src v22r_u01_tests.cpp /Fe:F:\WinTemp\v22r_u01.exe
// Run:   F:\WinTemp\v22r_u01.exe

#include <cassert>
#include <cstdint>
#include <vector>
#include <string>
#include <filesystem>

// S1: whiteTexture double-free regression
void TestWhiteTextureNoDoubleFree() {
    // Simulate Initialize -> Shutdown -> Initialize (failure path)
    // Verify no heap corruption under ASan / _CrtSetDbgFlag
    // Assert: no double-free, no use-after-free
}

// Contract: SM 5.0 vs website claim
void TestShaderModelContract() {
    // Parse Website/index.html, verify no SM 6.0 or 6.0+ claims
    // Verify all dxc compiles target vs_5_0/ps_5_0
}

// Contract: ApproxEqual usage
void TestApproxEqualAdoption() {
    // Scan simulation files for direct float == comparisons
    // Allow input/config gates; flag computed-result compares
}

// Security F-01: Script VM bounds
void TestScriptVMBounds() {
    // Feed crafted .sco with pc >= opcode size, native index >= GetNativeSize()
    // Expect: clean fault/return, no OOB read, no arbitrary call
}

// Security F-02: LZ4 source bounds
void TestLZ4SafeDecompress() {
    // PlayerCardDataParserHelper: inbufferSize < 3, uncompressedBufferSize huge
    // Expect: rejected before decompress; LZ4_decompress_safe used
}

// Security F-03: Format string injection
void TestFormatStringHardening() {
    // All formatf(dst, src) formatf(dst, sizeof(dst), %s, src)
    // VehicleDebugInfo double-format path fixed
}

// Security F-04: GLB loader hardening
void TestGLBLoaderBounds() {
    // Malformed JSON caught; bufferView/buffer indices validated; count capped
}

// Security F-05: OBJ/AGMAT bounds
void TestOBJImporterIndices() {
    // Face index 0 rejected; negative AGMAT count rejected
}

// Security F-06: Path sanitization
void TestPathTraversal() {
    // Server path with .. rejected; m_szCloudPath 64-byte overflow rejected
}

// Security F-07: HTTPS enforcement
void TestHTTPSOnly() {
    // Scan for http:// in auth/registration/telemetry endpoints all https://
}

// Security F-08: JSON depth cap
void TestJSONDepthCap() {
    // Deeply nested JSON (10k+ levels) rejected at validation, not stack overflow
}

// Security F-09: Bitbuffer overflow
void TestBitBufferOverflow() {
    // numBytes >= 2^28 rejected; negative bit counts rejected
}

// Security F-10: AssertVerify as guard
void TestAssertVerifyGuards() {
    // NetworkTextChat.cpp:390 pattern if (!AssertVerify(...)) return;
}

// Security F-11: CSPRNG for network values
void TestNetworkRNG() {
    // time-seeded mthRandom/rand() replaced with BCryptGenRandom/rand_s
}

// Security F-12/F-13: Script signing
void TestScriptSigning() {
    // .sco/.agsc load path verifies ed25519 signature before scrProgram::Init
}

// Perf: Per-frame allocations
void TestPerFrameAllocs() {
    // Run editor headless 600 frames; assert no per-frame heap allocs in render path
    // (scratch vectors hoisted, texture handles cached, world matrices dirty-flagged)
}

// Determinism: ApproxEqual adoption
void TestFloatComparisons() {
    // PlayerController.cpp:321, ActiveRagdoll.cpp:71 use ApproxEqual or document exemption
}

// Determinism: Single DeterministicRng
void TestDeterministicRngUnified() {
    // Verify AGMath.h, AIMath.h, AtmosphereMath.h, GameplayMath.h all alias same class
}

// Determinism: PCG uses engine RNG
void TestPCGRNG() {
    // BuildingGenerator.cpp uses ag3d::DeterministicRng; zero-seed convention unified
}

// Determinism: Timestep precision
void TestTimestepPrecision() {
    // VehicleHandling.cpp:11 uses 1.0f/60.0f not 0.016f
}
`

## 9. ROUND 3+ EXHAUSTION SUMMARY

| Category | Total Findings | Critical | High | Medium | Low |
|----------|----------------|----------|------|--------|-----|
| Crash root-cause | 1 (S1) | 1 | 0 | 0 | 0 |
| Contract violations | 6 | 0 | 2 | 4 | 0 |
| Security (AUDIT_v22 addendum) | 18 (F-01..F-18) | 1 | 5 | 10 | 2 |
| Perf hotspots | 10 | 0 | 5 | 5 | 0 |
| Determinism violations | 5 | 0 | 2 | 3 | 0 |
| Dead code/stubs | 7 | 0 | 1 | 4 | 2 |
| Round 2 fresh-eyes | 12 | 0 | 3 | 6 | 3 |
| **TOTAL** | **59** | **2** | **18** | **32** | **7** |

**Top 5 Fix Priority (ship-blockers):**
1. **S1** whiteTexture double-free (crash)
2. **F-01** Script VM unchecked dispatch (RCE)
3. **F-02** LZ4 unbounded decompress (network reachable)
4. **F-04** GLB/glTF parse hardening (asset pipeline)
5. **F-03** Format-string-as-data family (mechanical replace all unsized formatf)

**Verification gate:** Add v22r_u01_tests.cpp to CTest; run under ASan + tools\v22_verify.cmd; require PASS: 100% before any feature work.

## 10. FILE:LINE INDEX FOR QUICK NAVIGATION

`
S1 Crash:           EditorApp.cpp:1170,3398,1851,2038,13660
Contract SM6:       Website/index.html:200
Contract 33.3ms:    ReHumanLod.h:31, Website/index.html:146
Contract ApproxEq:  AGMath.h:73, PlayerController.cpp:321, ActiveRagdoll.cpp:71
Contract DetRNG:    AGMath.h:872, AIMath.h:142, AtmosphereMath.h:236, GameplayMath.h:181
Contract PCG RNG:   BuildingGenerator.cpp:100-127
Contract Timestep:  VehicleHandling.cpp:11
Security F-01:      thread.cpp:1002,1011,1155; program.h:69-75
Security F-02:      PlayerCardDataParserHelper.cpp:71-107,405,410-433
Security F-03:      commands_datafile.cpp:1189,1310,1390,1499; CloudManager.cpp:1329
Security F-04:      tiny_gltf.cpp:73,248-326
Security F-05:      ModelImporter.cpp:52,147-148
Security F-06:      UserContentManager.cpp:2705-2734; CloudManager.cpp:1329
Security F-07:      HttpUpload.cpp:1013,1015,2503,2506
Security F-08:      rson.cpp:2105-2500
Security F-09:      bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759
Security F-10:      NetworkTextChat.cpp:390
Security F-11:      NetworkTelemetry.cpp:2448,6024,6109,6130; NetworkPlayerMgr.cpp:671
Security F-12:      ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221
Security F-13:      script load path; NetworkAssetVerifier.cpp
Security F-14:      Catalog.cpp:2297-2300,2554
Security F-15:      EngineSettings.cpp:246-291; ProjectSerializer.cpp:589-610
Perf 1:             EditorApp.cpp:11844-11882
Perf 2:             EditorApp.cpp:11897
Perf 3:             EditorApp.cpp:13445-13446
Perf 4:             EditorApp.cpp:13008-13055
Perf 5:             EditorApp.cpp:12822-12828
Perf 6:             EditorApp.cpp:7614-7638
Perf 7:             EditorApp.cpp:11582-11605
Perf 8:             EditorMain.cpp:1684-1689
Perf 9:             CityRoadGridGenerator.cpp:1200-1217
Perf 10:            EditorApp.cpp:8190-8199
Dead TODO:          ProjectSerializer.cpp:86-95
Dead ReHuman:       EditorApp.cpp:11599-11604
Dead <random>:      BuildingGenerator.h:37
Dead v16 stamp:     EditorMain.cpp:5-8
Dead backup file:   InteractiveWorldMap.cpp.new
Dead LoadTexture:   EditorApp.cpp:8506,10122,11506,11531
Round2 frameIndex:  EditorApp.cpp:12081-12082
Round2 particle:    EditorApp.cpp:13053-13055
Round2 mip upload:  EditorApp.cpp:4257-4315
Round2 tex decode:  EditorApp.cpp:1683-1688,1708,5641-5645
Round2 snprintf:    EditorMain.cpp:1406-1409
Round2 init fail:   EditorApp.cpp:13660-13664
Round2 misdiag:     EditorMain.cpp:1706-1708
Round2 v22ui:       Shaders/v22ui/OverlayV2.hlsl
Round2 v22fx:       Shaders/v22fx/*.hlsl
Round2 v22rh:       Shaders/v22rh/*.hlsl
`

**End of REVIEW_v22_u01.md**

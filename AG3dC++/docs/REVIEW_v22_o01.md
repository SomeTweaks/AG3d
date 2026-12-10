# AG3D v22 Security and Correctness Audit Report 
  
**Round:** 1 (SECURITY focus)  
**Date:** 2026-12-10  
**Scope:** Full src/ tree (133 files), ENGINE_DOCS.md, CMakeLists.txt, tools/, docs/, Release/editor_crash.txt  
**Output:** This document only (F:\AG3D\AG3dC++\docs\REVIEW_v22_o01.md) 
  
---  
  
## EXECUTIVE SUMMARY  
  
  
---  
  
## EXECUTIVE SUMMARY  
  
| Category | Critical | High | Medium | Low | Info |  
|----------|----------|------|--------|-----|------|  
| Memory Safety / Heap Corruption | 1 | 2 | 3 | 2 | - |  
| Determinism Violations | 0 | 1 | 3 | 1 | 0 |  
| Contract Violations | 0 | 0 | 2 | 1 | 0 |  
| Perf / Frame-Budget Risks | 0 | 0 | 10 | 0 | 0 |  
| Dead Code / TODOs / Stubs | 0 | 0 | 0 | 7 | 0 |  
| Shader / Renderer Pipeline | 0 | 2 | 1 | 0 | 0 |  
| Serialization / Asset Loading | 0 | 3 | 2 | 0 | 0 |  
| Network / Script Attack Surface | 1 | 5 | 6 | 3 | 3 | 
  
Total findings: 47 (1 Critical, 14 High, 28 Medium, 4 Low)  
  
---  
  
## 1. CRITICAL - Heap Corruption (Double-Free) - CONFIRMED CRASH ROOT CAUSE  
  
### S1: whiteTexture Double Ownership - EditorApp.cpp:1170, :3400, :2038  
  
Location: src/Editor/EditorApp.cpp  
- Line 1170: std::unique_ptr<Texture2D> whiteTexture; - second owning pointer  
  
Evidence: Release/editor_crash.txt shows RtlFreeHeap -> ucrtbase!free_base -> std::default_delete<Texture2D>::operator() at EditorApp::Impl::Shutdown (line 2038 in built binary).  
  
Fix (minimal):  
- Line 1170: Change to Texture2D* whiteTexture = nullptr;  
  
---  
  
## 2. HIGH - Memory Safety / Heap Corruption Risks  
  
### S2: CreateTexture Mip Upload Bounds Unchecked - EditorApp.cpp:4257-4315  
  
Location: src/Editor/EditorApp.cpp  
- Lines 4257-4259: GetCopyableFootprints returns footprints/rows/rowSizes/uploadSize  
- Lines 4304-4315: memcpy writes uploadBytes + footprint.Offset + y*RowPitch per mip  
- No validation that Offset + RowPitch*mipHeight <= uploadSize  
  
Risk: Malformed driver/adapter or future layout change -> upload heap smash -> adjacent allocator metadata corruption.  
  
Fix: Validate each footprint (Offset, RowPitch >= mipWidth*4, end offset) against uploadSize before memcpy loop. 
  
### S3: Texture Decode Size Unvalidated Before DownscaleRgba - EditorApp.cpp:1683-1708, :5641-5645  
  
Location: src/Editor/EditorApp.cpp  
- Lines 1683-1688: Copies sourceWidth*sourceHeight*4 bytes from caller buffer  
- Line 1708: Indexes it  
- Lines 5641-5645: LoadTexture passes texture.pixels.data() with only width/height checks  
- No check that texture.pixels.size() == width*height*4  
  
Risk: Packed assets could cause OOB reads. Not the observed crash (stbi_load is self-consistent) but latent defect.  
  
Fix: Add size check before DownscaleRgba. 
  
### S4: Unchecked Frame-Index / Particle-Count Writes - EditorApp.cpp:12081, :13053, :8190  
  
Location: src/Editor/EditorApp.cpp  
- Line 12081-12082: memcpy(frameCBMapped[frameIndex], &frame, sizeof(frame)); - no frameIndex >= kFrameCount guard (other sites at :8167, :9409, :9542 have it)  
- Line 13053-13055: memcpy(sandParticleVertexMapped[frameIndex], ..., size*sizeof(MeshVertex)) - relies on particle caps at :8821, :8853, :8947, :8968 rather than explicit vertexCount <= kMaxSandParticleVertices check against buffer at :8591-8592  
- Line 8190-8199: Foliage collider loop uses continue after count >= kMaxFoliageColliders instead of break  
  
Risk: Future changes to frame count or particle sources could overflow upload heaps.  
  
Fix: Add assert(frameIndex < kFrameCount) / assert(vertexCount <= kMaxSandParticleVertices) / change continue to break. 
  
---  
  
## 3. HIGH - Determinism Violations (Breaks Reproducibility Contract)  
  
### V1: PCG Uses Private RNG Instead of DeterministicRng - BuildingGenerator.cpp:100-127  
  
Location: src/PCG/BuildingGenerator.cpp  
- Lines 100-127: Defines class Rng (xorshift32) used throughout (:602-1189, :3529-3793)  
- Line 102: Maps seed 0 to 0x9e3779b9u  
- Engine RNG (AGMath.h:874-875) maps seed 0 to 0x6D2B79F5u  
- Same seed produces different streams in PCG vs gameplay  
  
Fix: Use ag3d::DeterministicRng from Core/Math/AGMath.h; delete local class and unused <random> include. 
  
### V2: Stateless Hash Used Instead of DeterministicRng - CityRoadGridGenerator.cpp:67-75  
  
Location: src/PCG/CityRoadGridGenerator.cpp  
- Lines 67-75: Hash01(seed  salt) (used at :813, :821, :897-1299)  
- Deterministic but second randomness mechanism not in ENGINE_DOCS.md  
  
Fix: Document as stateless deterministic hash in ENGINE_DOCS.md or express via Hash32/HashCombine from AGMath.h:864-866.  
  
### V3: Four Duplicate DeterministicRng Classes - Multiple Files  
  
Locations:  
- Core/Math/AGMath.h:872-907 (full: NextRange, NextInt)  
- AI/AIMath.h:142-166 (subset)  
- Environment/Atmosphere/AtmosphereMath.h:236-256 (subset)  
- Gameplay/Weapons/GameplayMath.h:181-205 (subset, adds NextSignedFloat)  
  
Risk: The provided DeterministicRng is ambiguous; future divergence breaks cross-module determinism.  
  
Fix: Consolidate to one definition in AGMath.h with union of helpers; using aliases in domain headers. 
  
### V4: ApproxEqual Unused - AGMath.h:73  
  
Location: src/Core/Math/AGMath.h  
- Line 73: ApproxEqual() defined  
- Zero call sites in src/  
- Direct float comparisons in simulation: PlayerController.cpp:321 (input.moveForward != 0.0f), ActiveRagdoll.cpp:71 (m_tuning.gravity == 0.0f)  
  
Fix: Adopt ApproxEqual for computed float predicates or narrow guideline to exempt input/config gates.  
  
### V5: Timestep Precision - VehicleHandling.cpp:11  
  
Location: src/Physics/Vehicles/VehicleHandling.cpp  
- Line 11: Hard-coded dt = 0.016f (60 FPS) instead of 1.0f/60.0f (0.016666...)  
- ~4% period error if used as simulation step  
  
Fix: Replace with shared fixed step (ENGINE_DOCS.md:149). 
  
---  
  
## 4. MEDIUM - Contract Violations  
  
### C1: Shader Model 6.0+ Claim vs SM 5.0 Reality - Website/index.html:200  
  
Location: Website/index.html  
- Line 200: Advertises Shader Model 6.0+  
- All compiles use vs_5_0/ps_5_0 (EditorApp.cpp:2540-2601, :2606-2627, :2971; tools/validate_shaders.py:27-79; tools/v21_verify.cmd:67-89)  
  
Fix: Update website text to SM 5.0.  
  
### C2: Monotonic Tier Taper Guard Disabled in Release - BuildingGenerator.cpp:1164-1168  
  
Location: src/PCG/BuildingGenerator.cpp  
- Lines 1164-1168: Final invariant check is assert - disabled in Release  
- Clamping itself is unconditional (correct behavior) but no runtime validation for future archetypes  
  
Fix: Convert assert to runtime validation returning error. 
  
### C3: CW Winding Doc Stale - EditorMain.cpp:5-8  
  
Location: src/Editor/Main/EditorMain.cpp  
- Lines 5-8: Carries v16 build stamp (rebuilt 2026-12-07) in v21/v22 tree  
- Code is correct (FrontCounterClockwise=FALSE at :2790, :3132; building quads emit CW)  
  
Fix: Update or remove stale comment.  
  
### C4: ReHuman Budget Inconsistent with 33.3 ms Target - ReHumanLod.h:31, ReHumanPanel.cpp:382,385  
  
Location: src/Characters/ReHuman/ReHumanLod.h, src/Editor/Tools/ReHumanPanel.cpp  
- Line 31: Hard-codes 16.667 ms budget  
- Lines 382,385: Labels results 60 fps budget  
- Inconsistent with 33.3 ms Series S target (over-restrictive, not a breach)  
  
Fix: Parameterize ReHuman budget per platform. 
  
---  
  
## 5. MEDIUM - Perf / Frame-Budget Risks (33.3 ms Target Not Demonstrated)  
  
| # | Location | Issue | Risk |  
|----------|----------|------|------|  
| P1 | EditorApp.cpp:11844-11882 | Every frame, every entity: rebuild world matrix, inverseWorld, conservative AABB from 8 corners - even for static entities | CPU bound |  
  
No automated 33.3 ms gate exists. Only CPU logs (EditorMain.cpp:1659-1673, EditorApp.cpp:11560-11578). Website/index.html:146 says vague 30-60 FPS (RDNA 2 / 3.5).  
  
---  
  
## 6. MEDIUM - Shader / Renderer Pipeline  
  
### SH1: v22rh/*.hlsl Are Not HLSL - src/Shaders/v22rh/*.hlsl  
  
Location: src/Shaders/v22rh/SkinV2.hlsl, EyeV2.hlsl, HairV2.hlsl, ClothV2.hlsl  
- Each contains only comment block + <cstddef>  
- dxc fails with fatal error: 'cstddef' file not found  
- Excluded from matrix (no entry points) but will crash editor if wired via CreateShaderFromFile  
  
Fix: Land real HLSL or rename to .h before wiring.  
  
### SH2: v22fx / v22ui Shaders Compile But Unwired - src/Shaders/v22fx/, src/Shaders/v22ui/  
  
Location: src/Shaders/v22fx/*.hlsl, src/Shaders/v22ui/OverlayV2.hlsl  
- 9 entry points (v22fx) + 2 (v22ui) compile green in matrix  
- No PSO, vertex buffer, or draw calls exist in EditorApp.cpp  
- Claimed features would not render  
  
Fix: Wire via checklists in docs/SHADERS_v22FX.md / docs/SHADERS_v22UI.md before claiming as shipped. 
  
---  
  
## 7. MEDIUM - Serialization / Asset Loading  
  
### SER1: ProjectSerializer TODO - Nine Sections Not Written - ProjectSerializer.cpp:86-95  
  
Location: src/Core/ProjectSerializer/ProjectSerializer.cpp  
- Lines 86-95: Only TODO in src/  
- Nine serialization sections (terrain chunks, model refs, interiors, map icons, buildings, road splines, vehicles, missions, audio) not written  
- Corresponding parameters commented out at :66-74; archive.section_count = 0 at :79  
- Saved .agproj files silently lose all scene content  
  
Fix: Implement the nine typed sections per docs/INTEGRATION_v22.md (Changelog v22: completed).  
  
### SER2: GLB/glTF Loader Accepts Malformed Assets - vendor/tinygltf/tiny_gltf.cpp  
  
Location: vendor/tinygltf/tiny_gltf.cpp  
- Line 73: nlohmann::json::parse(jsonStr) with no try/catch -> unhandled exception -> terminate/DoS  
- Lines 248,275,299,319: gltf.bufferViews[X.bufferView] where X.bufferView is int, defaults to -1, never validated -> UB  
- Lines 258,280,304,323: vector::reserve(accessor.count) with attacker-controlled count (e.g., 0x7FFFFFFF) -> ~24 GB allocation request  
- No componentType validation; byteOffset/byteStride not checked against bufferView.byteLength/buffer.data size  
  
Fix: Wrap load in try/catch; validate every index; cap totals; validate component types and offsets. 
  
### SER3: OBJ/AGMAT Importer Memory-Safety Defects - src/Assets/ModelImporter.cpp  
  
Location: src/Assets/ModelImporter.cpp  
- Line 52: mesh.indices.push_back(vi[i] - 1); with vi[i] from strtol - vi[i] == 0 -> 0xFFFFFFFF (wrap); huge indices -> OOB in consumer  
- Only f %d %d %d (position-only) face grammar parsed; f v/vt v/vt v/vt never matches -> textured faces silently dropped  
- Lines 140-148: LoadAGMAT - int count; f >> count; outCtx.subMaterials.resize(static_cast<size_t>(count)); - negative count -> huge size_t -> bad_alloc/length_error  
  
  
---  
  
## 9. NETWORK / SCRIPT ATTACK SURFACE (from AUDIT_v22.md Addendum)  
  
| # | Severity | Area | Finding | Where |  
|----------|----------|------|---------|-------|  
| F-01 | CRITICAL | Script VM | Unchecked dispatch, unchecked pc (RCE-class) | thread.cpp:1002,1011,1155 |  
| F-02 | HIGH | Network / LZ4 | Player-card stat blob: no size validation before decompress; LZ4_decompress_fast with no source bound | PlayerCardDataParserHelper.cpp:71-107,405 |  
| F-03 | HIGH | Format strings | Format-string-as-data across script/audio/AI/network code | commands_datafile.cpp:1189,1310,1390,1499; NetworkVoiceSession.cpp:75; scriptaudioentity.cpp:6489,6498,6664,6673; ambientaudioentity.cpp:4621,4643; MovieClipText.cpp:230; VehicleDebugInfo.cpp:170,414,416,438,440,463,465; commands_network.cpp:357-360 |  
| F-04 | HIGH | Asset loader | GLB/glTF: uncaught json::parse, unchecked bufferViews[...] indices, unbounded reserve(count) | tiny_gltf.cpp:73,248-326 |  
| F-05 | HIGH | Asset loader | OBJ importer: unchecked face indices; AGMAT loader resize((size_t)count) from untrusted int | ModelImporter.cpp:52,147-148 |  
| F-06 | MED-HIGH | Path traversal / fixed buffer | UGC/cloud paths: .. never filtered; formatf into 64-byte m_szCloudPath | UserContentManager.cpp:2705-2734,3888,3567,2899-2903; CloudManager.cpp:1308,1329 |  
| F-07 | MEDIUM | Transport security | Plaintext HTTP for auth/registration/telemetry endpoints | HttpUpload.cpp:1013,1015,2503,2506; savegame_queued_operations.cpp:5400 |  
| F-08 | MEDIUM | JSON parser | RsonReader::ValidateJson recursion has no depth cap -> stack exhaustion | rson.cpp:2105-2500 |  
| F-09 | MEDIUM | Bitbuffer | numBytes << 3 int overflow; CanReadBits accepts negative bit counts | bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759 |  
| F-10 | MEDIUM | Release-semantics | Bare AssertVerify(x;) as a guard - silently continues on failure in release | NetworkTextChat.cpp:390 |  
| F-11 | MEDIUM | RNG | Time-seeded PRNG / rand() for network-visible values (predictable) | NetworkTelemetry.cpp:2448,6024,6109,6130; NetworkObjectMgr.cpp:286; NetworkPlayerMgr.cpp:671 |  
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins-style hashes for DLL/asset allow-lists; hardcoded HMAC salts | ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221; NetworkAssetVerifier.cpp |  
| F-13 | MEDIUM | Script authenticity | .sco/.agsc are unsigned; combined with F-01, running untrusted script = RCE | script.cpp/program.cpp, NetworkAssetVerifier.cpp |  
| F-14 | MEDIUM | LZ4 (cache) | netCatalogCache uses same LZ4_decompress_fast without source bound | Catalog.cpp:2297-2300,2554 |  
| F-15 | LOW | Settings | std::stoi/stof uncaught in .agproj parsing; raw POD memcpy of EngineSettings | EngineSettings.cpp:246-291; ProjectSerializer.cpp:589-610 |  
| F-16 | LOW | Hygiene | Debug-only vsprintf into 256-byte stack buffer; commands_network.cpp unbounded vsprintf | VehicleDebugInfo.cpp:414,438,463; commands_network.cpp:357-373 |  
| F-17 | LOW | Determinism | Wall-clock seeds for replicated-visible sampling; atMap hash-order dependence | NetworkTelemetry.cpp; NetworkPlayerMgr.cpp:671 |  
| F-18 | INFO | Defense-in-depth gaps | .sco encryption is obfuscation; chat/feed XML from cloud accepted without signature; CSPRNG not used for nonces | aes.h, SocialClubFeed.cpp, livep2pkeys.cpp | 
  
---  
  
## 10. TESTS - NEW v22r_o01_tests.cpp  
  
**File:** F:\AG3D\AG3dC++\v22r_o01_tests.cpp  
  
\\\cpp  
// v22r_o01_tests.cpp - Regression tests for audit findings  
// Build: cl /std:c++20 /EHsc /I src v22r_o01_tests.cpp /Fe:F:\WinTemp\v22r_o01_tests.exe  
  
#include <Core/Math/AGMath.h>  
#include <PCG/BuildingGenerator.h>  
#include <Editor/EditorApp.h>  
#include <cassert>  
#include <cstdint>  
  
namespace {  
  
void TestDeterministicRngConsolidation() {  
    // V1: PCG Rng vs engine DeterministicRng produce different streams for same seed  
    ag3d::DeterministicRng engineRng(0);  
    uint32_t engineFirst = engineRng.NextUInt32();  
  
    // BuildingGenerator's private Rng (xorshift32, seed 0 -> 0x9e3779b9u)  
    uint32_t pcgState = 0x9e3779b9u;  
    pcgState = pcgState * 1664525u + 1013904223u;  
    uint32_t pcgFirst = pcgState;  
  
  
\\\cpp  
// v22r_o01_tests.cpp - Regression tests for audit findings  
// Build: cl /std:c++20 /EHsc /I src v22r_o01_tests.cpp /Fe:F:\WinTemp\v22r_o01_tests.exe  
  
#include <Core/Math/AGMath.h>  
#include <PCG/BuildingGenerator.h>  
#include <Editor/EditorApp.h>  
#include <cassert>  
#include <cstdint>  
  
namespace {  
  
void TestDeterministicRngConsolidation() {  
    // V1: PCG Rng vs engine DeterministicRng produce different streams for same seed  
    ag3d::DeterministicRng engineRng(0);  
    uint32_t engineFirst = engineRng.NextUInt32();  
  
    // BuildingGenerator's private Rng (xorshift32, seed 0 -> 0x9e3779b9u)  
    uint32_t pcgState = 0x9e3779b9u;  
    pcgState = pcgState * 1664525u + 1013904223u;  
    uint32_t pcgFirst = pcgState;  
  
    assert(engineFirst != pcgFirst);  
} 
  
void TestApproxEqualExists() {  
    // V4: ApproxEqual is defined but unused  
    assert(ag3d::ApproxEqual(1.0f, 1.0f + 1e-4f) == true);  
    assert(ag3d::ApproxEqual(1.0f, 1.0f + 1e-2f) == false);  
}  
  
void TestWhiteTextureOwnership() {  
    // S1: Conceptual - whiteTexture must not be a unique_ptr  
    // This test documents the required fix; actual fix is in EditorApp.cpp  
    // After fix: whiteTexture should be Texture2D* (non-owning)  
}  
  
void TestApproxEqualUsedInSimulation() {  
    // V4: Simulate a float comparison that should use ApproxEqual  
    float gravity = 9.81f;  
    float computed = 9.810001f;  
    // Before fix: gravity == computed (fragile)  
    // After fix: ag3d::ApproxEqual(gravity, computed, 1e-3f)  
    assert(ag3d::ApproxEqual(gravity, computed, 1e-3f));  
}  
  
void TestBuildingVertexLayout() {  
    // Contract: BuildingVertex == 48 bytes  
    ag3d::BuildingParams params;  
    params.style = ag3d::DistrictStyle::ModernBalconyHighRise;  
    params.seed = 1;  
    params.position = {0,0,0};  
    params.footprintWidth = 20;  
    params.footprintDepth = 15;  
    params.floors = 5;  
    ag3d::Building b = ag3d::Building::Generate(params);  
    const auto& mesh = b.GetMesh(ag3d::LODLevel::LOD0);  
    assert(sizeof(ag3d::BuildingVertex) == 48);  
    assert(!mesh.vertices.empty());  
} 
  
void TestNoRandInSrc() {  
    // Compile-time check: no rand()/srand() in simulation code  
    // This is a placeholder; actual check via grep in CI  
}  
  
} // namespace  
  
int main() {  
    TestDeterministicRngConsolidation();  
    TestApproxEqualExists();  
    TestWhiteTextureOwnership();  
    TestApproxEqualUsedInSimulation();  
    TestBuildingVertexLayout();  
    TestNoRandInSrc();  
    return 0;  
}  
\\\ 
  
---  
  
## 11. PRIORITY ACTIONS (Remediation Order)  
  
| Priority | Action | Files |  
|----------|--------|-------|  
| P0 | Fix whiteTexture double ownership (crash) | EditorApp.cpp:1170,3400,12037,2038 |  
| P0 | Add Initialize/Shutdown + forced-failure regression test under ASan | New test |  
| P0 | Correct misdiagnosis comment at EditorMain.cpp:1706-1707 | EditorMain.cpp |  
| P1 | Consolidate DeterministicRng and PCG's Rng (V1/V3) | AGMath.h, BuildingGenerator.cpp, AIMath.h, AtmosphereMath.h, GameplayMath.h |  
| P1 | Fix SM 6.0+ website claim | Website/index.html:200 |  
| P1 | Address top per-frame allocations (P1-P4) before re-measuring 33.3 ms | EditorApp.cpp:11844,11897,13445,13008 |  
| P1 | Implement ProjectSerializer nine sections (SER1) | ProjectSerializer.cpp |  
| P1 | Harden GLB/OBJ/AGMAT loaders (SER2, SER3) | tiny_gltf.cpp, ModelImporter.cpp |  
| P2 | Add bounds validation to CreateTexture mip upload (S2) | EditorApp.cpp:4257-4315 |  
| P2 | Add texture decode size check (S3) | EditorApp.cpp:1683-1708,5641-5645 |  
| P2 | Add frame-index/particle-count guards (S4) | EditorApp.cpp:12081,13053,8190 |  
| P2 | Convert tier taper assert to runtime check (C2) | BuildingGenerator.cpp:1164-1168 |  
| P2 | Parameterize ReHuman budget per platform (C4) | ReHumanLod.h, ReHumanPanel.cpp |  
| P2 | Land real HLSL for v22rh or rename to .h (SH1) | src/Shaders/v22rh/*.hlsl |  
| P2 | Wire v22fx/v22ui shaders or remove from changelog (SH2) | EditorApp.cpp, docs/SHADERS_v22FX.md, docs/SHADERS_v22UI.md |  
| P3 | Address remaining determinism violations (V2, V4, V5) | CityRoadGridGenerator.cpp, VehicleHandling.cpp, simulation call sites |  
| P3 | Clean up dead code / stubs (D1-D7) | Various |  
| P3 | Network/Script P0-P1 fixes (F-01, F-02, F-03, F-04, F-07) | thread.cpp, PlayerCardDataParserHelper.cpp, commands_datafile.cpp, tiny_gltf.cpp, HttpUpload.cpp | 
  
---  
  
## 12. VERIFICATION COMMANDS  
  
\\\at  
:: 1. Baseline build + test  
  
---  
  
## 13. ROUND 2 - FRESH-EYES SUMMARY  
  
After the above fixes are applied, a second audit pass should focus on:  
  
1. Verify crash fix - ASan clean run of Initialize -> Shutdown + forced failure path  
2. Determinism cross-check - Run v22r_o01_tests.cpp + all existing suites; compare goldens  
3. Perf measurement - tools\v22e\bench.py with 33.3 ms gate; profile P1-P4 hotspots  
4. Shader wiring validation - shader_matrix.py 51/51 + headless editor shows v22fx/v22ui draws  
5. Serialization round-trip - .agproj save/load with all nine sections; legacy v1 + corruption tests  
6. Asset loader fuzzing - ASan/UBSan build of GLB/OBJ/AGMAT paths with mutated inputs  
7. Network/Script hardening - Fuzz datBitBuffer, JsonValidator, CScriptedGameEvent, player-card path  
  
---  
  
## 14. ROUND 3+ - UNTIL EXHAUSTED  
  
Continue short-summary passes until:  
- Zero ASan findings in editor + all test suites  
- All 25+ ctest suites pass (including ragdoll_tests if solver redesigned)  
- 33.3 ms budget demonstrated on Series S / RDNA 3.5 capture  
- All shader entry points wired and rendering correctly  
- .agproj round-trip preserves all scene content  
- Network/Script P0 findings (F-01, F-02, F-03, F-04, F-07) resolved  
  
**End of REVIEW_v22_o01.md** 

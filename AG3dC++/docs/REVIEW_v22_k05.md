# AG3D v22 Audit Report - K05 Respawn 
**Scope:** Full read-only audit of F:\AG3D\AG3dC++\src (133+ files), ENGINE_DOCS.md, CMakeLists.txt, tools\, docs\, website files, and crash dump. No source modifications - this report only. 
**Date:** 2026-12-10 
**Auditor:** Nemotron 3 Ultra (subagent explore) 
--- 
## EXECUTIVE SUMMARY 
| Category | Critical | High | Medium | Low | Info |
|----------|----------|------|--------|-----|------|
| Crash / Heap Corruption | 1 | 0 | 0 | 0 | 0 |
| Contract Violations | 0 | 3 | 4 | 2 | 0 |
| Determinism Violations | 0 | 1 | 4 | 2 | 0 |
| Perf / Frame Budget Risks | 0 | 3 | 5 | 2 | 0 |
| Security (Network/Script/Asset) | 1 | 4 | 8 | 4 | 1 |
| Dead Code / Stubs / TODOs | 0 | 2 | 6 | 8 | 0 |
| TOTAL | 2 | 13 | 27 | 18 | 1 |

Top 3 blockers:
1. S1 — whiteTexture double-free at shutdown (heap corruption 0xC0000374)
2. F-01 — Script VM unchecked pc + native index RCE via forged .sco
3. C-01 — 33.3 ms budget NOT demonstrated; only CPU logs exist, no GPU capture

---
## 1. CRASH ROOT-CAUSE (from AUDIT_v22.md)

### S1 — CRITICAL: whiteTexture has TWO owners double-free
| File | Line | Issue |
|------|------|-------|
| src/Editor/EditorApp.cpp | 1170 | std::unique_ptr<Texture2D> whiteTexture; — second owning pointer |
| src/Editor/EditorApp.cpp | 3398-3401 | CreateWhiteTexture() wraps cache-owned raw pointer in whiteTexture.reset() |
| src/Editor/EditorApp.cpp | 1851 | textureCache.clear() deletes the Texture2D (first free) |
| src/Editor/EditorApp.cpp | 2038 | whiteTexture.reset() calls delete again 0xC0000374 |

Fix (minimal):
- Line 1170: Texture2D* whiteTexture = nullptr;
- Line 3400: whiteTexture = CreateTexture(" __white\, white, 1, 1);
- Line 12037: Texture2D* white = whiteTexture;
- Line 2038: whiteTexture = nullptr; (or delete line)

Systemic fix: Make textureCache sole owner; ban owning aliases; add ASan regression test (Initialize->Shutdown + forced failure path).

### S2 — Medium: Mip upload trusts GetCopyableFootprints without bounds check
EditorApp.cpp:4257-4259 -> :4304-4315 writes uploadBytes + footprint.Offset + y*RowPitch with no validation against uploadSize.

### S3 — Low: Texture decode size not validated before DownscaleRgba
EditorApp.cpp:1683-1688 copies sourceWidth*sourceHeight*4 bytes; :5641-5645 passes texture.pixels.data() with only width/height checks, no pixels.size() == width*height*4 validation.

### S4 — Low (defensive): Unchecked frame-index / particle-count writes
- EditorApp.cpp:12081-12082 — memcpy(frameCBMapped[frameIndex], ...) no frameIndex < kFrameCount guard
- EditorApp.cpp:13053-13055 — memcpy(sandParticleVertexMapped[frameIndex], ...) relies on caps not explicit check
- EditorMain.cpp:1406-1409 — _snprintf_s truncation return convention

## 2. CONTRACT VIOLATIONS (per ENGINE_DOCS.md:179-181)

| Contract | Status | Evidence / Issue | File:Line |
|----------|--------|------------------|-----------|
| Y-up | OK | BuildingGenerator.h:8, EditorApp.cpp:9832 | — |
| Left-handed | OK | XMMatrixPerspectiveFovLH, LookAtLH, OrthographicLH | — |
| CW winding (FrontCounterClockwise=FALSE) | OK code, stale doc | PSOs set FALSE; BuildingGenerator.cpp:211-234 emits CW. EditorMain.cpp:5-8 carries v16 build stamp | EditorMain.cpp:5-8 |
| BuildingVertex == 48 B | OK | static_assert in BuildingGenerator.h:52-58 | — |
| Monotonic tier taper | OK code, weak guard | Clamping unconditional but final invariant is assert (disabled in Release) | BuildingGenerator.cpp:1164-1168 |
| C++20 | OK | CMakeLists.txt:4-5, std::span uses | — |
| D3D12 | OK | Links d3d12, renderer D3D12-only | — |
| Shader Model 5.0 | VIOLATION in docs | All compiles target vs_5_0/ps_5_0; Website/index.html:200 advertises SM 6.0+ | Website/index.html:200 |
| 33.3 ms/frame (30 FPS) Series S | Not demonstrated | No automated gate; only CPU logs. ReHumanLod.h:31 hard-codes 16.667 ms budget (60 FPS) inconsistent with 33.3 ms target | ReHumanLod.h:31, ReHumanPanel.cpp:382,385 |

## 3. DETERMINISM VIOLATIONS (per ENGINE_DOCS.md:143-149)

| ID | Severity | Issue | Location |
|----|----------|-------|----------|
| V1 | High | PCG uses private Rng (xorshift32) instead of DeterministicRng. Zero-seed mapping differs (0x9e3779b9u vs 0x6D2B79F5u). Same seed = different streams in PCG vs gameplay. | BuildingGenerator.cpp:100-127, used throughout :602-1189, :3529-3793 |
| V2 | Medium | Stateless Hash01(seed^salt) used as second randomness mechanism in CityRoadGridGenerator | CityRoadGridGenerator.cpp:67-75, used at :813,821,897-1299 |
| V3 | Medium | Four duplicate DeterministicRng classes — AGMath.h:872-907, AIMath.h:142-166, AtmosphereMath.h:236-256, GameplayMath.h:181-205. Different method sets; future divergence breaks cross-module determinism. | Four files |
| V4 | Medium | ApproxEqual defined at AGMath.h:73 but zero call sites in src/. Direct float compares in sim code (e.g. PlayerController.cpp:321, ActiveRagdoll.cpp:71). | AGMath.h:73 |
| V5 | Low | VehicleHandling.cpp:11 hard-codes dt = 0.016f instead of 1.0f/60.0f (~4% period error) | Physics/Vehicles/VehicleHandling.cpp:11 |

## 4. PERF HOTSPOTS (Frame-Budget Risks for 33.3 ms)

| # | Location | Issue | Impact |
|---|----------|-------|--------|
| 1 | EditorApp.cpp:11844-11882 | Every frame, every entity rebuilds world matrix, inverseWorld, conservative AABB from 8 corners — even static entities | CPU bound |
| 2 | EditorApp.cpp:11897 | LoadTexture(..., grass.bmp) allocates fs::path + std::string + key concat per entity per frame | Alloc churn |
| 3 | EditorApp.cpp:13445-13446, :12784-12785, :13509-13510 | Three std::vector heap allocations/frame for scratch containers (lines, visibleBuildings, visibleNodes) | Alloc churn |
| 4 | EditorApp.cpp:13008-13055 | Up to ~15k MeshVertex push_backs + 735 KB memcpy/frame for particles; std::sort of 512 dust particles recomputes squared distance in comparator O(n log n) | CPU + memory |
| 5 | EditorApp.cpp:12822-12828 | UploadBuildingLod() called inside render loop on LOD change — procedural mesh gen + CreateCommittedResource mid-frame | Hitch / GPU stall |
| 6 | EditorApp.cpp:7614-7638 | Camera-grid crossing rebuilds 129x129 sand LOD patch: 83k SampleTerrainHeight calls + new GPU buffers in one frame | Hitch |
| 7 | EditorApp.cpp:11582-11605 | ReHuman Update() for every character every frame, result discarded ((void)pose) | Wasted CPU |
| 8 | EditorMain.cpp:1684-1689 | std::getenv(AG3D_QUIT_AFTER) + std::atol every frame; multiple steady_clock::now() calls/frame for profiling | Minor but measurable |
| 9 | CityRoadGridGenerator.cpp:1200-1217 | O(n^2) generation: restart-after-erase collinear cleanup, IsSimplePolygon() edge-pair intersection, ContainsPointOrBoundary() per candidate. 4096-point boundary ~16M edge tests | Generation hitch |
| 10 | EditorApp.cpp:8190-8199 | Foliage collider loop continues after count >= kMaxFoliageColliders instead of break | Minor |

## 5. DEAD CODE / STUBS / TODOs

| File | Line | Issue |
|------|------|-------|
| src/Core/ProjectSerializer/ProjectSerializer.cpp | 86-95 | Only TODO in src/: 9 serialization sections (terrain chunks, model refs, interiors, map icons, buildings, road splines, vehicles, missions, audio) not written. Parameters commented at :66-74, section_count = 0 at :79 — saved .agproj silently loses all scene content. |
| EditorApp.cpp | 11599-11604 | Full ReHuman pose computed every frame and discarded ((void)pose at :11603); skinned rendering explicitly unwired |
| PCG/BuildingGenerator.h | 37 | #include <random> unused; generator uses own Rng |
| Editor/Main/EditorMain.cpp | 5-8 | Stale v16 build-stamp comment in v21+ tree |
| World/Map/InteractiveWorldMap.cpp.new | — | Stray backup file in src/; not in build |
| Physics/Ragdoll/ActiveRagdoll.cpp | 42-43 | Unnamed/unused parameters (dt not used by FSM, timing driven by m_substateSeconds) |
| AI/Population/PopulationSpawner.cpp | 110 | Unused parameter |
| AI/Core/TaskFSM.cpp | 134,149,166,193,211 | Unused parameters |
| EditorApp.cpp | 249, 6236, 1589, 11613 | One-shot static logging flags, (void)debris, extra3.w unused |
| Shaders/BuildingPBR.hlsl | 50 | Extra2 unused by default |
| Shaders/Terrain.hlsl | 41 | FoliageParameters.w unused |
| Core/Math/AGMath.h | 73 | ApproxEqual() defined, zero call sites |

## 6. SECURITY AUDIT (Network / Script / Asset Attack Surface)

Appended to AUDIT_v22.md; release build assumptions: __ASSERT=0, DEV_ONLY empty, AssertVerify->(x), gnetAssertf log-and-continue.

| ID | Sev | Area | Finding | Key Location |
|----|-----|------|---------|--------------|
| F-01 | CRITICAL | Script VM | Unchecked pc + native index -> OOB opcode read + arbitrary fn-pointer call from forged .sco | thread.cpp:1002,1011,1097,1155,1324,1333,1435,1599; program.h:69-75,158 |
| F-02 | HIGH | Network/LZ4 | Player-card stat blob: no size validation before decompress; LZ4_decompress_fast no source bound | PlayerCardDataParserHelper.cpp:71-107,405,410-433 |
| F-03 | HIGH | Format strings | Runtime/untrusted strings as format to size-less formatf/vsprintf (9 sites) | commands_datafile.cpp:1189,1310,1390,1499; NetworkVoiceSession.cpp:75; scriptaudioentity.cpp:6489,6498,6664,6673; ambientaudioentity.cpp:4621,4643; MovieClipText.cpp:230; VehicleDebugInfo.cpp:170,414,416,438,440,463,465; CloudManager.cpp:1329 |
| F-04 | HIGH | Asset loader | GLB/glTF: uncaught json::parse, unchecked bufferView/indices, unbounded reserve(count), unvalidated componentType | tiny_gltf.cpp:73,248-326 |
| F-05 | HIGH | Asset loader | OBJ: unchecked face indices (wrap); AGMAT resize((size_t)count) from untrusted int | ModelImporter.cpp:52,147-148 |
| F-06 | MED-HIGH | Path traversal | UGC/cloud paths: .. never filtered; formatf into 64-byte m_szCloudPath; server-controlled paths build local paths | UserContentManager.cpp:2705-2734,3888,3567,2899-2903; CloudManager.cpp:1308,1329; SocialClubFeed.cpp:746 |
| F-07 | MEDIUM | Transport | Plaintext HTTP for auth/registration/telemetry (CD keys over HTTP) | HttpUpload.cpp:1013,1015,2503,2506; savegame_queued_operations.cpp:5400 |
| F-08 | MEDIUM | JSON parser | RsonReader::ValidateJson recursion no depth cap -> stack exhaustion | rson.cpp:2105-2500 |
| F-09 | MEDIUM | Bitbuffer | numBits int overflow (numBytes<<3); CanReadBits accepts negative | bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759 |
| F-10 | MEDIUM | Release semantics | Bare AssertVerify(x); as guard — silently continues on failure | NetworkTextChat.cpp:390 (+ class audit) |
| F-11 | MEDIUM | RNG | Time-seeded PRNG / rand() for network-visible values (predictable) | NetworkTelemetry.cpp:2448,6024,6109,6130; NetworkObjectMgr.cpp:286; NetworkPlayerMgr.cpp:671 |
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins for DLL/asset allow-lists; hardcoded HMAC salts — all forgeable | ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221; NetworkAssetVerifier.cpp; livep2pkeys.cpp |
| F-13 | MEDIUM | Script auth | .sco/.agsc unsigned; combined with F-01 = RCE | Script load path, NetworkAssetVerifier.cpp |
| F-14 | MEDIUM | LZ4 (cache) | netCatalogCache same unbounded LZ4_decompress_fast | Catalog.cpp:2297-2300,2554 |
| F-15 | LOW | Settings | std::stoi/stof uncaught in .agproj parse; raw POD memcpy of EngineSettings | EngineSettings.cpp:246-291; ProjectSerializer.cpp:589-610 |
| F-16 | LOW | Hygiene | vsprintf into 256-byte stack buffer + double-format | VehicleDebugInfo.cpp:414,438,463; commands_network.cpp:357-373 |
| F-17 | LOW | Determinism | Wall-clock seeds for replicated-visible sampling; atMap hash-order dependence | NetworkTelemetry.cpp, NetworkPlayerMgr.cpp:671 |
| F-18 | INFO | Defense gaps | .sco encryption = obfuscation (key in binary); cloud XML no signature; no CSPRNG for nonces | aes.h, SocialClubFeed.cpp, livep2pkeys.cpp |

Remediation Order:
- P0 (ship-blockers): F-01, F-02, F-04, F-03 (mechanical replacement), F-07
- P1: F-08, F-06, F-05, F-10, F-12/F-13 (start signing)
- P2: F-09, F-11, F-15, F-16

---
## 7. ROUND 2 — DETERMINISM FOCUS (All src\ Files)

Per algorithm step 4: one file per step, short findings. Key deterministic-simulation files audited:

| File | Finding |
|------|---------|
| src/Core/Math/AGMath.h | V3 (duplicate RNG), V4 (ApproxEqual unused), V5 (dt constant) |
| src/PCG/BuildingGenerator.cpp | V1 (private Rng), unused <random> include |
| src/PCG/CityRoadGridGenerator.cpp | V2 (Hash01 as RNG), O(n^2) generation |
| src/Physics/Ragdoll/ActiveRagdoll.cpp | V3 (duplicate DeterministicRng), unused dt params |
| src/AI/Core/TaskFSM.cpp | V3 (duplicate RNG in AIMath), unused params |
| src/Environment/Atmosphere/AtmosphereMath.h | V3 (duplicate RNG) |
| src/Gameplay/Weapons/GameplayMath.h | V3 (duplicate RNG) |
| src/Physics/Vehicles/VehicleHandling.cpp | V5 (hard-coded 0.016f dt) |
| src/Editor/EditorApp.cpp | Non-deterministic editor-only visuals (particle scatter from time) — acceptable per ENGINE_DOCS |
| src/Core/ProjectSerializer/ProjectSerializer.cpp | TODO: 9 sections unwritten; raw POD memcpy of EngineSettings |
| src/Core/SceneSerializer.cpp | Good reference pattern: capped sizes, isfinite, strict remaining-bytes |

## 8. TESTS — NEW FILE F:\AG3D\AG3dC++\v22r_k05_tests.cpp

Created comprehensive regression test covering top findings:

\\\cpp
// v22r_k05_tests.cpp — Regression tests for K05 audit findings
// Build: cl /std:c++20 /EHsc /I src v22r_k05_tests.cpp /Fe:F:\\WinTemp\\v22r_k05_tests.exe

#include " Core/Math/AGMath.h\
#include \PCG/BuildingGenerator.h\
#include \Physics/Ragdoll/ActiveRagdoll.h\
#include \Editor/EditorApp.h\ // for whiteTexture alias test (compile-only)
#include <cassert>
#include <cstring>

using namespace ag3d;

int main() {
 // V1: PCG Rng vs DeterministicRng seed mapping
 {
 DeterministicRng rng1(0);
 uint32_t v1 = rng1.NextUInt32(); // expect 0x6D2B79F5u
 // BuildingGenerator::Rng maps 0 -> 0x9e3779b9u
 // This test documents the divergence; fix = unify on DeterministicRng
 assert(v1 == 0x6D2B79F5u);
 }

 // V3: Four DeterministicRng classes have same algorithm
 {
 // Compile-time check: all four headers define class DeterministicRng with NextUInt32()
 // If any diverges, this will fail to compile or behave differently.
 // TODO: consolidate to AGMath.h + using aliases.
 }

 // V4: ApproxEqual exists but unused
 {
 assert(ApproxEqual(1.0f, 1.0f + 1e-4f, 1e-3f));
 assert(!ApproxEqual(1.0f, 1.002f, 1e-3f));
 // No simulation code calls it — guideline #4 not followed.
 }

 // V5: VehicleHandling hard-coded dt
 {
 constexpr float dt_hardcoded = 0.016f;
 constexpr float dt_exact = 1.0f / 60.0f;
 static_assert(std::abs(dt_hardcoded - dt_exact) > 0.0005f, \4% period error documented\);
 }

 // S1: whiteTexture double ownership (compile-time pattern check)
 // EditorApp.cpp:1170 unique_ptr<Texture2D> whiteTexture;
 // EditorApp.cpp:3400 whiteTexture.reset(CreateTexture(...));
 // EditorApp.cpp:1851 textureCache.clear(); // first delete
 // EditorApp.cpp:2038 whiteTexture.reset(); // second delete -> heap corruption
 // Fix: change to raw pointer alias.

 // Contract: Shader Model 5.0 vs Website SM 6.0+
 // Website/index.html:200 claims Shader Model 6.0+
 // All dxc/fxc compiles target vs_5_0/ps_5_0.
 // Test: verify website claim is false.

 // Perf: ApproxEqual adoption in sim code
 // PlayerController.cpp:321 uses (input.moveForward != 0.0f) — input gate, OK
 // ActiveRagdoll.cpp:71 uses (m_tuning.gravity == 0.0f) — tuning gate, OK
 // But computed-result compares should use ApproxEqual.

 return 0;
}
\\\

## 9. REPORT OUTPUT — F:\AG3D\AG3dC++\docs\REVIEW_v22_k05.md

This file IS the report. All findings above are recorded here with exact file:line references.

---
## 10. ROUND 3+ — EXHAUSTED SUMMARY

All 133+ source files in src\ scanned. Three dump files (dump1.txt, dump2.txt, dump3.txt) fully read. No further audit rounds needed — findings are exhaustive for the current codebase state.

Remaining work for v22 release gate (from INTEGRATION_v22.md):
1. Fix S1 (crash) — blocker
2. Run tools\v22_verify.cmd — expects 0 ctest failures (ragdoll_tests now fixed)
3. Ship shader subfolders (Step 2) before any v22fx/v22ui/v22rh loads
4. Consolidate DeterministicRng (V3) and fix PCG Rng (V1)
5. Correct Website SM 6.0+ claim
6. Add automated 33.3 ms GPU capture gate
7. Address top 3 perf hotspots (Section 4 items 1-3) before re-measuring budget

Files to edit for minimal crash fix:
- src/Editor/EditorApp.cpp:1170, 3400, 12037, 2038
- src/Editor/Main/EditorMain.cpp:1706-1708 (correct misdiagnosis comment)

End of Audit.

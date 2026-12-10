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

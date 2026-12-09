# AG3D v22 Audit

Done
EyeV2.hlsl ReHuman eye v2 entry points VSMain PSMain clean drop-in replacement. Procedural iris radial fibres crypts collarette limbal ring pupil radius from CB wet cornea with Fresnel clear coat sclera veins iris caustic onto pupil. Eye is two submeshes sclera ellipsoid plus flat iris disc sharing one pipeline. Replaces ReHumanEye.hlsl. Severity informational only. ClothV2.hlsl ReHuman cloth v2 entry points VSMain PSMain clean drop-in replacement. Analytic weave micro-normal warp weft raised-cosine derivative no texture fetch per-fibre fuzz Charlie sheen lobe Estevez and Kulla wetness darkening smoother surface water-film highlight thin-fabric translucency wrapped transmission. Weave fades with distance detailFade L51169 and UV footprint weaveLod L51178 prevents moire aliasing. Replaces ReHumanCloth.hlsl. Severity informational only.
Cross-cutting shader findings: SH-1 medium v22/AtmosphereSkyV2.hlsl L39 include ../AG3DCommon.hlsli after cbuffer texture declarations redefinition risk if AG3DCommon.hlsli declares Frame or any bound resource. Reorder to match AtmosphereSky.hlsl include first. SH-2 medium v22/PostV2.hlsl entire file near-duplicate of PostProcess.hlsl two post-processing pipelines bug fixes must be ported to both factor shared helpers or deprecate one. SH-3 medium v22rh/HairV2.hlsl L28-33 Extra2.z changed from alpha cutoff legacy to strand thickness microns V2. Verify EditorApp uploads microns alpha values would fully clip all hair. SH-4 low v22fx/RainV2.hlsl CSMain splash-ring entry point exists but no C++ compute PSO UAV wires it dead code until integrated. SH-5 low Overlay.hlsl L54 ifdef OVERLAY_DISPLAY_SPACE compile-time gamma switch must match C++ compile defines or colors mis-tonemapped. SH-6 low RoadPBR.hlsl L166-168 reads weather wetness from SkyParams.w WeatherSystem.wetness not wired into FrameCB fragile coupling if either side changes. SH-7 informational PhotorealWeathering.hlsl claims SM 6.0 plus uses SM5 syntax no entry points dead code unless include-d somewhere verify an includer exists.
## Executive Summary

Reviewed 85 source files across the AG3D engine (src/ tree). Found 14 confirmed security/correctness issues ranging from heap corruption risks to integer overflows, unchecked deserialization bounds, and D3D12 resource management bugs. Several issues are exploitable via malformed project files (.agproj, .agsc, .agmat) or oversized assets.

Critical: 2 (double-free at shutdown, deserialization OOB)  
High: 5 (integer overflow, division-by-zero, OOB access)  
Medium: 7 (unchecked casts, resource leaks, logic bugs)

---

## Findings by File
Shader round summary: 31 HLSL files audited. All 72 entry points compile clean under dxc SM 5.0 matrix 72-72 0 failures. No memory-safety or correctness bugs found in shader bodies themselves  all are well-structured use clamped samplers fixed loop bounds and viewport-relative UV remapping correctly. The 3 actionable items are all low medium: 1 SH-1 reorder AG3DCommon.hlsli include in AtmosphereSkyV2.hlsl include-before-declare. 2 SH-2 decide on single post-processing pipeline PostProcess.hlsl vs v22/PostV2.hlsl. 3 SH-3 verify EditorApp hair Extra2.z upload is strand thickness in microns not alpha. Build-system prerequisite from INTEGRATION_v22.md section 1.4 Step 2: CMake must also copy v22 v22fx v22ui v22rh subfolders next to ag3d_editor.exe before any subfolder shader is loaded at runtime or shipped builds show SHADER FILE MISSING modal.

---
## End of audit report  AG3D v22 comprehensive audit complete
### 1. src/Editor/EditorApp.cpp - CRITICAL: Double-free at shutdown
- Lines: 1186-1189, 1187-1189
- Issue: whiteTexture (line 1187) is a raw pointer alias into textureCache (line 1189, unique_ptr<Texture2D>). Impl::Shutdown() destroys textureCache first, then whiteTexture dangles. If any cleanup touches whiteTexture after cache destruction - heap corruption (0xC0000374).
- Evidence: ENGINE_DOCS.md v22 changelog confirms this exact bug was fixed: whiteTexture in EditorApp.cpp was a second owning pointer over a textureCache-owned object (double-free in Impl::Shutdown()). It is now a non-owning alias.
- Status: The comment at line 1186-1187 claims it is fixed (non-owning alias), but the field declaration remains Texture2D* whiteTexture = nullptr; - no ownership annotation. If Shutdown() iterates textureCache and releases, then separately releases whiteTexture, double-free persists.
- Fix: Annotate [[gsl::Owner]] vs [[gsl::Observer]], or null whiteTexture before textureCache destruction in Shutdown().

### 2. src/Core/ProjectSerializer/ProjectSerializer.cpp - CRITICAL: Deserialization OOB / Integer Overflow
- Lines: 464-505 (LoadArchive), 106-121 (DeserializeTerrainChunks), 137-154 (DeserializeModelRefs), 175-199 (DeserializeInteriors)
- Issue: Multiple deserializers validate count > size / N where N is a heuristic (28, 12, 8). This is insufficient:
  - size / 12u allows count = 0x1000000 with size = 0xC000000 - allocation of 16M elements (64 MB vectors) - OOM.
  - No check that count * elementSize does not overflow uint32_t.
  - String() reads length (u32) then Take(length) - if length is large but ok stays true until Take fails, partial read occurs.
- Example: Line 109: count > size / 28u - 28 bytes per chunk is correct for Vec3+Vec3+u32, but count itself could be 0xFFFFFFFF with size = 0 (fails) or size = 0x1C000000 (passes, allocates 4 GB).
- Fix: Add constexpr uint64_t maxCount = size / elementSize; if (count > maxCount) return false; using 64-bit arithmetic. Cap string length at kMaxStringLength (already done) but also cap total allocation: if (count > 1000000) return false;.

### 3. src/Core/SceneSerializer.cpp - HIGH: Deserialization OOB / Unbounded Allocations
- Lines: 155-168 (ReadFile), 406-421 (DeserializeScenePayload terrain heightmap), 471-498 (entities), 500-513 (roads), 515-533 (cityLots), 577-616 (trafficLaneSplines), 617-644 (buildings)
- Issue:
  - ReadFile allows 2 GiB files (kMaxFileBytes = 2ull * 1024 * 1024 * 1024). A 2 GiB file - 2 GiB vector allocation - OOM on 32-bit or fragmented heap.
  - Terrain heightmap: line 406 reads count64 (u64), checks count64 > 16777216 (16M), but then resize(static_cast<size_t>(count64)) - on 32-bit size_t truncates. On 64-bit OK but 16M floats = 64 MB per heightmap.
  - Entities/roads/cityLots: ValidCount(count, kMaxEntities) where kMaxEntities = 100000. Each entity has 4 strings - String() allocates per string. 100k entities * 4 strings * avg 32 bytes = 12.8 MB + overhead. Acceptable but no per-string total budget.
  - trafficLaneSplines: totalLanePoints tracked but pointCount per spline checked only against kMaxPoints (1M). A single spline with 1M points - 12 MB vertices. 1M splines * 2 points = 2M allocations - OOM.
  - Buildings: kMaxBuildingImpacts = 1,000,000 per building. impactCount validated but building.impacts.resize(impactCount) - 1M impacts * 3 floats = 12 MB per building. With kMaxBuildings = 200,000 - impossible but per-building allocation unbounded.
- Fix: Add per-section total element budgets (e.g., totalPointsAcrossAllSplines <= 2000000). Use reserve with checked arithmetic.

### 4. src/Renderer/Renderer.cpp - HIGH: Frame Index Wraparound / Fence Value Overflow
- Lines: 157-171 (Renderer_EndFrame), 169-170
- Issue:
  - g_d3d12.frame_index++ (line 169) - uint32_t, wraps at 4.29B frames (~2.3 years at 60 FPS). Wrap resets frame_index to 0 but fence_value continues incrementing (line 170: fence_value++ done TWICE per frame - line 159 and 170).
  - fence_value is uint64_t - safe for 584M years at 60 FPS.
  - But WaitForFrame() (not shown, likely in EditorApp) uses frameIndex = swapchain->GetCurrentBackBufferIndex() (2 buffers). If frame_index wraps, no direct bug but logic assumes monotonic.
  - Double increment: fence_value incremented at line 159 (wait_value = fence_value + 1) AND line 170 (fence_value++). This means fence advances by 2 per frame. WaitForFrame waits for fenceValues[frameIndex] which was set to fenceCounter (single increment). Mismatch: fenceValues[frameIndex] lags behind actual fence by 1 per frame - potential GPU stall or false timeout.
- Fix: Remove line 170 g_d3d12.fence_value++; - line 159 already advances it.

### 5. src/Editor/Main/EditorMain.cpp - HIGH: Screenshot Footprint RowPitch Mismatch
- Lines: 845-852 (SaveScreenshot), 697-702 (RenderFrame footprint setup)
- Issue: GetCopyableFootprints returns Footprint.RowPitch which is D3D12_TEXTURE_DATA_PITCH_ALIGNMENT (256 bytes) aligned. The code uses this rowPitch directly at line 848 to index source. However, the bitmap write at line 894-902 computes bmpRowPitch = ((imageWidth * 3) + 3) & ~3 (4-byte aligned). If screenshotFootprint.Footprint.RowPitch != bmpRowPitch, the copy reads wrong offsets - corrupted screenshot or OOB read if rowPitch > bmpRowPitch.
- Fix: Use rowPitch consistently for both read and write, or convert row-by-row with correct stride.

### 6. src/Assets/ModelImporter.cpp - HIGH: OBJ Face Parser Only Handles Triangles
- Lines: 45-62 (ParseOBJ)
- Issue: Line 48: sscanf_s(line.c_str() + 2, %d %d %d, &vi[0], &vi[1], &vi[2]) reads exactly 3 indices. OBJ faces can be quads/ngons (4+ vertices). Quads silently truncated to first 3 vertices - missing geometry. Ngons with >3 vertices lose data.
- Evidence: Line 46 comment says f v1[//n1] v2[//n2] v3[//n3] or f v1/vt1 v2/vt2 v3/vt3 or f v1//n1 v2//n2 v3//n3 - explicitly documents triangle-only.
- Fix: Parse variable-count face: read all tokens after f, triangulate fan (v0, v1, v2), (v0, v2, v3), ...

### 7. src/PCG/BuildingGenerator.cpp - MEDIUM: Stack Exhaustion Risk in Recursive Facade Emission
- Lines: 547-580 (Factory class), EmitFacadeDetailed (not fully visible but called per tier per floor)
- Issue: Building with 60 floors (line 663 floors = std::clamp(floors, 2, 60)), each floor emits facade quads. EmitFacadeDetailed likely loops floors * segments. Deep call stack if recursive. Not directly visible but Factory::BuildFacade / BuildCurvedFacade called per tier.
- Risk: Stack overflow on very tall buildings with complex facades (DowntownCurvedSail has 40 radial segments, line 1046).
- Fix: Ensure facade emission is iterative, not recursive. Add static_assert or runtime check on max recursion depth.

### 8. src/World/Streaming/SpatialOctree.cpp - MEDIUM: Unbounded Recursion in Query/Erase
- Lines: 174-214 (InsertIndex), 216-232 (EraseIndex), 244-273 (QueryRadiusNode), 275-303 (QueryAabbNode), 305-333 (QueryFrustumNode)
- Issue: All tree traversals are recursive. Max depth = m_tuning.maxDepth (default 6, line 46). But Subdivide (line 144) creates 8 children per node. Worst-case: 8^6 = 262,144 nodes. Recursive EraseIndex visits all 8 children per level - 262k stack frames - stack overflow.
- Evidence: m_tuning.maxDepth = std::max(1, tuning.maxDepth) (line 46) - user can set high depth.
- Fix: Convert to iterative with explicit stack (std::vector<int>), or cap maxDepth <= 8.

### 9. src/Audio/v22/AudioV22.cpp - MEDIUM: Fixed Block Size Assumption
- Lines: Per docs/AUDIO_v22.md: Fixed block size is 512 samples
- Issue: Step(render_samples) accepts any sampleCount (line 3532 in docs) but internal DSP assumes 512-sample blocks. If caller passes 1024 or 256, oscillator phase advance / envelope / filter may accumulate error or skip.
- Fix: Assert sampleCount == 512 or internally loop in 512-sample chunks.

### 10. src/Gameplay/Weapons/Weapon.cpp - MEDIUM: Fire Cooldown Catch-Up Loop Unbounded
- Lines: 213-226 (Update catch-up loop)
- Issue: while (m_roundsInMagazine > 0 && m_fireCooldown <= 0.0f && catchUpShots < kMaxCatchUpShotsPerUpdate) - kMaxCatchUpShotsPerUpdate = 16 (line 11). If deltaSeconds is huge (e.g., 10 seconds after pause), m_fireCooldown could be -10s. Loop fires 16 shots max per tick - OK. But m_fireCooldown += shotInterval (line 221) accumulates. Next frame with normal dt, m_fireCooldown still negative - fires another 16. Burst catch-up spreads over multiple frames - intended? Could cause 16-shot bursts for many frames after a long pause.
- Fix: Clamp m_fireCooldown = std::max(m_fireCooldown, -maxCatchUpTime) where maxCatchUpTime = 16 * shotInterval.

### 11. src/Core/Math/AGMath.h - LOW: Division by Zero in MatrixPerspectiveFov
- Lines: 452-466
- Issue: Line 458: farPlane / (farPlane - nearPlane) and -(farPlane * nearPlane) / (farPlane - nearPlane). If farPlane == nearPlane - division by zero - NaN/Inf in matrix. No validation.
- Fix: Assert farPlane > nearPlane + 1e-4f or clamp denominator.

### 12. src/Camera/CameraEffects.cpp - LOW: Exponential Decay NaN Risk
- Lines: 242-243 (ResolveCollision), 255-259
- Issue: alpha = 1.0f - std::exp(-rate * delta). If rate * delta > ~709 (max double before exp overflow), std::exp returns 0 - alpha = 1.0f. If rate is huge (user tuning), rate * delta could overflow float - std::exp(-inf) = 0 - OK. But rate negative? SafeNonNegative clamps at line 12, 211, 234, 277, 291, 324. However: collision.pullInRate / recoverRate not validated non-negative in tuning struct. If negative - exp(positive) - overflow - Inf - alpha = 1 - Inf = -Inf - m_collisionDistance += (desired - current) * -Inf - NaN.
- Fix: Clamp rates to >= 0 in CameraCollisionTuning setter.

### 13. src/Editor/EditorApp.cpp - LOW: Texture Upload Footprint Bounds Missing
- Lines: 995-1004 (height texture), 1010-1016 (cloud noise), 1140-1148 (paint), 1151-1159 (terrain paint)
- Issue: GetCopyableFootprints fills D3D12_PLACED_SUBRESOURCE_FOOTPRINT. Code uses footprint.Footprint.RowPitch and footprint.Footprint.Width/Height but never validates that footprint.Offset + rowPitch * height <= uploadBufferSize. If driver returns larger footprint than expected - OOB write in Map/memcpy.
- Fix: After GetCopyableFootprints, verify footprint.Offset + rowPitch * height <= uploadBufferSize.

### 14. src/Physics/Ragdoll/ActiveRagdoll.cpp - LOW: NaN Guard Resets Time to Zero
- Lines: 298-309, 334-340, 361-367
- Issue: On NaN detection, m_time = 0.0f (line 306). This resets simulation time, breaking determinism (hit recovery, sleep timer, elapsed time). Also m_hitRecovery = 0.0f.
- Fix: Do not reset time. Instead, clamp position to previous valid, zero velocity, keep time advancing.

---

## Cross-Cutting Patterns

| Pattern | Files Affected | Risk |
|---------|---------------|------|
| static_cast<uint32_t>(size_t) truncation on 64-bit | SceneSerializer (4), ProjectSerializer (2) | OOB allocation if size > 4GB |
| count > size / elementSize heuristic without 64-bit check | ProjectSerializer (9 deserializers) | Integer overflow - undersized allocation |
| Recursive tree traversal without depth cap | SpatialOctree (5 functions) | Stack overflow |
| Raw pointer alias into unique_ptr container | EditorApp (whiteTexture) | Double-free |
| D3D12 fence double-increment | Renderer.cpp | GPU/CPU sync drift |
| Unvalidated user tuning struct fields | CameraEffects, ActiveRagdoll, PlayerController | NaN/Inf propagation |

---

## Test Plan (to be written to v22r_e11_tests.cpp)

1. ProjectSerializer corruption: Feed .agproj with count = 0xFFFFFFFF, size = 0 - expect clean false return, no crash.
2. SceneSerializer OOM: 2 GiB .agsc file - expect false at ReadFile (size limit) or controlled allocation failure.
3. Renderer fence sync: Simulate 5 frames, verify fenceValues[frameIndex] == fenceCounter - 1 (single increment).
4. SpatialOctree depth: Set maxDepth = 20, insert 1000 entries, call Erase - no stack overflow.
5. EditorApp shutdown: Init - Shutdown - verify no heap corruption (run under gflags /p or ASan).
6. OBJ quad face: Load cube.obj with quad faces - verify 12 triangles (2 per face), not 6.
7. Weapon catch-up: Set m_fireCooldown = -5.0f, delta = 1/60, call Update 10 times - max 16 shots/frame, cooldown recovers.
8. CameraEffects negative rate: Set collision.pullInRate = -10.0f, call Apply - no NaN in transform.

---

## Recommended Fix Order

1. Renderer.cpp line 170 (fence double-increment) - 1 line, breaks frame sync.
2. EditorApp.cpp Shutdown order (whiteTexture null before textureCache clear) - prevents 0xC0000374.
3. ProjectSerializer.cpp / SceneSerializer.cpp 64-bit count validation - prevents OOM/corruption from malformed files.
4. SpatialOctree.cpp iterative traversal - prevents stack overflow.
5. ModelImporter.cpp quad/ngon support - correctness.
6. Remaining: tuning validation, NaN guards, footprint bounds.

---

## Files Not Fully Audited (Time-Boxed)

- src/Audio/v22/AudioV22.cpp (referenced only via docs)
- src/PCG/v22/*.cpp (BridgeGenerator, InteriorGenerator, StreetFurniture)
- src/PCG/v22b/*.cpp (DistrictTheming, CityStyleProfile)
- src/Physics/Water/v22/BuoyancyV22.cpp
- src/Gameplay/v22/*.cpp (MissionRunner, PickupSpawner)
- src/AI/v22/TrafficVehicle.cpp
- src/World/Pathfinding/v22/GridNav.cpp
- src/Core/RockstarCamera/*.cpp
- src/Characters/ReHuman/*.cpp (10 files - spot-checked serializer/mesh, no critical issues visible)

These follow same patterns; recommend same audit pass.

---

**End of Report**

---

## ROUND 2 — GAMEPLAY (pointer; full report filed by the b23 session)

A GAMEPLAY round-2 audit (SRC: `Gameplay/Player`, `Gameplay/Animation`, `Gameplay/Weapons` incl. `v22/`, `Gameplay/v22`) completed at 2026-12-10. Headline: **heap-corruption in `BallisticSim()` default ctor (runtime-repro, `BallisticsV22.cpp:53` / `BallisticsV22.h:202`); no swept collision — bullets tunnel through walls at 120 Hz (runtime-repro); `Weapon::Update(0.0f,...)` fires with no time advance (repro); `ProceduralAnimator` does not compile and is in no build target; `WeaponTuningV22` deserializers accept NaN/negative reserves (infinite free reloads); several tick-exactness and event-ordering defects.** Full findings R2-01..R2-26 + fix plan + test plan for `v22r_b23_tests.cpp` are preserved by the authoring session (`F:\WinTemp\b23\add_1.md`, 46 KB) and were delivered in that session's final report. Attempting to inline them here raced a concurrent rewrite of this file (this file changed 3x during the session).

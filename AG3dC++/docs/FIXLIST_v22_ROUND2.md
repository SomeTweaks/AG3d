# AG3D v22 Prioritized Fix List (Top 25) - ROUND 2 Re-Rank
**Generated:** 2026-12-10 from fresh-eyes re-review
**Scope:** Crash/OOB/contract violations first, then determinism/performance, then hardening.
**Format:** ID | Severity | File:Line | One-line Fix

---
## P0 -- Ship-Blockers (Crash / Linker / OOB / Data Loss)

| ID | Severity | File:Line | One-line Fix |
|----|----------|-----------|--------------|
| F-01 | **BLOCKER** | src\Core\RockstarCamera\RockstarCamera.cpp:1 | Implement all declared methods (linker errors) |
| F-02 | **CRITICAL** | src\Assets\ModelImporter.cpp:52 | Validate vertex/face indices against buffer sizes |
| F-03 | **CRITICAL** | src\Assets\ModelImporter.cpp:147-148 | Clamp material count to MAX_MATERIALS (64) |
| F-04 | **CRITICAL** | src\Core\EngineSettings\EngineSettings.cpp:246-310 | Wrap stoi/stof in try/catch; validate key exists |
| F-05 | **CRITICAL** | src\Core\ProjectSerializer\ProjectSerializer.cpp:591-605 | Replace memcpy with field-by-field serialization |
| F-06 | **CRITICAL** | src\Physics\Ragdoll\ActiveRagdoll.cpp:342-360 | Unify distance+cone projection per solver iteration |
| F-07 | **CRITICAL** | src\PCG\CityRoadGridGenerator.cpp:653-834 | Index lanes by id (unordered_map) for O(1) lookup |
| F-08 | **CRITICAL** | src\Core\Spline\SpatialSpline.cpp:174-180 | Fix last-segment index wrap (i+1 % count) |
| F-09 | **CRITICAL** | src\World\Pathfinding\v22\GridNav.h:147-152 | Return const reference from Lookup; add bounds check |
| F-10 | **CRITICAL** | src\Editor\EditorApp.cpp:1865-2056 | Unmap timestampReadback in Shutdown; null guard |

---

## P1 -- High (Correctness / Data Corruption / Determinism)

| ID | Severity | File:Line | One-line Fix |
|----|----------|-----------|--------------|
| F-11 | **HIGH** | src\Editor\EditorApp.cpp:13801-13812 | Call Shutdown() before reset on init failure path |
| F-12 | **HIGH** | src\Editor\EditorApp.cpp:13386-13397 | Use depthResourceState as StateBefore in barrier |
| F-13 | **HIGH** | src\Editor\EditorApp.cpp:12223-12233 | Early return if frameIndex >= swapChainBufferCount |
| F-14 | **HIGH** | src\Physics\Vehicles\VehicleHandling.cpp:11-23 | Change signature to Step(float dt, const VehicleInput&) |
| F-15 | **HIGH** | src\Renderer\Renderer.cpp:88-170 | Fix swap-chain desc (buffer count, format) + cmd list export |
| F-16 | **HIGH** | src\Renderer\DebugLineBatcher.cpp:92 | Use element index (vertexCount) not byte offset for DrawIndexed |
| F-17 | **HIGH** | src\PCG\v22b\DistrictTheming.cpp:265-287 | Draw ONE random value before archetype selection loop |
| F-18 | **HIGH** | src\Shaders\v22rh\SkinV2.hlsl:283 | Change normalize(-SunDir) to normalize(SunDir) for correct lighting |
| F-19 | **HIGH** | AG3dC++/textureManager.h:200 | Delete copy ctor/assign; implement move semantics for GPU resources |
| F-20 | **HIGH** | src\World\Streaming\WorldStreamer.cpp:1098-1111 | Keep AlwaysLoaded entity id vector; check before unload |

---

## P2 -- Medium (Performance / Hardening / Contract Gaps)

| ID | Severity | File:Line | One-line Fix |
|----|----------|-----------|--------------|
| F-21 | **MEDIUM** | src\PCG\BuildingGenerator.cpp:4187-4204 | Precompute world-space cell AABBs for broadphase culling |
| F-22 | **MEDIUM** | AG3dC++/FoliageSystem.cpp:654,688 | Replace rand() with DeterministicRng per-instance |
| F-23 | **MEDIUM** | src\Core\Spline\SpatialSpline.cpp:149-153 | Give SplineEvent a float t field (0-1 along spline) |
| F-24 | **MEDIUM** | src\Core\EngineSettings\EngineSettings.h:264 | Guard val.size() >= 2 before accessing cascade splits |
| F-25 | **MEDIUM** | src\Physics\PropDestruction\PropDestruction.cpp:32-39 | Remove const from CheckBreak() or make m_crackProgress mutable |

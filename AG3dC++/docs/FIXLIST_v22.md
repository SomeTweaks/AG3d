# AG3D v22 Prioritized Fix List (Top 25) 
**Generated:** 2026-12-09 from read-only audit of all REVIEW_v22_*.md + dumps + INTEGRATION_v22.md + CMakeLists.txt 
**Scope:** Crash/OOB/contract violations first, then determinism/performance, then hardening. 
**Format:** ID | Severity | File:Line | One-line Fix 
 
--- 
## P0 -- Ship-Blockers (Crash / Linker / OOB / Data Loss) 
 
| ID | Severity | File:Line | One-line Fix | 
|----|----------|-----------|--------------| 
| F-01 | **BLOCKER** | src\Core\RockstarCamera\RockstarCamera.cpp:1 | Implement all declared methods | 
| F-02 | **CRITICAL** | src\Assets\ModelImporter.cpp:52 | Validate indices | 
| F-03 | **CRITICAL** | src\Assets\ModelImporter.cpp:147-148 | Clamp count | 
| F-04 | **CRITICAL** | src\Core\EngineSettings\EngineSettings.cpp:246-310 | Wrap stoi/stof in try/catch | 
| F-05 | **CRITICAL** | src\Core\ProjectSerializer\ProjectSerializer.cpp:591-605 | Replace memcpy with field-by-field serialization | 
| F-06 | **CRITICAL** | src\Physics\Ragdoll\ActiveRagdoll.cpp:342-360 | Unify distance+cone projection per iteration | 
| F-07 | **CRITICAL** | src\PCG\CityRoadGridGenerator.cpp:653-834 | Index lanes by id (unordered_map) | 
| F-08 | **CRITICAL** | src\Core\Spline\SpatialSpline.cpp:174-180 | Fix last-segment indices | 
| F-09 | **CRITICAL** | src\World\Pathfinding\v22\GridNav.h:147-152 | Return const reference from Lookup | 
| F-10 | **CRITICAL** | src\Editor\EditorApp.cpp:1865-2056 | Unmap timestampReadback in Shutdown | 
  
---  
  
## P1 -- High (Correctness / Data Corruption / Determinism)  
  
| ID | Severity | File:Line | One-line Fix |  
|----|----------|-----------|--------------| 
| F-11 | **HIGH** | src\Editor\EditorApp.cpp:13801-13812 | Call Shutdown before reset on init failure | 
| F-12 | **HIGH** | src\Editor\EditorApp.cpp:13386-13397 | Use depthResourceState as StateBefore | 
| F-13 | **HIGH** | src\Editor\EditorApp.cpp:12223-12233 | Early return if frameIndex  | 
| F-14 | **HIGH** | src\Physics\Vehicles\VehicleHandling.cpp:11-23 | Change to Step(float dt, VehicleInput) | 
| F-15 | **HIGH** | src\Renderer\Renderer.cpp:88-170 | Fix swap-chain desc and command list export | 
| F-16 | **HIGH** | src\Renderer\DebugLineBatcher.cpp:92 | Use element index not byte offset | 
| F-17 | **HIGH** | src\PCG\v22b\DistrictTheming.cpp:265-287 | Draw ONE r before loop | 
| F-18 | **HIGH** | src\Shaders\v22rh\SkinV2.hlsl:283 | Change normalize(-SunDir) to normalize(SunDir) | 
| F-19 | **HIGH** | AG3dC++/textureManager.h:200 | Delete copy ctor, implement move semantics | 
| F-20 | **HIGH** | src\World\Streaming\WorldStreamer.cpp:1098-1111 | Keep AlwaysLoaded id vector | 
  
---  
  
## P2 -- Medium (Performance / Hardening / Contract Gaps)  
  
| ID | Severity | File:Line | One-line Fix |  
|----|----------|-----------|--------------| 
| F-21 | **MEDIUM** | src\PCG\BuildingGenerator.cpp:4187-4204 | Precompute world-space cell AABBs | 
| F-22 | **MEDIUM** | AG3dC++/FoliageSystem.cpp:654,688 | Replace random with DeterministicRng | 
| F-23 | **MEDIUM** | src\Core\Spline\SpatialSpline.cpp:149-153 | Give SplineEvent a float t field | 
| F-24 | **MEDIUM** | src\Core\EngineSettings\EngineSettings.h:264 | Guard val.size()  | 
| F-25 | **MEDIUM** | src\Physics\PropDestruction\PropDestruction.cpp:32-39 | Make CheckBreak non-const | 
  
---  
  
## Verification Commands  
 
\\\at 
:: Full gate (run after each fix) 
cmake -S F:\\AG3D\\AG3dC++ -B F:\\AG3D\\AG3dC++\\build_v22 -G \" Visual Studio 18 "2026\ -A x64  
      -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22 -DBUILD_TESTING=ON 
cmake --build F:\\AG3D\\AG3dC++\\build_v22 --config Release --parallel 
ctest --test-dir F:\\AG3D\\AG3dC++\\build_v22 -C Release --output-on-failure 
python F:\\AG3D\\AG3dC++\\tools\\v22\\shader_matrix.py 
findstr /c:\" "RAYTEST\ F:\\AG3D\\Release\\editor_log.txt   rem maxErr=0.000px 
findstr /c:\" "ERROR\   F:\\AG3D\\Release\\editor_log.txt   rem must find nothing 
\\\ 
  
---  
  
## Notes  
 
- **Do not edit existing files** -- this list is for the lead/human to execute. 
- **Golden hashes:** \22f_gameplay_tests\ (0x44161338 / 0x8DBE483D), \22g_presets_tests\ (0x298C7AE3349E4912), \22_feature_tests\ (RNG/hash/BuildingVertex/version) must stay green; regenerate in same commit if intentionally changed. 
- **Order is risk-ranked:** P0 first (one file each, verify), then P1, then P2. 
- **Rollback:** Every P0/P1 fix is a single-file edit or a one-constant revert; no cross-file dependency. 
  
## v23 additions (2026-12-10)

- **P0** `CityRoadGridGenerator.cpp` `RebuildNetworkMetadata` clears `streetProps` but never regenerates them — any manual road edit / scene reload strips all street dressing (B04-CR3, measured 596→0 props). Fix: regenerate via `AddStreetProps` (needs polygon+settings) or stop clearing.
- **P0** `AddIntersectionDetail` emits crosswalks/stop lines/curb fillets at grid origin instead of at their intersection (wrong `ToWorld` usage) — 100% of markings stacked at origin (B04-CR1).
- **P1** AGSC rejects `roadType > 4`, so Promenade (5) scenes fail to save (B04-AG1).

*End of FIXLIST_v22.md* 

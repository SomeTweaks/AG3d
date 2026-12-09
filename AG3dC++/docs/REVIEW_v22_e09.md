# AG3D v22e09 Audit Review 
Scope: read-only audit of F:\AG3D\AG3dC++\src (all modules) + src\Editor, using dumps 1-3. 
Only file written: docs\REVIEW_v22_e09.md. No source changes. 
 
--- 
## CONTRACTS - Round 4 (per-file findings, short) 
### src\Core\Math\AGMath.h (inferred from usage)  
- Finding: DeterministicRng xorshift used everywhere - correct. ApproxEqual epsilon patterns consistent (1e-3 to 1e-4). Wrap, Lerp, Saturate, HashCombine, HashToFloat01 all present and used correctly.  
 
### src\Core\EngineSettings\v22\QualityPresets.h/.cpp  
### src\Core\EngineSettings\v22\QualityPresets.h/.cpp 
- Finding: POD QualityPreset, 5 tiers, strict ladder Low<Medium<High<SeriesX (SeriesS exempt, documented). INI round-trip bit-exact, golden hash 0x298C7AE3349E4912 pinned. ParseQualityPreset ignores unknown keys (forward-compat). ClampToPhysicalBounds floors shadow res to pow2, clamps NaN to min. Contract OK. 
 
### src\Core\SceneSerializer.h/.cpp + ProjectSerializer 
- Finding: SceneDocument save/load validates counts, finite checks, version handling (v1 legacy loadable, v2 section table with bounds checks). ProjectSerializer::BuildArchive produces 10 count-prefixed sections, contiguous offsets, FindSectionPayload/ExtractArchiveSections decode. Round-trip, legacy, corruption tests in SceneSerializer_tests.cpp. Contract OK. 
 
### src\Gameplay\Player\PlayerController.h/.cpp 
- Finding: Fixed-step capsule controller, tuning struct public for ImGui. Walk/sprint/jump (coyote/buffer), crouch with headroom, slope sliding, step-up. Units: metres, seconds, radians. Collision: capsule vs AABB/plane. PlayerState output deterministic. Contract OK. 
 
### src\Physics\Ragdoll\ActiveRagdoll.h/.cpp 
- Finding: 13 bones, 12 cone-limited distance joints, ground contact, directional hits with zone multipliers (head>torso>limbs), hit propagation, 2-bone IK feet/hands. v22 fixed energy pump in SolveDistanceJoints (velocity from position change). Remaining ground/cone/distance instability documented out-of-scope. Contract OK (with known WIP). 
 
### src\Characters\ReHuman\ (all modules) 
- Finding: Descriptor sanitised, 60 bones, procedural meshes (body/head/hands/feet, eyes/iris/teeth/tongue/nails, clothing, optional covered anatomy under clothing). Groom: guide strands + cards. Animation: idle/walk/jog/sprint/crouch/strafe/turn/jump/fall/land, 2-bone leg IK, blink, breathe, look-at, fingers, jaw, deterministic clip baking. Physics: Verlet hair + secondary springs. LOD: Cinematic/Hero/Gameplay/Background/Proxy with 60fps budget evaluator. Pipeline: .rehuman save/load, OBJ+MTL export. Contract OK (procedural foundation only, photoreal needs scans). 
 
### src\Environment\Atmosphere\TimeCycle.h/.cpp + WeatherSystem 
- Finding: 24h cubic-Hermite keyframes (sun/moon pos, colors, fog, exposure). Weather presets (Clear, Overcast, TropicalStorm, Foggy, NeonNight) with blending, gusting wind, wetness/puddle accumulation, lightning. ApplyWeatherToTimeCycle composes fog/exposure/sun. Deterministic (golden tests). Contract OK. 
 
### src\World\Streaming\SpatialOctree.h/.cpp + WorldStreamer 
- Finding: Octree: radius/AABB/frustum queries, de-duplicated results, deterministic ordering. Streamer: 3 tiers (Interior <60m, Exterior <250m, Proxy >250m), hysteresis 10m, AlwaysLoaded/ProxyOnly classes. Update emits sorted StreamEvents. Large-world test: 625 buildings + interiors, active culling works. Contract OK. 
 
### src\PCG\CityRoadGridGenerator.h/.cpp 
- Finding: Closed boundary to rotated grid, variable block spacing, 7.5m avenues, 4.5m streets/alleys, lots with district metadata. Traffic lane splines with sampled intersection turns. AGSC v3 persists boundary, grid, lanes, splines, lots. Foliage clearance inside road/sidewalk zone. Grade terrain under roads. Manual polylines, 4-way junctions, Avenue/Street/Alley/Highway/Ramp types. Ramps interpolate elevation; at-grade crossings rebuild geometry. Contract OK. 
 
### src\PCG\BuildingGenerator.h/.cpp 
- Finding: BuildingVertex 48 bytes (pos3, normal3, uv2, color4), color.a = material slot. Floors, entrance doors, glass, interior rooms, materials, UV in metres. PlaceBuildingPiece with socket grid. Styles 0-13 map to DistrictStyle. Monotonic tier taper enforced (upper footprint subset lower). Downtown/v22 archetypes (4-13) non-destructible. LOD0-2. Contract OK. 
 
### src\PCG\v22\ (InteriorGenerator, BridgeGenerator, StreetFurniture) 
- Finding: Shared conventions: Y-up, LH, CW winding, 48-byte vertices (color.a = slot), UV in metres, yaw = forward (sin,0,cos). Interior: floor plans (corridor hub + BSP strips), doors graph connected, stairs/elevator, optional mesh (finish slabs, inset walls, door openings). Bridge: grade-separated, deck centreline matches endpoint heights, camber for clearance, parapets, substructure (BeamGirder/CableStayed), LOD1 half segments. StreetFurniture: props along lane splines (lampposts, benches, hydrants, traffic lights at intersections), clearance rules, intersection exclusion. Contract OK. 
 
### src\PCG\v22b\ (DistrictTheming, CityStyleProfile) 
- Finding: Pure data. DistrictTheme: archetype weights (sum 1.0), primary/alternate palettes, height ranges, densities [0,1]. SelectArchetype/SelectPalette deterministic via DeterministicRng. Profiles: MiamiVice/GTA6Leonida/NightCity with BlendProfiles (lerp floats/colors, clamp weight [0,1]) and ApplyProfileToDistrict (add skew x variation, renormalize, lerp palette, seed jitter). Validation functions assert finite, sums, bounds. Contract OK. 
 
### src\Gameplay\v22\ (MissionRunner, PickupSpawner) 
- Finding: Deterministic, renderer-free, fixed timestep. MissionRunner: arc-length parameterised spline following, stable_sort events by t, FIFO queue, substep bound, camera lock, completion states, rolling history hash (quantized 1/1024). PickupSpawner: lots to roads placement order fixed, XZ separation, exact tick respawn (round(respawnSec/fixedDt)), magnet 3D distance, bounded placement attempts, maxPickups cap, PlacementHash/RespawnTicks deterministic. Golden hashes pinned: 0x44161338 (mission), 0x8DBE483D (pickups). Contract OK. Note: SpatialSpline 2-point OOB read and missing t in SplineEvent are upstream issues; MissionRunner works around them. 
 
### src\Physics\Water\v22\BuoyancyV22 
- Finding: Sample-based hull flotation, Gerstner wave surface matching WaterV22.hlsl. Per-sample buoyancy/drag applied at world points (force+torque). Bounded sub-steps (maxSubsteps, maxSubstepDt). Semi-implicit Euler with exact finite rotation, quaternion renormalized. Metrics: energy, submerged fraction, displaced volume, settled depth, pitch/roll. Golden trajectory hash 0x3de13ce84c26ddaf pinned. Contract OK. 
 
### src\Audio\v22\AudioV22 
- Finding: Deterministic procedural audio core (44.1kHz, 512-sample blocks). Oscillators (sine/saw/square/triangle/noise), ADSR, Biquad (RBJ, TDF-II), DelayLine (4096), SchroederReverb (4 combs + 3 allpass), OcclusionFilter (lowpass+gain morph), EngineRPM (harmonic stack 1/ktilt), VoicePool (32 voices: gunshot, footstep, blip, engine, water ambience). Step() mixes with Doppler/distance/occlusion/reverb send to SoftClip. No device I/O. Golden FNV-1a hash of output block. Contract OK. 
 
### src\World\Pathfinding\v22\GridNav 
- Finding: 2D grid nav over road network. A* with octile heuristic, deterministic tie-break: f-value to cell-key hash to RNG word. String-pulling smoothing via DDA line-of-sight. LRU path cache keyed by FNV hash of walkability. FindPath convenience from CityRoadGrid. Contract OK. 
 
### src\World\Terrain\TerrainSystem + LandscapeWorldPartition 
- Finding: Partition: 40x47 cells, variable cell width (68/128m), LOD 0-4 distance thresholds. BuildCellLodMesh produces valid indexed meshes, LOD4 < LOD0 vertex count. Frustum culling sets visible flag. Contract OK. 
 
### src\WaterSimulation 
- Finding: Camera-centered particle emission (80/sec), gravity, ground collision with 0.12m offset, horizontal damping, 30s max age, 512 particle cap. Deterministic xorshift RNG. Source validation (finite, positive size). Contract OK. 
 
### src\FoliageSystem + ProceduralFoliage 
- Finding: ProceduralFoliageSystem: paint/erase instances, grass patches (mask, density, biome multipliers), tree generation (9 species, 4 LODs, wind sway params), road exclusion zones. ProceduralTreeGenerator: deterministic per seed/species/LOD, distinct silhouettes (LiveOak broader), wind sway per species. Atlas generation (leaf/twig, grass blade mask). Contract OK. 
 
### src\LPPE (Less Pixels Per Edge) 
- Finding: CPU clustered mesh LOD. Vertex clustering by quantized pos/UV/normal/color. Degenerate/collapsed triangle removal. Clusters bounded by targetTrianglesPerCluster. Levels by voxel fraction growth. SelectLevel by screen-space pixel error. Million-triangle stress path produces 2 levels (coarse only). GPU upload via upload-heap buffers. Contract OK (prototype, not production streaming). 
 
### src\Editor\EditorApp.cpp (from dump + AUDIT_v22.md) 
- Finding: CRITICAL (S1): whiteTexture double-free at shutdown - textureCache (owning unordered_map<string,unique_ptr<Texture2D>>) AND unique_ptr<Texture2D> whiteTexture both own the same Texture2D. CreateWhiteTexture() wraps cache-owned raw pointer in second unique_ptr. Shutdown() clears cache (first delete) then whiteTexture.reset() (second delete) to 0xC0000374. Fix: make whiteTexture a non-owning raw pointer alias (like foliageAtlas, grassBladeMaskAtlas, etc.). 
- S2 (medium): Mip upload trusts GetCopyableFootprints without bounds check vs uploadSize. 
- S3 (low): Texture decode size not validated before DownscaleRgba (pixels.size() vs width*height*4). 
- S4 (low, defensive): Unchecked frameIndex in memcpy(frameCBMapped[frameIndex]) (no frameIndex < kFrameCount guard unlike other sites), sand particle vertex clamp relies on caps not explicit check, _snprintf_s truncation return unchecked. 
 
### src\Editor\EditorWorkspace.h 
- Finding: ImGui layout (top menu, left hierarchy, center viewport, right inspector, bottom content browser). Drag-drop payloads for models/textures. Tool modes (Select/Sculpt/Foliage/Paint). Material editor with .mat save/load. LPPE LOD display. No logic bugs visible; purely UI wiring. 
 
### src\Editor\Main\EditorMain.cpp 
- Finding: Win32 entry, swapchain (2 back buffers = kFrameCount), ImGui DX12/Win32 backend. Comment at 1706-1708 claims WaitForGpu() fixes heap corruption - misdiagnosis (corruption is CPU double-free, not GPU sync). Remove/correct comment with fix. 
 
### src\Shaders\ (all v22 sets) 
- Finding: 40+ HLSL entry points, all dxc-verified SM 5.0. v22 round 2: single-pass ACES tonemap (no double gamma), HBAO-lite SSAO, CAS sharpen min/max clamp, vignette+temporal grain, moon disc, sky aerosol/ozone/Mie + 4-octave stars + golden-hour clouds, water Beer-Lambert + GGX sun glint + rain ripples/foam + wetness, buildings micro-grain normals + interior-mapping night lights+flicker, roads mirror puddles scaled by wetness, terrain grass SSS, foliage wrapped SSS. New sets: v22fx (particles/explosion/rain/muzzle), v22rh (ReHuman skin/hair/eye/cloth v2), v22ui (OverlayV2 gizmos/brushes/boundary). Contract OK. 
 
--- 
## ROUND 2 - SECURITY 
 
### Memory Safety 
Issue | Location | Severity | Notes | 
------- | ---------- | ---------- | ------- | 
Double-free (heap corruption) | EditorApp.cpp:1170,3400,2038 | CRITICAL | whiteTexture second owning pointer over cache-owned object. Exploitable via shutdown path or Initialize failure path. | 
Mip upload OOB write risk | EditorApp.cpp:4304-4315 | Medium | No validation of footprint.Offset + RowPitch*mipHeight <= uploadSize before memcpy. Malformed driver/layout could smash upload heap. | 
Texture decode OOB read risk | EditorApp.cpp:1683-1688,5641-5645 | Low | pixels.size() not checked vs width*height*4 before DownscaleRgba/indexing. Packed assets could cause OOB read. | 
Unchecked frame index | EditorApp.cpp:12081-12082 | Low | frameIndex from swapchain (0-1) matches kFrameCount=2 today, but no guard unlike other sites. | 
Sand particle vertex clamp | EditorApp.cpp:13053-13055 | Low | Relies on caps (512*24*2=24576) not explicit vertexCount <= kMaxSandParticleVertices assertion. | 
_snprintf_s truncation | EditorMain.cpp:1406-1409 | Low | Returns -1 on truncation; written updated without recompute. Buffer 4096 with guard makes OOB unlikely today. | 
 
### Input Validation 
- SceneSerializer/ProjectSerializer: Comprehensive bounds checks on all section offsets/sizes, finite checks on all floats, count limits (100k models, 10k foliage, 4096 water, 10252 terrain). Legacy v1 loadable, unknown versions rejected, corrupt sections rejected. Good. 
- CityRoadGridGenerator: Rejects self-intersecting (bow-tie), crossing polygons, NaN settings. Good. 
- WaterSimulation: Validates source position/size finite & positive, deltaSeconds finite & non-negative, groundHeight callable. Good. 
- LPPE: Validates index count %3==0, finite vertex data, index bounds, voxel size >0, maxUniqueVertices cap, LOD settings bounds. Good. 
- BuoyancyV22: Validates dt, substeps, hull samples, wave spectrum. Good. 
- AudioV22: Validates block size, sample rate fixed, no external input. Good. 
- MissionRunner/PickupSpawner: Validates spline points >=3 (workaround), event t clamped [0,1], tuning bounds. Good. 
 
### Determinism / Reproducibility (Security-adjacent) 
- All modules use DeterministicRng (xorshift) with explicit seeds. No rand(), time(), static mutable state in simulation code. 
- Golden hashes pinned for: QualityPresets (0x298C7AE3349E4912), Gameplay mission (0x44161338), Gameplay pickups (0x8DBE483D), Buoyancy trajectory (0x3de13ce84c26ddaf), ReHuman (serialization round-trip), PCG v22/v22b (FNV-1a of full output). 
- Shader matrix: 72/72 entry points dxc-compiled, 0 failures. 
- No determinism violations found. 
 
### Concurrency / Thread Safety 
- WorldPartition streaming thread: m_streamingRunning atomic, m_requestCV + mutex for queue, m_cellsMutex (shared_mutex) for cell map. ActivateCell/DeactivateCell use isActive.exchange(). GetStats() locks m_statsMutex. Correct. 
- No data races observed in simulation modules (all single-threaded deterministic step). 
 
### Resource Limits / DoS Resistance 
- Hard caps enforced: maxPickups=256, maxPlacementAttemptsPerLot=16, maxPlacementsPerRoad=64, MaxParticles=512 (water), maxSpawnsPerUpdate=10 (population), maxUniqueVertices=250000 (LPPE), 4096 water sources, 100000 placed models, 10000 foliage instances, 10252 terrain vertices. 
- Allocation-bounded loops (attempt counters, not infinite while-true). 
- No unbounded allocation paths found. 
 
--- 
## ROUND 3+ - EXHAUSTED SUMMARY 
 
Area | Status | Notes | 
------- | ------ | ------- | 
Core Math / Determinism | PASS | AGMath.h primitives used correctly; xorshift RNG; ApproxEqual epsilons consistent. | 
Serialization (Scene/Project) | PASS | v2 section table, v1 legacy, corruption tests, bounds validation. | 
Player / Ragdoll / ReHuman | PASS | Contracts met; ragdoll instability documented WIP. | 
Atmosphere / Weather | PASS | 24h Hermite, preset blending, wetness/puddles, lightning deterministic. | 
World Streaming (Octree/Streamer) | PASS | 3 tiers, hysteresis, deterministic events, large-world tested. | 
City Roads / Buildings | PASS | Grid + manual, AGSC v3, tier taper, non-destructible downtown, road markings. | 
PCG v22 (Interior/Bridge/Furniture) | PASS | Shared 48-byte vertex, CW winding, UV metres, deterministic. | 
PCG v22b (Theming/Profiles) | PASS | Pure data, weights sum 1, blend clamped, validation functions. | 
Gameplay v22 (Mission/Pickup) | PASS | Golden hashes pinned, fixed timestep, exact respawn ticks, FIFO queue. | 
Buoyancy v22 | PASS | Sample-based, Gerstner match, bounded substeps, energy decay. | 
Audio v22 | PASS | Deterministic DSP core, no device I/O, golden hash. | 
Nav v22 | PASS | A* octile, deterministic tie-break, string-pull, LRU cache. | 
Terrain Partition | PASS | Variable cells, LOD 0-4, frustum culling, valid meshes. | 
Water / Sand / Foliage | PASS | Camera-centered, deterministic RNG, caps, biome multipliers, wind sway. | 
LPPE | PASS | Prototype clustered LOD, vertex clustering, screen-space error selection. | 
Shaders (all v22 sets) | PASS | 72/72 dxc SM5.0, no double gamma, ACES tonemap, HBAO-lite, CAS, vignette. | 
Editor (CRITICAL) | FAIL | Double-free at shutdown (S1) - must fix before release. S2-S4 defensive. | 
Security (memory/input/thread/DoS) | PARTIAL | S1 critical; S2-S4 low; all other modules clean. | 
 
--- 
## ACTIONS REQUIRED (Blocking) 
 
1. Fix whiteTexture double-free (EditorApp.cpp): 
   - Line 1170: Texture2D* whiteTexture = nullptr; 
   - Line 3400: whiteTexture = CreateTexture(__white, white, 1, 1); 
   - Line 12037: Texture2D* white = whiteTexture; 
   - Line 2038: whiteTexture = nullptr; (or remove; textureCache.clear() is sole owner) 
 
2. Correct misleading comment in EditorMain.cpp:1706-1708 - WaitForGpu() does not fix CPU double-free. 
 
3. Add defensive guards (S2-S4) per AUDIT_v22.md: 
   - Mip footprint bounds vs uploadSize 
   - Texture decode size check 
   - frameIndex < kFrameCount guard 
   - Sand particle vertex clamp assertion 
   - _snprintf_s truncation handling 
 
--- 
## VERDICT 
 
Simulation/Engine Core: PASS - all contracts met, determinism verified, golden hashes pinned, no memory/input/thread/DoS issues in simulation modules. 
 
Editor: FAIL (blocking) - shutdown heap corruption (double-free) must be fixed. Three additional low-severity hardening items recommended. 
 
Shaders: PASS - 72/72 entry points dxc-verified SM5.0, v22 round 2 feature complete. 
 
Release gate: Fix S1 + correct comment to re-run tools\v22_verify.cmd (clean shutdown, no editor_crash.txt, AG3D_QUIT_AFTER reached, RAYTEST maxErr=0.000px). 
 
*End of review. No source files modified.* 

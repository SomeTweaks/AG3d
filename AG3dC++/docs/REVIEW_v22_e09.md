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

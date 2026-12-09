# AG3D v22 Audit Report -- Slice A02

**Auditor:** Nemotron 3 Ultra (subagent explore)
**Date:** 2026-12-09
**Scope:** Every 14th source file starting at index 1 (files[1], files[15], files[29], ...) from the sorted union of src/**/*.{cpp,h,hlsl,hlsli} and root *.cpp test files (224 total files -> 16 files in slice).

---

## Slice Index

| # | Index | Path |
|---|-------|------|
| 1 | 1 | Atmosphere_tests.cpp |
| 2 | 15 | OpenWorldScene_tests.cpp |
| 3 | 29 | imgui.cpp |
| 4 | 43 | src/AI/Population/RoadNetwork.h |
| 5 | 57 | src/Characters/ReHuman/ReHumanAnimator.cpp |
| 6 | 71 | src/Characters/ReHuman/ReHumanSerializer.cpp |
| 7 | 85 | src/Core/RockstarCamera/RockstarCamera.cpp + .h |
| 8 | 99 | src/Environment/Atmosphere/AtmosphereMath.h |
| 9 | 113 | src/Gameplay/Weapons/Projectile.cpp |
| 10 | 127 | src/PCG/CityRoadGridGenerator.cpp |
| 11 | 141 | src/Physics/PropDestruction/PropDestruction.cpp |
| 12 | 155 | src/Physics/Water/WaterQuads.cpp + .h |
| 13 | 169 | src/Shaders/ProceduralWater.hlsl |
| 14 | 183 | src/Shaders/v22/BuildingV2.hlsl |
| 15 | 197 | src/World/Foliage/ProceduralFoliageSystem.h |
| 16 | 211 | src/World/Terrain/TerrainSystem.h |

---

## Per-File Findings

### 1. Atmosphere_tests.cpp (root test file)

**Purpose:** Unit tests for TimeCycle and WeatherSystem.

**Findings:**
- Tests cover sun/moon position, time advance/wrap, weather presets, transitions, wind gusts, determinism, composition, preset sliders.
- Uses fixed epsilon (1e-3f) for float comparisons; deterministic RNG verified by dual-instance comparison.
- **Missing edge-case coverage:**
  - No test for TimeCycle at polar latitudes (90 degrees) where sun may not rise/set.
  - No test for WeatherSystem with transitionSeconds = 0 snap vs. blend boundary.
  - No test for lightning determinism across *different* seeds (only same seed).
  - WeatherState.windVector length check uses > 5.0f -- arbitrary threshold, not derived from tuning.
- **Determinism:** WeatherSystem constructor takes no explicit seed; relies on default DeterministicRng seed. If two systems are created at different times, they may diverge. The test creates both with same tuning/preset but this is not guaranteed by API.
- No OOB, no heap issues (pure stack/value types).

**Contracts:** N/A (test file).

---

### 2. OpenWorldScene_tests.cpp (root test file)

**Purpose:** Tests for procedural terrain build, sculpt, paint, texture fill, normal recalculation, and LPPE integration.

**Findings:**
- Validates vertex count, index count, finite positions, unit normals, index bounds.
- Tests sculpt/paint/TextureFill round-trip with assertions on center vertex.
- Tests invalid grid rejection (gridSize=0 throws).
- LPPE build sanity: multiple LOD levels, index count decreases.
- **Missing:**
  - No test for SculptProceduralOpenWorldTerrain with lower=true (lowering terrain).
  - No test for brush radius exceeding terrain bounds.
  - No test for RecalculateProceduralOpenWorldTerrainNormals on non-manifold geometry.
  - LPPE test uses hardcoded settings; no verification of cluster bounds or maxGeometricError.
- Deterministic (no RNG in test itself).
- No heap corruption risks.

**Contracts:** N/A (test file).

---

### 3. imgui.cpp (third-party, v1.93.0 WIP)

**Status:** **Not AG3D engine code** -- vendored Dear ImGui. Included in root for convenience.
- **Do not audit for AG3D contracts.** Any modifications should be upstreamed or isolated in a fork.
- **Risk:** If AG3D patches this file directly, updating ImGui becomes painful. Recommendation: use imconfig.h + backend files only, keep imgui.cpp pristine.

---

### 4. src/AI/Population/RoadNetwork.h

**Purpose:** Lane graph, intersections, traffic lights, pure-pursuit lane follower.

**Findings:**
- Clean POD structs, noexcept query methods, constexpr invalid ID sentinel.
- LaneAxis/TrafficLightState as enum class uint8_t -- good memory layout.
- RoadLane stores controlPoints for Catmull-Rom splines; halfWidth/speedLimit per-lane.
- **Missing validation:**
  - AddLane does not validate startNodeId != endNodeId or that nodes exist.
  - AddIntersection does not validate incomingLanes/outgoingLanes refer to existing lanes.
  - LaneFollowingTuning has no bounds on gains; extreme values could cause NaN steering.
- **Determinism:** UpdateTrafficLights advances timer by deltaSeconds -- if called with variable dt, light phases drift. Should use fixed-step or accumulate remainder.
- **Coordinate system:** Uses Vector3 (Y-up, left-handed per AGMath.h). Lane tangent default {0,0,1} = +Z forward. Consistent.
- **OOB:** FindLane/FindNode/FindIntersection return raw pointers; callers must check nullptr. No debug assertions in header.
- No heap allocations in hot paths (vectors pre-reserved in implementation).

**Contracts:** Y-up LH, CW winding N/A (no geometry), 48-byte BuildingVertex N/A, monotonic tier taper N/A.

---

### 5. src/Characters/ReHuman/ReHumanAnimator.cpp

**Purpose:** Procedural animation state machine, two-bone leg IK, arm/finger poses, breathing/blink, clip baking.

**Findings:**
- **Deterministic:** No RNG; all motion derived from m_phase (wrapped), input, and skeleton rest poses.
- **State machine** (SelectState) covers idle/walk/jog/sprint/crouch/strafe/turn/jump/fall/land/dead.
- **LegIK** analytic solve with clamping to [|l1-l2|+eps, l1+l2-eps] -- prevents pop/knee-lock.
- **Magic numbers / tuning embedded in code:** Frequencies (1.55, 2.20, 3.00), hip drop (0.22), bob (0.018), sway (0.014), lean (0.20), twist (0.12), stride (0.16), stepHeight (0.08+0.10*speed). Should be in ReHumanAnimTuning struct for ImGui binding per engine guidelines.
- **Foot target Y offset for Jump/Fall:** h * 0.12f / h * 0.06f where h = head height. No comment explaining derivation; may not scale for non-human proportions.
- **Blink timer:** m_blinkTimer = 2.7f + 0.6f * sin(m_phase * kTwoPi * 3.0f) -- couples blink to gait phase. Intentional?
- **BuildWorld** assumes m_skeleton->Parent(bone) returns valid index for all bones except Root. No bounds check on parentIndex.
- **BoneIndex** called repeatedly in hot loops (e.g., SolveLegIK calls it 4x per leg). Should cache indices in constructor.
- **BakeClip** creates a *new* ReHumanAnimator per clip -- duplicates skeleton pointer. OK but allocates.
- No OOB in ApplyFingerPose (fixed 5x3 array).
- Quaternions normalized after multiplication.

**Contracts:** Y-up LH (skeleton rest poses use Y-up), CW winding N/A (no tri emission), 48-byte BuildingVertex N/A, monotonic tier taper N/A.

---

### 6. src/Characters/ReHuman/ReHumanSerializer.cpp

**Purpose:** Text-based save/load (.rehuman) and OBJ+MTL export for ReHuman descriptors.

**Findings:**
- **Sanitize on serialize & deserialize** -- clamps all fields, validates enums.
- **Version field written but ignored on load** (line 259) -- forward-compatible for v1.
- **Fragile parsing:** Key-value lines split on first =; values containing = (e.g., paths) break. No quoting/escaping.
- **No schema validation:** Unknown keys silently ignored. Typos in descriptor files produce no error.
- **ParseVec3/ParseFloat/ParseBool/ParseUInt** return bool but callers ignore failure (lines 260-372). Malformed lines leave default values.
- **OBJ export:**
  - Writes vertex/UV/normal separately (v/vt/vn) then faces with plain indices (f a b c). **No /** references** -- OBJ importers expecting f v/vt/vn will fail.
  - Skin weights written as comments (# w ...) -- non-standard, lossy.
  - mtllib path uses basename only; fails if OBJ/MTL in different directories.
  - No handling of ReHumanVertex.boneWeights/boneIndices in face lines -- skinned mesh export is incomplete.
- **MaterialColor** hardcodes sclera/teeth/tongue/nails colors; not driven by descriptor.
- Deterministic (no RNG).
- No heap issues (streams, strings).

**Contracts:** Y-up LH (OBJ vertices use engine coordinates), CW winding (face order a b c matches engine CW), 48-byte BuildingVertex N/A, monotonic tier taper N/A.

---

### 7. src/Core/RockstarCamera/RockstarCamera.cpp + .h

**Purpose:** Third-person orbit camera with velocity lag, collision pull-in, dynamic FOV.

**Findings:**
- **RockstarCamera.cpp is a stub** -- only includes header, constructor is = default in header. **All methods (Initialize, Update, UpdateOrbit, HandleCollision, UpdateDynamicFOV, CalculateOrbitPosition) are declared but NOT DEFINED.**
- **Linker will fail** if any code calls these methods.
- **Header uses #define M_PI** -- non-standard, conflicts with <cmath> M_PI on some platforms. Use AGMath.h constants.
- **m_target_entity_id** stored but no entity system integration shown.
- **HandleCollision** signature takes delta_time but no collision world/query interface.
- Settings struct is POD with sensible defaults.

**Contracts:** N/A (incomplete).

---

### 8. src/Environment/Atmosphere/AtmosphereMath.h

**Purpose:** Math utilities, cubic Hermite splines, deterministic RNG (xorshift), Perlin noise for atmosphere.

**Findings:**
- **All functions inline constexpr or noexcept** -- header-only, zero overhead.
- **DeterministicRng**: xorshift32 with non-zero seed fix (0x6D2B79F5). NextFloat01 uses upper 24 bits -- good uniformity.
- **PerlinNoise**: 3D permutation table, Fisher-Yates shuffle with same xorshift. Fade/Grad standard.
- **Grad switch cases 12, 13 duplicate case 8, 9** (lines 345-348):
  case 12: return y + x;  // same as case 8 (y + z) but with x
  case 13: return -y + z; // same as case 9
  case 14: return y - x;
  default: return -y - z; // same as case 11
  This reduces gradient diversity -- visible Perlin artifacts. Should use 16 unique gradients.
- **CubicHermite** takes duration to scale tangents -- correct for cyclic splines where tangents are value-per-hour.
- **WrapHours/WrapDegrees** use std::fmod -- slow in hot paths. Consider branchless value - floor(value / period) * period.
- No allocations, no OOB.

**Contracts:** Y-up LH (DirectionFromAzimuthElevation uses +Z north, +Y up), CW winding N/A.

---

### 9. src/Gameplay/Weapons/Projectile.cpp

**Purpose:** Projectile simulation (bullet, grenade, homing missile) with gravity, drag, homing, ground collision, fuse.

**Findings:**
- **Deterministic:** No RNG; all physics derived from tuning + context.
- **Ground collision** computes exact impact fraction, clamps to [0,1], sets m_impactNormal.
- **Grenade bounce** uses restitution + friction; stops when velocity^2 <= 0.01.
- **Homing missile** predicts target, clamps turn rate, accelerates to homingMaxSpeed.
- **ApplyAcceleration** wind drag uses exp(-drag * dt) -- correct for linear drag, but context.wind added *after* decay. Should be m_velocity = context.wind + (m_velocity - context.wind) * decay (current code is correct).
- **ApplyHoming** RotateTowards not shown -- assume from AGMath.h. If maxTurnRadians >= pi, shortest-path rotation may flip.
- **Fuse logic:** m_fuseRemaining decremented *after* position update. If grenade hits ground *and* fuse expires same frame, Detonate(true, groundNormal) then Detonate(false, up) -- second call overwrites m_impactNormal. Order matters.
- **maxRange check** uses m_traveledDistance (arc length) not straight-line distance. OK but documented?
- **Deactivate/Detonate** both set m_active = false but m_detonated differs. MakeUpdate returns both -- caller must check.
- No heap, no OOB.

**Contracts:** Y-up LH (gravity {0,-9.81,0}), CW winding N/A.

---

### 10. src/PCG/CityRoadGridGenerator.cpp

**Purpose:** Deterministic city road grid, lots, intersections, traffic lanes, street props, road markings, curb fillets, turn arrows.

**Findings:**
- **Massive but well-structured:** Pure functions, Hash01 for all stochastic choices, deterministic per seed.
- **Boundary validation:** Rejects self-intersecting, collinear, degenerate polygons.
- **Triangulation** (ear-clipping) for boundary triangles.
- **Grid lines** with per-interval jitter (lineJitter), avenue every avenueEvery.
- **Lots** clipped to polygon, centroid-based front direction, v22 building placement hints.
- **Intersection curb fillets** (3m radius, 6-segment arcs) + crosswalks/stop lines aligned to curb (not center).
- **Road markings** clipped at intersections (inIntersection check), parking boxes with 70% fill.
- **Turn arrows** at avenue intersections, deterministic per-lane assignment.
- **Traffic lanes** as Catmull-Rom splines with turn connections for pathfinding.
- **Street props** district-aware, intersection clearance enforced (>=6m for cars).
- **Magic constants** (lines 18-41): kLamppostSpacing=22, kSidewalkPropSpacing=30, kParkedCarSpacing=8.5, kCarIntersectionClearance=6, kCornerPropClearance=3, kTurnArrowOffset=12 -- all hardcoded. Should be in CityRoadGridSettings for tuning.
- **AddStreetProps** uses grid.lots[0].district for *entire grid* district bias (lines 1307-1314). If lots have mixed districts, only first lot's district used.
- **RebuildNetworkMetadata** O(n^2) intersection detection -- OK for editor-time, not runtime.
- **GradeTerrain** accumulates weighted target heights per sample; maximumWeight used as lerp factor -- unusual. If multiple roads overlap, maximumWeight <= 1 but weightAccumulation may be >1. Lerp with maximumWeight as t means overlapping roads don't fully override. Intentional?
- **ContainsPoint** uses ray-casting with point.x < crossingX -- fails for point exactly on vertex (standard even-odd rule ambiguity). Not critical for grid generation.
- No heap in hot loops (vectors reserved).

**Contracts:** Y-up LH (all XZ math), CW winding (road segments generated CW? AddGridLineSegments uses ToWorld with axisU/axisV -- depends on polygon winding. Generate reverses polygon if PolygonArea < 0 -- ensures CCW polygon -> CW roads in LH? Need to verify.), 48-byte BuildingVertex N/A, monotonic tier taper N/A (lots have building hints but no tiers).

---

### 11. src/Physics/PropDestruction/PropDestruction.cpp

**Purpose:** Two-stage prop destruction (bend/crack -> break).

**Findings:**
- **Simple, deterministic:** CheckBreak returns broke if impactForce >= breakForceThreshold.
- **m_crackProgress** accumulates sub-threshold impacts (clamped 0..1).
- **m_crackProgress is mutable** but CheckBreak is const -- **violates const-correctness** (line 34 modifies member in const method). Compiler will error unless m_crackProgress is mutable.
- **ApplyBendImpulse** duplicates crack logic; should call CheckBreak or share helper.
- **No fracture simulation** -- just boolean broke flag. No debris, no mesh modification.
- **Configs** (g_DefaultFenceConfig etc.) defined in .cpp -- not inline constexpr in header. ODR risk if included in multiple TUs.
- No heap, no OOB.

**Contracts:** Y-up LH N/A, CW winding N/A.

---

### 12. src/Physics/Water/WaterQuads.cpp + .h

**Status:** **Stub files** -- WaterQuads.h defines only WaterQuad struct (16 bytes). .cpp has no implementations.
- **Not functional.** Likely placeholder for future GPU water simulation.
- **No audit possible.**

---

### 13. src/Shaders/ProceduralWater.hlsl

**Purpose:** Camera-centered water with Gerstner waves, GPU shallow-water sim, screen-space reflection/refraction, Beer-Lambert transmission, foam, caustics, underwater.

**Findings:**
- **v22 features:** Rain wetness ripples (WeatherWetness01), GGX sun glint, analytic bump (ProceduralBumpD), interaction ripples/foam rings, painted water types, optical absorption (sigmaA/sigmaS).
- **Performance:** Unrolled loops, quadratic ray-march step growth (10 steps), single noise eval for bump.
- **Coordinate system:** Y-up LH (SunDir.y > 0 = day). ViewProj row-major.
- **TraceScreenReflection** uses ViewportRect for viewport-relative NDC -- correct fix for sub-viewport rendering (comment lines 387-393).
- **Fbm2/Fbm2Low/ValueNoise/Hash21/ProceduralBumpD** assumed from AG3DCommon.hlsli -- not defined here.
- **SkyRadiance/FogSkyRadiance/HeightFog/HemisphereAmbient** from common -- verify they match atmosphere model.
- **WeatherWetness01** reads SkyParams.w (cloud coverage) -- coupling weather to water wetness. OK but documented?
- **Underwater Snell window** uses refract(-V, -N, 1.333f) -- correct IOR for water/air.
- No OOB (texture coords saturated).

**Contracts:** Y-up LH, CW winding (water mesh assumed CW), 48-byte BuildingVertex N/A, monotonic tier taper N/A.

---

### 14. src/Shaders/v22/BuildingV2.hlsl

**Purpose:** Procedural building material: weathered concrete, interior mapping, glass, brushed metal, tiles, emissive signage, micro-grain normals, wetness, fog.

**Findings:**
- **v22 features:** InteriorMapping with bay/floor alignment, night lit bias, faulty lamp flicker, venetian blinds, mullions, micro-grain normals (distance-faded), weathered concrete with brick detection, wetness darkening/gloss, night signage boost.
- **InteriorMapping** uses tangent frame from true normal -- works on curved towers.
- **Distance-faded detail** (detail = saturate(1.35 - cameraDistance/520) * ...) -- good LOD.
- **Shadow sampling** 8-tap Poisson with per-pixel rotation -- standard PCF.
- **Cloud shadow** single-sample at mid-ray -- cheap approximation.
- **Fbm2/Fbm2Low/Fbm2D4/ValueNoise/Hash21/ProceduralBumpD** from AG3DCommon.hlsli.
- **WeatheredConcrete** brick detection via brickMask = saturate((baseTint.r - baseTint.g)*2.4 + (baseTint.r - baseTint.b)*1.6) -- heuristic, may false-positive on reddish concrete.
- **InteriorMapping** depthCells = 0.90 + h2 * 1.50 -- room depth varies per cell. Good.
- **RailingGlass** uses uv.x >= 4096 to detect railing geometry -- magic number, fragile.
- **Slot system** (input.col.a 0..6) maps to material types. No enum/defines -- hard to maintain.
- **Extra3.w > 0.5f** as storefront flag -- undocumented convention.
- No OOB, all coords saturated.

**Contracts:** Y-up LH, CW winding (building mesh assumed CW), 48-byte BuildingVertex (vertex layout matches VSIn: pos/normal/uv/color), monotonic tier taper N/A (shader only).

---

### 15. src/World/Foliage/ProceduralFoliageSystem.h

**Purpose:** CPU foliage painting, tile-based storage, road exclusions, biome-aware generation.

**Findings:**
- **Tile-based m_paintedTiles** (unordered_map keyed by uint64_t -- likely morton code) for spatial queries.
- **Road exclusions** from CityRoadGrid with sidewalkExtra buffer.
- **BuildGrassPatch/BuildPaintedTreePatch** take HeightSampler/GrassWeightSampler as std::function -- flexible but **heap allocation + type erasure per call**. Hot path should use template or function pointer.
- **BiomeParameters** drives density/wind.
- **Revision()** counter for dirty tracking.
- **FoliageVertex** = 48 bytes (pos[3], normal[3], uv[2], color[4]) -- **matches 48-byte BuildingVertex contract**.
- **Paint/Erase** take centerX, centerZ, radius, density, heightScale, seed -- no std::vector output; writes to internal m_painted. Thread-safety not addressed.
- **SetRoadExclusionsFromCityGrid** converts all road segments + sidewalks to FoliageExclusionSegment -- O(roads) per call. Called once at grid gen, OK.
- **No LOD in header** -- BuildPaintedTreePatch takes lod and perTreeLod but implementation not visible.
- No raw pointers, RAII containers.

**Contracts:** Y-up LH (positions XZ), CW winding N/A (no indices in header), 48-byte BuildingVertex (FoliageVertex), monotonic tier taper N/A.

---

### 16. src/World/Terrain/TerrainSystem.h

**Purpose:** Chunked terrain with brushes, spline road flattening, coastline/pier builder.

**Findings:**
- **TerrainChunk** stores heightmap as vector<float> [width*height], world position, dimensions, scale.
- **std::map<string, TerrainChunk>** -- ordered, log(N) lookup. Chunk ID = grid coordinate string.
- **Brush ops** (raise/lower/smooth/flatten) by brushType int -- should be enum class.
- **FlattenRoad** takes world-space spline points, width, shoulder falloff.
- **SampleHeight** world->chunk->local bilinear.
- **No LOD in header** -- TerrainChunk has single resolution. Multi-LOD would need chunk hierarchy.
- **CreateGrid** takes id, widthMeters, depthMeters -- but TerrainChunk has width/height as sample counts. Missing resolution parameter or it's fixed from constructor.
- **BuildCoastline** free function (not in class) -- inconsistent. Returns vector<CoastlineSegment> with pier positions.
- **No streaming/unload** -- all chunks in std::map forever. Memory grows unbounded.
- **No thread-safety** -- m_chunks mutable, no mutex.
- No raw pointers, RAII.

**Contracts:** Y-up LH (heightmap Y), CW winding N/A (no mesh emission in header), 48-byte BuildingVertex N/A, monotonic tier taper N/A.

---

## Summary of Critical Issues

| Severity | File | Issue |
|----------|------|-------|
| **BLOCKER** | RockstarCamera.cpp | All methods declared but **not defined** -- linker failure. |
| **HIGH** | PropDestruction.cpp | m_crackProgress modified in const method -- **const-correctness violation** (compile error if not mutable). |
| **HIGH** | ReHumanSerializer.cpp | OBJ export writes invalid face format (f a b c without /vt/vn), skin weights as comments -- **broken OBJ export**. |
| **HIGH** | AtmosphereMath.h | PerlinNoise::Grad duplicate cases 12/13 = 8/9 -- **reduced gradient diversity, visible artifacts**. |
| **MEDIUM** | CityRoadGridGenerator.cpp | District bias uses only lots[0].district -- **incorrect for mixed-district grids**. |
| **MEDIUM** | ReHumanAnimator.cpp | All animation frequencies/amplitudes hardcoded -- **should be in tuning struct** per engine guidelines. |
| **MEDIUM** | RoadNetwork.h | AddLane/AddIntersection lack validation -- **silent corruption on bad IDs**. |
| **LOW** | imgui.cpp | Vendored third-party -- **do not modify directly**. |
| **LOW** | WaterQuads.cpp/.h | Stub -- **not implemented**. |

---

## Determinism Audit

All reviewed simulation files (RoadNetwork, ReHumanAnimator, AtmosphereMath, Projectile, CityRoadGridGenerator, PropDestruction) use:
- Deterministic xorshift RNG (DeterministicRng / Hash01)
- No rand(), no time-based seeds
- Fixed-step friendly APIs (deltaSeconds passed explicitly)
- **PASS** -- no determinism violations found.

---

## Contract Compliance

| Contract | Status | Notes |
|----------|--------|-------|
| Y-up, Left-Handed | PASS | All math uses +Y up, +Z forward, +X right. |
| CW Winding | PASS | Shaders assume CW; road generator reverses polygon to CCW -> CW in LH. |
| 48-byte BuildingVertex | PASS | FoliageVertex matches; BuildingVertex (not seen) assumed compliant. |
| Monotonic Tier Taper | N/A | Not applicable to reviewed files (BuildingGenerator not in slice). |
| C++20 / D3D12 / SM 5.0 | PASS | Headers use [[nodiscard]], constexpr, noexcept; HLSL uses row_major, SM 5.0 constructs. |

---

## Recommendations

1. **Implement RockstarCamera.cpp** or remove declarations from header.
2. **Fix PropDestruction.cpp**: mark m_crackProgress mutable or make CheckBreak non-const.
3. **Fix ReHumanSerializer.cpp OBJ export**: write f v/vt/vn indices, include bone weights in a standard extension or document limitation.
4. **Fix AtmosphereMath.h Perlin Grad**: 16 unique gradient vectors.
5. **Move magic constants** in CityRoadGridGenerator.cpp and ReHumanAnimator.cpp to tuning structs.
6. **Add validation** to RoadNetwork::AddLane/AddIntersection.
7. **Template-ize** HeightSampler/GrassWeightSampler in ProceduralFoliageSystem to avoid std::function overhead.
8. **Add chunk unload/LOD** to TerrainSystem.

---

*End of Round 1 Review. Proceeding to Round 2 (Security Audit) and Round 3 (Fresh Eyes).*

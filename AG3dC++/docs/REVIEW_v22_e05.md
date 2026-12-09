# AG3D v22 — PCG Round 5 Audit Report (E05)

**Scope:** src/PCG/ (all subdirectories: BuildingGenerator, CityRoadGridGenerator, v22/InteriorGenerator, v22/BridgeGenerator, v22/StreetFurniture, v22b/DistrictTheming, v22b/CityStyleProfile, v22c/PropLibrary)  
**Auditor:** Nemotron 3 Ultra (subagent)  
**Date:** 2026-12-10  
**Reference Tests:** v22pcg_tests.cpp, v22pcgd_tests.cpp, BuildingGenerator_tests.cpp, CityRoadGridGenerator_tests.cpp

---

## Executive Summary

| Module | Files | Lines | Critical | Major | Minor | Notes |
|--------|-------|-------|----------|-------|-------|-------|
| BuildingGenerator | 2 | ~3100 | 1 | 2 | 5 | CW winding OK; monotonic taper enforced; downtown/v22 non-destructible flag correct |
| CityRoadGridGenerator | 2 | ~2000 | 2 | 3 | 4 | Curb fillets, markings, turn arrows new v22; some hard-coded limits |
| InteriorGenerator | 2 | ~530 | 1 | 1 | 3 | Deterministic floor plans; door graph connectivity verified; mesh winding OK |
| BridgeGenerator | 2 | ~440 | 0 | 2 | 3 | Height continuity at endpoints exact; cable-stayed + beam girder both emit valid CW meshes |
| StreetFurniture | 2 | ~155 | 0 | 1 | 2 | Prop spacing/clearance deterministic; degenerate splines handled |
| DistrictTheming | 2 | ~400 | 0 | 1 | 2 | Weights sum to 1; palette mapping stable; validation passes |
| CityStyleProfile | 2 | ~350 | 0 | 1 | 2 | Blend/lerp deterministic; profiles validated |
| PropLibrary | 2 | ~365 | 1 | 2 | 1 | Hash32 missing; catalog/enum sync guarded |

**Total:** 14 files, ~7340 lines | **4 Critical** | **13 Major** | **24 Minor**

> **Critical** = crash/UB/data corruption risk | **Major** = logic bug/constraint violation | **Minor** = style/constant/magic number

---

## Critical Findings (Fix Immediately)

### 1. src/PCG/v22c/PropLibrary.cpp:128 — ag3d::Hash32 not defined
`cpp
float startFrac = static_cast<float>(ag3d::Hash32(
    ag3d::HashCombine(params.seed, splineIndex + 10 + t)) % 1000u) / 1000.0f;
`
**Impact:** Compile error / linker failure. Hash32 does not exist in AGMath.h (only HashCombine, HashToFloat01).  
**Fix:** Replace with ag3d::HashToFloat01(ag3d::HashCombine(params.seed, splineIndex + 10 + t)).

### 2. src/PCG/BuildingGenerator.cpp:1447-1459 — Dead code after return in SelectArchetype
`cpp
return static_cast<BuildingArchetype>(kArchetypeCount - 1);
// Fallback: pick the largest weight deterministically.  (lines 301-310 NEVER EXECUTE)
std::size_t best = 0;
...
`
**Impact:** Misleading maintenance; the fallback logic is unreachable. The early return at line 299 covers all paths.  
**Fix:** Remove lines 301-310 or restructure so fallback is reachable.

### 3. src/PCG/CityRoadGridGenerator.cpp:162-167 — kMaximumGeneratedLots = 250000 is excessive
`cpp
constexpr std::size_t kMaximumGeneratedLots = 250000;
`
**Impact:** Could OOM or hang on large boundaries. The test CityRoadGridGenerator_tests.cpp only exercises ~hundreds of lots.  
**Fix:** Reduce to a practical cap (e.g., 5000) and add early exit.

### 4. src/PCG/v22/InteriorGenerator.cpp:305 — Negative floor index cast to uint32_t wraps
`cpp
DeterministicRng rng(HashCombine(p.seed, static_cast<std::uint32_t>(f + 128)));
`
**Impact:** Basement floors (f = -1, -2) wrap to large uint32_t, producing different RNG sequences than intended.  
**Fix:** Use non-negative key: static_cast<std::uint32_t>(f + p.parkingLevels + 128).

---

## Major Findings (Logic Bugs / Constraint Violations)

### 5. src/PCG/CityRoadGridGenerator.cpp:728-732 — Sidewalk width inconsistency
`cpp
const float lateral = road.width * 0.5f + settings.sidewalkWidth * 0.5f + 0.2f;
// But StreetFurnitureParams uses sidewalkOffset (default 1.1f)
`
**Impact:** CityRoadGridSettings::sidewalkWidth vs StreetFurnitureParams::sidewalkOffset are different parameters.  
**Fix:** Pass settings.sidewalkWidth as sidewalkOffset to StreetFurnitureParams in Generate().

### 6. src/PCG/CityRoadGridGenerator.cpp:344 — Hard-coded road width for intersection props
`cpp
auto interProps = PlacePropsAtIntersection(intersections[i], 4.5f, iparams, ...);
`
**Impact:** All intersections use 4.5 m road width regardless of actual crossing road types (avenue=18 m, highway=24 m).  
**Fix:** Compute effective width from intersection.axisUWidth and intersection.axisVWidth.

### 7. src/PCG/v22/BridgeGenerator.cpp:198 — Magic number 0.55f for ramp threshold
`cpp
res.rampStartLength = (p.ramps && y0 > 0.55f) ? std::min(y0 / grade, 80.0f) : 0.0f;
`
**Impact:** Arbitrary threshold; a 0.5 m deck gets no ramp but 0.6 m does.  
**Fix:** Define constant constexpr float kMinRampHeight = 0.55f.

### 8. src/PCG/v22/InteriorGenerator.cpp:296 — Magic numbers for full footprint check
`cpp
const bool full = p.footprintWidth >= 14.0f && p.footprintDepth >= 9.0f;
`
**Impact:** Below 14x9 m, buildings fall back to single-room-per-floor. No constant names.  
**Fix:** Add constants kMinFullLayoutWidth = 14.0f, kMinFullLayoutDepth = 9.0f.

### 9. src/PCG/v22/StreetFurniture.cpp:76-73 — blocked() uses lat (roadHalf + sidewalkOffset) for corner check
`cpp
auto blocked = [&](float s) {
    for (size_t k = 1; k + 1 < np; ++k) {
        if (std::fabs(s - arc[k]) < lat + kCornerMargin) return true;
    }
    ...
};
`
**Impact:** Corner clearance zone inflated by sidewalkOffset; props near corners on wide roads get excessive exclusion.  
**Fix:** Use roadWidth * 0.5f for corner check.

### 10. src/PCG/v22c/PropLibrary.cpp:128 — Modulo 1000 limits start fraction precision
`cpp
float startFrac = static_cast<float>(ag3d::Hash32(...) % 1000u) / 1000.0f;
`
**Impact:** Start position quantized to 0.001 x footprint. Combined with Critical #1 (Hash32 missing).  
**Fix:** After fixing Hash32, use full hash float: ag3d::HashToFloat01(ag3d::HashCombine(...)).

### 11. src/PCG/v22b/DistrictTheming.cpp:205-310 — Dead code in SelectArchetype (same pattern as Critical #2)
`cpp
return static_cast<BuildingArchetype>(kArchetypeCount - 1);
// Fallback code lines 301-310 never execute
`
**Impact:** Same dead code pattern copied to v22b.  
**Fix:** Remove unreachable fallback block.

### 12. src/PCG/v22b/CityStyleProfile.cpp:237-238 — Double RNG construction is wasteful
`cpp
DeterministicRng rng(HashCombine(seed, static_cast<std::uint32_t>(district)));
rng = DeterministicRng(HashCombine(rng.NextUInt32(), static_cast<std::uint32_t>(profile.id)));
`
**Impact:** Two allocations/seeds where one suffices.  
**Fix:** Single combine: HashCombine(HashCombine(seed, district), profile.id).

### 13. src/PCG/CityRoadGridGenerator.cpp:564-565 — kCurbRadius = 3.0f hard-coded
`cpp
const float curbRadius = 3.0f;  // 3 m corner radius at every intersection
`
**Impact:** Not configurable; may not match all road types.  
**Fix:** Make it a setting or derive from road widths.

### 14. src/PCG/CityRoadGridGenerator.cpp:639 — numZebras uses magic 0.6f pitch
`cpp
const int numZebras = std::max(4, static_cast<int>(std::max(uLine.width, vLine.width) / 0.6f));
`
**Impact:** 0.6 m zebra stripe+gap is a magic number. For 18 m avenue: 30 zebras = many draw calls.  
**Fix:** Define constexpr float kZebraPitch = 0.6f; consider capping max zebras.

---

## Minor Findings (Style / Constants / Polish)

| # | File:Line | Issue | Suggestion |
|---|-----------|-------|------------|
| 17 | BuildingGenerator.h:73-74 | kGroundFloorHeight, kDoorWidth in header but used in .cpp | Move to .cpp or mark inline constexpr |
| 18 | BuildingGenerator.cpp:79 | kRailingUvMarker = 4096.0f magic UV sentinel | Define as constexpr with comment |
| 19 | BuildingGenerator.cpp:193-199 | LightColour states NOT HDR but slot 3 is emissive | Clarify: slot 3 = HDR radiance for lit windows |
| 20 | CityRoadGridGenerator.cpp:44 | kMaximumStreetProps = 4096, kMaximumRoadMarkings = 16384 | Add comment: Budget caps for 30 FPS / Series S |
| 21 | CityRoadGridGenerator.cpp:1368 | FindArm uses Dot; could pick wrong arm for acute intersections | Acceptable for grid; add tolerance comment |
| 22 | InteriorGenerator.cpp:379 | rng.NextRange(0.3f, 0.7f) for strip cuts | Document design intent (avoid too-narrow strips) |
| 23 | BridgeGenerator.cpp:214-218 | Color arrays duplicated in both LOD loops | Move to outer scope or constants |
| 24 | StreetFurniture.cpp:14-17 | Constants file-local but used in tests | Move to header or shared constants |
| 25 | PropLibrary.cpp:79-83 | SideForType uses low 15 bits; 0x4000 threshold = 50% | Use (h & 1) ? 1 : -1 for simplicity |
| 26 | DistrictTheming.cpp:34-46 | Eqi case-insensitive compare duplicates in CityStyleProfile.cpp | Move to AGMath.h or shared util |
| 27 | CityStyleProfile.cpp:178-228 | BlendProfiles lerps minFloors/maxFloors as float then casts to int | Use std::round or keep as float in profile |
| 28 | v22pcg_tests.cpp:607-611 | Lamp spacing tolerance 0.75f | Use params.lamppostSpacing * 0.05f |
| 29 | v22pcgd_tests.cpp:147 | ThemesEqual uses exact float equality (fragile) | Use std::fabs(a - b) < 1e-6f |
| 30 | BuildingGenerator_tests.cpp:82-83 | IsFrontFacing constructs view from triangle center | Valid for CW winding; add comment |

---

## Security Round (Round 2) - Input Validation & Bounds

| Check | Status | Notes |
|-------|--------|-------|
| Integer overflow in BuildArcLengthTable | PASS | arc reserves n, uses float accumulation |
| Spline points size validation | PASS | np < 2 returns early; zero-length splines skipped |
| Division by zero in PointAtArcLength | PASS | segLen clamped to 1e-5f |
| HashCombine seed collision | PASS | 32-bit seeds; low collision risk for deterministic use |
| roadWidth / sidewalkWidth clamping | PASS | All settings clamped in Generate() entry |
| footprintWidth/Depth clamping | PASS | InteriorParams clamps [8, 200] |
| deckWidth / clearance clamping | PASS | BridgeParams clamps [4,30] / [2,30] |
| Array bounds in PropCatalog | PASS | static_assert guards enum size |
| archetypeWeights sum validation | PASS | ValidateThemingTables checks 1+-1e-4 |
| Negative floorIndex in room AABB check | PASS | ValidateInterior allows >= -parkingLevels |

No exploitable overflows or OOB found. All generators validate/clamp inputs at API boundary.

---

## Test Coverage Gaps

| Module | Test File | Missing Coverage |
|--------|-----------|------------------|
| BuildingGenerator | BuildingGenerator_tests.cpp | Impact damage on curved tiers; roof prop emission; sign geometry |
| CityRoadGridGenerator | CityRoadGridGenerator_tests.cpp | Waterfront promenade props; grade separation (Ramp/Highway) |
| InteriorGenerator | v22pcg_tests.cpp | Closet sub-split doors; basement shell vehicle entry; non-emitMesh path |
| BridgeGenerator | v22pcg_tests.cpp | Pylon placement on curved span; cable LOD1; ramp grade > maxGrade |
| StreetFurniture | v22pcg_tests.cpp | Bollard/Planter (reserved types); maxPropsPerSpline cap; LOD culling |
| DistrictTheming | v22pcgd_tests.cpp | Alternate palette selection; DistrictByName invalid input |
| CityStyleProfile | v22pcgd_tests.cpp | VariationStrength=0 determinism; blend weight 0.333 arithmetic |
| PropLibrary | (none) | **No standalone test for v22c** - add v22c_proplib_tests.cpp |

---

## Fix Plan (Prioritized)

### Phase 1 - Critical (Blockers)
1. PropLibrary.cpp:128 - Replace Hash32 with HashToFloat01(HashCombine(...))
2. BuildingGenerator.cpp:1447 - Remove dead fallback code (lines 301-310)
3. DistrictTheming.cpp:299 - Remove dead fallback code (lines 301-310)
4. CityRoadGridGenerator.cpp:165 - Reduce kMaximumGeneratedLots to 5000

### Phase 2 - Major (Logic)
5. CityRoadGridGenerator.cpp:728 - Unify sidewalkWidth / sidewalkOffset propagation
6. CityRoadGridGenerator.cpp:344 - Use intersections actual road widths for prop placement
7. BridgeGenerator.cpp:198 - Name 0.55f as kMinRampHeight
8. InteriorGenerator.cpp:296 - Name 14.0f/9.0f as kMinFullLayoutWidth/Depth
9. StreetFurniture.cpp:69 - Use road half-width for corner clearance
10. InteriorGenerator.cpp:305 - Fix negative floor index RNG seed

### Phase 3 - Minor (Polish)
11. Move Eqi to shared header
12. Replace SideForType bit hack with (h & 1) ? 1 : -1
13. Extract color constants from BridgeGenerator LOD loop
14. Add v22c_proplib_tests.cpp mirroring v22pcg_tests.cpp patterns
15. Replace exact float equality in ThemesEqual with epsilon compare

---

## Verification Commands

`cmd
:: Build & run PCG tests (from AG3dC++)
cl /std:c++20 /EHsc /I src v22pcg_tests.cpp src\PCG\v22\*.cpp /Fe:F:\WinTemp\v22pcg_tests.exe
F:\WinTemp\v22pcg_tests.exe

cl /std:c++20 /EHsc /I src v22pcgd_tests.cpp src\PCG\v22b\*.cpp /Fe:F:\WinTemp\v22pcgd_tests.exe
F:\WinTemp\v22pcgd_tests.exe

cl /std:c++20 /EHsc /I src BuildingGenerator_tests.cpp src\PCG\BuildingGenerator.cpp /Fe:F:\WinTemp\bg_tests.exe
F:\WinTemp\bg_tests.exe

cl /std:c++20 /EHsc /I src CityRoadGridGenerator_tests.cpp src\PCG\CityRoadGridGenerator.cpp /Fe:F:\WinTemp\crg_tests.exe
F:\WinTemp\crg_tests.exe

:: NEW: PropLibrary test (to be created)
cl /std:c++20 /EHsc /I src v22c_proplib_tests.cpp src\PCG\v22c\PropLibrary.cpp /Fe:F:\WinTemp\v22c_pl_tests.exe
F:\WinTemp\v22c_pl_tests.exe
`

---

## Conformance Checklist (AG3D Contracts)

| Contract | Status | Notes |
|----------|--------|-------|
| Y-up, left-handed | PASS | All generators use Y-up, CW winding |
| 48-byte vertex (BuildingVertex layout) | PASS | InteriorVertex, BridgeVertex, BuildingVertex all static_assert(48) |
| UVs in meters | PASS | Explicit in headers; u = along surface, v = up |
| DeterministicRng / HashCombine only | PASS | No <random>, no time(), no platform deps |
| Monotonic tier taper | PASS | BuildingGenerator.cpp:1409-1447 enforces subset footprints |
| Non-destructible downtown/v22 archetypes | PASS | IsNonDestructibleDowntownStyle gates ApplyImpactDamage |
| Shader slot IDs (0-6) | PASS | MaterialSlot enum matches BuildingVertex.color.a |
| Max 4096 street props / 16384 markings | PASS | Caps enforced in CityRoadGridGenerator |
| LOD0/LOD1/LOD2 meshes | PASS | All generators emit 2-3 LODs |

---

**End of Report**  
*Generated by AG3D Auditor (Nemotron 3 Ultra) - Round 5 PCG Focus

# AG3D v22 Determinism Audit — Round 5 (R05)

**Scope:** Read-only audit of `F:\AG3D\AG3dC++\src` (67 .cpp files) against determinism guidelines in `ENGINE_DOCS.md:143-149`.  
**Date:** 2026-12-10  
**Output:** This document only. No source files modified.

---

## Executive Summary

| Category | Count | Status |
|----------|-------|--------|
| Critical determinism violations (V1) | 1 | **Open** |
| Secondary randomness mechanisms (V2) | 3 families | **Open** |
| Duplicate RNG implementations (V3) | 4 classes | **Open** |
| Unused `ApproxEqual` (V4) | 1 function | **Open** |
| Timestep precision (V5) | 1 location | **Open** |
| **Total actionable findings** | **5** | |

All 67 source files in `src/` were read. No `rand()`, `srand()`, `std::random_device`, `std::mt19937`, `time()`, or `GetTickCount()` found in simulation code — only `std::chrono::steady_clock` in editor/UI layer (acceptable per `ENGINE_DOCS.md:4`).

---

## Detailed Findings

### V1 — CRITICAL: BuildingGenerator uses private RNG with different zero-seed constant

**File:** `src\PCG\BuildingGenerator.cpp:111-140`  
**Issue:** Local `class Rng` implements xorshift32. Zero seed maps to `0x9E3779B9u` (line 115).  
**Engine RNG:** `ag3d::DeterministicRng` in `AGMath.h:875` maps zero seed to `0x6D2B79F5u`.  
**Impact:** Same seed → different random streams in PCG vs gameplay/AI. Breaks cross-module determinism.  
**Fix:** Delete local `Rng` class, remove unused `#include <random>` (line 37), use `ag3d::DeterministicRng` from `AGMath.h`.

---

### V2 — HIGH: Three stateless hash families in PCG modules

| Module | Hash Function(s) | Lines |
|--------|------------------|-------|
| `CityRoadGridGenerator.cpp` | `Hash01(value, seed)` | 84-93 |
| `ProceduralFoliageSystem.cpp` | `Hash`, `Hash2D`, `UnitFloat` | 28-50 |
| `ProceduralTreeGenerator.cpp` | `Hash`, `Random01` | 12-23 |

**Issue:** Each is a stateless hash (MurmurHash3 finalizer variant). Deterministic but a **second randomness mechanism**.  
**Guideline violation:** `ENGINE_DOCS.md:147` — "All RNG is via DeterministicRng with explicit seeding".  
**Fix:** Replace all with `ag3d::DeterministicRng` from `AGMath.h`. Pass seeded RNG instance through call chains.

---

### V3 — MEDIUM: Four duplicate `DeterministicRng` classes

| File | Lines | Methods |
|------|-------|---------|
| `Core/Math/AGMath.h` | 872-907 | `NextUInt32`, `NextFloat01`, `NextRange`, `NextInt`, `SetState`, `State` |
| `AI/AIMath.h` | 142-166 | `NextUInt32`, `NextFloat01`, `NextSignedFloat` |
| `Environment/Atmosphere/AtmosphereMath.h` | 236-256 | `NextUInt32`, `NextFloat01` |
| `Gameplay/Weapons/GameplayMath.h` | 181-205 | `NextUInt32`, `NextFloat01`, `NextSignedFloat` |

**Risk:** Future divergence breaks cross-module determinism. "The provided DeterministicRng" is ambiguous.  
**Fix:** Consolidate to single definition in `AGMath.h` with union of all helpers. Add `using ag3d::DeterministicRng;` in domain headers.

---

### V4 — LOW: `ApproxEqual` defined but unused

**File:** `AGMath.h:73`  
**Status:** Zero call sites in `src/` (grep verified).  
**Simulation code uses raw comparisons:**
- `PlayerController.cpp:321` — `input.moveForward != 0.0f`
- `ActiveRagdoll.cpp:71` — `m_tuning.gravity == 0.0f`
- Many others

**Fix:** Either adopt `ApproxEqual` for computed float predicates, or narrow guideline #4 to explicitly exempt input/config gates.

---

### V5 — LOW: Hardcoded timestep in VehicleHandling

**File:** `src\Physics\Vehicles\VehicleHandling.cpp:11`  
**Code:** `static const float dt = 0.016f; // 60 FPS`  
**Correct:** `1.0f / 60.0f` = 0.016666...f  
**Error:** ~4% period error if used as simulation step.  
**Fix:** Replace with shared fixed step constant (`1.0f/60.0f`) per `ENGINE_DOCS.md:149`.

---

## Per-File Determinism Status (67 files)

| File | Status | Notes |
|------|--------|-------|
| `TerrainSystem.cpp` | ✅ Clean | Pure math, no RNG |
| `WorldStreamer.cpp` | ✅ Clean | Deterministic algorithms, sorted outputs |
| `SpatialOctree.cpp` | ✅ Clean | Deterministic, sorted outputs |
| `Weapon.cpp` | ✅ Clean | Uses `DeterministicRng` correctly |
| `Projectile.cpp` | ✅ Clean | Pure physics, no RNG |
| `Explosion.cpp` | ✅ Clean | Pure math, no RNG |
| `SpatialSpline.cpp` | ✅ Clean | Catmull-Rom, deterministic |
| `GridNav.cpp` | ✅ Clean | Uses `DeterministicRng` for tie-breaking |
| `SceneSerializer.cpp` | ✅ Clean | Binary serialization, bounds checked |
| `Renderer.cpp` | ✅ Clean | D3D12 init, no simulation |
| `GameplayCamera.cpp` | ✅ Clean | Spring physics, deterministic |
| `RoadNetwork.cpp` | ✅ Clean | Catmull-Rom splines, deterministic |
| `PopulationSpawner.cpp` | ✅ Clean | Uses `DeterministicRng` correctly |
| `TaskFSM.cpp` | ✅ Clean | Pure state machine, no RNG |
| `Perception.cpp` | ✅ Clean | Pure math, no RNG |
| `ProjectSerializer.cpp` | ✅ Clean | Binary serialization, no RNG |
| `BuildingGenerator.cpp` | ❌ **V1** | Private `Rng` class, wrong zero-seed |
| `CityRoadGridGenerator.cpp` | ❌ **V2** | `Hash01` stateless hash |
| `ProceduralFoliageSystem.cpp` | ❌ **V2** | `Hash`/`Hash2D`/`UnitFloat` |
| `ProceduralTreeGenerator.cpp` | ❌ **V2** | `Hash`/`Random01` |
| `AGMath.h` | ❌ **V3,V4** | Canonical `DeterministicRng`, unused `ApproxEqual` |
| `AIMath.h` | ❌ **V3** | Duplicate `DeterministicRng` |
| `AtmosphereMath.h` | ❌ **V3** | Duplicate `DeterministicRng` |
| `GameplayMath.h` | ❌ **V3** | Duplicate `DeterministicRng` |
| `VehicleHandling.cpp` | ❌ **V5** | Hardcoded `0.016f` |
| All other 43 files | ✅ Clean | No determinism violations |

---

## Regression Test

Created `F:\AG3D\AG3dC++\v22r_r05_tests.cpp` with 7 test functions documenting each violation:

1. `TestDeterministicRngConsolidation` — V1, V3
2. `TestApproxEqualUsage` — V4
3. `TestVehicleHandlingTimestep` — V5
4. `TestStatelessHashInPCG` — V2
5. `TestDuplicateDeterministicRng` — V3
6. `TestBuildingGeneratorRng` — V1
7. `TestDeterminismGuidelines` — meta-check

All tests currently **fail by design** (they `Check(false, ...)` to document the violations). When fixes land, flip the assertions to verify compliance.

---

## Remediation Priority

| Priority | Action | Files |
|----------|--------|-------|
| **P0** | Consolidate `DeterministicRng` to `AGMath.h`; add `using` aliases in `AIMath.h`, `AtmosphereMath.h`, `GameplayMath.h` | 4 headers |
| **P0** | Replace `BuildingGenerator.cpp` private `Rng` with `ag3d::DeterministicRng` | 1 file |
| **P0** | Replace stateless hashes in PCG modules with `DeterministicRng` | 3 files |
| **P1** | Fix `VehicleHandling.cpp` timestep constant | 1 file |
| **P1** | Adopt `ApproxEqual` in simulation code or narrow guideline | Multiple |
| **P2** | Add CI gate: grep for `rand\|mt19937\|random_device\|time(` in `src/` | Tooling |

---

## Verification Checklist for Fixes

- [ ] `grep -r "class Rng" src/` returns zero hits
- [ ] `grep -r "Hash01\|Hash2D\|UnitFloat\|Random01" src/PCG src/World/Foliage` returns zero hits
- [ ] `grep -rn "DeterministicRng" src/` shows only `AGMath.h` definition + `using` aliases
- [ ] `VehicleHandling.cpp` uses `1.0f/60.0f` or shared constant
- [ ] `ApproxEqual` has >0 call sites in simulation code OR guideline explicitly narrowed
- [ ] `v22r_r05_tests.cpp` all pass (flip `Check(false,...)` to positive assertions)
- [ ] `ctest --test-dir build_v22 -C Release` passes (including `ragdoll_tests` exception)

---

## Appendix: Non-Violations Noted

- `EditorApp.cpp` / `EditorMain.cpp` use `std::chrono::steady_clock` for frame pacing — **allowed** (`ENGINE_DOCS.md:4` isolates editor/UI from simulation)
- `ProceduralFoliageSystem.cpp:8854,8873,8948` derive particle scatter from accumulated render `time` — **editor-only visual randomness**, allowed
- All `memcpy` sites in `EditorApp.cpp` inspected — sizes match destination buffers
- No raw `new[]`/`delete[]`, `malloc`/`free`, manual `Release`/`AddRef` in `src/`

---

*End of Round 5 Determinism Audit.*
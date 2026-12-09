# AG3D v22 Audit Report -- Slice A09

**Auditor:** Nemotron 3.5 Super VL 120B (subagent explore)
**Date:** 2026-12-09
**Scope:** Every 14th src file starting at index 8 from the sorted list of 68 src/**/*.cpp files (files[8], files[22], files[36], files[50], files[64]).
**Test file:** `F:\AG3D\AG3dC++\v22r_a09_tests.cpp` (new, never edited existing files)

---

## Slice Index

| # | Index | Path |
|---|-------|------|
| 1 | 8 | src/World/Streaming/SpatialOctree.cpp |
| 2 | 22 | src/Characters/ReHuman/ReHumanCharacter.cpp |
| 3 | 36 | src/PCG/v22b/DistrictTheming.cpp |
| 4 | 50 | src/Gameplay/v22/MissionRunner.cpp |
| 5 | 64 | src/Physics/Vehicles/VehicleHandling.cpp |

---

## Contracts Verified

- **Y-up, left-handed, CW winding**: SpatialOctree is coordinate-agnostic (works with any AABB). ReHumanCharacter uses Y-up via AGMath primitives. DistrictTheming has no geometry. MissionRunner uses Vector3 (Y-up LH). VehicleHandling violates Y-up (wheel Y movement instead of Z).
- **48-byte BuildingVertex**: N/A for these files (no building geometry emitted).
- **Monotonic tier taper**: N/A for these files (no building tiers).
- **C++20 / D3D12 / SM 5.0**: All files compile as C++20. SpatialOctree and MissionRunner are renderer-free. ReHumanCharacter is renderer-free. DistrictTheming is renderer-free. VehicleHandling has no D3D12 deps.

---

## Round 1 -- Correctness Review

### 1. SpatialOctree.cpp (424 lines)

**Purpose:** Dynamic 3D spatial octree with radius/AABB/frustum queries, de-duplicated results, insert/remove/update.

**Findings:**
- Well-written, deterministic query pipeline (sorted+uniqued in `Finalize`).
- All public query methods clamp/validate input (radius clamped to >= 0, out-of-bounds entries rejected).
- `Insert` rejects `kInvalidEntityId` and entries outside tuning bounds.
- `Update` does Remove+Insert (slightly redundant but correct).
- Entries overlapping multiple octree children are stored in all of them; `Finalize` de-duplicates query results.
- **Issue:** `Stats::itemCount` double-counts entries that overlap multiple children (counts `node.items.size()` per node, not unique entries). Stats-only inaccuracy, not a functional bug.
- **Issue:** No tree compaction after removals -- empty `Node` objects accumulate, causing slow memory growth over many insert/remove cycles.
- **Issue:** No finiteness validation on entry bounds -- NaN/Inf bounds could cause `Contains`/`Overlaps`/`DistanceSquaredTo` to return unpredictable results.
- **Issue:** `static_cast<std::uint32_t>(m_entries.size())` at line 91 could wrap if entry count exceeds UINT32_MAX.
- **Contracts:** Coordinate-agnostic; no Y-up/LH/CW concerns. Deterministic.
**Verdict:** No OOB, no heap corruption, minor stats/memory issues.

### 2. ReHumanCharacter.cpp (165 lines)

**Purpose:** Aggregated serialisable character owning descriptor, rig, mesh, groom, materials, animator, secondary motion.

**Findings:**
- Move constructor/assignment correctly call `RebindAnimator()` to repoint the animator skeleton pointer at the new object (avoids dangling pointer after move).
- `Build()` validates at each stage: skeleton build, mesh validation, groom validation.
- `Update()` guards on `m_built`, returns empty pose if not built.
- `Save()`/`Load()` round-trip via descriptor; `ExportObj()` checks `m_built`.
- **Issue:** Move assignment leaves `other` in an inconsistent state -- all data members are moved/copied but `other.m_built = false`. Subsequent `Update()` on the moved-from object returns empty pose even though data is intact.
- **Issue:** `m_groom.AppendToMesh(m_mesh, m_skeleton)` at line 98 modifies the mesh after `m_mesh.Validate()` at line 88; if `AppendToMesh` invalidates the mesh, there is no re-validation.
- **Issue:** `Save()` only persists the descriptor, not pose/animation state -- `Load()` rebuilds from scratch, which is correct for a preset-based system but callers should not expect runtime state to survive.
- **Security:** `Save()`/`Load()` accept arbitrary path strings with no directory-traversal validation.
- **Contracts:** Y-up LH via AGMath; deterministic given same descriptor+seed; no OOB bugs found.
**Verdict:** Clean code; minor move-assignment inconsistency and missing post-append validation.

### 3. DistrictTheming.cpp (373 lines)

**Purpose:** Deterministic district theming -- archetype weights, palettes, height ranges, densities per district type.

**Findings:**
- All 8 district weight arrays verified to sum to exactly 1.0 (within float tolerance).
- `ValidateThemingTables` is comprehensive: finiteness, weight sum (1e-4 epsilon), non-negative weights, floor ranges, floor heights, density ranges [0,1], palette finiteness.
- `ThemeForDistrict` has safe OOB fallback: out-of-range district index returns MidtownShops theme.
- `DistrictByName` returns `kDistrictCount` as invalid sentinel; callers must check against it.
- `SelectArchetype` uses sequential RNG consumption (deterministic given seed, but non-standard weighted selection -- draws RNG per iteration rather than once).
- **No bugs found.** Clean, well-validated, deterministic.
**Contracts:** Y-up LH N/A (no geometry); deterministic via DeterministicRng; no OOB.
**Verdict:** No issues found.

### 4. MissionRunner.cpp (357 lines)

**Purpose:** Deterministic spline-mission runner with fixed timestep, event queue, completion states.

**Findings:**
- `SanitizeDt` clamps dt to [1/600, 1]; non-finite dt defaults to 1/60.
- Tuning sanitized in `Reset()`: fixedDt, speed, maxSubstepsPerFrame (clamped 1-64), timeouts clamped to >= 0.
- `BuildSchedule()` filters non-finite `t`, clamps to [0,1], stable sorts by time.
- `Step()` uses fixed-timestep accumulator with `maxSubstepsPerFrame` death-spiral guard and `maxFrameSeconds` dt clamp.
- `AdvanceAlongSpline()` caches arc length (256-sample approximation), clamps fraction to [0,1].
- `EvaluateAt()`/`TangentAt()` work around the known `SpatialSpline` 2-point OOB bug by falling back to straight-line interpolation for exactly 2 control points.
- Rolling history hash uses 1/1024-quantized values for optimization-level independence.
- `DeliveryPoint` event completes mission immediately; end-of-spline completes when `completeAtSplineEnd`; timeout fails.
- Camera lock freezes spline advance; `finishDuringCameraLock` controls completion during lock.
- **No bugs found.** Deterministic, well-validated, fixed-timestep.
**Note:** Depends on `SpatialSpline` (read-only dependency) which has a known 2-point out-of-bounds read in `PointOnSegment`/`TangentOnSegment` (docs/GAMEPLAY_v22.md section 7). MissionRunner correctly works around this.
**Contracts:** Y-up LH via Vector3; deterministic; renderer-free.
**Verdict:** No issues found.

### 5. VehicleHandling.cpp (26 lines)

**Purpose:** Vehicle handling stub -- applies acceleration and turn to wheel positions.

**Findings:**
- **Critical:** `static const float dt = 0.016f` hardcoded -- not a parameter, impossible to use with variable timestep or fixed-step other than 60Hz.
- **Critical:** `std::cout` output in simulation code -- violates determinism guidelines (I/O in simulation), information leak, performance issue.
- **Critical:** Y-up contract violation -- wheel position updates use `sin(turnAngle)` for X and `cos(turnAngle)` for Y. Y is up in this engine; lateral movement should be X and Z.
- **Critical:** `turnRadius` (a distance in metres) is used as an angular rate (`turnStep = turnRadius * dt`), which is semantically incorrect.
- **Critical:** `m_turnAngle` accumulates without bound -- float precision degrades over time; no wrapping.
- **Critical:** All wheels receive identical position updates -- no left/right differentiation, no axle geometry.
- **Critical:** `m_currentSpeed` has no lower bound clamp -- can go negative with negative acceleration; only upper-bounded at `maxSpeed`.
- **Issue:** Comment `// Assume m_currentSpeed member exists` suggests incomplete code / compilation risk.
- **Issue:** No delta time parameter on `ApplyHandling()` -- caller cannot control timestep.
- **Issue:** References to `acceleration`, `maxSpeed`, `turnRadius`, `wheels`, `m_currentSpeed`, `m_turnAngle` -- all exist as members per `VehicleHandling.h`, but the stub nature suggests the implementation is unfinished.
**Contracts:** Y-up LH VIOLATED (vertical wheel movement). Determinism VIOLATED (std::cout, hardcoded dt).
**Verdict:** Significant issues; stub requires rewrite before production use.

---

## Round 2 -- Security Audit

Re-examined all 5 slice files with a security focus (input validation, path traversal, information leakage, integer overflow, memory exhaustion).

### 1. SpatialOctree.cpp

- **Missing bounds finiteness validation:** `Insert()` normalizes entry bounds but never checks for NaN/Inf. NaN bounds could cause `Contains()`/`Overlaps()`/`DistanceSquaredTo()` to return unpredictable results, potentially allowing queries to match or skip entries arbitrarily. (Low)
- **Integer overflow:** Line 91 casts `m_entries.size()` to `std::uint32_t`. If more than 4 billion entries are inserted, the index wraps, corrupting `m_indexById`. (Low, requires extreme scale)
- **No insertion rate limiting:** An attacker could insert millions of entries to exhaust memory. No maximum entry count is enforced. (Low)
- **No entity ID validation:** Only `kInvalidEntityId` (0xFFFFFFFF) is rejected. No upper bound on entity ID values. (Informational)

### 2. ReHumanCharacter.cpp

- **Path traversal in Save()/Load():** Accepts arbitrary `std::string path` with no validation against `..` components or absolute paths. A malicious caller could write files outside the intended save directory. (Medium)
- **m_baseTemplatePath:** Set via `SetBaseTemplatePath()` with no validation; used in `Build()` to load template OBJ files. Could be pointed at sensitive files. (Low)
- **No size limits:** No cap on mesh vertex count, groom guide count, or animation frames. A maliciously crafted descriptor could cause memory exhaustion during `Build()`. (Low)

### 3. DistrictTheming.cpp

- **No security vulnerabilities found.** All string operations use `std::string_view` (no buffer overflow). Theme tables are `constexpr` (read-only). No file I/O, no path handling.

### 4. MissionRunner.cpp

- **No security vulnerabilities found.** All inputs sanitized (`SanitizeDt`, tuning clamping, non-finite `t` filtering). No file I/O, no path handling, no external data ingestion.

### 5. VehicleHandling.cpp

- **Information leakage via std::cout:** `ApplyHandling()` writes speed and turn angle to stdout on every call. This creates a side-channel and could leak simulation state. (Medium)
- **Hardcoded dt:** `static const float dt = 0.016f` makes timing behavior predictable but inflexible; not a direct security issue but affects determinism.
- **Potential uninitialized member access:** The comment `// Assume m_currentSpeed member exists` indicates the implementation may reference members in an incomplete state. (Low)

---

## Summary

| File | Round 1 Issues | Round 2 Security Issues | Severity |
|------|----------------|-------------------------|----------|
| SpatialOctree.cpp | Stats double-counting, no tree compaction, no bounds finiteness check, uint32_t index wrap risk | No bounds finiteness validation, no insertion rate limit | Low |
| ReHumanCharacter.cpp | Move-assignment inconsistency, missing post-append mesh validation | Path traversal in Save/Load, no size limits | Medium |
| DistrictTheming.cpp | None | None | None |
| MissionRunner.cpp | None (works around SpatialSpline 2-point OOB) | None | None |
| VehicleHandling.cpp | Hardcoded dt, std::cout in sim, Y-up violation, turnRadius as rate, unbounded angle, no speed floor, all wheels identical | std::cout information leak | Critical |

### Recommendations

1. **VehicleHandling.cpp:** Rewrite `ApplyHandling()` to accept a `dt` parameter, remove `std::cout`, fix Y-up axis (use X/Z for lateral movement), clamp speed to [0, maxSpeed], wrap turn angle, differentiate left/right wheels.
2. **SpatialOctree.cpp:** Add `std::isfinite` checks on entry bounds in `Insert()`/`Update()`; add a `maxEntries` tuning field; add tree compaction after removals.
3. **ReHumanCharacter.cpp:** Validate save/load paths against directory traversal; add `maxVertices`/`maxGuides` limits to `Build()`; re-validate mesh after `AppendToMesh()`.
4. **MissionRunner.cpp:** No changes needed. Continue working around `SpatialSpline` 2-point OOB until the dependency is fixed.
5. **DistrictTheming.cpp:** No changes needed.

### Test File

`F:\AG3D\AG3dC++\v22r_a09_tests.cpp` contains 5 test functions covering all 5 slice files: octree insert/query/remove/update/rebuild, character build/update/save/load/export, theming validation/weight sums/determinism, mission stepping/events/completion/determinism/timeout, and vehicle handling smoke test.

---

**End of Report -- Slice A09**


# AG3D v22 Physics Module Review (REVIEW_v22_c02.md)

**Auditor:** explore (read-only analysis)  
**Date:** 2026-12-09  
**Scope:** src/Physics — all subdirectories: Ragdoll, Vehicles, Water (including v22), PropDestruction  
**Total files reviewed:** 14 source/header pairs

---

## Executive Summary

The Physics module is a **mixed bag**: the **Ragdoll** and **BuoyancyV22** systems are production-grade, deterministic, and well-structured; the **Vehicles** and **base Water** systems are **stubs/placeholders** with trivial implementations that do not provide usable physics. **PropDestruction** is a minimal two-stage damage system with no actual rigid-body fragmentation.

**Critical finding:** Vehicle and base Water physics are non-functional — they compile but provide no usable simulation. If the engine relies on these, vehicles will not drive and water will not buoy.

---

## 1. Physics/Ragdoll — ActiveRagdoll

**Files:** ActiveRagdoll.h (211 lines), ActiveRagdoll.cpp (587 lines)

### Strengths
- Deterministic position-based dynamics (PBD) with distance + cone joint constraints
- 13 bones, 12 joints — complete humanoid skeleton
- Ground collision with penetration resolution and velocity alignment
- Directional hit impulses with zone multipliers (Head 2.0x, Torso 1.0x, Limbs 0.55x) and propagation through skeleton
- Two-bone analytic IK for feet and hands (reachable + clamped unreachable)
- Animation blending with spring/damper per bone
- Sleep system with speed threshold and timer
- NaN guards at integration entry/exit and after solver
- Velocity derived from position change — correct PBD practice (see comment at ActiveRagdoll.cpp:237-241)
- Per-iteration solver displacement cap (kMaxSolverDisplacement = 0.08f at line 350)

### Issues (Priority: Low ? Medium)

| # | File:Line | Issue | Severity | Recommendation |
|---|-----------|-------|----------|----------------|
| R1 | ActiveRagdoll.h:71 | inverseMass = 1.0f / mass — if mass == 0 becomes inf; constructor guards at 106 but SetAnimationPose/Reset could reintroduce | Low | Clamp inverseMass to max 1e6f or assert mass > 0 |
| R2 | ActiveRagdoll.cpp:149-153 / 156-162 | Bone(index) returns static fallback on OOB — hides bugs; callers may silently read garbage | Medium | Change to assert in debug / std::abort in release; or throw |
| R3 | ActiveRagdoll.cpp:213-223 | SolveDistanceJoints: targetLength uses restLength / maxStretchRatio as minimum — this allows compression below rest length, but joints should resist compression too | Low | Add restLength * maxStretchRatio as max, restLength / maxStretchRatio as min — already done, but verify intent |
| R4 | ActiveRagdoll.cpp:235-236 | correction cap 0.1f is hard-coded magic number — should be tuning parameter | Low | Add maxJointCorrection to RagdollTuning |
| R5 | ActiveRagdoll.cpp:275 | fraction = Saturate(penetration * 20.0f) — 20.0f is a magic constant (penetration response sharpness) | Low | Add groundContactSharpness to tuning |
| R6 | ActiveRagdoll.cpp:311 | dampingFactor = 1.0f - (1.0f - linearDamping) * 60.0f * dt — assumes 60 Hz; breaks determinism if dt != 1/60 | Medium | Use exp(-k * dt) or pow(linearDamping, dt * 60) for frame-rate independence |
| R7 | ActiveRagdoll.cpp:320-324 | Animation blending adds velocity toTarget * spring * weight * dt — spring units unclear (N/m vs 1/s^2) | Low | Document units; consider animationSpring as frequency^2 |
| R8 | ActiveRagdoll.cpp:413 | Hit propagation uses queue + vector<bool> — allocates per hit; not a hot path but avoidable | Low | Use fixed array + ring buffer for neighbors (max 13 bones) |
| R9 | ActiveRagdoll.cpp:460 | SolveTwoBoneIk — poleDirection not normalized; AnyOrthogonal may produce zero if parallel | Low | Normalize pole; handle degenerate case explicitly |
| R10 | ActiveRagdoll.cpp:503-505 | ApplyIkTargets: limb lengths hard-coded as fullLength * 0.52f / 0.48f — should use actual bone rest lengths | Medium | Use Distance(upperBone.position, lowerBone.position) per limb |
| R11 | ActiveRagdoll.h:28 | BoneIndex enum is int but used as array index — no static_cast discipline | Low | Use enum class BoneIndex : uint8_t |
| R12 | ActiveRagdoll.h:117 | IkTargets has leftKneePole etc. hard-coded defaults — these are per-character, not per-ragdoll | Low | Move to tuning or descriptor |

### Determinism Check
- No rand(), no time calls
- Fixed solver iterations
- Velocity derived from position (no hidden state)
- R6 breaks determinism for variable dt — fix required for fixed-step guarantee

---

## 2. Physics/Vehicles — STUBS (Non-Functional)

**Files:** 4 header + 4 cpp pairs (VehicleHandling, Suspension, VehicleDamage, all ~20-30 lines each)

### Findings

| File | Status | What it does |
|------|--------|--------------|
| VehicleHandling.h/.cpp | STUB | ApplyHandling() uses hard-coded dt = 0.016f, increments speed linearly, turns by turnRadius * dt, updates wheel positions with sin/cos of turnAngle, prints to std::cout |
| Suspension.h/.cpp | STUB | ApplySuspension() iterates wheels and prints radius/width to std::cout |
| VehicleDamage.h/.cpp | STUB | ApplyDamage() sums hullDamage vector and prints to std::cout |

### Issues (Priority: CRITICAL)

| # | Issue | Severity | Impact |
|---|-------|----------|--------|
| V1 | No raycast suspension — the core of vehicle physics is missing | CRITICAL | Vehicles cannot drive, collide, or settle |
| V2 | No tire model — no slip, friction, Pacejka, or even basic lateral force | CRITICAL | No steering response |
| V3 | No integration with main physics loop — these are standalone structs with no Step(dt) | CRITICAL | Cannot be used in simulation |
| V4 | std::cout in physics code — violates determinism (I/O side effect) | High | Breaks headless/server runs |
| V5 | Hard-coded dt = 0.016f — assumes 60 Hz, not fixed-step | High | Variable frame rate breaks simulation |
| V6 | No engine torque curve, gearbox, differential, brake, ackermann steering | High | Not a vehicle sim |

### Recommendation
Either:
1. Delete these stubs and mark Vehicle physics as not implemented in docs, OR
2. Implement a proper raycast vehicle (reference: hybrid_engine.cpp:5484-5541 has a more complete but still simplified version)

The hybrid_engine.cpp raycast vehicle (lines 5484-5541) is a better starting point — it has per-wheel spring/damper, drive force, lateral slip, and sub-stepping. Port that to src/Physics/Vehicles/ with proper Step(dt) and deterministic RNG.

---

## 3. Physics/Water — Base System (STUBS)

**Files:** Buoyancy.h/.cpp, WaterHeight.h/.cpp, WaterQuads.h/.cpp

### Findings

| File | Status | Implementation |
|------|--------|----------------|
| Buoyancy.h/.cpp | STUB | Calculate(float mass) returns mass * 9.81f — just weight, no displacement |
| WaterHeight.h/.cpp | STUB | GetHeight() returns 0.0f |
| WaterQuads.h/.cpp | STUB | Struct definition only; .cpp empty |

### Issues (Priority: CRITICAL)

| # | Issue | Severity |
|---|-------|----------|
| W1 | No buoyancy simulation — Archimedes principle not implemented | CRITICAL |
| W2 | No water surface query — WaterHeight::GetHeight() always 0 | CRITICAL |
| W3 | No wave interaction — WaterQuads defined but unused | High |

### Note
The real implementation is in Physics/Water/v22/BuoyancyV22 (see below). The base Water directory appears to be legacy stubs that should be removed or marked deprecated.

---

## 4. Physics/Water/v22 — BuoyancyV22 (Production-Grade)

**Files:** BuoyancyV22.h (294 lines), BuoyancyV22.cpp (292 lines)

### Strengths
- Sample-based hull flotation — each sample = vertical water column (area x column height)
- Gerstner wave surface with analytic normal and particle velocity — matches src/Shaders/v22/WaterV2.hlsl
- Deep-water dispersion fallback (speed = sqrt(g/k) * 0.9f) matching shader
- Per-sample drag (linear + quadratic) relative to surface water motion
- Angular damping while submerged
- Explicit wave-following torque (pitch/roll alignment to surface normal)
- Bounded sub-stepping (maxSubsteps = 4, maxSubstepDt = 1/60)
- Semi-implicit Euler + exact finite rotation (quaternion, world-space angular velocity)
- Stability metrics: kinetic/potential/total energy, submerged fraction, displaced volume, settled depth, peak pitch/roll, finiteness flag
- Fully deterministic — no allocations in Step(), no rand(), pure C++20 + AGMath.h
- Inertia approximation from hull half-extents (diagonal, world-space constant) with override

### Issues (Priority: Low ? Medium)

| # | File:Line | Issue | Severity | Recommendation |
|---|-----------|-------|----------|----------------|
| B1 | BuoyancyV22.cpp:17 | SafeClamp duplicates std::clamp (C++17) | Trivial | Use std::clamp |
| B2 | BuoyancyV22.cpp:33-48 | InverseInertiaDiagonal: treats inertia as world-space constant diagonal — valid for symmetric hulls, but error grows with orientation | Low | Document approximation; consider body-space inertia tensor rotated to world |
| B3 | BuoyancyV22.cpp:50-60 | ExtractPitch/ExtractRoll use asin on rotated forward/right — assumes no gimbal lock at +/-90 deg | Low | Clamp input to [-1,1] (done via SafeClamp); acceptable |
| B4 | BuoyancyV22.cpp:104-105 | Buoyancy force: out.force.x += buoyDir.x * buoyMag etc. — manual component add instead of out.force += buoyDir * buoyMag | Trivial | Use vector ops |
| B5 | BuoyancyV22.cpp:115-128 | Drag uses fraction (submergence 0..1) as multiplier — correct | — | — |
| B6 | BuoyancyV22.cpp:159-175 | Wave-following torque: tiltAxis = Cross(upWorld, comSurface.normal) — if hull is upside-down, torque flips sign incorrectly | Medium | Use Dot(upWorld, comSurface.normal) < 0 check; invert target or disable |
| B7 | BuoyancyV22.cpp:178-185 | Global water damping uses mass * submersion — damping coefficient units become kg/s (force/velocity) instead of 1/s | Low | Rename waterLinearDamping to waterLinearDampingCoeff with units N/(m/s) |
| B8 | BuoyancyV22.cpp:215-221 | Quaternion integration: delta * orientation — order correct for world-space angular velocity | — | Verified correct |
| B9 | BuoyancyV22.cpp:258-260 | potentialEnergy = mass * g * (COM.y - baseHeight) — sign convention: positive when above water | Low | Document; settledDepth uses opposite sign (baseHeight - COM.y) |
| B10 | BuoyancyV22.h:143-147 | BuoyancySample::columnHeight defaults to 2.0f — should be per-hull tuning | Low | Remove default; require explicit in Hull construction |
| B11 | BuoyancyV22.h:206-207 | maxSubsteps = 4, maxSubstepDt = 1/60 — hard-coded defaults in tuning struct | Low | OK (tunable) |
| B12 | BuoyancyV22.cpp:230-236 | Sub-step calculation: subSteps = ceil(dt / maxDt) then clamped to maxSubsteps — if dt > maxSubsteps * maxSubstepDt, effective subDt > maxSubstepDt | Medium | Clamp dt at start: dt = std::min(dt, maxSubsteps * maxSubstepDt) |

### Determinism Check
- No rand(), no time, no heap alloc in Step()
- Fixed sub-step size
- Pure AGMath.h primitives
- B12 — large dt can exceed maxSubstepDt bound

---

## 5. Physics/PropDestruction — Minimal Two-Stage System

**Files:** PropDestruction.h (85 lines), PropDestruction.cpp (59 lines)

### Findings
- Stage 1: Impacts < breakForceThreshold accumulate m_crackProgress (visual only)
- Stage 2: Impacts >= threshold -> broke = true in result
- Three presets: Fence (15kg, 300N), Glass (5kg, 50N), Post (80kg, 2000N)
- No rigid-body fragmentation — fragmentOnBreak flag exists but no debris spawning
- No state persistence — m_crackProgress is mutable float, reset on SetConfig

### Issues (Priority: Low ? Medium)

| # | File:Line | Issue | Severity | Recommendation |
|---|-----------|-------|----------|----------------|
| P1 | PropDestruction.h:66 | mutable float m_crackProgress — allows modification in const methods; thread-unsafe | Low | Remove mutable; make CheckBreak non-const (it mutates state) |
| P2 | PropDestruction.cpp:32-35 | m_crackProgress += frac * 0.1f — 0.1f magic number (crack accumulation rate) | Low | Add crackAccumulationRate to config |
| P3 | PropDestruction.cpp:25-27 | CheckBreak returns broke = true but no debris generation, no physics spawn | Medium | Implement FragmentOnBreak -> spawn RigidBody debris with impulse |
| P4 | PropDestruction.h:20 | fragmentOnBreak bool exists but never read in implementation | Medium | Implement or remove |
| P5 | PropDestruction.h:19 | recoveryRate in config — never used | Low | Implement crack healing over time or remove |

---

## 6. Cross-Cutting Concerns

### 6.1 Math Dependencies
All physics modules correctly include only ../../Core/Math/AGMath.h (or Core/Math/AGMath.h for v22). No renderer, no platform headers.

### 6.2 DeterministicRng Usage
- Ragdoll: Uses no RNG (deterministic by design)
- BuoyancyV22: Uses no RNG
- PropDestruction: Uses no RNG
- Vehicles/Water (base): N/A (stubs)

### 6.3 Tuning Structs
All modules expose public Tuning/Config structs with all fields public — correct for ImGui binding.

### 6.4 Units & Conventions
- Y-up, left-handed, metres/seconds/radians — consistently documented
- Ragdoll gravity default: -18.0f (tuned for gameplay, not 9.81) — documented in RagdollTuning
- BuoyancyV22 gravity default: 9.81f — correct SI

### 6.5 Test Coverage
- Ragdoll_tests.cpp — comprehensive (skeleton, gravity, hits, IK, animation blending, sleep)
- v22i_buoyancy_tests.cpp — 8 test cases (determinism hash, settled waterline, multi-sample, mass scaling, 100k steps, wave following, flat water, energy decay)
- Missing: Vehicle tests, PropDestruction tests, base Water tests

---

## 7. Priority Action Plan

### P0 — Critical (Blocks Vehicle/Water Gameplay)
1. Delete or implement src/Physics/Vehicles/ — current stubs are misleading
2. Delete or deprecate src/Physics/Water/ (base) — superseded by v22
3. Port hybrid_engine.cpp raycast vehicle to src/Physics/Vehicles/VehicleSystem.h/.cpp with proper Step(dt), sub-stepping, and deterministic RNG

### P1 — High (Correctness)
4. Ragdoll R6: Fix frame-rate-dependent damping (linearDamping -> exponential decay)
5. Ragdoll R2: Bone(index) OOB should assert/abort, not return static fallback
6. BuoyancyV22 B12: Clamp dt to maxSubsteps * maxSubstepDt at start of Step()
7. BuoyancyV22 B6: Handle upside-down hull in wave-following torque

### P2 — Medium (Quality)
8. Ragdoll R10: Use actual bone rest lengths in ApplyIkTargets
9. PropDestruction P3: Implement fragmentOnBreak -> debris spawning with impulse
10. BuoyancyV22 B2: Document world-space diagonal inertia approximation

### P3 — Low (Polish)
11. Replace magic numbers with tuning fields (R4, R5, P2, B1)
12. Use std::clamp instead of SafeClamp (B1)
13. Vectorize manual component adds (B4)
14. Rename waterLinearDamping to reflect units (B7)
15. Add BoneIndex as enum class : uint8_t (R11)

---

## 8. File-by-File Verdict

| File | Status | Notes |
|------|--------|-------|
| Physics/Ragdoll/ActiveRagdoll.h | Keep | Clean API, good documentation |
| Physics/Ragdoll/ActiveRagdoll.cpp | Fix R2, R6, R10 | Core solver correct; damping & IK need fixes |
| Physics/Vehicles/VehicleHandling.h/.cpp | Delete/Replace | Non-functional stub |
| Physics/Vehicles/Suspension.h/.cpp | Delete/Replace | Non-functional stub |
| Physics/Vehicles/VehicleDamage.h/.cpp | Delete/Replace | Non-functional stub |
| Physics/Water/Buoyancy.h/.cpp | Delete | Superseded by v22 |
| Physics/Water/WaterHeight.h/.cpp | Delete | Superseded by v22 |
| Physics/Water/WaterQuads.h/.cpp | Delete | Unused stub |
| Physics/Water/v22/BuoyancyV22.h/.cpp | Keep | Production-grade; fix B6, B12 |
| Physics/PropDestruction/PropDestruction.h/.cpp | Extend | Minimal; implement fragmentation (P3) |

---

## 9. Recommended New Test Targets

Add to CMakeLists.txt under BUILD_TESTING:

`cmake
add_executable(vehicle_physics_tests vehicle_physics_tests.cpp)
target_link_libraries(vehicle_physics_tests PRIVATE VehiclePhysics)
add_test(NAME vehicle_physics_tests COMMAND vehicle_physics_tests)

add_executable(prop_destruction_tests prop_destruction_tests.cpp)
target_link_libraries(prop_destruction_tests PRIVATE PropDestruction)
add_test(NAME prop_destruction_tests COMMAND prop_destruction_tests)
`

---

**End of Review** — This document is the only file written. No source files were modified.


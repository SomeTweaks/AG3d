# AG3D v22 Physics Round 2 Audit

**Scope**: F:\AG3D\AG3dC++\src\Physics (all files) — read-only audit. No source modified. This document is the only file written.

**Date**: 2026-12-09
**Files audited**: 9 headers + 9 implementations across Ragdoll/, Vehicles/, Water/, Water/v22/, PropDestruction/

---

## Executive Summary

| Module | Energy Stability | NaN Guards | Determinism | Substep Bounds | Overall |
|--------|------------------|------------|-------------|----------------|---------|
| ActiveRagdoll | Conditional (fixed per-frame displacement caps, but over-constrained solver remains) | 3x (pre/integration/post-solver) | Pure PBD, no RNG | Fixed dt clamp (0.05s), no adaptive sub-stepping | **C** |
| VehicleHandling | Placeholder only (no energy model) | None | Hard-coded dt=0.016f | None | **F** |
| Suspension | Placeholder only | None | No step function | None | **F** |
| VehicleDamage | Placeholder only | None | No step function | None | **F** |
| Buoyancy (legacy) | Trivial mass*9.81 | None | No time evolution | None | **F** |
| WaterQuads/WaterHeight | Stubs | None | None | None | **F** |
| BuoyancyV22 | Excellent (metrics tracked, decay verified) | IsFinite in UpdateMetrics | FNV-1a golden hash pinned | Bounded sub-steps (maxSubsteps, maxSubstepDt) | **A** |
| PropDestruction | No simulation step | None | Mutable state in const method | None | **F** |

**Critical finding**: 6 of 9 Physics modules are **non-functional stubs** with no simulation step, no energy model, no NaN guards, and hard-coded timestep violations. Only ActiveRagdoll and BuoyancyV22 are production-ready.

---

## Round 2: Module-by-Module Deep Dive

### 1. src/Physics/Ragdoll/ActiveRagdoll — **Grade: C**

#### Energy Stability
- **Fixed per-frame solver displacement cap** (kMaxSolverDisplacement = 0.08f, line 350) prevents the 1/dt velocity amplification identified in v21.
- **Joint correction cap** (maxCorrection = 0.1f, line 230) limits individual joint energy injection.
- **Ground contact aligns previousPosition.y** (line 280) so ground push does not become velocity next frame.
- **Remaining issue**: Distance joints + cone limits + ground contact form an **over-constrained system** when the skeleton collapses. The solver iterates 12x (default) with sequential projection — more iterations **increase** runaway (v21 investigation showed 32 iterations made it worse). This is a known PBD limitation; proper fix requires:
  - Mass-weighted cone/ground projections (currently cone limits move child only)
  - Substepped constraint solving (solve ground → distance → cone in sub-steps)
  - Constraint-derived velocity clamping (not positional clamping)
  - Documented as **out of scope** for v22 in TESTS_v22.md:85-90.

#### NaN Guards
- **Three checkpoints** (lines 298-309, 334-340, 361-367): pre-integration, post-integration, post-solver.
- On NaN: resets positions to previousPosition, zeros velocity, resets timers. **Correct**.
- Missing: IsFinite check on velocity (only position checked). Add std::isfinite(bone.velocity.x) && ....

#### Determinism
- Pure position-based dynamics, no RNG in simulation.
- DeterministicRng only used externally (spawner/tests). **Compliant**.
- Float comparisons use direct == in some places (e.g., line 71: gravity == 0.0f); guideline ENGINE_DOCS.md:148 recommends ApproxEqual — **minor violation V4**.

#### Substep Bounds
- dt clamped to [0, 0.05f] (line 286) — 20 Hz minimum.
- No adaptive sub-stepping; large dt (e.g., 0.05s) with 12 iterations can still explode.
- **Recommendation**: Add maxSubsteps tuning (like BuoyancyV22) and split dt if dt > maxSubstepDt.

#### Specific Line Issues
| Line | Issue | Severity |
|------|-------|----------|
| 71 | gravity == 0.0f exact float compare | Minor |
| 230 | maxCorrection = 0.1f magic number, not tunable | Minor |
| 286 | dt clamp hard-coded, not in RagdollTuning | Minor |
| 350 | kMaxSolverDisplacement = 0.08f magic number, not tunable | Minor |
| 374 | Ground snap threshold 1.0e-3f magic number | Minor |
| 377 | Velocity threshold 0.5f for ground snap — arbitrary | Minor |
| 402 | Normalize(direction, {0,0,1}) fallback Z-axis — may bias hits | Minor |
| 431 | Propagation uses powf per neighbor per depth — expensive, deterministic but slow | Perf |

### 2. src/Physics/Vehicles/VehicleHandling — **Grade: F (Non-functional Stub)**

#### Code Analysis (VehicleHandling.cpp:1-24)
`cpp
void VehicleHandling::ApplyHandling() {
    static const float dt = 0.016f; // 60 FPS  // VIOLATION: hard-coded dt
    m_currentSpeed += acceleration * dt;
    if (m_currentSpeed > maxSpeed) m_currentSpeed = maxSpeed;
    float turnStep = turnRadius * dt;  // NONSENSE: turnRadius is meters, not rad/s
    m_turnAngle += turnStep;
    for (auto &wheel : wheels) {
        wheel.position.x += std::sin(m_turnAngle) * turnStep;
        wheel.position.y += std::cos(m_turnAngle) * turnStep;  // Y is UP, not forward
    }
    std::cout << " debug\; // DEBUG OUTPUT IN SIMULATION
}
`

#### Violations
| Contract | Violation |
|----------|-----------|
| Fixed timestep (ENGINE_DOCS.md:149) | Hard-coded 0.016f instead of 1.0f/60.0f (4% error) |
| No rand()/time in simulation | N/A (no simulation) |
| Energy stability | No mass, no forces, no integration — kinematic toy |
| NaN guards | None |
| Substep bounds | None |
| Units (m, s, rad) | turnRadius * dt -> meters, added to angle (rad) — dimensional nonsense |
| Coordinate system (Y-up) | Wheel position updated in X/Y plane — Y is UP, forward is Z |

#### Required Rewrite
This file must be replaced with a proper rigid-body vehicle simulation (raycast suspension, Pacejka tire model, differential, etc.). Current code is **not physics**.

### 3. src/Physics/Vehicles/Suspension — **Grade: F (Non-functional Stub)**

#### Code Analysis (Suspension.cpp:1-12)
`cpp
void Suspension::ApplySuspension() {
    for (auto &w : wheels) {
        std::cout << " Wheel radius=\ << w.radius << " width=\ << w.width << \\\n\;
    }
}
`
- No spring/damper forces computed.
- No integration.
- No dt parameter.
- std::cout in simulation code.

### 4. src/Physics/Vehicles/VehicleDamage — **Grade: F (Non-functional Stub)**

#### Code Analysis (VehicleDamage.cpp:1-12)
`cpp
void VehicleDamage::ApplyDamage() {
    for (auto dmg : hullDamage) {
        std::cout << " Hull damage=\ << dmg << \\\n\;
 }
}
`
- No damage model.
- No integration.
- std::cout in simulation code.

### 5. src/Physics/Water/Buoyancy (Legacy) — **Grade: F (Non-functional Stub)**

#### Code Analysis
`cpp
// Buoyancy.h
float Calculate(float mass);

// Buoyancy.cpp
float Buoyancy::Calculate(float mass) {
    return mass * 9.81f; // placeholder gravity
}
`
- Returns weight, not buoyancy force.
- No submerged volume, no water density, no integration.
- WaterQuads.h/WaterHeight.h are empty stubs.

### 6. src/Physics/Water/v22/BuoyancyV22 — **Grade: A (Production Ready)**

#### Energy Stability
- **Full energy tracking**: kineticEnergy, potentialEnergy, totalEnergy in StabilityMetrics (lines 230-233).
- **Verified decay**: v22i_buoyancy_tests.cpp::TestEnergyDecaysNoPerpetualMotion confirms >50% total energy decay in 6s, kinetic to rest.
- **Drag model**: Linear + quadratic drag relative to surface velocity (lines 114-128) — physically correct.
- **Angular damping**: Linear + quadratic (lines 148-155).
- **Wave following torque**: Restoring + damping (lines 157-175) — stabilizes pitch/roll.
- **Global water damping**: Per-submersion (lines 177-186).

#### NaN Guards
- UpdateMetrics (lines 278-285) checks IsFinite on position, velocity, orientation, angularVelocity, and energy values.
- m_metrics.finite gates all test assertions.
- **Missing**: NaN check inside IntegrateSubstep after state update (before next sub-step). Add guard at line 224.

#### Determinism
- **FNV-1a golden hash pinned** (kGoldenTrajectoryHash = 0x3de13ce84c26ddafULL, line 192).
- TestDeterminismAndGoldenHash verifies bitwise-identical trajectory across runs.
- No RNG in simulation; wave spectrum is deterministic.
- **Compliant** with ENGINE_DOCS.md:143-149.

#### Substep Bounds
- maxSubsteps (default 4) and maxSubstepDt (default 1/60s) in BuoyancyTuning (lines 206-207).
- Step(dt) splits into subSteps = ceil(dt / maxSubstepDt) clamped to maxSubsteps (lines 231-236).
- Fixed sub-step size subDt = dt / subSteps (line 236).
- **Correct** adaptive sub-stepping with bounds.

#### Specific Line Issues
| Line | Issue | Severity |
|------|-------|----------|
| 87 | depth = surface.position.y - worldPoint.y — if surface normal is tilted, vertical depth != column depth | Minor (correct for small slopes) |
| 93-94 | volume = area * depth clamped to area * columnHeight — correct | OK |
| 101 | buoyDir uses surface.normal when buoyancyFollowsNormal — correct for wave alignment | OK |
| 115-118 | pointVelocity = velocity + omega x r — correct rigid body kinematics | OK |
| 119-121 | Drag: -(linear*v + quad*|v|*v) * fraction — correct, but fraction applied to total drag (should be per-sample submerged area fraction) | Minor |
| 162 | tiltAxis = Cross(upWorld, comSurface.normal) — correct for alignment torque | OK |
| 169-170 | tFollow = axis * (gain*angle + damping*omega_along) — correct PD torque | OK |
| 203-204 | Semi-implicit Euler: v += a*dt; x += v*dt — correct for linear | OK |
| 218-220 | Quaternion integration: exact finite rotation — **excellent**, avoids drift | OK |
| 221 | orientation.Normalized() — prevents quaternion drift | OK |
| 253-256 | Kinetic energy with diagonal inverse inertia — correct | OK |
| 258-260 | Potential energy: m*g*(y - baseHeight) — correct | OK |

### 7. src/Physics/PropDestruction/PropDestruction — **Grade: F (Non-functional Stub)**

#### Code Analysis
`cpp
// PropDestruction.h:49-50
PropDestructionResult CheckBreak(float impactForce, const Vector3& impactPoint,
                                  const Vector3& impactDirection) const;
// PropDestruction.cpp:34
m_crackProgress = ag3d::Saturate(m_crackProgress + frac * 0.1f); // MUTABLE IN CONST METHOD
`

#### Violations
| Contract | Violation |
|----------|-----------|
| No simulation step | CheckBreak is a query, not a step; no time evolution |
| Mutable state in const | m_crackProgress modified in CheckBreak (line 34) and ApplyBendImpulse (line 48) — **UB in multi-threaded contexts** |
| NaN guards | None |
| Energy model | None — simple threshold comparison |
| Determinism | No RNG, but mutable state breaks const-correctness |
| Substep bounds | N/A |

#### Required Rewrite
- Remove mutable from m_crackProgress.
- Add Step(float dt) that evolves crack progress, handles fragment physics if fragmentOnBreak.
- Make CheckBreak non-const or split into EvaluateBreak (const) + ApplyBreak (non-const).

---

## Round 2: Security Audit — Physics Attack Surface

Physics modules are **deterministic, renderer-free, no network, no script, no asset parsing**. Attack surface is minimal.

| Vector | Risk | Notes |
|--------|------|-------|
| Malformed RagdollTuning | Low | SetTuning clamps iterations [1,64], maxStretchRatio >= 1, animationWeight saturated. No OOB. |
| Malformed BuoyancyTuning | Low | All floats; maxSubsteps clamped to >=1, maxSubstepDt to >=1e-6. No allocation. |
| Malformed Hull/WaveSpectrum | Medium | BoxHull/SingleSampleHull in tests validate; production code should validate samples.size() > 0, area > 0, columnHeight > 0, wavelength > 0, amplitude > 0 in SetHull/SetSpectrum. |
| Malformed PropDestructionConfig | Low | No validation in SetConfig; negative mass/strength would cause issues. Add clamping. |
| Integer overflow in BuoyancyV22 | None | All counts are size_t/int from validated vectors; no user-controlled counts in hot path. |
| Format string | None | No formatf/printf in Physics. |
| Path traversal | None | No file I/O in Physics. |
| Network deserialization | None | Physics is simulation-only; network layer is separate. |

**Security Grade**: **A** — Physics is a clean deterministic kernel with no parser, no network, no script bindings.

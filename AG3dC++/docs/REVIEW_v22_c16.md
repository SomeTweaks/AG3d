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

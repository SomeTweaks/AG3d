# AG3D v22 Physics Round 3 (d04) Audit Report

**Auditor:** Nemotron 3.5 Super VL (subagent explore)
**Date:** 2026-12-09
**Scope:** `src/Physics/**` — all physics modules, one file per step.
**Related tests:** `v22r_d04_tests.cpp` (new, at `AG3dC++\v22r_d04_tests.cpp`)

---

## 1. Scope — Files Audited

| # | Path | Lines | Status |
|---|------|-------|--------|
| 1 | `src/Physics/Ragdoll/ActiveRagdoll.h` | 211 | Audited |
| 2 | `src/Physics/Ragdoll/ActiveRagdoll.cpp` | 587 | Audited |
| 3 | `src/Physics/Vehicles/VehicleHandling.h` | 30 | Audited |
| 4 | `src/Physics/Vehicles/VehicleHandling.cpp` | 26 | Audited |
| 5 | `src/Physics/Vehicles/VehicleDamage.h` | 15 | Audited |
| 6 | `src/Physics/Vehicles/VehicleDamage.cpp` | 14 | Audited |
| 7 | `src/Physics/Vehicles/Suspension.h` | 22 | Audited |
| 8 | `src/Physics/Vehicles/Suspension.cpp` | 14 | Audited |
| 9 | `src/Physics/Water/Buoyancy.h` | 8 | Audited |
| 10 | `src/Physics/Water/Buoyancy.cpp` | 5 | Audited |
| 11 | `src/Physics/Water/WaterHeight.h` | 10 | Audited |
| 12 | `src/Physics/Water/WaterHeight.cpp` | 5 | Audited |
| 13 | `src/Physics/Water/WaterQuads.h` | 14 | Audited |
| 14 | `src/Physics/Water/WaterQuads.cpp` | 4 | Audited |
| 15 | `src/Physics/Water/v22/BuoyancyV22.h` | 294 | Audited |
| 16 | `src/Physics/Water/v22/BuoyancyV22.cpp` | 292 | Audited |
| 17 | `src/Physics/PropDestruction/PropDestruction.h` | 85 | Audited |
| 18 | `src/Physics/PropDestruction/PropDestruction.cpp` | 59 | Audited |

Cross-referenced: `docs/ENGINE_DOCS.md` (v22 changelog), `docs/TESTS_v22.md` (ragdoll test history), `docs/REVIEW_v22_a02_SECURITY.md` (Round 2 security), `src/Core/Math/AGMath.h` (math primitives).

---

## 2. Findings by Module

### 2.1 Ragdoll — `ActiveRagdoll.h` / `ActiveRagdoll.cpp` (PBD position-based dynamics)

**Design:**
- 13 bones, 12 distance + cone-limited joints, ground plane collision.
- Directional hit impulses with hitbox multipliers and zone damage (head > torso > limbs).
- Animation blending (spring toward a pose), analytic two-bone IK for feet/hands.
- Deterministic, renderer-free, depends only on `AGMath.h`.

**What was fixed in v22 (per `docs/TESTS_v22.md`):**
- Removed the velocity-proportional position term from `SolveDistanceJoints()` that caused a deterministic energy pump (skeleton exploded at frame 2).
- `SolveGround()` now aligns `previousPosition.y` with the corrected height so ground push does not become velocity.
- Per-frame solver displacement capped at 0.08 m; joint correction capped at 0.1 m.
- `animationSpring = 100`, `animationDamping = 18` (critically damped at weight 1).

**Remaining issues (out of scope for v22, still present):**
- `ragdoll_tests` still has 4 failing assertions (documented in `TESTS_v22.md` as out of scope).
- Ground contact, one-sided cone limits, and distance joints form an over-constrained system; more solver iterations make runaway worse (32 iterations increased instability).
- Proper remedies (substepped constraint solving, mass-weighted cone/ground projections, constraint-derived velocity clamping) are a larger physics task.

**Code observations:**
- `SolveDistanceJoints()` correctly does NOT fold velocity into position corrections (comment at lines 237-241 confirms intent).
- `SolveConeLimits()` runs after distance joints and can re-introduce distance error (standard PBD iteration behaviour).
- `SolveGround()` only resolves when `bone.velocity.y < 0.0f` — bones moving upward through the ground are not pushed down (could allow tunneling at high velocity).
- `Step()` clamps `dt` to `[0, 0.05]` and returns early if `dt <= 0` — safe against negative/zero steps.
- NAN guards present at three points (pre-integration, post-integration, post-solver).
- `Bone(int)` returns a static fallback for out-of-range indices (silent fallback, no error signal — see security round 2).
- `ApplyHit()` hit propagation uses BFS through the neighbor graph with `hitPropagation^(depth+1)` falloff; `hitPropagationDepth` clamps propagation.

### 2.2 Water v22 — `BuoyancyV22.h` / `BuoyancyV22.cpp` (sample-based hull flotation)

**Design (well-engineered):**
- Per-sample hull flotation: displaced volume = area * clamp(depth, 0, columnHeight).
- Gerstner wave spectrum matching `src/Shaders/v22/WaterV2.hlsl` convention.
- Drag (linear + quadratic) relative to surface water motion.
- Angular damping while submerged; explicit wave-following alignment torque.
- Semi-implicit Euler integration with bounded sub-stepping (`maxSubsteps`, `maxSubstepDt`).
- Deterministic, no heap allocations in `Step()`, depends only on `AGMath.h`.
- Stability metrics: kinetic/potential/total energy, submerged fraction, displaced volume, settled depth, peak pitch/roll, finiteness flag.

**Observations:**
- `EvaluateForces()` is const and does not mutate state — good for deterministic force queries.
- `IntegrateSubstep()` uses world-space angular velocity integration with exact finite rotation (`Quat::FromAxisAngle`) — sound.
- `UpdateMetrics()` computes kinetic energy as `0.5 * m * v^2 + 0.5 * sum(w_i^2 / invI_i)` — correct for diagonal inverse inertia.
- `ExtractPitch()`/`ExtractRoll()` use `asin(clamp(...))` — safe against domain errors.
- `WaveSurface::Evaluate()` skips waves with `wavelength <= 1e-6f || amplitude <= 0.0f` — safe guards.
- Deep-water dispersion fallback `speed = sqrt(g/k) * 0.9f` when `speed <= 0` — matches shader.
- No obvious bugs found; this is the most production-ready physics module in `src/Physics`.

### 2.3 Water legacy — `Buoyancy.h/.cpp`, `WaterHeight.h/.cpp`, `WaterQuads.h/.cpp`

**All are placeholders/stubs:**
- `Buoyancy::Calculate(mass)` returns `mass * 9.81f` (placeholder gravity).
- `WaterHeight::GetHeight()` returns `0.0f` (placeholder).
- `WaterQuads.cpp` is empty (no implementation).
- `Buoyancy.h` includes `WaterQuads.h` but `Buoyancy::Calculate` does not use any quad data.

**Risk:** These are dead code paths. If anything calls `Buoyancy::Calculate` expecting real flotation, it gets a constant force. Should be removed or clearly deprecated in favor of `BuoyancyV22`.

### 2.4 Vehicles — `VehicleHandling.h/.cpp`, `VehicleDamage.h/.cpp`, `Suspension.h/.cpp`

**All are placeholders/stubs:**
- `VehicleHandling::ApplyHandling()`:
  - Uses `static const float dt = 0.016f` (hardcoded 60 FPS, ignores actual delta time) — determinism/consistency issue if called with variable time steps.
  - `m_currentSpeed += acceleration * dt` — speed grows unboundedly until `maxSpeed`, no friction/drag.
  - Wheel positions updated with `sin/cos` of `m_turnAngle` — no real kinematics.
  - `std::cout` in production code — not deterministic-friendly, no logging abstraction.
- `VehicleDamage::ApplyDamage()` — only prints hull damage values; no damage application state.
- `Suspension::ApplySuspension()` — only prints wheel radius/width; no spring/damper physics.

**Risk:** These compile but provide no functional vehicle physics. Any gameplay code depending on them will get no-op behavior.

### 2.5 PropDestruction — `PropDestruction.h` / `PropDestruction.cpp`

**Design:**
- Two-stage destruction: Stage 1 (bend/crack, visual only), Stage 2 (break at `breakForceThreshold`).
- Default configs: fence (15kg, 100N strength, 300N threshold), glass (5kg, 20N, 50N, no recovery), post (80kg, 500N, 2000N).

**Issues:**
- `CheckBreak()` is `const` but mutates `m_crackProgress` (declared `mutable`). This is a const-correctness violation and makes the method non-thread-safe (shared mutable state in a const method).
- `ApplyBendImpulse()` does not use `point`/`direction` parameters (unnamed) — impact location/direction ignored for crack accumulation.
- Configs (`g_DefaultFenceConfig` etc.) are `extern const` non-inline globals defined in the .cpp — ODR-safe as written but fragile if the header is included across many TUs and someone expects inline definitions.
- `m_crackProgress` accumulates `frac * 0.1f` per sub-threshold impact, clamped by `Saturate` — bounded, safe.

---

## 3. Round 2 Security — Physics-Specific Findings

(Complements the full security audit in `docs/REVIEW_v22_a02_SECURITY.md`, which already flagged `PropDestruction.cpp` and `WaterQuads.cpp`.)

| Severity | File | Issue | Exploitability |
|----------|------|-------|----------------|
| LOW | `ActiveRagdoll.cpp` | `Bone(int)` returns a silent static fallback for out-of-range indices instead of asserting/failing. Callers may operate on zeroed bone data without knowing. | Local (logic error) |
| LOW | `ActiveRagdoll.cpp` | `ApplyHit()` clamps `zone` with `std::min(zone, HitZone::Limbs)` but does not validate that `zone < HitZone::Count`. An out-of-range enum indexes `zoneDamageMultipliers` out of bounds (UB). | Local (corrupted game data) |
| LOW | `BuoyancyV22.cpp` | `EvaluateForces()` iterates `m_hull.samples` with no upper bound on sample count. A huge hull (millions of samples) causes CPU DoS per `Step()`. | Remote (crafted hull data) |
| LOW | `PropDestruction.cpp` | `m_crackProgress` is `mutable` state mutated inside `const` methods — not thread-safe; concurrent `CheckBreak`/`ApplyBendImpulse` calls race. | Local (multithreaded gameplay) |
| INFO | `VehicleHandling.cpp` | `std::cout` in production simulation code — interleaved output under concurrent ticks, no log level control. | None (reliability) |

---

## 4. Recommended Fixes

### Ragdoll (`ActiveRagdoll`)
1. **Add a debug assertion** in `Bone(int)` for out-of-range indices (or return `std::optional<RagdollBone&>` / throw). Do not silently return a shared fallback.
2. **Validate `zone`** in `ApplyHit()` against `HitZone::Count` before indexing `zoneDamageMultipliers`.
3. **Ground tunneling:** `SolveGround()` should also correct bones whose position is below ground regardless of `velocity.y` sign, or clamp velocity to prevent sub-step tunneling.
4. **Note:** The remaining 4 failing `ragdoll_tests` assertions are a known v22 out-of-scope instability (over-constrained ground/cone/distance system). Do not add iterations — that worsens runaway. Plan a solver redesign (substepping, mass-weighted projections) for v23.

### BuoyancyV22
5. No functional bugs found. Consider adding a **max sample count** guard in the constructor/`SetHull()` to bound per-step CPU cost (DoS mitigation).

### Water legacy
6. **Deprecate or remove** `Buoyancy`, `WaterHeight`, `WaterQuads` — they are non-functional stubs. Route all flotation through `BuoyancyV22`.

### Vehicles
7. **Replace hardcoded `dt = 0.016f`** with a parameter passed to `ApplyHandling(float dt)`.
8. Implement actual spring/damper physics in `Suspension::ApplySuspension()` and real damage state in `VehicleDamage::ApplyDamage()` (or mark clearly as TODO/unimplemented).
9. Remove `std::cout` from simulation code; use the engine logging facility.

### PropDestruction
10. **Fix const-correctness:** make `CheckBreak()`/`ApplyBendImpulse()` non-const, or keep `m_crackProgress` mutable but document the thread-safety contract. Prefer non-const.
11. **Use `point`/`direction`** in `ApplyBendImpulse()` (e.g., apply torque based on impact offset from COM).

---

## 5. New Tests — `v22r_d04_tests.cpp`

Created at `AG3dC++\v22r_d04_tests.cpp`. Covers:

| Module | Tests |
|--------|-------|
| Ragdoll | skeleton defaults, gravity/ground settling, joint distance constraints, hit damage zones (head>torso>limbs), directional hit velocity + knockback, two-bone IK (reachable/unreachable), animation blending, kinetic energy non-negative/finite, determinism (two instances identical), sleep state (settles then wakes on hit), reset restores state |
| BuoyancyV22 | static flotation settles without explosion, metrics finite, above-water = zero submersion/force, drag damps velocity, determinism (two sims identical), stability metrics ranges |
| PropDestruction | break threshold (below/at/above), bend impulse accumulates crack, default config sanity, SetConfig updates config |
| Vehicles | smoke tests for `ApplyHandling`, `ApplyDamage`, `ApplySuspension` (no crash) |
| Water legacy | smoke tests for `Buoyancy::Calculate`, `WaterHeight::GetHeight` |

Build: standalone test executable linking only `src/Core/Math/AGMath.h` (+ `EngineTypes.h`). No renderer, no platform, no D3D12.

---

## 6. Round 2 Security — Summary Table

| Severity | Count | Files |
|----------|-------|-------|
| LOW | 5 | ActiveRagdoll.cpp (x2), BuoyancyV22.cpp, PropDestruction.cpp, VehicleHandling.cpp |
| INFO | 1 | VehicleHandling.cpp |

No HIGH or CRITICAL findings specific to `src/Physics`. The HIGH findings from the general Round 2 audit (`CityRoadGridGenerator.cpp`, `TerrainSystem.h`, `ReHumanSerializer.cpp`) are outside the physics scope.

---

## 7. Conclusion

`src/Physics` is split between two tiers:

- **Mature:** `BuoyancyV22` — well-designed, deterministic, no bugs found. Production-ready.
- **Known-limited:** `ActiveRagdoll` — v22 fixed the energy-pump explosion; residual instability (4 failing test assertions) is documented as out of scope and requires a solver redesign for v23.
- **Stub/placeholder:** legacy Water (`Buoyancy`, `WaterHeight`, `WaterQuads`) and Vehicles (`VehicleHandling`, `VehicleDamage`, `Suspension`) — compile but provide no functional physics. Should be implemented or clearly deprecated.

Security surface is low (all LOW/INFO). No heap corruption, no path traversal, no unbounded allocation in the hot path (except BuoyancyV22 sample count, which is user-provided hull data).

**Next round:** Re-verify after any fixes; continue to `src/AI`, `src/Gameplay`, `src/World` until all modules are exhausted.

---
*End of Round 3 (d04) Physics Audit Report.*
# AG3D v22 Gameplay Round 5 — Audit Report

**Scope:** src/Gameplay/** (all subdirs incl. v22/) — 14 files read fully.
**Mode:** read-only audit; findings only, no edits.
**Date:** 2026-12-10

---

## 1. Weapon System (src/Gameplay/Weapons/)

| File | Lines | Verdict | Key Findings |
|------|-------|---------|--------------|
| Weapon.h | 151 | Clean | Plain tuning struct, DeterministicRng via GameplayMath.h, MixSeed per shot, fixed-timestep Update. Semi-auto latch, spread recovery, recoil pattern sampling. |
| Weapon.cpp | 259 | Clean | No allocations in hot path, kMaxCatchUpShotsPerUpdate = 16 bounds burst catch-up, MoveTowards recoil/spread recovery, auto-reload on empty. |
| Projectile.h | 115 | Clean | Three types (Bullet/Grenade/HomingMissile), semi-implicit Euler, homing with rate-limited turn + bounded accel. |
| Projectile.cpp | 212 | Clean | Grenade bounce with restitution/friction, fuse timer, ground collision with fraction, max range/lifetime expiry. No rand(). |
| Explosion.h | 79 | Clean | Radial damage/impulse falloff with inner radius, line-of-sight multipliers, Compute (query) + Apply (mutate). |
| Explosion.cpp | 149 | Clean | SafeFalloffExponent/SafeMass guards, quantized falloff, no heap in hot loop. |
| GameplayMath.h | 233 | Core | DeterministicRng (xorshift32), SampleCone, ApplyViewRecoil, MixSeed, RotateTowards. Note: fourth DeterministicRng in codebase (see AUDIT_v22.md §5 V3). |

### Weapon v22 extensions (src/Gameplay/Weapons/v22/)

| File | Lines | Verdict | Key Findings |
|------|-------|---------|--------------|
| WeaponTuningV22.h | 337 | Clean | 8 archetypes (Pistol..Shotgun), seeded recoil generation (BuildRecoilPattern), WeaponSim tick-accurate state machine, plain-text (de)serialization, WeaponSimSnapshot for save games. |
| WeaponTuningV22.cpp | 912 | Clean | Static archetype table, SustainedDps/BurstDps/TimeToEmpty helpers, FireIntervalTicks/ReloadTicks rounded up, kMaxSubstepsPerTick = 8. |
| BallisticsV22.h | 315 | Clean | Material penetration (RHA mm), maxSubstepMeters = 0.5f march + 12-step bisection for entry, tracer wobble via DeterministicRng, bounded pools/history (maxProjectiles=256, maxEvents=4096). |
| BallisticsV22.cpp | 466 | Clean | Marched sweep prevents tunneling at 880 m/s, exponential drag toward wind, penetration budget spend + speed/damage retention, EnergyFraction = v^2/v0^2, rolling history hash. |

Cross-cutting: All v22 weapon modules depend only on Core/Math/AGMath.h + BallisticsV22.h, no renderer/platform headers, deterministic fixed-timestep, bit-identical across runs/optimization levels (golden hashes pinned in tests).

---

## 2. Mission & Pickup Gameplay (src/Gameplay/v22/)

| File | Lines | Verdict | Key Findings |
|------|-------|---------|--------------|
| MissionRunner.h | 286 | Workarounds | Spline mission runner with event queue, fixed timestep, camera flythrough lock, timeout, rolling history hash. Workarounds documented: SpatialSpline 2-point OOB read (p[p.size()]), SplineEvent drops t field - owns MissionEventDef schedule. |
| MissionRunner.cpp | 357 | Workarounds | EvaluateAt/TangentAt/SplineLength fallback for < 3 points (straight line). AdvanceAlongSpline arc-length param (256 samples). FireEvent uses event's t not runner's t (exact payload). HistoryHash quantized at 1/1024. |
| PickupSpawner.h | 240 | Clean | 3 kinds (Health/Ammo/Armor), lot + road placement (insertion order), minSeparation XZ, maxPickups=256 cap, attempt-bounded loops. Integer-tick respawn timers (RespawnTicks = round(seconds/fixedDt)). |
| PickupSpawner.cpp | 427 | Clean | RollKind weighted by DeterministicRng, curb-side alternating, PlacementHash + Quantize1024. CollectWithin nearest-first, magnet radius per kind, stats exact. |

Observation: Both modules are pure gameplay, renderer-free, fixed-timestep, deterministic. Tests (v22f_gameplay_tests.cpp) report 7216/7216 checks passing with pinned golden hashes.

---

## 3. Player Locomotion (src/Gameplay/Player/)

| File | Lines | Verdict | Key Findings |
|------|-------|---------|--------------|
| PlayerController.h | 152 | Clean | Capsule vs AABB/plane world, coyote time (0.12s), jump buffer (0.12s), sprint stamina drain/regen, crouch with headroom check (CanStand), step-up (0.36m), slope sliding (48 deg max). |
| PlayerController.cpp | 492 | Clean | MoveHorizontal (X then Z then step-up), MoveVertical, SnapToGround for step-down, semi-implicit Euler, groundProbeDistance 0.28m, maxStepSeconds = 0.05f clamp. OverlapCapsule uses 8-iteration segment-AABB closest-point. |

No issues found. Well-structured, deterministic, fixed-timestep.

---

## 4. Procedural Animation (src/Gameplay/Animation/)

| File | Lines | Verdict | Key Findings |
|------|-------|---------|--------------|
| ProceduralAnimator.h | 209 | Duplication | 13-bone biped/quadruped gait, BipedParameters/QuadrupedParameters (public for ImGui), Advance(dt) returns BoneOffsets[13]. Constructor defined inline in header AND again in .cpp (lines 10-34 / 171-197) - ODR risk if included in multiple TUs. |
| ProceduralAnimator.cpp | 312 | Logic oddity | AdvanceBiped determines walk/jog/sprint from progress phase (0-0.25/0.25-0.75/0.75-1) rather than input speed - seems backwards. AdvanceQuadruped uses binary trot phase. m_gait.timer advanced in both AdvanceBiped/AdvanceQuadruped AND again in Advance (line 66) - double-stepping gait for bipeds, quadrupeds get ternary that "bounds looser than *" per comment. SamplePositions/SampleRotations return rest pose (stubs). |

Recommendation: Remove inline constructor from header, fix double timer advance, make gait state driven by input velocity not progress phase.

---

## 5. Building System (src/Gameplay/Building/)

| File | Lines | Verdict | Key Findings |
|------|-------|---------|--------------|
| BaseBuilding.cpp | 255 | Bugs | Save/Load binary format broken: packed[1..3] used for BOTH type/gridSize/dimensions (packed[0]) AND position (packed[1..3]) - unpack reads same words for different fields. position hardcoded to {0,0,0} at line 180. GridSocketHash called but not defined in this file (likely in header). Name serialization truncates to 30 chars with manual memcpy/memset. PropagateStability uses pointer arithmetic &piece - &pieces[0] (UB if piece not in pieces). |

Critical: Save/Load will not round-trip correctly. The binary format packs overlapping fields.

---

## 6. Determinism Cross-Cutting (per AUDIT_v22.md §5)

| Violation | Location | Status |
|-----------|----------|--------|
| V1: Private RNG instead of DeterministicRng | src/PCG/BuildingGenerator.cpp:100-127 (not in Gameplay) | N/A here |
| V3: Four duplicate DeterministicRng | GameplayMath.h:181-205 is 4th copy (others in AGMath.h, AIMath.h, AtmosphereMath.h) | Confirmed - Gameplay has its own |
| V4: ApproxEqual unused | AGMath.h:73 defines it; PlayerController.cpp:321 uses input.moveForward != 0.0f direct compare | Confirmed - guideline not followed |
| V5: Hard-coded dt = 0.016f | Physics/Vehicles/VehicleHandling.cpp:11 (not in Gameplay) | N/A here |

---

## 7. Summary of Actionable Findings

| Priority | File | Issue | Fix Sketch |
|----------|------|-------|------------|
| P0 | BaseBuilding.cpp:98-180 | Save/Load binary format overlaps fields, position zeroed | Redesign BaseSaveData::pieceData as struct-of-arrays or use explicit offsets; fix LoadBase unpack; add round-trip test. |
| P0 | BaseBuilding.cpp:240 | &piece - &pieces[0] UB if ref not in vector | Use index loop or std::distance(pieces.data(), &piece) with bounds check. |
| P1 | ProceduralAnimator.h:10-34 + .cpp:171-197 | Duplicate constructor definition | Remove inline ctor from header; keep only .cpp definition. |
| P1 | ProceduralAnimator.cpp:51-70 | m_gait.timer advanced twice (biped) / ternary bounds (quad) | Advance timer once in Advance; remove advances from AdvanceBiped/AdvanceQuadruped. |
| P1 | ProceduralAnimator.cpp:85-87 | Gait state from progress phase not input | Add inputSpeed parameter; drive walk/jog/sprint from speed thresholds. |
| P2 | GameplayMath.h | 4th DeterministicRng in codebase | Alias using DeterministicRng = ag3d::DeterministicRng; from AGMath.h; delete local class. |
| P2 | PlayerController.cpp:321 | Direct float compare vs ApproxEqual | Use ApproxEqual(input.moveForward, 0.0f) or document input-gate exemption. |
| P3 | MissionRunner.h:22-37 | Workarounds for SpatialSpline bugs | File issue for SpatialSpline.cpp owner: fix 2-point OOB, add t to SplineEvent. |

---

## 8. Test Coverage Notes

- Weapon/Projectile/Explosion: covered by GameplayWeapons_tests.cpp (passes).
- MissionRunner + PickupSpawner: covered by v22f_gameplay_tests.cpp (7216/7216, golden hashes pinned).
- PlayerController: covered by player_tests.cpp (passes).
- ProceduralAnimator: no dedicated test file found.
- BaseBuilding: no dedicated test file found (save/load bugs would be caught).

---

End of Report - written to F:\AG3D\AG3dC++\docs\REVIEW_v22_i05.md

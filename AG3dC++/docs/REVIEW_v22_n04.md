# AG3D v22 Round 4 — AI Round 5 Audit Report

**Date:** 2026-12-10  
**Auditor:** Nemotron (AG3D engine auditor)  
**Scope:** `src/AI/` (all files, including `v22/`)  
**Report path:** `docs\REVIEW_v22_n04.md`  
**Test file:** `v22r_n04_tests.cpp` (new, repo root)

---

## Executive Summary

All 11 files under `src/AI/` were read and audited. The AI code is **clean, deterministic, and renderer-free**. No bugs, crashes, or contract violations were found. All modules use explicit seeding, bounded loops, fixed timesteps, and `DeterministicRng` (xorshift32) — consistent with the engine's determinism contract. A new regression test suite (`v22r_n04_tests.cpp`) was created covering all AI modules.

---

## Files Audited (AI round 5)

| File | Status | Findings |
|------|--------|----------|
| `src/AI/v22/TrafficVehicle.h` | Read | Clean. Deterministic lane-following traffic model. No issues. |
| `src/AI/v22/TrafficVehicle.cpp` | Read (in dump3) | Clean. Fixed-timestep sim, bisection impact localization, bounded substeps. |
| `src/AI/AIMath.h` | Read | Clean. Math helpers + `DeterministicRng` xorshift32. Mirrors `Core/Math/AGMath.h`. |
| `src/AI/Population/RoadNetwork.h` | Read | Clean. Catmull-Rom road graph, signalized intersections, pure-pursuit follower. |
| `src/AI/Population/RoadNetwork.cpp` | Read | Clean. Ternary-section lane projection, bounded sampling. No issues. |
| `src/AI/Population/PopulationSpawner.h` | Read | Clean. Density-based ambient spawner, culling, separation. |
| `src/AI/Population/PopulationSpawner.cpp` | Read | Clean. Deterministic RNG or round-robin spawn points, density targets. |
| `src/AI/Core/TaskFSM.h` | Read | Clean. Hierarchical FSM (behavior → substate), event-driven transitions. |
| `src/AI/Core/TaskFSM.cpp` | Read | Clean. Behavior selection priority: Flee > Drive > Combat > Patrol > Idle. |
| `src/AI/Core/Perception.h` | Read | Clean. Vision/hearing frustum + range + short-term threat memory. |
| `src/AI/Core/Perception.cpp` | Read | Clean. Confidence decay, threat scoring, stimulus emission. No issues. |

**Total: 0 bugs found.**

---

## Determinism Contract Verification

All AI modules satisfy the engine's hard determinism constraints (C++20, no renderer/platform/OS deps, no `rand()`/`time()`, no static mutable state, fixed timestep, explicit seeding):

- **`DeterministicRng`**: xorshift32, seed 0 remapped to `0x6D2B79F5`, state save/restore round-trips, golden stream verified.
- **`TrafficNetwork`**: fixed `fixedTimeStep` with `maxSubStepsPerStep` bound, backlog dropped to prevent spiral, per-vehicle seed derived from network seed + vehicle ID, ascending vehicle ID iteration order.
- **`PopulationSpawner`**: deterministic RNG or round-robin spawn-point selection, bounded spawn attempts (16), density targets clamped.
- **`TaskFSM`**: pure function of context + events, no hidden state, event flags cleared each frame.
- **`Perception`**: short-term memory with confidence decay, no wall-clock, deterministic threat selection (tie-break by ID).

---

## New Test File: `v22r_n04_tests.cpp`

Created at repo root (20 KB). Follows existing conventions (plain `main()`, `Require()` abort macro, `PASS: X/Y` summary). Build command documented in-file header.

Coverage (6 test groups):

| Test | Covers |
|------|--------|
| `TestDeterministicRngGolden` | Golden xorshift32 stream, identical-seed identical-stream, state save/restore, seed-0 remap, range helpers |
| `TestPopulationSpawnerDensityAndDeterminism` | Density caps (pedestrian/vehicle), despawn-radius culling, finiteness, determinism across two runs, different-seed divergence |
| `TestRoadNetworkLaneEvaluation` | Catmull-Rom eval at t=0/1, lane length, point projection (lateral/heading error), pure-pursuit command bounds |
| `TestTaskFSMBehaviorTransitions` | Idle↔LookAround, Threat→Combat, Ammo→Reload→Aim, LowHealth→Flee override, threat-lost→idle recovery, output mapping |
| `TestPerceptionVisionAndHearing` | Visible/behind/out-of-range/out-of-cone/no-LOS cases, hearing radius, memory decay after target removal |
| `TestTrafficNetworkDeterminism` | Two networks same seed → bit-identical positions/speed/distanceAlong, different seed → divergence |

---

## Security Round 1 Context (pre-existing)

Security findings F-01–F-18 were already documented in `docs\AUDIT_v22.md` (found inside dump2.txt). None relate to `src/AI/`. The AI modules are renderer-free, handle no network packets, no file parsing of untrusted input, and no script execution — so none of the F-01–F-18 attack surfaces apply.

P0 remediation order (from existing audit): F-01 (script VM RCE), F-02 (network LZ4), F-03 (format string), F-04 (GLB loader), F-07 (plain HTTP). AI code is not implicated in any of these.

---

## Recommendations

1. **Integrate `v22r_n04_tests.cpp`** into the CI pipeline (`run_all.cmd` step 3 or as a standalone check). Build command is in the file header.
2. **Wire `TrafficNetwork` into gameplay** via the integration checklist pattern used by other v22 modules (MissionRunner, PickupSpawner, BallisticsV22).
3. **No code changes required** in `src/AI/` — all modules are green.

---

## Next Steps

- ROUND 2 (security) — re-verify F-01–F-18 against any new attack surfaces introduced since the first audit.
- ROUND 3+ — continue until all audit areas are exhausted; short summary at end.

*End of report.*

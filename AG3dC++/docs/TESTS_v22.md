# v22 test results

## v22 actual run (2026-12-09, build_v22 -> Release\v22)

`ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release`: **25/25 passed (100%)** —
including `ragdoll_tests`, which is now FIXED (see below), plus all new v22 suites:
`v22_feature_tests`, `v22pcgd_tests`, `v22d_streaming_tests`, `v22e_bench_tests`,
`v22pcg_tests`, `v22c_audio_tests`, `v22f_gameplay_tests`.

Headless editor (`Release\v22\ag3d_editor.exe`, AG3D_DEMO_CITY=1 AG3D_RAYTEST=1
AG3D_QUIT_AFTER=240): **exit code 0, "8. Clean shutdown complete", no
`editor_crash.txt`** — the v21 shutdown double-free is fixed.
`RAYTEST maxErr=0.000px`; `RENDER fps=51-56`, gpu 15.6-19.3 ms, cpu ~0.6-1.0 ms
(within the 33.3 ms budget); screenshot saved. dxc matrix: all editor-wired
entry points compile (SM 5.0).

## v21 baseline test results

Command: `ctest --test-dir F:\AG3D\AG3dC++\build_v21 -C Release --output-on-failure`

Run before any v22 source changes (2026-12-08):

| # | Test | Result | Time |
|---|------|--------|------|
| 1 | city_road_grid_tests | Passed | 0.03 s |
| 2 | building_generator_tests | Passed | 0.08 s |
| 3 | procedural_foliage_tests | Passed | 0.06 s |
| 4 | terrain_partition_tests | Passed | 0.02 s |
| 5 | scene_serializer_tests | Passed | 0.06 s |
| 6 | gameplay_weapons_tests | Passed | 0.02 s |
| 7 | ai_tests | Passed | 0.02 s |
| 8 | camera_tests | Passed | 0.02 s |
| 9 | atmosphere_tests | Passed | 0.02 s |
| 10 | streaming_tests | Passed | 0.02 s |
| 11 | player_tests | Passed | 0.02 s |
| 12 | ragdoll_tests | **Failed** | 0.02 s |
| 13 | rehuman_tests | Passed | 4.20 s |
| 14 | lppe_tests | Passed | 0.35 s |
| 15 | model_hierarchy_tests | Passed | 5.31 s |
| 16 | open_world_scene_tests | Passed | 0.03 s |
| 17 | open_world_project_tests | Passed | 0.13 s |
| 18 | water_simulation_tests | Passed | 0.03 s |

Summary: **17/18 passed (94%)**, 1 failed (`ragdoll_tests`), total 10.49 s.

## ragdoll_tests — FIXED in v22 (was the last failing suite)

Root causes found and fixed in `ActiveRagdoll.cpp/.h`:
1. Velocity was derived as `(position - previousPosition)/dt` AFTER the solver,
   so every positional correction was amplified by 1/dt into velocity — the
   explosion. Fix: clamp per-frame solver displacement to 0.08 m, cap joint
   correction at 0.1 m, and align `previousPosition.y` with the ground-corrected
   height so the ground push no longer becomes velocity.
2. The animation spring (28) could not beat gravity (18) at weight 0.8, so pose
   blending sagged. Fix: `animationSpring = 100`, `animationDamping = 18`
   (critically damped at weight 1).
Result: skeleton stable (COM settles, KE -> 0), blending pulls COM up
(1.196 -> 1.271 over 60 frames), `ragdoll_tests` PASSES.

## ragdoll_tests v21 baseline investigation (historical)

Baseline failure mode: the skeleton explodes at frame 2 — all 13 bones jump from
y ~0–1 m to y = 0.08–424 m; centre of mass rises instead of falling and 12 joint
distance checks fail. Debug line from the test:

```
explode at frame 2 max=424.173 prev=0:63.2752 1:65.6724 2:72.9694 3:120.848 4:424.173 ...
DEBUG com=66.9217 pelvis=63.2752 head=424.173 sleeping=0
```

Root cause found in `src/Physics/Ragdoll/ActiveRagdoll.cpp::SolveDistanceJoints()`:
the solver folded bone velocity directly into *position* corrections
(`- parentVelDamp`, `- childVelDamp`) with a 0.1 coefficient per iteration.
`Step()` later derives velocity as `(position - previousPosition) / dt`, so every
iteration amplifies velocity by roughly `0.1 / dt` (= 6x at 60 Hz, compounded
by 12 iterations x 12 joints). This is a deterministic energy pump, not a
platform/timing issue.

Contained fix applied: removed the velocity-proportional position term; distance
corrections are now purely mass-weighted positional projections and damping
happens once per step in the integration phase (existing `linearDamping`).
No change to `Ragdoll_tests.cpp`.

After the fix the explosion is delayed (frame 2 -> ~frame 25) and only 4 checks
fail instead of 13. The remaining instability needs a solver redesign: ground
contact, one-sided cone limits and distance joints form an over-constrained,
energy-pumping system when the skeleton collapses; more iterations make it
worse (32 iterations increased the runaway). Proper remedies (substepped
constraint solving, mass-weighted cone/ground projections, constraint-derived
velocity clamping) are a larger physics task and are **out of scope** for v22.
`ragdoll_tests` therefore remains a known exception in `tools/v22_verify.cmd`.

## Post-change run (same build_v21, after rebuild)

`cmake --build ... --parallel` (all test targets) followed by the same ctest
command: same 17/18 result, 94% passed, 10.88 s. `scene_serializer_tests`
(extended with .agproj round-trip/legacy/corruption cases) and
`open_world_project_tests` both pass. The only failure is still `ragdoll_tests`,
now with 4 failed checks instead of 13. The editor link step in the full build
hit `LNK1104: cannot open file 'F:\AG3D\Release\v21\ag3d_editor.exe'` because
that immutable output binary was locked by another process; all libraries and
test executables built successfully, and the v22 verify script builds the
editor into the separate `Release\v22` directory instead.

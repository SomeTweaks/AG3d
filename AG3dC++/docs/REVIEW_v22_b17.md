# REVIEW_v22_b17.md — AG3D v22 audit, PHYSICS round 2

**Component:** AG3D engine (C++20 / D3D12), `src\Physics\**`, plus the physics
adjacent code reached in the same pass (`src\Core\Math\AGMath.h`,
`src\Gameplay\Player\PlayerController.cpp`, `src\Gameplay\Weapons\**`,
`src\Renderer\DebugLineBatcher.cpp`, `src\Renderer\Renderer.cpp`,
`src\World\Streaming\**`, `src\Characters\ReHuman\ReHumanPhysics.cpp`).

**Inputs:** `Release\dumps\dump1.txt` (46626 lines), `dump2.txt` (49059 lines),
`dump3.txt` (57584 lines) — read in full across rounds 1–3.

**Regression tests:** `AG3dC++\v22r_b17_tests.cpp` (84 checks, 12 source gates),
standalone C++20, no engine headers.

    cl /std:c++20 /EHsc /W4 v22r_b17_tests.cpp
    .\v22r_b17_tests.exe            -> exit 1 on today's tree (17 expected FAILs)

**Status: FAIL by design.** Every `FAIL:` line is either a *"bug reproduced:"*
check (documents today's behaviour) or a *"contract:"* / *"gate:"* check (fix
verified once it flips to PASS). The suite is a gate, not a snapshot.

Repo line references are **dump-derived**: for a file whose `===== FILE:` header
sits on dump line *N*, dump line *L* is source line *L − N*. All references below
are given as `file:source-line` and were cross-checked against the owning
header/section.

| # | Sev | Area | File:line | Finding |
|---|-----|------|-----------|---------|
| P1 | **HIGH** | Buoyancy | `src\Physics\Water\v22\BuoyancyV22.cpp:223` | `Step()` never advances the wave-spectrum time — the wave field is frozen |
| P2 | **HIGH** | Buoyancy | `src\Physics\Water\v22\BuoyancyV22.cpp:169` | Wave-follow damping is added to the restoring torque → energy injection |
| P3 | MED | Buoyancy | `src\Physics\Water\v22\BuoyancyV22.cpp:235` | Sub-step *count* is capped but sub-step *size* is not: `subDt` can exceed `maxSubstepDt` 15× |
| P4 | MED | ReHuman physics | `src\Characters\ReHuman\ReHumanPhysics.cpp:90` | Hair guide root is re-pinned to a stale **world** position — hair detaches from the skull |
| P5 | MED | ReHuman physics | `src\Characters\ReHuman\ReHumanPhysics.cpp:126` | Hair distance constraints move `current[i-1]` without touching `previous[i-1]` → phantom Verlet velocity every frame |
| P6 | MED | Ragdoll | `src\Physics\Ragdoll\ActiveRagdoll.cpp:92` | `SetTuning()` does not sanitise; a zeroed tuning disables gravity (ragdoll floats) |
| P7 | MED | Ragdoll | `src\Physics\Ragdoll\ActiveRagdoll.cpp:266, :373` | `groundBounce` / `groundFriction` / `RagdollBone::linearDamping` are dead tuning — `SolveGround()` unconditionally zeroes the derived vertical velocity |
| P8 | LOW | Ragdoll | `src\Physics\Ragdoll\ActiveRagdoll.cpp:299, :357` | NaN guard uses `std::isnan` only; ±Inf positions pass and poison the next frame |
| P9 | LOW | Ragdoll | `src\Physics\Ragdoll\ActiveRagdoll.cpp:208, :267` | The `maxStretchRatio` clamp is a no-op (`clamp(x, x/r, x*r) == x`); the 0.10 m correction cap exceeds the 0.08 m per-frame solver cap |
| P10 | LOW | Ragdoll | `src\Physics\Ragdoll\ActiveRagdoll.cpp:266` | `parent.inverseMass + child.inverseMass` has no zero guard → 0/0 NaN for two inactive bones |
| P11 | MED | Player | `src\Gameplay\Player\PlayerController.cpp:235` | `SnapToGround()` casts with `distance / 0.25f` — the step-up ray range is inflated 4× (0.60 m → 2.40 m) |
| P12 | LOW | Player | `src\Gameplay\Player\PlayerController.cpp:298` | `MoveVertical()` has no upward branch — rising into a ceiling reverts and cancels `vy`, sticking the player to any ceiling they graze |
| P13 | MED | PropDestruction | `src\Physics\PropDestruction\PropDestruction.cpp:13` | `structuralStrength`, `recoveryRate`, `fragmentOnBreak` are documented tuning but never read — the module is a two-stage threshold stub |
| P14 | LOW | PropDestruction | `src\Physics\PropDestruction\PropDestruction.cpp:32` | `impactForce / breakForceThreshold` is an unguarded 0/0 NaN for a 0 N threshold |
| P15 | MED | Vehicles | `src\Physics\Vehicles\VehicleHandling.cpp:9` | Placeholder: hard-coded `static const float dt = 0.016f`, horizontal turn written into wheel **Y**, no dt parameter |
| P16 | **HIGH** | Renderer | `src\Renderer\DebugLineBatcher.cpp:92` | `AddLine()` indexes a `DebugVertex*` array with a **byte** offset (`current_vertex_count * vertex_stride`) → ~28× overrun of the upload heap |
| P17 | **HIGH** | Renderer | `src\Renderer\Renderer.cpp:88` | `Renderer_Init()` writes swap-chain buffers through a `std::vector` that is never `resize()`d → `operator[]` on an empty vector |
| P18 | LOW | Projectile | `src\Gameplay\Weapons\Projectile.cpp:165` | Grenade "came to rest" test zeroes velocity only below 0.1 m/s and is never re-evaluated, so a 0.5 m/s slider never rests |
| P19 | MED | Weapons v22 | `src\Gameplay\Weapons\v22\WeaponTuningV22.cpp:480` | `WeaponSim::Step()` **discards** the leftover accumulator once the substep cap is hit → a host below 7.5 FPS permanently loses weapon time |
| P20 | LOW | Projectile | `src\Gameplay\Weapons\Projectile.cpp:197` | Range expiry is skipped entirely for grenades (`type != Grenade && …`) |
| P21 | LOW | Streaming | `src\World\Streaming\WorldStreamer.cpp:157` | `ApplyTier()` statistics: the final `else` swallows unchanged tiers, so a no-op re-apply is reported as a demotion |
| P22 | LOW | Streaming | `src\World\Streaming\SpatialOctree.h:26` | `LayerBit()` returns `kAllLayers` for an out-of-range kind → a corrupted `EntityKind` silently matches every layer filter |
| P23 | LOW | Math | `src\Core\Math\AGMath.h:452` | `MatrixPerspectiveFov()` divides by `far − near` with no guard; a degenerate depth range yields Inf/NaN |
| P24 | LOW | Math | `src\Core\Math\AGMath.h:590` | `IntersectRayAabb()` leaves `tMin == 0` / `hitAxis == −1` for an inside-origin ray and sets `normal = −ray.direction` — callers treat it as a valid 0-distance hit inside solid geometry |
| P25 | LOW | Math | `src\Core\Math\AGMath.h:234` | `Quat::FromEuler` builds `qy*qx*qz` while `MatrixRotationX/Y/Z` are independent; `Rotate()` assumes a unit quaternion `FromEuler` does not guarantee |
| P26 | LOW | Math | `src\Core\Math\AGMath.h:243` | `MoveTowards()` uses `copysign(maxDelta, target−current)`, dropping the sign of `maxDelta` entirely |

---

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

## P1 — Buoyancy: the wave field is frozen (HIGH)

`src\Physics\Water\v22\BuoyancyV22.cpp:194` `IntegrateSubstep()` advances
`m_time += subDt;` but the surface it samples is `m_surface`, whose
`WaveSpectrum::time` is only written by `SetTime()` (declared at
`BuoyancyV22.h:255`). Nothing in `Step()` touches it.

Consequences:

* `EvaluateForces()` at `:65` calls `m_surface.Evaluate(...)`
  (`BuoyancyV22.cpp:114`), which reads `m_spectrum.time` (`BuoyancyV22.h:81`).
  The spectrum is therefore a **static surface** for the whole simulation.
* `docs\BUOYANCY_v22.md` claims "a deterministic FNV-1a golden hash of the
  trajectory" and "wave following reduces pitch … with Gerstner waves" — both
  are only true if the host manually pumps `SetTime()` every frame, which no
  documented API path does. The golden hash `0x3de13ce84c26ddaf` pins that
  frozen behaviour, so the test suite currently locks the bug in.
* `SetTime(t)` sets both `m_surface` and `m_time`, so a host that *does* drive
  time ends up with `m_time != m_surface.time` and `GetMetrics()` reports a
  `settledDepth` measured against a different clock than the forces.

Fix: in `IntegrateSubstep`, replace `m_time += subDt;` with
`m_time += subDt; m_surface.SetTime(m_time);` (and let `SetTime` only assign
`m_time`). Regenerate the golden hash and the doc together.

## P2 — Buoyancy: wave-follow damping injects energy (HIGH)

`src\Physics\Water\v22\BuoyancyV22.cpp:169`

```cpp
// Rotate the hull up-axis toward the surface normal: this is a
// restoring torque, so the gain and damping terms add.
const Vector3 tFollow = axis * (m_tuning.waveFollowGain * tiltAngle +
                                m_tuning.waveFollowDamping * omegaAlong);
```

`tiltAxis = Cross(upWorld, comSurface.normal)` (`:191`) is the axis whose
**positive** rotation moves `upWorld` toward the normal, so
`waveFollowGain * tiltAngle` is a correct restoring term. But `omegaAlong` is
the hull's angular velocity **about that same restoring axis**: adding
`waveFollowDamping * omegaAlong` accelerates a hull that is already tracking
correctly, and brakes a hull that is behind. The sign is inverted in both
directions, i.e. the term is a negative damping — an active energy source.

This directly contradicts the contract in `docs\BUOYANCY_v22.md` ("Energy
decays — mechanical energy drops by >50% and kinetic energy decays to rest (no
perpetual motion)"). The suite only passes because `linearDrag`/`quadraticDrag`
and `angularDamping` (correctly signed, `:179`) dominate in the tested
configuration; a light hull with weak drag will pump without bound.

Fix: `… + m_tuning.waveFollowGain * tiltAngle - m_tuning.waveFollowDamping * omegaAlong`.

## P3 — Buoyancy: sub-step size is unbounded (MEDIUM)

`src\Physics\Water\v22\BuoyancyV22.cpp:235`

```cpp
subSteps = std::max(1, std::min(subSteps, std::max(m_tuning.maxSubsteps, 1)));
const float subDt = dt / static_cast<float>(subSteps);
```

With the shipped defaults (`maxSubsteps = 4`, `maxSubstepDt = 1/60`) a 1 s
`Step()` yields `subSteps == 4` and `subDt == 250 ms` — 15× the documented
maximum. `docs\BUOYANCY_v22.md` states "sub-step size is capped at
`maxSubstepDt`", which the code does not honour.

Fix: clamp the *consumed time* rather than only the count:
`const float consumed = std::min(dt, subSteps * maxDt); const float subDt = consumed / subSteps;`
and return the unconsumed remainder (or expose it for a fixed-timestep host).

## P4 — ReHuman hair: the root never follows the head (MEDIUM)

`src\Characters\ReHuman\ReHumanPhysics.cpp:90`

```cpp
current.front() = guide.rest.front();
previous.front() = guide.rest.front();
```

`guide.rest` is captured once in `Initialize()` (`:45`) in **world** space. Every
`Step()` re-pins the root to that stale world point, so as soon as the head
translates the hair stays anchored at the position the character had at
initialisation. The `headVelocity` term (`:70`, `- headVelocity * 0.25f`) only
affects points 1..n, so the strand base keeps drifting out of the skull.

`docs\REHUMAN.md` advertises "Verlet hair-guide dynamics and secondary motion
springs" as an implemented physics feature; it is only correct for a
motionless character.

Fix: pass the head world transform into `Step()` and pin
`current.front() = headPosition + guide.rest.front()` (and likewise for
`previous.front()`).

## P5 — ReHuman hair: constraint corrections become velocity (MEDIUM)

`src\Characters\ReHuman\ReHumanPhysics.cpp:126`

```cpp
if (index == 1) {
    current[index] -= delta * difference;
} else {
    current[index - 1] += delta * (difference * 0.5f);
    current[index]     -= delta * (difference * 0.5f);
}
```

The integrator derives velocity as `(current[i] - previous[i]) * damping`
(`:70`). When the constraint moves `current[index-1]`, `previous[index-1]` is
left untouched, so on the next tick the derived velocity contains exactly the
constraint correction. Two iterations per frame compound it. This is the
standard Verlet + PBD bookkeeping requirement and it is missing, so the strand
gains kinetic energy from the constraints alone (visible as hair that slowly
inflates/creeps).

Fix: mirror every `current[k]` move into `previous[k]` (i.e. treat the
correction as a teleport), or derive velocity before applying constraints.

## P6 — Ragdoll: `SetTuning()` does not sanitise (MEDIUM)

`src\Physics\Ragdoll\ActiveRagdoll.cpp:92`

```cpp
void ActiveRagdoll::SetTuning(const RagdollTuning& tuning) {
    m_tuning = tuning;
    m_tuning.solverIterations = std::clamp(m_tuning.solverIterations, 1, 64);
    m_tuning.maxStretchRatio = std::max(1.0f, m_tuning.maxStretchRatio);
    m_tuning.animationWeight = Saturate(m_tuning.animationWeight);
}
```

The constructor (`:31`–`:47`) has an explicit "if tuning appears
zero-initialized (gravity == 0), use reasonable defaults" block. `SetTuning()`
has no such block, so a tuning blob that comes from a zeroed buffer, a
deserialised save with a missing field, or an ImGui "reset" leaves
`gravity == 0` and the ragdoll simply floats. `SetTuning` also binds a
non-const reference (`ActiveRagdoll.h:50`), so the editor can mutate the live
tuning without sanitisation too.

Fix: factor the constructor's default block into `SanitizeTuning()` and call it
from both the constructor and `SetTuning()`.

## P7 — Ragdoll: ground tuning is dead (MEDIUM)

`src\Physics\Ragdoll\ActiveRagdoll.cpp:266` and `:373`

```cpp
// SolveGround()
if (bone.position.y < minimumY && bone.velocity.y < 0.0f) {
    const float fraction = Saturate(penetration * 20.0f);
    bone.position.y = minimumY + penetration * (1.0f - fraction);
    bone.velocity.y *= 1.0f - fraction * 0.5f;
    bone.previousPosition.y = bone.position.y;   // <-- kills the bounce
}
```

Matching `previousPosition.y` to the corrected `position.y` is intentional for
resting bones, but it is applied **unconditionally** for every downward
contact, and `Step()` then derives `velocity = (position - previousPosition)/dt`
at `:373`. The result is that every ground-touching bone has exactly zero
vertical velocity every frame, so:

* `RagdollTuning::groundBounce = 0.08f` (declared `ActiveRagdoll.h:57`) is
  unreachable — a ragdoll can never bounce;
* `RagdollTuning::groundFriction = 0.72f` (declared `ActiveRagdoll.h:56`) is
  unreachable — tangential sliding is not damped by the ground at all;
* `RagdollBone::linearDamping` (declared `ActiveRagdoll.h:87`) is never read
  anywhere.

These three dead knobs are the most likely contributors to the
`ground/cone/distance instability` that `docs\TESTS_v22.md` records as
out-of-scope for v22.

Fix: only align `previousPosition.y` when the bone is genuinely at rest
(`|velocity.y| < sleepSpeed`), otherwise preserve the bounce
(`velocity.y *= -groundBounce`) and apply `groundFriction` to the horizontal
components.

## P8 — Ragdoll: Inf survives the NaN guard (LOW)

`src\Physics\Ragdoll\ActiveRagdoll.cpp:299` and `:357`

Three guards use `std::isnan(bone.position.x) || std::isnan(...y) ||
std::isnan(...z)`. `±Inf` is not `NaN`, so a bone that reaches `+Inf`
(e.g. from a 0/0 joint mass, P10, or a `maxStretchRatio` blow-up) passes the
guard, and the following `Length()`/`Normalize()` calls turn it into `NaN` on
the *next* frame — the guard fires one frame late, after the value has already
been written into the skeleton.

Fix: use `!IsFinite(bone.position)` (AGMath.h already provides it,
`src\Core\Math\AGMath.h:406`) in all three guards.

## P9 — Ragdoll: no-op clamp and mismatched caps (LOW)

`src\Physics\Ragdoll\ActiveRagdoll.cpp:208`

```cpp
const float targetLength = std::clamp(
    joint.restLength,
    joint.restLength / m_tuning.maxStretchRatio,
    joint.restLength * m_tuning.maxStretchRatio);
```

With `maxStretchRatio = 1.08f` this is `clamp(0.25, 0.231, 0.27)` → `0.25`.
The clamp can never move the target, so it is dead code; the *actual* stretch
limit is the 0.10 m correction cap at `:287`.

That 0.10 m per-joint cap is also larger than the 0.08 m per-frame solver
displacement cap at `:409`, so a single joint can consume 125% of a frame's
budget before the loop clamp runs, and with 12 iterations the aggregate
correction is still unbounded.

Fix: drop the dead clamp (or clamp against the actual distance, e.g.
`std::min(distance, restLength * maxStretchRatio)`), and make
`kMaxCorrection <= kMaxSolverDisplacement`.

## P10 — Ragdoll: 0/0 joint mass (LOW)

`src\Physics\Ragdoll\ActiveRagdoll.cpp:266`

```cpp
const float totalMass = parent.inverseMass + child.inverseMass;
parent.position += correction * (parent.inverseMass / totalMass);
```

`inverseMass` is `mass > 0 ? 1/mass : 0` (`:167`). All 13 default bone masses are
positive constants, so this cannot fire from `BuildDefaultSkeleton()`, but any
host that disables a bone (`bone.active = false` is honoured at `:273`) or
feeds a custom `BoneDefinition` with a non-positive mass produces a 0/0 NaN
that P8's guard then catches one frame late.

Fix: `const float totalMass = std::max(parent.inverseMass + child.inverseMass, kEpsilon);`

## P11 — Player: 4× inflated step-up ray (MEDIUM)

`src\Gameplay\Player\PlayerController.cpp:235`

```cpp
const float distance = m_tuning.stepHeight + m_tuning.groundProbeDistance;
const Ray ray{ m_state.position + Vector3{0.0f, m_tuning.stepHeight, 0.0f},
               {0.0f, -1.0f, 0.0f} };
const RayHit hit = m_world->Raycast(ray, distance / 0.25f);
```

`distance / 0.25f` is `4 * distance` — with the shipped `stepHeight = 0.45`,
`groundProbeDistance = 0.15` the ray reaches **2.40 m** instead of 0.60 m.
`SnapToGround()` is called from `MoveHorizontal()` (`:262`) as the tail of the
step-up attempt, so any geometry within 2.4 m below the raised capsule snaps the
player to it, including geometry that is far outside the legal step height. The
apparent intent was probably a `Ray{origin, direction}` normalisation factor;
there is no normalisation need because the direction is already `(0,-1,0)`.

Fix: `const RayHit hit = m_world->Raycast(ray, distance);` and drop the
`hit.point.y >= m_state.position.y - distance` guard's dependence on the
inflated range.

## P12 — Player: no upward branch in `MoveVertical` (LOW)

`src\Gameplay\Player\PlayerController.cpp:298`

The function rejects *both* directions with the same code: revert position,
zero `velocity.y`, and mark grounded when `velocity.y < 0`. A capsule rising
into a low ceiling is therefore reverted and left with `vy = 0`, which reads as
"grounded" on the next `UpdateGroundProbe()` in some configurations, and leaves
the player stuck against the ceiling until input changes.

Fix: only set `grounded` on the downward branch, and on the upward branch
either keep the pre-impact `vy` (bump) or apply a separate ceiling flag.

## P13 — PropDestruction is a stub (MEDIUM)

`src\Physics\PropDestruction\PropDestruction.cpp:13`

`PropDestructionConfig` (`PropDestruction.h:22`–`:34`) declares five fields:
`mass`, `structuralStrength`, `breakForceThreshold`, `recoveryRate`,
`fragmentOnBreak`. Only `breakForceThreshold` is ever read (plus `m_config` for
the echoed result). Consequences:

* `structuralStrength` — the documented "Newtons (typical: 10..500)" strength —
  has no effect: a prop with `structuralStrength = 100` and
  `breakForceThreshold = 300` ignores a 100 N structural load.
* `recoveryRate` ("0 = permanent damage, 1 = fully recover") is never applied,
  so `m_crackProgress` can only ever grow; `SetConfig()` (`:66`) is the only
  thing that resets it.
* `fragmentOnBreak` never spawns the "simulated RigidBodies with debris" the
  header describes at `:9`–`:10`; no fragment/debris code exists anywhere in
  the file.
* `CheckBreak()` is `const` and mutates `m_crackProgress` through `mutable` —
  the crack model lives in a logically const query function, so an inspector
  read (or a duplicated query) advances damage.

Fix: either implement the documented two-stage model (accumulate structural
damage against `structuralStrength`, decay with `recoveryRate`, emit fragments
when `fragmentOnBreak`) or trim `PropDestructionConfig` to the single threshold
that is actually honoured and update `PropDestruction.h` + the docs so the
contract matches the code.

## P14 — PropDestruction: unguarded 0/0 (LOW)

`src\Physics\PropDestruction\PropDestruction.cpp:32`

```cpp
float frac = impactForce / m_config.breakForceThreshold;
```

A tuning with `breakForceThreshold == 0` (reachable from the ImGui slider,
which has no documented lower bound) turns a 0 N impact into `0/0 == NaN`,
which then propagates into `m_crackProgress` via `Saturate(NaN + …)` and is
permanent. `ApplyBendImpulse()` (`:42`) repeats the same division.

Fix: guard `m_config.breakForceThreshold > 0.0f` (clamp in `SetConfig`) and
compute the fraction in `double`.

## P15 — VehicleHandling is a placeholder (MEDIUM)

`src\Physics\Vehicles\VehicleHandling.cpp:9`

```cpp
static const float dt = 0.016f; // 60 FPS
m_currentSpeed += acceleration * dt;
...
float turnStep = turnRadius * dt;
m_turnAngle += turnStep;
for (auto &wheel : wheels) {
    wheel.position.x += std::sin(m_turnAngle) * turnStep;
    wheel.position.y += std::cos(m_turnAngle) * turnStep;   // <-- Y, not Z
}
```

Three separate defects in one function:

1. `dt` is a hard-coded `static const` 60 FPS constant, so the module cannot be
   stepped at any other rate and cannot respect the engine's fixed-timestep
   contract (`ENGINE_DOCS.md:143`–`:149`).
2. Horizontal turn is written into `wheel.position.y` — the vertical axis — so
   wheels climb out of the world while turning.
3. `ApplyHandling()` prints to `std::cout` (`:26`), which `Suspension.cpp:9`
   and `VehicleDamage.cpp:9` also do. Simulation code writing to stdout is a
   platform/IO dependency and a per-frame cost.

The sibling modules in the same directory are empty stubs: `Suspension.h:27`
(`ApplySuspension` is a print loop), `VehicleDamage.h:10`, `Buoyancy.cpp:9`
(`return mass * 9.81f;` with a hard-coded gravity and no water), `WaterHeight.cpp:9`
(`return 0.0f;`), `WaterQuads.cpp` (empty). `ENGINE_DOCS.md:386` still
advertises "Spawn a Vehicle" with real suspension parameters.

Fix: give `ApplyHandling` a `float dt` parameter, write the turn into `z`, drop
the `std::cout`, and either implement or formally delete the placeholder
modules.

## P16 — DebugLineBatcher: byte offset used as an array index (HIGH)

`src\Renderer\DebugLineBatcher.cpp:92`

```cpp
uint32_t offset = current_vertex_count * vertex_stride;   // 28 bytes/vertex
verts[offset].pos = float4(a.x, a.y, a.z, 1.0f);
```

`verts` is a `DebugVertex*`, so `verts[offset]` advances `offset * 28` bytes.
With `current_vertex_count == 4` the engine writes to byte 112 — i.e. vertex 4
of a 28-byte-stride array is addressed as vertex 112. Every `AddLine()` after
the first therefore writes ~28× past the intended slot, and the buffer is only
`max_lines * 2` vertices, so the fourth line already runs off the end of the
upload heap. `Submit()` at `:104` never resets `current_vertex_count`'s mapping
back, so this is silent heap corruption on any debug draw.

Fix: `const std::uint32_t offset = current_vertex_count;`

## P17 — Renderer_Init indexes an empty vector (HIGH)

`src\Renderer\Renderer.cpp:88`

```cpp
std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> back_buffers;  // :78
...
g_d3d12.back_buffer_count = 2;
...
hr = g_d3d12.swap_chain->GetBuffer(i, IID_PPV_ARGS(&g_d3d12.back_buffers[i]));
```

`back_buffers` is default-constructed and never `resize()`d / `reserve()`d, so
`back_buffers[0]` and `back_buffers[1]` are `operator[]` on an empty vector —
undefined behaviour, and on MSVC release builds a wild write through a
null/garbage `ComPtr` internal pointer. The same loop also creates RTVs from
handles it cannot have obtained.

The rest of the file is in the same state: `Renderer_Init` creates the command
list *after* mapping `g_cmd_list = g_d3d12.cmd_list.Get()` (`:57`, still null),
never sets `RTVFormats`, never creates a fence before `Renderer_EndFrame`
signals it, and `Renderer_Shutdown` does not wait for the GPU.

Fix: `back_buffers.resize(back_buffer_count)` before the loop, order the
creation steps (allocator → list → close → fence → event → viewport), and add a
fence flush to `Renderer_Shutdown`. If this file is not in the build, delete it
— it is dead code that still gets audited.

## P18 — Projectile grenade rest test (LOW)

`src\Gameplay\Weapons\Projectile.cpp:165`

```cpp
if (LengthSquared(m_velocity) <= 0.01f) {
    m_velocity = {};
}
```

The threshold is on the **whole** velocity vector's squared length, so the real
cut-off is 0.1 m/s, and it is evaluated only on the tick that produced the
bounce. A grenade that rebounds into a 0.5 m/s slide never satisfies the test
and keeps sliding forever with no further ground resolution, so its
`fuseRemaining` eventually expires while it is still moving (the fuse branch at
`:196` is otherwise fine).

Fix: resolve horizontal friction against the ground normal every tick while
grounded, and use an explicit `restingSpeed` tuning with a separate horizontal
threshold.

## P19 — Weapons v22: accumulator is discarded (MEDIUM)

`src\Gameplay\Weapons\v22\WeaponTuningV22.cpp:480`

```cpp
m_accumulator += dt;
while (m_accumulator >= m_fixedDt && steps < kMaxSubstepsPerTick) { … }
if (m_accumulator >= m_fixedDt) {
    m_accumulator = 0.0f; // substep cap reached: drop the excess
}
```

`kMaxSubstepsPerTick == 8` and `fixedDt` is sanitised to `[1/1000, 1/20]`
(`:76`). At the default 1/60 that is 133 ms per `Step()`; any host frame longer
than 133 ms (below 7.5 FPS) **permanently loses** the leftover time. Over a
stall the reload timer (`m_reloadTicks`, `:518`) and the fire cooldown
(`m_cooldownTicks`, `:518`) run slower than wall-clock, and the weapon state
diverges from an identical run on a 60 FPS host — a determinism break for a
module whose header contract is "Two sims built from the same tuning, stepped
with the same dt sequence, are bit-identical". The same pattern discards time in
`SetFixedDt()` (`:191`, `m_accumulator = 0.0f`).

Fix: clamp instead of dropping — carry the remainder into the next `Step()`
only up to `maxSubstepsPerFrame * fixedDt`, and expose the drop count so a host
can detect that it is missing frames (rather than silently diverging).

## P20 — Projectile: grenades ignore maxRange (LOW)

`src\Gameplay\Weapons\Projectile.cpp:197`

```cpp
if (m_active && m_tuning.type != ProjectileType::Grenade
    && m_tuning.maxRange > 0.0f && m_traveledDistance >= m_tuning.maxRange) {
```

The `type != Grenade` exemption means a thrown grenade only ever expires by
fuse or `maxLifetimeSeconds`. There is no comment explaining the exemption and
no tuning flag to re-enable it.

Fix: either remove the exemption (so every projectile honours `maxRange`) or
make it an explicit `bool ignoresRange` on `ProjectileTuning` with a comment.

## P21 — WorldStreamer statistics bucket (LOW)

`src\World\Streaming\WorldStreamer.cpp:157`

```cpp
if (previous == StreamTier::Unloaded)      ++m_stats.loadedThisUpdate;
else if (current == StreamTier::Unloaded)  ++m_stats.unloadedThisUpdate;
else if (current < previous)                ++m_stats.promotedThisUpdate;
else                                        ++m_stats.demotedThisUpdate;
```

`previous == current` falls into the final `else` and is counted as a demotion.
`ApplyTier()` is called from `Update()` (`:226`) for every entity whose tier
differs, so the common case is fine — but any caller that re-applies a tier
(e.g. a hysteresis re-evaluation, or `Unregister` → re-`Register`) inflates
`demotedThisUpdate` and the editor's streaming panel reports phantom demotions.

Fix: add an explicit `if (previous == current) { /* no change */ }` branch.

## P22 — LayerBit returns kAllLayers for invalid kinds (LOW)

`src\World\Streaming\SpatialOctree.h:26`

```cpp
return index < static_cast<std::uint32_t>(EntityKind::Count)
    ? (1u << index)
    : kAllLayers;
```

Falling back to `kAllLayers` means an out-of-range `EntityKind` (from a
deserialised save, or a cast of garbage) matches **every** layer mask, so a
corrupt entry can never be filtered out and silently pollutes every query.
Falling back to `0` would make it invisible, which is the safe direction.

Fix: return `0u` (or assert and clamp to `EntityKind::Building`).

## P23 — MatrixPerspectiveFov has no degenerate guard (LOW)

`src\Core\Math\AGMath.h:452`

```cpp
result.m[2][2] = farPlane / (farPlane - nearPlane);
result.m[2][3] = -(farPlane * nearPlane) / (farPlane - nearPlane);
```

`near == far` (or `far < near`) divides by zero and produces Inf/NaN in the
projection matrix, which then propagates into every `TransformPoint` and into
the `FrameCB` upload. A zero `aspectRatio` is guarded
(`std::max(aspectRatio, 1.0e-4f)`, `:453`) and so is the FOV
(`std::max(verticalFovRadians, 1.0e-3f)`, `:451`) — only the depth range is not.

Fix: `const float depth = std::max(farPlane - nearPlane, 1.0e-4f);` (or return
identity and let the caller report the error).

## P24 — IntersectRayAabb inside-origin hit (LOW)

`src\Core\Math\AGMath.h:590`

The slab loop only raises `tMin` when `tNear > tMin` and only records an axis
when it does. If the ray origin is inside the box, every `tNear <= 0`, so
`tMin` stays `0`, `hitAxis` stays `-1`, and the function falls through to:

```cpp
result.hit = true;
result.distance = tMin;          // 0
result.point = ray.At(tMin);     // the origin itself
result.normal = -Normalize(ray.direction);
```

Callers that treat "hit at distance 0" as a ground contact —
`PlayerCollisionWorld::Raycast` (`PlayerController.cpp:103`) and the terrain
picking path — snap to a point that is *inside* the solid, and report a normal
that points along the ray rather than out of the surface.

Fix: if `hitAxis < 0` after the loop, return a miss (the origin is inside the
box; an inside-origin query is a different, explicit API), or pick the exit-face
axis from `tFar`.

## P25 — Quat::FromEuler vs MatrixRotation (LOW)

`src\Core\Math\AGMath.h:234`

```cpp
static Quat FromEuler(float pitch, float yaw, float roll) noexcept {
    const Quat qx = FromAxisAngle({1,0,0}, pitch);
    const Quat qy = FromAxisAngle({0,1,0}, yaw);
    const Quat qz = FromAxisAngle({0,0,1}, roll);
    return qy * qx * qz;
}
```

`AGMath.h:360`–`:392` separately defines `MatrixRotationX/Y/Z` for the same
pitch/yaw/roll triple. `qy * qx * qz` (yaw outermost) and the matrix product the
renderer builds are not the same rotation, so any code that mixes the two —
recoil via quaternion (`WeaponTuningV22.cpp:301`), camera basis via matrix —
gets subtly different orientations. `Quat::Rotate()` (`:302`) also assumes a
unit quaternion, and `FromEuler` only produces one when the three axis-angle
factors are individually unit (they are, by construction, so this is latent
rather than live).

Fix: document the exact order next to `FromEuler`, add a unit test that pins
`FromEuler(p,y,r)` against `MatrixRotationY * MatrixRotationX * MatrixRotationZ`,
and add a `[[nodiscard]] Quat Normalized()` call at the end of `FromEuler`.

## P26 — MoveTowards drops the maxDelta sign (LOW)

`src\Core\Math\AGMath.h:243`

```cpp
if (std::abs(target - current) <= maxDelta) return target;
return current + std::copysign(maxDelta, target - current);
```

`std::copysign(x, y)` returns the **magnitude of `x`** with the **sign of `y`**,
so the sign of `maxDelta` is discarded entirely: `MoveTowards(0, 1, -0.5)`
returns `+0.5` — it advances toward the target by 0.5 rather than being rejected
or clamped. All current call sites (`Weapon.cpp:251`, `WeaponTuningV22.cpp:442`,
`:452`) wrap the delta in `std::max(0.0f, …)` already, so the bug is currently
harmless, but the helper silently accepts a negative step.

Fix: `const float step = std::max(0.0f, maxDelta);` at the top and use `step`.

---

## Round 1–3 notes (what else was read, and why it is not in the table)

The full three-dump sweep was completed. The following areas were read in full
and are recorded as *no defect found beyond the 26 above* (or as notes, not
findings), so the next round does not have to re-read them:

**Physics (round 2 focus, full read).**
`ActiveRagdoll.h` (dump3:44612), `Suspension.{h,cpp}`, `VehicleDamage.{h,cpp}`,
`VehicleHandling.{h,cpp}`, `Buoyancy.{h,cpp}`, `WaterHeight.{h,cpp}`,
`WaterQuads.{h,cpp}` (dump3:44826–45028), `BuoyancyV22.{h,cpp}`
(dump1:36649 / dump3:45029), `ActiveRagdoll.cpp` (dump1:36059),
`PropDestruction.{h,cpp}` (dump1:35911). Vehicle/water placeholder debt is
covered by P15; `ReHumanPhysics.{h,cpp}` by P4/P5.

**Physics-adjacent core, full read.** `AGMath.h` (dump2:31792) — Vector3/Quat/
Matrix/Aabb/Ray/plane/sphere/capsule/segment intersections, `Hash32`,
`HashCombine`, `DeterministicRng`: P23, P24, P25, P26 plus
`Aabb::Contains(const Aabb&)` (`:503`) and `Overlaps` (`:509`) do not validate
their argument, and `CapsuleOverlapsAabb` (`:604`) expands the box by the radius
and sweeps the segment, which is conservative but not exact.
`EngineTypes.h`, `SpatialSpline.h`, `SceneSerializer.h`,
`ProjectSerializer.h`, `LPPE.h`, `ModelHierarchy.h`, `PropLibrary.h`,
`BaseBuilding.{h,cpp}`, `QualityPresets.{h,cpp}`, `EditorApp.h`,
`EditorMain.cpp`, `EditorWorkspace.h`, `GameplayMath.h`, `Weapon.h`,
`Projectile.h`, `Explosion.h`, `ProceduralAnimator.{h,cpp}`, `TimeCycle.{h,cpp}`,
`WeatherSystem.{h,cpp}`, `AtmosphereMath.h`, `CameraMath.h`,
`GameplayCamera.{h,cpp}`, `CameraEffects.{h,cpp}`, `AIMath.h`, `Perception.{h,cpp}`,
`TaskFSM.{h,cpp}`, `RoadNetwork.{h,cpp}`, `PopulationSpawner.{h,cpp}`,
`TrafficVehicle.{h,cpp}`, `AudioV22.{h,cpp}`, `GridNav.{h,cpp}`,
`SpatialOctree.{h,cpp}`, `WorldStreamer.{h,cpp}`, `WorldMath.h`,
`TerrainSystem.{h,cpp}`, `ProceduralFoliageSystem.cpp`,
`ProceduralTreeGenerator.{h,cpp}`, `ReHuman{Types,Skeleton,Groom,Materials,
Mesh,Physics,Serializer,Animator,Lod,Character}.{h,cpp}`, `PickupSpawner.{h,cpp}`,
`MissionRunner.{h,cpp}`, `BallisticsV22.{h,cpp}`, `WeaponTuningV22.{h,cpp}`,
`BridgeGenerator.{h,cpp}`, `InteriorGenerator.{h,cpp}`, `StreetFurniture.{h,cpp}`,
`DistrictTheming.{h,cpp}`, `CityStyleProfile.{h,cpp}`, `LPPE.cpp`,
`LPPEGpuMesh.cpp`, `ModelHierarchy.cpp`, `OpenWorldProject.cpp`,
`OpenWorldScene.cpp`, `TerrainSystem.cpp`, `FoliageSystem.{h,cpp}`,
`WorldPartition.{h,cpp}`, `SoundManager.{h,cpp}`, `ModelImporter.{h,cpp}`,
`InteractiveWorldMap.{h,cpp}`, `RockstarCamera.h`, `D3D12Device.h`,
`DebugLineBatcher.cpp`, `Renderer.cpp`, `ReHumanPanel.cpp`, `WheelSlicer.cpp`.

**Shaders, full read.** `AG3DCommon.hlsli`, `BuildingPBR.hlsl`,
`ProceduralWater.hlsl`, `PropPBR.hlsl`, `ReHuman{Cloth,Skin}.hlsl`,
`SkyShaderSource.h`, `TerrainSandSimulation.hlsl`, `TreeFoliage.hlsl`,
`WaterSimulation.hlsl`, `AtmosphereSky.hlsl`, `CloudComposite.hlsl`,
`Overlay.hlsl`, `PhotorealWeathering.hlsl`, `PostProcess.hlsl`,
`ReHuman{Eye,Hair}.hlsl`, `RoadPBR.hlsl`, `Terrain.hlsl`, and the whole `v22\`,
`v22fx\`, `v22rh\`, `v22ui\` set (GLSL-side defects were assigned to round 1 /
B16 and are not duplicated here).

**Vendor code, spot-checked and excluded.** `imgui.h`, `imgui_internal.h`,
`imgui_widgets.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`,
`imgui_impl_dx12.{h,cpp}`, `imgui_impl_win32.{h,cpp}`, `imstb_rectpack.h`,
`imstb_textedit.h`, `imstb_truetype.h`, `stb_image.h`, `imconfig.h`. These are
unmodified upstream copies; no AG3D-specific defect was found.

**Tests, full read.** `AI_tests.cpp`, `Atmosphere_tests.cpp`,
`BuildingGenerator_tests.cpp`, `Camera_tests.cpp`,
`CityRoadGridGenerator_tests.cpp`, `GameplayWeapons_tests.cpp`,
`LPPE_tests.cpp`, `ModelHierarchy_tests.cpp`, `OpenWorldProject_tests.cpp`,
`OpenWorldScene_tests.cpp`, `Player_tests.cpp`, `ProceduralFoliage_tests.cpp`,
`Ragdoll_tests.cpp`, `ReHuman_tests.cpp`, `SceneSerializer_tests.cpp`,
`Streaming_tests.cpp`, `TerrainPartition_tests.cpp`,
`WaterSimulation_tests.cpp`, `v22_feature_tests.cpp`, `v22c_audio_tests.cpp`,
`v22d_streaming_tests.cpp`, `v22e_bench_tests.cpp`, `v22f_gameplay_tests.cpp`,
`v22g_presets_tests.cpp`, `v22h_weapons_tests.cpp`, `v22i_buoyancy_tests.cpp`,
`v22k_nav_tests.cpp`, `v22m_props_tests.cpp`, `v22pcg_tests.cpp`,
`v22pcgd_tests.cpp`, and the whole `v22r_*_tests.cpp` family already on disk.

Notable test-side observations (not counted as source defects):

* `Ragdoll_tests.cpp:2012` still carries live `std::cerr` debug scaffolding and
  a 90-frame loop whose only assertion is a 35% rest-length tolerance — this is
  the suite that `docs\TESTS_v22.md` records as failing.
* `v22i_buoyancy_tests.cpp` pins `kGoldenTrajectoryHash = 0x3de13ce84c26ddaf`,
  which is exactly what locks P1 in place; the golden must be regenerated with
  the fix.

## Security round (round 2, second pass)

Re-audited in the same sweep; nothing in physics crosses a trust boundary.

* **No untrusted input reaches physics.** Every physics entry point takes
  tuning PODs or already-validated values. The serialisation-boundary code
  (`SceneSerializer`, `ProjectSerializer`, `OpenWorldProject`) validates counts,
  ranges, finite-ness and version before use, and rejects unknown archive
  versions and corrupt section ranges (verified against
  `SceneSerializer_tests.cpp:2297`–`:2345`, which encodes the v1 legacy path and
  both corrupt cases).
* **Determinism is intact in simulation code.** No `rand()`, `srand()`,
  `std::random_device`, `std::mt19937`, `time()`, `GetTickCount()` or
  `std::chrono` anywhere under `src\` other than the editor/main-loop timing
  (`EditorMain.cpp` frame pacing, `EditorApp.cpp` UI timing), which
  `ENGINE_DOCS.md:4` isolates from simulation.
* **No new format-string or buffer primitives in physics.** The `vsprintf`
  findings from the earlier network-module audit do not apply to this tree —
  those files are not present.
* **Latent (not reachable from v22):** `DebugLineBatcher` and `Renderer.cpp`
  (P16/P17) are memory-corruption class defects; if either file is ever wired
  into the editor they become remote-code-execution-class through a malformed
  mesh. They should be fixed or deleted rather than left as audit debt.
* **Hardening note for P6/P10/P14/P24:** all four are "garbage in → NaN out"
  paths. A `[[nodiscard]]`/`assert` or a sanitising entry point would keep NaN
  from ever reaching the GPU or a save file.

## Fix order (risk-ranked, safest first)

1. **P16, P17** — memory corruption in dead renderer code; fix or delete. No
   simulation behaviour changes, so they cannot regress a golden hash.
2. **P11, P4, P5** — player step-up ray range, hair root and hair constraint
   bookkeeping. Localised, no cross-module state.
3. **P2, P1, P3** — buoyancy wave following, wave time, sub-step clamp. These
   three must land together and regenerate the `v22i_buoyancy_tests` golden
   hash and `docs\BUOYANCY_v22.md` in the same commit.
4. **P6, P7, P8, P9, P10** — the ragdoll cluster. P7 is the one that may move
   `ragdoll_tests`; do it separately and measure.
5. **P19, P20, P18** — projectile/weapon determinism; regenerate the
   `v22h_weapons_tests` goldens with these.
6. **P13, P14, P15** — PropDestruction and the vehicle placeholders. P15 needs
   a decision (implement vs. delete) before any code change.
7. **P12, P21, P22, P23, P24, P25, P26** — contract/hygiene fixes with no
   behavioural surface; safe to batch.

## Verification

```bat
cl /std:c++20 /EHsc /W4 AG3dC++\v22r_b17_tests.cpp
v22r_b17_tests.exe                      rem exit 1 today; 0 after all fixes
python AG3dC++\tools\v22\shader_matrix.py
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
cmd /c AG3dC++\tools\v22_verify.cmd
```

Expected after the fixes: `v22r_b17_tests` exits 0 (all 12 source gates green,
all 5 contract checks green, all 17 "bug reproduced" checks inverted into their
contract counterparts), and the v22 ctest suite stays at its recorded baseline
count.

*End of REVIEW_v22_b17.md.*

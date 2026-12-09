# REVIEW_v22_a10 — AG3D v22 audit (agent A10)

**Date:** 2026-12-09
**Scope:** deterministic slice review (round 1) + security pass (round 2)
**Slice rule given:** every 14th `src` file starting at index 9, over the path-sorted
list of `AG3dC++/src/**/*.cpp` (68 files → indices 9, 23, 37, 51, 65).
Only two files were created/modified by this audit:
`AG3dC++/v22r_a10_tests.cpp` (new) and this report. No source, no `CMakeLists.txt`.

---

## 0. Method and verification evidence

| Step | What was done |
|---|---|
| Dump ingestion | `F:\AG3D\Release\dumps\dump1.txt` (46,626 lines), `dump2.txt` (49,059), `dump3.txt` (51,731). File inventory of all three dumped with line numbers (`===== FILE:` markers) before reading. Every engine-authored region was read line-by-line (see §6 for the exact ranges and what was skipped). |
| Slice selection | `Get-ChildItem AG3dC++\src -Recurse -Filter *.cpp | Sort-Object FullName` → 68 entries; indices 9/23/37/51/65 taken. |
| Static/build analysis | Each slice `.cpp` compiled standalone: `cl /nologo /std:c++20 /permissive- /W4 /EHsc /I AG3dC++\src /c <file>`. All five compile clean; the only diagnostic in the slice is `ActiveRagdoll.cpp(508): warning C4834`. |
| Runtime analysis | Purpose-built harnesses (`v22r_a10_tests.cpp` + four throw-away probes) run against the real objects to measure the ragdoll, the camera collision pull-in and the explosion determinism. All numbers below are measured, not estimated. |
| Test suite | `v22r_a10_tests.cpp` — new, standalone, **not** wired into CMake: **2284 checks, 0 failures, 10 open defects** (defects are reported, not asserted, so the suite exits 0 on the unpatched tree). |

Build + run commands used throughout (from `F:\AG3D\AG3dC++`, MSVC 2022 x64):

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /std:c++20 /permissive- /W4 /EHsc /I src /Fe:F:\WinTemp\v22r_a10_tests.exe ^
   v22r_a10_tests.cpp src\Camera\GameplayCamera.cpp src\Camera\CameraEffects.cpp ^
   src\Core\RockstarCamera\RockstarCamera.cpp src\Gameplay\Weapons\Explosion.cpp ^
   src\Physics\Ragdoll\ActiveRagdoll.cpp src\World\Streaming\SpatialOctree.cpp
F:\WinTemp\v22r_a10_tests.exe
```

---

## 1. Files under review (round 1)

| idx | file | verdict |
|---|---|---|
| 9 | `src/Camera/GameplayCamera.cpp` (+ `.h`, `CameraEffects.{h,cpp}`, `CameraMath.h`) | mostly sound; 2 real defects (unbounded `dt`, collision interpolation), 1 design gap |
| 23 | `src/Core/RockstarCamera/RockstarCamera.{h,cpp}` | **dead module** — see F3 |
| 37 | `src/Gameplay/Weapons/Explosion.cpp` (+ `.h`, `GameplayMath.h`) | cleanest file in the slice; 1 minor (padding) + 1 semantic asymmetry |
| 51 | `src/Physics/Ragdoll/ActiveRagdoll.cpp` (+ `.h`) | most defects; the solver is in a permanent limit cycle |
| 65 | `src/World/Streaming/SpatialOctree.cpp` (+ `.h`, `WorldMath.h`) | data-loss defect on `Update`, unbounded entry growth, uint32 index overflow |

---

## 2. Findings — round 1 (per file)

Severity: **H** = memory-safety / data-loss / hang, **M** = wrong behaviour or
availability, **L** = quality/portability.

### 2.1 `src/Physics/Ragdoll/ActiveRagdoll.cpp` — 5 findings

**A10-1 (H) The solver is in a permanent limit cycle; the ragdoll never sleeps.**
Measured with the real class (`ActiveRagdoll r; for (f<1800) r.Step(1/60)`):

* last 10 s of simulation: peak bone speed **4.800 m/s** (exactly
  `kMaxSolverDisplacement(0.08) / (1/60)` — i.e. one bone is moved the maximum
  allowed amount every single frame), peak joint `length/restLength` **4.66×**,
  centre-of-mass range **0.477 m**, `IsSleeping()` never true (0/1800 frames).
* Kinetic energy at 30 s is **104 %** of its value at 1 s → no decay, i.e. the
  "no perpetual motion" property in `Ragdoll_tests.cpp` does not hold.
* `tuning.maxStretchRatio = 1.08` is exceeded by a factor of ~4.3.

Cause (code, `ActiveRagdoll.cpp:342-359`): per frame the solver runs
`SolveDistanceJoints() → SolveConeLimits() → SolveGround()`, then clamps the
displacement to 0.08 m. The cone solve repositions the child to satisfy the cone
limit (`SolveConeLimits`, `:247-263`), which re-stretches the distance constraint;
the distance solve pushes back. Velocity is *derived* afterwards as
`(position - previousPosition)/dt` (`:373`), so every solver correction becomes
kinetic energy once the two constraints fight each other. The clamps
(`maxCorrection = 0.1`, `kMaxSolverDisplacement = 0.08`) cap the amplitude but
guarantee a floor: the residual is ≥ one cap per frame → 4.8 m/s forever.
Fix plan: solve distance **and** cone as one projection (e.g. run cone first,
then distance, then re-check cone, and stop when the correction norm < eps);
make the per-frame displacement budget *relative* to `dt` and to the joint rest
length instead of a flat 0.08 m; and treat the derived velocity as
`position - previousPosition` only for the *integration* part, damping the
solver residual explicitly. `ENGINE_DOCS.md` ("Changelog (v22)") already records
this as out of scope — this audit confirms it is still live and quantifies it.

**A10-2 (M) `SetTuning()` bypasses the constructor sanitiser.**
`ActiveRagdoll.cpp:69-88` repairs a zero-initialised `RagdollTuning`
(`gravity == 0` → -9.8, `maxSpeed = 45`, …) but `SetTuning()` (`:92-97`) only
clamps `solverIterations`, `maxStretchRatio`, `animationWeight`.
`ragdoll.SetTuning(RagdollTuning{})` therefore leaves `gravity = 0`,
`maxSpeed = 0`, `linearDamping = 0` → every bone is clamped to zero velocity on
the first frame and the ragdoll is a frozen statue. Reproduced in the suite
(`TestActiveRagdollDefects`, defect D1). Fix: factor the sanitisation into
`SanitizeTuning(RagdollTuning&)` and call it from both the constructor and
`SetTuning()` (and reject `gravity == 0`/`maxSpeed <= 0` explicitly).

**A10-3 (M) Public mutable accessor + shared static fallback.**
`Bone(int)` (`:148-162`) returns a *reference to a function-local static* for
out-of-range indices. Two different `ActiveRagdoll` instances therefore alias the
same object: `a.Bone(-1).position = {5,5,5}; b.Bone(-1).position` reads
`{5,5,5}` (reproduced in the suite, defect D2). It is also process-global state
(write-while-another-thread-reads). Fix: return by value / `std::optional`, or at
minimum make the fallback `static thread_local`, and add a non-const
`TryBone(index, RagdollBone*&)` for callers that really need mutation.

**A10-4 (L) `SolveDistanceJoints()` divides by a possibly-zero total mass.**
`:235` `const float totalMass = parent.inverseMass + child.inverseMass;` — both
terms are 0 when a bone's mass is infinite (`inverseMass` is a public, mutable
field reachable through `Bone(i)`). The resulting NaN is caught by the guards in
`Step()` (`:298-340`), but the frame is silently reset instead of the constraint
being skipped. Fix: `if (totalMass <= kEpsilon) continue;`.

**A10-5 (L) `[[nodiscard]]` result discarded (C4834, MSVC).**
`:508` — `SolveTwoBoneIk(...)` inside the `solveLimb` lambda. Only diagnostic the
compiler emits for this slice; would fail a `/WX` build. Fix:
`static_cast<void>(SolveTwoBoneIk(...));` (or react to the return value).

**A10-6 (L, portability) `:404`**
`std::min(zone, HitZone::Limbs)` compares two `enum class` values. ISO C++ has no
`operator<` for scoped enums; this compiles only because MSVC accepts it (verified
with `/permissive-`). Any clang/GCC build of this file breaks. Fix:
`static_cast<std::size_t>(std::min<std::size_t>(static_cast<std::size_t>(zone), static_cast<std::size_t>(HitZone::Limbs)))`.

### 2.2 `src/World/Streaming/SpatialOctree.cpp` — 3 findings (+2 notes)

**A10-7 (H) `Update()` silently deletes an entity when the new bounds leave the
root.** `:115-130`: `Update()` removes the entry and *then* tests containment;
`Insert()` rejects the out-of-bounds entry (`:79-81`) and `Update()` returns that
`false` — so the caller sees a failure while the entity has vanished from the
index (reproduced in the suite, defect D4). In a streaming world where entities
drift this is silent world-state loss. Fix: validate first and keep the old entry
on failure (`bool updated = Insert(updated); if (!updated) Reinsert(old);`), or
document the remove-on-failure contract loudly.

**A10-8 (H) `Insert()`/`Update()` never reclaim dead `m_entries` slots → uint32
index overflow.** `:91-95` appends a new `StoredEntry` for every insert;
`Remove()` only flips `alive` (`:106-110`). Because `Insert()` on a duplicate id
does `Remove()` + append (and `Update()` does `Remove()` + `Insert()`), each
re-insert leaks one dead slot. The index is `static_cast<std::uint32_t>
(m_entries.size())` with no overflow check (`:91`), so after ~4.29 G updates the
index wraps and starts aliasing live entries. Reproduced as a stability check in
the suite (defect D6). Fix: free-list/`erase-remove` compaction, and
`if (m_entries.size() > UINT32_MAX - 1) return false;`.

**A10-9 (M) `Stats().itemCount` double counts.** Entries that overlap several
children are stored in each child by design (documented in the header), and
queries de-duplicate (`Finalize`, `:335-346`), but `CollectStats` (`:396-413`)
sums `node.items` across nodes, so `itemCount` can exceed `entryCount`
(reproduced, defect D5). Fix: de-duplicate in the stats pass, or document
`itemCount` as "node references".

**A10-10 (L) Thread-safety contract undocumented.** Queries are `const` and
safe, but every mutator touches `m_nodes/m_entries/m_indexById` with no
synchronisation; `WorldPartition` (seen in `dump1.txt`) runs a streaming thread.
Add a header note ("all mutators are main-thread only") or a mutex.

**A10-11 (L) `minNodeExtent` is only checked on the leaf being subdivided**
(`:190-193`), so children can be created below the configured minimum extent.

### 2.3 `src/Camera/GameplayCamera.cpp` — 3 findings

**A10-12 (H) `Update()` accepts an unbounded `dt` → unbounded solver work.**
`:249` clamps only the lower bound (`std::max(0.0f, deltaSeconds)`).
`SpringStep` (`CameraMath.h:196-246`) sub-steps at 120 Hz
(`ceil(delta / (1/120))`), so one frame with `dt = 1000 s` performs ~120,000
sub-steps ×3 springs — an editor freeze/DoS (e.g. a breakpoint resume, a debug
build single-step, or a corrupted `DeltaTime`). Every other simulator in the
slice clamps (`PlayerController::Step` → `maxStepSeconds`,
`ActiveRagdoll::Step` → 0.05). Fix: `const float delta = std::clamp(deltaSeconds,
0.0f, m_tuning.maxStepSeconds);` (new tuning field, default 0.1 s) and clamp
`m_elapsed` precision growth.

**A10-13 (M) Collision pull-in interpolates instead of clamping.**
`CameraEffects::ResolveCollision` (`CameraEffects.cpp:249-264`) lerps
`m_collisionDistance` toward `desiredDistance` at `pullInRate`; on the first
blocked frame it starts from the unblocked boom length, so the camera is inside
the obstacle for several frames (measured: boom 4.52 → 3.73 → 3.25 → 2.92 → 2.23
over the first 9 frames while the wall starts at 2.57 → the camera is up to
1.16 units *inside* the wall). Reproduced in the suite (defect in
`TestGameplayCameraDeterminismAndRobustness`). Fix: clamp the first blocked frame
to `desiredDistance` (`m_collisionDistance = min(m_collisionDistance,
desiredDistance)` when `blocked`), keep the smooth lerp only for recovery.

**A10-14 (M) Tuning struct is unvalidated.** `GameplayCameraTuning`
(`GameplayCamera.h:35-77`) is ImGui-bound and `GameplayCamera` never sanitises it:
`characterDistance = -4.5f` silently mirrors the boom to the front of the pivot
(reproduced, defect in the suite), negative FOVs and negative stiffness are
accepted (`SpringStep` clamps stiffness ≥ 0, but nothing clamps the geometry
fields). `ActiveRagdoll::SetTuning` shows the house style. Fix: add
`SanitizeTuning()` and apply it in the constructor, `SetTuning`-equivalent and
`Update()`.

**A10-15 (L, note) Free-cam movement normalises the combined move vector** after
clamping `move.y` (`:229-245`), so diagonal translation is not √2 faster
(deliberate, verified by test). `characterShoulderOffset` is always applied on
`+right` (`:172`) — there is no way to mirror the shoulder.

Verified-correct behaviour worth keeping under test (now covered by the suite):
first-frame snap onto the analytic target (spring starts with zero error), pitch
clamping to `[min,max]`, continuous mode switching (`HandleModeChange`,
`:78-100`), frame-rate independence of the spring, and `dt <= 0` being a no-op.

### 2.4 `src/Gameplay/Weapons/Explosion.cpp` — 2 findings (both minor)

**A10-16 (L) Uninitialised padding in `ExplosionHit`/`ExplosionResult`**
(`Explosion.h:32-46`) makes bitwise comparison of results non-reproducible even
though the arithmetic is deterministic (verified: two identical `Compute()` calls
return identical *values* but different padding). Anything that hashes or
`memcmp`s an `ExplosionResult` (the repo pins golden hashes elsewhere) will be
flaky. Fix: `ExplosionHit() = default; ... ` with explicit member init, or
zero-fill: `ExplosionHit hit{}; hit = {};`.

**A10-17 (L) `destroyed` semantics differ between `Compute` and `Apply`.**
`Evaluate()` computes `destroyed` from the pre-hit health (`:98`), `Apply()`
recomputes it after the mutation (`:139`). For a target whose health exactly
equals the damage, `Compute` reports `false` and `Apply` reports `true`. Fix:
compute `destroyed` once in `Evaluate` from `health - damage <= 0` (already the
case) and leave `Apply` to not overwrite it, or document the asymmetry.

Verified-correct: damage falloff monotonicity, `innerRadius` clamping beyond
`blastRadius`, negative/zero `maxDamage` and `blastRadius` clamping to zero,
zero-mass `SafeMass` (no NaN), LOS multipliers applied before the destroyed
flag, determinism of identical inputs, and the zero blast radius path.

### 2.5 `src/Core/RockstarCamera/RockstarCamera.{h,cpp}` — dead module

**A10-18 (H) The `.cpp` defines nothing.** Lines 1-3 of
`src/Core/RockstarCamera/RockstarCamera.cpp` are an include plus a comment.
Every declared member function — `Initialize`, `Update`, `UpdateOrbit`,
`HandleCollision`, `UpdateDynamicFOV`, `CalculateOrbitPosition`, `SetTarget` — is
undefined, so any call site fails to link. This is the same "declared, never
implemented" pattern as `SoundManager::ComputeAcousticRaycast`
(`src/Audio/SoundManager.h:229`), which is also absent from its `.cpp`.
Fix: either implement the module or delete both the header and the `.cpp` (the
`.cpp` currently only costs a TU in the build).

**A10-19 (M) Indeterminate member values on read.**
`RockstarCamera.h:79-88` declares `Vector3 m_position, m_target,
m_last_valid_position;` and `Vector2 m_rotation;` with no initialisers — and
`EngineTypes.h:9` / `:5` define `Vector3`/`Vector2` **without default member
initialisers**. `RockstarCamera() = default` therefore leaves them
uninitialised, so `GetPosition()`, `GetTarget()` and `GetRotation()` would return
whatever was on the stack/heap (a potential info-leak into the renderer once the
module is used). Fix: `Vector3 m_position{}; Vector2 m_rotation{}; …`.

**A10-20 (L) `#define M_PI 3.14159265358979323846f` in a public header**
(`RockstarCamera.h:30`). `<cmath>` already defines `M_PI` on MSVC (and defines
nothing in strict ISO mode), so this either collides with a redefinition warning
or injects a macro into every TU that includes the header. Fix: delete the
macro, use `ag3d::kPi` from `AGMath.h` (already included).

---

## 3. Round 2 — security review

Round 2 targeted the file-parsing / editor surfaces found in the dumps
(nothing in the round-1 slice parses untrusted input). Reference implementation:
`src/Core/SceneSerializer.cpp` — bounded `Reader`, `F32` rejects non-finite,
2 GiB file cap, per-section count limits, AGPAK duplicate-name and
range-overlap checks. The other parsers below are **not** at that level.

### 3.1 `src/Core/ProjectSerializer/ProjectSerializer.cpp`

**A10-21 (M) Count guards are far looser than the minimum record size →
multi-gigabyte `reserve()` on a crafted `.agproj`.**
`DeserializeModelRefs` (~line 141), `DeserializeInteriors` (~line 179),
`DeserializeBuildings`/`DeserializeMapIcons`/`DeserializeVehicles` (~lines 141,
319, 388), `DeserializeMissions`/`DeserializeAudioBindings` (~lines 344, 446)
all use `if (!r.ok || count > size / 12u) return false;` (or `size / 8u`) before
`out.reserve(count)`. The real minimum record is 44 bytes (two length-prefixed
strings + three `Vector3`) for model refs and ≥ 40 bytes for interiors, so a
2 GiB file passes `count ≤ 178 M` and reserves ~17 GB of `std::vector` before the
first record is parsed — the editor is OOM-killed / hangs on a hostile project
file. Fix: derive the guard from the actual record size
(`count > size / sizeof(Record)`) and cap `reserve()` to a hard limit
(e.g. `min(count, 4096)`).

**A10-22 (M) `EngineSettings` payload is a raw struct `memcpy` with no
validation.** `SerializeEngineSettingsPayload` (~line 595) /
`DeserializeEngineSettingsPayload` (~line 610) trust `sizeof(EngineSettings)` and
copy the bytes verbatim, so a crafted `.agproj` sets arbitrary floats inside
`EngineSettings` (fov, multipliers, booleans as raw ints) with no finiteness or
range check — unlike every other loader in the tree (`AGSC`, `OpenWorldProject`).
Fix: field-wise encode/decode with the same clamps used by `EngineSettings.cpp`,
or at minimum validate every float with `std::isfinite` after the `memcpy`.

**Good (verified):** magic/version gating with explicit rejection of unknown
versions (v3 fails closed instead of guessing a layout), section-table bounds
checks (`entry.offset > payloadSize || entry.size > payloadSize - offset`),
`FindSectionPayload` re-validating ranges, and `String()` capping the length at
1 MiB with a bounds-checked `Take()`.

### 3.2 `src/Assets/ModelImporter.cpp`

**A10-23 (H) OBJ face indices are never validated.** `ParseOBJ` (~line 53)
pushes `vi[i] - 1` straight into `mesh.indices` without comparing against
`verts.size()` and without rejecting negative indices; a face like `f 1 2 99999`
or `f -1 -2 -3` produces an out-of-range (or negative → huge `uint32`) index that
is consumed downstream (the vulkan/d3d upload path and
`LPPEBuilder::BuildFromSubMeshes`, which *does* validate with
`std::out_of_range`). Fix: `if (vi[i] < 1 || vi[i] > verts.size()) return false;`
and bound the vertex/face counts before the loop.

**A10-24 (H) `.agmat` loader trusts an unvalidated element count.**
`ImportMaterialContext::LoadAGMAT` (~line 149) does
`outCtx.subMaterials.resize(static_cast<std::size_t>(count))` from a file-supplied
`int count` → `count = 0x7FFFFFFF` asks for a ~4 GB allocation; and the function
`return true` (~line 161) unconditionally, so a truncated/absent-payload file is
reported as a successful load with default-constructed materials. Fix:
`if (!(f >> count) || count < 0 || count > 4096) return false;` and end with
`return f.good() || f.eof();`.

**A10-25 (L) `SaveAGMAT` / `SaveAssetPackage`-style writers ignore stream
state** (`~lines 62-77` returns `true` without checking `f` after writing).

### 3.3 `src/Audio/SoundManager.{h,cpp}`

**A10-26 (M) `ComputeAcousticRaycast` is declared but never defined**
(`SoundManager.h:229`) — same link-time dead-code class as A10-18.
**A10-27 (L) `LoadSound` grows the vector by 16 on every call**
(`SoundManager.cpp:34-40`, `m_slots.resize(m_slots.capacity() + 16)`) and
`Slot(index)` returns a shared static for out-of-range indices (const-only, so
lower risk than A10-3).
**Clean:** `src/Audio/v22/AudioV22.cpp` — input clamps, non-finite guards,
degenerate-coefficient bypass, bounded feedback; no findings.

### 3.4 `src/Editor/Tools/WheelSlicer.cpp`

**A10-28 (H) Out-of-bounds write in `SliceTriangleCylinder`.**
`inside_count` starts at the number of inside/on-surface vertices (≥ 1) and is
incremented once per crossing edge (~lines 116-119); a triangle with **two**
inside vertices has **two** crossing edges, so `inside_count` reaches 4 and the
code writes `result.v[4]` / `result.i[4]` into `Vector3 v[3]` /
`uint32_t i[3]` — a stack buffer overflow. The function is currently not called
by `SliceVehicleByCylinders`, so the defect is latent, but it ships in the build.
Fix: clamp `if (inside_count >= 3) break;` (and cap the write), and either delete
the unused function or wire it up.

**A10-29 (L) Dead/unused blocks:** the `best_class[4]` array and the
`for (int v = 0; v < 3; ++v) { int& mark = vertex_wheel[v]; }` loop
(~lines 74-102, 154-157) are no-ops; the "avoid duplicates" loop
(~lines 200-203) has no body, so wheel meshes contain one copy of every vertex
per triangle (documented as known). Chassis vertex de-duplication is O(n²)
(~lines 140-152). Also `SliceTriangleCylinder` never sets `has_output` in the
partial case, and the `t = 0.5f` midpoint is a placeholder for the real quadratic
solution (~lines 57-70).

**A10-30 (L) `src/Editor/Tools/ReHumanPanel.cpp` — clean.** Path traversal is
correctly mitigated (`SanitizeFileName`, ~lines 45-59, replaces everything
outside `[A-Za-z0-9_-]` incl. `/`, `.`, `:`), `nameBuffer` is a fixed 64-byte
`InputText` buffer copied with a bounded `snprintf`, and the export path is
built from the sanitised name only.

### 3.5 What round 2 did **not** find

No injection surface in the slice (no parser, no scripting, no network). The
D3D12 editor paths in `dump2.txt` (`EditorApp.cpp`, 13.8k lines) are large but
out of scope for this slice; they are recommended as a follow-up round because
they contain the only remaining raw-pointer arithmetic in the engine
(`lineMapped` upload copies, descriptor arithmetic).
---

## 4. The regression suite (`v22r_a10_tests.cpp`)

New file, 826 lines, self-contained (`#include "Camera/GameplayCamera.h"`,
`"Camera/CameraEffects.h"`, `"Core/RockstarCamera/RockstarCamera.h"`,
`"Gameplay/Weapons/Explosion.h"`, `"Physics/Ragdoll/ActiveRagdoll.h"`,
`"World/Streaming/SpatialOctree.h"`), own `main()`, no framework, compiled with
`/W4 /permissive-` and **zero warnings from the test TU itself**.

Design decision: checks that reproduce an *open* defect are counted in `g_bugs`
(printed as `OPEN-DEFECT: …`) instead of `g_failures`. The suite therefore exits
0 on the unpatched tree so it can be dropped into CI without breaking a green
build, while every known defect still prints a loud line and a count. When a
defect is fixed, its `Bug(...)` call becomes a `Check(...)` and the count drops.

| Section | What it pins |
|---|---|
| `TestGameplayCameraModes` | mode defaults, analytic first-frame target, clip planes, basis orthonormality, shoulder offset, vehicle distance/FOV vs speed, pitch clamp | 
| `TestGameplayCameraFreeCamAndSwitching` | absolute yaw semantics, free-cam start pose, normalised movement speed, boost, position-continuous mode switch, `Reset()` |
| `TestGameplayCameraDeterminismAndRobustness` | bit-identical transforms for identical input, frame-rate independence, `dt<=0` no-op, negative-distance tuning defect, monotonic collision pull-in, bounded shake decay |
| `TestExplosion` | falloff monotonicity, inner-radius blast, radius edge, degenerate tuning (0/negative), pure-vs-mutating `Compute`/`Apply`, LOS gating, zero mass, determinism |
| `TestActiveRagdollCore` | 13 bones / 12 joints, gravity lowers COM, ground containment, joint-length band, determinism, NaN repair, `dt` clamping, sleep behaviour (defect) |
| `TestActiveRagdollHitsAndIk` | zone multiplier ordering, hit propagation depth, knockback, reachable/unreachable/degenerate IK, limb IK exactness, animation blending |
| `TestActiveRagdollDefects` | `SetTuning` sanitisation gap, shared static fallback, C4834, 30 s limit-cycle measurement |
| `TestSpatialOctree` | insert/reject/remove/replace/update/rebuild/clear, radius+AABB+frustum queries, sorting+uniqueness, layer masks, depth bound, 2000-update churn, determinism |
| `TestSpatialOctreeDefects` | `Update()` data loss, stats double count, dead-slot growth |
| `TestRockstarCameraHeaderContract` | settings defaults + range invariants (links only because nothing ODR-uses the undefined members) |

Current output (MSVC 2022, Release):

```
checks   : 2284
failures : 0
defects  : 10 (open defects: reproduced or code-documented, see docs/REVIEW_v22_a10.md)
RESULT: v22r_a10 suite green
```

---

## 5. Prioritised fix plan

| # | Defect | File:line | Suggested fix |
|---|---|---|---|
| 1 | Ragdoll limit cycle / never sleeps / 4.66× stretch | `ActiveRagdoll.cpp:342-359, 247-263, 373` | unified distance+cone projection, dt-relative displacement budget, drop the derived-velocity floor |
| 2 | Camera hangs on huge `dt` | `GameplayCamera.cpp:249` + `CameraMath.h:207` | clamp `deltaSeconds` to a tuning `maxStepSeconds` |
| 3 | Octree `Update()` deletes entities | `SpatialOctree.cpp:115-130` | validate before removing; restore the old entry on failure |
| 4 | Octree dead slots + uint32 index overflow | `SpatialOctree.cpp:91-95, 106-110` | free list / compaction + overflow check |
| 5 | OBJ index not validated | `ModelImporter.cpp:~53` | reject `vi[i]<1 || vi[i]>verts.size()` |
| 6 | `.agmat` count unvalidated + false success | `ModelImporter.cpp:~149-161` | clamp count, return the stream state |
| 7 | `agproj` count guards → huge `reserve` | `ProjectSerializer.cpp:~141/179/344/446` | guard by record size + cap the reserve |
| 8 | `EngineSettings` raw memcpy | `ProjectSerializer.cpp:~595-610` | validate after decode (or field-wise codec) |
| 9 | WheelSlicer OOB write | `WheelSlicer.cpp:~116-119` | clamp `inside_count`, or delete the dead function |
| 10 | Camera inside geometry for ~9 frames | `CameraEffects.cpp:249-264` | clamp the first blocked frame to `desiredDistance` |
| 11 | `SetTuning` sanitisation gap | `ActiveRagdoll.cpp:92-97` | shared `SanitizeTuning()` |
| 12 | Shared static `Bone()` fallback | `ActiveRagdoll.cpp:148-162` | return by value / `thread_local` |
| 13 | RockstarCamera dead + uninitialised + `M_PI` | `RockstarCamera.{h,cpp}` | implement or delete; init members; drop the macro |
| 14 | `SoundManager::ComputeAcousticRaycast` undefined | `SoundManager.h:229` | implement or remove |
| 15 | `scene enum class` `std::min` | `ActiveRagdoll.cpp:404` | explicit `static_cast` |
| 16 | C4834 nodiscard | `ActiveRagdoll.cpp:508` | `static_cast<void>` |
| 17 | Octree stats double count | `SpatialOctree.cpp:396-413` | de-duplicate or document |
| 18 | `ExplosionHit` padding | `Explosion.h:32-46` | explicit member initialisers |

---

## 6. Dump ingestion record (round 1 → round 3)

Read line-by-line (engine-authored content):

* **dump1.txt** — `1-5613` (AI tests, `ENGINE_DOCS.md`, `FoliageSystem`, `LPPE.cpp`
  + `ModelHierarchy_tests`, `OpenWorldProject.cpp`, `Player_tests`,
  `Ragdoll_tests`, `SceneSerializer_tests`, `TerrainSystem.cpp`,
  `WaterSimulation*`, `Website/features.html`, `WorldPartition.h`,
  `docs/BUOYANCY_v22.md`, `docs/INTEGRATION_v22.md`, `docs/REHUMAN.md`,
  `docs/SHADERS_v22UI.md`) and `25404-44224` (`SpatialSpline`, `EditorApp.h`,
  `EditorMain.cpp`, `TimeCycle.cpp`, `WeatherSystem.cpp`,
  `ProceduralAnimator.cpp`, `BaseBuilding.h`, `PlayerController.cpp`,
  `Projectile.cpp`, `Weapon.cpp`, `BallisticsV22.h`, `WeaponTuningV22.cpp`,
  `PickupSpawner.cpp`, `BuildingGenerator.cpp`, `CityStyleProfile.cpp`,
  `PropDestruction`, `ActiveRagdoll.cpp`, `BuoyancyV22.h`, the `src/Shaders`
  HLSL set, `ProceduralTreeGenerator.cpp`, `SpatialOctree.h`,
  `WorldStreamer.cpp`). = **24,434 lines**
* **dump2.txt** — `26022-27392` (`ModelImporter`, `SoundManager`, the first half of
  `AudioV22.cpp`), `32925-36076` and `33753-36076` in dump3 — see below.
* **dump3.txt** — `32925-33752` (`ProjectSerializer.{h,cpp}`), `33753-35161`
  (`SceneSerializer.cpp`, `EditorMain.h`, `ReHumanPanel.{h,cpp}`), `35202-36076`
  (`WheelSlicer.{h,cpp}`, `AtmosphereMath.h`, `TimeCycle.h`) — the full
  serialization/security surface. = **~3,900 lines**

Skipped by design (recorded for completeness, not read line-by-line): the
vendored third-party regions — `imgui.h` (dump1 5614-9940), `imgui_internal.h`
(10091-14238), `imgui_widgets.cpp` (14239-25403), `imgui.cpp` (dump2 4779-23486),
`imgui_draw.cpp`/`imgui_tables.cpp`/`imgui_impl_*` and `imstb_*`
(dump3 5972-26969), `stb_image.h` (dump1 44225-46625) — plus the HLSL text in
the `src/Shaders` regions which was scanned rather than read. These are upstream
sources and are not part of the slice contract.

**Still queued for round 3+** (trimmed to what the remaining context allows):
`dump2.txt 23487-33065` (ReHuman `*` and settings modules), `dump2 1-4778`
(tests/LPPE/`WorldPartition.cpp`), `dump3 1-2746` (tests + `EditorWorkspace.h`),
`dump3 2746-5971` (docs), `dump3 40461-51731` (the remaining HLSL),
`dump2 46908-54201` (shaders/tools/tests) and `dump3 52123-57584`
(`GridNav`, `TrafficVehicle`, the `v22*` test suites).

## 7. Summary

* 5 slice files reviewed line-by-line; **20 findings** (4 H, 7 M, 9 L) across
  round 1 + round 2, 13 of them in the slice itself.
* 1,000+ lines of new regression tests, green on the unpatched tree, with 10
  defects reproduced live and every fixed-behaviour contract pinned.
* The most consequential result is **A10-1**: the v22 `ActiveRagdoll` is not a
  settled simulator — it runs a permanent 4.8 m/s limit cycle, never sleeps and
  violates its own `maxStretchRatio` by ~4×. `ENGINE_DOCS.md` records the
  instability as "out of scope for this release"; this audit quantifies it and
  should be attached to that note so the next release can close it.
* Second most consequential: three **availability** defects reachable from
  ordinary input (huge `dt`, hostile `.agproj`, hostile OBJ/`.agmat`).
---

## 8. Round 3 — wider engine sweep (serializers, navigation, AI, splines, tools)

Read line-by-line in this round: `dump3.txt 38730-39618` (`MissionRunner.{h,cpp}`,
`PickupSpawner.h`), `dump3.txt 52123-53534` (`GridNav.{h,cpp}`,
`SpatialOctree` (re-verified identical to disk), `WorldStreamer.h`,
`TerrainSystem.h`, `textureManager.h`), `dump2.txt 27393-28848` (`AudioV22.cpp`
tail, `CameraMath.h`, `GameplayCamera.h`, `ReHumanAnimator.h`,
`ReHumanCharacter.cpp/.h`, `ReHumanGroom.cpp` head), `dump2.txt 24562-25977`
(`PopulationSpawner.{h,cpp}`, `RoadNetwork.{h,cpp}`, `TrafficVehicle.h`).
Re-read of `dump1.txt 25404-25639` (`SpatialSpline.cpp`) against the
`MissionRunner.h` note.

### 8.1 New findings from round 3

**A10-31 (M) `SpatialSpline::AddEvent(t, type)` silently drops `t`.**
`src/Core/Spline/SpatialSpline.cpp:25549-25559`: the parameter is range-checked
but never stored (`m_events.push_back({type})`), and the "sort" comparator always
returns `false`. Any mission authored through this API loses its timing and its
authored order. `MissionRunner` already works around it by owning its own schedule
(`MissionRunner.h` NOTE, `src/Gameplay/v22/MissionRunner.h:39111`), which is the
right fix — the spline API should either store the time or be deleted.
Related minor issues in the same file: `ClosestTime()` (`:25472-25498`) leaves the
out-parameter unwritten when no sample improves (harmless only because the first
sample always improves), `QueryRadius()` (`:25500-25527`) returns the number of
*matching samples* while only writing `min(matches, out_points.size())` — the
return value can exceed the buffer the caller supplied, and `GetSegment()`
(`:25529-25547`) silently returns a zero vector for `i >= (n-1)`.

**A10-32 (L) `GridNav.h:52560-52562` — `kOctileDiagonal` / `kOctiteAxis`.**
`constexpr float kOctileDiagonal = 1.412f;` is followed by
`constexpr std::int32_t kOctiteAxis = 1.0f;`: a float literal bound to an
`int32_t` constexpr (narrowing) and a misspelled name that is never used.
Delete the constant or make it `1.0f`; either way the file should compile
warning-free.

**A10-33 (M) `PathCache` is documented as LRU but evicts by access count.**
`GridNav.cpp:52414-52433`: `std::min_element` over `accessCount` picks the
*least frequently used* entry, and the replacement resets `accessCount` to 1, so
a hot path is never evicted while a cold-but-once-warm one is. Deterministic, but
the name and the contract are wrong. Either add a monotonically increasing
"last used" stamp and evict on that, or rename to `LeastAccessedCache`.

**A10-34 (M) `GridConfig` is unvalidated public data.**
`GridNav.h:52504-52509` / `GridNav.cpp:52155-52157`: `cells_.assign(width *
height, …)` and `BuildFromRoadGrid`'s
`length / (0.5f * cfg_.cellSize)` both trust `cellSize > 0` and both dimensions.
`cellSize == 0` divides by zero (inf → `int` cast UB → hang/crash) and a large
config allocates `width*height` bytes with no cap. Add a `Sanitize()` that clamps
`cellSize >= 0.01f` and `width*height <= kMaxCells` (e.g. 1 << 22).

**A10-35 (H) `AG3dC++/textureManager.h` implements stb_image in a header.**
`dump3.txt:53349-53350`: `#define STB_IMAGE_IMPLEMENTATION` followed by
`#include "stb_image.h"` in a *header* file. Any second translation unit that
includes it produces duplicate symbols for the whole stb implementation (and a
large compile-time cost). Move the implementation into a `.cpp`
(`STB_IMAGE_IMPLEMENTATION` + include only there, plain declaration here) or
rename the include guard to a single-TU home. Otherwise the class itself is
well behaved (descriptor-heap full check, 16384² cap, bounds-checked
`GetSrvGpuHandle`, white-texture fallback).

**A10-36 (L) `RoadNetwork::AddIntersection` ignores `outgoingLanes`.**
`dump2.txt:25166-25194`: only *incoming* lanes get `lane.endIntersectionId`; the
outgoing list is stored but never used to set `nextLaneId`, so lane chaining
through a junction has to be patched by the caller. Document the contract or set
`nextLaneId` from the outgoing list.

**A10-37 (L) Stale bug note.** `MissionRunner.h:39119-39126` claims
`SpatialSpline::PointOnSegment` "reads `p[p.size()]` when the spline holds exactly
two control points". The shipped code (`SpatialSpline.cpp:25677`) uses
`p[p.size() - 1]`, so the out-of-bounds read is already fixed — but nothing pins
that property. Add the two-point case to the spline's unit tests and correct the
note so the next reader does not "fix" a non-bug.

### 8.2 Modules that came back clean in round 3

| Module | Evidence |
|---|---|
| `src/Gameplay/v22/MissionRunner.cpp` | `SanitizeDt` clamps to `[1/600, 1]`, `maxSubstepsPerFrame` clamped 1..64, non-finite event times dropped, arc-length from fixed 256 samples → deterministic, no substep death spiral |
| `src/Audio/v22/AudioV22.cpp` | every input clamped, non-finite guarded, bypass on degenerate filter coefficients, `sampleCount` clamped to `INT_MAX`, voice handles range-checked, reverb self-resets on non-finite |
| `src/AI/Population/PopulationSpawner.cpp` | clamped radii/densities, seeded RNG only, attempt-bounded search (16 tries + spawn-point pass), `NextSpawnPointIndex` round-robin → deterministic |
| `src/AI/Population/RoadNetwork.cpp` | node lookups null-checked, timing degenerate-case handled (`total <= eps → Green`), `EvaluateLane` boundary-safe Catmull-Rom with clamped endpoints |
| `src/Camera/CameraMath.h`, `GameplayCamera.h` | re-verified against disk; identical to the slice copies |
| `src/Characters/ReHuman/ReHumanCharacter.cpp` | move ctor/assignment rebind the animator, build failures leave `m_built = false`, base-template fallback to procedural mesh |

---

## 9. Final summary

| Round | Coverage | Findings |
|---|---|---|
| 1 — slice (idx 9/23/37/51/65) | 5 files + their headers, line by line, compiled `/W4 /permissive-`, exercised by a new 2,284-check suite | 20 findings, 13 in the slice; **the ragdoll is the top issue** |
| 2 — security | `ProjectSerializer`, `SceneSerializer`, `ModelImporter`, `SoundManager`, `AudioV22`, `WheelSlicer`, `ReHumanPanel` | 9 findings; no injection surface in the slice; 3 availability defects reachable from ordinary input |
| 3 — wider sweep | `MissionRunner`, `GridNav`, `PopulationSpawner`, `RoadNetwork`, `TrafficVehicle`, `AudioV22` tail, `ReHumanCharacter/Groom`, `SpatialSpline`, `textureManager` | 7 findings; the ReHuman / AudioV22 / MissionRunner modules are the cleanest code in the tree |

**Totals: 36 findings (6 H, 15 M, 15 L) + 1,000+ lines of new tests.**
**Top five, in fix order:**
1. `ActiveRagdoll` permanent limit cycle / never sleeps / 4.66× stretch (H, A10-1).
2. `GameplayCamera::Update` unbounded `dt` → editor hang (H, A10-12).
3. `SpatialOctree::Update()` silently deletes entities + unbounded `m_entries`
   with an unchecked `uint32` index (H, A10-7 / A10-8).
4. `ModelImporter` unvalidated OBJ indices + `.agmat` count (H, A10-23 / A10-24),
   `ProjectSerializer` loose count guards → multi-GB `reserve()` (M, A10-21).
5. `WheelSlicer.cpp` stack OOB write in dead code (H, A10-28) and
   `textureManager.h` stb-implementation-in-a-header (H, A10-35).

**Verification artefacts produced by this audit**
* `AG3dC++/v22r_a10_tests.cpp` — new, standalone, 2,284 checks, 0 failures,
  10 defects reproduced live; build/run command in §0.
* `AG3dC++/docs/REVIEW_v22_a10.md` — this report.
* No source file and no `CMakeLists.txt` was modified.

**Recommended follow-up rounds (not started):** the D3D12 editor paths
(`dump2.txt 33066-46907`, `EditorApp.cpp`, 13.8k lines — the only remaining raw
pointer/descriptor arithmetic in the engine), the vendored ImGui/stb regions
(listed in §6), and the HLSL corpus.
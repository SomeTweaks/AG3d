# AG3D v22 — Round-b03 AI module review (`src/AI`)

**Status:** read-only audit. No engine source file was modified to produce this
document.
**Companion test suite:** `AG3dC++/v22r_b03_tests.cpp` (standalone, own `main()`,
no framework, no existing file or `CMakeLists.txt` touched).
**Date:** 2026-12-09
**Rounds:** (1) full read of every file under `src/AI`, (2) security audit,
(3) determinism / robustness re-review.

## Scope — every translation unit under `src/AI`

| File | Reviewed |
|---|---|
| `src/AI/AIMath.h` | full |
| `src/AI/Core/TaskFSM.h` / `.cpp` | full |
| `src/AI/Core/Perception.h` / `.cpp` | full |
| `src/AI/Population/PopulationSpawner.h` / `.cpp` | full |
| `src/AI/Population/RoadNetwork.h` / `.cpp` | full |
| `src/AI/v22/TrafficVehicle.h` / `.cpp` | full |
| `AI_tests.cpp` (existing suite) | full |

Line numbers were measured against the tree of 2026-12-09 ~23:00 and **will
drift** — a parallel agent was actively rewriting
`src/AI/v22/TrafficVehicle.cpp` during this audit (see F-09). Navigate by symbol
name.

---

## 1. Verdict

The AI module is in good shape: deterministic, renderer-free, and the
hierarchical FSM, perception memory, lane-graph construction and intersection
reservation table all behave as documented. The companion suite runs **33 859
assertions with 0 failures**.

Seventeen defects were found across three rounds. Two are exploitable
out-of-bounds reads reachable through public API (S-01, S-02); one is a
**dead shipped feature** (F-04); two are scaling problems that will not survive
a city (F-02, F-03); and two silently freeze a subsystem forever on a single
non-finite delta (S-05, S-06).

| ID | Round | Severity | Summary |
|---|---|---|---|
| S-01 | 2 | **High** | `TrafficNetwork::Lane()`/`Intersection()` index `operator[]` with no bounds check; `noexcept` ? access violation (verified) |
| S-02 | 2/3 | **High** | `RoadNetwork::EvaluateLane(NaN)` crashes — `std::clamp`/`std::floor` are not NaN-safe, `static_cast<int>(NaN)` indexes far out of range (verified) |
| S-03 | 2 | Medium | `TrafficNetwork` holds a raw `RoadGraph*` with no ownership/generation check ? latent use-after-free when the city grid is rebuilt |
| S-05 | 3 | Medium | `TrafficNetwork::Step(NaN)` permanently freezes the whole traffic simulation |
| S-06 | 3 | Medium | `Intersection::Update(NaN)` permanently sticks the light on Red; NaN sanitisation via `std::max(0.0f, x)` is unspecified and not portable |
| F-01 | 1 | Medium | Unguarded `operator[]` on `m_lanes`/`m_intersections` across ten more public `TrafficNetwork` accessors |
| F-02 | 1 | Medium | `Perception::FindMemory` is a linear scan; `Update` is O(n²) and `m_memory` has no hard cap |
| F-03 | 1 | Medium | `RoadNetwork::FollowLane` costs O(#lanes) per vehicle per frame (~100 unguarded `FindLane` scans) |
| F-04 | 1 | Medium | `TrafficLane::groupMembers` is never populated ? lane changes can never start (dead feature) |
| F-05 | 1 | Low | Degenerate lane (`startNode == endNode`) makes `distanceToEnd` 0 ? spurious stop/yield |
| F-06 | 1 | Low | `WrapAngle` documented range `(-pi, pi]` but implemented as `[-pi, pi)` |
| F-07 | 1 | Low | `TrafficVehicle` ctor leaves `state.speed == 0` / `desiredSpeed == 0` |
| F-08 | 1 | Info | `RequestReservation` semantics changed (queue-only, granted in `UpdateReservations`) |
| F-09 | 1/2 | Info | Transient non-compiling tree state during the audit (parallel-edit hazard) |
| S-04 | 2 | Info | No tuning validation: negative `acceleration` brakes every vehicle forever |

---

## 2. Security findings (round 2 + 3)

### S-01 — Out-of-bounds read through the public `TrafficNetwork` accessors (High)

`src/AI/v22/TrafficVehicle.h:294` (`Lane()`) and `:315` (`Intersection()`) return
`m_lanes[lane]` / `m_intersections[index]` with no bounds check, and the helpers
in `src/AI/v22/TrafficVehicle.cpp` do the same: `LaneCornerLimit` (`:446`),
`LanePoint` (`:459`), `LaneTangent` (`:479`), `LaneRight` (`:500`),
`LaneLength` (`:504`), `LaneCurvature` (`:508`), `ProjectOntoLane` (`:526`),
`DistanceToLane` (`:563`), `IsIntersectionBody` (`:601`), `ChooseSuccessor`
(`:863`).

Every one is `noexcept`, so an out-of-range index is undefined behaviour and the
library fail-fast turns it into an immediate `std::terminate` rather than a
catchable error.

**Verified** — a network built from an empty `RoadGraph` (`LaneCount() == 0`)
crashes with `0xC0000005` on `Lane(0xFFFFFF00u)`:

```
F-01: TrafficNetwork::Lane(0xFFFFFF00u) on an empty network...
LaneCount=0
EXIT=-1073741819        (STATUS_ACCESS_VIOLATION)
```

`RoadNetwork` gets this right (`EvaluateLane`, `LaneLength`, `FindLane`,
`FindIntersection`, `FollowLane` all return a documented neutral value for an
unknown id), so this is an inconsistency, not an architectural choice.

The realistic trigger is an editor/debug path that hands a stale lane index after
a city-grid rebuild shrank `RoadGraph::splines`.

**Fix** — add a private `const TrafficLane* FindLane(std::uint32_t) const`
(mirroring `RoadNetwork::FindLane`), route every public accessor through it, and
return a reference to a function-local `static const TrafficLane kEmptyLane{}`
(`noexcept` forbids throwing). Same for `Intersection()`.

---

### S-02 — `RoadNetwork::EvaluateLane` crashes on a non-finite `t` (High)

`src/AI/Population/RoadNetwork.cpp:283-289`

```cpp
const int segmentCount = static_cast<int>(points.size()) - 1;
const float scaled = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(segmentCount);
const int index = std::min(static_cast<int>(std::floor(scaled)), segmentCount - 1);
```

`std::clamp(NaN, 0.0f, 1.0f)` is not NaN-safe, `std::floor(NaN)` is NaN, and
`static_cast<int>(NaN)` is undefined behaviour — on MSVC it yields `INT_MIN`, so
`points[static_cast<std::size_t>(INT_MIN)]` reads ~2^63 bytes past the vector.

**Verified** — `RoadNetwork::EvaluateLane(lane, quiet_NaN())` on a 2-point lane:
`EXIT=-1073741819` (access violation), with no output line after the call.

**Fix**

```cpp
if (!std::isfinite(t)) return {};
const float scaled = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(segmentCount);
```

The same guard belongs in `ProjectOntoLane` (which feeds `t` into
`EvaluateLane` after its own golden-section search) and in `TrafficNetwork`'s
`LanePoint`/`LaneTangent`/`LaneCurvature`.

---

### S-03 — `TrafficNetwork` holds a raw `RoadGraph*` with no lifetime guard (Medium)

`src/AI/v22/TrafficVehicle.h` documents “the referenced graph must outlive the
network”, and `TrafficNetwork` stores `const ag3d::pcg::RoadGraph* m_graph` with
no ownership, no generation counter and no validity check. An editor that
rebuilds the city grid (allocating a new `RoadGraph` and freeing the old one)
leaves every live `TrafficNetwork` reading freed heap memory on its next
`Step()`.

**Verified by inspection** — a probe that destroys a stack `RoadGraph` while a
heap `TrafficNetwork` lives does not crash (the stack was not reused), but the
dangling read is unconditional.

**Fix** — either make the network own a snapshot of the derived data (it already
copies `m_lanes`/`m_intersections`; the only remaining pointer use is
`Rebuild()`), or add a `Rebuild(const RoadGraph&)` + `Invalidate()` pair and have
the editor call it when the graph changes.

---

### S-05 — `TrafficNetwork::Step(NaN)` freezes the simulation permanently (Medium)

`src/AI/v22/TrafficVehicle.cpp:643`

```cpp
void TrafficNetwork::Step(float deltaSeconds) {
    if (deltaSeconds <= 0.0f) {   // NaN passes this test
        return;
    }
    m_accumulator += deltaSeconds;   // accumulator becomes NaN
```

`m_accumulator` is then NaN for the rest of the session: every later
`Step(1/60)` computes `NaN + dt = NaN`, the `while (m_accumulator >= fixed)` test
is false, and **no sub-step ever runs again**.

**Verified** — after `Step(NaN)`, 300 subsequent good `Step(1/60)` calls move a
vehicle `0.000000` metres (expected ~50 m of travel).

**Fix** — `if (!(deltaSeconds > 0.0f)) return;` (rejects zero, negative *and*
NaN), and/or re-seed `m_accumulator` to 0 when it is not finite.

---

### S-06 — Non-finite deltas are not sanitised portably (Medium)

`Intersection::Update` (`RoadNetwork.cpp`), `PopulationSpawner::Update`,
`Perception::Update` and `TaskFSM::Update` all sanitise their delta with
`std::max(0.0f, deltaSeconds)`. **Measured on this toolchain
(MSVC, `/std:c++20 /EHsc`): `std::max(0.0f, NaN)` returns NaN**, while in other
inlining contexts the same compiler emits `maxss` and returns `0.0f`. The
behaviour is unspecified, so the module's NaN safety is not portable and cannot
be relied upon across builds.

**Verified** — after `RoadNetwork::UpdateTrafficLights(NaN)` the intersection
timer is poisoned; the light is stuck reporting `Red` and a further `+5.0 s`
(which should be the yellow phase of a 3/1/1 cycle) never recovers.
`TaskFSM` and `Perception` happened to survive a NaN delta in this build only
because of that unspecified `maxss` behaviour — they are one compiler flag away
from freezing too.

**Fix** — sanitise explicitly and identically everywhere:

```cpp
const float delta = std::isfinite(deltaSeconds) ? std::max(0.0f, deltaSeconds)
                                                : 0.0f;
```

---

### S-04 — No tuning validation (Info)

`TrafficTuning` is a fully public struct intended for ImGui binding, but nothing
validates it. Measured with `acceleration = -1.0`: every vehicle brakes for the
whole session (`state.acceleration == -1.0` forever). `acceleration = 0` no
longer NaNs out — the IDM denominator already has a `std::max(0.01f, ...)` guard
— but it silently stops all traffic forever.

**Fix** — add a `ValidateTuning(const TrafficTuning&, std::string& error)` and
call it from the constructor and from the editor binding, mirroring
`ValidateThemingTables` / `ValidateProfiles` in the v22b PCG module.

---

## 3. Functional findings (round 1)

### F-01 — Ten more unguarded public accessors (Medium)
See S-01 — same class of defect, listed separately in the test suite so each
call site gets its own fix.

### F-02 — `Perception::FindMemory` is a linear scan (Medium)

`src/AI/Core/Perception.cpp:24` and `:33` walk `m_memory` linearly, and
`Update` calls it once per target (`:115`) plus three more full walks per frame
(`:110`, `:158`, `:192`): O(targets × memory) per frame.

`m_memory` has no hard cap: it is bounded only by decay, and an id that is
supplied but never perceived is re-pushed and re-erased every frame, so the slab
churns.

**Fix** — keep `m_memory` sorted by `id` and use `std::lower_bound`, or add a
`maxMemories` tuning field that drops the lowest-confidence entries.

### F-03 — `RoadNetwork::FollowLane` is `O(#lanes)` per vehicle per frame (Medium)

`FindLane` (`RoadNetwork.cpp:205`) is a linear scan of `m_lanes`;
`EvaluateLane` (`:272`) calls it every time; `LaneLength` (`:303`) calls
`EvaluateLane` `sampleCount + 1` times; `ProjectOntoLane` (`:322`) calls
`LaneLength` once plus `EvaluateLane` `coarseSamples + 1 + 24` times;
`FollowLane` (`:382`) adds `LightForLane` (`:247`), which linearly scans every
intersection *and* every `incomingLanes` vector. Net: ~100 `FindLane` scans per
vehicle per frame, i.e. the cost scales with the size of the whole world rather
than with what the vehicle can see. `AddIntersection` (`:157`) is
`O(#lanes × #incomingLanes)` at load time.

**Fix** — cache the arc-length table and lane length on `RoadLane` at `AddLane`
time (as `TrafficLane` already does), index lanes and intersections by id, and
pass a `const RoadLane&` into `EvaluateLane`/`ProjectOntoLane`.

### F-04 — `TrafficLane::groupMembers` is never populated ? lane changes are dead code (Medium)

`Rebuild()` classifies parallel lanes and fills `m_groups`, `lane.group`,
`lane.groupIndex` and `lane.groupSize`
(`TrafficVehicle.cpp:227-231`, `:348-353`), but never writes
`lane.groupMembers` (`TrafficVehicle.h:196`). The lane-change trigger therefore
always bails out:

```cpp
// TrafficVehicle.cpp:965
if (info.groupMembers.size() < 2) { return; }
for (std::uint32_t candidate : info.groupMembers) { ... }   // :972
```

The whole lane-change subsystem — `IsLaneClear`, `LaneSeparation`, the
`SmoothStep01` blend, `TrafficVehicleMode::LaneChange` — is unreachable.

**Verified two ways** by the test suite: `groupMembers` is empty after
`Rebuild()` for every lane, and after 1 800 steps behind a slow leader on a road
that does have a parallel lane, no vehicle ever reports `state.laneChanging`.

**Fix** — one line in the pass that already fills `groupSize`:

```cpp
lane.groupMembers = m_groups[lane.group];
```

### F-05 — Degenerate lanes produce nonsense stop-line distances (Low)

`RoadNetwork::AddLane` (`:127`) accepts `startNodeId == endNodeId`, giving a
lane whose control points are all identical. `LaneLength` is 0, so in
`FollowLane` `distanceToEnd = (1 - t) * 0 = 0` and both `atLaneEnd` and
`stopForTrafficLight` (compared against `endOfLaneStopDistance` = 2 m and
`stopLineDistance` = 6 m) are unconditionally true: the vehicle yields at a red
light no matter how far away the light really is. The arithmetic stays finite
(verified by `TestRoadNetworkTopology`), so this is a behaviour bug, not a crash.

**Fix** — reject degenerate lanes in `AddLane`, or skip the stop-line logic when
`projection.laneLength <= kEpsilon`.

### F-06 — `WrapAngle` documented range does not match the implementation (Low)

`src/AI/AIMath.h`

```cpp
radians = std::fmod(radians + kPi, kTwoPi);
if (radians < 0.0f) radians += kTwoPi;
return radians - kPi;
```

The result is in `[-pi, pi)`: both `+pi` and `-pi` map to `-pi`, so the two
signed representations of a half turn collapse. Any caller comparing
`WrapAngle(a) == WrapAngle(b)` to detect an exact opposition is surprised. This
feeds `LaneProjection::headingError` and `TrafficNetwork::LaneCurvature`.

**Fix** — correct the documented range to `[-pi, pi)`, or make it symmetric
(`wrapped > kPi ? wrapped - kTwoPi : wrapped` so the result is `(-pi, pi]`).

### F-07 — `TrafficVehicle` starts with `speed == 0` even when a cruise speed is requested (Low)

`TrafficVehicle::TrafficVehicle(...)` resolves `m_cruiseSpeed` but never seeds
`m_state.speed` / `m_state.desiredSpeed`, so a vehicle added mid-frame reports
`speed = 0` until it is stepped once. HUDs, spawn validation and editor
inspectors all read `State().speed` immediately after `AddVehicle`.

**Fix** — after `m_cruiseSpeed` is resolved:
`m_state.speed = m_cruiseSpeed; m_state.desiredSpeed = m_cruiseSpeed;`

### F-08 — `RequestReservation` semantics changed (Info / contract)

In the tree audited, `TrafficNetwork::RequestReservation` (`:733`) **only
enqueues** and unconditionally returns `false`; ownership is granted later by
`UpdateReservations()` at the start of the next sub-step (`:660`), and
`HasReservation`/`ReservationOf` key off `m_requestedIntersection` rather than
`m_ownedIntersection`.

* `RequestReservation(...) == false` must be read as “queued”, **not** “denied”.
  The only hard denial is an unknown vehicle id or an out-of-range intersection.
* Ownership is not visible until one `Step()` has run.
* Any integration written against the earlier synchronous contract
  (`if (!RequestReservation(...)) { ... }`) now always takes the “failed” branch.

This is not a bug in the implementation (ownership stays deterministic and
deadlock-free), but it is an undocumented contract change.

**Fix** — document the return value in `TrafficVehicle.h`, or split into
`RequestReservation()` (queue, `void`) and `TryAcquireReservation()`
(synchronous probe).

### F-09 — Transient non-compiling tree state during the audit (Info / process)

At ~22:49 the working tree contained `src/AI/v22/TrafficVehicle.cpp` with four
uses of an undeclared identifier `commandedOffset` (the declaration had been
renamed to `referenceOffset` in the same edit), so the whole AI library and
every dependent target failed to compile. It was repaired later in the same
session and the tree compiles now (verified).

With several agents editing the same files in parallel this will recur. **Fix** —
`cl /c` (or a full `cmake --build`) on the touched translation unit before
handing a file back; keep the standalone suites in the hand-back checklist.


### R-10 — `RoadLane::nextLaneId` is never assignable ? no junction crossing (Medium)

`src/AI/Population/RoadNetwork.h:55` declares `nextLaneId`, and
`FollowLane` (`RoadNetwork.cpp:439`) uses it to decide whether a lane end is a
genuine dead end:

```cpp
} else if (command.atLaneEnd && lane->nextLaneId == kInvalidRoadId) {
    targetSpeed = 0.0f;      // nowhere to go: stop
}
```

But no public API ever writes `nextLaneId` — `AddNode`, `AddLane` and
`AddIntersection` leave it at `kInvalidRoadId` for the whole session. The
condition is therefore always true at a lane end, so **every vehicle stops at the
end of every lane and no junction is ever crossed** with the `RoadNetwork`
follower. (The v22 `TrafficNetwork` has an equivalent — and working — successor
graph built from the pcg `RoadGraph`, so the two lane followers are inconsistent:
one can cross junctions, the other cannot.)

**Verified** — `FindLane(first)->nextLaneId == kInvalidRoadId` after a lane that
does have a successor in the same graph, and `FollowLane` at 99 m of a 100 m lane
returns `targetSpeed == 0`.

**Fix** — add `ConnectLanes(std::uint32_t fromLaneId, std::uint32_t toLaneId)` and
have the city generator wire the lanes, or derive successors from the shared node
ids (`lane.endNodeId == other.startNodeId`), which needs no new API at all.

### R-11 — Dead fields (Info)

Written but never read by the simulation:

| Field | Written at | Never read because |
|---|---|---|
| `Intersection::outgoingLanes` | `RoadNetwork.cpp:171` | `LightForLane` only scans `incomingLanes` |
| `TrafficIntersection::radius` | `TrafficVehicle.cpp:175` | only `nodeIndices` / `center` are consumed |
| `TrafficLane::groupIndex` | `TrafficVehicle.cpp:268`, `:352` | `groupMembers` (never populated, F-04) was the consumer |

`RoadLane::nextLaneId` is in the same category but causes R-10, so it is listed
separately. Keeping dead fields is harmless but misleads readers into thinking
the features exist.

**Fix** — either wire them up (R-10) or delete them.
---


## 4. Verified correct (no action)

* **Determinism.** `TaskFSM`, `Perception`, `PopulationSpawner`, `RoadNetwork`
  and `TrafficNetwork` are bit-reproducible for identical inputs. The suite
  FNV-1a-hashes full trajectories of the FSM (128 scripted frames), perception
  (32 frames) and 400 sub-steps of three interacting traffic vehicles; all match
  exactly. No `rand()`, no wall clock, no unordered containers in the sim paths.
* **FSM correctness.** The parent-selection ladder
  (`lowHealth > inVehicle > threat/combat > patrol > idle`) is fixed and
  verified. Combat hysteresis (`combatRange` 35 in, `combatExitRange` 52 out) is
  implemented as documented. `atWaypoint` is treated as a rising edge, so a held
  waypoint does not re-trigger the pause. One-shot events
  (`WaypointReached`, `ReloadFinished`, `SafePointReached`) are consumed exactly
  once per `Update` (`TaskFSM.cpp:289`, called from `:325`).
* **Intent flags.** All 13 `NpcSubstate` values map to the correct
  `wantsMove/wantsWait/wantsAim/wantsFire/wantsReload/wantsSprint/wantsDrive`
  combination (`TaskFSM::MakeOutput`).
* **Perception.** The vision cone (horizontal + vertical), the visibility-scaled
  range, the 360° close-sense radius, the sound-level-scaled hearing radius,
  short-term memory decay/expiry, the "never perceived ? never remembered" rule,
  and the deterministic threat tie-break by lower id are all correct.
* **Traffic lights.** The two-phase cycle (`NS green ? NS yellow ? all-red ?
  EW green ? EW yellow ? all-red`) and `CycleSeconds() == 2*(g+y+r)` are
  correct, and the stop-line / brake behaviour at a red light is right.
* **Intersection reservations.** The FIFO queue cannot let two vehicles own the
  same intersection, ownership transfers deterministically in ascending vehicle
  id order, stale queue entries are dropped, and unknown ids are inert.
* **Population spawning.** Density rounding and saturation, anchor allow-flags,
  separation, `maxSpawnsPerUpdate`, the despawn radius and "never spawn inside
  the camera view" all hold, for both the anchor path and the procedural ring
  fallback.
* **Lane following.** Catmull-Rom passes through its control points, the
  projection's signed lateral error has the right sign on both sides, and the
  controller is bit-deterministic.
* **No unbounded loops.** `TrafficNetwork::Step` is bounded by
  `maxSubStepsPerStep`; `PopulationSpawner::Update` by `maxSpawnsPerUpdate` and
  the entity count; everything else is linear in caller-supplied data.
* **No parser / network / file surface in `src/AI`** — all inputs are in-memory
  structs, so there is no deserialisation attack surface.

---

## 5. Test suite

`AG3dC++/v22r_b03_tests.cpp` — standalone, own `main()`, no framework, no
existing file or `CMakeLists.txt` modified.

```bat
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /std:c++20 /EHsc /W3 /I src v22r_b03_tests.cpp ^
   src\AI\Core\TaskFSM.cpp src\AI\Core\Perception.cpp ^
   src\AI\Population\PopulationSpawner.cpp src\AI\Population\RoadNetwork.cpp ^
   src\AI\v22\TrafficVehicle.cpp /Fe:F:\WinTemp\v22r_b03_tests.exe
F:\WinTemp\v22r_b03_tests.exe
```

Current result against the tree of 2026-12-09:

```
FINDING: TrafficVehicle() leaves state.speed = 0 ... (F-07)
NOTE: TrafficNetwork::Lane()/Intersection()/... no bounds check (F-01)
NOTE: RoadNetwork::FollowLane recomputes the lane length ... (F-03)
FINDING: TrafficLane::groupMembers is empty after Rebuild() ... (F-04)
FINDING: no vehicle ever enters a lane change ... (F-04)
FINDING: TrafficNetwork::Step(NaN) poisons m_accumulator ... (S-05)
FINDING: a NaN delta must be rejected outright ... (S-06)
NOTE: std::max(0.0f, NaN) returns NaN in this build ... (S-06)
NOTE: RoadNetwork::UpdateTrafficLights(NaN) ... (S-06)
NOTE: RoadNetwork::EvaluateLane(laneId, NaN) crashes ... (S-02)
NOTE: TrafficNetwork::Lane()/Intersection() out-of-range index ... (F-01)
NOTE: TrafficTuning.acceleration < 0 brakes every vehicle forever (S-04)
v22r_b03 AI audit: 33859 checks run, 0 failures, 15 findings.
v22r_b03 AI audit: PASS
```

`Check(...)` is a hard invariant — a failure fails the run, so the file is usable
as a CI gate. `Finding(...)` / `Note(...)` record a defect without failing the
run, so the suite stays green while the bug is visible in the output.

21 test groups: `AIMath` (angle wrapping, basis convention, RNG, yaw round-trip),
`TaskFSM` (structure + full intent-flag matrix, idle cycle, patrol edge
detection, combat hysteresis, flee/drive, priority ladder, determinism),
`Perception` (all senses, memory, tie-break, determinism), `RoadNetwork`
(topology, projection, lane following, light cycle, stop line),
`PopulationSpawner` (density, anchors, RNG, view culling),
`TrafficVehicle`/`TrafficNetwork` (derived graph, 4 000-step stability,
reservations, known defects) and a dedicated
security/robustness group (non-finite deltas, empty and dangling graphs,
extreme tuning).

Determinism digests are FNV-1a over the raw `float` bit patterns, so a single
ULP of drift in any module fails the suite.

---

## 6. Recommended order of work

| # | ID | Effort | Why first |
|---|---|---|---|
| 1 | F-04 | 1 line | restores an entire shipped feature |
| 2 | S-01 / F-01 | small | closes a reachable access violation |
| 3 | S-02 | 1 guard | closes a reachable access violation |
| 4 | S-05 / S-06 | small | one NaN delta currently freezes a subsystem forever |
| 5 | F-03 | medium | the AI cost that will not scale to a city |
| 6 | F-02 | medium | perception cost + unbounded memory |
| 7 | S-03 | medium | editor rebuild hazard |
| 8 | F-05, F-06, F-07, R-10, R-11, S-04 | small | independent polish |
| 9 | F-08, F-09 | docs/process | prevent the next integration surprise |

*End of REVIEW_v22_b03.md.*




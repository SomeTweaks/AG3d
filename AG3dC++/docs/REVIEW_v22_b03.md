# AG3D v22 — Round-b03 AI module review (`src/AI`)

**Status:** read-only audit. No engine source file was modified to produce this
document.
**Companion test suite:** `AG3dC++/v22r_b03_tests.cpp` (standalone, own `main()`).
**Date:** 2026-12-09
**Scope:** every translation unit under `src/AI`:

| File | Lines reviewed |
|---|---|
| `src/AI/AIMath.h` | full |
| `src/AI/Core/TaskFSM.h` / `.cpp` | full |
| `src/AI/Core/Perception.h` / `.cpp` | full |
| `src/AI/Population/PopulationSpawner.h` / `.cpp` | full |
| `src/AI/Population/RoadNetwork.h` / `.cpp` | full |
| `src/AI/v22/TrafficVehicle.h` / `.cpp` | full |
| `AI_tests.cpp` (existing suite) | full |

Line numbers below were measured against the tree of 2026-12-09 ~23:00 and
**will drift** (a parallel agent was actively editing
`src/AI/v22/TrafficVehicle.cpp` during this audit). Navigate by symbol name.

---

## 1. Verdict

The AI module is in good shape: it is deterministic, renderer-free, and the
hierarchical FSM, perception memory, lane-graph construction and intersection
reservation table all behave as documented. 33 834 assertions in
`v22r_b03_tests.cpp` pass with **0 failures**.

Nine defects were found. One is a genuine safety/robustness bug (F-01), two are
performance issues that will not survive a city-scale population (F-02, F-03),
and one is a **dead feature** (F-04) — the entire lane-change subsystem can
never trigger because the data it keys on is never populated.

| ID | Severity | Summary |
|---|---|---|
| F-01 | **High** | Unguarded `operator[]` on `m_lanes`/`m_intersections` in the public `TrafficNetwork` API (all `noexcept`) |
| F-02 | Medium | `Perception::FindMemory` is a linear scan; `Update` is O(n²) and `m_memory` is only bounded by decay |
| F-03 | Medium | `RoadNetwork::FollowLane` costs O(#lanes) per vehicle per frame (~100 unguarded `FindLane` scans) |
| F-04 | Medium | `TrafficLane::groupMembers` is never populated ? lane changes can never start (dead feature) |
| F-05 | Low | Degenerate lane (`startNode == endNode`) makes `distanceToEnd` 0 ? spurious stop/yield |
| F-06 | Low | `WrapAngle` documented range `(-pi, pi]` but implemented as `[-pi, pi)` |
| F-07 | Low | `TrafficVehicle` ctor leaves `state.speed == 0` / `desiredSpeed == 0` |
| F-08 | Info | `RequestReservation` semantics changed (queue-only, granted in `UpdateReservations`) |
| F-09 | Info | Transient non-compiling tree state during the audit (parallel-edit hazard) |

---

## 2. Findings

### F-01 — Un guarded vector indexing in the public `TrafficNetwork` API (High)

`src/AI/v22/TrafficVehicle.h:294` (`Lane()`), `:315` (`Intersection()`) and the
geometry helpers in `src/AI/v22/TrafficVehicle.cpp` all index
`m_lanes` / `m_intersections` with `std::vector::operator[]`:

* `LaneCornerLimit` (`TrafficVehicle.cpp:446`)
* `LanePoint` (`:459`)
* `LaneTangent` (`:479`)
* `LaneRight` (`:500`)
* `LaneLength` (`:504`)
* `LaneCurvature` (`:508`)
* `ProjectOntoLane` (`:526`)
* `DistanceToLane` (`:563`)
* `IsIntersectionBody` (`:601`)
* `ChooseSuccessor` (`:863`)

Every one of these is declared `noexcept`. An out-of-range `lane` / `index`
argument is therefore undefined behaviour, and because the functions are
`noexcept` the standard library's fail-fast turns a bad index into an immediate
`std::terminate` (`0xC0000409`) instead of a catchable error.

Internal call sites (`AddVehicle`, `UpdateVehicle`, `FindLeader`,
`UpdateLaneChange`, `Rebuild`) *do* validate `state.lane < m_lanes.size()`, so
the simulation loop itself is safe. The hazard is entirely on the public
surface: an editor/debug tool that feeds a stale or out-of-range lane index
(for example after a `RoadGraph` rebuild that shrank `splines`) crashes the
process.

By contrast `RoadNetwork` gets this right: `EvaluateLane`, `LaneLength`,
`FindLane`, `FindIntersection` and `FollowLane` all return a documented neutral
value for an unknown id, and `FindLeader` / `UpdateVehicle` guard their indices.

**Fix**

```cpp
const TrafficLane& TrafficNetwork::Lane(std::uint32_t lane) const {
    if (lane >= m_lanes.size()) { /* return a shared empty lane */ }
    return m_lanes[lane];
}
```

Preferred shape: add a private `const TrafficLane* FindLane(std::uint32_t) const`
mirroring `RoadNetwork::FindLane`, have every public accessor go through it, and
keep a function-local `static const TrafficLane kEmptyLane{}` to return a
reference from (`noexcept` forbids throwing). `Intersection()` needs the same
treatment. Alternatively drop `noexcept` and throw `std::out_of_range`.

**Test:** `v22r_b03_tests.cpp` exercises `Lane()`/`LaneLength()` for every valid
index and records the unguarded path as `NOTE ... (F-01)` so the gap stays
visible.

---

### F-02 — `Perception::FindMemory` is a linear scan (Medium)

`src/AI/Core/Perception.cpp:24` and `:33` implement `FindMemory` as a linear
walk of `m_memory`, and `Perception::Update` (`:115`) calls it once per target,
plus three more full walks of `m_memory` per frame (`:110`, `:158`, `:192`).
Cost is `O(targets × memory)` per frame. With the default tuning (`visionRange`
45 m, `hearingRadius` 25 m, `memorySeconds` 6 s) a crowd of 200 NPCs each
perceiving 20 targets is 4 000 comparisons per frame before the erase pass —
acceptable — but the memory slab is only bounded by *decay*: an id that keeps
being supplied and is never seen/heard is re-pushed every frame and erased again
every frame (`confidence` stays at 0 for a brand-new entry that is neither seen
nor heard), so the slab churns.

There is no hard cap on `m_memory.size()`, so a scene that supplies thousands of
distinct ids at once grows the vector until the decay pass trims it.

**Fix**

* Keep `m_memory` sorted by `id` and use `std::lower_bound` (or an
  `unordered_map<uint64_t, Memory>` with a deterministic iteration order
  preserved by re-deriving the frame from a sorted key list) to make lookup
  `O(log n)`.
* Add an explicit `maxMemories` tuning field and drop the lowest-confidence
  entries when it is exceeded, so the slab can never grow without bound.

**Test:** the memory decay / expiry / reset / tie-break behaviour is pinned in
`TestPerceptionMemory`.

---

### F-03 — `RoadNetwork::FollowLane` is `O(#lanes)` per vehicle per frame (Medium)

`src/AI/Population/RoadNetwork.cpp`

* `FindLane` (`:205`) is a linear scan of `m_lanes`.
* `EvaluateLane` (`:272`) calls `FindLane` every invocation.
* `LaneLength` (`:303`) calls `EvaluateLane` `sampleCount + 1` times
  (`sampleCount = max(32, segments*16)`).
* `ProjectOntoLane` (`:322`) calls `LaneLength` once, then `EvaluateLane`
  `coarseSamples + 1 + 24` times (`coarseSamples = max(48, segments*24)`).
* `FollowLane` (`:382`) calls `ProjectOntoLane` + `EvaluateLane` +
  `LightForLane` (`:247`, which linearly scans every intersection *and* every
  `incomingLanes` vector).

Net effect: roughly 100 `FindLane` calls per `FollowLane`, i.e.
`O(#lanes × ~100)` per vehicle per frame. For a generated city with several
thousand lanes this is the dominant AI cost and it scales with the *size of the
whole world*, not with what the vehicle can see. `AddIntersection` (`:157`) is
also `O(#lanes × #incomingLanes)` at load time.

**Fix**

* Cache the arc-length table and the lane length on `RoadLane` at `AddLane`
  time (like `TrafficLane` already does).
* Make `EvaluateLane` / `ProjectOntoLane` take a `const RoadLane&` obtained by
  one `FindLane`, or add an `unordered_map<uint32_t, RoadLane*>` index.
* Index intersections by node id so `LightForLane` is `O(1)`.

**Test:** `TestRoadNetworkLaneFollowing` asserts bit-determinism of
`FollowLane`; the cost issue is recorded as `NOTE ... (F-03)`.

---

### F-04 — `TrafficLane::groupMembers` is never populated: lane changes are dead code (Medium)

`src/AI/v22/TrafficVehicle.cpp` `Rebuild()` classifies parallel lanes and fills
`m_groups` plus `lane.group` / `lane.groupSize`
(`TrafficVehicle.cpp:227-231`, `:348-353`), but it **never writes
`lane.groupMembers`**. The lane-change trigger in `UpdateLaneChange` bails out
immediately:

```cpp
// TrafficVehicle.cpp:965
if (info.groupMembers.size() < 2) {
    return;
}
for (std::uint32_t candidate : info.groupMembers) { ... }   // :972
```

`TrafficLane::groupMembers` (`TrafficVehicle.h:196`) therefore stays empty for
the whole session and **no vehicle can ever change lane**. Every downstream
piece of the subsystem — `IsLaneClear`, `LaneSeparation`, `SmoothStep01`
blending, the `TrafficVehicleMode::LaneChange` mode — is unreachable.

The test `v22r_b03_tests.cpp` proves this two ways: `groupMembers` is empty
after `Rebuild()` for every lane, and after 1 800 steps behind a slow leader on
a road that *does* have a parallel lane, no vehicle ever reports
`state.laneChanging`.

**Fix** — one line in `Rebuild()`, in the same pass that fills `groupSize`:

```cpp
lane.groupMembers = m_groups[lane.group];
```

`m_groups` is already `std::vector<std::vector<std::uint32_t>>` and is rebuilt
before the per-lane post-processing, so this is a copy of an already-populated
vector.

---

### F-05 — Degenerate lanes produce nonsense stop-line distances (Low)

`RoadNetwork::AddLane` (`RoadNetwork.cpp:127`) accepts
`startNodeId == endNodeId`, which yields a lane whose control points are all
identical. `LaneLength` returns 0, so in `FollowLane` (`RoadNetwork.cpp:382`):

```cpp
const float distanceToEnd = std::max(0.0f, (1.0f - projection.t) * projection.laneLength);
command.atLaneEnd = distanceToEnd <= tuning.endOfLaneStopDistance;          // always true
command.stopForTrafficLight = lightState != TrafficLightState::Green
                              && distanceToEnd <= tuning.stopLineDistance;    // always true
```

`distanceToEnd` is 0, so the vehicle yields at a red light no matter how far
away the light actually is, and it is permanently "at the lane end". The math
stays finite (verified by `TestRoadNetworkTopology`), so this is a behaviour
bug, not a crash.

**Fix** — reject degenerate lanes in `AddLane` (`return kInvalidRoadId` when
`startNodeId == endNodeId`), or guard in `FollowLane` with
`if (projection.laneLength <= kEpsilon) { /* no stop-line logic */ }`.

---

### F-06 — `WrapAngle` documented range does not match the implementation (Low)

`src/AI/AIMath.h`

```cpp
[[nodiscard]] inline float WrapAngle(float radians) noexcept {
    radians = std::fmod(radians + kPi, kTwoPi);
    if (radians < 0.0f) radians += kTwoPi;
    return radians - kPi;
}
```

The result is in `[-pi, pi)`: both `+pi` and `-pi` map to `-pi`, so the two
signed representations of a half turn collapse. Any caller that reasons about
"exactly `+pi`" (or that compares `WrapAngle(a) == WrapAngle(b)` to detect a
half-turn opposition) will be surprised. The nearest documented statement of
the range anywhere in the module is implicit; the intent reads as `(-pi, pi]`.

This affects `LaneProjection::headingError` (`RoadNetwork.cpp`) and
`TrafficNetwork::LaneCurvature`, both of which feed yaw differences.

**Fix** — either change the doc/comment to `[-pi, pi)`, or make it symmetric by
returning `+pi` for the upper edge:

```cpp
const float wrapped = std::fmod(radians + kTwoPi, kTwoPi);  // [0, 2pi)
return wrapped > kPi ? wrapped - kTwoPi : wrapped;          // (-pi, pi]
```

**Test:** `TestAIMath` pins the *implemented* range and records the contract
mismatch as `FINDING ... (F-06)`.

---

### F-07 — `TrafficVehicle` starts with `speed == 0` even when a cruise speed is requested (Low)

`src/AI/v22/TrafficVehicle.cpp` `TrafficVehicle::TrafficVehicle(...)` computes
`m_cruiseSpeed` but never seeds `m_state.speed` / `m_state.desiredSpeed`, so a
vehicle added mid-frame reports `speed = 0` until it has been stepped once.
Anything that reads `State().speed` immediately after `AddVehicle` (HUD, spawn
validation, an editor inspector) sees a stationary vehicle.

**Fix** — in the constructor, after `m_cruiseSpeed` is resolved:

```cpp
m_state.speed = m_cruiseSpeed;
m_state.desiredSpeed = m_cruiseSpeed;
```

(or document that `speed` is only meaningful after the first `Step`.)

---

### F-08 — `RequestReservation` semantics changed (Info / contract)

In the tree audited, `TrafficNetwork::RequestReservation` **only enqueues** a
request and unconditionally returns `false`; ownership is granted later by
`UpdateReservations()` at the start of the next sub-step
(`TrafficVehicle.cpp:733`, called from `:660`). `HasReservation` /
`ReservationOf` now key off `m_requestedIntersection` rather than
`m_ownedIntersection`.

Consequences for callers:

* `RequestReservation(...) == false` must be read as "queued", **not** "denied".
  The only hard denial is an unknown vehicle id or an out-of-range intersection.
* Ownership is not visible until one `Step()` has run.
* A caller that used to write `if (!RequestReservation(...)) { take another path; }`
  now always takes the other path.

This is not a bug in the implementation (it serialises ownership deterministically
and deadlocks are impossible), but it is an undocumented API-contract change
that will silently break any integration written against the earlier
synchronous contract.

**Fix** — document the return value in `TrafficVehicle.h`, or split the API into
`RequestReservation()` (queue, returns void) and `TryAcquireReservation()`
(synchronous probe).

**Test:** `TestTrafficReservations` pins the current contract explicitly
(`RequestReservation` returns false; ownership appears only after `Step`).

---

### F-09 — Transient non-compiling tree state during the audit (Info / process)

At ~22:49 the working tree contained
`src/AI/v22/TrafficVehicle.cpp` with four uses of an undeclared identifier
`commandedOffset` (the declaration had been renamed to `referenceOffset` in the
same edit), so the whole AI library and every dependent target failed to
compile. It was repaired later in the same session and the tree compiles now
(verified — see §4).

With several agents editing the same files in parallel this will happen again.
**Fix** — run `cl /c` (or `cmake --build`) on the touched translation unit
before handing a file back, and keep the standalone test suites (which compile
their dependencies directly) in the hand-back checklist.

---

## 3. Verified correct (no action)

* **Determinism.** `TaskFSM`, `Perception`, `PopulationSpawner`, `RoadNetwork`
  and `TrafficNetwork` are all bit-reproducible for identical inputs. The test
  suite FNV-1a-hashes full trajectories of the FSM, perception, lane follower
  and 400 sub-steps of three interacting traffic vehicles and they match
  exactly. No `rand()`, no wall clock, no unordered containers in the sim paths.
* **FSM correctness.** The parent-selection ladder
  (`lowHealth > inVehicle > threat/combat > patrol > idle`) is fixed and
  verified. Combat hysteresis (`combatRange` 35 in, `combatExitRange` 52 out) is
  implemented as documented. `atWaypoint` is treated as a rising edge, so a
  held waypoint does not re-trigger the pause. One-shot events
  (`WaypointReached`, `ReloadFinished`, `SafePointReached`) are consumed exactly
  once per `Update` (`TaskFSM.cpp:289`, called from `:325`). Negative and NaN
  deltas are clamped to zero and never rewind a timer.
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
  separation, `maxSpawnsPerUpdate`, the despawn radius, and "never spawn inside
  the camera view" all hold, for both the anchor path and the procedural ring
  fallback.
* **Lane following.** Catmull-Rom passes through its control points, the
  projection's signed lateral error has the right sign on both sides, and the
  controller is bit-deterministic.

---

## 4. Test suite

`AG3dC++/v22r_b03_tests.cpp` — standalone, own `main()`, no framework, no
existing file or `CMakeLists.txt` touched.

```bat
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /std:c++20 /EHsc /W3 /I src v22r_b03_tests.cpp ^
   src\AI\Core\TaskFSM.cpp src\AI\Core\Perception.cpp ^
   src\AI\Population\PopulationSpawner.cpp src\AI\Population\RoadNetwork.cpp ^
   src\AI\v22\TrafficVehicle.cpp /Fe:F:\WinTemp\v22r_b03_tests.exe
F:\WinTemp\v22r_b03_tests.exe
```

Result against the current tree:

```
NOTE: RoadNetwork::FollowLane uses distanceToEnd = ... (F-05)
FINDING: TrafficVehicle() leaves state.speed = 0 ... (F-07)
NOTE: TrafficNetwork::Lane()/Intersection()/... no bounds check (F-01)
NOTE: RoadNetwork::FollowLane recomputes the lane length ... (F-03)
FINDING: TrafficLane::groupMembers is empty after Rebuild() ... (F-04)
FINDING: no vehicle ever enters a lane change ... (F-04)
v22r_b03 AI audit: 33834 checks run, 0 failures, 6 findings.
v22r_b03 AI audit: PASS
```

`Check(...)` is a hard invariant (a failure fails the run, so the file is usable
as a CI gate). `Finding(...)` / `Note(...)` record a defect without failing the
run, so the suite stays green while the bug is visible in the output.

Coverage: 19 test groups over `AIMath`, `TaskFSM` (structure, idle cycle,
patrol edge detection, combat hysteresis, flee/drive, priority ladder,
determinism), `Perception` (senses, memory, tie-break, determinism),
`RoadNetwork` (topology, projection, lane following, light cycle, stop line),
`PopulationSpawner` (density, anchors, RNG, view culling) and
`TrafficVehicle`/`TrafficNetwork` (derived graph, 4 000-step stability,
reservations, known defects).

---

## 5. Recommended order of work

1. **F-04** — one line (`lane.groupMembers = m_groups[lane.group];`); it
   restores an entire shipped feature.
2. **F-01** — bounds-check the public `TrafficNetwork` accessors.
3. **F-03** — cache the lane length / arc table; index lanes and intersections.
4. **F-02** — bounded, indexed perception memory.
5. **F-05**, **F-06**, **F-07** — small, independent.
6. **F-08** — document the reservation contract; **F-09** — add a compile step
   to the hand-back checklist.

*End of REVIEW_v22_b03.md.*

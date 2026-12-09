# AG3D v22 — REVIEW c17 (round 2 = `src\AI`, all modules incl. v22 traffic)

**Auditor:** AG3D audit subagent (deterministic-engine reviewer, read-only).
**Date:** 2026-12-10.
**Deliverables:** this report + `AG3dC++\v22r_c17_tests.cpp` (the only new file
besides this document). **No AG3D source file was modified.**

## 0. Scope and method

Round assignment was `src\AI` (all files, including the v22 traffic module), one
file per step, judged on four axes: **FSM correctness, determinism, lane
clearance, long-run stability**.

Inputs read in full before judging:

* `Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt` (165,083 lines) — indexed
  by their `===== FILE: ... =====` markers, then read section by section.
  Third-party vendored trees (`imgui*`, `imstb_*`, `stb_image.h`, `tinygltf`)
  were located and deliberately excluded from line-by-line review: they are not
  AG3D sources and are not part of any AG3D CMake target (same decision the c03
  addendum documents).
* All seven AG3D AI sources on disk (authoritative, newer than the dumps —
  `TrafficVehicle.{h,cpp}` were modified 2026-12-09 22:49, i.e. *after* the
  dumps were taken, so the dumps are a stale snapshot of that module).
* `AI_tests.cpp`, `v22j_traffic_tests.cpp` (existing coverage).
* `docs\AUDIT_v22.md` (§2.6, AI-1..AI-19) and `docs\REVIEW_v22_b03.md`
  (F-01..F-07) so that already-reported findings are *re-verified against the
  current tree* rather than re-reported as new.

Every claim below was verified by compiling and running the module, not by
reading alone. The test file reproduces all open defects. The suite was
re-run against the final tree state (including a concurrent 00:29 edit to
`TrafficVehicle.cpp` made by a parallel session, +192 bytes):
`92 pass, 0 FAIL, 13 FINDING, 1 fixed, exit code 0`.

## 1. Coverage log

| Module | Read | Verdict |
|---|---|---|
| `src\AI\AIMath.h` | full | clean; see §5 (duplicate `DeterministicRng`) |
| `src\AI\Core\Perception.{h,cpp}` | full | 2 findings (C17-07, C17-11) |
| `src\AI\Core\TaskFSM.{h,cpp}` | full | 2 findings (C17-08, C17-09); ladder + hysteresis otherwise correct |
| `src\AI\Population\PopulationSpawner.{h,cpp}` | full | clean in this round |
| `src\AI\Population\RoadNetwork.{h,cpp}` | full | 1 finding (C17-10); follower + signals correct |
| `src\AI\v22\TrafficVehicle.{h,cpp}` | full (current tree) | 6 findings (C17-01..C17-06) |
| AI tests (`AI_tests.cpp`, `v22j_traffic_tests.cpp`) | full | see §4 |

## 2. Findings

| # | Severity | Finding | Location |
|---|---|---|---|
| C17-01 | **HIGH** | The traffic network reaches a **permanent total deadlock**: dead-end routing + a sticky intersection reservation freeze every vehicle. Invisible to the existing `v22j` suite (NaN-only check). | `TrafficVehicle.cpp:867-902` (`ChooseSuccessor`), `:1112-1136` (lane transition / release), `:673-717` (`UpdateReservations`) |
| C17-02 | **HIGH** | Intersection reservation is **never released** when a vehicle leaves the junction area through a non-movement lane → `m_intersectionOwner` stays pinned forever (same family as AI-16, different trigger). | `TrafficVehicle.cpp:1134`, `:790-805` |
| C17-03 | **MEDIUM** | `TrafficLane::groupMembers` is still never written by `Rebuild()`, so `UpdateLaneChange` always returns early and `TrafficVehicleMode::LaneChange` is unreachable. Open since the b03 round. | `TrafficVehicle.cpp:348-355` vs `:969` |
| C17-04 | **MEDIUM** | `AddVehicle` accepts a lane that lives **inside an intersection body**, so a vehicle can be placed into the junction holding no reservation — the exact invariant the reservation table protects. | `TrafficVehicle.cpp:614-627` |
| C17-05 | **MEDIUM** | Public `Lane()` / `Intersection()` / `IsIntersectionBody()` (and the geometry helpers) index `m_lanes` / `m_intersections` with **no bounds check** and are `noexcept`; a stale id is UB. Open since the c03 round (AI-15). | `TrafficVehicle.h:294-321`, `TrafficVehicle.cpp:451,467,487,534,571,606` |
| C17-06 | **LOW** | `TrafficVehicle` ctor resolves `m_cruiseSpeed` but never seeds `state.speed` / `state.desiredSpeed`; a freshly inserted vehicle stands still until the first `Update`. Open since b03 (F-07). | `TrafficVehicle.cpp:41-95` (ctor) |
| C17-07 | **MEDIUM** | `Perception::m_memory` is unbounded (one entry per distinct id) and `FindMemory` is a linear scan → O(n·m) per frame and unbounded growth on an id-rotating feed. Open since c03 (AI-2). | `Perception.cpp:24-45` (`FindMemory`), `:117-118` (one entry per id), `:171-176` (prune) |
| C17-08 | **LOW** | `TaskFSM` Combat has no reload timer: with `ammunition == 0` and no `ReloadFinished` event the NPC stays in `Reload` forever. | `TaskFSM.cpp:166-176` (`UpdateCombat` Reload branch) |
| C17-09 | **LOW** | `TaskEvent` overrides latch until the matching *counter-event* is sent; the context signal cannot clear them (`ThreatDetected`, `HealthLow`, `VehicleEntered`, `RouteBlocked`, `SignalRed`). Open since c03 (AI-5). | `TaskFSM.cpp:105-131` (`SelectBehavior`, e.g. `:117`) |
| C17-10 | **LOW** | `RoadNetwork::AddLane` accepts `startNodeId == endNodeId` and non-finite node positions; both produce degenerate/NaN lane state that `FollowLane` propagates into the vehicle. Open since c03 (AI-12). | `RoadNetwork.cpp:121-132` (`AddNode`), `:127-166` (`AddLane`) |
| C17-11 | **LOW** | `Perception::CanSee` scales `visionRange` by `visibility` but not `closeSenseRadius`, so the 360° proximity sense has a discontinuity at the close-sense boundary. Open since c03 (AI-3). | `Perception.cpp:42-80` (`CanSee`: `:54-56` close sense, `:59` visibility-scaled range) |
| C17-12 | **INFO** | Long-run stability *within the module itself* is good: 20 000 ticks produce no NaN/Inf, speeds stay inside the lane limit, the lateral clamp holds, and the per-step result is bit-reproducible. | see §3 |

## 3. Detailed findings

### C17-01 (HIGH, NEW) — the traffic network deadlocks permanently and silently

**What happens.** In a 4-intersection ring with 8 vehicles on road lanes:

* until ~tick 1000 traffic flows normally (vehicles reach 4–11 m/s, cross
  intersections, the queue drains);
* from ~tick 1000 onward **every** vehicle has `speed == 0`. Four vehicles are
  parked at the end of a movement lane (`distanceAlong == lane.length`,
  `SuccessorOf(...) == kInvalidLane`) while **holding** the reservation for
  their intersection; the other four sit in `YieldIntersection` forever.

Reproduced at `Traffic.determinism-and-stability`:

```
info: after 20000 ticks moving=0 parked-in-a-dead-end=4 stuck-yielding=4
```

**Root cause — three defects that compose:**

1. `ChooseSuccessor` (`TrafficVehicle.cpp:863-898`) scores candidates purely by
   turn preference (`rank * 1000 + candidate`) or lane-number continuity. It
   never asks whether the candidate lane has any successor, so a vehicle can be
   routed into a **dead-end** movement lane (a movement spline whose outgoing
   port has no road lane attached).
2. Reaching the end of such a lane takes the
   `if (state.distanceAlong >= info.length) { if (nextLane == kInvalidLane)
   { state.speed = 0.0f; } }` branch (`:1113-1115`): the vehicle parks at the
   lane end with speed 0, forever.
3. `ReleaseReservation` is only called from the *movement-lane exit*
   (`if (wasMovement) ReleaseReservation(...)` at `:1130-1134`), which never
   happens for the parked vehicle, and `UpdateReservations` (`:669-676`) only
   revokes ownership when the owner no longer *requests* the intersection —
   which it still does. So the intersection stays owned by a stationary vehicle
   and every approaching vehicle yields at its stop line indefinitely.

**Why nobody noticed:** `v22j_traffic_tests.cpp` has a 50 000-tick robustness
section, but it only asserts "no NaN or infinity". A total deadlock passes that
check. `ai_tests.cpp` does not cover v22 at all.

**Impact:** any city whose lane graph contains a movement spline that leads to
an outgoing port without a continuing road lane (turn pockets, one-way stubs,
incomplete grids, hand-authored graphs) will freeze its whole traffic
population after a few minutes of simulation — the classic "city looks alive,
then stops" bug, and it is deterministic, so it reproduces on every run.

**Fix.**
* Score successors by *reachability*, not only by preference: skip candidates
  whose successor set is empty, and strongly prefer lanes that keep the vehicle
  in the graph (e.g. `score += 100000` when `option.successors.empty()`).
* Bound the ownership: revoke an intersection if its owner has been inside the
  body (or has held the reservation) for more than
  `maxIntersectionOwnershipSeconds` without leaving, and re-queue the other
  waiters.
* Release the reservation as soon as the vehicle is past the stop line *and*
  either inside the body or beyond it, instead of only on the body exit.
* Add a liveness assertion to the test suite (see `v22r_c17_tests.cpp`), i.e.
  "at least one vehicle moves at tick N" — not just "nothing is NaN".

### C17-02 (HIGH) — reservation leak when the junction is left without entering the body

A vehicle reserves an intersection while approaching (`RequestReservation`),
then `ChooseSuccessor` picks a **road** lane (not a movement spline) that
starts at the same incoming port. The vehicle drives out of the approach lane,
transitions directly onto that road lane, `wasMovement` is `false`, so
`ReleaseReservation` never runs and `m_requestedIntersection` stays set →
`UpdateReservations` sees `owner->m_requestedIntersection == i` and keeps the
ownership pinned forever.

Reproduced by the purpose-built topology in `Traffic.reservation-leak`:

```
info: successor of the approach lane = 1   (the road lane, not the movement)
info: intersection owner after 3000 ticks = 1   (still the departed vehicle)
```

This is the same *symptom* as AI-16 (deadlock) but a different trigger, and it
is reachable from a legal `RoadGraph`, so both fixes are needed: release on
"past the stop line / body cleared", and revoke stale ownership on a timer.

### C17-03 (MEDIUM) — lane changes are still dead code

Verified against the **current** tree, not the dump: `Rebuild()` writes
`lane.group`, `lane.groupIndex`, `lane.groupSize` and fills `m_groups`
(`TrafficVehicle.cpp:240-286`, `:348-355`) but never assigns
`lane.groupMembers` (declared at `TrafficVehicle.h:196`). `UpdateLaneChange`
therefore always returns at `if (info.groupMembers.size() < 2)` (`:965-967`).

```
info: lanes with >= 2 group members = none
```

`v22j_traffic_tests.cpp` still fails its two lane-change checks for this reason
(`2 CHECK(S) FAILED`), i.e. the module's headline feature has been broken across
at least three audit rounds. One line fixes it:
`lane.groupMembers = m_groups[lane.group];`.

Note the v22 code *does* separate the parallel lanes geometrically
(`laneSpacing` / `laneMergeDistance`, `TrafficVehicle.cpp:234-286`), so once
`groupMembers` is filled the lane change has real geometry to move through —
the feature is 95% implemented and one assignment away from working.

### C17-04 (MEDIUM) — a vehicle can be inserted inside a junction body

`AddVehicle` only validates `lane < m_lanes.size()` and `points.size() >= 2`
(`:618`). Inserting on a movement lane places the vehicle inside the
intersection body with `hasReservation == false`, which is exactly the state the
reservation table exists to prevent. Any caller that iterates lanes (editor
brush, mission script, save-game restore) can silently violate the invariant.

Fix: reject movement lanes in `AddVehicle`, or grant the reservation atomically
when the insertion point is past the stop line.

### C17-05 (MEDIUM) — unguarded public accessors (still open)

`TrafficVehicle.h:294-321` (`Lane()`, `Intersection()`) and
`TrafficVehicle.cpp:601` (`IsIntersectionBody`) index the vectors with
`operator[]` and are declared `noexcept`; the geometry helpers
(`LanePoint`, `LaneTangent`, `LaneCurvature`, `ProjectOntoLane`, `DistanceToLane`,
`LaneCornerLimit`) do the same. A stale/default id (`kInvalidLane ==
0xFFFFFFFF`) is undefined behaviour, not an error. The suite documents this
without dereferencing an out-of-range index so it stays runnable.

### C17-06 (LOW) — a new vehicle starts at rest

The ctor stores `m_cruiseSpeed` but never seeds `state.speed` /
`state.desiredSpeed`; the first frame therefore reports `Stopped` and the vehicle
visibly lurches off. Two lines.

### C17-07 (MEDIUM) — unbounded perception memory

`Update` creates one `Memory` per distinct `PerceptionTarget::id` and only
prunes entries whose confidence decayed to `<= 0.001`. 3 000 distinct ids in one
frame → 3 000 live entries, and `FindMemory` is a linear scan per target, so the
per-frame cost is O(n·m) and the memory grows without bound on an id-rotating
feed (spawner churn, server world feed, mod). Cap + index it.

### C17-08 (LOW) — Combat reload has no timer

`UpdateCombat` (`TaskFSM.cpp:154-160`) leaves `Reload` only on
`ReloadFinished` or `ammunition > 0`. With no external ammo source the NPC is a
statue. Add `reloadSeconds` to `TaskFSMTuning` and auto-transition.

### C17-09 (LOW) — event overrides latch

`SelectBehavior` ORs latched events with the context
(`m_threatOverride || context.hasThreat`). A `ThreatDetected` keeps combat
*eligibility* forever (limited to `combatRange`, so it is not a hard lock), but
`HealthLow` pins `Flee` even after `healthFraction` is back to 1.0. Treat the
events as edge triggers with an expiry, or derive the latches from context.

### C17-10 (LOW) — degenerate / NaN lanes are accepted

`AddLane(n, n)` returns a valid lane with `LaneLength == 0` and
`FollowLane` reports `atLaneEnd == 1, targetSpeed == 0` on it; a NaN node
position propagates into `lateralError` / `headingError` (reproduced). Reject
both in the builder.

### C17-11 (LOW) — close-sense discontinuity

`visibility` scales `visionRange` but not `closeSenseRadius`, so a target with
`visibility = 0.01` at 0.5 m is fully sensed while one at 44.9 m is invisible.
Either scale both or document the 360° sense as an unconditional override.

### C17-12 (INFO) — what is genuinely solid

* **Determinism:** two networks with the same seed and step count agree bitwise
  over 1 200 ticks (FNV-1a over position/speed/arc/lateral error of 8 vehicles);
  `PopulationSpawner` is reproducible for a fixed seed and history.
* **Long-run numerical stability:** 20 000 ticks, no NaN/Inf, `speed <=
  lane.speedLimit`, `|lateralError| <= 4.0`, network clock monotonic.
* **Core intersection safety while vehicles are moving:** at most one vehicle
  inside one intersection body (max observed = 1); the FIFO queue drains.
* **FSM correctness:** the `Flee > Drive > Combat > Patrol > Idle` ladder, the
  `combatRange`/`combatExitRange` hysteresis and the `MoveToWaypoint/Pause`
  cycle all behave as designed and are pinned by the suite.
* **Lane following / signals:** projection, steering sign, throttle/brake and the
  red-light stop line are correct.

## 4. Existing coverage and how this round extends it

* `AI_tests.cpp` covers Core + Population and passes; it has **no** v22 traffic
  coverage.
* `v22j_traffic_tests.cpp` covers the traffic module and currently reports
  `2 CHECK(S) FAILED` (both lane-change checks, root cause C17-03). Its
  determinism, lane-keeping, car-following, intersection-exclusivity,
  speed-limit and robustness sections pass.
* `v22r_c17_tests.cpp` (new) adds what both miss:
  **liveness** (the deadlock), **reservation lifetime** (leak / release), the
  **API guards**, the **ctor seeding**, and regression pins for FSM hysteresis,
  perception memory and RoadNetwork input validation.
  Result on the audited tree: `0 regression failure(s), 13 open finding(s)`.

## 5. Cross-cutting notes

* `AI/AIMath.h` ships a **fifth** copy of the xorshift32 `DeterministicRng`
  (`AGMath.h`, `AI/AIMath.h`, `AtmosphereMath.h`, `GameplayMath.h`, PCG's private
  `Rng`). Extends the pre-existing V3 finding; consolidate before v22 traffic
  goes live or PCG seeds and traffic seeds will drift apart silently.
* `AI/AIMath.h` uses `Normalize(v, {0,0,1})` and `MoveTowards` propagate NaN if
  fed NaN — no current consumer does, but `RoadNetwork` can (C17-10).

## 6. Performance (measured, this round)

Per-tick cost of `TrafficNetwork::Step` on a 64-lane ring (Release, `/EHsc`):

| vehicles | 5 000 ticks | per tick |
|---|---|---|
| 8 | 19.8 ms | 0.0040 ms |
| 32 | 179.1 ms | 0.0358 ms |
| 64 | 282.8 ms | 0.0566 ms |

Scaling is super-linear (4× vehicles → 9× time): `FindLeader` is O(V·5) with a
`ChooseSuccessor` per hop, `FindVehicle`/`IsLaneClear` are O(V), and
`UpdateReservations` erases from the front of a `std::vector`. For a 2 000-lane
city at ~200 vehicles this is the dominant AI cost; index the vehicles by lane
(and keep per-lane sorted lists) before shipping. Also note
`RoadNetwork`'s per-frame cost (AI-11, previously reported): `FindLane` /
`FindIntersection` are O(n), `ProjectOntoLane` re-samples the spline and
`LaneLength` re-computes the arc-length table on every call.

## 7. Reproduction

```bat
:: from F:\AG3D\AG3dC++
call "C:\Program Files\Microsoft Visual Studio\2026\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /std:c++20 /EHsc /I src v22r_c17_tests.cpp src\AI\Core\*.cpp ^
   src\AI\Population\*.cpp src\AI\v22\*.cpp /Fe:F:\WinTemp\v22r_c17_tests.exe
F:\WinTemp\v22r_c17_tests.exe
```

Expected on the audited tree (2026-12-10): `RESULT: ALL REGRESSION CHECKS PASSED`
plus `summary: 0 regression failure(s), 13 open finding(s)`. Every finding is
either a `FINDING:` line (defect still present) or a `fixed:` line (defect
closed by a later change).

## 8. Prioritised fix plan

| Order | Id | Where | Fix |
|---|---|---|---|
| 1 | C17-01/02 | `TrafficVehicle.cpp:863-898, 1112-1136, 669-713` | reachability-aware `ChooseSuccessor`; bounded intersection ownership (revoke on timeout); release when the body is cleared rather than only on the body exit |
| 2 | C17-03 | `TrafficVehicle.cpp:348-355` | `lane.groupMembers = m_groups[lane.group];` (unblocks the whole lane-change feature, 1 line) |
| 3 | C17-04 | `TrafficVehicle.cpp:614-627` | reject movement lanes in `AddVehicle`, or reserve atomically |
| 4 | C17-05 | `TrafficVehicle.h:294-321` | bounds-check the public accessors and the geometry helpers; return a static empty record |
| 5 | C17-07 | `Perception.cpp` | cap `m_memory` + evict lowest confidence; index by id |
| 6 | C17-06/08/09/10/11 | see §2 | small constructor/timer/validation fixes |
| 7 | §6 | `TrafficVehicle.cpp`, `RoadNetwork.cpp` | vehicle-by-lane index; cached arc-length + `unordered_map` graph lookups |

## 9. Note on prior rounds

AI-1..AI-19 (c03) and F-01..F-07 (b03) were re-checked against the current tree
rather than assumed. Status: AI-18 (raw lateral error) and the original
`m_releaseIntersection` deadlock are **fixed**; AI-15 (C17-05), AI-16
(C17-02), AI-12 (C17-10), AI-5 (C17-09), AI-3 (C17-11), AI-2 (C17-07), F-04
(C17-03) and F-07 (C17-06) are **still open** and reproduced here. AI-8's
"anchor blocks all respawn" claim was re-tested and does **not** reproduce:
`FindSpawnCandidate` scans every anchor, not just the round-robin start.

---

*Delivered inside `AG3dC++\docs\REVIEW_v22_c17.md`; tests in
`AG3dC++\v22r_c17_tests.cpp`. No engine source was modified.*

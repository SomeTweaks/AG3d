# GAMEPLAY v22 — MissionRunner + PickupSpawner

**Agent zone:** gameplay (tests / `src/Gameplay/v22`, docs). **Status:** implemented,
built and green (`v22f_gameplay_tests.cpp`, 7216/7216 checks, Debug + `/O2` identical).

## 1. What was added

| File | Purpose |
| --- | --- |
| `src/Gameplay/v22/MissionRunner.h` | Deterministic spline-mission runner (public API + tuning). |
| `src/Gameplay/v22/MissionRunner.cpp` | Implementation. Fixed timestep, event queue, completion states. |
| `src/Gameplay/v22/PickupSpawner.h` | Deterministic pickup placement over lots/roads (health/ammo/armor), respawn timers, magnet radius. |
| `src/Gameplay/v22/PickupSpawner.cpp` | Implementation. Integer-tick timers, bounded allocation. |
| `v22f_gameplay_tests.cpp` (repo root) | Regression tests: event order, golden hashes, exact respawn ticks, NaN/bound checks. |
| `docs/GAMEPLAY_v22.md` | This document. |

Nothing existing was modified (including `CMakeLists.txt`). The only
pre-existing file read for reference was `src/Core/Spline/SpatialSpline.cpp`
(read-only usage) plus `Core/Math/AGMath.h`.

## 2. Hard constraints (shared by both modules)

* C++20, **no renderer / platform / OS dependencies** (no D3D12, no Win32, no
  `rand()`, no `time()`, no static mutable state, no threads).
* Only dependency: `src/Core/Math/AGMath.h` (`Vector3`, `Aabb`,
  `DeterministicRng`, `Hash32`, `HashCombine`, `Lerp`, `Normalize`, …) and, for
  the mission runner, `src/Core/Spline/SpatialSpline.h`.
* **Deterministic:** two instances built from the same inputs and stepped with
  the same `dt` sequence are *bit*-identical (tests compare floats with
  `memcmp`).
* **Fixed timestep:** `Step(dt)` accumulates real time and runs whole
  `fixedDt` ticks. Host frame rate never changes the timeline.
* Tuning is plain public data (ImGui-bindable). No hidden state.

## 3. MissionRunner

Namespace: `ag3d::gameplay::v22`. Follows a `SpatialSpline` at a constant speed,
fires node events into a FIFO, reports completion.

### 3.1 Types

```cpp
enum class MissionEventType : std::uint8_t {
    SpawnNPC, TriggerPoliceChase, Explosion, CameraFlythrough, DeliveryPoint,
};
enum class MissionStatus : std::uint8_t { Running, Completed, Failed };

struct MissionTuning {
    float fixedDt = 1.0f / 60.0f;   // fixed simulation step
    float speed   = 8.0f;           // metres/second along the spline
    int   maxSubstepsPerFrame = 8;  // death-spiral guard
    float maxFrameSeconds = 0.25f;  // per-Step(dt) clamp, <= 0 disables
    float defaultCameraSeconds = 0.0f;
    float timeoutSeconds = 0.0f;    // <= 0 disables the timeout
    bool  completeAtSplineEnd = true;
    bool  finishDuringCameraLock = false;
    std::uint32_t historyHashSeed = 0x4D495353u; // "MISS"
};

struct MissionEventDef {          // authored event
    float t = 0.0f;               // normalized spline time, clamped to [0,1]
    std::uint32_t id = 0;
    MissionEventType type = MissionEventType::SpawnNPC;
    float radius = 5.0f;          // blast / spawn radius
    std::uint32_t count = 1;      // payload (NPC count, ...)
    float cameraSeconds = 0.0f;   // flythrough hold, 0 -> tuning default
};

struct MissionDefinition { std::string name; std::vector<Vector3> splinePoints;
                           std::vector<MissionEventDef> events; };

struct MissionState { float splineTime; Vector3 position, tangent; float speed;
                      float elapsedSeconds; std::uint64_t tick;
                      float accumulatorSeconds; float distanceFraction;
                      float distanceTravelled; float cameraLockSeconds;
                      std::uint32_t activeCameraLockEventId;
                      std::uint32_t eventsFired, pendingEvents; };

struct MissionEventFired {        // what gameplay code consumes
    std::uint32_t id; MissionEventType type; std::uint64_t tick;
    float missionTime, splineTime; Vector3 position, tangent;
    float radius; std::uint32_t count; float cameraSeconds;
};
```

### 3.2 API

```cpp
MissionRunner(const MissionDefinition&, MissionTuning = {});
void Reset() noexcept;
void SetDefinition(const MissionDefinition&) noexcept;
void SetTuning(const MissionTuning) noexcept;

void Step(float dt) noexcept;                        // fixed-timestep advance
bool PopEvent(MissionEventFired& out) noexcept;      // FIFO drain
std::size_t DrainEvents(std::vector<MissionEventFired>& out) noexcept;
std::size_t PendingEventCount() const noexcept;

const MissionState& State() const noexcept;
MissionStatus Status() const noexcept;               // Running/Completed/Failed
bool IsFinished() const noexcept;

const std::vector<MissionEventFired>& History() const noexcept;
std::uint32_t HistoryHash() const noexcept;          // rolling, quantized hash
std::size_t EventCount() const noexcept;
std::size_t FiredCount(MissionEventType) const noexcept;
float SplineLength() const noexcept;                 // cached arc length
const spline::SpatialSpline& Spline() const noexcept;

// convenience: Position() / Tangent() / Speed() / SplineTime() /
//              ElapsedSeconds() / Tick()
[[nodiscard]] MissionEventType FromSplineEventType(spline::SplineEvent::Type);
[[nodiscard]] std::int32_t Quantize1024(float);      // hash lattice helper
```

### 3.3 Semantics worth knowing

* **Arc-length parameterisation:** `t` is derived from
  `distanceTravelled / splineLength`, so a constant `speed` really is metres
  per second (not "control-point parameter units per second"). The length is
  sampled at a fixed 256 taps and cached.
* **Event firing:** events are `stable_sort`ed by `t`, so events on the same
  node keep authored order. An event fires on the first tick whose `t` reaches
  it, and it reports *its own* `splineTime`/position (not the runner's current
  `t`), so the payload stays exact even when a big `dt` lands several ticks
  past the node.
* **Queue:** `Step()` never blocks the host; events wait in `m_queue` for
  `PopEvent`/`DrainEvents`. A finished mission keeps its queue drainable.
* **Substep bounding:** one `Step(dt)` runs at most `maxSubstepsPerFrame`
  ticks; the remainder carries in the accumulator, and `dt` is clamped by
  `maxFrameSeconds`, so a long stall (alt-tab, load hitch) cannot spiral.
* **Completion:** `DeliveryPoint` event → `Completed` immediately; reaching
  `t == 1` → `Completed` when `completeAtSplineEnd`; exceeding
  `timeoutSeconds` → `Failed` (and the runner becomes inert).
* **Camera flythrough:** sets `cameraLockSeconds`; while locked the runner
  holds its pose (`speed == 0`, `splineTime` frozen) and cannot complete
  unless `finishDuringCameraLock`.
* **History hash:** `HashCombine` over quantized (1/1024 lattice) id / type /
  tick / times / position / radius / count / camera duration. Quantization is
  what makes it optimization-level independent.

### 3.4 Usage (the `ENGINE_DOCS.md` example)

```cpp
using namespace ag3d::gameplay::v22;

MissionDefinition def;
def.name = "DeliveryMission";
def.splinePoints = {{-50,2,-50}, {0,2,0}, {50,2,-50}};      // 3+ points!
MissionEventDef spawn{};
spawn.t = 0.0f; spawn.id = 10u; spawn.type = MissionEventType::SpawnNPC;
spawn.radius = 6.0f; spawn.count = 1u;
MissionEventDef cam = spawn;                       // node 0.5: camera flythrough
cam.t = 0.5f; cam.id = 11u; cam.type = MissionEventType::CameraFlythrough;
MissionEventDef boom = spawn;                      // node 1.0: explosion
boom.t = 1.0f; boom.id = 12u; boom.type = MissionEventType::Explosion; boom.radius = 5.0f;
def.events = {spawn, cam, boom};

MissionTuning tuning; tuning.speed = 12.0f;
MissionRunner mission(def, tuning);

std::vector<MissionEventFired> events;
mission.Step(frameDt);                 // engine frame
mission.DrainEvents(events);
for (const MissionEventFired& e : events) {
    switch (e.type) { /* spawn NPC / explosion / camera cut / delivery */ }
}
if (mission.IsFinished()) { /* award, cleanup, next mission */ }
```

## 4. PickupSpawner

Namespace: `ag3d::gameplay::v22`.

### 4.1 Types

```cpp
enum class PickupKind : std::uint8_t { Health = 0, Ammo = 1, Armor = 2 };
inline constexpr int kPickupKindCount = 3;

struct PickupKindTuning {              // per kind
    float weight = 1.0f;               // relative frequency
    float respawnSeconds = 20.0f;
    float magnetRadius = 2.0f;         // collection radius
    float amount = 25.0f;              // payload
    float pickupRadius = 0.4f;         // gizmo/physics radius
};
[[nodiscard]] std::array<PickupKindTuning, kPickupKindCount>
DefaultPickupKindTuning() noexcept;    // Health 20s/2.2m/25, Ammo 15s/2.0m/30,
                                       // Armor 35s/2.4m/50 (weight 0.6)

struct PickupLot { Aabb bounds; };     // pickup sits on bounds.maximum.y
struct PickupRoad { Vector3 a, b; float width = 8.0f; };

struct PickupSpawnerTuning {
    float fixedDt = 1.0f / 60.0f;
    std::uint32_t maxPickups = 256;    // hard cap
    float minSeparation = 3.0f;        // XZ distance between pickups
    float lotInset = 2.0f;             // keep off lot AABB edges
    int   maxPerLot = 3;
    float roadSpacing = 40.0f;
    float roadSideOffset = 1.2f;       // extra clearance past width/2
    float minRoadLength = 8.0f;        // shorter roads are skipped
    int   maxPlacementAttemptsPerLot = 16;   // attempt bounds
    int   maxPlacementsPerRoad = 64;
    std::uint32_t seed = 0x5EED1234u;
    std::array<PickupKindTuning, kPickupKindCount> kinds = DefaultPickupKindTuning();
};

struct Pickup { Vector3 position; PickupKind kind; std::uint32_t id, source;
                bool available; std::uint32_t respawnTicksRemaining,
                respawnTicksTotal, timesCollected; };
struct PickupCollection { std::uint32_t id; PickupKind kind; float amount;
                          Vector3 position; float distance; };
struct PickupStats { std::size_t totalPickups, availablePickups, collectedTotal;
                     std::uint64_t tick; float elapsedSeconds;
                     std::array<std::uint32_t, 3> totalPerKind,
                     availablePerKind, collectedPerKind; };
```

### 4.2 API

```cpp
explicit PickupSpawner(const PickupSpawnerTuning&);   // world empty; Build() no-op

void ClearWorld() noexcept;
void AddLot(const PickupLot&) noexcept;   // also AddLot(const Aabb&)
void AddRoad(const PickupRoad&) noexcept;
const std::vector<PickupLot>& Lots() const noexcept;
const std::vector<PickupRoad>& Roads() const noexcept;

void SetTuning(const PickupSpawnerTuning&) noexcept;  // re-places + resets
PickupSpawnerTuning& Tuning() noexcept;
const PickupSpawnerTuning& Tuning() const noexcept;

void Reset() noexcept;   // re-place from seed + world, clear timers/stats
void Build() noexcept;   // placement only

void Step(float dt) noexcept;                 // fixed timestep
bool TryCollect(const Vector3& collector, PickupCollection& out) noexcept;
std::size_t CollectWithin(const Vector3&, float maxDistance,
                          std::vector<PickupCollection>& out) noexcept;

const std::vector<Pickup>& Pickups() const noexcept;
PickupStats Stats() const noexcept;
std::size_t PickupCount() const noexcept;
std::uint64_t Tick() const noexcept;
float ElapsedSeconds() const noexcept;
float FixedDt() const noexcept;
std::uint32_t RespawnTicks(PickupKind) const noexcept;   // >= 1, rounded
std::uint32_t PlacementHash() const noexcept;
bool HasWorld() const noexcept;
[[nodiscard]] Vector3 HorizontalPerpendicular(const Vector3& dir) noexcept;
```

### 4.3 Semantics worth knowing

* **Placement order is fixed:** lots in insertion order (each up to
  `maxPerLot`, drawn with `DeterministicRng`), then roads in insertion order
  (every `roadSpacing` metres, alternating sides). Rejected candidates
  (separation) consume RNG draws, so the layout is a pure function of
  `(world order, seed, tuning)`.
* **Bounded:** `m_pickups.size() <= maxPickups` always; placement loops are
  attempt-bounded (`maxPlacementAttemptsPerLot`, `maxPlacementsPerRoad`), so a
  degenerate world can neither allocate unboundedly nor hang.
* **Respawn is exact in ticks:** `RespawnTicks(kind)` =
  `round(kind.respawnSeconds / fixedDt)` (>= 1). `Step()` decrements the
  remaining counter once per fixed tick; a collected pickup becomes available
  again exactly `RespawnTicks` ticks after collection, independent of frame
  rate.
* **Magnet:** collection uses the *3D* distance to the per-kind `magnetRadius`;
  separation/placement uses the XZ plane (a lot on a roof does not collide
  with the street below).
* **Ids:** `HashCombine` over `(seed, placement index, kind, position)` —
  layout independent, unique, non-zero.
* `source == 0` marks a lot pickup, `source == roadIndex + 1` a curb pickup.

## 5. Tests

`v22f_gameplay_tests.cpp` (root, plain `main()`, `Require()` aborts on
failure — same convention as `BuildingGenerator_tests.cpp` /
`v22pcgd_tests.cpp`).

Build & run (exactly the verification command):

```bat
cmd /c vcvars64 + cd /d F:\AG3D\AG3dC++ && ^
cl /std:c++20 /EHsc /I src v22f_gameplay_tests.cpp ^
   src\Gameplay\v22\MissionRunner.cpp src\Gameplay\v22\PickupSpawner.cpp ^
   src\Core\Spline\SpatialSpline.cpp /Fe:F:\WinTemp\v22f_tests.exe
F:\WinTemp\v22f_tests.exe
```

### 5.1 Coverage

MissionRunner:

* ENGINE_DOCS "DeliveryMission" example → 3 events in authored order,
  completion at `t == 1`, tangent normalized.
* **Golden history hash** pinned (below), plus a second independent runner
  compared field-by-field with `memcmp` on every float.
* Frame-rate independence: 1x/2x/3x/7x `fixedDt` frame patterns reproduce the
  reference tick count, timeline *and* bit-identical hash; long-stall clamping
  and accumulator carry-over; a stalled run still ends with the golden hash.
* Exact fire tick: `tick == ceil(eventT * splineLength / speed / fixedDt)`.
* Completion states: end-of-spline, timeout failure, inert after finish,
  camera hold (frozen `splineTime`, `speed == 0`), `finishDuringCameraLock`
  saves exactly `cameraSeconds / fixedDt` ticks.
* Queue FIFO: 6 events on node 0 all fire on tick 1 in authored order,
  `PopEvent` drains, `DrainEvents` clears.
* Spline following: `Position() == Spline().Evaluate(t)` every tick, all
  finite; empty / single-point / zero-speed definitions produce no NaN;
  NaN/negative/inf `dt` are ignored.
* No NaN on every position/tangent/hash input.

PickupSpawner:

* **Golden placement hash** pinned (below); a second spawner reproduces the
  layout bit-exactly; a different seed produces a different layout.
* Geometry: no NaN, unique non-zero ids, XZ separation honoured, road pickups
  exactly `width/2 + roadSideOffset` off the centreline at road height.
* Bounds: `maxPickups` cap with 40 lots, attempt-bounded placement, short
  roads skipped, empty world.
* **Exact respawn timing:** unavailable after `RespawnTicks - 1` steps,
  available on step `RespawnTicks`, repeatable over multiple cycles, stats
  consistent with the raw list.
* Magnet: just outside the radius collects nothing, just inside collects;
  unavailable pickups are unreachable; `CollectWithin` is nearest-first,
  honours both the range cap and the per-kind magnet, returns 0 when the pool
  is exhausted.
* Fixed-timestep independence (1x/2x frame patterns) and a 4000-step churn
  loop with no NaN and bounded counts.

### 5.2 Pinned golden values

```text
golden mission history hash = 0x44161338   (GoldenMission, 6 events, 3126 ticks,
                                            fixedDt = 1/60, speed = 9.5 m/s)
golden pickup placement hash = 0x8DBE483D  (3 lots + 2 roads, seed 0x5EED1234,
                                            18 pickups)
```

Both hashes are identical in **Debug (`/Od /Zi`)**, default and **`/O2`**
builds and across repeated runs. If a change legitimately moves them, update
the two `const std::uint32_t golden = ...` lines in
`v22f_gameplay_tests.cpp` and note the new values here.

Current result: `PASS: 7216/7216 checks` (both Debug and `/O2`, run twice
each).

## 6. Integration checklist (for the lead wiring CMake)

1. Add a static library, e.g.

   ```cmake
   add_library(GameplayV22 STATIC
       src/Gameplay/v22/MissionRunner.cpp
       src/Gameplay/v22/PickupSpawner.cpp)
   target_include_directories(GameplayV22 PUBLIC src)
   # needs ag3d::splines (SpatialSpline.cpp) linked into whatever uses it
   ```

2. Add the test executable (no CMake edit needed for standalone verification):

   ```cmake
   add_executable(v22f_gameplay_tests v22f_gameplay_tests.cpp)
   target_link_libraries(v22f_gameplay_tests PRIVATE GameplayV22 Splines)
   add_test(NAME v22f_gameplay_tests COMMAND v22f_gameplay_tests)
   ```

3. Include paths: module headers include `../../Core/Math/AGMath.h` and
   `../../Core/Spline/SpatialSpline.h` relatively, so any of
   `/I src`, `/I <root>` or no extra include dir works. The test includes
   `Gameplay/v22/*.h`, i.e. it needs `/I src` (matches the other v22 tests).
4. Call `MissionRunner::Step(frameDt)` and `PickupSpawner::Step(frameDt)`
   once per simulation frame from the same fixed-order place in the frame;
   drain mission events and pickups after all `Step()` calls so replays stay
   deterministic.
5. Do not feed raw host `dt` (use the clamped value the engines already use);
   both modules clamp internally, but a huge `dt` still costs
   `maxSubstepsPerFrame` ticks.
6. `PickupSpawner::AddLot/AddRoad` only record input — call `Build()` (or
   `Reset()`/`SetTuning()`) after the world changes.
7. Editor binding: every tuning field is public and plain data; nothing in
   either module needs a renderer, device or filesystem.

## 7. Known issues in read-only dependencies (for the owning agents)

1. **`SpatialSpline.cpp` 2-point spline is out of bounds.** In
   `PointOnSegment`/`TangentOnSegment` the `seg == 0` branch executes
   `p3 = p.size() > 3 ? p[3] : p[2]`, which reads `p[2]` when the spline holds
   exactly two control points. That produced garbage (and *non-deterministic*,
   run-to-run different) positions in testing. Fix: use
   `p.size() > 2 ? p[2] : p[1]` for `p2` and clamp `p3` to
   `p[p.size() - 1]`. `MissionRunner` currently works around it by
   interpolating the centreline for 2-point definitions (`EvaluateAt`,
   `TangentAt`, `SplineLength`) and by sampling `SpatialSpline` only with
   >= 3 control points — please fix the source so the workaround can go away.
2. **`SpatialSpline::AddEvent(t, type)` drops `t`.** `SplineEvent` has no time
   field and the sort comparator is `return false` (insertion order only), so
   spline events cannot be scheduled. `MissionRunner` therefore owns its own
   `MissionEventDef` schedule; if `SplineEvent` gains a `float t` member plus a
   real sort, the bridge is `FromSplineEventType()` + a schedule rebuild.
3. Minor (pre-existing warnings, not blocking): unused `best_t`/`frac` locals
   and unreferenced `max_t`/`a`/`b` parameters in `SpatialSpline.cpp`.

## 8. Follow-up ideas

* `MissionRunner`: scripted "wait for player" checkpoints, spline reversal,
  and a serialized replay header (definition + tick count) for golden tests.
* `PickupSpawner`: vehicle/road-side magnet polarity, pickup kinds driven from
  `CityStyleProfile`, and a streaming hook so pickups follow the active
  `WorldPartition` cells.
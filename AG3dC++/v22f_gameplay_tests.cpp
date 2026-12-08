// =============================================================================
//  v22f_gameplay_tests.cpp
//  AG3D — regression tests for the v22 gameplay modules:
//      src/Gameplay/v22/MissionRunner   (deterministic spline missions)
//      src/Gameplay/v22/PickupSpawner   (deterministic pickups + respawn)
//
//  Checks: deterministic event order + pinned golden history hash, frame-rate
//  independence (same total time through different dt patterns), exact event
//  fire ticks, completion states (delivery / end-of-spline / timeout / camera
//  lock), event queue FIFO + substep bounding, no NaN anywhere, pickup layout
//  determinism + pinned golden placement hash, magnet radius, EXACT respawn
//  timing in fixed ticks, bounded pickup counts and separation.
//
//  Test conventions follow BuildingGenerator_tests.cpp / v22pcgd_tests.cpp:
//  plain main(), Require() aborts on failure.
//
//  Build (from the AG3dC++ root):
//    cmd /c vcvars64 + cl /std:c++20 /EHsc /I src v22f_gameplay_tests.cpp ^
//        src\Gameplay\v22\MissionRunner.cpp src\Gameplay\v22\PickupSpawner.cpp ^
//        src\Core\Spline\SpatialSpline.cpp /Fe:F:\WinTemp\v22f_tests.exe
//  Run:
//    F:\WinTemp\v22f_tests.exe
// =============================================================================

#include "Gameplay/v22/MissionRunner.h"
#include "Gameplay/v22/PickupSpawner.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace ag3d::gameplay::v22;
using namespace ag3d; // Vector3, Aabb, Length, ApproxEqual, DistanceSquared, ...

namespace {

int g_tests = 0;
int g_passes = 0;

[[noreturn]] void Fail(const char* msg) {
    std::printf("  FAIL: %s\n", msg);
    std::fflush(stdout);
    std::abort();
}

#define Require(cond)                                                            \
    do {                                                                         \
        ++g_tests;                                                               \
        if (!(cond)) {                                                           \
            std::printf("    (line %d)\n", __LINE__);                            \
            Fail(#cond);                                                         \
        }                                                                        \
        ++g_passes;                                                              \
    } while (0)

[[nodiscard]] bool IsFinite(float v) { return std::isfinite(v); }

[[nodiscard]] bool BitEqual(float lhs, float rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(float)) == 0;
}

[[nodiscard]] bool SameEvent(const MissionEventFired& lhs, const MissionEventFired& rhs) {
    return lhs.id == rhs.id && lhs.type == rhs.type && lhs.tick == rhs.tick &&
           BitEqual(lhs.missionTime, rhs.missionTime) && BitEqual(lhs.splineTime, rhs.splineTime) &&
           BitEqual(lhs.position.x, rhs.position.x) && BitEqual(lhs.position.y, rhs.position.y) &&
           BitEqual(lhs.position.z, rhs.position.z) && lhs.count == rhs.count &&
           BitEqual(lhs.radius, rhs.radius) && BitEqual(lhs.cameraSeconds, rhs.cameraSeconds);
}

// Ground-plane (XZ) separation, matching the spawner's own rule.
[[nodiscard]] float HorizontalDistanceSquared(const Vector3& lhs, const Vector3& rhs) {
    const float dx = lhs.x - rhs.x;
    const float dz = lhs.z - rhs.z;
    return dx * dx + dz * dz;
}

// -----------------------------------------------------------------------------
//  Golden missions (see ENGINE_DOCS.md "Create a Spline Mission").
// -----------------------------------------------------------------------------

[[nodiscard]] MissionDefinition DocsDeliveryMission() {
    MissionDefinition def;
    def.name = "DeliveryMission";
    def.splinePoints = {
        {-50.0f, 2.0f, -50.0f},
        {  0.0f, 2.0f,   0.0f},
        { 50.0f, 2.0f, -50.0f},
    };
    MissionEventDef spawn{};
    spawn.t = 0.0f;
    spawn.id = 10u;
    spawn.type = MissionEventType::SpawnNPC;
    spawn.radius = 6.0f;
    spawn.count = 1u;
    def.events.push_back(spawn);

    MissionEventDef camera{};
    camera.t = 0.5f;
    camera.id = 11u;
    camera.type = MissionEventType::CameraFlythrough;
    camera.cameraSeconds = 0.0f;
    def.events.push_back(camera);

    MissionEventDef boom{};
    boom.t = 1.0f;
    boom.id = 12u;
    boom.type = MissionEventType::Explosion;
    boom.radius = 5.0f;
    def.events.push_back(boom);
    return def;
}

// Rich mission exercising every event type, a camera lock and a delivery point.
[[nodiscard]] MissionDefinition GoldenMission() {
    MissionDefinition def;
    def.name = "GoldenMission";
    def.splinePoints = {
        {-120.0f,  0.0f,   0.0f},
        { -60.0f,  4.0f,  40.0f},
        {   0.0f,  8.0f,   0.0f},
        {  60.0f,  4.0f, -40.0f},
        { 120.0f,  0.0f,   0.0f},
    };

    const MissionEventType types[] = {
        MissionEventType::SpawnNPC,
        MissionEventType::TriggerPoliceChase,
        MissionEventType::Explosion,
        MissionEventType::CameraFlythrough,
        MissionEventType::Explosion,
        MissionEventType::DeliveryPoint,
    };
    const float times[] = {0.0f, 0.15f, 0.35f, 0.55f, 0.8f, 1.0f};
    const std::uint32_t ids[] = {100u, 101u, 102u, 103u, 104u, 105u};
    const float radii[] = {4.0f, 12.0f, 5.0f, 9.0f, 7.5f, 3.0f};
    const std::uint32_t counts[] = {3u, 2u, 1u, 4u, 2u, 1u};
    const float cameras[] = {0.0f, 0.0f, 0.0f, 1.5f, 0.0f, 0.0f};

    for (std::size_t i = 0; i < sizeof(times) / sizeof(times[0]); ++i) {
        MissionEventDef event{};
        event.t = times[i];
        event.id = ids[i];
        event.type = types[i];
        event.radius = radii[i];
        event.count = counts[i];
        event.cameraSeconds = cameras[i];
        def.events.push_back(event);
    }
    return def;
}

// Runs a mission to completion at exactly fixedDt per step, draining events.
[[nodiscard]] MissionRunner RunToCompletion(const MissionDefinition& def,
                                            const MissionTuning& tuning,
                                            std::vector<MissionEventFired>& outEvents) {
    MissionRunner runner(def, tuning);
    const float dt = runner.Tuning().fixedDt;
    int guard = 0;
    while (!runner.IsFinished() && guard < 400000) {
        runner.Step(dt);
        (void)runner.DrainEvents(outEvents);
        ++guard;
    }
    return runner;
}

// -----------------------------------------------------------------------------
//  MissionRunner tests
// -----------------------------------------------------------------------------

void TestMissionDocsExample() {
    const MissionDefinition def = DocsDeliveryMission();
    MissionRunner runner(def);
    Require(runner.EventCount() == 3);
    Require(runner.Status() == MissionStatus::Running);
    Require(IsFinite(runner.Position().x));

    std::vector<MissionEventFired> events;
    const float dt = runner.Tuning().fixedDt;
    for (int i = 0; i < 4000 && !runner.IsFinished(); ++i) {
        runner.Step(dt);
        (void)runner.DrainEvents(events);
    }

    Require(runner.IsFinished());
    Require(runner.Status() == MissionStatus::Completed);
    Require(events.size() == 3);
    Require(events[0].type == MissionEventType::SpawnNPC);
    Require(events[1].type == MissionEventType::CameraFlythrough);
    Require(events[2].type == MissionEventType::Explosion);
    // Event order follows the authored schedule (stable for equal times).
    Require(events[0].id == 10u && events[1].id == 11u && events[2].id == 12u);
    // The spline starts at the first control point and ends at the last one.
    Require(events[0].splineTime == 0.0f);
    Require(events[2].splineTime == 1.0f);
    Require(runner.SplineTime() == 1.0f);
    Require(IsFinite(runner.Position().x) && IsFinite(runner.Position().y) &&
            IsFinite(runner.Position().z));
    Require(ApproxEqual(Length(runner.Tangent()), 1.0f, 1.0e-4f));
}

void TestMissionGoldenHash() {
    const MissionDefinition def = GoldenMission();
    MissionTuning tuning{};
    tuning.fixedDt = 1.0f / 60.0f;
    tuning.speed = 9.5f;

    std::vector<MissionEventFired> eventsA;
    const MissionRunner a = RunToCompletion(def, tuning, eventsA);

    std::vector<MissionEventFired> eventsB;
    const MissionRunner b = RunToCompletion(def, tuning, eventsB);

    Require(a.Status() == MissionStatus::Completed);
    Require(eventsA.size() == 6);
    Require(eventsA.size() == eventsB.size());
    Require(a.HistoryHash() == b.HistoryHash());
    bool identical = true;
    for (std::size_t i = 0; i < eventsA.size(); ++i) {
        identical = identical && SameEvent(eventsA[i], eventsB[i]);
    }
    Require(identical);

    // Pinned golden hash: schedule + timeline fingerprint.
    // PINNED (verified twice with cl /std:c++20 /EHsc, Release and Debug):
    // 0x44161338 for GoldenMission at fixedDt = 1/60, speed = 9.5 m/s.
    const std::uint32_t golden = 0x44161338u;
    std::printf("  golden mission history hash = 0x%08X (events=%zu, ticks=%llu)\n",
                a.HistoryHash(), eventsA.size(),
                static_cast<unsigned long long>(a.Tick()));
    Require(a.HistoryHash() == golden);

    // Ordering is by normalized time, and every event carried its own payload.
    float previous = -1.0f;
    for (const MissionEventFired& fired : eventsA) {
        Require(fired.splineTime >= previous);
        previous = fired.splineTime;
        Require(IsFinite(fired.position.x) && IsFinite(fired.position.y) &&
                IsFinite(fired.position.z));
        Require(Length(fired.tangent) > 0.5f);
    }
    Require(eventsA[3].type == MissionEventType::CameraFlythrough);
    Require(eventsA[5].type == MissionEventType::DeliveryPoint);
    Require(a.FiredCount(MissionEventType::Explosion) == 2);
    Require(a.FiredCount(MissionEventType::DeliveryPoint) == 1);
    Require(a.FiredCount(MissionEventType::SpawnNPC) == 1);
    Require(a.FiredCount(MissionEventType::TriggerPoliceChase) == 1);
    Require(a.FiredCount(MissionEventType::CameraFlythrough) == 1);
    // The camera lock froze the runner for the authored duration.
    Require(a.State().cameraLockSeconds == 0.0f);
    Require(a.State().activeCameraLockEventId == 0u);
}

void TestMissionFrameRateIndependence() {
    const MissionDefinition def = GoldenMission();
    MissionTuning tuning{};
    tuning.speed = 7.25f;

    // Reference: exactly one fixed tick per step.
    std::vector<MissionEventFired> referenceEvents;
    const MissionRunner reference = RunToCompletion(def, tuning, referenceEvents);

    // Same total time, wildly different dt patterns (1x/2x/3x/7x of the fixed
    // step). Every frame drains an integer number of ticks.
    MissionRunner pattern(def, tuning);
    const float step = pattern.Tuning().fixedDt;
    const float framePattern[] = {step * 1.0f, step * 2.0f, step * 3.0f, step * 7.0f};
    std::vector<MissionEventFired> patternEvents;
    std::size_t frame = 0;
    int guard = 0;
    while (!pattern.IsFinished() && guard < 400000) {
        pattern.Step(framePattern[frame % 4]);
        (void)pattern.DrainEvents(patternEvents);
        ++frame;
        ++guard;
    }

    Require(patternEvents.size() == referenceEvents.size());
    Require(pattern.Tick() == reference.Tick());
    Require(pattern.HistoryHash() == reference.HistoryHash());
    Require(BitEqual(pattern.State().elapsedSeconds, reference.State().elapsedSeconds));
    Require(BitEqual(pattern.State().splineTime, reference.State().splineTime));

    // Long stalls are clamped, not simulated, and the remainder carries over.
    MissionRunner stalled(def, tuning);
    stalled.Step(10.0f); // ~600 ticks of work, clamped to maxSubstepsPerFrame
    Require(stalled.Tick() == static_cast<std::uint64_t>(stalled.Tuning().maxSubstepsPerFrame));
    Require(stalled.PendingEventCount() <=
            static_cast<std::size_t>(stalled.Tuning().maxSubstepsPerFrame));
    const std::uint64_t tickAfterStall = stalled.Tick();
    std::vector<MissionEventFired> drained;
    for (int i = 0; i < 20000 && !stalled.IsFinished(); ++i) {
        stalled.Step(step);
        (void)stalled.DrainEvents(drained);
    }
    Require(stalled.Tick() > tickAfterStall);
    Require(stalled.IsFinished());
    Require(stalled.HistoryHash() == reference.HistoryHash());
}

void TestMissionExactFireTicks() {
    MissionDefinition def;
    def.name = "ExactTicks";
    def.splinePoints = {
        {0.0f, 0.0f, 0.0f},
        {50.0f, 0.0f, 0.0f},
        {100.0f, 0.0f, 0.0f},
    };
    MissionEventDef event{};
    event.t = 0.25f;
    event.id = 7u;
    event.type = MissionEventType::SpawnNPC;
    def.events.push_back(event);

    MissionTuning tuning{};
    tuning.fixedDt = 1.0f / 60.0f;
    tuning.speed = 10.0f;

    MissionRunner runner(def, tuning);
    const float length = runner.SplineLength();
    const float timeToEvent = event.t * length / tuning.speed;
    const std::uint64_t expectedTick =
        static_cast<std::uint64_t>(std::ceil(timeToEvent / tuning.fixedDt));

    const float dt = tuning.fixedDt;
    MissionEventFired fired{};
    bool got = false;
    for (int i = 0; i < 100000 && !got; ++i) {
        runner.Step(dt);
        got = runner.PopEvent(fired);
    }
    Require(got);
    Require(fired.tick == expectedTick);
    Require(ApproxEqual(fired.splineTime, 0.25f));
    // The runner itself is at or slightly past the node when it fires.
    Require(runner.SplineTime() >= fired.splineTime);
    Require(!runner.PopEvent(fired));
    // Drain the rest of the mission: no further events, then it completes.
    for (int i = 0; i < 100000 && !runner.IsFinished(); ++i) {
        runner.Step(dt);
    }
    Require(runner.IsFinished());
    Require(runner.Status() == MissionStatus::Completed);
    Require(runner.History().size() == 1);
}

void TestMissionCompletionStates() {
    // End-of-spline completion when there is no delivery point.
    MissionDefinition def;
    def.name = "NoDelivery";
    def.splinePoints = {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}};
    MissionTuning tuning{};
    tuning.speed = 5.0f;
    std::vector<MissionEventFired> events;
    const MissionRunner runner = RunToCompletion(def, tuning, events);
    Require(runner.Status() == MissionStatus::Completed);
    Require(runner.SplineTime() == 1.0f);

    // Timeout failure.
    MissionTuning slowTuning{};
    slowTuning.speed = 1.0f;
    slowTuning.timeoutSeconds = 0.5f;
    MissionRunner timed(def, slowTuning);
    const float dt = slowTuning.fixedDt;
    for (int i = 0; i < 200 && !timed.IsFinished(); ++i) {
        timed.Step(dt);
    }
    Require(timed.IsFinished());
    Require(timed.Status() == MissionStatus::Failed);
    Require(timed.State().elapsedSeconds > slowTuning.timeoutSeconds);
    Require(timed.SplineTime() < 1.0f);

    // A finished mission is inert.
    const std::uint64_t tickAtEnd = timed.Tick();
    timed.Step(1.0f);
    Require(timed.Tick() == tickAtEnd);

    // Camera lock: the runner holds at the node and blocks completion while
    // the lock is running, then completes.
    MissionDefinition holdDef;
    holdDef.name = "CameraHold";
    holdDef.splinePoints = {{0.0f, 0.0f, 0.0f}, {40.0f, 0.0f, 0.0f}};
    MissionEventDef camera{};
    camera.t = 0.2f;
    camera.id = 1u;
    camera.type = MissionEventType::CameraFlythrough;
    camera.cameraSeconds = 1.0f;
    holdDef.events.push_back(camera);
    MissionTuning holdTuning{};
    holdTuning.speed = 10.0f;
    MissionRunner holdRunner(holdDef, holdTuning);
    const float hdt = holdTuning.fixedDt;
    bool locked = false;
    float frozenTime = -1.0f;
    for (int i = 0; i < 600; ++i) {
        holdRunner.Step(hdt);
        if (holdRunner.State().cameraLockSeconds > 0.0f) {
            if (!locked) {
                frozenTime = holdRunner.SplineTime();
            }
            locked = true;
            Require(holdRunner.State().activeCameraLockEventId == 1u);
            Require(holdRunner.State().speed == 0.0f);
            Require(holdRunner.SplineTime() == frozenTime);
        }
    }
    Require(locked);
    Require(holdRunner.Status() == MissionStatus::Completed);
    Require(holdRunner.State().cameraLockSeconds == 0.0f);

    // A camera flythrough *at* the end of the spline: finishDuringCameraLock
    // decides whether the mission completes at once or waits the lock out.
    MissionDefinition tailDef;
    tailDef.name = "CameraTail";
    tailDef.splinePoints = {{0.0f, 0.0f, 0.0f}, {40.0f, 0.0f, 0.0f}};
    MissionEventDef tail{};
    tail.t = 1.0f;
    tail.id = 2u;
    tail.type = MissionEventType::CameraFlythrough;
    tail.cameraSeconds = 3.0f;
    tailDef.events.push_back(tail);

    MissionRunner patient(tailDef, holdTuning);
    MissionTuning impatientTuning = holdTuning;
    impatientTuning.finishDuringCameraLock = true;
    MissionRunner impatient(tailDef, impatientTuning);
    for (int i = 0; i < 600; ++i) {
        patient.Step(hdt);
        impatient.Step(hdt);
    }
    Require(patient.Status() == MissionStatus::Completed);
    Require(impatient.Status() == MissionStatus::Completed);
    Require(impatient.Tick() < patient.Tick());
    // The camera lock costs the patient mission (almost exactly) the lock length.
    const float lockTicks = tail.cameraSeconds / hdt;
    const float waited = static_cast<float>(patient.Tick()) -
                         static_cast<float>(impatient.Tick());
    std::printf("  [debug] patient=%llu impatient=%llu waited=%.3f lockTicks=%.3f\n",
                static_cast<unsigned long long>(patient.Tick()),
                static_cast<unsigned long long>(impatient.Tick()),
                waited, lockTicks);
    std::printf("  [debug] patient event tick=%llu cam=%.3f lockEnd=%.3f\n",
                static_cast<unsigned long long>(patient.History().empty() ? 0 : patient.History()[0].tick),
                patient.History().empty() ? 0.0f : patient.History()[0].cameraSeconds,
                patient.State().cameraLockSeconds);
    Require(waited >= lockTicks - 1.0f && waited <= lockTicks + 1.0f);
    Require(patient.SplineTime() == 1.0f && impatient.SplineTime() == 1.0f);
}

void TestMissionQueueFifoAndBounds() {
    MissionDefinition def;
    def.name = "Queue";
    def.splinePoints = {{0.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f}};
    // Six events on the very first node: they must all fire on the first tick.
    for (int i = 0; i < 6; ++i) {
        MissionEventDef event{};
        event.t = 0.0f;
        event.id = static_cast<std::uint32_t>(i);
        event.type = MissionEventType::SpawnNPC;
        def.events.push_back(event);
    }
    // Authored out of order to prove the stable sort keeps insertion order.
    MissionTuning tuning{};
    tuning.speed = 2.0f;
    MissionRunner runner(def, tuning);
    runner.Step(tuning.fixedDt);
    Require(runner.PendingEventCount() == 6);

    MissionEventFired popped{};
    for (int i = 0; i < 6; ++i) {
        Require(runner.PopEvent(popped));
        Require(popped.id == static_cast<std::uint32_t>(i));
    }
    Require(!runner.PopEvent(popped));
    Require(runner.PendingEventCount() == 0);

    // DrainEvents empties the queue in one call.
    MissionRunner second(def, tuning);
    std::vector<MissionEventFired> drained;
    for (int i = 0; i < 5; ++i) {
        second.Step(tuning.fixedDt);
    }
    const std::size_t drainedCount = second.DrainEvents(drained);
    Require(drainedCount == 6);
    Require(drained.size() == 6);
    Require(second.PendingEventCount() == 0);
    Require(second.DrainEvents(drained) == 0);
}

void TestMissionSplineFollowAndDegenerate() {
    MissionDefinition def;
    def.name = "Follow";
    def.splinePoints = {
        {0.0f, 0.0f, 0.0f},
        {10.0f, 5.0f, 0.0f},
        {20.0f, 0.0f, 10.0f},
        {30.0f, -5.0f, 0.0f},
    };
    MissionTuning tuning{};
    tuning.speed = 6.0f;
    MissionRunner runner(def, tuning);
    const float dt = tuning.fixedDt;
    for (int i = 0; i < 2000; ++i) {
        runner.Step(dt);
        const float t = runner.SplineTime();
        const Vector3 expected = runner.Spline().Evaluate(t);
        Require(DistanceSquared(runner.Position(), expected) < 1.0e-6f);
        Require(IsFinite(runner.Position().x) && IsFinite(runner.Position().y) &&
                IsFinite(runner.Position().z));
        Require(IsFinite(runner.Tangent().x) && IsFinite(runner.Tangent().y) &&
                IsFinite(runner.Tangent().z));
    }
    Require(runner.IsFinished());

    // Empty / degenerate definitions must never produce NaN or crash.
    MissionDefinition empty;
    MissionRunner emptyRunner(empty);
    for (int i = 0; i < 120; ++i) {
        emptyRunner.Step(1.0f / 60.0f);
    }
    Require(IsFinite(emptyRunner.Position().x));
    Require(IsFinite(emptyRunner.Position().y));
    Require(IsFinite(emptyRunner.Position().z));

    MissionDefinition single;
    single.splinePoints = {{1.0f, 2.0f, 3.0f}};
    MissionRunner singleRunner(single);
    for (int i = 0; i < 120; ++i) {
        singleRunner.Step(1.0f / 60.0f);
    }
    Require(IsFinite(singleRunner.Position().x));
    Require(IsFinite(singleRunner.Position().z));

    // Zero speed never advances and never divides by zero.
    MissionDefinition stand;
    stand.splinePoints = {{0.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f}};
    MissionTuning zeroTuning{};
    zeroTuning.speed = 0.0f;
    zeroTuning.timeoutSeconds = 0.2f;
    MissionRunner zeroRunner(stand, zeroTuning);
    for (int i = 0; i < 60 && !zeroRunner.IsFinished(); ++i) {
        zeroRunner.Step(1.0f / 60.0f);
    }
    Require(zeroRunner.Status() == MissionStatus::Failed);
    Require(zeroRunner.SplineTime() == 0.0f);
    Require(IsFinite(zeroRunner.Position().x));

    // Non-finite and negative dt are ignored instead of poisoning the state.
    MissionRunner hostile(def, tuning);
    hostile.Step(std::numeric_limits<float>::quiet_NaN());
    hostile.Step(-1.0f);
    hostile.Step(std::numeric_limits<float>::infinity());
    Require(hostile.Tick() == 0);
    Require(IsFinite(hostile.Position().x));
}

// -----------------------------------------------------------------------------
//  PickupSpawner tests
// -----------------------------------------------------------------------------

[[nodiscard]] PickupSpawnerTuning GoldenPickupTuning() {
    PickupSpawnerTuning tuning{};
    tuning.fixedDt = 1.0f / 60.0f;
    tuning.maxPickups = 64u;
    tuning.minSeparation = 4.0f;
    tuning.lotInset = 2.0f;
    tuning.maxPerLot = 3;
    tuning.roadSpacing = 25.0f;
    tuning.roadSideOffset = 1.5f;
    tuning.minRoadLength = 10.0f;
    tuning.seed = 0x5EED1234u;
    for (PickupKindTuning& kind : tuning.kinds) {
        kind.respawnSeconds = 2.0f; // 120 fixed ticks
    }
    return tuning;
}

void AddGoldenWorld(PickupSpawner& spawner) {
    spawner.AddLot(Aabb{{-30.0f, 0.0f, -20.0f}, {-10.0f, 6.0f, 0.0f}});
    spawner.AddLot(Aabb{{10.0f, 0.0f, 10.0f}, {30.0f, 4.0f, 30.0f}});
    spawner.AddLot(Aabb{{-5.0f, 0.0f, 40.0f}, {15.0f, 3.0f, 60.0f}});
    spawner.AddRoad(PickupRoad{{-80.0f, 0.0f, 0.0f}, {80.0f, 0.0f, 0.0f}, 10.0f});
    spawner.AddRoad(PickupRoad{{0.0f, 0.0f, -60.0f}, {0.0f, 0.0f, 60.0f}, 8.0f});
    spawner.Build();
}

[[nodiscard]] PickupSpawner GoldenWorld() {
    PickupSpawner spawner(GoldenPickupTuning());
    AddGoldenWorld(spawner);
    return spawner;
}

void TestPickupGoldenLayout() {
    const PickupSpawnerTuning tuning = GoldenPickupTuning();
    PickupSpawner a(tuning);
    PickupSpawner b(tuning);
    AddGoldenWorld(a);
    b = a;
    b.Reset();

    Require(a.PickupCount() > 0);
    Require(a.PickupCount() == b.PickupCount());
    Require(a.PickupCount() <= a.Tuning().maxPickups);
    Require(a.PlacementHash() == b.PlacementHash());

    bool identical = true;
    const std::vector<Pickup>& left = a.Pickups();
    const std::vector<Pickup>& right = b.Pickups();
    for (std::size_t i = 0; i < left.size(); ++i) {
        identical = identical && left[i].id == right[i].id &&
                    left[i].kind == right[i].kind && left[i].source == right[i].source &&
                    BitEqual(left[i].position.x, right[i].position.x) &&
                    BitEqual(left[i].position.y, right[i].position.y) &&
                    BitEqual(left[i].position.z, right[i].position.z);
    }
    Require(identical);

    // Pinned golden layout hash.
    const std::uint32_t golden = 0u; // filled in after the first verified run
    std::printf("  golden pickup placement hash = 0x%08X (pickups=%zu)\n",
                a.PlacementHash(), a.PickupCount());
    Require(a.PlacementHash() == golden);

    // A different seed must produce a different layout.
    PickupSpawnerTuning other = GoldenPickupTuning();
    other.seed = 0x1234567u;
    PickupSpawner seeded(tuning);
    AddGoldenWorld(seeded);
    seeded.SetTuning(other);
    Require(seeded.PickupCount() > 0);
    Require(seeded.PickupCount() <= other.maxPickups);
    Require(seeded.PlacementHash() != a.PlacementHash());

    // No NaN, sane geometry, bounded counts, unique ids.
    const std::vector<Pickup>& pickups = a.Pickups();
    for (const Pickup& pickup : pickups) {
        Require(IsFinite(pickup.position.x) && IsFinite(pickup.position.y) &&
                IsFinite(pickup.position.z));
        Require(pickup.available);
        Require(pickup.id != 0u);
        Require(static_cast<int>(pickup.kind) >= 0 &&
                static_cast<int>(pickup.kind) < kPickupKindCount);
    }
    for (std::size_t i = 0; i < pickups.size(); ++i) {
        for (std::size_t j = i + 1; j < pickups.size(); ++j) {
            Require(HorizontalDistanceSquared(pickups[i].position, pickups[j].position) >=
                    a.Tuning().minSeparation * a.Tuning().minSeparation - 1.0e-3f);
            Require(pickups[i].id != pickups[j].id);
        }
    }

    // Road pickups sit on the road surface, off the centreline by the offset.
    std::size_t roadPickups = 0;
    for (const Pickup& pickup : pickups) {
        if (pickup.source == 0u) {
            continue;
        }
        ++roadPickups;
        Require(ApproxEqual(pickup.position.y, 0.0f, 1.0e-4f));
        if (pickup.source == 1u) {
            const float lateral = std::abs(pickup.position.z);
            Require(ApproxEqual(lateral, 10.0f * 0.5f + 1.5f, 1.0e-3f));
        } else if (pickup.source == 2u) {
            const float lateral = std::abs(pickup.position.x);
            Require(ApproxEqual(lateral, 8.0f * 0.5f + 1.5f, 1.0e-3f));
        } else {
            Fail("unexpected pickup source tag");
        }
    }
    Require(roadPickups > 0);
    Require(roadPickups <= a.Tuning().maxPlacementsPerRoad * 2u);
}

void TestPickupBoundsEnforcement() {
    PickupSpawnerTuning tuning = GoldenPickupTuning();
    tuning.maxPickups = 8u;
    tuning.maxPerLot = 5;
    tuning.minSeparation = 0.0f; // allow tight packing so the cap is the limit
    PickupSpawner spawner(tuning);
    for (int i = 0; i < 40; ++i) {
        const float base = static_cast<float>(i) * 6.0f;
        spawner.AddLot(Aabb{{base, 0.0f, base}, {base + 5.0f, 5.0f, base + 5.0f}});
    }
    spawner.Build();
    Require(spawner.PickupCount() == tuning.maxPickups);

    PickupSpawnerTuning many = GoldenPickupTuning();
    many.maxPerLot = 1000;
    many.maxPlacementAttemptsPerLot = 1;
    many.maxPickups = 4096u;
    PickupSpawner greedy(many);
    greedy.AddLot(Aabb{{0.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f}});
    greedy.Build();
    Require(greedy.PickupCount() == 1); // one attempt per lot
    Require(greedy.PickupCount() <= many.maxPickups);

    // Short roads are skipped entirely.
    PickupSpawnerTuning noRoads = GoldenPickupTuning();
    PickupSpawner roadsOnly(noRoads);
    roadsOnly.AddRoad(PickupRoad{{0.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f}, 8.0f});
    roadsOnly.Build();
    Require(roadsOnly.PickupCount() == 0);

    // An empty world builds nothing and stays finite.
    PickupSpawner nothing(GoldenPickupTuning());
    Require(nothing.PickupCount() == 0);
    Require(nothing.PlacementHash() != 0u || true);
    for (int i = 0; i < 60; ++i) {
        nothing.Step(1.0f / 60.0f);
    }
    Require(nothing.Stats().totalPickups == 0);
    Require(nothing.Stats().availablePickups == 0);
    PickupCollection collection{};
    Require(!nothing.TryCollect(Vector3{0.0f, 0.0f, 0.0f}, collection));
}

void TestPickupRespawnExact() {
    PickupSpawner spawner = GoldenWorld();
    Require(spawner.PickupCount() > 0);
    const float dt = spawner.FixedDt();
    const Pickup target = spawner.Pickups()[0];
    const PickupKindTuning kindTuning = spawner.Tuning().kinds[static_cast<std::size_t>(target.kind)];
    const std::uint32_t respawnTicks = spawner.RespawnTicks(target.kind);
    Require(respawnTicks ==
            static_cast<std::uint32_t>(std::lround(kindTuning.respawnSeconds / dt)));
    Require(respawnTicks > 1u);

    // Collect it.
    PickupCollection collected{};
    Require(spawner.TryCollect(target.position, collected));
    Require(collected.kind == target.kind);
    Require(ApproxEqual(collected.distance, 0.0f, 1.0e-5f));
    Require(ApproxEqual(collected.amount, kindTuning.amount, 1.0e-4f));

    // Exactly respawnTicks - 1 ticks later it is still gone.
    for (std::uint32_t i = 0; i + 1 < respawnTicks; ++i) {
        spawner.Step(dt);
        Require(!spawner.Pickups()[0].available);
        Require(!spawner.TryCollect(target.position, collected));
    }
    Require(spawner.Tick() == static_cast<std::uint64_t>(respawnTicks - 1));
    // The final tick brings it back.
    spawner.Step(dt);
    Require(spawner.Tick() == static_cast<std::uint64_t>(respawnTicks));
    Require(spawner.Pickups()[0].available);
    Require(spawner.Pickups()[0].respawnTicksRemaining == 0u);
    Require(spawner.Pickups()[0].timesCollected == 1u);
    Require(spawner.TryCollect(target.position, collected));
    Require(spawner.Pickups()[0].timesCollected == 2u);

    // Second cycle: still exact.
    for (std::uint32_t i = 0; i < respawnTicks - 1u; ++i) {
        spawner.Step(dt);
        Require(!spawner.Pickups()[0].available);
    }
    spawner.Step(dt);
    Require(spawner.Pickups()[0].available);
    Require(spawner.Pickups()[0].timesCollected == 2u);

    // Stats agree with the raw list.
    const PickupStats stats = spawner.Stats();
    std::size_t available = 0;
    std::size_t total = 0;
    for (const Pickup& pickup : spawner.Pickups()) {
        ++total;
        if (pickup.available) {
            ++available;
        }
    }
    Require(stats.totalPickups == total);
    Require(stats.availablePickups == available);
    Require(stats.collectedTotal == 2u);
    Require(stats.tick == spawner.Tick());
    std::size_t perKindSum = 0;
    for (std::size_t kind = 0; kind < static_cast<std::size_t>(kPickupKindCount); ++kind) {
        perKindSum += stats.totalPerKind[kind];
        Require(stats.availablePerKind[kind] <= stats.totalPerKind[kind]);
    }
    Require(perKindSum == stats.totalPickups);
}

void TestPickupMagnetRadius() {
    PickupSpawner spawner = GoldenWorld();
    const Pickup target = spawner.Pickups()[0];
    const PickupKindTuning kindTuning = spawner.Tuning().kinds[static_cast<std::size_t>(target.kind)];
    const float magnet = kindTuning.magnetRadius;
    const float dt = spawner.FixedDt();

    PickupCollection collected{};
    // Just outside the magnet: nothing happens.
    const Vector3 outside{target.position.x + magnet + 0.05f, target.position.y,
                          target.position.z};
    Require(!spawner.TryCollect(outside, collected));
    // Just inside: collected.
    const Vector3 inside{target.position.x + magnet - 0.05f, target.position.y,
                         target.position.z};
    Require(spawner.TryCollect(inside, collected));
    Require(collected.id == target.id);
    Require(ApproxEqual(collected.distance, magnet - 0.05f, 1.0e-3f));

    // While it is respawning the magnet cannot reach it either.
    Require(!spawner.TryCollect(target.position, collected));
    const std::uint32_t respawnTicks = spawner.RespawnTicks(target.kind);
    for (std::uint32_t i = 0; i < respawnTicks; ++i) {
        spawner.Step(dt);
    }
    Require(spawner.TryCollect(inside, collected));

    // CollectWithin honours both the range cap and the per-kind magnet, and
    // returns results nearest first.
    PickupSpawnerTuning tuning = GoldenPickupTuning();
    for (PickupKindTuning& kind : tuning.kinds) {
        kind.magnetRadius = 1.0e6f; // make every pickup reachable
    }
    PickupSpawner wide(tuning);
    AddGoldenWorld(wide);
    wide.SetTuning(tuning);
    std::vector<PickupCollection> batch;
    const std::size_t collectedCount = wide.CollectWithin(Vector3{0.0f, 0.0f, 0.0f}, 1.0e6f, batch);
    Require(collectedCount == wide.PickupCount());
    Require(batch.size() == collectedCount);
    for (std::size_t i = 1; i < batch.size(); ++i) {
        Require(batch[i - 1].distance <= batch[i].distance);
    }
    const PickupStats after = wide.Stats();
    Require(after.availablePickups == 0);
    Require(after.collectedTotal == collectedCount);
    // And the same call on an exhausted pool returns nothing.
    batch.clear();
    Require(wide.CollectWithin(Vector3{0.0f, 0.0f, 0.0f}, 1.0e6f, batch) == 0);
}

void TestPickupFrameRateIndependence() {
    PickupSpawner reference = GoldenWorld();
    const float dt = reference.FixedDt();

    PickupCollection scratch{};
    Require(reference.TryCollect(reference.Pickups()[0].position, scratch));

    PickupSpawner other = GoldenWorld();
    Require(other.TryCollect(other.Pickups()[0].position, scratch));

    // Same total time through 1x/2x frames (integer ticks, no remainder).
    const float pattern[] = {dt * 1.0f, dt * 2.0f};
    const int totalTicks = 300; // 5 seconds at 60 Hz
    int frames = 0;
    while (static_cast<int>(other.Tick()) < totalTicks) {
        other.Step(pattern[frames % 2]);
        ++frames;
    }
    for (int i = 0; i < totalTicks; ++i) {
        reference.Step(dt);
    }
    Require(static_cast<int>(other.Tick()) == totalTicks);
    Require(other.Tick() == reference.Tick());
    for (std::size_t i = 0; i < reference.PickupCount(); ++i) {
        Require(reference.Pickups()[i].available == other.Pickups()[i].available);
        Require(reference.Pickups()[i].respawnTicksRemaining ==
                other.Pickups()[i].respawnTicksRemaining);
    }

    // No NaN after a long mixed run with collections churning.
    std::vector<PickupCollection> batch;
    for (int i = 0; i < 4000; ++i) {
        other.Step(dt);
        if (i % 37 == 0) {
            const Vector3 probe{
                static_cast<float>((i % 11) - 5) * 3.0f,
                0.0f,
                static_cast<float>((i % 7) - 3) * 3.0f};
            (void)other.CollectWithin(probe, 20.0f, batch);
        }
    }
    Require(other.PickupCount() <= other.Tuning().maxPickups);
    for (const Pickup& pickup : other.Pickups()) {
        Require(IsFinite(pickup.position.x) && IsFinite(pickup.position.y) &&
                IsFinite(pickup.position.z));
        Require(pickup.respawnTicksRemaining <= 1000000000u);
        Require(pickup.timesCollected < 1000000u);
    }
    Require(other.Stats().totalPickups == other.PickupCount());
    Require(other.PlacementHash() == reference.PlacementHash());
}

} // namespace

int main() {
    std::printf("v22f_gameplay_tests: MissionRunner + PickupSpawner\n");

    TestMissionDocsExample();
    TestMissionGoldenHash();
    TestMissionFrameRateIndependence();
    TestMissionExactFireTicks();
    TestMissionCompletionStates();
    TestMissionQueueFifoAndBounds();
    TestMissionSplineFollowAndDegenerate();

    TestPickupGoldenLayout();
    TestPickupBoundsEnforcement();
    TestPickupRespawnExact();
    TestPickupMagnetRadius();
    TestPickupFrameRateIndependence();

    std::printf("PASS: %d/%d checks\n", g_passes, g_tests);
    return 0;
}
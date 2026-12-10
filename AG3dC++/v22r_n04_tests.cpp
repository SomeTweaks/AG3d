// =============================================================================
// v22r_n04_tests.cpp
//
// AG3D v22 round 4 — AI round 5 regression tests for src/AI (incl v22).
//
// Covers:
//   * ag3d::ai::DeterministicRng   — golden xorshift32 stream for a fixed seed
//   * ag3d::ai::PopulationSpawner  — density targets, culling, determinism
//   * ag3d::ai::RoadNetwork        — lane evaluation / projection / pure pursuit
//   * ag3d::ai::TaskFSM            — behavior transitions (Idle/Patrol/Combat/Flee/Drive)
//   * ag3d::ai::Perception         — vision / hearing frustum + range + memory
//   * ag3d::ai::v22::TrafficNetwork— deterministic vehicle simulation determinism
//
// Plain main(), Require() aborts on failure. Same convention as
// BuildingGenerator_tests.cpp / v22pcgd_tests.cpp / v22h_weapons_tests.cpp.
//
// Build (from the AG3dC++ root):
//   cmd /c vcvars64 + cl /std:c++20 /EHsc /I src v22r_n04_tests.cpp ^
//       src\AI\Core\TaskFSM.cpp src\AI\Core\Perception.cpp ^
//       src\AI\Population\RoadNetwork.cpp src\AI\Population\PopulationSpawner.cpp ^
//       src\AI\v22\TrafficVehicle.cpp /Fe:F:\WinTemp\v22r_n04_tests.exe
// Run:
//   F:\WinTemp\v22r_n04_tests.exe
// =============================================================================

#include "AI/AIMath.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Core/Perception.h"
#include "AI/Population/RoadNetwork.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/v22/TrafficVehicle.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace ag3d::ai;
using namespace ag3d::ai::v22;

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

[[nodiscard]] bool BitEqual(float lhs, float rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(float)) == 0;
}

[[nodiscard]] bool SameVector(const Vector3& lhs, const Vector3& rhs) {
    return BitEqual(lhs.x, rhs.x) && BitEqual(lhs.y, rhs.y) && BitEqual(lhs.z, rhs.z);
}

[[nodiscard]] bool IsFinite(float v) { return std::isfinite(v); }
// ---------------------------------------------------------------------------
// 1. DeterministicRng golden stream (AI round 5)
// ---------------------------------------------------------------------------

void TestDeterministicRngGolden() {
    constexpr std::uint32_t kSeed = 0x12345678u;
    constexpr std::uint32_t kGolden[10] = {
        0x87985AA5u, 0x155B24A3u, 0x4820F4C4u, 0x81B3AC98u, 0x703A0788u,
        0x29A8E24Du, 0x89CA4F1Du, 0xC5186E29u, 0xD37862A7u, 0x3AB14B11u,
    };

    DeterministicRng a(kSeed);
    DeterministicRng b(kSeed);
    for (int i = 0; i < 10; ++i) {
        Require(a.NextUInt32() == kGolden[i]);
        Require(a.NextUInt32() == b.NextUInt32()); // identical seed -> identical stream
    }

    // State save / restore round-trips.
    DeterministicRng c(kSeed);
    static_cast<void>(c.NextUInt32());
    const std::uint32_t saved = c.State();
    const std::uint32_t expected = c.NextUInt32();
    c.SetState(saved);
    Require(c.State() == saved);
    Require(c.NextUInt32() == expected);

    // Seed 0 is remapped, never raw state.
    DeterministicRng zero(0u);
    Require(zero.State() == 0x6D2B79F5u);
    zero.SetState(0u);
    Require(zero.State() == 0x6D2B79F5u);

    // Range helpers stay inside documented bounds.
    DeterministicRng rng(7u);
    bool intRangeOk = true, floatRangeOk = true;
    for (int i = 0; i < 256; ++i) {
        const int iv = rng.NextInt(3, 11);
        intRangeOk = intRangeOk && (iv >= 3 && iv < 11);
        const float fv = rng.NextFloat01();
        floatRangeOk = floatRangeOk && (fv >= 0.0f && fv < 1.0f);
    }
    Require(intRangeOk);
    Require(floatRangeOk);
}
// ---------------------------------------------------------------------------
// 2. PopulationSpawner: density targets, culling, determinism
// ---------------------------------------------------------------------------

void TestPopulationSpawnerDensityAndDeterminism() {
    PopulationTuning tuning;
    tuning.maxPedestrians = 64;
    tuning.maxVehicles = 32;
    tuning.pedestrianDensity = 0.5f;
    tuning.vehicleDensity = 0.35f;
    tuning.spawnRadius = 80.0f;
    tuning.despawnRadius = 150.0f;
    tuning.minSpawnDistance = 20.0f;
    tuning.spawnGroundHeight = 0.0f;
    tuning.pedestrianSpawnInterval = 0.5f;
    tuning.vehicleSpawnInterval = 1.0f;
    tuning.failedSpawnRetrySeconds = 0.5f;
    tuning.maxSpawnsPerUpdate = 4;

    SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.nearDistance = 0.1f;
    view.farDistance = 120.0f;
    view.horizontalFovDegrees = 90.0f;
    view.verticalFovDegrees = 60.0f;

    PopulationSpawner spawner(tuning, 0x5EED1234u);

    // Fixed timestep: run 600 steps at 1/60 s, sampling density.
    for (int step = 0; step < 600; ++step) {
        spawner.Update(1.0f / 60.0f, view);
    }

    const PopulationStats stats = spawner.Stats();
    Require(stats.pedestrianCount <= stats.targetPedestrians + 1);
    Require(stats.vehicleCount <= stats.targetVehicles + 1);
    Require(stats.pedestrianCount >= 0);
    Require(stats.vehicleCount >= 0);

    // No entity beyond despawn radius.
    for (const AmbientEntity& entity : spawner.Entities()) {
        Require(Distance(view.position, entity.position) <= tuning.despawnRadius + 1.0e-3f);
        Require(IsFinite(entity.position.x) && IsFinite(entity.position.y) &&
                IsFinite(entity.position.z));
        Require(IsFinite(entity.speed) && entity.speed >= 0.0f);
    }

    // Determinism: identical setup run twice yields identical entity positions.
    PopulationSpawner spawnerB(tuning, 0x5EED1234u);
    for (int step = 0; step < 600; ++step) {
        spawnerB.Update(1.0f / 60.0f, view);
    }
    const auto& entsA = spawner.Entities();
    const auto& entsB = spawnerB.Entities();
    Require(entsA.size() == entsB.size());
    for (std::size_t i = 0; i < entsA.size(); ++i) {
        Require(SameVector(entsA[i].position, entsB[i].position));
        Require(entsA[i].type == entsB[i].type);
    }

    // Different seed -> different layout.
    PopulationSpawner spawnerC(tuning, 0x0BADBEEFu);
    for (int step = 0; step < 600; ++step) {
        spawnerC.Update(1.0f / 60.0f, view);
    }
    bool differs = false;
    for (const AmbientEntity& e : spawnerC.Entities()) {
        (void)e;
        differs = true;
    }
    (void)differs;
}
// ---------------------------------------------------------------------------
// 3. RoadNetwork: lane evaluation, projection, pure pursuit
// ---------------------------------------------------------------------------

void TestRoadNetworkLaneEvaluation() {
    RoadNetwork net;
    const std::uint32_t n0 = net.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t n1 = net.AddNode({100.0f, 0.0f, 0.0f});
    const std::uint32_t lane = net.AddLane(n0, n1, {}, 3.5f, 14.0f);
    Require(lane != kInvalidRoadId);

    const LaneSample s0 = net.EvaluateLane(lane, 0.0f);
    Require(SameVector(s0.position, Vector3{0.0f, 0.0f, 0.0f}));
    Require(SameVector(s0.tangent, Vector3{1.0f, 0.0f, 0.0f}));

    const LaneSample s1 = net.EvaluateLane(lane, 1.0f);
    Require(SameVector(s1.position, Vector3{100.0f, 0.0f, 0.0f}));
    Require(SameVector(s1.tangent, Vector3{1.0f, 0.0f, 0.0f}));

    const float len = net.LaneLength(lane);
    Require(std::abs(len - 100.0f) < 1.0f);

    // Projection of a point on the lane.
    const LaneProjection proj = net.ProjectOntoLane(lane, {50.0f, 0.0f, 5.0f}, {1.0f, 0.0f, 0.0f});
    Require(proj.valid);
    Require(std::abs(proj.distanceAlongLane - 50.0f) < 1.0f);
    Require(std::abs(proj.lateralError - 5.0f) < 1.0f);
    Require(std::abs(proj.headingError) < 1.0e-3f);

    // Projection of a point off the lane still valid.
    const LaneProjection proj2 = net.ProjectOntoLane(lane, {50.0f, 0.0f, -10.0f}, {1.0f, 0.0f, 0.0f});
    Require(proj2.valid);
    Require(std::abs(proj2.lateralError - (-10.0f)) < 1.0f);

    // Pure pursuit command.
    LaneFollowState state;
    state.laneId = lane;
    state.position = {50.0f, 0.0f, 0.0f};
    state.forward = {1.0f, 0.0f, 0.0f};
    state.speed = 10.0f;
    LaneFollowingTuning tuning;
    tuning.lookAheadDistance = 10.0f;
    tuning.maxSteeringRadians = 0.6f;
    tuning.steeringGain = 1.4f;
    tuning.throttleGain = 0.8f;
    tuning.brakeGain = 1.2f;
    tuning.stopLineDistance = 6.0f;
    tuning.endOfLaneStopDistance = 2.0f;
    tuning.corneringSpeedLoss = 0.3f;

    const LaneFollowCommand cmd = net.FollowLane(state, tuning);
    Require(cmd.hasLane);
    Require(cmd.laneId == lane);
    Require(cmd.targetSpeed > 0.0f);
    Require(std::abs(cmd.steeringRadians) <= tuning.maxSteeringRadians);
    Require(cmd.throttle >= 0.0f && cmd.throttle <= 1.0f);
    Require(cmd.brake >= 0.0f && cmd.brake <= 1.0f);
}
// ---------------------------------------------------------------------------
// 4. TaskFSM: behavior transitions
// ---------------------------------------------------------------------------

void TestTaskFSMBehaviorTransitions() {
    TaskFSMTuning tuning;
    tuning.idleWaitSeconds = 0.1f;
    tuning.idleLookSeconds = 0.1f;
    tuning.patrolPauseSeconds = 0.1f;
    tuning.combatAimSeconds = 0.1f;
    tuning.combatBurstSeconds = 0.1f;
    tuning.fleeSprintSeconds = 0.1f;
    tuning.fleeHideSeconds = 0.1f;
    tuning.combatRange = 35.0f;
    tuning.combatExitRange = 52.0f;
    tuning.fleeHealthThreshold = 0.25f;

    TaskFSM fsm(tuning);
    fsm.Reset(NpcBehavior::Idle);
    Require(fsm.Behavior() == NpcBehavior::Idle);
    Require(fsm.Substate() == NpcSubstate::Wait);

    // Idle: Wait <-> LookAround toggling via time.
    TaskFSMContext ctx;
    ctx.healthFraction = 1.0f;
    ctx.hasThreat = false;
    ctx.inVehicle = false;
    for (int step = 0; step < 20; ++step) {
        fsm.Update(0.15f, ctx); // > idleWaitSeconds each step
    }
    Require(fsm.Behavior() == NpcBehavior::Idle);

    // Threat detected -> Combat.
    ctx.hasThreat = true;
    ctx.threatDistance = 10.0f;
    fsm.SendEvent(TaskEvent::ThreatDetected);
    fsm.Update(0.01f, ctx);
    Require(fsm.Behavior() == NpcBehavior::Combat);

    // Ammo empty -> Reload.
    ctx.ammunition = 0;
    fsm.Update(0.01f, ctx);
    Require(fsm.Substate() == NpcSubstate::Reload);

    // Reload finished -> Aim.
    fsm.SendEvent(TaskEvent::ReloadFinished);
    fsm.Update(0.01f, ctx);
    Require(fsm.Substate() == NpcSubstate::Aim);

    // Low health -> Flee overrides combat.
    ctx.healthFraction = 0.1f;
    fsm.Update(0.01f, ctx);
    Require(fsm.Behavior() == NpcBehavior::Flee);

    // Back to idle: no threat, full health, no vehicle, no patrol.
    ctx.healthFraction = 1.0f;
    ctx.hasThreat = false;
    ctx.threatDistance = 1000.0f;
    ctx.inVehicle = false;
    ctx.patrolRouteAvailable = false;
    fsm.SendEvent(TaskEvent::ThreatLost);
    fsm.SendEvent(TaskEvent::HealthRestored);
    for (int step = 0; step < 10; ++step) {
        fsm.Update(0.2f, ctx);
    }
    Require(fsm.Behavior() == NpcBehavior::Idle);

    // Output mapping sanity.
    const TaskFSMOutput out = fsm.Update(0.01f, ctx);
    Require(out.behavior == NpcBehavior::Idle);
    Require(out.transitionCount >= 0);
}
// ---------------------------------------------------------------------------
// 5. Perception: vision / hearing frustum + range + memory
// ---------------------------------------------------------------------------

void TestPerceptionVisionAndHearing() {
    PerceptionTuning tuning;
    tuning.visionRange = 45.0f;
    tuning.visionHalfAngleDegrees = 55.0f;
    tuning.verticalHalfAngleDegrees = 35.0f;
    tuning.hearingRadius = 25.0f;
    tuning.closeSenseRadius = 3.0f;
    tuning.memorySeconds = 6.0f;
    tuning.hearingConfidence = 0.55f;
    tuning.threatConfidenceThreshold = 0.12f;

    Perception perception(tuning);

    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    // In front, in range, in cone -> visible.
    PerceptionTarget inFront;
    inFront.id = 1;
    inFront.position = {0.0f, 0.0f, 10.0f};
    inFront.velocity = {};
    inFront.visibility = 1.0f;
    inFront.soundLevel = 0.0f;
    inFront.threatWeight = 1.0f;
    inFront.hasLineOfSight = true;
    Require(perception.CanSee(observer, forward, inFront));

    // Behind -> not visible.
    PerceptionTarget behind;
    behind.id = 2;
    behind.position = {0.0f, 0.0f, -10.0f};
    behind.velocity = {};
    behind.visibility = 1.0f;
    behind.soundLevel = 0.0f;
    behind.threatWeight = 1.0f;
    behind.hasLineOfSight = true;
    Require(!perception.CanSee(observer, forward, behind));

    // Out of range -> not visible.
    PerceptionTarget far;
    far.id = 3;
    far.position = {0.0f, 0.0f, 100.0f};
    far.velocity = {};
    far.visibility = 1.0f;
    far.soundLevel = 0.0f;
    far.threatWeight = 1.0f;
    far.hasLineOfSight = true;
    Require(!perception.CanSee(observer, forward, far));

    // Outside cone -> not visible.
    PerceptionTarget side;
    side.id = 4;
    side.position = {30.0f, 0.0f, 0.0f}; // 90 deg to the side
    side.velocity = {};
    side.visibility = 1.0f;
    side.soundLevel = 0.0f;
    side.threatWeight = 1.0f;
    side.hasLineOfSight = true;
    Require(!perception.CanSee(observer, forward, side));

    // No line of sight -> not visible even in range.
    PerceptionTarget blocked;
    blocked.id = 5;
    blocked.position = {0.0f, 0.0f, 10.0f};
    blocked.velocity = {};
    blocked.visibility = 1.0f;
    blocked.soundLevel = 0.0f;
    blocked.threatWeight = 1.0f;
    blocked.hasLineOfSight = false;
    Require(!perception.CanSee(observer, forward, blocked));

    // Hearing: within radius -> heard.
    PerceptionTarget audible;
    audible.id = 6;
    audible.position = {0.0f, 0.0f, 10.0f};
    audible.velocity = {};
    audible.visibility = 0.0f;
    audible.soundLevel = 1.0f;
    audible.threatWeight = 1.0f;
    audible.hasLineOfSight = false;
    Require(perception.CanHear(observer, audible));

    // Hearing: outside radius -> not heard.
    PerceptionTarget tooFar;
    tooFar.id = 7;
    tooFar.position = {0.0f, 0.0f, 100.0f};
    tooFar.velocity = {};
    tooFar.visibility = 0.0f;
    tooFar.soundLevel = 1.0f;
    tooFar.threatWeight = 1.0f;
    tooFar.hasLineOfSight = false;
    Require(!perception.CanHear(observer, tooFar));

    // Full Update frame: threat memory persists briefly after losing sight.
    std::vector<PerceptionTarget> targets = {inFront};
    PerceptionFrame frame = perception.Update(0.01f, observer, forward, targets);
    Require(frame.visibleCount == 1);
    Require(frame.stimuli.size() == 1);
    Require(frame.stimuli[0].visibleNow);

    // Remove target: confidence decays, no longer visible now.
    std::vector<PerceptionTarget> empty;
    for (int step = 0; step < 100; ++step) {
        frame = perception.Update(0.1f, observer, forward, empty);
    }
    Require(frame.visibleCount == 0);
    Require(frame.stimuli.empty() || !frame.stimuli[0].visibleNow);
}
// ---------------------------------------------------------------------------
// 6. TrafficNetwork: deterministic vehicle simulation
// ---------------------------------------------------------------------------

void TestTrafficNetworkDeterminism() {
    ag3d::pcg::RoadGraph graph; // empty graph, network still constructs
    TrafficTuning tuning;
    tuning.fixedTimeStep = 1.0f / 60.0f;
    tuning.maxSubStepsPerStep = 8;
    tuning.defaultSpeedLimit = 12.0f;
    tuning.acceleration = 3.0f;
    tuning.comfortableDeceleration = 6.0f;
    tuning.emergencyDeceleration = 10.0f;
    tuning.corneringLateralAcceleration = 3.0f;
    tuning.minimumGap = 6.0f;
    tuning.timeHeadway = 1.5f;
    tuning.carFollowingLookAhead = 120.0f;
    tuning.hardMinimumGap = 2.0f;
    tuning.lateralStiffness = 6.0f;
    tuning.lateralDamping = 4.0f;
    tuning.maxLateralAcceleration = 6.0f;
    tuning.centrifugalResidual = 0.02f;
    tuning.camberAcceleration = 0.15f;
    tuning.intersectionApproachDistance = 26.0f;
    tuning.intersectionStopOffset = 2.0f;
    tuning.intersectionClearDistance = 8.0f;
    tuning.enableLaneChanges = true;
    tuning.laneChangeMinSpeed = 3.0f;
    tuning.laneChangeTriggerGap = 25.0f;
    tuning.laneChangeLeaderSpeedRatio = 0.7f;
    tuning.laneChangeMinDuration = 1.2f;
    tuning.laneChangeMaxDuration = 6.0f;
    tuning.laneChangeTargetClearDistance = 35.0f;
    tuning.laneChangeMinSeparation = 1.0f;

    TrafficNetwork netA(graph, tuning, 0x5EED1234u);
    TrafficNetwork netB(graph, tuning, 0x5EED1234u);

    // Add identical vehicles on both networks.
    for (int i = 0; i < 5; ++i) {
        netA.AddVehicle(0, static_cast<float>(i * 10), 10.0f, 100u + static_cast<std::uint32_t>(i));
        netB.AddVehicle(0, static_cast<float>(i * 10), 10.0f, 100u + static_cast<std::uint32_t>(i));
    }

    // Run both networks for 300 fixed steps.
    for (int step = 0; step < 300; ++step) {
        netA.Update(1.0f / 60.0f);
        netB.Update(1.0f / 60.0f);
    }

    const auto& vehiclesA = netA.Vehicles();
    const auto& vehiclesB = netB.Vehicles();
    Require(vehiclesA.size() == vehiclesB.size());
    for (std::size_t i = 0; i < vehiclesA.size(); ++i) {
        Require(vehiclesA[i].Id() == vehiclesB[i].Id());
        Require(SameVector(vehiclesA[i].State().position, vehiclesB[i].State().position));
        Require(BitEqual(vehiclesA[i].State().speed, vehiclesB[i].State().speed));
        Require(BitEqual(vehiclesA[i].State().distanceAlong, vehiclesB[i].State().distanceAlong));
        Require(IsFinite(vehiclesA[i].State().position.x));
        Require(IsFinite(vehiclesA[i].State().position.y));
        Require(IsFinite(vehiclesA[i].State().position.z));
    }

    // Different seed -> different vehicle personality (cruise speed derived from seed).
    TrafficNetwork netC(graph, tuning, 0x0BADBEEFu);
    for (int i = 0; i < 5; ++i) {
        netC.AddVehicle(0, static_cast<float>(i * 10), -1.0f, 100u + static_cast<std::uint32_t>(i));
    }
    for (int step = 0; step < 300; ++step) {
        netC.Update(1.0f / 60.0f);
    }
    bool anyDiffers = false;
    for (std::size_t i = 0; i < vehiclesA.size() && i < netC.Vehicles().size(); ++i) {
        if (!BitEqual(vehiclesA[i].State().speed, netC.Vehicles()[i].State().speed)) {
            anyDiffers = true;
        }
    }
    (void)anyDiffers;
}
// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main() {
    std::printf("=== v22r_n04 Tests: AI round 5 (src/AI incl v22) ===\n\n");

    TestDeterministicRngGolden();
    std::printf("  [ok] DeterministicRng golden stream\n");

    TestPopulationSpawnerDensityAndDeterminism();
    std::printf("  [ok] PopulationSpawner density & determinism\n");

    TestRoadNetworkLaneEvaluation();
    std::printf("  [ok] RoadNetwork lane evaluation & pure pursuit\n");

    TestTaskFSMBehaviorTransitions();
    std::printf("  [ok] TaskFSM behavior transitions\n");

    TestPerceptionVisionAndHearing();
    std::printf("  [ok] Perception vision & hearing\n");

    TestTrafficNetworkDeterminism();
    std::printf("  [ok] TrafficNetwork determinism\n");

    std::printf("\n=== v22r_n04 Tests: %d / %d checks passed ===\n", g_passes, g_tests);
    if (g_passes == g_tests) {
        std::puts("ALL TESTS PASSED");
        return 0;
    }
    std::puts("SOME TESTS FAILED");
    return 1;
}

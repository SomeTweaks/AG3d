// =============================================================================
// v22r_c17_tests.cpp
//
// AG3D v22 - round c17: AI module regression + defect probes (src\AI, all,
// including v22 traffic).
//
// Modules under test:
//   AI/Core/TaskFSM.{h,cpp}          hierarchical behaviour FSM
//   AI/Core/Perception.{h,cpp}       vision / hearing / threat memory
//   AI/Population/PopulationSpawner  ambient population
//   AI/Population/RoadNetwork         lane graph + pure-pursuit follower
//   AI/v22/TrafficVehicle.{h,cpp}     deterministic traffic vehicles
//
// Two classes of assertion:
//   Check(cond, msg)    regression guard. A failure means a behaviour the
//                       engine relies on has changed -> counted in g_failures.
//   Finding(cond, msg)  defect probe for a bug that is still present in the
//                       tree at the time of writing. The condition is written
//                       so that it FAILS while the defect exists; the suite
//                       then reports "FINDING: ..." and counts it separately
//                       (g_findings) instead of failing the whole run, so the
//                       defect stays reproducible and visible in CI.
//
// Self-contained: own main(), no test framework, no renderer / platform
// dependency. Only Core/Math/AGMath.h + the AI sources are used.
//
// Verify (from F:\AG3D\AG3dC++):
//   cmd /c "call ""C:\Program Files\Microsoft Visual Studio\2026\Community\VC\
//   Auxiliary\Build\vcvars64.bat"" && cl /nologo /std:c++20 /EHsc /I src
//   v22r_c17_tests.cpp src\AI\Core\*.cpp src\AI\Population\*.cpp
//   src\AI\v22\*.cpp /Fe:F:\WinTemp\v22r_c17_tests.exe"
//   F:\WinTemp\v22r_c17_tests.exe
//
// Expected on the tree audited for c17:
//   "RESULT: ALL REGRESSION CHECKS PASSED" + a list of open FINDINGs.
// =============================================================================

#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include "AI/v22/TrafficVehicle.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

namespace {

// The AI headers put everything in ag3d::ai; the individual aliases below only
// document which symbols these tests touch.
using namespace ag3d::ai;

int g_failures = 0;
int g_findings = 0;

void Check(bool condition, const char* message) {
    if (condition) {
        std::cout << "  pass: " << message << '\n';
    } else {
        std::cerr << "  FAIL: " << message << '\n';
        ++g_failures;
    }
}

// Defect probe: reports (does not fail) while the documented bug exists.
void Finding(bool fixed, const char* message) {
    if (fixed) {
        std::cout << "  fixed: " << message << '\n';
        return;
    }
    std::cout << "  FINDING: " << message << '\n';
    ++g_findings;
}

void Section(const char* name) { std::cout << '[' << name << "]\n"; }

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool Finite(const Vector3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

using ag3d::ai::AmbientEntityType;
using ag3d::ai::NpcBehavior;
using ag3d::ai::NpcSubstate;
using ag3d::ai::Perception;
using ag3d::ai::PerceptionTarget;
using ag3d::ai::PopulationSpawner;
using ag3d::ai::PopulationTuning;
using ag3d::ai::RoadNetwork;
using ag3d::ai::SpawnView;
using ag3d::ai::TaskEvent;
using ag3d::ai::TaskFSM;
using ag3d::ai::TaskFSMContext;
using ag3d::ai::TaskFSMOutput;
using ag3d::ai::TaskFSMTuning;
using ag3d::ai::TrafficLightState;

// ---------------------------------------------------------------------------
// 1. TaskFSM
// ---------------------------------------------------------------------------

void TestTaskFsmBehaviorSelection() {
    Section("TaskFSM.behavior-selection");

    TaskFSMTuning tuning;
    tuning.fleeHealthThreshold = 0.25f;
    tuning.combatRange = 35.0f;
    tuning.combatExitRange = 52.0f;
    TaskFSM fsm(tuning);

    TaskFSMContext context;
    context.healthFraction = 1.0f;
    context.patrolRouteAvailable = true;
    TaskFSMOutput output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Patrol, "no threat -> patrol");
    Check(output.substate == NpcSubstate::MoveToWaypoint, "patrol starts moving");

    // (a) combat hysteresis: enter at combatRange, keep until combatExitRange.
    context.hasThreat = true;
    context.threatDistance = 35.0f;
    output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Combat, "threat at combatRange selects combat");

    for (int frame = 0; frame < 30; ++frame) {
        context.threatDistance = 45.0f;  // between range and exit range
        output = fsm.Update(1.0f / 60.0f, context);
    }
    Check(output.behavior == NpcBehavior::Combat,
        "combat is sticky between combatRange and combatExitRange (hysteresis)");

    context.threatDistance = 52.0f;  // exactly the exit range -> still engaged
    output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Combat, "combat holds at the exit range");

    context.threatDistance = 53.0f;
    output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Patrol, "threat past the exit range drops combat");

    // (b) priority ladder is Flee > Drive > Combat > Patrol > Idle.
    context.hasThreat = true;
    context.threatDistance = 5.0f;
    context.inVehicle = true;
    output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Drive,
        "a driving NPC never enters combat (documented ladder)");

    context.healthFraction = 0.1f;
    output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Flee,
        "a wounded driving NPC still flees (flee outranks drive)");

    context.healthFraction = 1.0f;
    context.inVehicle = false;
    context.hasThreat = false;
    context.patrolRouteAvailable = false;
    output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Idle, "nothing to do -> idle");
}

void TestTaskFsmEventLatching() {
    Section("TaskFSM.event-latching");

    TaskFSM fsm;
    TaskFSMContext context;
    context.healthFraction = 1.0f;
    context.patrolRouteAvailable = true;
    context.threatDistance = 10.0f;

    fsm.SendEvent(TaskEvent::ThreatDetected);
    TaskFSMOutput output = fsm.Update(1.0f / 60.0f, context);
    Check(output.behavior == NpcBehavior::Combat, "ThreatDetected raises combat");

    // The perception layer now reports no threat at all and no distance: the
    // latched event keeps the NPC combat-eligible on its own.
    context.hasThreat = false;
    context.threatDistance = 10.0f;
    for (int frame = 0; frame < 600; ++frame) {
        output = fsm.Update(1.0f / 60.0f, context);
    }
    Finding(output.behavior != NpcBehavior::Combat,
        "TaskFSM: a ThreatDetected event latches combat forever; the context "
        "signal hasThreat==false cannot clear it (AI-5). Expected: the event "
        "expires or is overridden by the context.");

    TaskFSM fresh;
    fresh.SendEvent(TaskEvent::HealthLow);
    TaskFSMContext healthy;
    healthy.healthFraction = 1.0f;
    healthy.patrolRouteAvailable = true;
    for (int frame = 0; frame < 600; ++frame) {
        output = fresh.Update(1.0f / 60.0f, healthy);
    }
    Finding(output.behavior != NpcBehavior::Flee,
        "TaskFSM: a HealthLow event latches Flee even after health is restored "
        "by the context (AI-5).");
}

void TestTaskFsmSubstateStability() {
    Section("TaskFSM.substate-stability");

    TaskFSMTuning tuning;
    tuning.idleWaitSeconds = 0.1f;
    tuning.idleLookSeconds = 0.1f;
    tuning.patrolPauseSeconds = 0.1f;
    tuning.combatAimSeconds = 0.1f;
    tuning.combatBurstSeconds = 0.1f;
    TaskFSM fsm(tuning);

    TaskFSMContext context;
    context.healthFraction = 1.0f;
    context.patrolRouteAvailable = true;
    context.ammunition = 8;

    // A settled FSM must not churn transitions once every timer has expired
    // and no event arrives: patrol cycles Move -> Pause -> Move, so only the
    // patrol loop is allowed to add transitions. Measure the steady state.
    for (int frame = 0; frame < 120; ++frame) {
        static_cast<void>(fsm.Update(1.0f / 60.0f, context));
    }
    const int settled = fsm.TransitionCount();
    for (int frame = 0; frame < 600; ++frame) {
        static_cast<void>(fsm.Update(1.0f / 60.0f, context));
    }
    const int later = fsm.TransitionCount();
    // Pause(0.1s) + Move: one full cycle is 2 transitions per 0.1 s of sim, so
    // 600 frames (10 s) is ~200 transitions. What matters is that the counter
    // keeps advancing *only* through the patrol cycle, never per frame.
    // With atWaypoint never set, the patrol cycle pauses exactly once and then
    // stays in MoveToWaypoint: no per-frame churn and no clock-driven flapping.
    Check(later == settled,
        "a settled patrol adds no transitions once it is in MoveToWaypoint");
    const TaskFSMOutput output = fsm.Update(1.0f / 60.0f, context);
    Check(output.substate == NpcSubstate::MoveToWaypoint ||
              output.substate == NpcSubstate::Pause,
        "settled patrol stays inside its {MoveToWaypoint, Pause} cycle");
    Check(output.wantsMove || output.wantsWait,
        "patrol output always requests either movement or waiting");
}

void TestTaskFsmCombatReload() {
    Section("TaskFSM.combat-reload");

    TaskFSMTuning tuning;
    tuning.combatAimSeconds = 0.05f;
    tuning.combatBurstSeconds = 0.05f;
    TaskFSM fsm(tuning);

    TaskFSMContext context;
    context.healthFraction = 1.0f;
    context.hasThreat = true;
    context.threatDistance = 10.0f;
    context.ammunition = 4;

    TaskFSMOutput output = fsm.Update(1.0f / 60.0f, context);
    Check(output.substate == NpcSubstate::Aim, "combat starts aiming");

    output = fsm.Update(0.06f, context);
    Check(output.substate == NpcSubstate::Fire, "aim timer hands over to fire");

    output = fsm.Update(0.06f, context);
    Check(output.substate == NpcSubstate::Aim, "burst timer hands back to aim");

    // Empty magazine -> Reload. The FSM has no reload timer of its own, so
    // without an external ReloadFinished event and without ammunition the NPC
    // is stuck forever. That is a real integration hazard.
    context.ammunition = 0;
    output = fsm.Update(0.06f, context);
    Check(output.substate == NpcSubstate::Reload, "empty weapon reloads");
    Check(output.wantsReload, "reload requests reloading");

    for (int frame = 0; frame < 600; ++frame) {
        output = fsm.Update(1.0f / 60.0f, context);
    }
    Finding(output.substate != NpcSubstate::Reload,
        "TaskFSM: with ammunition==0 and no ReloadFinished event the NPC stays "
        "in Reload forever (no internal reload timer). Expected: a tuning "
        "driven reload duration, or an automatic transition out.");

    // With ammunition restored the reload completes on the next tick.
    context.ammunition = 5;
    output = fsm.Update(1.0f / 60.0f, context);
    Check(output.substate == NpcSubstate::Aim, "ammunition restore leaves reload");
}

// ---------------------------------------------------------------------------
// 2. Perception
// ---------------------------------------------------------------------------

void TestPerceptionSenses() {
    Section("Perception.senses");

    PerceptionTuning tuning;
    tuning.visionRange = 45.0f;
    tuning.hearingRadius = 30.0f;
    Perception perception(tuning);

    PerceptionTarget front;
    front.id = 1;
    front.position = {0.0f, 0.0f, 10.0f};
    front.threatWeight = 1.0f;

    PerceptionTarget behind;
    behind.id = 2;
    behind.position = {0.0f, 0.0f, -8.0f};
    behind.soundLevel = 1.0f;
    behind.threatWeight = 5.0f;

    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    Check(perception.CanSee(observer, forward, front), "target in front is visible");
    Check(!perception.CanSee(observer, forward, behind), "target behind is not visible");
    Check(perception.CanHear(observer, behind), "noisy target behind is heard");

    // Vertical cone: 20 m up and 20 m forward is outside the 35 deg vertical
    // half angle, so it must not be seen; hearing is 3-D and does hear it.
    PerceptionTarget above;
    above.id = 3;
    above.position = {0.0f, 20.0f, 20.0f};  // 28.3 m: heard, outside the cone

    above.soundLevel = 1.0f;
    Check(!perception.CanSee(observer, forward, above), "steep target is outside the vertical cone");
    Check(perception.CanHear(observer, above),
        "hearing is spherical (a target above the NPC is heard) - documented");

    const PerceptionFrame frame =
        perception.Update(0.1f, observer, forward, {front, behind, above});
    Check(frame.visibleCount == 1, "only the front target is visible");
    Check(frame.heardCount == 2, "both noisy targets are heard");
    Check(frame.hasThreat, "a threat is detected");
    Check(frame.primaryThreat.id == 2,
        "the higher threat weight heard behind wins the primary threat");
    Check(Near(frame.primaryThreat.confidence, 0.55f, 0.01f),
        "heard-only confidence uses hearingConfidence");
}

void TestPerceptionMemoryGrowth() {
    Section("Perception.memory-growth");

    Perception perception;
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    // A rotating id space (server feed / spawner churn) never reuses an id, so
    // nothing is ever pruned by the id match and nothing decays.
    constexpr int kIds = 3000;
    std::vector<PerceptionTarget> targets;
    targets.reserve(kIds);
    for (int i = 0; i < kIds; ++i) {
        PerceptionTarget target;
        target.id = static_cast<std::uint64_t>(i) + 1u;
        // Inside the vision cone and inside visionRange, so confidence becomes
        // 1.0 and the entry survives the per-frame prune.
        target.position = {0.001f * static_cast<float>(i), 0.0f, 10.0f};
        target.threatWeight = 0.0f;  // not a threat: only memory matters
        targets.push_back(target);
    }
    static_cast<void>(perception.Update(0.1f, observer, forward, targets));

    const std::size_t alive = perception.CurrentStimuli().size();
    std::cout << "  info: live memory entries after " << kIds
              << " distinct ids = " << alive << '\n';
    Check(alive == static_cast<std::size_t>(kIds),
        "every distinct id gets a memory entry (no cap enforced yet)");

    Finding(alive < static_cast<std::size_t>(kIds),
        "Perception: m_memory is unbounded and FindMemory is a linear scan, so "
        "a producer that rotates ids grows memory without limit and makes the "
        "per-frame cost O(n*m) (AI-2). Expected: a hard cap with eviction of "
        "the lowest-confidence entry, plus an id index.");

    // Once the targets stop being reported the entries do decay away, so the
    // growth is a leak-rate problem rather than a permanent leak.
    for (int frame = 0; frame < 200; ++frame) {
        static_cast<void>(perception.Update(0.1f, observer, forward, {}));
    }
    Check(perception.CurrentStimuli().empty(),
        "memory decays once the targets disappear");
}

void TestPerceptionCloseSenseDiscontinuity() {
    Section("Perception.close-sense");

    Perception perception;
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    // 0.5 m away but almost invisible -> the 360 degree proximity sense wins.
    PerceptionTarget near;
    near.id = 1;
    near.position = {0.2f, 0.0f, 0.45f};
    near.visibility = 0.01f;
    Check(perception.CanSee(observer, forward, near),
        "a nearly invisible target at 0.5 m is still sensed at full weight");

    // Well inside the tuned vision range but at the visibility floor -> not
    // seen at all. visibility scales visualRange, so the two branches meet in
    // a discontinuity at closeSenseRadius.
    PerceptionTarget mid;
    mid.id = 2;
    mid.position = {0.0f, 0.0f, 44.9f};
    mid.visibility = 0.01f;
    const bool midSeen = perception.CanSee(observer, forward, mid);
    std::cout << "  info: visibility 0.01 at 44.9 m seen = " << midSeen << '\n';
    Finding(!midSeen,
        "Perception: visibility scales visionRange but not closeSenseRadius, so "
        "an almost invisible target at 0.5 m is fully sensed while one at 44.9 m "
        "is invisible (AI-3). Expected: scale the proximity radius too, or "
        "document the 360 degree sense as an unconditional override.");
}

// ---------------------------------------------------------------------------
// 3. PopulationSpawner
// ---------------------------------------------------------------------------

void TestPopulationSpawner() {
    Section("PopulationSpawner");

    PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 4;
    tuning.maxVehicles = 3;
    tuning.spawnRadius = 50.0f;
    tuning.despawnRadius = 100.0f;
    tuning.minSpawnDistance = 10.0f;
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.separationRadius = 2.0f;
    tuning.maxSpawnsPerUpdate = 16;

    SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 60.0f;
    view.horizontalFovDegrees = 90.0f;
    view.verticalFovDegrees = 60.0f;

    PopulationSpawner spawner(tuning, 1234u);
    spawner.SpawnPoints() = {
        {{0.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f}, true, true},
        {{0.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{-20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, false, true},
    };

    spawner.Update(0.1f, view);
    const PopulationStats stats = spawner.Stats();
    Check(stats.pedestrianCount == 2, "two pedestrian anchors are usable");
    Check(stats.vehicleCount == 1, "one vehicle anchor is usable");
    Check(stats.targetPedestrians == 4, "density 1.0 fills the cap");
    for (const AmbientEntity& entity : spawner.Entities()) {
        Check(!spawner.IsInView(view, entity.position),
            "every spawn is outside the camera frustum");
    }

    // Density rounding: std::lround is half-away-from-zero.
    spawner.Tuning().pedestrianDensity = 0.5f;
    spawner.Tuning().vehicleDensity = 0.35f;
    spawner.Update(0.1f, view);
    const PopulationStats half = spawner.Stats();
    Check(half.targetPedestrians == 2, "half density of 4 rounds to 2");
    Check(half.targetVehicles == 1, "0.35 of 3 rounds to 1");

    // Zero density culls everything.
    spawner.Tuning().pedestrianDensity = 0.0f;
    spawner.Tuning().vehicleDensity = 0.0f;
    spawner.Update(0.1f, view);
    Check(spawner.Stats().pedestrianCount == 0, "zero density culls pedestrians");
    Check(spawner.Stats().vehicleCount == 0, "zero density culls vehicles");

    // Restoring the density repopulates (the anchors are behind the camera).
    spawner.Tuning().pedestrianDensity = 1.0f;
    spawner.Tuning().vehicleDensity = 1.0f;
    for (int tick = 0; tick < 8; ++tick) {
        spawner.Update(0.1f, view);
    }
    Check(spawner.Stats().pedestrianCount == 2,
        "density restore refills every usable pedestrian anchor (2 of 4)");
    Check(spawner.Stats().vehicleCount == 1,
        "density restore refills every usable vehicle anchor (1 of 4)");

    // Determinism: two spawners replaying the same update history from the
    // same seed must produce the same ids at the same positions.
    PopulationSpawner twin(tuning, 1234u);
    twin.SpawnPoints() = spawner.SpawnPoints();
    PopulationSpawner mirror(tuning, 1234u);
    mirror.SpawnPoints() = spawner.SpawnPoints();
    for (int tick = 0; tick < 12; ++tick) {
        twin.Update(0.1f, view);
        mirror.Update(0.1f, view);
    }
    bool identical = twin.Entities().size() == mirror.Entities().size();
    if (identical) {
        for (std::size_t i = 0; i < mirror.Entities().size(); ++i) {
            identical = twin.Entities()[i].id == mirror.Entities()[i].id &&
                        Near(twin.Entities()[i].position.x,
                             mirror.Entities()[i].position.x) &&
                        Near(twin.Entities()[i].position.z,
                             mirror.Entities()[i].position.z);
        }
    }
    Check(identical, "the same seed and the same update history agree");

    // Culling: beyond despawnRadius the entity is removed even if it is in view.
    SpawnView farView = view;
    farView.position = {0.0f, 0.0f, -500.0f};
    spawner.Update(0.1f, farView);
    Check(spawner.Entities().empty(), "entities past despawnRadius are removed");

    // An entity inside the frustum survives outside spawnRadius but inside
    // despawnRadius: the cull only fires when the entity is out of view too.
    spawner.Tuning().despawnRadius = 400.0f;
    spawner.Tuning().spawnRadius = 200.0f;
    spawner.Update(0.1f, view);
    Check(!spawner.Entities().empty(),
        "entities are kept while they are inside despawnRadius");
}

// ---------------------------------------------------------------------------
// 4. RoadNetwork
// ---------------------------------------------------------------------------

void TestRoadNetworkLaneFollowing() {
    Section("RoadNetwork.lane-following");

    RoadNetwork network;
    const std::uint32_t nodeA = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t nodeB = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t lane = network.AddLane(nodeA, nodeB, {}, 3.5f, 14.0f);

    Check(network.Lanes().size() == 1, "the lane is registered");
    Check(network.LaneLength(lane) > 99.0f, "a straight lane is ~100 m long");

    const LaneSample middle = network.EvaluateLane(lane, 0.5f);
    Check(Near(middle.position.z, 50.0f, 0.5f), "the midpoint is halfway");

    const LaneProjection projection =
        network.ProjectOntoLane(lane, {1.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f});
    Check(projection.valid, "the projection is valid");
    Check(Near(projection.lateralError, 1.0f, 0.15f), "the lateral error is 1 m right");
    Check(Near(projection.distanceAlongLane, 20.0f, 1.0f), "the arc length is 20 m");

    LaneFollowState state;
    state.laneId = lane;
    state.position = {1.0f, 0.0f, 0.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 0.0f;
    const LaneFollowCommand command = network.FollowLane(state);
    Check(command.hasLane, "the follower finds its lane");
    Check(command.steeringRadians < 0.0f, "sitting right of the centre steers left");
    Check(command.targetSpeed > 0.0f, "an open lane has a positive target speed");
    Check(command.throttle > 0.0f && Near(command.brake, 0.0f),
        "a stopped vehicle accelerates instead of braking");
}

void TestRoadNetworkDegenerateLanes() {
    Section("RoadNetwork.degenerate-lanes");

    RoadNetwork network;
    const std::uint32_t only = network.AddNode({5.0f, 0.0f, 5.0f});

    // (a) a self loop: start == end.
    const std::uint32_t loop = network.AddLane(only, only, {}, 3.5f, 14.0f);
    const bool loopRejected = (loop == kInvalidRoadId);
    std::cout << "  info: AddLane(n, n) returned "
              << (loopRejected ? "kInvalidRoadId" : "a lane id") << '\n';
    Finding(loopRejected,
        "RoadNetwork: AddLane accepts startNodeId == endNodeId, so a "
        "zero-length lane exists, LaneLength() == 0, and FollowLane steers a "
        "vehicle onto a degenerate path (AI-12). Expected: reject and return "
        "kInvalidRoadId.");

    if (!loopRejected) {
        const float length = network.LaneLength(loop);
        Check(Near(length, 0.0f, 1.0e-3f), "the self loop has zero length");
        LaneFollowState state;
        state.laneId = loop;
        state.position = {5.0f, 0.0f, 5.0f};
        state.forward = {0.0f, 0.0f, 1.0f};
        state.speed = 0.0f;
        const LaneFollowCommand command = network.FollowLane(state);
        Check(command.hasLane, "the follower still reports a lane on the loop");
        std::cout << "  info: degenerate lane targetSpeed=" << command.targetSpeed
                  << " atLaneEnd=" << command.atLaneEnd << '\n';
    }

    // (b) a non-finite node position poisons every downstream comparison.
    RoadNetwork nanNetwork;
    const std::uint32_t good = nanNetwork.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t bad = nanNetwork.AddNode(
        {std::numeric_limits<float>::quiet_NaN(), 0.0f, 100.0f});
    const std::uint32_t poisoned = nanNetwork.AddLane(good, bad, {}, 3.5f, 14.0f);
    const bool nanRejected = (poisoned == kInvalidRoadId);
    Finding(nanRejected,
        "RoadNetwork: AddNode/AddLane accept non-finite positions; the NaN "
        "propagates through ProjectOntoLane/FollowLane and permanently poisons "
        "the vehicle state (AI-12). Expected: isfinite validation in AddNode.");

    if (!nanRejected) {
        const LaneProjection nanProjection =
            nanNetwork.ProjectOntoLane(poisoned, {0.0f, 0.0f, 10.0f});
        const bool poisonedState = !std::isfinite(nanProjection.lateralError) ||
                                   !std::isfinite(nanProjection.headingError);
        Check(poisonedState,
            "a NaN node produces a NaN projection (defect reproduced)");
    }
}

void TestRoadNetworkTrafficLights() {
    Section("RoadNetwork.traffic-lights");

    RoadNetwork network;
    const std::uint32_t start = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t end = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t lane = network.AddLane(start, end, {}, 3.5f, 12.0f);

    ag3d::ai::TrafficLightTiming timing;
    timing.greenSeconds = 5.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;
    const std::uint32_t intersection =
        network.AddIntersection(end, {lane}, {}, timing);
    Check(intersection != kInvalidRoadId, "the intersection is created");

    const Intersection* light = network.FindIntersection(intersection);
    Check(light != nullptr, "the intersection is findable");
    if (light != nullptr) {
        Check(light->StateForAxis(LaneAxis::NorthSouth) == TrafficLightState::Green,
            "north-south starts green");
    }

    network.UpdateTrafficLights(5.1f);
    Check(network.LightForLane(lane) == TrafficLightState::Yellow,
        "after the green phase the light is yellow");

    network.UpdateTrafficLights(1.0f);
    Check(network.LightForLane(lane) == TrafficLightState::Red,
        "during all-red the light is red");

    // A red light close to the end of the lane must stop the vehicle.
    LaneFollowState state;
    state.laneId = lane;
    state.position = {0.0f, 0.0f, 97.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 5.0f;
    const LaneFollowCommand command = network.FollowLane(state);
    Check(command.stopForTrafficLight, "a red light near the stop line stops the vehicle");
    Check(Near(command.targetSpeed, 0.0f), "the red-light target speed is zero");
    Check(command.brake > 0.0f, "the red light applies the brake");
}

// ---------------------------------------------------------------------------
// 5. TrafficVehicle / TrafficNetwork (v22)
// ---------------------------------------------------------------------------

using ag3d::ai::v22::kInvalidLane;
using ag3d::ai::v22::kInvalidVehicle;
using ag3d::ai::v22::TrafficLane;
using ag3d::ai::v22::TrafficNetwork;
using ag3d::ai::v22::TrafficTuning;
using ag3d::ai::v22::TrafficVehicle;
using ag3d::ai::v22::TrafficVehicleState;
using ag3d::ai::v22::TrafficVehicleMode;
using ag3d::pcg::CityPoint;
using ag3d::pcg::CityRoadType;
using ag3d::pcg::RoadGraph;
using ag3d::pcg::TrafficLaneNode;
using ag3d::pcg::TrafficLaneSpline;

// A square ring of four intersections. The conventions are the ones used by
// CityRoadGridGenerator: a node that belongs to an intersection carries its
// intersection index, an incoming port ends an approach road lane and starts
// the movement splines, an outgoing port ends a movement spline and starts the
// departing road lane. Every road carries two parallel lanes.
constexpr float kArmLength = 70.0f;
constexpr float kPortDistance = 14.0f;
constexpr float kLaneSpacing = 3.0f;

enum class Arm : int { North = 0, East = 1, South = 2, West = 3 };

CityPoint ArmDirection(Arm arm) {
    switch (arm) {
        case Arm::North: return CityPoint{0.0f, 1.0f};
        case Arm::East: return CityPoint{1.0f, 0.0f};
        case Arm::South: return CityPoint{0.0f, -1.0f};
        default: return CityPoint{-1.0f, 0.0f};
    }
}

// Right of the travel direction in the left handed Y up world.
CityPoint RightOf(CityPoint v) { return CityPoint{v.z, -v.x}; }

class RingCity {
public:
    RoadGraph Build() {
        RoadGraph graph;
        m_graph = &graph;
        m_centres.push_back(CityPoint{0.0f, 0.0f});
        m_centres.push_back(CityPoint{kArmLength, 0.0f});
        m_centres.push_back(CityPoint{kArmLength, kArmLength});
        m_centres.push_back(CityPoint{0.0f, kArmLength});
        m_incoming.assign(4 * m_centres.size(), 0xffffffffu);
        m_outgoing.assign(4 * m_centres.size(), 0xffffffffu);

        for (std::size_t i = 0; i < m_centres.size(); ++i) {
            for (int arm = 0; arm < 4; ++arm) {
                const CityPoint dir = ArmDirection(static_cast<Arm>(arm));
                const CityPoint right = RightOf(dir);
                const CityPoint centre = m_centres[i];
                const CityPoint inPos{centre.x + dir.x * kPortDistance - right.x * kLaneSpacing,
                                      centre.z + dir.z * kPortDistance - right.z * kLaneSpacing};
                const CityPoint outPos{centre.x + dir.x * kPortDistance + right.x * kLaneSpacing,
                                       centre.z + dir.z * kPortDistance + right.z * kLaneSpacing};
                m_incoming[i * 4 + arm] = AddNode(inPos, static_cast<std::uint32_t>(i));
                m_outgoing[i * 4 + arm] = AddNode(outPos, static_cast<std::uint32_t>(i));
            }
        }
        for (std::size_t i = 0; i < m_centres.size(); ++i) {
            for (int inArm = 0; inArm < 4; ++inArm) {
                for (int outArm = 0; outArm < 4; ++outArm) {
                    if (inArm == outArm) {
                        continue;
                    }
                    const std::uint32_t from = m_incoming[i * 4 + inArm];
                    const std::uint32_t to = m_outgoing[i * 4 + outArm];
                    graph.splines.push_back(TrafficLaneSpline{
                        from, to, CityRoadType::Street, true, TurnCurve(from, to), 0});
                }
            }
        }
        for (std::size_t i = 0; i < m_centres.size(); ++i) {
            const std::size_t j = (i + 1) % m_centres.size();
            BuildRoad(i, j, Arm::East);
            BuildRoad(j, i, Arm::West);
        }
        return graph;
    }

private:
    std::uint32_t AddNode(CityPoint position, std::uint32_t intersection) {
        m_graph->nodes.push_back(TrafficLaneNode{position, intersection, false});
        return static_cast<std::uint32_t>(m_graph->nodes.size() - 1);
    }

    std::vector<CityPoint> TurnCurve(std::uint32_t from, std::uint32_t to) {
        const CityPoint a = m_graph->nodes[from].position;
        const CityPoint b = m_graph->nodes[to].position;
        const CityPoint mid{0.5f * (a.x + b.x), 0.5f * (a.z + b.z)};
        std::vector<CityPoint> curve;
        curve.reserve(9);
        for (int s = 0; s <= 8; ++s) {
            const float t = static_cast<float>(s) / 8.0f;
            const float u = 1.0f - t;
            curve.push_back(CityPoint{u * u * a.x + 2.0f * u * t * mid.x + t * t * b.x,
                                     u * u * a.z + 2.0f * u * t * mid.z + t * t * b.z});
        }
        return curve;
    }

    void BuildRoad(std::size_t from, std::size_t to, Arm arm) {
        const CityPoint dir = ArmDirection(arm);
        const CityPoint right = RightOf(dir);
        const CityPoint a = m_centres[from];
        const CityPoint b = m_centres[to];
        const std::uint32_t outNode = m_outgoing[from * 4 + static_cast<int>(arm)];
        const Arm opposite = static_cast<Arm>((static_cast<int>(arm) + 2) % 4);
        const std::uint32_t inNode = m_incoming[to * 4 + static_cast<int>(opposite)];
        if (outNode == 0xffffffffu || inNode == 0xffffffffu) {
            return;
        }
        for (int lane = 0; lane < 2; ++lane) {
            const float lateral = static_cast<float>(lane + 1) * kLaneSpacing;
            const CityPoint start{a.x + dir.x * kPortDistance + right.x * lateral,
                                  a.z + dir.z * kPortDistance + right.z * lateral};
            const CityPoint end{b.x - dir.x * kPortDistance + right.x * lateral,
                                b.z - dir.z * kPortDistance + right.z * lateral};
            m_graph->splines.push_back(TrafficLaneSpline{
                outNode, inNode, CityRoadType::Street, false, {start, end},
                static_cast<std::uint8_t>(lane)});
        }
    }

    std::vector<CityPoint> m_centres;
    std::vector<std::uint32_t> m_incoming;
    std::vector<std::uint32_t> m_outgoing;
    RoadGraph* m_graph = nullptr;
};

std::uint32_t FindLane(const RoadGraph& graph, std::uint32_t fromNode,
                       std::uint32_t toNode, std::uint8_t laneIndex) {
    for (std::size_t i = 0; i < graph.splines.size(); ++i) {
        if (graph.splines[i].fromNode == fromNode &&
            graph.splines[i].toNode == toNode &&
            graph.splines[i].laneIndex == laneIndex) {
            return static_cast<std::uint32_t>(i);
        }
    }
    return 0xffffffffu;
}

std::uint64_t HashFloat(std::uint64_t hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= static_cast<std::uint64_t>(static_cast<std::uint8_t>(bits >> (i * 8)));
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

void TestTrafficDeterminismAndStability() {
    Section("Traffic.determinism-and-stability");

    RingCity city;
    const RoadGraph graph = city.Build();
    Check(!graph.splines.empty(), "the ring graph has lanes");

    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 20261209u);

    // Road lanes only. In this ring the last quarter of the splines are road
    // lanes; everything before them is a junction movement spline.
    const std::size_t roadBase = graph.splines.size() - graph.splines.size() / 4;
    auto roadLane = [roadBase, &graph](int index) {
        return static_cast<std::uint32_t>(
            (roadBase + static_cast<std::size_t>(index) * 2) % graph.splines.size());
    };
    std::vector<std::uint32_t> ids;
    for (int i = 0; i < 8; ++i) {
        const std::uint32_t id = network.AddVehicle(roadLane(i), 2.0f + 3.0f * i, 11.0f);
        if (id != kInvalidVehicle) {
            ids.push_back(id);
        }
    }
    Check(ids.size() == 8, "eight vehicles were placed on road lanes");

    TrafficNetwork twin(graph, tuning, 20261209u);
    for (int i = 0; i < 8; ++i) {
        static_cast<void>(twin.AddVehicle(roadLane(i), 2.0f + 3.0f * i, 11.0f));
    }

    constexpr int kTicks = 1200;
    std::uint64_t hashA = 0xcbf29ce484222325ULL;
    std::uint64_t hashB = 0xcbf29ce484222325ULL;
    for (int tick = 0; tick < kTicks; ++tick) {
        network.Step(1.0f / 60.0f);
        twin.Step(1.0f / 60.0f);
    }
    for (const TrafficVehicle& vehicle : network.Vehicles()) {
        const TrafficVehicleState& s = vehicle.State();
        hashA = HashFloat(hashA, s.position.x);
        hashA = HashFloat(hashA, s.position.z);
        hashA = HashFloat(hashA, s.speed);
        hashA = HashFloat(hashA, s.distanceAlong);
        hashA = HashFloat(hashA, s.lateralError);
    }
    for (const TrafficVehicle& vehicle : twin.Vehicles()) {
        const TrafficVehicleState& s = vehicle.State();
        hashB = HashFloat(hashB, s.position.x);
        hashB = HashFloat(hashB, s.position.z);
        hashB = HashFloat(hashB, s.speed);
        hashB = HashFloat(hashB, s.distanceAlong);
        hashB = HashFloat(hashB, s.lateralError);
    }
    std::cout << "  info: trajectory hash = 0x" << std::hex << hashA << std::dec << '\n';
    Check(hashA == hashB,
        "two networks with the same seed and the same step count agree bitwise");

    // Long run: no NaN, no infinity, speeds bounded by the lane limit.
    constexpr int kLongTicks = 20000;
    bool allFinite = true;
    bool speedsBounded = true;
    bool lateralBounded = true;
    bool progressing = false;
    for (int tick = 0; tick < kLongTicks; ++tick) {
        network.Step(1.0f / 60.0f);
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            const TrafficVehicleState& s = vehicle.State();
            if (!Finite(s.position) || !Finite(s.forward) ||
                !std::isfinite(s.speed) || !std::isfinite(s.distanceAlong) ||
                !std::isfinite(s.lateralError) || !std::isfinite(s.acceleration)) {
                allFinite = false;
            }
            const TrafficLane& lane = network.Lane(s.lane);
            if (s.speed > lane.speedLimit + 1.0e-3f) {
                speedsBounded = false;
            }
            if (std::fabs(s.lateralError) > 4.0f + 1.0e-3f) {
                lateralBounded = false;
            }
            if (s.speed > 1.0f) {
                progressing = true;
            }
        }
    }
    Check(allFinite, "20000 ticks produce no NaN and no infinity");
    Check(speedsBounded, "no vehicle ever exceeds its lane speed limit");
    Check(lateralBounded, "the lateral offset stays inside the controller clamp");
    Check(network.Time() > 0.0f, "the network clock advanced");

    // LIVENESS. v22j_traffic_tests only asserts "no NaN over 50 000 ticks", so a
    // permanent, silent deadlock of the entire network is invisible to it.
    int movingAtEnd = 0;
    int deadEndParks = 0;
    int stuckYielding = 0;
    for (const TrafficVehicle& vehicle : network.Vehicles()) {
        const TrafficVehicleState& s = vehicle.State();
        if (s.speed > 0.5f) {
            ++movingAtEnd;
        }
        if (s.lane < network.LaneCount() &&
            network.SuccessorOf(s.lane, vehicle) == kInvalidLane && s.speed < 0.05f) {
            ++deadEndParks;
        } else if (s.mode == TrafficVehicleMode::YieldIntersection && s.speed < 0.05f) {
            ++stuckYielding;
        }
    }
    std::cout << "  info: after 20000 ticks moving=" << movingAtEnd
              << " parked-in-a-dead-end=" << deadEndParks
              << " stuck-yielding=" << stuckYielding << '\n';
    Finding(movingAtEnd > 0,
        "TrafficNetwork: the ring reaches a PERMANENT total deadlock. "
        "ChooseSuccessor scores candidates by turn preference only and ignores "
        "whether a candidate has successors, so a vehicle is routed into a "
        "dead-end movement lane, parks at its end with speed 0 and keeps the "
        "intersection reservation (ReleaseReservation only fires when a "
        "movement lane is left). Every other vehicle then yields at that "
        "intersection forever.");
}

void TestTrafficIntersectionExclusivity() {
    Section("Traffic.intersection-exclusivity");

    RingCity city;
    const RoadGraph graph = city.Build();
    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 4242u);

    const std::size_t roadBase = graph.splines.size() - graph.splines.size() / 4;
    for (int i = 0; i < 8; ++i) {
        const std::uint32_t lane = static_cast<std::uint32_t>(
            (roadBase + static_cast<std::size_t>(i) * 2) % graph.splines.size());
        static_cast<void>(network.AddVehicle(lane, 1.0f + 4.0f * i, 11.0f));
    }

    bool exclusivityHeld = true;
    bool ownershipReleased = false;
    int maxInBody = 0;
    for (int tick = 0; tick < 8000; ++tick) {
        network.Step(1.0f / 60.0f);
        std::vector<int> inBody(network.IntersectionCount(), 0);
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            const TrafficVehicleState& s = vehicle.State();
            if (s.lane < network.LaneCount() && network.IsIntersectionBody(s.lane)) {
                const std::uint32_t intersection = network.Lane(s.lane).intersection;
                if (intersection < inBody.size()) {
                    ++inBody[intersection];
                }
            }
        }
        for (int count : inBody) {
            maxInBody = std::max(maxInBody, count);
            if (count > 1) {
                exclusivityHeld = false;
            }
        }
        // Every intersection must be free again once its queue drains.
        bool anyOwner = false;
        for (std::size_t i = 0; i < network.IntersectionCount(); ++i) {
            if (network.ReservationOwner(static_cast<std::uint32_t>(i)) != kInvalidVehicle) {
                anyOwner = true;
            }
        }
        if (!anyOwner) {
            ownershipReleased = true;
        }
    }
    std::cout << "  info: max vehicles inside one intersection body = " << maxInBody << '\n';
    Check(exclusivityHeld,
        "no two vehicles ever occupy the same intersection body");
    Check(maxInBody > 0, "vehicles do cross intersections during the run");
    Check(ownershipReleased,
        "at least one tick had every intersection free (the queue drains)");

    // AddVehicle has no "not inside a junction body" rule, so a vehicle can be
    // inserted straight into an intersection body while holding no reservation
    // for it -- exactly the invariant the reservation table protects.
    const std::uint32_t bodyLane = [&network]() {
        for (std::size_t i = 0; i < network.LaneCount(); ++i) {
            if (network.IsIntersectionBody(static_cast<std::uint32_t>(i))) {
                return static_cast<std::uint32_t>(i);
            }
        }
        return kInvalidLane;
    }();
    if (bodyLane != kInvalidLane) {
        const std::uint32_t inserted = network.AddVehicle(bodyLane, 1.0f, 8.0f);
        Check(inserted != kInvalidVehicle,
            "a vehicle can be inserted straight into an intersection body");
        if (inserted != kInvalidVehicle) {
            const TrafficVehicle* vehicle = network.FindVehicle(inserted);
            Check(vehicle != nullptr && !network.HasReservation(inserted),
                "the inserted vehicle holds no reservation (defect reproduced)");
            Finding(vehicle != nullptr && network.HasReservation(inserted),
                "TrafficNetwork: AddVehicle accepts a lane that lives inside an "
                "intersection body, so a caller can put a vehicle into the "
                "junction without holding the reservation (AI-16 family).");
        }
    }
}

void TestTrafficLaneChangeIsUnreachable() {
    Section("Traffic.lane-change");

    RingCity city;
    const RoadGraph graph = city.Build();
    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 77u);

    bool groupMembersPopulated = false;
    for (std::size_t i = 0; i < network.LaneCount(); ++i) {
        if (network.Lane(static_cast<std::uint32_t>(i)).groupMembers.size() >= 2) {
            groupMembersPopulated = true;
        }
    }
    std::cout << "  info: lanes with >= 2 group members = "
              << (groupMembersPopulated ? "some" : "none") << '\n';
    Finding(groupMembersPopulated,
        "TrafficNetwork: Rebuild() fills Lane::group and m_groups but never "
        "writes Lane::groupMembers, so UpdateLaneChange always returns early "
        "and TrafficVehicleMode::LaneChange is unreachable (F-04, open since "
        "the b03 round). Expected: lane.groupMembers = m_groups[lane.group].");

    // Drive two vehicles on the same road, one slow, for a long time and check
    // whether a lane change ever starts.
    const std::size_t splineCount = graph.splines.size();
    for (int i = 0; i < 6; ++i) {
        const std::uint32_t lane =
            static_cast<std::uint32_t>((splineCount / 2 + i) % splineCount);
        static_cast<void>(network.AddVehicle(lane, 5.0f, i == 0 ? 2.0f : 11.0f));
    }
    bool laneChangeSeen = false;
    for (int tick = 0; tick < 6000; ++tick) {
        network.Step(1.0f / 60.0f);
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            if (vehicle.State().mode == TrafficVehicleMode::LaneChange ||
                vehicle.State().laneChanging) {
                laneChangeSeen = true;
            }
        }
    }
    Finding(laneChangeSeen,
        "TrafficNetwork: no vehicle ever enters LaneChange mode in 6000 ticks "
        "with a slow leader in front (dead feature, same root cause as the "
        "empty groupMembers).");

    // A fresh vehicle starts at rest, which visibly stalls the first frames of
    // a newly inserted vehicle even when a cruise speed was requested.
    TrafficNetwork fresh(graph, tuning, 5u);
    const std::uint32_t id = fresh.AddVehicle(
        static_cast<std::uint32_t>(splineCount / 2), 1.0f, 12.0f);
    Check(id != kInvalidVehicle, "the vehicle was inserted");
    if (const TrafficVehicle* vehicle = fresh.FindVehicle(id)) {
        Check(Near(vehicle->State().speed, 0.0f),
            "a fresh vehicle starts at rest (defect reproduced)");
        Check(Near(vehicle->State().desiredSpeed, 0.0f),
            "a fresh vehicle has no desired speed yet (defect reproduced)");
        Check(Near(vehicle->CruiseSpeed(), 12.0f),
            "the requested cruise speed is stored though");
        Finding(!Near(vehicle->State().speed, 0.0f),
            "TrafficVehicle: the constructor resolves m_cruiseSpeed but never "
            "seeds state.speed / state.desiredSpeed, so a newly added vehicle "
            "stands still for the first frames (F-07, low).");
    }
}

void TestTrafficPublicAccessors() {
    Section("Traffic.public-accessors");

    RingCity city;
    const RoadGraph graph = city.Build();
    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 9u);

    Check(network.LaneCount() == graph.splines.size(), "LaneCount matches the graph");
    Check(network.IntersectionCount() == 4, "the ring has four intersections");

    // Lane()/Intersection()/IsIntersectionBody() index the vectors with no
    // bounds check and are declared noexcept, so a stale or default index is
    // undefined behaviour rather than an error. The probe below only exercises
    // the valid range; the missing guard is recorded as a finding.
    bool validAccessWorks = true;
    for (std::size_t i = 0; i < network.LaneCount(); ++i) {
        const std::uint32_t index = static_cast<std::uint32_t>(i);
        if (network.Lane(index).points.empty() && network.LaneLength(index) > 0.0f) {
            validAccessWorks = false;
        }
        static_cast<void>(network.IsIntersectionBody(index));
    }
    for (std::size_t i = 0; i < network.IntersectionCount(); ++i) {
        static_cast<void>(network.Intersection(static_cast<std::uint32_t>(i)));
    }
    Check(validAccessWorks, "the in-range public accessors behave");
    // NOTE: deliberately not dereferenced with an out-of-range index here - that
    // is exactly the UB being reported, and this suite must stay runnable.
    Finding(false,
        "TrafficNetwork: the public Lane()/Intersection()/IsIntersectionBody() "
        "(TrafficVehicle.h:294-321) and the geometry helpers index m_lanes / "
        "m_intersections with no bounds check; a stale id is UB (AI-15). "
        "Expected: bounds check + a static empty record. Not dereferenced here "
        "on purpose so this suite stays runnable.");

    // FindVehicle must reject unknown ids.
    Check(network.FindVehicle(kInvalidVehicle) == nullptr,
        "an unknown vehicle id is rejected");
}


// ---------------------------------------------------------------------------
// A deliberately awkward topology: an approach road lane ends at an incoming
// port of intersection 0, and the lane that leaves that port is another *road*
// lane (not a movement spline). The vehicle reserves the intersection, never
// enters the junction body, and the release path (which only fires when a
// movement lane is left) never runs.
// ---------------------------------------------------------------------------
RoadGraph BuildLeakGraph() {
    RoadGraph graph;
    const std::uint32_t inPort = static_cast<std::uint32_t>(graph.nodes.size());
    graph.nodes.push_back(TrafficLaneNode{CityPoint{0.0f, 0.0f}, 0u, false});
    const std::uint32_t outPort = static_cast<std::uint32_t>(graph.nodes.size());
    graph.nodes.push_back(TrafficLaneNode{CityPoint{6.0f, 0.0f}, 0u, false});
    const std::uint32_t boundary = static_cast<std::uint32_t>(graph.nodes.size());
    graph.nodes.push_back(TrafficLaneNode{CityPoint{-60.0f, 0.0f}, 0xffffffffu, true});

    // 0: approach road lane boundary -> inPort (endIntersection = 0).
    graph.splines.push_back(TrafficLaneSpline{
        boundary, inPort, CityRoadType::Street, false,
        {CityPoint{-60.0f, 0.0f}, CityPoint{0.0f, 0.0f}}, 0});
    // 1: the odd "road" lane that starts at the incoming port.
    graph.splines.push_back(TrafficLaneSpline{
        inPort, boundary, CityRoadType::Street, false,
        {CityPoint{0.0f, 0.0f}, CityPoint{-60.0f, 0.0f}}, 0});
    // 2: a regular movement spline inside the junction body.
    graph.splines.push_back(TrafficLaneSpline{
        inPort, outPort, CityRoadType::Street, false,
        {CityPoint{0.0f, 0.0f}, CityPoint{6.0f, 0.0f}}, 0});
    return graph;
}

void TestTrafficReservationLeak() {
    Section("Traffic.reservation-leak");

    const RoadGraph graph = BuildLeakGraph();
    TrafficTuning tuning;
    tuning.intersectionApproachDistance = 26.0f;
    tuning.intersectionStopOffset = 2.0f;
    TrafficNetwork network(graph, tuning, 31337u);

    const std::uint32_t id = network.AddVehicle(0, 1.0f, 12.0f);
    Check(id != kInvalidVehicle, "the vehicle was inserted on the approach lane");

    const std::uint32_t chosen = network.SuccessorOf(0, *network.FindVehicle(id));
    std::cout << "  info: successor of the approach lane = " << chosen << '\n';
    Check(chosen == 1u,
        "ChooseSuccessor picks the road lane over the movement spline "
        "(the vehicle never enters the intersection body)");

    bool ownedAfterPassing = false;
    for (int tick = 0; tick < 3000; ++tick) {
        network.Step(1.0f / 60.0f);
        if (tick % 250 == 0) {
            const TrafficVehicle* vehicle = network.FindVehicle(id);
            if (vehicle == nullptr) {
                break;
            }
            // Once the vehicle is back behind the port (it drove out and comes
            // back) the intersection must already be free.
            if (vehicle->State().lane == 1u &&
                vehicle->State().distanceAlong > 5.0f &&
                network.ReservationOwner(0u) != kInvalidVehicle) {
                ownedAfterPassing = true;
            }
        }
    }
    const std::uint32_t ownerAtEnd = network.ReservationOwner(0u);
    std::cout << "  info: intersection owner after 3000 ticks = " << ownerAtEnd << '\n';
    Finding(ownerAtEnd == kInvalidVehicle,
        "TrafficNetwork: a vehicle that reserves an intersection and then "
        "leaves it through a non-movement lane never calls ReleaseReservation "
        "(the release only fires on the movement-lane exit), so "
        "m_intersectionOwner stays pinned and every other vehicle yields at "
        "that intersection forever. Expected: release as soon as the vehicle "
        "is past the stop line / inside the body, not on the body exit.");

    // A second vehicle must still be able to use the intersection afterwards.
    const std::uint32_t second = network.AddVehicle(0, 1.0f, 12.0f);
    Check(second != kInvalidVehicle, "a second vehicle can still be inserted");
    if (second != kInvalidVehicle) {
        for (int tick = 0; tick < 3000; ++tick) {
            network.Step(1.0f / 60.0f);
        }
        const TrafficVehicle* vehicle = network.FindVehicle(second);
        Check(vehicle != nullptr && std::isfinite(vehicle->State().position.x),
            "the second vehicle remains in a finite state");
    }
}

} // namespace

int main() {
    std::cout << "AG3D v22 c17 AI tests\n";
    TestTaskFsmBehaviorSelection();
    TestTaskFsmEventLatching();
    TestTaskFsmSubstateStability();
    TestTaskFsmCombatReload();
    TestPerceptionSenses();
    TestPerceptionMemoryGrowth();
    TestPerceptionCloseSenseDiscontinuity();
    TestPopulationSpawner();
    TestRoadNetworkLaneFollowing();
    TestRoadNetworkDegenerateLanes();
    TestRoadNetworkTrafficLights();
    TestTrafficDeterminismAndStability();
    TestTrafficIntersectionExclusivity();
    TestTrafficLaneChangeIsUnreachable();
    TestTrafficPublicAccessors();
    TestTrafficReservationLeak();

    std::cout << "\nsummary: " << g_failures << " regression failure(s), "
              << g_findings << " open finding(s)\n";
    if (g_failures != 0) {
        std::cerr << "RESULT: REGRESSION FAILURES PRESENT\n";
        return 1;
    }
    std::cout << "RESULT: ALL REGRESSION CHECKS PASSED"
              << (g_findings != 0 ? " (open findings reproduced above)"
                                  : "")
              << '\n';
    return 0;
}

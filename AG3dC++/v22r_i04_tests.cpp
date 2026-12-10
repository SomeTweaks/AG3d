// AG3D v22 Round 4 AI Review Regression Tests
// Tests for v22 AI module (src/AI): AIMath, Perception, TaskFSM,
// PopulationSpawner, RoadNetwork.
// Compile: cl /std:c++20 /EHsc /I src v22r_i04_tests.cpp /Fe:v22r_i04_tests.exe
#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>
namespace {
int g_failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}
[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}
void TestAIMathRng() {
    using namespace ag3d::ai;
    DeterministicRng zero(0u);
    DeterministicRng explicitZero(0u);
    Check(zero.NextUInt32() == explicitZero.NextUInt32(), "zero seed should map to the canonical state");
    DeterministicRng a(0x9E3779B9u);
    DeterministicRng b(0x9E3779B9u);
    for (int i = 0; i < 1000; ++i) {
        Check(a.NextUInt32() == b.NextUInt32(), "DeterministicRng should be bit-identical for the same seed");
    }
    DeterministicRng c(0x12345678u);
    bool diverged = false;
    for (int i = 0; i < 100; ++i) {
        if (a.NextUInt32() != c.NextUInt32()) { diverged = true; break; }
    }
    Check(diverged, "different seeds should produce different streams");
    DeterministicRng rng(42u);
    for (int i = 0; i < 10000; ++i) {
        const float f = rng.NextFloat01();
        Check(f >= 0.0f && f < 1.0f, "NextFloat01 should stay in [0,1)");
    }
    for (int i = 0; i < 10000; ++i) {
        const float f = rng.NextSignedFloat();
        Check(f >= -1.0f && f < 1.0f, "NextSignedFloat should stay in [-1,1)");
    }
    Check(Near(DegreesToRadians(180.0f), 3.141592653589793f, 1e-6f), "DegreesToRadians(180) should equal pi");
    Check(Near(RadiansToDegrees(3.141592653589793f), 180.0f, 1e-6f), "RadiansToDegrees(pi) should equal 180");
    Check(Saturate(-0.5f) == 0.0f, "Saturate should clamp to 0");
    Check(Saturate(1.5f) == 1.0f, "Saturate should clamp to 1");
    Check(Saturate(0.5f) == 0.5f, "Saturate should pass through mid-range");
    Check(Length(Vector3{3.0f, 0.0f, 4.0f}) == 5.0f, "3-4-5 triangle length");
    Check(Distance(Vector3{0,0,0}, Vector3{3,0,4}) == 5.0f, "3-4-5 distance");
    Check(Near(Dot(Vector3{1,0,0}, Vector3{0,1,0}), 0.0f), "orthogonal dot is zero");
    Check(Near(Dot(Vector3{1,0,0}, Vector3{1,0,0}), 1.0f), "self dot is one");
    Check(Near(LengthSquared(Vector3{3,0,4}), 25.0f), "3-4-5 length squared");
    Check(Near(Normalize(Vector3{3,0,0}).x, 1.0f), "normalize X unit vector");
    Check(Near(Normalize(Vector3{0,0,0}).z, 1.0f), "zero vector falls back to +Z");
    Check(Near(WrapAngle(0.0f), 0.0f), "WrapAngle(0) is zero");
    Check(Near(WrapAngle(6.283185307f), 0.0f, 1e-5f), "WrapAngle(2pi) wraps to zero");
    Check(Near(YawFromDirectionXZ(Vector3{0,0,1}), 0.0f), "forward +Z yaw is zero");
    Check(Near(YawFromDirectionXZ(Vector3{1,0,0}), 1.570796327f, 1e-5f), "forward +X yaw is pi/2");
    Check(Near(DirectionFromYawXZ(0.0f).z, 1.0f), "yaw 0 direction is +Z");
    Check(Near(DirectionFromYawXZ(1.570796327f).x, 1.0f, 1e-5f), "yaw pi/2 direction is +X");
}
void TestPerception() {
    using namespace ag3d::ai;
    PerceptionTuning tuning;
    tuning.visionRange = 40.0f;
    tuning.visionHalfAngleDegrees = 45.0f;
    tuning.verticalHalfAngleDegrees = 30.0f;
    tuning.hearingRadius = 20.0f;
    tuning.closeSenseRadius = 2.0f;
    tuning.memorySeconds = 2.0f;
    tuning.hearingConfidence = 0.55f;
    tuning.threatConfidenceThreshold = 0.1f;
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
    PerceptionTarget side;
    side.id = 3;
    side.position = {10.0f, 0.0f, 0.0f};
    side.threatWeight = 0.5f;
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};
    Check(perception.CanSee(observer, forward, front), "front target should be visible");
    Check(!perception.CanSee(observer, forward, behind), "rear target should not be visible");
    Check(perception.CanHear(observer, behind), "rear noisy target should be heard");
    Check(!perception.CanSee(observer, forward, side), "side target should be outside the vision cone");
    const std::vector<PerceptionTarget> targets{front, behind, side};
    const PerceptionFrame frame = perception.Update(0.1f, observer, forward, targets);
    Check(frame.visibleCount == 1, "only the front target should be visible");
    Check(frame.heardCount == 1, "only the rear target should be heard");
    Check(frame.stimuli.size() == 2, "only perceived targets should enter short-term memory");
    Check(frame.hasThreat, "perception should detect a threat");
    Check(frame.primaryThreat.id == 2, "higher threat weight should become the primary threat");
    PerceptionTarget closeBehind;
    closeBehind.id = 4;
    closeBehind.position = {0.0f, 0.0f, -1.0f};
    Check(perception.CanSee(observer, forward, closeBehind), "close target should use 360-degree proximity sense");
    const PerceptionFrame decayed = perception.Update(1.0f, observer, forward, {});
    Check(decayed.stimuli.size() == 2, "memory should survive within the memory window");
    const PerceptionFrame forgotten = perception.Update(1.1f, observer, forward, {});
    Check(forgotten.stimuli.empty(), "memory should expire after the memory window");
    PerceptionTarget invisible;
    invisible.id = 5;
    invisible.position = {0.0f, 0.0f, 5.0f};
    invisible.visibility = 0.0f;
    Check(!perception.CanSee(observer, forward, invisible), "zero-visibility target should not be seen even at close range");
    Perception perception2(tuning);
    const PerceptionFrame frame2 = perception2.Update(0.1f, observer, forward, targets);
    Check(frame.stimuli.size() == frame2.stimuli.size(), "perception should be deterministic");
    for (std::size_t i = 0; i < frame.stimuli.size(); ++i) {
        Check(frame.stimuli[i].id == frame2.stimuli[i].id, "stimulus id should be deterministic");
        Check(Near(frame.stimuli[i].confidence, frame2.stimuli[i].confidence), "stimulus confidence should be deterministic");
    }
}
void TestTaskFSM() {
    using namespace ag3d::ai;
    TaskFSMTuning tuning;
    tuning.idleWaitSeconds = 1.0f;
    tuning.idleLookSeconds = 1.0f;
    tuning.patrolPauseSeconds = 0.5f;
    tuning.combatAimSeconds = 0.2f;
    tuning.combatBurstSeconds = 0.2f;
    tuning.fleeSprintSeconds = 10.0f;
    tuning.fleeHideSeconds = 10.0f;
    TaskFSM fsm(tuning);
    Check(fsm.Behavior() == NpcBehavior::Idle, "FSM should start idle");
    Check(fsm.Substate() == NpcSubstate::Wait, "idle should start in wait");
    TaskFSMContext context;
    context.patrolRouteAvailable = true;
    context.ammunition = 3;
    TaskFSMOutput output = fsm.Update(1.1f, context);
    Check(output.behavior == NpcBehavior::Patrol, "patrol route should select patrol");
    Check(output.substate == NpcSubstate::MoveToWaypoint, "patrol should move to a waypoint");
    Check(output.wantsMove, "patrol should request movement");
    fsm.SendEvent(TaskEvent::WaypointReached);
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Pause, "waypoint should pause patrol");
    Check(output.wantsWait, "pause should request waiting");
    output = fsm.Update(0.6f, context);
    Check(output.substate == NpcSubstate::MoveToWaypoint, "pause timer should resume patrol");
    context.hasThreat = true;
    context.threatDistance = 10.0f;
    context.ammunition = 2;
    output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Combat, "threat should select combat");
    Check(output.substate == NpcSubstate::Aim, "combat should aim first");
    Check(output.wantsAim, "aim should request aiming");
    output = fsm.Update(0.21f, context);
    Check(output.substate == NpcSubstate::Fire, "aim timer should enter fire");
    Check(output.wantsFire, "fire should request firing");
    context.ammunition = 0;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Reload, "empty weapon should reload");
    Check(output.wantsReload, "reload should request reloading");
    context.ammunition = 2;
    fsm.SendEvent(TaskEvent::ReloadFinished);
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Aim, "reload finish should return to aim");
    context.healthFraction = 0.1f;
    output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Flee, "low health should select flee");
    Check(output.substate == NpcSubstate::Sprint, "flee should start sprinting");
    Check(output.wantsSprint, "flee sprint should request sprint");
    fsm.SendEvent(TaskEvent::SafePointReached);
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Hide, "safe point should hide the NPC");
    Check(output.wantsWait, "hide should request waiting");
    context.healthFraction = 1.0f;
    context.inVehicle = true;
    output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Drive, "vehicle should select drive");
    Check(output.substate == NpcSubstate::FollowLane, "drive should follow a lane");
    Check(output.wantsDrive, "drive should request driving");
    context.trafficSignalStop = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::StopAtSignal, "red light should stop driving");
    Check(output.wantsWait, "red light should request waiting");
    context.trafficSignalStop = false;
    context.routeBlocked = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Yield, "blocked route should yield");
    context.routeBlocked = false;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::FollowLane, "cleared route should resume following");
    context.destinationReached = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Parked, "destination should park the vehicle");
    Check(output.wantsWait, "parked vehicle should request waiting");
    TaskFSM fsm2(tuning);
    TaskFSMContext context2 = context;
    context2.destinationReached = false;
    context2.routeBlocked = false;
    context2.trafficSignalStop = false;
    context2.inVehicle = true;
    context2.hasThreat = false;
    context2.healthFraction = 1.0f;
    context2.patrolRouteAvailable = true;
    context2.threatDistance = 1000.0f;
    context2.ammunition = 5;
    TaskFSMOutput o1 = fsm.Update(0.016f, context2);
    TaskFSMOutput o2 = fsm2.Update(0.016f, context2);
    Check(o1.behavior == o2.behavior, "FSM should be deterministic");
    Check(o1.substate == o2.substate, "FSM substate should be deterministic");
    Check(o1.transitionCount == o2.transitionCount, "FSM transition count should be deterministic");
}
void TestRoadNetwork() {
    using namespace ag3d::ai;
    RoadNetwork network;
    const std::uint32_t nodeA = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t nodeB = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t laneId = network.AddLane(nodeA, nodeB, {}, 3.5f, 14.0f);
    Check(network.Lanes().size() == 1, "road lane should be added");
    const LaneSample middle = network.EvaluateLane(laneId, 0.5f);
    Check(Near(middle.position.x, 0.0f, 0.05f), "lane midpoint X should be centered");
    Check(Near(middle.position.z, 50.0f, 0.5f), "lane midpoint Z should be halfway");
    Check(network.LaneLength(laneId) > 99.0f, "straight lane length should be approximately 100m");
    const LaneProjection projection = network.ProjectOntoLane(laneId, {1.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f});
    Check(projection.valid, "lane projection should be valid");
    Check(Near(projection.lateralError, 1.0f, 0.15f), "projection should report lateral offset");
    Check(Near(projection.distanceAlongLane, 20.0f, 1.0f), "projection should report distance along lane");
    LaneFollowState state;
    state.laneId = laneId;
    state.position = {1.0f, 0.0f, 0.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 0.0f;
    const LaneFollowCommand command = network.FollowLane(state);
    Check(command.hasLane, "lane follower should find its lane");
    Check(command.steeringRadians < 0.0f, "vehicle right of center should steer left");
    Check(command.targetSpeed > 0.0f, "open lane should have a positive target speed");
    Check(command.throttle > 0.0f, "stopped vehicle should apply throttle");
    RoadNetwork signalNetwork;
    const std::uint32_t signalStart = signalNetwork.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t signalEnd = signalNetwork.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t signalLane = signalNetwork.AddLane(signalStart, signalEnd, {}, 3.5f, 12.0f);
    RoadLane* lane = signalNetwork.FindLane(signalLane);
    Check(lane != nullptr, "signal lane should exist");
    if (lane != nullptr) { lane->axis = LaneAxis::NorthSouth; }
    TrafficLightTiming timing;
    timing.greenSeconds = 5.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;
    const std::uint32_t intersectionId = signalNetwork.AddIntersection(signalEnd, {signalLane}, {}, timing);
    const Intersection* intersection = signalNetwork.FindIntersection(intersectionId);
    Check(intersection != nullptr, "intersection should be created");
    if (intersection != nullptr) {
        Check(intersection->StateForAxis(LaneAxis::NorthSouth) == TrafficLightState::Green, "north-south should start green");
        Check(intersection->StateForAxis(LaneAxis::EastWest) == TrafficLightState::Red, "east-west should start red");
    }
    signalNetwork.UpdateTrafficLights(5.1f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Yellow, "north-south should turn yellow");
    signalNetwork.UpdateTrafficLights(1.0f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Red, "north-south should be red during all-red phase");
    LaneFollowState stoppedState;
    stoppedState.laneId = signalLane;
    stoppedState.position = {0.0f, 0.0f, 97.0f};
    stoppedState.forward = {0.0f, 0.0f, 1.0f};
    stoppedState.speed = 5.0f;
    const LaneFollowCommand stoppedCommand = signalNetwork.FollowLane(stoppedState);
    Check(stoppedCommand.stopForTrafficLight, "red light near lane end should request a stop");
    Check(Near(stoppedCommand.targetSpeed, 0.0f), "red light target speed should be zero");
    Check(stoppedCommand.brake > 0.0f, "red light should apply braking");
    RoadNetwork netA;
    RoadNetwork netB;
    const std::uint32_t n1 = netA.AddNode({0,0,0});
    const std::uint32_t n2 = netA.AddNode({0,0,50});
    netA.AddLane(n1, n2, {}, 3.5f, 10.0f);
    const std::uint32_t m1 = netB.AddNode({0,0,0});
    const std::uint32_t m2 = netB.AddNode({0,0,50});
    netB.AddLane(m1, m2, {}, 3.5f, 10.0f);
    Check(netA.LaneLength(netA.Lanes()[0].id) == netB.LaneLength(netB.Lanes()[0].id), "lane length should be deterministic");
}
void TestPopulationSpawner() {
    using namespace ag3d::ai;
    PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 4;
    tuning.maxVehicles = 3;
    tuning.spawnRadius = 50.0f;
    tuning.despawnRadius = 100.0f;
    tuning.minSpawnDistance = 10.0f;
    tuning.spawnGroundHeight = 0.0f;
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.separationRadius = 2.0f;
    tuning.maxSpawnsPerUpdate = 10;
    SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 60.0f;
    view.horizontalFovDegrees = 90.0f;
    view.verticalFovDegrees = 60.0f;
    PopulationSpawner spawner(tuning, 1234u);
    spawner.SpawnPoints().push_back(ag3d::ai::PopulationSpawnPoint{{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, true, true});
    spawner.SpawnPoints().push_back(ag3d::ai::PopulationSpawnPoint{{0.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, true, false});
    spawner.SpawnPoints().push_back(ag3d::ai::PopulationSpawnPoint{{20.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, true, false});
    spawner.SpawnPoints().push_back(ag3d::ai::PopulationSpawnPoint{{-20.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, false, true});
    spawner.Update(0.1f, view);
    PopulationStats stats = spawner.Stats();
    Check(stats.pedestrianCount == 2, "spawner should fill pedestrian anchors");
    Check(stats.vehicleCount == 1, "spawner should fill vehicle anchors");
    Check(stats.targetPedestrians == 4, "pedestrian density target should match tuning");
    Check(stats.targetVehicles == 3, "vehicle density target should match tuning");
    for (const AmbientEntity& entity : spawner.Entities()) {
        Check(!spawner.IsInView(view, entity.position), "spawned entity should be outside the camera view");
    }
    PopulationSpawner duplicate(tuning, 1234u);
    duplicate.SpawnPoints() = spawner.SpawnPoints();
    duplicate.Update(0.1f, view);
    Check(duplicate.Entities().size() == spawner.Entities().size(), "deterministic spawner should produce the same entity count");
    if (duplicate.Entities().size() == spawner.Entities().size()) {
        for (std::size_t index = 0; index < spawner.Entities().size(); ++index) {
            Check(duplicate.Entities()[index].id == spawner.Entities()[index].id, "deterministic spawner should produce the same ID");
            Check(Near(duplicate.Entities()[index].position.x, spawner.Entities()[index].position.x), "deterministic spawner should produce the same X position");
            Check(Near(duplicate.Entities()[index].position.z, spawner.Entities()[index].position.z), "deterministic spawner should produce the same Z position");
        }
    }
    spawner.Tuning().pedestrianDensity = 0.0f;
    spawner.Update(0.1f, view);
    Check(spawner.Stats().pedestrianCount == 0, "zero pedestrian density should cull pedestrians");
    spawner.Tuning().vehicleDensity = 0.0f;
    spawner.Update(0.1f, view);
    Check(spawner.Stats().vehicleCount == 0, "zero vehicle density should cull vehicles");
    spawner.Tuning().pedestrianDensity = 1.0f;
    spawner.Tuning().vehicleDensity = 1.0f;
    for (int tick = 0; tick < 6; ++tick) { spawner.Update(0.1f, view); }
    Check(!spawner.Entities().empty(), "density increase should repopulate the world");
    SpawnView farAwayView = view;
    farAwayView.position = {0.0f, 0.0f, -500.0f};
    spawner.Update(0.1f, farAwayView);
    Check(spawner.Entities().empty(), "entities beyond despawn radius should be removed");
    PopulationSpawner mover(tuning, 99u);
    mover.SpawnPoints().push_back(ag3d::ai::PopulationSpawnPoint{{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, true, true});
    mover.Update(0.1f, view);
    const auto before = mover.Entities();
    mover.Update(1.0f, view);
    const auto after = mover.Entities();
    Check(!after.empty(), "entities should persist after moving");
    if (!before.empty() && !after.empty()) {
        Check(after[0].position.z != before[0].position.z, "entity position should change over time");
    }
}
} // namespace
int main() {
    TestAIMathRng();
    TestPerception();
    TestTaskFSM();
    TestRoadNetwork();
    TestPopulationSpawner();
    if (g_failures == 0) {
        std::cout << "All v22 AI tests passed.\\n";
        return 0;
    }
    std::cerr << g_failures << " v22 AI test(s) failed.\\n";
    return 1;
}

- `TestTrafficVehicleCreation` — Vehicle creation, deterministic personality, lane initialization
- `TestTrafficVehicleStep` — Fixed-timestep stepping, determinism
- `TestTrafficVehicleLaneChange` — Lane change behavior, bounded behavior
- `TestTrafficVehicleIntersection` — Intersection traversal, finite state

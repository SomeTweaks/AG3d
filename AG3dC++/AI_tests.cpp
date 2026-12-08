#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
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

    const LaneProjection projection = network.ProjectOntoLane(
        laneId,
        {1.0f, 0.0f, 20.0f},
        {0.0f, 0.0f, 1.0f});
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
    const std::uint32_t signalLane = signalNetwork.AddLane(
        signalStart,
        signalEnd,
        {},
        3.5f,
        12.0f);
    RoadLane* lane = signalNetwork.FindLane(signalLane);
    Check(lane != nullptr, "signal lane should exist");
    if (lane != nullptr) {
        lane->axis = LaneAxis::NorthSouth;
    }

    TrafficLightTiming timing;
    timing.greenSeconds = 5.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;
    const std::uint32_t intersectionId = signalNetwork.AddIntersection(
        signalEnd,
        {signalLane},
        {},
        timing);
    const Intersection* intersection = signalNetwork.FindIntersection(intersectionId);
    Check(intersection != nullptr, "intersection should be created");
    if (intersection != nullptr) {
        Check(intersection->StateForAxis(LaneAxis::NorthSouth) == TrafficLightState::Green,
            "north-south should start green");
        Check(intersection->StateForAxis(LaneAxis::EastWest) == TrafficLightState::Red,
            "east-west should start red");
    }

    signalNetwork.UpdateTrafficLights(5.1f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Yellow,
        "north-south should turn yellow");
    signalNetwork.UpdateTrafficLights(1.0f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Red,
        "north-south should be red during all-red phase");
    signalNetwork.UpdateTrafficLights(1.0f);
    Check(signalNetwork.LightForLane(signalLane) == TrafficLightState::Red,
        "north-south should remain red while east-west is green");

    LaneFollowState stoppedState;
    stoppedState.laneId = signalLane;
    stoppedState.position = {0.0f, 0.0f, 97.0f};
    stoppedState.forward = {0.0f, 0.0f, 1.0f};
    stoppedState.speed = 5.0f;
    const LaneFollowCommand stoppedCommand = signalNetwork.FollowLane(stoppedState);
    Check(stoppedCommand.stopForTrafficLight, "red light near lane end should request a stop");
    Check(Near(stoppedCommand.targetSpeed, 0.0f), "red light target speed should be zero");
    Check(stoppedCommand.brake > 0.0f, "red light should apply braking");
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
    spawner.SpawnPoints() = {
        {{0.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f}, true, true},
        {{0.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{-20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, false, true},
    };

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
    Check(duplicate.Entities().size() == spawner.Entities().size(),
        "deterministic spawner should produce the same entity count");
    if (duplicate.Entities().size() == spawner.Entities().size()) {
        for (std::size_t index = 0; index < spawner.Entities().size(); ++index) {
            Check(duplicate.Entities()[index].id == spawner.Entities()[index].id,
                "deterministic spawner should produce the same ID");
            Check(Near(duplicate.Entities()[index].position.x, spawner.Entities()[index].position.x),
                "deterministic spawner should produce the same X position");
            Check(Near(duplicate.Entities()[index].position.z, spawner.Entities()[index].position.z),
                "deterministic spawner should produce the same Z position");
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
    for (int tick = 0; tick < 6; ++tick) {
        spawner.Update(0.1f, view);
    }
    Check(!spawner.Entities().empty(), "density increase should repopulate the world");

    SpawnView farAwayView = view;
    farAwayView.position = {0.0f, 0.0f, -500.0f};
    spawner.Update(0.1f, farAwayView);
    Check(spawner.Entities().empty(), "entities beyond despawn radius should be removed");
}

} // namespace

int main() {
    TestTaskFSM();
    TestPerception();
    TestRoadNetwork();
    TestPopulationSpawner();

    if (g_failures == 0) {
        std::cout << "All AI tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " AI test(s) failed.\n";
    return 1;
}

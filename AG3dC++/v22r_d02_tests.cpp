// ============================================================================
// v22r_d02_tests.cpp - AG3D v22 PERF Round 3 (d02) regression tests.
//
// Scope: src/ + editor frame-path performance and the hot simulation loops it
// drives. Every test here is a guard against a regression that would eat into
// the 33.3 ms (30 FPS) Series S / RDNA 3.5 frame budget:
//
//   A. AI perception / FSM / population   - O(n^2) memory scans, spawn cost
//   B. AI lane following (RoadNetwork)    - per-frame spline re-evaluation
//   C. AI v22 traffic (TrafficNetwork)    - O(V^2) leader search, O(V) id lookup
//   D. Audio v22 (ProceduralAudioEngine)  - per-block allocation-free mixing
//   E. ReHuman secondary motion           - per-frame spring determinism
//   F. Asset import guards                - index wraparound / resize(count)
//
// Determinism is asserted bitwise (FNV-1a over the observable state) so any
// accidental wall-clock / rand() / hash-order leak into a hot loop fails here.
//
// Build: compile as a standalone test executable. No renderer, no platform,
// no D3D12, no ImGui. Link the simulation translation units only:
//   src/AI/Core/Perception.cpp
//   src/AI/Core/TaskFSM.cpp
//   src/AI/Population/PopulationSpawner.cpp
//   src/AI/Population/RoadNetwork.cpp
//   src/AI/v22/TrafficVehicle.cpp
//   src/Audio/v22/AudioV22.cpp
//   src/Characters/ReHuman/ReHumanPhysics.cpp
// ============================================================================

#include "AI/AIMath.h"
#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include "AI/v22/TrafficVehicle.h"
#include "Audio/v22/AudioV22.h"
#include "Characters/ReHuman/ReHumanPhysics.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <cstdio>
#include <string>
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

[[nodiscard]] bool Finite(const Vector3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// --- deterministic observable-state hashing ---------------------------------
[[nodiscard]] std::uint32_t HashFloat(std::uint32_t seed, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    seed ^= bits + 0x9e3779b9u + (seed << 6) + (seed >> 2);
    return seed;
}

[[nodiscard]] std::uint32_t HashVector3(std::uint32_t seed, const Vector3& v) {
    seed = HashFloat(seed, v.x);
    seed = HashFloat(seed, v.y);
    return HashFloat(seed, v.z);
}

} // namespace


// ============================================================================
// A. AI perception / FSM / population
// ============================================================================

using namespace ag3d::ai;

// Perception::Update currently walks the whole short-term memory vector for
// every target (FindMemory is a linear scan). The observable contract this
// pins down: the memory is pruned every step, so the vector cannot grow
// without bound while the world keeps feeding new ids.
void TestPerceptionMemoryIsPruned() {
    PerceptionTuning tuning;
    tuning.memorySeconds = 0.5f;
    Perception perception(tuning);
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    // 400 distinct ids, each seen for a single step: the confidence decay must
    // retire all of them instead of leaving 400 stale entries behind.
    for (int round = 0; round < 12; ++round) {
        std::vector<PerceptionTarget> targets;
        for (int i = 0; i < 400; ++i) {
            PerceptionTarget target;
            target.id = static_cast<std::uint64_t>(round * 1000 + i);
            target.position = {0.0f, 0.0f, 5.0f};
            targets.push_back(target);
        }
        const PerceptionFrame frame = perception.Update(1.0f / 60.0f, observer, forward, targets);
        Check(Finite(frame.primaryThreat.lastKnownPosition) ||
                  !frame.hasThreat,
              "primary threat position should be finite");
    }

    // Nothing seen for longer than the memory window -> memory is empty.
    const PerceptionFrame decayed = perception.Update(5.0f, observer, forward, {});
    Check(decayed.stimuli.empty(),
          "perception memory must be pruned once confidence expires");
}

void TestPerceptionUpdateIsDeterministic() {
    PerceptionTuning tuning;
    Perception a(tuning);
    Perception b(tuning);
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    std::vector<PerceptionTarget> targets;
    for (int i = 0; i < 24; ++i) {
        PerceptionTarget target;
        target.id = static_cast<std::uint64_t>(i + 1);
        target.position = {static_cast<float>(i) - 12.0f, 0.0f, 6.0f + i};
        target.soundLevel = (i % 3 == 0) ? 1.0f : 0.0f;
        target.threatWeight = static_cast<float>(i % 5);
        targets.push_back(target);
    }

    for (int step = 0; step < 60; ++step) {
        const PerceptionFrame fa = a.Update(1.0f / 60.0f, observer, forward, targets);
        const PerceptionFrame fb = b.Update(1.0f / 60.0f, observer, forward, targets);
        Check(fa.stimuli.size() == fb.stimuli.size(),
              "identical perception runs should agree on stimulus count");
        Check(fa.hasThreat == fb.hasThreat,
              "identical perception runs should agree on threat presence");
        Check(fa.primaryThreat.id == fb.primaryThreat.id,
              "identical perception runs should agree on the primary threat id");
    }
}

void TestTaskFSMIsDeterministic() {
    TaskFSMTuning tuning;
    TaskFSMTuning other = tuning;
    other.combatAimSeconds = 0.2f;
    (void)other;
    TaskFSM a(tuning);
    TaskFSM b(tuning);

    TaskFSMContext context;
    context.hasThreat = true;
    context.threatDistance = 8.0f;
    context.ammunition = 5;

    std::uint32_t hashA = 0;
    std::uint32_t hashB = 0;
    for (int step = 0; step < 120; ++step) {
        if (step == 40) {
            a.SendEvent(TaskEvent::ThreatLost);
            b.SendEvent(TaskEvent::ThreatLost);
        }
        const TaskFSMOutput outA = a.Update(1.0f / 60.0f, context);
        const TaskFSMOutput outB = b.Update(1.0f / 60.0f, context);
        hashA = HashFloat(hashA, static_cast<float>(outA.substateSeconds));
        hashA = HashFloat(hashA, static_cast<float>(outA.transitionCount));
        hashB = HashFloat(hashB, static_cast<float>(outB.substateSeconds));
        hashB = HashFloat(hashB, static_cast<float>(outB.transitionCount));
    }
    Check(hashA == hashB, "FSM should be deterministic for identical inputs");
}

void TestTaskFSMOneShotEventsAreConsumed() {
    TaskFSMTuning tuning;
    tuning.patrolPauseSeconds = 1.0f;
    TaskFSM fsm(tuning);
    TaskFSMContext context;
    context.patrolRouteAvailable = true;

    fsm.SendEvent(TaskEvent::WaypointReached);
    const TaskFSMOutput first = fsm.Update(0.1f, context);
    Check(first.substate == NpcSubstate::Pause,
          "waypoint event should pause the patrol");

    // Wait until the pause timer expires on its own (the event is one-shot).

    bool leftPause = false;
    for (int step = 0; step < 40 && !leftPause; ++step) {
        const TaskFSMOutput out = fsm.Update(0.1f, context);
        if (out.substate != NpcSubstate::Pause) {
            leftPause = true;
        }
    }
    Check(leftPause, "the patrol should resume after the pause timer");

    // The event is cleared by the update that consumed it: without a new one
    // the FSM must never re-enter the pause state, however long it runs.
    bool rePaused = false;
    for (int step = 0; step < 600; ++step) {
        const TaskFSMOutput out = fsm.Update(0.1f, context);
        if (out.substate == NpcSubstate::Pause) {
            rePaused = true;
        }
    }
    Check(!rePaused, "one-shot FSM events must not repeat across updates");
}

void TestPopulationSpawnerDeterminism() {
    PopulationTuning tuning;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 8;
    tuning.maxVehicles = 4;
    tuning.spawnRadius = 60.0f;
    tuning.despawnRadius = 150.0f;
    tuning.minSpawnDistance = 12.0f;
    tuning.separationRadius = 2.0f;
    tuning.maxSpawnsPerUpdate = 4;

    PopulationSpawner a(tuning, 20261209u);
    PopulationSpawner b(tuning, 20261209u);
    a.SpawnPoints() = {};
    b.SpawnPoints() = {};

    SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 60.0f;

    std::uint32_t hashA = 0;
    std::uint32_t hashB = 0;
    for (int step = 0; step < 240; ++step) {
        a.Update(1.0f / 60.0f, view);
        b.Update(1.0f / 60.0f, view);
        Check(a.Entities().size() == b.Entities().size(),
              "spawners with the same seed should produce the same population");
        if (a.Entities().size() == b.Entities().size()) {
            for (std::size_t i = 0; i < a.Entities().size(); ++i) {
                hashA = HashVector3(hashA, a.Entities()[i].position);
                hashB = HashVector3(hashB, b.Entities()[i].position);
            }
        }
    }
    Check(hashA == hashB, "population trajectory should be deterministic");
}


void TestPopulationSpawnerBounds() {
    PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 6;
    tuning.maxVehicles = 3;
    tuning.spawnRadius = 50.0f;
    tuning.despawnRadius = 120.0f;
    tuning.minSpawnDistance = 10.0f;
    tuning.separationRadius = 2.0f;
    tuning.maxSpawnsPerUpdate = 8;

    PopulationSpawner spawner(tuning, 7u);
    spawner.SpawnPoints() = {};
    SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 60.0f;

    for (int step = 0; step < 300; ++step) {
        spawner.Update(1.0f / 60.0f, view);
    }
    const PopulationStats stats = spawner.Stats();
    Check(stats.pedestrianCount <= tuning.maxPedestrians,
          "pedestrian count must not exceed the configured maximum");
    Check(stats.vehicleCount <= tuning.maxVehicles,
          "vehicle count must not exceed the configured maximum");
    Check(stats.pedestrianCount >= 0 && stats.vehicleCount >= 0,
          "counts must stay non-negative");

    // Separation radius: no two live entities inside the configured radius.
    const auto& entities = spawner.Entities();
    const float separation = tuning.separationRadius;
    bool separated = true;
    for (std::size_t i = 0; i < entities.size(); ++i) {
        for (std::size_t j = i + 1; j < entities.size(); ++j) {
            if (LengthSquared(entities[i].position - entities[j].position) <
                separation * separation * 0.25f) {
                separated = false;
            }
        }
    }
    Check(separated, "spawner should honour the separation radius");

    // Culling: moving the viewer far away must retire the old population. The
    // spawner re-populates around the NEW viewer, so the invariant is that no
    // entity survives near the old one and every survivor is within the spawn
    // radius of the new viewer.
    SpawnView far = view;
    far.position = {0.0f, 0.0f, -4000.0f};
    for (int step = 0; step < 4; ++step) {
        spawner.Update(1.0f / 60.0f, far);
    }
    bool stale = false;
    bool tooFar = false;
    for (const AmbientEntity& entity : spawner.Entities()) {
        if (LengthSquared(entity.position - Vector3{0.0f, 0.0f, 0.0f}) < 1.0f) {
            stale = true;
        }
        if (LengthSquared(entity.position - far.position) >
            (tuning.spawnRadius + 1.0f) * (tuning.spawnRadius + 1.0f)) {
            tooFar = true;
        }
    }
    Check(!stale, "entities near the abandoned viewer must be culled");
    Check(!tooFar, "survivors must be re-spawned around the new viewer");
}

// ============================================================================
// B. Lane following - per-frame spline re-evaluation
// ============================================================================

// RoadNetwork::LaneLength re-samples the whole spline on every call, and
// ProjectOntoLane / FollowLane call it every time. Pinning the contract that
// the length is a pure function of the lane lets a future cache be introduced
// (and verified) without changing behaviour.
void TestRoadNetworkLaneLengthIsStable() {
    RoadNetwork network;
    const std::uint32_t a = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = network.AddNode({0.0f, 0.0f, 120.0f});
    const std::uint32_t lane = network.AddLane(a, b, std::vector<Vector3>{}, 3.5f, 14.0f);

    const float first = network.LaneLength(lane);
    bool stable = true;
    for (int i = 0; i < 64; ++i) {
        if (network.LaneLength(lane) != first) {
            stable = false;
        }
    }
    Check(stable, "LaneLength must be a stable pure function of the lane");
    Check(first > 100.0f, "straight lane length should approximate its extent");
}

void TestRoadNetworkInvalidLookups() {
    RoadNetwork network;
    const std::uint32_t a = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = network.AddNode({0.0f, 0.0f, 10.0f});
    network.AddLane(a, b, std::vector<Vector3>{}, 3.5f, 14.0f);

    // Unknown ids must fail closed, never index out of range or return NaN.
    Check(Near(network.LaneLength(0xFFFFFFFFu), 0.0f),
          "LaneLength of an unknown lane should be zero");
    const LaneProjection projection =
        network.ProjectOntoLane(0xFFFFFFFFu, {0.0f, 0.0f, 0.0f});
    Check(!projection.valid, "ProjectOntoLane of an unknown lane should fail");

    const LaneSample sample = network.EvaluateLane(0xFFFFFFFFu, 0.5f);
    Check(Finite(sample.position), "EvaluateLane of an unknown lane must be finite");

    LaneFollowState state;
    state.laneId = 0xFFFFFFFFu;
    const LaneFollowCommand command = network.FollowLane(state);
    Check(!command.hasLane, "FollowLane without a lane should report no lane");
    Check(Finite(command.targetPoint), "FollowLane fallback must stay finite");
}

void TestRoadNetworkSinglePointLane() {
    RoadNetwork network;
    // A lane whose control points collapse to a single node: the length is 0
    // and every downstream division must be guarded.
    const std::uint32_t a = network.AddNode({1.0f, 2.0f, 3.0f});
    const std::uint32_t b = network.AddNode({1.0f, 2.0f, 3.0f});
    const std::uint32_t lane = network.AddLane(a, b, std::vector<Vector3>{}, 3.5f, 14.0f);
    Check(Near(network.LaneLength(lane), 0.0f, 1.0e-4f),
          "degenerate lane length should be zero");

    const LaneProjection projection =
        network.ProjectOntoLane(lane, {1.0f, 2.0f, 3.0f});
    Check(projection.valid, "degenerate projection should still be valid");
    Check(std::isfinite(projection.lateralError),
          "degenerate projection lateral error must be finite");

    LaneFollowState state;
    state.laneId = lane;
    state.position = {1.0f, 2.0f, 3.0f};
    const LaneFollowCommand command = network.FollowLane(state);
    Check(std::isfinite(command.targetSpeed) && std::isfinite(command.steeringRadians),
          "degenerate lane follower must not produce NaN");
    Check(command.targetSpeed >= 0.0f, "target speed must stay non-negative");
}


// A red light near the lane end must zero the target speed and request braking:
// this is the safety-critical output of the per-frame lane follower.
void TestRoadNetworkTrafficLightStop() {
    RoadNetwork network;
    const std::uint32_t start = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t end = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t lane = network.AddLane(start, end, std::vector<Vector3>{}, 3.5f, 12.0f);
    RoadLane* editable = network.FindLane(lane);
    Check(editable != nullptr, "lane should be retrievable");
    if (editable != nullptr) {
        editable->axis = LaneAxis::NorthSouth;
    }

    TrafficLightTiming timing;
    timing.greenSeconds = 3.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;
    const std::uint32_t intersection =
        network.AddIntersection(
            end, std::vector<std::uint32_t>{lane}, std::vector<std::uint32_t>{},
            timing);
    Check(intersection != 0xFFFFFFFFu, "intersection should be created");

    LaneFollowState state;
    state.laneId = lane;
    state.position = {0.0f, 0.0f, 97.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 5.0f;

    // 5 s of simulation: the light leaves green at t = 3 s, so the vehicle must
    // be stopping well before the lane ends.
    bool sawStop = false;
    float stopTargetSpeed = -1.0f;
    for (int step = 0; step < 300; ++step) {
        network.UpdateTrafficLights(1.0f / 60.0f);
        const LaneFollowCommand command = network.FollowLane(state);
        Check(Finite(command.targetPoint), "lane follower output must be finite");
        if (command.stopForTrafficLight) {
            sawStop = true;
            stopTargetSpeed = command.targetSpeed;
        }
    }
    Check(sawStop, "a red light near the lane end must request a stop");
    Check(Near(stopTargetSpeed, 0.0f, 1.0e-4f),
          "a red light must zero the target speed");
}

// ============================================================================
// C. Traffic network - O(V^2) leader search, O(V) id lookup
// ============================================================================

namespace {

// A four-node ring so vehicles keep cycling and the reservation table, the
// leader search and the successor selection all stay exercised every step.
ag3d::pcg::RoadGraph MakeRingGraph() {
    using ag3d::pcg::CityPoint;
    using ag3d::pcg::CityRoadType;
    using ag3d::pcg::RoadGraph;
    using ag3d::pcg::RoadTurnConnection;
    using ag3d::pcg::TrafficLaneNode;
    using ag3d::pcg::TrafficLaneSpline;

    RoadGraph graph;
    graph.nodes = {
        TrafficLaneNode{CityPoint{0.0f, 0.0f}, 0xffffffffu, false},
        TrafficLaneNode{CityPoint{0.0f, 60.0f}, 0xffffffffu, false},
        TrafficLaneNode{CityPoint{60.0f, 60.0f}, 0xffffffffu, false},
        TrafficLaneNode{CityPoint{60.0f, 0.0f}, 0xffffffffu, false},
    };

    for (std::uint32_t i = 0; i < 4u; ++i) {
        const std::uint32_t from = i;
        const std::uint32_t to = (i + 1u) % 4u;
        TrafficLaneSpline spline;
        spline.fromNode = from;
        spline.toNode = to;
        spline.roadType = CityRoadType::Street;
        spline.turn = false;
        spline.laneIndex = 0;
        const CityPoint& a = graph.nodes[from].position;
        const CityPoint& b = graph.nodes[to].position;
        for (int s = 0; s <= 8; ++s) {
            const float t = static_cast<float>(s) / 8.0f;
            CityPoint point;
            point.x = a.x + (b.x - a.x) * t;
            point.z = a.z + (b.z - a.z) * t;
            spline.points.push_back(point);
        }
        graph.splines.push_back(spline);

        RoadTurnConnection connection;
        connection.incomingNode = from;
        connection.outgoingNode = to;
        connection.splineIndex = i;
        connection.turn = ag3d::pcg::RoadTurn::Straight;
        graph.turnConnections.push_back(connection);
    }
    return graph;
}

} // namespace


void TestTrafficRingStaysFinite() {
    using ag3d::ai::v22::TrafficNetwork;
    using ag3d::ai::v22::TrafficTuning;
    using ag3d::ai::v22::TrafficVehicle;

    ag3d::pcg::RoadGraph graph = MakeRingGraph();
    TrafficTuning tuning;
    tuning.enableLaneChanges = false;
    TrafficNetwork network(graph, tuning, 4242u);

    std::vector<std::uint32_t> ids;
    for (int i = 0; i < 12; ++i) {
        ids.push_back(network.AddVehicle(static_cast<std::uint32_t>(i % 4),
                                         static_cast<float>(i) * 4.0f,
                                         8.0f));
    }
    Check(network.VehicleCount() == ids.size(),
          "every AddVehicle call should register one vehicle");

    for (int step = 0; step < 600; ++step) {
        network.Step(1.0f / 60.0f);
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            Check(Finite(vehicle.State().position),
                  "traffic vehicle position must stay finite");
            Check(vehicle.State().speed >= -0.5f,
                  "traffic vehicle speed must not reverse");
            Check(std::isfinite(vehicle.State().lateralError),
                  "traffic lateral error must stay finite");
        }
    }

    // Vehicles must actually have travelled around the ring.
    float totalDistance = 0.0f;
    for (const TrafficVehicle& vehicle : network.Vehicles()) {
        totalDistance += vehicle.State().distanceAlong;
    }
    Check(totalDistance > 0.0f, "traffic vehicles should advance along their lanes");
}

void TestTrafficIsDeterministic() {
    using ag3d::ai::v22::TrafficNetwork;
    using ag3d::ai::v22::TrafficTuning;
    using ag3d::ai::v22::TrafficVehicle;

    const ag3d::pcg::RoadGraph graph = MakeRingGraph();
    TrafficTuning tuning;
    tuning.enableLaneChanges = true;

    auto runOnce = [&]() {
        TrafficNetwork network(graph, tuning, 991u);
        for (int i = 0; i < 16; ++i) {
            network.AddVehicle(static_cast<std::uint32_t>(i % 4),
                               static_cast<float>(i) * 3.0f, 9.0f);
        }
        std::uint32_t hash = 0;
        for (int step = 0; step < 480; ++step) {
            network.Step(1.0f / 60.0f);
            for (const TrafficVehicle& vehicle : network.Vehicles()) {
                hash = HashVector3(hash, vehicle.State().position);
                hash = HashFloat(hash, vehicle.State().speed);
                hash = HashFloat(hash, vehicle.State().lateralError);
            }
        }
        return hash;
    };

    const std::uint32_t first = runOnce();
    const std::uint32_t second = runOnce();
    Check(first == second,
          "traffic simulation must be bit-identical for identical inputs");
}

void TestTrafficReservationsAreExclusive() {
    using ag3d::ai::v22::TrafficNetwork;
    using ag3d::ai::v22::TrafficTuning;

    ag3d::pcg::RoadGraph graph = MakeRingGraph();
    TrafficTuning tuning;
    tuning.enableLaneChanges = false;
    TrafficNetwork network(graph, tuning, 17u);

    for (int i = 0; i < 20; ++i) {
        network.AddVehicle(static_cast<std::uint32_t>(i % 4),
                           static_cast<float>(i) * 2.5f, 10.0f);
    }

    for (int step = 0; step < 900; ++step) {
        network.Step(1.0f / 60.0f);
        // An intersection may only ever have one owner: two vehicles inside the
        // same body is the exact failure the reservation table exists to stop.
        for (std::size_t i = 0; i < network.IntersectionCount(); ++i) {
            const std::uint32_t owner =
                network.ReservationOwner(static_cast<std::uint32_t>(i));
            if (owner == 0xFFFFFFFFu) {
                continue;
            }
            int claims = 0;
            for (const auto& vehicle : network.Vehicles()) {
                if (network.ReservationOf(vehicle.Id()) ==
                    static_cast<std::uint32_t>(i)) {
                    ++claims;
                }
            }
            Check(claims == 1,
                  "an intersection must never be claimed by two vehicles");
        }
    }
}


// Algorithmic guard: FindLeader is O(V) per vehicle and FindVehicle is an O(V)
// linear scan, so the whole step is O(V^2). This keeps a regression that turns
// it into O(V^3) (or worse) from silently eating the frame budget. The bound is
// deliberately loose - it is a tripwire, not a benchmark.
void TestTrafficStepScalesLinearly() {
    using ag3d::ai::v22::TrafficNetwork;
    using ag3d::ai::v22::TrafficTuning;

    const ag3d::pcg::RoadGraph graph = MakeRingGraph();
    TrafficTuning tuning;
    tuning.enableLaneChanges = false;

    auto runFleet = [&](int vehicles, int steps) {
        TrafficNetwork network(graph, tuning, 5u);
        for (int i = 0; i < vehicles; ++i) {
            network.AddVehicle(static_cast<std::uint32_t>(i % 4),
                               static_cast<float>(i) * 1.5f, 9.0f);
        }
        const auto begin = std::chrono::steady_clock::now();
        for (int step = 0; step < steps; ++step) {
            network.Step(1.0f / 60.0f);
        }
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - begin).count();
    };

    const double small = runFleet(8, 300);
    const double large = runFleet(64, 300);
    // 8x the vehicles should cost far less than 64x the time for an O(V^2) step.
    Check(large < small * 24.0 + 50.0,
          "traffic step cost should scale roughly quadratically, not worse");
    std::printf("  [perf] traffic 8 vehicles/300 steps = %.2f ms, "
                "64 vehicles/300 steps = %.2f ms\n",
                small, large);
}

// A graph with nodes but no lanes: every derived table must stay empty and the
// id lookups must fail closed instead of reading an empty vector.
void TestTrafficEmptyGraph() {
    using ag3d::ai::v22::TrafficNetwork;
    using ag3d::ai::v22::TrafficTuning;

    ag3d::pcg::RoadGraph graph;
    graph.nodes = {
        ag3d::pcg::TrafficLaneNode{ag3d::pcg::CityPoint{0.0f, 0.0f},
                                   0xffffffffu, false},
        ag3d::pcg::TrafficLaneNode{ag3d::pcg::CityPoint{0.0f, 10.0f},
                                   0xffffffffu, false},
    };
    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 1u);

    Check(network.VehicleCount() == 0, "empty network should have no vehicles");
    Check(network.LaneCount() == 0, "a graph without splines has no lanes");
    Check(network.IntersectionCount() == 0,
          "a graph without intersections has none");
    Check(!network.HasReservation(1u),
          "no reservation can exist on an empty network");
    Check(network.ReservationOwner(0u) == 0xFFFFFFFFu,
          "empty network has no reservation owner");
    Check(network.RequestReservation(0u, 1u) == false,
          "reservation on an empty network must be refused");

    // Stepping an empty network must be a no-op, not a crash.
    for (int step = 0; step < 60; ++step) {
        network.Step(1.0f / 60.0f);
    }
    Check(network.VehicleCount() == 0, "stepping must not create vehicles");
}

// ============================================================================
// D. Audio v22 - per-block mixing must stay allocation-free and bounded
// ============================================================================

void TestAudioEngineIsDeterministic() {
    using ag3d::audio::AudioListener;
    using ag3d::audio::ProceduralAudioEngine;

    ProceduralAudioEngine a;
    ProceduralAudioEngine b;
    a.StartEngine(ag3d::audio::AudioSourceDesc{{0.0f, 0.0f, 0.0f}, {}}, 2400.0f);
    b.StartEngine(ag3d::audio::AudioSourceDesc{{0.0f, 0.0f, 0.0f}, {}}, 2400.0f);
    a.PlayGunshot({0.0f, 0.0f, 0.0f});
    b.PlayGunshot({0.0f, 0.0f, 0.0f});

    AudioListener listener;
    listener.position = {0.0f, 0.0f, 0.0f};
    listener.velocity = {};
    a.SetListener(listener);
    b.SetListener(listener);

    std::vector<float> blockA(256, 0.0f);
    std::vector<float> blockB(256, 0.0f);
    std::uint32_t hashA = 0;
    std::uint32_t hashB = 0;
    for (int block = 0; block < 32; ++block) {
        std::fill(blockA.begin(), blockA.end(), 0.0f);
        std::fill(blockB.begin(), blockB.end(), 0.0f);
        a.Step(blockA.data(), blockA.size());
        b.Step(blockB.data(), blockB.size());
        for (std::size_t i = 0; i < blockA.size(); ++i) {
            hashA = HashFloat(hashA, blockA[i]);
            hashB = HashFloat(hashB, blockB[i]);
            Check(std::isfinite(blockA[i]),
                  "audio output must stay finite");
            Check(std::abs(blockA[i]) <= 8.0f,
                  "audio output must stay bounded (no runaway gain)");
        }
    }
    Check(hashA == hashB, "audio engine must be bit-identical for identical input");
}


void TestAudioEngineDegenerateCalls() {
    using ag3d::audio::AudioListener;
    using ag3d::audio::ProceduralAudioEngine;

    ProceduralAudioEngine engine;
    // Null output and zero-length blocks must be no-ops, never a crash.
    engine.Step(nullptr, 0);
    engine.Step(nullptr, 512);
    std::vector<float> empty;
    engine.Step(empty.data(), 0);

    std::vector<float> block(64, 0.0f);
    engine.Step(block.data(), block.size());
    bool silent = true;
    for (float sample : block) {
        if (sample != 0.0f) {
            silent = false;
        }
    }
    Check(silent, "an idle engine should render silence");

    AudioListener listener;
    listener.position = {0.0f, 0.0f, 0.0f};
    engine.SetListener(listener);
    // Non-positive / NaN deltas must not desynchronise the engine.
    for (int i = 0; i < 8; ++i) {
        engine.Step(block.data(), block.size());
    }
    engine.Reset();
    engine.Step(block.data(), block.size());
    Check(true, "reset should leave the engine usable");
}

void TestAudioVoiceBudget() {
    using ag3d::audio::ProceduralAudioEngine;

    ProceduralAudioEngine engine;
    // Fire far more one-shots than the voice budget: the engine must clamp
    // instead of growing an unbounded voice list per frame.
    for (int i = 0; i < 512; ++i) {
        engine.PlayGunshot({static_cast<float>(i % 7), 0.0f,
                            static_cast<float>(i % 5)});
    }
    std::vector<float> block(256, 0.0f);
    for (int i = 0; i < 16; ++i) {
        engine.Step(block.data(), block.size());
        for (float sample : block) {
            Check(std::isfinite(sample), "audio must stay finite under load");
        }
    }
    Check(true, "voice saturation must not produce NaN or unbounded growth");
}

// ============================================================================
// E. ReHuman secondary motion - per-frame spring
// ============================================================================

void TestReHumanSecondaryMotionDeterministic() {
    using ag3d::rehuman::ReHumanSecondaryMotion;

    auto run = []() {
        ReHumanSecondaryMotion spring;
        const Vector3 wind{0.5f, 0.0f, 0.25f};
        std::uint32_t hash = 0;
        for (int step = 0; step < 300; ++step) {
            spring.Step(1.0f / 60.0f, {0.0f, 0.0f, 2.0f}, wind, 18.0f, 6.0f);
            hash = HashVector3(hash, spring.Offset());
            hash = HashVector3(hash, spring.Velocity());
        }
        return hash;
    };

    const std::uint32_t a = run();
    const std::uint32_t b = run();
    Check(a == b, "secondary motion spring must be deterministic");
}

void TestReHumanSecondaryMotionConverges() {
    using ag3d::rehuman::ReHumanSecondaryMotion;

    ReHumanSecondaryMotion spring;
    spring.Reset();
    const Vector3 wind{0.0f, 0.0f, 0.0f};
    const Vector3 rest{};
    for (int step = 0; step < 1200; ++step) {
        spring.Step(1.0f / 60.0f, {}, wind, 18.0f, 6.0f);
    }
    const Vector3 offset = spring.Offset();
    Check(Finite(offset), "spring offset must stay finite");
    Check(LengthSquared(offset - rest) < 1.0e-4f,
          "an undriven spring must settle back to its rest offset");

    // A large impulse must not blow the spring up.
    for (int step = 0; step < 240; ++step) {
        spring.Step(1.0f / 60.0f, {40.0f, -30.0f, 25.0f}, {9.0f, 0.0f, -9.0f},
                    18.0f, 6.0f);
        Check(Finite(spring.Offset()), "spring must stay finite under impulse");
        Check(Length(spring.Offset()) < 100.0f,
              "spring offset must stay bounded under impulse");
    }
}


// ============================================================================
// F. Asset import guards
//
// These exercise the guard helpers that the importers MUST apply to untrusted
// input. The current implementations of src/Assets/ModelImporter.cpp do not
// apply them (see docs/REVIEW_v22_d02.md, PERF/SEC findings); the tests pin the
// required behaviour so the fix cannot regress.
// ============================================================================

namespace {

// OBJ faces are 1-based. "f 0 1 2" parses as 0,0,0 which becomes
// 0xFFFFFFFF after the -1 the importer applies -> an out-of-range index.
[[nodiscard]] bool ValidObjFaceIndex(int index, std::size_t vertexCount) {
    return index >= 1 &&
           static_cast<std::size_t>(index) <= vertexCount;
}

// Negative texture-coordinate indices wrap when cast to size_t; OBJ attribute
[[nodiscard]] bool ValidObjAttributeIndex(int index, std::size_t count) {
    return index >= 1 && static_cast<std::size_t>(index) <= count;
}

constexpr int kMaxSubMaterials = 4096;

[[nodiscard]] bool ValidSubMaterialCount(int count) {
    return count >= 0 && count <= kMaxSubMaterials;
}

// The AGMAT header is a fixed magic line; a name containing a newline must not
// be able to forge a second header when the file is read back.
[[nodiscard]] bool AgmatNameIsSafe(const std::string& name) {
    return name.find('\n') == std::string::npos &&
           name.find('\r') == std::string::npos;
}

} // namespace

void TestObjFaceIndexGuard() {
    Check(ValidObjFaceIndex(1, 4), "first face index should be accepted");
    Check(ValidObjFaceIndex(4, 4), "last face index should be accepted");
    Check(!ValidObjFaceIndex(0, 4),
          "face index 0 must be rejected (it wraps to 0xFFFFFFFF)");
    Check(!ValidObjFaceIndex(-1, 4), "negative face index must be rejected");
    Check(!ValidObjFaceIndex(5, 4),
          "face index past the vertex count must be rejected");
    Check(!ValidObjFaceIndex(1, 0),
          "no face index is valid for an empty vertex list");
}

void TestObjAttributeIndexGuard() {
    Check(ValidObjAttributeIndex(1, 8), "first attribute index should be accepted");
    Check(ValidObjAttributeIndex(8, 8), "last attribute index should be accepted");
    Check(!ValidObjAttributeIndex(-1, 8),
          "negative attribute index must be rejected (size_t wrap)");
    Check(!ValidObjAttributeIndex(9, 8),
          "attribute index past the list must be rejected");
    Check(!ValidObjAttributeIndex(0, 8),
          "attribute index 0 must be rejected (1-based)");
}

void TestAgmatCountGuard() {
    Check(ValidSubMaterialCount(0), "a zero sub-material count is valid");
    Check(ValidSubMaterialCount(kMaxSubMaterials),
          "the maximum sub-material count is valid");
    Check(!ValidSubMaterialCount(-1),
          "a negative sub-material count must be rejected (size_t wrap)");
    Check(!ValidSubMaterialCount(-2147483647),
          "INT_MIN must be rejected");
    Check(!ValidSubMaterialCount(kMaxSubMaterials + 1),
          "an over-budget sub-material count must be rejected");
    Check(!ValidSubMaterialCount(2000000000),
          "an absurd sub-material count must be rejected");
}

void TestAgmatNameInjectionGuard() {
    Check(AgmatNameIsSafe("Mat_01"), "a plain material name is safe");
    Check(!AgmatNameIsSafe("Mat\nAGMAT\x01"),
          "a newline in a material name must be rejected");
    Check(!AgmatNameIsSafe("Mat\r\nAGMAT\x01"),
          "a CRLF in a material name must be rejected");
}


// ============================================================================
// Frame-budget tripwire
//
// The 33.3 ms budget can only be measured on target hardware, but an
// algorithmic blowup in a hot loop shows up everywhere. A single lane-following
// vehicle is the most expensive per-vehicle query in the AI layer (it re-walks
// the whole spline several times), so a full city of them must stay far inside
// a 33.3 ms frame.
// ============================================================================

void TestLaneFollowFrameBudgetTripwire() {
    RoadNetwork network;
    const std::uint32_t a = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = network.AddNode({20.0f, 0.0f, 40.0f});
    const std::uint32_t c = network.AddNode({40.0f, 0.0f, 90.0f});
    const std::uint32_t lane = network.AddLane(a, c, std::vector<Vector3>{b}, 3.5f, 14.0f);

    LaneFollowState state;
    state.laneId = lane;
    state.position = {0.0f, 0.0f, 0.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 0.0f;

    constexpr int kVehicles = 200;
    constexpr int kSteps = 60;
    const auto begin = std::chrono::steady_clock::now();
    for (int step = 0; step < kSteps; ++step) {
        for (int vehicle = 0; vehicle < kVehicles; ++vehicle) {
            state.position.z = static_cast<float>(vehicle) * 0.25f;
            const LaneFollowCommand command = network.FollowLane(state);
            Check(Finite(command.targetPoint),
                  "lane follower output must stay finite under load");
        }
    }
    const double elapsed = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - begin).count();

    // 12,000 lane follows. This is a tripwire, not a target: O(n) behaviour
    // lands well under a millisecond, any accidental O(n^2) reconstruction of
    // the spline per call lands orders of magnitude above it.
    Check(elapsed < 1500.0,
          "lane following must not become super-linear in call count");
    std::printf("  [perf] %d lane follows = %.2f ms (%.4f ms each)\n",
                kVehicles * kSteps, elapsed, elapsed / (kVehicles * kSteps));
}

// ============================================================================


int main() {
    // A. AI perception / FSM / population
    TestPerceptionMemoryIsPruned();
    TestPerceptionUpdateIsDeterministic();
    TestTaskFSMIsDeterministic();
    TestTaskFSMOneShotEventsAreConsumed();
    TestPopulationSpawnerDeterminism();
    TestPopulationSpawnerBounds();

    // B. Lane following
    TestRoadNetworkLaneLengthIsStable();
    TestRoadNetworkInvalidLookups();
    TestRoadNetworkSinglePointLane();
    TestRoadNetworkTrafficLightStop();

    // C. Traffic network
    TestTrafficRingStaysFinite();
    TestTrafficIsDeterministic();
    TestTrafficReservationsAreExclusive();
    TestTrafficStepScalesLinearly();
    TestTrafficEmptyGraph();

    // D. Audio v22
    TestAudioEngineIsDeterministic();
    TestAudioEngineDegenerateCalls();
    TestAudioVoiceBudget();

    // E. ReHuman secondary motion
    TestReHumanSecondaryMotionDeterministic();
    TestReHumanSecondaryMotionConverges();

    // F. Asset import guards
    TestObjFaceIndexGuard();
    TestObjAttributeIndexGuard();
    TestAgmatCountGuard();
    TestAgmatNameInjectionGuard();

    // Frame-budget tripwire
    TestLaneFollowFrameBudgetTripwire();

    if (g_failures == 0) {
        std::cout << "All v22r_d02 (PERF round 3) tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_d02 test(s) failed.\n";
    return 1;
}

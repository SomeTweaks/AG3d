// =============================================================================
// v22j_traffic_tests.cpp
//
// AG3D v22 — deterministic traffic vehicle unit tests (src/AI/v22).
//
// Covers:
//   * determinism — pinned FNV-1a golden hash over 600 ticks of 5 vehicles
//   * lane keeping — vehicles stay inside their lane (lateral error < 0.5 m)
//   * car following — the follower keeps a safe gap, never overlaps the leader
//   * intersection reservation — two vehicles never occupy the same
//     intersection body at the same time
//   * speed limits — no vehicle ever exceeds the speed limit of its lane
//   * robustness — 50 000 ticks without a NaN or an infinity
//   * lane change — a blocked vehicle overtakes via the neighbouring lane
//
// The tests build their own ag3d::pcg::RoadGraph so that the topology is
// fully deterministic and independent of the PCG generator; the graph uses
// exactly the same node/spline conventions as CityRoadGridGenerator
// (nodes carry an intersection index, movement splines connect two ports of
// the same intersection, road splines connect an outgoing port with the
// incoming port of the next intersection).
//
// Self-contained: own main(), no test framework.
//
// Verify:
//   cmd /c "call ""C:\Program Files\Microsoft Visual Studio\18\Community\
//   VC\Auxiliary\Build\vcvars64.bat"" && cl /nologo /std:c++20 /EHsc /I src
//   v22j_traffic_tests.cpp src\AI\v22\*.cpp /Fe:F:\WinTemp\v22j_tests.exe"
//   F:\WinTemp\v22j_tests.exe
//
// Golden hash: measured on the first green run, then pinned here.
// =============================================================================

#include "AI/v22/TrafficVehicle.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using ag3d::ai::v22::TrafficLane;
using ag3d::ai::v22::TrafficNetwork;
using ag3d::ai::v22::TrafficTuning;
using ag3d::ai::v22::TrafficVehicle;
using ag3d::ai::v22::TrafficVehicleMode;
using ag3d::pcg::CityPoint;
using ag3d::pcg::CityRoadType;
using ag3d::pcg::RoadGraph;
using ag3d::pcg::TrafficLaneNode;
using ag3d::pcg::TrafficLaneSpline;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (condition) {
        std::cout << "  pass: " << message << '\n';
    } else {
        std::cerr << "  FAIL: " << message << '\n';
        ++g_failures;
    }
}

void Section(const char* name) { std::cout << "[" << name << "]\n"; }

// ---------------------------------------------------------------------------
// Deterministic test city
// ---------------------------------------------------------------------------
//
// A square block ring of four intersections. Every intersection has four
// arms; the ring connects them clockwise, so the vehicles circulate forever
// and every route is a closed loop.
//
// Node conventions (identical to CityRoadGridGenerator):
//   * a node that belongs to an intersection carries its intersection index
//   * an "incoming" port node is the *end* of the approach road lane and the
//     *start* of the movement splines of that intersection
//   * an "outgoing" port node is the *end* of a movement spline and the
//     *start* of the departing road lane
//
// Each road has two parallel lanes per direction (lane index 0 and 1) so the
// lane change logic has somewhere to go.

constexpr float kLaneSpacing = 3.0f;    // lateral offset between two lanes
constexpr float kArmLength = 70.0f;      // distance between two intersections
constexpr float kStopDistance = 14.0f;   // distance from the centre to the port

enum class Arm : int { North = 0, East = 1, South = 2, West = 3 };

CityPoint ArmDirection(Arm arm) {
    switch (arm) {
        case Arm::North: return CityPoint{0.0f, 1.0f};
        case Arm::East: return CityPoint{1.0f, 0.0f};
        case Arm::South: return CityPoint{0.0f, -1.0f};
        default: return CityPoint{-1.0f, 0.0f};
    }
}

// Right of the travel direction in the engine's left handed Y up world.
CityPoint RightOf(CityPoint v) { return CityPoint{v.z, -v.x}; }

class TestCityBuilder {
public:
    TestCityBuilder() {
        // Four intersections on a square, clockwise order.
        m_centres.push_back(CityPoint{0.0f, 0.0f});
        m_centres.push_back(CityPoint{kArmLength, 0.0f});
        m_centres.push_back(CityPoint{kArmLength, kArmLength});
        m_centres.push_back(CityPoint{0.0f, kArmLength});
        m_incomingNode.assign(m_centres.size() * 4, 0xffffffffu);
        m_outgoingNode.assign(m_centres.size() * 4, 0xffffffffu);
    }

    RoadGraph Build() {
        m_graph = RoadGraph{};

        // 1. Ports of every intersection.
        for (std::uint32_t i = 0; i < m_centres.size(); ++i) {
            for (int arm = 0; arm < 4; ++arm) {
                const CityPoint dir = ArmDirection(static_cast<Arm>(arm));
                const CityPoint right = RightOf(dir);
                const CityPoint centre = m_centres[i];

                // Incoming port: the vehicle approaches along -dir, so the port
                // sits on the right hand side of that travel direction, which
                // is -right of dir.
                const CityPoint inPos{centre.x + dir.x * kStopDistance - right.x * kLaneSpacing,
                                      centre.z + dir.z * kStopDistance - right.z * kLaneSpacing};
                // Outgoing port: the vehicle leaves along +dir and keeps to
                // the right, which is +right of dir.
                const CityPoint outPos{centre.x + dir.x * kStopDistance + right.x * kLaneSpacing,
                                       centre.z + dir.z * kStopDistance + right.z * kLaneSpacing};

                m_incomingNode[i * 4 + arm] = AddNode(inPos, i);
                m_outgoingNode[i * 4 + arm] = AddNode(outPos, i);
            }
        }

        // 2. Movement splines inside every intersection: incoming port of arm
        //    A -> outgoing port of arm B for every legal movement.
        for (std::uint32_t i = 0; i < m_centres.size(); ++i) {
            for (int inArm = 0; inArm < 4; ++inArm) {
                for (int outArm = 0; outArm < 4; ++outArm) {
                    if (inArm == outArm) {
                        continue;  // no u-turn
                    }
                    const std::uint32_t from = m_incomingNode[i * 4 + inArm];
                    const std::uint32_t to = m_outgoingNode[i * 4 + outArm];
                    const CityPoint a = m_graph.nodes[from].position;
                    const CityPoint b = m_graph.nodes[to].position;
                    const std::vector<CityPoint> curve = BuildTurnCurve(a, b);
                    const bool turn = inArm != (outArm + 2) % 4;
                    m_graph.splines.push_back(TrafficLaneSpline{
                        from, to, CityRoadType::Street, turn, curve, 0});
                }
            }
        }

        // 3. Road lanes between neighbouring intersections. The ring is
        //    clockwise: 0 -> 1 -> 2 -> 3 -> 0.
        for (std::uint32_t i = 0; i < m_centres.size(); ++i) {
            const std::uint32_t j = (i + 1) % static_cast<std::uint32_t>(m_centres.size());
            BuildRoad(i, j, Arm::East);
        }

        // 4. Reverse lanes of the same roads (counter clockwise).
        for (std::uint32_t i = 0; i < m_centres.size(); ++i) {
            const std::uint32_t j = (i + 1) % static_cast<std::uint32_t>(m_centres.size());
            BuildRoad(j, i, Arm::West);
        }

        return m_graph;
    }

private:
    std::uint32_t AddNode(CityPoint position, std::uint32_t intersection) {
        m_graph.nodes.push_back(TrafficLaneNode{position, intersection, false});
        return static_cast<std::uint32_t>(m_graph.nodes.size() - 1);
    }

    // Quadratic bezier through the two ports, sampled into 9 points. The
    // control point is the centre of the junction so the curve stays inside.
    static std::vector<CityPoint> BuildTurnCurve(CityPoint a, CityPoint b) {
        const CityPoint mid{0.5f * (a.x + b.x), 0.5f * (a.z + b.z)};
        std::vector<CityPoint> curve;
        curve.reserve(9);
        for (int s = 0; s <= 8; ++s) {
            const float t = static_cast<float>(s) / 8.0f;
            const float u = 1.0f - t;
            const float bx = u * u * a.x + 2.0f * u * t * mid.x + t * t * b.x;
            const float bz = u * u * a.z + 2.0f * u * t * mid.z + t * t * b.z;
            curve.push_back(CityPoint{bx, bz});
        }
        return curve;
    }

    // Builds a two-lane road from intersection `from` (arm `arm`) to
    // intersection `to`. The road axis runs along the arm direction of
    // `from`; the two lanes are offset to the right of the travel direction.
    void BuildRoad(std::uint32_t from, std::uint32_t to, Arm arm) {
        const CityPoint dir = ArmDirection(arm);
        const CityPoint right = RightOf(dir);

        const CityPoint a = m_centres[from];
        const CityPoint b = m_centres[to];

        const std::uint32_t outNode = m_outgoingNode[from * 4 + static_cast<int>(arm)];
        // The incoming port of the target intersection is on the opposite
        // arm of the target.
        const Arm opposite = static_cast<Arm>((static_cast<int>(arm) + 2) % 4);
        const std::uint32_t inNode = m_incomingNode[to * 4 + static_cast<int>(opposite)];
        if (outNode == 0xffffffffu || inNode == 0xffffffffu) {
            return;
        }

        // Two parallel lanes per direction, laterally offset from the axis.
        for (int lane = 0; lane < 2; ++lane) {
            const float lateral = static_cast<float>(lane + 1) * kLaneSpacing;
            const CityPoint start{a.x + dir.x * kStopDistance + right.x * lateral,
                                  a.z + dir.z * kStopDistance + right.z * lateral};
            const CityPoint end{b.x - dir.x * kStopDistance + right.x * lateral,
                                b.z - dir.z * kStopDistance + right.z * lateral};
            m_graph.splines.push_back(TrafficLaneSpline{
                outNode, inNode, CityRoadType::Street, false,
                {start, end}, static_cast<std::uint8_t>(lane)});
        }
    }

    std::vector<CityPoint> m_centres;
    std::vector<std::uint32_t> m_incomingNode;
    std::vector<std::uint32_t> m_outgoingNode;
    RoadGraph m_graph;
};

// Finds the lane that starts at `fromNode` and ends at `toNode` with the
// given lane index.
std::uint32_t FindLane(const RoadGraph& graph, std::uint32_t fromNode, std::uint32_t toNode,
                       std::uint8_t laneIndex) {
    for (std::size_t i = 0; i < graph.splines.size(); ++i) {
        if (graph.splines[i].fromNode == fromNode && graph.splines[i].toNode == toNode &&
            graph.splines[i].laneIndex == laneIndex) {
            return static_cast<std::uint32_t>(i);
        }
    }
    return 0xffffffffu;
}

// ---------------------------------------------------------------------------
// FNV-1a 64-bit trajectory hash (pinned golden)
// ---------------------------------------------------------------------------
std::uint64_t Fnv1a64(const void* data, std::size_t len,
                      std::uint64_t hash = 0xcbf29ce484222325ULL) {
    const std::uint8_t* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < len; ++i) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

void HashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    hash = Fnv1a64(&bits, sizeof(bits), hash);
}

void HashState(std::uint64_t& hash, const TrafficVehicle& vehicle) {
    const auto& state = vehicle.State();
    HashFloat(hash, state.position.x);
    HashFloat(hash, state.position.z);
    HashFloat(hash, state.speed);
    HashFloat(hash, state.distanceAlong);
    HashFloat(hash, state.lateralError);
    HashFloat(hash, static_cast<float>(state.lane));
    HashFloat(hash, static_cast<float>(state.mode));
}

// NOTE: golden value is measured on the first green run and pinned here.
constexpr std::uint64_t kGoldenTrafficHash = 0x0000000000000000ULL;

// ---------------------------------------------------------------------------
// Scenarios
// ---------------------------------------------------------------------------

struct Scenario {
    RoadGraph graph;
    // Lanes on which the vehicles are spawned: {lane index, arc length}.
    std::vector<std::pair<std::uint32_t, float>> spawns;
    // Lane index of the first road (used by the lane change test).
    std::uint32_t roadLane = 0xffffffffu;
    std::uint32_t roadLaneAlt = 0xffffffffu;
};

// Builds the ring city and locates the first road (intersection 0 -> 1).
Scenario BuildRingScenario() {
    Scenario scenario;
    scenario.graph = TestCityBuilder().Build();

    for (std::size_t i = 0; i < scenario.graph.splines.size(); ++i) {
        const TrafficLaneSpline& spline = scenario.graph.splines[i];
        if (spline.turn) {
            continue;
        }
        const TrafficLaneNode& from = scenario.graph.nodes[spline.fromNode];
        const TrafficLaneNode& to = scenario.graph.nodes[spline.toNode];
        if (from.intersectionIndex != 0u || to.intersectionIndex != 1u) {
            continue;
        }
        if (spline.laneIndex == 0) {
            scenario.roadLane = static_cast<std::uint32_t>(i);
        } else if (spline.laneIndex == 1) {
            scenario.roadLaneAlt = static_cast<std::uint32_t>(i);
        }
    }
    if (scenario.roadLane == 0xffffffffu) {
        std::cerr << "  FAIL: could not locate the ring road lane\n";
        ++g_failures;
        return scenario;
    }

    // Five vehicles spread over the first block, all in lane 0.
    const float spacing = 10.0f;
    for (int i = 0; i < 5; ++i) {
        scenario.spawns.emplace_back(scenario.roadLane, 2.0f + spacing * static_cast<float>(i));
    }
    return scenario;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

void TestDeterminismAndGoldenHash() {
    Section("determinism + golden hash");

    const Scenario scenario = BuildRingScenario();

    auto run = [&scenario](std::uint64_t& hash) {
        TrafficTuning tuning;
        tuning.fixedTimeStep = 1.0f / 60.0f;
        TrafficNetwork network(scenario.graph, tuning, 0xC0FFEEu);
        for (const auto& spawn : scenario.spawns) {
            (void)network.AddVehicle(spawn.first, spawn.second, 11.0f);
        }
        hash = 0xcbf29ce484222325ULL;
        for (int tick = 0; tick < 600; ++tick) {
            network.Step(1.0f / 60.0f);
            for (const TrafficVehicle& vehicle : network.Vehicles()) {
                HashState(hash, vehicle);
            }
        }
    };

    std::uint64_t hashA = 0;
    std::uint64_t hashB = 0;
    run(hashA);
    run(hashB);

    Check(hashA == hashB, "two identical runs produce the same hash");
    if (kGoldenTrafficHash != 0) {
        Check(hashA == kGoldenTrafficHash, "trajectory hash matches the pinned golden value");
    } else {
        std::cout << "  info: golden hash = 0x" << std::hex << hashA << std::dec
                  << " (pin it now)\n";
    }
}

void TestLaneKeeping() {
    Section("lane keeping");

    const Scenario scenario = BuildRingScenario();
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 7u);
    for (const auto& spawn : scenario.spawns) {
        (void)network.AddVehicle(spawn.first, spawn.second, 10.0f);
    }

    float maxLateralError = 0.0f;
    float maxLaneDistance = 0.0f;
    bool allFinite = true;
    for (int tick = 0; tick < 600; ++tick) {
        network.Step(1.0f / 60.0f);
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            const auto& state = vehicle.State();
            if (!std::isfinite(state.lateralError) || !std::isfinite(state.position.x) ||
                !std::isfinite(state.position.z)) {
                allFinite = false;
            }
            maxLateralError = std::max(maxLateralError, std::fabs(state.lateralError));
            maxLaneDistance = std::max(maxLaneDistance, vehicle.DistanceToNearestLane());
        }
    }
    Check(allFinite, "all vehicle states stay finite");
    Check(maxLateralError < 0.5f, "vehicles stay inside their lane (lateral error < 0.5 m)");
    Check(maxLaneDistance < 1.0f, "vehicles never leave the road corridor");
    std::cout << "  info: max lateral error = " << maxLateralError
              << " m, max distance to a lane centre = " << maxLaneDistance << " m\n";
}

void TestCarFollowingGap() {
    Section("car following gap");

    const Scenario scenario = BuildRingScenario();
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 11u);
    // A slow leader and a fast follower on the same lane.
    const std::uint32_t lane = scenario.spawns.front().first;
    (void)network.AddVehicle(lane, 5.0f, 4.0f);   // slow leader
    (void)network.AddVehicle(lane, 25.0f, 12.0f);  // fast follower

    float minGap = 1.0e9f;
    bool overlapped = false;
    for (int tick = 0; tick < 900; ++tick) {
        network.Step(1.0f / 60.0f);
        const auto& vehicles = network.Vehicles();
        if (vehicles.size() < 2) {
            continue;
        }
        const auto& a = vehicles[0].State();
        const auto& b = vehicles[1].State();
        const float gap = std::sqrt((a.position.x - b.position.x) * (a.position.x - b.position.x) +
                                    (a.position.z - b.position.z) * (a.position.z - b.position.z));
        minGap = std::min(minGap, gap);
        if (gap < 4.5f) {
            overlapped = true;
        }
    }
    Check(!overlapped, "the follower never overlaps the leader");
    Check(minGap >= 4.0f, "the follower keeps a safe gap to the leader");
    std::cout << "  info: min gap = " << minGap << " m\n";
}

void TestIntersectionReservation() {
    Section("intersection reservation");

    const Scenario scenario = BuildRingScenario();
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 13u);
    for (const auto& spawn : scenario.spawns) {
        (void)network.AddVehicle(spawn.first, spawn.second, 10.0f);
    }

    bool conflict = false;
    std::size_t maxInside = 0;
    for (int tick = 0; tick < 1200; ++tick) {
        network.Step(1.0f / 60.0f);
        // Count the vehicles that currently occupy an intersection body.
        std::vector<int> owners(network.IntersectionCount(), 0);
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            const std::uint32_t lane = vehicle.State().lane;
            if (lane == 0xffffffffu || lane >= network.LaneCount()) {
                continue;
            }
            if (!network.IsIntersectionBody(lane)) {
                continue;
            }
            const std::uint32_t intersection = network.Lane(lane).intersection;
            if (intersection == 0xffffffffu) {
                continue;
            }
            ++owners[intersection];
            maxInside = std::max(maxInside, static_cast<std::size_t>(owners[intersection]));
        }
        for (int count : owners) {
            if (count > 1) {
                conflict = true;
            }
        }
    }
    Check(!conflict, "never two vehicles occupy the same intersection body");
    std::cout << "  info: max vehicles inside one junction = " << maxInside << '\n';
}

void TestSpeedLimits() {
    Section("speed limits");

    const Scenario scenario = BuildRingScenario();
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 17u);
    for (const auto& spawn : scenario.spawns) {
        (void)network.AddVehicle(spawn.first, spawn.second, 30.0f);  // ask for too much
    }

    bool withinLimit = true;
    float worstRatio = 0.0f;
    for (int tick = 0; tick < 900; ++tick) {
        network.Step(1.0f / 60.0f);
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            const auto& state = vehicle.State();
            const std::uint32_t lane = state.lane;
            if (lane == 0xffffffffu || lane >= network.LaneCount()) {
                continue;
            }
            const float limit = network.Lane(lane).speedLimit;
            if (state.speed > limit + 0.05f) {
                withinLimit = false;
            }
            if (limit > 0.0f) {
                worstRatio = std::max(worstRatio, state.speed / limit);
            }
        }
    }
    Check(withinLimit, "no vehicle exceeds the speed limit of its lane");
    std::cout << "  info: worst speed / limit ratio = " << worstRatio << '\n';
}

void TestLaneChange() {
    Section("lane change");

    const Scenario scenario = BuildRingScenario();
    if (scenario.roadLaneAlt == 0xffffffffu) {
        std::cerr << "  FAIL: the second parallel lane is missing\n";
        ++g_failures;
        return;
    }
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 23u);
    // A slow vehicle in the outer lane blocks the road; the fast vehicle has to
    // move into the neighbouring lane to get past.
    (void)network.AddVehicle(scenario.roadLane, 30.0f, 2.0f);
    (void)network.AddVehicle(scenario.roadLane, 8.0f, 12.0f);

    bool changedLane = false;
    bool passed = false;
    for (int tick = 0; tick < 900; ++tick) {
        network.Step(1.0f / 60.0f);
        const auto& vehicles = network.Vehicles();
        if (vehicles.size() < 2) {
            continue;
        }
        const auto& blocked = vehicles[0].State();
        const auto& follower = vehicles[1].State();
        if (follower.lane == scenario.roadLaneAlt || follower.laneChanging) {
            changedLane = true;
        }
        if (changedLane && follower.position.x > blocked.position.x) {
            passed = true;
        }
    }
    Check(changedLane, "a blocked vehicle starts a lane change");
    Check(passed, "the blocked vehicle overtakes through the neighbouring lane");
}

void TestNoNaNOverLongRun() {
    Section("robustness (50 000 ticks)");

    const Scenario scenario = BuildRingScenario();
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 19u);
    for (const auto& spawn : scenario.spawns) {
        (void)network.AddVehicle(spawn.first, spawn.second, 10.0f);
    }

    bool finite = true;
    for (int tick = 0; tick < 50000; ++tick) {
        network.Step(1.0f / 60.0f);
        if ((tick & 63) != 0) {
            continue;
        }
        for (const TrafficVehicle& vehicle : network.Vehicles()) {
            const auto& state = vehicle.State();
            if (!std::isfinite(state.position.x) || !std::isfinite(state.position.z) ||
                !std::isfinite(state.speed) || !std::isfinite(state.distanceAlong) ||
                !std::isfinite(state.lateralError) || !std::isfinite(state.yaw)) {
                finite = false;
            }
        }
    }
    Check(finite, "no NaN or infinity after 50 000 ticks");
}

} // namespace

int main() {
    std::cout << "AG3D v22 traffic vehicle tests\n";
    TestDeterminismAndGoldenHash();
    TestLaneKeeping();
    TestCarFollowingGap();
    TestIntersectionReservation();
    TestSpeedLimits();
    TestLaneChange();
    TestNoNaNOverLongRun();
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " CHECK(S) FAILED\n";
    return 1;
}

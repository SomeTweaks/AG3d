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
//   * lane change — a blocked vehicle overtakes through the neighbouring lane
//
// The tests build their own ag3d::pcg::RoadGraph so that the topology is
// fully deterministic and independent of the PCG generator; the graph uses
// exactly the node/spline conventions of CityRoadGridGenerator:
//   * a node that belongs to an intersection carries its intersection index
//   * an "incoming" port node is the end of an approach road lane and the
//     start of the movement splines of that intersection
//   * an "outgoing" port node is the end of the movement splines and the
//     start of the departing road lane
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
// A ring of four intersections. Every intersection has two arms, so the city
// is a closed clockwise circuit: 0 -> 1 -> 2 -> 3 -> 0. Vehicles circulate
// forever and every route is a closed loop.
//
// Every road carries two parallel lanes per direction (lane index 0 and 1) so
// that the lane change logic has somewhere to go.

constexpr float kLaneSpacing = 3.0f;    // lateral offset between two lanes
constexpr float kArmLength = 120.0f;     // distance between two intersections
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

// Right of the travel direction (engine convention: Cross(up, forward)).
CityPoint RightOf(CityPoint v) { return CityPoint{v.z, -v.x}; }

// Cardinal arm that points from `from` towards `to`.
Arm ArmTowards(CityPoint from, CityPoint to) {
    const CityPoint d{to.x - from.x, to.z - from.z};
    if (std::fabs(d.x) >= std::fabs(d.z)) {
        return d.x >= 0.0f ? Arm::East : Arm::West;
    }
    return d.z >= 0.0f ? Arm::North : Arm::South;
}

struct TestCity {
    RoadGraph graph;
    // Lane indices of the first ring road (intersection 0 -> 1), per direction.
    std::uint32_t ringForward = 0xffffffffu;   // travelling +X
    std::uint32_t ringForwardAlt = 0xffffffffu;  // the second parallel lane
    std::uint32_t ringBackward = 0xffffffffu;  // travelling -X
};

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

    TestCity Build() {
        m_graph = RoadGraph{};

        // 1. Determine the arms that actually carry a road.
        const std::size_t count = m_centres.size();
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t j = (i + 1) % count;
            m_usedArm[i][static_cast<int>(ArmTowards(m_centres[i], m_centres[j]))] = true;
            m_usedArm[j][static_cast<int>(ArmTowards(m_centres[j], m_centres[i]))] = true;
        }

        // 2. Ports of every used arm.
        for (std::size_t i = 0; i < count; ++i) {
            for (int arm = 0; arm < 4; ++arm) {
                if (!m_usedArm[i][arm]) {
                    continue;
                }
                const CityPoint dir = ArmDirection(static_cast<Arm>(arm));
                const CityPoint right = RightOf(dir);
                const CityPoint centre = m_centres[i];

                // Incoming port of arm A: the vehicle approaches along -dir, so
                // it keeps to the right of -dir, which is -right of dir.
                const CityPoint inPos{centre.x + dir.x * kStopDistance - right.x * kLaneSpacing,
                                      centre.z + dir.z * kStopDistance - right.z * kLaneSpacing};
                // Outgoing port of arm A: the vehicle leaves along +dir and
                // keeps to the right, which is +right of dir.
                const CityPoint outPos{centre.x + dir.x * kStopDistance + right.x * kLaneSpacing,
                                       centre.z + dir.z * kStopDistance + right.z * kLaneSpacing};

                m_incomingNode[i * 4 + arm] = AddNode(inPos, static_cast<std::uint32_t>(i));
                m_outgoingNode[i * 4 + arm] = AddNode(outPos, static_cast<std::uint32_t>(i));
            }
        }

        // 3. Movement splines inside every intersection: incoming port of arm
        //    A -> outgoing port of arm B for every legal movement.
        for (std::size_t i = 0; i < count; ++i) {
            for (int inArm = 0; inArm < 4; ++inArm) {
                if (m_incomingNode[i * 4 + inArm] == 0xffffffffu) {
                    continue;
                }
                for (int outArm = 0; outArm < 4; ++outArm) {
                    if (outArm == inArm || m_outgoingNode[i * 4 + outArm] == 0xffffffffu) {
                        continue;
                    }
                    const std::uint32_t from =
                        m_incomingNode[i * 4 + inArm];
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

        // 4. Road lanes between neighbouring intersections, both directions,
        //    two parallel lanes each.
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t j = (i + 1) % count;
            BuildRoad(static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(j));
            BuildRoad(static_cast<std::uint32_t>(j), static_cast<std::uint32_t>(i));
        }

        TestCity city;
        city.graph = m_graph;
        // Locate the first ring road (0 -> 1) for the lane change scenario.
        const std::uint32_t outNode =
            m_outgoingNode[0 * 4 + static_cast<int>(Arm::East)];
        const std::uint32_t inNode =
            m_incomingNode[1 * 4 + static_cast<int>(Arm::West)];
        for (std::size_t i = 0; i < m_graph.splines.size(); ++i) {
            const TrafficLaneSpline& spline = m_graph.splines[i];
            if (spline.fromNode == outNode && spline.toNode == inNode) {
                if (spline.laneIndex == 0) {
                    city.ringForward = static_cast<std::uint32_t>(i);
                } else if (spline.laneIndex == 1) {
                    city.ringForwardAlt = static_cast<std::uint32_t>(i);
                }
            }
        }
        return city;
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

    // Builds a two-lane road from intersection `from` to intersection `to`.
    void BuildRoad(std::uint32_t from, std::uint32_t to) {
        const Arm arm = ArmTowards(m_centres[from], m_centres[to]);
        const std::uint32_t outNode = m_outgoingNode[from * 4 + static_cast<int>(arm)];
        const Arm opposite = static_cast<Arm>((static_cast<int>(arm) + 2) % 4);
        const std::uint32_t inNode = m_incomingNode[to * 4 + static_cast<int>(opposite)];
        if (outNode == 0xffffffffu || inNode == 0xffffffffu) {
            return;
        }
        // The road line runs from the outgoing port of `from` to the incoming
        // port of `to`; both ports are already offset to the right of the
        // travel direction.
        const CityPoint start = m_graph.nodes[outNode].position;
        const CityPoint end = m_graph.nodes[inNode].position;
        for (int lane = 0; lane < 2; ++lane) {
            m_graph.splines.push_back(TrafficLaneSpline{
                outNode, inNode, CityRoadType::Street, false,
                {start, end}, static_cast<std::uint8_t>(lane)});
        }
    }

    std::vector<CityPoint> m_centres;
    std::vector<std::uint32_t> m_incomingNode;
    std::vector<std::uint32_t> m_outgoingNode;
    bool m_usedArm[4][4] = {};
    RoadGraph m_graph;
};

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

// Quantised value: hashing millimetre resolution keeps the golden stable
// against harmless floating point noise while still detecting real changes.
void HashQuantised(std::uint64_t& hash, float value) {
    std::int64_t quantised = static_cast<std::int64_t>(std::llround(value * 1000.0f));
    hash = Fnv1a64(&quantised, sizeof(quantised), hash);
}

void HashState(std::uint64_t& hash, const TrafficVehicle& vehicle) {
    const auto& state = vehicle.State();
    HashQuantised(hash, state.position.x);
    HashQuantised(hash, state.position.z);
    HashQuantised(hash, state.speed);
    HashQuantised(hash, state.distanceAlong);
    HashQuantised(hash, state.lateralError);
    HashQuantised(hash, static_cast<float>(state.lane));
    HashQuantised(hash, static_cast<float>(state.mode));
}

// NOTE: golden value is measured on the first green run and pinned here.
constexpr std::uint64_t kGoldenTrafficHash = 0x76c99d2539fa6e7eULL;

// ---------------------------------------------------------------------------
// Scenarios
// ---------------------------------------------------------------------------

struct Scenario {
    RoadGraph graph;
    // Lanes on which the vehicles are spawned: {lane index, arc length}.
    std::vector<std::pair<std::uint32_t, float>> spawns;
    std::uint32_t ringForward = 0xffffffffu;
    std::uint32_t ringForwardAlt = 0xffffffffu;
};

Scenario BuildRingScenario() {
    Scenario scenario;
    const TestCity city = TestCityBuilder().Build();
    scenario.graph = city.graph;
    scenario.ringForward = city.ringForward;
    scenario.ringForwardAlt = city.ringForwardAlt;
    if (scenario.ringForward == 0xffffffffu) {
        std::cerr << "  FAIL: could not locate the ring road lane\n";
        ++g_failures;
        return scenario;
    }

    // Five vehicles spread over the first block, all in lane 0.
    const float spacing = 10.0f;
    for (int i = 0; i < 5; ++i) {
        scenario.spawns.emplace_back(scenario.ringForward, 2.0f + spacing * static_cast<float>(i));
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
    for (int tick = 0; tick < 900; ++tick) {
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
    Check(maxLaneDistance < 0.5f, "vehicles never leave the lane corridor");
    std::cout << "  info: max lateral error = " << maxLateralError
              << " m, max distance to a lane centre = " << maxLaneDistance << " m\n";
}

void TestNoSameLaneOverlap() {
    Section("no same lane overlap");

    const Scenario scenario = BuildRingScenario();
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 29u);
    // A dense queue on one lane plus the circulating fleet on the neighbouring
    // lane of the same road.
    const std::uint32_t lane = scenario.spawns.front().first;
    const std::uint32_t otherLane = scenario.ringForwardAlt;
    for (int i = 0; i < 6; ++i) {
        (void)network.AddVehicle(lane, 2.0f + 9.0f * static_cast<float>(i), 9.0f);
    }
    for (const auto& spawn : scenario.spawns) {
        (void)network.AddVehicle(otherLane, spawn.second, 8.0f);
    }
    float minSameLaneGap = 1.0e9f;
    bool overlapped = false;
    for (int tick = 0; tick < 1200; ++tick) {
        network.Step(1.0f / 60.0f);
        const auto& vehicles = network.Vehicles();
        for (std::size_t i = 0; i < vehicles.size(); ++i) {
            for (std::size_t j = i + 1; j < vehicles.size(); ++j) {
                if (vehicles[i].State().lane != vehicles[j].State().lane) {
                    continue;
                }
                const float dx = vehicles[i].State().position.x - vehicles[j].State().position.x;
                const float dz = vehicles[i].State().position.z - vehicles[j].State().position.z;
                const float gap = std::sqrt(dx * dx + dz * dz);
                minSameLaneGap = std::min(minSameLaneGap, gap);
                if (gap < 4.5f) {
                    overlapped = true;
                }
            }
        }
    }
    Check(!overlapped, "no two vehicles on the same lane ever overlap");
    Check(minSameLaneGap >= 4.0f, "same lane vehicles keep the enforced minimum gap");
    std::cout << "  info: min same lane gap = " << minSameLaneGap << " m\n";
}

void TestCarFollowingGap() {
    Section("car following gap");

    const Scenario scenario = BuildRingScenario();
    TrafficTuning tuning;
    // The lane change is disabled here so that the test isolates the pure
    // car following behaviour: the follower has to brake down to the speed of
    // the leader and must never rear end it.
    tuning.enableLaneChanges = false;
    TrafficNetwork network(scenario.graph, tuning, 11u);
    // A slow leader and a fast follower on the same lane.
    const std::uint32_t lane = scenario.spawns.front().first;
    (void)network.AddVehicle(lane, 40.0f, 3.0f);   // slow leader
    (void)network.AddVehicle(lane, 8.0f, 12.0f);   // fast follower

    float minGap = 1.0e9f;
    bool overlapped = false;
    float followerSpeed = 0.0f;
    for (int tick = 0; tick < 1200; ++tick) {
        network.Step(1.0f / 60.0f);
        const auto& vehicles = network.Vehicles();
        if (vehicles.size() < 2) {
            continue;
        }
        const auto& a = vehicles[0].State();
        const auto& b = vehicles[1].State();
        const float dx = a.position.x - b.position.x;
        const float dz = a.position.z - b.position.z;
        const float gap = std::sqrt(dx * dx + dz * dz);
        minGap = std::min(minGap, gap);
        followerSpeed = b.speed;
        if (gap < 4.5f) {
            overlapped = true;
        }
    }
    Check(!overlapped, "the follower never overlaps the leader");
    Check(minGap >= 4.0f, "the follower keeps a safe gap to the leader");
    Check(followerSpeed < 6.0f, "the follower brakes down behind the slow leader");
    std::cout << "  info: min gap = " << minGap << " m, follower speed = " << followerSpeed
              << " m/s\n";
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
    for (int tick = 0; tick < 1800; ++tick) {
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
    if (scenario.ringForwardAlt == 0xffffffffu) {
        std::cerr << "  FAIL: the second parallel lane is missing\n";
        ++g_failures;
        return;
    }
    TrafficTuning tuning;
    TrafficNetwork network(scenario.graph, tuning, 23u);
    // A slow vehicle in the outer lane blocks the road; the fast vehicle has to
    // move into the neighbouring lane to get past. Both are far away from the
    // junction so that the overtaking manoeuvre has room.
    (void)network.AddVehicle(scenario.ringForward, 30.0f, 2.0f);
    (void)network.AddVehicle(scenario.ringForward, 6.0f, 12.0f);

    bool changedLane = false;
    bool passed = false;
    for (int tick = 0; tick < 1200; ++tick) {
        network.Step(1.0f / 60.0f);
        const auto& vehicles = network.Vehicles();
        if (vehicles.size() < 2) {
            continue;
        }
        const auto& blocked = vehicles[0].State();
        const auto& follower = vehicles[1].State();
        if (follower.lane == scenario.ringForwardAlt || follower.laneChanging) {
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
    TestNoSameLaneOverlap();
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

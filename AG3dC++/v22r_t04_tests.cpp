// =============================================================================  
// v22r_t04_tests.cpp  
//  
// AG3D v22 AI round 6 tests (src/AI, including v22).  
//  
// Complements existing coverage:  
//   * AI_tests.cpp           - TaskFSM, Perception, RoadNetwork, PopulationSpawner  
//   * v22j_traffic_tests.cpp - TrafficVehicle/TrafficNetwork with hand-built graphs  
//  
// New coverage here:  
//   * TrafficVehicle driven by a real PCG RoadGraph (CityRoadGridGenerator)  
//   * AIMath DeterministicRng determinism and seed behaviour  
//   * TrafficVehicle/TrafficNetwork edge cases (null network, invalid lane,  
//     zero/negative delta, empty graph, Reset)  
//   * Perception close-range 360-degree and vertical-angle edge cases  
// Self-contained: own main(), no test framework.  
//  
// Verify:  
// ============================================================================= 
#include " "AI/Core/Perception.h  
#include AI/Core/TaskFSM.h  
#include AI/Population/PopulationSpawner.h  
#include AI/Population/RoadNetwork.h  
#include AI/v22/TrafficVehicle.h  
#include PCG/CityRoadGridGenerator.h  
#include <cmath>  
#include <cstdint>  
#include <iostream>  
#include <vector>  
namespace {  
int g_failures = 0; 
void Check(bool condition, const char* message) {  
    if (condition) {  
        std::cout << "  pass: " << message << ''\n'';  
    } else {  
        std::cerr << "  FAIL: " << message << ''\n'';  
        ++g_failures;  
    }  
}  
void Section(const char* name) { std::cout << "[" << name << "]\n"; } 
// ---------------------------------------------------------------------------  
// DeterministicRng (AIMath.h)  
// ---------------------------------------------------------------------------  
void TestDeterministicRng() {  
    Section("DeterministicRng");  
    using ag3d::ai::DeterministicRng;  
    DeterministicRng a(1234u);  
    DeterministicRng b(1234u);  
    for (int i = 0; i < 64; ++i) {  
        Check(a.NextFloat01() == b.NextFloat01(),  
            "same seed produces identical float stream");  
        Check(a.NextUInt32() == b.NextUInt32(),  
            "same seed produces identical uint32 stream");  
    }  
    DeterministicRng c(5678u);  
    bool differs = false;  
    for (int i = 0; i < 16; ++i) {  
        if (differs) break;  
        differs = (a.NextFloat01() != c.NextFloat01());  
    }  
    Check(differs, "different seed produces a different stream");  
    DeterministicRng zero;  
    DeterministicRng canonical(0x6D2B79F5u);  
    for (int i = 0; i < 8; ++i) {  
        Check(zero.NextFloat01() == canonical.NextFloat01(),  
            "seed 0 maps to canonical state 0x6D2B79F5");  
    }  
    DeterministicRng rng(42u);  
    for (int i = 0; i < 256; ++i) {  
        const float v = rng.NextFloat01();  
        Check(v >= 0.0f && v < 1.0f, "NextFloat01 stays within [0, 1)");  
    }  
} 
// ---------------------------------------------------------------------------  
// TrafficVehicle with a real PCG RoadGraph (integration)  
// ---------------------------------------------------------------------------  
void TestTrafficWithPcgRoadGraph() {  
    Section("Traffic + PCG RoadGraph integration");  
    using ag3d::ai::v22::TrafficNetwork;  
    using ag3d::ai::v22::TrafficTuning;  
    using ag3d::pcg::CityRoadGrid;  
    using ag3d::pcg::CityRoadGridSettings;  
    using ag3d::pcg::CityDistrictType;  
    std::vector<ag3d::pcg::CityPoint> boundary{  
        {-120.0f, -120.0f}, {120.0f, -120.0f},  
        {120.0f, 120.0f}, {-120.0f, 120.0f}};  
    CityRoadGridSettings settings;  
    settings.blockSpacing = 60.0f;  
    settings.lineJitter = 0.0f;  
    settings.seed = 42u;  
    CityRoadGrid grid;  
    std::string error;  
    const bool generated = CityRoadGridGenerator::Generate(  
        boundary, settings, CityDistrictType::MidtownShops, grid, error);  
    Check(generated, "PCG generator produces a road grid");  
    if (!generated) {  
        return;  
    }  
    Check(!grid.roadGraph.nodes.empty(), "road graph has nodes");  
    Check(!grid.roadGraph.splines.empty(), "road graph has splines");  
    TrafficTuning tuning;  
    tuning.fixedTimeStep = 1.0f / 60.0f;  
    TrafficNetwork network(grid.roadGraph, tuning, 99u);  
    Check(network.LaneCount() > 0, "network built from PCG graph has lanes");  
    std::uint32_t spawned = 0;  
    for (std::uint32_t lane = 0; lane < network.LaneCount() && spawned < 8; ++lane) {  
        if (network.Lane(lane).points.size() < 2) {  
            continue;  
        }  
        const std::uint32_t id = network.AddVehicle(lane, 1.0f, 10.0f);  
        if (id != ag3d::ai::v22::kInvalidVehicle) {  
            ++spawned;  
        }  
    }  
    Check(spawned > 0, "at least one vehicle spawned on PCG lanes");  
    bool allFinite = true;  
    float maxNearLane = 0.0f;  
    for (int tick = 0; tick < 600; ++tick) {  
        network.Step(1.0f / 60.0f);  
        for (const ag3d::ai::v22::TrafficVehicle& vehicle : network.Vehicles()) {  
            const auto& state = vehicle.State();  
            if (!std::isfinite(state.position.x)) allFinite = false;  
            if (!std::isfinite(state.position.z)) allFinite = false;  
            if (!std::isfinite(state.speed)) allFinite = false;  
            if (!std::isfinite(state.distanceAlong)) allFinite = false;  
            if (!std::isfinite(state.lateralError)) allFinite = false;  
            const float nearLane = vehicle.DistanceToNearestLane();  
            if (std::isfinite(nearLane)) {  
                maxNearLane = std::max(maxNearLane, nearLane);  
            }  
        }  
    }  
    Check(allFinite, "all vehicle states remain finite over 600 ticks");  
    Check(maxNearLane < 8.0f, "vehicles stay close to a lane centre line");  
    std::cout << "  info: spawned=" << spawned << " maxDistanceToNearestLane=" << maxNearLane << " m\n";  
} 
// ---------------------------------------------------------------------------  
// TrafficVehicle edge cases  
// ---------------------------------------------------------------------------  
void TestTrafficEdgeCases() {  
    Section("Traffic edge cases");  
    using ag3d::ai::v22::TrafficNetwork;  
    using ag3d::ai::v22::TrafficTuning;  
    using ag3d::ai::v22::TrafficVehicle;  
    using ag3d::ai::v22::kInvalidVehicle;  
    using ag3d::pcg::RoadGraph;  
    TrafficVehicle v(1u, nullptr, 0u, 0.0f, 10.0f, 7u);  
    v.Step(1.0f / 60.0f);  
    Check(v.State().speed == 0.0f, "vehicle with null network has zero speed");  
    Check(std::isfinite(v.DistanceToNearestLane()),  
          "DistanceToNearestLane is finite with null network");  
    RoadGraph empty;  
    TrafficNetwork netEmpty(empty, TrafficTuning{}, 3u);  
    Check(netEmpty.LaneCount() == 0, "empty graph yields zero lanes");  
    Check(netEmpty.AddVehicle(0u, 0.0f, 10.0f) == kInvalidVehicle,  
          "AddVehicle on empty graph returns invalid id");  
    netEmpty.Step(1.0f / 60.0f);  
    std::vector<ag3d::pcg::CityPoint> boundary{  
        {-40.0f, -40.0f}, {40.0f, -40.0f}, {40.0f, 40.0f}, {-40.0f, 40.0f}};  
    ag3d::pcg::CityRoadGridSettings settings;  
    settings.blockSpacing = 40.0f;  
    settings.lineJitter = 0.0f;  
    ag3d::pcg::CityRoadGrid grid2;  
    std::string err;  
    CityRoadGridGenerator::Generate(boundary, settings,  
                                   ag3d::pcg::CityDistrictType::Industrial,  
                                   grid2, err);  
    TrafficNetwork net(grid2.roadGraph, TrafficTuning{}, 5u);  
    const std::uint32_t badId = net.AddVehicle(0xFFFFFFFFu, 0.0f, 10.0f);  
    Check(badId == kInvalidVehicle, "AddVehicle with invalid lane returns invalid id");  
    TrafficTuning tuning2;  
    TrafficNetwork net2(grid2.roadGraph, tuning2, 6u);  
    if (net2.LaneCount() > 0) {  
        const std::uint32_t id = net2.AddVehicle(0u, 0.0f, 10.0f);  
        if (id != kInvalidVehicle) {  
            const float speedBefore = net2.Vehicles()[0].State().speed;  
            net2.Step(0.0f);  
            net2.Step(-1.0f);  
            Check(net2.Vehicles()[0].State().speed == speedBefore,  
                  "zero/negative delta does not change state");  
        }  
    }  
    net2.Reset();  
    Check(net2.VehicleCount() == 0, "Reset removes all vehicles");  
} 
// ---------------------------------------------------------------------------  
// Perception edge cases  
// ---------------------------------------------------------------------------  
void TestPerceptionEdgeCases() {  
    Section("Perception edge cases");  
    using ag3d::ai::Perception;  
    using ag3d::ai::PerceptionTuning;  
    using ag3d::ai::PerceptionTarget;  
    PerceptionTuning tuning;  
    tuning.visionRange = 10.0f;  
    tuning.visionHalfAngleDegrees = 45.0f;  
    tuning.verticalHalfAngleDegrees = 30.0f;  
    tuning.hearingRadius = 5.0f;  
    tuning.closeSenseRadius = 1.0f;  
    tuning.memorySeconds = 2.0f;  
    tuning.hearingConfidence = 0.5f;  
    tuning.threatConfidenceThreshold = 0.1f;  
    Perception perception(tuning);  
    const ag3d::ai::Vector3 observer{0.0f, 0.0f, 0.0f};  
    const ag3d::ai::Vector3 forward{0.0f, 0.0f, 1.0f};  
    PerceptionTarget above;  
    above.id = 1u;  
    above.position = {0.0f, 5.0f, 0.0f};  
    above.threatWeight = 1.0f;  
    Check(!perception.CanSee(observer, forward, above),  
          "steeply elevated target is outside the vertical cone");  
    PerceptionTarget below;  
    below.id = 2u;  
    below.position = {0.0f, -5.0f, 0.0f};  
    below.threatWeight = 1.0f;  
    Check(!perception.CanSee(observer, forward, below),  
          "steeply depressed target is outside the vertical cone");  
    PerceptionTarget closeBehind;  
    closeBehind.id = 3u;  
    closeBehind.position = {0.0f, 0.0f, -0.5f};  
    closeBehind.threatWeight = 1.0f;  
    Check(perception.CanSee(observer, forward, closeBehind),  
          "target within closeSenseRadius is visible even from behind");  
    PerceptionTarget silent;  
    silent.id = 4u;  
    silent.position = {0.0f, 0.0f, 2.0f};  
    silent.soundLevel = 0.0f;  
    Check(!perception.CanHear(observer, silent),  
          "silent target is not heard");  
    const PerceptionFrame empty = perception.Update(  
        3.0f, observer, forward, {});  
    Check(empty.stimuli.empty(),  
          "memory expires and stimuli clear with no targets");  
} 
// ---------------------------------------------------------------------------  
// PopulationSpawner density zero  
// ---------------------------------------------------------------------------  
void TestPopulationSpawnerZeroDensity() {  
    Section("PopulationSpawner zero density");  
    using ag3d::ai::PopulationSpawner;  
    using ag3d::ai::PopulationTuning;  
    using ag3d::ai::SpawnView;  
    PopulationTuning tuning;  
    tuning.maxPedestrians = 4;  
    tuning.maxVehicles = 2;  
    tuning.pedestrianDensity = 0.0f;  
    tuning.vehicleDensity = 0.0f;  
    tuning.spawnRadius = 20.0f;  
    tuning.minSpawnDistance = 2.0f;  
    SpawnView view;  
    view.position = {0.0f, 0.0f, 0.0f};  
    view.forward = {0.0f, 0.0f, 1.0f};  
    view.right = {1.0f, 0.0f, 0.0f};  
    view.up = {0.0f, 1.0f, 0.0f};  
    view.farDistance = 30.0f;  
    PopulationSpawner spawner(tuning, 1u);  
    spawner.SpawnPoints().push_back({{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 1.0f}, true, true});  
    spawner.Update(0.1f, view);  
    Check(spawner.Stats().pedestrianCount == 0, "zero pedestrian density yields none");  
    Check(spawner.Stats().vehicleCount == 0, "zero vehicle density yields none");  
} 
} // namespace  
int main() {  
    std::cout << "AG3D v22 AI round 6 tests (v22r_t04)" << "\n";  
    TestDeterministicRng();  
    TestTrafficWithPcgRoadGraph();  
    TestTrafficEdgeCases();  
    TestPerceptionEdgeCases();  
    TestPopulationSpawnerZeroDensity();  
    if (g_failures == 0) {  
        std::cout << "ALL TESTS PASSED" << "\n";  
        return 0;  
    }  
    std::cerr << g_failures << " CHECK(S) FAILED" << "\n";  
    return 1;  
} 
        std::cout << "  pass: " << message << '\''\n'''';  
        std::cerr << "  FAIL: " << message << ''\n''''; 
        std::cout << "  pass: " << message << ''\n''; 
        std::cout << "  pass: " << message << ''\n''; 
        std::cout << "  pass: " << message << ''\n'';  
        std::cerr << "  FAIL: " << message << ''\n''; 
        std::cout << "  pass: " << message << '\n'';  
        std::cerr << "  FAIL: " << message << ''\n''; 

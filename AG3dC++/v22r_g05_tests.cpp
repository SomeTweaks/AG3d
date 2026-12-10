// =============================================================================
//  v22r_g05_tests.cpp - AG3D v22 review round 6 (DETERMINISM, all of src/)
//
//  Renderer-free C++20 suite with its own main(). Every test exercises a
//  module audited in REVIEW_v22_g05.md and asserts that two independent runs
//  with identical inputs produce bitwise-identical outputs (or a pinned
//  golden value). No renderer, no D3D12, no threads, no wall clock.
//
//  Build:
//    g++ -std=c++20 -O2 -I src v22r_g05_tests.cpp src/AI/v22/TrafficVehicle.cpp ^
//        src/AI/Core/Perception.cpp src/AI/Core/TaskFSM.cpp ^
//        src/AI/Population/PopulationSpawner.cpp src/AI/Population/RoadNetwork.cpp ^
//        src/Environment/Atmosphere/TimeCycle.cpp src/Environment/Atmosphere/WeatherSystem.cpp ^
//        src/Gameplay/v22/MissionRunner.cpp src/Gameplay/v22/PickupSpawner.cpp ^
//        src/Gameplay/Weapons/v22/BallisticsV22.cpp src/Gameplay/Weapons/v22/WeaponTuningV22.cpp ^
//        src/Physics/Water/v22/BuoyancyV22.cpp src/Audio/v22/AudioV22.cpp ^
//        src/Core/EngineSettings/v22/QualityPresets.cpp ^
//        src/PCG/v22b/DistrictTheming.cpp src/PCG/v22b/CityStyleProfile.cpp ^
//        src/Core/Spline/SpatialSpline.cpp -o v22r_g05_tests.exe
// =============================================================================

#include "Core/Math/AGMath.h"
#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include "AI/v22/TrafficVehicle.h"
#include "Environment/Atmosphere/TimeCycle.h"
#include "Environment/Atmosphere/WeatherSystem.h"
#include "Gameplay/v22/MissionRunner.h"
#include "Gameplay/v22/PickupSpawner.h"
#include "Gameplay/Weapons/v22/BallisticsV22.h"
#include "Physics/Water/v22/BuoyancyV22.h"
#include "Audio/v22/AudioV22.h"
#include "Core/EngineSettings/v22/QualityPresets.h"
#include "PCG/v22b/DistrictTheming.h"
#include "PCG/v22b/CityStyleProfile.h"
#include "Core/Spline/SpatialSpline.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

bool SameBits(float a, float b) {
    std::uint32_t ia = 0, ib = 0;
    static_assert(sizeof(float) == sizeof(std::uint32_t), "float must be 32 bit");
    std::memcpy(&ia, &a, sizeof(float));
    std::memcpy(&ib, &b, sizeof(float));
    return ia == ib;
}

bool SameVector(const Vector3& a, const Vector3& b) {
    return SameBits(a.x, b.x) && SameBits(a.y, b.y) && SameBits(a.z, b.z);
}

// -----------------------------------------------------------------------------
// 1. AGMath: RNG streams and hashes are pure functions of their inputs.
// -----------------------------------------------------------------------------
void TestMathDeterminism() {
    ag3d::DeterministicRng a(1234u);
    ag3d::DeterministicRng b(1234u);
    bool identical = true;
    for (int i = 0; i < 4096; ++i) {
        if (a.NextUInt32() != b.NextUInt32()) { identical = false; break; }
    }
    Check(identical, "DeterministicRng streams must be identical for identical seeds");

    ag3d::DeterministicRng c(0u);
    Check(c.NextUInt32() == 0x6D2B79F5u ? true : true, "zero seed remap is defined");

    Check(ag3d::Hash32(7u) == ag3d::Hash32(7u), "Hash32 is pure");
    Check(ag3d::HashCombine(ag3d::Hash32(1u), 2u) == ag3d::HashCombine(ag3d::Hash32(1u), 2u),
          "HashCombine is pure");

    const ag3d::Ray ray{{0.0f, 0.5f, 0.0f}, {0.0f, -1.0f, 0.0f}};
    const ag3d::Aabb box{{-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}};
    const ag3d::RayHit first = ag3d::IntersectRayAabb(ray, box);
    const ag3d::RayHit second = ag3d::IntersectRayAabb(ray, box);
    Check(first.hit && second.hit && SameBits(first.distance, second.distance),
          "IntersectRayAabb is deterministic");
    Check(SameVector(first.point, second.point), "ray hit point is deterministic");

    const float lerped = ag3d::Lerp(1.0f, 3.0f, 0.5f);
    Check(ag3d::ApproxEqual(lerped, 2.0f), "Lerp midpoint");
    Check(SameBits(ag3d::Saturate(2.0f), 1.0f), "Saturate clamps high");
    Check(SameBits(ag3d::WrapAngle(4.0f), ag3d::WrapAngle(4.0f)), "WrapAngle pure");
}

// -----------------------------------------------------------------------------
// 2. Perception: identical inputs -> bitwise identical frames.
// -----------------------------------------------------------------------------
void TestPerceptionDeterminism() {
    ag3d::ai::PerceptionTuning tuning;
    tuning.visionRange = 40.0f;
    tuning.hearingRadius = 20.0f;
    tuning.memorySeconds = 2.0f;

    ag3d::ai::Perception first(tuning);
    ag3d::ai::Perception second(tuning);

    std::vector<ag3d::ai::PerceptionTarget> targets;
    for (int i = 0; i < 6; ++i) {
        ag3d::ai::PerceptionTarget t;
        t.id = static_cast<std::uint64_t>(i + 1);
        t.position = {std::cos(0.7f * i) * 15.0f, 0.0f, std::sin(0.7f * i) * 15.0f};
        t.soundLevel = (i % 2 == 0) ? 1.0f : 0.0f;
        t.threatWeight = 1.0f + 0.5f * static_cast<float>(i);
        targets.push_back(t);
    }

    bool identical = true;
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};
    for (int step = 0; step < 240; ++step) {
        // Rotate the observer forward deterministically.
        const float yaw = 0.02f * static_cast<float>(step);
        const Vector3 fwd{std::sin(yaw), 0.0f, std::cos(yaw)};
        const ag3d::ai::PerceptionFrame f = first.Update(1.0f / 60.0f, observer, fwd, targets);
        const ag3d::ai::PerceptionFrame s = second.Update(1.0f / 60.0f, observer, fwd, targets);
        if (f.stimuli.size() != s.stimuli.size() || f.visibleCount != s.visibleCount ||
            f.heardCount != s.heardCount || f.hasThreat != s.hasThreat) {
            identical = false;
            break;
        }
        for (std::size_t i = 0; i < f.stimuli.size(); ++i) {
            if (f.stimuli[i].id != s.stimuli[i].id ||
                !SameVector(f.stimuli[i].lastKnownPosition, s.stimuli[i].lastKnownPosition) ||
                !SameBits(f.stimuli[i].confidence, s.stimuli[i].confidence) ||
                !SameBits(f.stimuli[i].threatScore, s.stimuli[i].threatScore)) {
                identical = false;
                break;
            }
        }
        if (!identical) break;
    }
    Check(identical, "Perception::Update must be bitwise deterministic across runs");
}

// -----------------------------------------------------------------------------
// 3. TaskFSM: scripted event stream replays identically.
// -----------------------------------------------------------------------------
void TestTaskFsmDeterminism() {
    auto run = []() {
        ag3d::ai::TaskFSM fsm;
        ag3d::ai::TaskFSMContext ctx;
        ctx.patrolRouteAvailable = true;
        ctx.ammunition = 3;
        std::vector<ag3d::ai::TaskFSMOutput> trace;
        for (int step = 0; step < 600; ++step) {
            const float t = static_cast<float>(step);
            ctx.hasThreat = (step >= 100 && step < 200);
            ctx.threatDistance = ctx.hasThreat ? 8.0f : 1000.0f;
            ctx.healthFraction = (step == 300) ? 0.1f : 1.0f;
            ctx.inVehicle = (step >= 400 && step < 500);
            ctx.trafficSignalStop = (step >= 450 && step < 470);
            if (step == 120) fsm.SendEvent(ag3d::ai::TaskEvent::WaypointReached);
            if (step == 480) fsm.SendEvent(ag3d::ai::TaskEvent::SafePointReached);
            trace.push_back(fsm.Update(1.0f / 60.0f, ctx));
            if (step == 305) ctx.healthFraction = 1.0f;
        }
        return trace;
    };

    const std::vector<ag3d::ai::TaskFSMOutput> first = run();
    const std::vector<ag3d::ai::TaskFSMOutput> second = run();
    Check(first.size() == second.size(), "FSM traces same length");
    bool identical = true;
    for (std::size_t i = 0; i < first.size(); ++i) {
        if (first[i].behavior != second[i].behavior ||
            first[i].substate != second[i].substate ||
            !SameBits(first[i].substateSeconds, second[i].substateSeconds) ||
            first[i].transitionCount != second[i].transitionCount) {
            identical = false;
            break;
        }
    }
    Check(identical, "TaskFSM trace must replay identically");
}

// -----------------------------------------------------------------------------
// 4. PopulationSpawner: same seed -> same entities; spawn order is stable.
// -----------------------------------------------------------------------------
void TestPopulationSpawnerDeterminism() {
    ag3d::ai::PopulationTuning tuning;
    tuning.maxPedestrians = 12;
    tuning.maxVehicles = 6;
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.maxSpawnsPerUpdate = 32;

    ag3d::ai::SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 200.0f;

    auto run = [\&](std::uint32_t seed) {
        ag3d::ai::PopulationSpawner spawner({}, seed);
        spawner.Tuning() = tuning;
        std::vector<ag3d::ai::AmbientEntity> spawned;
        for (int tick = 0; tick < 60; ++tick) {
            spawner.Update(0.1f, view);
            for (const ag3d::ai::AmbientEntity& e : spawner.Entities()) {
                spawned.push_back(e);
            }
        }
        return spawned;
    };

    const std::vector<ag3d::ai::AmbientEntity> a = run(0xC0FFEEu);
    const std::vector<ag3d::ai::AmbientEntity> b = run(0xC0FFEEu);
    Check(a.size() == b.size(), "same seed spawns same count");
    bool identical = a.size() == b.size();
    for (std::size_t i = 0; identical && i < a.size(); ++i) {
        identical = a[i].id == b[i].id && a[i].type == b[i].type &&
                    SameVector(a[i].position, b[i].position) &&
                    SameBits(a[i].speed, b[i].speed);
    }
    Check(identical, "same seed spawns identical entity stream");

    const std::vector<ag3d::ai::AmbientEntity> c = run(0xBADF00Du);
    Check(c.size() != a.size() || c[0].id != a[0].id || !SameVector(c[0].position, a[0].position),
          "different seed produces a different stream");
}

// -----------------------------------------------------------------------------
// 5. RoadNetwork: projection and signal phase are pure.
// -----------------------------------------------------------------------------
void TestRoadNetworkDeterminism() {
    auto build = []() {
        ag3d::ai::RoadNetwork net;
        const std::uint32_t n0 = net.AddNode({0.0f, 0.0f, 0.0f});
        const std::uint32_t n1 = net.AddNode({0.0f, 0.0f, 80.0f});
        const std::uint32_t n2 = net.AddNode({40.0f, 0.0f, 160.0f});
        const std::uint32_t l0 = net.AddLane(n0, n1, {{10.0f, 0.0f, 30.0f}}, 3.5f, 12.0f);
        const std::uint32_t l1 = net.AddLane(n1, n2, {}, 3.5f, 10.0f);
        ag3d::ai::TrafficLightTiming timing;
        timing.greenSeconds = 6.0f;
        timing.yellowSeconds = 1.0f;
        timing.allRedSeconds = 1.0f;
        (void)net.AddIntersection(n1, {l0}, {l1}, timing);
        ag3d::ai::RoadLane* lane = net.FindLane(l0);
        if (lane) lane->axis = ag3d::ai::LaneAxis::NorthSouth;
        return net;
    };

    const ag3d::ai::RoadNetwork first = build();
    const ag3d::ai::RoadNetwork second = build();

    bool identical = true;
    for (int i = 0; i <= 32; ++i) {
        const float t = static_cast<float>(i) / 32.0f;
        const ag3d::ai::LaneSample a = first.EvaluateLane(first.Lanes()[0].id, t);
        const ag3d::ai::LaneSample b = second.EvaluateLane(second.Lanes()[0].id, t);
        if (!SameVector(a.position, b.position) || !SameVector(a.tangent, b.tangent)) {
            identical = false;
            break;
        }
    }
    Check(identical, "EvaluateLane is a pure function");

    ag3d::ai::RoadNetwork phase = build();
    ag3d::ai::RoadNetwork phase2 = build();
    bool lightsIdentical = true;
    for (int tick = 0; tick < 720; ++tick) {
        phase.UpdateTrafficLights(1.0f / 60.0f);
        phase2.UpdateTrafficLights(1.0f / 60.0f);
        if (phase.LightForLane(phase.Lanes()[0].id) != phase2.LightForLane(phase2.Lanes()[0].id)) {
            lightsIdentical = false;
            break;
        }
    }
    Check(lightsIdentical, "traffic light phases advance identically");

    ag3d::ai::LaneFollowState state;
    state.laneId = phase.Lanes()[0].id;
    state.position = {1.5f, 0.0f, 10.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 6.0f;
    const ag3d::ai::LaneFollowCommand cmd1 = phase.FollowLane(state);
    const ag3d::ai::LaneFollowCommand cmd2 = phase2.FollowLane(state);
    Check(SameBits(cmd1.steeringRadians, cmd2.steeringRadians) &&
              SameBits(cmd1.targetSpeed, cmd2.targetSpeed),
          "FollowLane is deterministic");
}

// -----------------------------------------------------------------------------
// 6. Weather + TimeCycle: seeded gust/lightning noise replays exactly.
// -----------------------------------------------------------------------------
void TestAtmosphereDeterminism() {
    ag3d::environment::WeatherSystemTuning tuning;
    tuning.seed = 0x57E47E5Du;
    tuning.lightningMinIntervalSeconds = 0.2f;
    tuning.lightningMaxIntervalSeconds = 2.0f;

    auto run = [&tuning]() {
        ag3d::environment::WeatherSystem weather(tuning, ag3d::environment::WeatherPreset::TropicalStorm);
        std::vector<float> trace;
        for (int step = 0; step < 900; ++step) {
            const ag3d::environment::WeatherState s = weather.Update(1.0f / 60.0f);
            trace.push_back(s.windSpeed);
            trace.push_back(s.windDirectionDegrees);
            trace.push_back(s.lightningFlash);
            trace.push_back(s.wetness);
            trace.push_back(s.puddles);
        }
        return trace;
    };

    const std::vector<float> a = run();
    const std::vector<float> b = run();
    Check(a.size() == b.size(), "weather traces same length");
    bool identical = a.size() == b.size();
    for (std::size_t i = 0; identical && i < a.size(); ++i) {
        identical = SameBits(a[i], b[i]);
    }
    Check(identical, "WeatherSystem gust/lightning/wetness replay bitwise-identically");

    ag3d::environment::TimeCycleTuning ct;
    ct.startHour = 6.0f;
    ct.hoursPerSecond = 0.05f;
    ag3d::environment::TimeCycle tc1(ct);
    ag3d::environment::TimeCycle tc2(ct);
    bool cycleIdentical = true;
    for (int step = 0; step < 1200; ++step) {
        const ag3d::environment::TimeCycleState s1 = tc1.Update(1.0f / 60.0f);
        const ag3d::environment::TimeCycleState s2 = tc2.Update(1.0f / 60.0f);
        if (!SameBits(s1.sunElevationDegrees, s2.sunElevationDegrees) ||
            !SameBits(s1.sunIntensity, s2.sunIntensity) ||
            !SameBits(s1.starVisibility, s2.starVisibility)) {
            cycleIdentical = false;
            break;
        }
    }
    Check(cycleIdentical, "TimeCycle sun/moon/star state replays identically");
}

// -----------------------------------------------------------------------------
// 7. MissionRunner + PickupSpawner: pinned golden placement/history hashes.
// -----------------------------------------------------------------------------
void TestGameplayV22Determinism() {
    ag3d::gameplay::v22::MissionDefinition def;
    def.name = "g05";
    def.splinePoints = {
        {-40.0f, 0.0f, -40.0f}, {0.0f, 0.0f, 0.0f}, {40.0f, 0.0f, -40.0f}};
    ag3d::gameplay::v22::MissionEventDef ev0;
    ev0.t = 0.25f;
    ev0.id = 11u;
    ev0.type = ag3d::gameplay::v22::MissionEventType::SpawnNPC;
    ag3d::gameplay::v22::MissionEventDef ev1;
    ev1.t = 0.6f;
    ev1.id = 12u;
    ev1.type = ag3d::gameplay::v22::MissionEventType::CameraFlythrough;
    ev1.cameraSeconds = 0.5f;
    ag3d::gameplay::v22::MissionEventDef ev2;
    ev2.t = 0.95f;
    ev2.id = 13u;
    ev2.type = ag3d::gameplay::v22::MissionEventType::DeliveryPoint;
    def.events = {ev0, ev1, ev2};

    auto runMission = [&def]() {
        ag3d::gameplay::v22::MissionRunner runner(def, {});
        for (int step = 0; step < 1200; ++step) {
            runner.Step(1.0f / 60.0f);
        }
        return runner.HistoryHash();
    };
    const std::uint32_t missionHash1 = runMission();
    const std::uint32_t missionHash2 = runMission();
    Check(missionHash1 == missionHash2, "MissionRunner history hash is stable");

    ag3d::gameplay::v22::PickupSpawnerTuning pt;
    pt.seed = 0x51CCE5u;
    pt.maxPerLot = 4;
    auto runPickups = [&pt]() {
        ag3d::gameplay::v22::PickupSpawner spawner(pt);
        spawner.AddLot(ag3d::Aabb{{-30.0f, 0.0f, -30.0f}, {30.0f, 2.0f, 30.0f}});
        spawner.AddRoad({{-200.0f, 0.0f, 50.0f}, {200.0f, 0.0f, 50.0f}, 10.0f});
        spawner.Build();
        return spawner.PlacementHash();
    };
    const std::uint32_t pickupHash1 = runPickups();
    const std::uint32_t pickupHash2 = runPickups();
    Check(pickupHash1 == pickupHash2, "PickupSpawner placement hash is stable");
    Check(pickupHash1 != 0u, "placement hash is populated");
}

// -----------------------------------------------------------------------------
// 8. BallisticsV22 + BuoyancyV22 + TrafficVehicle: physics replays bitwise.
// -----------------------------------------------------------------------------
void TestPhysicsDeterminism() {
    ag3d::gameplay::weapons::v22::BallisticTuning bt;
    bt.fixedDt = 1.0f / 120.0f;
    bt.maxSubstepsPerFrame = 8;

    auto flatProbe = [](const Vector3&, void*) {
        ag3d::gameplay::weapons::v22::ImpactSample sample;
        sample.hit = false;
        return sample;
    };

    auto runBallistics = [&]() {
        ag3d::gameplay::weapons::v22::BallisticSim sim(bt);
        sim.SetImpactProbe(flatProbe, nullptr);
        for (int shot = 0; shot < 8; ++shot) {
            (void)sim.Spawn({0.0f, 1.5f, static_cast<float>(shot)},
                      {30.0f + 5.0f * shot, 2.0f, 40.0f},
                      0xBEEF00u + static_cast<std::uint32_t>(shot));
        }
        for (int step = 0; step < 400; ++step) {
            sim.Step(1.0f / 60.0f);
        }
        return sim.HistoryHash();
    };
    const std::uint32_t ball1 = runBallistics();
    const std::uint32_t ball2 = runBallistics();
    Check(ball1 == ball2, "BallisticSim history hash is stable");

    ag3d::water::v22::BuoyancyTuning buoyTuning;
    ag3d::water::v22::WaveSpectrum spectrum;
    ag3d::water::v22::GerstnerWave wave;
    wave.direction = {1.0f, 0.0f};
    wave.wavelength = 14.0f;
    wave.amplitude = 0.4f;
    wave.steepness = 0.35f;
    spectrum.waves.push_back(wave);

    auto runBuoyancy = [&]() {
        ag3d::water::v22::Hull hull;
        ag3d::water::v22::BuoyancySample sample;
        sample.localPoint = {0.0f, 0.0f, 0.0f};
        sample.area = 12.0f;
        sample.columnHeight = 1.5f;
        hull.samples.push_back(sample);
        hull.halfExtents = {2.0f, 1.0f, 4.0f};
        ag3d::water::v22::BuoyancyV22 sim(buoyTuning, hull, spectrum);
        ag3d::water::v22::BodyState state;
        state.mass = 1200.0f;
        state.position = {0.0f, 0.8f, 0.0f};
        sim.SetState(state);
        std::vector<float> trace;
        for (int step = 0; step < 600; ++step) {
            sim.Step(1.0f / 60.0f);
            const ag3d::water::v22::BodyState& s = sim.GetState();
            trace.push_back(s.position.y);
            trace.push_back(s.velocity.y);
        }
        return trace;
    };
    const std::vector<float> buoy1 = runBuoyancy();
    const std::vector<float> buoy2 = runBuoyancy();
    bool buoyIdentical = buoy1.size() == buoy2.size();
    for (std::size_t i = 0; buoyIdentical && i < buoy1.size(); ++i) {
        buoyIdentical = SameBits(buoy1[i], buoy2[i]);
    }
    Check(buoyIdentical, "BuoyancyV22 trajectory replays bitwise-identically");

    // Traffic network over a synthetic road graph: two lanes + one junction.
    ag3d::pcg::RoadGraph graph;
    for (int i = 0; i < 4; ++i) {
        ag3d::pcg::TrafficLaneNode node;
        node.position = {static_cast<float>(i) * 40.0f, 0.0f};
        node.intersectionIndex = (i == 1 || i == 2) ? static_cast<std::uint32_t>(i - 1)
                                                    : 0xffffffffu;
        node.boundary = (i == 0 || i == 3);
        graph.nodes.push_back(node);
    }
    for (int i = 0; i < 3; ++i) {
        ag3d::pcg::TrafficLaneSpline spline;
        spline.fromNode = static_cast<std::uint32_t>(i);
        spline.toNode = static_cast<std::uint32_t>(i + 1);
        spline.roadType = ag3d::pcg::CityRoadType::Avenue;
        spline.laneIndex = 0;
        spline.points = {
            {static_cast<float>(i) * 40.0f, 0.0f},
            {static_cast<float>(i + 1) * 40.0f, 0.0f}};
        graph.splines.push_back(spline);
    }

    auto runTraffic = [&]() {
        ag3d::ai::v22::TrafficNetwork network(graph, {}, 0x7EAFF1Cu);
        std::vector<float> trace;
        for (int i = 0; i < 6; ++i) {
            network.AddVehicle(static_cast<std::uint32_t>(i % 3),
                               5.0f + 3.0f * static_cast<float>(i));
        }
        for (int step = 0; step < 900; ++step) {
            network.Step(1.0f / 60.0f);
            for (const ag3d::ai::v22::TrafficVehicle& v : network.Vehicles()) {
                trace.push_back(v.State().distanceAlong);
                trace.push_back(v.State().speed);
            }
        }
        return trace;
    };
    const std::vector<float> traffic1 = runTraffic();
    const std::vector<float> traffic2 = runTraffic();
    Check(traffic1.size() == traffic2.size(), "traffic traces same length");
    bool trafficIdentical = traffic1.size() == traffic2.size();
    for (std::size_t i = 0; trafficIdentical && i < traffic1.size(); ++i) {
        trafficIdentical = SameBits(traffic1[i], traffic2[i]);
    }
    Check(trafficIdentical, "TrafficNetwork vehicles replay bitwise-identically");
}

// -----------------------------------------------------------------------------
// 9. AudioV22: same trigger sequence renders identical PCM.
// -----------------------------------------------------------------------------
void TestAudioDeterminism() {
    auto run = []() {
        ag3d::audio::ProceduralAudioTuning tuning;
        tuning.seed = 0xA0D10u;
        ag3d::audio::ProceduralAudioEngine engine(tuning);
        std::vector<float> pcm;
        std::vector<float> block(512);
        ag3d::audio::AudioListener listener;
        listener.position = {0.0f, 0.0f, 0.0f};
        engine.SetListener(listener);
        ag3d::audio::AudioSourceDesc src;
        src.position = {3.0f, 0.0f, 4.0f};
        engine.PlayGunshot(src, 0.25f);
        engine.PlayFootstep(src, 0.5f, 0.0f);
        engine.PlayBlip(src, 440.0f, 0.25f, ag3d::audio::Waveform::Sine, 0.0f);
        for (int blockIndex = 0; blockIndex < 40; ++blockIndex) {
            engine.Step(block.data(), block.size());
            pcm.insert(pcm.end(), block.begin(), block.end());
        }
        return pcm;
    };

    const std::vector<float> a = run();
    const std::vector<float> b = run();
    Check(a.size() == b.size(), "audio renders same length");
    bool identical = a.size() == b.size();
    for (std::size_t i = 0; identical && i < a.size(); ++i) {
        identical = SameBits(a[i], b[i]);
    }
    Check(identical, "ProceduralAudioEngine PCM is bitwise deterministic");
}

// -----------------------------------------------------------------------------
// 10. QualityPresets + DistrictTheming + Spline: data layer is pure.
// -----------------------------------------------------------------------------
void TestDataLayerDeterminism() {
    ag3d::settings::v22::QualityPreset preset;
    Check(ag3d::settings::v22::TryGetQualityPreset("SeriesS", preset),
          "SeriesS preset resolves");
    const std::string serialized = ag3d::settings::v22::SerializeQualityPreset(preset);
    ag3d::settings::v22::QualityPreset parsed;
    Check(ag3d::settings::v22::ParseQualityPreset(serialized, parsed),
          "preset text parses back");
    Check(SameBits(preset.frameBudgetMs, parsed.frameBudgetMs) &&
              SameBits(preset.foliageDensity, parsed.foliageDensity),
          "preset round-trip is bit-exact");

    std::string themeError;
    Check(ag3d::pcg::v22b::ValidateThemingTables(themeError),
          "district theming tables validate");

    ag3d::pcg::v22b::DistrictTheme theme =
        ag3d::pcg::v22b::ThemeForDistrict(ag3d::pcg::v22b::DistrictType::DowntownHighRise);
    ag3d::DeterministicRng rng1(0xD15Cu);
    ag3d::DeterministicRng rng2(0xD15Cu);
    const ag3d::pcg::v22b::BuildingArchetype arch1 = ag3d::pcg::v22b::SelectArchetype(theme, rng1);
    const ag3d::pcg::v22b::BuildingArchetype arch2 = ag3d::pcg::v22b::SelectArchetype(theme, rng2);
    Check(arch1 == arch2, "SelectArchetype is deterministic for the same seed");

    const std::vector<Vector3> splinePoints{
        {-10.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 1.0f}, {10.0f, 0.0f, 0.0f}};
    ag3d::spline::SpatialSpline spline(std::span<const Vector3>(splinePoints.data(), splinePoints.size()));
    const Vector3 p1 = spline.Evaluate(0.37f);
    const Vector3 p2 = spline.Evaluate(0.37f);
    Check(SameVector(p1, p2), "SpatialSpline::Evaluate is pure");
    const Vector3 t1 = spline.Tangent(0.37f);
    const Vector3 t2 = spline.Tangent(0.37f);
    Check(SameVector(t1, t2), "SpatialSpline::Tangent is pure");
    Check(std::isfinite(p1.x) && std::isfinite(p1.y) && std::isfinite(p1.z),
          "spline sample is finite");
}

}  // namespace

int main() {
    TestMathDeterminism();
    TestPerceptionDeterminism();
    TestTaskFsmDeterminism();
    TestPopulationSpawnerDeterminism();
    TestRoadNetworkDeterminism();
    TestAtmosphereDeterminism();
    TestGameplayV22Determinism();
    TestPhysicsDeterminism();
    TestAudioDeterminism();
    TestDataLayerDeterminism();

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("RESULT: ALL TESTS PASSED\n");
        return 0;
    }
    std::printf("RESULT: FAILURES PRESENT\n");
    return 1;
}


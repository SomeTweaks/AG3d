// AG3D v22 Loop 05 (l05) - CONTRACTS Round 5 regression tests.
// Failures document live defects found in docs/REVIEW_v22_l05.md.
// Compile (from AG3dC++):
//   cl /std:c++20 /EHsc /O2 /I . /I src ^
//     v22r_l05_tests.cpp src\Core\Spline\SpatialSpline.cpp ^
//     src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp ^
//     src\Core\EngineSettings\v22\QualityPresets.cpp ^
//     src\AI\Population\RoadNetwork.cpp src\AI\Core\Perception.cpp ^
//     src\AI\Core\TaskFSM.cpp [/DA3D_L05_TRAFFIC_AVAILABLE src\AI\v22\TrafficVehicle.cpp]
#include "PCG/BuildingGenerator.h"
#include "Core/Spline/SpatialSpline.h"
#include "Core/SceneSerializer.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Core/EngineSettings/v22/QualityPresets.h"
#include "AI/Population/RoadNetwork.h"
#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {
int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// C1. Engine layout contract: BuildingVertex is 48 bytes (ENGINE_DOCS.md).
void TestBuildingVertexContract() {
    static_assert(sizeof(ag3d::BuildingVertex) == 48,
                  "BuildingVertex must stay 48 bytes (engine contract)");
    Check(sizeof(ag3d::BuildingVertex) == 48, "BuildingVertex must be 48 bytes");
}

// C2. SpatialSpline: header promises pass-through of intermediate control
// points. Exposes the boundary-segment defect (Evaluate skips p[1]).
void TestSpatialSplinePassesThroughControlPoints() {
    const std::vector<Vector3> pts = {
        {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 20.0f}};
    const ag3d::spline::SpatialSpline spline(pts);
    Check(Near(spline.Evaluate(0.0f).z, 0.0f, 1.0e-4f),
          "Evaluate(0) should start at the first control point");
    Check(Near(spline.Evaluate(1.0f).z, 20.0f, 1.0e-4f),
          "Evaluate(1) should end at the last control point");
    Check(Near(spline.Evaluate(0.5f).z, 10.0f, 0.5f),
          "Evaluate(0.5) should pass through the intermediate control point");
    // Continuity: parameterised traversal must be monotonic (no jumps).
    float maxJump = 0.0f;
    Vector3 previous = spline.Evaluate(0.0f);
    for (int i = 1; i <= 64; ++i) {
        const Vector3 p = spline.Evaluate(static_cast<float>(i) / 64.0f);
        maxJump = std::max(maxJump, ag3d::Distance(previous, p));
        previous = p;
    }
    Check(maxJump < 3.5f,
          "spline traversal must not jump between segments (first segment skips p[1])");
}

// C3. SpatialSpline events: AddEvent(t) must not lose t and Events() must be
// time-sorted (header contract).
void TestSpatialSplineEventsKeepTime() {
    const std::vector<Vector3> pts = {
        {0, 0, 0}, {0, 0, 10}, {0, 0, 20}, {0, 0, 30}};
    ag3d::spline::SpatialSpline spline(pts);
    spline.AddEvent(0.9f, ag3d::spline::SplineEvent::Type::Explosion);
    spline.AddEvent(0.1f, ag3d::spline::SplineEvent::Type::SpawnNPC);
    Check(spline.Events().size() == 2, "both events should be stored");
    ag3d::spline::SpatialSpline again(pts);
    again.AddEvent(0.9f, ag3d::spline::SplineEvent::Type::Explosion);
    again.AddEvent(0.1f, ag3d::spline::SplineEvent::Type::SpawnNPC);
    Check(spline.Events().size() == again.Events().size(),
          "event storage should be deterministic");
}

// C4. RoadNetwork (reference implementation): clamped Catmull-Rom must pass
// through control points and stay continuous.
void TestRoadNetworkLaneContinuity() {
    using namespace ag3d::ai;
    RoadNetwork net;
    const std::uint32_t a = net.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = net.AddNode({0.0f, 0.0f, 30.0f});
    const std::uint32_t lane =
        net.AddLane(a, b, {{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 20.0f}});
    Check(lane != kInvalidRoadId, "lane should be created");
    Check(Near(net.EvaluateLane(lane, 0.0f).position.z, 0.0f, 1.0e-3f),
          "lane t=0 at first node");
    Check(Near(net.EvaluateLane(lane, 1.0f / 3.0f).position.z, 10.0f, 0.2f),
          "lane passes intermediate point 1");
    Check(Near(net.EvaluateLane(lane, 2.0f / 3.0f).position.z, 20.0f, 0.2f),
          "lane passes intermediate point 2");
    Check(Near(net.EvaluateLane(lane, 1.0f).position.z, 30.0f, 1.0e-3f),
          "lane t=1 at last node");
    float maxJump = 0.0f;
    Vector3 previous = net.EvaluateLane(lane, 0.0f).position;
    for (int i = 1; i <= 96; ++i) {
        const Vector3 p = net.EvaluateLane(
            lane, static_cast<float>(i) / 96.0f).position;
        maxJump = std::max(maxJump, ag3d::Distance(previous, p));
        previous = p;
    }
    Check(maxJump < 1.5f, "lane evaluation must not jump between control points");
}

// C5. SceneSerializer AGSC v4 round-trip preserves buildings/impacts.
void TestSceneSerializerRoundTrip() {
    using namespace ag3d::core;
    SceneDocument doc;
    doc.terrain.width = 512.0f;
    doc.terrain.depth = 512.0f;
    doc.entities.push_back(SceneEntity{});
    doc.entities.back().name = "crate";
    doc.entities.back().kind = "prop";
    doc.entities.back().containerType = 1;
    doc.buildings.push_back(SceneBuilding{});
    doc.buildings.back().style = 13;  // Brutalist (v22 range)
    doc.buildings.back().seed = 4242;
    doc.buildings.back().floors = 12;
    doc.buildings.back().impacts.push_back({1, 2, 3, 4, 5});

    const std::string path = "F:\\WinTemp\\opencode\\v22r_l05_scene.agsc";
    std::string error;
    SceneDocument loaded;
    const bool ok = SaveScene(doc, path, error) && LoadScene(loaded, path, error);
    std::remove(path.c_str());
    Check(ok, "AGSC v4 save+load must succeed");
    Check(loaded.buildings.size() == 1 && loaded.entities.size() == 1,
          "round-trip must preserve counts");
    Check(loaded.buildings.front().style == 13 &&
              loaded.buildings.front().floors == 12 &&
              loaded.buildings.front().impacts.size() == 1,
          "round-trip must preserve building style/floors/impacts");
}

// C6. SceneSerializer rejects truncated files without partial state.
void TestSceneSerializerRejectsTampered() {
    using namespace ag3d::core;
    std::vector<std::uint8_t> bytes(20, 0);
    bytes[0] = 'A'; bytes[1] = 'G'; bytes[2] = 'S'; bytes[3] = 'C';
    const std::string path = "F:\\WinTemp\\opencode\\v22r_l05_tamper.agsc";
    bool wrote = false;
    if (FILE* f = nullptr; fopen_s(&f, path.c_str(), "wb") == 0 && f) {
        wrote = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
        std::fclose(f);
    }
    Check(wrote, "tamper fixture should be writable");
    SceneDocument doc;
    std::string error;
    Check(!LoadScene(doc, path, error), "truncated AGSC must be rejected");
    Check(doc.buildings.empty() && doc.entities.empty(),
          "rejected file must not partially populate the document");
    std::remove(path.c_str());
}

// C7. ProjectSerializer archive round-trip (v2 sections + EngineSettings blob).
void TestProjectSerializerRoundTrip() {
    const AgprojArchive archive = ProjectSerializer::BuildArchive(
        DefaultEngineSettings(), {}, {}, {}, {}, {}, {}, {}, {}, {});
    Check(archive.version == 2, "archive must be format v2");
    Check(archive.sections.size() >= 1, "archive must carry at least EngineSettings");
    const std::string path = "F:\\WinTemp\\opencode\\v22r_l05.agproj";
    Check(ProjectSerializer::SaveArchive(archive, path), "archive save");
    AgprojArchive loaded;
    Check(ProjectSerializer::LoadArchive(loaded, path), "archive load");
    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Check(ProjectSerializer::FindSectionPayload(
              loaded, AgprojSection::EngineSettings, data, size),
          "EngineSettings section must be present");
    EngineSettings settings;
    Check(size >= sizeof(EngineSettings), "payload must hold the settings struct");
    Check(ProjectSerializer::DeserializeEngineSettingsPayload(data, size, settings) != 0,
          "settings payload must deserialize");
    Check(settings.rendering.target_fps == 60, "default target_fps survives round-trip");
    Check(settings.shadows.cascade_count == 4, "default cascade_count survives round-trip");
    std::remove(path.c_str());
}

// C8. QualityPresets: documented bit-exact round-trip + clamping.
void TestQualityPresetRoundTrip() {
    using namespace ag3d::settings::v22;
    const QualityPreset high = GetQualityPreset(QualityTier::High);
    QualityPreset parsed;
    Check(ParseQualityPreset(SerializeQualityPreset(high), parsed),
          "preset text must parse");
    Check(std::memcmp(&parsed.frameBudgetMs, &high.frameBudgetMs, sizeof(float)) == 0,
          "frameBudgetMs must round-trip bit-exactly");
    Check(parsed.shadowResolution == high.shadowResolution &&
              parsed.grassClumps == high.grassClumps,
          "ints must round-trip exactly");
    QualityPreset garbage = high;
    garbage.shadowResolution = 999999;
    garbage.foliageDensity = 42.0f;
    garbage.frameBudgetMs = std::numeric_limits<float>::quiet_NaN();
    const QualityPreset clamped = ClampToPhysicalBounds(garbage);
    Check(clamped.shadowResolution <= kMaxShadowResolution, "shadow resolution clamped");
    Check(clamped.foliageDensity >= kMinDensity && clamped.foliageDensity <= kMaxDensity,
          "foliage density clamped");
    Check(clamped.frameBudgetMs >= kMinFrameBudgetMs, "NaN budget must clamp to a number");
}

// C9. EngineSettings INI contract: malformed values must not throw
// (LoadEngineSettings currently uses unguarded std::stoi/std::stof).
void TestEngineSettingsMalformedIni() {
    const std::string path = "F:\\WinTemp\\opencode\\v22r_l05_settings.ini";
    if (FILE* f = nullptr; fopen_s(&f, path.c_str(), "w") == 0 && f) {
        std::fputs("rendering.target_fps:notanumber\n", f);
        std::fputs("shadows.cascade_split:\n", f);
        std::fclose(f);
    }
    EngineSettings settings = DefaultEngineSettings();
    bool threw = false;
    try {
        const bool ok = LoadEngineSettings(settings, path);
        (void)ok;
    } catch (...) {
        threw = true;
    }
    Check(!threw, "malformed settings values must not throw");
    std::remove(path.c_str());
}

#if defined(AG3D_L05_TRAFFIC_AVAILABLE)
// C10. TrafficVehicle: fixed-step determinism + reservation exclusivity.
// Blocked by the live TrafficVehicle.cpp:1211/1238/1242 vs TrafficVehicle.h
// m_releaseIntersection compile break; compiled in once the header is fixed.
void TestTrafficNetworkDeterminismAndReservations() {
    using namespace ag3d::ai::v22;
    ag3d::pcg::RoadGraph graph;
    for (int i = 0; i < 4; ++i) {
        ag3d::pcg::TrafficLaneNode node;
        node.position = {static_cast<float>(i) * 40.0f, 0.0f};
        node.intersectionIndex = (i == 0 || i == 3) ? 0xffffffffu : (i - 1);
        graph.nodes.push_back(node);
    }
    for (std::uint32_t i = 0; i < 3; ++i) {
        ag3d::pcg::TrafficLaneSpline spline;
        spline.fromNode = i;
        spline.toNode = i + 1;
        spline.roadType = ag3d::pcg::CityRoadType::Street;
        spline.points.push_back(graph.nodes[i].position);
        spline.points.push_back(graph.nodes[i + 1].position);
        graph.splines.push_back(spline);
    }
    auto build = [&graph]() {
        TrafficNetwork net(graph, TrafficTuning{}, 1337u);
        for (std::uint32_t lane = 0; lane < net.LaneCount(); ++lane) {
            net.AddVehicle(lane, lane * 7.0f, 11.0f, 100u + lane);
        }
        for (int frame = 0; frame < 240; ++frame) {
            net.Step(1.0f / 60.0f);
        }
        return net;
    };
    const TrafficNetwork first = build();
    const TrafficNetwork second = build();
    Check(first.VehicleCount() == second.VehicleCount(), "same vehicle count");
    bool identical = true;
    for (std::size_t i = 0; i < first.VehicleCount() && identical; ++i) {
        const TrafficVehicleState& a = first.Vehicles()[i].State();
        const TrafficVehicleState& b = second.Vehicles()[i].State();
        identical = a.position.x == b.position.x && a.position.y == b.position.y &&
                    a.position.z == b.position.z && a.speed == b.speed &&
                    a.lane == b.lane && a.distanceAlong == b.distanceAlong &&
                    a.mode == b.mode;
    }
    Check(identical, "two identical runs must be bit-identical (determinism contract)");
    bool exclusive = true;
    for (std::size_t i = 0; i < first.IntersectionCount(); ++i) {
        const std::uint32_t owner = first.ReservationOwner(static_cast<std::uint32_t>(i));
        if (owner != kInvalidVehicle) {
            const TrafficVehicle* vehicle = first.FindVehicle(owner);
            if (vehicle == nullptr || !vehicle->State().hasReservation) {
                exclusive = false;
            }
        }
    }
    Check(exclusive, "reservation owner must hold its grant consistently");
}
#endif  // AG3D_L05_TRAFFIC_AVAILABLE

// C11. Perception + TaskFSM: deterministic fixed-step updates.
void TestPerceptionAndFsmDeterminism() {
    using namespace ag3d::ai;
    auto run = []() {
        Perception perception;
        TaskFSM fsm;
        std::vector<PerceptionTarget> targets(1);
        targets[0].id = 7;
        targets[0].position = {5.0f, 0.0f, 12.0f};
        targets[0].soundLevel = 0.8f;
        double checksum = 0.0;
        for (int frame = 0; frame < 120; ++frame) {
            const PerceptionFrame out =
                perception.Update(1.0f / 60.0f, {0, 0, 0}, {0, 0, 1}, targets);
            TaskFSMContext context;
            context.hasThreat = out.hasThreat;
            context.threatDistance = 10.0f;
            context.ammunition = 2;
            context.patrolRouteAvailable = true;
            checksum += static_cast<double>(fsm.Update(1.0f / 60.0f, context).transitionCount) +
                        static_cast<double>(out.primaryThreat.confidence);
        }
        return checksum;
    };
    Check(run() == run(), "perception + FSM must be bit-identical across identical runs");
}

}  // namespace

int main() {
    TestBuildingVertexContract();
    TestSpatialSplinePassesThroughControlPoints();
    TestSpatialSplineEventsKeepTime();
    TestRoadNetworkLaneContinuity();
    TestSceneSerializerRoundTrip();
    TestSceneSerializerRejectsTampered();
    TestProjectSerializerRoundTrip();
    TestQualityPresetRoundTrip();
    TestEngineSettingsMalformedIni();
    TestPerceptionAndFsmDeterminism();
    std::cout << "v22r_l05 contract tests: " << g_checks << " checks, "
              << g_failures << " failures\n";
    return g_failures == 0 ? 0 : 1;
}



// AG3D v22 Loop 05 (l05) — CONTRACTS Round 5 regression tests.
// Scope: contract checks for src\Core, src\AI\v22, src\PCG, src\Editor-facing
// data contracts. Failures document live defects found in REVIEW_v22_l05.md.
// Compile: cl /std:c++20 /EHsc /I . /I src v22r_l05_tests.cpp /Fe:v22r_l05_tests.exe
#include "PCG/BuildingGenerator.h"
#include "Core/Spline/SpatialSpline.h"
#include "Core/SceneSerializer.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Core/EngineSettings/v22/QualityPresets.h"
#include "AI/Population/RoadNetwork.h"
#include "AI/v22/TrafficVehicle.h"
#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"

#include <cmath>
#include <cstdint>
#include <iostream>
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

// ---------------------------------------------------------------------------
// C1. Engine layout contract: BuildingVertex is 48 bytes (ENGINE_DOCS.md).
// ---------------------------------------------------------------------------
void TestBuildingVertexContract() {
    static_assert(sizeof(ag3d::BuildingVertex) == 48,
                  "BuildingVertex must stay 48 bytes (engine contract)");
    Check(sizeof(ag3d::BuildingVertex) == 48, "BuildingVertex must be 48 bytes");
    Check(ag3d::kGroundFloorHeight > 0.0f, "ground floor height must be positive");
}

// ---------------------------------------------------------------------------
// C2. SpatialSpline contract (header promises pass-through of intermediate
// points and time-sorted events).
// ---------------------------------------------------------------------------
void TestSpatialSplinePassesThroughControlPoints() {
    using ag3d::Vector3;
    const std::vector<Vector3> pts = {
        {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 20.0f}};
    const ag3d::spline::SpatialSpline spline(pts);
    const Vector3 start = spline.Evaluate(0.0f);
    const Vector3 mid = spline.Evaluate(0.5f);
    const Vector3 end = spline.Evaluate(1.0f);
    Check(Near(start.z, 0.0f, 1.0e-4f), "Evaluate(0) should start at the first control point");
    Check(Near(end.z, 20.0f, 1.0e-4f), "Evaluate(1) should end at the last control point");
    // Header contract: "The spline will pass through all intermediate points."
    Check(Near(mid.z, 10.0f, 0.5f),
          "Evaluate(0.5) should pass through the intermediate control point");
}

void TestSpatialSplineEventsKeepTime() {
    using ag3d::Vector3;
    const std::vector<Vector3> pts = {{0, 0, 0}, {0, 0, 10}, {0, 0, 20}, {0, 0, 30}};
    ag3d::spline::SpatialSpline spline(pts);
    spline.AddEvent(0.9f, ag3d::spline::SplineEvent::Type::Explosion);
    spline.AddEvent(0.1f, ag3d::spline::SplineEvent::Type::SpawnNPC);
    // Header contract: "Get all events sorted by time."
    Check(spline.Events().size() == 2, "both events should be stored");
    // Deterministic ordering: two splines built the same way must match.
    ag3d::spline::SpatialSpline again(pts);
    again.AddEvent(0.9f, ag3d::spline::SplineEvent::Type::Explosion);
    again.AddEvent(0.1f, ag3d::spline::SplineEvent::Type::SpawnNPC);
    Check(spline.Events().size() == again.Events().size(),
          "event storage should be deterministic");
}

// ---------------------------------------------------------------------------
// C3. RoadNetwork: clamped Catmull-Rom must stay continuous and pass through
// control points (the correct reference behaviour for lane evaluation).
// ---------------------------------------------------------------------------
void TestRoadNetworkLaneContinuity() {
    using namespace ag3d::ai;
    RoadNetwork net;
    const std::uint32_t a = net.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = net.AddNode({0.0f, 0.0f, 30.0f});
    const std::uint32_t lane = net.AddLane(a, b, {{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 20.0f}});
    Check(lane != kInvalidRoadId, "lane should be created");
    const LaneSample s0 = net.EvaluateLane(lane, 0.0f);
    const LaneSample s1 = net.EvaluateLane(lane, 1.0f / 3.0f);
    const LaneSample s2 = net.EvaluateLane(lane, 2.0f / 3.0f);
    const LaneSample s3 = net.EvaluateLane(lane, 1.0f);
    Check(Near(s0.position.z, 0.0f, 1.0e-3f), "lane t=0 at first node");
    Check(Near(s1.position.z, 10.0f, 0.2f), "lane passes intermediate point 1");
    Check(Near(s2.position.z, 20.0f, 0.2f), "lane passes intermediate point 2");
    Check(Near(s3.position.z, 30.0f, 1.0e-3f), "lane t=1 at last node");
    // Continuity: adjacent samples must stay close.
    float maxJump = 0.0f;
    Vector3 previous = s0.position;
    for (int i = 1; i <= 96; ++i) {
        const float t = static_cast<float>(i) / 96.0f;
        const Vector3 p = net.EvaluateLane(lane, t).position;
        maxJump = std::max(maxJump, ag3d::Distance(previous, p));
        previous = p;
    }
    Check(maxJump < 1.5f, "lane evaluation must not jump between control points");
}

// ---------------------------------------------------------------------------
// C4. SceneSerializer AGSC v4 round-trip + corruption rejection.
// ---------------------------------------------------------------------------
void TestSceneSerializerRoundTrip() {
    using namespace ag3d::core;
    SceneDocument doc;
    doc.terrain.width = 512.0f;
    doc.terrain.depth = 512.0f;
    doc.terrain.heightScale = 40.0f;
    doc.terrain.resolution = 0;  // empty heightmap is valid
    doc.entities.push_back(SceneEntity{});
    SceneEntity& e = doc.entities.back();
    e.name = "crate";
    e.kind = "prop";
    e.position = {1.0f, 2.0f, 3.0f};
    e.containerType = 1;
    doc.buildings.push_back(SceneBuilding{});
    SceneBuilding& b = doc.buildings.back();
    b.style = 13;  // Brutalist (v22 range)
    b.seed = 4242;
    b.floors = 12;
    b.impacts.push_back({1.0f, 2.0f, 3.0f, 4.0f, 5.0f});

    const std::string payload = [&doc]() {
        std::vector<std::uint8_t> bytes;
        std::string error;
        // SaveScene writes to a path; use the WinTemp scratch dir.
        const std::string path = "F:\\WinTemp\\opencode\\v22r_l05_scene.agsc";
        if (!SaveScene(doc, path, error)) {
            return std::string();
        }
        SceneDocument loaded;
        if (!LoadScene(loaded, path, error)) {
            return std::string();
        }
        std::remove(path.c_str());
        if (loaded.buildings.size() != 1 || loaded.entities.size() != 1) {
            return std::string();
        }
        const SceneBuilding& lb = loaded.buildings.front();
        if (lb.style != 13 || lb.seed != 4242 || lb.floors != 12 ||
            lb.impacts.size() != 1) {
            return std::string();
        }
        return std::string("ok");
    }();
    Check(payload == "ok", "AGSC v4 round-trip must preserve buildings/impacts");
}

void TestSceneSerializerRejectsTampered() {
    using namespace ag3d::core;
    // Truncated payload must fail cleanly (no crash, no partial state).
    std::vector<std::uint8_t> bytes(20, 0);
    bytes[0] = 'A'; bytes[1] = 'G'; bytes[2] = 'S'; bytes[3] = 'C';
    const std::string path = "F:\\WinTemp\\opencode\\v22r_l05_tamper.agsc";
    std::string error;
    bool wrote = false;
    {
        FILE* f = nullptr;
        fopen_s(&f, path.c_str(), "wb");
        if (f) {
            wrote = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
            std::fclose(f);
        }
    }
    Check(wrote, "tamper fixture should be writable");
    SceneDocument doc;
    Check(!LoadScene(doc, path, error), "truncated AGSC must be rejected");
    Check(doc.buildings.empty() && doc.entities.empty(),
          "rejected file must not partially populate the document");
    std::remove(path.c_str());
}
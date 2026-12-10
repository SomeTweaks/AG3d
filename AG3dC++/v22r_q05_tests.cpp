// =============================================================================
//  v22r_q05_tests.cpp  —  AG3D v22, audit round q05 (contracts, round 7)
//
//  Scope of THIS suite (auditor: q05):
//    * src/Core/Spline/SpatialSpline  — spline endpoint / segment-mapping /
//      tube-query contracts (S-Q05-1 .. S-Q05-4)
//    * src/AI/Population/RoadNetwork  — traffic-light phase + wrap contracts
//    * ModelHierarchy.h Mat4          — LH perspective matrix field contract
//    * LPPE (device-free)             — build threshold + SelectLevel arg
//      validation + LOD monotonicity
//    * quantization lattice (reference copy of the v22 event-hash contract)
//
//  Style: self-contained, own main(), no framework (repo convention).
//  Contract tests are split into GREEN (must pass — regression guards) and
//  RED (documented live violations; the suite reports them and exits 1 so
//  the failing suite *is* the audit signal). Fix the engine, run again.
//
//  Build (MSVC x64, device-free — no D3D12 device needed):
//    cl /nologo /std:c++20 /EHsc /I src v22r_q05_tests.cpp ^
//       src\Core\Spline\SpatialSpline.cpp src\AI\Population\RoadNetwork.cpp
// =============================================================================

#include "Core/Spline/SpatialSpline.h"

#include "AI/AIMath.h"
#include "AI/Population/RoadNetwork.h"

#include "ModelHierarchy.h"
#include "LPPE.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

namespace {

int g_failures = 0;
int g_green = 0;
int g_red = 0;

void Expect(bool condition, const char* tag, const char* message, bool isRed) {
    if (!condition) {
        std::printf("FAIL [%s] %s\n", tag, message);
        ++g_failures;
        if (isRed) ++g_red; else ++g_green;
        return;
    }
    if (isRed) ++g_green;  // a red check that passes = violation fixed
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

// -----------------------------------------------------------------------------
// Reference copy of the v22 event-hash quantization lattice
// (src/Gameplay/Weapons/v22/BallisticsV22.h QuantizeBallistic contract).
// -----------------------------------------------------------------------------
std::int32_t ReferenceQuantize1024(float value) noexcept {
    if (!std::isfinite(value)) {
        return 0;
    }
    const float clamped = std::clamp(value, -1048576.0f, 1048576.0f) * 1024.0f;
    return static_cast<std::int32_t>(std::lround(clamped));
}

void TestQuantizeLattice() {
    // Non-finite input collapses to 0 (hash stability contract).
    Expect(ReferenceQuantize1024(std::numeric_limits<float>::quiet_NaN()) == 0,
           "Q1", "NaN quantizes to 0", false);
    Expect(ReferenceQuantize1024(std::numeric_limits<float>::infinity()) == 0,
           "Q1", "+inf quantizes to 0", false);
    // Lattice is 1/1024: values inside one cell share a hash id.
    Expect(ReferenceQuantize1024(0.0004f) == ReferenceQuantize1024(0.0006f),
           "Q2", "values within one 1/1024 cell hash equal", false);
    Expect(ReferenceQuantize1024(0.5f) == 512, "Q2", "0.5 -> 512", false);
    // Clamp bounds keep the hash total bounded.
    Expect(ReferenceQuantize1024(2.0e9f) ==
           ReferenceQuantize1024(1048576.0f), "Q3", "clamped high", false);
    Expect(ReferenceQuantize1024(-2.0e9f) ==
           ReferenceQuantize1024(-1048576.0f), "Q3", "clamped low", false);
    // Monotonic across cells (deterministic tie-break contract).
    Expect(ReferenceQuantize1024(1.0f) < ReferenceQuantize1024(2.0f),
           "Q4", "monotonic", false);
}

// -----------------------------------------------------------------------------
// SpatialSpline — GREEN contracts (must hold).
// -----------------------------------------------------------------------------
void TestSplineGreen() {
    const std::vector<ag3d::Vector3> pts = {
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {2.0f, 0.0f, 0.0f},
        {3.0f, 0.0f, 0.0f},
    };
    ag3d::spline::SpatialSpline spline(pts);

    // Endpoint contract: the curve starts on the first and ends on the last
    // control point (documented in SpatialSpline.h).
    const ag3d::Vector3 atStart = spline.Evaluate(0.0f);
    const ag3d::Vector3 atEnd = spline.Evaluate(1.0f);
    Expect(Near(atStart.x, 0.0f) && Near(atStart.z, 0.0f),
           "S-G1", "Evaluate(0) == first control point", false);
    Expect(Near(atEnd.x, 3.0f) && Near(atEnd.z, 0.0f),
           "S-G1", "Evaluate(1) == last control point", false);

    // Events: AddEvent stores the normalized time and Events() is sorted by
    // time (live behaviour since the placeholder comparator was removed).
    spline.AddEvent(0.75f, ag3d::spline::SplineEvent::Type::Explosion);
    spline.AddEvent(0.25f, ag3d::spline::SplineEvent::Type::SpawnNPC);
    spline.AddEvent(0.50f, ag3d::spline::SplineEvent::Type::DeliveryPoint);
    const std::vector<ag3d::spline::SplineEvent> events = spline.Events();
    Expect(events.size() == 3, "S-G2", "three events stored", false);
    bool sortedByTime = events.size() == 3;
    for (std::size_t i = 1; sortedByTime && i < events.size(); ++i) {
        sortedByTime = events[i - 1].t <= events[i].t;
    }
    Expect(sortedByTime, "S-G2", "events sorted by stored time", false);

    // ClosestTime returns a clamped t and genuinely reduces distance.
    float t = -1.0f;
    const bool found = spline.ClosestTime({2.1f, 0.0f, 0.2f}, t);
    Expect(found, "S-G3", "ClosestTime succeeds on a real spline", false);
    Expect(t >= 0.0f && t <= 1.0f, "S-G3", "ClosestTime t within [0,1]", false);
    if (found) {
        const ag3d::Vector3 closest = spline.Evaluate(t);
        const float best = std::fabs(closest.x - 2.1f);
        Expect(best <= 0.35f, "S-G3", "ClosestTime lands near the query point",
               false);
    }
}

// -----------------------------------------------------------------------------
// SpatialSpline — RED contracts (documented v22r_q05 violations).
// -----------------------------------------------------------------------------
void TestSplineRed() {
    const std::vector<ag3d::Vector3> pts = {
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {2.0f, 0.0f, 0.0f},
        {3.0f, 0.0f, 0.0f},
    };
    ag3d::spline::SpatialSpline spline(pts);

    // S-Q05-1: the FIRST segment must interpolate [p0 -> p1]. The live
    // PointOnSegment/tangent 'seg == 0' branch pins p2 = p[2], so segment 0
    // spans [p0 -> p2] instead: p1 is only reached at t = 1/(n-1) where the
    // LAST branch (fixed) takes over, producing a C0 jump at the seam and a
    // double visit of p2. Probe: just below the seam the curve must already
    // be near p1, not near p2.
    const float seam = 1.0f / 3.0f;
    const ag3d::Vector3 beforeSeam = spline.Evaluate(seam - 1.0e-3f);
    const ag3d::Vector3 atSeam = spline.Evaluate(seam);
    Expect(Near(beforeSeam.x, 1.0f, 0.05f),
           "S-Q05-1",
           "first segment ends on p[1] (live: runs to p[2], jump at seam)",
           true);
    Expect(Near(atSeam.x, beforeSeam.x, 0.05f),
           "S-Q05-1",
           "no C0 discontinuity at the first segment seam",
           true);

    // S-Q05-2: SegmentCount()/GetSegment() must describe the same (n-1)
    // segments Evaluate() walks. Live m_segments = 2*(n-1), so the upper
    // half of the documented range returns zero vectors and the i/2 point
    // mapping disagrees with Evaluate's seg_index = i mapping.
    const std::size_t segments = spline.SegmentCount();
    Expect(segments == pts.size() - 1,
           "S-Q05-2",
           "SegmentCount() == control point count - 1 (live: 2x over-report)",
           true);
    if (segments >= 1) {
        ag3d::Vector3 a, b;
        spline.GetSegment(segments - 1, a, b);
        Expect(Near(a.x, 2.0f) && Near(b.x, 3.0f),
               "S-Q05-2",
               "GetSegment(last) returns the real last segment (live: zeros)",
               true);
    }

    // S-Q05-3: QueryRadius is documented as a tube search around the spline
    // but takes NO query position; it just samples spline points near their
    // own segment midpoints, counts them even when out_points is full and
    // ignores max_t. Minimum viable contract here: the sampled points it
    // returns must lie ON the spline and count must never exceed the
    // output capacity.
    std::vector<ag3d::Vector3> hits(4);
    const std::size_t count = spline.QueryRadius(0.5f, hits, 0.5f);
    Expect(count <= hits.size(),
           "S-Q05-3",
           "QueryRadius never reports more hits than out_points capacity",
           true);
    bool onSpline = true;
    for (std::size_t i = 0; i < std::min(count, hits.size()); ++i) {
        onSpline = onSpline && Near(hits[i].z, 0.0f, 1.0e-4f);
    }
    Expect(onSpline, "S-Q05-3", "QueryRadius samples lie on the spline", true);
}

// -----------------------------------------------------------------------------
// RoadNetwork traffic-light phase contract (GREEN).
// -----------------------------------------------------------------------------
void TestTrafficLightsGreen() {
    ag3d::ai::RoadNetwork network;
    const std::uint32_t a = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t lane = network.AddLane(a, b, {}, 3.5f, 12.0f);
    ag3d::ai::RoadLane* lanePtr = network.FindLane(lane);
    Expect(lanePtr != nullptr, "TL-G1", "lane exists", false);
    if (lanePtr != nullptr) {
        lanePtr->axis = ag3d::ai::LaneAxis::NorthSouth;
    }

    ag3d::ai::TrafficLightTiming timing;
    timing.greenSeconds = 5.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;
    const std::uint32_t intersection =
        network.AddIntersection(b, {lane}, {}, timing);

    // Phase 0: NS green, EW red.
    Expect(network.LightForLane(lane) == ag3d::ai::TrafficLightState::Green,
           "TL-G2", "NS green at phase 0", false);

    // Inside the all-red window the lane must NOT be green.
    network.UpdateTrafficLights(timing.greenSeconds + timing.yellowSeconds +
                                0.5f);
    Expect(network.LightForLane(lane) == ag3d::ai::TrafficLightState::Red,
           "TL-G2", "NS red during its all-red window", false);

    // Update() must wrap the timer into [0, cycle): the phase stays valid
    // after an arbitrary number of updates (no drift out of range).
    for (int i = 0; i < 1000; ++i) {
        network.UpdateTrafficLights(0.373f);
        const ag3d::ai::TrafficLightState state = network.LightForLane(lane);
        Expect(state == ag3d::ai::TrafficLightState::Green ||
               state == ag3d::ai::TrafficLightState::Yellow ||
               state == ag3d::ai::TrafficLightState::Red,
               "TL-G3", "light state always valid after wrap", false);
    }
    (void)intersection;
}

// -----------------------------------------------------------------------------
// ModelHierarchy Mat4 (GREEN) — LH perspective field contract. Pins the
// ModelHierarchy.h:90 duplicate-assignment line: m[3][0] is written twice and
// m[3][1] never, which today is harmless only because Mat4 zero-initialises.
// -----------------------------------------------------------------------------
void TestMat4Perspective() {
    const ag3d::Mat4 proj =
        ag3d::Mat4::PerspectiveFovLH(1.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    Expect(proj.m[2][3] == 1.0f, "M-G1", "LH projection: row2 col3 == 1", false);
    Expect(Near(proj.m[3][2], -0.1f * (100.0f / (100.0f - 0.1f)), 1.0e-4f),
           "M-G1", "LH projection: -zn * d at row3 col2", false);
    Expect(proj.m[3][0] == 0.0f, "M-G2", "row3 col0 must be zero "
           "(live: assigned twice, dead store)", true);
    Expect(proj.m[3][1] == 0.0f, "M-G2", "row3 col1 must be zero "
           "(live: never assigned, only zero-init saves it)", true);
}

// -----------------------------------------------------------------------------
// LPPE device-free contracts (GREEN).
// -----------------------------------------------------------------------------
ag3d::ModelHierarchy MakeGrid(std::uint32_t side) {
    ag3d::ModelHierarchy hierarchy;
    hierarchy.name = "v22r_q05 grid";
    ag3d::SubMesh subMesh;
    for (std::uint32_t z = 0; z <= side; ++z) {
        for (std::uint32_t x = 0; x <= side; ++x) {
            ag3d::VertexLayout vertex{};
            vertex.position = ag3d::Vec3(
                static_cast<float>(x) / static_cast<float>(side), 0.0f,
                static_cast<float>(z) / static_cast<float>(side));
            vertex.normal = ag3d::Vec3(0.0f, 1.0f, 0.0f);
            vertex.tangent = ag3d::Vec3(1.0f, 0.0f, 0.0f);
            vertex.texCoord = ag3d::Vec2{
                static_cast<float>(x) / static_cast<float>(side),
                static_cast<float>(z) / static_cast<float>(side)};
            subMesh.cpuVertices.push_back(vertex);
        }
    }
    const std::uint32_t row = side + 1;
    for (std::uint32_t z = 0; z < side; ++z) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const std::uint32_t a = z * row + x;
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + row;
            const std::uint32_t d = c + 1;
            subMesh.cpuIndices.insert(subMesh.cpuIndices.end(),
                                      {a, c, b, b, c, d});
        }
    }
    hierarchy.subMeshes.push_back(std::move(subMesh));
    return hierarchy;
}

void TestLppeGreen() {
    Expect(!ShouldBuildLPPE(0), "L-G1", "no LPPE for 0 triangles", false);
    Expect(!ShouldBuildLPPE(499), "L-G1", "no LPPE below 500", false);
    Expect(ShouldBuildLPPE(500), "L-G1", "LPPE at 500", false);

    LPPEBuildSettings settings;
    settings.targetTrianglesPerCluster = 64;
    settings.maxLODLevels = 6;
    settings.baseVoxelFraction = 0.03f;
    settings.maxVoxelFraction = 0.25f;
    const std::shared_ptr<LPPEMesh> mesh =
        LPPEBuilder::BuildFromModelHierarchy(MakeGrid(32), settings);
    Expect(mesh != nullptr && !mesh->levels.empty(),
           "L-G2", "LPPE build produced levels", false);
    if (!mesh || mesh->levels.size() < 2) {
        return;
    }
    Expect(mesh->levels.front().indexCount > mesh->levels.back().indexCount,
           "L-G2", "LOD chain is reducing", false);

    // SelectLevel argument validation (documented throw contract).
    bool rejected = false;
    try {
        mesh->SelectLevel(0.0f, 1.04719755f, 1080.0f, 1.0f);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Expect(rejected, "L-G3", "SelectLevel rejects distance <= 0", false);
    rejected = false;
    try {
        mesh->SelectLevel(10.0f, 3.5f, 1080.0f, 1.0f);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Expect(rejected, "L-G3", "SelectLevel rejects fov >= pi", false);

    // Coarser level selected with distance (LOD monotonicity).
    const std::uint32_t nearLevel =
        mesh->SelectLevel(1.0f, 1.04719755f, 1080.0f, 1.0f);
    const std::uint32_t farLevel =
        mesh->SelectLevel(100000.0f, 1.04719755f, 1080.0f, 1.0f);
    Expect(nearLevel <= farLevel, "L-G4", "far LOD never finer than near LOD",
           false);
}

}  // namespace

int main() {
    TestQuantizeLattice();
    TestSplineGreen();
    TestSplineRed();
    TestTrafficLightsGreen();
    TestMat4Perspective();
    TestLppeGreen();

    std::printf("\nq05 contract summary: %d check(s) failed "
                "(%d documented live violations red, %d green guards)\n",
                g_failures, g_red, g_green);
    if (g_failures == 0) {
        std::printf("RESULT: ALL CONTRACT TESTS PASSED\n");
        return 0;
    }
    std::printf("RESULT: CONTRACT VIOLATIONS PRESENT (see docs/REVIEW_v22_q05.md)\n");
    return 1;
}

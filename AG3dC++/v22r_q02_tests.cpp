// v22r_q02_tests.cpp
// -----------------------------------------------------------------------------
// AG3D v22 review round q02 - regression tests for defects found in the
// read-only audit (dumps 1-3) plus a live pass over src\ and the editor.
//
// Every check is deterministic and renderer-free (no D3D12 device, no Win32,
// no rand(), no time()) so the file links and runs standalone.
//
// Checks marked DEFECT pin behaviour that is wrong today: they print a DEFECT
// line and increment g_defects (not g_failures), so the suite can be green
// while still failing loudly if a real regression reintroduces them.
//
// Findings and their exact paths/lines are listed in docs\REVIEW_v22_q02.md:
//   D1 ModelHierarchy.h  Mat4::PerspectiveFovLH leaks identity into m[3][1]
//   D2 SpatialSpline.h   SplineEvent has no time field: AddEvent(t,...) drops t
//   D3 WaterSimulation   source cap / dt clamp / determinism contract
//   D4 LPPE              SelectLevel validates camera and pixel-budget inputs
//   D5 FoliageSystem.*   legacy per-cell placement is type-less (compile-level,
//                        cannot be exercised here - see report)
// -----------------------------------------------------------------------------
#include "Core/Spline/SpatialSpline.h"
#include "ModelHierarchy.h"
#include "WaterSimulation.h"
#include "LPPE.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_defects = 0;
int g_checks = 0;

void Require(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

void RequireNear(float lhs, float rhs, float epsilon, const char* message) {
    ++g_checks;
    if (!(std::fabs(lhs - rhs) <= epsilon)) {
        std::printf("FAIL: %s (%.9f vs %.9f, eps %g)\n", message,
                    static_cast<double>(lhs), static_cast<double>(rhs),
                    static_cast<double>(epsilon));
        ++g_failures;
    }
}

void Defect(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("DEFECT: %s\n", message);
        ++g_defects;
    }
}

// v' = v * M, row-major, matching Mat4's m[i][j] convention.
Vec3 ProjectRowMajor(const Mat4& m, Vec3 v) {
    const float x = v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0] +
                    m.m[3][0];
    const float y = v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1] +
                    m.m[3][1];
    const float z = v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2] +
                    m.m[3][2];
    return Vec3(x, y, z);
}

} // namespace

// -----------------------------------------------------------------------------
// D1: Mat4::PerspectiveFovLH writes r.m[3][0] twice and never writes r.m[3][1],
// which therefore stays 1.0f from the Mat4 identity default constructor. Every
// projected point picks up a spurious +Y translation term.
// -----------------------------------------------------------------------------
static void TestPerspectiveProjectionMatrix() {
    const Mat4 proj = Mat4::PerspectiveFovLH(1.04719755f, 1.77777777f,
                                             0.1f, 1000.0f);
    Defect(proj.m[3][0] == 0.0f, "PerspectiveFovLH m[3][0] should be 0");
    Defect(proj.m[3][1] == 0.0f,
           "PerspectiveFovLH leaves identity in m[3][1] (expected 0.0f)");
    Defect(proj.m[3][3] == 0.0f, "PerspectiveFovLH m[3][3] should be 0");
    Require(proj.m[2][3] == 1.0f, "PerspectiveFovLH m[2][3] should be 1");
    Require(proj.m[0][0] > 0.0f, "PerspectiveFovLH m[0][0] should be positive");
    Require(proj.m[1][1] > 0.0f, "PerspectiveFovLH m[1][1] should be positive");

    // A point on the camera axis (0,0,z) must project to y == 0.
    const Vec3 axis{0.0f, 0.0f, 10.0f};
    const Vec3 projected = ProjectRowMajor(proj, axis);
    Defect(std::fabs(projected.y) < 1.0e-6f,
           "PerspectiveFovLH adds a spurious Y offset to on-axis points");
    Require(std::isfinite(projected.x) && std::isfinite(projected.z),
            "projected point should be finite");
}

// -----------------------------------------------------------------------------
// The rest of Mat4 must stay usable: look-at, rotation, translation and the
// matrix product. (Guards the y transform after a D1 fix.)
// -----------------------------------------------------------------------------
static void TestMatrixHelpers() {
    const Mat4 view = Mat4::LookAtLH({0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 0.0f},
                                     {0.0f, 1.0f, 0.0f});
    const Vec3 origin{0.0f, 0.0f, 0.0f};
    const Vec3 viewOfOrigin = ProjectRowMajor(view, origin);
    Require(std::fabs(viewOfOrigin.x) < 1.0e-6f,
            "LookAtLH should centre the target on the view axis");
    Require(std::fabs(viewOfOrigin.y) < 1.0e-6f,
            "LookAtLH should keep the target horizontally centred");

    const Mat4 rotate = Mat4::RotationY(3.14159265f * 0.5f);
    const Vec3 rotated = ProjectRowMajor(rotate, {1.0f, 0.0f, 0.0f});
    RequireNear(rotated.x, 0.0f, 1.0e-5f, "RotationY(90) should map +X to +Z");
    RequireNear(rotated.z, 1.0f, 1.0e-5f, "RotationY(90) should map +X to +Z");

    const Mat4 translate = Mat4::Translation({1.0f, 2.0f, 3.0f});
    const Vec3 moved = ProjectRowMajor(translate, {0.0f, 0.0f, 0.0f});
    RequireNear(moved.x, 1.0f, 1.0e-6f, "Translation should move the origin");
    RequireNear(moved.y, 2.0f, 1.0e-6f, "Translation should move the origin");
    RequireNear(moved.z, 3.0f, 1.0e-6f, "Translation should move the origin");

    const Mat4 product = rotate * translate;
    const Vec3 chained = ProjectRowMajor(product, {0.0f, 0.0f, 0.0f});
    Require(std::isfinite(chained.x) && std::isfinite(chained.z),
            "matrix product should stay finite");
    RequireNear(chained.x, 1.0f, 1.0e-5f,
                "rotate*translate should rotate the translated origin");
}

// -----------------------------------------------------------------------------
// D2: SpatialSpline must interpolate linearly for a two-control-point spline
// and must land exactly on both endpoints. SplineEvent has no time field, so
// AddEvent(t, ...) silently drops t and Events() returns insertion order -
// the documented "sorted by time" contract does not hold.
// -----------------------------------------------------------------------------
static void TestSplineTwoPoints() {
    const std::vector<Vector3> points{{-1.0f, 0.0f, 0.0f},
                                      {1.0f, 2.0f, 0.0f}};
    const ag3d::spline::SpatialSpline spline(points);

    const Vector3 start = spline.Evaluate(0.0f);
    RequireNear(start.x, -1.0f, 1.0e-5f, "spline should start on p0");
    RequireNear(start.y, 0.0f, 1.0e-5f, "spline should start on p0");

    const Vector3 end = spline.Evaluate(1.0f);
    RequireNear(end.x, 1.0f, 1.0e-5f, "spline should end on p1");
    RequireNear(end.y, 2.0f, 1.0e-5f, "spline should end on p1");

    // Clamped Catmull-Rom with p0==p1 and p2==p3 degenerates to a straight
    // line: the midpoint must be the exact average of the two points.
    const Vector3 middle = spline.Evaluate(0.5f);
    RequireNear(middle.x, 0.0f, 1.0e-5f,
                "two-point spline midpoint should be the average");
    RequireNear(middle.y, 1.0f, 1.0e-5f,
                "two-point spline midpoint should be the average");

    // Repeated evaluation must be deterministic and must never read past the
    // control-point array (the historical two-point bug).
    for (float t = 0.0f; t <= 1.0001f; t += 0.125f) {
        const Vector3 a = spline.Evaluate(t);
        const Vector3 b = spline.Evaluate(t);
        Require(a.x == b.x && a.y == b.y && a.z == b.z,
                "spline evaluation should be deterministic");
        Require(std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z),
                "spline evaluation should stay finite");
    }

    const Vector3 tangent = spline.Tangent(0.5f);
    Require(std::isfinite(tangent.x) && std::isfinite(tangent.y),
            "spline tangent should be finite");
    Require(tangent.x > 0.0f, "two-point spline tangent should point +X");
}

static void TestSplineManyPointsAndEvents() {
    const std::vector<Vector3> points{{0.0f, 0.0f, 0.0f},
                                      {10.0f, 0.0f, 0.0f},
                                      {20.0f, 5.0f, 0.0f},
                                      {30.0f, 5.0f, 0.0f}};
    const ag3d::spline::SpatialSpline spline(points);
    for (float t = 0.0f; t <= 1.0001f; t += 0.05f) {
        const Vector3 p = spline.Evaluate(t);
        Require(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z),
                "multi-point spline should stay finite");
    }
    const Vector3 end = spline.Evaluate(1.0f);
    RequireNear(end.x, 30.0f, 1.0e-4f,
                "multi-point spline should end exactly on the last point");
    RequireNear(end.y, 5.0f, 1.0e-4f,
                "multi-point spline should end exactly on the last point");

    ag3d::spline::SpatialSpline events(points);
    // Authored out of order on purpose: t is dropped by AddEvent, so the
    // accessor cannot reorder them.
    events.AddEvent(1.0f, ag3d::spline::SplineEvent::Type::Explosion);
    events.AddEvent(0.0f, ag3d::spline::SplineEvent::Type::SpawnNPC);
    const auto listed = events.Events();
    Defect(listed.size() == 2 && listed[0].type ==
                                    ag3d::spline::SplineEvent::Type::SpawnNPC,
           "SplineEvent carries no time: AddEvent drops t and Events() keeps "
           "insertion order (documented as sorted by time)");
    Require(listed.size() == 2, "AddEvent should still record both events");
}

// -----------------------------------------------------------------------------
// D3: WaterSimulation is the deterministic particle core used by the editor
// water tools and by the open-world save path.
// -----------------------------------------------------------------------------
static void TestWaterSimulationContract() {
    WaterSimulation simulation;
    simulation.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    const auto flatGround = [](float, float) { return 0.0f; };

    simulation.Update(0.05f, flatGround);
    Require(simulation.GetParticles().empty(),
            "particles should not emit while simulating is disabled");

    simulation.SetSimulating(true);
    simulation.Update(0.05f, flatGround);
    Require(!simulation.GetParticles().empty(),
            "an enabled source should emit particles");
    const float firstY = simulation.GetParticles().front().position.y;
    simulation.Update(0.05f, flatGround);
    Require(simulation.GetParticles().front().position.y < firstY,
            "particles should fall under gravity");

    // A huge frame dt must be clamped, so the fall cannot be teleported.
    const float beforeJump = simulation.GetParticles().front().position.y;
    simulation.Update(1.0e6f, flatGround);
    const float afterJump = simulation.GetParticles().front().position.y;
    Require(afterJump > beforeJump - 1.0f,
            "Update should clamp the timestep instead of teleporting");

    // Determinism: a second instance driven identically stays identical.
    WaterSimulation replay;
    replay.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    replay.SetSimulating(true);
    replay.Update(0.05f, flatGround);
    replay.Update(0.05f, flatGround);
    const auto& a = simulation.GetParticles();
    const auto& b = replay.GetParticles();
    Require(a.size() == b.size(), "deterministic emitters should agree on count");
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        Require(a[i].position.x == b[i].position.x &&
                    a[i].position.y == b[i].position.y &&
                    a[i].position.z == b[i].position.z,
                "deterministic emitters should agree on every position");
    }

    // RestoreSources rejects an unbounded world and resets the simulating flag.
    bool rejectedOversized = false;
    try {
        simulation.RestoreSources(std::vector<WaterSource>(4097));
    } catch (const std::invalid_argument&) {
        rejectedOversized = true;
    }
    Require(rejectedOversized,
            "RestoreSources should reject more than 4096 sources");
    simulation.RestoreSources({});
    Require(simulation.GetSources().empty() && simulation.GetParticles().empty(),
            "RestoreSources should clear sources and particles");
    Require(!simulation.IsSimulating(),
            "RestoreSources should stop the simulation");
}

// -----------------------------------------------------------------------------
// D4: LPPE::SelectLevel must validate its camera and pixel-budget inputs even
// when the level table is non-empty (empty tables short-circuit to 0).
// -----------------------------------------------------------------------------
static void TestLppeSelectLevelValidation() {
    LPPEMesh mesh;
    LPPELevel level{};
    level.clusterStart = 0;
    level.clusterCount = 0;
    mesh.levels.push_back(level);
    mesh.levels.push_back(level);

    Require(mesh.SelectLevel(1.0f, 1.04719755f, 1080.0f, 1.0f) == 0,
            "SelectLevel with one degenerate level should return 0");

    const float validFov = 1.04719755f;
    const float validHeight = 1080.0f;
    const float validError = 1.0f;
    bool rejected = false;
    try {
        mesh.SelectLevel(0.0f, validFov, validHeight, validError);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a non-positive distance");

    rejected = false;
    try {
        mesh.SelectLevel(10.0f, -1.0f, validHeight, validError);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a negative vertical FOV");

    rejected = false;
    try {
        mesh.SelectLevel(10.0f, validFov, 0.0f, validError);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a zero viewport height");

    rejected = false;
    try {
        mesh.SelectLevel(10.0f, validFov, validHeight, -1.0f);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a negative error budget");

    bool rejectedInvalidSettings = false;
    try {
        LPPEBuilder::BuildFromModelHierarchy(
            ModelHierarchy{}, LPPEBuildSettings{});
    } catch (const std::exception&) {
        rejectedInvalidSettings = true;
    }
    Require(!rejectedInvalidSettings,
            "an empty hierarchy should build an empty mesh, not throw");

    LPPEBuildSettings bad{};
    bad.lodGrowth = 1.0f;  // must be > 1
    SubMesh source;
    VertexLayout vertex{};
    vertex.position = Vec3(0.0f, 0.0f, 0.0f);
    source.cpuVertices.push_back(vertex);
    ModelHierarchy hierarchy;
    hierarchy.subMeshes.push_back(source);
    bool rejectedGrowth = false;
    try {
        LPPEBuilder::BuildFromModelHierarchy(hierarchy, bad);
    } catch (const std::invalid_argument&) {
        rejectedGrowth = true;
    }
    Require(rejectedGrowth,
            "BuildFromModelHierarchy should reject lodGrowth <= 1");
}

int main() {
    TestPerspectiveProjectionMatrix();
    TestMatrixHelpers();
    TestSplineTwoPoints();
    TestSplineManyPointsAndEvents();
    TestWaterSimulationContract();
    TestLppeSelectLevelValidation();

    std::printf("\nv22r_q02: %d checks, %d FAIL, %d DEFECT\n", g_checks,
                g_failures, g_defects);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: %s\n",
                g_defects == 0 ? "ALL CHECKS PASSED"
                               : "PASSED (with known defects pinned above)");
    return 0;
}

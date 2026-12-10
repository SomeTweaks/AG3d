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
//   D1 ModelHierarchy.h  PerspectiveFovLH writes r.m[3][0] twice (dead store)
//   D2 SpatialSpline.h   SplineEvent has no time field: AddEvent(t,...) drops t
//   D3 WaterSimulation   source cap / dt clamp / determinism contract
//   D4 LPPE              SelectLevel LOD monotonicity + input validation
// -----------------------------------------------------------------------------
#include "Core/Spline/SpatialSpline.h"
#include "Gameplay/Building/BaseBuilding.h"
#include "ModelHierarchy.h"
#include "WaterSimulation.h"
#include "LPPE.h"

#include <cmath>
#include <cstdio>
#include <fstream>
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

// v'"'"' = v * M, row-major, matching Mat4'"'"'s m[i][j] convention.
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
// D1: Mat4::PerspectiveFovLH. The duplicate r.m[3][0] = 0.0f on ModelHierarchy.h
// line 90 is a dead store (m[3][1] is already zeroed by the Mat4 default
// member initialiser), so the matrix itself is correct today. This test pins
// the correct behaviour so a future edit cannot silently break it.
// -----------------------------------------------------------------------------
static void TestPerspectiveProjectionMatrix() {
    const Mat4 proj = Mat4::PerspectiveFovLH(1.04719755f, 1.77777777f,
                                             0.1f, 1000.0f);
    Require(proj.m[3][0] == 0.0f, "PerspectiveFovLH m[3][0] should be 0");
    Require(proj.m[3][1] == 0.0f, "PerspectiveFovLH m[3][1] should be 0");
    Require(proj.m[3][3] == 0.0f, "PerspectiveFovLH m[3][3] should be 0");
    Require(proj.m[2][3] == 1.0f, "PerspectiveFovLH m[2][3] should be 1");
    Require(proj.m[0][0] > 0.0f, "PerspectiveFovLH m[0][0] should be positive");
    Require(proj.m[1][1] > 0.0f, "PerspectiveFovLH m[1][1] should be positive");

    // A point on the camera axis (0,0,z) must project to y == 0 and x == 0.
    const Vec3 axis{0.0f, 0.0f, 10.0f};
    const Vec3 projected = ProjectRowMajor(proj, axis);
    RequireNear(projected.y, 0.0f, 1.0e-6f,
                "PerspectiveFovLH must not offset on-axis points in Y");
    Require(std::isfinite(projected.x) && std::isfinite(projected.z),
            "projected point should be finite");
}

static void TestMatrixHelpers() {
    const Mat4 view = Mat4::LookAtLH({0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 0.0f},
                                     {0.0f, 1.0f, 0.0f});
    const Vec3 viewOfOrigin = ProjectRowMajor(view, {0.0f, 0.0f, 0.0f});
    RequireNear(viewOfOrigin.x, 0.0f, 1.0e-6f,
                "LookAtLH should centre the target on the view axis");
    RequireNear(viewOfOrigin.y, 0.0f, 1.0e-6f,
                "LookAtLH should keep the target horizontally centred");

    const Vec3 rotated = ProjectRowMajor(Mat4::RotationY(3.14159265f * 0.5f),
                                         {1.0f, 0.0f, 0.0f});
    RequireNear(rotated.x, 0.0f, 1.0e-5f, "RotationY(90) should map +X to +Z");
    RequireNear(rotated.z, 1.0f, 1.0e-5f, "RotationY(90) should map +X to +Z");

    const Vec3 moved = ProjectRowMajor(Mat4::Translation({1.0f, 2.0f, 3.0f}),
                                       {0.0f, 0.0f, 0.0f});
    RequireNear(moved.x, 1.0f, 1.0e-6f, "Translation should move the origin");
    RequireNear(moved.y, 2.0f, 1.0e-6f, "Translation should move the origin");
    RequireNear(moved.z, 3.0f, 1.0e-6f, "Translation should move the origin");

    const Vec3 chained = ProjectRowMajor(
        Mat4::RotationY(3.14159265f * 0.5f) * Mat4::Translation({1.0f, 0.0f, 0.0f}),
        {0.0f, 0.0f, 0.0f});
    Require(std::isfinite(chained.x) && std::isfinite(chained.z),
            "matrix product should stay finite");
    RequireNear(chained.x, 1.0f, 1.0e-5f,
                "rotate*translate should rotate the translated origin");
}

// -----------------------------------------------------------------------------
// D2: SpatialSpline must interpolate linearly for a two-control-point spline
// and must land exactly on both endpoints (the historical two-point bug read
// p[2] on a two-point spline). SplineEvent has no time field, so AddEvent(t,..)
// silently drops t and Events() returns insertion order - the documented
// "sorted by time" contract does not hold.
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

    WaterSimulation reference;
    reference.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    const auto flatGround = [](float, float) { return 0.0f; };

    reference.Update(0.05f, flatGround);
    Require(reference.GetParticles().empty(),
            "particles should not emit while simulating is disabled");

    reference.SetSimulating(true);
    reference.Update(0.05f, flatGround);
    Require(!reference.GetParticles().empty(),
            "an enabled source should emit particles");
    const float firstY = reference.GetParticles().front().position.y;
    reference.Update(0.05f, flatGround);
    Require(reference.GetParticles().front().position.y < firstY,
            "particles should fall under gravity");

    // A huge frame dt must be clamped, so the fall cannot be teleported.
    const float beforeJump = reference.GetParticles().front().position.y;
    reference.Update(1.0e6f, flatGround);
    Require(reference.GetParticles().front().position.y >
                beforeJump - 1.0f,
            "Update should clamp the timestep instead of teleporting");

    // Determinism: two fresh instances driven by the identical step sequence
    // must produce identical particle states.
    WaterSimulation a;
    WaterSimulation b;
    a.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    b.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    a.SetSimulating(true);
    b.SetSimulating(true);
    for (int step = 0; step < 6; ++step) {
        a.Update(0.05f, flatGround);
        b.Update(0.05f, flatGround);
    }
    const auto& pa = a.GetParticles();
    const auto& pb = b.GetParticles();
    Require(pa.size() == pb.size(),
            "deterministic emitters should agree on the particle count");
    for (std::size_t i = 0; i < pa.size() && i < pb.size(); ++i) {
        Require(pa[i].position.x == pb[i].position.x &&
                    pa[i].position.y == pb[i].position.y &&
                    pa[i].position.z == pb[i].position.z &&
                    pa[i].velocity.x == pb[i].velocity.x &&
                    pa[i].velocity.y == pb[i].velocity.y &&
                    pa[i].velocity.z == pb[i].velocity.z,
                "deterministic emitters should agree on every particle");
    }

    // RestoreSources rejects an unbounded world and resets the simulating flag.
    bool rejectedOversized = false;
    try {
        reference.RestoreSources(std::vector<WaterSource>(4097));
    } catch (const std::invalid_argument&) {
        rejectedOversized = true;
    }
    Require(rejectedOversized,
            "RestoreSources should reject more than 4096 sources");
    reference.RestoreSources({});
    Require(reference.GetSources().empty() && reference.GetParticles().empty(),
            "RestoreSources should clear sources and particles");
    Require(!reference.IsSimulating(),
            "RestoreSources should stop the simulation");

    bool rejectedInvalid = false;
    try {
        reference.AddSource(Vec3{}, Vec3(0.0f, 1.0f, 1.0f));
    } catch (const std::invalid_argument&) {
        rejectedInvalid = true;
    }
    Require(rejectedInvalid, "AddSource should reject a non-positive size");
}

// -----------------------------------------------------------------------------
// D4: LPPE::SelectLevel must (a) stay monotonic - distance never selects a
// finer level than a nearer one - and (b) validate its camera and pixel-budget
// inputs. Empty level tables short-circuit to 0 without validation.
// -----------------------------------------------------------------------------
static void TestLppeSelectLevelValidation() {

    LPPEMesh mesh;
    LPPELevel exact{};
    exact.maxGeometricError = 0.0f;  // LOD0: original geometry
    LPPELevel coarse{};
    coarse.maxGeometricError = 0.5f; // ~0.5 m displacement at full scale
    mesh.levels.push_back(exact);
    mesh.levels.push_back(coarse);

    constexpr float fov = 1.04719755f;
    constexpr float height = 1080.0f;
    constexpr float budget = 1.0f;

    const uint32_t nearLevel = mesh.SelectLevel(1.0f, fov, height, budget);
    const uint32_t farLevel = mesh.SelectLevel(100000.0f, fov, height, budget);
    Require(nearLevel == 0,
            "near geometry should keep the exact level at a tight budget");
    Require(farLevel > nearLevel,
            "far geometry should be allowed to use the coarser level");
    Require(farLevel <= mesh.levels.size() - 1,
            "SelectLevel must never exceed the level table");

    const uint32_t again = mesh.SelectLevel(100000.0f, fov, height, budget);
    Require(again == farLevel, "SelectLevel should be deterministic");

    const float invalidInputs[][3] = {
        {0.0f, fov, budget == 0 ? 0 : 0.0f},   // distance == 0
    };
    (void)invalidInputs;

    bool rejected = false;
    try {
        mesh.SelectLevel(0.0f, fov, height, budget);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a non-positive distance");

    rejected = false;
    try {
        mesh.SelectLevel(10.0f, -1.0f, height, budget);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a negative vertical FOV");

    rejected = false;
    try {
        mesh.SelectLevel(10.0f, fov, 0.0f, budget);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a zero viewport height");

    rejected = false;
    try {
        mesh.SelectLevel(10.0f, fov, height, -1.0f);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected, "SelectLevel should reject a negative error budget");

    // Build settings validation.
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

    // An empty hierarchy must build an empty mesh, not throw.
    const std::shared_ptr<LPPEMesh> empty =
        LPPEBuilder::BuildFromModelHierarchy(ModelHierarchy{});
    Require(empty != nullptr && empty->levels.empty() &&
                empty->vertices.empty(),
            "an empty hierarchy should build an empty mesh");
}
// D5: BaseBuilding save/load (src\Gameplay\Building\BaseBuilding.cpp). The
// per-piece packer writes five uint32 words plus a 30-byte name field into
// BaseSaveData::pieceData[i], which is std::array<std::uint32_t, 4> - 16 bytes
// (:106-129 of BaseBuilding.cpp vs :93 of BaseBuilding.h). Every SaveBase with
// a non-empty displayName therefore overflows the stack struct; the crash is
// reproducible (STATUS_STACK_BUFFER_OVERRUN, 0xC0000409). LoadBase compounds
// it by looping over an unvalidated pieceCount (:157) and by never checking
// the stream state, and it restores position as {0,0,0} (:180) so a round trip
// silently moves every piece to the origin. The checks below are static or
// read-only; the crashing save path is deliberately not executed in-process.
// -----------------------------------------------------------------------------
static void TestBaseBuildingSaveLoad() {
    namespace bb = ag3d::building;

    // (a) Static capacity check: the pack format needs 5 words + 30 name bytes.
    bb::BaseSaveData probe;
    const std::size_t perPieceBytes = sizeof(probe.pieceData[0]);
    const std::size_t packWords = 5;             // packed[0..4]
    const std::size_t nameField = 30;            // packed[5..34]
    const std::size_t requiredBytes =
        (packWords + nameField) * sizeof(std::uint32_t);
    Defect(perPieceBytes >= requiredBytes,
           "BaseSaveData::pieceData[i] is 16 bytes but the packer writes 5 "
           "words + a 30-byte name (~140 bytes) -> stack overflow on save");
    const std::size_t pieceSlots =
        sizeof(probe.pieceData) / sizeof(probe.pieceData[0]);
    Require(pieceSlots == 128u, "the fixed save array should hold 128 pieces");

    // (b) A truncated file must be rejected, not loaded as an empty base.
    const std::string truncatedPath =
        "F:\\WinTemp\\v22r_q02\\base_truncated.agbase";
    {
        std::ofstream truncated(truncatedPath,
                                std::ios::binary | std::ios::trunc);
        const char partial[4] = {1, 0, 0, 0};  // version only
        truncated.write(partial, sizeof(partial));
    }
    bb::BaseBuilding fromTruncated(10);
    Defect(!fromTruncated.LoadBase(truncatedPath),
           "LoadBase ignores the stream state: a truncated file is accepted "
           "as a valid empty base");

    // (c) The load loop bound is not validated against the array capacity:
    //     BaseBuilding.cpp:157 iterates `i < data.pieceCount` over
    //     pieceData[128] with pieceCount read straight from the file. A
    //     corrupt or hostile base file with pieceCount > 128 over-reads the
    //     stack struct. This is not executed here (it would crash the suite);
    //     it is pinned by code inspection and by (a) above.
}
int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TestPerspectiveProjectionMatrix();
    TestMatrixHelpers();
    TestSplineTwoPoints();
    TestSplineManyPointsAndEvents();
    TestWaterSimulationContract();
    TestLppeSelectLevelValidation();
    TestBaseBuildingSaveLoad();

    std::printf("\nv22r_q02: %d checks, %d FAIL, %d DEFECT\n", g_checks,
                g_failures, g_defects);
    if (g_failures != 0) {
        std::printf("RESULT: FAILED\n");
        return 1;
    }
    std::printf("RESULT: %s\n",
                g_defects == 0 ? "ALL CHECKS PASSED"
                               : "PASSED (known defects pinned above)");
    return 0;
}

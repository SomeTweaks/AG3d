// v22r_e04_tests.cpp - AG3D v22 round e04 audit tests.
// Focus: CORE round 3 - src/Core (AGMath, SpatialSpline, EngineSettings,
// QualityPresets, SceneSerializer, ProjectSerializer).
// Standalone build (from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /W3 /I src v22r_e04_tests.cpp ^
//      src\Core\SceneSerializer.cpp ^
//      src\Core\ProjectSerializer\ProjectSerializer.cpp ^
//      src\Core\EngineSettings\v22\QualityPresets.cpp ^
//      src\Core\Spline\SpatialSpline.cpp ^
//      /Fe:F:\WinTemp\opencode\v22r_e04_tests.exe
//
// Tests assert the documented engine contracts. Where current code deviates
// from its contract, the failing Check documents the finding reported in
// docs\REVIEW_v22_e04.md (findings S1..S4, A1..A3, E1..E2, Q1, SS1..SS2,
// PS1..PS3).

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "Core/Math/AGMath.h"
#include "Core/Spline/SpatialSpline.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Core/EngineSettings/v22/QualityPresets.h"
#include "Core/SceneSerializer.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"

using namespace ag3d;
using namespace ag3d::spline;
using namespace ag3d::settings::v22;
using namespace ag3d::core;

namespace {

int g_checks = 0;
int g_fails = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_fails;
        std::printf("FAIL: %s\n", message);
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::abs(lhs - rhs) <= epsilon;
}

std::filesystem::path TempFile(const char* tag) {
    auto dir = std::filesystem::temp_directory_path();
    static int counter = 0;
    return dir / (std::string("v22r_e04_") + tag + std::to_string(++counter) + ".tmp");
}

void Cleanup(const std::filesystem::path& p) {
    std::error_code ec;
    std::filesystem::remove(p, ec);
}

// ---------------------------------------------------------------------------
// AGMath
// ---------------------------------------------------------------------------

void TestAgMathPrimitives() {
    Check(Near(Lerp(2.0f, 4.0f, 0.5f), 3.0f), "AGMath Lerp midpoint");
    Check(Near(Lerp(2.0f, 4.0f, 1.7f), 4.0f), "AGMath Lerp saturates t");
    Check(Near(Wrap(-1.0f, 3.0f), 2.0f), "AGMath Wrap negative value");
    Check(Near(Wrap(0.5f, 0.0f), 0.0f), "AGMath Wrap zero period is safe");
    Check(Near(WrapAngle(kPi + 0.25f), -kPi + 0.25f, 1.0e-3f), "AGMath WrapAngle wraps");

    DeterministicRng a(1234u);
    DeterministicRng b(1234u);
    bool identical = true;
    for (int i = 0; i < 64; ++i) {
        if (a.NextUInt32() != b.NextUInt32()) identical = false;
    }
    Check(identical, "DeterministicRng identical seeds give identical streams");

    DeterministicRng c(7u);
    bool inRange = true;
    for (int i = 0; i < 256; ++i) {
        const int v = c.NextInt(3, 9);
        if (v < 3 || v >= 9) inRange = false;
    }
    Check(inRange, "DeterministicRng NextInt stays in [min, max)");

    const Vector3 z{0.0f, 0.0f, 0.0f};
    const Vector3 n = Normalize(z, {0.0f, 1.0f, 0.0f});
    Check(Near(n.y, 1.0f), "AGMath Normalize zero vector uses fallback");
}

void TestAgMathRayPrimitives() {
    const Aabb box{Vector3{-1.0f, -1.0f, 0.0f}, Vector3{1.0f, 1.0f, 2.0f}};
    Ray ray;
    ray.origin = {0.0f, 0.0f, -5.0f};
    ray.direction = {0.0f, 0.0f, 1.0f};
    const RayHit hit = IntersectRayAabb(ray, box);
    Check(hit.hit, "RayAabb hits the box from the front");
    Check(Near(hit.distance, 5.0f), "RayAabb distance to entry face");
    Check(Near(hit.normal.z, -1.0f), "RayAabb entry face normal points back at the ray");

    const Ray miss{{0.0f, 5.0f, -5.0f}, {0.0f, 0.0f, 1.0f}};
    Check(!IntersectRayAabb(miss, box).hit, "RayAabb misses above the box");

    const Ray inside{{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}};
    const RayHit insideHit = IntersectRayAabb(inside, box);
    Check(insideHit.hit && Near(insideHit.distance, 0.0f),
        "RayAabb origin inside the box reports zero distance");

    const RayHit sphereHit = IntersectRaySphere(
        Ray{{-5.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}, Vector3{0.0f, 0.0f, 0.0f}, 1.0f);
    Check(sphereHit.hit && Near(sphereHit.distance, 4.0f), "RaySphere frontal hit distance");

    const Plane plane = Plane::FromPointNormal(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.0f, 1.0f, 0.0f});
    const RayHit planeHit = IntersectRayPlane(Ray{{0.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}}, plane);
    Check(planeHit.hit && Near(planeHit.distance, 3.0f), "RayPlane hit distance");

    Check(Near(SegmentSegmentDistanceSquared(
        Vector3{0, 0, 0}, Vector3{1, 0, 0},
        Vector3{0.5f, 1, 0}, Vector3{0.5f, 2, 0}), 1.0f),
        "SegmentSegmentDistanceSquared perpendicular segments");

    Vector3 push{0.0f, 0.0f, 0.0f};
    const Capsule capsule{Vector3{0.0f, 0.0f, 1.0f}, Vector3{0.0f, 0.0f, 1.0f}, 0.5f};
    Check(CapsuleOverlapsAabb(capsule, Aabb{Vector3{-1, -1, 0}, Vector3{1, 1, 2}}, &push),
        "CapsuleOverlapsAabb sphere-inside-box overlap");
}

// FINDING A1: MatrixLookAt builds a right-handed view matrix (row 2 = -forward,
// AGMath.h:442-444) while MatrixPerspectiveFov is documented "+Z forward in
// view space" (AGMath.h:451). A point in front of the camera must map to
// depth in [0, 1] through view*proj; with the current pair it does not.
void TestAgMathViewProjectionContract() {
    const Matrix4x4 view = MatrixLookAt(Vector3{0, 0, 0}, Vector3{0, 0, 10}, Vector3{0, 1, 0});
    const Matrix4x4 proj = MatrixPerspectiveFov(kHalfPi, 16.0f / 9.0f, 0.1f, 100.0f);
    const Matrix4x4 vp = MatrixMultiply(proj, view);

    const Vector3 inFront = TransformPoint(vp, Vector3{0.0f, 0.0f, 5.0f});
    Check(inFront.z >= 0.0f && inFront.z <= 1.0f,
        "AGMath view*proj maps a point in front of the camera into [0,1] depth (FINDING A1)");

    const Vector3 behind = TransformPoint(vp, Vector3{0.0f, 0.0f, -5.0f});
    Check(behind.z < 0.0f || behind.z > 1.0f,
        "AGMath view*proj maps a point behind the camera outside [0,1] depth (FINDING A1)");
}

void TestAgMathProjectionGuards() {
    // FINDING A2: no near/far sanity guard; near >= far silently yields inf.
    const Matrix4x4 bad = MatrixPerspectiveFov(kHalfPi, 1.0f, 10.0f, 10.0f);
    bool finite = true;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!std::isfinite(bad.m[r][c])) finite = false;
        }
    }
    Check(finite, "AGMath MatrixPerspectiveFov keeps all entries finite for near==far (FINDING A2)");
}

// FINDING A3: MoveTowards with negative maxDelta must not move away from target.
void TestAgMathMoveTowards() {
    const float moved = MoveTowards(0.0f, 10.0f, -1.0f);
    Check(moved >= 0.0f && moved <= 10.0f,
        "AGMath MoveTowards with negative maxDelta stays between current and target (FINDING A3)");
}

// ---------------------------------------------------------------------------
// SpatialSpline
// ---------------------------------------------------------------------------

void TestSpatialSplineContract() {
    const Vector3 pts[4] = {
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {2.0f, 0.0f, 0.0f},
        {3.0f, 0.0f, 0.0f},
    };
    const SpatialSpline spline(std::span<const Vector3>(pts, 4));
    Check(spline.SegmentCount() > 0, "SpatialSpline builds segments from 4 points");

    const Vector3 start = spline.Evaluate(0.0f);
    Check(Near(start.x, 0.0f) && Near(start.y, 0.0f), "SpatialSpline Evaluate(0) is the first control point");

    // Contract: the curve passes through all intermediate points. Segment 0
    // spans t in [0, 1/(n-1)] and must end at control point p[1].
    // FINDING S1: the seg==0 clamp selects (p0,p2,p3) so the first segment
    // interpolates p[0] -> p[2] and p[1] never lies on the curve.
    const float oneThird = 1.0f / 3.0f;
    const Vector3 atOneThird = spline.Evaluate(oneThird);
    Check(Near(atOneThird.x, 1.0f, 1.0e-2f),
        "SpatialSpline Evaluate(1/3) reaches control point p[1] (FINDING S1)");

    const Vector3 end = spline.Evaluate(1.0f);
    Check(Near(end.x, 3.0f), "SpatialSpline Evaluate(1) is the last control point");

    const Vector3 tangent = spline.Tangent(0.0f);
    Check(std::isfinite(tangent.x) && std::isfinite(tangent.y) && std::isfinite(tangent.z),
        "SpatialSpline Tangent(0) is finite");

    float t = -1.0f;
    const bool found = spline.ClosestTime(Vector3{3.0f, 0.0f, 0.0f}, t);
    Check(found && t >= 0.0f && t <= 1.0f, "SpatialSpline ClosestTime returns a normalized t");
    const Vector3 closest = spline.Evaluate(t);
    Check(Near(closest.x, 3.0f, 0.5f), "SpatialSpline ClosestTime lands near the query point");

    // FINDING S4: SegmentCount() reports 2*(n-1)=6 but GetSegment only serves
    // indices below n-1 and maps i -> point pair i/2 (duplicates).
    Vector3 a{}, b{};
    spline.GetSegment(0, a, b);
    Check(Near(a.x, 0.0f) && Near(b.x, 1.0f), "SpatialSpline GetSegment(0) is the first point pair");
    spline.GetSegment(1, a, b);
    Check(Near(a.x, 1.0f) && Near(b.x, 2.0f),
        "SpatialSpline GetSegment(1) is the second point pair (FINDING S4 duplicates it)");
    spline.GetSegment(3, a, b);
    Check(!(a.x == 0.0f && a.y == 0.0f && a.z == 0.0f && b.x == 0.0f && b.y == 0.0f && b.z == 0.0f),
        "SpatialSpline GetSegment(3) is valid for i < SegmentCount() (FINDING S4 returns zeros)");

    // FINDING S3: QueryRadius has no query point; it samples the spline and
    // tests samples against their own segment midpoints, and can report more
    // matches than the output span can hold.
    Vector3 out[2]{};
    const std::size_t reported = spline.QueryRadius(1000.0f, std::span<Vector3>(out, 2));
    Check(reported <= 2,
        "SpatialSpline QueryRadius never reports more matches than the span holds (FINDING S3)");

    // FINDING S2: AddEvent stores no time and Events() is not ordered by time
    // (comparator is a placeholder). Observable here: event count only.
    SpatialSpline eventSpline(std::span<const Vector3>(pts, 4));
    eventSpline.AddEvent(0.25f, SplineEvent::Type::Explosion);
    eventSpline.AddEvent(0.5f, SplineEvent::Type::DeliveryPoint);
    Check(eventSpline.Events().size() == 2, "SpatialSpline AddEvent stores both events");
}

// ---------------------------------------------------------------------------
// EngineSettings
// ---------------------------------------------------------------------------

// FINDING E1: LoadEngineSettings parses untrusted text with std::stoi/stof and
// no exception handling. A malformed numeric value throws
// std::invalid_argument and escapes the loader. The robustness contract for a
// settings loader is: return false (or keep defaults), never throw.
bool FailsafeLoad(EngineSettings& settings, const std::string& path) {
    try {
        return LoadEngineSettings(settings, path);
    } catch (...) {
        return false; // swallowed so the suite keeps running
    }
}

void TestEngineSettingsRoundTrip() {
    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 68.5f;
    settings.fsr.quality_level = 3;
    settings.shadows.cascade_split[2] = 0.55f;
    settings.grass.max_grass_patches = 12345;

    const auto path = TempFile("settings");
    Check(SaveEngineSettings(settings, path.string()), "SaveEngineSettings writes the settings file");

    EngineSettings loaded = DefaultEngineSettings();
    loaded.rendering.fov = 0.0f;
    Check(FailsafeLoad(loaded, path.string()), "LoadEngineSettings reads back the settings file");
    Check(Near(loaded.rendering.fov, 68.5f, 1.0e-3f), "Settings round trip keeps rendering.fov");
    Check(loaded.fsr.quality_level == 3, "Settings round trip keeps fsr.quality_level");
    Check(loaded.grass.max_grass_patches == 12345, "Settings round trip keeps grass.max_grass_patches");
    Cleanup(path);
}

void TestEngineSettingsMalformedInput() {
    const auto path = TempFile("settings_bad");
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << "rendering.fov:abc\n";
        f << "rendering.target_fps:\n";
        f << "shadows.cascade_count:99999999999999999999\n";
        f << "fsr.quality_level:2x\n";
    }

    EngineSettings settings = DefaultEngineSettings();
    Check(FailsafeLoad(settings, path.string()),
        "LoadEngineSettings survives malformed numeric values (FINDING E1 throws)");
    Cleanup(path);
}

// ---------------------------------------------------------------------------
// QualityPresets
// ---------------------------------------------------------------------------

void TestQualityPresetsTable() {
    for (int i = 0; i < kQualityTierCount; ++i) {
        const QualityTier tier = static_cast<QualityTier>(i);
        const QualityPreset& preset = GetQualityPreset(tier);
        const std::string_view name = QualityTierName(tier);
        Check(std::string_view(preset.name) == name, "QualityPreset table name matches tier name");
        Check(preset.frameBudgetMs >= kMinFrameBudgetMs && preset.frameBudgetMs <= kMaxFrameBudgetMs,
            "QualityPreset frame budget within physical bounds");
        Check(IsPowerOfTwo(preset.shadowResolution) &&
              preset.shadowResolution >= kMinShadowResolution &&
              preset.shadowResolution <= kMaxShadowResolution,
            "QualityPreset shadow resolution is a bounded power of two");
        Check(preset.cloudRaymarchSteps >= kMinCloudRaymarchSteps &&
              preset.cloudRaymarchSteps <= kMaxCloudRaymarchSteps,
            "QualityPreset cloud steps bounded");
        Check(preset.waterSteps >= kMinWaterSteps && preset.waterSteps <= kMaxWaterSteps,
            "QualityPreset water steps bounded");
        Check(preset.foliageDensity >= kMinDensity && preset.foliageDensity <= kMaxDensity,
            "QualityPreset foliage density bounded");
        Check(preset.drsMinScale >= kMinDensity && preset.drsMinScale <= kMaxDensity,
            "QualityPreset DRS floor bounded");
    }

    QualityTier parsed = QualityTier::Low;
    Check(TryParseQualityTier("seriesx", parsed) && parsed == QualityTier::SeriesX,
        "TryParseQualityTier is case-insensitive");
    Check(!TryParseQualityTier("Ultra", parsed), "TryParseQualityTier rejects unknown names");

    QualityPreset out{};
    Check(TryGetQualityPreset("High", out) && std::string_view(out.name) == "High",
        "TryGetQualityPreset finds High by name");
    Check(!TryGetQualityPreset("nope", out) && std::string_view(out.name) == "Medium",
        "TryGetQualityPreset unknown name yields the default preset");
}

void TestQualityPresetsRoundTrip() {
    const QualityPreset preset = GetQualityPreset(QualityTier::High);
    const std::string text = SerializeQualityPreset(preset);

    QualityPreset parsed{};
    Check(ParseQualityPreset(text, parsed), "ParseQualityPreset accepts serializer output");
    Check(std::memcmp(&parsed.frameBudgetMs, &preset.frameBudgetMs, sizeof(float)) == 0 &&
          parsed.shadowResolution == preset.shadowResolution &&
          parsed.cloudRaymarchSteps == preset.cloudRaymarchSteps &&
          parsed.waterSteps == preset.waterSteps &&
          std::memcmp(&parsed.foliageDensity, &preset.foliageDensity, sizeof(float)) == 0 &&
          parsed.grassClumps == preset.grassClumps &&
          parsed.aoEnabled == preset.aoEnabled && parsed.bloomEnabled == preset.bloomEnabled &&
          std::memcmp(&parsed.drsMinScale, &preset.drsMinScale, sizeof(float)) == 0 &&
          parsed.vsync == preset.vsync,
        "Serialize->Parse round trip is bit-exact for floats and exact for ints/bools");

    QualityPreset bad{};
    Check(!ParseQualityPreset("shadow_resolution=abc\npreset_name=X\n", bad),
        "ParseQualityPreset rejects malformed numeric values");

    QualityPreset unknown{};
    Check(ParseQualityPreset("future_key=7\nvsync_enabled=false\n", unknown) && !unknown.vsync,
        "ParseQualityPreset ignores unknown keys and still parses known ones");

    QualityPreset clamped = GetQualityPreset(QualityTier::SeriesX);
    clamped.frameBudgetMs = std::numeric_limits<float>::quiet_NaN();
    clamped.shadowResolution = 999999;
    clamped.foliageDensity = 42.0f;
    const QualityPreset safe = ClampToPhysicalBounds(clamped);
    Check(safe.frameBudgetMs == kMinFrameBudgetMs, "ClampToPhysicalBounds maps NaN to the lower bound");
    Check(IsPowerOfTwo(safe.shadowResolution), "ClampToPhysicalBounds floors shadow resolution to a power of two");
    Check(Near(safe.foliageDensity, 1.0f), "ClampToPhysicalBounds clamps foliage density");

    // FINDING Q1 (Low): a failed parse still commits partially parsed values
    // into `out`. The conservative contract is: on false, leave out untouched.
    QualityPreset untouched{};
    untouched.waterSteps = 8;
    const bool failed = ParseQualityPreset("water_steps=abc\npreset_name=Broken\n", untouched);
    Check(!failed && untouched.waterSteps == 8,
        "ParseQualityPreset leaves out untouched when the parse fails (FINDING Q1)");
}

// ---------------------------------------------------------------------------
// SceneSerializer
// ---------------------------------------------------------------------------

SceneDocument MakeSampleScene() {
    SceneDocument scene;
    scene.terrain.width = 512.0f;
    scene.terrain.depth = 512.0f;
    scene.terrain.heightScale = 40.0f;
    scene.terrain.resolution = 2;
    scene.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    scene.terrain.splatmap.assign(256u * 256u, {0.25f, 0.25f, 0.25f, 0.25f});

    scene.water.exists = true;
    scene.water.level = 0.25f;
    scene.water.sizeX = 128.0f;
    scene.water.sizeZ = 128.0f;
    scene.water.paint.assign(128u * 128u, {1.0f, 0.0f, 0.0f, 1.0f});

    scene.cameraPosition = {10.0f, 20.0f, 30.0f};
    scene.cameraYaw = 0.25f;
    scene.cameraPitch = -0.1f;

    SceneEntity entity;
    entity.name = "crate";
    entity.sourcePath = "assets/crate.fbx";
    entity.albedoPath = "assets/crate_alb.png";
    entity.kind = "prop";
    entity.position = {1.0f, 2.0f, 3.0f};
    entity.rotation = {0.0f, 0.5f, 0.0f};
    entity.scale = {2.0f, 2.0f, 2.0f};
    entity.audioRadius = 4.0f;
    entity.hasMaterialContainer = true;
    entity.containerCapacity = 10.0f;
    entity.containerFill = 2.5f;
    entity.containerType = 1;
    scene.entities.push_back(entity);

    SceneRoadSpline road;
    road.name = "main_street";
    road.points.push_back({{0.0f, 0.0f, 0.0f}, 7.5f, 1.0f});
    road.points.push_back({{0.0f, 0.0f, 50.0f}, 7.5f, 1.0f});
    scene.roads.push_back(road);

    SceneCityLot lot;
    lot.name = "lot_a";
    lot.boundary = {{0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 10.0f}, {0.0f, 10.0f}};
    lot.districtType = 2;
    scene.cityLots.push_back(lot);
    scene.cityBoundary = {{-50.0f, -50.0f}, {50.0f, -50.0f}, {50.0f, 50.0f}, {-50.0f, 50.0f}};
    scene.cityBoundaryClosed = true;
    scene.cityGridSpacing = 100.0f;
    scene.cityGridAngle = 0.0f;
    scene.cityAvenueEvery = 4;
    scene.cityLotsPerBlockSide = 3;
    scene.cityGridSeed = 1337;
    scene.cityDistrictType = 1;

    scene.assetArchives.push_back("assets/pack01.agpak");

    SceneTrafficLaneNode nodeA;
    nodeA.position = {0.0f, 0.0f};
    SceneTrafficLaneNode nodeB;
    nodeB.position = {0.0f, 100.0f};
    nodeB.intersectionIndex = 0;
    scene.trafficLaneNodes = {nodeA, nodeB};
    SceneTrafficLaneSpline lane;
    lane.fromNode = 0;
    lane.toNode = 1;
    lane.roadType = 1;
    lane.points = {{0.0f, 0.0f}, {0.0f, 50.0f}, {0.0f, 100.0f}};
    scene.trafficLaneSplines.push_back(lane);

    SceneBuilding building;
    building.style = 3;
    building.seed = 42;
    building.position = {5.0f, 0.0f, 5.0f};
    building.yawRadians = 0.3f;
    building.footprintWidth = 12.0f;
    building.footprintDepth = 10.0f;
    building.floors = 5;
    building.litFraction = 0.6f;
    building.impacts.push_back({1.0f, 2.0f, 3.0f, 0.5f, 25.0f});
    scene.buildings.push_back(building);

    return scene;
}

void TestSceneSerializerRoundTrip() {
    SceneDocument scene = MakeSampleScene();
    const auto path = TempFile("scene");
    std::string error;
    Check(SaveScene(scene, path, error), "SaveScene writes a sample scene");

    SceneDocument loaded;
    const bool ok = LoadScene(loaded, path, error);
    Check(ok, "LoadScene reads the sample scene back");
    if (!ok && !error.empty()) std::printf("  load error: %s\n", error.c_str());
    Check(loaded.entities.size() == 1 && loaded.entities[0].name == "crate",
        "Scene round trip keeps entity name");
    Check(Near(loaded.entities[0].containerFill, 2.5f), "Scene round trip keeps container fill");
    Check(loaded.roads.size() == 1 && loaded.roads[0].points.size() == 2,
        "Scene round trip keeps road points");
    Check(loaded.cityLots.size() == 1 && loaded.cityLots[0].districtType == 2,
        "Scene round trip keeps lot district type");
    Check(loaded.trafficLaneSplines.size() == 1 && loaded.trafficLaneSplines[0].points.size() == 3,
        "Scene round trip keeps traffic lane points");
    Check(loaded.buildings.size() == 1 && loaded.buildings[0].floors == 5,
        "Scene round trip keeps building floors");
    Check(loaded.terrain.heightmap.size() == 4 && Near(loaded.terrain.heightmap[3], 3.0f),
        "Scene round trip keeps terrain heightmap");
    Cleanup(path);
}

std::vector<std::uint8_t> ReadAllBytes(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    f.seekg(0, std::ios::end);
    const std::streamoff size = f.tellg();
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(bytes.data()), size);
    return bytes;
}

void WriteBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void TestSceneSerializerRejection() {
    SceneDocument scene = MakeSampleScene();
    const auto path = TempFile("scene");
    std::string error;
    Check(SaveScene(scene, path, error), "SaveScene baseline for rejection tests");
    const std::vector<std::uint8_t> bytes = ReadAllBytes(path);

    {
        std::vector<std::uint8_t> bad = bytes;
        bad[3] = 'X';
        const auto p = TempFile("scene_bad_magic");
        WriteBytes(p, bad);
        SceneDocument loaded;
        Check(!LoadScene(loaded, p, error), "LoadScene rejects a corrupt magic");
        Cleanup(p);
    }
    {
        std::vector<std::uint8_t> bad = bytes;
        bad[8] = 0x63; // version 99
        const auto p = TempFile("scene_bad_version");
        WriteBytes(p, bad);
        SceneDocument loaded;
        Check(!LoadScene(loaded, p, error), "LoadScene rejects an unsupported version");
        Cleanup(p);
    }
    {
        std::vector<std::uint8_t> bad = bytes;
        bad.resize(bad.size() - 16);
        const auto p = TempFile("scene_truncated");
        WriteBytes(p, bad);
        SceneDocument loaded;
        Check(!LoadScene(loaded, p, error), "LoadScene rejects a truncated payload");
        Cleanup(p);
    }
    {
        std::vector<std::uint8_t> bad = bytes;
        bad.push_back(0xAB);
        const auto p = TempFile("scene_trailing");
        WriteBytes(p, bad);
        SceneDocument loaded;
        Check(!LoadScene(loaded, p, error), "LoadScene rejects trailing garbage");
        Cleanup(p);
    }
    {
        // FINDING SS2 (fixed-surface check): an absurd declared count must be
        // rejected by the per-item limits without unbounded allocation.
        std::vector<std::uint8_t> bad = bytes;
        // Entity-count field: header(20) + terrain block + water/env/camera.
        // Layout-independent approach: walk the payload with a Reader clone is
        // unavailable here, so locate the entity count by structure: after the
        // fixed-size prefix. Computed for the sample document.
        // Layout (SerializeScenePayload): file header 20; terrain 4+4+4+4+8+16+8
        // + 65536*16; water 4+4+4+4+16+4+4+4+4+8 + 16384*16; environment 96;
        // camera 20; then the entity count u32.
        const std::size_t entityCountOffset = 20 + (4 + 4 + 4 + 4 + 8 + 16 + 8 + 65536 * 16) +
                                              (4 + 4 + 4 + 4 + 16 + 4 + 4 + 4 + 4 + 8 + 16384 * 16) +
                                              96 + 20;
        if (entityCountOffset + 4 <= bad.size()) {
            bad[entityCountOffset] = 0xFF;
            bad[entityCountOffset + 1] = 0xFF;
            bad[entityCountOffset + 2] = 0xFF;
            bad[entityCountOffset + 3] = 0xFF;
        }
        const auto p = TempFile("scene_bad_count");
        WriteBytes(p, bad);
        SceneDocument loaded;
        Check(!LoadScene(loaded, p, error), "LoadScene rejects an absurd entity count");
        Cleanup(p);
    }
    Cleanup(path);
}

void TestSceneSerializerNonFinite() {
    SceneDocument scene = MakeSampleScene();
    scene.terrain.heightmap[0] = std::numeric_limits<float>::quiet_NaN();
    const auto path = TempFile("scene_nan");
    std::string error;
    Check(!SaveScene(scene, path, error), "SaveScene rejects non-finite terrain data");
    Cleanup(path);
}

void TestSceneSerializerMeshTexture() {
    MeshAssetBuffers mesh;
    mesh.vertexStride = 48;
    mesh.indexStride = 4;
    mesh.vertices.assign(48 * 3, 0xAB);
    mesh.indices = {0, 1, 2, 0};

    std::vector<std::uint8_t> payload;
    std::string error;
    Check(EncodeMeshAsset(mesh, payload, error), "EncodeMeshAsset accepts a valid mesh");
    MeshAssetBuffers decoded;
    Check(DecodeMeshAsset(payload, decoded, error), "DecodeMeshAsset reads the mesh back");
    Check(decoded.vertexStride == 48 && decoded.vertices.size() == 48 * 3,
        "Mesh round trip keeps stride and vertex bytes");

    payload[12] = 0; // vertexStride low byte (offset 12) -> stride 0
    MeshAssetBuffers corrupted;
    Check(!DecodeMeshAsset(payload, corrupted, error), "DecodeMeshAsset rejects stride 0");

    std::vector<std::uint8_t> truncated(payload.begin(), payload.begin() + 20);
    MeshAssetBuffers shortMesh;
    Check(!DecodeMeshAsset(truncated, shortMesh, error), "DecodeMeshAsset rejects a truncated header");

    TextureAssetBuffer tex;
    tex.width = 4;
    tex.height = 4;
    tex.bytesPerPixel = 4;
    tex.pixelFormat = 28; // DXGI_FORMAT_R8G8B8A8_UNORM
    tex.rowPitch = 16;
    tex.pixels.assign(16 * 4, 0x7F);
    std::vector<std::uint8_t> texPayload;
    Check(EncodeTextureAsset(tex, texPayload, error), "EncodeTextureAsset accepts a valid texture");
    TextureAssetBuffer texOut;
    Check(DecodeTextureAsset(texPayload, texOut, error) && texOut.width == 4 && texOut.rowPitch == 16,
        "Texture round trip keeps dimensions and row pitch");

    TextureAssetBuffer badTex = tex;
    badTex.rowPitch = 8; // < width * bpp
    std::vector<std::uint8_t> badTexPayload;
    Check(!EncodeTextureAsset(badTex, badTexPayload, error),
        "EncodeTextureAsset rejects row pitch below width*bpp");
}

void TestSceneSerializerAssetPackage() {
    std::vector<AssetPackageEntry> entries;
    AssetPackageEntry a;
    a.name = "meshes/crate.agmesh";
    a.type = AssetEntryType::MeshVertexIndexData;
    a.data = {1, 2, 3, 4};
    AssetPackageEntry b;
    b.name = "textures/crate.agtex";
    b.type = AssetEntryType::RawTexture;
    b.data = {5, 6, 7, 8, 9, 10};
    entries.push_back(a);
    entries.push_back(b);

    const auto path = TempFile("pak");
    std::string error;
    Check(SaveAssetPackage(entries, path, error), "SaveAssetPackage writes a valid package");

    std::vector<AssetPackageEntry> loaded;
    Check(LoadAssetPackage(loaded, path, error), "LoadAssetPackage reads the package back");
    Check(loaded.size() == 2 && loaded[0].name == a.name && loaded[1].data.size() == 6,
        "AGPAK round trip keeps entry names and payloads");

    std::vector<AssetPackageEntry> dup = entries;
    dup[1].name = dup[0].name;
    const auto dupPath = TempFile("pak_dup");
    Check(!SaveAssetPackage(dup, dupPath, error), "SaveAssetPackage rejects duplicate entry names");
    Cleanup(dupPath);

    // Hand-crafted overlapping payload ranges must be rejected on load.
    {
        const std::vector<std::uint8_t> bytes = ReadAllBytes(path);
        // Directory entry 0 starts at 24: type u32, len u32, name bytes,
        // offset u64, size u64.
        const std::size_t dirEntry0 = 24;
        const std::size_t offsetPos = dirEntry0 + 4 + 4 + a.name.size();
        if (bytes.size() >= offsetPos + 16) {
            std::vector<std::uint8_t> bad = bytes;
            const std::uint64_t bigOffset = 24 + 24 + a.name.size() + b.name.size() + 8 + 8 + 8 + 8;
            const std::uint64_t hugeSize = 0xFFFFFFFFFFFFFFFFull;
            std::memcpy(bad.data() + offsetPos, &bigOffset, sizeof(bigOffset));
            std::memcpy(bad.data() + offsetPos + 8, &hugeSize, sizeof(hugeSize));
            const auto p = TempFile("pak_overlap");
            WriteBytes(p, bad);
            std::vector<AssetPackageEntry> overlap;
            Check(!LoadAssetPackage(overlap, p, error),
                "LoadAssetPackage rejects overlapping/out-of-range payload ranges");
            Cleanup(p);
        }
    }
    Cleanup(path);
}

// FINDING SS1 (documented, not executed): declared road/lot/impact counts are
// validated per-item only and vectors are resized before the data is read, so
// a hostile AGSC can demand terabytes of allocation from a small file.
// Exercising it here would OOM the runner; see docs\REVIEW_v22_e04.md.

// ---------------------------------------------------------------------------
// ProjectSerializer
// ---------------------------------------------------------------------------

void TestProjectSerializerRoundTrip() {
    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 72.0f;

    std::vector<AgprojTerrainChunk> chunks;
    AgprojTerrainChunk chunk;
    chunk.min_corner = {0.0f, 0.0f, 0.0f};
    chunk.max_corner = {64.0f, 8.0f, 64.0f};
    chunk.resolution = 32;
    chunks.push_back(chunk);

    std::vector<AgprojModelRef> models;
    AgprojModelRef model;
    model.model_path = "assets/prop.fbx";
    model.agmat_path = "assets/prop.agmat";
    model.transform_position = {1.0f, 2.0f, 3.0f};
    model.transform_scale = {1.0f, 1.0f, 1.0f};
    models.push_back(model);

    std::vector<AgprojInteriorZone> interiors;
    AgprojInteriorZone zone;
    zone.id = "interior_1";
    zone.preset_type = 2;
    zone.position = {10.0f, 0.0f, 10.0f};
    zone.dimensions = {8.0f, 3.0f, 8.0f};
    zone.rotation = 0.25f;
    zone.prop_overrides["lamp"] = Vector3{1.0f, 2.0f, 3.0f};
    interiors.push_back(zone);

    std::vector<AgprojMapIcon> icons;
    AgprojMapIcon icon;
    icon.type = 3;
    icon.id = "icon_a";
    icon.label = "Mission";
    icon.position = {5.0f, 0.0f, 5.0f};
    icons.push_back(icon);

    std::vector<AgprojBuilding> buildings;
    AgprojBuilding building;
    building.id = "bldg_1";
    building.model_path = "assets/office.fbx";
    building.position = {20.0f, 0.0f, 20.0f};
    building.interior_zone_id = "interior_1";
    buildings.push_back(building);

    std::vector<AgprojSplinePoint> splines;
    AgprojSplinePoint sp;
    sp.position = {0.0f, 0.0f, 0.0f};
    sp.width = 7.5f;
    sp.road_type = 1.0f;
    splines.push_back(sp);

    std::vector<AgprojVehicle> vehicles;
    AgprojVehicle vehicle;
    vehicle.id = "car_1";
    vehicle.model_path = "assets/sedan.fbx";
    vehicle.spawn_position = {0.0f, 1.0f, 0.0f};
    vehicle.heading = 1.0f;
    vehicles.push_back(vehicle);

    std::vector<AgprojMission> missions;
    AgprojMission mission;
    mission.id = "m1";
    mission.name = "Delivery";
    missions.push_back(mission);

    std::vector<AgprojAudioBinding> audio;
    AgprojAudioBinding binding;
    binding.sound_name = "crowd";
    binding.wav_path = "audio/crowd.wav";
    binding.position = {0.0f, 2.0f, 0.0f};
    binding.loop_enabled = true;
    audio.push_back(binding);

    const AgprojArchive archive = ProjectSerializer::BuildArchive(
        settings, chunks, models, interiors, icons, buildings, splines, vehicles, missions, audio);

    const auto path = TempFile("agproj");
    Check(ProjectSerializer::SaveArchive(archive, path.string()), "SaveArchive writes the archive");

    AgprojArchive loaded;
    Check(ProjectSerializer::LoadArchive(loaded, path.string()), "LoadArchive reads the archive back");
    Check(loaded.version == 2, "Loaded archive is format v2");
    Check(loaded.sections.size() == archive.sections.size(),
        "Loaded archive keeps the section table");

    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Check(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::Terrain, data, size) && size > 0,
        "FindSectionPayload locates the terrain section");

    AgprojProjectData out;
    Check(ProjectSerializer::ExtractArchiveSections(loaded, out), "ExtractArchiveSections decodes all sections");
    Check(out.terrain_chunks.size() == 1 && out.terrain_chunks[0].resolution == 32,
        "Terrain chunks round trip");
    Check(out.model_refs.size() == 1 && out.model_refs[0].model_path == "assets/prop.fbx",
        "Model refs round trip");
    Check(out.interiors.size() == 1 && out.interiors[0].prop_overrides.size() == 1,
        "Interior zones with prop overrides round trip");
    Check(out.map_icons.size() == 1 && out.map_icons[0].label == "Mission", "Map icons round trip");
    Check(out.buildings.size() == 1 && out.buildings[0].interior_zone_id == "interior_1",
        "Buildings round trip");
    Check(out.vehicles.size() == 1 && out.vehicles[0].id == "car_1", "Vehicles round trip");
    Check(out.missions.size() == 1 && out.missions[0].name == "Delivery", "Missions round trip");
    Check(out.audio_bindings.size() == 1 && out.audio_bindings[0].loop_enabled,
        "Audio bindings round trip");

    // FINDING PS1 context: the EngineSettings section is a raw memcpy blob.
    EngineSettings settingsOut{};
    if (ProjectSerializer::FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size)) {
        const uint32_t readBytes = ProjectSerializer::DeserializeEngineSettingsPayload(data, size, settingsOut);
        Check(readBytes == sizeof(EngineSettings), "EngineSettings payload decodes to the full struct size");
        Check(Near(settingsOut.rendering.fov, 72.0f), "EngineSettings payload round trip keeps fov");
    } else {
        Check(false, "EngineSettings section present in a v2 archive");
    }
    Cleanup(path);
}

void TestProjectSerializerRejection() {
    const auto path = TempFile("agproj_bad");

    {
        const std::uint32_t magic = 0x47504A41;
        const std::uint32_t version = 3;
        const std::uint32_t count = 0;
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        f.write(reinterpret_cast<const char*>(&version), sizeof(version));
        f.write(reinterpret_cast<const char*>(&count), sizeof(count));
        f.close();
        AgprojArchive loaded;
        Check(!ProjectSerializer::LoadArchive(loaded, path.string()),
            "LoadArchive rejects an unknown future version");
    }

    {
        const std::uint32_t magic = 0x47504A41;
        const std::uint32_t version = 2;
        const std::uint32_t count = 1;
        const std::uint32_t section = 1; // Terrain
        const std::uint32_t offset = 1000;
        const std::uint32_t size = 8;
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        f.write(reinterpret_cast<const char*>(&version), sizeof(version));
        f.write(reinterpret_cast<const char*>(&count), sizeof(count));
        f.write(reinterpret_cast<const char*>(&section), sizeof(section));
        f.write(reinterpret_cast<const char*>(&offset), sizeof(offset));
        f.write(reinterpret_cast<const char*>(&size), sizeof(size));
        const char payload[4] = {0, 0, 0, 0};
        f.write(payload, 4);
        f.close();
        AgprojArchive loaded;
        Check(!ProjectSerializer::LoadArchive(loaded, path.string()),
            "LoadArchive rejects a section range outside the payload");
    }

    {
        const std::uint32_t magic = 0x47504A41;
        const std::uint32_t version = 1;
        const std::uint32_t count = 1;
        EngineSettings settings = DefaultEngineSettings();
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        f.write(reinterpret_cast<const char*>(&version), sizeof(version));
        f.write(reinterpret_cast<const char*>(&count), sizeof(count));
        f.write(reinterpret_cast<const char*>(&settings), sizeof(settings));
        f.close();
        AgprojArchive loaded;
        Check(ProjectSerializer::LoadArchive(loaded, path.string()),
            "LoadArchive accepts a legacy v1 archive");
        Check(loaded.sections.size() == 1 &&
              loaded.sections[0].section == AgprojSection::EngineSettings,
            "Legacy v1 payload is surfaced as the EngineSettings section");
    }
    Cleanup(path);
}

} // namespace

int main() {
    TestAgMathPrimitives();
    TestAgMathRayPrimitives();
    TestAgMathViewProjectionContract();
    TestAgMathProjectionGuards();
    TestAgMathMoveTowards();
    TestSpatialSplineContract();
    TestEngineSettingsRoundTrip();
    TestEngineSettingsMalformedInput();
    TestQualityPresetsTable();
    TestQualityPresetsRoundTrip();
    TestSceneSerializerRoundTrip();
    TestSceneSerializerRejection();
    TestSceneSerializerNonFinite();
    TestSceneSerializerMeshTexture();
    TestSceneSerializerAssetPackage();
    TestProjectSerializerRoundTrip();
    TestProjectSerializerRejection();

    std::printf("\n%zu checks, %zu failures\n",
                static_cast<std::size_t>(g_checks), static_cast<std::size_t>(g_fails));
    if (g_fails == 0) {
        std::printf("v22r_e04_tests: all checks passed.\n");
        return 0;
    }
    std::printf("v22r_e04_tests: %zu documented contract deviation(s); see docs\\REVIEW_v22_e04.md.\n",
                static_cast<std::size_t>(g_fails));
    return 1;
}

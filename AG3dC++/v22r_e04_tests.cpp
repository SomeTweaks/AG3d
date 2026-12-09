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

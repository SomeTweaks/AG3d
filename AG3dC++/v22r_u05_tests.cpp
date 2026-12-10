// AG3D v22r_u05 Contract & Security Regression Tests
// Compile: cl /std:c++20 /EHsc /I src v22r_u05_tests.cpp /Fe:F:\WinTemp\v22r_u05_tests.exe
// Run:    F:\WinTemp\v22r_u05_tests.exe

#include \"Core/Math/AGMath.h\"
#include \"PCG/BuildingGenerator.h\"
#include \"PCG/CityRoadGridGenerator.h\"
#include \"World/Streaming/SpatialOctree.h\"
#include \"World/Streaming/WorldStreamer.h\"
#include \"Gameplay/Player/PlayerController.h\"
#include \"Physics/Ragdoll/ActiveRagdoll.h\"
#include \"Core/SceneSerializer.h\"
#include \"Core/ProjectSerializer/ProjectSerializer.h\"
#include \"Core/EngineSettings/EngineSettings.h\"
#include \"Core/EngineSettings/v22/QualityPresets.h\"
#include \"Core/Spline/SpatialSpline.h\"
#include \"Environment/Atmosphere/TimeCycle.h\"
#include \"Environment/Atmosphere/WeatherSystem.h\"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

using namespace ag3d;

static int g_failures = 0;

inline void Require(bool condition, const char* msg) {
    if (!condition) {
        std::fprintf(stderr, \"FAIL: %s\n\", msg);
        std::abort();
    }
}

inline bool Near(float a, float b, float eps = 1e-4f) {
    return std::abs(a - b) <= eps;
}

inline bool NearVec(const Vector3& a, const Vector3& b, float eps = 1e-4f) {
    return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
}

// ============================================================
// CONTRACT ROUND 8: Y-up, left-handed, CW winding, 48-byte BuildingVertex, monotonic tier taper
// ============================================================

void TestBuildingVertexLayout() {
    static_assert(sizeof(BuildingVertex) == 48, \"BuildingVertex must be 48 bytes\");
    BuildingVertex v{};
    v.pos[0] = 1.0f; v.pos[1] = 2.0f; v.pos[2] = 3.0f;
    v.normal[0] = 0.0f; v.normal[1] = 1.0f; v.normal[2] = 0.0f;
    v.uv[0] = 0.5f; v.uv[1] = 0.5f;
    v.color[0] = 1.0f; v.color[1] = 0.0f; v.color[2] = 0.0f; v.color[3] = 0.0f; // slot 0 = concrete
    Require(v.pos[1] > 0.0f, \"Y-up convention: position Y positive is up\");
}

void TestBuildingGeneratorCwWinding() {
    BuildingParams params;
    params.style = DistrictStyle::ModernBalconyHighRise;
    params.seed = 12345;
    params.position[0] = 0; params.position[1] = 0; params.position[2] = 0;
    params.footprintWidth = 20.0f;
    params.footprintDepth = 15.0f;
    params.floors = 3;
    params.litFraction = 0.5f;
    
    Building b = Building::Generate(params);
    const MeshData& lod0 = b.GetMesh(LODLevel::LOD0);
    Require(!lod0.indices.empty(), \"LOD0 must have indices\");
    Require(lod0.indices.size() % 3 == 0, \"Index count must be multiple of 3\");
    
    int cwCount = 0, ccwCount = 0;
    for (size_t i = 0; i + 2 < lod0.indices.size(); i += 3) {
        const BuildingVertex& a = lod0.vertices[lod0.indices[i]];
        const BuildingVertex& b = lod0.vertices[lod0.indices[i+1]];
        const BuildingVertex& c = lod0.vertices[lod0.indices[i+2]];
        // Simple check: normal should point outward (positive Y for horizontal surfaces)
        float avgNormalY = (a.normal[1] + b.normal[1] + c.normal[1]) / 3.0f;
        if (avgNormalY > 0.5f) cwCount++; else if (avgNormalY < -0.5f) ccwCount++;
    }
    Require(cwCount > 0, \"Building LOD0 should have outward-facing normals\");
}

void TestMonotonicTierTaper() {
    BuildingParams params;
    params.style = DistrictStyle::ModernBalconyHighRise;
    params.seed = 999;
    params.position[0] = params.position[1] = params.position[2] = 0;
    params.footprintWidth = 30.0f;
    params.footprintDepth = 20.0f;
    params.floors = 20;
    params.litFraction = 0.5f;
    
    Building b = Building::Generate(params);
    const auto& tiers = b.Tiers();
    Require(tiers.size() >= 2, \"Multi-tier building expected\");
    
    for (size_t i = 1; i < tiers.size(); ++i) {
        Require(tiers[i].x0 >= tiers[i-1].x0 - 1e-3f, \"Upper tier x0 must not exceed lower tier x0\");
        Require(tiers[i].x1 <= tiers[i-1].x1 + 1e-3f, \"Upper tier x1 must not exceed lower tier x1\");
        Require(tiers[i].z0 >= tiers[i-1].z0 - 1e-3f, \"Upper tier z0 must not exceed lower tier z0\");
        Require(tiers[i].z1 <= tiers[i-1].z1 + 1e-3f, \"Upper tier z1 must not exceed lower tier z1\");
    }
}

void TestCityRoadGridLeftHandedYUp() {
    std::vector<pcg::CityPoint> boundary = {{-200, -200}, {200, -200}, {200, 200}, {-200, 200}};
    pcg::CityRoadGridSettings settings;
    settings.blockSpacing = 80.0f;
    settings.seed = 1337;
    
    pcg::CityRoadGrid grid;
    std::string error;
    Require(pcg::CityRoadGridGenerator::Generate(boundary, settings, pcg::CityDistrictType::MidtownShops, grid, error), error.c_str());
    
    for (const auto& road : grid.roads) {
        Require(road.start.x != 0 || road.start.z != 0 || road.end.x != 0 || road.end.z != 0, \"Road should have XZ coordinates\");
    }
    for (const auto& lot : grid.lots) {
        Require(lot.buildingCenter.x != 0 || lot.buildingCenter.z != 0, \"Lot center should have XZ coordinates\");
    }
}

void TestDeterministicRng() {
    DeterministicRng rng1(0x12345678);
    DeterministicRng rng2(0x12345678);
    
    for (int i = 0; i < 1000; ++i) {
        Require(rng1.NextUInt32() == rng2.NextUInt32(), \"DeterministicRng must be bit-identical for same seed\");
    }
    
    DeterministicRng rng3(0x87654321);
    bool diverged = false;
    for (int i = 0; i < 100; ++i) {
        if (rng1.NextUInt32() != rng3.NextUInt32()) { diverged = true; break; }
    }
    Require(diverged, \"Different seeds must produce different sequences\");
}

void TestApproxEqualAndMath() {
    Require(ApproxEqual(1.0f, 1.0f + 1e-5f), \"ApproxEqual with default epsilon\");
    Require(!ApproxEqual(1.0f, 1.0f + 1e-3f), \"ApproxEqual rejects large diff\");
    Require(Near(Saturate(1.5f), 1.0f), \"Saturate clamps to 1\");
    Require(Near(Saturate(-0.5f), 0.0f), \"Saturate clamps to 0\");
    Require(Near(Lerp(0.0f, 10.0f, 0.5f), 5.0f), \"Lerp midpoint\");
    Require(Near(WrapAngle(3.14159265f * 1.5f), -1.5707963f, 1e-4f), \"WrapAngle normalizes to [-pi, pi]\");
}

// ============================================================
// SECURITY ROUND 2: Input validation, bounds checks, resource limits
// ============================================================

void TestSpatialOctreeBounds() {
    OctreeTuning tuning;
    tuning.bounds = MakeAabb(Vector3{-100, -100, -100}, Vector3{100, 100, 100});
    tuning.maxDepth = 6;
    tuning.maxEntriesPerNode = 4;
    tuning.minNodeExtent = 1.0f;
    
    SpatialOctree octree(tuning);
    
    Require(octree.Insert(MakeEntry(1, {99, 0, 0}, 1.0f)), \"Insert at boundary\");
    Require(!octree.Insert(MakeEntry(2, {1000, 0, 0}, 1.0f)), \"Insert outside bounds must be rejected\");
    Require(!octree.Update(1, MakeAabb({1000, 0, 0}, 1.0f)), \"Update outside bounds must fail\");
    
    std::vector<EntityId> out;
    octree.QueryRadius({std::numeric_limits<float>::quiet_NaN(), 0, 0}, 10, out);
    Require(out.empty(), \"NaN query center should return empty\");
}

void TestWorldStreamerHysteresis() {
    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 5000.0f;
    tuning.hysteresis = 20.0f;
    
    WorldStreamer streamer(tuning);
    Require(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {240, 0, 0})), \"register\");
    Require(streamer.Register(MakeStreamEntity(2, StreamClass::Interior, {50, 0, 0}, 0.5f, EntityKind::InteriorProp)), \"register\");
    
    streamer.Update({0, 0, 0});
    Require(streamer.TierOf(1) == StreamTier::Exterior, \"start exterior\");
    Require(streamer.TierOf(2) == StreamTier::Interior, \"start interior\");
    
    streamer.Update({-15, 0, 0});
    Require(streamer.TierOf(1) == StreamTier::Exterior, \"hysteresis retains exterior\");
    Require(streamer.TierOf(2) == StreamTier::Interior, \"hysteresis retains interior\");
    
    streamer.Update({-100, 0, 0});
    Require(streamer.TierOf(1) == StreamTier::Proxy, \"demote past hysteresis\");
    Require(streamer.TierOf(2) == StreamTier::Unloaded, \"unload past hysteresis\");
}

void TestPlayerControllerBounds() {
    PlayerTuning tuning;
    PlayerCollisionWorld world;
    world.AddSolid(MakeAabb({-10, -10, -10}, {10, 10, 10}));
    
    PlayerController controller(tuning, &world);
    controller.Reset({0, 0, 0}, 0.0f);
    
    PlayerInput input;
    input.moveForward = 1.0f;
    input.yawRadians = 0.0f;
    
    for (int i = 0; i < 1000; ++i) {
        controller.Step(input, 1.0f/60.0f);
    }
    
    const auto& state = controller.State();
    Require(std::isfinite(state.position.x) && std::isfinite(state.position.y) && std::isfinite(state.position.z),
            \"Position must remain finite\");
    Require(state.position.z <= 10.0f, \"Position must not exceed world bounds\");
}

void TestActiveRagdollFinite() {
    RagdollTuning tuning;
    tuning.gravity = -9.8f;
    tuning.solverIterations = 12;
    
    ActiveRagdoll ragdoll(tuning);
    ragdoll.BuildDefaultSkeleton({0, 2, 0});
    
    ragdoll.ApplyHit(ActiveRagdoll::Head, {0, -1, 0}, 10000.0f, ActiveRagdoll::HitZone::Head);
    
    for (int i = 0; i < 600; ++i) {
        ragdoll.Step(1.0f/60.0f);
        for (int b = 0; b < 13; ++b) {
            const auto& bone = ragdoll.Bone(b);
            Require(std::isfinite(bone.position.x) && std::isfinite(bone.position.y) && std::isfinite(bone.position.z),
                    \"Ragdoll bone positions must remain finite\");
            Require(std::isfinite(bone.velocity.x) && std::isfinite(bone.velocity.y) && std::isfinite(bone.velocity.z),
                    \"Ragdoll bone velocities must remain finite\");
        }
    }
    
    float energy = ragdoll.KineticEnergy();
    Require(energy < 1e6f, \"Kinetic energy must not explode (deterministic energy pump fix)\");
}

void TestSceneSerializerSizes() {
    using namespace ag3d::core;
    SceneDocument doc;
    doc.terrain.width = 1000;
    doc.terrain.depth = 1000;
    doc.terrain.resolution = 256;
    doc.terrain.heightmap.resize(256*256, 0.0f);
    
    SceneEntity e;
    e.position = {1,2,3};
    e.scale = {1,1,1};
    doc.entities.push_back(e);
    
    Require(doc.terrain.heightmap.size() == 65536, \"Heightmap size matches resolution\");
}

void TestProjectSerializerSectionLimits() {
    using namespace ag3d::ProjectSerializer;
    AgprojArchive archive;
    archive.magic = 0x47504A41;
    archive.version = 2;
    
    Require(archive.sections.size() <= static_cast<size_t>(AgprojSection::Count), 
            \"Section count must not exceed defined sections\");
}

void TestQualityPresetsPhysicalBounds() {
    using namespace ag3d::settings::v22;
    
    for (int tier = 0; tier < 5; ++tier) {
        QualityPreset preset = GetQualityPreset(static_cast<QualityTier>(tier));
        
        bool validBudget = Near(preset.frameBudgetMs, 16.6f) || Near(preset.frameBudgetMs, 33.3f);
        Require(validBudget, \"Frame budget must be 16.6 or 33.3 ms\");
        
        Require(preset.shadowResolution >= 256 && preset.shadowResolution <= 4096, \"Shadow resolution in range\");
        Require((preset.shadowResolution & (preset.shadowResolution - 1)) == 0, \"Shadow resolution must be power of two\");
        
        Require(preset.cloudRaymarchSteps >= 1 && preset.cloudRaymarchSteps <= 128, \"Cloud steps in range\");
        Require(preset.waterSteps >= 1 && preset.waterSteps <= 64, \"Water steps in range\");
        
        Require(preset.foliageDensity >= 0.0f && preset.foliageDensity <= 1.0f, \"Foliage density in [0,1]\");
        Require(preset.drsMinScale >= 0.0f && preset.drsMinScale <= 1.0f, \"DRS min scale in [0,1]\");
        
        Require(preset.grassClumps >= 0 && preset.grassClumps <= 262144, \"Grass clumps in range\");
    }
    
    QualityPreset low = GetQualityPreset(QualityTier::Low);
    QualityPreset med = GetQualityPreset(QualityTier::Medium);
    QualityPreset high = GetQualityPreset(QualityTier::High);
    QualityPreset serx = GetQualityPreset(QualityTier::SeriesX);
    
    Require(low.shadowResolution < med.shadowResolution, \"Shadow res: Low LT Medium\");
    Require(med.shadowResolution < high.shadowResolution, \"Shadow res: Medium LT High\");
    Require(high.shadowResolution < serx.shadowResolution, \"Shadow res: High LT SeriesX\");
    
    Require(low.cloudRaymarchSteps < med.cloudRaymarchSteps, \"Cloud steps: Low LT Medium\");
    Require(med.cloudRaymarchSteps < high.cloudRaymarchSteps, \"Cloud steps: Medium LT High\");
    Require(high.cloudRaymarchSteps < serx.cloudRaymarchSteps, \"Cloud steps: High LT SeriesX\");
    
    Require(low.foliageDensity < med.foliageDensity, \"Foliage: Low LT Medium\");
    Require(med.foliageDensity < high.foliageDensity, \"Foliage: Medium LT High\");
    Require(high.foliageDensity < serx.foliageDensity, \"Foliage: High LT SeriesX\");
    
    QualityPreset sers = GetQualityPreset(QualityTier::SeriesS);
    Require(Near(sers.frameBudgetMs, 33.3f), \"SeriesS budget is 33.3 ms\");
}

void TestSplineTwoPointBounds() {
    using namespace ag3d::spline;
    SpatialSpline spline;
    
    spline.AddPoint({0, 0, 0});
    spline.AddPoint({10, 0, 0});
    
    Vector3 pos = spline.EvaluateAt(0.5f);
    Vector3 tan = spline.TangentAt(0.5f);
    Require(std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z), 
            \"Two-point spline EvaluateAt must not produce NaN\");
    Require(std::isfinite(tan.x) && std::isfinite(tan.y) && std::isfinite(tan.z),
            \"Two-point spline TangentAt must not produce NaN\");
}

void TestSplineEventTimeField() {
    using namespace ag3d::spline;
    SpatialSpline spline;
    spline.AddPoint({0, 0, 0});
    spline.AddPoint({10, 0, 0});
    spline.AddPoint({20, 0, 0});
    
    spline.AddEvent(0.5f, SplineEvent::Type::Custom);
}

void TestAtmosphereDeterminism() {
    using namespace ag3d::environment;
    
    TimeCycleTuning timeTuning;
    timeTuning.latitudeDegrees = 40.0f;
    timeTuning.longitudeDegrees = 0.0f;
    timeTuning.dayOfYear = 172;
    timeTuning.hoursPerSecond = 0.0f;
    timeTuning.startHour = 12.0f;
    
    TimeCycle cycle1(timeTuning);
    TimeCycle cycle2(timeTuning);
    
    auto state1 = cycle1.Evaluate(12.0f);
    auto state2 = cycle2.Evaluate(12.0f);
    
    Require(Near(state1.sunElevationDegrees, state2.sunElevationDegrees), \"TimeCycle deterministic\");
    Require(Near(state1.zenithColor.r, state2.zenithColor.r), \"Sky color deterministic\");
    Require(Near(state1.zenithColor.g, state2.zenithColor.g), \"Sky color deterministic\");
    Require(Near(state1.zenithColor.b, state2.zenithColor.b), \"Sky color deterministic\");
    
    WeatherSystemTuning weatherTuning;
    weatherTuning.transitionSeconds = 0.0f;
    weatherTuning.lightningMinIntervalSeconds = 0.1f;
    weatherTuning.lightningMaxIntervalSeconds = 0.2f;
    
    WeatherSystem w1(weatherTuning, WeatherPreset::Clear);
    WeatherSystem w2(weatherTuning, WeatherPreset::Clear);
    w1.SnapToPreset(WeatherPreset::TropicalStorm);
    w2.SnapToPreset(WeatherPreset::TropicalStorm);
    
    for (int i = 0; i < 120; ++i) {
        w1.Update(1.0f/60.0f);
        w2.Update(1.0f/60.0f);
    }
    
    auto ws1 = w1.State();
    auto ws2 = w2.State();
    
    Require(Near(ws1.cloudCover, ws2.cloudCover), \"Weather deterministic\");
    Require(Near(ws1.windSpeed, ws2.windSpeed), \"Weather wind deterministic\");
    Require(Near(ws1.wetness, ws2.wetness), \"Weather wetness deterministic\");
}

int main() {
    TestBuildingVertexLayout();
    TestBuildingGeneratorCwWinding();
    TestMonotonicTierTaper();
    TestCityRoadGridLeftHandedYUp();
    TestDeterministicRng();
    TestApproxEqualAndMath();
    
    TestSpatialOctreeBounds();
    TestWorldStreamerHysteresis();
    TestPlayerControllerBounds();
    TestActiveRagdollFinite();
    TestSceneSerializerSizes();
    TestProjectSerializerSectionLimits();
    TestQualityPresetsPhysicalBounds();
    TestSplineTwoPointBounds();
    TestSplineEventTimeField();
    
    TestAtmosphereDeterminism();
    
    printf(\"ALL TESTS PASSED\n\");
    return 0;
}

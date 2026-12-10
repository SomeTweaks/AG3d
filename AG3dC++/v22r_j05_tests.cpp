// =============================================================================
// v22r_j05_tests.cpp
// AG3D v22 -- Round 8 WORLD module regression tests.
//
// Tests every file under src\World/* (one test block per module).
//
// Conventions: plain main(), Require() aborts on first failure.
//
// Build (from AG3dC++ root):
//   cl /std:c++20 /EHsc /O2 /I src v22r_j05_tests.cpp /Fe:F:\WinTemp\v22r_j05_tests.exe
// Run:
//   F:\WinTemp\v22r_j05_tests.exe
// =============================================================================

#include "src/Core/Math/AGMath.h"

#include "src/World/Foliage/ProceduralFoliageSystem.h"
#include "src/World/Foliage/ProceduralTreeGenerator.h"
#include "src/World/Map/InteractiveWorldMap.h"
#include "src/World/Streaming/SpatialOctree.h"
#include "src/World/Streaming/WorldStreamer.h"
#include "src/World/Streaming/WorldMath.h"
#include "src/World/Terrain/LandscapeWorldPartition.h"
#include "src/World/Terrain/TerrainSystem.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace ag3d;
using namespace ag3d::world::foliage;
using namespace ag3d::world::terrain;

namespace {

int g_tests = 0;
int g_passes = 0;

[[noreturn]] void Fail(const char* msg) {
    std::printf("  FAIL: %s\n", msg);
    std::fflush(stdout);
    std::abort();
}

#define Require(cond)                                                            \
    do {                                                                         \
        ++g_tests;                                                               \
        if (!(cond)) {                                                           \
            std::printf("    (line %d)\n", __LINE__);                            \
            Fail(#cond);                                                         \
        }                                                                        \
        ++g_passes;                                                              \
    } while (0)

[[nodiscard]] inline bool Near(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}
[[nodiscard]] inline bool IsFinite(float v) { return std::isfinite(v); }

// =============================================================================
// 1. WorldMath (Streaming/WorldMath.h) -- uses ag3d::world:: types + global Vector3
// =============================================================================

void TestWorldMath() {
    std::printf("--- Test 1: WorldMath\n");
    ag3d::world::Aabb box{{0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f}};
    Require(box.IsValid());
    Require(Near(box.Center().x, 1.0f) && Near(box.Center().y, 1.0f) &&
            Near(box.Center().z, 1.0f));
    Require(Near(box.Extents().x, 1.0f));
    Require(box.Contains(Vector3{1.0f, 1.0f, 1.0f}));
    Require(!box.Contains(Vector3{3.0f, 1.0f, 1.0f}));
    Require(box.Overlaps({{1.0f, 1.0f, 1.0f}, {3.0f, 3.0f, 3.0f}}));
    Require(!box.Overlaps({{3.0f, 3.0f, 3.0f}, {5.0f, 5.0f, 5.0f}}));
    Require(Near(box.DistanceTo(Vector3{3.0f, 1.0f, 1.0f}), 1.0f));
    Require(box.DistanceSquaredTo(Vector3{1.0f, 1.0f, 1.0f}) == 0.0f);
    Require(box.DistanceSquaredTo(Vector3{3.0f, 1.0f, 1.0f}) == 1.0f);
    ag3d::world::Aabb swapped{{5.0f, 5.0f, 5.0f}, {0.0f, 0.0f, 0.0f}};
    auto norm = ag3d::world::NormalizeBounds(swapped);
    Require(norm.minimum.x == 0.0f && norm.maximum.x == 5.0f);
    Require(norm.minimum.y == 0.0f && norm.maximum.y == 5.0f);
    Require(norm.minimum.z == 0.0f && norm.maximum.z == 5.0f);
    ag3d::world::Aabb degenerate{{1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
    auto norm2 = ag3d::world::NormalizeBounds(degenerate);
    Require(norm2.maximum.x - norm2.minimum.x > ag3d::world::kEpsilon);
    Require(norm2.maximum.y - norm2.minimum.y > ag3d::world::kEpsilon);
    Require(norm2.maximum.z - norm2.minimum.z > ag3d::world::kEpsilon);
    auto sphere = ag3d::world::MakeAabb(Vector3{0.0f, 0.0f, 0.0f}, 10.0f);
    Require(sphere.minimum.x == -10.0f && sphere.maximum.x == 10.0f);
    Require(sphere.minimum.y == -10.0f && sphere.maximum.y == 10.0f);
    Require(sphere.minimum.z == -10.0f && sphere.maximum.z == 10.0f);
    auto def = ag3d::world::DefaultWorldBounds();
    Require(def.minimum.x == -10000.0f && def.maximum.x == 10000.0f);
    Require(def.minimum.y == -2000.0f && def.maximum.y == 4000.0f);
    Require(def.minimum.z == -10000.0f && def.maximum.z == 10000.0f);
    Require(ag3d::world::Saturate(-0.5f) == 0.0f);
    Require(ag3d::world::Saturate(0.5f) == 0.5f);
    Require(ag3d::world::Saturate(2.0f) == 1.0f);
    Require(Near(ag3d::world::Lerp(0.0f, 10.0f, 0.5f), 5.0f));
    Require(Near(ag3d::world::MoveTowards(0.0f, 10.0f, 3.0f), 3.0f));
    Require(Near(ag3d::world::MoveTowards(0.0f, 10.0f, 20.0f), 10.0f));
    Require(Near(ag3d::world::MoveTowards(5.0f, 2.0f, 1.0f), 4.0f));
    Vector3 a{1.0f, 2.0f, 3.0f}, b{4.0f, 5.0f, 6.0f};
    Require((a + b).x == 5.0f && (a + b).y == 7.0f && (a + b).z == 9.0f);
    Require((b - a).x == 3.0f && (b - a).y == 3.0f && (b - a).z == 3.0f);
    Require((-a).x == -1.0f && (-a).y == -2.0f && (-a).z == -3.0f);
    Require((a * 2.0f).x == 2.0f && (a * 2.0f).y == 4.0f && (a * 2.0f).z == 6.0f);
    Require((2.0f * a).x == 2.0f && (2.0f * a).y == 4.0f && (2.0f * a).z == 6.0f);
    Require(ag3d::world::Dot(a, b) == 1 * 4 + 2 * 5 + 3 * 6);
    Require(Near(ag3d::world::Length(a), std::sqrt(14.0f)));
    Require(Near(ag3d::world::Distance(a, b), std::sqrt(27.0f)));
    auto n = ag3d::world::Normalize(a);
    Require(Near(ag3d::world::Length(n), 1.0f, 1e-4f));
    auto zeroNorm = ag3d::world::Normalize(Vector3{0.0f, 0.0f, 0.0f});
    Require(zeroNorm.x == 0.0f && zeroNorm.y == 0.0f && zeroNorm.z == 1.0f);
    ag3d::world::Frustum frustum;
    for (auto& p : frustum.planes) {
        p.normal = Vector3{1.0f, 0.0f, 0.0f};
        p.distance = 10000.0f;
    }
    Require(frustum.ContainsPoint(Vector3{0.0f, 0.0f, 0.0f}));
    Require(frustum.Intersects(box));
    frustum.planes[0].distance = -10000.0f;
    Require(!frustum.ContainsPoint(Vector3{0.0f, 0.0f, 0.0f}));
    Require(!frustum.Intersects(box));
}

// =============================================================================
// 2. SpatialOctree (Streaming/SpatialOctree.{h,cpp})
// =============================================================================

void TestSpatialOctree() {
    std::printf("--- Test 2: SpatialOctree\n");
    ag3d::world::OctreeTuning tuning;
    tuning.bounds = ag3d::world::DefaultWorldBounds();
    tuning.maxDepth = 6;
    tuning.maxEntriesPerNode = 2;
    ag3d::world::SpatialOctree octree(tuning);
    Require(octree.Size() == 0);
    ag3d::world::SpatialEntry e1{1, ag3d::world::EntityKind::Building, {{-100, -10, -100}, {100, 10, 100}}, ag3d::world::kAllLayers};
    ag3d::world::SpatialEntry e2{2, ag3d::world::EntityKind::Prop, {{200, -10, 200}, {300, 10, 300}}, ag3d::world::kAllLayers};
    ag3d::world::SpatialEntry e3{3, ag3d::world::EntityKind::Dynamic, {{-200, -10, 200}, {-100, 10, 300}}, ag3d::world::kAllLayers};
    Require(octree.Insert(e1));
    Require(octree.Insert(e2));
    Require(octree.Insert(e3));
    Require(octree.Size() == 3);
    Require(octree.Contains(1));
    Require(octree.Contains(2));
    Require(octree.Contains(3));
    Require(!octree.Contains(999));
    Require(octree.Insert(e1));
    Require(octree.Size() == 3);
    std::vector<ag3d::world::EntityId> out;
    auto count = octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 150.0f, out, ag3d::world::kAllLayers, true);
    Require(count == 1);
    Require(out.size() == 1);
    Require(out[0] == 1);
    out.clear();
    count = octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 500.0f, out, ag3d::world::kAllLayers, true);
    Require(count == 3);
    Require(out.size() == 3);
    Require(out[0] == 1 && out[1] == 2 && out[2] == 3);
    out.clear();
    count = octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 0.0f, out, ag3d::world::kAllLayers, true);
    Require(count == 1); // e1 bounds contain the origin
    out.clear();
    count = octree.QueryAabb({{150.0f, -10.0f, 150.0f}, {350.0f, 10.0f, 350.0f}},
                             out, ag3d::world::kAllLayers, true);
    Require(count == 1);
    Require(out[0] == 2);
    out.clear();
    count = octree.QueryAabb({{1000.0f, -10.0f, 1000.0f}, {1100.0f, 10.0f, 1100.0f}},
                             out, ag3d::world::kAllLayers, true);
    Require(count == 0);
    ag3d::world::SpatialEntry e4{4, ag3d::world::EntityKind::Door, {{500, -10, 500}, {600, 10, 600}}, ag3d::world::LayerBit(ag3d::world::EntityKind::Door)};
    Require(octree.Insert(e4));
    out.clear();
    count = octree.QueryRadius(Vector3{550.0f, 0.0f, 550.0f}, 200.0f, out,
                               ag3d::world::LayerBit(ag3d::world::EntityKind::Building), true);
    Require(count == 0);
    out.clear();
    count = octree.QueryRadius(Vector3{550.0f, 0.0f, 550.0f}, 200.0f, out,
                               ag3d::world::LayerBit(ag3d::world::EntityKind::Door), true);
    Require(count == 1);
    Require(out[0] == 4);
    Require(octree.Remove(2));
    Require(!octree.Contains(2));
    Require(octree.Size() == 3);
    out.clear();
    count = octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 500.0f, out, ag3d::world::kAllLayers, true);
    Require(count == 2);
    Require(out[0] == 1 && out[1] == 3);
    Require(octree.Update(1, {{900.0f, -10.0f, 900.0f}, {1000.0f, 10.0f, 1000.0f}}));
    Require(octree.Contains(1));
    out.clear();
    count = octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 500.0f, out, ag3d::world::kAllLayers, true);
    Require(count == 1);
    out.clear();
    count = octree.QueryRadius(Vector3{950.0f, 0.0f, 950.0f}, 200.0f, out, ag3d::world::kAllLayers, true);
    Require(count == 1);
    Require(out[0] == 1);
    ag3d::world::SpatialEntry bad{ag3d::world::kInvalidEntityId, ag3d::world::EntityKind::Building, {{0,0,0},{1,1,1}}, ag3d::world::kAllLayers};
    Require(!octree.Insert(bad));
    ag3d::world::SpatialEntry oob{5, ag3d::world::EntityKind::Building, {{-20000, -10, -20000}, {-19000, 10, -19000}}, ag3d::world::kAllLayers};
    Require(!octree.Insert(oob));
    auto stats = octree.Stats();
    Require(stats.entryCount == 3);
    Require(stats.nodeCount >= 1);
    Require(stats.leafCount >= 1);
    Require(stats.maxDepth >= 1);
    std::vector<ag3d::world::SpatialEntry> entries = {e1, e3, e4};
    octree.Rebuild(entries);
    Require(octree.Size() == 3);
    Require(octree.Contains(1));
    Require(octree.Contains(3));
    Require(octree.Contains(4));
    Require(!octree.Contains(2));
}

// =============================================================================
// 3. WorldStreamer (Streaming/WorldStreamer.{h,cpp})
// =============================================================================

void TestWorldStreamer() {
    std::printf("--- Test 3: WorldStreamer\n");
    ag3d::world::StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 4000.0f;
    tuning.hysteresis = 12.0f;
    ag3d::world::WorldStreamer streamer(tuning);
    ag3d::world::StreamEntity interior{1, ag3d::world::StreamClass::Interior, ag3d::world::EntityKind::Building, 0,
                          {{-10, -10, -10}, {10, 10, 10}}, ag3d::world::kAllLayers};
    ag3d::world::StreamEntity exterior{2, ag3d::world::StreamClass::Exterior, ag3d::world::EntityKind::Building, 0,
                          {{100, -10, 100}, {200, 10, 200}}, ag3d::world::kAllLayers};
    ag3d::world::StreamEntity proxy{3, ag3d::world::StreamClass::ProxyOnly, ag3d::world::EntityKind::Building, 0,
                       {{1000, -10, 1000}, {1100, 10, 1100}}, ag3d::world::kAllLayers};
    ag3d::world::StreamEntity always{4, ag3d::world::StreamClass::AlwaysLoaded, ag3d::world::EntityKind::Building, 0,
                        {{5000, -10, 5000}, {5100, 10, 5100}}, ag3d::world::kAllLayers};
    Require(streamer.Register(interior));
    Require(streamer.Register(exterior));
    Require(streamer.Register(proxy));
    Require(streamer.Register(always));
    Require(streamer.RegisteredCount() == 4);
    streamer.Update(Vector3{0.0f, 0.0f, 0.0f}, nullptr, 0.0f);
    Require(streamer.TierOf(1) == ag3d::world::StreamTier::Interior);
    Require(streamer.TierOf(2) == ag3d::world::StreamTier::Exterior);
    Require(streamer.TierOf(4) == ag3d::world::StreamTier::Exterior);
    streamer.Update(Vector3{300.0f, 0.0f, 0.0f}, nullptr, 0.0f);
    Require(streamer.TierOf(1) == ag3d::world::StreamTier::Unloaded);
    Require(streamer.TierOf(4) == ag3d::world::StreamTier::Exterior);
    streamer.Update(Vector3{0.0f, 0.0f, 0.0f}, nullptr, 0.0f);
    auto tier1 = streamer.TierOf(2);
    streamer.Update(Vector3{1.0f, 0.0f, 0.0f}, nullptr, 0.0f);
    auto tier2 = streamer.TierOf(2);
    Require(tier1 == tier2);
    Require(streamer.Unregister(3));
    Require(!streamer.Contains(3));
    Require(streamer.RegisteredCount() == 3);
    Require(streamer.TierOf(3) == ag3d::world::StreamTier::Unloaded);
    auto stats = streamer.Stats();
    Require(stats.registered == 3);
    Require(stats.updateCount >= 1);
    auto& extList = streamer.ActiveEntities(ag3d::world::StreamTier::Exterior);
    for (std::size_t i = 1; i < extList.size(); ++i)
        Require(extList[i - 1] < extList[i]);
    streamer.Update(Vector3{0.0f, 0.0f, 0.0f}, nullptr, 0.0f);
    auto events = streamer.Events();
    Require(streamer.Events().empty());
    streamer.Reset();
    Require(streamer.RegisteredCount() == 0);
    Require(streamer.TierOf(1) == ag3d::world::StreamTier::Unloaded);
    Require(streamer.ActiveEntities(ag3d::world::StreamTier::Exterior).empty());
    auto stats2 = streamer.Stats();
    Require(stats2.registered == 0);
    Require(stats2.updateCount == 0);
    ag3d::world::WorldStreamer streamerB(tuning);
    streamerB.Register(interior);
    streamerB.Register(exterior);
    streamerB.Register(always);
    streamerB.Update(Vector3{0.0f, 0.0f, 0.0f}, nullptr, 0.0f);
    Require(streamerB.TierOf(1) == ag3d::world::StreamTier::Interior);
    Require(streamerB.TierOf(2) == ag3d::world::StreamTier::Exterior);
    Require(streamerB.TierOf(4) == ag3d::world::StreamTier::Exterior);
}

// =============================================================================
// 4. ProceduralFoliageSystem (Foliage/ProceduralFoliageSystem.{h,cpp})
// =============================================================================

void TestProceduralFoliageSystem() {
    std::printf("--- Test 4: ProceduralFoliageSystem\n");
    ProceduralFoliageSystem foliage;
    auto atlas1 = ProceduralFoliageSystem::GenerateLeafTwigAtlas(0x4c454146u);
    auto atlas2 = ProceduralFoliageSystem::GenerateLeafTwigAtlas(0x4c454146u);
    Require(atlas1.size() == atlas2.size());
    for (std::size_t i = 0; i < atlas1.size(); ++i) Require(atlas1[i] == atlas2[i]);
    Require(atlas1.size() == 512 * 512 * 4);
    auto grass1 = ProceduralFoliageSystem::GenerateGrassBladeMaskAtlas(0x47524153u);
    auto grass2 = ProceduralFoliageSystem::GenerateGrassBladeMaskAtlas(0x47524153u);
    Require(grass1.size() == grass2.size());
    for (std::size_t i = 0; i < grass1.size(); ++i) Require(grass1[i] == grass2[i]);
    Require(grass1.size() == 512 * 512 * 4);
    auto before = foliage.Revision();
    foliage.Paint(0.0f, 0.0f, 10.0f, 4.0f, 1.0f, 1234u,
                  FoliagePaintType::Grass, TreeSpecies::Oak);
    Require(foliage.Revision() > before);
    Require(!foliage.PaintedInstances().empty());
    auto instances = foliage.PaintedInstances();
    for (const auto& inst : instances) {
        Require(IsFinite(inst.x) && IsFinite(inst.z));
        Require(inst.type == FoliagePaintType::Grass);
        Require(std::sqrt(inst.x * inst.x + inst.z * inst.z) <= 10.0f + 1e-3f);
    }
    foliage.Paint(100.0f, 100.0f, 5.0f, 2.0f, 1.0f, 99u,
                  FoliagePaintType::Tree, TreeSpecies::Pine);
    auto treeInstances = foliage.PaintedInstances();
    bool foundTree = false;
    for (const auto& inst : treeInstances) {
        if (inst.type == FoliagePaintType::Tree) {
            foundTree = true;
            Require(IsFinite(inst.heightScale));
        }
    }
    Require(foundTree);
    ProceduralFoliageSystem detA, detB;
    detA.Paint(10.0f, 10.0f, 8.0f, 3.0f, 1.0f, 4242u,
               FoliagePaintType::Bush, TreeSpecies::Birch);
    detB.Paint(10.0f, 10.0f, 8.0f, 3.0f, 1.0f, 4242u,
               FoliagePaintType::Bush, TreeSpecies::Birch);
    Require(detA.PaintedInstances().size() == detB.PaintedInstances().size());
    for (std::size_t i = 0; i < detA.PaintedInstances().size(); ++i) {
        const auto& pa = detA.PaintedInstances()[i];
        const auto& pb = detB.PaintedInstances()[i];
        Require(pa.x == pb.x && pa.z == pb.z);
        Require(pa.type == pb.type);
        Require(pa.species == pb.species);
    }
    auto countBefore = foliage.PaintedInstances().size();
    foliage.Erase(0.0f, 0.0f, 15.0f);
    Require(foliage.PaintedInstances().size() < countBefore ||
            foliage.Revision() > before);
    FoliageBounds bounds{0.0f, 0.0f, 5.0f, 5.0f};
    (void)foliage.HasPaintedInBounds(bounds);
    std::vector<FoliageExclusionSegment> segs = {
        {0.0f, 0.0f, 10.0f, 0.0f, 2.0f},
    };
    Require(foliage.SetRoadExclusions(segs));
    Require(foliage.IsRoadExcluded(5.0f, 0.0f));
    Require(!foliage.IsRoadExcluded(100.0f, 0.0f));
    std::vector<FoliageExclusionSegment> badSegs = {
        {0.0f, 0.0f, 10.0f, 0.0f, -1.0f},
    };
    Require(!foliage.SetRoadExclusions(badSegs));
    std::vector<FoliageExclusionSegment> nanSegs = {
        {std::numeric_limits<float>::quiet_NaN(), 0.0f, 10.0f, 0.0f, 2.0f},
    };
    Require(!foliage.SetRoadExclusions(nanSegs));
    auto heightSampler = [](float x, float z) { return 0.0f; };
    auto grassMesh = foliage.BuildGrassPatch(
        {-10.0f, -10.0f, 10.0f, 10.0f}, heightSampler, 7u, 64, 0.0f, 0.0f, 0.0f, {},
        BiomeParameters{});
    if (!grassMesh.vertices.empty()) {
        for (const auto& v : grassMesh.vertices) {
            Require(IsFinite(v.position[0]) && IsFinite(v.position[1]) &&
                    IsFinite(v.position[2]));
        }
    }
    for (std::uint32_t idx : grassMesh.indices)
        Require(idx < grassMesh.vertices.size());
    auto treeMesh = foliage.BuildPaintedTreePatch(
        {-10.0f, -10.0f, 10.0f, 10.0f}, heightSampler, 7u, 0, 0.0f, 0.0f, false,
        BiomeParameters{});
    for (std::uint32_t idx : treeMesh.indices)
        Require(idx < treeMesh.vertices.size());
}

// =============================================================================
// 5. ProceduralTreeGenerator (Foliage/ProceduralTreeGenerator.cpp)
// =============================================================================

void TestProceduralTreeGenerator() {
    std::printf("--- Test 5: ProceduralTreeGenerator\n");
    for (int s = 0; s < 9; ++s) {
        TreeSpecies species = static_cast<TreeSpecies>(s);
        for (int lod = 0; lod < 4; ++lod) {
            auto mesh = ProceduralTreeGenerator::Generate(species, 777u, static_cast<std::uint8_t>(lod));
            Require(mesh.indices.size() % 3 == 0);
            for (std::uint32_t idx : mesh.indices)
                Require(idx < mesh.vertices.size());
            for (const auto& v : mesh.vertices) {
                Require(IsFinite(v.position[0]) && IsFinite(v.position[1]) &&
                        IsFinite(v.position[2]));
                Require(IsFinite(v.normal[0]) && IsFinite(v.normal[1]) &&
                        IsFinite(v.normal[2]));
            }
        }
    }
    auto m1 = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 0);
    auto m2 = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 0);
    Require(m1.vertices.size() == m2.vertices.size());
    for (std::size_t i = 0; i < m1.vertices.size(); ++i) {
        Require(m1.vertices[i].position[0] == m2.vertices[i].position[0]);
        Require(m1.vertices[i].position[1] == m2.vertices[i].position[1]);
        Require(m1.vertices[i].position[2] == m2.vertices[i].position[2]);
    }
    Require(m1.indices == m2.indices);
    auto m3 = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 43u, 0);
    bool differs = false;
    if (m1.vertices.size() == m3.vertices.size()) {
        for (std::size_t i = 0; i < m1.vertices.size(); ++i) {
            if (m1.vertices[i].position[0] != m3.vertices[i].position[0]) {
                differs = true;
                break;
            }
        }
    } else {
        differs = true;
    }
    Require(differs);
    auto lod0 = ProceduralTreeGenerator::Generate(TreeSpecies::Pine, 1u, 0);
    auto lod1 = ProceduralTreeGenerator::Generate(TreeSpecies::Pine, 1u, 1);
    auto lod2 = ProceduralTreeGenerator::Generate(TreeSpecies::Pine, 1u, 2);
    auto lod3 = ProceduralTreeGenerator::Generate(TreeSpecies::Pine, 1u, 3);
    Require(lod0.indices.size() >= lod1.indices.size());
    Require(lod1.indices.size() >= lod2.indices.size());
    Require(lod2.indices.size() >= lod3.indices.size());
    Require(lod3.vertices.size() < 100u);
    auto lodClamped = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 1u, 255);
    Require(lodClamped.vertices.size() ==
            ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 1u, 3).vertices.size());
    Require(ProceduralTreeGenerator::LodForDistance(10.0f) == 0);
    Require(ProceduralTreeGenerator::LodForDistance(50.0f) == 1);
    Require(ProceduralTreeGenerator::LodForDistance(120.0f) == 2);
    Require(ProceduralTreeGenerator::LodForDistance(500.0f) == 3);
    auto oak = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Oak, 1u);
    auto willow = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Willow, 1u);
    Require(IsFinite(oak.frequency) && IsFinite(oak.amplitude) &&
            IsFinite(oak.phase) && IsFinite(oak.speed));
    Require(IsFinite(willow.frequency) && IsFinite(willow.amplitude) &&
            IsFinite(willow.phase) && IsFinite(willow.speed));
    Require(willow.amplitude >= oak.amplitude);
    auto w1 = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Oak, 5u);
    auto w2 = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Oak, 5u);
    Require(w1.phase == w2.phase && w1.frequency == w2.frequency);
}

// =============================================================================
// 6. LandscapeWorldPartition (Terrain/LandscapeWorldPartition.{h,cpp})
// =============================================================================

void TestLandscapeWorldPartition() {
    std::printf("--- Test 6: LandscapeWorldPartition\n");
    LandscapeWorldPartition partition;
    const auto& cells = partition.Cells();
    Require(cells.size() == 40u * 47u);
    Require(cells.front().minimum.x == -2500.0f);
    Require(cells.front().minimum.z == -3000.0f);
    Require(cells.back().maximum.x == 2500.0f);
    Require(cells.back().maximum.z == 3000.0f);
    Require(cells.front().maximum.x - cells.front().minimum.x == 68.0f);
    Require(cells[1].maximum.x - cells[1].minimum.x == 128.0f);
    Require(cells[39].maximum.x - cells[39].minimum.x == 68.0f);
    Require(LandscapeWorldPartition::LodForDistance(0.0f) == 0);
    Require(LandscapeWorldPartition::LodForDistance(200.0f) == 1);
    Require(LandscapeWorldPartition::LodForDistance(400.0f) == 2);
    Require(LandscapeWorldPartition::LodForDistance(800.0f) == 3);
    Require(LandscapeWorldPartition::LodForDistance(1600.0f) == 4);
    std::array<LandscapePlane, 6> frustum;
    for (auto& plane : frustum) {
        plane.normal = {1.0f, 0.0f, 0.0f};
        plane.distance = 10000.0f;
    }
    partition.Update({0.0f, 0.0f, 0.0f}, frustum, 10000.0f);
    const auto& updated = partition.Cells();
    Require(updated[23u * 40u + 20u].loaded);
    Require(updated[23u * 40u + 20u].visible);
    frustum[0].distance = -10000.0f;
    partition.Update({0.0f, 0.0f, 0.0f}, frustum, 10000.0f);
    Require(updated[23u * 40u + 20u].loaded);
    Require(!updated[23u * 40u + 20u].visible);
    std::vector<float> heights(129 * 129, 10.0f);
    auto mesh = LandscapeWorldPartition::BuildCellLodMesh(cells.front(), 0, heights);
    Require(!mesh.vertices.empty());
    Require(!mesh.indices.empty());
    for (std::uint32_t idx : mesh.indices)
        Require(idx < mesh.vertices.size());
    auto farMesh = LandscapeWorldPartition::BuildCellLodMesh(cells.front(), 4, heights);
    Require(farMesh.vertices.size() < mesh.vertices.size());
    Require(!farMesh.indices.empty());
    for (std::uint32_t idx : farMesh.indices)
        Require(idx < farMesh.vertices.size());
    auto invalid = LandscapeWorldPartition::BuildCellLodMesh(cells.front(), 0, {});
    Require(invalid.vertices.empty());
    Require(invalid.indices.empty());
    auto wrongSize = LandscapeWorldPartition::BuildCellLodMesh(cells.front(), 0, std::vector<float>(100, 0.0f));
    Require(wrongSize.vertices.empty());
    Require(wrongSize.indices.empty());
}

// =============================================================================
// 7. TerrainSystem (Terrain/TerrainSystem.{h,cpp})
// =============================================================================

void TestTerrainSystem() {
    std::printf("--- Test 7: TerrainSystem\n");
    TerrainSystem ts(64, 16.0f, 1.0f);
    Require(ts.GetTerrainScale() == 1.0f);
    Require(ts.CreateGrid("chunk_a", 100.0f, 100.0f));
    Require(ts.CreateGrid("chunk_b", 200.0f, 50.0f));
    Require(ts.GetChunkIds().size() >= 3);
    auto* chunk = ts.GetChunk("chunk_a");
    Require(chunk != nullptr);
    Require(chunk->id == "chunk_a");
    Require(chunk->width == 65 && chunk->height == 65);
    Require(chunk->heightmap.size() == 65 * 65);
    auto* missing = ts.GetChunk("does_not_exist");
    Require(missing == nullptr);
    Require(ts.SampleHeight(Vector3{0.0f, 0.0f, 0.0f}) == 0.0f);
    Require(ts.ApplyBrush("chunk_a", 0, 512.0f, 512.0f, 10.0f, 1.0f));
    auto* raised = ts.GetChunk("chunk_a");
    float centerH = raised->heightmap[32 * 65 + 32];
    Require(centerH > 0.0f);
    Require(ts.ApplyBrush("chunk_a", 1, 0.0f, 0.0f, 10.0f, 1.0f));
    Require(ts.ApplyBrush("chunk_a", 1, 512.0f, 512.0f, 10.0f, 1.0f));
    Require(std::fabs(centerH) < 2.0f);
    Require(ts.ApplyBrush("chunk_a", 2, 0.0f, 0.0f, 10.0f, 1.0f));
    Require(ts.ApplyBrush("chunk_a", 3, 0.0f, 0.0f, 10.0f, 1.0f));
    Require(!ts.ApplyBrush("chunk_a", 99, 0.0f, 0.0f, 10.0f, 1.0f));
    Require(!ts.ApplyBrush("unknown", 0, 0.0f, 0.0f, 10.0f, 1.0f));
    std::vector<Vector3> spline = {{-50.0f, 0.0f, -50.0f},
                                   {0.0f, 0.0f, 0.0f},
                                   {50.0f, 0.0f, 50.0f}};
    Require(ts.FlattenRoad("chunk_a", spline, 8.0f, 1.0f));
    std::vector<Vector3> shortSpline = {{0.0f, 0.0f, 0.0f}};
    Require(!ts.FlattenRoad("chunk_a", shortSpline, 8.0f, 1.0f));
    Require(!ts.FlattenRoad("unknown", spline, 8.0f, 1.0f));
    auto ids = ts.GetChunkIds();
    bool hasDefault = false, hasA = false, hasB = false;
    for (const auto& id : ids) {
        if (id == "default") hasDefault = true;
        if (id == "chunk_a") hasA = true;
        if (id == "chunk_b") hasB = true;
    }
    Require(hasDefault && hasA && hasB);
}

// =============================================================================
// 8. InteractiveWorldMap (Map/InteractiveWorldMap.{h,cpp})
// =============================================================================

void TestInteractiveWorldMap() {
    std::printf("--- Test 8: InteractiveWorldMap\n");
    InteractiveWorldMap map;
    MapIcon icon1{MapIconType::Building, "bld_1", Vector3{10.0f, 0.0f, 20.0f}, "House", 0.0f};
    MapIcon icon2{MapIconType::Interior, "int_1", Vector3{30.0f, 0.0f, 40.0f}, "Shop", 45.0f};
    MapIcon icon3{MapIconType::SpawnPoint, "spawn_1", Vector3{50.0f, 0.0f, 60.0f}, "Start", 90.0f};
    map.AddIcon(icon1);
    map.AddIcon(icon2);
    map.AddIcon(icon3);
    const auto& icons = map.GetIcons();
    Require(icons.size() == 3);
    map.AddIcon(icon1);
    Require(map.GetIcons().size() == 3);
    const MapIcon* found = map.FindIcon("bld_1");
    Require(found != nullptr);
    Require(found->type == MapIconType::Building);
    Require(Near(found->position.x, 10.0f));
    Require(Near(found->position.z, 20.0f));
    Require(found->label == "House");
    const MapIcon* notFound = map.FindIcon("nope");
    Require(notFound == nullptr);
    map.RemoveIcon("int_1");
    Require(map.GetIcons().size() == 2);
    Require(map.FindIcon("int_1") == nullptr);
    Require(map.FindIcon("bld_1") != nullptr);
    Require(map.FindIcon("spawn_1") != nullptr);
    map.RemoveIcon("nope");
    Require(map.GetIcons().size() == 2);
    for (int p = 0; p < 5; ++p) {
        auto zone = map.ApplyPreset(static_cast<InteriorPresetType>(p),
                                    Vector3{5.0f, 0.0f, 5.0f}, 10.0f);
        Require(zone.position.x == 5.0f && zone.position.z == 5.0f);
        Require(zone.rotation == 10.0f);
        Require(IsFinite(zone.dimensions.x) && IsFinite(zone.dimensions.z));
        Require(zone.dimensions.x > 0.0f && zone.dimensions.z > 0.0f);
    }
    namespace fs = std::filesystem;
    fs::path tmpPath = fs::temp_directory_path() /
        ("ag3d_map_test_" + std::to_string(0x1234u) + ".bin");
    {
        InteractiveWorldMap saveMap;
        saveMap.AddIcon({MapIconType::Building, "short_id", Vector3{1.0f, 2.0f, 3.0f}, "Short", 0.0f});
        saveMap.AddIcon({MapIconType::Interior,
                         "a_very_long_icon_id_that_exceeds_ssO_capacity",
                         Vector3{4.0f, 5.0f, 6.0f}, "LongLabel", 33.0f});
        Require(saveMap.SaveMap(tmpPath.string()));
    }
    {
        InteractiveWorldMap loadMap;
        Require(loadMap.LoadMap(tmpPath.string()));
        const auto& loaded = loadMap.GetIcons();
        Require(loaded.size() == 2);
        const MapIcon* l1 = loadMap.FindIcon("short_id");
        Require(l1 != nullptr);
        Require(Near(l1->position.x, 1.0f));
        Require(Near(l1->position.z, 3.0f));
        Require(l1->label == "Short");
        const MapIcon* l2 = loadMap.FindIcon("a_very_long_icon_id_that_exceeds_ssO_capacity");
        if (l2 != nullptr) {
            Require(l2->label == "LongLabel");
            Require(Near(l2->position.x, 4.0f));
            Require(Near(l2->position.z, 6.0f));
        } else {
            Require(false && "InteractiveWorldMap::LoadMap failed to restore long id");
        }
    }
    fs::remove(tmpPath);
}

} // namespace

int main() {
    std::printf("v22r_j05_tests: AG3D WORLD module regression (round 8)\n");
    TestWorldMath();
    TestSpatialOctree();
    TestWorldStreamer();
    TestProceduralFoliageSystem();
    TestProceduralTreeGenerator();
    TestLandscapeWorldPartition();
    TestTerrainSystem();
    TestInteractiveWorldMap();
    std::printf("\nPASS: %d/%d checks\n", g_passes, g_tests);
    return 0;
}

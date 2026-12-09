// ============================================================================
// v22r_f04_tests.cpp - AG3D v22 Review Round f (WORLD, round 6) regression tests.
//
// Covers every module under src/World:
//   - Terrain:      TerrainSystem, LandscapeWorldPartition
//   - Streaming:    WorldStreamer, SpatialOctree, WorldMath
//   - Pathfinding:  GridNav v22
//   - Map:          InteractiveWorldMap
//   - Foliage:      ProceduralFoliageSystem, ProceduralTreeGenerator
//
// Standalone, renderer-free (no D3D12). Link TerrainSystem, WorldStreaming,
// NavV22, ProceduralFoliage, InteractiveWorldMap.
// ============================================================================

#include  World/Terrain/TerrainSystem.h
#include World/Terrain/LandscapeWorldPartition.h
#include World/Streaming/WorldStreamer.h
#include World/Streaming/SpatialOctree.h
#include World/Streaming/WorldMath.h
#include World/Pathfinding/v22/GridNav.h
#include World/Map/InteractiveWorldMap.h
#include World/Foliage/ProceduralFoliageSystem.h
#include World/Foliage/ProceduralTreeGenerator.h
#include Core/Math/AGMath.h

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace ag3d::world;
using namespace ag3d::world::terrain;
using namespace ag3d::world::foliage;
using namespace ag3d::world::nav;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << FAIL:  << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

StreamEntity MakeStreamEntity(EntityId id, StreamClass streamClass,
                              const Vector3& position, float radius = 1.0f,
                              EntityKind kind = EntityKind::Building) {
    StreamEntity e;
    e.id = id;
    e.streamClass = streamClass;
    e.kind = kind;
    e.assetId = id * 13u;
    e.bounds = MakeAabb(position, radius);
    e.layerMask = LayerBit(kind);
    return e;
}

SpatialEntry MakeSpatialEntry(EntityId id, const Vector3& center,
                              float radius, EntityKind kind = EntityKind::Building) {
    SpatialEntry e;
    e.id = id;
    e.kind = kind;
    e.bounds = MakeAabb(center, radius);
    e.layerMask = LayerBit(kind);
    return e;
}

void TestTerrainSystem() {
    TerrainSystem ts;
    Check(ts.GetTerrainScale() == 1.0f, " default terrain scale is 1\);
 Check(ts.GetChunk(\default\) != nullptr, \ctor creates default chunk\);
 Check(ts.GetChunk(\missing\) == nullptr, \unknown chunk returns null\);

 auto ids = ts.GetChunkIds();
 bool hasDefault = false;
 for (const auto& id : ids) {
 if (id == \default\) hasDefault = true;
 }
 Check(hasDefault, \GetChunkIds includes default chunk\);

 Check(ts.CreateGrid(\grid1\, 100.0f, 100.0f), \create grid1\);
 Check(ts.GetChunk(\grid1\) != nullptr, \grid1 chunk exists\);
 if (auto* c = ts.GetChunk(\grid1\)) {
 Check(c->width == 65 && c->height == 65, \default chunk is 65x65\);
 Check(c->heightmap.size() == 65u * 65u, \heightmap sized\);
 float before = c->heightmap[32 * 65 + 32];
 Check(ts.ApplyBrush(\grid1\, 0, 0.0f, 0.0f, 10.0f, 5.0f), \raise brush applies\);
 Check(c->heightmap[32 * 65 + 32] > before, \raise increases center height\);
 Check(ts.ApplyBrush(\grid1\, 1, 0.0f, 0.0f, 10.0f, 5.0f), \lower brush applies\);
 Check(ts.ApplyBrush(\grid1\, 2, 0.0f, 0.0f, 10.0f, 0.0f), \smooth brush applies\);
 Check(ts.ApplyBrush(\grid1\, 3, 0.0f, 0.0f, 10.0f, 0.0f), \flatten brush applies\);
 Check(ts.ApplyBrush(\missing\, 0, 0.0f, 0.0f, 1.0f, 1.0f) == false,
 \brush on missing chunk fails\);
 Check(ts.ApplyBrush(\grid1\, 99, 0.0f, 0.0f, 1.0f, 1.0f) == false,
 \invalid brush type returns false\);
 }
 Check(ts.FlattenRoad(\grid1\, {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 10.0f}},
 4.0f, 0.5f), \flatten road applies\);
 Check(ts.FlattenRoad(\grid1\, {}, 4.0f, 0.5f) == false,
 \empty spline rejected\);
 Check(ts.FlattenRoad(\grid1\, {{0.0f, 0.0f, 0.0f}}, 4.0f, 0.5f) == false,
 \single-point spline rejected\);
 Check(ts.FlattenRoad(\missing\, {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 10.0f}},
 4.0f, 0.5f) == false,
 \road on missing chunk fails\);

 Check(Near(ts.SampleHeight({123.0f, 0.0f, 456.0f}), 0.0f),
 \SampleHeight reads default chunk height 0 \);
}

void TestLandscapeWorldPartition() {
 LandscapeWorldPartition partition;
 Check(partition.Cells().size() == 40u * 47u, \partition builds 40x47 cells\);

 Check(LandscapeWorldPartition::LodForDistance(0.0f) == 0, \lod0 below 160\);
 Check(LandscapeWorldPartition::LodForDistance(159.9f) == 0, \lod0 159.9\);
 Check(LandscapeWorldPartition::LodForDistance(160.0f) == 1, \lod1 at 160\);
 Check(LandscapeWorldPartition::LodForDistance(319.9f) == 1, \lod1 319.9\);
 Check(LandscapeWorldPartition::LodForDistance(320.0f) == 2, \lod2 at 320\);
 Check(LandscapeWorldPartition::LodForDistance(639.9f) == 2, \lod2 639.9\);
 Check(LandscapeWorldPartition::LodForDistance(640.0f) == 3, \lod3 at 640\);
 Check(LandscapeWorldPartition::LodForDistance(1279.9f) == 3, \lod3 1279.9\);
 Check(LandscapeWorldPartition::LodForDistance(1280.0f) == 4, \lod4 at 1280\);
 Check(LandscapeWorldPartition::LodForDistance(5000.0f) == 4, \lod4 far\);

 LandscapeVector3 camera{0.0f, 0.0f, 0.0f};
 std::array<LandscapePlane, 6> frustum{};
 frustum[0] = {{1.0f, 0.0f, 0.0f}, -1000.0f};
 frustum[1] = {{-1.0f, 0.0f, 0.0f}, 1000.0f};
 frustum[2] = {{0.0f, 1.0f, 0.0f}, -1000.0f};
 frustum[3] = {{0.0f, -1.0f, 0.0f}, 1000.0f};
 frustum[4] = {{0.0f, 0.0f, 1.0f}, -1000.0f};
 frustum[5] = {{0.0f, 0.0f, -1.0f}, 1000.0f};
 partition.Update(camera, frustum, 5000.0f);

 std::uint32_t loaded = 0, visible = 0;
 for (const auto& cell : partition.Cells()) {
 if (cell.loaded) ++loaded;
 if (cell.visible) ++visible;
 Check(cell.lod <= 4u, \lod in range\);
 }
 Check(loaded > 0u, \some cells loaded\);
 Check(visible > 0u, \some cells visible\);

 std::vector<float> heights(129u * 129u, 10.0f);
 LandscapePartitionCell cell{};
 cell.minimum = {0.0f, 0.0f, 0.0f};
 cell.maximum = {128.0f, 100.0f, 128.0f};
 auto mesh = LandscapeWorldPartition::BuildCellLodMesh(cell, 0, heights, 32.0f);
 Check(!mesh.vertices.empty(), \lod0 mesh has vertices\);
 Check(!mesh.indices.empty(), \lod0 mesh has indices\);
 Check(mesh.indices.size() % 3u == 0u, \lod0 indices are triangles\);

 auto meshLod4 = LandscapeWorldPartition::BuildCellLodMesh(cell, 4, heights, 32.0f);
 Check(meshLod4.vertices.size() <= mesh.vertices.size(),
 \higher lod does not exceed lod0 vertex count\);
}

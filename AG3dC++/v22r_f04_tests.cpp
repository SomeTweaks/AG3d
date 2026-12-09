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
void TestWorldStreamer() {
    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 1000.0f;
    tuning.hysteresis = 12.0f;
    WorldStreamer streamer(tuning);

    Check(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {0.0f, 0.0f, 0.0f})), " register e1\);
 Check(streamer.Register(MakeStreamEntity(2, StreamClass::Interior, {30.0f, 0.0f, 0.0f}, 0.5f, EntityKind::InteriorProp)), \register e2\);
 Check(streamer.Register(MakeStreamEntity(3, StreamClass::Exterior, {200.0f, 0.0f, 0.0f})), \register e3\);
 Check(streamer.Register(MakeStreamEntity(4, StreamClass::Exterior, {500.0f, 0.0f, 0.0f})), \register e4\);
 Check(streamer.Register(MakeStreamEntity(5, StreamClass::Exterior, {2000.0f, 0.0f, 0.0f})), \register e5\);
 Check(streamer.Register(MakeStreamEntity(6, StreamClass::AlwaysLoaded, {5000.0f, 0.0f, 0.0f})), \register e6\);
 Check(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {0.0f, 0.0f, 0.0f})) == false,
 \duplicate id rejected\);
 Check(streamer.RegisteredCount() == 6u, \6 entities registered\);

 streamer.Update({0.0f, 0.0f, 0.0f});
 Check(streamer.TierOf(1) == StreamTier::Exterior, \e1 exterior\);
 Check(streamer.TierOf(2) == StreamTier::Interior, \e2 interior\);
 Check(streamer.TierOf(3) == StreamTier::Exterior, \e3 exterior\);
 Check(streamer.TierOf(4) == StreamTier::Proxy, \e4 proxy\);
 Check(streamer.TierOf(5) == StreamTier::Unloaded, \e5 unloaded\);
 Check(streamer.TierOf(6) == StreamTier::Exterior, \e6 always loaded -> exterior\);

 Check(streamer.IsActive(1) && streamer.IsActive(6), \active entities\);
 Check(!streamer.IsActive(5), \e5 not active\);

 auto ext = streamer.ActiveEntities(StreamTier::Exterior);
 Check(ext.size() >= 3u, \exterior list has e1,e3,e6\);

 Check(streamer.Unregister(5), \unregister e5\);
 Check(streamer.Unregister(5) == false, \e5 already gone\);
 Check(streamer.Contains(5) == false, \e5 not contained\);

 Check(std::strcmp(WorldStreamer::TierName(StreamTier::Proxy), \Proxy\) == 0, \tier name\);
 Check(std::strcmp(WorldStreamer::ClassName(StreamClass::AlwaysLoaded), \AlwaysLoaded\) == 0,
 \class name\);

 WorldStreamer hyst(tuning);
 hyst.Register(MakeStreamEntity(10, StreamClass::Exterior, {240.0f, 0.0f, 0.0f}));
 hyst.Update({0.0f, 0.0f, 0.0f});
 Check(hyst.TierOf(10) == StreamTier::Exterior, \e10 at 240 exterior\);
 hyst.Update({-20.0f, 0.0f, 0.0f});
 Check(hyst.TierOf(10) == StreamTier::Exterior, \hysteresis keeps e10 at 260\);
 hyst.Update({-25.0f, 0.0f, 0.0f});
 Check(hyst.TierOf(10) == StreamTier::Unloaded, \beyond hysteresis e10 unloads\);

 Check(streamer.UpdateEntityBounds(1, MakeAabb({10.0f, 0.0f, 0.0f}, 1.0f)),
 \update bounds\);
 Check(streamer.UpdateEntityBounds(999, MakeAabb({0.0f, 0.0f, 0.0f}, 1.0f)) == false,
 \update unknown id fails\);

 WorldStreamer a(tuning), b(tuning);
 for (int id = 1; id <= 6; ++id) {
 StreamClass cls = (id == 2) ? StreamClass::Interior :
 (id == 6) ? StreamClass::AlwaysLoaded : StreamClass::Exterior;
 Vector3 pos = (id == 1) ? Vector3{0.0f, 0.0f, 0.0f} :
 (id == 2) ? Vector3{30.0f, 0.0f, 0.0f} :
 (id == 3) ? Vector3{200.0f, 0.0f, 0.0f} :
 (id == 4) ? Vector3{500.0f, 0.0f, 0.0f} :
 (id == 5) ? Vector3{2000.0f, 0.0f, 0.0f} :
 Vector3{5000.0f, 0.0f, 0.0f};
 float rad = (id == 2) ? 0.5f : 1.0f;
 a.Register(MakeStreamEntity(static_cast<EntityId>(id), cls, pos, rad));
 b.Register(MakeStreamEntity(static_cast<EntityId>(id), cls, pos, rad));
 }
 a.Update({0.0f, 0.0f, 0.0f});
 b.Update({0.0f, 0.0f, 0.0f});
 Check(a.ActiveEntities(StreamTier::Exterior) == b.ActiveEntities(StreamTier::Exterior),
 \streamer exterior list deterministic\);
 Check(a.ActiveEntities(StreamTier::Interior) == b.ActiveEntities(StreamTier::Interior),
 \streamer interior list deterministic\);
}

void TestSpatialOctreeAndMath() {
 OctreeTuning tuning;
 tuning.bounds = MakeAabb({-512.0f, -64.0f, -512.0f}, {512.0f, 256.0f, 512.0f});
 tuning.maxDepth = 6;
 tuning.maxEntriesPerNode = 4;
 tuning.minNodeExtent = 1.0f;
 SpatialOctree octree(tuning);

 Check(octree.Insert(MakeSpatialEntry(1, {0.0f, 0.0f, 0.0f}, 1.0f)), \insert e1\);
 Check(octree.Insert(MakeSpatialEntry(2, {10.0f, 0.0f, 0.0f}, 1.0f)), \insert e2\);
 Check(octree.Insert(MakeSpatialEntry(3, {200.0f, 0.0f, 0.0f}, 1.0f)), \insert e3 distant\);
 Check(octree.Insert(MakeSpatialEntry(4, {0.0f, 0.0f, 10.0f}, 1.0f, EntityKind::Prop)), \insert e4 prop\);
 Check(octree.Size() == 4u, \octree holds 4\);
 Check(octree.Contains(3), \contains e3\);

 Check(octree.Insert(MakeSpatialEntry(7, {4000.0f, 0.0f, 0.0f}, 1.0f)) == false,
 \out of bounds rejected\);
 Check(octree.Size() == 4u, \still 4 after rejected insert\);

 std::vector<EntityId> ids;
 Check(octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, ids) == 3u, \radius finds 3 near entries\);
 Check(ids == std::vector<EntityId>({1u, 2u, 4u}), \radius results sorted by id\);

 std::vector<EntityId> props;
 octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, props, LayerBit(EntityKind::Prop));
 Check(props == std::vector<EntityId>({4u}), \layer mask filters\);

 std::vector<EntityId> aabbIds;
 octree.QueryAabb(MakeAabb({-2.0f, -2.0f, -2.0f}, {2.0f, 2.0f, 2.0f}), aabbIds);
 Check(aabbIds == std::vector<EntityId>({1u}), \aabb query\);

 Frustum frustum;
 frustum.planes[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};
 frustum.planes[1] = {{-1.0f, 0.0f, 0.0f}, 100.0f};
 frustum.planes[2] = {{0.0f, 1.0f, 0.0f}, 0.0f};
 frustum.planes[3] = {{0.0f, -1.0f, 0.0f}, 100.0f};
 frustum.planes[4] = {{0.0f, 0.0f, 1.0f}, 0.0f};
 frustum.planes[5] = {{0.0f, 0.0f, -1.0f}, 100.0f};
 std::vector<EntityId> visible;
 octree.QueryFrustum(frustum, visible);
 Check(visible == std::vector<EntityId>({1u, 2u, 4u}), \frustum query\);

 Check(octree.Remove(4), \remove e4\);
 Check(!octree.Contains(4), \e4 not contained\);
 Check(octree.Size() == 3u, \size 3\);

 Check(octree.Update(1, MakeAabb({300.0f, 0.0f, 0.0f}, 1.0f)), \update e1 moves\);
 std::vector<EntityId> afterMove;
 octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, afterMove);
 Check(std::find(afterMove.begin(), afterMove.end(), 1u) == afterMove.end(),
 \moved e1 leaves old radius\);
 octree.QueryRadius({300.0f, 0.0f, 0.0f}, 15.0f, afterMove);
 Check(afterMove == std::vector<EntityId>({1u}), \moved e1 found at new position\);

 Check(Saturate(-0.5f) == 0.0f && Saturate(0.5f) == 0.5f && Saturate(1.5f) == 1.0f, \saturate\);
 Check(Near(Lerp(0.0f, 10.0f, 0.5f), 5.0f), \lerp\);
 Check(Near(MoveTowards(0.0f, 10.0f, 3.0f), 3.0f), \move towards\);
 Check(Near(MoveTowards(0.0f, 10.0f, 20.0f), 10.0f), \move towards clamps\);

 Aabb box{{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 10.0f}};
 Check(box.Contains({5.0f, 5.0f, 5.0f}), \aabb contains point\);
 Check(!box.Contains({15.0f, 5.0f, 5.0f}), \aabb outside\);
 Check(box.Overlaps(MakeAabb({5.0f, 5.0f, 5.0f}, 2.0f)), \aabb overlaps\);
 Check(!box.Overlaps(MakeAabb({20.0f, 5.0f, 5.0f}, 2.0f)), \aabb no overlap\);
 Check(Near(box.DistanceTo({15.0f, 5.0f, 5.0f}), 5.0f), \aabb distance\);
 Check(box.IsValid(), \aabb valid\);
 Aabb inverted{{10.0f, 10.0f, 10.0f}, {0.0f, 0.0f, 0.0f}};
 Aabb norm = NormalizeBounds(inverted);
 Check(Near(norm.minimum.x, 0.0f) && Near(norm.maximum.x, 10.0f), \normalize bounds\);

 Aabb sphereBounds = MakeAabb({3.0f, 4.0f, 5.0f}, 2.0f);
 Check(Near(sphereBounds.minimum.x, 1.0f), \make aabb\);

 Plane plane{{0.0f, 1.0f, 0.0f}, 0.0f};
 Check(Near(plane.SignedDistance({0.0f, 5.0f, 0.0f}), 5.0f), \plane signed distance\);
 Check(Near(plane.SignedDistance({0.0f, -3.0f, 0.0f}), -3.0f), \plane negative\);

 Frustum f;
 f.planes[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};
 f.planes[1] = {{-1.0f, 0.0f, 0.0f}, 10.0f};
 f.planes[2] = {{0.0f, 1.0f, 0.0f}, 0.0f};
 f.planes[3] = {{0.0f, -1.0f, 0.0f}, 10.0f};
 f.planes[4] = {{0.0f, 0.0f, 1.0f}, 0.0f};
 f.planes[5] = {{0.0f, 0.0f, -1.0f}, 10.0f};
 Check(f.ContainsPoint({5.0f, 5.0f, 5.0f}), \frustum contains\);
 Check(!f.ContainsPoint({15.0f, 5.0f, 5.0f}), \frustum outside x\);
 Check(!f.ContainsPoint({5.0f, -1.0f, 5.0f}), \frustum outside y\);
 Check(f.Intersects(MakeAabb({5.0f, 5.0f, 5.0f}, 1.0f)), \frustum intersects box\);
 Check(!f.Intersects(MakeAabb({15.0f, 5.0f, 5.0f}, 1.0f)), \frustum rejects box\);
}

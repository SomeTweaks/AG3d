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

#include "World/Terrain/TerrainSystem.h"
#include "World/Terrain/LandscapeWorldPartition.h"
#include "World/Streaming/WorldStreamer.h"
#include "World/Streaming/SpatialOctree.h"
#include "World/Streaming/WorldMath.h"
#include "World/Pathfinding/v22/GridNav.h"
#include "World/Map/InteractiveWorldMap.h"
#include "World/Foliage/ProceduralFoliageSystem.h"
#include "World/Foliage/ProceduralTreeGenerator.h"
#include "Core/Math/AGMath.h"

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


using namespace ag3d::world;
using namespace ag3d::world::terrain;
using namespace ag3d::world::foliage;
using namespace ag3d::world::nav;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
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
    Check(ts.GetTerrainScale() == 1.0f, "default terrain scale is 1");
    Check(ts.GetChunk("default") != nullptr, "ctor creates default chunk");
    Check(ts.GetChunk("missing") == nullptr, "unknown chunk returns null");

    auto ids = ts.GetChunkIds();
    bool hasDefault = false;
    for (const auto& id : ids) {
        if (id == "default") hasDefault = true;
    }
    Check(hasDefault, "GetChunkIds includes default chunk");

    Check(ts.CreateGrid("grid1", 100.0f, 100.0f), "create grid1");
    Check(ts.GetChunk("grid1") != nullptr, "grid1 chunk exists");
    if (auto* c = ts.GetChunk("grid1")) {
        Check(c->width == 65 && c->height == 65, "default chunk is 65x65");
        Check(c->heightmap.size() == 65u * 65u, "heightmap sized");
        float before = c->heightmap[32 * 65 + 32];
        Check(ts.ApplyBrush("grid1", 0, 32.0f, 32.0f, 10.0f, 5.0f), "raise brush applies");
        Check(c->heightmap[32 * 65 + 32] > before, "raise increases center height");
        Check(ts.ApplyBrush("grid1", 1, 32.0f, 32.0f, 10.0f, 5.0f), "lower brush applies");
        Check(ts.ApplyBrush("grid1", 2, 32.0f, 32.0f, 10.0f, 0.0f), "smooth brush applies");
        Check(ts.ApplyBrush("grid1", 3, 32.0f, 32.0f, 10.0f, 0.0f), "flatten brush applies");
        Check(ts.ApplyBrush("missing", 0, 0.0f, 0.0f, 1.0f, 1.0f) == false,
            "brush on missing chunk fails");
        Check(ts.ApplyBrush("grid1", 99, 0.0f, 0.0f, 1.0f, 1.0f) == false,
            "invalid brush type returns false");
    }
    Check(ts.FlattenRoad("grid1", {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 10.0f}},
                           4.0f, 0.5f), "flatten road applies");
    Check(ts.FlattenRoad("grid1", {}, 4.0f, 0.5f) == false,
        "empty spline rejected");
    Check(ts.FlattenRoad("grid1", {{0.0f, 0.0f, 0.0f}}, 4.0f, 0.5f) == false,
        "single-point spline rejected");
    Check(ts.FlattenRoad("missing", {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 10.0f}},
                         4.0f, 0.5f) == false,
        "road on missing chunk fails");

    Check(Near(ts.SampleHeight({123.0f, 0.0f, 456.0f}), 0.0f),
        "SampleHeight reads default chunk height (0)");
}

void TestLandscapeWorldPartition() {
    LandscapeWorldPartition partition;
    Check(partition.Cells().size() == 40u * 47u, "partition builds 40x47 cells");

    Check(LandscapeWorldPartition::LodForDistance(0.0f) == 0, "lod0 below 160");
    Check(LandscapeWorldPartition::LodForDistance(159.9f) == 0, "lod0 159.9");
    Check(LandscapeWorldPartition::LodForDistance(160.0f) == 1, "lod1 at 160");
    Check(LandscapeWorldPartition::LodForDistance(319.9f) == 1, "lod1 319.9");
    Check(LandscapeWorldPartition::LodForDistance(320.0f) == 2, "lod2 at 320");
    Check(LandscapeWorldPartition::LodForDistance(639.9f) == 2, "lod2 639.9");
    Check(LandscapeWorldPartition::LodForDistance(640.0f) == 3, "lod3 at 640");
    Check(LandscapeWorldPartition::LodForDistance(1279.9f) == 3, "lod3 1279.9");
    Check(LandscapeWorldPartition::LodForDistance(1280.0f) == 4, "lod4 at 1280");
    Check(LandscapeWorldPartition::LodForDistance(5000.0f) == 4, "lod4 far");

    LandscapeVector3 camera{0.0f, 0.0f, 0.0f};
    std::array<LandscapePlane, 6> frustum{};
    frustum[0] = {{1.0f, 0.0f, 0.0f}, 1000.0f};
    frustum[1] = {{-1.0f, 0.0f, 0.0f}, 1000.0f};
    frustum[2] = {{0.0f, 1.0f, 0.0f}, 1000.0f};
    frustum[3] = {{0.0f, -1.0f, 0.0f}, 1000.0f};
    frustum[4] = {{0.0f, 0.0f, 1.0f}, 1000.0f};
    frustum[5] = {{0.0f, 0.0f, -1.0f}, 1000.0f};
    partition.Update(camera, frustum, 5000.0f);

    std::uint32_t loaded = 0, visible = 0;
    for (const auto& cell : partition.Cells()) {
        if (cell.loaded) ++loaded;
        if (cell.visible) ++visible;
        Check(cell.lod <= 4u, "lod in range");
    }
    Check(loaded > 0u, "some cells loaded");
    Check(visible > 0u, "some cells visible");

    std::vector<float> heights(129u * 129u, 10.0f);
    LandscapePartitionCell cell{};
    cell.minimum = {0.0f, 0.0f, 0.0f};
    cell.maximum = {128.0f, 100.0f, 128.0f};
    auto mesh = LandscapeWorldPartition::BuildCellLodMesh(cell, 0, heights, 32.0f);
    Check(!mesh.vertices.empty(), "lod0 mesh has vertices");
    Check(!mesh.indices.empty(), "lod0 mesh has indices");
    Check(mesh.indices.size() % 3u == 0u, "lod0 indices are triangles");

    auto meshLod4 = LandscapeWorldPartition::BuildCellLodMesh(cell, 4, heights, 32.0f);
    Check(meshLod4.vertices.size() <= mesh.vertices.size(),
        "higher lod does not exceed lod0 vertex count");
}


void TestWorldStreamer() {
    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 1000.0f;
    tuning.hysteresis = 12.0f;
    WorldStreamer streamer(tuning);

    Check(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {0.0f, 0.0f, 0.0f})), "register e1");
    Check(streamer.Register(MakeStreamEntity(2, StreamClass::Interior, {30.0f, 0.0f, 0.0f}, 0.5f, EntityKind::InteriorProp)), "register e2");
    Check(streamer.Register(MakeStreamEntity(3, StreamClass::Exterior, {200.0f, 0.0f, 0.0f})), "register e3");
    Check(streamer.Register(MakeStreamEntity(4, StreamClass::Exterior, {500.0f, 0.0f, 0.0f})), "register e4");
    Check(streamer.Register(MakeStreamEntity(5, StreamClass::Exterior, {2000.0f, 0.0f, 0.0f})), "register e5");
    Check(streamer.Register(MakeStreamEntity(6, StreamClass::AlwaysLoaded, {5000.0f, 0.0f, 0.0f})), "register e6");
    Check(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {0.0f, 0.0f, 0.0f})) == false,
        "duplicate id rejected");
    Check(streamer.RegisteredCount() == 6u, "6 entities registered");

    streamer.Update({0.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(1) == StreamTier::Exterior, "e1 exterior");
    Check(streamer.TierOf(2) == StreamTier::Interior, "e2 interior");
    Check(streamer.TierOf(3) == StreamTier::Exterior, "e3 exterior");
    Check(streamer.TierOf(4) == StreamTier::Proxy, "e4 proxy");
    Check(streamer.TierOf(5) == StreamTier::Unloaded, "e5 unloaded");
    Check(streamer.TierOf(6) == StreamTier::Exterior, "e6 always loaded -> exterior");

    Check(streamer.IsActive(1) && streamer.IsActive(6), "active entities");
    Check(!streamer.IsActive(5), "e5 not active");

    auto ext = streamer.ActiveEntities(StreamTier::Exterior);
    Check(ext.size() >= 3u, "exterior list has e1,e3,e6");

    Check(streamer.Unregister(5), "unregister e5");
    Check(streamer.Unregister(5) == false, "e5 already gone");
    Check(streamer.Contains(5) == false, "e5 not contained");

    Check(std::strcmp(WorldStreamer::TierName(StreamTier::Proxy), "Proxy") == 0, "tier name");
    Check(std::strcmp(WorldStreamer::ClassName(StreamClass::AlwaysLoaded), "AlwaysLoaded") == 0,
        "class name");

    WorldStreamer hyst(tuning);
    hyst.Register(MakeStreamEntity(10, StreamClass::Exterior, {240.0f, 0.0f, 0.0f}));
    hyst.Update({0.0f, 0.0f, 0.0f});
    Check(hyst.TierOf(10) == StreamTier::Exterior, "e10 at 240 exterior");
    hyst.Update({-20.0f, 0.0f, 0.0f});
    Check(hyst.TierOf(10) == StreamTier::Exterior, "hysteresis keeps e10 at 260");
    hyst.Update({-900.0f, 0.0f, 0.0f});
    Check(hyst.TierOf(10) == StreamTier::Unloaded, "beyond proxy radius e10 unloads");

    Check(streamer.UpdateEntityBounds(1, MakeAabb({10.0f, 0.0f, 0.0f}, 1.0f)),
        "update bounds");
    Check(streamer.UpdateEntityBounds(999, MakeAabb({0.0f, 0.0f, 0.0f}, 1.0f)) == false,
        "update unknown id fails");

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
        "streamer exterior list deterministic");
    Check(a.ActiveEntities(StreamTier::Interior) == b.ActiveEntities(StreamTier::Interior),
        "streamer interior list deterministic");
}

void TestSpatialOctreeAndMath() {
    OctreeTuning tuning;
    tuning.bounds = MakeAabb({-512.0f, -64.0f, -512.0f}, {512.0f, 256.0f, 512.0f});
    tuning.maxDepth = 6;
    tuning.maxEntriesPerNode = 4;
    tuning.minNodeExtent = 1.0f;
    SpatialOctree octree(tuning);

    Check(octree.Insert(MakeSpatialEntry(1, {0.0f, 0.0f, 0.0f}, 1.0f)), "insert e1");
    Check(octree.Insert(MakeSpatialEntry(2, {10.0f, 0.0f, 0.0f}, 1.0f)), "insert e2");
    Check(octree.Insert(MakeSpatialEntry(3, {200.0f, 0.0f, 0.0f}, 1.0f)), "insert e3 distant");
    Check(octree.Insert(MakeSpatialEntry(4, {0.0f, 0.0f, 10.0f}, 1.0f, EntityKind::Prop)), "insert e4 prop");
    Check(octree.Size() == 4u, "octree holds 4");
    Check(octree.Contains(3), "contains e3");

    Check(octree.Insert(MakeSpatialEntry(7, {4000.0f, 0.0f, 0.0f}, 1.0f)) == false,
        "out of bounds rejected");
    Check(octree.Size() == 4u, "still 4 after rejected insert");

    std::vector<EntityId> ids;
    Check(octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, ids) == 3u, "radius finds 3 near entries");
    Check(ids == std::vector<EntityId>({1u, 2u, 4u}), "radius results sorted by id");

    std::vector<EntityId> props;
    octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, props, LayerBit(EntityKind::Prop));
    Check(props == std::vector<EntityId>({4u}), "layer mask filters");

    std::vector<EntityId> aabbIds;
    octree.QueryAabb(MakeAabb({-2.0f, -2.0f, -2.0f}, {2.0f, 2.0f, 2.0f}), aabbIds);
    Check(aabbIds == std::vector<EntityId>({1u}), "aabb query");

    Frustum frustum;
    frustum.planes[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};
    frustum.planes[1] = {{-1.0f, 0.0f, 0.0f}, 100.0f};
    frustum.planes[2] = {{0.0f, 1.0f, 0.0f}, 0.0f};
    frustum.planes[3] = {{0.0f, -1.0f, 0.0f}, 100.0f};
    frustum.planes[4] = {{0.0f, 0.0f, 1.0f}, 0.0f};
    frustum.planes[5] = {{0.0f, 0.0f, -1.0f}, 100.0f};
    std::vector<EntityId> visible;
    octree.QueryFrustum(frustum, visible);
    Check(visible == std::vector<EntityId>({1u, 2u, 4u}), "frustum query");

    Check(octree.Remove(4), "remove e4");
    Check(!octree.Contains(4), "e4 not contained");
    Check(octree.Size() == 3u, "size 3");

    Check(octree.Update(1, MakeAabb({300.0f, 0.0f, 0.0f}, 1.0f)), "update e1 moves");
    std::vector<EntityId> afterMove;
    octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, afterMove);
    Check(std::find(afterMove.begin(), afterMove.end(), 1u) == afterMove.end(),
        "moved e1 leaves old radius");
    octree.QueryRadius({300.0f, 0.0f, 0.0f}, 15.0f, afterMove);
    Check(afterMove == std::vector<EntityId>({1u}), "moved e1 found at new position");

    Check(Saturate(-0.5f) == 0.0f && Saturate(0.5f) == 0.5f && Saturate(1.5f) == 1.0f, "saturate");
    Check(Near(Lerp(0.0f, 10.0f, 0.5f), 5.0f), "lerp");
    Check(Near(MoveTowards(0.0f, 10.0f, 3.0f), 3.0f), "move towards");
    Check(Near(MoveTowards(0.0f, 10.0f, 20.0f), 10.0f), "move towards clamps");

    Aabb box{{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 10.0f}};
    Check(box.Contains(Vector3{5.0f, 5.0f, 5.0f}), "aabb contains point");
    Check(!box.Contains(Vector3{15.0f, 5.0f, 5.0f}), "aabb outside");
    Check(box.Overlaps(MakeAabb({5.0f, 5.0f, 5.0f}, 2.0f)), "aabb overlaps");
    Check(!box.Overlaps(MakeAabb({20.0f, 5.0f, 5.0f}, 2.0f)), "aabb no overlap");
    Check(Near(box.DistanceTo({15.0f, 5.0f, 5.0f}), 5.0f), "aabb distance");
    Check(box.IsValid(), "aabb valid");
    Aabb inverted{{10.0f, 10.0f, 10.0f}, {0.0f, 0.0f, 0.0f}};
    Aabb norm = NormalizeBounds(inverted);
    Check(Near(norm.minimum.x, 0.0f) && Near(norm.maximum.x, 10.0f), "normalize bounds");

    Aabb sphereBounds = MakeAabb({3.0f, 4.0f, 5.0f}, 2.0f);
    Check(Near(sphereBounds.minimum.x, 1.0f), "make aabb");

    Plane plane{{0.0f, 1.0f, 0.0f}, 0.0f};
    Check(Near(plane.SignedDistance({0.0f, 5.0f, 0.0f}), 5.0f), "plane signed distance");
    Check(Near(plane.SignedDistance({0.0f, -3.0f, 0.0f}), -3.0f), "plane negative");

    Frustum f;
    f.planes[0] = {{1.0f, 0.0f, 0.0f}, 0.0f};
    f.planes[1] = {{-1.0f, 0.0f, 0.0f}, 10.0f};
    f.planes[2] = {{0.0f, 1.0f, 0.0f}, 0.0f};
    f.planes[3] = {{0.0f, -1.0f, 0.0f}, 10.0f};
    f.planes[4] = {{0.0f, 0.0f, 1.0f}, 0.0f};
    f.planes[5] = {{0.0f, 0.0f, -1.0f}, 10.0f};
    Check(f.ContainsPoint({5.0f, 5.0f, 5.0f}), "frustum contains");
    Check(!f.ContainsPoint({15.0f, 5.0f, 5.0f}), "frustum outside x");
    Check(!f.ContainsPoint({5.0f, -1.0f, 5.0f}), "frustum outside y");
    Check(f.Intersects(MakeAabb({5.0f, 5.0f, 5.0f}, 1.0f)), "frustum intersects box");
    Check(!f.Intersects(MakeAabb({15.0f, 5.0f, 5.0f}, 1.0f)), "frustum rejects box");
}


void TestGridNav() {
    GridConfig cfg;
    cfg.width = 64u;
    cfg.height = 64u;
    cfg.cellSize = 1.0f;
    Grid grid(cfg);

    std::vector<std::uint8_t> mask((64u * 64u + 7u) / 8u, 0u);
    for (int x = 0; x < 64; ++x) {
        std::size_t idx = static_cast<std::size_t>(32 * 64 + x);
        mask[idx / 8] |= static_cast<std::uint8_t>(1u << (7u - (idx % 8u)));
    }
    grid.BuildFromMask(mask);
    Check(grid.IsWalkable(10u, 32u), "corridor cell walkable");
    Check(!grid.IsWalkable(10u, 33u), "off-corridor cell obstacle");
    Check(grid.IsWalkable(0u, 0u) == false, "origin is obstacle");

    auto [gx, gz] = grid.WorldToGrid(-30.5f, 0.5f);
    Check(gx == 1 && gz == 32, "world to grid");
    Vector3 back = grid.GridToWorld(static_cast<std::uint32_t>(gx),
                                    static_cast<std::uint32_t>(gz));
    Check(Near(back.x, -30.5f) && Near(back.z, 0.5f), "grid to world roundtrip");

    Check(grid.FNVHash() == grid.FNVHash(), "FNV hash deterministic");

    ag3d::DeterministicRng rng(0x9E3779B9u);
    auto path = AStarSearch(grid, {1, 32}, {62, 32}, rng);
    Check(!path.empty(), "corridor path found");
    if (!path.empty()) {
        Check(path.front().first == 1 && path.front().second == 32, "path starts at start");
        Check(path.back().first == 62 && path.back().second == 32, "path ends at goal");
    }

    auto noPath = AStarSearch(grid, {1, 32}, {1, 33}, rng);
    Check(noPath.empty(), "obstacle target unreachable");

    auto smoothed = SmoothPath(grid, path);
    Check(smoothed.size() == 2u, "straight corridor smooths to 2 points");

    Check(GridLineOfSight(grid, 1, 32, 62, 32), "corridor line of sight");
    Check(!GridLineOfSight(grid, 1, 32, 1, 33), "through wall no line of sight");

    PathCache cache;
    std::vector<std::pair<std::int32_t, std::int32_t>> dummy;
    Check(cache.Lookup(1234u, dummy) == false, "cache miss");
    cache.Insert(1234u, path);
    Check(cache.Lookup(1234u, dummy) == true, "cache hit");
    Check(dummy.size() == path.size(), "cache returns path size");

    ag3d::DeterministicRng rng2(42u);
    auto worldPath = FindPath(grid, Vector3{-30.5f, 0.0f, 0.5f},
                              Vector3{30.5f, 0.0f, 0.5f}, rng2);
    Check(!worldPath.empty(), "findpath world path found");
    if (!worldPath.empty()) {
        Check(Near(worldPath.front().x, -30.5f) && Near(worldPath.front().y, 0.5f),
            "findpath start");
        Check(Near(worldPath.back().x, 30.5f) && Near(worldPath.back().y, 0.5f),
            "findpath goal");
    }

    ag3d::DeterministicRng rng3(42u);
    auto worldPathB = FindPath(grid, Vector3{-30.5f, 0.0f, 0.5f},
                               Vector3{30.5f, 0.0f, 0.5f}, rng3);
    Check(worldPath.size() == worldPathB.size(), "findpath deterministic length");
    for (std::size_t i = 0u; i < worldPath.size() && i < worldPathB.size(); ++i) {
        Check(Near(worldPath[i].x, worldPathB[i].x) &&
                  Near(worldPath[i].y, worldPathB[i].y),
            "findpath deterministic point");
    }
}


void TestInteractiveWorldMap() {
    InteractiveWorldMap map;

    MapIcon icon{};
    icon.type = MapIconType::Building;
    icon.id = "bld_1";
    icon.position = {10.0f, 0.0f, 20.0f};
    icon.label = "Shop";
    icon.rotation = 45.0f;
    map.AddIcon(icon);
    Check(map.GetIcons().size() == 1u, "icon added");

    MapIcon dup{}; dup.id = "bld_1";
    map.AddIcon(dup);
    Check(map.GetIcons().size() == 1u, "duplicate id is a no-op");

    const MapIcon* found = map.FindIcon("bld_1");
    Check(found != nullptr && found->label == "Shop", "find icon");
    Check(map.FindIcon("missing") == nullptr, "missing icon null");

    map.RemoveIcon("bld_1");
    Check(map.GetIcons().empty(), "icon removed");

    InteriorZone shop = map.ApplyPreset(InteriorPresetType::Shop, {5.0f, 0.0f, 6.0f}, 10.0f);
    Check(shop.id == "interior_0", "shop preset id");
    Check(shop.presetType == InteriorPresetType::Shop, "shop preset type");
    Check(Near(shop.position.x, 5.0f), "shop position x");
    Check(Near(shop.dimensions.x, 8.0f) && Near(shop.dimensions.z, 6.0f), "shop dimensions");

    InteriorZone wh = map.ApplyPreset(InteriorPresetType::Warehouse, {0.0f, 0.0f, 0.0f});
    Check(Near(wh.dimensions.x, 20.0f) && Near(wh.dimensions.z, 30.0f), "warehouse dims");

    InteriorZone safe = map.ApplyPreset(InteriorPresetType::Safehouse, {1.0f, 2.0f, 3.0f});
    Check(Near(safe.dimensions.x, 10.0f) && Near(safe.dimensions.z, 12.0f), "safehouse dims");

    InteriorZone unknown = map.ApplyPreset(static_cast<InteriorPresetType>(99), {0, 0, 0});
    Check(Near(unknown.dimensions.x, 10.0f), "unknown preset falls back");

    Check(std::strcmp(InteriorPresetName(InteriorPresetType::Office), "Office") == 0,
        "preset name");
    Check(std::strcmp(MapIconName(MapIconType::SpawnPoint), "Spawn Point") == 0, "icon name");
}


void TestProceduralFoliage() {
    ProceduralFoliageSystem foliage;
    Check(foliage.Revision() == 0ull, "initial revision 0");

    foliage.Paint(0.0f, 0.0f, 4.0f, 1.5f, 0.8f, 27u, FoliagePaintType::Grass);
    foliage.Paint(8.0f, 0.0f, 4.0f, 1.5f, 0.9f, 28u, FoliagePaintType::Tree, TreeSpecies::Palm);
    Check(!foliage.PaintedInstances().empty(), "painted instances");
    Check(foliage.Revision() > 0ull, "revision incremented");

    Check(foliage.HasPaintedInBounds({-10.0f, -10.0f, 10.0f, 10.0f}),
        "has painted in bounds");
    Check(!foliage.HasPaintedInBounds({-1000.0f, -1000.0f, -990.0f, -990.0f}),
        "no painted far away");

    auto revBefore = foliage.Revision();
    foliage.Erase(0.0f, 0.0f, 200.0f);
    Check(foliage.PaintedInstances().empty(), "erase clears all");
    Check(foliage.Revision() > revBefore, "revision incremented on erase");

    auto revAfterClear = foliage.Revision();
    foliage.Erase(9999.0f, 9999.0f, 1.0f);
    Check(foliage.Revision() == revAfterClear, "erase nothing does not bump revision");

    Check(foliage.SetRoadExclusions({{-10.0f, 0.0f, 10.0f, 0.0f, 5.0f}}),
        "set road exclusion");
    Check(foliage.IsRoadExcluded(0.0f, 4.0f), "point on road excluded");
    Check(!foliage.IsRoadExcluded(0.0f, 5.1f), "point just outside road not excluded");

    FoliageExclusionSegment bad{};
    bad.startX = std::numeric_limits<float>::infinity();
    Check(foliage.SetRoadExclusions({bad}) == false, "non-finite segment rejected");
    bad = FoliageExclusionSegment{};
    bad.radius = -1.0f;
    Check(foliage.SetRoadExclusions({bad}) == false, "negative radius rejected");

    auto leafAtlas = ProceduralFoliageSystem::GenerateLeafTwigAtlas();
    Check(leafAtlas.size() == 512u * 512u * 4u, "leaf atlas size");
    auto grassAtlas = ProceduralFoliageSystem::GenerateGrassBladeMaskAtlas();
    Check(grassAtlas.size() == 512u * 512u * 4u, "grass atlas size");

    auto height = [](float, float) { return 0.0f; };
    auto weight = [](float, float) { return 1.0f; };
    BiomeParameters biome{};
    auto grass = foliage.BuildGrassPatch({-12.0f, -12.0f, 12.0f, 12.0f}, height, 13u,
                                         32u, 0.0f, 0.0f, 0.0f, weight, biome);
    Check(!grass.vertices.empty(), "grass patch has vertices");
    Check(!grass.indices.empty(), "grass patch has indices");
    for (std::uint32_t idx : grass.indices) {
        Check(idx < grass.vertices.size(), "grass index in range");
    }

    auto weightZero = [](float, float) { return 0.0f; };
    auto grassEmpty = foliage.BuildGrassPatch({-12.0f, -12.0f, 12.0f, 12.0f}, height,
                                              13u, 32u, 0.0f, 0.0f, 0.0f, weightZero, biome);
    Check(grassEmpty.vertices.empty(), "zero weight produces empty grass");

    foliage.Paint(20.0f, 0.0f, 1.0f, 1.0f, 1.0f, 99u, FoliagePaintType::Tree,
                  TreeSpecies::Oak);
    auto trees = foliage.BuildPaintedTreePatch({-24.0f, -4.0f, 24.0f, 4.0f}, height, 7u,
                                               0u, 0.0f, 0.0f, false, biome);
    Check(!trees.vertices.empty(), "tree patch has vertices");
    for (std::uint32_t idx : trees.indices) {
        Check(idx < trees.vertices.size(), "tree index in range");
    }

    auto treeLod3 = foliage.BuildPaintedTreePatch({-2.0f, -2.0f, 2.0f, 2.0f}, height, 7u,
                                                  3u, 0.0f, 0.0f, false, biome);
    Check(treeLod3.vertices.size() <= trees.vertices.size(), "lod3 not larger than lod0");
}

void TestProceduralTreeGenerator() {
    for (std::uint32_t s = 0u; s < 9u; ++s) {
        auto m = ProceduralTreeGenerator::Generate(
            static_cast<TreeSpecies>(s), 42u, 0);
        Check(!m.vertices.empty(), "species mesh non-empty");
        Check(!m.indices.empty(), "species indices non-empty");
        for (std::uint32_t idx : m.indices) {
            Check(idx < m.vertices.size(), "tree index in range");
        }
    }

    Check(ProceduralTreeGenerator::LodForDistance(10.0f) == 0, "lod0 below 35");
    Check(ProceduralTreeGenerator::LodForDistance(50.0f) == 1, "lod1 below 90");
    Check(ProceduralTreeGenerator::LodForDistance(120.0f) == 2, "lod2 below 180");
    Check(ProceduralTreeGenerator::LodForDistance(500.0f) == 3, "lod3 at or above 180");

    auto oak = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Oak, 42u);
    auto palm = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Palm, 42u);
    Check(oak.frequency > 0.0f && oak.amplitude > 0.0f, "oak wind params");
    Check(palm.amplitude > oak.amplitude, "palm sways more than oak");

    auto ta = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 0);
    auto tb = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 0);
    Check(ta.vertices.size() == tb.vertices.size() &&
              ta.indices.size() == tb.indices.size(),
        "tree deterministic sizes");
    if (!ta.vertices.empty()) {
        Check(ta.vertices[0].position[0] == tb.vertices[0].position[0] &&
                  ta.vertices[0].position[1] == tb.vertices[0].position[1] &&
                  ta.vertices[0].position[2] == tb.vertices[0].position[2],
            "tree deterministic vertex");
    }

    auto tc = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 43u, 0);
    bool differs = false;
    for (std::size_t i = 0u; i < ta.vertices.size() && i < tc.vertices.size(); ++i) {
        if (ta.vertices[i].position[0] != tc.vertices[i].position[0] ||
            ta.vertices[i].position[1] != tc.vertices[i].position[1] ||
            ta.vertices[i].position[2] != tc.vertices[i].position[2]) {
            differs = true;
            break;
        }
    }
    Check(differs, "different seed changes shape");

    auto l0 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 0);
    auto l1 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 1);
    auto l2 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 2);
    auto l3 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 3);
    Check(l1.vertices.size() < l0.vertices.size(), "lod1 smaller than lod0");
    Check(l2.vertices.size() < l1.vertices.size(), "lod2 smaller than lod1");
    Check(l3.vertices.size() < l2.vertices.size(), "lod3 smaller than lod2");
}

int main() {
    std::printf("=== v22r_f04 WORLD tests ===\n");
    TestTerrainSystem();
    TestLandscapeWorldPartition();
    TestWorldStreamer();
    TestSpatialOctreeAndMath();
    TestGridNav();
    TestInteractiveWorldMap();
    TestProceduralFoliage();
    TestProceduralTreeGenerator();

    if (g_failures == 0) {
        std::cout << "All v22r_f04 WORLD tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_f04 WORLD test(s) failed.\n";
    return 1;
}









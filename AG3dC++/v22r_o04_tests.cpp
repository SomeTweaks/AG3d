// v22r_o04_tests.cpp - World module regression tests (area o, seq 04).
// Scope: src/World (SpatialOctree, WorldStreamer, WorldMath, Foliage,
//        Terrain/LandscapeWorldPartition, Pathfinding/GridNav).
// Self-contained, deterministic, renderer-free. No C runtime beyond stdio/cmath.
// Build (from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /I src v22r_o04_tests.cpp ^
//     src/World/Streaming/SpatialOctree.cpp ^
//     src/World/Streaming/WorldStreamer.cpp ^
//     src/World/Terrain/TerrainSystem.cpp ^
//     src/World/Pathfinding/v22/GridNav.cpp ^
//     src/World/Foliage/ProceduralFoliageSystem.cpp ^
//     src/World/Foliage/ProceduralTreeGenerator.cpp

#include "World/Streaming/SpatialOctree.h"
#include "World/Streaming/WorldStreamer.h"
#include "World/Streaming/WorldMath.h"
#include "World/Foliage/ProceduralFoliageSystem.h"
#include "World/Foliage/ProceduralTreeGenerator.h"
#include "World/Terrain/TerrainSystem.h"
#include "World/Pathfinding/v22/GridNav.h"
#include "Core/Math/AGMath.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>
#include <string>
#include <array>
#include <functional>
#include <algorithm>
#include <utility>

namespace {

using namespace ag3d;
using namespace ag3d::world;
using namespace ag3d::world::foliage;
using namespace ag3d::world::terrain;
using namespace ag3d::world::nav;

int g_failures = 0;

void Check(bool ok, const char* msg) {
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

[[nodiscard]] bool Near(float a, float b, float eps = 1.0e-3f) {
    return std::abs(a - b) <= eps;
}

std::uint32_t Fnv1a32(const void* data, std::size_t bytes) noexcept {
    std::uint32_t hash = 2166136261u;
    const auto* b = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        hash ^= b[i];
        hash *= 16777619u;
    }
    return hash;
}

SpatialEntry MakeEntry(EntityId id, const Vector3& center, float radius,
                       EntityKind kind = EntityKind::Building) {
    SpatialEntry e;
    e.id = id;
    e.kind = kind;
    e.bounds = MakeAabb(center, radius);
    e.layerMask = kAllLayers;
    return e;
}

StreamEntity MakeStreamEntity(EntityId id, StreamClass streamClass,
                              const Vector3& center, float radius,
                              EntityKind kind = EntityKind::Building) {
    StreamEntity e;
    e.id = id;
    e.streamClass = streamClass;
    e.kind = kind;
    e.assetId = id * 17u;
    e.bounds = MakeAabb(center, radius);
    e.layerMask = kAllLayers;
    return e;
}

} // namespace

int main() {
    std::printf("=== v22r_o04: World module tests ===\n");

    // =====================================================================
    // 1. SpatialOctree: insert / query / remove / determinism / bounds
    // =====================================================================
    {
        OctreeTuning tuning;
        tuning.bounds = MakeAabb(Vector3{-512.0f, -64.0f, -512.0f},
                                 Vector3{512.0f, 256.0f, 512.0f});
        tuning.maxDepth = 6;
        tuning.maxEntriesPerNode = 4;
        tuning.minNodeExtent = 1.0f;
        SpatialOctree octree(tuning);

        Check(octree.Size() == 0, "octree starts empty");
        Check(octree.Insert(MakeEntry(1, Vector3{0,0,0}, 1.0f)), "insert building 1");
        Check(octree.Insert(MakeEntry(2, Vector3{10,0,0}, 1.0f)), "insert building 2");
        Check(octree.Insert(MakeEntry(3, Vector3{200,0,0}, 1.0f)), "insert distant building 3");
        Check(octree.Size() == 3, "octree holds 3 entries");
        Check(octree.Contains(2), "octree reports inserted id");

        // Entries fully outside world bounds are rejected.
        Check(!octree.Insert(MakeEntry(7, Vector3{4000,0,0}, 1.0f)),
              "out-of-bounds entry rejected");
        Check(octree.Size() == 3, "size unchanged after rejected insert");

        std::vector<EntityId> ids;
        octree.QueryRadius(Vector3{0,0,0}, 15.0f, ids);
        Check(ids == std::vector<EntityId>({1u, 2u}),
              "radius query returns near entries sorted by id");

        // Determinism: repeated query identical.
        std::vector<EntityId> again;
        octree.QueryRadius(Vector3{0,0,0}, 15.0f, again);
        Check(again == ids, "repeated radius query is deterministic");

        // Layer mask filter: only props -> none in this set.
        std::vector<EntityId> props;
        octree.QueryRadius(Vector3{0,0,0}, 15.0f, props, LayerBit(EntityKind::Prop));
        Check(props.empty(), "layer mask filters out buildings");

        Check(octree.Remove(2), "remove succeeds");
        Check(!octree.Contains(2), "removed id not contained");
        octree.QueryRadius(Vector3{0,0,0}, 15.0f, ids);
        Check(ids == std::vector<EntityId>({1u}), "removed entry absent from query");

        // Update moves an entry.
        Check(octree.Update(1, MakeAabb(Vector3{300,0,0}, 1.0f)), "update moves entry");
        Check(octree.Contains(1), "updated id still contained");
        octree.QueryRadius(Vector3{0,0,0}, 15.0f, ids);
        Check(ids.empty(), "moved entry left old node");
        octree.QueryRadius(Vector3{300,0,0}, 15.0f, ids);
        Check(ids == std::vector<EntityId>({1u}), "moved entry found at new position");
    }

    // =====================================================================
    // 2. WorldMath: Aabb / Frustum / MakeAabb / NormalizeBounds
    // =====================================================================
    {
        Aabb box = MakeAabb(Vector3{0,0,0}, 10.0f);
        Check(box.minimum.x == -10.0f && box.maximum.x == 10.0f, "MakeAabb center+radius");
        Check(box.Contains(Vector3{5,5,5}), "Aabb contains interior point");
        Check(!box.Contains(Vector3{15,0,0}), "Aabb rejects outside point");
        Check(Near(box.DistanceSquaredTo(Vector3{20,0,0}), 100.0f, 1e-4f),
              "distance squared to outside point");
        Check(Near(box.DistanceTo(Vector3{20,0,0}), 10.0f, 1e-4f),
              "distance to outside point");

        // Zero-extent box gets epsilon padding (NormalizeBounds).
        Aabb degenerate = NormalizeBounds({Vector3{5,5,5}, Vector3{5,5,5}});
        Check(degenerate.maximum.x - degenerate.minimum.x > 0.0f,
              "zero-extent box padded");

        // Frustum from identity matrix: unit cube [-1,1]^2 x [0,1] depth.
        Matrix4x4 identity{};
        identity.m[0][0] = 1.0f; identity.m[1][1] = 1.0f;
        identity.m[2][2] = 1.0f; identity.m[3][3] = 1.0f;
        Frustum frustum = Frustum::FromViewProjection(identity);
        Check(frustum.ContainsPoint(Vector3{0,0,0.5f}),
              "identity frustum contains near point");
        Check(!frustum.ContainsPoint(Vector3{2,0,0.5f}),
              "identity frustum rejects x-outside");
        Check(!frustum.ContainsPoint(Vector3{0,0,1.5f}),
              "identity frustum rejects far depth");
        Aabb small = MakeAabb(Vector3{0,0,0.5f}, 0.4f);
        Check(frustum.Intersects(small), "frustum intersects inside Aabb");
        Aabb outside = MakeAabb(Vector3{2,0,0.5f}, 0.4f);
        Check(!frustum.Intersects(outside), "frustum rejects outside Aabb");
    }

    // =====================================================================
    // 3. WorldStreamer: tiers, hysteresis, AlwaysLoaded, determinism
    // =====================================================================
    {
        StreamTuning tuning;
        tuning.interiorRadius = 60.0f;
        tuning.exteriorRadius = 250.0f;
        tuning.proxyRadius = 1000.0f;
        tuning.hysteresis = 10.0f;
        WorldStreamer streamer(tuning);

        Check(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, Vector3{0,0,0})),
              "register near exterior");
        Check(streamer.Register(MakeStreamEntity(2, StreamClass::Interior, Vector3{30,0,0}, 0.5f,
              EntityKind::InteriorProp)), "register interior prop");
        Check(streamer.Register(MakeStreamEntity(3, StreamClass::Exterior, Vector3{200,0,0})),
              "register mid building");
        Check(streamer.Register(MakeStreamEntity(4, StreamClass::Exterior, Vector3{500,0,0})),
              "register far building");
        Check(streamer.Register(MakeStreamEntity(5, StreamClass::Exterior, Vector3{2000,0,0})),
              "register very far");
        Check(streamer.Register(MakeStreamEntity(6, StreamClass::AlwaysLoaded, Vector3{5000,0,0})),
              "register always-loaded");
        Check(!streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, Vector3{0,0,0})),
              "duplicate id rejected");
        Check(streamer.RegisteredCount() == 6, "6 registered");

        streamer.Update(Vector3{0,0,0});
        Check(streamer.TierOf(1) == StreamTier::Exterior, "near = exterior");
        Check(streamer.TierOf(2) == StreamTier::Interior, "close interior = interior");
        Check(streamer.TierOf(3) == StreamTier::Exterior, "200m = exterior (<=250)");
        Check(streamer.TierOf(4) == StreamTier::Proxy, "500m = proxy (<=1000)");
        Check(streamer.TierOf(5) == StreamTier::Unloaded, "2000m = unloaded (>1000)");
        Check(streamer.TierOf(6) == StreamTier::Exterior, "always-loaded = exterior");

        auto ext = streamer.ActiveEntities(StreamTier::Exterior);
        Check(ext == std::vector<EntityId>({1u, 3u, 6u}), "exterior active list sorted");
        auto intr = streamer.ActiveEntities(StreamTier::Interior);
        Check(intr == std::vector<EntityId>({2u}), "interior active list");
        Check(streamer.ActiveEntities(StreamTier::Unloaded).empty(),
              "unloaded tier exposes no actives");

        // Move viewer: interior prop unloads beyond radius.
        streamer.Update(Vector3{240.0f, 0, 0});
        Check(streamer.TierOf(2) == StreamTier::Unloaded,
              "interior prop unloads when viewer leaves radius");
        Check(streamer.TierOf(3) == StreamTier::Exterior,
              "mid building stays exterior at 40 m");

        // Determinism: two streamers, reverse registration order.
        WorldStreamer a(tuning), b(tuning);
        static constexpr StreamTier tiers[] = {
            StreamTier::Interior, StreamTier::Exterior, StreamTier::Proxy};
        std::vector<StreamEntity> ents = {
            MakeStreamEntity(1, StreamClass::Exterior, Vector3{0,0,0}),
            MakeStreamEntity(2, StreamClass::Interior, Vector3{20,0,5}, 0.5f,
                             EntityKind::InteriorProp),
            MakeStreamEntity(3, StreamClass::Exterior, Vector3{180,0,20}),
        };
        for (const auto& e : ents) a.Register(e);
        for (auto it = ents.rbegin(); it != ents.rend(); ++it) b.Register(*it);
        std::vector<Vector3> viewers = {Vector3{0,0,0}, Vector3{100,0,0},
                                        Vector3{400,0,0}};
        for (const auto& v : viewers) {
            a.Update(v);
            b.Update(v);
            for (StreamTier t : tiers) {
                Check(a.ActiveEntities(t) == b.ActiveEntities(t),
                      "tier lists independent of registration order");
            }
            Check(a.Stats().activeCount == b.Stats().activeCount,
                  "active counts deterministic");
            Check(a.Stats().exteriorCount == b.Stats().exteriorCount,
                  "exterior counts deterministic");
        }
    }

    // =====================================================================
    // 4. Foliage: paint / erase / road exclusion / grass patch / tree LOD
    // =====================================================================
    {
        ProceduralFoliageSystem foliage;
        foliage.Paint(0.0f, 0.0f, 8.0f, 1.5f, 0.8f, 91u,
                      FoliagePaintType::Grass, TreeSpecies::Oak);
        Check(!foliage.PaintedInstances().empty(), "paint creates instances");
        Check(foliage.HasPaintedInBounds({-10, -10, 10, 10}),
              "has painted in bounds");

        // Deterministic repaint with identical inputs.
        ProceduralFoliageSystem dup;
        dup.Paint(0.0f, 0.0f, 8.0f, 1.5f, 0.8f, 91u,
                  FoliagePaintType::Grass, TreeSpecies::Oak);
        Check(dup.PaintedInstances().size() == foliage.PaintedInstances().size(),
              "deterministic paint count");

        // Erase clears everything and bumps revision.
        auto revBefore = foliage.Revision();
        foliage.Erase(0.0f, 0.0f, 200.0f);
        Check(foliage.PaintedInstances().empty(), "erase clears all");
        Check(foliage.Revision() > revBefore, "revision bumps on erase");

        // Road exclusion: capsule segment test.
        ProceduralFoliageSystem roadFoliage;
        Check(roadFoliage.SetRoadExclusions({{-10.0f, 0.0f, 10.0f, 0.0f, 5.0f}}),
              "set road exclusion");
        Check(roadFoliage.IsRoadExcluded(0.0f, 4.0f), "point on road excluded");
        Check(!roadFoliage.IsRoadExcluded(0.0f, 5.1f),
              "point just outside road not excluded");
        Check(roadFoliage.Revision() > 0, "revision bumps on exclusion set");

        // Grass patch with zero automatic clumps and no painted instances -> empty.
        auto emptyMesh = foliage.BuildGrassPatch(
            {-12, -12, 12, 12}, [](float, float) { return 0.0f; }, 13u, 0u,
            0.0f, 0.0f, 0.0f, GrassWeightSampler{}, BiomeParameters{});
        Check(emptyMesh.vertices.empty(),
              "grass patch with 0 clumps and no paint is empty");

        // Tree LOD selection and mesh validity.
        auto nearTree = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 0);
        auto farTree = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 3);
        Check(!nearTree.vertices.empty() && !nearTree.indices.empty(),
              "near tree built");
        Check(farTree.vertices.size() < nearTree.vertices.size(),
              "LOD3 fewer vertices than LOD0");
        Check(ProceduralTreeGenerator::LodForDistance(10.0f) == 0, "LOD0 <35m");
        Check(ProceduralTreeGenerator::LodForDistance(100.0f) == 1,
              "LOD1 35-90m");
        Check(ProceduralTreeGenerator::LodForDistance(200.0f) == 2,
              "LOD2 90-180m");
        Check(ProceduralTreeGenerator::LodForDistance(500.0f) == 3,
              "LOD3 >=180m");
        for (std::uint32_t idx : nearTree.indices) {
            Check(idx < nearTree.vertices.size(), "tree indices in range");
        }
    }

    // =====================================================================
    // 5. Terrain: LandscapeWorldPartition cells / LOD / mesh + TerrainSystem
    // =====================================================================
    {
        LandscapeWorldPartition partition;
        const auto& cells = partition.Cells();
        Check(cells.size() == 40u * 47u, "40x47 cell grid");
        Check(cells.front().minimum.x == -2500.0f, "world X origin -2500");
        Check(cells.back().maximum.x == 2500.0f, "world X max 2500");
        Check(cells.front().maximum.x - cells.front().minimum.x == 68.0f,
              "edge cell width 68 (clamped)");
        Check(cells[1].maximum.x - cells[1].minimum.x == 128.0f,
              "interior cell width 128");
        Check(cells.back().maximum.z - cells.back().minimum.z == 120.0f,
              "edge Z cell height 120");

        Check(LandscapeWorldPartition::LodForDistance(0.0f) == 0, "terrain LOD0 <160m");
        Check(LandscapeWorldPartition::LodForDistance(200.0f) == 1,
              "terrain LOD1 160-320m");
        Check(LandscapeWorldPartition::LodForDistance(400.0f) == 2,
              "terrain LOD2 320-640m");
        Check(LandscapeWorldPartition::LodForDistance(800.0f) == 3,
              "terrain LOD3 640-1280m");
        Check(LandscapeWorldPartition::LodForDistance(1600.0f) == 4,
              "terrain LOD4 >=1280m");

        std::array<LandscapePlane, 6> frustum;
        for (auto& p : frustum) {
            p.normal = {1.0f, 0.0f, 0.0f};
            p.distance = 10000.0f;
        }
        partition.Update(LandscapeVector3{0,0,0}, frustum, 10000.0f);
        Check(cells[23u * 40u + 20u].loaded, "center cell loaded");
        Check(cells[23u * 40u + 20u].visible, "center cell visible");
        frustum[0].distance = -10000.0f;
        partition.Update(LandscapeVector3{0,0,0}, frustum, 10000.0f);
        Check(cells[23u * 40u + 20u].loaded, "still loaded after cull");
        Check(!cells[23u * 40u + 20u].visible, "not visible after culling plane");

        std::vector<float> heights(129u * 129u, 0.0f);
        auto mesh = LandscapeWorldPartition::BuildCellLodMesh(cells.front(), 0, heights);
        Check(!mesh.vertices.empty() && !mesh.indices.empty(), "LOD0 mesh built");
        for (std::uint32_t idx : mesh.indices) {
            Check(idx < mesh.vertices.size(), "LOD0 indices in range");
        }
        auto farMesh = LandscapeWorldPartition::BuildCellLodMesh(cells.front(), 4, heights);
        Check(farMesh.vertices.size() < mesh.vertices.size(),
              "LOD4 fewer vertices than LOD0");
        auto invalid = LandscapeWorldPartition::BuildCellLodMesh(cells.front(), 0, {});
        Check(invalid.vertices.empty() && invalid.indices.empty(),
              "bad heights -> empty mesh");

        // TerrainSystem.
        TerrainSystem ts;
        Check(ts.CreateGrid("chunk1", 200.0f, 200.0f), "terrain create grid");
        Check(ts.GetChunk("chunk1") != nullptr, "terrain get chunk");
        Check(ts.GetChunk("nope") == nullptr, "terrain missing chunk null");
        Check(Near(ts.SampleHeight(Vector3{0,0,0}), 0.0f),
              "terrain sample height default 0");
        Check(ts.GetTerrainScale() == 1.0f, "terrain scale default");
    }

    // =====================================================================
    // 6. GridNav: corridor path / determinism / blocked goal / no corner cut / cache
    // =====================================================================
    {
        GridConfig cfg;
        cfg.width = 64;
        cfg.height = 64;
        cfg.cellSize = 1.0f;
        std::vector<std::uint8_t> mask((64 * 64 + 7) / 8, 0);
        for (int x = 0; x < 64; ++x) {
            const std::size_t idx = static_cast<std::size_t>(32) * 64 + x;
            mask[idx / 8] |= static_cast<std::uint8_t>(1u << (7 - (idx % 8)));
        }
        Grid grid(cfg);
        grid.BuildFromMask(mask);

        Grid copy(cfg);
        copy.BuildFromMask(mask);
        Check(grid.FNVHash() == copy.FNVHash(), "mask hash deterministic");

        ag3d::DeterministicRng rng(0x9E3779B9u);
        Vector3 startW{-30.5f, 0.0f, 0.5f};   // cell (1, 32)
        Vector3 goalW{30.5f, 0.0f, 0.5f};     // cell (62, 32)
        auto path = FindPath(grid, startW, goalW, rng);
        Check(!path.empty(), "corridor path found");
        Check(path.size() == 2, "straight corridor smooths to 2 points");
        if (!path.empty()) {
            Check(path.front().x == startW.x && path.front().y == startW.z,
                  "path starts at start cell center");
            Check(path.back().x == goalW.x && path.back().y == goalW.z,
                  "path ends at goal cell center");
        }
        const std::uint32_t golden =
            Fnv1a32(path.data(), path.size() * sizeof(Vector2));

        ag3d::DeterministicRng rng2(0x9E3779B9u);
        auto path2 = FindPath(grid, startW, goalW, rng2);
        Check(Fnv1a32(path2.data(), path2.size() * sizeof(Vector2)) == golden,
              "same seed -> identical path");

        // Blocked goal -> empty path.
        Check(FindPath(grid, startW, Vector3{10.0f, 0.0f, -21.5f},
                       ag3d::DeterministicRng(1u)).empty(),
              "blocked goal -> empty path");

        // Every smoothed point on a walkable cell.
        for (const Vector2& p : path) {
            const auto [cx, cz] = grid.WorldToGrid(p.x, p.y);
            Check(grid.IsWalkable(static_cast<std::uint32_t>(cx),
                                  static_cast<std::uint32_t>(cz)),
                  "path point on walkable cell");
        }

        // No corner cutting: diagonal blocked by obstacles.
        {
            GridConfig cc;
            cc.width = 8;
            cc.height = 8;
            cc.cellSize = 1.0f;
            std::vector<std::uint8_t> cm((64 + 7) / 8, 0);
            auto setWalk = [&](int x, int z) {
                const std::size_t i = static_cast<std::size_t>(z) * 8 + x;
                cm[i / 8] |= static_cast<std::uint8_t>(1u << (7 - (i % 8)));
            };
            setWalk(0, 0);
            setWalk(1, 1);
            Grid g2(cc);
            g2.BuildFromMask(cm);
            ag3d::DeterministicRng rng5(3u);
            Check(AStarSearch(g2, {0, 0}, {1, 1}, rng5).empty(),
                  "no corner cutting");
        }

        // PathCache hit returns identical path.
        {
            PathCache cache(4);
            ag3d::DeterministicRng rng6(9u);
            const auto raw = AStarSearch(grid, {1, 32}, {62, 32}, rng6);
            const std::uint32_t h =
                Fnv1a32(raw.data(), raw.size() * sizeof(raw[0]));
            std::vector<std::pair<std::int32_t, std::int32_t>> hitPath;
            Check(!cache.Lookup(h, hitPath), "cache miss first");
            cache.Insert(h, raw);
            Check(cache.Lookup(h, hitPath) && hitPath == raw,
                  "cache hit identical");
            Check(cache.HasHit(), "HasHit after hit");
        }
    }

    // =====================================================================
    if (g_failures == 0) {
        std::printf("=== v22r_o04: ALL TESTS PASSED ===\n");
        return 0;
    }
    std::fprintf(stderr, "=== v22r_o04: %d FAILURES ===\n", g_failures);
    return 1;
}

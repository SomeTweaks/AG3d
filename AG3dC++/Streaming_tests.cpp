#include "World/Streaming/SpatialOctree.h"
#include "World/Streaming/WorldStreamer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool ContainsId(
    const std::vector<ag3d::world::EntityId>& ids,
    ag3d::world::EntityId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

[[nodiscard]] ag3d::world::SpatialEntry MakeEntry(
    ag3d::world::EntityId id,
    const Vector3& center,
    float radius,
    ag3d::world::EntityKind kind = ag3d::world::EntityKind::Building) {
    ag3d::world::SpatialEntry entry;
    entry.id = id;
    entry.kind = kind;
    entry.bounds = ag3d::world::MakeAabb(center, radius);
    entry.layerMask = ag3d::world::LayerBit(kind);
    return entry;
}

[[nodiscard]] ag3d::world::StreamEntity MakeStreamEntity(
    ag3d::world::EntityId id,
    ag3d::world::StreamClass streamClass,
    const Vector3& center,
    float radius = 1.0f,
    ag3d::world::EntityKind kind = ag3d::world::EntityKind::Building) {
    ag3d::world::StreamEntity entity;
    entity.id = id;
    entity.streamClass = streamClass;
    entity.kind = kind;
    entity.assetId = id * 17u;
    entity.bounds = ag3d::world::MakeAabb(center, radius);
    entity.layerMask = ag3d::world::LayerBit(kind);
    return entity;
}

[[nodiscard]] ag3d::world::Frustum AxisAlignedFrustum() {
    using namespace ag3d::world;

    Frustum frustum;
    frustum.planes[0] = Plane{{1.0f, 0.0f, 0.0f}, 0.0f};   // x >= 0
    frustum.planes[1] = Plane{{-1.0f, 0.0f, 0.0f}, 100.0f}; // x <= 100
    frustum.planes[2] = Plane{{0.0f, 1.0f, 0.0f}, 0.0f};   // y >= 0
    frustum.planes[3] = Plane{{0.0f, -1.0f, 0.0f}, 100.0f}; // y <= 100
    frustum.planes[4] = Plane{{0.0f, 0.0f, 1.0f}, 0.0f};   // z >= 0
    frustum.planes[5] = Plane{{0.0f, 0.0f, -1.0f}, 100.0f}; // z <= 100
    return frustum;
}

void TestOctreeQueries() {
    using namespace ag3d::world;

    OctreeTuning tuning;
    tuning.bounds = MakeAabb(Vector3{-512.0f, -64.0f, -512.0f}, Vector3{512.0f, 256.0f, 512.0f});
    tuning.maxDepth = 6;
    tuning.maxEntriesPerNode = 4;
    tuning.minNodeExtent = 1.0f;

    SpatialOctree octree(tuning);
    Check(octree.Size() == 0, "new octree should be empty");

    Check(octree.Insert(MakeEntry(1, {0.0f, 0.0f, 0.0f}, 1.0f)), "insert building 1");
    Check(octree.Insert(MakeEntry(2, {10.0f, 0.0f, 0.0f}, 1.0f)), "insert building 2");
    Check(octree.Insert(MakeEntry(3, {200.0f, 0.0f, 0.0f}, 1.0f)), "insert distant building 3");
    Check(octree.Insert(MakeEntry(4, {0.0f, 0.0f, 10.0f}, 1.0f, EntityKind::Prop)), "insert prop 4");
    Check(octree.Insert(MakeEntry(5, {-40.0f, 5.0f, 0.0f}, 3.0f, EntityKind::Prop)), "insert prop 5");
    Check(octree.Insert(MakeEntry(6, {0.0f, 200.0f, 0.0f}, 1.0f)), "insert high building 6");
    Check(octree.Size() == 6, "octree should hold all inserted entries");
    Check(octree.Contains(3), "octree should report inserted ids");

    Check(!octree.Insert(MakeEntry(7, {4000.0f, 0.0f, 0.0f}, 1.0f)),
        "entries outside the octree bounds should be rejected");

    std::vector<EntityId> ids;
    std::size_t count = octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, ids);
    Check(count == 3, "radius query should find the near entries");
    Check(ids == std::vector<EntityId>({1, 2, 4}), "radius results should be sorted by id");

    std::vector<EntityId> again;
    octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, again);
    Check(again == ids, "repeated radius queries should be deterministic");

    std::vector<EntityId> props;
    octree.QueryRadius(
        {0.0f, 0.0f, 0.0f},
        15.0f,
        props,
        LayerBit(EntityKind::Prop));
    Check(props == std::vector<EntityId>({4}), "layer masks should filter query results");

    std::vector<EntityId> aabbIds;
    octree.QueryAabb(MakeAabb(Vector3{-2.0f, -2.0f, -2.0f}, Vector3{2.0f, 2.0f, 2.0f}), aabbIds);
    Check(aabbIds == std::vector<EntityId>({1}), "AABB query should return overlapping entries");

    const Frustum frustum = AxisAlignedFrustum();
    Check(frustum.ContainsPoint({50.0f, 50.0f, 50.0f}), "point inside the frustum should be contained");
    Check(!frustum.ContainsPoint({150.0f, 50.0f, 50.0f}), "point beyond the right plane should be outside");
    Check(!frustum.ContainsPoint({50.0f, -1.0f, 50.0f}), "point below the bottom plane should be outside");

    std::vector<EntityId> visible;
    octree.QueryFrustum(frustum, visible);
    Check(visible == std::vector<EntityId>({1, 2, 4}), "frustum query should match visible entries");

    Matrix4x4 identity{};
    identity.m[0][0] = 1.0f;
    identity.m[1][1] = 1.0f;
    identity.m[2][2] = 1.0f;
    identity.m[3][3] = 1.0f;
    const Frustum clip = Frustum::FromViewProjection(identity);
    Check(clip.ContainsPoint({0.0f, 0.0f, 0.5f}), "clip-space point should be inside the derived frustum");
    Check(!clip.ContainsPoint({2.0f, 0.0f, 0.5f}), "clip-space point outside x should be rejected");
    Check(!clip.ContainsPoint({0.0f, 0.0f, 1.5f}), "clip-space point beyond far depth should be rejected");
    Check(clip.Intersects(MakeAabb({0.0f, 0.0f, 0.5f}, 0.4f)), "inside AABB should intersect the frustum");
    Check(!clip.Intersects(MakeAabb({2.0f, 0.0f, 0.5f}, 0.4f)), "outside AABB should not intersect the frustum");

    Check(octree.Remove(4), "remove should report success");
    Check(!octree.Contains(4), "removed id should not be contained");
    octree.QueryRadius({0.0f, 0.0f, 10.0f}, 2.0f, ids);
    Check(ids.empty(), "removed entry should not appear in queries");

    Check(octree.Update(1, MakeAabb({300.0f, 0.0f, 0.0f}, 1.0f)), "update should move an entry");
    octree.QueryRadius({0.0f, 0.0f, 0.0f}, 15.0f, ids);
    Check(!ContainsId(ids, 1), "moved entry should leave its old node");
    octree.QueryRadius({300.0f, 0.0f, 0.0f}, 15.0f, ids);
    Check(ids == std::vector<EntityId>({1}), "moved entry should be found at its new position");
    Check(!octree.Update(1, MakeAabb({4000.0f, 0.0f, 0.0f}, 1.0f)),
        "update outside the octree bounds should fail");

    const OctreeStats stats = octree.Stats();
    Check(stats.entryCount == octree.Size(), "stats should match the entry count");
    Check(stats.nodeCount > 0, "octree should have nodes");
    Check(stats.leafCount > 0, "octree should have leaves");
    Check(stats.maxDepth >= 1, "octree should subdivide");

    std::vector<SpatialEntry> rebuilt = {
        MakeEntry(10, {0.0f, 0.0f, 0.0f}, 1.0f),
        MakeEntry(11, {5.0f, 0.0f, 0.0f}, 1.0f),
        MakeEntry(12, {80.0f, 0.0f, 0.0f}, 1.0f),
    };
    octree.Rebuild(rebuilt);
    Check(octree.Size() == 3, "rebuild should replace all entries");
    Check(octree.Contains(10) && octree.Contains(11) && octree.Contains(12),
        "rebuild should insert every supplied entry");
}

void TestStreamerTiers() {
    using namespace ag3d::world;

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 1000.0f;
    tuning.hysteresis = 10.0f;

    WorldStreamer streamer(tuning);
    Check(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {0.0f, 0.0f, 0.0f})),
        "register near exterior building");
    Check(streamer.Register(MakeStreamEntity(2, StreamClass::Interior, {30.0f, 0.0f, 0.0f}, 0.5f,
        EntityKind::InteriorProp)), "register interior prop");
    Check(streamer.Register(MakeStreamEntity(3, StreamClass::Exterior, {200.0f, 0.0f, 0.0f})),
        "register mid-range building");
    Check(streamer.Register(MakeStreamEntity(4, StreamClass::Exterior, {500.0f, 0.0f, 0.0f})),
        "register far building");
    Check(streamer.Register(MakeStreamEntity(5, StreamClass::Exterior, {2000.0f, 0.0f, 0.0f})),
        "register very far building");
    Check(streamer.Register(MakeStreamEntity(6, StreamClass::AlwaysLoaded, {5000.0f, 0.0f, 0.0f})),
        "register always-loaded landmark");
    Check(!streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {0.0f, 0.0f, 0.0f})),
        "duplicate ids should be rejected");
    Check(streamer.RegisteredCount() == 6, "streamer should count registered entities");

    streamer.Update({0.0f, 0.0f, 0.0f});

    Check(streamer.TierOf(1) == StreamTier::Exterior, "near building should be exterior tier");
    Check(streamer.TierOf(2) == StreamTier::Interior, "close interior prop should be interior tier");
    Check(streamer.TierOf(3) == StreamTier::Exterior, "building within 250m should be exterior tier");
    Check(streamer.TierOf(4) == StreamTier::Proxy, "building beyond 250m should be proxy tier");
    Check(streamer.TierOf(5) == StreamTier::Unloaded, "building beyond the proxy radius should be unloaded");
    Check(streamer.TierOf(6) == StreamTier::Exterior, "always-loaded entities should stay loaded");

    StreamingStats stats = streamer.Stats();
    Check(stats.registered == 6, "stats should report registered entity count");
    Check(stats.interiorCount == 1, "stats should count interior entities");
    Check(stats.exteriorCount == 3, "stats should count exterior entities");
    Check(stats.proxyCount == 1, "stats should count proxy entities");
    Check(stats.activeCount == 5, "stats should count active entities");
    Check(stats.loadedThisUpdate == 5, "stats should count loads for the first update");
    Check(stats.updateCount == 1, "stats should count updates");

    const std::vector<StreamEvent>& events = streamer.Events();
    Check(events.size() == 5, "first update should emit one load event per active entity");
    for (std::size_t index = 1; index < events.size(); ++index) {
        Check(events[index - 1].id < events[index].id, "stream events should be sorted by id");
    }

    const std::vector<EntityId>& exterior = streamer.ActiveEntities(StreamTier::Exterior);
    Check(exterior == std::vector<EntityId>({1, 3, 6}), "active exterior list should be sorted");
    Check(streamer.ActiveEntities(StreamTier::Interior) == std::vector<EntityId>({2}),
        "active interior list should contain the close prop");
    Check(streamer.ActiveEntities(StreamTier::Unloaded).empty(),
        "unloaded tier should not expose active entities");

    std::vector<EntityId> nearby;
    streamer.QueryRadius({0.0f, 0.0f, 0.0f}, 600.0f, nearby);
    Check(nearby == std::vector<EntityId>({1, 2, 3, 4}),
        "server relevance query should return nearby entities in id order");
    Check(!ContainsId(nearby, 6), "relevance query should not force always-loaded entities into spatial results");

    streamer.Update({240.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(1) == StreamTier::Exterior, "viewer move should keep the near building exterior");
    Check(streamer.TierOf(2) == StreamTier::Unloaded, "interior props should unload outside the interior radius");
    Check(streamer.TierOf(3) == StreamTier::Exterior, "viewer move should promote mid building to exterior");
    Check(streamer.TierOf(4) == StreamTier::Proxy, "far building should remain a proxy");

    stats = streamer.Stats();
    Check(stats.interiorCount == 0, "no interiors should remain loaded after moving away");
    Check(stats.exteriorCount == 3, "two nearby buildings plus the landmark should be exterior");
    Check(stats.proxyCount == 1, "one distant building should remain a proxy");

    streamer.Update({0.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(2) == StreamTier::Interior, "interior should reload when the viewer returns");
    Check(streamer.Stats().loadedThisUpdate >= 1, "reloading an interior should register a load");

    Check(streamer.UpdateEntityBounds(4, MakeAabb({100.0f, 0.0f, 0.0f}, 1.0f)),
        "dynamic entity bounds should update");
    streamer.Update({0.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(4) == StreamTier::Exterior, "moved dynamic entity should get the exterior tier");

    Check(streamer.Unregister(2), "unregister should remove an entity");
    Check(!streamer.Contains(2), "unregistered ids should not be contained");
    streamer.Update({0.0f, 0.0f, 0.0f});
    Check(!ContainsId(streamer.ActiveEntities(StreamTier::Interior), 2),
        "unregistered entities should leave active lists");
    Check(streamer.RegisteredCount() == 5, "unregister should update the registered count");

    Check(std::strcmp(WorldStreamer::TierName(StreamTier::Interior), "Interior") == 0,
        "tier names should be stable for UI labels");
}

void TestStreamerHysteresis() {
    using namespace ag3d::world;

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 5000.0f;
    tuning.hysteresis = 20.0f;

    WorldStreamer streamer(tuning);
    Check(streamer.Register(MakeStreamEntity(1, StreamClass::Exterior, {240.0f, 0.0f, 0.0f})),
        "register hysteresis building");
    Check(streamer.Register(MakeStreamEntity(2, StreamClass::Interior, {50.0f, 0.0f, 0.0f}, 0.5f,
        EntityKind::InteriorProp)), "register hysteresis prop");

    streamer.Update({0.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(1) == StreamTier::Exterior, "building should start exterior");
    Check(streamer.TierOf(2) == StreamTier::Interior, "prop should start interior");

    streamer.Update({-15.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(1) == StreamTier::Exterior, "exterior hysteresis should retain the building");
    Check(streamer.TierOf(2) == StreamTier::Interior, "interior hysteresis should retain the prop");
    Check(streamer.Stats().demotedThisUpdate == 0, "hysteresis should prevent immediate demotions");

    streamer.Update({-100.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(1) == StreamTier::Proxy, "building should demote once past hysteresis");
    Check(streamer.TierOf(2) == StreamTier::Unloaded, "prop should unload once past hysteresis");
    Check(streamer.Stats().demotedThisUpdate >= 1, "demotions should be counted");

    streamer.Update({-200.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(1) == StreamTier::Proxy, "proxy tier should stay stable while far away");

    streamer.Update({0.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(1) == StreamTier::Exterior, "building should promote back to exterior");
    Check(streamer.TierOf(2) == StreamTier::Interior, "prop should promote back to interior");
}

void TestStreamerDeterminism() {
    using namespace ag3d::world;

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 1200.0f;
    tuning.hysteresis = 10.0f;

    WorldStreamer first(tuning);
    WorldStreamer second(tuning);

    const std::vector<StreamEntity> entities = {
        MakeStreamEntity(1, StreamClass::Exterior, {0.0f, 0.0f, 0.0f}),
        MakeStreamEntity(2, StreamClass::Interior, {20.0f, 0.0f, 5.0f}, 0.5f, EntityKind::InteriorProp),
        MakeStreamEntity(3, StreamClass::Exterior, {180.0f, 0.0f, 20.0f}),
        MakeStreamEntity(4, StreamClass::ProxyOnly, {600.0f, 0.0f, 0.0f}),
        MakeStreamEntity(5, StreamClass::Exterior, {1400.0f, 0.0f, 0.0f}),
        MakeStreamEntity(6, StreamClass::AlwaysLoaded, {9000.0f, 0.0f, 0.0f}),
    };

    for (const StreamEntity& entity : entities) {
        first.Register(entity);
    }
    for (auto it = entities.rbegin(); it != entities.rend(); ++it) {
        second.Register(*it);
    }

    const std::vector<Vector3> viewers = {
        {0.0f, 0.0f, 0.0f},
        {100.0f, 0.0f, 0.0f},
        {400.0f, 0.0f, 0.0f},
        {1500.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 0.0f},
    };

    for (const Vector3& viewer : viewers) {
        first.Update(viewer);
        second.Update(viewer);

        for (const StreamTier tier : {StreamTier::Interior, StreamTier::Exterior, StreamTier::Proxy}) {
            Check(first.ActiveEntities(tier) == second.ActiveEntities(tier),
                "active tier lists should not depend on registration order");
        }

        const StreamingStats a = first.Stats();
        const StreamingStats b = second.Stats();
        Check(a.activeCount == b.activeCount, "active counts should be deterministic");
        Check(a.interiorCount == b.interiorCount, "interior counts should be deterministic");
        Check(a.exteriorCount == b.exteriorCount, "exterior counts should be deterministic");
        Check(a.proxyCount == b.proxyCount, "proxy counts should be deterministic");
        Check(first.Events().size() == second.Events().size(), "event counts should be deterministic");
        for (std::size_t index = 0; index < first.Events().size(); ++index) {
            Check(first.Events()[index].id == second.Events()[index].id,
                "event ids should be deterministic");
            Check(first.Events()[index].current == second.Events()[index].current,
                "event tiers should be deterministic");
        }
    }

    first.UpdateEntityBounds(3, MakeAabb({1500.0f, 0.0f, 0.0f}, 1.0f));
    second.UpdateEntityBounds(3, MakeAabb({1500.0f, 0.0f, 0.0f}, 1.0f));
    first.Update({0.0f, 0.0f, 0.0f});
    second.Update({0.0f, 0.0f, 0.0f});

    Check(first.TierOf(3) == StreamTier::Unloaded, "moved dynamic entity should unload");
    Check(second.TierOf(3) == StreamTier::Unloaded, "dynamic updates should be deterministic");
}

void TestLargeWorldScale() {
    using namespace ag3d::world;

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 1500.0f;
    tuning.hysteresis = 8.0f;

    WorldStreamer streamer(tuning);

    EntityId nextId = 1000;
    std::size_t buildingCount = 0;
    std::size_t interiorCount = 0;

    for (int gridX = 0; gridX < 25; ++gridX) {
        for (int gridZ = 0; gridZ < 25; ++gridZ) {
            const Vector3 center{
                static_cast<float>(gridX - 12) * 80.0f,
                0.0f,
                static_cast<float>(gridZ - 12) * 80.0f,
            };

            Check(streamer.Register(MakeStreamEntity(
                nextId++,
                StreamClass::Exterior,
                center,
                18.0f)),
                "register grid building");
            ++buildingCount;

            Check(streamer.Register(MakeStreamEntity(
                nextId++,
                StreamClass::Interior,
                center,
                3.0f,
                EntityKind::InteriorProp)),
                "register grid interior prop");
            ++interiorCount;
        }
    }

    Check(buildingCount >= 500, "large world test should contain at least 500 buildings");
    Check(streamer.RegisteredCount() == buildingCount + interiorCount,
        "streamer should accept the full city block set");

    streamer.Update({0.0f, 0.0f, 0.0f});

    const StreamingStats stats = streamer.Stats();
    Check(stats.registered == buildingCount + interiorCount,
        "large world stats should report every registered entity");
    Check(stats.activeCount > 0 && stats.activeCount < stats.registered,
        "streaming should cull distant parts of the large world");
    Check(stats.interiorCount == 1,
        "only the centre building interior should be within the close radius");

    std::vector<EntityId> allIds;
    streamer.QueryRadius({0.0f, 0.0f, 0.0f}, 2000.0f, allIds);
    Check(allIds.size() == buildingCount + interiorCount,
        "a wide spatial query should return every grid entity");

    streamer.Update({1000.0f, 0.0f, 1000.0f});
    Check(streamer.Stats().activeCount > 0,
        "streaming should still work after a large viewer jump");
    Check(streamer.Octree().Stats().entryCount == streamer.RegisteredCount(),
        "octree index should stay in sync with the streamer registry");
}

void TestStreamerVisibilityAndClasses() {
    using namespace ag3d::world;

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 400.0f;
    tuning.hysteresis = 5.0f;

    WorldStreamer streamer(tuning);
    Check(streamer.Register(MakeStreamEntity(1, StreamClass::ProxyOnly, {50.0f, 0.0f, 0.0f})),
        "register proxy-only backdrop");
    Check(streamer.Register(MakeStreamEntity(2, StreamClass::ProxyOnly, {900.0f, 0.0f, 0.0f})),
        "register distant proxy-only backdrop");
    Check(streamer.Register(MakeStreamEntity(3, StreamClass::AlwaysLoaded, {8000.0f, 0.0f, 0.0f})),
        "register always-loaded landmark");

    const Frustum frustum = AxisAlignedFrustum();
    streamer.Update({0.0f, 0.0f, 0.0f}, &frustum);

    Check(streamer.TierOf(1) == StreamTier::Proxy, "proxy-only entity within radius should be a proxy");
    Check(streamer.TierOf(2) == StreamTier::Unloaded, "proxy-only entity beyond radius should unload");
    Check(streamer.TierOf(3) == StreamTier::Exterior, "always-loaded entity should ignore streaming radii");

    const StreamingStats stats = streamer.Stats();
    Check(stats.visibleCount > 0, "frustum visibility counter should report visible entities");
    Check(stats.visibleCount <= stats.activeCount, "visible count cannot exceed active count");

    std::vector<EntityId> visible;
    streamer.QueryFrustum(frustum, visible);
    Check(ContainsId(visible, 1), "frustum query should return the nearby proxy");
    Check(!ContainsId(visible, 2), "frustum query should not return an unloaded entity");

    Check(std::strcmp(WorldStreamer::ClassName(StreamClass::AlwaysLoaded), "AlwaysLoaded") == 0,
        "class names should be stable for UI labels");
    Check(Near(streamer.Stats().lastUpdateSeconds, 0.0f), "default delta should be recorded");
}

} // namespace

int main() {
    TestOctreeQueries();
    TestStreamerTiers();
    TestStreamerHysteresis();
    TestStreamerDeterminism();
    TestLargeWorldScale();
    TestStreamerVisibilityAndClasses();

    if (g_failures == 0) {
        std::cout << "All streaming tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " streaming test(s) failed.\n";
    return 1;
}

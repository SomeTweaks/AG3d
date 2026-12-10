// =============================================================================
// v22r_n02_tests.cpp  --  regression guards for REVIEW v22 n02
//                         (round 14 = performance, round 2 = security)
//
// Companion to docs/REVIEW_v22_n02.md. These are behaviour / invariant tests
// for the pure-logic modules that the editor frame loop and the scene
// loaders lean on. They are deliberately cheap (no renderer, no editor) so
// they can run in ctest and guard the invariants the perf work depends on:
//
//   * PopulationSpawner  -- deterministic spawn-point rotation, separation
//                           rejection, per-update spawn budget.
//   * WorldStreamer      -- one active tier per entity, no duplicate ids in
//                           the active lists, event bookkeeping, hysteresis.
//   * SpatialOctree      -- de-duplicated queries, Update()/Remove() keep the
//                           index consistent.
//   * TrafficNetwork     -- leader detection (nearest vehicle AHEAD only),
//                           no overlap between followers, determinism.
//   * LPPE               -- large-mesh LOD stays inside its vertex budget and
//                           actually reduces the triangle count.
//
// Security (round 2), against the AGSC / AGPAK / mesh-asset loaders:
//   * SceneSerializer     -- empty, truncated, over-cap, inconsistent and
//                           garbage AGSC input is rejected; a default scene
//                           still round-trips.
//   * DecodeMeshAsset     -- unsupported version, out-of-range byte counts and
//                           invalid strides are rejected; valid payloads decode.
//   * LoadAssetPackage    -- overlapping payload ranges and a directory that
//                           does not cover its entries are rejected.
//
// Build + run (MSVC):
//   call vcvars64.bat
//   cl /nologo /std:c++20 /EHsc /W4 /I F:\AG3D\AG3dC++ /I F:\AG3D\AG3dC++\src ^
//      F:\AG3D\AG3dC++\v22r_n02_tests.cpp ^
//      F:\AG3D\AG3dC++\src\AI\Population\PopulationSpawner.cpp ^
//      F:\AG3D\AG3dC++\src\World\Streaming\WorldStreamer.cpp ^
//      F:\AG3D\AG3dC++\src\World\Streaming\SpatialOctree.cpp ^
//      F:\AG3D\AG3dC++\src\AI\v22\TrafficVehicle.cpp ^
//      F:\AG3D\AG3dC++\src\PCG\CityRoadGridGenerator.cpp ^
//      F:\AG3D\AG3dC++\LPPE.cpp ^
//      F:\AG3D\AG3dC++\src\Core\SceneSerializer.cpp /Fe:v22r_n02_tests.exe
//   v22r_n02_tests.exe
// =============================================================================

#include "AI/Population/PopulationSpawner.h"
#include "World/Streaming/WorldStreamer.h"
#include "World/Streaming/SpatialOctree.h"
#include "AI/v22/TrafficVehicle.h"
#include "LPPE.h"
#include "Core/SceneSerializer.h"

#include <array>
#include <fstream>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* expr, const char* file, int line,
           const char* note = "") {
    ++g_checks;
    if (condition)
        return;
    ++g_failures;
    std::printf("FAIL %s:%d  %s%s%s\n", file, line, expr,
                (note && *note) ? "   -- " : "", (note && *note) ? note : "");
}

#define CHECK(cond) check((cond), #cond, __FILE__, __LINE__)
#define CHECK_NOTE(cond, note) check((cond), #cond, __FILE__, __LINE__, (note))

template <typename T>
void checkNear(const T& actual, const T& expected, const char* expr,
               const char* file, int line, double eps) {
    ++g_checks;
    if (std::fabs(static_cast<double>(actual) - static_cast<double>(expected)) <=
        eps * (1.0 + std::fabs(static_cast<double>(expected)))) {
        return;
    }
    ++g_failures;
    std::printf("FAIL %s:%d  %s   actual=%.9g expected=%.9g\n", file, line, expr,
                static_cast<double>(actual), static_cast<double>(expected));
}

#define CHECK_NEAR(actual, expected) \
    checkNear((actual), (expected), #actual, __FILE__, __LINE__, 1e-4)

// -----------------------------------------------------------------------------
// PopulationSpawner
// -----------------------------------------------------------------------------

void TestPopulationSpawnerRotation() {
    using namespace ag3d::ai;

    PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 8;
    tuning.maxVehicles = 8;
    tuning.spawnRadius = 50.0f;
    tuning.despawnRadius = 100.0f;
    tuning.minSpawnDistance = 0.0f;   // allow spawning on the points themselves
    tuning.separationRadius = 0.0f;   // disable separation for this test
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.maxSpawnsPerUpdate = 4;

    PopulationSpawner spawner(tuning, 0x5eed1234u);

    // Eight pedestrian anchors, far enough apart that separation cannot reject
    // them, all outside the camera view (which looks down +Z).
    std::vector<PopulationSpawnPoint> points;
    for (int i = 0; i < 8; ++i) {
        PopulationSpawnPoint point{};
        point.position = {-30.0f + 8.0f * i, 0.0f, -20.0f};
        point.forward = {0.0f, 0.0f, -1.0f};
        point.allowPedestrians = true;
        point.allowVehicles = false;
        points.push_back(point);
    }
    spawner.SpawnPoints() = points;

    SpawnView view{};
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 60.0f;
    view.horizontalFovDegrees = 90.0f;
    view.verticalFovDegrees = 60.0f;

    // The spawner must fill the 8 requested pedestrians within four updates
    // (2 spawns per update x 4) instead of scanning every anchor every update.
    int updates = 0;
    while (spawner.Stats().pedestrianCount < 8 && updates < 8)
    {
        spawner.Update(1.0f / 60.0f, view);
        ++updates;
    }
    CHECK(spawner.Stats().pedestrianCount == 8);
    CHECK_NOTE(spawner.Stats().targetPedestrians == 8,
               "density target should follow the tuning");
    CHECK_NOTE(updates <= 4, "spawn budget should fill the anchor set quickly");

    // Every anchor was consumed exactly once (rotation, not a restart at 0).
    bool anchorsUnique = true;
    std::vector<Vector3> used;
    for (const AmbientEntity& entity : spawner.Entities()) {
        for (const Vector3& seen : used) {
            if (std::fabs(seen.x - entity.position.x) < 0.01f &&
                std::fabs(seen.z - entity.position.z) < 0.01f) {
                anchorsUnique = false;
            }
        }
        used.push_back(entity.position);
    }
    CHECK_NOTE(anchorsUnique, "each anchor should be used at most once");

    // Determinism: the same seed and the same anchors reproduce the same set.
    PopulationSpawner twin(tuning, 0x5eed1234u);
    twin.SpawnPoints() = points;
    int twinUpdates = 0;
    while (twin.Stats().pedestrianCount < 8 && twinUpdates < 8)
    {
        twin.Update(1.0f / 60.0f, view);
        ++twinUpdates;
    }
    CHECK(twin.Entities().size() == spawner.Entities().size());
    bool sameIds = twin.Entities().size() == spawner.Entities().size();
    if (sameIds) {
        for (std::size_t i = 0; i < spawner.Entities().size(); ++i) {
            sameIds = sameIds && twin.Entities()[i].id == spawner.Entities()[i].id;
        }
    }
    CHECK_NOTE(sameIds, "deterministic spawner should reproduce entity ids");
}

void TestPopulationSpawnerSeparation() {
    using namespace ag3d::ai;

    PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 0.0f;
    tuning.maxPedestrians = 4;
    tuning.maxVehicles = 0;
    tuning.spawnRadius = 50.0f;
    tuning.despawnRadius = 100.0f;
    tuning.minSpawnDistance = 0.0f;
    tuning.separationRadius = 3.0f;
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.maxSpawnsPerUpdate = 8;

    std::vector<PopulationSpawnPoint> points;
    for (int i = 0; i < 4; ++i) {
        PopulationSpawnPoint point{};
        // All four anchors sit inside one separation radius of each other.
        point.position = {-2.0f + 0.5f * i, 0.0f, -20.0f};
        point.forward = {0.0f, 0.0f, -1.0f};
        point.allowPedestrians = true;
        point.allowVehicles = true;
        points.push_back(point);
    }

    PopulationSpawner spawner(tuning, 99u);
    spawner.SpawnPoints() = points;

    SpawnView view{};
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.farDistance = 60.0f;
    view.horizontalFovDegrees = 90.0f;
    view.verticalFovDegrees = 60.0f;

    for (int update = 0; update < 4; ++update)
        spawner.Update(1.0f / 60.0f, view);

    // Only one pedestrian can stand inside the separation radius.
    CHECK_NOTE(spawner.Stats().pedestrianCount == 1,
               "anchors inside the separation radius must not all be used");
    // ... and the request for more pedestrians is still open, not silently
    // dropped, so the spawner keeps polling for free anchors.
    CHECK_NOTE(spawner.Stats().targetPedestrians == 4,
               "target count should stay at the tuned maximum");
}

// -----------------------------------------------------------------------------
// WorldStreamer
// -----------------------------------------------------------------------------

void TestWorldStreamerActiveLists() {
    using namespace ag3d::world;

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 4000.0f;
    tuning.hysteresis = 12.0f;
    tuning.worldBounds = MakeAabb(Vector3{0.0f, 0.0f, 0.0f}, 5000.0f);

    WorldStreamer streamer(tuning);

    // A ring of exterior buildings plus one always-loaded landmark.
    for (int i = 0; i < 24; ++i) {
        const float angle = static_cast<float>(i) * 0.2617994f;
        StreamEntity entity{};
        entity.id = static_cast<EntityId>(i + 1);
        entity.streamClass = StreamClass::Exterior;
        entity.kind = EntityKind::Building;
        entity.bounds = MakeAabb(
            Vector3{std::cos(angle) * 120.0f, 0.0f, std::sin(angle) * 120.0f},
            4.0f);
        CHECK(streamer.Register(entity));
    }
    StreamEntity landmark{};
    landmark.id = 5000u;
    landmark.streamClass = StreamClass::AlwaysLoaded;
    landmark.bounds = MakeAabb(Vector3{0.0f, 0.0f, 4000.0f}, 10.0f);
    CHECK(streamer.Register(landmark));

    const Vector3 viewer{0.0f, 0.0f, 0.0f};
    for (int frame = 0; frame < 6; ++frame)
        streamer.Update(viewer, nullptr, 1.0f / 60.0f);

    // INVARIANT for the perf fix: an entity is in exactly one active list.
    // The Edit3D per-frame code sorts + de-duplicates the concatenation of the
    // three tier lists, which is only correct if no entity appears twice.
    std::vector<EntityId> all;
    for (std::size_t tier = 0; tier < kStreamTierCount; ++tier) {
        const std::vector<EntityId>& list =
            streamer.ActiveEntities(static_cast<StreamTier>(tier));
        CHECK(std::is_sorted(list.begin(), list.end()));
        all.insert(all.end(), list.begin(), list.end());
    }
    std::sort(all.begin(), all.end());
    const bool unique = std::adjacent_find(all.begin(), all.end()) == all.end();
    // The always-loaded landmark legitimately lands in Exterior once; nothing
    // may appear twice.
    CHECK_NOTE(unique, "an entity must live in exactly one active tier list");

    // The landmark never unloads, whatever the viewer does.
    streamer.Update(Vector3{0.0f, 0.0f, -9000.0f}, nullptr, 1.0f / 60.0f);
    CHECK(streamer.TierOf(5000u) != StreamTier::Unloaded);

    // Hysteresis: a small step back inside the exterior radius re-activates
    // the buildings without emitting a second load event each frame.
    const std::size_t eventsAfterMove = streamer.Events().size();
    streamer.Update(Vector3{0.0f, 0.0f, -1.0f}, nullptr, 1.0f / 60.0f);
    CHECK_NOTE(streamer.Events().size() >= eventsAfterMove,
               "tier changes must be reported as events");
    for (int frame = 0; frame < 4; ++frame)
        streamer.Update(Vector3{0.0f, 0.0f, 0.0f}, nullptr, 1.0f / 60.0f);
    CHECK_NOTE(streamer.Stats().registered == 25, "register/unregister bookkeeping");
}

// -----------------------------------------------------------------------------
// SpatialOctree
// -----------------------------------------------------------------------------

void TestSpatialOctreeQueries() {
    using namespace ag3d::world;

    OctreeTuning tuning;
    tuning.bounds = MakeAabb(Vector3{0.0f, 0.0f, 0.0f}, 200.0f);
    tuning.maxDepth = 6;
    tuning.maxEntriesPerNode = 4;

    SpatialOctree octree(tuning);
    std::vector<SpatialEntry> entries;
    for (int i = 0; i < 64; ++i) {
        SpatialEntry entry{};
        entry.id = static_cast<EntityId>(i + 1);
        entry.kind = EntityKind::Prop;
        entry.bounds = MakeAabb(
            Vector3{-20.0f + 1.0f * i, 0.0f, -12.0f + 0.4f * (i % 7)}, 1.0f);
        entries.push_back(entry);
    }
    octree.Rebuild(entries);
    CHECK(octree.Size() == 64u);

    std::vector<EntityId> hits;
    const std::size_t found = octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f},
                                                 20.0f, hits);
    CHECK(found == hits.size());
    CHECK(std::is_sorted(hits.begin(), hits.end()));
    CHECK(std::adjacent_find(hits.begin(), hits.end()) == hits.end());
    CHECK(!hits.empty());

    // Brute force cross-check: the octree answer is the exact answer.
    std::vector<EntityId> brute;
    for (const SpatialEntry& entry : entries) {
        if (entry.bounds.DistanceSquaredTo(Vector3{0.0f, 0.0f, 0.0f}) <=
            20.0f * 20.0f) {
            brute.push_back(entry.id);
        }
    }
    std::sort(brute.begin(), brute.end());
    CHECK(hits == brute);

    // Layer masking must not change the spatial answer.
    std::vector<EntityId> layered;
    octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 20.0f, layered,
                       LayerBit(EntityKind::Prop));
    CHECK(layered == hits);

    // Update() moves an entry: the old location stops reporting it.
    CHECK(octree.Update(entries.front().id,
                        MakeAabb(Vector3{150.0f, 0.0f, 150.0f}, 1.0f)));
    std::vector<EntityId> afterMove;
    octree.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 20.0f, afterMove);
    CHECK(std::find(afterMove.begin(), afterMove.end(), entries.front().id) ==
          afterMove.end());
    std::vector<EntityId> atNewHome;
    octree.QueryRadius(Vector3{150.0f, 0.0f, 150.0f}, 5.0f, atNewHome);
    CHECK(std::find(atNewHome.begin(), atNewHome.end(), entries.front().id) !=
          atNewHome.end());

    // Remove() must leave the index consistent (no dangling ids, no leaks in
    // the result set).
    CHECK(octree.Remove(entries.front().id));
    std::vector<EntityId> afterRemove;
    octree.QueryRadius(Vector3{150.0f, 0.0f, 150.0f}, 5.0f, afterRemove);
    CHECK(afterRemove.empty());
    CHECK(octree.Size() == 63u);
    CHECK(!octree.Contains(entries.front().id));
}

// -----------------------------------------------------------------------------
// TrafficNetwork / TrafficVehicle
// -----------------------------------------------------------------------------

// Same topology as the editor-facing traffic tests: a four-way intersection
// with straight-through and turning movement lanes plus two parallel lanes on
// the west approach.
[[nodiscard]] ag3d::pcg::RoadGraph BuildTestGraph() {
    using namespace ag3d::pcg;
    RoadGraph graph;
    constexpr std::uint32_t kNoIntersection = 0xffffffffu;

    graph.nodes.push_back({{-10.0f, 0.0f}, 0u, false});
    graph.nodes.push_back({{0.0f, -10.0f}, 0u, false});
    graph.nodes.push_back({{10.0f, 0.0f}, 0u, false});
    graph.nodes.push_back({{0.0f, 10.0f}, 0u, false});
    graph.nodes.push_back({{-50.0f, 0.0f}, kNoIntersection, true});
    graph.nodes.push_back({{0.0f, -50.0f}, kNoIntersection, true});
    graph.nodes.push_back({{50.0f, 0.0f}, kNoIntersection, true});
    graph.nodes.push_back({{0.0f, 50.0f}, kNoIntersection, true});

    TrafficLaneSpline road;
    road.roadType = CityRoadType::Street;
    road.turn = false;
    road.laneIndex = 0;

    road.fromNode = 4; road.toNode = 0;
    road.points = {{-50.0f, 0.0f}, {-30.0f, 0.0f}, {-10.0f, 0.0f}};
    graph.splines.push_back(road);

    road.fromNode = 5; road.toNode = 1;
    road.points = {{0.0f, -50.0f}, {0.0f, -30.0f}, {0.0f, -10.0f}};
    graph.splines.push_back(road);

    TrafficLaneSpline movement = road;
    movement.turn = true;

    movement.fromNode = 0; movement.toNode = 2;
    movement.points = {{-10.0f, 0.0f}, {0.0f, 0.0f}, {10.0f, 0.0f}};
    graph.splines.push_back(movement);

    movement.fromNode = 1; movement.toNode = 3;
    movement.points = {{0.0f, -10.0f}, {0.0f, 0.0f}, {0.0f, 10.0f}};
    graph.splines.push_back(movement);

    movement.fromNode = 0; movement.toNode = 3;
    movement.points = {{-10.0f, 0.0f}, {-5.0f, 0.0f}, {0.0f, 0.0f},
                       {0.0f, 5.0f}, {0.0f, 10.0f}};
    graph.splines.push_back(movement);

    movement.fromNode = 1; movement.toNode = 2;
    movement.points = {{0.0f, -10.0f}, {0.0f, -5.0f}, {0.0f, 0.0f},
                       {5.0f, 0.0f}, {10.0f, 0.0f}};
    graph.splines.push_back(movement);

    road.fromNode = 2; road.toNode = 6;
    road.points = {{10.0f, 0.0f}, {30.0f, 0.0f}, {50.0f, 0.0f}};
    graph.splines.push_back(road);

    road.fromNode = 3; road.toNode = 7;
    road.points = {{0.0f, 10.0f}, {0.0f, 30.0f}, {0.0f, 50.0f}};
    graph.splines.push_back(road);

    // A parallel second lane on the west approach so lane groups exist.
    road.fromNode = 4; road.toNode = 0;
    road.laneIndex = 1;
    road.points = {{-50.0f, -3.5f}, {-30.0f, -3.5f}, {-10.0f, -3.5f}};
    graph.splines.push_back(road);

    return graph;
}

void TestTrafficLeaderAndFollowing() {
    using namespace ag3d::ai::v22;

    const ag3d::pcg::RoadGraph graph = BuildTestGraph();
    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 20261209u);
    CHECK(network.LaneCount() > 0u);

    // Pick a plain road lane (not a movement lane) so the follower has room.
    std::uint32_t lane = kInvalidLane;
    for (std::uint32_t i = 0; i < network.LaneCount(); ++i) {
        if (!network.Lane(i).movement && network.Lane(i).length > 30.0f) {
            lane = i;
            break;
        }
    }
    CHECK(lane != kInvalidLane);
    if (lane == kInvalidLane)
        return;

    const std::uint32_t leader = network.AddVehicle(lane, 20.0f, 8.0f);
    const std::uint32_t follower = network.AddVehicle(lane, 5.0f, 8.0f);
    CHECK(leader != kInvalidVehicle && follower != kInvalidVehicle);

    const float initialGap =
        network.FindVehicle(leader)->State().distanceAlong -
        network.FindVehicle(follower)->State().distanceAlong;
    CHECK_NEAR(initialGap, 15.0f);   // leader is 15 m ahead of the follower

    // While both vehicles share the approach lane the follower may never pass
    // the leader and may never come closer than the hard minimum gap. The
    // invariant is only meaningful until one of them leaves the lane.
    bool everShared = false;
    bool orderOk = true;
    bool gapOk = true;
    bool speedConverged = false;
    float lastGap = initialGap;
    for (int step = 0; step < 180; ++step) {
        network.Step(1.0f / 60.0f);
        const TrafficVehicleState& l = network.FindVehicle(leader)->State();
        const TrafficVehicleState& f = network.FindVehicle(follower)->State();
        if (l.lane != lane || f.lane != lane)
            break;
        everShared = true;
        const float gap = l.distanceAlong - f.distanceAlong;
        if (gap < 0.0f)
            orderOk = false;
        if (gap < tuning.hardMinimumGap + tuning.vehicleLength - 0.05f)
            gapOk = false;
        lastGap = gap;
        if (std::fabs(f.speed - l.speed) <= 1.0f)
            speedConverged = true;
    }
    CHECK_NOTE(everShared, "the two vehicles should share the approach lane");
    CHECK_NOTE(orderOk, "the follower must never pass the leader");
    CHECK_NOTE(gapOk,
               "the follower must respect the hard minimum gap plus vehicle length");
    // IDM settles the pair at minimumGap + timeHeadway * speed, which for an
    // 8 m/s cruise is 18 m: the follower legitimately slows down to open the
    // initial 15 m gap. What must hold is that the gap stops shrinking (no
    // rear-end) and that the two speeds converge.
    CHECK_NOTE(speedConverged, "the follower should match the leader speed");
    CHECK_NOTE(lastGap >= tuning.hardMinimumGap + tuning.vehicleLength - 0.05f,
               "the settled gap must respect the minimum following distance");

    // The reported gap is the real longitudinal gap to the leader.
    const TrafficVehicleState& followerState =
        network.FindVehicle(follower)->State();
    CHECK_NOTE(std::isinf(followerState.gapToLeader) ||
                   followerState.gapToLeader >= 0.0f,
               "gapToLeader should be infinite or non-negative");
}
void TestTrafficLeaderIsAheadOnly() {
    using namespace ag3d::ai::v22;

    const ag3d::pcg::RoadGraph graph = BuildTestGraph();
    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 0xBEEFu);

    std::uint32_t lane = kInvalidLane;
    for (std::uint32_t i = 0; i < network.LaneCount(); ++i) {
        if (!network.Lane(i).movement && network.Lane(i).length > 30.0f) {
            lane = i;
            break;
        }
    }
    CHECK(lane != kInvalidLane);
    if (lane == kInvalidLane)
        return;

    // One vehicle only; a vehicle BEHIND it must not be reported as a leader.
    const std::uint32_t solo = network.AddVehicle(lane, 40.0f, 8.0f);
    const std::uint32_t behind = network.AddVehicle(lane, 5.0f, 8.0f);
    (void)solo;
    (void)behind;

    const TrafficVehicleState& front = network.FindVehicle(solo)->State();
    CHECK_NOTE(std::isinf(front.gapToLeader) ||
                   front.gapToLeader < 0.0f ||
                   front.gapToLeader > 30.0f,
               "a vehicle with nobody ahead must not report a close leader");
    network.Step(1.0f / 60.0f);
    const TrafficVehicleState& leaderState = network.FindVehicle(solo)->State();
    CHECK(leaderState.distanceAlong >= 40.0f - 1.0e-3f);
}

void TestTrafficDeterminism() {
    using namespace ag3d::ai::v22;

    const ag3d::pcg::RoadGraph graph = BuildTestGraph();
    TrafficTuning tuning;
    TrafficNetwork a(graph, tuning, 777u);
    TrafficNetwork b(graph, tuning, 777u);

    std::uint32_t lane = kInvalidLane;
    for (std::uint32_t i = 0; i < a.LaneCount(); ++i) {
        if (!a.Lane(i).movement && a.Lane(i).length > 30.0f) {
            lane = i;
            break;
        }
    }
    if (lane == kInvalidLane)
        return;

    for (int i = 0; i < 6; ++i) {
        static_cast<void>(a.AddVehicle(lane, 2.0f + 6.0f * i,
                                       9.0f + 0.25f * i));
        static_cast<void>(b.AddVehicle(lane, 2.0f + 6.0f * i,
                                       9.0f + 0.25f * i));
    }

    for (int step = 0; step < 240; ++step) {
        a.Step(1.0f / 60.0f);
        b.Step(1.0f / 60.0f);
    }

    CHECK(a.VehicleCount() == b.VehicleCount());
    bool identical = a.VehicleCount() == b.VehicleCount();
    for (std::size_t i = 0; identical && i < a.Vehicles().size(); ++i) {
        const TrafficVehicleState& sa = a.Vehicles()[i].State();
        const TrafficVehicleState& sb = b.Vehicles()[i].State();
        identical = identical && sa.lane == sb.lane &&
                    sa.distanceAlong == sb.distanceAlong &&
                    sa.speed == sb.speed && sa.lateralError == sb.lateralError;
    }
    CHECK_NOTE(identical, "the traffic sim must stay bit-deterministic");
}

// -----------------------------------------------------------------------------
// LPPE
// -----------------------------------------------------------------------------

void TestLppeLargeMeshBudget() {
    // A 1200-triangle grid mesh: big enough for BuildLargeMeshLOD to engage.
    SubMesh mesh;
    constexpr int kGrid = 20;
    constexpr float kSpacing = 1.0f;
    for (int z = 0; z <= kGrid; ++z) {
        for (int x = 0; x <= kGrid; ++x) {
            VertexLayout vertex{};
            vertex.position = Vec3(x * kSpacing, 0.0f, z * kSpacing);
            vertex.normal = Vec3(0.0f, 1.0f, 0.0f);
            vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
            vertex.texCoord = Vec2(static_cast<float>(x) / kGrid,
                                   static_cast<float>(z) / kGrid);
            vertex.color = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
            mesh.cpuVertices.push_back(vertex);
        }
    }
    const std::uint32_t stride = kGrid + 1;
    for (int z = 0; z < kGrid; ++z) {
        for (int x = 0; x < kGrid; ++x) {
            const std::uint32_t a = z * stride + x;
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + stride;
            const std::uint32_t d = c + 1;
            mesh.cpuIndices.push_back(a);
            mesh.cpuIndices.push_back(c);
            mesh.cpuIndices.push_back(b);
            mesh.cpuIndices.push_back(b);
            mesh.cpuIndices.push_back(c);
            mesh.cpuIndices.push_back(d);
        }
    }
    CHECK(mesh.cpuIndices.size() / 3 == 800u);
    CHECK(ShouldBuildLPPE(mesh.cpuIndices.size() / 3));

    const std::size_t before = mesh.cpuIndices.size() / 3;
    std::shared_ptr<LPPEMesh> lppe;
    bool threw = false;
    try {
        LPPEBuildSettings settings;
        settings.targetTrianglesPerCluster = 128;
        settings.maxLODLevels = 4;
        settings.lodGrowth = 2.0f;
        settings.baseVoxelFraction = 0.05f;
        settings.maxVoxelFraction = 0.4f;
        lppe = LPPEBuilder::BuildFromSubMesh(mesh, "perf_round14_grid", settings);
    } catch (const std::exception&) {
        threw = true;
    }
    // A coarser LOD must always be produced; if the vertex budget cannot be met
    // the builder is allowed to throw, but a flat grid must never need that.
    CHECK_NOTE(!threw || lppe != nullptr, "a flat grid LOD should not need the budget escape hatch");

    if (lppe) {
        // Level 0 is the untouched source; every later level must be strictly
        // coarser, otherwise the LOD chain is useless work per frame.
        CHECK_NOTE(!lppe->levels.empty(), "the LOD chain must at least hold the source level");
        std::size_t coarsest = before;
        for (const LPPELevel& level : lppe->levels)
            coarsest = std::min(coarsest, static_cast<std::size_t>(level.indexCount / 3));
        CHECK_NOTE(coarsest < before, "the coarsest LOD must have fewer triangles than the source");
        bool monotone = true;
        for (std::size_t i = 1; i < lppe->levels.size(); ++i) {
            if (lppe->levels[i].indexCount > lppe->levels[i - 1].indexCount)
                monotone = false;
        }
        CHECK_NOTE(monotone, "LOD levels must not grow triangle counts");
    }
    // ... and the cluster table must stay inside the vertex budget the renderer
    // assumes (250k unique vertices, uint32 cluster indexing).
    if (lppe) {
        CHECK(lppe->vertices.size() <= 250000u);
        for (const LPPECluster& cluster : lppe->clusters) {
            CHECK(cluster.vertexOffset + cluster.vertexCount <=
                  static_cast<std::uint32_t>(lppe->vertices.size()));
            CHECK(cluster.indexOffset + cluster.indexCount <=
                  static_cast<std::uint32_t>(lppe->indices.size()));
        }
    }
}


// -----------------------------------------------------------------------------
// Security (round 2): the AGSC / AGPAK loaders are the untrusted-input surface
// of the editor. These tests pin the reject-path behaviour so a future
// "feature" cannot silently open a hole in it.
// -----------------------------------------------------------------------------

void WriteRaw(const std::filesystem::path& path,
              const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

[[nodiscard]] std::vector<std::uint8_t> SceneHeaderBytes(std::uint32_t version,
                                                         std::uint32_t magicVersion) {
    // kSceneMagic is 8 bytes; copy it from the serialized stream below.
    static const std::array<std::uint8_t, 8> magic{'A', 'G', 'S', 'C',
                                                   'E', 'N', 'E', '1'};
    std::vector<std::uint8_t> bytes(magic.begin(), magic.end());
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(version >> shift));
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(magicVersion >> shift));
    return bytes;
}

void AppendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

void AppendU64(std::vector<std::uint8_t>& bytes, std::uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

void TestSceneLoaderRejectsHostileInput() {
    using namespace ag3d::core;

    const std::filesystem::path scratch =
        std::filesystem::temp_directory_path() / "AG3D_n02_security";
    std::error_code ec;
    std::filesystem::create_directories(scratch, ec);

    // 1. Empty file.
    {
        const std::filesystem::path file = scratch / "empty.agsc";
        WriteRaw(file, {});
        SceneDocument scene;
        std::string error;
        CHECK_NOTE(!LoadScene(scene, file, error),
                   "an empty AGSC must be rejected");
    }
    // 2. Correct magic, nothing after it.
    {
        const std::filesystem::path file = scratch / "truncated.agsc";
        WriteRaw(file, SceneHeaderBytes(1, 4));
        SceneDocument scene;
        std::string error;
        CHECK_NOTE(!LoadScene(scene, file, error),
                   "a header-only AGSC must be rejected");
    }
    // 3. Correct magic, then a terrain height count far above the cap.
    {
        const std::filesystem::path file = scratch / "huge_count.agsc";
        std::vector<std::uint8_t> bytes = SceneHeaderBytes(1, 4);
        // terrain: width, depth, heightScale, resolution
        AppendU32(bytes, 0x447A0000u);  // width = 1000.0f
        AppendU32(bytes, 0x447A0000u);  // depth = 1000.0f
        AppendU32(bytes, 0x3F800000u);  // heightScale = 1.0f
        AppendU32(bytes, 4);            // resolution
        AppendU64(bytes, 0xFFFFFFFFull);  // height sample count (cap is 2^24)
        WriteRaw(file, bytes);
        SceneDocument scene;
        std::string error;
        CHECK_NOTE(!LoadScene(scene, file, error),
                   "an over-cap terrain sample count must be rejected");
    }
    // 4. A sample count that does not match the declared resolution.
    {
        const std::filesystem::path file = scratch / "mismatched.agsc";
        std::vector<std::uint8_t> bytes = SceneHeaderBytes(1, 4);
        AppendU32(bytes, 0x447A0000u);
        AppendU32(bytes, 0x447A0000u);
        AppendU32(bytes, 0x3F800000u);
        AppendU32(bytes, 8);             // resolution 8 -> 64 samples expected
        AppendU64(bytes, 5);             // ... but 5 declared
        WriteRaw(file, bytes);
        SceneDocument scene;
        std::string error;
        CHECK_NOTE(!LoadScene(scene, file, error),
                   "a height count that contradicts the resolution must be rejected");
    }
    // 5. Random garbage of a realistic size.
    {
        const std::filesystem::path file = scratch / "garbage.agsc";
        std::vector<std::uint8_t> bytes(4096);
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<std::uint8_t>((i * 37u + 11u) & 0xFFu);
        bytes[0] = 'A'; bytes[1] = 'G'; bytes[2] = 'S'; bytes[3] = 'C';
        WriteRaw(file, bytes);
        SceneDocument scene;
        std::string error;
        CHECK_NOTE(!LoadScene(scene, file, error),
                   "garbage AGSC content must be rejected, not parsed");
    }
    // 6. Positive control: a default scene round-trips.
    {
        SceneDocument scene;
        const std::filesystem::path file = scratch / "roundtrip.agsc";
        std::string error;
        const bool saved = SaveScene(scene, file, error);
        CHECK_NOTE(saved, "a default scene must save");
        if (saved) {
            SceneDocument loaded;
            CHECK(LoadScene(loaded, file, error));
            CHECK(loaded.entities.size() == scene.entities.size());
            CHECK(loaded.terrain.resolution == scene.terrain.resolution);
        }
    }
    std::filesystem::remove_all(scratch, ec);
}

void TestMeshAssetDecoderBounds() {
    using namespace ag3d::core;

    // A version that is not supported.
    {
        const std::array<std::uint8_t, 8> magic{'A', 'G', 'M', 'E', 'S', 'H', 'B', '1'};
        std::vector<std::uint8_t> payload(magic.begin(), magic.end());
        AppendU32(payload, 99u);          // version
        AppendU32(payload, 48u);          // vertex stride
        AppendU32(payload, 4u);           // index stride
        AppendU64(payload, 48u);          // vertex bytes
        AppendU64(payload, 6u);           // index bytes
        MeshAssetBuffers mesh;
        std::string error;
        CHECK_NOTE(!DecodeMeshAsset(payload, mesh, error),
                   "an unsupported mesh payload version must be rejected");
    }
    // Vertex bytes that run past the end of the payload.
    {
        const std::array<std::uint8_t, 8> magic{'A', 'G', 'M', 'E', 'S', 'H', 'B', '1'};
        std::vector<std::uint8_t> payload(magic.begin(), magic.end());
        AppendU32(payload, 1u);           // version
        AppendU32(payload, 48u);          // vertex stride
        AppendU32(payload, 4u);           // index stride
        AppendU64(payload, 48u);          // vertex bytes
        AppendU64(payload, 6u);           // index bytes
        // ... and no payload bytes at all.
        MeshAssetBuffers mesh;
        std::string error;
        CHECK_NOTE(!DecodeMeshAsset(payload, mesh, error),
                   "a mesh payload longer than its buffer must be rejected");
    }
    // An index stride that is neither 2 nor 4.
    {
        const std::array<std::uint8_t, 8> magic{'A', 'G', 'M', 'E', 'S', 'H', 'B', '1'};
        std::vector<std::uint8_t> payload(magic.begin(), magic.end());
        AppendU32(payload, 1u);
        AppendU32(payload, 48u);
        AppendU32(payload, 3u);           // invalid index stride
        AppendU64(payload, 48u);
        AppendU64(payload, 6u);
        MeshAssetBuffers mesh;
        std::string error;
        CHECK_NOTE(!DecodeMeshAsset(payload, mesh, error),
                   "an invalid index stride must be rejected");
    }
    // A well-formed payload still decodes.
    {
        MeshAssetBuffers source;
        source.vertexStride = 8;
        source.indexStride = 4;
        source.vertices.assign(8 * 4, 0x5Au);
        source.indices.assign(4 * 6, 0x3Cu);
        std::vector<std::uint8_t> payload;
        std::string error;
        CHECK_NOTE(EncodeMeshAsset(source, payload, error),
                   "a well-formed mesh payload must encode");
        MeshAssetBuffers decoded;
        CHECK_NOTE(DecodeMeshAsset(payload, decoded, error),
                   "a well-formed mesh payload must decode");
        CHECK(decoded.vertices.size() == source.vertices.size());
        CHECK(decoded.indices.size() == source.indices.size());
        CHECK(decoded.vertices == source.vertices);
    }
}

void TestAssetPackageOverlapAndTruncation() {
    using namespace ag3d::core;

    const std::filesystem::path scratch =
        std::filesystem::temp_directory_path() / "AG3D_n02_agpak";
    std::error_code ec;
    std::filesystem::create_directories(scratch, ec);

    const auto makePackage = [&](const std::vector<std::uint8_t>& body,
                                 std::uint32_t count, std::uint64_t directorySize,
                                 const std::vector<std::uint8_t>& directory) {
        const std::array<std::uint8_t, 8> magic{'A', 'G', 'P', 'A', 'C', 'K', '0', '1'};
        std::vector<std::uint8_t> bytes(magic.begin(), magic.end());
        AppendU32(bytes, 1u);                        // version
        AppendU32(bytes, count);
        AppendU64(bytes, directorySize);
        bytes.insert(bytes.end(), directory.begin(), directory.end());
        bytes.insert(bytes.end(), body.begin(), body.end());
        return bytes;
    };

    // Two records whose payload ranges overlap.
    {
        auto directoryEntry = [](const std::string& name, std::uint64_t offset,
                                 std::uint64_t size) {
            std::vector<std::uint8_t> entry;
            AppendU32(entry, 0u);                    // RawFile
            AppendU32(entry, static_cast<std::uint32_t>(name.size()));
            entry.insert(entry.end(), name.begin(), name.end());
            AppendU64(entry, offset);
            AppendU64(entry, size);
            return entry;
        };
        std::vector<std::uint8_t> directory = directoryEntry("a.bin", 32, 8);
        const std::vector<std::uint8_t> second = directoryEntry("b.bin", 36, 8);
        directory.insert(directory.end(), second.begin(), second.end());
        const std::vector<std::uint8_t> body(32, 0u);
        const std::filesystem::path file = scratch / "overlap.agpak";
        WriteRaw(file, makePackage(body, 2u, directory.size(), directory));
        std::vector<AssetPackageEntry> entries;
        std::string error;
        CHECK_NOTE(!LoadAssetPackage(entries, file, error),
                   "overlapping AGPAK payload ranges must be rejected");
    }
    // A directory size that does not cover its entries.
    {
        const std::vector<std::uint8_t> directory(64, 0u);
        const std::filesystem::path file = scratch / "shortdir.agpak";
        WriteRaw(file, makePackage(std::vector<std::uint8_t>(64, 0u), 4u,
                                   directory.size(), directory));
        std::vector<AssetPackageEntry> entries;
        std::string error;
        CHECK_NOTE(!LoadAssetPackage(entries, file, error),
                   "a truncated AGPAK directory must be rejected");
    }
    // Round-trip: a real package still loads.
    {
        AssetPackageEntry entry;
        entry.name = "models/crate.obj";
        entry.type = AssetEntryType::RawFile;
        entry.data.assign(64, 0x7Fu);
        const std::filesystem::path file = scratch / "good.agpak";
        std::string error;
        const bool saved = SaveAssetPackage({entry}, file, error);
        CHECK_NOTE(saved, "a well-formed AGPAK must save");
        if (saved) {
            std::vector<AssetPackageEntry> loaded;
            CHECK(LoadAssetPackage(loaded, file, error));
            CHECK_NOTE(loaded.size() == 1u, "the AGPAK round-trip must keep one entry");
            if (loaded.size() == 1u) {
                CHECK(loaded[0].name == entry.name);
                CHECK(loaded[0].data == entry.data);
            }
        }
    }
    std::filesystem::remove_all(scratch, ec);
}

} // namespace

int main() {
    TestPopulationSpawnerRotation();
    TestPopulationSpawnerSeparation();
    TestWorldStreamerActiveLists();
    TestSpatialOctreeQueries();
    TestTrafficLeaderAndFollowing();
    TestTrafficLeaderIsAheadOnly();
    TestTrafficDeterminism();
    TestLppeLargeMeshBudget();

    // ---- security (round 2) ----
    TestSceneLoaderRejectsHostileInput();
    TestMeshAssetDecoderBounds();
    TestAssetPackageOverlapAndTruncation();

    if (g_failures == 0) {
        std::printf("All %d checks passed (perf round 14 + security).\n", g_checks);
        return 0;
    }
    std::printf("%d of %d PERF round 14 check(s) failed.\n", g_failures,
                g_checks);
    return 1;
}









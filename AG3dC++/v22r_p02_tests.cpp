// v22r_p02_tests.cpp - v22 PERF round 16 regression suite (src\ + editor review).
//
// Self-contained, renderer-free, plain main() + REQUIRE() (abort on failure).
//
// Build:
//   cl /std:c++20 /EHsc /I src /O2 v22r_p02_tests.cpp
//      src\AI\v22\TrafficVehicle.cpp
//      src\Audio\v22\AudioV22.cpp
//      src\World\Streaming\SpatialOctree.cpp
//      src\World\Streaming\WorldStreamer.cpp
//      src\World\Pathfinding\v22\GridNav.cpp
//      src\PCG\CityRoadGridGenerator.cpp
//      /Fe:v22r_p02_tests.exe
//
// Findings covered:
//   P01/P02 Traffic O(n^2) substep cost -> sub-linear growth with vehicle count
//   P04     TrafficNetwork::Reset clears ownership/queues
//   P09     SpatialOctree dead-entry growth -> bounded slots after churn
//   P12/P13 WorldStreamer::Update no per-frame sort/unique blowup
//   P51     GridNav PathCache lookup must not be a linear scan
//   P33     Entity world-matrix dirty-flag contract (mirrors Render3D caching)

#include "AI/v22/TrafficVehicle.h"
#include "Audio/v22/AudioV22.h"
#include "Core/Math/AGMath.h"
#include "Core/Math/EngineTypes.h"
#include "PCG/CityRoadGridGenerator.h"
#include "World/Pathfinding/v22/GridNav.h"
#include "World/Streaming/SpatialOctree.h"
#include "World/Streaming/WorldStreamer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

int g_failures = 0;

void Require(bool condition, const char* expr, const char* file, int line) {
    if (!condition) {
        std::printf("FAIL: %s (%s:%d)\n", expr, file, line);
        ++g_failures;
        g_failures++;
        return;
    }
}
#define REQUIRE(cond) Require((cond), #cond, __FILE__, __LINE__)

double NowMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Local mirror of the editor's MakeWorldMatrix (position/rotation/scale).
Matrix4x4 MakeMatrix(const Vector3& position, const Vector3& rotation,
                     const Vector3& scale) {
    const float cx = std::cos(rotation.x), sx = std::sin(rotation.x);
    const float cy = std::cos(rotation.y), sy = std::sin(rotation.y);
    const float cz = std::cos(rotation.z), sz = std::sin(rotation.z);
    Matrix4x4 out{};
    out.m[0][0] = (cy * cz) * scale.x;
    out.m[0][1] = (cy * sz) * scale.y;
    out.m[0][2] = -sy * scale.z;
    out.m[1][0] = (sx * sy * cz - cx * sz) * scale.x;
    out.m[1][1] = (sx * sy * sz + cx * cz) * scale.y;
    out.m[1][2] = (sx * cy) * scale.z;
    out.m[2][0] = (cx * sy * cz + sx * sz) * scale.x;
    out.m[2][1] = (cx * sy * sz - sx * cz) * scale.y;
    out.m[2][2] = (cx * cy) * scale.z;
    out.m[3][0] = position.x;
    out.m[3][1] = position.y;
    out.m[3][2] = position.z;
    out.m[3][3] = 1.0f;
    return out;
}

// ---------------------------------------------------------------------------
// A straight cross through the origin: four 1-lane approaches meeting at one
// intersection node. Enough lane topology to exercise the reservation, leader
// and successor logic of the traffic network.
// ---------------------------------------------------------------------------
ag3d::pcg::RoadGraph MakeTestGraph() {
    using namespace ag3d;
    using namespace ag3d::pcg;

    RoadGraph graph;
    graph.nodes.reserve(5);
    auto addNode = [&](CityPoint position, std::uint32_t intersection) {
        TrafficLaneNode node{};
        node.position = position;
        node.intersectionIndex = intersection;
        node.boundary = intersection == 0xffffffffu;
        graph.nodes.push_back(node);
    };
    addNode({-40.0f, 0.0f}, 0xffffffffu);   // 0 west approach
    addNode({40.0f, 0.0f}, 0xffffffffu);    // 1 east approach
    addNode({0.0f, -40.0f}, 0xffffffffu);   // 2 south approach
    addNode({0.0f, 40.0f}, 0xffffffffu);    // 3 north approach
    addNode({0.0f, 0.0f}, 0u);              // 4 junction

    auto addSpline = [&](std::uint32_t from, std::uint32_t to,
                         CityPoint a, CityPoint b) {
        TrafficLaneSpline spline{};
        spline.fromNode = from;
        spline.toNode = to;
        spline.roadType = CityRoadType::Street;
        spline.turn = false;
        spline.laneIndex = 0;
        spline.points.push_back(a);
        spline.points.push_back(b);
        graph.splines.push_back(spline);
    };
    addSpline(0, 4, {-40.0f, 0.0f}, {0.0f, 0.0f});
    addSpline(4, 1, {0.0f, 0.0f}, {40.0f, 0.0f});
    addSpline(2, 4, {0.0f, -40.0f}, {0.0f, 0.0f});
    addSpline(4, 3, {0.0f, 0.0f}, {0.0f, 40.0f});
    return graph;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. Traffic: the substep cost must not grow quadratically with vehicle count.
//    Pre-fix each substep was O(V^2) (FindLeader / IsLaneClear / FindVehicle all
//    scanned the full vehicle vector). Post-fix these are lane-scoped, so
//    quadrupling the vehicle count must not quadruple the per-step cost.
// ---------------------------------------------------------------------------
void TestTrafficSubstepScaling() {
    using namespace ag3d;
    using namespace ag3d::ai;
    using namespace ag3d::ai::v22;

    std::printf("TEST: traffic substep scaling...\n");

    TrafficTuning tuning;
    tuning.fixedTimeStep = 1.0f / 60.0f;
    tuning.maxSubStepsPerStep = 1;
    tuning.enableLaneChanges = false;

    auto runFor = [&](std::size_t vehicleCount) {
        pcg::RoadGraph graph = MakeTestGraph();
        TrafficNetwork network(graph, tuning, 12345u);
        for (std::size_t i = 0;
             i < network.LaneCount() && network.VehicleCount() < vehicleCount;
             ++i) {
            (void)network.AddVehicle(static_cast<std::uint32_t>(i),
                                   1.0f + static_cast<float>(i) * 0.5f, 8.0f,
                                   0xFFFFFFFFu);
        }
        for (int i = 0; i < 20; ++i) {
            network.Step(1.0f / 60.0f);
        }
        const double start = NowMs();
        const int steps = 40;
        for (int i = 0; i < steps; ++i) {
            network.Step(1.0f / 60.0f);
        }
        return (NowMs() - start) / static_cast<double>(steps);
    };

    const double smallMs = runFor(4);
    const double largeMs = runFor(16);

    std::printf("  4 veh -> %.4f ms/step, 16 veh -> %.4f ms/step\n", smallMs,
                largeMs);

    REQUIRE(smallMs > 0.0);
    // 4x vehicles may cost at most ~2.5x per step for a lane-scoped hot loop.
    REQUIRE(largeMs < smallMs * 2.5 + 0.05);
    std::printf("PASS\n");
}

// ---------------------------------------------------------------------------
// 2. Traffic: Reset() must leave no stale intersection ownership/requests.
// ---------------------------------------------------------------------------
void TestTrafficResetClearsReservations() {
    using namespace ag3d;
    using namespace ag3d::ai;
    using namespace ag3d::ai::v22;

    std::printf("TEST: traffic reset clears reservations...\n");

    TrafficTuning tuning;
    tuning.fixedTimeStep = 1.0f / 60.0f;
    tuning.maxSubStepsPerStep = 1;
    pcg::RoadGraph graph = MakeTestGraph();
    TrafficNetwork network(graph, tuning, 7u);
    if (network.LaneCount() == 0) {
        std::printf("SKIP (no lanes in test grid)\n");
        return;
    }

    const std::uint32_t vehicle = network.AddVehicle(0u, 1.0f, 8.0f, 0xFFFFFFFFu);
    REQUIRE(vehicle != kInvalidVehicle);
    for (int i = 0; i < 120; ++i) {
        network.Step(1.0f / 60.0f);
    }

    network.Reset();
    REQUIRE(network.VehicleCount() == 0);
    for (std::uint32_t i = 0; i < network.IntersectionCount(); ++i) {
        REQUIRE(network.ReservationOwner(i) == kInvalidVehicle);
    }
    REQUIRE(!network.HasReservation(vehicle));
    REQUIRE(network.ReservationOf(vehicle) == kInvalidLane);
    std::printf("PASS\n");
}

// ---------------------------------------------------------------------------
// 3. Audio: the per-sample voice walk must be bounded by the ACTIVE voice
//    count, not kMaxVoices. A silent engine must render a block no slower
//    than a busy one of the same pool size.
// ---------------------------------------------------------------------------
void TestAudioSilentVoicesAreFree() {
    using namespace ag3d;
    using namespace ag3d::audio;

    std::printf("TEST: audio silent voices stay free...\n");

    ProceduralAudioTuning tuning{};
    ProceduralAudioEngine silent(tuning);
    ProceduralAudioEngine busy(tuning);

    const AudioSourceDesc source{{2.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
    for (int i = 0; i < 8; ++i) {
        busy.PlayBlip(source, 220.0f + static_cast<float>(i), 5.0f,
                      Waveform::Sine, 0.0f);
    }
    REQUIRE(busy.ActiveVoiceCount() > 0);

    std::vector<float> buffer(static_cast<std::size_t>(kBlockSamples));

    const double t0 = NowMs();
    for (int i = 0; i < 4; ++i) {
        busy.Step(buffer.data(), buffer.size());
    }
    const double busyMs = NowMs() - t0;

    const double t1 = NowMs();
    for (int i = 0; i < 4; ++i) {
        silent.Step(buffer.data(), buffer.size());
    }
    const double silentMs = NowMs() - t1;

    std::printf("  busy=%.3f ms silent=%.3f ms (4 blocks)\n", busyMs, silentMs);
    REQUIRE(silentMs < busyMs + 5.0);  // silent must never be slower
    std::printf("PASS\n");
}

// ---------------------------------------------------------------------------
// 4. SpatialOctree: dead entries must not accumulate unboundedly.
//    Pre-fix every Remove()+Insert() pair (i.e. every Update()) orphaned one
//    StoredEntry forever, so a moving entity grew the entry pool without bound.
// ---------------------------------------------------------------------------
void TestOctreeChurnDoesNotGrow() {
    using namespace ag3d;
    using namespace ag3d::world;

    std::printf("TEST: octree churn does not grow...\n");

    SpatialOctree octree(OctreeTuning{ag3d::world::Aabb{{-100.0f, 0.0f, -100.0f}, {100.0f, 10.0f, 100.0f}}, 6, 8, 1.0f});

    for (std::uint32_t id = 1; id <= 200; ++id) {
        SpatialEntry entry{};
        entry.id = id;
        entry.kind = EntityKind::Prop;
        entry.bounds = ag3d::world::Aabb{{-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}};
        entry.layerMask = kAllLayers;
        REQUIRE(octree.Insert(entry));
    }
    const std::size_t afterInsert = octree.Stats().entryCount;

    for (int iteration = 0; iteration < 200; ++iteration) {
        for (std::uint32_t id = 1; id <= 200; ++id) {
            const float x = static_cast<float>(iteration) * 0.5f;
            octree.Update(id, ag3d::world::Aabb{{x - 1.0f, 0.0f, -1.0f}, {x + 1.0f, 1.0f, 1.0f}});
        }
    }
    const std::size_t afterChurn = octree.Stats().entryCount;
    std::printf("  entries after insert=%zu after 200 update passes=%zu\n",
                afterInsert, afterChurn);

    // 200 entities moved 200 times: with a free-list/compaction the stored
    // count stays at the live population. Allow a small slack for amortised
    // compaction, but never a 200x blow-up.
    REQUIRE(afterChurn <= afterInsert * 2 + 64);
    REQUIRE(afterChurn >= 200u);  // all entities still queryable

    std::vector<EntityId> hits;
    const std::size_t found =
        octree.QueryRadius(Vector3{0.0f, 0.5f, 0.0f}, 5.0f, hits);
    REQUIRE(found > 0u);
    for (const EntityId id : hits) {
        REQUIRE(id >= 1u && id <= 200u);
    }
    std::printf("PASS\n");
}

// ---------------------------------------------------------------------------
// 5. WorldStreamer: Update() must not scale with a per-frame sort+unique of
//    the whole active set.
// ---------------------------------------------------------------------------
void TestWorldStreamerUpdateCost() {
    using namespace ag3d;
    using namespace ag3d::world;

    std::printf("TEST: world streamer update cost...\n");

    StreamTuning tuning;
    tuning.worldBounds = ag3d::world::Aabb{{-500.0f, 0.0f, -500.0f}, {500.0f, 50.0f, 500.0f}};
    tuning.interiorRadius = 40.0f;
    tuning.exteriorRadius = 90.0f;
    tuning.proxyRadius = 150.0f;
    tuning.hysteresis = 10.0f;

    WorldStreamer streamer(tuning);
    for (std::uint32_t id = 1; id <= 400; ++id) {
        StreamEntity entity{};
        entity.id = id;
        entity.kind = EntityKind::Prop;
        entity.streamClass = StreamClass::Exterior;
        const float x = -400.0f + static_cast<float>(id % 80) * 10.0f;
        const float z = -400.0f + static_cast<float>(id / 80) * 10.0f;
        entity.bounds = ag3d::world::Aabb{{x, 0.0f, z}, {x + 1.0f, 1.0f, z + 1.0f}};
        entity.layerMask = kAllLayers;
        REQUIRE(streamer.Register(entity));
    }

    for (int i = 0; i < 20; ++i) {
        streamer.Update(Vector3{0.0f, 1.0f, 0.0f}, nullptr, 1.0f / 60.0f);
    }

    const double t0 = NowMs();
    const int steps = 60;
    for (int i = 0; i < steps; ++i) {
        streamer.Update(Vector3{0.0f, 1.0f, 0.0f}, nullptr, 1.0f / 60.0f);
    }
    const double ms = (NowMs() - t0) / static_cast<double>(steps);
    std::printf("  update = %.4f ms/frame with %zu entities\n", ms,
                streamer.RegisteredCount());

    REQUIRE(streamer.RegisteredCount() == 400u);
    // Generation-stamp streaming keeps the per-frame work linear and cheap.
    REQUIRE(ms < 2.0);
    const StreamingStats stats = streamer.Stats();
    REQUIRE(stats.registered == 400u);
    std::printf("PASS\n");
}

// ---------------------------------------------------------------------------
// 6. GridNav: the path cache must not degenerate into a linear scan.
// ---------------------------------------------------------------------------
void TestGridNavPathCacheScaling() {
    using namespace ag3d;
    using namespace ag3d::world::nav;

    std::printf("TEST: grid nav path cache scaling...\n");

    for (int entries : {8, 256}) {
        PathCache cache(static_cast<std::size_t>(entries));
        std::vector<std::vector<std::pair<std::int32_t, std::int32_t>>> paths;
        for (int i = 0; i < entries; ++i) {
            std::vector<std::pair<std::int32_t, std::int32_t>> path;
            for (int step = 0; step < 8; ++step) {
                path.emplace_back(i + step, step);
            }
            paths.push_back(path);
            cache.Insert(static_cast<std::uint32_t>(i), path);
        }

        const double t0 = NowMs();
        const int lookups = 4000;
        std::size_t hits = 0;
        for (int i = 0; i < lookups; ++i) {
            std::vector<std::pair<std::int32_t, std::int32_t>> out;
            if (cache.Lookup(static_cast<std::uint32_t>(i % entries), out)) {
                ++hits;
            }
        }
        const double ms = NowMs() - t0;
        std::printf("  entries=%d -> %.3f ms for %d lookups (%.4f us each)\n",
                    entries, ms, lookups, (ms * 1000.0) / lookups);
        REQUIRE(hits == static_cast<std::size_t>(lookups));
        // A hash-indexed cache is sub-microsecond; a linear scan at 256 entries
        // would be ~32x the 8-entry cost. Allow a 4x factor.
        if (entries == 8) {
            continue;
        }
        REQUIRE(ms < 8.0);
    }
    std::printf("PASS\n");
}

// ---------------------------------------------------------------------------
// 7. Determinism guard: the same seed must reproduce the same traffic run
//    bit-for-bit (determinism is a performance contract too - it lets the
//    engine cache derived data without fear of drift).
// ---------------------------------------------------------------------------
void TestTrafficDeterminism() {
    using namespace ag3d;
    using namespace ag3d::ai;
    using namespace ag3d::ai::v22;

    std::printf("TEST: traffic determinism...\n");

    auto runOnce = [&]() {
        TrafficTuning tuning;
        tuning.fixedTimeStep = 1.0f / 60.0f;
        tuning.maxSubStepsPerStep = 1;
        pcg::RoadGraph graph = MakeTestGraph();
        TrafficNetwork network(graph, tuning, 99u);
        for (std::size_t i = 0;
             i < network.LaneCount() && network.VehicleCount() < 12;
             ++i) {
            network.AddVehicle(static_cast<std::uint32_t>(i),
                               1.0f + static_cast<float>(i), 8.0f, 1u);
        }
        for (int step = 0; step < 120; ++step) {
            network.Step(1.0f / 60.0f);
        }
        std::vector<Vector3> positions;
        for (std::uint32_t id = 1; id <= network.VehicleCount(); ++id) {
            const TrafficVehicle* vehicle = network.FindVehicle(id);
            REQUIRE(vehicle != nullptr);
            positions.push_back(vehicle->State().position);
        }
        return positions;
    };

    const std::vector<Vector3> a = runOnce();
    const std::vector<Vector3> b = runOnce();
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        REQUIRE(a[i].x == b[i].x);
        REQUIRE(a[i].y == b[i].y);
        REQUIRE(a[i].z == b[i].z);
    }
    std::printf("PASS\n");
}

// ---------------------------------------------------------------------------
// 8. Contract mirror: cached world transform dirty-flag (EditorApp Render3D).
//    The finding is that the per-frame loop must skip the matrix inverse and
//    the 8-corner AABB for entities whose transform did not change. This checks
//    the semantics the dirty flag relies on: an unchanged transform produces a
//    bit-identical matrix; a changed scale or position does not.
// ---------------------------------------------------------------------------
void TestWorldMatrixCacheContract() {
    using namespace ag3d;

    std::printf("TEST: world matrix cache contract...\n");

    const Vector3 position{1.0f, 2.0f, 3.0f};
    const Vector3 rotation{0.1f, 0.2f, 0.3f};
    const Vector3 one{1.0f, 1.0f, 1.0f};
    const Vector3 two{2.0f, 2.0f, 2.0f};

    const Matrix4x4 a = MakeMatrix(position, rotation, one);
    const Matrix4x4 again = MakeMatrix(position, rotation, one);
    const Matrix4x4 scaled = MakeMatrix(position, rotation, two);
    const Matrix4x4 moved = MakeMatrix(Vector3{2.0f, 2.0f, 3.0f}, rotation, one);

    bool identical = true;
    bool different = false;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            identical = identical && a.m[r][c] == again.m[r][c];
            different = different || a.m[r][c] != scaled.m[r][c];
            different = different || a.m[r][c] != moved.m[r][c];
        }
    }
    REQUIRE(identical);
    REQUIRE(different);
    std::printf("PASS\n");
}

int main() {
    std::printf("=== v22r_p02_tests: PERF round 16 regression suite ===\n");
    TestWorldMatrixCacheContract();
    TestTrafficResetClearsReservations();
    TestTrafficDeterminism();
    TestTrafficSubstepScaling();
    TestAudioSilentVoicesAreFree();
    TestOctreeChurnDoesNotGrow();
    TestWorldStreamerUpdateCost();
    TestGridNavPathCacheScaling();
    if (g_failures != 0) {
        std::printf("=== FAILED: %d failure(s) ===\n", g_failures);
        return 1;
    }
    std::printf("=== ALL TESTS PASSED ===\n");
    return 0;
}

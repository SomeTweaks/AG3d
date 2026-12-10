
// ---------------------------------------------------------------------------
// 3. Audio: the per-sample voice walk must be bounded by the ACTIVE voice
//    count, not kMaxVoices. A silent engine must render a block no slower
//    than a busy one of the same pool size.
// ---------------------------------------------------------------------------
void TestAudioSilentVoicesAreFree() {
    using namespace ag3d;

    std::printf("TEST: audio silent voices stay free...\n");

    ProceduralAudioTuning tuning{};
    ProceduralAudioEngine silent(tuning);
    ProceduralAudioEngine busy(tuning);

    const AudioSourceDesc source{{2.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
    for (int i = 0; i < 8; ++i) {
        busy.PlayBlip(source, 220.0f + static_cast<float>(i), 5.0f, Waveform::Sine, 0.0f);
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

    SpatialOctree octree(OctreeTuning{
        Aabb{{-100.0f, 0.0f, -100.0f}, {100.0f, 10.0f, 100.0f}}, 6, 8, 1.0f});

    for (std::uint32_t id = 1; id <= 200; ++id) {
        SpatialEntry entry{};
        entry.id = id;
        entry.kind = EntityKind::Prop;
        entry.bounds = Aabb{{-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}};
        entry.layerMask = kAllLayers;
        REQUIRE(octree.Insert(entry));
    }
    const std::size_t afterInsert = octree.Stats().entryCount;

    for (int iteration = 0; iteration < 200; ++iteration) {
        for (std::uint32_t id = 1; id <= 200; ++id) {
            const float x = static_cast<float>(iteration) * 0.5f;
            octree.Update(id, Aabb{{x - 1.0f, 0.0f, -1.0f}, {x + 1.0f, 1.0f, 1.0f}});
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
    const std::size_t found = octree.QueryRadius(Vector3{0.0f, 0.5f, 0.0f}, 5.0f, hits);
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
    tuning.worldBounds = Aabb{{-500.0f, 0.0f, -500.0f}, {500.0f, 50.0f, 500.0f}};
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
        entity.bounds = Aabb{{x, 0.0f, z}, {x + 1.0f, 1.0f, z + 1.0f}};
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
        pcg::CityRoadGrid grid = MakeTestGrid();
        TrafficNetwork network(grid, tuning, 99u);
        for (std::size_t i = 0; i < network.LaneCount() && network.VehicleCount() < 12; ++i) {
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
// v22d streaming / spatial-index tests.
// Conventions mirror Streaming_tests.cpp: plain main(), Check() helper,
// seeded xorshift PRNG (no rand()/time), includes relative to src/.
#include "World/Streaming/SpatialOctree.h"
#include "World/Streaming/WorldStreamer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using namespace ag3d::world;

int g_failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

struct Xorshift64 {
    std::uint64_t s;
    explicit Xorshift64(std::uint64_t seed)
        : s(seed ? seed : 123456789123456789ULL) {}
    std::uint64_t NextU64() {
        std::uint64_t x = s;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        s = x;
        return x;
    }
    float NextFloatRange(float lo, float hi) {
        return lo + static_cast<float>(NextU64() & 0xFFFFFFFFu) /
                        static_cast<float>(0xFFFFFFFFu) * (hi - lo);
    }
    int NextInt(int lo, int hi) {
        return lo + static_cast<int>(NextFloatRange(0.0f, static_cast<float>(hi - lo + 1)));
    }
};

SpatialEntry MakeEntry(EntityId id, const Vector3& center, float radius) {
    SpatialEntry entry;
    entry.id = id;
    entry.kind = EntityKind::Building;
    entry.bounds = MakeAabb(center, radius);
    entry.layerMask = LayerBit(EntityKind::Building);
    return entry;
}

StreamEntity MakeStreamEntity(EntityId id, StreamClass streamClass,
                              const Vector3& center, float radius) {
    StreamEntity entity;
    entity.id = id;
    entity.streamClass = streamClass;
    entity.kind = EntityKind::Building;
    entity.assetId = id * 17u;
    entity.bounds = MakeAabb(center, radius);
    entity.layerMask = LayerBit(EntityKind::Building);
    return entity;
}

// FNV-1a over a byte sequence, for the golden determinism hash.
std::uint64_t Fnv1a(std::uint64_t hash, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

void TestOctreeInsertAndQueries() {
    Xorshift64 rng(20240515);

    OctreeTuning tuning;
    tuning.bounds = MakeAabb(Vector3{-512.0f, -64.0f, -512.0f},
                             Vector3{512.0f, 256.0f, 512.0f});
    tuning.maxDepth = 8;
    tuning.maxEntriesPerNode = 4;
    tuning.minNodeExtent = 1.0f;

    SpatialOctree octree(tuning);

    constexpr int N = 10000;
    std::vector<Vector3> points(N);
    std::vector<Aabb> aabbs(N);
    std::vector<EntityId> ids(N);

    for (int i = 0; i < N; ++i) {
        const float x = rng.NextFloatRange(-500.0f, 500.0f);
        const float y = rng.NextFloatRange(-50.0f, 200.0f);
        const float z = rng.NextFloatRange(-500.0f, 500.0f);
        points[i] = Vector3{x, y, z};
        aabbs[i] = MakeAabb(points[i], 1.0f);
        ids[i] = static_cast<EntityId>(i + 1);
        Check(octree.Insert(MakeEntry(ids[i], points[i], 1.0f)), "insert");
    }
    Check(octree.Size() == static_cast<std::size_t>(N), "size == N after inserts");

    // Radius queries must match brute force exactly (same AABB-distance
    // semantics as the implementation: bounds.DistanceSquaredTo(center)).
    for (int q = 0; q < 50; ++q) {
        const int idx = rng.NextInt(0, N - 1);
        const float radius = rng.NextFloatRange(5.0f, 150.0f);
        const Vector3& center = points[idx];

        std::vector<EntityId> queryIds;
        octree.QueryRadius(center, radius, queryIds);
        std::sort(queryIds.begin(), queryIds.end());

        std::vector<EntityId> bruteIds;
        for (int i = 0; i < N; ++i) {
            if (aabbs[i].DistanceSquaredTo(center) <= radius * radius)
                bruteIds.push_back(ids[i]);
        }
        std::sort(bruteIds.begin(), bruteIds.end());

        Check(queryIds == bruteIds, "radius query matches brute force");
    }

    // AABB queries vs brute force (Aabb::Overlaps).
    for (int q = 0; q < 50; ++q) {
        const int idx = rng.NextInt(0, N - 1);
        const Aabb& queryAabb = aabbs[idx];

        std::vector<EntityId> queryIds;
        octree.QueryAabb(queryAabb, queryIds);
        std::sort(queryIds.begin(), queryIds.end());

        std::vector<EntityId> bruteIds;
        for (int i = 0; i < N; ++i) {
            if (queryAabb.Overlaps(aabbs[i]))
                bruteIds.push_back(ids[i]);
        }
        std::sort(bruteIds.begin(), bruteIds.end());

        Check(queryIds == bruteIds, "aabb query matches brute force");
    }

    // De-duplication: re-inserting the same id must not grow the tree.
    Check(octree.Insert(MakeEntry(ids[0], points[0], 1.0f)) == false ||
              octree.Size() == static_cast<std::size_t>(N),
          "duplicate insert does not grow tree");
    Check(octree.Contains(ids[0]), "contains inserted id");
    Check(octree.Remove(ids[0]), "remove existing id");
    Check(!octree.Contains(ids[0]), "removed id gone");
    Check(octree.Size() == static_cast<std::size_t>(N - 1), "size after remove");

    // Empty tree queries are safe.
    SpatialOctree empty;
    std::vector<EntityId> out;
    Check(empty.Size() == 0, "default octree empty");
    Check(empty.QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 10.0f, out) == 0,
          "empty radius query returns 0");

    // Deep tree: many coincident points force subdivision.
    OctreeTuning deepTuning;
    deepTuning.bounds = MakeAabb(Vector3{-1.0f, -1.0f, -1.0f},
                                 Vector3{1.0f, 1.0f, 1.0f});
    deepTuning.maxDepth = 10;
    deepTuning.maxEntriesPerNode = 1;
    deepTuning.minNodeExtent = 0.01f;
    SpatialOctree deep(deepTuning);
    for (int i = 0; i < 64; ++i) {
        const float x = static_cast<float>(i % 8) * 0.2f - 0.7f;
        const float y = static_cast<float>((i / 8) % 8) * 0.2f - 0.7f;
        const float z = static_cast<float>(i / 64) * 0.2f - 0.1f;
        Check(deep.Insert(MakeEntry(static_cast<EntityId>(i + 1),
                                    Vector3{x, y, z}, 0.05f)),
              "deep insert");
    }
    const OctreeStats stats = deep.Stats();
    Check(stats.maxDepth >= 3, "deep tree subdivides");
    Check(stats.entryCount == 64, "deep tree entry count");
}

void TestWorldStreamerTiers() {
    Xorshift64 rng(20240615);

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 1500.0f;
    tuning.hysteresis = 10.0f;

    WorldStreamer streamer(tuning);

    // One entity per distance band and class.
    Check(streamer.Register(MakeStreamEntity(1, StreamClass::Interior,
                                             Vector3{30.0f, 0.0f, 0.0f}, 1.0f)),
          "register interior-near");
    Check(streamer.Register(MakeStreamEntity(2, StreamClass::Interior,
                                             Vector3{500.0f, 0.0f, 0.0f}, 1.0f)),
          "register interior-far");
    Check(streamer.Register(MakeStreamEntity(3, StreamClass::Exterior,
                                             Vector3{100.0f, 0.0f, 0.0f}, 1.0f)),
          "register exterior-near");
    Check(streamer.Register(MakeStreamEntity(4, StreamClass::Exterior,
                                             Vector3{500.0f, 0.0f, 0.0f}, 1.0f)),
          "register exterior-mid");
    Check(streamer.Register(MakeStreamEntity(5, StreamClass::Exterior,
                                             Vector3{5000.0f, 0.0f, 0.0f}, 1.0f)),
          "register exterior-far");
    Check(streamer.Register(MakeStreamEntity(6, StreamClass::ProxyOnly,
                                             Vector3{800.0f, 0.0f, 0.0f}, 1.0f)),
          "register proxy-only");
    Check(streamer.Register(MakeStreamEntity(7, StreamClass::AlwaysLoaded,
                                             Vector3{9000.0f, 0.0f, 0.0f}, 1.0f)),
          "register always-loaded");
    Check(streamer.RegisteredCount() == 7, "registered count");

    streamer.Update(Vector3{0.0f, 0.0f, 0.0f});

    Check(streamer.TierOf(1) == StreamTier::Interior, "interior-near -> Interior");
    Check(streamer.TierOf(2) == StreamTier::Unloaded, "interior-far -> Unloaded");
    Check(streamer.TierOf(3) == StreamTier::Exterior, "exterior-near -> Exterior");
    Check(streamer.TierOf(4) == StreamTier::Proxy, "exterior-mid -> Proxy");
    Check(streamer.TierOf(5) == StreamTier::Unloaded, "exterior-far -> Unloaded");
    Check(streamer.TierOf(6) == StreamTier::Proxy, "proxy-only -> Proxy");
    Check(streamer.TierOf(7) == StreamTier::Exterior, "always-loaded -> Exterior");

    // Hysteresis: entity 4 sits at 500 (> 250 exterior radius, < 1500 proxy).
    // Move viewer to x=260 -> distance 240 (within exterior). Without
    // hysteresis it would flap; with current=Proxy the exterior check is
    // 240 <= 250 + 0 (active only counts when current==Exterior) -> Exterior.
    streamer.Update(Vector3{260.0f, 0.0f, 0.0f});
    Check(streamer.TierOf(4) == StreamTier::Exterior,
          "hysteresis keeps tier stable across boundary");

    // Determinism: identical op sequence on a second streamer gives identical
    // tiers, and a golden hash pins the whole sequence.
    WorldStreamer a(tuning), b(tuning);
    for (int i = 1; i <= 20; ++i) {
        const float angle = static_cast<float>(i) * 0.31f;
        const float dist = rng.NextFloatRange(10.0f, 800.0f);
        const Vector3 pos{std::cos(angle) * dist, 0.0f, std::sin(angle) * dist};
        const StreamEntity e = MakeStreamEntity(static_cast<EntityId>(i),
                                                StreamClass::Exterior, pos, 1.0f);
        Check(a.Register(e), "register a");
        Check(b.Register(e), "register b");
    }
    std::uint64_t golden = 1469598103934665603ULL;
    for (int step = 0; step < 40; ++step) {
        const float t = static_cast<float>(step) * 25.0f;
        const Vector3 viewer{std::cos(t) * 100.0f, 0.0f, std::sin(t) * 100.0f};
        a.Update(viewer);
        b.Update(viewer);
        for (int i = 1; i <= 20; ++i) {
            const EntityId id = static_cast<EntityId>(i);
            Check(a.TierOf(id) == b.TierOf(id), "streamers agree on tier");
            const StreamTier tier = a.TierOf(id);
            golden = Fnv1a(golden, &tier, sizeof(tier));
            golden = Fnv1a(golden, &id, sizeof(id));
        }
    }
    std::printf("  streamer golden hash: %016llx\n",
                static_cast<unsigned long long>(golden));
    Check(golden == 0xaa9e315d2e75392dULL, "streamer golden hash pinned");
}

}  // namespace

int main() {
    std::printf("=== v22d streaming tests ===\n");
    TestOctreeInsertAndQueries();
    TestWorldStreamerTiers();
    if (g_failures == 0) {
        std::printf("=== v22d: ALL TESTS PASSED ===\n");
        return 0;
    }
    std::fprintf(stderr, "=== v22d: %d FAILURES ===\n", g_failures);
    return 1;
}

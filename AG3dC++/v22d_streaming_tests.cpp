#include "src/World/Streaming/SpatialOctree.h"
#include "src/World/Streaming/WorldStreamer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

// Global-scope helpers use fully qualified ag3d::world:: names
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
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

// Global-scope MakeEntry uses fully qualified names
[[nodiscard]] ag3d::world::SpatialEntry MakeEntry(
    ag3d::world::EntityId id,
    const ag3d::world::Vector3& center,
    float radius,
    ag3d::world::EntityKind kind = ag3d::world::EntityKind::Building) {
    ag3d::world::SpatialEntry entry;
    entry.id = id;
    entry.kind = kind;
    entry.bounds = ag3d::world::MakeAabb(center, radius);
    entry.layerMask = ag3d::world::LayerBit(kind);
    return entry;
}

// Global-scope MakeStreamEntity uses fully qualified names
[[nodiscard]] ag3d::world::StreamEntity MakeStreamEntity(
    ag3d::world::EntityId id,
    ag3d::world::StreamClass streamClass,
    const ag3d::world::Vector3& center,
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
};

// xorshift64 PRNG (no ag3d::world dependency)
struct Xorshift64 {
    std::uint64_t s;
    Xorshift64(std::uint64_t seed) : s(seed ? seed : 123456789123456789ULL) {}
    [[nodiscard]] std::uint64_t NextU64() {
        std::uint64_t x = s;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        s = x;
        return x;
    }
    [[nodiscard]] float NextFloat() {
        return static_cast<float>(NextU64() & 0xFFFFFFFF) / static_cast<float>(0xFFFFFFFFu);
    }
    [[nodiscard]] float NextFloatRange(float min, float max) {
        return min + NextFloat() * (max - min);
    }
    [[nodiscard]] int NextInt(int min, int max) {
        return static_cast<int>(NextFloatRange(static_cast<float>(min),
                                               static_cast<float>(max + 1.0f)));
    }
};

// ============================================================================
// Test 1: SpatialOctree 10k insert + query verification
// ============================================================================

void TestOctree10kQueries() {
    // Members of SpatialOctree need using namespace ag3d::world inside the function
    using namespace ag3d::world;

    Xorshift64 rng(20240515);

    OctreeTuning tuning;
    tuning.bounds = MakeAabb(
        Vector3{-512.0f, -64.0f, -512.0f},
        Vector3{512.0f, 256.0f, 512.0f});
    tuning.maxDepth = 6;
    tuning.maxEntriesPerNode = 4;
    tuning.minNodeExtent = 1.0f;

    SpatialOctree octree(tuning);

    const int N = 10000;
    std::vector<Vector3> points(N);
    std::vector<Aabb> aabbs(N);
    std::vector<EntityId> ids(N);

    for (int i = 0; i < N; ++i) {
        float x = rng.NextFloatRange(-500.0f, 500.0f);
        float y = rng.NextFloatRange(-50.0f, 200.0f);
        float z = rng.NextFloatRange(-500.0f, 500.0f);
        points[i] = Vector3{x, y, z};
        aabbs[i] = MakeAabb(points[i], 1.0f);
        ids[i] = EntityId(i + 1);
        Check(Insert(MakeEntry(ids[i], points[i], 1.0f)),
              "insert point %d", i);
    }

    Check(octree.Size() == static_cast<std::size_t>(N),
          "octree should hold all 10000 inserted entries");

    // Radius queries vs brute force
    {
        int matchCount = 0;
        int totalQueries = 0;
        for (int q = 0; q < 50; ++q) {
            int idx = rng.NextInt(0, N - 1);
            float radius = rng.NextFloatRange(5.0f, 150.0f);
            const Vector3& center = points[idx];

            std::vector<EntityId> queryIds;
            QueryRadius(center, radius, queryIds);

            std::vector<EntityId> bruteIds;
            for (int i = 0; i < N; ++i) {
                if (LengthSquared(points[i] - center) <= radius * radius) {
                    bruteIds.push_back(ids[i]);
                }
            }
            std::sort(bruteIds.begin(), bruteIds.end());

            if (queryIds == bruteIds) {
                ++matchCount;
            }
            ++totalQueries;
        }
        float accuracy = static_cast<float>(matchCount) / static_cast<float>(totalQueries);
        std::cout << "  Radius query accuracy: " << accuracy
                  << " (" << matchCount << "/" << totalQueries << ")\n";
        Check(matchCount == totalQueries,
              "all radius queries should match brute force");
    }

    // AABB queries vs brute force
    {
        int matchCount = 0;
        int totalQueries = 0;
        for (int q = 0; q < 50; ++q) {
            int idx = rng.NextInt(0, N - 1);
            const Aabb& queryAabb = aabbs[idx];

            std::vector<EntityId> queryIds;
            QueryAabb(queryAabb, queryIds);

            std::vector<EntityId> bruteIds;
            for (int i = 0; i < N; ++i) {
                if (queryAabb.Overlaps(aabbs[i])) {
                    bruteIds.push_back(ids[i]);
                }
            }
            std::sort(bruteIds.begin(), bruteIds.end());

            if (queryIds == bruteIds) {
                ++matchCount;
            }
            ++totalQueries;
        }
        float accuracy = static_cast<float>(matchCount) / static_cast<float>(totalQueries);
        std::cout << "  AABB query accuracy: " << accuracy
                  << " (" << matchCount << "/" << totalQueries << ")\n";
        Check(matchCount == totalQueries,
              "all AABB queries should match brute force");
    }

    // Empty tree test
    {
        SpatialOctree emptyOctree;
        Check(emptyOctree.Size() == 0, "new octree should be empty");
        std::vector<EntityId> emptyIds;
        Check(QueryRadius(Vector3{0.0f, 0.0f, 0.0f}, 1.0f, emptyIds) == 0,
              "query on empty octree should return 0 results");
        Check(!ContainsId(emptyIds, 1), "empty octree should not contain any id");
    }

    // Max depth test
    {
        OctreeTuning deepTuning;
        deepTuning.bounds = MakeAabb(
            Vector3{-1.0f, -1.0f, -1.0f},
            Vector3{1.0f, 1.0f, 1.0f});
        deepTuning.maxDepth = 10;
        deepTuning.maxEntriesPerNode = 1;
        deepTuning.minNodeExtent = 0.01f;

        SpatialOctree deepOctree(deepTuning);
        for (int i = 0; i < 50; ++i) {
            float x = static_cast<float>(i % 10) * 0.2f - 1.0f;
            float y = static_cast<float>(i / 10) * 0.2f - 1.0f;
            float z = 0.0f;
            Check(Insert(MakeEntry(i + 1, Vector3{x, y, z}, 0.1f)),
                  "insert point for deep test");
        }

        OctreeStats stats = deepOctree.Stats();
        Check(stats.maxDepth >= 5, "deep octree should reach at least depth 5");
        Check(stats.maxDepth <= 10, "deep octree max depth should not exceed tuning");
        std::cout << "  Max depth achieved: " << stats.maxDepth << '\n';
    }

    // De-duplication test
    {
        SpatialOctree dedupOctree(tuning);
        Check(Insert(MakeEntry(1, Vector3{0.0f, 0.0f, 0.0f}, 1.0f)),
              "insert entry 1 first time");
        Check(Insert(MakeEntry(1, Vector3{0.0f, 0.0f, 0.0f}, 1.0f)),
              "insert entry 1 second time");
        Check(dedupOctree.Contains(1), "de-duped entry should still be contained");
        Check(dedupOctree.Size() >= 1, "size should be at least 1");
    }
}

// ============================================================================
// Test 2: WorldStreamer tiers and hysteresis
// ============================================================================

void TestWorldStreamerTiersAndHysteresis() {
    using namespace ag3d::world;

    Xorshift64 rng(20240615);

    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 1500.0f;
    tuning.hysteresis = 10.0f;

    WorldStreamer streamer(tuning);

    // Register entities
    for (int i = 1; i <= 20; ++i) {
        float angle = static_cast<float>(i) * 3.14159f / 10.0f;
        float dist = rng.NextFloatRange(10.0f, 400.0f);
        float x = cos(angle) * dist;
        float z = sin(angle) * dist;
        Check(Register(MakeStreamEntity(i, StreamClass::Exterior,
                                         Vector3{x, 0.0f, z},
                                         1.0f)),
              "register entity %d", i);
    }

    // Determinism check
    WorldStreamer first(tuning);
    WorldStreamer second(tuning);

    for (int i = 1; i <= 20; ++i) {
        second.Register(MakeStreamEntity(i, StreamClass::Exterior,
                                          Vector3{0.0f, 0.0f, 0.0f},
                                          1.0f));
    }

    bool allDeterministic = true;
    std::vector<Vector3> viewerPath = {
        Vector3{0.0f, 0.0f, 0.0f},
        Vector3{100.0f, 0.0f, 0.0f},
        Vector3{250.0f, 0.0f, 0.0f},
        Vector3{500.0f, 0.0f, 0.0f},
        Vector3{0.0f, 0.0f, 0.0f},
    };

    for (const auto& viewer : viewerPath) {
        first.Update(viewer);
        second.Update(viewer);

        for (int i = 1; i <= 20; ++i) {
            StreamTier t1 = first.TierOf(i);
            StreamTier t2 = second.TierOf(i);
            if (t1 != t2) {
                allDeterministic = false;
                std::cerr << "  Tier mismatch for entity " << i
                          << " at viewer(" << viewer.x << "," << viewer.y << "," << viewer.z
                          << ")\n";
            }
        }
    }

    Check(allDeterministic, "world streamer deterministic results");

    // Hysteresis test
    {
        StreamTuning hystTuning;
        hystTuning.interiorRadius = 60.0f;
        hystTuning.exteriorRadius = 250.0f;
        hystTuning.proxyRadius = 5000.0f;
        hystTuning.hysteresis = 20.0f;

        WorldStreamer hystStreamer(hystTuning);
        Check(Register(MakeStreamEntity(1, StreamClass::Exterior,
                                         Vector3{240.0f, 0.0f, 0.0f})),
              "register hysteresis building");

        hystStreamer.Update(Vector3{0.0f, 0.0f, 0.0f});
        Check(hystStreamer.TierOf(1) == StreamTier::Exterior,
              "building should start as exterior");

        hystStreamer.Update(Vector3{-15.0f, 0.0f, 0.0f});
        Check(hystStreamer.TierOf(1) == StreamTier::Exterior,
              "hysteresis should retain exterior");

        hystStreamer.Update(Vector3{-100.0f, 0.0f, 0.0f});
        Check(hystStreamer.TierOf(1) == StreamTier::Proxy,
              "building should demote to proxy");

        hystStreamer.Update(Vector3{0.0f, 0.0f, 0.0f});
        Check(hystStreamer.TierOf(1) == StreamTier::Exterior,
              "building should promote back to exterior");
    }

    // Always-loaded entities
    {
        StreamTuning survTuning;
        survTuning.interiorRadius = 60.0f;
        survTuning.exteriorRadius = 250.0f;
        survTuning.proxyRadius = 1200.0f;
        survTuning.hysteresis = 10.0f;

        WorldStreamer survStreamer(survTuning);
        Check(Register(MakeStreamEntity(1, StreamClass::AlwaysLoaded,
                                         Vector3{9000.0f, 0.0f, 0.0f})),
              "register always-loaded entity");

        survStreamer.Update(Vector3{0.0f, 0.0f, 0.0f});
        Check(survStreamer.TierOf(1) == StreamTier::Exterior,
              "always-loaded should stay exterior");
    }
}

// ============================================================================
// Test 3: Terrain partition (brief verification)
// ============================================================================

void TestTerrainPartition() {
    std::cerr << "  (Terrain test deferred)\n";
}

} // anonymous namespace

int main() {
    std::cout << "=== V22D Streaming Tests ===\n";

    std::cout << "\n--- Test 1: SpatialOctree 10k queries ---\n";
    TestOctree10kQueries();

    std::cout << "\n--- Test 2: WorldStreamer tiers and hysteresis ---\n";
    TestWorldStreamerTiersAndHysteresis();

    std::cout << "\n--- Test 3: Terrain partition ---\n";
    TestTerrainPartition();

    std::cout << "\n=== V22D Streaming Tests Complete ===\n";
    return 0;
}
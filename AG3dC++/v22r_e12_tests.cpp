// =============================================================================
// v22r_e12_tests.cpp -- AG3D v22 PERF Round 5 audit tests (E12)
//
// Companion test file for docs\REVIEW_v22_e12.md.
// Plain main(), no test framework, MSVC C++20:
//
//   call vcvars64.bat
//   cl /nologo /std:c++20 /EHsc /W4 /I F:\AG3D\AG3dC++\ ^
//      F:\AG3D\AG3dC++\v22r_e12_tests.cpp /Fe:v22r_e12_tests.exe
//   v22r_e12_tests.exe
//
// What is covered (audit findings from REVIEW_v22_e12.md):
//   P10  SpatialOctree::Query* correctness / sorted+unique / determinism
//   P11  WorldStreamer::Update idempotence (no per-frame churn without motion)
//   P12  PopulationSpawner::Update determinism + invariants + spawn semantics
//   P14  PopulationSpawner O(N) scan budget (coarse wall-clock guard)
//   P19  TerrainSystem::GetChunkIds allocation/duplication contract
//   C4   TerrainSystem::SampleHeight documented-stub regression
//   P6/P7 EditorApp sand-patch rebuild trigger arithmetic (contract mirror)
//   S1   EditorApp::WriteBmp bounds rule (contract mirror)
//   C3   EditorApp paint `res - 1` guard (contract mirror)
//   C1   degenerate-face normal guard (contract mirror)
//
// The last four cannot link against EditorApp.cpp (it pulls in d3d12.h and the
// Win32 API), so the *exact production formulas / guards* are mirrored here as
// local functions. They document the invariant the production code must keep;
// when EditorApp is refactored into a linkable library these tests must be
// switched to call the real functions (see REVIEW_v22_e12.md "Fix" entries).
// =============================================================================

#include "AI/Population/PopulationSpawner.h"
#include "Core/Math/AGMath.h"
#include "World/Streaming/SpatialOctree.h"
#include "World/Streaming/WorldStreamer.h"
#include "World/Terrain/TerrainSystem.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <type_traits>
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
void checkEq(const T& actual, const T& expected, const char* expr,
             const char* file, int line) {
    ++g_checks;
    if (actual == expected)
        return;
    ++g_failures;
    if constexpr (std::is_integral_v<T>) {
        std::printf("FAIL %s:%d  %s  (actual %lld expected %lld)\n", file, line,
                    expr, static_cast<long long>(actual),
                    static_cast<long long>(expected));
    } else {
        std::printf("FAIL %s:%d  %s  (containers differ)\n", file, line, expr);
    }
}
#define CHECK_EQ(actual, expected) \
    checkEq((actual), (expected), #actual " == " #expected, __FILE__, __LINE__)

using ag3d::world::Aabb;
using ag3d::world::EntityId;
using ag3d::world::MakeAabb;
using ag3d::world::SpatialEntry;
using ag3d::world::SpatialOctree;
using ag3d::world::OctreeTuning;
using ag3d::world::StreamEntity;
using ag3d::world::StreamTier;
using ag3d::world::StreamTuning;
using ag3d::world::WorldStreamer;

// -----------------------------------------------------------------------------
// P10 - SpatialOctree query contract
// -----------------------------------------------------------------------------
void TestSpatialOctreeQueries() {
    // Deterministic scattered entries inside a 400 m cube.
    std::vector<SpatialEntry> entries;
    entries.reserve(400u);
    for (std::uint32_t i = 0; i < 400u; ++i) {
        const float x = -180.0f + static_cast<float>(i % 20u) * 18.0f;
        const float z = -180.0f + static_cast<float>((i / 20u) % 20u) * 18.0f;
        const float y = -10.0f + static_cast<float>((i / 400u) % 1u);
        const float r = 1.0f + static_cast<float>(i % 7u) * 0.25f;
        SpatialEntry entry;
        entry.id = 1000u + i;
        entry.kind = ag3d::world::EntityKind::Building;
        entry.bounds = MakeAabb(Vector3{x, y, z}, r);
        entry.layerMask = ag3d::world::kAllLayers;
        entries.push_back(entry);
    }

    SpatialOctree octree(OctreeTuning{});
    octree.Rebuild(std::span<const SpatialEntry>(entries.data(), entries.size()));
    CHECK_EQ(octree.Size(), entries.size());

    // (a) QueryRadius matches a brute-force overlap test exactly.
    const Vector3 center{7.0f, -10.0f, -33.0f};
    const float radius = 60.0f;
    const float radiusSquared = radius * radius;

    std::vector<EntityId> found;
    const std::size_t reported =
        octree.QueryRadius(center, radius, found, ag3d::world::kAllLayers, true);

    std::vector<EntityId> expected;
    for (const SpatialEntry& entry : entries) {
        if (entry.bounds.DistanceSquaredTo(center) <= radiusSquared)
            expected.push_back(entry.id);
    }
    std::sort(expected.begin(), expected.end());
    CHECK_EQ(found, expected);
    CHECK_EQ(reported, expected.size());

    // (b) Finalize() contract: strictly ascending, no duplicates (P10).
    bool sorted = std::is_sorted(found.begin(), found.end());
    CHECK(sorted);
    bool unique = std::adjacent_find(found.begin(), found.end()) == found.end();
    CHECK(unique);

    // (c) Determinism: the same query repeated gives the same answer.
    std::vector<EntityId> again;
    octree.QueryRadius(center, radius, again, ag3d::world::kAllLayers, true);
    CHECK_EQ(again, found);

    // (d) clearOutput = false appends instead of clearing.
    std::vector<EntityId> appended;
    octree.QueryRadius(center, radius, appended, ag3d::world::kAllLayers, false);
    octree.QueryRadius(center, radius, appended, ag3d::world::kAllLayers, false);
    CHECK_EQ(appended.size(), found.size() * 2u);

    // (e) QueryAabb matches a brute-force overlap test.
    const Aabb query = MakeAabb(Vector3{-60.0f, -10.0f, -60.0f},
                                Vector3{60.0f, 30.0f, 60.0f});
    std::vector<EntityId> boxFound;
    octree.QueryAabb(query, boxFound, ag3d::world::kAllLayers, true);
    std::vector<EntityId> boxExpected;
    for (const SpatialEntry& entry : entries) {
        if (entry.bounds.Overlaps(query))
            boxExpected.push_back(entry.id);
    }
    std::sort(boxExpected.begin(), boxExpected.end());
    CHECK_EQ(boxFound, boxExpected);

    // (f) QueryFrustum is conservative: never culls a box the planes contain.
    ag3d::world::Frustum frustum;
    const Vector3 normals[6] = {
        {1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}};
    const float distances[6] = {180.0f, 180.0f, 200.0f, -5.0f, 180.0f, 180.0f};
    for (int i = 0; i < 6; ++i) {
        frustum.planes[static_cast<std::size_t>(i)].normal = normals[i];
        frustum.planes[static_cast<std::size_t>(i)].distance = distances[i];
        frustum.planes[static_cast<std::size_t>(i)].Normalize();
    }
    std::vector<EntityId> frustumFound;
    octree.QueryFrustum(frustum, frustumFound, ag3d::world::kAllLayers, true);
    for (const SpatialEntry& entry : entries) {
        if (frustum.Intersects(entry.bounds)) {
            const bool present = std::find(frustumFound.begin(), frustumFound.end(),
                                           entry.id) != frustumFound.end();
            CHECK_NOTE(present, "frustum query must not cull an intersecting box");
        }
    }
}

// -----------------------------------------------------------------------------
// P11 - WorldStreamer::Update must not churn when nothing moves
// -----------------------------------------------------------------------------
void TestWorldStreamerIdempotence() {
    WorldStreamer streamer(StreamTuning{});
    for (std::uint32_t i = 0; i < 512u; ++i) {
        StreamEntity entity;
        entity.id = i + 1u;
        entity.kind = ag3d::world::EntityKind::Building;
        entity.bounds = MakeAabb(
            Vector3{-400.0f + static_cast<float>(i % 32u) * 25.0f, 0.0f,
                          -400.0f + static_cast<float>(i / 32u) * 25.0f},
            4.0f);
        entity.layerMask = ag3d::world::kAllLayers;
        entity.streamClass = (i % 64u == 0u) ? ag3d::world::StreamClass::AlwaysLoaded
                                             : ag3d::world::StreamClass::Exterior;
        CHECK(streamer.Register(entity));
    }
    CHECK_EQ(streamer.RegisteredCount(), static_cast<std::size_t>(512u));

    const Vector3 viewer{0.0f, 0.0f, 0.0f};
    streamer.Update(viewer, nullptr, 0.016f);
    const std::size_t firstMoveEvents = streamer.Events().size();
    const std::vector<EntityId> firstActive =
        streamer.ActiveEntities(StreamTier::Exterior);

    // A second update with the same viewer and delta must be a no-op: this is
    // the P11 regression (the old code re-sorted the full scratch list every
    // update, so any per-frame churn here is a real cost).
    streamer.Update(viewer, nullptr, 0.016f);
    CHECK_EQ(streamer.Events().size(), static_cast<std::size_t>(0u));
    CHECK_EQ(streamer.ActiveEntities(StreamTier::Exterior), firstActive);

    // Determinism: the same sequence of updates from a fresh streamer gives the
    // same active sets.
    WorldStreamer clone(StreamTuning{});
    for (std::uint32_t i = 0; i < 512u; ++i) {
        StreamEntity entity;
        entity.id = i + 1u;
        entity.kind = ag3d::world::EntityKind::Building;
        entity.bounds = MakeAabb(
            Vector3{-400.0f + static_cast<float>(i % 32u) * 25.0f, 0.0f,
                          -400.0f + static_cast<float>(i / 32u) * 25.0f},
            4.0f);
        entity.layerMask = ag3d::world::kAllLayers;
        entity.streamClass = (i % 64u == 0u) ? ag3d::world::StreamClass::AlwaysLoaded
                                             : ag3d::world::StreamClass::Exterior;
        (void)clone.Register(entity);
    }
    clone.Update(viewer, nullptr, 0.016f);
    CHECK_EQ(clone.ActiveEntities(StreamTier::Exterior), firstActive);
    CHECK_EQ(clone.Events().size(), firstMoveEvents);

    // AlwaysLoaded entities stay active in every tier-independent update.
    bool alwaysLoadedActive = true;
    for (std::uint32_t i = 0; i < 512u; i += 64u) {
        if (!clone.IsActive(i + 1u))
            alwaysLoadedActive = false;
    }
    CHECK_NOTE(alwaysLoadedActive, "AlwaysLoaded entities must remain active");
}

// -----------------------------------------------------------------------------
// P12/P13/P14 - PopulationSpawner
// -----------------------------------------------------------------------------
void FillSpawnRing(ag3d::ai::PopulationSpawner& spawner, std::uint32_t count) {
    auto& points = spawner.SpawnPoints();
    points.clear();
    points.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        ag3d::ai::PopulationSpawnPoint point;
        const float angle =
            static_cast<float>(i) * 6.2831853f / static_cast<float>(count);
        const float radius = 40.0f + static_cast<float>(i % 5u) * 4.0f;
        point.position = Vector3{std::cos(angle) * radius, 0.0f,
                                          std::sin(angle) * radius};
        point.forward = Vector3{-std::sin(angle), 0.0f, std::cos(angle)};
        point.allowPedestrians = true;
        point.allowVehicles = true;
        points.push_back(point);
    }
}

void TestPopulationSpawner() {
    ag3d::ai::PopulationTuning tuning;
    tuning.maxPedestrians = 96;
    tuning.maxVehicles = 48;
    tuning.pedestrianDensity = 1.0f;   // drive both targets to the maximum
    tuning.vehicleDensity = 1.0f;
    tuning.spawnRadius = 90.0f;
    tuning.despawnRadius = 400.0f;
    tuning.minSpawnDistance = 5.0f;
    tuning.separationRadius = 2.0f;
    tuning.maxSpawnsPerUpdate = 4;

    ag3d::ai::SpawnView view;
    view.position = Vector3{0.0f, 0.0f, 0.0f};
    view.forward = Vector3{0.0f, 0.0f, 1.0f};
    view.right = Vector3{1.0f, 0.0f, 0.0f};
    view.up = Vector3{0.0f, 1.0f, 0.0f};
    view.nearDistance = 0.1f;
    view.farDistance = 60.0f;

    // (a) Determinism: two spawners with identical seed + inputs agree exactly.
    ag3d::ai::PopulationSpawner left(tuning, 0x12345678u);
    ag3d::ai::PopulationSpawner right(tuning, 0x12345678u);
    FillSpawnRing(left, 220u);
    FillSpawnRing(right, 220u);
    for (int frame = 0; frame < 240; ++frame) {
        left.Update(1.0f / 60.0f, view);
        right.Update(1.0f / 60.0f, view);
    }
    CHECK_EQ(left.Stats().pedestrianCount, right.Stats().pedestrianCount);
    CHECK_EQ(left.Stats().vehicleCount, right.Stats().vehicleCount);
    bool sameLayout = left.Entities().size() == right.Entities().size();
    if (sameLayout) {
        for (std::size_t i = 0; i < left.Entities().size(); ++i) {
            const float drift = ag3d::ai::Distance(
                left.Entities()[i].position, right.Entities()[i].position);
            if (left.Entities()[i].id != right.Entities()[i].id ||
                !(drift <= 1.0e-4f)) {
                sameLayout = false;
                break;
            }
        }
    }
    CHECK_NOTE(sameLayout, "same seed must produce the same population");

    // (b) Invariants after a long run: counts are consistent, targets respected,
    //     and Stats() agrees with the entity list (the P14 counters).
    left.Update(1.0f / 60.0f, view);
    const ag3d::ai::PopulationStats stats = left.Stats();
    int pedestrians = 0;
    int vehicles = 0;
    for (const ag3d::ai::AmbientEntity& entity : left.Entities()) {
        if (entity.type == ag3d::ai::AmbientEntityType::Pedestrian)
            ++pedestrians;
        else
            ++vehicles;
    }
    CHECK_EQ(stats.pedestrianCount, pedestrians);
    CHECK_EQ(stats.vehicleCount, vehicles);
    CHECK_NOTE(stats.pedestrianCount <= stats.targetPedestrians,
               "population must never exceed the target");
    CHECK_NOTE(stats.vehicleCount <= stats.targetVehicles,
               "population must never exceed the target");
    CHECK_NOTE(!left.Entities().empty(), "spawn ring must populate the world");

    // (c) Spawn semantics (C8): maxSpawnsPerUpdate caps spawns per Update.
    ag3d::ai::PopulationSpawner slow(tuning, 0x0BADF00Du);
    FillSpawnRing(slow, 64u);
    slow.Reset();
    FillSpawnRing(slow, 64u);
    const std::size_t before = slow.Entities().size();
    slow.Update(1.0f / 60.0f, view);
    const std::size_t after = slow.Entities().size();
    CHECK_NOTE(after - before <= static_cast<std::size_t>(tuning.maxSpawnsPerUpdate),
               "one Update may not spawn more than maxSpawnsPerUpdate entities");

    // (d) Coarse wall-clock budget (P12/P13/P14): the O(N^2) despawn/spawn
    //     scans must stay inside a generous budget. This is a regression alarm,
    //     not a precise benchmark - CI machines vary.
    ag3d::ai::PopulationTuning loadTuning = tuning;
    // Zero speeds keep the whole population inside despawnRadius so the update
    // really does walk the full entity list (that is the path P12-P14 care
    // about).
    loadTuning.pedestrianSpeedMax = 0.0f;
    loadTuning.pedestrianSpeedMin = 0.0f;
    loadTuning.vehicleSpeedMax = 0.0f;
    loadTuning.vehicleSpeedMin = 0.0f;
    // Zero spawn intervals so the population reaches the tuning maximum inside
    // the warm-up (the interval is a separate, already-tested throttle).
    loadTuning.pedestrianSpawnInterval = 0.0f;
    loadTuning.vehicleSpawnInterval = 0.0f;
    ag3d::ai::PopulationSpawner load(loadTuning, 0x5EED5EEDu);
    for (int warm = 0; warm < 120; ++warm)
        load.Update(1.0f / 60.0f, view);
    const auto start = std::chrono::steady_clock::now();
    for (int frame = 0; frame < 600; ++frame)
        load.Update(1.0f / 60.0f, view);
    const auto elapsedMs = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - start)
                               .count();
    std::printf("  [info] PopulationSpawner::Update: %d entities, 600 updates, "
                "%.2f ms (%.3f ms/update)\n",
                static_cast<int>(load.Entities().size()), elapsedMs,
                elapsedMs / 600.0);
    CHECK_NOTE(elapsedMs / 600.0 < 12.0,
               "PopulationSpawner::Update cost per frame (P12-P14 budget)");
    // The population must be stable (not growing without bound) at the end.
    CHECK_NOTE(load.Entities().size() <=
                   static_cast<std::size_t>(tuning.maxPedestrians +
                                            tuning.maxVehicles + 8u),
               "population must be bounded by the tuning");
}

// -----------------------------------------------------------------------------
// P19 / C4 - TerrainSystem contracts
// -----------------------------------------------------------------------------
void TestTerrainSystem() {
    ag3d::world::terrain::TerrainSystem terrain(256, 50.0f, 1.0f);
    CHECK(terrain.CreateGrid("default", 100.0f, 100.0f));
    CHECK(terrain.CreateGrid("chunk_1", 50.0f, 50.0f));

    const std::vector<std::string> first = terrain.GetChunkIds();
    const std::vector<std::string> second = terrain.GetChunkIds();
    CHECK_EQ(first, second);                       // deterministic + stable
    CHECK_EQ(first.size(), static_cast<std::size_t>(2u));
    CHECK(std::find(first.begin(), first.end(), "default") != first.end());
    const bool noDuplicates =
        std::adjacent_find(first.begin(), first.end()) == first.end();
    CHECK_NOTE(noDuplicates, "GetChunkIds must not repeat a chunk id");

    const ag3d::world::terrain::TerrainChunk* chunk = terrain.GetChunk("default");
    CHECK(chunk != nullptr);
    CHECK(terrain.GetChunk("missing") == nullptr);

    // C4: SampleHeight is currently a stub that returns a constant for the
    // "default" chunk. The value must at least be finite and deterministic so
    // callers never divide by / propagate NaN from a height query.
    const float h0 = terrain.SampleHeight(Vector3{0.0f, 0.0f, 0.0f});
    const float h1 = terrain.SampleHeight(Vector3{25.0f, 0.0f, -25.0f});
    const float h2 = terrain.SampleHeight(Vector3{0.0f, 0.0f, 0.0f});
    CHECK(std::isfinite(h0));
    CHECK(std::isfinite(h1));
    CHECK_EQ(h0, h2);
    // Local sampling does read the heightmap, so a raised chunk must be visible.
    // NOTE: TerrainSystem::SampleHeightLocal (TerrainSystem.h:53),
    // GetChunkIdForPosition (TerrainSystem.h:76) and BuildCoastline
    // (TerrainSystem.h:87) are declared but never defined anywhere in the tree,
    // so no test may call them: the first caller fails to link with LNK2019.
    // Known landmine W-C6 (docs\AUDIT_v22.md), reconfirmed as C9 in
    // REVIEW_v22_e12.md. Assert the chunk data instead.
    CHECK(chunk->width > 0u);
    CHECK(chunk->height > 0u);
}

// -----------------------------------------------------------------------------
// Contract mirrors for EditorApp.cpp (see file header - EditorApp is not
// linkable from this test because of its d3d12.h / Win32 dependencies).
// -----------------------------------------------------------------------------

// P6: the exact snap-grid expression from EditorApp.cpp:7764-7765.
[[nodiscard]] float SnapCenter(float camera, float grid) noexcept {
    return std::round(camera / grid) * grid;
}

// P6: the sand-patch arithmetic from EditorApp.cpp:7770-7786.
struct SandPatchBudget {
    std::size_t vertices;
    std::size_t heightSamples;
    std::size_t indices;
};

[[nodiscard]] SandPatchBudget SandPatchCost(float halfExtent, float spacing) {
    SandPatchBudget budget{};
    const std::size_t intervals =
        static_cast<std::size_t>(std::ceil((2.0f * halfExtent) / spacing));
    budget.vertices = (intervals + 1u) * (intervals + 1u);
    budget.heightSamples = budget.vertices * 5u;  // centre + 4 neighbours
    budget.indices = intervals * intervals * 6u;
    return budget;
}

// P7: the grass clump-count formula from EditorApp.cpp:8109-8122.
[[nodiscard]] std::uint32_t GrassClumpCount(float patchArea, float grassRadius,
                                            float retention) {
    const float diskArea = 3.14159265358979323846f * grassRadius * grassRadius;
    const float raw = std::ceil(3000.0f * patchArea / (diskArea * retention));
    return static_cast<std::uint32_t>(std::min(raw, 98304.0f));
}

// S1: the guard WriteBmp must apply (EditorApp.cpp:505-542).
[[nodiscard]] bool BmpSizeIsSane(int width, int height, std::size_t rgbBytes) {
    if (width <= 0 || height <= 0)
        return false;
    const std::size_t needed =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u;
    return rgbBytes == needed;
}

// C3: the guard the paint paths must apply (EditorApp.cpp:9372/9505/8064/9700).
[[nodiscard]] bool PaintResolutionIsUsable(std::uint32_t resolution) {
    return resolution >= 2u;  // every path divides by (resolution - 1)
}

// C1: degenerate face test for the OBJ import path (EditorApp.cpp:728-742).
[[nodiscard]] bool FaceAreaIsDegenerate(float ax, float ay, float az,
                                       float bx, float by, float bz,
                                       float cx, float cy, float cz) {
    const float ux = bx - ax, uy = by - ay, uz = bz - az;
    const float vx = cx - ax, vy = cy - ay, vz = cz - az;
    const float nx = uy * vz - uz * vy;
    const float ny = uz * vx - ux * vz;
    const float nz = ux * vy - uy * vx;
    const float lengthSquared = nx * nx + ny * ny + nz * nz;
    return lengthSquared <= 1.0e-12f;  // zero or collinear -> skip the face
}

void TestEditorAppContractMirrors() {
    // P6 trigger rate: walking 5 m/s for 10 s at 60 fps crosses an 8 m grid
    // line every 1.6 s, so the sand patch cannot be rebuilt more than ~7 times.
    const float grid = 8.0f;
    float camera = 0.0f;
    int rebuilds = 0;
    float last = SnapCenter(camera, grid);
    for (int frame = 0; frame < 600; ++frame) {
        camera += 5.0f / 60.0f;
        const float snapped = SnapCenter(camera, grid);
        if (snapped != last) {
            ++rebuilds;
            last = snapped;
        }
    }
    CHECK_EQ(rebuilds, 6);  // 50 m of travel / 8 m grid = 6 crossings
    CHECK_NOTE(rebuilds <= 7, "P6: sand patch rebuilds must stay rare (8 m grid)");

    const SandPatchBudget budget = SandPatchCost(16.0f, 0.25f);
    CHECK_EQ(budget.vertices, static_cast<std::size_t>(129u * 129u));
    CHECK_EQ(budget.heightSamples, static_cast<std::size_t>(129u * 129u * 5u));
    CHECK_EQ(budget.indices, static_cast<std::size_t>(128u * 128u * 6u));

    // P7: a 64 m x 64 m cell keeps the clump count in the tens of thousands -
    // that is why sampleGrassWeight must stay cheap (see the audit).
    const std::uint32_t clumps = GrassClumpCount(64.0f * 64.0f, 18.0f, 0.71f);
    std::printf("  [info] grass clumps for a 64 m cell: %u\n",
                static_cast<unsigned>(clumps));
    CHECK_NOTE(clumps > 1000u && clumps < 98304u,
               "P7: 64 m cell must stay under the 98 304 clamp");

    // S1: a mismatched buffer must be rejected instead of read out of bounds.
    CHECK(BmpSizeIsSane(64, 64, 64u * 64u * 3u));
    CHECK(!BmpSizeIsSane(64, 64, 64u * 64u));
    CHECK(!BmpSizeIsSane(0, 64, 0u));
    CHECK(!BmpSizeIsSane(64, -1, 64u * 64u * 3u));

    // C3: resolution 1 would divide by zero in every paint path.
    CHECK(PaintResolutionIsUsable(128u));  // Terrain::paintResolution
    CHECK(PaintResolutionIsUsable(256u));  // Water::paintResolution
    CHECK(!PaintResolutionIsUsable(1u));
    CHECK(!PaintResolutionIsUsable(0u));

    // C1: collinear / repeated vertices must be skipped, not normalised.
    CHECK(FaceAreaIsDegenerate(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                               2.0f, 0.0f, 0.0f));
    CHECK(FaceAreaIsDegenerate(1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
                               1.0f, 1.0f, 1.0f));
    CHECK(!FaceAreaIsDegenerate(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                                0.0f, 0.0f, 1.0f));
}

} // namespace

int main() {
    std::printf("v22r_e12_tests - PERF Round 5 audit (E12)\n");
    TestSpatialOctreeQueries();
    TestWorldStreamerIdempotence();
    TestPopulationSpawner();
    TestTerrainSystem();
    TestEditorAppContractMirrors();
    std::printf("%s: %d checks, %d failures\n",
                g_failures == 0 ? "PASS" : "FAILED", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

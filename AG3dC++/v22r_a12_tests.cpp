// ============================================================================
//  v22r_a12_tests.cpp
//  AG3D - v22 audit slice A12 ("every 14th src file from index 11"):
//    11  src/Characters/ReHuman/ReHumanCharacter.cpp
//    25  src/Core/Spline/SpatialSpline.cpp
//    39  src/Gameplay/Weapons/v22/BallisticsV22.cpp
//    53  src/Physics/Vehicles/VehicleDamage.cpp
//    67  src/World/Terrain/TerrainSystem.cpp
//    81  src/Characters/ReHuman/ReHumanCharacter.h
//    95  src/Core/RockstarCamera/RockstarCamera.h
//   109  src/Gameplay/v22/PickupSpawner.h
//   123  src/PCG/v22c/PropLibrary.h
//   137  src/World/Map/InteractiveWorldMap.h
//   151  src/Shaders/ProceduralWater.hlsl
//   165  src/Shaders/v22/test_struct.hlsl
//
//  This translation unit locks in the *correct* behaviour of the slice pieces
//  that are header-only or dependency-free at run time. It deliberately does
//  NOT assert the known-defective behaviour found by the audit (see
//  docs/REVIEW_v22_a12.md): the spatial-spline control-point jump, the
//  RockstarCamera undefined API, the terrain brush NaN, the terrain
//  FlattenRoad parameterisation, the world-map unbounded count allocation,
//  and the ballistics tracer damage carry-over. Those are reported, not
//  enshrined in tests.
//
//  Build (from F:\AG3D\AG3dC++, MSVC 2022 x64):
//    cl /nologo /std:c++20 /EHsc /I src /I . /Fe:v22r_a12_tests.exe ^
//       v22r_a12_tests.cpp src\Core\Spline\SpatialSpline.cpp ^
//       src\Gameplay\Weapons\v22\BallisticsV22.cpp ^
//       src\Gameplay\v22\PickupSpawner.cpp ^
//       src\PCG\v22c\PropLibrary.cpp ^
//       src\World\Map\InteractiveWorldMap.cpp ^
//       src\World\Terrain\TerrainSystem.cpp
// ============================================================================

#include "src/Core/Math/EngineTypes.h"
#include "src/Core/Spline/SpatialSpline.h"
#include "src/Gameplay/Weapons/v22/BallisticsV22.h"
#include "src/Gameplay/v22/PickupSpawner.h"
#include "src/PCG/v22c/PropLibrary.h"
#include "src/World/Map/InteractiveWorldMap.h"
#include "src/World/Terrain/TerrainSystem.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool Near2(const Vector3& lhs, const Vector3& rhs,
                         float epsilon = 1.0e-4f) {
    return Near(lhs.x, rhs.x, epsilon) && Near(lhs.y, rhs.y, epsilon) &&
           Near(lhs.z, rhs.z, epsilon);
}

// ---------------------------------------------------------------------------
// SpatialSpline - control-point traversal and event ordering
// ---------------------------------------------------------------------------
void TestSpatialSplinePassesThroughControlPoints() {
    using namespace ag3d::spline;
    const std::vector<Vector3> points = {
        {0, 0, 0}, {10, 0, 0}, {20, 0, 10}, {30, 0, 10}};
    SpatialSpline spline(points);

    // The spline must interpolate every control point.
    for (std::size_t i = 0; i < points.size(); ++i) {
        const float t = static_cast<float>(i) /
                        static_cast<float>(points.size() - 1);
        Check(Near2(spline.Evaluate(t), points[i]),
              "SpatialSpline::Evaluate must pass through every control point");
    }

    // Endpoints are exact.
    Check(Near2(spline.Evaluate(0.0f), points.front()),
          "SpatialSpline::Evaluate(0) must be the first control point");
    Check(Near2(spline.Evaluate(1.0f), points.back()),
          "SpatialSpline::Evaluate(1) must be the last control point");

    // Out-of-range t is clamped, not extrapolated.
    Check(Near2(spline.Evaluate(-5.0f), spline.Evaluate(0.0f)),
          "SpatialSpline::Evaluate must clamp t below zero");
    Check(Near2(spline.Evaluate(5.0f), spline.Evaluate(1.0f)),
          "SpatialSpline::Evaluate must clamp t above one");

    // No positional jump anywhere along the curve.
    float maxJump = 0.0f;
    Vector3 previous = spline.Evaluate(0.0f);
    constexpr int kSamples = 20000;
    for (int i = 1; i <= kSamples; ++i) {
        const float t = static_cast<float>(i) / kSamples;
        const Vector3 current = spline.Evaluate(t);
        const float dx = current.x - previous.x;
        const float dz = current.z - previous.z;
        maxJump = std::max(maxJump, std::sqrt(dx * dx + dz * dz));
        previous = current;
    }
    Check(maxJump < 0.01f,
          "SpatialSpline must be continuous (no positional jump between samples)");
}

void TestSpatialSplineEventsAreOrdered() {
    using namespace ag3d::spline;
    SpatialSpline spline(std::vector<Vector3>{{0, 0, 0}, {10, 0, 0}});
    spline.AddEvent(0.75f, SplineEvent::Type::SpawnNPC);
    spline.AddEvent(0.25f, SplineEvent::Type::Explosion);
    const std::vector<SplineEvent> events = spline.Events();
    Check(events.size() == 2, "SpatialSpline::AddEvent must keep both events");
    if (events.size() == 2) {
        Check(events[0].t <= events[1].t,
              "SpatialSpline events must be sorted by time");
        Check(Near(events[0].t, 0.25f), "SpatialSpline must retain the event time");
    }
    // Out-of-range times are rejected.
    spline.AddEvent(-0.1f, SplineEvent::Type::CameraFlythrough);
    spline.AddEvent(1.1f, SplineEvent::Type::DeliveryPoint);
    Check(spline.Events().size() == 2,
          "SpatialSpline::AddEvent must reject times outside [0,1]");
}

// ---------------------------------------------------------------------------
// BallisticsV22 - pool bounds, determinism, material table
// ---------------------------------------------------------------------------
void TestBallisticsPoolBoundsAndDeterminism() {
    using namespace ag3d::gameplay::weapons::v22;

    BallisticTuning tuning{};
    tuning.maxProjectiles = 8;
    tuning.maxEvents = 32;
    BallisticSim sim(tuning);

    // The pool never exceeds the configured bound, even under a spawn storm.
    for (int i = 0; i < 64; ++i) {
        static_cast<void>(sim.Spawn({0, 0, 0}, {0, 0, 50}));
    }
    Check(sim.ActiveProjectileCount() <= 8,
          "BallisticSim must never exceed maxProjectiles active rounds");
    Check(static_cast<int>(sim.ProjectileCapacity()) == 8,
          "BallisticSim pool capacity must match maxProjectiles");

    // Two sims with identical inputs must agree bit-for-bit.
    BallisticSim a(tuning);
    BallisticSim b(tuning);
    for (int i = 0; i < 20; ++i) {
        static_cast<void>(a.Spawn({0, 0, 0}, {0, 0, 50}));
        static_cast<void>(b.Spawn({0, 0, 0}, {0, 0, 50}));
    }
    for (int i = 0; i < 30; ++i) {
        a.Step(1.0f / 120.0f);
        b.Step(1.0f / 120.0f);
    }
    Check(a.HistoryHash() == b.HistoryHash(),
          "two BallisticSims with identical inputs must produce identical hashes");
    Check(a.Tick() == b.Tick(), "two BallisticSims must advance the same tick count");

    // The event history is bounded.
    Check(sim.History().size() <= static_cast<std::size_t>(tuning.maxEvents),
          "BallisticSim history must stay within maxEvents");

    // Non-finite / negative dt is ignored.
    const std::uint64_t before = sim.Tick();
    sim.Step(std::numeric_limits<float>::quiet_NaN());
    sim.Step(-1.0f);
    Check(sim.Tick() == before,
          "BallisticSim::Step must ignore non-finite and negative dt");
}

void TestBallisticsMaterialTable() {
    using namespace ag3d::gameplay::weapons::v22;
    // The material table is ordered by stopping power and fully populated.
    for (int i = 0; i <= static_cast<int>(MaterialKind::Armor); ++i) {
        const MaterialInfo& info = MaterialInfoFor(static_cast<MaterialKind>(i));
        Check(info.hardness >= 0.0f && info.hardness <= 2.0f,
              "material hardness must be in a sane range");
        Check(info.penetrationSpeedRetention >= 0.0f &&
                  info.penetrationSpeedRetention <= 1.0f,
              "material speed retention must be in [0,1]");
    }
    // An out-of-range kind degrades safely to the first entry.
    const MaterialInfo& fallback = MaterialInfoFor(static_cast<MaterialKind>(99));
    Check(fallback.kind == MaterialKind::None,
          "an unknown MaterialKind must fall back to MaterialKind::None");
}

// ---------------------------------------------------------------------------
// PickupSpawner - bounds, determinism, respawn arithmetic
// ---------------------------------------------------------------------------
void TestPickupSpawnerBoundsAndDeterminism() {
    using namespace ag3d::gameplay::v22;

    PickupSpawnerTuning tuning{};
    tuning.maxPickups = 4;
    tuning.fixedDt = 1.0f / 60.0f;
    PickupSpawner spawner(tuning);

    PickupLot lot{};
    lot.bounds = ag3d::Aabb{Vector3{0, 0, 0}, Vector3{50, 0, 50}};
    spawner.AddLot(lot);
    spawner.Build();

    Check(spawner.PickupCount() <= 4,
          "PickupSpawner must never exceed maxPickups");
    Check(spawner.HasWorld(), "PickupSpawner must report that it has a world");

    // Rebuilding from the same world is deterministic.
    PickupSpawner twin(tuning);
    twin.AddLot(lot);
    twin.Build();
    Check(spawner.PlacementHash() == twin.PlacementHash(),
          "two PickupSpawners with identical input must produce identical layouts");

    // Respawn ticks are derived from the fixed step and are never zero.
    for (int i = 0; i < kPickupKindCount; ++i) {
        const PickupKind kind = static_cast<PickupKind>(i);
        const std::uint32_t ticks = spawner.RespawnTicks(kind);
        Check(ticks >= 1u, "respawn tick count must be at least one tick");
    }

    // A degenerate (zero-length) road must never place a pickup.
    PickupSpawner roads(tuning);
    roads.AddRoad(PickupRoad{Vector3{0, 0, 0}, Vector3{0, 0, 0}, 8.0f});
    roads.Build();
    Check(roads.PickupCount() == 0,
          "a zero-length road must not place pickups");
}

void TestPickupSpawnerCollectionCycle() {
    using namespace ag3d::gameplay::v22;
    PickupSpawnerTuning tuning{};
    tuning.maxPickups = 16;
    
    for (auto& kind : tuning.kinds) {
        kind.magnetRadius = 1000.0f;
    }
    PickupSpawner spawner(tuning);
    PickupLot lot{};
    lot.bounds = ag3d::Aabb{Vector3{0, 0, 0}, Vector3{20, 0, 20}};
    spawner.AddLot(lot);
    spawner.Build();
    Check(spawner.PickupCount() > 0, "PickupSpawner must place pickups on a lot");

    const std::size_t total = spawner.PickupCount();
    PickupCollection collection{};
    std::size_t collected = 0;
    while (spawner.TryCollect({5, 0, 5}, collection)) {
        ++collected;
        if (collected > total + 1) {
            break; // guard against an infinite collection loop
        }
    }
    Check(collected == total, "TryCollect must collect every pickup in range");

    const PickupStats stats = spawner.Stats();
    Check(stats.totalPickups == total, "stats must report the placed pickup count");
    Check(stats.collectedTotal == total, "stats must report the collected count");
    Check(stats.availablePickups == 0,
          "no pickup may remain available after being collected");

    // After the respawn timer elapses the pickups come back.
    for (int i = 0; i < 4000; ++i) {
        spawner.Step(1.0f / 60.0f);
    }
    Check(spawner.Stats().availablePickups == total,
          "collected pickups must become available again after the respawn time");
}

// ---------------------------------------------------------------------------
// PropLibrary - catalog / enum sync and placement determinism
// ---------------------------------------------------------------------------
void TestPropCatalogMatchesEnum() {
    using namespace ag3d::pcg::v22c;
    Check(PropCatalog.size() == 13, "PropCatalog must have 13 entries");
    // Every catalog entry must describe a usable prop.
    for (const PropCatalogEntry& entry : PropCatalog) {
        Check(entry.footprint > 0.0f, "prop footprint must be positive");
        Check(entry.height > 0.0f, "prop height must be positive");
        Check(entry.clearance >= 0.0f, "prop clearance must not be negative");
        Check(entry.weight > 0.0f, "prop weight must be positive");
    }
}

void TestPropPlacementIsDeterministic() {
    using namespace ag3d::pcg::v22c;
    const std::vector<ag3d::pcg::CityPoint> line = {{0, 0}, {100, 0}, {200, 0}};
    PropPlacementParams params{};
    params.seed = 4242u;

    const std::vector<PlacedProp> first = PlacePropsAlongSpline(line, 8.0f, params, 3u);
    const std::vector<PlacedProp> second = PlacePropsAlongSpline(line, 8.0f, params, 3u);
    Check(first.size() == second.size(),
          "PlacePropsAlongSpline must be deterministic in count");
    bool identical = first.size() == second.size();
    for (std::size_t i = 0; identical && i < first.size(); ++i) {
        identical = first[i].position[0] == second[i].position[0] &&
                    first[i].position[2] == second[i].position[2] &&
                    first[i].yaw == second[i].yaw &&
                    first[i].type == second[i].type;
    }
    Check(identical, "PlacePropsAlongSpline must be deterministic per element");
    Check(!first.empty(), "PlacePropsAlongSpline must place props on a valid line");

    // A different spline index must produce a different layout.
    const std::vector<PlacedProp> other = PlacePropsAlongSpline(line, 8.0f, params, 4u);
    Check(other.size() != first.size() || other.front().position[0] != first.front().position[0],
          "different spline indices must produce different prop layouts");
}

// ---------------------------------------------------------------------------
// InteractiveWorldMap - round trip and hostile-input rejection
// ---------------------------------------------------------------------------
void TestWorldMapRoundTrip() {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "v22r_a12_worldmap.map";

    {
        InteractiveWorldMap map;
        MapIcon icon{};
        icon.type = MapIconType::Building;
        icon.id = "b1";
        icon.label = "Building One";
        icon.position = {1, 2, 3};
        icon.rotation = 45.0f;
        map.AddIcon(icon);
        Check(map.SaveMap(path.string()), "SaveMap must succeed for a valid map");
    }
    {
        InteractiveWorldMap map;
        Check(map.LoadMap(path.string()), "LoadMap must succeed for a valid map");
        Check(map.GetIcons().size() == 1, "LoadMap must restore the saved icon");
        if (!map.GetIcons().empty()) {
            const MapIcon& icon = map.GetIcons().front();
            Check(icon.id == "b1", "LoadMap must restore the icon id");
            Check(icon.label == "Building One", "LoadMap must restore the icon label");
            Check(Near(icon.position.x, 1.0f) && Near(icon.position.y, 2.0f) &&
                      Near(icon.position.z, 3.0f),
                  "LoadMap must restore the icon position");
            Check(Near(icon.rotation, 45.0f), "LoadMap must restore the icon rotation");
            Check(icon.type == MapIconType::Building,
                  "LoadMap must restore the icon type");
        }
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void TestWorldMapRejectsTruncatedFile() {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "v22r_a12_worldmap_trunc.map";
    {
        std::ofstream file(path, std::ios::binary);
        const std::uint32_t count = 3;
        file.write(reinterpret_cast<const char*>(&count), sizeof(count));
        const std::uint32_t labelLen = 2;
        file.write(reinterpret_cast<const char*>(&labelLen), sizeof(labelLen));
        file.write("ab", 2);
        // The file ends here: the icon records are incomplete.
    }
    InteractiveWorldMap map;
    Check(!map.LoadMap(path.string()),
          "LoadMap must reject a truncated map file");
    Check(map.GetIcons().empty(),
          "a failed LoadMap must not leave partially loaded icons behind");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ---------------------------------------------------------------------------
// TerrainSystem - brush and partition contracts
// ---------------------------------------------------------------------------
void TestTerrainBrushIsFinite() {
    using namespace ag3d::world::terrain;
    TerrainSystem terrain(256, 50.0f, 1.0f);
    Check(terrain.CreateGrid("default", 3250.0f, 3250.0f),
          "CreateGrid must succeed");
    Check(terrain.GetChunkIds().size() == 1, "one chunk must exist after CreateGrid");

    // A raise brush must leave every heightmap sample finite.
    const bool modified = terrain.ApplyBrush("default", 0, 100.0f, 100.0f, 20.0f, 5.0f);
    Check(modified, "a raise brush must modify the heightmap");
    const TerrainChunk* chunk = terrain.GetChunk("default");
    Check(chunk != nullptr, "the chunk must still be reachable after a brush");
    if (chunk != nullptr) {
        bool allFinite = true;
        for (const float height : chunk->heightmap) {
            if (!std::isfinite(height)) {
                allFinite = false;
                break;
            }
        }
        Check(allFinite, "a brush must never write NaN or Inf into the heightmap");
    }

    // An unknown chunk id is rejected.
    Check(!terrain.ApplyBrush("missing", 0, 0.0f, 0.0f, 10.0f, 1.0f),
          "ApplyBrush must reject an unknown chunk id");
    Check(!terrain.FlattenRoad("missing", {{0, 0, 0}, {1, 0, 0}}, 8.0f, 0.5f),
          "FlattenRoad must reject an unknown chunk id");
}

void TestLandscapePartition() {
    using namespace ag3d::world::terrain;
    LandscapeWorldPartition partition;
    Check(partition.Cells().size() ==
              static_cast<std::size_t>(LandscapeWorldPartition::GridDimensionX) *
                  LandscapeWorldPartition::GridDimensionZ,
          "the landscape partition must build a full cell grid");

    // LOD selection is monotonic in distance.
    Check(LandscapeWorldPartition::LodForDistance(0.0f) == 0,
          "distance 0 must select LOD 0");
    Check(LandscapeWorldPartition::LodForDistance(10000.0f) == 4,
          "a very large distance must select the coarsest LOD");

    // A LOD mesh built from a full heightmap is well formed.
    LandscapePartitionCell cell{};
    cell.minimum = {0.0f, 0.0f, 0.0f};
    cell.maximum = {128.0f, 0.0f, 128.0f};
    std::vector<float> heights(
        static_cast<std::size_t>(LandscapeWorldPartition::SamplesPerCell) *
        LandscapeWorldPartition::SamplesPerCell, 0.0f);
    const LandscapeLodMesh mesh =
        LandscapeWorldPartition::BuildCellLodMesh(cell, 0, heights, 32.0f);
    Check(!mesh.vertices.empty(), "BuildCellLodMesh must produce vertices");
    Check(mesh.indices.size() % 3 == 0,
          "BuildCellLodMesh must emit whole triangles");
    for (const std::uint32_t index : mesh.indices) {
        if (index >= mesh.vertices.size()) {
            Check(false, "BuildCellLodMesh must not emit out-of-range indices");
            break;
        }
    }
    // A mismatched heightmap must be rejected rather than read out of bounds.
    std::vector<float> tooSmall(16, 0.0f);
    const LandscapeLodMesh rejected =
        LandscapeWorldPartition::BuildCellLodMesh(cell, 0, tooSmall, 32.0f);
    Check(rejected.vertices.empty(),
          "BuildCellLodMesh must reject a heightmap of the wrong size");
}

} // namespace

int main() {
    TestSpatialSplinePassesThroughControlPoints();
    TestSpatialSplineEventsAreOrdered();
    TestBallisticsPoolBoundsAndDeterminism();
    TestBallisticsMaterialTable();
    TestPickupSpawnerBoundsAndDeterminism();
    TestPickupSpawnerCollectionCycle();
    TestPropCatalogMatchesEnum();
    TestPropPlacementIsDeterministic();
    TestWorldMapRoundTrip();
    TestWorldMapRejectsTruncatedFile();
    TestTerrainBrushIsFinite();
    TestLandscapePartition();

    std::printf("v22r_a12_tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}




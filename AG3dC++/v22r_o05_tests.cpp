// v22r_o05_tests.cpp - Contracts round 6 regression tests (area o, seq 05).
// Scope: serialization contracts (SceneSerializer, ProjectSerializer,
//        OpenWorldProject), navigation grid contracts (GridNav), math
//        foundation contracts (AGMath DeterministicRng / Wrap / ApproxEqual),
//        LPPE build/LOD-selection throw contracts, and the DistrictStyle
//        serialized-ID range pin (0..13) that EditorApp::LoadSceneFromPath
//        violates (o05-C1).
// Self-contained, deterministic, renderer-free. No GPU, no device creation.
// Build (from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /O2 /I . /I src v22r_o05_tests.cpp ^
//     src/Core/SceneSerializer.cpp ^
//     src/Core/ProjectSerializer/ProjectSerializer.cpp ^
//     src/World/Pathfinding/v22/GridNav.cpp ^
//     src/PCG/CityRoadGridGenerator.cpp ^
//     src/Core/EngineSettings/EngineSettings.cpp ^
//     OpenWorldProject.cpp

#include "src/Core/SceneSerializer.h"
#include "src/Core/ProjectSerializer/ProjectSerializer.h"
#include "src/Core/EngineSettings/EngineSettings.h"
#include "src/Core/Math/AGMath.h"
#include "src/World/Pathfinding/v22/GridNav.h"
#include "OpenWorldProject.h"
#include "PCG/BuildingGenerator.h"
#include "LPPE.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------------------
// AGMath foundation contracts
// ---------------------------------------------------------------------------

void TestAgMathContracts() {
    using namespace ag3d;

    // Seed 0 is remapped, never degenerates; identical seeds give identical
    // sequences (determinism guideline 3 in ENGINE_DOCS.md).
    DeterministicRng zeroSeed(0u);
    DeterministicRng remapped(0x6D2B79F5u);
    bool identical = true;
    for (int i = 0; i < 64; ++i) {
        identical = identical && zeroSeed.NextUInt32() == remapped.NextUInt32();
    }
    Check(identical, "rng seed 0 must remap to the documented non-zero state");

    DeterministicRng a(1234u);
    DeterministicRng b(1234u);
    identical = true;
    for (int i = 0; i < 256; ++i) {
        identical = identical && a.NextUInt32() == b.NextUInt32();
    }
    Check(identical, "identical seeds must produce bit-identical sequences");

    DeterministicRng span(7u);
    Check(span.NextInt(5, 5) == 5, "empty integer range must return the minimum");
    bool inRange = true;
    for (int i = 0; i < 512; ++i) {
        const int value = span.NextInt(-3, 4);
        inRange = inRange && value >= -3 && value < 4;
    }
    Check(inRange, "NextInt must stay inside [min, max)");

    for (int i = 0; i < 256; ++i) {
        const float value = span.NextFloat01();
        if (!(value >= 0.0f && value < 1.0f)) {
            Check(false, "NextFloat01 must stay inside [0, 1)");
            break;
        }
    }

    Check(Near(Wrap(-0.5f, 10.0f), 9.5f), "Wrap must map negatives into [0, period)");
    Check(Near(Wrap(10.5f, 10.0f), 0.5f), "Wrap must fold values above one period");
    const float wrappedAngle = WrapAngle(3.5f * kPi);
    Check(wrappedAngle > -kPi && wrappedAngle <= kPi, "WrapAngle must stay in (-pi, pi]");
    Check(ApproxEqual(1.0f, 1.0f + 1.0e-6f), "ApproxEqual default epsilon 1e-4 must accept 1e-6 drift");
    Check(!ApproxEqual(1.0f, 1.1f), "ApproxEqual default epsilon must reject 0.1 drift");
}

// ---------------------------------------------------------------------------
// GridNav contracts
// ---------------------------------------------------------------------------

void TestGridNavContracts() {
    using namespace ag3d;
    using namespace ag3d::world::nav;

    GridConfig cfg;
    cfg.width = 8;
    cfg.height = 8;
    cfg.cellSize = 2.0f;
    Grid grid(cfg);

    // WorldToGrid clamps outside coordinates into the grid (documented).
    const auto lo = grid.WorldToGrid(-1000.0f, -1000.0f);
    const auto hi = grid.WorldToGrid(1000.0f, 1000.0f);
    Check(lo.first == 0 && lo.second == 0, "WorldToGrid must clamp low coordinates to cell 0");
    Check(hi.first == 7 && hi.second == 7, "WorldToGrid must clamp high coordinates to the last cell");

    const Vector3 center = grid.GridToWorld(3, 5);
    const auto roundTrip = grid.WorldToGrid(center.x, center.z);
    Check(roundTrip.first == 3 && roundTrip.second == 5,
          "GridToWorld then WorldToGrid must round-trip the same cell");

    // MSB-first mask semantics (header contract).
    const std::size_t cells = 64;
    std::vector<std::uint8_t> mask((cells + 7) / 8, 0);
    mask[0] = 0x80u;  // bit 7 set -> cell (0,0) walkable
    grid.BuildFromMask(mask);
    Check(grid.IsWalkable(0, 0), "mask MSB of byte 0 must mark cell (0,0) walkable");
    Check(!grid.IsWalkable(1, 0), "mask must not mark unlisted cells walkable");

    // Short mask: documented as invalid input; current contract keeps the grid
    // all-obstacle rather than throwing.
    grid.BuildFromMask(std::vector<std::uint8_t>(2, 0xFFu));
    Check(!grid.IsWalkable(0, 0), "short mask must leave the grid all-obstacle (documented behaviour)");

    DeterministicRng rng(42u);
    // Blocked start and unreachable target both yield an empty path.
    grid.BuildFromMask(mask);  // only (0,0) walkable
    Check(AStarSearch(grid, {0, 0}, {7, 7}, rng).empty(),
          "A* into an obstacle target must return an empty path");
    Check(AStarSearch(grid, {3, 3}, {0, 0}, rng).empty(),
          "A* from an obstacle start must return an empty path");

    // Open corridor: straight walkable row.
    std::vector<std::uint8_t> open((cells + 7) / 8, 0);
    for (int x = 0; x < 8; ++x) {
        const std::size_t index = static_cast<std::size_t>(x);
        open[index / 8] |= static_cast<std::uint8_t>(0x80u >> (index % 8));
    }
    grid.BuildFromMask(open);
    const auto path = AStarSearch(grid, {0, 0}, {7, 0}, rng);
    Check(!path.empty(), "A* along an open corridor must find a path");
    Check(path.front() == std::make_pair(0, 0) && path.back() == std::make_pair(7, 0),
          "A* path must start and end on the requested cells");
    const auto smoothed = SmoothPath(grid, path);
    Check(smoothed.front() == path.front() && smoothed.back() == path.back(),
          "SmoothPath must preserve both endpoints");
    Check(GridLineOfSight(grid, 0, 0, 7, 0), "line of sight must hold inside an open row");

    // PathCache: bounded, value-copied lookups.
    PathCache cache(2);
    const std::vector<std::pair<std::int32_t, std::int32_t>> p1{{0, 0}, {1, 0}};
    const std::vector<std::pair<std::int32_t, std::int32_t>> p2{{2, 0}, {3, 0}};
    const std::vector<std::pair<std::int32_t, std::int32_t>> p3{{4, 0}, {5, 0}};
    cache.Insert(100u, p1);
    cache.Insert(200u, p2);
    cache.Insert(300u, p3);
    Check(cache.Size() <= 2, "PathCache must respect maxEntries");
    std::vector<std::pair<std::int32_t, std::int32_t>> out;
    Check(!cache.Lookup(100u, out) || out == p1,
          "PathCache evicted entries must not be returned");
}

// ---------------------------------------------------------------------------
// SceneSerializer contracts
// ---------------------------------------------------------------------------

void MakeValidScene(ag3d::core::SceneDocument& scene) {
    scene = ag3d::core::SceneDocument{};
    scene.terrain.width = 100.0f;
    scene.terrain.depth = 100.0f;
    scene.terrain.resolution = 2;
    scene.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    scene.entities.push_back({});
    scene.entities[0].name = "Pin";
    scene.entities[0].sourcePath = "Models/pin.obj";
}

void TestSceneSerializerContracts() {
    using namespace ag3d::core;
    namespace fs = std::filesystem;

    const fs::path base = fs::temp_directory_path() / "ag3d_o05_scene";
    const fs::path scenePath = base.string() + ".AGSC";
    std::string error;

    // Contract: heightmap size must equal resolution^2 (save-side validation).
    {
        SceneDocument scene;
        MakeValidScene(scene);
        scene.terrain.heightmap = {0.0f, 1.0f};
        Check(!SaveScene(scene, scenePath, error),
              "SaveScene must reject a heightmap whose size differs from resolution^2");
    }

    // Contract: splatmap must be empty or exactly 256*256.
    {
        SceneDocument scene;
        MakeValidScene(scene);
        scene.terrain.splatmap.resize(16, {0.25f, 0.25f, 0.25f, 1.0f});
        Check(!SaveScene(scene, scenePath, error),
              "SaveScene must reject a splatmap that is neither empty nor 256x256");
    }

    // Contract: water paint must be empty or exactly 128*128.
    {
        SceneDocument scene;
        MakeValidScene(scene);
        scene.water.exists = true;
        scene.water.sizeX = 100.0f;
        scene.water.sizeZ = 100.0f;
        scene.water.paint.resize(4, {0.1f, 0.2f, 0.3f, 1.0f});
        Check(!SaveScene(scene, scenePath, error),
              "SaveScene must reject a water paint map that is neither empty nor 128x128");
    }

    // Contract: traffic lane splines must reference existing nodes.
    {
        SceneDocument scene;
        MakeValidScene(scene);
        scene.trafficLaneNodes.push_back({{0.0f, 0.0f}, 0xffffffffu, false});
        scene.trafficLaneSplines.push_back({5u, 0u, 1u, false, {{0.0f, 0.0f}, {1.0f, 0.0f}}});
        Check(!SaveScene(scene, scenePath, error),
              "SaveScene must reject lane splines with out-of-range node indices");
    }

    // Contract: buildings keep the full serialized DistrictStyle range 0..13
    // through a save/load round trip (SceneSerializer.cpp reader allows 0..13;
    // EditorApp::LoadSceneFromPath currently clamps to 3 - see o05-C1).
    {
        SceneDocument scene;
        MakeValidScene(scene);
        SceneBuilding& building = scene.buildings.emplace_back();
        building.style = static_cast<std::uint32_t>(ag3d::DistrictStyle::Brutalist);
        building.seed = 777u;
        building.position = {1.0f, 2.0f, 3.0f};
        building.floors = 5;
        building.impacts.push_back({1.0f, 2.0f, 3.0f, 0.5f, 10.0f});
        Check(SaveScene(scene, scenePath, error), "scene with a Brutalist building must save");
        SceneDocument loaded;
        Check(LoadScene(loaded, scenePath, error), "scene with a Brutalist building must load");
        Check(!loaded.buildings.empty() &&
                  loaded.buildings[0].style ==
                      static_cast<std::uint32_t>(ag3d::DistrictStyle::Brutalist),
              "round trip must preserve DistrictStyle 13 (o05-C1 serializer contract)");
        Check(!loaded.buildings[0].impacts.empty() &&
                  Near(loaded.buildings[0].impacts[0][4], 10.0f),
              "round trip must preserve building impacts");
    }

    // Contract: the serialized style range ends at 13.
    Check(static_cast<std::uint8_t>(ag3d::DistrictStyle::Brutalist) == 13,
          "DistrictStyle::Brutalist must serialize as 13");
    Check(static_cast<std::uint8_t>(ag3d::DistrictStyle::ModernBalconyHighRise) == 0,
          "DistrictStyle::ModernBalconyHighRise must serialize as 0");

    // Contract: trailing bytes after the payload are rejected.
    {
        SceneDocument scene;
        MakeValidScene(scene);
        Check(SaveScene(scene, scenePath, error), "valid scene must save");
        {
            std::ofstream append(scenePath, std::ios::binary | std::ios::app);
            append << 'X';
        }
        SceneDocument loaded;
        Check(!LoadScene(loaded, scenePath, error),
              "LoadScene must reject trailing bytes after the payload");
    }

    // Contract: truncated header is rejected.
    {
        std::ofstream truncated(base.string() + "_trunc.AGSC", std::ios::binary);
        truncated << "AGSC";
    }
    {
        SceneDocument loaded;
        Check(!LoadScene(loaded, base.string() + "_trunc.AGSC", error),
              "LoadScene must reject a truncated header");
    }

    std::error_code ec;
    fs::remove(scenePath, ec);
    fs::remove(base.string() + "_trunc.AGSC", ec);
}

// ---------------------------------------------------------------------------
// ProjectSerializer contracts
// ---------------------------------------------------------------------------

void TestProjectSerializerContracts() {
    using namespace ProjectSerializer;
    namespace fs = std::filesystem;

    const fs::path path =
        fs::temp_directory_path() / "ag3d_o05_project.agproj";

    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 77.0f;

    const AgprojArchive archive = BuildArchive(
        settings, {}, {}, {}, {}, {}, {}, {}, {}, {});
    Check(archive.magic == 0x47504A41, "BuildArchive must stamp the AGPJ magic");
    Check(archive.version == 2, "BuildArchive must stamp format v2");
    Check(!archive.sections.empty(), "BuildArchive must always emit the EngineSettings section");

    Check(SaveArchive(archive, path.string()), "SaveArchive must write a valid archive");
    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()), "LoadArchive must read back the archive");

    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Check(FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size),
          "EngineSettings section must be present after a round trip");
    Check(data != nullptr && size >= sizeof(EngineSettings),
          "EngineSettings payload must hold at least sizeof(EngineSettings) bytes");
    EngineSettings restored;
    Check(DeserializeEngineSettingsPayload(data, size, restored) == size &&
              restored.rendering.fov == 77.0f,
          "EngineSettings round trip must preserve edited fields");

    // Contract: empty typed sections are still emitted (4-byte count prefix).
    const uint8_t* emptySection = nullptr;
    uint32_t emptySectionSize = 0;
    Check(FindSectionPayload(loaded, AgprojSection::Terrain, emptySection, emptySectionSize) &&
              emptySectionSize == 4,
          "an empty typed section must be present with its 4-byte count prefix");
    const uint8_t* missing = nullptr;
    uint32_t missingSize = 0;
    Check(!FindSectionPayload(loaded, AgprojSection::None, missing, missingSize),
          "FindSectionPayload must report false for an absent section");

    // Contract: unknown versions are rejected, never guessed.
    {
        std::ofstream future(path, std::ios::binary);
        const uint32_t magic = 0x47504A41;
        const uint32_t version = 3;
        const uint32_t count = 0;
        future.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        future.write(reinterpret_cast<const char*>(&version), sizeof(version));
        future.write(reinterpret_cast<const char*>(&count), sizeof(count));
    }
    AgprojArchive rejected;
    Check(!LoadArchive(rejected, path.string()), "LoadArchive must reject unknown versions");

    // Contract: corrupt section ranges are rejected.
    {
        std::ofstream corrupt(path, std::ios::binary);
        const uint32_t magic = 0x47504A41;
        const uint32_t version = 2;
        const uint32_t count = 1;
        const uint32_t section = static_cast<uint32_t>(AgprojSection::Terrain);
        const uint32_t offset = 0;
        const uint32_t sizeField = 999;  // beyond the (empty) payload
        corrupt.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        corrupt.write(reinterpret_cast<const char*>(&version), sizeof(version));
        corrupt.write(reinterpret_cast<const char*>(&count), sizeof(count));
        corrupt.write(reinterpret_cast<const char*>(&section), sizeof(section));
        corrupt.write(reinterpret_cast<const char*>(&offset), sizeof(offset));
        corrupt.write(reinterpret_cast<const char*>(&sizeField), sizeof(sizeField));
    }
    Check(!LoadArchive(rejected, path.string()),
          "LoadArchive must reject section ranges beyond the payload");

    std::error_code ec;
    fs::remove(path, ec);
}

// ---------------------------------------------------------------------------
// OpenWorldProject contracts
// ---------------------------------------------------------------------------

void TestOpenWorldProjectContracts() {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "ag3d_o05_world.agworld";
    std::string error;

    OpenWorldProjectData project;
    project.terrainGridCells = 4;
    project.terrainCellSize = 10.0f;
    project.camera.position = {0.0f, 5.0f, 0.0f};
    project.camera.yaw = 0.0f;
    project.camera.pitch = -0.1f;
    project.hasTerrain = true;
    project.terrainVertices.assign(25, OpenWorldTerrainVertex{});
    project.terrainVertices[0].height = 1.5f;

    Check(SaveOpenWorldProject(path.string(), project, error),
          "valid project must save");
    OpenWorldProjectData loaded;
    Check(LoadOpenWorldProject(path.string(), loaded, error),
          "valid project must load");
    Check(loaded.terrainVertices.size() == 25 &&
              Near(loaded.terrainVertices[0].height, 1.5f),
          "terrain vertices must round-trip");

    // Contract: non-finite camera data is rejected on save.
    {
        OpenWorldProjectData bad = project;
        bad.camera.position.x = std::nanf("");
        Check(!SaveOpenWorldProject(path.string(), bad, error),
              "SaveOpenWorldProject must reject a non-finite camera");
    }

    // Contract: terrain vertex count must match the grid.
    {
        OpenWorldProjectData bad = project;
        bad.terrainVertices.push_back(OpenWorldTerrainVertex{});
        Check(!SaveOpenWorldProject(path.string(), bad, error),
              "SaveOpenWorldProject must reject a wrong terrain vertex count");
    }

    // Contract: out-of-range uniform scale is rejected on save.
    {
        OpenWorldProjectData bad = project;
        OpenWorldPlacedModel model;
        model.path = "Models/oak.obj";
        model.uniformScale = 1000.0f;
        bad.placedModels.push_back(model);
        Check(!SaveOpenWorldProject(path.string(), bad, error),
              "SaveOpenWorldProject must reject an out-of-range model scale");
    }

    // Contract: trailing data after the final section is rejected.
    {
        std::ofstream append(path, std::ios::app);
        append << "junk\n";
    }
    OpenWorldProjectData trailing;
    Check(!LoadOpenWorldProject(path.string(), trailing, error),
          "LoadOpenWorldProject must reject trailing data");

    std::error_code ec;
    fs::remove(path, ec);
}

// ---------------------------------------------------------------------------
// LPPE contracts
// ---------------------------------------------------------------------------

void TestLppeContracts() {
    using namespace ag3d;  // Vec3 etc. come from ModelHierarchy.h (global types)

    LPPEMesh levelless;
    Check(levelless.SelectLevel(10.0f, 1.0f, 1080.0f, 4.0f) == 0,
          "SelectLevel on a level-less mesh must return level 0 (documented early-out; argument validation only applies once levels exist)");

    // Build a one-level mesh so SelectLevel exercises its validation path.
    SubMesh tri;
    tri.cpuVertices.resize(3);
    tri.cpuVertices[0].position = Vec3{0.0f, 0.0f, 0.0f};
    tri.cpuVertices[1].position = Vec3{1.0f, 0.0f, 0.0f};
    tri.cpuVertices[2].position = Vec3{0.0f, 1.0f, 0.0f};
    tri.cpuIndices = {0u, 1u, 2u};
    auto mesh = LPPEBuilder::BuildFromSubMesh(tri, "tri", LPPEBuildSettings{});
    Check(mesh != nullptr && !mesh->levels.empty(),
          "a single triangle must build one LOD level");

    bool threw = false;
    try {
        mesh->SelectLevel(0.0f, 1.0f, 1080.0f, 4.0f);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "SelectLevel must reject a non-positive distance");

    threw = false;
    try {
        mesh->SelectLevel(10.0f, 3.2f, 1080.0f, 4.0f);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "SelectLevel must reject a degenerate vertical FOV");

    threw = false;
    try {
        mesh->SelectLevel(std::nanf(""), 1.0f, 1080.0f, 4.0f);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "SelectLevel must reject non-finite arguments");

    Check(mesh->SelectLevel(10.0f, 1.0f, 1080.0f, 4.0f) == 0,
          "a one-level mesh must always select level 0");
    SubMesh bad;
    bad.cpuVertices.resize(4);
    bad.cpuIndices = {0u, 1u, 2u, 3u};  // not divisible by 3
    threw = false;
    try {
        LPPEBuilder::BuildFromSubMesh(bad, "bad", LPPEBuildSettings{});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "BuildFromSubMesh must reject index counts that are not divisible by 3");

    threw = false;
    try {
        SubMesh nonFinite;
        nonFinite.cpuVertices.resize(3);
        nonFinite.cpuVertices[0].position = Vec3{std::nanf(""), 0.0f, 0.0f};
        LPPEBuilder::BuildFromSubMesh(nonFinite, "nan", LPPEBuildSettings{});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "BuildFromSubMesh must reject non-finite vertex data");

    Check(!ShouldBuildLPPE(499u) && ShouldBuildLPPE(500u),
          "ShouldBuildLPPE threshold must stay at 500 triangles");
}

} // namespace

int main() {
    TestAgMathContracts();
    TestGridNavContracts();
    TestSceneSerializerContracts();
    TestProjectSerializerContracts();
    TestOpenWorldProjectContracts();
    TestLppeContracts();

    if (g_failures == 0) {
        std::printf("All v22r_o05 contracts tests passed.\n");
        return 0;
    }
    std::printf("%d v22r_o05 contract test(s) failed.\n", g_failures);
    return 1;
}




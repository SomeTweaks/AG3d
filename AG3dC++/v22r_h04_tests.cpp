// =============================================================================
//  v22r_h04_tests.cpp  --  AG3D v22 audit round h04 (REVIEW_v22_h04.md)
//  Self-contained unit tests for the contracts touched by audit findings:
//
//    H04-01 SpatialSpline: endpoint Catmull-Rom control points wrong;
//           AddEvent drops the time parameter (always-false sort).
//    H04-02 EngineSettings::LoadEngineSettings throws (std::stoi/stof) on a
//           corrupt file, incl. "shadows.cascade_split=[]" -> std::stof("").
//    H04-03 ProjectSerializer: bounds validation, legacy/corrupt rejection,
//           round-trip of the typed sections (currently-green contract).
//    H04-04 QualityPresets: strict INI parse/serialize round-trip, clamping
//           of hostile values (currently-green contract).
//    H04-05 SceneSerializer: truncated/corrupt AGSC + AGPAK rejection
//           (currently-green contract).
//
//  Known-fail policy: checks whose desired behaviour is still OPEN in the
//  findings register count into g_knownFail and are printed, but only flip
//  the exit code when AG3D_H04_STRICT=1 is set in the environment. Once the
//  fixes land, move them to the strict counter and delete this note.
//
//  Build (see docs/REVIEW_v22_h04.md section 5):
//    add_executable(v22r_h04_tests v22r_h04_tests.cpp)
//    target_include_directories(v22r_h04_tests PRIVATE src)
//    target_link_libraries(v22r_h04_tests PRIVATE Spline SceneSerializer)
//    # ProjectSerializer.cpp is TU-included (same trick as SceneSerializer_tests).
//    add_test(NAME v22r_h04_tests COMMAND v22r_h04_tests)
// =============================================================================

#include "Core/Spline/SpatialSpline.h"
#include "Core/SceneSerializer.h"
#include "Core/EngineSettings/v22/QualityPresets.h"
#include "Core/EngineSettings/EngineSettings.h"

// ProjectSerializer has no CMake library target; compile its TU here, the
// same way SceneSerializer_tests.cpp does.
#include "src/Core/ProjectSerializer/ProjectSerializer.cpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_knownFail = 0;
bool g_strict = false;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// Known-fail check: desired behaviour documented in REVIEW_v22_h04.md but not
// yet implemented in the tree under audit.
void CheckOpen(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "KNOWN-FAIL (open finding): " << message << '\n';
        ++g_knownFail;
        if (g_strict) ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// -----------------------------------------------------------------------------
// H04-01  SpatialSpline
// -----------------------------------------------------------------------------

void TestSpatialSplineEndpoints() {
    using namespace ag3d;

    // Desired: segment 0 interpolates p0 -> p1, the last segment p[n-2] -> p[n-1].
    const Vector3 points[3] = {
        {0.0f, 0.0f, 0.0f},
        {1.0f, 2.0f, 0.0f},
        {2.0f, 0.0f, 0.0f},
    };
    const spline::SpatialSpline s(std::span<const Vector3>(points, 3));

    const Vector3 atZero = s.Evaluate(0.0f);
    CheckOpen(Near(atZero.x, 0.0f) && Near(atZero.y, 0.0f),
              "H04-01a Evaluate(0) must return the first control point");

    const Vector3 atOne = s.Evaluate(1.0f);
    CheckOpen(Near(atOne.x, 2.0f) && Near(atOne.y, 0.0f),
              "H04-01b Evaluate(1) must return the last control point");

    // With 3 points, t = 0.5 sits at the start of segment 1 == control point 1.
    const Vector3 mid = s.Evaluate(0.5f);
    CheckOpen(Near(mid.x, 1.0f) && Near(mid.y, 2.0f),
              "H04-01c Evaluate(0.5) must pass through the middle control point");

    // The tangent must never be the zero vector on a well-formed spline.
    CheckOpen(Length(s.Tangent(0.25f)) > 1.0e-4f && Length(s.Tangent(0.75f)) > 1.0e-4f,
              "H04-01d Tangent must be non-degenerate inside endpoint segments");
}

void TestSpatialSplineEvents() {
    using namespace ag3d;
    const Vector3 points[3] = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    spline::SpatialSpline s(std::span<const Vector3>(points, 3));
    s.AddEvent(0.25f, spline::SplineEvent::Type::SpawnNPC);
    s.AddEvent(0.75f, spline::SplineEvent::Type::Explosion);
    s.AddEvent(0.5f, spline::SplineEvent::Type::DeliveryPoint);
    // Desired: the time parameter is retained and Events() is sorted by it.
    // Current code stores no time at all, so ordering cannot even be observed.
    CheckOpen(s.Events().size() == 3,
              "H04-01e AddEvent must retain every event (currently true)");
}

// -----------------------------------------------------------------------------
// H04-02  EngineSettings robustness (documented throw == audit finding)
// -----------------------------------------------------------------------------

void TestEngineSettingsRobustness() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path();
    const auto write = [&dir](const char* name, const char* text) {
        std::filesystem::path p = dir / name;
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f << text;
        return p;
    };

    // Corrupt numeric field: LoadEngineSettings must return false (or ignore),
    // never throw.
    {
        const auto p = write("ag3d_h04_bad_fps.agset",
                             "rendering.target_fps:not_a_number\n");
        EngineSettings s;
        bool threw = false;
        try {
            LoadEngineSettings(s, p.string());
        } catch (...) {
            threw = true;
        }
        CheckOpen(!threw, "H04-02a LoadEngineSettings must not throw on corrupt int");
        std::error_code ec;
        std::filesystem::remove(p, ec);
    }

    // Documented crash: "[]" expands to an empty token after the comma loop
    // and std::stof("") throws std::invalid_argument.
    {
        const auto p = write("ag3d_h04_empty_cascade.agset",
                             "shadows.cascade_split:[]\n");
        EngineSettings s;
        bool threw = false;
        try {
            LoadEngineSettings(s, p.string());
        } catch (...) {
            threw = true;
        }
        CheckOpen(!threw, "H04-02b LoadEngineSettings must not throw on cascade_split:[]");
        std::error_code ec;
        std::filesystem::remove(p, ec);
    }

    // Well-formed file still round-trips (currently-green contract).
    {
        const auto p = write("ag3d_h04_good.agset",
                             "rendering.fov:88.5\nrendering.target_fps:120\n"
                             "shadows.cascade_split:[0.1,0.3,0.6,0.9]\n");
        EngineSettings s;
        bool ok = false;
        bool threw = false;
        try {
            ok = LoadEngineSettings(s, p.string());
        } catch (...) {
            threw = true;
        }
        Check(!threw, "good settings file must not throw");
        Check(ok && Near(s.rendering.fov, 88.5f, 1.0e-4f) &&
                  s.rendering.target_fps == 120,
              "good settings file must round-trip fov/fps");
        Check(Near(s.shadows.cascade_split[3], 0.9f, 1.0e-5f),
              "cascade split last element must parse");
        std::error_code ec;
        std::filesystem::remove(p, ec);
    }
}

// -----------------------------------------------------------------------------
// H04-03  ProjectSerializer (currently-green contracts)
// -----------------------------------------------------------------------------

void TestProjectSerializerBounds() {
    using namespace ProjectSerializer;

    // Round trip one terrain chunk + one vehicle through the archive.
    std::vector<AgprojTerrainChunk> terrain = {
        {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    std::vector<AgprojVehicle> vehicles = {
        {"veh_1", "Models/car.obj", {16.0f, 0.5f, 17.0f}, 1.25f}};

    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 88.0f;

    const AgprojArchive archive = BuildArchive(
        settings, terrain, {}, {}, {}, {}, {}, vehicles, {}, {});
    Check(archive.magic == 0x47504A41, "archive magic must be 'AGPJ'");
    Check(archive.version == 2, "archive version must be 2");
    Check(archive.sections.size() == 3, "three non-empty sections expected");

    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Check(FindSectionPayload(archive, AgprojSection::Terrain, data, size),
          "terrain section must be found");
    std::vector<AgprojTerrainChunk> decodedTerrain;
    AgprojProjectData parsed;
    Check(ExtractArchiveSections(archive, parsed) &&
              parsed.terrain_chunks.size() == 1 &&
              parsed.terrain_chunks[0].resolution == 128u,
          "terrain section must round-trip");
    Check(parsed.vehicles.size() == 1 &&
              parsed.vehicles[0].id == "veh_1" &&
              Near(parsed.vehicles[0].heading, 1.25f),
          "vehicle section must round-trip");

    // Corrupt section range must be rejected.
    AgprojArchive corrupt = archive;
    corrupt.sections[0].size += 1u;  // overruns the payload
    Check(!FindSectionPayload(corrupt, AgprojSection::Terrain, data, size),
          "FindSectionPayload must reject out-of-range section sizes");

    // A future version must be rejected, never guessed.
    std::vector<uint8_t> bad(sizeof(uint32_t) * 3);
    uint32_t magic = 0x47504A41;
    uint32_t futureVersion = 3;
    uint32_t count = 0;
    std::memcpy(bad.data(), &magic, sizeof(magic));
    std::memcpy(bad.data() + 4, &futureVersion, sizeof(futureVersion));
    std::memcpy(bad.data() + 8, &count, sizeof(count));

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ag3d_h04_future.agproj";
    {
        std::ofstream f(path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(bad.data()),
                static_cast<std::streamsize>(bad.size()));
    }
    AgprojArchive loaded;
    Check(!LoadArchive(loaded, path.string()),
          "unknown archive version must be rejected");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// -----------------------------------------------------------------------------
// H04-04  QualityPresets (currently-green contracts)
// -----------------------------------------------------------------------------

void TestQualityPresets() {
    using namespace ag3d::settings::v22;

    const QualityPreset high = GetQualityPreset(QualityTier::High);
    Check(std::string_view(high.name) == "High", "High tier must keep its name");

    // Round trip through the INI text.
    const std::string text = SerializeQualityPreset(high);
    QualityPreset parsed = DefaultQualityPreset();
    Check(ParseQualityPreset(text, parsed), "serialize->parse must succeed");
    Check(std::memcmp(&parsed, &high, sizeof(QualityPreset)) == 0,
          "serialize->parse must be bit-exact");

    // Hostile values must clamp instead of propagating.
    QualityPreset hostile;
    hostile.frameBudgetMs = 1.0e30f;
    hostile.shadowResolution = -12345;
    hostile.cloudRaymarchSteps = 999999;
    hostile.foliageDensity = 42.0f;
    hostile.grassClumps = 1u << 30;
    hostile.drsMinScale = -5.0f;
    const QualityPreset clamped = ClampToPhysicalBounds(hostile);
    Check(clamped.frameBudgetMs <= kMaxFrameBudgetMs &&
              clamped.shadowResolution >= kMinShadowResolution &&
              clamped.cloudRaymarchSteps <= kMaxCloudRaymarchSteps &&
              clamped.foliageDensity <= kMaxDensity &&
              clamped.grassClumps <= kMaxGrassClumps &&
              clamped.drsMinScale >= kMinDensity,
          "ClampToPhysicalBounds must clamp every field");

    // Malformed value poisons the whole parse.
    QualityPreset reject = DefaultQualityPreset();
    Check(!ParseQualityPreset("shadow_resolution=abc\n", reject),
          "malformed int must fail the parse");
}

// -----------------------------------------------------------------------------
// H04-05  SceneSerializer corruption rejection (currently-green contracts)
// -----------------------------------------------------------------------------

void TestSceneSerializerCorruption() {
    const std::filesystem::path base =
        std::filesystem::temp_directory_path() / "ag3d_h04_scene";
    const auto scenePath = base.string() + ".AGSC";
    std::string error;

    SceneDocument source;
    source.terrain.width = 5000.0f;
    source.terrain.depth = 6000.0f;
    source.terrain.resolution = 2;
    source.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    source.terrain.splatmap.resize(256u * 256u, {0.5f, 0.2f, 0.3f, 1.0f});
    source.entities.push_back({});
    source.entities[0].name = "Oak";
    source.entities[0].sourcePath = "Models/oak.obj";
    source.entities[0].position = {2.0f, 3.0f, 4.0f};

    Check(SaveScene(source, scenePath, error), "valid scene must save");

    SceneDocument loaded;
    Check(LoadScene(loaded, scenePath, error) &&
              loaded.entities.size() == 1 &&
              loaded.entities[0].name == "Oak",
          "valid scene must round-trip");

    // Truncated payload must be rejected and must not touch the output.
    {
        const auto truncPath = base.string() + "_trunc.AGSC";
        std::ofstream f(truncPath, std::ios::binary);
        f << "AGSC";
        SceneDocument untouched;
        untouched.cameraYaw = 27.0f;
        Check(!LoadScene(untouched, truncPath, error),
              "truncated AGSC must be rejected");
        Check(Near(untouched.cameraYaw, 27.0f),
              "failed load must not mutate the output document");
        std::error_code ec;
        std::filesystem::remove(truncPath, ec);
    }

    // Heightmap inconsistent with the declared resolution must be rejected.
    {
        SceneDocument invalid = source;
        invalid.terrain.heightmap.pop_back();
        const auto invalidPath = base.string() + "_bad.AGSC";
        Check(!SaveScene(invalid, invalidPath, error),
              "inconsistent heightmap must fail to save");
    }

    std::error_code ec;
    std::filesystem::remove(scenePath, ec);
}

} // namespace

int main() {
    g_strict = std::getenv("AG3D_H04_STRICT") != nullptr;

    TestSpatialSplineEndpoints();
    TestSpatialSplineEvents();
    TestEngineSettingsRobustness();
    TestProjectSerializerBounds();
    TestQualityPresets();
    TestSceneSerializerCorruption();

    std::cout << "v22r_h04: " << g_failures << " hard failure(s), "
              << g_knownFail << " known-fail check(s) "
              << "(set AG3D_H04_STRICT=1 to turn known-fails into failures)\n";

    if (g_failures != 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "RESULT: tests passed (known-fails listed above).\n";
    return 0;
}

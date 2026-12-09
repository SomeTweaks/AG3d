// ============================================================================
// v22r_f02_tests.cpp - AG3D v22 audit round f02 regression tests
// Companion to docs/REVIEW_v22_f02.md. Self-contained: no D3D12 device and no
// renderer are required (ProjectSerializer is compiled into this TU, matching
// the convention used by SceneSerializer_tests.cpp).
//
// Conventions follow the existing *_tests.cpp targets: main() returns non-zero
// when a hard check fails. Checks that document still-open audit findings are
// reported as "OPEN" and do not fail the run; they are the regression net that
// must turn green once the corresponding source fix lands.
// ============================================================================

#include "Characters/ReHuman/ReHumanTypes.h"
#include "Core/Spline/SpatialSpline.h"
#include "Physics/Vehicles/VehicleHandling.h"
#include "src/Core/EngineSettings/EngineSettings.h"
// ProjectSerializer has no dedicated CMake test target; compiling its single
// translation unit here keeps the .agproj archive v2 path covered.
#include "src/Core/ProjectSerializer/ProjectSerializer.cpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include "WaterSimulation.h"

namespace {

int g_failures = 0;       // hard regressions
int g_open = 0;           // documented, still-open findings

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// Documents an open audit finding: reported, counted, but not fatal.
void CheckOpen(bool condition, const char* message) {
    if (!condition) {
        std::cout << "OPEN: " << message << '\n';
        ++g_open;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool Finite(const Vector3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) &&
           std::isfinite(value.z);
}

// ---------------------------------------------------------------------------
// Finding S-02 (security): ReHumanTypes.cpp Sanitize() has no non-finite gate.
// std::clamp()/Clamp01() propagate NaN and +/-Inf instead of repairing them,
// so a hand-edited .rehuman file injects non-finite values into the metrics
// and the procedural mesh. The .rehuman load path calls Sanitize()
// (ReHumanSerializer.cpp:121,375), so this is reachable from untrusted input.
// ---------------------------------------------------------------------------
void TestReHumanSanitizeRejectsNonFinite() {
    using namespace ag3d::rehuman;

    const char* fields[] = {"heightMeters", "weightKg",  "muscleMass",
                            "faceWidth",    "skinPores", "pupilScale"};
    const std::size_t count = sizeof(fields) / sizeof(fields[0]);
    (void)count;

    for (int mode = 0; mode < 2; ++mode) {
        const float poison = mode == 0
            ? std::numeric_limits<float>::quiet_NaN()
            : std::numeric_limits<float>::infinity();

        ReHumanDescriptor d = MakePreset("female", 4242u);
        d.heightMeters = poison;
        d.weightKg = poison;
        d.muscleMass = poison;
        d.faceWidth = poison;
        d.skinPores = poison;
        d.pupilScale = poison;

        Sanitize(d);

        CheckOpen(std::isfinite(d.heightMeters),
                  "S-02: Sanitize() must repair a non-finite heightMeters");
        CheckOpen(std::isfinite(d.weightKg),
                  "S-02: Sanitize() must repair a non-finite weightKg");
        CheckOpen(std::isfinite(d.muscleMass),
                  "S-02: Sanitize() must repair a non-finite muscleMass");
        CheckOpen(std::isfinite(d.faceWidth),
                  "S-02: Sanitize() must repair a non-finite faceWidth");
        CheckOpen(std::isfinite(d.skinPores),
                  "S-02: Sanitize() must repair a non-finite skinPores");
        CheckOpen(std::isfinite(d.pupilScale),
                  "S-02: Sanitize() must repair a non-finite pupilScale");

        // NaN also breaks the age-band derivation (it silently buckets NaN to
        // Senior) and the metrics derived from the descriptor.
        d.ageYears = poison;
        Sanitize(d);
        CheckOpen(std::isfinite(d.ageYears),
                  "S-02: Sanitize() must repair a non-finite ageYears");
        const ReHumanMetrics metrics = ComputeMetrics(d);
        CheckOpen(std::isfinite(metrics.headHeight) &&
                      std::isfinite(metrics.headWidth) &&
                      std::isfinite(metrics.armLength),
                  "S-02: ComputeMetrics() must stay finite after Sanitize() "
                  "of a non-finite descriptor");
    }
}

// Sanitize() must still clamp finite out-of-range values (already works).
void TestReHumanSanitizeClampsFiniteRange() {
    using namespace ag3d::rehuman;

    ReHumanDescriptor d = MakePreset("male", 99u);
    d.heightMeters = 99.0f;
    d.weightKg = -5.0f;
    d.muscleMass = 12.0f;
    d.faceWidth = -50.0f;
    Sanitize(d);
    Check(d.heightMeters >= 1.25f && d.heightMeters <= 2.20f,
          "Sanitize() should clamp heightMeters");
    Check(d.weightKg >= 30.0f && d.weightKg <= 220.0f,
          "Sanitize() should clamp weightKg");
    Check(d.muscleMass >= 0.0f && d.muscleMass <= 1.0f,
          "Sanitize() should clamp muscleMass to 0..1");
    Check(d.faceWidth >= -1.0f && d.faceWidth <= 1.0f,
          "Sanitize() should clamp face controls to -1..1");
}

// Presets and metrics are deterministic for a fixed seed (V-series rule 3).
void TestReHumanDeterminism() {
    using namespace ag3d::rehuman;

    const ReHumanDescriptor a = MakePreset("female", 2026u);
    const ReHumanDescriptor b = MakePreset("female", 2026u);
    Check(a.heightMeters == b.heightMeters,
          "MakePreset should be deterministic for a fixed seed");
    Check(a.weightKg == b.weightKg, "MakePreset weight should be deterministic");
    const ReHumanMetrics ma = ComputeMetrics(a);
    const ReHumanMetrics mb = ComputeMetrics(b);
    Check(ma.headHeight == mb.headHeight && ma.armLength == mb.armLength,
          "ComputeMetrics should be deterministic");
}

// ---------------------------------------------------------------------------
// D-01 / P-06: VehicleHandling hard-codes dt = 0.016f (not 1/60) and writes to
// std::cout on every ApplyHandling(). Determinism and the speed clamp are the
// parts that can be asserted today.
// ---------------------------------------------------------------------------
void TestVehicleHandlingDeterminismAndClamp() {
    using ag3d::physics::VehicleHandling;

    VehicleHandling first;
    first.maxSpeed = 100.0f;
    first.acceleration = 5.0f;
    first.turnRadius = 20.0f;
    first.wheels.resize(2);

    VehicleHandling second = first;

    for (int i = 0; i < 100; ++i) {
        first.ApplyHandling();
        second.ApplyHandling();
    }

    Check(Near(first.m_currentSpeed, second.m_currentSpeed, 1.0e-6f),
          "ApplyHandling should be deterministic");
    Check(Near(first.m_turnAngle, second.m_turnAngle, 1.0e-6f),
          "ApplyHandling turn accumulation should be deterministic");
    Check(first.m_currentSpeed <= first.maxSpeed + 1.0e-4f,
          "ApplyHandling must clamp speed to maxSpeed");
    Check(Near(first.m_currentSpeed, first.maxSpeed, 1.0e-3f),
          "repeated ApplyHandling should saturate at maxSpeed");
    Check(std::isfinite(first.wheels[0].position.x) &&
              std::isfinite(first.wheels[0].position.y),
          "wheel positions must stay finite");
}

// ---------------------------------------------------------------------------
// ProjectSerializer: v2 archive round-trip across all ten typed sections.
// ---------------------------------------------------------------------------
void TestProjectSerializerRoundTrip() {
    using namespace ProjectSerializer;

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ag3d_v22r_f02.agproj";

    const EngineSettings settings = DefaultEngineSettings();

    std::vector<AgprojTerrainChunk> terrain = {
        {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    std::vector<AgprojModelRef> models = {
        {"Models/oak.obj", "Models/oak.agmat", {1.0f, 2.0f, 3.0f},
         {0.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    std::vector<AgprojInteriorZone> interiors = {
        {"zone_1", 2, {5.0f, 0.0f, 6.0f}, {8.0f, 3.0f, 9.0f}, 0.25f,
         {{"chair", {1.0f, 2.0f, 3.0f}}, {"lamp", {4.0f, 5.0f, 6.0f}}}}};
    std::vector<AgprojMapIcon> icons = {
        {3, "icon_1", {7.0f, 8.0f, 9.0f}, "Shop", 0.5f}};
    std::vector<AgprojBuilding> buildings = {
        {"bld_1", "Models/house.obj", {10.0f, 0.0f, 11.0f},
         {0.0f, 0.75f, 0.0f}, {2.0f, 2.0f, 2.0f}, "zone_1"}};
    std::vector<AgprojSplinePoint> splines = {
        {{12.0f, 1.0f, 13.0f}, 7.5f, 2.0f},
        {{14.0f, 1.0f, 15.0f}, 4.5f, 1.0f}};
    std::vector<AgprojVehicle> vehicles = {
        {"veh_1", "Models/car.obj", {16.0f, 0.5f, 17.0f}, 1.25f}};
    std::vector<AgprojMission> missions = {{"m_1", "Delivery"}};
    std::vector<AgprojAudioBinding> audio = {
        {"engine", "Audio/engine.wav", {18.0f, 1.0f, 19.0f}, true}};

    const AgprojArchive archive =
        BuildArchive(settings, terrain, models, interiors, icons, buildings,
                     splines, vehicles, missions, audio);
    Check(archive.magic == 0x47504A41u, "archive magic should be AGPJ");
    Check(archive.version == 2u, "archive version should be 2");
    Check(archive.section_count == 10u, "archive should hold ten sections");

    Check(SaveArchive(archive, path.string()), "archive should save");

    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()), "archive should load");
    Check(loaded.version == 2u && loaded.sections.size() == 10u,
          "loaded archive should keep its section table");
    Check(loaded.payload == archive.payload, "payload should round-trip byte-exact");

    AgprojProjectData parsed;
    Check(ExtractArchiveSections(loaded, parsed), "sections should decode");
    Check(parsed.terrain_chunks.size() == 1u &&
              parsed.terrain_chunks[0].resolution == 128u,
          "terrain chunk should round-trip");
    Check(parsed.model_refs.size() == 1u &&
              parsed.model_refs[0].model_path == "Models/oak.obj",
          "model ref should round-trip");
    Check(parsed.interiors.size() == 1u &&
              parsed.interiors[0].prop_overrides.size() == 2u &&
              parsed.interiors[0].prop_overrides["lamp"].z == 6.0f,
          "interior zone and prop overrides should round-trip");
    Check(parsed.map_icons.size() == 1u &&
              parsed.map_icons[0].label == "Shop",
          "map icon should round-trip");
    Check(parsed.buildings.size() == 1u &&
              parsed.buildings[0].interior_zone_id == "zone_1",
          "building should round-trip");
    Check(parsed.splines.size() == 2u && parsed.splines[1].width == 4.5f,
          "spline points should round-trip");
    Check(parsed.vehicles.size() == 1u && parsed.vehicles[0].heading == 1.25f,
          "vehicle should round-trip");
    Check(parsed.missions.size() == 1u && parsed.missions[0].name == "Delivery",
          "mission should round-trip");
    Check(parsed.audio_bindings.size() == 1u &&
              parsed.audio_bindings[0].loop_enabled,
          "audio binding should round-trip");

    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Check(FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size),
          "engine settings section should be locatable");
    if (data != nullptr) {
        EngineSettings restored;
        Check(DeserializeEngineSettingsPayload(data, size, restored) == size,
              "engine settings payload should decode fully");
    }

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
}

// Corrupt archives (unknown version, truncated section table, payload shorter
// than a declared section range) must be rejected, not crash the loader.
void TestProjectSerializerRejectsCorruption() {
    using namespace ProjectSerializer;

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ag3d_v22r_f02_corrupt.agproj";

    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        const uint32_t magic = 0x47504A41u;
        const uint32_t version = 3u;   // unknown future version
        const uint32_t count = 0u;
        file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        file.write(reinterpret_cast<const char*>(&version), sizeof(version));
        file.write(reinterpret_cast<const char*>(&count), sizeof(count));
    }
    AgprojArchive rejected;
    Check(!LoadArchive(rejected, path.string()),
          "unknown archive version must be rejected");

    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        const uint32_t magic = 0x47504A41u;
        const uint32_t version = 2u;
        const uint32_t count = 1u;
        const uint32_t section = static_cast<uint32_t>(AgprojSection::Terrain);
        const uint32_t offset = 0u;
        const uint32_t size = 64u;     // no payload follows the table
        file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        file.write(reinterpret_cast<const char*>(&version), sizeof(version));
        file.write(reinterpret_cast<const char*>(&count), sizeof(count));
        file.write(reinterpret_cast<const char*>(&section), sizeof(section));
        file.write(reinterpret_cast<const char*>(&offset), sizeof(offset));
        file.write(reinterpret_cast<const char*>(&size), sizeof(size));
    }
    Check(!LoadArchive(rejected, path.string()),
          "section range past the payload must be rejected");

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
}

// ---------------------------------------------------------------------------
// WaterSimulation: validation, determinism and the particle cap.
// ---------------------------------------------------------------------------
void TestWaterSimulation() {
    const auto flatGround = [](float, float) { return 0.0f; };

    bool rejectedZeroSize = false;
    try {
        WaterSimulation simulation;
        simulation.AddSource(Vec3{}, Vec3(0.0f, 1.0f, 1.0f));
    } catch (const std::invalid_argument&) {
        rejectedZeroSize = true;
    }
    Check(rejectedZeroSize, "AddSource must reject a zero-sized source");

    bool rejectedNonFinite = false;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    try {
        WaterSimulation simulation;
        simulation.AddSource(Vec3(nan, 0.0f, 0.0f), Vec3(1.0f, 1.0f, 1.0f));
    } catch (const std::invalid_argument&) {
        rejectedNonFinite = true;
    }
    Check(rejectedNonFinite, "AddSource must reject a non-finite position");

    bool rejectedTooMany = false;
    try {
        std::vector<WaterSource> sources(5000, WaterSource{{0.0f, 0.0f, 0.0f},
                                                          {1.0f, 1.0f, 1.0f}});
        WaterSimulation simulation;
        simulation.RestoreSources(sources);
    } catch (const std::invalid_argument&) {
        rejectedTooMany = true;
    }
    Check(rejectedTooMany, "RestoreSources must reject more than 4096 sources");

    WaterSimulation first;
    first.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    first.SetSimulating(true);
    WaterSimulation second;
    second.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    second.SetSimulating(true);
    for (int tick = 0; tick < 120; ++tick) {
        first.Update(0.05f, flatGround);
        second.Update(0.05f, flatGround);
    }
    Check(first.GetParticles().size() == second.GetParticles().size(),
          "particle count should be deterministic");
    bool identical = first.GetParticles().size() == second.GetParticles().size();
    if (identical) {
        for (std::size_t i = 0; i < first.GetParticles().size(); ++i) {
            const WaterParticle& a = first.GetParticles()[i];
            const WaterParticle& b = second.GetParticles()[i];
            if (!Near(a.position.x, b.position.x) ||
                !Near(a.position.y, b.position.y) ||
                !Near(a.position.z, b.position.z) ||
                !Near(a.velocity.y, b.velocity.y)) {
                identical = false;
                break;
            }
        }
    }
    Check(identical, "particle simulation should be deterministic for a fixed seed");
    Check(first.GetParticles().size() <= WaterSimulation::MaxParticles,
          "particle count must respect MaxParticles");

    bool rejectedNegativeStep = false;
    try {
        WaterSimulation simulation;
        simulation.Update(-1.0f, flatGround);
    } catch (const std::invalid_argument&) {
        rejectedNegativeStep = true;
    }
    Check(rejectedNegativeStep, "Update must reject a negative timestep");
}

// ---------------------------------------------------------------------------
// SpatialSpline: D-04 documents two contract mismatches (AddEvent drops its
// time argument; QueryRadius ignores max_t). The rest of the spline API is
// asserted here as the working baseline.
// ---------------------------------------------------------------------------
void TestSpatialSpline() {
    using ag3d::spline::SplineEvent;
    using ag3d::spline::SpatialSpline;

    const std::vector<Vector3> points = {
        {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 10.0f},
        {0.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 30.0f}};
    const SpatialSpline spline(std::span<const Vector3>(points));

    Check(Finite(spline.Evaluate(0.0f)) && Finite(spline.Evaluate(1.0f)),
          "Evaluate should return finite points");
    Check(spline.SegmentCount() == 6u, "segment count should be 2*(n-1)");

    float t = -1.0f;
    const bool found = spline.ClosestTime({0.0f, 0.0f, 15.0f}, t);
    Check(found, "ClosestTime should succeed for an on-curve point");
    Check(t >= 0.0f && t <= 1.0f, "ClosestTime should stay inside [0,1]");
    if (found) {
        const Vector3 onCurve = spline.Evaluate(t);
        Check(Near(onCurve.z, 15.0f, 1.5f),
              "ClosestTime should land near the queried point");
    }

    Vector3 out[8] = {};
    const std::size_t reported =
        spline.QueryRadius(2.0f, std::span<Vector3>(out, 8));
    Check(reported <= 8u, "QueryRadius must not write past the output span");
    Vector3 tiny[2] = {};
    const std::size_t bounded = spline.QueryRadius(50.0f, std::span<Vector3>(tiny, 2));
    Check(bounded >= 2u, "QueryRadius should report the matches it clipped");
    Check(Finite(tiny[0]) && Finite(tiny[1]),
          "QueryRadius clipped writes must stay finite");

    Vector3 a{};
    Vector3 b{};
    spline.GetSegment(0, a, b);
    Check(Finite(a) && Finite(b), "GetSegment should return finite endpoints");

    spline.AddEvent(0.75f, SplineEvent::Type::Explosion);
    spline.AddEvent(0.25f, SplineEvent::Type::SpawnNPC);
    const std::vector<SplineEvent> events = spline.Events();
    Check(events.size() == 2u, "AddEvent should record both events");

    // D-04 (open): QueryRadius's max_t parameter is ignored by the
    // implementation, so a partial-range query cannot be expressed yet.
    const std::size_t quarter =
        spline.QueryRadius(2.0f, std::span<Vector3>(out, 8), 0.25f);
    CheckOpen(quarter < reported,
              "D-04: QueryRadius(max_t) must restrict results to the range");
    (void)quarter;
}

} // namespace

int main() {
    TestReHumanSanitizeRejectsNonFinite();
    TestReHumanSanitizeClampsFiniteRange();
    TestReHumanDeterminism();
    TestVehicleHandlingDeterminismAndClamp();
    TestProjectSerializerRoundTrip();
    TestProjectSerializerRejectsCorruption();
    TestWaterSimulation();
    TestSpatialSpline();

    if (g_failures == 0) {
        std::cout << "v22r_f02: hard checks passed";
        if (g_open == 0) {
            std::cout << " (no open findings).\n";
        } else {
            std::cout << ", " << g_open
                      << " open audit finding(s) still unresolved.\n";
        }
        return 0;
    }

    std::cerr << g_failures << " v22r_f02 check(s) failed.\n";
    return 1;
}

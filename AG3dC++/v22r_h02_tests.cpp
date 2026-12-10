// ============================================================================
// v22r_h02_tests.cpp
//
// Regression tests added during the v22 round-8 review (audit h02).
// Every test targets a defect or contract that was found while reading the
// source dumps; see docs/REVIEW_v22_h02.md for the full report and for the
// path:line citations behind each case.
//
// Conventions follow the rest of the suite: a Check()/Near() pair, no test
// framework, exit code 0 only when everything passes.
//
// CMake (add next to the other v22*_tests targets):
//   add_executable(v22r_h02_tests v22r_h02_tests.cpp)
//   target_link_libraries(v22r_h02_tests PRIVATE ProjectSerializer
//                          AtmosphereSystem ReHuman)
// ============================================================================

#include "src/Core/Math/AGMath.h"
#include "src/Core/EngineSettings/EngineSettings.h"
#include "src/Core/ProjectSerializer/ProjectSerializer.h"
#include "src/Environment/Atmosphere/TimeCycle.h"
#include "src/Environment/Atmosphere/WeatherSystem.h"
#include "src/Characters/ReHuman/ReHumanPhysics.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool NearVec3(const Vector3& lhs, const Vector3& rhs,
                           float epsilon = 1.0e-4f) {
    return Near(lhs.x, rhs.x, epsilon) && Near(lhs.y, rhs.y, epsilon) &&
           Near(lhs.z, rhs.z, epsilon);
}

[[nodiscard]] std::filesystem::path TempPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

void WriteRaw(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

void AppendU32(std::vector<uint8_t>& bytes, std::uint32_t value) {
    const auto* raw = reinterpret_cast<const uint8_t*>(&value);
    bytes.insert(bytes.end(), raw, raw + sizeof(value));
}

// ---------------------------------------------------------------------------
// 1. Engine RNG contract: seed 0 must be remapped (never left at zero) and two
//    identically seeded generators must produce byte-identical streams.
//    Guards the "one DeterministicRng" determinism rule.
// ---------------------------------------------------------------------------
void TestDeterministicRng() {
    using ag3d::DeterministicRng;

    DeterministicRng zero(0u);
    Check(zero.State() == 0x6D2B79F5u,
          "DeterministicRng(0) must remap the zero seed (engine convention)");

    DeterministicRng a(1234u);
    DeterministicRng b(1234u);
    DeterministicRng c(1235u);
    bool same = true;
    bool differs = false;
    for (int i = 0; i < 64; ++i) {
        const float value = a.NextFloat01();
        if (!Near(value, b.NextFloat01(), 0.0f)) {
            same = false;
        }
        if (!Near(value, c.NextFloat01(), 0.0f)) {
            differs = true;
        }
    }
    Check(same, "identical seeds must produce identical float streams");
    Check(differs, "different seeds must diverge");

    DeterministicRng range(7u);
    for (int i = 0; i < 64; ++i) {
        const int value = range.NextInt(-3, 5);
        Check(value >= -3 && value < 5, "NextInt must stay inside its range");
    }
    DeterministicRng degenerate(7u);
    Check(degenerate.NextInt(5, 5) == 5,
          "NextInt on an empty range must clamp to the lower bound");
}

// ---------------------------------------------------------------------------
// 2. .agproj archive round trip: every typed section must survive
//    BuildArchive -> SaveArchive -> LoadArchive -> ExtractArchiveSections.
// ---------------------------------------------------------------------------
AgprojArchive BuildPopulatedArchive() {
    std::vector<AgprojTerrainChunk> terrain;
    terrain.push_back({{-8.0f, -1.0f, -8.0f}, {8.0f, 3.0f, 8.0f}, 16u});
    terrain.push_back({{0.0f, 0.0f, 0.0f}, {4.0f, 2.0f, 4.0f}, 8u});

    std::vector<AgprojModelRef> models;
    models.push_back({"Assets/box.obj", "Assets/box.agmat",
                      {1.0f, 2.0f, 3.0f}, {0.0f, 90.0f, 0.0f},
                      {1.0f, 1.0f, 1.0f}});

    std::vector<AgprojInteriorZone> interiors;
    AgprojInteriorZone zone;
    zone.id = "lobby";
    zone.preset_type = 2;
    zone.position = {5.0f, 0.0f, -5.0f};
    zone.dimensions = {12.0f, 3.0f, 9.0f};
    zone.rotation = 45.0f;
    zone.prop_overrides["desk"] = Vector3{1.0f, 0.0f, 2.0f};
    interiors.push_back(zone);

    std::vector<AgprojMapIcon> icons;
    icons.push_back({3, "garage", Vector3{-2.0f, 0.0f, 7.0f}, "Garage", 12.5f});

    std::vector<AgprojBuilding> buildings;
    buildings.push_back({"b1", "Assets/tower.obj", Vector3{0.0f, 0.0f, 0.0f},
                         Vector3{0.0f, 15.0f, 0.0f}, Vector3{1.5f, 2.0f, 1.5f},
                         "lobby"});

    std::vector<AgprojSplinePoint> splines;
    for (int i = 0; i < 4; ++i) {
        splines.push_back({Vector3{static_cast<float>(i) * 5.0f, 0.25f,
                                   static_cast<float>(i) * -5.0f},
                           7.5f, 2.0f});
    }

    std::vector<AgprojVehicle> vehicles;
    vehicles.push_back({"v1", "Assets/car.obj", Vector3{10.0f, 0.0f, 10.0f}, 1.57f});

    std::vector<AgprojMission> missions;
    missions.push_back({"m1", "Delivery"});

    std::vector<AgprojAudioBinding> audio;
    audio.push_back({"engine", "Assets/engine.wav", Vector3{0.0f, 1.0f, 0.0f},
                     true});

    EngineSettings settings;
    return ProjectSerializer::BuildArchive(settings, terrain, models, interiors,
                                           icons, buildings, splines, vehicles,
                                           missions, audio);
}

void TestAgprojArchiveRoundTrip() {
    const std::filesystem::path path = TempPath("ag3d_v22h02_roundtrip.agproj");
    const AgprojArchive archive = BuildPopulatedArchive();

    Check(ProjectSerializer::SaveArchive(archive, path.string()),
          "a populated archive must save");
    Check(std::filesystem::exists(path) && std::filesystem::file_size(path) > 12,
          "saved archive must be a non-trivial file");

    AgprojArchive loaded;
    Check(ProjectSerializer::LoadArchive(loaded, path.string()),
          "the saved archive must load");
    Check(loaded.magic == 0x47504A41u, "magic must survive the round trip");
    Check(loaded.version == 2u, "current archives must report version 2");

    AgprojProjectData data;
    Check(ProjectSerializer::ExtractArchiveSections(loaded, data),
          "every section must decode");

    Check(data.terrain_chunks.size() == 2, "terrain chunk count must survive");
    if (data.terrain_chunks.size() == 2) {
        Check(NearVec3(data.terrain_chunks[0].min_corner,
                       Vector3{-8.0f, -1.0f, -8.0f}),
              "first terrain chunk minimum corner must survive");
        Check(data.terrain_chunks[0].resolution == 16u,
              "terrain resolution must survive");
        Check(NearVec3(data.terrain_chunks[1].max_corner,
                       Vector3{4.0f, 2.0f, 4.0f}),
              "second terrain chunk maximum must survive");
    }

    Check(data.model_refs.size() == 1, "model ref must survive");
    if (!data.model_refs.empty()) {
        Check(data.model_refs[0].model_path == "Assets/box.obj",
              "model path must survive");
        Check(data.model_refs[0].agmat_path == "Assets/box.agmat",
              "agmat path must survive");
        Check(NearVec3(data.model_refs[0].transform_rotation,
                       Vector3{0.0f, 90.0f, 0.0f}),
              "model rotation must survive");
    }

    Check(data.interiors.size() == 1, "interior zone must survive");
    if (!data.interiors.empty()) {
        Check(data.interiors[0].id == "lobby", "interior id must survive");
        Check(data.interiors[0].preset_type == 2, "preset type must survive");
        Check(data.interiors[0].prop_overrides.size() == 1,
              "prop overrides must survive");
        Check(NearVec3(data.interiors[0].prop_overrides["desk"],
                       Vector3{1.0f, 0.0f, 2.0f}),
              "prop override value must survive");
    }

    Check(data.map_icons.size() == 1, "map icon must survive");
    Check(data.buildings.size() == 1, "building must survive");
    Check(data.splines.size() == 4, "spline point count must survive");
    if (!data.splines.empty()) {
        Check(Near(data.splines.back().width, 7.5f, 1.0e-4f),
              "spline width must survive");
    }
    Check(data.vehicles.size() == 1, "vehicle must survive");
    if (!data.vehicles.empty()) {
        Check(Near(data.vehicles[0].heading, 1.57f, 1.0e-4f),
              "vehicle heading must survive");
    }
    Check(data.missions.size() == 1 && data.missions[0].name == "Delivery",
          "mission must survive");
    Check(data.audio_bindings.size() == 1 &&
              data.audio_bindings[0].loop_enabled,
          "audio binding must survive");

    // Section payloads must be individually addressable.
    const uint8_t* payload = nullptr;
    uint32_t payloadSize = 0;
    Check(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::Vehicles,
                                                payload, payloadSize),
          "vehicles section must be addressable");
    Check(payload != nullptr && payloadSize > 4,
          "vehicles payload must carry data");

    // An absent section is valid and must not be reported as corruption.
    AgprojProjectData spare;
    AgprojArchive emptyArchive;
    Check(ProjectSerializer::ExtractArchiveSections(emptyArchive, spare),
          "an archive with no sections must decode as 'all empty'");
    Check(spare.terrain_chunks.empty(), "no terrain section means no chunks");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ---------------------------------------------------------------------------
// 3. EngineSettings payload contract. BuildArchive() serializes settings into
//    a fixed 256-byte stack buffer, so the payload helper must refuse a buffer
//    that cannot hold the struct instead of truncating it silently.
// ---------------------------------------------------------------------------
void TestEngineSettingsPayloadContract() {
    constexpr uint32_t kStackBufferBytes = 256u;
    const uint32_t actualSize = sizeof(EngineSettings);

    std::printf("INFO: sizeof(EngineSettings) = %u bytes\n", actualSize);
    std::printf("INFO: BuildArchive() stack buffer = %u bytes\n",
                kStackBufferBytes);

    // A too-small buffer must be refused, and must not be written to.
    uint8_t guard[kStackBufferBytes];
    for (uint32_t i = 0; i < kStackBufferBytes; ++i) {
        guard[i] = 0xABu;
    }
    EngineSettings settings;
    const uint32_t refused =
        ProjectSerializer::SerializeEngineSettingsPayload(settings, guard, 4u);
    Check(refused == 0u, "SerializeEngineSettingsPayload must refuse a 4-byte buffer");
    for (uint32_t i = 0; i < kStackBufferBytes; ++i) {
        if (guard[i] != 0xABu) {
            Check(false, "a refused serialize must not touch the caller buffer");
            break;
        }
    }

    // A large-enough buffer must round-trip bit-exactly.
    if (actualSize <= kStackBufferBytes) {
        std::vector<uint8_t> buffer(actualSize + 16u, 0u);
        const uint32_t written = ProjectSerializer::SerializeEngineSettingsPayload(
            settings, buffer.data(), static_cast<uint32_t>(buffer.size()));
        Check(written == actualSize, "serialize must report sizeof(EngineSettings)");
        EngineSettings restored;
        const uint32_t read = ProjectSerializer::DeserializeEngineSettingsPayload(
            buffer.data(), static_cast<uint32_t>(buffer.size()), restored);
        Check(read == actualSize, "deserialize must report sizeof(EngineSettings)");
        Check(std::memcmp(&settings, &restored, actualSize) == 0,
              "EngineSettings must round-trip bit-exactly");
        Check(ProjectSerializer::DeserializeEngineSettingsPayload(
                  buffer.data(), actualSize - 1u, restored) == 0u,
              "deserialize must refuse a short buffer");
    } else {
        Check(false,
              "sizeof(EngineSettings) exceeds the 256-byte BuildArchive stack "
              "buffer: BuildArchive() silently drops the settings section");
    }
}

// ---------------------------------------------------------------------------
// 4. Malformed archives must be rejected without crashing or hanging.
// ---------------------------------------------------------------------------
void TestAgprojRejectsMalformedInput() {
    const std::uint32_t kMagic = 0x47504A41u;

    // (a) empty / short files.
    const std::filesystem::path empty = TempPath("ag3d_v22h02_empty.agproj");
    WriteRaw(empty, {});
    AgprojArchive archive;
    Check(!ProjectSerializer::LoadArchive(archive, empty.string()),
          "an empty file must be rejected");
    WriteRaw(empty, {0x41, 0x4A, 0x50, 0x47, 0x02, 0x00});
    Check(!ProjectSerializer::LoadArchive(archive, empty.string()),
          "an 11-byte file must be rejected");

    // (b) bad magic.
    std::vector<uint8_t> badMagic;
    AppendU32(badMagic, 0xDEADBEEFu);
    AppendU32(badMagic, 2u);
    AppendU32(badMagic, 0u);
    WriteRaw(empty, badMagic);
    Check(!ProjectSerializer::LoadArchive(archive, empty.string()),
          "a wrong magic must be rejected");

    // (c) unknown version.
    std::vector<uint8_t> future;
    AppendU32(future, kMagic);
    AppendU32(future, 3u);
    AppendU32(future, 0u);
    WriteRaw(empty, future);
    Check(!ProjectSerializer::LoadArchive(archive, empty.string()),
          "an unknown version must be rejected");

    // (d) section table truncated (count larger than the file can hold).
    std::vector<uint8_t> truncatedTable;
    AppendU32(truncatedTable, kMagic);
    AppendU32(truncatedTable, 2u);
    AppendU32(truncatedTable, 64u);
    AppendU32(truncatedTable, 1u);   // one of the 64 entries that never arrive
    AppendU32(truncatedTable, 0u);
    AppendU32(truncatedTable, 0u);
    WriteRaw(empty, truncatedTable);
    Check(!ProjectSerializer::LoadArchive(archive, empty.string()),
          "a truncated section table must be rejected");

    // (e) section id out of range.
    std::vector<uint8_t> badSection;
    AppendU32(badSection, kMagic);
    AppendU32(badSection, 2u);
    AppendU32(badSection, 1u);
    AppendU32(badSection, 99u);      // >= AgprojSection::Count
    AppendU32(badSection, 0u);
    AppendU32(badSection, 4u);
    AppendU32(badSection, 0u);
    AppendU32(badSection, 0u);
    AppendU32(badSection, 0u);
    WriteRaw(empty, badSection);
    Check(!ProjectSerializer::LoadArchive(archive, empty.string()),
          "an out-of-range section id must be rejected");

    // (f) section range beyond the payload.
    std::vector<uint8_t> badRange;
    AppendU32(badRange, kMagic);
    AppendU32(badRange, 2u);
    AppendU32(badRange, 1u);
    AppendU32(badRange, static_cast<uint32_t>(AgprojSection::Terrain));
    AppendU32(badRange, 4096u);      // past a 4-byte payload
    AppendU32(badRange, 64u);
    AppendU32(badRange, 0u);
    AppendU32(badRange, 0u);
    AppendU32(badRange, 0u);
    WriteRaw(empty, badRange);
    Check(!ProjectSerializer::LoadArchive(archive, empty.string()),
          "a section range outside the payload must be rejected");

    std::error_code ec;
    std::filesystem::remove(empty, ec);
}

// ---------------------------------------------------------------------------
// 5. Count-prefixed payloads must be bounded by the payload size, so a forged
//    .agproj cannot force a multi-gigabyte reserve().
// ---------------------------------------------------------------------------
void TestAgprojPayloadCountingIsBounded() {
    const std::uint32_t kMagic = 0x47504A41u;

    // A Terrain section whose declared element count is 0xFFFFFFFF but whose
    // payload is only four bytes long must be refused, not reserved.
    std::vector<uint8_t> hostile;
    AppendU32(hostile, kMagic);
    AppendU32(hostile, 2u);
    AppendU32(hostile, 1u);
    AppendU32(hostile, static_cast<uint32_t>(AgprojSection::Terrain));
    AppendU32(hostile, 0u);           // offset
    AppendU32(hostile, 4u);           // size
    AppendU32(hostile, 0xFFFFFFFFu);  // declared element count

    const std::filesystem::path path = TempPath("ag3d_v22h02_hostile.agproj");
    WriteRaw(path, hostile);

    AgprojArchive archive;
    Check(ProjectSerializer::LoadArchive(archive, path.string()),
          "the archive header itself is well formed");
    AgprojProjectData data;
    Check(!ProjectSerializer::ExtractArchiveSections(archive, data),
          "an impossible element count must be rejected");
    Check(data.terrain_chunks.empty(),
          "a rejected section must leave no partially decoded elements");

    // A section whose payload claims a huge string length must also be refused.
    std::vector<uint8_t> hostileString;
    AppendU32(hostileString, kMagic);
    AppendU32(hostileString, 2u);
    AppendU32(hostileString, 1u);
    AppendU32(hostileString, static_cast<uint32_t>(AgprojSection::Models));
    AppendU32(hostileString, 0u);
    AppendU32(hostileString, 8u);
    AppendU32(hostileString, 1u);             // one model ref
    AppendU32(hostileString, 0x7FFFFFFFu);    // absurd path length
    WriteRaw(path, hostileString);
    Check(ProjectSerializer::LoadArchive(archive, path.string()),
          "the string archive header is well formed");
    Check(!ProjectSerializer::ExtractArchiveSections(archive, data),
          "an absurd string length must be rejected");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ---------------------------------------------------------------------------
// 6. Time cycle: identical tuning must produce bit-identical state, and the
//    24-hour sweep must stay finite and self-consistent.
// ---------------------------------------------------------------------------
void TestTimeCycleDeterminism() {
    using namespace ag3d::environment;

    TimeCycleTuning tuning;
    tuning.latitudeDegrees = 40.0f;
    tuning.longitudeDegrees = -75.0f;
    tuning.dayOfYear = 172;
    tuning.hoursPerSecond = 0.25f;
    tuning.startHour = 6.0f;
    tuning.starIntensity = 1.0f;

    const TimeCycle reference(tuning);
    const TimeCycleState want = reference.Evaluate(13.37f);

    TimeCycle cycle(tuning);
    for (int i = 0; i < 240; ++i) {
        const TimeCycleState got = cycle.Evaluate(13.37f);
        if (got.sunElevationDegrees != want.sunElevationDegrees ||
            got.sunAzimuthDegrees != want.sunAzimuthDegrees ||
            got.moonPhase != want.moonPhase ||
            got.zenithColor.r != want.zenithColor.r ||
            got.fogDensity != want.fogDensity ||
            got.exposureEV != want.exposureEV ||
            got.contrast != want.contrast) {
            Check(false, "Evaluate() must be a pure function of the hour");
            break;
        }
    }

    // Wrap-around behaviour.
    TimeCycle wrapper(tuning);
    wrapper.SetHour(25.0f);
    Check(Near(wrapper.Hour(), 1.0f), "SetHour must wrap into the day");
    wrapper.AdvanceHours(-2.0f);
    Check(Near(wrapper.Hour(), 23.0f), "AdvanceHours must wrap backwards");
    const TimeCycleState before = wrapper.Update(0.0f);
    Check(Near(before.hour, 23.0f), "a zero delta must not move the clock");
    const TimeCycleState after = static_cast<TimeCycleState>(wrapper.Update(-5.0f));
    Check(Near(after.hour, 23.0f), "a negative delta must not move the clock backwards");

    // 24-hour sweep: everything finite, fog ordered, directions normalized.
    const TimeCycleState sweepBase = reference.Evaluate(0.0f);
    (void)sweepBase;
    for (int step = 0; step <= 96; ++step) {
        const float hour = static_cast<float>(step) * 0.25f;
        const TimeCycleState state = reference.Evaluate(hour);
        Check(std::isfinite(state.sunElevationDegrees) &&
                  std::isfinite(state.sunDirection.x) &&
                  std::isfinite(state.sunDirection.y) &&
                  std::isfinite(state.sunDirection.z),
              "sun state must stay finite across the day");
        Check(state.fogEnd > state.fogStart,
              "fog end must stay beyond fog start at every hour");
        Check(state.contrast >= 0.1f, "contrast must keep its lower bound");
        Check(state.moonPhase >= 0.0f && state.moonPhase < 1.0f,
              "moon phase must stay normalized");
        const float sunLength = ag3d::Length(state.sunDirection);
        Check(Near(sunLength, 1.0f, 0.01f),
              "sun direction must stay a unit vector at every hour");
    }
}

// ---------------------------------------------------------------------------
// 7. Weather system: determinism plus clamped wetness / puddle state.
// ---------------------------------------------------------------------------
void TestWeatherDeterminism() {
    using namespace ag3d::environment;

    WeatherSystemTuning tuning;
    tuning.transitionSeconds = 1.0f;
    tuning.lightningMinIntervalSeconds = 0.05f;
    tuning.lightningMaxIntervalSeconds = 0.20f;

    WeatherSystem first(tuning, WeatherPreset::Clear);
    WeatherSystem second(tuning, WeatherPreset::Clear);
    for (int frame = 0; frame < 600; ++frame) {
        const float dt = 1.0f / 60.0f;
        const WeatherState a = first.Update(dt);
        const WeatherState b = second.Update(dt);
        if (a.windGust != b.windGust || a.wetness != b.wetness ||
            a.puddles != b.puddles || a.lightningFlash != b.lightningFlash) {
            Check(false, "two identical weather systems must stay identical");
            break;
        }
        Check(a.windSpeed >= 0.0f && a.windSpeed <= std::max(0.0f, tuning.maxWindSpeed),
              "wind speed must stay inside its tuning clamp");
        Check(a.wetness >= 0.0f && a.wetness <= 1.0f,
              "wetness must stay saturated to [0,1]");
        Check(a.puddles >= 0.0f && a.puddles <= 1.0f,
              "puddles must stay saturated to [0,1]");
        Check(std::isfinite(a.windVector.x) && std::isfinite(a.windVector.y) &&
                  std::isfinite(a.windVector.z),
              "wind vector must stay finite");
    }

    // A preset switch must be deterministic too.
    WeatherSystem third(tuning, WeatherPreset::Clear);
    WeatherSystem fourth(tuning, WeatherPreset::Clear);
    third.SetPreset(WeatherPreset::TropicalStorm);
    fourth.SetPreset(WeatherPreset::TropicalStorm);
    for (int frame = 0; frame < 120; ++frame) {
        const WeatherState a = third.Update(1.0f / 60.0f);
        const WeatherState b = fourth.Update(1.0f / 60.0f);
        if (a.transitionAlpha != b.transitionAlpha || a.wetness != b.wetness) {
            Check(false, "preset transitions must be deterministic");
            break;
        }
        Check(a.wetness <= 1.0f, "storm wetness must stay saturated");
    }
}

// ---------------------------------------------------------------------------
// 8. Secondary motion: the spring must stay bounded and finite under extreme
//    inputs (large dt, huge wind), which is the guard against pose NaNs.
// ---------------------------------------------------------------------------
void TestSecondaryMotionStaysBounded() {
    using ag3d::rehuman::ReHumanSecondaryMotion;

    ReHumanSecondaryMotion motion;
    motion.Reset(Vector3{0.0f, 0.1f, 0.0f});
    const Vector3 rest = motion.Offset();

    const Vector3 heavyWind{-80.0f, 120.0f, 60.0f};
    const Vector3 fastAnchor{40.0f, -30.0f, 25.0f};
    for (int step = 0; step < 400; ++step) {
        const float dt = (step % 7 == 0) ? 1.0f : 1.0f / 60.0f;
        motion.Step(dt, fastAnchor, heavyWind, 18.0f, 6.0f);
        const Vector3 offset = motion.Offset();
        Check(std::isfinite(offset.x) && std::isfinite(offset.y) &&
                  std::isfinite(offset.z),
              "secondary motion offset must stay finite");
        Check(std::abs(offset.x) <= 0.35f + 1.0e-6f &&
                  std::abs(offset.y) <= 0.35f + 1.0e-6f &&
                  std::abs(offset.z) <= 0.35f + 1.0e-6f,
              "secondary motion must stay inside its 0.35 m clamp");
    }

    ReHumanSecondaryMotion relaxed;
    relaxed.Reset(Vector3{0.25f, -0.25f, 0.25f});
    relaxed.Step(0.0f, Vector3{}, Vector3{}, 18.0f, 6.0f);
    Check(NearVec3(relaxed.Offset(), Vector3{0.25f, -0.25f, 0.25f}),
          "a zero delta must leave the spring untouched");
    relaxed.Step(-1.0f, Vector3{}, Vector3{}, 18.0f, 6.0f);
    Check(NearVec3(relaxed.Offset(), Vector3{0.25f, -0.25f, 0.25f}),
          "a negative delta must leave the spring untouched");

    Check(NearVec3(rest, Vector3{0.0f, 0.1f, 0.0f}),
          "Reset must expose the rest offset");
}

} // namespace

int main() {
    TestDeterministicRng();
    TestAgprojArchiveRoundTrip();
    TestEngineSettingsPayloadContract();
    TestAgprojRejectsMalformedInput();
    TestAgprojPayloadCountingIsBounded();
    TestTimeCycleDeterminism();
    TestWeatherDeterminism();
    TestSecondaryMotionStaysBounded();

    if (g_failures == 0) {
        std::cout << "All v22 round-8 (h02) tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " v22 round-8 (h02) test(s) failed.\n";
    return 1;
}






// =============================================================================
// v22r_b05_tests.cpp
// AG3D v22r_b05 - Core engine audit tests (read-only audit suite).
// Covers src/Core: Math, EngineSettings, SceneSerializer, ProjectSerializer,
// SpatialSpline, RockstarCamera.
// Checks: determinism, hash/RNG golden stability, serialization version
// compat, OOB in parsers, buffer safety.
// Self-contained: own main(), no test framework.
// =============================================================================

#include "src/Core/Math/AGMath.h"
#include "src/Core/EngineSettings/EngineSettings.h"
#include "src/Core/EngineSettings/v22/QualityPresets.h"
#include "src/Core/SceneSerializer.h"
#include "src/Core/ProjectSerializer/ProjectSerializer.h"
#include "src/Core/Spline/SpatialSpline.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\\n";
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// Golden data (independently computed reference model).
constexpr std::uint32_t kGoldenRngU32[10] = {
    0x87985AA5u, 0x155B24A3u, 0x4820F4C4u, 0x81B3AC98u, 0x703A0788u,
    0x29A8E24Du, 0x89CA4F1Du, 0xC5186E29u, 0xD37862A7u, 0x3AB14B11u,
};

constexpr std::uint32_t kGoldenRngF32[10] = {
    0x3F07985Au, 0x3DAAD920u, 0x3E9041E8u, 0x3F01B3ACu, 0x3EE0740Eu,
    0x3E26A388u, 0x3F09CA4Fu, 0x3F45186Eu, 0x3F537862u, 0x3E6AC52Cu,
};

constexpr std::uint32_t kGoldenRngZeroSeedFirst  = 0x40AEC71Fu;
constexpr std::uint32_t kGoldenRngZeroSeedSecond = 0x91E00C19u;
constexpr std::uint32_t kGoldenRngZeroSeedThird  = 0x9C0FE128u;

constexpr std::uint32_t kGoldenHash32Inputs[4]  = {0u, 1u, 0x12345678u, 0xFFFFFFFFu};
constexpr std::uint32_t kGoldenHash32Outputs[4] = {
    0x00000000u, 0x688990C0u, 0xF5E71C96u, 0x6768824Au,
};

constexpr std::uint32_t kGoldenCombineSeeds[4]  = {0u, 1u, 0x12345678u, 0xDEADBEEFu};
constexpr std::uint32_t kGoldenCombineValues[4] = {0u, 2u, 0x9ABCDEF0u, 0x0BADF00Du};
constexpr std::uint32_t kGoldenCombineOutputs[4] = {
    0x01FCE552u, 0xA7BD535Eu, 0xE291A0CDu, 0x9BDFA5E7u,
};

constexpr std::uint32_t kGoldenHashToFloatInputs[4]  = {0u, 1u, 0x12345678u, 0xFFFFFFFFu};
constexpr std::uint32_t kGoldenHashToFloatBits[4] = {
    0x00000000u, 0x00000000u, 0x3D91A2B0u, 0x3F7FFFFFu,
};

std::uint32_t ReadU32Le(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8u) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16u) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24u);
}

std::uint64_t ReadU64Le(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i)
        value |= static_cast<std::uint64_t>(bytes[offset + i]) << (8u * i);
    return value;
}

bool ReadFileBytes(const std::filesystem::path& path, std::vector<std::uint8_t>& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size < 0) return false;
    file.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(size));
    if (!out.empty())
        file.read(reinterpret_cast<char*>(out.data()), size);
    return static_cast<bool>(file);
}

bool WriteFileBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    if (!bytes.empty())
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(file);
}

} // namespace

// =============================================================================
// 1. DeterministicRng golden stream
// =============================================================================
static void TestDeterministicRngGoldenStream() {
    {
        ag3d::DeterministicRng rng(0x12345678u);
        for (int i = 0; i < 10; ++i) {
            const std::uint32_t value = rng.NextUInt32();
            Check(value == kGoldenRngU32[i], "DeterministicRng uint32 golden stream");
            if (value != kGoldenRngU32[i]) {
                std::cerr << "  rng uint32[" << i << "] = 0x" << std::hex << value" << std::dec << "\\n";
            }
        }
    }

    {
        ag3d::DeterministicRng rng(0x12345678u);
        for (int i = 0; i < 10; ++i) {
            const float value = rng.NextFloat01();
            const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
            Check(bits == kGoldenRngF32[i], "DeterministicRng float golden stream");
            if (bits != kGoldenRngF32[i]) {
                std::cerr << "  rng float[" << i << "] bits = 0x" << std::hex << bits" << std::dec << "\\n";
            }
        }
    }

    {
        ag3d::DeterministicRng rng(0xA5A5A5A5u);
        bool ok = true;
        for (int i = 0; i < 10; ++i) {
            const std::uint32_t value = rng.NextUInt32();
            ok = ok && (value == kGoldenRngU32B[i]);
        }
        Check(ok, "DeterministicRng second seed stream");
    }

    {
        ag3d::DeterministicRng rng(0u);
        Check(rng.State() == 0x6D2B79F5u, "seed 0 remapped to 0x6D2B79F5");
        Check(rng.NextUInt32() == kGoldenRngZeroSeedFirst, "seed 0 first output");
        Check(rng.NextUInt32() == kGoldenRngZeroSeedSecond, "seed 0 second output");
        Check(rng.NextUInt32() == kGoldenRngZeroSeedThird, "seed 0 third output");
    }

    {
        ag3d::DeterministicRng a(0x12345678u);
        ag3d::DeterministicRng b(0x12345678u);
        bool identical = true;
        for (int i = 0; i < 32; ++i)
            identical = identical && (a.NextUInt32() == b.NextUInt32());
        Check(identical, "two rngs with the same seed produce identical streams");

        ag3d::DeterministicRng c(0x12345678u);
        static_cast<void>(c.NextUInt32());
        static_cast<void>(c.NextUInt32());
        const std::uint32_t saved = c.State();
        const std::uint32_t expected = c.NextUInt32();
        c.SetState(saved);
        Check(c.State() == saved, "SetState restores the state");
        Check(c.NextUInt32() == expected, "SetState resumes the same stream");

        ag3d::DeterministicRng zero(0u);
        zero.SetState(0u);
        Check(zero.State() == 0x6D2B79F5u, "SetState(0) is remapped as well");
    }

    {
        ag3d::DeterministicRng rng(7u);
        bool intRangeOk = true;
        bool floatRangeOk = true;
        for (int i = 0; i < 256; ++i) {
            const int value = rng.NextInt(3, 11);
            intRangeOk = intRangeOk && (value >= 3 && value < 11);
            const float f = rng.NextFloat01();
            floatRangeOk = floatRangeOk && (f >= 0.0f && f < 1.0f);
            const float r = rng.NextRange(-2.0f, 5.0f);
            floatRangeOk = floatRangeOk && (r >= -2.0f && r <= 5.0f);
        }
        Check(intRangeOk, "NextInt stays inside [min, max)");
        Check(floatRangeOk, "NextFloat01 / NextRange stay inside their ranges");
        Check(rng.NextInt(4, 4) == 4, "NextInt with empty span returns min");
    }
}

// =============================================================================
// 2. Hashing: Hash32 / HashCombine / HashToFloat01
// =============================================================================
static void TestHashDeterminism() {
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t value = ag3d::Hash32(kGoldenHash32Inputs[i]);
        Check(value == kGoldenHash32Outputs[i], "Hash32 golden value");
        Check(ag3d::Hash32(kGoldenHash32Inputs[i]) == value, "Hash32 deterministic");
    }
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t value =
            ag3d::HashCombine(kGoldenCombineSeeds[i], kGoldenCombineValues[i]);
        Check(value == kGoldenCombineOutputs[i], "HashCombine golden value");
        Check(ag3d::HashCombine(kGoldenCombineSeeds[i], kGoldenCombineValues[i]) == value,
              "HashCombine deterministic");
    }
    Check(ag3d::HashCombine(1u, 2u) != ag3d::HashCombine(2u, 1u),
          "HashCombine depends on argument order");
    Check(ag3d::HashCombine(0u, 0u) != ag3d::Hash32(0u),
          "HashCombine does not degenerate to plain Hash32");
    for (int i = 0; i < 4; ++i) {
        const float value = ag3d::HashToFloat01(kGoldenHashToFloatInputs[i]);
        const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
        Check(bits == kGoldenHashToFloatBits[i], "HashToFloat01 golden bits");
        Check(value >= 0.0f && value < 1.0f, "HashToFloat01 inside [0,1)");
    }
}

// =============================================================================
// 3. ApproxEqual contract
// =============================================================================
static void TestApproxEqual() {
    Check(ag3d::ApproxEqual(1.0f, 1.0f), "ApproxEqual accepts identical values");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-5f), "ApproxEqual default epsilon 1e-4");
    Check(!ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f), "ApproxEqual rejects larger deltas");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f, 1.0e-3f), "ApproxEqual honours custom epsilon");
    Check(ag3d::ApproxEqual(0.0f, 1.0e-4f), "ApproxEqual epsilon inclusive");
    Check(!ag3d::ApproxEqual(0.0f, std::nextafter(1.0e-4f, 2.0f)), "ApproxEqual epsilon inclusive boundary");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f) == ag3d::ApproxEqual(1.0f + 5.0e-4f, 1.0f),
          "ApproxEqual symmetric");
}

// =============================================================================
// 4. Vector3 / math primitives (deterministic, finite)
// =============================================================================
static void TestMathPrimitives() {
    const ag3d::Vector3 v{1.0f, 2.0f, 3.0f};
    Check(ag3d::IsFinite(v), "Vector3 IsFinite");
    Check(Near(ag3d::Length(v), std::sqrt(14.0f)), "Vector3 Length");
    Check(Near(ag3d::Dot(v, v), 14.0f), "Vector3 Dot");
    Check(ag3d::Normalize(v).x > 0.0f && ag3d::Normalize(v).y > 0.0f && ag3d::Normalize(v).z > 0.0f,
          "Vector3 Normalize positive components");
    Check(Near(ag3d::Length(ag3d::Normalize(v)), 1.0f, 1.0e-4f), "Vector3 Normalize unit length");
    Check(ag3d::Saturate(-0.5f) == 0.0f && ag3d::Saturate(0.5f) == 0.5f && ag3d::Saturate(2.0f) == 1.0f,
          "Saturate clamps to [0,1]");
    Check(Near(ag3d::WrapAngle(ag3d::kTwoPi), 0.0f, 1.0e-5f), "WrapAngle wraps full turn to 0");
    Check(Near(ag3d::DegreesToRadians(180.0f), ag3d::kPi, 1.0e-5f), "DegreesToRadians(180) == pi");

    const ag3d::Aabb box{{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}};
    Check(box.Contains({0.0f, 0.0f, 0.0f}), "Aabb Contains center");
    Check(!box.Contains({2.0f, 0.0f, 0.0f}), "Aabb Contains rejects outside");
    Check(box.Overlaps(box), "Aabb Overlaps self");
}

// =============================================================================
// 5. EngineSettings: valid save/load round-trip
// =============================================================================
static void TestEngineSettingsRoundTrip() {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "ag3d_core_audit_settings.ini";

    EngineSettings s = DefaultEngineSettings();
    s.rendering.fov = 88.0f;
    s.shadows.cascade_count = 3;
    s.physics.fixed_time_step = 1.0f / 60.0f;
    s.grass.max_grass_patches = 7777;

    Check(SaveEngineSettings(s, path.string()), "SaveEngineSettings succeeds");

    EngineSettings loaded;
    Check(LoadEngineSettings(loaded, path.string()), "LoadEngineSettings succeeds");
    Check(loaded.rendering.fov == 88.0f, "EngineSettings round-trip fov");
    Check(loaded.shadows.cascade_count == 3, "EngineSettings round-trip cascade_count");
    Check(loaded.physics.fixed_time_step == 1.0f / 60.0f, "EngineSettings round-trip fixed_time_step");
    Check(loaded.grass.max_grass_patches == 7777, "EngineSettings round-trip max_grass_patches");

    fs::remove(path);
}

// =============================================================================
// 6. QualityPresets: values, clamping, serialize/parse round-trip, golden hash
// =============================================================================
static void TestQualityPresets() {
    using namespace ag3d::settings::v22;

    for (int t = 0; t < kQualityTierCount; ++t) {
        const QualityPreset& p = GetQualityPreset(static_cast<QualityTier>(t));
        Check(p.frameBudgetMs >= kMinFrameBudgetMs && p.frameBudgetMs <= kMaxFrameBudgetMs,
              "preset frame budget in bounds");
        Check(IsPowerOfTwo(p.shadowResolution), "preset shadow resolution pow2");
        Check(p.shadowResolution >= kMinShadowResolution && p.shadowResolution <= kMaxShadowResolution,
              "preset shadow resolution in [256,4096]");
        Check(p.cloudRaymarchSteps >= kMinCloudRaymarchSteps && p.cloudRaymarchSteps <= kMaxCloudRaymarchSteps,
              "preset cloud steps in bounds");
        Check(p.waterSteps >= kMinWaterSteps && p.waterSteps <= kMaxWaterSteps,
              "preset water steps in bounds");
        Check(p.foliageDensity >= 0.0f && p.foliageDensity <= 1.0f, "preset foliage density in [0,1]");
        Check(p.grassClumps >= 0 && p.grassClumps <= kMaxGrassClumps, "preset grass clumps in bounds");
        Check(p.drsMinScale >= 0.0f && p.drsMinScale <= 1.0f, "preset drs scale in [0,1]");
    }

    const QualityPreset& low  = GetQualityPreset(QualityTier::Low);
    const QualityPreset& med  = GetQualityPreset(QualityTier::Medium);
    const QualityPreset& high = GetQualityPreset(QualityTier::High);
    const QualityPreset& sx   = GetQualityPreset(QualityTier::SeriesX);
    Check(low.shadowResolution < med.shadowResolution &&
          med.shadowResolution < high.shadowResolution &&
          high.shadowResolution < sx.shadowResolution, "shadow resolution ordering");
    Check(low.foliageDensity < med.foliageDensity &&
          med.foliageDensity < high.foliageDensity &&
          high.foliageDensity < sx.foliageDensity, "foliage density ordering");
    Check(DefaultQualityPreset().name == std::string("Medium"), "default preset is Medium");
    Check(GetQualityPreset(static_cast<QualityTier>(99)).name == std::string("Medium"),
          "unknown tier falls back to Medium");

    for (int t = 0; t < kQualityTierCount; ++t) {
        const QualityPreset& original = GetQualityPreset(static_cast<QualityTier>(t));
        const std::string text = SerializeQualityPreset(original);
        QualityPreset parsed;
        Check(ParseQualityPreset(text, parsed), "ParseQualityPreset accepts built-in serialization");
        Check(std::string(parsed.name) == std::string(original.name), "round-trip name");
        Check(parsed.frameBudgetMs == original.frameBudgetMs, "round-trip frameBudgetMs");
        Check(parsed.shadowResolution == original.shadowResolution, "round-trip shadowResolution");
        Check(parsed.cloudRaymarchSteps == original.cloudRaymarchSteps, "round-trip cloudRaymarchSteps");
        Check(parsed.waterSteps == original.waterSteps, "round-trip waterSteps");
        Check(Near(parsed.foliageDensity, original.foliageDensity), "round-trip foliageDensity");
        Check(parsed.grassClumps == original.grassClumps, "round-trip grassClumps");
        Check(parsed.aoEnabled == original.aoEnabled, "round-trip aoEnabled");
        Check(parsed.bloomEnabled == original.bloomEnabled, "round-trip bloomEnabled");
        Check(Near(parsed.drsMinScale, original.drsMinScale), "round-trip drsMinScale");
        Check(parsed.vsync == original.vsync, "round-trip vsync");
    }

    QualityPreset fallback;
    Check(!TryGetQualityPreset("NoSuchTier", fallback), "unknown preset name returns false");
    Check(fallback.name == std::string("Medium"), "unknown preset name falls back to Medium");

    QualityPreset ci;
    Check(TryGetQualityPreset("SERIESX", ci), "case-insensitive preset lookup");
    Check(ci.name == std::string("SeriesX"), "case-insensitive name resolves to SeriesX");

    QualityPreset nasty;
    nasty.frameBudgetMs = std::numeric_limits<float>::quiet_NaN();
    nasty.shadowResolution = 99999;
    nasty.foliageDensity = 5.0f;
    const QualityPreset clamped = ClampToPhysicalBounds(nasty);
    Check(clamped.frameBudgetMs == kMinFrameBudgetMs, "clamp NaN budget to min");
    Check(clamped.shadowResolution == kMaxShadowResolution, "clamp oversized shadow res to max");
    Check(clamped.foliageDensity == 1.0f, "clamp density to 1.0");

    std::string medText = SerializeQualityPreset(DefaultQualityPreset());
    std::uint64_t fnv = 0xcbf29ce484222325ULL;
    for (char c : medText) {
        fnv ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        fnv *= 0x100000001b3ULL;
    }
    const std::uint64_t kExpectedGoldenHash = 0x298C7AE3349E4912ULL;
    Check(fnv == kExpectedGoldenHash, "QualityPreset golden hash pinned");
    (void)kExpectedGoldenHash;
}

// =============================================================================
// 7. SceneSerializer (AGSC): version compat, round-trip, OOB rejection
// =============================================================================
static void TestSceneSerializer() {
    using namespace ag3d::core;
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "ag3d_core_audit_scene";
    const fs::path scenePath = base.string() + ".AGSC";
    const fs::path badPath = base.string() + "_bad.AGSC";
    const fs::path futurePath = base.string() + "_future.AGSC";
    std::string error;

    SceneDocument source;
    source.terrain.width = 5000.0f;
    source.terrain.depth = 6000.0f;
    source.terrain.resolution = 2;
    source.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    source.terrain.splatmap.resize(256u * 256u, {0.5f, 0.2f, 0.3f, 1.0f});
    source.water.exists = true;
    source.water.sizeX = 5000.0f;
    source.water.sizeZ = 6000.0f;
    source.water.paint.resize(128u * 128u, {0.1f, 0.2f, 0.3f, 1.0f});
    source.environment.windSpeed = 4.0f;
    source.entities.push_back({});
    source.entities[0].name = "Oak";
    source.entities[0].sourcePath = "Models/oak.obj";
    source.entities[0].position = {2.0f, 3.0f, 4.0f};
    source.entities[0].hasMaterialContainer = true;
    source.entities[0].containerType = 2;

    Check(SaveScene(source, scenePath, error), "SaveScene succeeds");

    std::vector<std::uint8_t> bytes;
    Check(ReadFileBytes(scenePath, bytes), "AGSC file readable");
    Check(bytes.size() >= kAgscHeaderBytes, "AGSC full header present");
    if (bytes.size() >= kAgscHeaderBytes) {
        bool magicOk = true;
        for (std::size_t i = 0; i < 8; ++i) magicOk = magicOk && (bytes[i] == kAgscMagic[i]);
        Check(magicOk, "AGSC magic");
        Check(ReadU32Le(bytes, 8) == kExpectedAgscVersion, "AGSC version == 4");
        Check(ReadU64Le(bytes, 12) == bytes.size() - kAgscHeaderBytes, "AGSC payload size matches");
    }

    SceneDocument loaded;
    Check(LoadScene(loaded, scenePath, error), "LoadScene succeeds");
    Check(loaded.terrain.width == 5000.0f, "AGSC round-trip terrain width");
    Check(loaded.terrain.heightmap == source.terrain.heightmap, "AGSC round-trip heightmap");
    Check(loaded.entities.size() == 1, "AGSC round-trip entity count");
    Check(loaded.entities[0].name == "Oak", "AGSC round-trip entity name");
    Check(loaded.entities[0].position[2] == 4.0f, "AGSC round-trip entity z");

    {
        std::vector<std::uint8_t> future = bytes;
        future[8] = static_cast<std::uint8_t>(kExpectedAgscVersion + 1u);
        future[9] = 0; future[10] = 0; future[11] = 0;
        Check(WriteFileBytes(futurePath, future), "future AGSC writable");
        SceneDocument rejected;
        Check(!LoadScene(rejected, futurePath, error), "unknown AGSC version rejected");
    }

    {
        std::vector<std::uint8_t> truncated = {kAgscMagic[0], kAgscMagic[1]};
        Check(WriteFileBytes(badPath, truncated), "truncated AGSC writable");
        SceneDocument rejected;
        rejected.cameraYaw = 42.0f;
        Check(!LoadScene(rejected, badPath, error), "truncated AGSC rejected");
        Check(rejected.cameraYaw == 42.0f, "truncated load leaves target untouched");
    }

    fs::remove(scenePath);
    fs::remove(badPath);
    fs::remove(futurePath);
}

// =============================================================================
// 8. ProjectSerializer (AGPROJ): version compat, round-trip, buffer safety
// =============================================================================
static void TestProjectSerializer() {
    using namespace ProjectSerializer;
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "ag3d_core_audit_project";
    const fs::path archivePath = base.string() + ".agproj";
    const fs::path futurePath = base.string() + "_future.agproj";

    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 91.0f;

    const std::vector<AgprojTerrainChunk> terrain = {{{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    const std::vector<AgprojModelRef> models = {
        {"Models/oak.obj", "Models/oak.agmat", {1.0f, 2.0f, 3.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    const std::vector<AgprojInteriorZone> interiors = {
        {"zone_1", 2, {5.0f, 0.0f, 6.0f}, {8.0f, 3.0f, 9.0f}, 0.25f, {}}};
    const std::vector<AgprojMapIcon> icons = {{3, "icon_1", {7.0f, 8.0f, 9.0f}, "Shop", 0.5f}};
    const std::vector<AgprojBuilding> buildings = {
        {"bld_1", "Models/house.obj", {10.0f, 0.0f, 11.0f}, {0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f}, "zone_1"}};
    const std::vector<AgprojSplinePoint> splines = {{{12.0f, 0.0f, 13.0f}, 7.5f, 0.0f}};
    const std::vector<AgprojVehicle> vehicles = {{"veh_1", "Models/car.obj", {16.0f, 0.0f, 17.0f}, 1.25f}};
    const std::vector<AgprojMission> missions = {{"m_1", "Delivery"}};
    const std::vector<AgprojAudioBinding> audio = {{"engine", "Audio/engine.wav", {18.0f, 0.0f, 19.0f}, true}};

    const AgprojArchive archive = BuildArchive(
        settings, terrain, models, interiors, icons, buildings, splines, vehicles, missions, audio);
    Check(archive.magic == kExpectedAgprojMagic, "AGPROJ magic == 'AGPJ'"\);
    Check(archive.version == kExpectedAgprojVersion, "AGPROJ version == 2");
    Check(archive.section_count == archive.sections.size(), "AGPROJ section count matches table");
    Check(archive.section_count == 10u, "AGPROJ carries 10 sections");

    Check(SaveArchive(archive, archivePath.string()), "SaveArchive succeeds");

    std::vector<std::uint8_t> bytes;
    Check(ReadFileBytes(archivePath, bytes), "AGPROJ file readable");
    Check(bytes.size() >= 12u, "AGPROJ header present");
    if (bytes.size() >= 12u) {
        Check(ReadU32Le(bytes, 0) == kExpectedAgprojMagic, "AGPROJ on-disk magic");
        Check(ReadU32Le(bytes, 4) == kExpectedAgprojVersion, "AGPROJ on-disk version");
        Check(ReadU32Le(bytes, 8) == archive.section_count, "AGPROJ on-disk section count");
    }

    AgprojArchive loaded;
    Check(LoadArchive(loaded, archivePath.string()), "LoadArchive succeeds");
    Check(loaded.magic == kExpectedAgprojMagic && loaded.version == kExpectedAgprojVersion,
          "AGPROJ round-trip magic + version");

    AgprojProjectData parsed;
    Check(ExtractArchiveSections(loaded, parsed), "ExtractArchiveSections succeeds");
    Check(parsed.terrain_chunks.size() == 1 && parsed.terrain_chunks[0].resolution == 128u,
          "AGPROJ terrain section round-trips");
    Check(parsed.model_refs.size() == 1 && parsed.model_refs[0].model_path == "Models/oak.obj",
          "AGPROJ model section round-trips");
    Check(parsed.buildings.size() == 1 && parsed.buildings[0].id == "bld_1",
          "AGPROJ building section round-trips");

    {
        std::vector<std::uint8_t> future = bytes;
        future[4] = static_cast<std::uint8_t>(kExpectedAgprojVersion + 1u);
        future[5] = 0; future[6] = 0; future[7] = 0;
        Check(WriteFileBytes(futurePath, future), "future AGPROJ writable");
        AgprojArchive rejected;
        Check(!LoadArchive(rejected, futurePath.string()), "unknown AGPROJ version rejected");
    }

    Check(sizeof(EngineSettings) <= 256, "EngineSettings must fit in the 256-byte BuildArchive buffer");

    fs::remove(archivePath);
    fs::remove(futurePath);
}

// =============================================================================
// 9. SpatialSpline: determinism, evaluate/tangent, 2-point degenerate case
// =============================================================================
static void TestSpatialSpline() {
    using namespace ag3d::spline;

    std::vector<Vector3> points = {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 0.0f}};
    SpatialSpline spline(points);
    Check(spline.SegmentCount() > 0, "spline has segments");

    SpatialSpline splineB(points);
    bool identical = true;
    for (int i = 0; i < 100; ++i) {
        const float t = static_cast<float>(i) / 99.0f;
        const Vector3 p1 = spline.Evaluate(t);
        const Vector3 p2 = splineB.Evaluate(t);
        identical = identical && Near(p1.x, p2.x) && Near(p1.y, p2.y) && Near(p1.z, p2.z);
        const Vector3 ta = spline.Tangent(t);
        const Vector3 tb = splineB.Tangent(t);
        identical = identical && Near(ta.x, tb.x) && Near(ta.y, tb.y) && Near(ta.z, tb.z);
    }
    Check(identical, "SpatialSpline deterministic for identical inputs");

    const Vector3 start = spline.Evaluate(0.0f);
    const Vector3 end   = spline.Evaluate(1.0f);
    Check(Near(start.x, 0.0f) && Near(start.y, 0.0f) && Near(start.z, 0.0f),
          "spline Evaluate(0) == first control point");
    Check(Near(end.x, 10.0f) && Near(end.y, 10.0f) && Near(end.z, 0.0f),
          "spline Evaluate(1) == last control point");

    std::vector<Vector3> twoPoints = {{0.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f}};
    SpatialSpline twoPointSpline(twoPoints);
    const Vector3 mid = twoPointSpline.Evaluate(0.5f);
    Check(Near(mid.x, 2.5f) && Near(mid.y, 0.0f) && Near(mid.z, 0.0f),
          "2-point spline midpoint is halfway");

    float t = 0.0f;
    Check(twoPointSpline.ClosestTime({2.5f, 0.0f, 0.0f}, t), "ClosestTime finds point on spline");
    Check(Near(t, 0.5f, 0.1f), "ClosestTime t near 0.5 for midpoint");

    SpatialSpline eventSpline(points);
    eventSpline.AddEvent(0.5f, SplineEvent::Type::SpawnNPC);
    const auto events = eventSpline.Events();
    Check(events.size() == 1, "AddEvent records one event");
}

// =============================================================================
// 10. RockstarCamera: header compiles (methods declared but not defined in .cpp)
// =============================================================================
static void TestRockstarHeaderCompiles() {
    RockstarCameraSettings cfg;
    Check(cfg.distance == 10.0f, "RockstarCameraSettings default distance");
    Check(cfg.min_distance == 3.0f, "RockstarCameraSettings default min_distance");
    Check(cfg.max_distance == 20.0f, "RockstarCameraSettings default max_distance");
    Check(cfg.fov_target == 75.0f, "RockstarCameraSettings default fov_target");
}

// =============================================================================
// 11. Cross-module RNG divergence (determinism audit V1/V3):
//     AGMath.h DeterministicRng maps seed 0 -> 0x6D2B79F5. PCG local Rng
//     (BuildingGenerator.cpp) maps seed 0 -> 0x9e3779b9u. Same seed, different
//     stream across modules - a cross-module determinism inconsistency.
//     This test pins the AGMath.h convention.
// =============================================================================
static void TestCrossModuleRngConvention() {
    ag3d::DeterministicRng zero(0u);
    Check(zero.State() == 0x6D2B79F5u, "AGMath DeterministicRng seed 0 -> 0x6D2B79F5");
}

constexpr std::uint32_t kGoldenRngU32B[10] = {
    0x3330A88Du, 0xE202683Du, 0x4FB6685Fu, 0xD504E921u, 0x4C3D4B11u,
    0x4EBC2E7Eu, 0xA502F327u, 0x97ABBC14u, 0xE500CC00u, 0x6C96FA40u,
};

} // namespace

int main() {
    TestDeterministicRngGoldenStream();
    TestHashDeterminism();
    TestApproxEqual();
    TestMathPrimitives();
    TestEngineSettingsRoundTrip();
    TestQualityPresets();
    TestSceneSerializer();
    TestProjectSerializer();
    TestSpatialSpline();
    TestRockstarHeaderCompiles();
    TestCrossModuleRngConvention();

    if (g_failures == 0) {
        std::cout << "All v22r_b05 Core audit tests passed.\\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_b05 Core audit test(s) failed.\\n";
    return 1;
}


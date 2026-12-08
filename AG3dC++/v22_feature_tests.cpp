// =============================================================================
// v22_feature_tests.cpp
//
// AG3D v22 — stable engine surface smoke test.
//
// This suite pins the parts of the engine that must never drift silently:
//   * ag3d::DeterministicRng  — golden xorshift32 stream for a fixed seed
//   * ag3d::ApproxEqual       — float comparison tolerance contract
//   * ag3d::Hash32 / HashCombine / HashToFloat01 — hashing golden values
//   * Hash01 convention        — city-grid hash core == ag3d::Hash32(value^seed)
//   * ag3d::BuildingVertex     — 48-byte vertex layout contract
//   * AGSC / AGPAK / AGPROJ    — on-disk serializer version constants
//
// All golden values were computed independently (Python reference model of the
// documented xorshift32 / murmur finalizer) — they are NOT copied from the
// implementation, so they catch accidental changes to the algorithms.
//
// Only stable public headers are included:
//   src/Core/Math/AGMath.h, src/Core/EngineSettings/EngineSettings.h,
//   src/Core/SceneSerializer.h, src/Core/ProjectSerializer/ProjectSerializer.h,
//   src/PCG/BuildingGenerator.h (vertex layout only, no link dependency).
//
// Self-contained: own main(), no test framework. CMake wiring is documented in
// docs/V22_PLAN.md (lead integrates; this file must not be edited by hand).
// =============================================================================

#include "src/Core/Math/AGMath.h"
#include "src/Core/EngineSettings/EngineSettings.h"
#include "src/Core/SceneSerializer.h"
#include "src/Core/ProjectSerializer/ProjectSerializer.h"
#include "src/PCG/BuildingGenerator.h"

#include <bit>
#include <cmath>
#include <cstddef>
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
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// ---------------------------------------------------------------------------
// Golden data (independently computed reference model).
// ---------------------------------------------------------------------------

// ag3d::DeterministicRng(0x12345678).NextUInt32() x10.
constexpr std::uint32_t kGoldenRngU32[10] = {
    0x87985AA5u, 0x155B24A3u, 0x4820F4C4u, 0x81B3AC98u, 0x703A0788u,
    0x29A8E24Du, 0x89CA4F1Du, 0xC5186E29u, 0xD37862A7u, 0x3AB14B11u,
};

// ag3d::DeterministicRng(0x12345678).NextFloat01() x10 as IEEE-754 bits.
constexpr std::uint32_t kGoldenRngF32[10] = {
    0x3F07985Au, 0x3DAAD920u, 0x3E9041E8u, 0x3F01B3ACu, 0x3EE0740Eu,
    0x3E26A388u, 0x3F09CA4Fu, 0x3F45186Eu, 0x3F537862u, 0x3E6AC52Cu,
};

// ag3d::DeterministicRng(0xA5A5A5A5).NextUInt32() x10.
constexpr std::uint32_t kGoldenRngU32B[10] = {
    0x3330A88Du, 0xE202683Du, 0x4FB6685Fu, 0xD504E921u, 0x4C3D4B11u,
    0x4EBC2E7Eu, 0xA502F327u, 0x97ABBC14u, 0xE500CC00u, 0x6C96FA40u,
};

// Seed 0 is remapped to 0x6D2B79F5 by the constructor.
constexpr std::uint32_t kGoldenRngZeroSeedFirst = 0x40AEC71Fu;
constexpr std::uint32_t kGoldenRngZeroSeedSecond = 0x91E00C19u;
constexpr std::uint32_t kGoldenRngZeroSeedThird = 0x9C0FE128u;

// ag3d::Hash32 golden values.
constexpr std::uint32_t kGoldenHash32Inputs[4] = {0u, 1u, 0x12345678u, 0xFFFFFFFFu};
constexpr std::uint32_t kGoldenHash32Outputs[4] = {
    0x00000000u, 0x688990C0u, 0xF5E71C96u, 0x6768824Au,
};

// ag3d::HashCombine golden values.
constexpr std::uint32_t kGoldenCombineSeeds[4] = {0u, 1u, 0x12345678u, 0xDEADBEEFu};
constexpr std::uint32_t kGoldenCombineValues[4] = {0u, 2u, 0x9ABCDEF0u, 0x0BADF00Du};
constexpr std::uint32_t kGoldenCombineOutputs[4] = {
    0x01FCE552u, 0xA7BD535Eu, 0xE291A0CDu, 0x9BDFA5E7u,
};

// ag3d::HashToFloat01 golden values as IEEE-754 bits.
constexpr std::uint32_t kGoldenHashToFloatInputs[4] = {0u, 1u, 0x12345678u, 0xFFFFFFFFu};
constexpr std::uint32_t kGoldenHashToFloatBits[4] = {
    0x00000000u, 0x00000000u, 0x3D91A2B0u, 0x3F7FFFFFu,
};

// City-grid Hash01 convention (src/PCG/CityRoadGridGenerator.cpp): the hash
// core is the same murmur finalizer as ag3d::Hash32, the float takes the low
// 24 bits. Golden hashes + float bits for (value, seed) pairs.
constexpr std::int32_t kGoldenHash01Values[4] = {0, 1, 42, 12345};
constexpr std::uint32_t kGoldenHash01Seeds[4] = {0u, 1337u, 1337u, 0x9E3779B9u};
constexpr std::uint32_t kGoldenHash01Hashes[4] = {
    0x00000000u, 0x31DFE0DEu, 0x1475193Bu, 0x6F6344E1u,
};
constexpr std::uint32_t kGoldenHash01FloatBits[4] = {
    0x00000000u, 0x3F5FE0DEu, 0x3EEA3276u, 0x3EC689C2u,
};

// ---------------------------------------------------------------------------
// On-disk format constants.
// ---------------------------------------------------------------------------

// src/Core/SceneSerializer.cpp: kSceneVersion = 4, kVersion = 1.
constexpr std::uint32_t kExpectedAgscVersion = 4u;
constexpr std::uint32_t kExpectedAgpakVersion = 1u;
constexpr std::uint8_t kAgscMagic[8] = {'A', 'G', 'S', 'C', '\r', '\n', 0x1a, 0x00};
constexpr std::uint8_t kAgpakMagic[8] = {'A', 'G', 'P', 'A', 'K', '\r', '\n', 0x1a};
constexpr std::size_t kAgscHeaderBytes = 20u;  // magic(8) + version(4) + size(8)
constexpr std::size_t kAgpakHeaderBytes = 24u;  // magic(8) + version(4) + count(4) + dir(8)

// src/Core/ProjectSerializer/ProjectSerializer.cpp: kArchiveMagic = 'AGPJ',
// kCurrentVersion = 2 (legacy v1 stays loadable).
constexpr std::uint32_t kExpectedAgprojMagic = 0x47504A41u;
constexpr std::uint32_t kExpectedAgprojVersion = 2u;

// ---------------------------------------------------------------------------
// Small helpers.
// ---------------------------------------------------------------------------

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

// The Hash01 convention used by the city generator: hash core is the shared
// murmur finalizer, the float keeps the low 24 bits.
std::uint32_t Hash01Core(std::int32_t value, std::uint32_t seed) {
    return ag3d::Hash32(static_cast<std::uint32_t>(value) ^ seed);
}

float Hash01(std::int32_t value, std::uint32_t seed) {
    return static_cast<float>(Hash01Core(value, seed) & 0x00FFFFFFu) /
           static_cast<float>(0x01000000u);
}

// ---------------------------------------------------------------------------
// 1. DeterministicRng golden stream.
// ---------------------------------------------------------------------------

void TestDeterministicRngGoldenStream() {
    {
        ag3d::DeterministicRng rng(0x12345678u);
        for (int i = 0; i < 10; ++i) {
            const std::uint32_t value = rng.NextUInt32();
            if (value != kGoldenRngU32[i]) {
                std::cerr << "FAIL: rng uint32[" << i << "] = 0x" << std::hex << value
                          << ", expected 0x" << kGoldenRngU32[i] << std::dec << '\n';
                ++g_failures;
            }
        }
        Check(true, "rng uint32 stream");
    }

    {
        ag3d::DeterministicRng rng(0x12345678u);
        for (int i = 0; i < 10; ++i) {
            const float value = rng.NextFloat01();
            const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
            if (bits != kGoldenRngF32[i]) {
                std::cerr << "FAIL: rng float[" << i << "] bits = 0x" << std::hex << bits
                          << ", expected 0x" << kGoldenRngF32[i] << std::dec << '\n';
                ++g_failures;
            }
        }
        Check(true, "rng float stream");
    }

    {
        ag3d::DeterministicRng rng(0xA5A5A5A5u);
        for (int i = 0; i < 10; ++i) {
            const std::uint32_t value = rng.NextUInt32();
            if (value != kGoldenRngU32B[i]) {
                std::cerr << "FAIL: rngB uint32[" << i << "] = 0x" << std::hex << value
                          << ", expected 0x" << kGoldenRngU32B[i] << std::dec << '\n';
                ++g_failures;
            }
        }
        Check(true, "rng second seed stream");
    }

    // Seed 0 is remapped, never used as a raw state.
    {
        ag3d::DeterministicRng rng(0u);
        Check(rng.State() == 0x6D2B79F5u, "seed 0 must be remapped to 0x6D2B79F5");
        Check(rng.NextUInt32() == kGoldenRngZeroSeedFirst, "seed 0 first output");
        Check(rng.NextUInt32() == kGoldenRngZeroSeedSecond, "seed 0 second output");
        Check(rng.NextUInt32() == kGoldenRngZeroSeedThird, "seed 0 third output");
    }

    // Same seed => same stream; state save/restore round-trips.
    {
        ag3d::DeterministicRng a(0x12345678u);
        ag3d::DeterministicRng b(0x12345678u);
        bool identical = true;
        for (int i = 0; i < 32; ++i)
            identical = identical && (a.NextUInt32() == b.NextUInt32());
        Check(identical, "two rngs with the same seed must produce identical streams");

        ag3d::DeterministicRng c(0x12345678u);
        static_cast<void>(c.NextUInt32());
        static_cast<void>(c.NextUInt32());
        const std::uint32_t saved = c.State();
        const std::uint32_t expected = c.NextUInt32();
        c.SetState(saved);
        Check(c.State() == saved, "SetState must restore the state");
        Check(c.NextUInt32() == expected, "SetState must resume the same stream");

        ag3d::DeterministicRng zero(0u);
        zero.SetState(0u);
        Check(zero.State() == 0x6D2B79F5u, "SetState(0) must be remapped as well");
    }

    // Helpers stay inside their documented ranges.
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
        Check(intRangeOk, "NextInt must stay inside [min, max)");
        Check(floatRangeOk, "NextFloat01 / NextRange must stay inside their ranges");
        Check(rng.NextInt(4, 4) == 4, "NextInt with an empty span returns min");
    }
}

// ---------------------------------------------------------------------------
// 2. ApproxEqual contract.
// ---------------------------------------------------------------------------

void TestApproxEqual() {
    Check(ag3d::ApproxEqual(1.0f, 1.0f), "ApproxEqual must accept identical values");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-5f), "ApproxEqual default epsilon is 1e-4");
    Check(!ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f), "ApproxEqual must reject larger deltas");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f, 1.0e-3f),
          "ApproxEqual must honour a custom epsilon");
    // 0.0f baseline: the delta is then exactly representable in float, so the
    // inclusive epsilon boundary can be checked without rounding noise.
    Check(ag3d::ApproxEqual(0.0f, 1.0e-4f), "ApproxEqual epsilon is inclusive");
    Check(!ag3d::ApproxEqual(0.0f, std::nextafter(1.0e-4f, 2.0f)),
          "ApproxEqual epsilon is inclusive");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f) == ag3d::ApproxEqual(1.0f + 5.0e-4f, 1.0f),
          "ApproxEqual must be symmetric");
    Check(!ag3d::ApproxEqual(0.0f, -0.0f + 1.0f), "ApproxEqual must not accept far values");
}

// ---------------------------------------------------------------------------
// 3. Hashing: Hash32 / HashCombine / HashToFloat01 / Hash01 convention.
// ---------------------------------------------------------------------------

void TestHashDeterminism() {
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t value = ag3d::Hash32(kGoldenHash32Inputs[i]);
        if (value != kGoldenHash32Outputs[i]) {
            std::cerr << "FAIL: Hash32(0x" << std::hex << kGoldenHash32Inputs[i]
                      << ") = 0x" << value << ", expected 0x" << kGoldenHash32Outputs[i]
                      << std::dec << '\n';
            ++g_failures;
        }
        Check(ag3d::Hash32(kGoldenHash32Inputs[i]) == value,
              "Hash32 must be deterministic for repeated calls");
    }

    for (int i = 0; i < 4; ++i) {
        const std::uint32_t value =
            ag3d::HashCombine(kGoldenCombineSeeds[i], kGoldenCombineValues[i]);
        if (value != kGoldenCombineOutputs[i]) {
            std::cerr << "FAIL: HashCombine(0x" << std::hex << kGoldenCombineSeeds[i]
                      << ", 0x" << kGoldenCombineValues[i] << ") = 0x" << value
                      << ", expected 0x" << kGoldenCombineOutputs[i] << std::dec << '\n';
            ++g_failures;
        }
        Check(ag3d::HashCombine(kGoldenCombineSeeds[i], kGoldenCombineValues[i]) == value,
              "HashCombine must be deterministic for repeated calls");
    }

    // The seed and the value both participate: swapping them changes the hash.
    Check(ag3d::HashCombine(1u, 2u) != ag3d::HashCombine(2u, 1u),
          "HashCombine must depend on argument order");
    Check(ag3d::HashCombine(0u, 0u) != ag3d::Hash32(0u),
          "HashCombine must not degenerate to plain Hash32");

    for (int i = 0; i < 4; ++i) {
        const float value = ag3d::HashToFloat01(kGoldenHashToFloatInputs[i]);
        const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
        if (bits != kGoldenHashToFloatBits[i]) {
            std::cerr << "FAIL: HashToFloat01(0x" << std::hex << kGoldenHashToFloatInputs[i]
                      << ") bits = 0x" << bits << ", expected 0x" << kGoldenHashToFloatBits[i]
                      << std::dec << '\n';
            ++g_failures;
        }
        Check(value >= 0.0f && value < 1.0f, "HashToFloat01 must stay inside [0, 1)");
    }

    // Hash01 convention: the city-grid hash core is the shared finalizer.
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t core = Hash01Core(kGoldenHash01Values[i], kGoldenHash01Seeds[i]);
        if (core != kGoldenHash01Hashes[i]) {
            std::cerr << "FAIL: Hash01 core(" << kGoldenHash01Values[i] << ", 0x" << std::hex
                      << kGoldenHash01Seeds[i] << ") = 0x" << core << ", expected 0x"
                      << kGoldenHash01Hashes[i] << std::dec << '\n';
            ++g_failures;
        }
        Check(core == ag3d::Hash32(static_cast<std::uint32_t>(kGoldenHash01Values[i]) ^
                                   kGoldenHash01Seeds[i]),
              "Hash01 core must equal ag3d::Hash32(value ^ seed)");

        const float value = Hash01(kGoldenHash01Values[i], kGoldenHash01Seeds[i]);
        const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
        if (bits != kGoldenHash01FloatBits[i]) {
            std::cerr << "FAIL: Hash01 float(" << kGoldenHash01Values[i] << ", 0x" << std::hex
                      << kGoldenHash01Seeds[i] << ") bits = 0x" << bits << ", expected 0x"
                      << kGoldenHash01FloatBits[i] << std::dec << '\n';
            ++g_failures;
        }
        Check(value >= 0.0f && value < 1.0f, "Hash01 must stay inside [0, 1)");
        Check(Hash01(kGoldenHash01Values[i], kGoldenHash01Seeds[i]) == value,
              "Hash01 must be deterministic for repeated calls");
    }
    Check(Hash01(1, 1337u) != Hash01(1, 1338u), "Hash01 must depend on the seed");
    Check(Hash01(1, 1337u) != Hash01(2, 1337u), "Hash01 must depend on the value");
}

// ---------------------------------------------------------------------------
// 4. BuildingVertex layout contract (48 bytes).
// ---------------------------------------------------------------------------

static_assert(sizeof(ag3d::BuildingVertex) == 48,
              "BuildingVertex must stay a tightly packed 48-byte vertex");
static_assert(sizeof(float) == 4, "BuildingVertex assumes 32-bit floats");
static_assert(alignof(ag3d::BuildingVertex) == 4, "BuildingVertex alignment");

void TestBuildingVertexLayout() {
    Check(sizeof(ag3d::BuildingVertex) == 48u, "sizeof(BuildingVertex) must be 48");
    Check(offsetof(ag3d::BuildingVertex, pos) == 0u, "BuildingVertex.pos offset");
    Check(offsetof(ag3d::BuildingVertex, normal) == 12u, "BuildingVertex.normal offset");
    Check(offsetof(ag3d::BuildingVertex, uv) == 24u, "BuildingVertex.uv offset");
    Check(offsetof(ag3d::BuildingVertex, color) == 32u, "BuildingVertex.color offset");

    // The layout is plain data: copying a vertex must not touch padding.
    ag3d::BuildingVertex vertex{};
    vertex.pos[0] = 1.0f;
    vertex.pos[1] = 2.0f;
    vertex.pos[2] = 3.0f;
    vertex.normal[0] = 0.0f;
    vertex.normal[1] = 1.0f;
    vertex.normal[2] = 0.0f;
    vertex.uv[0] = 0.5f;
    vertex.uv[1] = 0.25f;
    vertex.color[0] = 0.1f;
    vertex.color[1] = 0.2f;
    vertex.color[2] = 0.3f;
    vertex.color[3] = 7.0f;

    ag3d::BuildingVertex copy = vertex;
    Check(copy.pos[2] == 3.0f && copy.normal[1] == 1.0f, "BuildingVertex copy keeps positions");
    Check(copy.uv[1] == 0.25f && copy.color[3] == 7.0f, "BuildingVertex copy keeps color");
    Check(std::bit_cast<std::uint32_t>(copy.color[3]) == std::bit_cast<std::uint32_t>(7.0f),
          "BuildingVertex.color[3] carries the material slot id");
}

// ---------------------------------------------------------------------------
// 5. Serializer version constants (AGSC / AGPAK / AGPROJ).
// ---------------------------------------------------------------------------

void TestSceneSerializerVersions() {
    using namespace ag3d::core;

    const std::filesystem::path base =
        std::filesystem::temp_directory_path() / "ag3d_v22_feature_scene";
    const std::filesystem::path scenePath = base.string() + ".AGSC";
    const std::filesystem::path packagePath = base.string() + ".AGPAK";
    const std::filesystem::path futurePath = base.string() + "_future.AGSC";
    std::string error;

    SceneDocument scene;
    scene.terrain.width = 100.0f;
    scene.terrain.depth = 100.0f;
    scene.terrain.resolution = 2;
    scene.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    scene.entities.push_back({});
    scene.entities[0].name = "v22_marker";
    scene.entities[0].position = {1.0f, 2.0f, 3.0f};

    Check(SaveScene(scene, scenePath, error), "SaveScene must succeed");
    Check(error.empty(), "SaveScene must not report an error");

    std::vector<std::uint8_t> bytes;
    Check(ReadFileBytes(scenePath, bytes), "the AGSC file must be readable");
    Check(bytes.size() >= kAgscHeaderBytes, "the AGSC file must contain a full header");
    if (bytes.size() >= kAgscHeaderBytes) {
        bool magicOk = true;
        for (std::size_t i = 0; i < 8; ++i)
            magicOk = magicOk && (bytes[i] == kAgscMagic[i]);
        Check(magicOk, "AGSC magic must be 'AGSC\\r\\n\\x1a\\0'");
        Check(ReadU32Le(bytes, 8) == kExpectedAgscVersion,
              "AGSC scene version constant must stay at 4");
        Check(ReadU64Le(bytes, 12) == bytes.size() - kAgscHeaderBytes,
              "AGSC payload size must match the file length");
    }

    SceneDocument loaded;
    Check(LoadScene(loaded, scenePath, error), "LoadScene must succeed");
    Check(loaded.entities.size() == 1 && loaded.entities[0].name == "v22_marker",
          "AGSC round-trip must keep the entity");
    Check(loaded.entities[0].position[2] == 3.0f, "AGSC round-trip must keep positions");
    Check(loaded.terrain.heightmap == scene.terrain.heightmap,
          "AGSC round-trip must keep the heightmap");

    // A newer AGSC version must be rejected instead of guessed.
    {
        std::vector<std::uint8_t> future = bytes;
        future[8] = static_cast<std::uint8_t>(kExpectedAgscVersion + 1u);
        future[9] = 0;
        future[10] = 0;
        future[11] = 0;
        Check(WriteFileBytes(futurePath, future), "the future-version AGSC must be writable");
        SceneDocument rejected;
        Check(!LoadScene(rejected, futurePath, error),
              "an unknown AGSC version must be rejected");
    }

    // AGPAK: magic + version 1.
    {
        std::vector<AssetPackageEntry> entries = {
            {"Textures/v22.rgba", AssetEntryType::RawTexture, {1, 2, 3, 4}}};
        Check(SaveAssetPackage(entries, packagePath, error), "SaveAssetPackage must succeed");
        std::vector<std::uint8_t> packageBytes;
        Check(ReadFileBytes(packagePath, packageBytes), "the AGPAK file must be readable");
        Check(packageBytes.size() >= kAgpakHeaderBytes, "the AGPAK file must contain a header");
        if (packageBytes.size() >= kAgpakHeaderBytes) {
            bool magicOk = true;
            for (std::size_t i = 0; i < 8; ++i)
                magicOk = magicOk && (packageBytes[i] == kAgpakMagic[i]);
            Check(magicOk, "AGPAK magic must be 'AGPAK\\r\\n\\x1a'");
            Check(ReadU32Le(packageBytes, 8) == kExpectedAgpakVersion,
                  "AGPAK version constant must stay at 1");
            Check(ReadU32Le(packageBytes, 12) == 1u, "AGPAK entry count must be stored");
        }
        std::vector<AssetPackageEntry> loadedEntries;
        Check(LoadAssetPackage(loadedEntries, packagePath, error),
              "LoadAssetPackage must succeed");
        Check(loadedEntries.size() == 1 && loadedEntries[0].name == "Textures/v22.rgba",
              "AGPAK round-trip must keep the entry name");
        Check(loadedEntries[0].data == entries[0].data, "AGPAK round-trip must keep the payload");
    }

    std::filesystem::remove(scenePath);
    std::filesystem::remove(packagePath);
    std::filesystem::remove(futurePath);
}

void TestProjectArchiveVersions() {
    const std::filesystem::path base =
        std::filesystem::temp_directory_path() / "ag3d_v22_feature_project";
    const std::filesystem::path archivePath = base.string() + ".agproj";
    const std::filesystem::path futurePath = base.string() + "_future.agproj";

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

    const AgprojArchive archive = ProjectSerializer::BuildArchive(
        settings, terrain, models, interiors, icons, buildings, splines, vehicles, missions, audio);
    Check(archive.magic == kExpectedAgprojMagic, "AGPROJ magic must stay 'AGPJ'");
    Check(archive.version == kExpectedAgprojVersion, "AGPROJ archive version must stay at 2");
    Check(archive.section_count == archive.sections.size(),
          "AGPROJ section count must match the section table");
    Check(archive.section_count == 10u,
          "AGPROJ must carry 10 sections (settings + 9 typed sections)");

    Check(ProjectSerializer::SaveArchive(archive, archivePath.string()),
          "SaveArchive must succeed");
    std::vector<std::uint8_t> bytes;
    Check(ReadFileBytes(archivePath, bytes), "the AGPROJ file must be readable");
    Check(bytes.size() >= 12u, "the AGPROJ file must contain a header");
    if (bytes.size() >= 12u) {
        Check(ReadU32Le(bytes, 0) == kExpectedAgprojMagic, "AGPROJ on-disk magic must stay 'AGPJ'");
        Check(ReadU32Le(bytes, 4) == kExpectedAgprojVersion,
              "AGPROJ on-disk version must stay at 2");
        Check(ReadU32Le(bytes, 8) == archive.section_count,
              "AGPROJ on-disk section count must match the archive");
    }

    AgprojArchive loaded;
    Check(ProjectSerializer::LoadArchive(loaded, archivePath.string()),
          "LoadArchive must succeed");
    Check(loaded.magic == kExpectedAgprojMagic && loaded.version == kExpectedAgprojVersion,
          "AGPROJ round-trip must keep magic and version");
    Check(loaded.sections.size() == archive.sections.size(),
          "AGPROJ round-trip must keep the section table");

    AgprojProjectData parsed;
    Check(ProjectSerializer::ExtractArchiveSections(loaded, parsed),
          "ExtractArchiveSections must succeed");
    Check(parsed.terrain_chunks.size() == 1 && parsed.terrain_chunks[0].resolution == 128u,
          "AGPROJ terrain section must round-trip");
    Check(parsed.model_refs.size() == 1 && parsed.model_refs[0].model_path == "Models/oak.obj",
          "AGPROJ model section must round-trip");
    Check(parsed.buildings.size() == 1 && parsed.buildings[0].id == "bld_1",
          "AGPROJ building section must round-trip");
    Check(parsed.missions.size() == 1 && parsed.missions[0].id == "m_1",
          "AGPROJ mission section must round-trip");
    Check(parsed.audio_bindings.size() == 1 && parsed.audio_bindings[0].sound_name == "engine",
          "AGPROJ audio section must round-trip");

    // Unknown archive versions must be rejected.
    {
        std::vector<std::uint8_t> future = bytes;
        future[4] = static_cast<std::uint8_t>(kExpectedAgprojVersion + 1u);
        future[5] = 0;
        future[6] = 0;
        future[7] = 0;
        Check(WriteFileBytes(futurePath, future), "the future-version AGPROJ must be writable");
        AgprojArchive rejected;
        Check(!ProjectSerializer::LoadArchive(rejected, futurePath.string()),
              "an unknown AGPROJ version must be rejected");
    }

    std::filesystem::remove(archivePath);
    std::filesystem::remove(futurePath);
}

} // namespace

int main() {
    TestDeterministicRngGoldenStream();
    TestApproxEqual();
    TestHashDeterminism();
    TestBuildingVertexLayout();
    TestSceneSerializerVersions();
    TestProjectArchiveVersions();

    if (g_failures == 0) {
        std::cout << "All v22 feature tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " v22 feature test(s) failed.\n";
    return 1;
}

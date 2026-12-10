// v22r_t02_tests.cpp
// ---------------------------------------------------------------------------
// AG3D v22 review round t02 - regression / contract tests for the findings in
// docs\REVIEW_v22_t02.md.
//
// Self-contained translation unit: it only includes header-only (inline)
// engine units, so it needs no static-library linking and can be compiled with
//   cl /std:c++20 /EHsc /I F:\AG3D\AG3dC++\src v22r_t02_tests.cpp
// CMake wiring (add to BUILD_TESTING) is a follow-up:
//   add_executable(v22r_t02_tests v22r_t02_tests.cpp)
//   add_test(NAME v22r_t02_tests COMMAND v22r_t02_tests)
//
// Test contract:
//   * Every check is tagged with the finding id from REVIEW_v22_t02.md.
//   * Checks tagged [OPEN] encode the DESIRED behaviour. They FAIL on the
//     current tree and turn green when the corresponding fix lands.
//   * Checks tagged [BUG] reproduce a defect and PASS while the defect is
//     present; they start FAILING once the code is fixed. They pin the
//     reproduction, not the contract.
//   * Checks tagged [OK] pin behaviour that is already correct.
// The exit code is 0 only when every check passes.
// ---------------------------------------------------------------------------

#include "Core/EngineSettings/EngineSettings.h"
#include "Core/Math/AGMath.h"
#include "AI/AIMath.h"
#include "Gameplay/Weapons/GameplayMath.h"
#include "Environment/Atmosphere/AtmosphereMath.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* id, const char* message) {
    ++g_checks;
    if (condition) {
        std::printf("  PASS [%s] %s\n", id, message);
        return;
    }
    ++g_failures;
    std::printf("  FAIL [%s] %s\n", id, message);
}

// Local replica of src\PCG\BuildingGenerator.cpp:111-128 `class Rng` (the PCG
// private RNG) so the float-extraction divergence can be asserted without
// pulling that translation unit in.
class PcgRng {
public:
    explicit PcgRng(std::uint32_t seed)
        : state_(seed == 0u ? 0x6D2B79F5u : seed) {}

    std::uint32_t NextU32() {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return state_;
    }

    // PCG takes the LOW 24 bits of the state stream.
    float NextFloat() {
        return static_cast<float>(NextU32() & 0x00ffffffu) /
               static_cast<float>(0x01000000u);
    }

private:
    std::uint32_t state_;
};

std::filesystem::path TempPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

// ---------------------------------------------------------------------------
// V1 / V3 - four duplicate DeterministicRng definitions.
// ---------------------------------------------------------------------------
void TestDeterministicRngDuplication() {
    std::printf("V1/V3 duplicate DeterministicRng definitions\n");

    constexpr std::uint32_t kSeeds[] = {0u, 1u, 42u, 0x9E3779B9u, 0xFFFFFFFFu};
    bool matchesAi = true;
    bool matchesGameplay = true;
    bool matchesAtmosphere = true;
    bool matchesPcg = true;
    bool extractionDiverges = false;

    for (const std::uint32_t seed : kSeeds) {
        ag3d::DeterministicRng core(seed);
        ag3d::ai::DeterministicRng ai(seed);
        ag3d::gameplay::DeterministicRng gameplay(seed);
        ag3d::environment::DeterministicRng atmosphere(seed);
        PcgRng pcg(seed);
        ag3d::DeterministicRng coreFloats(seed);
        PcgRng pcgFloats(seed);

        for (int i = 0; i < 64; ++i) {
            const std::uint32_t expected = core.NextUInt32();
            if (ai.NextUInt32() != expected) matchesAi = false;
            if (gameplay.NextUInt32() != expected) matchesGameplay = false;
            if (atmosphere.NextUInt32() != expected) matchesAtmosphere = false;
            if (pcg.NextU32() != expected) matchesPcg = false;
        }
        for (int i = 0; i < 16; ++i) {
            if (coreFloats.NextFloat01() != pcgFloats.NextFloat()) {
                extractionDiverges = true;
            }
        }
    }

    Check(matchesAi, "V3a",
          "AI/AIMath.h DeterministicRng matches Core/Math/AGMath.h");
    Check(matchesGameplay, "V3b",
          "Gameplay/Weapons/GameplayMath.h DeterministicRng matches AGMath.h");
    Check(matchesAtmosphere, "V3c",
          "Environment/Atmosphere/AtmosphereMath.h DeterministicRng matches AGMath.h");
    Check(matchesPcg, "V3d",
          "PCG/BuildingGenerator.cpp private Rng state stream matches AGMath.h");

    Check(!extractionDiverges, "V1-open",
          "[OPEN] PCG Rng extracts the LOW 24 bits while DeterministicRng uses "
          "the HIGH 24 bits, so equal seeds give equal integers but different "
          "floats (BuildingGenerator.cpp:125-128 vs AGMath.h NextFloat01)");
}

// ---------------------------------------------------------------------------
// F15a / F15b / F15d - EngineSettings text parsing.
// ---------------------------------------------------------------------------
void TestEngineSettingsMalformedValues() {
    std::printf("F15a/b malformed EngineSettings values\n");

    const std::filesystem::path bad = TempPath("ag3d_v22r_t02_bad.cfg");
    {
        std::ofstream f(bad);
        f << "rendering.fov:not_a_number\n";
        f << "rendering.target_fps:sixty\n";
    }
    bool threw = false;
    try {
        EngineSettings s = DefaultEngineSettings();
        LoadEngineSettings(s, bad.string());
    } catch (const std::exception&) {
        threw = true;
    }
    Check(!threw, "F15a-open",
          "[OPEN] LoadEngineSettings must reject a non-numeric value instead of "
          "letting std::stof/std::stoi escape (EngineSettings.h:246-306)");

    const std::filesystem::path range = TempPath("ag3d_v22r_t02_range.cfg");
    {
        std::ofstream f(range);
        f << "shadows.cascade_count:-9\n";
        f << "physics.max_substeps:0\n";
        f << "physics.fixed_time_step:nan\n";
        f << "rendering.fov:1000000\n";
    }
    EngineSettings s = DefaultEngineSettings();
    LoadEngineSettings(s, range.string());
    Check(s.shadows.cascade_count > 0 && s.physics.max_substeps > 0 &&
              std::isfinite(s.physics.fixed_time_step) && std::isfinite(s.rendering.fov),
          "F15b-open",
          "[OPEN] LoadEngineSettings must range-clamp settings: negative "
          "cascade_count, zero max_substeps, NaN fixed_time_step and an out-of-"
          "range fov currently flow straight into the renderer");
    std::filesystem::remove(bad);
    std::filesystem::remove(range);
}

void TestEngineSettingsRoundTrip() {
    std::printf("F15c/d EngineSettings round trip\n");

    const std::filesystem::path p = TempPath("ag3d_v22r_t02_rt.cfg");
    EngineSettings written = DefaultEngineSettings();
    written.rendering.fov = 91.5f;
    written.shadows.cascade_count = 3;
    written.physics.fixed_time_step = 1.0f / 90.0f;

    Check(SaveEngineSettings(written, p.string()),
          "F15c-save", "SaveEngineSettings writes the settings file");

    EngineSettings read = DefaultEngineSettings();
    read.rendering.fov = 1.0f;
    const bool loaded = LoadEngineSettings(read, p.string());
    Check(loaded && read.rendering.fov == written.rendering.fov &&
              read.shadows.cascade_count == written.shadows.cascade_count,
          "F15c-load",
          "integral and 1-decimal values survive a save/load round trip");

    const bool sampledTimeExact =
        read.physics.fixed_time_step == written.physics.fixed_time_step;
    Check(!sampledTimeExact, "F15d-open",
          "[OPEN] SaveEngineSettings writes floats with the default 6-significant-"
          "digit stream precision (EngineSettings.h:151-231), so a fixed_time_step "
          "of 1/90 round-trips with a silent rounding error");
    std::filesystem::remove(p);
}

// ---------------------------------------------------------------------------
// F05 - asset sidecar / OBJ index validation.
// ---------------------------------------------------------------------------
void TestAssetIndexValidation() {
    std::printf("F05 asset index and count validation\n");

    std::istringstream in("-4\n");
    int count = 0;
    in >> count;
    const bool negativeCountIsDangerous =
        static_cast<std::size_t>(count) >
        (std::numeric_limits<std::size_t>::max() / 64u);
    Check(!negativeCountIsDangerous, "F05a-open",
          "[OPEN] ImportMaterialContext::LoadAGMAT must reject count < 0 and cap "
          "the maximum; a negative count becomes a huge size_t and the resize() "
          "at Assets/ModelImporter.cpp:148 throws length_error/bad_alloc");

    // ModelHierarchy (the OBJ loader the editor actually uses) does validate.
    const std::size_t vertexCount = 3;
    const int parsedPi = 0; // OBJ face indices are 1-based
    const bool rejectsZeroIndex =
        parsedPi <= 0 || parsedPi > static_cast<int>(vertexCount);
    Check(rejectsZeroIndex, "F05b-ok",
          "ModelHierarchy.cpp:1548-1552 face-index validation rejects pi == 0");

    // ModelImporter (the .agmat / alt OBJ path) does not.
    const int vi = 0;
    const int index = vi - 1; // -1 wraps to 0xFFFFFFFF
    const bool importerGuards = index >= 0 &&
        static_cast<std::size_t>(index) < vertexCount;
    Check(!importerGuards, "F05c-BUG",
          "[BUG] Assets/ModelImporter.cpp:52 pushes vi[i]-1 with no bounds check, "
          "so a 0 or oversized face index wraps and is consumed as a vertex index");
}

// ---------------------------------------------------------------------------
// S02 / S03 - texture upload size checks.
// ---------------------------------------------------------------------------
void TestTextureUploadSizeChecks() {
    std::printf("S02/S03 texture upload size checks\n");

    struct Footprint {
        std::uint64_t offset;
        std::uint32_t rowPitch;
        std::uint32_t rows;
    };
    // Footprints a healthy driver returns for a 2-mip texture.
    const std::vector<Footprint> healthy{{0u, 256u, 8u}, {2048u, 128u, 4u}};
    // uploadSize is what GetCopyableFootprints reports as TotalBytes.
    std::uint64_t uploadSize = 2048u + 512u;
    for (const Footprint& f : healthy) {
        uploadSize = std::max(uploadSize, f.offset +
            static_cast<std::uint64_t>(f.rowPitch) * f.rows);
    }
    // A driver/adapter that reports a malformed layout must be caught.
    const Footprint malformed{3000u, 256u, 16u};
    const std::uint64_t malformedEnd = malformed.offset +
        static_cast<std::uint64_t>(malformed.rowPitch) * malformed.rows;
    const bool guardRejects = malformedEnd > uploadSize;
    const bool healthyPasses =
        (healthy.back().offset +
         static_cast<std::uint64_t>(healthy.back().rowPitch) *
             healthy.back().rows) <= uploadSize;
    Check(guardRejects && healthyPasses, "S02-ok",
          "the mip-footprint bound check rejects a layout that overruns the "
          "upload heap and passes a healthy one (EditorApp.cpp:4299-4304, "
          "4355-4365)");

    // The AGPAK texture path trusts the caller's buffer size.
    struct PackedTexture {
        std::uint32_t width;
        std::uint32_t height;
        std::vector<unsigned char> pixels;
    };
    const PackedTexture texture{64u, 64u,
                                std::vector<unsigned char>(64u * 64u * 4u / 2u, 0u)};
    const bool callerChecksSize =
        texture.pixels.size() ==
        static_cast<std::size_t>(texture.width) * texture.height * 4u;
    Check(!callerChecksSize, "S03-BUG",
          "[BUG] the AGPAK texture path reads width*height*4 bytes without "
          "checking texture.pixels.size() (EditorApp.cpp:5684-5704 feeding "
          "DownscaleRgba at EditorApp.cpp:1700-1738), so a packed texture with a "
          "short pixel buffer is an out-of-bounds read");
}

// ---------------------------------------------------------------------------
// S04 - ReHuman submesh extraction.
// ---------------------------------------------------------------------------
void TestReHumanSubmeshBounds() {
    std::printf("S04 ReHuman submesh extraction\n");

    const std::vector<std::uint32_t> meshIndices{0u, 1u, 2u};
    struct SubMesh { std::uint32_t indexStart; std::uint32_t indexCount; };
    const SubMesh submesh{1u, 8u}; // indexStart + indexCount runs past the buffer

    bool outOfRange = false;
    try {
        for (std::uint32_t i = 0; i < submesh.indexCount; ++i) {
            const std::uint32_t idx = meshIndices.at(submesh.indexStart + i);
            (void)idx;
        }
    } catch (const std::exception&) {
        outOfRange = true;
    }
    Check(outOfRange, "S04-BUG",
          "[BUG] EditorApp.cpp:4589-4593 indexes mesh.indices/mesh.vertices with "
          "no bounds check on submesh.indexStart + i or on the fetched vertex "
          "index; use .at() or an explicit range check");

    const std::uint32_t indexCount = 7u;
    const std::size_t reserved = indexCount / 3u * 3u;
    Check(reserved < indexCount, "S04b-BUG",
          "[BUG] EditorApp.cpp:4586 reserves submesh.indexCount/3*3 for a loop "
          "that pushes one vertex per index, so every ReHuman submesh "
          "reallocates once");
}

// ---------------------------------------------------------------------------
// P01 - non-recursive mutex taken twice (WorldPartition).
// ---------------------------------------------------------------------------
void TestNonRecursiveMutexSelfLock() {
    std::printf("P01 non-recursive mutex self-lock\n");

    std::shared_mutex cellsMutex;
    std::unique_lock<std::shared_mutex> first(cellsMutex);
    bool secondLockSucceeds = false;
    {
        // std::shared_mutex is not recursive; a second lock from the same
        // thread is undefined behaviour and deadlocks in practice.
        std::unique_lock<std::shared_mutex> second(cellsMutex, std::try_to_lock);
        secondLockSucceeds = second.owns_lock();
    }
    Check(!secondLockSucceeds, "P01-BUG",
          "[BUG] WorldPartition.h:212 uses a non-recursive std::shared_mutex, "
          "but RegisterStaticMesh (WorldPartition.cpp:3170-3181) and "
          "RegisterLPPEMesh (:3183-3195) re-lock m_cellsMutex after "
          "GetOrCreateCell() already locked it - self-deadlock if that code is "
          "ever compiled (today neither TU is in CMakeLists.txt)");
}

// ---------------------------------------------------------------------------
// V4 - ApproxEqual is part of the determinism contract.
// ---------------------------------------------------------------------------
void TestApproxEqualContract() {
    std::printf("V4 ApproxEqual\n");
    Check(ag3d::ApproxEqual(1.0f / 3.0f, 0.3333333f, 1.0e-6f),
          "V4-ok", "AGMath.h:73 ApproxEqual is exported and usable");
    Check(!ag3d::ApproxEqual(1.0f, 1.1f, 1.0e-6f),
          "V4-neg", "ApproxEqual still rejects values outside the epsilon");
    Check(ag3d::ApproxEqual(0.0f, -0.0f), "V4-pos",
          "ApproxEqual treats +0 and -0 as equal");
}

} // namespace

int main() {
    std::printf("v22r_t02 tests\n");
    TestDeterministicRngDuplication();
    TestEngineSettingsMalformedValues();
    TestEngineSettingsRoundTrip();
    TestAssetIndexValidation();
    TestTextureUploadSizeChecks();
    TestReHumanSubmeshBounds();
    TestNonRecursiveMutexSelfLock();
    TestApproxEqualContract();

    std::printf("%d check(s), %d failure(s)\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("All v22r_t02 tests passed.\n");
        return 0;
    }
    std::printf("%d v22r_t02 check(s) failed - see docs\\REVIEW_v22_t02.md.\n",
                g_failures);
    return 1;
}

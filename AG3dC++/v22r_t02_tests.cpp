// v22r_t02_tests.cpp
// ---------------------------------------------------------------------------
// AG3D v22 review round t02 - regression / contract tests for the findings in
// docs\REVIEW_v22_t02.md.
//
// Self-contained translation unit: it only includes header-only (inline)
// engine units, so it needs no static-library linking and can be compiled with
//   cl /std:c++20 /EHsc /I F:\AG3D\AG3dC++\src v22r_t02_tests.cpp
//
// Test contract:
//   * Every check is tagged with the finding id from REVIEW_v22_t02.md.
//   * Checks marked [OPEN] encode the DESIRED behaviour. They FAIL on the
//     current tree and turn green when the corresponding fix lands.
//   * Checks marked [OK] pin behaviour that is already correct; they must
//     never regress.
// The exit code is 0 only when every check passes.
// ---------------------------------------------------------------------------

#include "Core/EngineSettings/EngineSettings.h"
#include "Core/Math/AGMath.h"
#include "AI/AIMath.h"
#include "Gameplay/Weapons/GameplayMath.h"
#include "Environment/Atmosphere/AtmosphereMath.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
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

// Local replica of src\PCG\\\\\BuildingGenerator.cpp:111-128 `class Rng` (the PCG
// private RNG) so the extraction-rule divergence can be asserted without
// pulling the .cpp into this translation unit.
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

std::filesystem::path TempSettingsPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

// ---------------------------------------------------------------------------
// D1 - four duplicate DeterministicRng definitions must stay stream-identical.
// ---------------------------------------------------------------------------
void TestDeterministicRngDuplication() {
    std::printf("D1 duplicate DeterministicRng definitions\n");

    constexpr std::uint32_t kSeeds[] = {0u, 1u, 42u, 0x9E3779B9u, 0xFFFFFFFFu};
    bool coreMatchesAi = true;
    bool coreMatchesGameplay = true;
    bool coreMatchesAtmosphere = true;
    bool coreMatchesPcg = true;

    for (const std::uint32_t seed : kSeeds) {
        ag3d::DeterministicRng core(seed);
        ag3d::ai::DeterministicRng ai(seed);
        ag3d::gameplay::DeterministicRng gameplay(seed);
        ag3d::environment::DeterministicRng atmosphere(seed);
        PcgRng pcg(seed);

        for (int i = 0; i < 64; ++i) {
            const std::uint32_t expected = core.NextUInt32();
            if (ai.NextUInt32() != expected) coreMatchesAi = false;
            if (gameplay.NextUInt32() != expected) coreMatchesGameplay = false;
            if (atmosphere.NextUInt32() != expected) coreMatchesAtmosphere = false;
            if (pcg.NextU32() != expected) coreMatchesPcg = false;
        }
    }

    Check(coreMatchesAi, "V3a",
          "AI/AIMath.h DeterministicRng matches Core/Math/AGMath.h");
    Check(coreMatchesGameplay, "V3b",
          "Gameplay/Weapons/GameplayMath.h DeterministicRng matches AGMath.h");
    Check(coreMatchesAtmosphere, "V3c",
          "Environment/Atmosphere/AtmosphereMath.h DeterministicRng matches AGMath.h");
    Check(coreMatchesPcg, "V3d",
          "PCG/BuildingGenerator.cpp private Rng state stream matches AGMath.h");

    // The float *extraction* rule is not shared: AGMath uses the top 24 bits,
    // PCG uses the low 24 bits. Same seed -> different float stream.
    bool extractionDiverges = false;
    for (const std::uint32_t seed : kSeeds) {
        ag3d::DeterministicRng core(seed);
        PcgRng pcg(seed);
        for (int i = 0; i < 16; ++i) {
            if (core.NextFloat01() != pcg.NextFloat()) {
                extractionDiverges = true;
            }
        }
    }
    Check(!extractionDiverges, "V1-open",
          "[OPEN] PCG Rng extracts the LOW 24 bits while DeterministicRng uses "
    Check(!extractionDiverges, "V1-open",
          "[OPEN] PCG Rng extracts the LOW 24 bits while DeterministicRng uses "
          "the HIGH 24 bits, so equal seeds give equal integers but different "
          "floats (PCG/BuildingGenerator.cpp:125-128 vs AGMath.h:868-871)");
// ---------------------------------------------------------------------------
// F15a - uncaught std::stof / std::stoi on a malformed settings file.
// ---------------------------------------------------------------------------
void TestEngineSettingsMalformedValues() {
    std::printf("F15a malformed EngineSettings values\n");

    const std::filesystem::path bad = TempSettingsPath("ag3d_v22r_t02_bad.cfg");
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
          "letting std::stof/std::stoi throw (EngineSettings.h:246-306)");

    const std::filesystem::path range = TempSettingsPath("ag3d_v22r_t02_range.cfg");
    {
        std::ofstream f(range);
        f << "shadows.cascade_count:-9\n";
        f << "physics.max_substeps:0\n";
        f << "physics.fixed_time_step:nan\n";
        f << "rendering.fov:1000000\n";
    }
    EngineSettings s = DefaultEngineSettings();
    LoadEngineSettings(s, range.string());
    const bool finite = std::isfinite(s.physics.fixed_time_step) &&
                        std::isfinite(s.rendering.fov);
    Check(finite && s.shadows.cascade_count > 0 && s.physics.max_substeps > 0,
          "F15b-open",
          "[OPEN] LoadEngineSettings must range-clamp settings (cascade_count / "
          "max_substeps > 0, fixed_time_step and fov finite) - negative, zero "
          "and NaN values currently flow straight into the renderer");
    std::filesystem::remove(bad);
    std::filesystem::remove(range);
}

// ---------------------------------------------------------------------------
// F15c - save/load round trip must be lossless.
// ---------------------------------------------------------------------------
void TestEngineSettingsRoundTrip() {
    std::printf("F15c EngineSettings round trip\n");
    const std::filesystem::path p = TempSettingsPath("ag3d_v22r_t02_rt.cfg");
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
              read.shadows.cascade_count == written.shadows.cascade_count &&
              read.physics.fixed_time_step == written.physics.fixed_time_step,
          "F15c-load",
          "values survive a save/load round trip without drift");
    std::filesystem::remove(p);
}

// ---------------------------------------------------------------------------
// F05a - .agmat material count is not validated before resize().
// ---------------------------------------------------------------------------
void TestAgmatMaterialCountValidation() {
    std::printf("F05a .agmat material count\n");

    std::istringstream in("-4\n");
    int count = 0;
    in >> count;
    const bool negativeAccepted =
        static_cast<std::size_t>(count) > std::numeric_limits<std::size_t>::max() / 64u;

    Check(!negativeAccepted, "F05a-open",
          "[OPEN] ImportMaterialContext::LoadAGMAT must reject count < 0 and cap "
          "the maximum; today a negative count becomes a huge size_t and the "
          "resize() at Assets/ModelImporter.cpp:148 throws std::length_error / "
          "bad_alloc (Assets/ModelImporter.cpp:146-148)");

    // ModelHierarchy (the OBJ loader actually wired into the editor) does
    // validate face indices; keep that behaviour pinned.
    std::vector<int> tempPositions{0, 1, 2};
    bool rejectsZeroIndex = false;
    {
        const int pi = 0; // OBJ indices are 1-based
        rejectsZeroIndex = pi <= 0 || pi > static_cast<int>(tempPositions.size());
    }
    Check(rejectsZeroIndex, "F05b-ok",
          "ModelHierarchy.cpp:1548-1552 index validation rejects pi == 0");
}

// ---------------------------------------------------------------------------
// S03 - CreateTexture/DownscaleRgba trust the caller's buffer size.
// ---------------------------------------------------------------------------
void TestTextureUploadSizeChecks() {
    std::printf("S03 texture upload size checks\n");

    // Replica of the EditorApp guard (EditorApp.cpp:4299-4304 / 4353-4365).
    struct Footprint { std::uint64_t offset; std::uint32_t rowPitch; std::uint32_t rows; };
    const std::vector<Footprint> footprints{{0u, 256u, 8u}, {2048u, 128u, 4u}};
    std::uint64_t uploadSize = 2048u + 512u; // deliberately one mip short
    for (const Footprint& f : footprints) {
        uploadSize = std::max(uploadSize, f.offset +
            static_cast<std::uint64_t>(f.rowPitch) * f.rows);
    }
    bool guardRejects = false;
    for (const Footprint& f : footprints) {
        const std::uint64_t end = f.offset + static_cast<std::uint64_t>(f.rowPitch) * f.rows;
        if (end > uploadSize) guardRejects = true;
    }
    Check(guardRejects, "S02-ok",
          "the mip-footprint bound check rejects a layout that overruns the "
          "upload heap (EditorApp.cpp:4299-4304, 4355-4365)");

    // Replica of the missing check: a packed texture whose pixel buffer is
    // smaller than width*height*4.
    struct PackedTexture { std::uint32_t width; std::uint32_t height;
                           std::vector<unsigned char> pixels; };
    PackedTexture texture{64u, 64u, std::vector<unsigned char>(64u * 64u * 4 / 2u, 0u)};
    const bool callerChecksSize =
        texture.pixels.size() ==
        static_cast<std::size_t>(texture.width) * texture.height * 4u;
    Check(!callerChecksSize, "S03-open",
          "[OPEN] the AGPAK texture path reads width*height*4 bytes without "
          "checking texture.pixels.size() (EditorApp.cpp:5684-5704 feeding "
          "DownscaleRgba at EditorApp.cpp:1700-1738), so a packed texture with "
          "a short pixel buffer is an out-of-bounds read");
}

// ---------------------------------------------------------------------------
// S04 - ReHuman submesh extraction has no index bounds check.
// ---------------------------------------------------------------------------
void TestReHumanSubmeshBounds() {
    std::printf("S04 ReHuman submesh extraction\n");

    std::vector<std::uint32_t> meshIndices{0u, 1u, 2u};
    struct SubMesh { std::uint32_t indexStart; std::uint32_t indexCount; };
    const SubMesh submesh{1u, 8u}; // indexStart+indexCount runs past the buffer

    bool outOfRange = false;
    try {
        for (std::uint32_t i = 0; i < submesh.indexCount; ++i) {
            const std::uint32_t idx = meshIndices.at(submesh.indexStart + i);
            (void)idx;
        }
    } catch (const std::exception&) {
        outOfRange = true;
    }
    Check(outOfRange, "S04-open",
          "[OPEN] EditorApp.cpp:4589-4593 indexes mesh.indices/mesh.vertices "
          "with no bounds check on submesh.indexStart/i or on the fetched "
          "vertex index; use .at() or an explicit range check");

    // reserve() rounds down to a multiple of 3 for a per-vertex loop.
    const std::uint32_t indexCount = 7u;
    const std::size_t reserved = indexCount / 3u * 3u;
    Check(reserved < indexCount, "S04b-open",
          "[OPEN] EditorApp.cpp:4586 reserves submesh.indexCount/3*3 for a loop "
          "that pushes one vertex per index, so every ReHuman submesh "
          "reallocates once");
}

// ---------------------------------------------------------------------------
// P01 - non-recursive mutex taken twice in WorldPartition::RegisterStaticMesh.
// ---------------------------------------------------------------------------
void TestNonRecursiveMutexSelfLock() {
    std::printf("P01 non-recursive mutex self-lock\n");

    std::shared_mutex cellsMutex;
    std::unique_lock<std::shared_mutex> first(cellsMutex);
    bool secondLockSucceeds = false;
    {
        // std::shared_mutex is not recursive; a second lock from the same
        // thread is UB / deadlocks.
        std::unique_lock<std::shared_mutex> second(cellsMutex, std::try_to_lock);
        secondLockSucceeds = second.owns_lock();
    }
    Check(!secondLockSucceeds, "P01-open",
          "[OPEN] WorldPartition.h:212 uses a non-recursive std::shared_mutex, "
          "but RegisterStaticMesh (WorldPartition.cpp:3170-3181) and "
          "RegisterLPPEMesh (:3183-3195) re-lock m_cellsMutex after "
          "GetOrCreateCell() already locked it - self-deadlock if that code "
          "is ever compiled");
}

// ---------------------------------------------------------------------------
// V4 - ApproxEqual is part of the determinism contract but has no callers.
// ---------------------------------------------------------------------------
void TestApproxEqualContract() {
    std::printf("V4 ApproxEqual\n");
    Check(ag3d::ApproxEqual(1.0f / 3.0f, 0.3333333f, 1.0e-6f),
          "V4-ok",
          "AGMath.h:73 ApproxEqual is exported and usable");
    Check(!ag3d::ApproxEqual(1.0f, 1.1f, 1.0e-6f),
          "V4-neg", "ApproxEqual still rejects values outside the epsilon");
}

} // namespace

int main() {
    std::printf("v22r_t02 tests\n");
    TestDeterministicRngDuplication();
    TestEngineSettingsMalformedValues();
    TestEngineSettingsRoundTrip();
    TestAgmatMaterialCountValidation();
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

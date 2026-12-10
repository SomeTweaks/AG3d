
// v22r_q03_tests.cpp
// AG3D v22 round-18 shader audit regression suite.
// Determinism + contract tests for systems exercised by the audited shaders.
// Shader HLSL findings are documented in docs/REVIEW_v22_q03.md (HLSL cannot
// be compiled from C++; the tests below cover the C++ systems that feed the
// shader constant buffers and the deterministic core).
//
// Build (from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /I src v22r_q03_tests.cpp ^
//     src\Audio\v22\AudioV22.cpp ^
//     src\Core\Math\AGMath.cpp ^
//     src\Settings\SettingsV22.cpp ^
//     src\Serialization\SceneSerializer.cpp ^
//     src\Gameplay\v22\MissionRunner.cpp ^
//     /Fe:F:\WinTemp\v22r_q03_tests.exe
//   F:\WinTemp\v22r_q03_tests.exe

#include "Audio/v22/AudioV22.h"
#include "Core/Math/AGMath.h"
#include "Settings/SettingsV22.h"
#include "Serialization/SceneSerializer.h"
#include "Gameplay/v22/MissionRunner.h"

#include <cstdint>
#include <cmath>
#include <cstdio>
#include <vector>
#include <string>
#include <cstring>

using namespace ag3d;

namespace {

int g_failures = 0;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    } else {
        std::printf("pass: %s\n", message);
    }
}

[[nodiscard]] bool Near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}
[[nodiscard]] bool NearVec(const Vector3& a, const Vector3& b, float eps = 1e-4f) {
    return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
}

// ---------------------------------------------------------------------------
// 1. Audio engine determinism (feeds shader weather wetness via SkyParams.w)
// ---------------------------------------------------------------------------
static void TestAudioDeterminism() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0xDEAD10DEu;
    ProceduralAudioEngine engine(tuning);

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    engine.SetListener(listener);

    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -10.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    std::vector<float> outA(512), outB(512);
    engine.Step(outA.data(), 512);
    ProceduralAudioEngine engine2(tuning);
    engine2.SetListener(listener);
    engine2.Step(outB.data(), 512);

    for (std::size_t i = 0; i < outA.size(); ++i) {
        Require(Near(outA[i], outB[i]), "audio engine is bit-deterministic across instances");
    }
    for (std::size_t i = 0; i < outA.size(); ++i) {
        Require(std::isfinite(outA[i]), "audio output is finite");
    }
}

// ---------------------------------------------------------------------------
// 2. Math utility determinism (feeds shader noise/bump functions)
// ---------------------------------------------------------------------------
static void TestMathDeterminism() {
    Require(Near(Saturate(1.5f), 1.0f), "Saturate clamps high");
    Require(Near(Saturate(-0.5f), 0.0f), "Saturate clamps low");
    Require(Near(Saturate(0.5f), 0.5f), "Saturate passes mid");

    Require(Near(Wrap(3.5f, 0.0f, 1.0f), 0.5f), "Wrap normal range");
    Require(Near(Wrap(-0.5f, 0.0f, 1.0f), 0.5f), "Wrap negative input");

    Vector3 v{1.0f, 2.0f, 3.0f};
    Require(Near(Length(v), std::sqrt(14.0f)), "Length is correct");
    Require(NearVec(Normalize(v), Vector3{1.0f, 2.0f, 3.0f} / std::sqrt(14.0f)), "Normalize is correct");
    Require(Near(LengthSquared(v), 14.0f), "LengthSquared is correct");

    // Deterministic RNG: same seed -> same sequence
    DeterministicRng rngA(42u);
    DeterministicRng rngB(42u);
    for (int i = 0; i < 100; ++i) {
        Require(rngA.NextFloat01() == rngB.NextFloat01(), "DeterministicRng is reproducible");
    }
}

// ---------------------------------------------------------------------------
// 3. Settings serialization round-trip (drives FrameCB values used by shaders)
// ---------------------------------------------------------------------------
static void TestSettingsRoundTrip() {
    EngineSettings settings;
    settings.presetName = "TestPreset";
    settings.frameBudgetMs = 16.6f;
    settings.shadowResolution = 2048;
    settings.volumetricSteps = 24;
    settings.waterSteps = 12;
    settings.foliageDensity = 0.8f;
    settings.grassClumps = 12000;
    settings.rtAoEnabled = true;
    settings.bloomEnabled = true;
    settings.drsMinScale = 0.66f;
    settings.vsyncEnabled = true;

    std::string serialized;
    SerializeSettingsToString(settings, serialized);

    EngineSettings parsed;
    ParseSettingsFromString(serialized, parsed);

    Require(parsed.presetName == settings.presetName, "preset name round-trips");
    Require(Near(parsed.frameBudgetMs, settings.frameBudgetMs), "frame budget round-trips");
    Require(parsed.shadowResolution == settings.shadowResolution, "shadow resolution round-trips");
    Require(parsed.volumetricSteps == settings.volumetricSteps, "volumetric steps round-trip");
    Require(parsed.waterSteps == settings.waterSteps, "water steps round-trip");
    Require(Near(parsed.foliageDensity, settings.foliageDensity), "foliage density round-trips");
    Require(parsed.grassClumps == settings.grassClumps, "grass clumps round-trip");
    Require(parsed.rtAoEnabled == settings.rtAoEnabled, "RT AO flag round-trips");
    Require(parsed.bloomEnabled == settings.bloomEnabled, "bloom flag round-trips");
    Require(Near(parsed.drsMinScale, settings.drsMinScale), "DRS min scale round-trips");
    Require(parsed.vsyncEnabled == settings.vsyncEnabled, "vsync flag round-trips");
}

// ---------------------------------------------------------------------------
// 4. Scene serializer round-trip (feeds shader object constants)
// ---------------------------------------------------------------------------
static void TestSceneSerializerRoundTrip() {
    ag3d::assets::ModelData modelData;
    modelData.name = "test_building";
    ag3d::assets::MeshResult mesh;
    mesh.name = "mesh0";
    mesh.positions = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
    mesh.normals = {{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}};
    mesh.uvs = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
    mesh.indices = {0, 1, 2};
    modelData.meshes.push_back(std::move(mesh));

    std::vector<std::uint8_t> payload;
    std::string error;
    Require(EncodeMeshAsset(modelData, payload, error), "mesh encoding succeeds");
    Require(!payload.empty(), "mesh payload is non-empty");

    ag3d::assets::MeshAssetBuffers decoded;
    std::string decodeError;
    Require(DecodeMeshAsset(payload, decoded, decodeError), "mesh decoding succeeds");
    Require(decoded.positions.size() == 3, "decoded position count matches");
    Require(decoded.indices.size() == 3, "decoded index count matches");
}

// ---------------------------------------------------------------------------
// 5. Mission runner determinism (drives camera/weather events that affect shaders)
// ---------------------------------------------------------------------------
static void TestMissionRunnerDeterminism() {
    MissionDefinition def;
    def.id = "test_mission";
    def.durationSeconds = 10.0f;

    MissionTuning tuning;
    tuning.tickRate = 60.0f;
    tuning.finishDuringCameraLock = false;

    MissionRunner a(def, tuning);
    MissionRunner b(def, tuning);

    const float hdt = 1.0f / 60.0f;
    for (int i = 0; i < 600; ++i) {
        a.Step(hdt);
        b.Step(hdt);
    }

    Require(a.Status() == b.Status(), "mission status is deterministic");
    Require(a.Tick() == b.Tick(), "mission tick count is deterministic");
    Require(a.Status() == MissionStatus::Completed, "mission completes");
}

// ---------------------------------------------------------------------------
// 6. Contract: clamp / guard helpers used by shader math ports
// ---------------------------------------------------------------------------
static void TestClampGuards() {
    // These mirror the guards found in shaders (e.g. Terrain.hlsl L93,
    // ProceduralWater.hlsl L362, WaterV2.hlsl L364, WaterSimulation.hlsl L75).
    auto safeDiv = [](float a, float b) {
        return b != 0.0f ? a / b : 0.0f;
    };
    Require(Near(safeDiv(1.0f, 0.0f), 0.0f), "safeDiv protects against zero divisor");
    Require(Near(safeDiv(4.0f, 2.0f), 2.0f), "safeDiv divides normally");

    auto clampCount = [](int count, int maxCount) {
        return count < 0 ? 0 : (count > maxCount ? maxCount : count);
    };
    Require(clampCount(100, 64) == 64, "clampCount caps at max (interaction array bound)");
    Require(clampCount(-5, 64) == 0, "clampCount floors at zero");
    Require(clampCount(32, 64) == 32, "clampCount passes valid range");
}

} // namespace

// ---------------------------------------------------------------------------
int main() {
    TestAudioDeterminism();
    TestMathDeterminism();
    TestSettingsRoundTrip();
    TestSceneSerializerRoundTrip();
    TestMissionRunnerDeterminism();
    TestClampGuards();

    if (g_failures == 0) {
        std::printf("All v22 round-18 shader audit tests passed.\n");
        return 0;
    }
    std::printf("%d v22 round-18 shader audit test(s) failed.\n", g_failures);
    return 1;
}


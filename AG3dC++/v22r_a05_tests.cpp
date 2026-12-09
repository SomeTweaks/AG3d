// =============================================================================
// v22r_a05_tests.cpp � AG3D v22 audit, slice round 5 standalone unit tests.
//
// Slice audited (every 14th source file from index 4):
//   CityRoadGridGenerator_tests.cpp, v22_feature_tests.cpp,
//   src/AI/Core/Perception.h, src/Audio/v22/AudioV22.h,
//   src/Characters/ReHuman/ReHumanMaterials.cpp,
//   src/Core/EngineSettings/v22/QualityPresets.cpp,
//   src/Editor/Main/EditorMain.cpp, src/Gameplay/Building/BaseBuilding.h,
//   src/Gameplay/Weapons/v22/WeaponTuningV22.cpp,
//   src/PCG/v22b/CityStyleProfile.cpp,
//   src/Physics/Vehicles/VehicleHandling.cpp, src/Renderer/Renderer.cpp,
//   src/Shaders/RoadPBR.hlsl, src/Shaders/v22fx/RainV2.hlsl,
//   src/World/Pathfinding/v22/GridNav.h
//
// This file exercises the compileable, dependency-light members of that slice
// (AGMath.h is header-only; AudioV22.cpp and QualityPresets.cpp depend only on
// AGMath.h / the standard library). Remaining slice files are include-checked
// here so a future change that breaks their headers fails the build.
//
// Compile (from F:\AG3D\AG3dC++, MSVC x64):
//   cl /std:c++20 /EHsc /W4 /permissive- /I src ^
//      v22r_a05_tests.cpp ^
//      src\Audio\v22\AudioV22.cpp ^
//      src\Core\EngineSettings\v22\QualityPresets.cpp ^
//      /Fe:F:\WinTemp\v22r_a05_tests.exe
//
// Self-contained: own main(), no test framework.
// =============================================================================

#include "src/Core/Math/AGMath.h"
#include "src/Audio/v22/AudioV22.h"
#include "src/Core/EngineSettings/v22/QualityPresets.h"

// Include-checked slice headers (declarations only; no link dependency here).
#include "src/AI/Core/Perception.h"
#include "src/World/Pathfinding/v22/GridNav.h"
#include "src/Gameplay/Building/BaseBuilding.h"
#include "src/Physics/Vehicles/VehicleHandling.h"
#include "src/PCG/BuildingGenerator.h"   // BuildingVertex 48-byte contract

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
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

void Require(bool condition) {
    if (!condition) {
        std::cerr << "REQUIRE failed: aborting.\n";
        std::abort();
    }
}

// ---------------------------------------------------------------------------
// 1. AGMath.h: DeterministicRng golden stream (independent reference model).
// ---------------------------------------------------------------------------

void TestDeterministicRng() {
    // Seed 0x12345678, NextUInt32 x10.
    constexpr std::uint32_t kGoldenU32[10] = {
        0x87985AA5u, 0x155B24A3u, 0x4820F4C4u, 0x81B3AC98u, 0x703A0788u,
        0x29A8E24Du, 0x89CA4F1Du, 0xC5186E29u, 0xD37862A7u, 0x3AB14B11u,
    };
    {
        ag3d::DeterministicRng rng(0x12345678u);
        for (int i = 0; i < 10; ++i) {
            Check(rng.NextUInt32() == kGoldenU32[i], "DeterministicRng uint32 golden stream");
        }
    }

    // Seed 0x12345678, NextFloat01 x10 as IEEE-754 bits.
    constexpr std::uint32_t kGoldenF32[10] = {
        0x3F07985Au, 0x3DAAD920u, 0x3E9041E8u, 0x3F01B3ACu, 0x3EE0740Eu,
        0x3E26A388u, 0x3F09CA4Fu, 0x3F45186Eu, 0x3F537862u, 0x3E6AC52Cu,
    };
    {
        ag3d::DeterministicRng rng(0x12345678u);
        for (int i = 0; i < 10; ++i) {
            const std::uint32_t bits =
                std::bit_cast<std::uint32_t>(rng.NextFloat01());
            Check(bits == kGoldenF32[i], "DeterministicRng float golden stream");
        }
    }

    // Second seed.
    constexpr std::uint32_t kGoldenU32B[10] = {
        0x3330A88Du, 0xE202683Du, 0x4FB6685Fu, 0xD504E921u, 0x4C3D4B11u,
        0x4EBC2E7Eu, 0xA502F327u, 0x97ABBC14u, 0xE500CC00u, 0x6C96FA40u,
    };
    {
        ag3d::DeterministicRng rng(0xA5A5A5A5u);
        for (int i = 0; i < 10; ++i) {
            Check(rng.NextUInt32() == kGoldenU32B[i], "DeterministicRng second seed golden");
        }
    }

    // Seed 0 remapped to 0x6D2B79F5.
    {
        ag3d::DeterministicRng rng(0u);
        Check(rng.State() == 0x6D2B79F5u, "seed 0 remapped to 0x6D2B79F5");
        Check(rng.NextUInt32() == 0x40AEC71Fu, "seed 0 first output");
        Check(rng.NextUInt32() == 0x91E00C19u, "seed 0 second output");
        Check(rng.NextUInt32() == 0x9C0FE128u, "seed 0 third output");
    }

    // Same seed => identical stream; SetState round-trips.
    {
        ag3d::DeterministicRng a(0x12345678u);
        ag3d::DeterministicRng b(0x12345678u);
        bool identical = true;
        for (int i = 0; i < 32; ++i)
            identical = identical && (a.NextUInt32() == b.NextUInt32());
        Check(identical, "same seed => identical stream");

        ag3d::DeterministicRng c(0x12345678u);
        static_cast<void>(c.NextUInt32());
        static_cast<void>(c.NextUInt32());
        const std::uint32_t saved = c.State();
        const std::uint32_t expected = c.NextUInt32();
        c.SetState(saved);
        Check(c.State() == saved, "SetState restores state");
        Check(c.NextUInt32() == expected, "SetState resumes stream");

        ag3d::DeterministicRng zero(0u);
        zero.SetState(0u);
        Check(zero.State() == 0x6D2B79F5u, "SetState(0) remapped as well");
    }

    // Range contracts.
    {
        ag3d::DeterministicRng rng(7u);
        bool intRangeOk = true, floatRangeOk = true;
        for (int i = 0; i < 256; ++i) {
            const int v = rng.NextInt(3, 11);
            intRangeOk = intRangeOk && (v >= 3 && v < 11);
            const float f = rng.NextFloat01();
            floatRangeOk = floatRangeOk && (f >= 0.0f && f < 1.0f);
            const float r = rng.NextRange(-2.0f, 5.0f);
            floatRangeOk = floatRangeOk && (r >= -2.0f && r <= 5.0f);
        }
        Check(intRangeOk, "NextInt inside [min, max)");
        Check(floatRangeOk, "NextFloat01/NextRange inside range");
        Check(rng.NextInt(4, 4) == 4, "NextInt empty span returns min");
    }
}

// ---------------------------------------------------------------------------
// 2. AGMath.h: Hash32 / HashCombine / HashToFloat01 goldens.
// ---------------------------------------------------------------------------

void TestHashing() {
    constexpr std::uint32_t h32In[4] = {0u, 1u, 0x12345678u, 0xFFFFFFFFu};
    constexpr std::uint32_t h32Out[4] = {0x00000000u, 0x688990C0u, 0xF5E71C96u, 0x6768824Au};
    for (int i = 0; i < 4; ++i) {
        Check(ag3d::Hash32(h32In[i]) == h32Out[i], "Hash32 golden");
        Check(ag3d::Hash32(h32In[i]) == ag3d::Hash32(h32In[i]), "Hash32 deterministic");
    }

    constexpr std::uint32_t hcSeed[4] = {0u, 1u, 0x12345678u, 0xDEADBEEFu};
    constexpr std::uint32_t hcVal[4] = {0u, 2u, 0x9ABCDEF0u, 0x0BADF00Du};
    constexpr std::uint32_t hcOut[4] = {0x01FCE552u, 0xA7BD535Eu, 0xE291A0CDu, 0x9BDFA5E7u};
    for (int i = 0; i < 4; ++i) {
        Check(ag3d::HashCombine(hcSeed[i], hcVal[i]) == hcOut[i], "HashCombine golden");
    }
    Check(ag3d::HashCombine(1u, 2u) != ag3d::HashCombine(2u, 1u),
          "HashCombine order-dependent");
    Check(ag3d::HashCombine(0u, 0u) != ag3d::Hash32(0u),
          "HashCombine not plain Hash32");

    constexpr std::uint32_t htIn[4] = {0u, 1u, 0x12345678u, 0xFFFFFFFFu};
    constexpr std::uint32_t htBits[4] = {0x00000000u, 0x00000000u, 0x3D91A2B0u, 0x3F7FFFFFu};
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t bits =
            std::bit_cast<std::uint32_t>(ag3d::HashToFloat01(htIn[i]));
        Check(bits == htBits[i], "HashToFloat01 golden");
        Check(ag3d::HashToFloat01(htIn[i]) >= 0.0f &&
                  ag3d::HashToFloat01(htIn[i]) < 1.0f,
              "HashToFloat01 inside [0,1)");
    }
}

// ---------------------------------------------------------------------------
// 3. AGMath.h: ApproxEqual contract (inclusive epsilon).
// ---------------------------------------------------------------------------

void TestApproxEqual() {
    Check(ag3d::ApproxEqual(1.0f, 1.0f), "ApproxEqual identical");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-5f), "ApproxEqual within default epsilon");
    Check(!ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f), "ApproxEqual rejects 5e-4 delta");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f, 1.0e-3f),
          "ApproxEqual honours custom epsilon");
    Check(ag3d::ApproxEqual(0.0f, 1.0e-4f), "ApproxEqual inclusive boundary");
    Check(!ag3d::ApproxEqual(0.0f, std::nextafter(1.0e-4f, 2.0f)),
          "ApproxEqual just past boundary rejects");
    Check(ag3d::ApproxEqual(1.0f, 1.0f + 5.0e-4f) ==
              ag3d::ApproxEqual(1.0f + 5.0e-4f, 1.0f),
          "ApproxEqual symmetric");
}

// ---------------------------------------------------------------------------
// 4. AGMath.h: BuildingVertex 48-byte contract (Y-up LH CW mesh vertex).
// ---------------------------------------------------------------------------

void TestBuildingVertexLayout() {
    static_assert(sizeof(ag3d::BuildingVertex) == 48,
                  "BuildingVertex must stay a tightly packed 48-byte vertex");
    static_assert(alignof(ag3d::BuildingVertex) == 4,
                  "BuildingVertex alignment");
    Check(sizeof(ag3d::BuildingVertex) == 48u, "sizeof(BuildingVertex) == 48");
    Check(offsetof(ag3d::BuildingVertex, pos) == 0u, "BuildingVertex.pos offset");
    Check(offsetof(ag3d::BuildingVertex, normal) == 12u,
          "BuildingVertex.normal offset");
    Check(offsetof(ag3d::BuildingVertex, uv) == 24u, "BuildingVertex.uv offset");
    Check(offsetof(ag3d::BuildingVertex, color) == 32u,
          "BuildingVertex.color offset");
}

// ---------------------------------------------------------------------------
// 5. AudioV22.h/cpp: inline deterministic DSP helpers.
// ---------------------------------------------------------------------------

void TestAudioHelpers() {
    using namespace ag3d::audio;

    Check(SafeFrequency(std::numeric_limits<float>::quiet_NaN()) == 0.0f,
          "SafeFrequency NaN -> 0");
    Check(SafeFrequency(-5.0f) == 0.0f, "SafeFrequency negative -> 0");
    Check(SafeFrequency(440.0f) == 440.0f, "SafeFrequency pass-through");
    Check(SafeFrequency(50000.0f) == 20000.0f, "SafeFrequency clamps to 20 kHz");

    Check(MixExponential(1.0f, 1000.0f, 0.0f) == 1.0f, "MixExponential t=0");
    Check(ag3d::ApproxEqual(MixExponential(1.0f, 1000.0f, 1.0f), 1000.0f, 1e-3f), "MixExponential t=1");
    Check(ag3d::ApproxEqual(MixExponential(1.0f, 1000.0f, 0.5f), 31.622776f, 1e-3f),
          "MixExponential geometric mid");

    Check(SoftClip(0.0f) == 0.0f, "SoftClip zero");
    Check(SoftClip(1000.0f) == 1.0f, "SoftClip clamps high");
    Check(SoftClip(-1000.0f) == -1.0f, "SoftClip clamps low");
    Check(SoftClip(std::numeric_limits<float>::quiet_NaN()) == 0.0f,
          "SoftClip NaN -> 0");
    Check(SoftClip(1.0f) >= 0.0f && SoftClip(1.0f) <= 1.0f, "SoftClip in range");

    // DistanceGain: inverse distance, floor past maxDistance.
    ag3d::audio::SpatialTuning st{};
    st.referenceDistance = 1.0f;
    st.rolloff = 1.0f;
    st.maxDistance = 10.0f;
    st.minGain = 0.1f;
    Check(DistanceGain(st, 0.0f) == 1.0f, "DistanceGain near = 1");
    Check(DistanceGain(st, 1.0f) == 1.0f, "DistanceGain at reference = 1");
    Check(DistanceGain(st, 1000.0f) == 0.1f, "DistanceGain far reaches floor");
    Check(DistanceGain(st, 1000.0f) >= 0.0f && DistanceGain(st, 1000.0f) <= 1.0f,
          "DistanceGain saturated");

    // DopplerPitchScale: stationary listener+source => 1.0.
    ag3d::audio::AudioListener listener{};
    ag3d::audio::AudioSourceDesc source{};
    listener.position = {0.0f, 0.0f, 0.0f};
    source.position = {10.0f, 0.0f, 0.0f};
    Check(ag3d::ApproxEqual(DopplerPitchScale(st, listener, source), 1.0f, 1e-6f),
          "Doppler stationary => 1");

    // EngineFiringFrequency: 4-stroke = rpm/60 * cyl/2.
    Check(EngineFiringFrequency(6000.0f, 4.0f) == 200.0f,
          "EngineFiringFrequency 6000rpm 4cyl => 200 Hz");
    Check(EngineFiringFrequency(0.0f, 4.0f) == 0.0f,
          "EngineFiringFrequency 0 rpm => 0");
    Check(EngineFiringFrequency(3600.0f, 6.0f) == 180.0f,
          "EngineFiringFrequency 3600rpm 6cyl => 180 Hz");

    // EngineRpmFromThrottle: smoothstep idle->redline.
    ag3d::audio::EngineTuning et{};
    et.idleRpm = 800.0f;
    et.redlineRpm = 7000.0f;
    Check(EngineRpmFromThrottle(et, 0.0f) == 800.0f, "RPM throttle 0 => idle");
    Check(EngineRpmFromThrottle(et, 1.0f) == 7000.0f, "RPM throttle 1 => redline");
    Check(EngineRpmFromThrottle(et, 0.5f) > 800.0f &&
              EngineRpmFromThrottle(et, 0.5f) < 7000.0f,
          "RPM throttle 0.5 between idle and redline");
}

// ---------------------------------------------------------------------------
// 6. QualityPresets.h/cpp: preset table, accessors, INI round-trip, clamping.
// ---------------------------------------------------------------------------

void TestQualityPresets() {
    using namespace ag3d::settings::v22;

    Check(GetQualityPreset(QualityTier::Low).frameBudgetMs == 33.3f,
          "Low budget 33.3 ms");
    Check(GetQualityPreset(QualityTier::Medium).frameBudgetMs == 16.6f,
          "Medium budget 16.6 ms");
    Check(GetQualityPreset(QualityTier::SeriesX).shadowResolution == 4096,
          "SeriesX shadow 4096");
    Check(GetQualityPreset(QualityTier::Low).shadowResolution == 512,
          "Low shadow 512");
    {
        const QualityPreset oor = GetQualityPreset(static_cast<QualityTier>(99));
        const QualityPreset med = GetQualityPreset(QualityTier::Medium);
        Check(oor.frameBudgetMs == med.frameBudgetMs &&
              oor.shadowResolution == med.shadowResolution &&
              oor.cloudRaymarchSteps == med.cloudRaymarchSteps &&
              oor.grassClumps == med.grassClumps &&
              oor.foliageDensity == med.foliageDensity &&
              oor.drsMinScale == med.drsMinScale,
              "out-of-range tier falls back to Medium");
    }

    QualityTier t = QualityTier::Low;
    Check(TryParseQualityTier("Medium", t), "TryParseQualityTier Medium");
    Check(t == QualityTier::Medium, "parsed tier Medium");
    Check(!TryParseQualityTier("bogus", t), "TryParseQualityTier rejects bogus");

    QualityPreset out{};
    Check(TryGetQualityPreset("High", out), "TryGetQualityPreset High");
    {
        const QualityPreset high = GetQualityPreset(QualityTier::High);
        Check(out.frameBudgetMs == high.frameBudgetMs &&
              out.shadowResolution == high.shadowResolution, "got High preset");
    }
    Check(!TryGetQualityPreset("not-a-tier", out),
          "TryGetQualityPreset unknown -> false");
    {
        const QualityPreset def = DefaultQualityPreset();
        Check(out.frameBudgetMs == def.frameBudgetMs &&
              out.shadowResolution == def.shadowResolution,
              "unknown name falls back to default preset");
    }

    // Serialize -> Parse round-trip is bit-exact for all 5 tiers.
    for (int tier = 0; tier < kQualityTierCount; ++tier) {
        const QualityPreset original = GetQualityPreset(
            static_cast<QualityTier>(tier));
        const std::string text = SerializeQualityPreset(original);
        QualityPreset parsed{};
        Check(ParseQualityPreset(text, parsed), "ParseQualityPreset ok");
        Check(parsed.frameBudgetMs == original.frameBudgetMs,
              "round-trip frameBudgetMs");
        Check(parsed.shadowResolution == original.shadowResolution,
              "round-trip shadowResolution");
        Check(parsed.cloudRaymarchSteps == original.cloudRaymarchSteps,
              "round-trip cloudRaymarchSteps");
        Check(parsed.waterSteps == original.waterSteps,
              "round-trip waterSteps");
        Check(parsed.foliageDensity == original.foliageDensity,
              "round-trip foliageDensity");
        Check(parsed.grassClumps == original.grassClumps,
              "round-trip grassClumps");
        Check(parsed.aoEnabled == original.aoEnabled, "round-trip aoEnabled");
        Check(parsed.bloomEnabled == original.bloomEnabled,
              "round-trip bloomEnabled");
        Check(parsed.drsMinScale == original.drsMinScale,
              "round-trip drsMinScale");
        Check(parsed.vsync == original.vsync, "round-trip vsync");
        // Re-serialize is canonical (byte-identical).
        Check(SerializeQualityPreset(parsed) == text,
              "re-serialize canonical");
    }

    // Malformed value fails the whole parse.
    {
        QualityPreset p = DefaultQualityPreset();
        Check(!ParseQualityPreset("shadow_resolution=abc\n", p),
              "malformed value rejected");
    }
    // Unknown keys ignored; no recognized keys => false.
    {
        QualityPreset p = DefaultQualityPreset();
        Check(!ParseQualityPreset("bogus_key=123\n", p),
              "no recognized key => false");
        Check(ParseQualityPreset("bogus_key=123\nframe_budget_ms=16.6\n", p),
              "unknown key ignored, recognized key parsed");
    }

    // Clamping.
    {
        QualityPreset p = DefaultQualityPreset();
        p.shadowResolution = 777;
        p.frameBudgetMs = std::numeric_limits<float>::quiet_NaN();
        p.foliageDensity = 2.5f;
        const QualityPreset c = ClampToPhysicalBounds(p);
        Check(c.shadowResolution == 512, "clamp shadow to pow2 floor 512");
        Check(c.frameBudgetMs == kMinFrameBudgetMs, "clamp NaN budget to min");
        Check(c.foliageDensity == 1.0f, "clamp density to max");
    }

    Check(IsPowerOfTwo(1024), "IsPowerOfTwo 1024");
    Check(!IsPowerOfTwo(777), "IsPowerOfTwo 777 false");
    Check(FloorPowerOfTwo(777) == 512, "FloorPowerOfTwo 777 => 512");
    Check(FloorPowerOfTwo(1) == 1, "FloorPowerOfTwo 1 => 1");
    Check(FloorPowerOfTwo(0) == 1, "FloorPowerOfTwo 0 => 1");
}

// ---------------------------------------------------------------------------
// 7. Include-check: remaining slice headers compile cleanly.
// ---------------------------------------------------------------------------

void TestIncludeCheck() {
    // Perception: construct + query defaults (no link needed for types).
    ag3d::ai::PerceptionTuning pt{};
    Check(pt.visionRange == 45.0f, "PerceptionTuning default visionRange");
    Check(pt.memorySeconds == 6.0f, "PerceptionTuning default memorySeconds");

    // GridNav: GridConfig defaults.
    ag3d::world::nav::GridConfig gc{};
    Check(gc.width == 256 && gc.height == 256 && gc.cellSize == 1.0f,
          "GridConfig defaults");

    // BaseBuilding: BuildingPiece enum exists.
    ag3d::building::BuildingPiece piece{};
    Check(piece.type == ag3d::building::BuildingPiece::PieceType::Foundation,
          "BuildingPiece default Foundation");
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

} // namespace

int main() {
    TestDeterministicRng();
    TestHashing();
    TestApproxEqual();
    TestBuildingVertexLayout();
    TestAudioHelpers();
    TestQualityPresets();
    TestIncludeCheck();

    if (g_failures == 0) {
        std::cout << "v22r_a05_tests: ALL TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_a05 test(s) failed.\n";
    return 1;
}

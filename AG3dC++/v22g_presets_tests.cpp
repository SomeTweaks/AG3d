// =============================================================================
//  v22g_presets_tests.cpp
//  AG3D — regression tests for the v22 named quality presets:
//      src/Core/EngineSettings/v22/QualityPresets  (Low/Medium/High/SeriesS/SeriesX)
//
//  Checks: preset fields within physical bounds (frame budget exactly
//  16.6/33.3 ms, shadow resolution a power of two <= 4096, densities in
//  [0,1]), strict quality ordering Low<Medium<High<SeriesX on every quality
//  scalar, INI round-trip (serialize -> parse -> bit-equal, canonical
//  re-serialize), tolerance to CRLF / unknown keys / whitespace, unknown
//  preset name -> default-preset fallback + false, malformed values rejected,
//  out-of-bounds values clamped, deterministic serialization (pinned golden
//  FNV-1a hash of the serialized default preset).
//
//  Test conventions follow v22f_gameplay_tests.cpp:
//  plain main(), Require() aborts on failure.
//
//  Build (from the AG3dC++ root):
//    cmd /c vcvars64 + cl /std:c++20 /EHsc /I src v22g_presets_tests.cpp ^
//        src\Core\EngineSettings\v22\*.cpp /Fe:F:\WinTemp\v22g_tests.exe
//  Run:
//    F:\WinTemp\v22g_tests.exe
// =============================================================================

#include "Core/EngineSettings/v22/QualityPresets.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

using namespace ag3d::settings::v22;

namespace {

int g_tests = 0;
int g_passes = 0;

[[noreturn]] void Fail(const char* msg) {
    std::printf("  FAIL: %s\n", msg);
    std::fflush(stdout);
    std::abort();
}

#define Require(cond)                                                            \
    do {                                                                         \
        ++g_tests;                                                               \
        if (!(cond)) {                                                           \
            std::printf("    (line %d)\n", __LINE__);                            \
            Fail(#cond);                                                         \
        }                                                                        \
        ++g_passes;                                                              \
    } while (0)

[[nodiscard]] bool BitEqual(float lhs, float rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(float)) == 0;
}

[[nodiscard]] bool SameName(const QualityPreset& p, std::string_view expected) {
    return std::string_view(p.name) == expected;
}

// Field-wise preset equality (no memcmp: struct padding is unspecified).
[[nodiscard]] bool SamePreset(const QualityPreset& a, const QualityPreset& b) {
    return SameName(a, b.name) && BitEqual(a.frameBudgetMs, b.frameBudgetMs) &&
           a.shadowResolution == b.shadowResolution &&
           a.cloudRaymarchSteps == b.cloudRaymarchSteps &&
           a.waterSteps == b.waterSteps &&
           BitEqual(a.foliageDensity, b.foliageDensity) &&
           a.grassClumps == b.grassClumps && a.aoEnabled == b.aoEnabled &&
           a.bloomEnabled == b.bloomEnabled &&
           BitEqual(a.drsMinScale, b.drsMinScale) && a.vsync == b.vsync;
}

// FNV-1a 64-bit over the serialized preset text (test-side golden hasher).
[[nodiscard]] std::uint64_t Fnv1a64(std::string_view s) {
    std::uint64_t h = 14695981039346656037ull;
    for (const char c : s) {
        h ^= static_cast<std::uint8_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

// -----------------------------------------------------------------------------
//  1. Physical bounds for every built-in preset.
// -----------------------------------------------------------------------------

void TestBuiltInPresetsPhysicalBounds() {
    std::printf("TestBuiltInPresetsPhysicalBounds\n");
    for (const int tierIdx = 0; const auto tier :
         {QualityTier::Low, QualityTier::Medium, QualityTier::High,
          QualityTier::SeriesS, QualityTier::SeriesX}) {
        (void)tierIdx;
        const QualityPreset p = GetQualityPreset(tier);
        Require(SameName(p, QualityTierName(tier)));

        // Frame budget is exactly one of the two supported targets:
        // 16.6 ms (60 FPS) or 33.3 ms (30 FPS).
        const bool is60 = BitEqual(p.frameBudgetMs, 16.6f);
        const bool is30 = BitEqual(p.frameBudgetMs, 33.3f);
        Require(is60 != is30);

        // Shadow resolution: power of two inside [256, 4096].
        Require(IsPowerOfTwo(p.shadowResolution));
        Require(p.shadowResolution >= kMinShadowResolution);
        Require(p.shadowResolution <= kMaxShadowResolution);
        Require(p.shadowResolution <= 4096);

        // Ray-march steps within physical bounds.
        Require(p.cloudRaymarchSteps >= kMinCloudRaymarchSteps);
        Require(p.cloudRaymarchSteps <= kMaxCloudRaymarchSteps);
        Require(p.waterSteps >= kMinWaterSteps);
        Require(p.waterSteps <= kMaxWaterSteps);

        // Densities in [0,1] and finite.
        Require(std::isfinite(p.foliageDensity));
        Require(std::isfinite(p.drsMinScale));
        Require(p.foliageDensity >= kMinDensity && p.foliageDensity <= kMaxDensity);
        Require(p.drsMinScale >= kMinDensity && p.drsMinScale <= kMaxDensity);

        // Grass clumps within bounds; bools are bools.
        Require(p.grassClumps >= 0 && p.grassClumps <= kMaxGrassClumps);
        Require(p.aoEnabled == true || p.aoEnabled == false);
        Require(p.bloomEnabled == true || p.bloomEnabled == false);
        Require(p.vsync == true || p.vsync == false);

        // A clamped copy of a built-in preset is bit-identical (idempotent).
        Require(SamePreset(ClampToPhysicalBounds(p), p));
    }

    // Console budgets: SeriesS runs the 30 FPS target, SeriesX the 60 FPS one.
    Require(BitEqual(GetQualityPreset(QualityTier::SeriesS).frameBudgetMs, 33.3f));
    Require(BitEqual(GetQualityPreset(QualityTier::SeriesX).frameBudgetMs, 16.6f));

    // Out-of-range tier falls back to the default tier.
    Require(SamePreset(GetQualityPreset(static_cast<QualityTier>(200)),
                       GetQualityPreset(kDefaultQualityTier)));
    Require(SamePreset(GetQualityPreset(static_cast<QualityTier>(255)),
                       DefaultQualityPreset()));
}

// -----------------------------------------------------------------------------
//  2. Strict quality ordering Low < Medium < High < SeriesX on every quality
//     scalar (SeriesS is a hardware profile exempt from the ladder).
// -----------------------------------------------------------------------------

void TestQualityOrdering() {
    std::printf("TestQualityOrdering\n");
    const QualityPreset low = GetQualityPreset(QualityTier::Low);
    const QualityPreset medium = GetQualityPreset(QualityTier::Medium);
    const QualityPreset high = GetQualityPreset(QualityTier::High);
    const QualityPreset seriesX = GetQualityPreset(QualityTier::SeriesX);

    Require(low.shadowResolution < medium.shadowResolution);
    Require(medium.shadowResolution < high.shadowResolution);
    Require(high.shadowResolution < seriesX.shadowResolution);

    Require(low.cloudRaymarchSteps < medium.cloudRaymarchSteps);
    Require(medium.cloudRaymarchSteps < high.cloudRaymarchSteps);
    Require(high.cloudRaymarchSteps < seriesX.cloudRaymarchSteps);

    Require(low.waterSteps < medium.waterSteps);
    Require(medium.waterSteps < high.waterSteps);
    Require(high.waterSteps < seriesX.waterSteps);

    Require(low.foliageDensity < medium.foliageDensity);
    Require(medium.foliageDensity < high.foliageDensity);
    Require(high.foliageDensity < seriesX.foliageDensity);

    Require(low.grassClumps < medium.grassClumps);
    Require(medium.grassClumps < high.grassClumps);
    Require(high.grassClumps < seriesX.grassClumps);

    Require(low.drsMinScale < medium.drsMinScale);
    Require(medium.drsMinScale < high.drsMinScale);
    Require(high.drsMinScale < seriesX.drsMinScale);

    // Default preset is Medium.
    Require(SamePreset(DefaultQualityPreset(), medium));
    Require(kDefaultQualityTier == QualityTier::Medium);
    Require(QualityTierName(QualityTier::Medium) == "Medium");
}

// -----------------------------------------------------------------------------
//  3. INI round-trip: serialize -> parse -> bit-equal; re-serialize is the
//     canonical form of the original text.
// -----------------------------------------------------------------------------

void TestIniRoundTrip() {
    std::printf("TestIniRoundTrip\n");
    for (const auto tier : {QualityTier::Low, QualityTier::Medium, QualityTier::High,
                            QualityTier::SeriesS, QualityTier::SeriesX}) {
        const QualityPreset original = GetQualityPreset(tier);
        const std::string text = SerializeQualityPreset(original);

        QualityPreset parsed = DefaultQualityPreset();
        Require(ParseQualityPreset(text, parsed));
        Require(SamePreset(parsed, original));

        // Canonical form: parsing and re-serializing reproduces the text byte
        // for byte.
        const std::string again = SerializeQualityPreset(parsed);
        Require(again == text);
    }

    // Serializer is a pure function of its input: two calls, same bytes.
    const std::string a = SerializeQualityPreset(GetQualityPreset(QualityTier::SeriesX));
    const std::string b = SerializeQualityPreset(GetQualityPreset(QualityTier::SeriesX));
    Require(a == b);
    Require(a.size() > 0);
    Require(a.back() == '\n');
    Require(a.rfind("preset_name=SeriesX\n", 0) == 0);

    // Exactly 11 canonical lines.
    int lines = 0;
    for (const char c : a) lines += (c == '\n') ? 1 : 0;
    Require(lines == 11);
}

// -----------------------------------------------------------------------------
//  4. Parser tolerance: CRLF, blank lines, unknown keys, spaces around '='.
// -----------------------------------------------------------------------------

void TestParseTolerantFormatting() {
    std::printf("TestParseTolerantFormatting\n");
    const std::string canonical = SerializeQualityPreset(GetQualityPreset(QualityTier::High));

    // CRLF + trailing newline + blank lines + unknown keys + padded '='.
    std::string noisy;
    noisy += "\r\n";
    noisy += "lead_will_wire_this_key=42\r\n";
    noisy += "  preset_name = High  \r\n";
    noisy += "\r\n";
    noisy += "frame_budget_ms=16.6\r\n";
    noisy += "shadow_resolution=2048\r\n";
    noisy += "volumetric_steps=24\r\n";
    noisy += "water_steps=12\r\n";
    noisy += "foliage_density=0.8\r\n";
    noisy += "grass_clumps=12000\r\n";
    noisy += "rt_ao_enabled=true\r\n";
    noisy += "bloom_enabled=true\r\n";
    noisy += "drs_min_scale=0.66\r\n";
    noisy += "vsync_enabled=true\r\n";
    noisy += "post_render_tweak=hello\r\n";

    QualityPreset parsed = DefaultQualityPreset();
    Require(ParseQualityPreset(noisy, parsed));
    Require(SamePreset(parsed, GetQualityPreset(QualityTier::High)));

    // The same text without any recognized key must fail.
    QualityPreset sink = DefaultQualityPreset();
    Require(!ParseQualityPreset("lead_will_wire_this_key=42\n", sink));
    Require(!ParseQualityPreset("", sink));
    Require(!ParseQualityPreset("garbage without equals sign", sink));

    // A name-only block is valid (name is a recognized key).
    QualityPreset named = DefaultQualityPreset();
    Require(ParseQualityPreset("preset_name=High", named));
    Require(SameName(named, "High"));
    Require(named.cloudRaymarchSteps == DefaultQualityPreset().cloudRaymarchSteps);

    // No preset_name line -> "Custom" default name.
    QualityPreset custom = DefaultQualityPreset();
    Require(ParseQualityPreset("water_steps=9", custom));
    Require(SameName(custom, "Custom"));
    Require(custom.waterSteps == 9);
}

// -----------------------------------------------------------------------------
//  5. Unknown preset name -> default-preset fallback + false. Names are
//     case-insensitive.
// -----------------------------------------------------------------------------

void TestUnknownPresetFallback() {
    std::printf("TestUnknownPresetFallback\n");
    QualityPreset out{};
    out.frameBudgetMs = -123.0f; // sentinel overwritten by the fallback fill

    Require(!TryGetQualityPreset("Ultra", out));
    Require(SamePreset(out, DefaultQualityPreset()));

    Require(!TryGetQualityPreset("", out));
    Require(SamePreset(out, DefaultQualityPreset()));

    Require(!TryGetQualityPreset("high ", out)); // no trimming here: exact name
    Require(SamePreset(out, DefaultQualityPreset()));

    // Case-insensitive lookup of every real name.
    for (const auto tier : {QualityTier::Low, QualityTier::Medium, QualityTier::High,
                            QualityTier::SeriesS, QualityTier::SeriesX}) {
        std::string lower(QualityTierName(tier));
        for (char& c : lower) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        QualityPreset byName{};
        Require(TryGetQualityPreset(lower, byName));
        Require(SamePreset(byName, GetQualityPreset(tier)));
        Require(SameName(byName, QualityTierName(tier)));
    }

    // Tier-name parsing: success and failure.
    QualityTier tier{};
    Require(TryParseQualityTier("seriesx", tier) && tier == QualityTier::SeriesX);
    Require(TryParseQualityTier("SERIES_S_", tier) == false);
    Require(TryParseQualityTier("Ultra", tier) == false);
}

// -----------------------------------------------------------------------------
//  6. Malformed values are rejected; out-of-bounds values clamp to physical
//     bounds. Parsing never produces an unphysical preset.
// -----------------------------------------------------------------------------

void TestParseMalformedAndBounds() {
    std::printf("TestParseMalformedAndBounds\n");

    // Malformed recognized value -> false, out stays physical.
    QualityPreset out = DefaultQualityPreset();
    Require(!ParseQualityPreset("shadow_resolution=abc\n", out));
    Require(IsPowerOfTwo(out.shadowResolution) && out.shadowResolution <= 4096);
    Require(out.frameBudgetMs >= kMinFrameBudgetMs && out.frameBudgetMs <= kMaxFrameBudgetMs);

    Require(!ParseQualityPreset("water_steps=12x\n", out));
    Require(!ParseQualityPreset("frame_budget_ms=\n", out));
    Require(!ParseQualityPreset("foliage_density=0.5,0.6\n", out));
    Require(!ParseQualityPreset("rt_ao_enabled=maybe\n", out));
    Require(!ParseQualityPreset("grass_clumps=-\n", out));

    // Out-of-bounds numbers clamp (and shadow resolution floors to a power
    // of two).
    QualityPreset clamped = DefaultQualityPreset();
    Require(ParseQualityPreset(
        "preset_name=Custom\n"
        "frame_budget_ms=9999.0\n"
        "shadow_resolution=777\n"
        "volumetric_steps=10000\n"
        "water_steps=0\n"
        "foliage_density=4.0\n"
        "grass_clumps=-50\n"
        "drs_min_scale=-1.0\n",
        clamped));
    Require(BitEqual(clamped.frameBudgetMs, kMaxFrameBudgetMs));
    Require(clamped.shadowResolution == 512); // floor pow2 of [256..4096]
    Require(clamped.cloudRaymarchSteps == kMaxCloudRaymarchSteps);
    Require(clamped.waterSteps == kMinWaterSteps);
    Require(BitEqual(clamped.foliageDensity, kMaxDensity));
    Require(clamped.grassClumps == 0);
    Require(BitEqual(clamped.drsMinScale, kMinDensity));

    // NaN budget parses (strtof accepts "nan") and clamps to the lower bound.
    QualityPreset nanBudget = DefaultQualityPreset();
    Require(ParseQualityPreset("frame_budget_ms=nan\n", nanBudget));
    Require(BitEqual(nanBudget.frameBudgetMs, kMinFrameBudgetMs));

    // Bool spellings used across the existing INIs all parse.
    for (const char* spelling : {"true", "1", "yes", "on", "false", "0", "no", "off"}) {
        QualityPreset b = DefaultQualityPreset();
        std::string text = "bloom_enabled=";
        text += spelling;
        text += "\n";
        Require(ParseQualityPreset(text, b));
        const bool expect = (std::strcmp(spelling, "true") == 0 ||
                             std::strcmp(spelling, "1") == 0 ||
                             std::strcmp(spelling, "yes") == 0 ||
                             std::strcmp(spelling, "on") == 0);
        Require(b.bloomEnabled == expect);
    }

    // ClampToPhysicalBounds / FloorPowerOfTwo / IsPowerOfTwo edge cases.
    Require(FloorPowerOfTwo(0) == 1);
    Require(FloorPowerOfTwo(1) == 1);
    Require(FloorPowerOfTwo(2) == 2);
    Require(FloorPowerOfTwo(5) == 4);
    Require(FloorPowerOfTwo(8) == 8);
    Require(FloorPowerOfTwo(1000) == 512);
    Require(FloorPowerOfTwo(-3) == 1);
    Require(FloorPowerOfTwo(1 << 30) == (1 << 30));
    Require(!IsPowerOfTwo(0) && !IsPowerOfTwo(1023) && IsPowerOfTwo(4096));

    QualityPreset weird = DefaultQualityPreset();
    weird.shadowResolution = 3;
    weird.frameBudgetMs = -5.0f;
    weird.foliageDensity = 0.5f;
    const QualityPreset fixed = ClampToPhysicalBounds(weird);
    Require(fixed.shadowResolution == 256); // 3 clamps to the 256 minimum (pow2)
    Require(BitEqual(fixed.frameBudgetMs, kMinFrameBudgetMs));
    Require(SameName(fixed, "Medium")); // clamp never touches the name
}

// -----------------------------------------------------------------------------
//  7. Golden hash: FNV-1a 64 of the serialized default (Medium) preset.
//     Pinned after a manual verification run (see docs/PRESETS_v22.md).
// -----------------------------------------------------------------------------

void TestGoldenHashDefaultPreset() {
    std::printf("TestGoldenHashDefaultPreset\n");
    const std::string goldenText = SerializeQualityPreset(DefaultQualityPreset());
    const std::uint64_t golden = Fnv1a64(goldenText);
    std::printf("  golden default-preset hash = 0x%016llX (%zu bytes)\n",
                static_cast<unsigned long long>(golden), goldenText.size());

    // PINNED GOLDEN — do not change without a deliberate format change
    // documented in docs/PRESETS_v22.md. Verified text (210 bytes):
    //   preset_name=Medium / frame_budget_ms=16.6 / shadow_resolution=1024 /
    //   volumetric_steps=16 / water_steps=8 / foliage_density=0.6 /
    //   grass_clumps=6000 / rt_ao_enabled=true / bloom_enabled=true /
    //   drs_min_scale=0.6 / vsync_enabled=true
    constexpr std::uint64_t kPinned = 0x298C7AE3349E4912ull;
    Require(golden == kPinned);

    // Long-run determinism: serialization is pure, no hidden state drift.
    const QualityPreset def = DefaultQualityPreset();
    for (int i = 0; i < 1000; ++i) {
        Require(SerializeQualityPreset(def) == goldenText);
        Require(SamePreset(DefaultQualityPreset(), def));
    }
}

} // namespace

int main() {
    std::printf("v22g_presets_tests: QualityPresets (Low/Medium/High/SeriesS/SeriesX)\n");

    TestBuiltInPresetsPhysicalBounds();
    TestQualityOrdering();
    TestIniRoundTrip();
    TestParseTolerantFormatting();
    TestUnknownPresetFallback();
    TestParseMalformedAndBounds();
    TestGoldenHashDefaultPreset();

    std::printf("PASS: %d/%d checks\n", g_passes, g_tests);
    return 0;
}

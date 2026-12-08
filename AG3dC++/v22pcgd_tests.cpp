// =============================================================================
//  v22pcgd_tests.cpp
//  AG3D v22b — deterministic district theming / city-style regression tests.
//
//  Plain main() with asserts, in the style of BuildingGenerator_tests.cpp.
//
//  Build (from the AG3dC++ root):
//    cmd /c vcvars64 + cl /std:c++20 /EHsc /I src v22pcgd_tests.cpp
//      src\PCG\v22b\*.cpp /Fe:F:\WinTemp\v22pcgd_tests.exe
//  Run:
//    F:\WinTemp\v22pcgd_tests.exe
// =============================================================================

#include "PCG/v22b/DistrictTheming.h"
#include "PCG/v22b/CityStyleProfile.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace ag3d::pcg::v22b;

namespace {

int g_tests = 0;
int g_passes = 0;
std::string g_failures;

[[noreturn]] void Fail(const char* msg) {
    g_failures += msg;
    g_failures += "\n";
    std::fputs("  FAIL: ", stdout);
    std::fputs(msg, stdout);
    std::fputc('\n', stdout);
    std::abort();
}

#define Require(cond)                                                          \
    do {                                                                       \
        ++g_tests;                                                             \
        if (!(cond)) {                                                         \
            std::string msg = #cond;                                           \
            msg += "  (line ";                                                 \
            msg += std::to_string(__LINE__);                                   \
            msg += ")";                                                        \
            Fail(msg.c_str());                                                 \
        }                                                                      \
        ++g_passes;                                                            \
    } while (0)

[[nodiscard]] bool IsFinite(float v) { return std::isfinite(v); }

// Compare two DistrictThemes for exact equality (determinism check).
bool ThemesEqual(const DistrictTheme& a, const DistrictTheme& b) {
    if (a.district != b.district)
        return false;
    for (std::size_t i = 0; i < kArchetypeCount; ++i)
        if (a.archetypeWeights[i] != b.archetypeWeights[i])
            return false;
    const auto cmpPal = [](const BuildingPalette& x, const BuildingPalette& y) {
        return x.id == y.id && x.wallTint.r == y.wallTint.r &&
               x.wallTint.g == y.wallTint.g && x.wallTint.b == y.wallTint.b &&
               x.glassTint.r == y.glassTint.r && x.glassTint.g == y.glassTint.g &&
               x.glassTint.b == y.glassTint.b && x.trimTint.r == y.trimTint.r &&
               x.trimTint.g == y.trimTint.g && x.trimTint.b == y.trimTint.b &&
               x.roofTint.r == y.roofTint.r && x.roofTint.g == y.roofTint.g &&
               x.roofTint.b == y.roofTint.b && x.accentTint.r == y.accentTint.r &&
               x.accentTint.g == y.accentTint.g && x.accentTint.b == y.accentTint.b;
    };
    if (!cmpPal(a.primaryPalette, b.primaryPalette))
        return false;
    if (!cmpPal(a.alternatePalette, b.alternatePalette))
        return false;
    return a.alternateChance == b.alternateChance && a.minFloors == b.minFloors &&
           a.maxFloors == b.maxFloors && a.minFloorHeight == b.minFloorHeight &&
           a.maxFloorHeight == b.maxFloorHeight &&
           a.windowDensity == b.windowDensity &&
           a.signageProbability == b.signageProbability &&
           a.streetPropDensity == b.streetPropDensity &&
           a.palmOakRatio == b.palmOakRatio && a.roofPropDensity == b.roofPropDensity &&
           a.litFraction == b.litFraction;
}

// Sum of archetype weights.
float WeightSum(const DistrictTheme& t) {
    float s = 0.0f;
    for (std::size_t i = 0; i < kArchetypeCount; ++i)
        s += t.archetypeWeights[i];
    return s;
}

void CheckFiniteTheme(const DistrictTheme& t, const char* ctx) {
    Require(IsFinite(t.minFloorHeight) && IsFinite(t.maxFloorHeight));
    Require(t.minFloorHeight > 0.0f && t.maxFloorHeight > 0.0f &&
            t.maxFloorHeight >= t.minFloorHeight);
    Require(t.minFloors >= 1 && t.maxFloors >= t.minFloors);
    Require(IsFinite(t.windowDensity) && t.windowDensity >= 0.0f &&
            t.windowDensity <= 1.0f);
    Require(IsFinite(t.signageProbability) && t.signageProbability >= 0.0f &&
            t.signageProbability <= 1.0f);
    Require(IsFinite(t.streetPropDensity) && t.streetPropDensity >= 0.0f &&
            t.streetPropDensity <= 1.0f);
    Require(IsFinite(t.palmOakRatio) && t.palmOakRatio >= 0.0f &&
            t.palmOakRatio <= 1.0f);
    Require(IsFinite(t.roofPropDensity) && t.roofPropDensity >= 0.0f &&
            t.roofPropDensity <= 1.0f);
    Require(IsFinite(t.litFraction) && t.litFraction >= 0.0f &&
            t.litFraction <= 1.0f);
    Require(IsFinite(t.alternateChance) && t.alternateChance >= 0.0f &&
            t.alternateChance <= 1.0f);
    for (std::size_t i = 0; i < kArchetypeCount; ++i)
        Require(IsFinite(t.archetypeWeights[i]) && t.archetypeWeights[i] >= 0.0f);
}

}  // namespace

int main() {
    std::printf("=== v22pcgd Tests: District Theming / City Style Profile ===\n\n");

    // ------------------------------------------------------------------
    // Test 1: District tables load and validate.
    // ------------------------------------------------------------------
    std::printf("--- Test 1: theme table validation ---\n");
    {
        std::string err;
        Require(ValidateThemingTables(err));
        Require(err.empty());
    }

    // ------------------------------------------------------------------
    // Test 2: Determinism — same district/seed -> identical theme twice.
    // ------------------------------------------------------------------
    std::printf("--- Test 2: theme determinism ---\n");
    {
        const DistrictType districts[kDistrictCount] = {
            DistrictType::DowntownHighRise, DistrictType::MidtownShops,
            DistrictType::Industrial,      DistrictType::Suburban,
            DistrictType::Residential,     DistrictType::Beachfront,
            DistrictType::Marina,          DistrictType::Historic,
        };
        for (std::size_t d = 0; d < kDistrictCount; ++d) {
            const DistrictTheme& a = ThemeForDistrict(districts[d]);
            const DistrictTheme& b = ThemeForDistrict(districts[d]);
            Require(ThemesEqual(a, b));
            CheckFiniteTheme(a, "theme");
            // Heights positive.
            Require(DistrictHeightMinMeters(districts[d]) > 0.0f);
            Require(DistrictHeightMaxMeters(districts[d]) > 0.0f);
            Require(DistrictHeightMaxMeters(districts[d]) >=
                    DistrictHeightMinMeters(districts[d]));
        }
    }

    // ------------------------------------------------------------------
    // Test 3: Weights sum to 1 for every district.
    // ------------------------------------------------------------------
    std::printf("--- Test 3: archetype weights sum to 1 ---\n");
    {
        const float kEps = 1e-4f;
        for (std::size_t d = 0; d < kDistrictCount; ++d) {
            const DistrictType district = static_cast<DistrictType>(d);
            const DistrictTheme& t = ThemeForDistrict(district);
            const float sum = WeightSum(t);
            Require(std::fabs(sum - 1.0f) <= kEps);
        }
    }

    // ------------------------------------------------------------------
    // Test 4: District -> palette mapping stable.
    // ------------------------------------------------------------------
    std::printf("--- Test 4: district->palette mapping stable ---\n");
    {
        const struct {
            DistrictType district;
            PaletteId expected;
        } cases[] = {
            {DistrictType::DowntownHighRise, PaletteId::Concrete},
            {DistrictType::MidtownShops, PaletteId::Concrete},
            {DistrictType::Industrial, PaletteId::Concrete},
            {DistrictType::Suburban, PaletteId::Concrete},
            {DistrictType::Residential, PaletteId::Concrete},
            {DistrictType::Beachfront, PaletteId::PastelMiami},
            {DistrictType::Marina, PaletteId::Concrete},
            {DistrictType::Historic, PaletteId::Concrete},
        };
        for (const auto& c : cases) {
            const DistrictTheme& t = ThemeForDistrict(c.district);
            Require(t.primaryPalette.id == c.expected);
            // Stability: call again, same id.
            const DistrictTheme& t2 = ThemeForDistrict(c.district);
            Require(t2.primaryPalette.id == t.primaryPalette.id);
        }
        // Beachfront must use PastelMiami (Miami colors contract).
        Require(ThemeForDistrict(DistrictType::Beachfront).primaryPalette.id ==
                PaletteId::PastelMiami);
    }

    // ------------------------------------------------------------------
    // Test 5: SelectArchetype determinism (same seed RNG -> same pick).
    // ------------------------------------------------------------------
    std::printf("--- Test 5: archetype selection determinism ---\n");
    {
        const DistrictTheme& t = ThemeForDistrict(DistrictType::DowntownHighRise);
        std::vector<BuildingArchetype> picksA, picksB;
        for (int i = 0; i < 200; ++i) {
            ag3d::DeterministicRng rngA(12345u + static_cast<uint32_t>(i));
            ag3d::DeterministicRng rngB(12345u + static_cast<uint32_t>(i));
            picksA.push_back(SelectArchetype(t, rngA));
            picksB.push_back(SelectArchetype(t, rngB));
        }
        Require(picksA == picksB);
        // Every picked archetype must have nonzero weight in the theme.
        for (BuildingArchetype pick : picksA) {
            Require(t.archetypeWeights[static_cast<std::size_t>(pick)] > 0.0f);
        }
    }

    // ------------------------------------------------------------------
    // Test 6: CityStyleProfile validation.
    // ------------------------------------------------------------------
    std::printf("--- Test 6: profile validation ---\n");
    {
        std::string err;
        Require(ValidateProfiles(err));
        Require(err.empty());
    }

    // ------------------------------------------------------------------
    // Test 7: Profile lookup stability + bounds.
    // ------------------------------------------------------------------
    std::printf("--- Test 7: profile lookup and bounds ---\n");
    {
        Require(ProfileById(StyleProfileId::MiamiVice).id == StyleProfileId::MiamiVice);
        Require(ProfileById(StyleProfileId::GTA6Leonida).id == StyleProfileId::GTA6Leonida);
        Require(ProfileById(StyleProfileId::NightCity).id == StyleProfileId::NightCity);
        Require(ProfileByName("MiamiVice").id == StyleProfileId::MiamiVice);
        Require(ProfileByName("miamivice").id == StyleProfileId::MiamiVice);  // case-insensitive
        Require(ProfileByName("GTA6Leonida").id == StyleProfileId::GTA6Leonida);
        Require(ProfileByName("NightCity").id == StyleProfileId::NightCity);
        // Stability.
        Require(ProfileByName("MiamiVice").name == ProfileById(StyleProfileId::MiamiVice).name);

        const StyleProfile& mv = ProfileById(StyleProfileId::MiamiVice);
        const StyleProfile& nc = ProfileById(StyleProfileId::NightCity);
        Require(mv.minFloors >= 1 && mv.maxFloors >= mv.minFloors);
        Require(mv.minFloorHeight > 0.0f && mv.maxFloorHeight > 0.0f &&
                mv.maxFloorHeight >= mv.minFloorHeight);
        Require(nc.minFloors >= 1 && nc.maxFloors >= nc.minFloors);
        Require(nc.minFloorHeight > 0.0f && nc.maxFloorHeight > 0.0f &&
                nc.maxFloorHeight >= nc.minFloorHeight);
        // Densities in [0,1].
        for (const StyleProfile* p : {&mv, &nc, &ProfileById(StyleProfileId::GTA6Leonida)}) {
            Require(p->windowDensity >= 0.0f && p->windowDensity <= 1.0f);
            Require(p->signageProbability >= 0.0f && p->signageProbability <= 1.0f);
            Require(p->streetPropDensity >= 0.0f && p->streetPropDensity <= 1.0f);
            Require(p->palmOakRatio >= 0.0f && p->palmOakRatio <= 1.0f);
            Require(p->roofPropDensity >= 0.0f && p->roofPropDensity <= 1.0f);
            Require(p->litFraction >= 0.0f && p->litFraction <= 1.0f);
            Require(p->variationStrength >= 0.0f && p->variationStrength <= 1.0f);
            Require(p->paletteBlendWeight >= 0.0f && p->paletteBlendWeight <= 1.0f);
        }
        // NightCity signature: very tall, high window/signage density, almost no palms.
        Require(nc.minFloors >= 10);
        Require(nc.windowDensity >= 0.8f);
        Require(nc.signageProbability >= 0.8f);
        Require(nc.palmOakRatio <= 0.1f);
        // MiamiVice signature: pastel, palm-heavy.
        Require(mv.palmOakRatio >= 0.8f);
        Require(mv.palette.id == PaletteId::PastelMiami);
    }

    // ------------------------------------------------------------------
    // Test 8: ApplyProfileToDistrict determinism + validity.
    // ------------------------------------------------------------------
    std::printf("--- Test 8: ApplyProfileToDistrict determinism ---\n");
    {
        const DistrictTheme& base = ThemeForDistrict(DistrictType::Beachfront);
        const StyleProfile& mv = ProfileById(StyleProfileId::MiamiVice);
        const StyleProfile& nc = ProfileById(StyleProfileId::NightCity);

        const DistrictTheme out1 =
            ApplyProfileToDistrict(base, mv, 987654321u, DistrictType::Beachfront);
        const DistrictTheme out2 =
            ApplyProfileToDistrict(base, mv, 987654321u, DistrictType::Beachfront);
        Require(ThemesEqual(out1, out2));

        const DistrictTheme outNc =
            ApplyProfileToDistrict(base, nc, 987654321u, DistrictType::Beachfront);
        Require(!ThemesEqual(out1, outNc));  // different profiles differ

        // Validity of outputs.
        CheckFiniteTheme(out1, "applied MiamiVice");
        CheckFiniteTheme(outNc, "applied NightCity");
        Require(std::fabs(WeightSum(out1) - 1.0f) <= 1e-4f);
        Require(std::fabs(WeightSum(outNc) - 1.0f) <= 1e-4f);
        Require(out1.minFloors >= 1 && out1.maxFloors >= out1.minFloors);
        Require(outNc.minFloors >= 1 && outNc.maxFloors >= outNc.minFloors);
        Require(out1.minFloorHeight > 0.0f && out1.maxFloorHeight > 0.0f &&
                out1.maxFloorHeight >= out1.minFloorHeight);
        Require(outNc.minFloorHeight > 0.0f && outNc.maxFloorHeight > 0.0f &&
                outNc.maxFloorHeight >= outNc.minFloorHeight);
        // NightCity applied theme should be skewed tall.
        Require(outNc.minFloors >= base.minFloors);
    }

    // ------------------------------------------------------------------
    // Test 9: BlendProfiles determinism + clamp + weight bounds.
    // ------------------------------------------------------------------
    std::printf("--- Test 9: BlendProfiles clamp & determinism ---\n");
    {
        const StyleProfile& a = ProfileById(StyleProfileId::MiamiVice);
        const StyleProfile& b = ProfileById(StyleProfileId::NightCity);

        const StyleProfile blend0 = BlendProfiles(a, b, 0.0f);
        const StyleProfile blend1 = BlendProfiles(a, b, 1.0f);
        const StyleProfile blendNeg = BlendProfiles(a, b, -1000.0f);  // clamped to 0
        const StyleProfile blendPos = BlendProfiles(a, b, 1000.0f);   // clamped to 1
        const StyleProfile blend05 = BlendProfiles(a, b, 0.5f);
        const StyleProfile blend05b = BlendProfiles(a, b, 0.5f);      // determinism

        Require(blend0.paletteBlendWeight == a.paletteBlendWeight);
        Require(blend1.paletteBlendWeight == b.paletteBlendWeight);
        Require(blendNeg.paletteBlendWeight == a.paletteBlendWeight);  // clamped
        Require(blendPos.paletteBlendWeight == b.paletteBlendWeight);  // clamped
        Require(blend05.windowDensity == blend05b.windowDensity);
        Require(blend05.signageProbability == blend05b.signageProbability);
        Require(blend05.palmOakRatio == blend05b.palmOakRatio);
        Require(blend05.archetypeSkew[static_cast<std::size_t>(
                    BuildingArchetype::MiamiArtDeco)] ==
                blend05b.archetypeSkew[static_cast<std::size_t>(
                    BuildingArchetype::MiamiArtDeco)]);

        // Clamped values match the 0/1 extremes exactly.
        Require(blendNeg.windowDensity == blend0.windowDensity);
        Require(blendPos.windowDensity == blend1.windowDensity);
        Require(blendNeg.palmOakRatio == blend0.palmOakRatio);
        Require(blendPos.palmOakRatio == blend1.palmOakRatio);

        // 0.5 blend is between the two (or equal).
        Require(blend05.windowDensity >=
                    std::min(a.windowDensity, b.windowDensity) &&
                blend05.windowDensity <=
                    std::max(a.windowDensity, b.windowDensity));
        Require(blend05.palmOakRatio >= std::min(a.palmOakRatio, b.palmOakRatio) &&
                blend05.palmOakRatio <= std::max(a.palmOakRatio, b.palmOakRatio));

        // All floats finite.
        for (std::size_t s = 0; s < kArchetypeCount; ++s)
            Require(std::isfinite(blend05.archetypeSkew[s]));
        Require(std::isfinite(blend05.minFloorHeight) &&
                std::isfinite(blend05.maxFloorHeight));
        Require(blend05.minFloorHeight > 0.0f && blend05.maxFloorHeight > 0.0f &&
                blend05.maxFloorHeight >= blend05.minFloorHeight);
        Require(blend05.variationStrength >= 0.0f && blend05.variationStrength <= 1.0f);
    }

    // ------------------------------------------------------------------
    // Test 10: No NaN anywhere across all tables/profiles/blends.
    // ------------------------------------------------------------------
    std::printf("--- Test 10: global NaN scan ---\n");
    {
        for (std::size_t d = 0; d < kDistrictCount; ++d) {
            const DistrictTheme& t = ThemeForDistrict(static_cast<DistrictType>(d));
            CheckFiniteTheme(t, "nan scan");
            Require(std::fabs(WeightSum(t) - 1.0f) <= 1e-4f);
            Require(std::isfinite(DistrictHeightMinMeters(static_cast<DistrictType>(d))));
            Require(std::isfinite(DistrictHeightMaxMeters(static_cast<DistrictType>(d))));
        }
        for (std::size_t p = 0; p < kStyleProfileCount; ++p) {
            const StyleProfile& prof = ProfileById(static_cast<StyleProfileId>(p));
            Require(std::isfinite(prof.minFloorHeight) &&
                    std::isfinite(prof.maxFloorHeight));
            for (std::size_t s = 0; s < kArchetypeCount; ++s)
                Require(std::isfinite(prof.archetypeSkew[s]));
        }
        const StyleProfile blend = BlendProfiles(
            ProfileById(StyleProfileId::MiamiVice),
            ProfileById(StyleProfileId::NightCity), 0.333f);
        for (std::size_t s = 0; s < kArchetypeCount; ++s)
            Require(std::isfinite(blend.archetypeSkew[s]));
        Require(std::isfinite(blend.minFloorHeight) &&
                std::isfinite(blend.maxFloorHeight));
    }

    // ------------------------------------------------------------------
    // Summary.
    // ------------------------------------------------------------------
    std::printf("\n=== v22pcgd Tests: %d / %d checks passed ===\n", g_passes, g_tests);
    if (g_failures.empty()) {
        std::puts("ALL TESTS PASSED");
        return 0;
    }
    std::puts("SOME TESTS FAILED");
    return 1;
}

// =============================================================================
//  DistrictTheming.cpp
//  AG3D v22b — deterministic district theming / city-style module.
//
//  Pure C++20. No renderer deps; depends only on src/Core/Math (AGMath.h).
// =============================================================================
#include "PCG/v22b/DistrictTheming.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace ag3d::pcg::v22b {
namespace {

[[nodiscard]] inline bool IsFinite(float v) noexcept {
    return std::isfinite(v);
}

[[nodiscard]] inline bool IsFinite(const Color3& c) noexcept {
    return IsFinite(c.r) && IsFinite(c.g) && IsFinite(c.b);
}

[[nodiscard]] inline bool IsFinite(const BuildingPalette& p) noexcept {
    return IsFinite(p.wallTint) && IsFinite(p.glassTint) && IsFinite(p.trimTint) &&
           IsFinite(p.roofTint) && IsFinite(p.accentTint);
}

[[nodiscard]] inline float Clamp01(float v) noexcept {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

// Case-insensitive compare of a string_view against a literal.
[[nodiscard]] inline bool Eqi(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char ca = static_cast<char>(a[i]);
        const char cb = static_cast<char>(b[i]);
        char la = (ca >= 'A' && ca <= 'Z') ? static_cast<char>(ca + 32) : ca;
        char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<char>(cb + 32) : cb;
        if (la != lb)
            return false;
    }
    return true;
}

}  // namespace

// -----------------------------------------------------------------------------
//  District <-> CityDistrictType mapping
// -----------------------------------------------------------------------------

DistrictType DistrictForCityDistrict(CityDistrictType cityDistrict) noexcept {
    switch (cityDistrict) {
        case CityDistrictType::DowntownHighRise: return DistrictType::DowntownHighRise;
        case CityDistrictType::MidtownShops: return DistrictType::MidtownShops;
        case CityDistrictType::Industrial: return DistrictType::Industrial;
        case CityDistrictType::Suburban: return DistrictType::Suburban;
        default: return DistrictType::MidtownShops;
    }
}

DistrictType DistrictByName(std::string_view name) noexcept {
    if (Eqi(name, "downtown")) return DistrictType::DowntownHighRise;
    if (Eqi(name, "dowighthrise")) return DistrictType::DowntownHighRise;
    if (Eqi(name, "midtown")) return DistrictType::MidtownShops;
    if (Eqi(name, "midtownshops")) return DistrictType::MidtownShops;
    if (Eqi(name, "shops")) return DistrictType::MidtownShops;
    if (Eqi(name, "industrial")) return DistrictType::Industrial;
    if (Eqi(name, "suburban")) return DistrictType::Suburban;
    if (Eqi(name, "residential")) return DistrictType::Residential;
    if (Eqi(name, "res")) return DistrictType::Residential;
    if (Eqi(name, "beachfront")) return DistrictType::Beachfront;
    if (Eqi(name, "beach")) return DistrictType::Beachfront;
    if (Eqi(name, "marina")) return DistrictType::Marina;
    if (Eqi(name, "historic")) return DistrictType::Historic;
    if (Eqi(name, "heritage")) return DistrictType::Historic;
    return static_cast<DistrictType>(kDistrictCount);  // invalid sentinel
}

std::string_view DistrictName(DistrictType district) noexcept {
    switch (district) {
        case DistrictType::DowntownHighRise: return "DowntownHighRise";
        case DistrictType::MidtownShops: return "MidtownShops";
        case DistrictType::Industrial: return "Industrial";
        case DistrictType::Suburban: return "Suburban";
        case DistrictType::Residential: return "Residential";
        case DistrictType::Beachfront: return "Beachfront";
        case DistrictType::Marina: return "Marina";
        case DistrictType::Historic: return "Historic";
        default: return "Invalid";
    }
}

// -----------------------------------------------------------------------------
//  Palette definitions
// -----------------------------------------------------------------------------

namespace {

constexpr BuildingPalette kPaletteConcrete{
    PaletteId::Concrete,
    {0.62f, 0.62f, 0.60f},  // wall
    {0.25f, 0.42f, 0.52f},  // glass
    {0.22f, 0.22f, 0.24f},  // trim
    {0.32f, 0.32f, 0.34f},  // roof
    {1.00f, 1.00f, 1.00f},  // accent
};

constexpr BuildingPalette kPaletteArtDeco{
    PaletteId::ArtDeco,
    {0.88f, 0.84f, 0.78f},  // wall (cream)
    {0.35f, 0.25f, 0.50f},  // glass (deep purple)
    {0.25f, 0.20f, 0.14f},  // trim (dark bronze)
    {0.42f, 0.38f, 0.32f},  // roof
    {1.00f, 0.82f, 0.18f},  // accent (gold)
};

constexpr BuildingPalette kPalettePastelMiami{
    PaletteId::PastelMiami,
    {0.94f, 0.82f, 0.86f},  // wall (pastel pink)
    {0.45f, 0.62f, 0.80f},  // glass (aqua)
    {0.92f, 0.72f, 0.42f},  // trim (mango)
    {0.80f, 0.70f, 0.62f},  // roof (sand)
    {1.00f, 0.45f, 0.60f},  // accent (neon pink)
};

}  // namespace

// -----------------------------------------------------------------------------
//  Theme tables (indexed by DistrictType). All weight arrays sum to 1.0.
// -----------------------------------------------------------------------------

namespace {

struct ThemeEntry {
    DistrictType district;
    float weights[kArchetypeCount];
    const BuildingPalette* primary;
    const BuildingPalette* alternate;
    float alternateChance;
    int minFloors;
    int maxFloors;
    float minFloorHeight;
    float maxFloorHeight;
    float windowDensity;
    float signageProbability;
    float streetPropDensity;
    float palmOakRatio;
    float roofPropDensity;
    float litFraction;
};

constexpr ThemeEntry kThemes[kDistrictCount] = {
    // ---------------------------------------------------------------- Downtown
    ThemeEntry{
        DistrictType::DowntownHighRise,
        {0.22f, 0.05f, 0.03f, 0.02f, 0.14f, 0.14f, 0.12f, 0.10f, 0.08f,
         0.04f, 0.04f, 0.01f, 0.01f, 0.00f},
        &kPaletteConcrete, &kPaletteArtDeco, 0.10f,
        18, 60, 3.4f, 4.2f,
        0.85f, 0.30f, 0.55f, 0.15f, 0.40f, 0.65f,
    },
    // ---------------------------------------------------------------- Midtown
    ThemeEntry{
        DistrictType::MidtownShops,
        {0.05f, 0.05f, 0.33f, 0.02f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
         0.03f, 0.05f, 0.25f, 0.20f, 0.02f},
        &kPaletteConcrete, &kPaletteArtDeco, 0.05f,
        3, 9, 3.2f, 4.0f,
        0.60f, 0.70f, 0.85f, 0.25f, 0.25f, 0.45f,
    },
    // ---------------------------------------------------------------- Industrial
    ThemeEntry{
        DistrictType::Industrial,
        {0.05f, 0.05f, 0.05f, 0.50f, 0.00f, 0.00f, 0.00f, 0.00f, 0.05f,
         0.00f, 0.00f, 0.00f, 0.00f, 0.30f},
        &kPaletteConcrete, &kPaletteConcrete, 0.00f,
        1, 4, 4.0f, 6.0f,
        0.15f, 0.10f, 0.15f, 0.05f, 0.50f, 0.15f,
    },
    // ---------------------------------------------------------------- Suburban
    ThemeEntry{
        DistrictType::Suburban,
        {0.05f, 0.03f, 0.15f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
         0.05f, 0.00f, 0.40f, 0.30f, 0.02f},
        &kPaletteConcrete, &kPaletteConcrete, 0.00f,
        1, 3, 3.0f, 3.8f,
        0.55f, 0.15f, 0.40f, 0.35f, 0.15f, 0.35f,
    },
    // ------------------------------------------------------------- Residential
    ThemeEntry{
        DistrictType::Residential,
        {0.20f, 0.05f, 0.10f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
         0.05f, 0.05f, 0.30f, 0.25f, 0.00f},
        &kPaletteConcrete, &kPalettePastelMiami, 0.20f,
        2, 16, 3.0f, 3.6f,
        0.65f, 0.10f, 0.50f, 0.55f, 0.20f, 0.55f,
    },
    // -------------------------------------------------------------- Beachfront
    ThemeEntry{
        DistrictType::Beachfront,
        {0.15f, 0.00f, 0.05f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
         0.40f, 0.30f, 0.00f, 0.10f, 0.00f},
        &kPalettePastelMiami, &kPaletteConcrete, 0.25f,
        6, 24, 3.2f, 4.2f,
        0.75f, 0.55f, 0.80f, 0.90f, 0.30f, 0.50f,
    },
    // ---------------------------------------------------------------- Marina
    ThemeEntry{
        DistrictType::Marina,
        {0.15f, 0.00f, 0.10f, 0.30f, 0.00f, 0.00f, 0.00f, 0.00f, 0.05f,
         0.00f, 0.30f, 0.00f, 0.00f, 0.10f},
        &kPaletteConcrete, &kPalettePastelMiami, 0.20f,
        1, 8, 3.5f, 4.5f,
        0.50f, 0.35f, 0.55f, 0.70f, 0.40f, 0.40f,
    },
    // ---------------------------------------------------------------- Historic
    ThemeEntry{
        DistrictType::Historic,
        {0.00f, 0.15f, 0.10f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.10f,
         0.00f, 0.00f, 0.30f, 0.35f, 0.00f},
        &kPaletteConcrete, &kPaletteArtDeco, 0.05f,
        2, 6, 3.4f, 4.4f,
        0.50f, 0.20f, 0.65f, 0.20f, 0.10f, 0.30f,
    },
};

}  // namespace

const DistrictTheme& ThemeForDistrict(DistrictType district) noexcept {
    using Table = std::array<DistrictTheme, kDistrictCount>;
    static const Table kTable = [] {
        Table t{};
        for (std::size_t i = 0; i < kDistrictCount; ++i) {
            const ThemeEntry& e = kThemes[i];
            DistrictTheme d{};
            d.district = e.district;
            for (std::size_t w = 0; w < kArchetypeCount; ++w)
                d.archetypeWeights[w] = e.weights[w];
            d.primaryPalette = *e.primary;
            d.alternatePalette = *e.alternate;
            d.alternateChance = e.alternateChance;
            d.minFloors = e.minFloors;
            d.maxFloors = e.maxFloors;
            d.minFloorHeight = e.minFloorHeight;
            d.maxFloorHeight = e.maxFloorHeight;
            d.windowDensity = e.windowDensity;
            d.signageProbability = e.signageProbability;
            d.streetPropDensity = e.streetPropDensity;
            d.palmOakRatio = e.palmOakRatio;
            d.roofPropDensity = e.roofPropDensity;
            d.litFraction = e.litFraction;
            t[i] = d;
        }
        return t;
    }();
    const std::size_t index = static_cast<std::size_t>(district);
    const std::size_t safe =
        (index >= kDistrictCount) ? static_cast<std::size_t>(DistrictType::MidtownShops) : index;
    return kTable[safe];
}

BuildingArchetype SelectArchetype(const DistrictTheme& theme,
                                  DeterministicRng& rng) noexcept {
    // Correct weighted sampling: draw ONE uniform r in [0, totalWeight), then
    // walk the cumulative sum (drawing a fresh random per iteration skews the
    // distribution — empirically proven: w=0.05 observed as 0.21).
    float total = 0.0f;
    for (std::size_t i = 0; i < kArchetypeCount; ++i) {
        const float w = theme.archetypeWeights[i];
        if (IsFinite(w) && w > 0.0f)
            total += w;
    }
    if (total <= 0.0f) {
        // All weights invalid: deterministic fallback to the largest raw weight.
        std::size_t best = 0;
        float bestW = theme.archetypeWeights[0];
        for (std::size_t i = 1; i < kArchetypeCount; ++i) {
            if (theme.archetypeWeights[i] > bestW) {
                bestW = theme.archetypeWeights[i];
                best = i;
            }
        }
        return static_cast<BuildingArchetype>(best);
    }
    const float r = rng.NextFloat01() * total;
    float cumulative = 0.0f;
    for (std::size_t i = 0; i < kArchetypeCount; ++i) {
        const float w = theme.archetypeWeights[i];
        if (!IsFinite(w) || w <= 0.0f)
            continue;
        cumulative += w;
        if (r < cumulative) {
            return static_cast<BuildingArchetype>(i);
        }
    }
    return static_cast<BuildingArchetype>(kArchetypeCount - 1);
    // Fallback: pick the largest weight deterministically.
    std::size_t best = 0;
    float bestW = theme.archetypeWeights[0];
    for (std::size_t i = 1; i < kArchetypeCount; ++i) {
        if (theme.archetypeWeights[i] > bestW) {
            bestW = theme.archetypeWeights[i];
            best = i;
        }
    }
    return static_cast<BuildingArchetype>(best);
}

const BuildingPalette& SelectPalette(const DistrictTheme& theme,
                                     DeterministicRng& rng) noexcept {
    if (theme.alternateChance > 0.0f && rng.NextFloat01() < theme.alternateChance &&
        theme.alternatePalette.id != theme.primaryPalette.id) {
        return theme.alternatePalette;
    }
    return theme.primaryPalette;
}

float DistrictHeightMinMeters(DistrictType district) noexcept {
    const auto& t = ThemeForDistrict(district);
    return static_cast<float>(t.minFloors) * t.minFloorHeight;
}

float DistrictHeightMaxMeters(DistrictType district) noexcept {
    const auto& t = ThemeForDistrict(district);
    return static_cast<float>(t.maxFloors) * t.maxFloorHeight;
}

bool ValidateThemingTables(std::string& outError) noexcept {
    outError.clear();
    const float kEps = 1e-4f;
    for (std::size_t i = 0; i < kDistrictCount; ++i) {
        const DistrictType district = static_cast<DistrictType>(i);
        const DistrictTheme& t = ThemeForDistrict(district);

        float weightSum = 0.0f;
        for (std::size_t w = 0; w < kArchetypeCount; ++w) {
            const float v = t.archetypeWeights[w];
            if (!IsFinite(v)) {
                outError += "NaN/Inf archetype weight for ";
                outError += DistrictName(district);
                outError += " archetype ";
                outError += std::to_string(w);
                outError += "\n";
                return false;
            }
            if (v < 0.0f) {
                outError += "negative archetype weight for ";
                outError += DistrictName(district);
                outError += "\n";
                return false;
            }
            weightSum += v;
        }
        if (std::fabs(weightSum - 1.0f) > kEps) {
            outError += "archetype weights do not sum to 1 for ";
            outError += DistrictName(district);
            outError += " (sum=";
            outError += std::to_string(weightSum);
            outError += ")\n";
            return false;
        }
        if (!IsFinite(t.primaryPalette) || !IsFinite(t.alternatePalette)) {
            outError += "non-finite palette for " + std::string(DistrictName(district)) + "\n";
            return false;
        }
        if (Clamp01(t.alternateChance) != t.alternateChance) {
            outError += "alternateChance out of [0,1] for " +
                        std::string(DistrictName(district)) + "\n";
            return false;
        }
        if (t.minFloors < 1 || t.maxFloors < t.minFloors) {
            outError += "invalid floor range for " + std::string(DistrictName(district)) + "\n";
            return false;
        }
        if (!IsFinite(t.minFloorHeight) || !IsFinite(t.maxFloorHeight) ||
            t.minFloorHeight <= 0.0f || t.maxFloorHeight < t.minFloorHeight) {
            outError += "invalid floor heights for " + std::string(DistrictName(district)) + "\n";
            return false;
        }
        for (const float v : {t.windowDensity, t.signageProbability,
                              t.streetPropDensity, t.palmOakRatio,
                              t.roofPropDensity, t.litFraction}) {
            if (!IsFinite(v) || v < 0.0f || v > 1.0f) {
                outError += "density out of [0,1] for " + std::string(DistrictName(district)) +
                            "\n";
                return false;
            }
        }
    }
    return true;
}

}  // namespace ag3d::pcg::v22b

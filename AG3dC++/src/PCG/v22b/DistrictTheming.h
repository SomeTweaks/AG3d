// =============================================================================
//  DistrictTheming.h
//  AG3D v22b — deterministic district theming / city-style module.
//
//  Maps a district type (from CityRoadGridGenerator lots: downtown, residential,
//  industrial, beachfront, marina, historic, ...) + seed -> building archetype
//  weights, palette (concrete / art-deco / pastel Miami), height range, window
//  density, signage probability, street prop density, palm vs oak ratio.
//
//  Pure data tables + selector functions. No renderer deps; depends only on
//  src/Core/Math (AGMath.h) for DeterministicRng / HashCombine / Lerp.
//
//  Conventions (inherited from AG3D): Y-up, left-handed. All floats finite,
//  archetype weights sum to 1.0, heights positive.
// =============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Core/Math/AGMath.h"
#include "PCG/CityRoadGridGenerator.h"

namespace ag3d::pcg::v22b {

// Mirror of ag3d::DistrictStyle (BuildingGenerator.h) so this module stays
// decoupled from the building generator while remaining interchangeable with it.
// Serialized values must stay stable: only append, never renumber.
enum class BuildingArchetype : std::uint8_t {
    ModernBalconyHighRise = 0,
    SteppedCivicCenter = 1,
    MidtownShopBlock = 2,
    WaterfrontWarehouse = 3,
    DowntownDiagonalSlopedGlass = 4,
    DowntownWhiteRibbedPodium = 5,
    DowntownCantileveredCrown = 6,
    DowntownCurvedSail = 7,
    DowntownLimestoneBlock = 8,
    MiamiArtDeco = 9,
    ModernGlassTower = 10,
    BrickWalkUp = 11,
    ArtNouveau = 12,
    Brutalist = 13,
};
static constexpr std::size_t kArchetypeCount =
    static_cast<std::size_t>(BuildingArchetype::Brutalist) + 1;

// Extended district set. The first four values mirror ag3d::pcg::CityDistrictType
// so lots can be themed without renumbering; 4..7 are v22b additions.
enum class DistrictType : std::uint8_t {
    DowntownHighRise = 0,
    MidtownShops = 1,
    Industrial = 2,
    Suburban = 3,
    Residential = 4,
    Beachfront = 5,
    Marina = 6,
    Historic = 7,
};
static constexpr std::size_t kDistrictCount =
    static_cast<std::size_t>(DistrictType::Historic) + 1;

enum class PaletteId : std::uint8_t { Concrete = 0, ArtDeco = 1, PastelMiami = 2 };

struct Color3 {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

struct BuildingPalette {
    PaletteId id = PaletteId::Concrete;
    Color3 wallTint{0.6f, 0.6f, 0.6f};
    Color3 glassTint{0.2f, 0.4f, 0.5f};
    Color3 trimTint{0.2f, 0.2f, 0.22f};
    Color3 roofTint{0.3f, 0.3f, 0.35f};
    Color3 accentTint{1.0f, 1.0f, 1.0f};  // signage / neon accents
};

struct DistrictTheme {
    DistrictType district = DistrictType::DowntownHighRise;
    std::array<float, kArchetypeCount> archetypeWeights{};  // must sum to 1.0
    BuildingPalette primaryPalette{};
    BuildingPalette alternatePalette{};
    float alternateChance = 0.0f;          // 0..1 : chance to use alternate palette
    int minFloors = 1;
    int maxFloors = 1;
    float minFloorHeight = 3.0f;           // metres, > 0
    float maxFloorHeight = 4.0f;           // metres, > 0, >= minFloorHeight
    float windowDensity = 0.5f;            // 0..1 glazed facade fraction
    float signageProbability = 0.0f;       // 0..1 per building
    float streetPropDensity = 0.5f;        // 0..1 props per sidewalk metre
    float palmOakRatio = 0.5f;             // 0..1, 1 = all palm, 0 = all oak
    float roofPropDensity = 0.3f;          // 0..1 roof props per building
    float litFraction = 0.5f;              // 0..1 upper-floor rooms lit at night
};

// Convert a CityRoadGridGenerator lot district -> v22b district.
[[nodiscard]] DistrictType DistrictForCityDistrict(
    CityDistrictType cityDistrict) noexcept;

// Resolve a district by display name (case-insensitive). Returns a value equal
// to kDistrictCount (invalid) on miss; callers should compare against that.
[[nodiscard]] DistrictType DistrictByName(std::string_view name) noexcept;
[[nodiscard]] std::string_view DistrictName(DistrictType district) noexcept;

// Const, deterministic theme tables. Same input always returns the same theme.
[[nodiscard]] const DistrictTheme& ThemeForDistrict(DistrictType district) noexcept;

// Deterministic archetype pick from the theme weights (cumulative distribution
// drawn with rng). Returns ModernBalconyHighRise as a safe fallback if the table
// is degenerate.
[[nodiscard]] BuildingArchetype SelectArchetype(
    const DistrictTheme& theme, DeterministicRng& rng) noexcept;

// Primary or alternate palette, chosen by alternateChance using rng.
[[nodiscard]] const BuildingPalette& SelectPalette(
    const DistrictTheme& theme, DeterministicRng& rng) noexcept;

// Height bounds in metres for a district (approximate: floors * floor height).
[[nodiscard]] float DistrictHeightMinMeters(DistrictType district) noexcept;
[[nodiscard]] float DistrictHeightMaxMeters(DistrictType district) noexcept;

// Validate every theme table: finite values, weights sum to 1 (within 1e-4),
// positive heights, densities in [0,1], no NaN. Fills outError on failure.
[[nodiscard]] bool ValidateThemingTables(std::string& outError) noexcept;

}  // namespace ag3d::pcg::v22b

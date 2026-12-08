// =============================================================================
//  CityStyleProfile.h
//  AG3D v22b — named city style profiles + deterministic blending.
//
//  A profile (e.g. "MiamiVice", "GTA6Leonida", "NightCity") is a parameter
//  bundle: archetype skew, palette, height range, window density, signage
//  probability, street prop density, palm vs oak ratio, roof prop density,
//  lit fraction, and a per-seed variation strength.
//
//  Profiles blend two profiles by weight for transition zones, and a profile
//  is applied to a base district theme deterministically via a seed.
//
//  Pure C++20. No renderer deps; depends only on src/Core/Math (AGMath.h) and
//  v22b/DistrictTheming.h.
// =============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "PCG/v22b/DistrictTheming.h"

namespace ag3d::pcg::v22b {

enum class StyleProfileId : std::uint8_t { MiamiVice = 0, GTA6Leonida = 1, NightCity = 2 };
static constexpr std::size_t kStyleProfileCount =
    static_cast<std::size_t>(StyleProfileId::NightCity) + 1;

// Parameter bundle for a city style. archetypeSkew is added on top of a base
// district theme's archetype weights and renormalized at apply time.
struct StyleProfile {
    StyleProfileId id = StyleProfileId::MiamiVice;
    std::string name;
    std::array<float, kArchetypeCount> archetypeSkew{};          // additive offsets
    BuildingPalette palette{};                                   // profile palette
    float paletteBlendWeight = 0.0f;                             // 0..1 override strength
    int minFloors = 1;
    int maxFloors = 1;
    float minFloorHeight = 3.0f;                                 // metres, > 0
    float maxFloorHeight = 4.0f;                                 // metres, > 0, >= min
    float windowDensity = 0.5f;                                  // 0..1
    float signageProbability = 0.0f;                             // 0..1
    float streetPropDensity = 0.5f;                              // 0..1
    float palmOakRatio = 0.5f;                                   // 0..1
    float roofPropDensity = 0.3f;                                // 0..1
    float litFraction = 0.5f;                                    // 0..1
    float variationStrength = 0.0f;                              // 0..1 seed perturbation
};

// Lookup by id or by display name (case-insensitive). ByName returns the first
// profile whose name matches; id() == kStyleProfileCount (invalid) on miss.
[[nodiscard]] const StyleProfile& ProfileById(StyleProfileId id) noexcept;
[[nodiscard]] const StyleProfile& ProfileByName(std::string_view name) noexcept;
[[nodiscard]] std::string_view ProfileName(StyleProfileId id) noexcept;

// Blend a and b by weight (clamped to [0,1]). Float params are lerped;
// archetypeSkew is lerped (renormalization happens at apply time); palette
// colours are lerped and the id is taken from the dominant contributor.
// Result is deterministic and identical for identical inputs.
[[nodiscard]] StyleProfile BlendProfiles(const StyleProfile& a, const StyleProfile& b,
                                         float weight) noexcept;

// Apply profile + deterministic per-seed variation to a base district theme.
// Same (baseTheme, profile, seed, district) always yields the same theme.
[[nodiscard]] DistrictTheme ApplyProfileToDistrict(const DistrictTheme& baseTheme,
                                                   const StyleProfile& profile,
                                                   std::uint32_t seed,
                                                   DistrictType district) noexcept;

// Validate every profile: finite values, positive heights, densities in [0,1],
// variationStrength in [0,1], no NaN. Fills outError on failure.
[[nodiscard]] bool ValidateProfiles(std::string& outError) noexcept;

}  // namespace ag3d::pcg::v22b

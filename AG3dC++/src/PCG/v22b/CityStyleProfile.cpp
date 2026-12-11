// =============================================================================
//  CityStyleProfile.cpp
//  AG3D v22b — named city style profiles + deterministic blending.
//
//  Pure C++20. No renderer deps; depends only on src/Core/Math (AGMath.h) and
//  v22b/DistrictTheming.h.
// =============================================================================
#include "PCG/v22b/CityStyleProfile.h"

#include <cmath>
#include <cstring>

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

[[nodiscard]] inline float Saturate(float v) noexcept {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

[[nodiscard]] inline bool Eqi(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char ca = static_cast<char>(a[i]);
        char cb = static_cast<char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb + 32);
        if (ca != cb)
            return false;
    }
    return true;
}

[[nodiscard]] inline Color3 LerpColor(const Color3& from, const Color3& to,
                                      float t) noexcept {
    t = Saturate(t);
    return Color3{from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t,
                  from.b + (to.b - from.b) * t};
}

[[nodiscard]] inline float ClampFloorHeight(float v) noexcept {
    return v < 2.0f ? 2.0f : (v > 8.0f ? 8.0f : v);
}

}  // namespace

// -----------------------------------------------------------------------------
//  Profile definitions
// -----------------------------------------------------------------------------

namespace {

struct ProfileEntry {
    StyleProfileId id;
    const char* name;
    float skew[kArchetypeCount];  // additive offsets to base archetype weights
    PaletteId paletteId;
    Color3 wallTint, glassTint, trimTint, roofTint, accentTint;
    float paletteBlendWeight;  // 0..1 override strength
    int minFloors, maxFloors;
    float minFloorHeight, maxFloorHeight;  // metres
    float windowDensity, signageProbability, streetPropDensity, palmOakRatio;
    float roofPropDensity, litFraction, variationStrength;  // 0..1
};

constexpr ProfileEntry kProfiles[kStyleProfileCount] = {
    // ------------------------------------------------------------- MiamiVice
    ProfileEntry{
        StyleProfileId::MiamiVice,
        "MiamiVice",
        {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
         0.40f, 0.20f, 0.0f, 0.0f, 0.0f},  // +MiamiArtDeco, +ModernGlassTower
        PaletteId::PastelMiami,
        {0.94f, 0.82f, 0.86f}, {0.45f, 0.62f, 0.80f}, {0.92f, 0.72f, 0.42f},
        {0.80f, 0.70f, 0.62f}, {1.00f, 0.45f, 0.60f},
        0.80f,
        6, 30, 3.2f, 4.2f,
        0.75f, 0.65f, 0.85f, 0.90f, 0.25f, 0.55f, 0.30f,
    },
    // ------------------------------------------------------------ GTA6Leonida
    ProfileEntry{
        StyleProfileId::GTA6Leonida,
        "GTA6Leonida",
        {0.0f, 0.0f, 0.10f, 0.20f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
         0.10f, 0.20f, 0.0f, 0.0f, 0.0f},  // +BrickWalkUp, +WaterfrontWarehouse,
                                           // +MiamiArtDeco, +ModernGlassTower
        PaletteId::PastelMiami,
        {0.94f, 0.82f, 0.86f}, {0.45f, 0.62f, 0.80f}, {0.92f, 0.72f, 0.42f},
        {0.80f, 0.70f, 0.62f}, {1.00f, 0.45f, 0.60f},
        0.50f,
        2, 22, 3.4f, 4.6f,
        0.65f, 0.55f, 0.70f, 0.80f, 0.35f, 0.50f, 0.40f,
    },
    // ------------------------------------------------------------- NightCity
    ProfileEntry{
        StyleProfileId::NightCity,
        "NightCity",
        {0.25f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
         0.0f, 0.25f, 0.0f, 0.0f, 0.15f},  // +ModernBalconyHighRise,
                                           // +ModernGlassTower, +Brutalist
        PaletteId::Concrete,
        {0.45f, 0.45f, 0.47f}, {0.15f, 0.25f, 0.30f}, {0.12f, 0.12f, 0.14f},
        {0.20f, 0.20f, 0.22f}, {0.0f, 0.0f, 0.0f},
        0.60f,
        12, 80, 3.6f, 5.0f,
        0.90f, 0.85f, 0.25f, 0.05f, 0.50f, 0.80f, 0.20f,
    },
};

}  // namespace

const StyleProfile& ProfileById(StyleProfileId id) noexcept {
    using Table = std::array<StyleProfile, kStyleProfileCount>;
    static const Table kTable = [] {
        Table t{};
        for (std::size_t i = 0; i < kStyleProfileCount; ++i) {
            const ProfileEntry& e = kProfiles[i];
            StyleProfile p{};
            p.id = e.id;
            p.name = e.name;
            for (std::size_t s = 0; s < kArchetypeCount; ++s)
                p.archetypeSkew[s] = e.skew[s];
            p.palette.id = e.paletteId;
            p.palette.wallTint = e.wallTint;
            p.palette.glassTint = e.glassTint;
            p.palette.trimTint = e.trimTint;
            p.palette.roofTint = e.roofTint;
            p.palette.accentTint = e.accentTint;
            p.paletteBlendWeight = e.paletteBlendWeight;
            p.minFloors = e.minFloors;
            p.maxFloors = e.maxFloors;
            p.minFloorHeight = e.minFloorHeight;
            p.maxFloorHeight = e.maxFloorHeight;
            p.windowDensity = e.windowDensity;
            p.signageProbability = e.signageProbability;
            p.streetPropDensity = e.streetPropDensity;
            p.palmOakRatio = e.palmOakRatio;
            p.roofPropDensity = e.roofPropDensity;
            p.litFraction = e.litFraction;
            p.variationStrength = e.variationStrength;
            t[i] = p;
        }
        return t;
    }();
    const std::size_t index = static_cast<std::size_t>(id);
    if (index >= kStyleProfileCount)
        return kTable[static_cast<std::size_t>(StyleProfileId::MiamiVice)];
    return kTable[index];
}

const StyleProfile& ProfileByName(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kStyleProfileCount; ++i) {
        const StyleProfile& p = ProfileById(static_cast<StyleProfileId>(i));
        if (Eqi(name, p.name))
            return p;
    }
    // Miss must return the documented invalid sentinel (id == kStyleProfileCount),
    // not the zero-initialized default whose id is MiamiVice.
    static const StyleProfile invalid = [] {
        StyleProfile p;
        p.id = static_cast<StyleProfileId>(kStyleProfileCount);
        return p;
    }();
    return invalid;
}

std::string_view ProfileName(StyleProfileId id) noexcept {
    return ProfileById(id).name;
}

StyleProfile BlendProfiles(const StyleProfile& a, const StyleProfile& b,
                           float weight) noexcept {
    const float w = Saturate(weight);
    StyleProfile out{};
    out.id = (w >= 0.5f) ? b.id : a.id;
    out.name = a.name;
    out.name += " / ";
    out.name += b.name;

    for (std::size_t s = 0; s < kArchetypeCount; ++s)
        out.archetypeSkew[s] =
            a.archetypeSkew[s] + (b.archetypeSkew[s] - a.archetypeSkew[s]) * w;

    out.palette.id = (w >= 0.5f) ? b.palette.id : a.palette.id;
    out.palette.wallTint = LerpColor(a.palette.wallTint, b.palette.wallTint, w);
    out.palette.glassTint = LerpColor(a.palette.glassTint, b.palette.glassTint, w);
    out.palette.trimTint = LerpColor(a.palette.trimTint, b.palette.trimTint, w);
    out.palette.roofTint = LerpColor(a.palette.roofTint, b.palette.roofTint, w);
    out.palette.accentTint = LerpColor(a.palette.accentTint, b.palette.accentTint, w);
    out.paletteBlendWeight = a.paletteBlendWeight +
                             (b.paletteBlendWeight - a.paletteBlendWeight) * w;

    const float loFloors = static_cast<float>(a.minFloors);
    const float hiFloors = static_cast<float>(a.maxFloors);
    const float bLoFloors = static_cast<float>(b.minFloors);
    const float bHiFloors = static_cast<float>(b.maxFloors);
    out.minFloors = static_cast<int>(loFloors + (bLoFloors - loFloors) * w);
    out.maxFloors = static_cast<int>(hiFloors + (bHiFloors - hiFloors) * w);
    if (out.maxFloors < out.minFloors)
        out.maxFloors = out.minFloors;

    out.minFloorHeight =
        a.minFloorHeight + (b.minFloorHeight - a.minFloorHeight) * w;
    out.maxFloorHeight =
        a.maxFloorHeight + (b.maxFloorHeight - a.maxFloorHeight) * w;
    if (out.maxFloorHeight < out.minFloorHeight)
        out.maxFloorHeight = out.minFloorHeight;

    out.windowDensity = a.windowDensity + (b.windowDensity - a.windowDensity) * w;
    out.signageProbability =
        a.signageProbability + (b.signageProbability - a.signageProbability) * w;
    out.streetPropDensity =
        a.streetPropDensity + (b.streetPropDensity - a.streetPropDensity) * w;
    out.palmOakRatio = a.palmOakRatio + (b.palmOakRatio - a.palmOakRatio) * w;
    out.roofPropDensity = a.roofPropDensity + (b.roofPropDensity - a.roofPropDensity) * w;
    out.litFraction = a.litFraction + (b.litFraction - a.litFraction) * w;
    out.variationStrength =
        a.variationStrength + (b.variationStrength - a.variationStrength) * w;

    return out;
}

DistrictTheme ApplyProfileToDistrict(const DistrictTheme& baseTheme,
                                     const StyleProfile& profile,
                                     std::uint32_t seed,
                                     DistrictType district) noexcept {
    // Deterministic per-call RNG derived from the caller seed + district so the
    // same inputs always produce the same output.
    DeterministicRng rng(HashCombine(seed, static_cast<std::uint32_t>(district)));
    rng = DeterministicRng(HashCombine(rng.NextUInt32(),
                                       static_cast<std::uint32_t>(profile.id)));

    DistrictTheme out = baseTheme;

    // --- Archetype weights: base + skew * variation, then renormalize. -------
    float total = 0.0f;
    for (std::size_t s = 0; s < kArchetypeCount; ++s) {
        float w = baseTheme.archetypeWeights[s] +
                  profile.archetypeSkew[s] * profile.variationStrength;
        if (!IsFinite(w) || w < 0.0f)
            w = 0.0f;
        out.archetypeWeights[s] = w;
        total += w;
    }
    if (total > 1e-6f) {
        const float inv = 1.0f / total;
        for (auto& w : out.archetypeWeights)
            w *= inv;
    } else {
        for (auto& w : out.archetypeWeights)
            w = 0.0f;
        out.archetypeWeights[static_cast<std::size_t>(
            BuildingArchetype::ModernBalconyHighRise)] = 1.0f;
    }

    // --- Palette: colours lerped toward the profile palette. ----------------
    const float pbw = Saturate(profile.paletteBlendWeight);
    out.primaryPalette.wallTint =
        LerpColor(baseTheme.primaryPalette.wallTint, profile.palette.wallTint, pbw);
    out.primaryPalette.glassTint =
        LerpColor(baseTheme.primaryPalette.glassTint, profile.palette.glassTint, pbw);
    out.primaryPalette.trimTint =
        LerpColor(baseTheme.primaryPalette.trimTint, profile.palette.trimTint, pbw);
    out.primaryPalette.roofTint =
        LerpColor(baseTheme.primaryPalette.roofTint, profile.palette.roofTint, pbw);
    out.primaryPalette.accentTint =
        LerpColor(baseTheme.primaryPalette.accentTint, profile.palette.accentTint, pbw);
    out.primaryPalette.id =
        (pbw >= 0.5f) ? profile.palette.id : baseTheme.primaryPalette.id;
    out.alternateChance = Saturate(baseTheme.alternateChance * (1.0f - pbw * 0.5f));

    // --- Height range: profile authoritative, clamped sane. -----------------
    out.minFloors = profile.minFloors < 1 ? 1 : profile.minFloors;
    out.maxFloors = profile.maxFloors < out.minFloors ? out.minFloors : profile.maxFloors;
    out.minFloorHeight = ClampFloorHeight(profile.minFloorHeight);
    out.maxFloorHeight = ClampFloorHeight(profile.maxFloorHeight);
    if (out.maxFloorHeight < out.minFloorHeight)
        out.maxFloorHeight = out.minFloorHeight;

    // --- Densities with deterministic per-seed jitter. ----------------------
    const float strength = Saturate(profile.variationStrength);
    auto jitter = [&](float base) -> float {
        float v = base + (rng.NextFloat01() - 0.5f) * 2.0f * strength;
        return Saturate(v);
    };
    out.windowDensity = jitter(profile.windowDensity);
    out.signageProbability = jitter(profile.signageProbability);
    out.streetPropDensity = jitter(profile.streetPropDensity);
    out.palmOakRatio = jitter(profile.palmOakRatio);
    out.roofPropDensity = jitter(profile.roofPropDensity);
    out.litFraction = jitter(profile.litFraction);

    return out;
}

bool ValidateProfiles(std::string& outError) noexcept {
    outError.clear();
    for (std::size_t i = 0; i < kStyleProfileCount; ++i) {
        const StyleProfileId id = static_cast<StyleProfileId>(i);
        const StyleProfile& p = ProfileById(id);

        if (!IsFinite(p.palette)) {
            outError += "non-finite palette for profile " + std::string(ProfileName(id)) + "\n";
            return false;
        }
        for (std::size_t s = 0; s < kArchetypeCount; ++s) {
            if (!IsFinite(p.archetypeSkew[s])) {
                outError += "non-finite archetypeSkew for profile " +
                            std::string(ProfileName(id)) + "\n";
                return false;
            }
        }
        if (!IsFinite(p.minFloorHeight) || !IsFinite(p.maxFloorHeight) ||
            p.minFloorHeight <= 0.0f || p.maxFloorHeight < p.minFloorHeight) {
            outError += "invalid floor heights for profile " +
                        std::string(ProfileName(id)) + "\n";
            return false;
        }
        if (p.minFloors < 1 || p.maxFloors < p.minFloors) {
            outError += "invalid floor range for profile " +
                        std::string(ProfileName(id)) + "\n";
            return false;
        }
        if (Saturate(p.variationStrength) != p.variationStrength ||
            Saturate(p.paletteBlendWeight) != p.paletteBlendWeight) {
            outError += "blend/variation out of [0,1] for profile " +
                        std::string(ProfileName(id)) + "\n";
            return false;
        }
        for (const float v : {p.windowDensity, p.signageProbability,
                              p.streetPropDensity, p.palmOakRatio,
                              p.roofPropDensity, p.litFraction}) {
            if (!IsFinite(v) || v < 0.0f || v > 1.0f) {
                outError += "density out of [0,1] for profile " +
                            std::string(ProfileName(id)) + "\n";
                return false;
            }
        }
    }
    return true;
}

}  // namespace ag3d::pcg::v22b

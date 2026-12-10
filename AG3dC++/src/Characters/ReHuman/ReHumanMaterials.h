#pragma once

#include "ReHumanTypes.h"

#include <cstdint>

namespace ag3d::rehuman {

// Feature mask consumed by the ReHuman HLSL shaders. A renderer can use this
// to select a shader permutation instead of branching per pixel.
enum class ReHumanShaderFeature : std::uint32_t {
    None = 0,
    SubsurfaceScattering = 1u << 0,
    MicroPores = 1u << 1,
    SkinOil = 1u << 2,
    Freckles = 1u << 3,
    Wrinkles = 1u << 4,
    EyeCaustics = 1u << 5,
    EyeParallaxIris = 1u << 6,
    HairCards = 1u << 7,
    HairStrands = 1u << 8,
    ClothSheen = 1u << 9,
    ClothWeave = 1u << 10,
    Wetness = 1u << 11,
    Dirt = 1u << 12,
    Anisotropy = 1u << 13,
};

[[nodiscard]] constexpr std::uint32_t operator|(ReHumanShaderFeature lhs,
                                                ReHumanShaderFeature rhs) noexcept {
    return static_cast<std::uint32_t>(lhs) | static_cast<std::uint32_t>(rhs);
}

inline std::uint32_t& operator|=(std::uint32_t& lhs, ReHumanShaderFeature rhs) noexcept {
    lhs |= static_cast<std::uint32_t>(rhs);
    return lhs;
}

[[nodiscard]] constexpr std::uint32_t operator&(std::uint32_t lhs,
                                                ReHumanShaderFeature rhs) noexcept {
    return lhs & static_cast<std::uint32_t>(rhs);
}

struct ReHumanSkinMaterial {
    Vector3 albedo{0.72f, 0.54f, 0.43f};
    Vector3 subsurfaceColor{0.78f, 0.28f, 0.18f};
    float roughness = 0.48f;
    float specular = 0.42f;
    float subsurface = 0.65f;
    float subsurfaceRadius = 1.0f;
    float poreScale = 1.0f;
    float microNormal = 0.6f;
    float freckles = 0.0f;
    float moles = 0.0f;
    float wrinkles = 0.0f;
    float oiliness = 0.35f;
    float tan = 0.0f;
    float redness = 0.2f;
    float ior = 1.4f;

    // Advanced multi-layer SSS parameters
    float melanin = 0.45f;          // 0..1
    float eumelaninRatio = 0.7f;    // 0..1
    float pheomelaninRatio = 0.3f;  // 0..1
    float hemoglobin = 0.35f;       // 0..1
    float carotene = 0.1f;          // 0..1
    float epidermisThickness = 0.07f;   // mm
    float dermisThickness = 1.2f;       // mm
    float subcutaneousThickness = 4.0f; // mm
    float bloodOxygenation = 0.85f;     // 0..1
    float vellusDensity = 0.15f;        // 0..1
};

struct ReHumanEyeMaterial {
    Vector3 irisColor{0.16f, 0.32f, 0.22f};
    Vector3 scleraColor{0.88f, 0.87f, 0.84f};
    float pupilScale = 1.0f;
    float limbalRing = 0.55f;
    float redness = 0.12f;
    float wetness = 0.9f;
    float caustics = 0.65f;
    float gloss = 0.85f;
    float ior = 1.376f;
    float irisDepth = 0.0025f;

    // Advanced eye parameters
    float scleraThickness = 0.5f;   // 0..1
    float veinDepth = 0.5f;         // 0..1
    float veinDensity = 0.5f;       // 0..1
};

struct ReHumanHairMaterial {
    Vector3 rootColor{0.09f, 0.06f, 0.045f};
    Vector3 tipColor{0.16f, 0.11f, 0.075f};
    float roughness = 0.34f;
    float shine = 0.55f;
    float strandThicknessMicrons = 70.0f;
    float density = 0.8f;
    float frizz = 0.12f;
    float anisotropy = 0.7f;
    float grey = 0.0f;

    // Advanced hair parameters
    float melanin = 0.45f;
    float eumelaninRatio = 0.8f;
    float pheomelaninRatio = 0.2f;
    float clumpScale = 0.5f;
    float aoStrength = 0.5f;
};

struct ReHumanClothMaterial {
    Vector3 albedo{0.11f, 0.14f, 0.18f};
    Vector3 sheenColor{0.35f, 0.35f, 0.38f};
    FabricType fabric = FabricType::Cotton;
    float roughness = 0.72f;
    float sheen = 0.25f;
    float anisotropy = 0.15f;
    float weaveScale = 1.0f;
    float wrinkles = 0.45f;
    float dirt = 0.0f;
    float wetness = 0.0f;
    float thickness = 0.8f;

    // Advanced cloth parameters
    float fuzzDensity = 0.3f;
    float fuzzLength = 0.5f;
    float warpDensity = 1.0f;
    float weftDensity = 1.0f;
    float threadThickness = 0.5f;
    float roughnessVariation = 0.15f;
};

struct ReHumanMaterialSet {
    ReHumanSkinMaterial skin;
    ReHumanEyeMaterial eye;
    ReHumanHairMaterial hair;
    ReHumanClothMaterial top;
    ReHumanClothMaterial bottom;
    ReHumanClothMaterial shoes;
    ReHumanClothMaterial underwear;
    Vector3 teethColor{0.92f, 0.90f, 0.82f};
    std::uint32_t features = 0;
};

[[nodiscard]] ReHumanMaterialSet BuildMaterials(const ReHumanDescriptor& descriptor) noexcept;

} // namespace ag3d::rehuman
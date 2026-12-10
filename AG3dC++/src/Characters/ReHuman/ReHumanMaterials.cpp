#include "ReHumanMaterials.h"

#include <algorithm>

namespace ag3d::rehuman {

ReHumanMaterialSet BuildMaterials(const ReHumanDescriptor& descriptor) noexcept {
    ReHumanDescriptor d = descriptor;
    Sanitize(d);
    ReHumanMaterialSet set;

    // ----- Skin -----
    set.skin.albedo = d.skinColor;
    set.skin.subsurfaceColor = d.subsurfaceColor;
    set.skin.roughness = d.skinRoughness;
    set.skin.subsurface = d.skinSubsurface;
    set.skin.poreScale = 1.0f + d.skinPores * 2.0f;
    set.skin.microNormal = d.skinMicroNormal;
    set.skin.freckles = d.freckles;
    set.skin.moles = d.moles;
    set.skin.wrinkles = d.wrinkles;
    set.skin.oiliness = d.skinOiliness;
    set.skin.tan = d.tan;
    set.skin.redness = d.skinRedness;
    set.skin.subsurfaceRadius = 0.8f + d.skinSubsurface * 0.8f;

    // Advanced skin parameters for multi-layer SSS
    set.skin.melanin = d.melanin;
    set.skin.eumelaninRatio = d.eumelaninRatio;
    set.skin.pheomelaninRatio = d.pheomelaninRatio;
    set.skin.hemoglobin = d.hemoglobin;
    set.skin.carotene = d.carotene;
    set.skin.epidermisThickness = d.epidermisThickness;
    set.skin.dermisThickness = d.dermisThickness;
    set.skin.subcutaneousThickness = d.subcutaneousThickness;
    set.skin.bloodOxygenation = d.bloodOxygenation;
    set.skin.vellusDensity = d.vellusDensity;

    // ----- Eye -----
    set.eye.irisColor = d.irisColor;
    set.eye.pupilScale = d.pupilScale;
    set.eye.limbalRing = d.limbalRing;
    set.eye.redness = d.scleraRedness;
    set.eye.wetness = d.eyeWetness;
    set.eye.caustics = d.eyeCaustics;
    set.eye.gloss = d.eyeGloss;
    set.eye.scleraThickness = d.scleraThickness;
    set.eye.veinDepth = d.veinDepth;
    set.eye.veinDensity = d.veinDensity;

    // ----- Hair -----
    set.hair.rootColor = d.hairColor;
    set.hair.tipColor = {
        std::min(d.hairColor.x * 1.5f + 0.02f, 1.0f),
        std::min(d.hairColor.y * 1.5f + 0.02f, 1.0f),
        std::min(d.hairColor.z * 1.5f + 0.02f, 1.0f),
    };
    set.hair.shine = d.hairShine;
    set.hair.strandThicknessMicrons = d.hairStrandThicknessMicrons;
    set.hair.density = d.hairDensity;
    set.hair.frizz = d.hairFrizz;
    set.hair.grey = d.hairGrey;
    set.hair.roughness = 0.24f + (1.0f - d.hairShine) * 0.35f;

    // Advanced hair parameters
    set.hair.melanin = d.hairMelanin;
    set.hair.eumelaninRatio = d.hairEumelaninRatio;
    set.hair.pheomelaninRatio = d.hairPheomelaninRatio;
    set.hair.clumpScale = d.hairClumpScale;
    set.hair.aoStrength = d.hairAO;

    // ----- Cloth helper -----
    auto cloth = [&](const Vector3& color, FabricType fabric,
                     float weaveScale, float fuzzDensity, float fuzzLength,
                     float warpDensity, float weftDensity, float threadThickness, float roughnessVariation) {
        ReHumanClothMaterial material;
        material.albedo = color;
        material.fabric = fabric;
        material.wrinkles = d.garmentWrinkles;
        material.dirt = d.garmentDirt;
        material.wetness = d.garmentWetness;
        material.weaveScale = weaveScale;
        material.fuzzDensity = fuzzDensity;
        material.fuzzLength = fuzzLength;
        material.warpDensity = warpDensity;
        material.weftDensity = weftDensity;
        material.threadThickness = threadThickness;
        material.roughnessVariation = roughnessVariation;

        // Base parameters by fabric type
        switch (fabric) {
        case FabricType::Cotton:
            material.roughness = 0.76f;
            material.sheen = 0.16f;
            material.anisotropy = 0.15f;
            material.thickness = 0.8f;
            break;
        case FabricType::Denim:
            material.roughness = 0.82f;
            material.sheen = 0.10f;
            material.anisotropy = 0.35f;
            material.thickness = 1.0f;
            break;
        case FabricType::Wool:
            material.roughness = 0.88f;
            material.sheen = 0.22f;
            material.anisotropy = 0.1f;
            material.thickness = 1.2f;
            break;
        case FabricType::Leather:
            material.roughness = 0.38f;
            material.sheen = 0.08f;
            material.anisotropy = 0.05f;
            material.thickness = 1.5f;
            break;
        case FabricType::Silk:
            material.roughness = 0.25f;
            material.sheen = 0.45f;
            material.anisotropy = 0.4f;
            material.thickness = 0.3f;
            break;
        case FabricType::Technical:
            material.roughness = 0.52f;
            material.sheen = 0.30f;
            material.anisotropy = 0.25f;
            material.thickness = 0.6f;
            break;
        case FabricType::Knit:
            material.roughness = 0.90f;
            material.sheen = 0.12f;
            material.anisotropy = 0.2f;
            material.thickness = 1.1f;
            break;
        case FabricType::Linen:
            material.roughness = 0.80f;
            material.sheen = 0.14f;
            material.anisotropy = 0.3f;
            material.thickness = 0.7f;
            break;
        }
        return material;
    };

    set.top = cloth(d.topColor, d.topFabric,
                    d.topWeaveScale, d.topFuzzDensity, d.topFuzzLength,
                    d.topWarpDensity, d.topWeftDensity, d.topThreadThickness, d.topRoughnessVariation);
    set.bottom = cloth(d.bottomColor, d.bottomFabric,
                       d.bottomWeaveScale, d.bottomFuzzDensity, d.bottomFuzzLength,
                       d.bottomWarpDensity, d.bottomWeftDensity, d.bottomThreadThickness, d.bottomRoughnessVariation);
    set.shoes = cloth(d.shoeColor, d.shoeColor.x < 0.1f ? FabricType::Leather : FabricType::Cotton,
                      1.0f, 0.1f, 0.3f, 1.0f, 1.0f, 0.5f, 0.1f);
    set.underwear = cloth({0.10f, 0.10f, 0.11f}, FabricType::Cotton,
                          1.0f, 0.4f, 0.5f, 1.0f, 1.0f, 0.5f, 0.15f);
    set.teethColor = {
        0.72f + d.teethWhiteness * 0.22f,
        0.70f + d.teethWhiteness * 0.22f,
        0.62f + d.teethWhiteness * 0.22f,
    };

    // ----- Feature flags -----
    std::uint32_t features = 0;
    if (d.skinSubsurface > 0.01f) features |= ReHumanShaderFeature::SubsurfaceScattering;
    if (d.skinPores > 0.01f) features |= ReHumanShaderFeature::MicroPores;
    if (d.skinOiliness > 0.01f) features |= ReHumanShaderFeature::SkinOil;
    if (d.freckles > 0.01f) features |= ReHumanShaderFeature::Freckles;
    if (d.wrinkles > 0.01f) features |= ReHumanShaderFeature::Wrinkles;
    if (d.eyeCaustics > 0.01f) features |= ReHumanShaderFeature::EyeCaustics;
    features |= ReHumanShaderFeature::EyeParallaxIris;
    if (d.hairStyle != HairStyle::Bald) {
        features |= ReHumanShaderFeature::HairCards;
        if (d.hairStrandThicknessMicrons < 90.0f) {
            features |= ReHumanShaderFeature::HairStrands;
        }
        features |= ReHumanShaderFeature::Anisotropy;
    }
    if (d.outfit == OutfitStyle::Formal || d.outfit == OutfitStyle::Evening) {
        features |= ReHumanShaderFeature::ClothSheen;
    }
    features |= ReHumanShaderFeature::ClothWeave;
    if (d.garmentWetness > 0.01f) features |= ReHumanShaderFeature::Wetness;
    if (d.garmentDirt > 0.01f) features |= ReHumanShaderFeature::Dirt;
    set.features = features;

    return set;
}

} // namespace ag3d::rehuman
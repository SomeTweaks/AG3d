#include "ReHumanTypes.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>

namespace ag3d::rehuman {
namespace {

[[nodiscard]] float Clamp01(float value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
}

[[nodiscard]] float BuildWidthFactor(BodyBuild build) noexcept {
    switch (build) {
    case BodyBuild::Slim: return 0.92f;
    case BodyBuild::Athletic: return 1.02f;
    case BodyBuild::Average: return 1.0f;
    case BodyBuild::Curvy: return 1.04f;
    case BodyBuild::Muscular: return 1.08f;
    case BodyBuild::Heavy: return 1.12f;
    }
    return 1.0f;
}

[[nodiscard]] float AgeWrinkleFactor(float ageYears) noexcept {
    return Clamp01((ageYears - 24.0f) / 60.0f);
}

[[nodiscard]] std::string Lower(std::string text) {
    for (char& character : text) {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return text;
}

template <typename Enum>
[[nodiscard]] bool MatchName(const std::string& text, Enum value,
                             const char* (*nameFn)(Enum), Enum& out) noexcept {
    if (Lower(text) == Lower(nameFn(value))) {
        out = value;
        return true;
    }
    return false;
}

} // namespace

ReHumanMetrics ComputeMetrics(const ReHumanDescriptor& d) noexcept {
    ReHumanMetrics m;
    const float height = std::max(d.heightMeters, 1.0f);
    const float weight = std::max(d.weightKg, 20.0f);
    const float build = BuildWidthFactor(d.build);
    const float fat = Clamp01(d.bodyFat);
    const float muscle = Clamp01(d.muscleMass);
    const bool female = d.sex == Sex::Female;

    m.bmi = weight / (height * height);
    m.bodySurfaceArea = 0.007184f * std::pow(height, 0.725f) * std::pow(weight, 0.425f);

    m.shoulderWidth = height * (female ? 0.214f : 0.245f)
                    * std::clamp(d.shoulderWidthScale, 0.6f, 1.4f)
                    * build;
    m.hipWidth = height * (female ? 0.205f : 0.190f)
               * std::clamp(d.hipWidthScale, 0.6f, 1.4f)
               * (0.96f + fat * 0.14f);
    m.waistWidth = height * (female ? 0.145f : 0.160f)
                 * std::clamp(d.waistWidthScale, 0.6f, 1.4f)
                 * (0.90f + fat * 0.45f);
    m.chestDepth = height * (0.125f + muscle * 0.020f + fat * 0.035f);

    m.headHeight = height * 0.130f * std::clamp(d.headScale, 0.7f, 1.3f);
    m.headWidth = height * 0.077f * std::clamp(d.headScale, 0.7f, 1.3f);
    m.headDepth = height * 0.096f * std::clamp(d.headScale, 0.7f, 1.3f);
    m.neckRadius = height * 0.031f * (0.92f + muscle * 0.12f);

    m.armLength = height * (0.165f + 0.145f + 0.055f)
                * std::clamp(d.armLengthScale, 0.7f, 1.3f);
    m.legLength = height * (0.245f + 0.246f + 0.039f)
                * std::clamp(d.legLengthScale, 0.7f, 1.3f);
    m.handLength = height * 0.108f * std::clamp(d.handScale, 0.7f, 1.3f);
    m.footLength = height * 0.152f * std::clamp(d.footScale, 0.7f, 1.3f);
    m.eyeSeparation = height * 0.036f + d.eyeSpacing * height * 0.004f;
    m.eyeRadius = height * 0.0068f * (1.0f + d.eyeSize * 0.10f);
    m.shoulderHeight = height * 0.80f;
    m.hipHeight = height * 0.53f;
    return m;
}

void Sanitize(ReHumanDescriptor& d) noexcept {
    d.heightMeters = std::clamp(d.heightMeters, 1.25f, 2.20f);
    d.weightKg = std::clamp(d.weightKg, 30.0f, 220.0f);
    d.ageYears = std::clamp(d.ageYears, 16.0f, 95.0f);

    if (d.ageYears < 24.0f) d.ageBand = AgeBand::Young;
    else if (d.ageYears < 44.0f) d.ageBand = AgeBand::Adult;
    else if (d.ageYears < 62.0f) d.ageBand = AgeBand::Mature;
    else d.ageBand = AgeBand::Senior;

    d.muscleMass = Clamp01(d.muscleMass);
    d.bodyFat = Clamp01(d.bodyFat);
    d.shoulderWidthScale = std::clamp(d.shoulderWidthScale, 0.6f, 1.4f);
    d.hipWidthScale = std::clamp(d.hipWidthScale, 0.6f, 1.4f);
    d.waistWidthScale = std::clamp(d.waistWidthScale, 0.6f, 1.4f);
    d.torsoLengthScale = std::clamp(d.torsoLengthScale, 0.7f, 1.3f);
    d.armLengthScale = std::clamp(d.armLengthScale, 0.7f, 1.3f);
    d.legLengthScale = std::clamp(d.legLengthScale, 0.7f, 1.3f);
    d.neckLengthScale = std::clamp(d.neckLengthScale, 0.7f, 1.3f);
    d.handScale = std::clamp(d.handScale, 0.7f, 1.3f);
    d.footScale = std::clamp(d.footScale, 0.7f, 1.3f);
    d.headScale = std::clamp(d.headScale, 0.7f, 1.3f);
    d.bustSize = Clamp01(d.bustSize);
    d.gluteSize = Clamp01(d.gluteSize);
    d.bellySize = Clamp01(d.bellySize);

    float* faceValues[] = {
        &d.faceWidth, &d.foreheadHeight, &d.jawWidth, &d.chinProjection,
        &d.chinWidth, &d.cheekboneWidth, &d.cheekFullness, &d.browRidge,
        &d.noseWidth, &d.noseLength, &d.noseTipAngle, &d.nostrilFlare,
        &d.lipUpper, &d.lipLower, &d.mouthWidth, &d.eyeSize, &d.eyeSpacing,
        &d.eyeTilt, &d.eyeDepth, &d.earSize, &d.earAngle,
    };
    for (float* value : faceValues) {
        *value = std::clamp(*value, -1.0f, 1.0f);
    }
    d.faceAsymmetry = Clamp01(d.faceAsymmetry);

    d.skinRoughness = Clamp01(d.skinRoughness);
    d.skinOiliness = Clamp01(d.skinOiliness);
    d.skinSubsurface = Clamp01(d.skinSubsurface);
    d.skinPores = Clamp01(d.skinPores);
    d.skinMicroNormal = Clamp01(d.skinMicroNormal);
    d.freckles = Clamp01(d.freckles);
    d.moles = Clamp01(d.moles);
    d.wrinkles = Clamp01(std::max(d.wrinkles, AgeWrinkleFactor(d.ageYears)));
    d.tan = Clamp01(d.tan);
    d.skinRedness = Clamp01(d.skinRedness);

    // Advanced skin params
    d.melanin = Clamp01(d.melanin);
    d.eumelaninRatio = Clamp01(d.eumelaninRatio);
    d.pheomelaninRatio = Clamp01(d.pheomelaninRatio);
    d.hemoglobin = Clamp01(d.hemoglobin);
    d.carotene = Clamp01(d.carotene);
    d.epidermisThickness = std::clamp(d.epidermisThickness, 0.01f, 0.2f);
    d.dermisThickness = std::clamp(d.dermisThickness, 0.1f, 5.0f);
    d.subcutaneousThickness = std::clamp(d.subcutaneousThickness, 0.5f, 20.0f);
    d.bloodOxygenation = Clamp01(d.bloodOxygenation);
    d.vellusDensity = Clamp01(d.vellusDensity);

    d.pupilScale = std::clamp(d.pupilScale, 0.5f, 1.5f);
    d.limbalRing = Clamp01(d.limbalRing);
    d.scleraRedness = Clamp01(d.scleraRedness);
    d.eyeWetness = Clamp01(d.eyeWetness);
    d.eyeCaustics = Clamp01(d.eyeCaustics);
    d.eyeGloss = Clamp01(d.eyeGloss);

    // Advanced eye params
    d.scleraThickness = Clamp01(d.scleraThickness);
    d.veinDepth = Clamp01(d.veinDepth);
    d.veinDensity = Clamp01(d.veinDensity);

    d.hairLength = std::clamp(d.hairLength, 0.0f, 0.65f);
    d.hairDensity = Clamp01(d.hairDensity);
    d.hairStrandThicknessMicrons = std::clamp(d.hairStrandThicknessMicrons, 35.0f, 140.0f);
    d.hairFrizz = Clamp01(d.hairFrizz);
    d.hairShine = Clamp01(d.hairShine);
    d.hairGrey = Clamp01(d.hairGrey);
    d.hairlineRecession = Clamp01(d.hairlineRecession);
    d.facialHairDensity = Clamp01(d.facialHairDensity);
    d.eyebrowDensity = Clamp01(d.eyebrowDensity);
    d.eyebrowThickness = Clamp01(d.eyebrowThickness);

    // Advanced hair params
    d.hairMelanin = Clamp01(d.hairMelanin);
    d.hairEumelaninRatio = Clamp01(d.hairEumelaninRatio);
    d.hairPheomelaninRatio = Clamp01(d.hairPheomelaninRatio);
    d.hairClumpScale = Clamp01(d.hairClumpScale);
    d.hairAO = Clamp01(d.hairAO);

    if (d.hairStyle == HairStyle::Bald) {
        d.hairLength = 0.0f;
        d.hairDensity = 0.0f;
    }
    if (d.facialHair == FacialHair::None) {
        d.facialHairDensity = 0.0f;
    }
    if (d.sex == Sex::Female && d.facialHair != FacialHair::None) {
        d.facialHair = FacialHair::None;
        d.facialHairDensity = 0.0f;
    }

    d.sleeveLength = Clamp01(d.sleeveLength);
    d.trouserLength = Clamp01(d.trouserLength);
    d.garmentFit = Clamp01(d.garmentFit);
    d.garmentWrinkles = Clamp01(d.garmentWrinkles);
    d.garmentDirt = Clamp01(d.garmentDirt);
    d.garmentWetness = Clamp01(d.garmentWetness);
    d.teethWhiteness = Clamp01(d.teethWhiteness);
    d.teethCrowding = Clamp01(d.teethCrowding);

    // Advanced cloth params
    d.topWeaveScale = std::clamp(d.topWeaveScale, 0.1f, 5.0f);
    d.bottomWeaveScale = std::clamp(d.bottomWeaveScale, 0.1f, 5.0f);
    d.topFuzzDensity = Clamp01(d.topFuzzDensity);
    d.bottomFuzzDensity = Clamp01(d.bottomFuzzDensity);
    d.topFuzzLength = Clamp01(d.topFuzzLength);
    d.bottomFuzzLength = Clamp01(d.bottomFuzzLength);
    d.topWarpDensity = std::clamp(d.topWarpDensity, 0.2f, 3.0f);
    d.bottomWarpDensity = std::clamp(d.bottomWarpDensity, 0.2f, 3.0f);
    d.topWeftDensity = std::clamp(d.topWeftDensity, 0.2f, 3.0f);
    d.bottomWeftDensity = std::clamp(d.bottomWeftDensity, 0.2f, 3.0f);
    d.topThreadThickness = Clamp01(d.topThreadThickness);
    d.bottomThreadThickness = Clamp01(d.bottomThreadThickness);
    d.topRoughnessVariation = Clamp01(d.topRoughnessVariation);
    d.bottomRoughnessVariation = Clamp01(d.bottomRoughnessVariation);
}

void ApplyAncestryDefaults(ReHumanDescriptor& d, bool overwrite) noexcept {
    if (!overwrite) {
        return;
    }

    switch (d.ancestry) {
    case Ancestry::African:
        d.skinColor = {0.34f, 0.21f, 0.14f};
        d.hairColor = {0.035f, 0.025f, 0.02f};
        d.irisColor = {0.09f, 0.055f, 0.03f};
        d.hairStyle = HairStyle::Curly;
        d.hairLength = 0.11f;
        d.melanin = 0.85f;
        d.eumelaninRatio = 0.95f;
        d.pheomelaninRatio = 0.05f;
        d.hemoglobin = 0.3f;
        d.carotene = 0.05f;
        d.hairMelanin = 0.8f;
        d.hairEumelaninRatio = 0.9f;
        d.hairPheomelaninRatio = 0.1f;
        break;
    case Ancestry::EastAsian:
        d.skinColor = {0.76f, 0.60f, 0.47f};
        d.hairColor = {0.035f, 0.03f, 0.028f};
        d.irisColor = {0.10f, 0.06f, 0.035f};
        d.hairStyle = HairStyle::ShortCrop;
        d.hairLength = 0.06f;
        d.melanin = 0.35f;
        d.eumelaninRatio = 0.8f;
        d.pheomelaninRatio = 0.2f;
        d.hemoglobin = 0.25f;
        d.carotene = 0.2f;
        d.hairMelanin = 0.75f;
        d.hairEumelaninRatio = 0.9f;
        d.hairPheomelaninRatio = 0.1f;
        break;
    case Ancestry::SouthAsian:
        d.skinColor = {0.56f, 0.36f, 0.24f};
        d.hairColor = {0.045f, 0.03f, 0.022f};
        d.irisColor = {0.13f, 0.075f, 0.035f};
        d.hairStyle = HairStyle::SidePart;
        d.hairLength = 0.07f;
        d.melanin = 0.65f;
        d.eumelaninRatio = 0.85f;
        d.pheomelaninRatio = 0.15f;
        d.hemoglobin = 0.3f;
        d.carotene = 0.1f;
        d.hairMelanin = 0.7f;
        d.hairEumelaninRatio = 0.85f;
        d.hairPheomelaninRatio = 0.15f;
        break;
    case Ancestry::European:
        d.skinColor = {0.80f, 0.63f, 0.53f};
        d.hairColor = {0.16f, 0.10f, 0.055f};
        d.irisColor = {0.16f, 0.30f, 0.42f};
        d.hairStyle = HairStyle::ShortCrop;
        d.hairLength = 0.07f;
        d.melanin = 0.25f;
        d.eumelaninRatio = 0.6f;
        d.pheomelaninRatio = 0.4f;
        d.hemoglobin = 0.4f;
        d.carotene = 0.15f;
        d.hairMelanin = 0.3f;
        d.hairEumelaninRatio = 0.5f;
        d.hairPheomelaninRatio = 0.5f;
        break;
    case Ancestry::LatinAmerican:
        d.skinColor = {0.66f, 0.45f, 0.32f};
        d.hairColor = {0.075f, 0.045f, 0.028f};
        d.irisColor = {0.14f, 0.09f, 0.045f};
        d.hairStyle = HairStyle::LongWavy;
        d.hairLength = 0.26f;
        d.melanin = 0.55f;
        d.eumelaninRatio = 0.8f;
        d.pheomelaninRatio = 0.2f;
        d.hemoglobin = 0.35f;
        d.carotene = 0.12f;
        d.hairMelanin = 0.6f;
        d.hairEumelaninRatio = 0.8f;
        d.hairPheomelaninRatio = 0.2f;
        break;
    case Ancestry::MiddleEastern:
        d.skinColor = {0.62f, 0.43f, 0.30f};
        d.hairColor = {0.05f, 0.035f, 0.025f};
        d.irisColor = {0.14f, 0.085f, 0.04f};
        d.hairStyle = HairStyle::ShortCrop;
        d.hairLength = 0.07f;
        d.melanin = 0.5f;
        d.eumelaninRatio = 0.75f;
        d.pheomelaninRatio = 0.25f;
        d.hemoglobin = 0.35f;
        d.carotene = 0.1f;
        d.hairMelanin = 0.65f;
        d.hairEumelaninRatio = 0.8f;
        d.hairPheomelaninRatio = 0.2f;
        break;
    case Ancestry::Indigenous:
        d.skinColor = {0.63f, 0.40f, 0.27f};
        d.hairColor = {0.045f, 0.03f, 0.022f};
        d.irisColor = {0.09f, 0.055f, 0.03f};
        d.hairStyle = HairStyle::LongStraight;
        d.hairLength = 0.32f;
        d.melanin = 0.6f;
        d.eumelaninRatio = 0.8f;
        d.pheomelaninRatio = 0.2f;
        d.hemoglobin = 0.3f;
        d.carotene = 0.08f;
        d.hairMelanin = 0.7f;
        d.hairEumelaninRatio = 0.85f;
        d.hairPheomelaninRatio = 0.15f;
        break;
    case Ancestry::Mixed:
        d.skinColor = {0.68f, 0.48f, 0.35f};
        d.hairColor = {0.08f, 0.055f, 0.035f};
        d.irisColor = {0.14f, 0.19f, 0.15f};
        d.melanin = 0.45f;
        d.eumelaninRatio = 0.7f;
        d.pheomelaninRatio = 0.3f;
        d.hemoglobin = 0.35f;
        d.carotene = 0.1f;
        d.hairMelanin = 0.45f;
        d.hairEumelaninRatio = 0.8f;
        d.hairPheomelaninRatio = 0.2f;
        break;
    }
}

const char* ToString(Sex value) noexcept {
    switch (value) {
    case Sex::Male: return "Male";
    case Sex::Female: return "Female";
    }
    return "Male";
}

const char* ToString(AgeBand value) noexcept {
    switch (value) {
    case AgeBand::Young: return "Young";
    case AgeBand::Adult: return "Adult";
    case AgeBand::Mature: return "Mature";
    case AgeBand::Senior: return "Senior";
    }
    return "Adult";
}

const char* ToString(Ancestry value) noexcept {
    switch (value) {
    case Ancestry::African: return "African";
    case Ancestry::EastAsian: return "EastAsian";
    case Ancestry::SouthAsian: return "SouthAsian";
    case Ancestry::European: return "European";
    case Ancestry::LatinAmerican: return "LatinAmerican";
    case Ancestry::MiddleEastern: return "MiddleEastern";
    case Ancestry::Indigenous: return "Indigenous";
    case Ancestry::Mixed: return "Mixed";
    }
    return "Mixed";
}

const char* ToString(BodyBuild value) noexcept {
    switch (value) {
    case BodyBuild::Slim: return "Slim";
    case BodyBuild::Athletic: return "Athletic";
    case BodyBuild::Average: return "Average";
    case BodyBuild::Curvy: return "Curvy";
    case BodyBuild::Muscular: return "Muscular";
    case BodyBuild::Heavy: return "Heavy";
    }
    return "Average";
}

const char* ToString(FaceShape value) noexcept {
    switch (value) {
    case FaceShape::Oval: return "Oval";
    case FaceShape::Round: return "Round";
    case FaceShape::Square: return "Square";
    case FaceShape::Heart: return "Heart";
    case FaceShape::Diamond: return "Diamond";
    case FaceShape::Long: return "Long";
    case FaceShape::Angular: return "Angular";
    }
    return "Oval";
}

const char* ToString(HairStyle value) noexcept {
    switch (value) {
    case HairStyle::Bald: return "Bald";
    case HairStyle::BuzzCut: return "BuzzCut";
    case HairStyle::ShortCrop: return "ShortCrop";
    case HairStyle::Fade: return "Fade";
    case HairStyle::Pompadour: return "Pompadour";
    case HairStyle::SidePart: return "SidePart";
    case HairStyle::LongStraight: return "LongStraight";
    case HairStyle::LongWavy: return "LongWavy";
    case HairStyle::Curly: return "Curly";
    case HairStyle::Braids: return "Braids";
    case HairStyle::Bun: return "Bun";
    case HairStyle::Ponytail: return "Ponytail";
    }
    return "ShortCrop";
}

const char* ToString(FacialHair value) noexcept {
    switch (value) {
    case FacialHair::None: return "None";
    case FacialHair::Stubble: return "Stubble";
    case FacialHair::Mustache: return "Mustache";
    case FacialHair::Goatee: return "Goatee";
    case FacialHair::Beard: return "Beard";
    case FacialHair::FullBeard: return "FullBeard";
    }
    return "None";
}

const char* ToString(OutfitStyle value) noexcept {
    switch (value) {
    case OutfitStyle::Casual: return "Casual";
    case OutfitStyle::Streetwear: return "Streetwear";
    case OutfitStyle::Business: return "Business";
    case OutfitStyle::Formal: return "Formal";
    case OutfitStyle::Sportswear: return "Sportswear";
    case OutfitStyle::Workwear: return "Workwear";
    case OutfitStyle::Techwear: return "Techwear";
    case OutfitStyle::Evening: return "Evening";
    }
    return "Casual";
}

const char* ToString(FabricType value) noexcept {
    switch (value) {
    case FabricType::Cotton: return "Cotton";
    case FabricType::Denim: return "Denim";
    case FabricType::Wool: return "Wool";
    case FabricType::Leather: return "Leather";
    case FabricType::Silk: return "Silk";
    case FabricType::Technical: return "Technical";
    case FabricType::Knit: return "Knit";
    case FabricType::Linen: return "Linen";
    }
    return "Cotton";
}

const char* ToString(AnatomyDetail value) noexcept {
    switch (value) {
    case AnatomyDetail::None: return "None";
    case AnatomyDetail::Basic: return "Basic";
    case AnatomyDetail::Full: return "Full";
    }
    return "Full";
}

const char* ToString(LodLevel value) noexcept {
    switch (value) {
    case LodLevel::Cinematic: return "Cinematic";
    case LodLevel::Hero: return "Hero";
    case LodLevel::Gameplay: return "Gameplay";
    case LodLevel::Background: return "Background";
    case LodLevel::Proxy: return "Proxy";
    }
    return "Hero";
}

bool FromString(const std::string& text, Sex& out) noexcept {
    for (Sex value : {Sex::Male, Sex::Female}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, AgeBand& out) noexcept {
    for (AgeBand value : {AgeBand::Young, AgeBand::Adult, AgeBand::Mature, AgeBand::Senior}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, Ancestry& out) noexcept {
    for (Ancestry value : {Ancestry::African, Ancestry::EastAsian, Ancestry::SouthAsian,
                           Ancestry::European, Ancestry::LatinAmerican, Ancestry::MiddleEastern,
                           Ancestry::Indigenous, Ancestry::Mixed}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, BodyBuild& out) noexcept {
    for (BodyBuild value : {BodyBuild::Slim, BodyBuild::Athletic, BodyBuild::Average,
                            BodyBuild::Curvy, BodyBuild::Muscular, BodyBuild::Heavy}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, FaceShape& out) noexcept {
    for (FaceShape value : {FaceShape::Oval, FaceShape::Round, FaceShape::Square,
                            FaceShape::Heart, FaceShape::Diamond, FaceShape::Long,
                            FaceShape::Angular}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, HairStyle& out) noexcept {
    for (HairStyle value : {HairStyle::Bald, HairStyle::BuzzCut, HairStyle::ShortCrop,
                            HairStyle::Fade, HairStyle::Pompadour, HairStyle::SidePart,
                            HairStyle::LongStraight, HairStyle::LongWavy, HairStyle::Curly,
                            HairStyle::Braids, HairStyle::Bun, HairStyle::Ponytail}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, FacialHair& out) noexcept {
    for (FacialHair value : {FacialHair::None, FacialHair::Stubble, FacialHair::Mustache,
                             FacialHair::Goatee, FacialHair::Beard, FacialHair::FullBeard}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, OutfitStyle& out) noexcept {
    for (OutfitStyle value : {OutfitStyle::Casual, OutfitStyle::Streetwear, OutfitStyle::Business,
                              OutfitStyle::Formal, OutfitStyle::Sportswear, OutfitStyle::Workwear,
                              OutfitStyle::Techwear, OutfitStyle::Evening}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, FabricType& out) noexcept {
    for (FabricType value : {FabricType::Cotton, FabricType::Denim, FabricType::Wool,
                             FabricType::Leather, FabricType::Silk, FabricType::Technical,
                             FabricType::Knit, FabricType::Linen}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, AnatomyDetail& out) noexcept {
    for (AnatomyDetail value : {AnatomyDetail::None, AnatomyDetail::Basic, AnatomyDetail::Full}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

bool FromString(const std::string& text, LodLevel& out) noexcept {
    for (LodLevel value : {LodLevel::Cinematic, LodLevel::Hero, LodLevel::Gameplay,
                           LodLevel::Background, LodLevel::Proxy}) {
        if (MatchName(text, value, ToString, out)) return true;
    }
    return false;
}

ReHumanDescriptor MakePreset(const std::string& preset, std::uint32_t seed) {
    ReHumanDescriptor d;
    d.seed = seed;
    const std::string key = Lower(preset);

    if (key == "female" || key == "athlete_female" || key == "street_female" ||
        key == "business_female" || key == "senior_female") {
        d.sex = Sex::Female;
        d.heightMeters = 1.66f;
        d.weightKg = 61.0f;
        d.muscleMass = 0.38f;
        d.bodyFat = 0.25f;
        d.bustSize = 0.55f;
        d.hipWidthScale = 1.06f;
        d.waistWidthScale = 0.94f;
        d.shoulderWidthScale = 0.94f;
        d.hairStyle = HairStyle::LongWavy;
        d.hairLength = 0.32f;
        d.facialHair = FacialHair::None;
        d.outfit = OutfitStyle::Casual;
        d.sleeveLength = 0.35f;
        d.trouserLength = 1.0f;
        d.name = "ReHuman_Female";
    }
    if (key == "male" || key == "athlete_male" || key == "business_male" ||
        key == "senior_male") {
        d.sex = Sex::Male;
        d.heightMeters = 1.80f;
        d.weightKg = 78.0f;
        d.muscleMass = 0.56f;
        d.bodyFat = 0.17f;
        d.hairStyle = HairStyle::ShortCrop;
        d.hairLength = 0.06f;
        d.outfit = OutfitStyle::Casual;
        d.name = "ReHuman_Male";
    }

    if (key == "athlete_male" || key == "athlete_female") {
        d.build = BodyBuild::Athletic;
        d.heightMeters += d.sex == Sex::Male ? 0.06f : 0.04f;
        d.weightKg += 7.0f;
        d.muscleMass = 0.82f;
        d.bodyFat = 0.11f;
        d.outfit = OutfitStyle::Sportswear;
        d.sleeveLength = 0.0f;
        d.trouserLength = 0.35f;
        d.name += "_Athlete";
    } else if (key == "senior_male" || key == "senior_female") {
        d.ageYears = 70.0f;
        d.ageBand = AgeBand::Senior;
        d.wrinkles = 0.75f;
        d.hairGrey = 0.85f;
        d.hairDensity = 0.55f;
        d.skinRoughness = 0.62f;
        d.outfit = OutfitStyle::Casual;
        d.name += "_Senior";
    } else if (key == "street_female") {
        d.outfit = OutfitStyle::Streetwear;
        d.ageYears = 24.0f;
        d.hairStyle = HairStyle::Braids;
        d.hairLength = 0.42f;
        d.topColor = {0.32f, 0.08f, 0.10f};
        d.bottomColor = {0.08f, 0.09f, 0.12f};
        d.shoeColor = {0.92f, 0.92f, 0.90f};
        d.name = "ReHuman_Street";
    } else if (key == "business_male" || key == "business_female") {
        d.outfit = OutfitStyle::Business;
        d.hasJacket = true;
        d.sleeveLength = 1.0f;
        d.trouserLength = 1.0f;
        d.topColor = {0.09f, 0.10f, 0.13f};
        d.bottomColor = {0.08f, 0.09f, 0.11f};
        d.shoeColor = {0.035f, 0.03f, 0.028f};
        d.name += "_Business";
    }

    ApplyAncestryDefaults(d, true);
    Sanitize(d);
    return d;
}

} // namespace ag3d::rehuman

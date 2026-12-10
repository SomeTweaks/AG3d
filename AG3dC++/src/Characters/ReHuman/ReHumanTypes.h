#pragma once

// ReHuman: AG3D's procedural, deterministic digital-human system.
//
// The goal of this module is to provide the engine-side foundation for
// MetaHuman-class characters: a parametric body/face rig, layered skin/eye/
// hair/cloth materials, groom-based hair, procedural locomotion with IK and
// secondary physics, and a strict LOD/performance budget. It is renderer-free;
// the editor and D3D12 renderer consume the generated data.

#include "../../Core/Math/AGMath.h"

#include <cstdint>
#include <string>

namespace ag3d::rehuman {

enum class Sex : std::uint8_t { Male = 0, Female = 1 };
enum class AgeBand : std::uint8_t { Young = 0, Adult = 1, Mature = 2, Senior = 3 };
enum class Ancestry : std::uint8_t {
    African = 0,
    EastAsian = 1,
    SouthAsian = 2,
    European = 3,
    LatinAmerican = 4,
    MiddleEastern = 5,
    Indigenous = 6,
    Mixed = 7,
};
enum class BodyBuild : std::uint8_t {
    Slim = 0,
    Athletic = 1,
    Average = 2,
    Curvy = 3,
    Muscular = 4,
    Heavy = 5,
};
enum class FaceShape : std::uint8_t {
    Oval = 0,
    Round = 1,
    Square = 2,
    Heart = 3,
    Diamond = 4,
    Long = 5,
    Angular = 6,
};
enum class HairStyle : std::uint8_t {
    Bald = 0,
    BuzzCut = 1,
    ShortCrop = 2,
    Fade = 3,
    Pompadour = 4,
    SidePart = 5,
    LongStraight = 6,
    LongWavy = 7,
    Curly = 8,
    Braids = 9,
    Bun = 10,
    Ponytail = 11,
};
enum class FacialHair : std::uint8_t {
    None = 0,
    Stubble = 1,
    Mustache = 2,
    Goatee = 3,
    Beard = 4,
    FullBeard = 5,
};
enum class OutfitStyle : std::uint8_t {
    Casual = 0,
    Streetwear = 1,
    Business = 2,
    Formal = 3,
    Sportswear = 4,
    Workwear = 5,
    Techwear = 6,
    Evening = 7,
};
enum class FabricType : std::uint8_t {
    Cotton = 0,
    Denim = 1,
    Wool = 2,
    Leather = 3,
    Silk = 4,
    Technical = 5,
    Knit = 6,
    Linen = 7,
};
enum class AnatomyDetail : std::uint8_t {
    None = 0,   // smooth pelvic region
    Basic = 1,  // simple anatomical mass
    Full = 2,   // full anatomical forms, always covered by clothing by default
};
enum class LodLevel : std::uint8_t {
    Cinematic = 0,
    Hero = 1,
    Gameplay = 2,
    Background = 3,
    Proxy = 4,
};

// ---------------------------------------------------------------------------
// Character description. Every field is intentionally public and serialisable
// so the editor can bind sliders directly and projects can store characters as
// plain data. Values are sanitised by Sanitize().
// ---------------------------------------------------------------------------
struct ReHumanDescriptor {
    std::uint32_t seed = 0xA63D2026u;
    std::string name = "ReHuman";

    Sex sex = Sex::Male;
    AgeBand ageBand = AgeBand::Adult;
    Ancestry ancestry = Ancestry::Mixed;
    BodyBuild build = BodyBuild::Average;
    FaceShape faceShape = FaceShape::Oval;

    float ageYears = 29.0f;

    // Body metrics (metres / kilograms). Derived proportions are computed from
    // these values, so the character stays plausible across the whole range.
    float heightMeters = 1.79f;
    float weightKg = 76.0f;
    float muscleMass = 0.55f;   // 0..1
    float bodyFat = 0.18f;      // 0..1
    float shoulderWidthScale = 1.0f;
    float hipWidthScale = 1.0f;
    float waistWidthScale = 1.0f;
    float torsoLengthScale = 1.0f;
    float armLengthScale = 1.0f;
    float legLengthScale = 1.0f;
    float neckLengthScale = 1.0f;
    float handScale = 1.0f;
    float footScale = 1.0f;
    float headScale = 1.0f;
    float bustSize = 0.35f;     // female chest volume, 0..1
    float gluteSize = 0.5f;     // 0..1
    float bellySize = 0.15f;    // 0..1

    // Face shape controls. All are normalised -1..1 unless stated otherwise.
    float faceWidth = 0.0f;
    float foreheadHeight = 0.0f;
    float jawWidth = 0.0f;
    float chinProjection = 0.0f;
    float chinWidth = 0.0f;
    float cheekboneWidth = 0.0f;
    float cheekFullness = 0.0f;
    float browRidge = 0.0f;
    float noseWidth = 0.0f;
    float noseLength = 0.0f;
    float noseTipAngle = 0.0f;
    float nostrilFlare = 0.0f;
    float lipUpper = 0.0f;
    float lipLower = 0.0f;
    float mouthWidth = 0.0f;
    float eyeSize = 0.0f;
    float eyeSpacing = 0.0f;
    float eyeTilt = 0.0f;
    float eyeDepth = 0.0f;
    float earSize = 0.0f;
    float earAngle = 0.0f;
    float faceAsymmetry = 0.08f;

    // Skin (procedural, no textures).
    Vector3 skinColor{0.72f, 0.54f, 0.43f};
    float skinRoughness = 0.48f;
    float skinOiliness = 0.35f;
    float skinSubsurface = 0.65f;
    Vector3 subsurfaceColor{0.78f, 0.28f, 0.18f};
    float skinPores = 0.55f;
    float skinMicroNormal = 0.6f;
    float freckles = 0.0f;
    float moles = 0.0f;
    float wrinkles = 0.0f;
    float tan = 0.0f;
    float skinRedness = 0.2f;

    // Advanced skin params (melanin/hemoglobin/carotene for procedural color)
    float melanin = 0.45f;          // 0..1 overall melanin concentration
    float eumelaninRatio = 0.7f;    // 0..1 brown/black vs red melanin
    float pheomelaninRatio = 0.3f;  // 0..1 red/yellow melanin
    float hemoglobin = 0.35f;       // 0..1 blood oxygenation/visibility
    float carotene = 0.1f;          // 0..1 yellow/orange tint
    float epidermisThickness = 0.07f;   // mm
    float dermisThickness = 1.2f;       // mm
    float subcutaneousThickness = 4.0f; // mm
    float bloodOxygenation = 0.85f;     // 0..1 arterial vs venous
    float vellusDensity = 0.15f;        // 0..1 peach fuzz density

    // Eyes.
    Vector3 irisColor{0.16f, 0.32f, 0.22f};
    float pupilScale = 1.0f;
    float limbalRing = 0.55f;
    float scleraRedness = 0.12f;
    float eyeWetness = 0.9f;
    float eyeCaustics = 0.65f;
    float eyeGloss = 0.85f;
    float scleraThickness = 0.5f;   // 0..1
    float veinDepth = 0.5f;         // 0..1
    float veinDensity = 0.5f;       // 0..1

    // Hair and facial hair.
    HairStyle hairStyle = HairStyle::ShortCrop;
    Vector3 hairColor{0.09f, 0.06f, 0.045f};
    float hairLength = 0.06f;   // metres, style clamps this
    float hairDensity = 0.8f;   // 0..1
    float hairStrandThicknessMicrons = 70.0f;
    float hairFrizz = 0.12f;
    float hairShine = 0.55f;
    float hairGrey = 0.0f;
    float hairlineRecession = 0.0f;
    FacialHair facialHair = FacialHair::None;
    float facialHairDensity = 0.55f;
    float eyebrowDensity = 0.7f;
    float eyebrowThickness = 0.5f;

    // Advanced hair params
    float hairMelanin = 0.45f;          // 0..1
    float hairEumelaninRatio = 0.8f;    // 0..1
    float hairPheomelaninRatio = 0.2f;  // 0..1
    float hairClumpScale = 0.5f;        // 0..1 strand clumping
    float hairAO = 0.5f;                // 0..1 strand self-shadowing

    // Clothing.
    bool clothed = true;
    OutfitStyle outfit = OutfitStyle::Casual;
    Vector3 topColor{0.11f, 0.14f, 0.18f};
    Vector3 bottomColor{0.12f, 0.15f, 0.22f};
    Vector3 shoeColor{0.06f, 0.06f, 0.065f};
    Vector3 accentColor{0.55f, 0.42f, 0.18f};
    FabricType topFabric = FabricType::Cotton;
    FabricType bottomFabric = FabricType::Denim;
    float sleeveLength = 0.55f;    // 0 = sleeveless, 1 = wrist
    float trouserLength = 1.0f;    // 0 = shorts, 1 = ankle
    float garmentFit = 0.45f;      // 0 = loose, 1 = tight
    float garmentWrinkles = 0.45f;
    float garmentDirt = 0.0f;
    float garmentWetness = 0.0f;
    bool hasJacket = false;
    bool hasGlasses = false;
    bool hasHat = false;
    bool hasWatch = false;

    // Advanced cloth params
    float topWeaveScale = 1.0f;
    float bottomWeaveScale = 1.0f;
    float topFuzzDensity = 0.3f;
    float bottomFuzzDensity = 0.3f;
    float topFuzzLength = 0.5f;
    float bottomFuzzLength = 0.5f;
    float topWarpDensity = 1.0f;
    float bottomWarpDensity = 1.0f;
    float topWeftDensity = 1.0f;
    float bottomWeftDensity = 1.0f;
    float topThreadThickness = 0.5f;
    float bottomThreadThickness = 0.5f;
    float topRoughnessVariation = 0.15f;
    float bottomRoughnessVariation = 0.15f;

    AnatomyDetail anatomy = AnatomyDetail::Full;

    // Teeth / mouth.
    float teethWhiteness = 0.85f;
    float teethCrowding = 0.0f;
};

// Anthropometric values derived from the descriptor. Used by the rig, mesh and
// LOD systems so every part of the pipeline agrees on proportions.
struct ReHumanMetrics {
    float bmi = 23.0f;
    float bodySurfaceArea = 1.9f;
    float shoulderWidth = 0.42f;
    float hipWidth = 0.34f;
    float waistWidth = 0.28f;
    float chestDepth = 0.22f;
    float headHeight = 0.23f;
    float headWidth = 0.15f;
    float headDepth = 0.19f;
    float neckRadius = 0.055f;
    float armLength = 0.62f;
    float legLength = 0.86f;
    float handLength = 0.19f;
    float footLength = 0.26f;
    float eyeSeparation = 0.063f;
    float eyeRadius = 0.0125f;
    float shoulderHeight = 1.42f;
    float hipHeight = 0.95f;
};

[[nodiscard]] ReHumanMetrics ComputeMetrics(const ReHumanDescriptor& descriptor) noexcept;

// Clamp all values into physically plausible ranges and normalise fields that
// depend on sex/build. Safe to call on user-authored data before generation.
void Sanitize(ReHumanDescriptor& descriptor) noexcept;

// Apply ancestry-driven defaults for skin, hair and eye colour. Does not
// overwrite values the user has deliberately changed unless `overwrite` is
// true.
void ApplyAncestryDefaults(ReHumanDescriptor& descriptor, bool overwrite = false) noexcept;

[[nodiscard]] const char* ToString(Sex value) noexcept;
[[nodiscard]] const char* ToString(AgeBand value) noexcept;
[[nodiscard]] const char* ToString(Ancestry value) noexcept;
[[nodiscard]] const char* ToString(BodyBuild value) noexcept;
[[nodiscard]] const char* ToString(FaceShape value) noexcept;
[[nodiscard]] const char* ToString(HairStyle value) noexcept;
[[nodiscard]] const char* ToString(FacialHair value) noexcept;
[[nodiscard]] const char* ToString(OutfitStyle value) noexcept;
[[nodiscard]] const char* ToString(FabricType value) noexcept;
[[nodiscard]] const char* ToString(AnatomyDetail value) noexcept;
[[nodiscard]] const char* ToString(LodLevel value) noexcept;

[[nodiscard]] bool FromString(const std::string& text, Sex& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, AgeBand& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, Ancestry& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, BodyBuild& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, FaceShape& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, HairStyle& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, FacialHair& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, OutfitStyle& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, FabricType& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, AnatomyDetail& out) noexcept;
[[nodiscard]] bool FromString(const std::string& text, LodLevel& out) noexcept;

// A ready-made preset. `preset` accepts: male, female, athlete_male,
// athlete_female, senior_male, senior_female, street_female, business_male.
[[nodiscard]] ReHumanDescriptor MakePreset(const std::string& preset, std::uint32_t seed);

} // namespace ag3d::rehuman

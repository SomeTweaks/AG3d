#include "ReHumanPanel.h"

#include "imgui.h"

#include <memory>
#include <utility>

#include "../../Characters/ReHuman/ReHumanCharacter.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

namespace ag3d::editor {

struct ReHumanPanelState {
    ReHumanPanelState() = default;
    ReHumanPanelState(const ReHumanPanelState&) = delete;
    ReHumanPanelState& operator=(const ReHumanPanelState&) = delete;

    ag3d::rehuman::ReHumanDescriptor descriptor =
        ag3d::rehuman::MakePreset("male", 0xA63D2026u);
    ag3d::rehuman::ReHumanCharacter preview;
    int lodIndex = 1; // Hero
    int presetIndex = 0;
    bool dirty = true;
    bool showAdvanced = false;
    bool useBaseTemplate = true;
    std::string baseTemplatePath = "assets/Models/ReHumanBase/";
    char nameBuffer[64] = "ReHuman";
    std::string outputDirectory;
    std::string status;
};

std::shared_ptr<ReHumanPanelState> CreateReHumanPanelState() {
    return std::make_shared<ReHumanPanelState>();
}

void SetReHumanPanelOutputDirectory(ReHumanPanelState& state,
                                    std::string directory) {
    state.outputDirectory = std::move(directory);
}

void SetReHumanPanelBaseTemplatePath(ReHumanPanelState& state,
                                     std::string path) {
    state.baseTemplatePath = std::move(path);
}

namespace {

using ag3d::rehuman::AnatomyDetail;
using ag3d::rehuman::Ancestry;
using ag3d::rehuman::BodyBuild;
using ag3d::rehuman::FaceShape;
using ag3d::rehuman::FacialHair;
using ag3d::rehuman::FabricType;
using ag3d::rehuman::HairStyle;
using ag3d::rehuman::LodLevel;
using ag3d::rehuman::OutfitStyle;
using ag3d::rehuman::Sex;

const char* const kPresets[] = {
    "male", "female", "athlete_male", "athlete_female",
    "senior_male", "senior_female", "street_female", "business_male",
};
const char* const kLodNames[] = {"Cinematic", "Hero", "Gameplay", "Background", "Proxy"};

template <typename Enum, std::size_t Count>
int EnumIndex(Enum value, const Enum (&values)[Count]) noexcept {
    for (std::size_t index = 0; index < Count; ++index) {
        if (values[index] == value) {
            return static_cast<int>(index);
        }
    }
    return 0;
}

template <typename Enum, std::size_t Count>
bool EnumCombo(const char* label, Enum& value, const Enum (&values)[Count],
               const char* const* names, bool& dirty) {
    int index = EnumIndex(value, values);
    if (ImGui::Combo(label, &index, names, static_cast<int>(Count))) {
        value = values[static_cast<std::size_t>(index)];
        dirty = true;
        return true;
    }
    return false;
}

bool Slider(const char* label, float& value, float minimum, float maximum,
            bool& dirty, const char* format = "%.2f") {
    if (ImGui::SliderFloat(label, &value, minimum, maximum, format)) {
        dirty = true;
        return true;
    }
    return false;
}

bool Check(const char* label, bool& value, bool& dirty) {
    if (ImGui::Checkbox(label, &value)) {
        dirty = true;
        return true;
    }
    return false;
}

[[nodiscard]] std::string SanitizeFileName(std::string name) {
    for (char& character : name) {
        const bool valid = (character >= 'a' && character <= 'z')
                        || (character >= 'A' && character <= 'Z')
                        || (character >= '0' && character <= '9')
                        || character == '_' || character == '-';
        if (!valid) {
            character = '_';
        }
    }
    if (name.empty()) {
        name = "ReHuman";
    }
    return name;
}

[[nodiscard]] LodLevel LodFromIndex(int index) noexcept {
    return static_cast<LodLevel>(std::clamp(index, 0, 4));
}

} // namespace

bool DrawReHumanPanel(ReHumanPanelState& state) {
    bool createRequested = false;
    ag3d::rehuman::ReHumanDescriptor& d = state.descriptor;
    bool& dirty = state.dirty;

    ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.36f, 1.0f), "REHUMAN");
    ImGui::TextDisabled("Parametric digital human: rig, mesh, groom, materials, locomotion.");
    ImGui::Separator();

    // Presets ---------------------------------------------------------------
    if (ImGui::Combo("Preset", &state.presetIndex, kPresets,
                     static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0])))) {
        const std::string preset = kPresets[state.presetIndex];
        d = ag3d::rehuman::MakePreset(preset, d.seed);
        std::snprintf(state.nameBuffer, sizeof(state.nameBuffer), "%s", d.name.c_str());
        dirty = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Rebuild")) {
        dirty = true;
    }

    int seed = static_cast<int>(d.seed);
    if (ImGui::DragInt("Seed", &seed, 1.0f, 0, 2147483647)) {
        d.seed = static_cast<std::uint32_t>(std::max(seed, 0));
        dirty = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Randomize seed")) {
        d.seed = ag3d::HashCombine(d.seed, 0x9E3779B9u);
        dirty = true;
    }

    if (ImGui::Combo("LOD", &state.lodIndex, kLodNames, 5)) {
        dirty = true;
    }

    Check("Use base template (requires assets/Models/ReHumanBase/)", 
          state.useBaseTemplate, dirty);

    ImGui::Separator();
    if (ImGui::CollapsingHeader("Identity", ImGuiTreeNodeFlags_DefaultOpen)) {
        static const Sex sexes[] = {Sex::Male, Sex::Female};
        static const char* const sexNames[] = {"Male", "Female"};
        EnumCombo("Sex", d.sex, sexes, sexNames, dirty);

        static const BodyBuild builds[] = {
            BodyBuild::Slim, BodyBuild::Athletic, BodyBuild::Average,
            BodyBuild::Curvy, BodyBuild::Muscular, BodyBuild::Heavy,
        };
        static const char* const buildNames[] = {
            "Slim", "Athletic", "Average", "Curvy", "Muscular", "Heavy",
        };
        EnumCombo("Build", d.build, builds, buildNames, dirty);

        static const Ancestry ancestries[] = {
            Ancestry::African, Ancestry::EastAsian, Ancestry::SouthAsian,
            Ancestry::European, Ancestry::LatinAmerican, Ancestry::MiddleEastern,
            Ancestry::Indigenous, Ancestry::Mixed,
        };
        static const char* const ancestryNames[] = {
            "African", "East Asian", "South Asian", "European",
            "Latin American", "Middle Eastern", "Indigenous", "Mixed",
        };
        EnumCombo("Ancestry", d.ancestry, ancestries, ancestryNames, dirty);

        static const FaceShape shapes[] = {
            FaceShape::Oval, FaceShape::Round, FaceShape::Square, FaceShape::Heart,
            FaceShape::Diamond, FaceShape::Long, FaceShape::Angular,
        };
        static const char* const shapeNames[] = {
            "Oval", "Round", "Square", "Heart", "Diamond", "Long", "Angular",
        };
        EnumCombo("Face shape", d.faceShape, shapes, shapeNames, dirty);

        if (Slider("Age (years)", d.ageYears, 16.0f, 95.0f, dirty, "%.0f")) {
            // Age band is derived during sanitisation.
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Age drives wrinkles and skin roughness.");
        }
    }

    if (ImGui::CollapsingHeader("Body", ImGuiTreeNodeFlags_DefaultOpen)) {
        Slider("Height (m)", d.heightMeters, 1.25f, 2.20f, dirty, "%.3f");
        Slider("Weight (kg)", d.weightKg, 30.0f, 220.0f, dirty, "%.1f");
        Slider("Muscle mass", d.muscleMass, 0.0f, 1.0f, dirty);
        Slider("Body fat", d.bodyFat, 0.0f, 1.0f, dirty);
        Slider("Shoulder width", d.shoulderWidthScale, 0.6f, 1.4f, dirty);
        Slider("Hip width", d.hipWidthScale, 0.6f, 1.4f, dirty);
        Slider("Waist width", d.waistWidthScale, 0.6f, 1.4f, dirty);
        Slider("Arm length", d.armLengthScale, 0.7f, 1.3f, dirty);
        Slider("Leg length", d.legLengthScale, 0.7f, 1.3f, dirty);
        Slider("Head scale", d.headScale, 0.7f, 1.3f, dirty);
        Slider("Glute size", d.gluteSize, 0.0f, 1.0f, dirty);
        Slider("Belly size", d.bellySize, 0.0f, 1.0f, dirty);
        if (d.sex == Sex::Female) {
            Slider("Bust size", d.bustSize, 0.0f, 1.0f, dirty);
        }
    }

    if (ImGui::CollapsingHeader("Face")) {
        ImGui::TextDisabled("Normalised -1..1. The rig deforms the head ellipsoid.");
        Slider("Face width", d.faceWidth, -1.0f, 1.0f, dirty);
        Slider("Forehead height", d.foreheadHeight, -1.0f, 1.0f, dirty);
        Slider("Jaw width", d.jawWidth, -1.0f, 1.0f, dirty);
        Slider("Chin projection", d.chinProjection, -1.0f, 1.0f, dirty);
        Slider("Cheekbone width", d.cheekboneWidth, -1.0f, 1.0f, dirty);
        Slider("Brow ridge", d.browRidge, -1.0f, 1.0f, dirty);
        Slider("Nose width", d.noseWidth, -1.0f, 1.0f, dirty);
        Slider("Nose length", d.noseLength, -1.0f, 1.0f, dirty);
        Slider("Nostril flare", d.nostrilFlare, -1.0f, 1.0f, dirty);
        Slider("Upper lip", d.lipUpper, -1.0f, 1.0f, dirty);
        Slider("Lower lip", d.lipLower, -1.0f, 1.0f, dirty);
        Slider("Mouth width", d.mouthWidth, -1.0f, 1.0f, dirty);
        Slider("Eye size", d.eyeSize, -1.0f, 1.0f, dirty);
        Slider("Eye spacing", d.eyeSpacing, -1.0f, 1.0f, dirty);
        Slider("Ear size", d.earSize, -1.0f, 1.0f, dirty);
        Slider("Asymmetry", d.faceAsymmetry, 0.0f, 1.0f, dirty);
    }

    if (ImGui::CollapsingHeader("Skin & Eyes")) {
        if (ImGui::ColorEdit3("Skin color", &d.skinColor.x)) dirty = true;
        if (ImGui::ColorEdit3("Subsurface color", &d.subsurfaceColor.x)) dirty = true;
        Slider("Roughness", d.skinRoughness, 0.0f, 1.0f, dirty);
        Slider("Oiliness", d.skinOiliness, 0.0f, 1.0f, dirty);
        Slider("Subsurface", d.skinSubsurface, 0.0f, 1.0f, dirty);
        Slider("Pores", d.skinPores, 0.0f, 1.0f, dirty);
        Slider("Micro normal", d.skinMicroNormal, 0.0f, 1.0f, dirty);
        Slider("Freckles", d.freckles, 0.0f, 1.0f, dirty);
        Slider("Moles", d.moles, 0.0f, 1.0f, dirty);
        Slider("Wrinkles", d.wrinkles, 0.0f, 1.0f, dirty);
        Slider("Tan", d.tan, 0.0f, 1.0f, dirty);
        Slider("Redness", d.skinRedness, 0.0f, 1.0f, dirty);
        ImGui::Separator();
        if (ImGui::ColorEdit3("Iris", &d.irisColor.x)) dirty = true;
        Slider("Pupil scale", d.pupilScale, 0.5f, 1.5f, dirty);
        Slider("Limbal ring", d.limbalRing, 0.0f, 1.0f, dirty);
        Slider("Sclera redness", d.scleraRedness, 0.0f, 1.0f, dirty);
        Slider("Eye wetness", d.eyeWetness, 0.0f, 1.0f, dirty);
        Slider("Eye caustics", d.eyeCaustics, 0.0f, 1.0f, dirty);
    }

    if (ImGui::CollapsingHeader("Hair")) {
        static const HairStyle styles[] = {
            HairStyle::Bald, HairStyle::BuzzCut, HairStyle::ShortCrop,
            HairStyle::Fade, HairStyle::Pompadour, HairStyle::SidePart,
            HairStyle::LongStraight, HairStyle::LongWavy, HairStyle::Curly,
            HairStyle::Braids, HairStyle::Bun, HairStyle::Ponytail,
        };
        static const char* const styleNames[] = {
            "Bald", "Buzz cut", "Short crop", "Fade", "Pompadour", "Side part",
            "Long straight", "Long wavy", "Curly", "Braids", "Bun", "Ponytail",
        };
        EnumCombo("Style", d.hairStyle, styles, styleNames, dirty);
        if (ImGui::ColorEdit3("Hair color", &d.hairColor.x)) dirty = true;
        Slider("Length (m)", d.hairLength, 0.0f, 0.65f, dirty, "%.3f");
        Slider("Density", d.hairDensity, 0.0f, 1.0f, dirty);
        Slider("Frizz", d.hairFrizz, 0.0f, 1.0f, dirty);
        Slider("Shine", d.hairShine, 0.0f, 1.0f, dirty);
        Slider("Grey", d.hairGrey, 0.0f, 1.0f, dirty);
        Slider("Recession", d.hairlineRecession, 0.0f, 1.0f, dirty);
        Slider("Strand microns", d.hairStrandThicknessMicrons, 35.0f, 140.0f, dirty, "%.0f");
        ImGui::Separator();
        static const FacialHair beards[] = {
            FacialHair::None, FacialHair::Stubble, FacialHair::Mustache,
            FacialHair::Goatee, FacialHair::Beard, FacialHair::FullBeard,
        };
        static const char* const beardNames[] = {
            "None", "Stubble", "Mustache", "Goatee", "Beard", "Full beard",
        };
        EnumCombo("Facial hair", d.facialHair, beards, beardNames, dirty);
        Slider("Facial density", d.facialHairDensity, 0.0f, 1.0f, dirty);
        Slider("Eyebrow density", d.eyebrowDensity, 0.0f, 1.0f, dirty);
        Slider("Eyebrow thickness", d.eyebrowThickness, 0.0f, 1.0f, dirty);
    }

    if (ImGui::CollapsingHeader("Clothing")) {
        Check("Clothed", d.clothed, dirty);
        static const OutfitStyle outfits[] = {
            OutfitStyle::Casual, OutfitStyle::Streetwear, OutfitStyle::Business,
            OutfitStyle::Formal, OutfitStyle::Sportswear, OutfitStyle::Workwear,
            OutfitStyle::Techwear, OutfitStyle::Evening,
        };
        static const char* const outfitNames[] = {
            "Casual", "Streetwear", "Business", "Formal",
            "Sportswear", "Workwear", "Techwear", "Evening",
        };
        EnumCombo("Outfit", d.outfit, outfits, outfitNames, dirty);
        if (ImGui::ColorEdit3("Top color", &d.topColor.x)) dirty = true;
        if (ImGui::ColorEdit3("Bottom color", &d.bottomColor.x)) dirty = true;
        if (ImGui::ColorEdit3("Shoe color", &d.shoeColor.x)) dirty = true;
        static const FabricType fabrics[] = {
            FabricType::Cotton, FabricType::Denim, FabricType::Wool,
            FabricType::Leather, FabricType::Silk, FabricType::Technical,
            FabricType::Knit, FabricType::Linen,
        };
        static const char* const fabricNames[] = {
            "Cotton", "Denim", "Wool", "Leather", "Silk", "Technical", "Knit", "Linen",
        };
        EnumCombo("Top fabric", d.topFabric, fabrics, fabricNames, dirty);
        EnumCombo("Bottom fabric", d.bottomFabric, fabrics, fabricNames, dirty);
        Slider("Sleeve length", d.sleeveLength, 0.0f, 1.0f, dirty);
        Slider("Trouser length", d.trouserLength, 0.0f, 1.0f, dirty);
        Slider("Garment fit", d.garmentFit, 0.0f, 1.0f, dirty);
        Slider("Wrinkles", d.garmentWrinkles, 0.0f, 1.0f, dirty);
        Slider("Dirt", d.garmentDirt, 0.0f, 1.0f, dirty);
        Slider("Wetness", d.garmentWetness, 0.0f, 1.0f, dirty);
        Check("Jacket", d.hasJacket, dirty);
        Check("Glasses", d.hasGlasses, dirty);
        Check("Hat", d.hasHat, dirty);
        Check("Watch", d.hasWatch, dirty);
    }

    if (ImGui::CollapsingHeader("Anatomy")) {
        static const AnatomyDetail details[] = {
            AnatomyDetail::None, AnatomyDetail::Basic, AnatomyDetail::Full,
        };
        static const char* const detailNames[] = {"None", "Basic", "Full"};
        EnumCombo("Detail", d.anatomy, details, detailNames, dirty);
        ImGui::TextWrapped("Anatomical forms are always covered by the clothing shell. "
                           "The clothing system is enabled by default and the pelvis is "
                           "never exposed in generated outfits.");
    }

    ImGui::Separator();

    // Rebuild the preview when something changed.
    if (dirty) {
        ag3d::rehuman::Sanitize(d);
        state.preview.SetUseBaseTemplate(state.useBaseTemplate);
        if (!state.baseTemplatePath.empty()) {
            state.preview.SetBaseTemplatePath(state.baseTemplatePath);
        }
        const LodLevel lod = LodFromIndex(state.lodIndex);
        if (state.preview.Build(d, lod)) {
            state.status = "Built " + std::string(ag3d::rehuman::ToString(lod)) + " LOD";
        } else {
            state.status = "Build failed";
        }
        dirty = false;
    }

    const auto stats = state.preview.GetStats();
    ImGui::TextDisabled("BUILD");
    ImGui::Text("Vertices: %zu   Triangles: %zu", stats.vertices, stats.triangles);
    ImGui::Text("Bones: %zu   Submeshes: %zu", stats.bones, stats.submeshes);
    ImGui::Text("Hair guides: %zu   Cards: %zu", stats.guides, stats.cards);
    ImGui::Text("Estimated: %.2f ms/character at %s", stats.estimatedMilliseconds,
                ag3d::rehuman::ToString(stats.lod));
    if (stats.estimatedMilliseconds <= 0.35f) {
        ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.5f, 1.0f), "Within 60 fps budget");
    } else {
        ImGui::TextColored(ImVec4(0.95f, 0.7f, 0.3f, 1.0f),
                           "Over 60 fps per-character budget; use a lower LOD");
    }
    if (!state.status.empty()) {
        ImGui::TextDisabled("%s", state.status.c_str());
    }

    ImGui::Separator();
    ImGui::TextDisabled("EXPORT");
    if (ImGui::InputText("Name", state.nameBuffer, sizeof(state.nameBuffer))) {
        d.name = state.nameBuffer;
    }

    ImGui::BeginDisabled(!stats.valid);
    if (ImGui::Button("Create in scene")) {
        createRequested = true;
        state.status = "Create requested - spawning ReHuman in scene";
    }
    ImGui::SameLine();
    if (ImGui::Button("Save .rehuman")) {
        if (state.outputDirectory.empty()) {
            state.status = "No output directory configured";
        } else {
            std::error_code error;
            std::filesystem::create_directories(state.outputDirectory, error);
            const std::string fileName =
                SanitizeFileName(d.name) + "_" + std::to_string(d.seed) + ".rehuman";
            const std::string path =
                (std::filesystem::path(state.outputDirectory) / fileName).string();
            state.status = state.preview.Save(path) ? "Saved " + fileName : "Save failed";
        }
    }
    ImGui::EndDisabled();

    return createRequested;
}

std::shared_ptr<ag3d::rehuman::ReHumanCharacter> GetReHumanCharacter(ReHumanPanelState& state) {
    return std::make_shared<ag3d::rehuman::ReHumanCharacter>(std::move(state.preview));
}

} // namespace ag3d::editor

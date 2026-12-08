#include "ReHumanSerializer.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace ag3d::rehuman {
namespace {

constexpr const char* kMagic = "ReHuman";
constexpr int kVersion = 1;

[[nodiscard]] std::string Trim(std::string text) {
    const auto notSpace = [](unsigned char character) {
        return std::isspace(character) == 0;
    };
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
    text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
    return text;
}

[[nodiscard]] std::string Vec3Text(const Vector3& value) {
    std::ostringstream stream;
    stream.precision(7);
    stream << value.x << ' ' << value.y << ' ' << value.z;
    return stream.str();
}

bool ParseVec3(const std::string& text, Vector3& out) {
    std::istringstream stream(text);
    return static_cast<bool>(stream >> out.x >> out.y >> out.z);
}

bool ParseFloat(const std::string& text, float& out) {
    std::istringstream stream(text);
    return static_cast<bool>(stream >> out);
}

bool ParseBool(const std::string& text, bool& out) {
    const std::string value = Trim(text);
    if (value == "1" || value == "true" || value == "True") {
        out = true;
        return true;
    }
    if (value == "0" || value == "false" || value == "False") {
        out = false;
        return true;
    }
    return false;
}

bool ParseUInt(const std::string& text, std::uint32_t& out) {
    std::istringstream stream(text);
    return static_cast<bool>(stream >> out);
}

template <typename Enum>
bool ParseEnum(const std::string& text, Enum& out) {
    return FromString(Trim(text), out);
}

[[nodiscard]] std::string StripExtension(const std::string& path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return path;
    }
    return path.substr(0, dot);
}

[[nodiscard]] const char* MaterialName(ReHumanMaterialSlot slot) noexcept {
    switch (slot) {
    case ReHumanMaterialSlot::Skin: return "rehuman_skin";
    case ReHumanMaterialSlot::EyeSclera: return "rehuman_eye_sclera";
    case ReHumanMaterialSlot::EyeIris: return "rehuman_eye_iris";
    case ReHumanMaterialSlot::Teeth: return "rehuman_teeth";
    case ReHumanMaterialSlot::Tongue: return "rehuman_tongue";
    case ReHumanMaterialSlot::Nails: return "rehuman_nails";
    case ReHumanMaterialSlot::Hair: return "rehuman_hair";
    case ReHumanMaterialSlot::Eyebrows: return "rehuman_eyebrows";
    case ReHumanMaterialSlot::Eyelashes: return "rehuman_eyelashes";
    case ReHumanMaterialSlot::TopGarment: return "rehuman_top";
    case ReHumanMaterialSlot::BottomGarment: return "rehuman_bottom";
    case ReHumanMaterialSlot::Shoes: return "rehuman_shoes";
    case ReHumanMaterialSlot::Underwear: return "rehuman_underwear";
    case ReHumanMaterialSlot::Accessory: return "rehuman_accessory";
    case ReHumanMaterialSlot::Count: break;
    }
    return "rehuman_skin";
}

[[nodiscard]] Vector3 MaterialColor(const ReHumanDescriptor& d,
                                    ReHumanMaterialSlot slot) noexcept {
    switch (slot) {
    case ReHumanMaterialSlot::Skin: return d.skinColor;
    case ReHumanMaterialSlot::EyeSclera: return {0.92f, 0.91f, 0.88f};
    case ReHumanMaterialSlot::EyeIris: return d.irisColor;
    case ReHumanMaterialSlot::Teeth: return {0.92f, 0.90f, 0.82f};
    case ReHumanMaterialSlot::Tongue: return {0.55f, 0.20f, 0.20f};
    case ReHumanMaterialSlot::Nails: return {0.86f, 0.82f, 0.76f};
    case ReHumanMaterialSlot::Hair: return d.hairColor;
    case ReHumanMaterialSlot::Eyebrows: return d.hairColor;
    case ReHumanMaterialSlot::Eyelashes: return d.hairColor;
    case ReHumanMaterialSlot::TopGarment: return d.topColor;
    case ReHumanMaterialSlot::BottomGarment: return d.bottomColor;
    case ReHumanMaterialSlot::Shoes: return d.shoeColor;
    case ReHumanMaterialSlot::Underwear: return {0.10f, 0.10f, 0.11f};
    case ReHumanMaterialSlot::Accessory: return d.accentColor;
    case ReHumanMaterialSlot::Count: break;
    }
    return d.skinColor;
}

} // namespace

std::string SerializeDescriptor(const ReHumanDescriptor& descriptor) {
    ReHumanDescriptor d = descriptor;
    Sanitize(d);

    std::ostringstream out;
    out.precision(7);
    out << kMagic << '\n';
    out << "version=" << kVersion << '\n';
    out << "seed=" << d.seed << '\n';
    out << "name=" << d.name << '\n';
    out << "sex=" << ToString(d.sex) << '\n';
    out << "ageBand=" << ToString(d.ageBand) << '\n';
    out << "ancestry=" << ToString(d.ancestry) << '\n';
    out << "build=" << ToString(d.build) << '\n';
    out << "faceShape=" << ToString(d.faceShape) << '\n';
    out << "ageYears=" << d.ageYears << '\n';
    out << "heightMeters=" << d.heightMeters << '\n';
    out << "weightKg=" << d.weightKg << '\n';
    out << "muscleMass=" << d.muscleMass << '\n';
    out << "bodyFat=" << d.bodyFat << '\n';
    out << "shoulderWidthScale=" << d.shoulderWidthScale << '\n';
    out << "hipWidthScale=" << d.hipWidthScale << '\n';
    out << "waistWidthScale=" << d.waistWidthScale << '\n';
    out << "torsoLengthScale=" << d.torsoLengthScale << '\n';
    out << "armLengthScale=" << d.armLengthScale << '\n';
    out << "legLengthScale=" << d.legLengthScale << '\n';
    out << "neckLengthScale=" << d.neckLengthScale << '\n';
    out << "handScale=" << d.handScale << '\n';
    out << "footScale=" << d.footScale << '\n';
    out << "headScale=" << d.headScale << '\n';
    out << "bustSize=" << d.bustSize << '\n';
    out << "gluteSize=" << d.gluteSize << '\n';
    out << "bellySize=" << d.bellySize << '\n';

    const std::pair<const char*, float> faceFields[] = {
        {"faceWidth", d.faceWidth},
        {"foreheadHeight", d.foreheadHeight},
        {"jawWidth", d.jawWidth},
        {"chinProjection", d.chinProjection},
        {"chinWidth", d.chinWidth},
        {"cheekboneWidth", d.cheekboneWidth},
        {"cheekFullness", d.cheekFullness},
        {"browRidge", d.browRidge},
        {"noseWidth", d.noseWidth},
        {"noseLength", d.noseLength},
        {"noseTipAngle", d.noseTipAngle},
        {"nostrilFlare", d.nostrilFlare},
        {"lipUpper", d.lipUpper},
        {"lipLower", d.lipLower},
        {"mouthWidth", d.mouthWidth},
        {"eyeSize", d.eyeSize},
        {"eyeSpacing", d.eyeSpacing},
        {"eyeTilt", d.eyeTilt},
        {"eyeDepth", d.eyeDepth},
        {"earSize", d.earSize},
        {"earAngle", d.earAngle},
        {"faceAsymmetry", d.faceAsymmetry},
    };
    for (const auto& [key, value] : faceFields) {
        out << key << '=' << value << '\n';
    }

    out << "skinColor=" << Vec3Text(d.skinColor) << '\n';
    out << "skinRoughness=" << d.skinRoughness << '\n';
    out << "skinOiliness=" << d.skinOiliness << '\n';
    out << "skinSubsurface=" << d.skinSubsurface << '\n';
    out << "subsurfaceColor=" << Vec3Text(d.subsurfaceColor) << '\n';
    out << "skinPores=" << d.skinPores << '\n';
    out << "skinMicroNormal=" << d.skinMicroNormal << '\n';
    out << "freckles=" << d.freckles << '\n';
    out << "moles=" << d.moles << '\n';
    out << "wrinkles=" << d.wrinkles << '\n';
    out << "tan=" << d.tan << '\n';
    out << "skinRedness=" << d.skinRedness << '\n';

    out << "irisColor=" << Vec3Text(d.irisColor) << '\n';
    out << "pupilScale=" << d.pupilScale << '\n';
    out << "limbalRing=" << d.limbalRing << '\n';
    out << "scleraRedness=" << d.scleraRedness << '\n';
    out << "eyeWetness=" << d.eyeWetness << '\n';
    out << "eyeCaustics=" << d.eyeCaustics << '\n';
    out << "eyeGloss=" << d.eyeGloss << '\n';

    out << "hairStyle=" << ToString(d.hairStyle) << '\n';
    out << "hairColor=" << Vec3Text(d.hairColor) << '\n';
    out << "hairLength=" << d.hairLength << '\n';
    out << "hairDensity=" << d.hairDensity << '\n';
    out << "hairStrandThicknessMicrons=" << d.hairStrandThicknessMicrons << '\n';
    out << "hairFrizz=" << d.hairFrizz << '\n';
    out << "hairShine=" << d.hairShine << '\n';
    out << "hairGrey=" << d.hairGrey << '\n';
    out << "hairlineRecession=" << d.hairlineRecession << '\n';
    out << "facialHair=" << ToString(d.facialHair) << '\n';
    out << "facialHairDensity=" << d.facialHairDensity << '\n';
    out << "eyebrowDensity=" << d.eyebrowDensity << '\n';
    out << "eyebrowThickness=" << d.eyebrowThickness << '\n';

    out << "clothed=" << (d.clothed ? 1 : 0) << '\n';
    out << "outfit=" << ToString(d.outfit) << '\n';
    out << "topColor=" << Vec3Text(d.topColor) << '\n';
    out << "bottomColor=" << Vec3Text(d.bottomColor) << '\n';
    out << "shoeColor=" << Vec3Text(d.shoeColor) << '\n';
    out << "accentColor=" << Vec3Text(d.accentColor) << '\n';
    out << "topFabric=" << ToString(d.topFabric) << '\n';
    out << "bottomFabric=" << ToString(d.bottomFabric) << '\n';
    out << "sleeveLength=" << d.sleeveLength << '\n';
    out << "trouserLength=" << d.trouserLength << '\n';
    out << "garmentFit=" << d.garmentFit << '\n';
    out << "garmentWrinkles=" << d.garmentWrinkles << '\n';
    out << "garmentDirt=" << d.garmentDirt << '\n';
    out << "garmentWetness=" << d.garmentWetness << '\n';
    out << "hasJacket=" << (d.hasJacket ? 1 : 0) << '\n';
    out << "hasGlasses=" << (d.hasGlasses ? 1 : 0) << '\n';
    out << "hasHat=" << (d.hasHat ? 1 : 0) << '\n';
    out << "hasWatch=" << (d.hasWatch ? 1 : 0) << '\n';
    out << "anatomy=" << ToString(d.anatomy) << '\n';
    out << "teethWhiteness=" << d.teethWhiteness << '\n';
    out << "teethCrowding=" << d.teethCrowding << '\n';
    return out.str();
}

bool DeserializeDescriptor(const std::string& text, ReHumanDescriptor& out) {
    std::istringstream input(text);
    std::string line;
    if (!std::getline(input, line) || Trim(line) != kMagic) {
        return false;
    }

    ReHumanDescriptor d;
    while (std::getline(input, line)) {
        const std::size_t separator = line.find('=');
        if (separator == std::string::npos) {
            continue;
        }
        const std::string key = Trim(line.substr(0, separator));
        const std::string value = Trim(line.substr(separator + 1));
        if (key.empty()) {
            continue;
        }

        if (key == "version") continue;
        if (key == "seed") { ParseUInt(value, d.seed); continue; }
        if (key == "name") { d.name = value; continue; }
        if (key == "sex") { ParseEnum(value, d.sex); continue; }
        if (key == "ageBand") { ParseEnum(value, d.ageBand); continue; }
        if (key == "ancestry") { ParseEnum(value, d.ancestry); continue; }
        if (key == "build") { ParseEnum(value, d.build); continue; }
        if (key == "faceShape") { ParseEnum(value, d.faceShape); continue; }
        if (key == "ageYears") { ParseFloat(value, d.ageYears); continue; }
        if (key == "heightMeters") { ParseFloat(value, d.heightMeters); continue; }
        if (key == "weightKg") { ParseFloat(value, d.weightKg); continue; }
        if (key == "muscleMass") { ParseFloat(value, d.muscleMass); continue; }
        if (key == "bodyFat") { ParseFloat(value, d.bodyFat); continue; }
        if (key == "shoulderWidthScale") { ParseFloat(value, d.shoulderWidthScale); continue; }
        if (key == "hipWidthScale") { ParseFloat(value, d.hipWidthScale); continue; }
        if (key == "waistWidthScale") { ParseFloat(value, d.waistWidthScale); continue; }
        if (key == "torsoLengthScale") { ParseFloat(value, d.torsoLengthScale); continue; }
        if (key == "armLengthScale") { ParseFloat(value, d.armLengthScale); continue; }
        if (key == "legLengthScale") { ParseFloat(value, d.legLengthScale); continue; }
        if (key == "neckLengthScale") { ParseFloat(value, d.neckLengthScale); continue; }
        if (key == "handScale") { ParseFloat(value, d.handScale); continue; }
        if (key == "footScale") { ParseFloat(value, d.footScale); continue; }
        if (key == "headScale") { ParseFloat(value, d.headScale); continue; }
        if (key == "bustSize") { ParseFloat(value, d.bustSize); continue; }
        if (key == "gluteSize") { ParseFloat(value, d.gluteSize); continue; }
        if (key == "bellySize") { ParseFloat(value, d.bellySize); continue; }

        float* faceTarget = nullptr;
        if (key == "faceWidth") faceTarget = &d.faceWidth;
        else if (key == "foreheadHeight") faceTarget = &d.foreheadHeight;
        else if (key == "jawWidth") faceTarget = &d.jawWidth;
        else if (key == "chinProjection") faceTarget = &d.chinProjection;
        else if (key == "chinWidth") faceTarget = &d.chinWidth;
        else if (key == "cheekboneWidth") faceTarget = &d.cheekboneWidth;
        else if (key == "cheekFullness") faceTarget = &d.cheekFullness;
        else if (key == "browRidge") faceTarget = &d.browRidge;
        else if (key == "noseWidth") faceTarget = &d.noseWidth;
        else if (key == "noseLength") faceTarget = &d.noseLength;
        else if (key == "noseTipAngle") faceTarget = &d.noseTipAngle;
        else if (key == "nostrilFlare") faceTarget = &d.nostrilFlare;
        else if (key == "lipUpper") faceTarget = &d.lipUpper;
        else if (key == "lipLower") faceTarget = &d.lipLower;
        else if (key == "mouthWidth") faceTarget = &d.mouthWidth;
        else if (key == "eyeSize") faceTarget = &d.eyeSize;
        else if (key == "eyeSpacing") faceTarget = &d.eyeSpacing;
        else if (key == "eyeTilt") faceTarget = &d.eyeTilt;
        else if (key == "eyeDepth") faceTarget = &d.eyeDepth;
        else if (key == "earSize") faceTarget = &d.earSize;
        else if (key == "earAngle") faceTarget = &d.earAngle;
        else if (key == "faceAsymmetry") faceTarget = &d.faceAsymmetry;
        if (faceTarget != nullptr) {
            ParseFloat(value, *faceTarget);
            continue;
        }

        if (key == "skinColor") { ParseVec3(value, d.skinColor); continue; }
        if (key == "skinRoughness") { ParseFloat(value, d.skinRoughness); continue; }
        if (key == "skinOiliness") { ParseFloat(value, d.skinOiliness); continue; }
        if (key == "skinSubsurface") { ParseFloat(value, d.skinSubsurface); continue; }
        if (key == "subsurfaceColor") { ParseVec3(value, d.subsurfaceColor); continue; }
        if (key == "skinPores") { ParseFloat(value, d.skinPores); continue; }
        if (key == "skinMicroNormal") { ParseFloat(value, d.skinMicroNormal); continue; }
        if (key == "freckles") { ParseFloat(value, d.freckles); continue; }
        if (key == "moles") { ParseFloat(value, d.moles); continue; }
        if (key == "wrinkles") { ParseFloat(value, d.wrinkles); continue; }
        if (key == "tan") { ParseFloat(value, d.tan); continue; }
        if (key == "skinRedness") { ParseFloat(value, d.skinRedness); continue; }

        if (key == "irisColor") { ParseVec3(value, d.irisColor); continue; }
        if (key == "pupilScale") { ParseFloat(value, d.pupilScale); continue; }
        if (key == "limbalRing") { ParseFloat(value, d.limbalRing); continue; }
        if (key == "scleraRedness") { ParseFloat(value, d.scleraRedness); continue; }
        if (key == "eyeWetness") { ParseFloat(value, d.eyeWetness); continue; }
        if (key == "eyeCaustics") { ParseFloat(value, d.eyeCaustics); continue; }
        if (key == "eyeGloss") { ParseFloat(value, d.eyeGloss); continue; }

        if (key == "hairStyle") { ParseEnum(value, d.hairStyle); continue; }
        if (key == "hairColor") { ParseVec3(value, d.hairColor); continue; }
        if (key == "hairLength") { ParseFloat(value, d.hairLength); continue; }
        if (key == "hairDensity") { ParseFloat(value, d.hairDensity); continue; }
        if (key == "hairStrandThicknessMicrons") {
            ParseFloat(value, d.hairStrandThicknessMicrons);
            continue;
        }
        if (key == "hairFrizz") { ParseFloat(value, d.hairFrizz); continue; }
        if (key == "hairShine") { ParseFloat(value, d.hairShine); continue; }
        if (key == "hairGrey") { ParseFloat(value, d.hairGrey); continue; }
        if (key == "hairlineRecession") { ParseFloat(value, d.hairlineRecession); continue; }
        if (key == "facialHair") { ParseEnum(value, d.facialHair); continue; }
        if (key == "facialHairDensity") { ParseFloat(value, d.facialHairDensity); continue; }
        if (key == "eyebrowDensity") { ParseFloat(value, d.eyebrowDensity); continue; }
        if (key == "eyebrowThickness") { ParseFloat(value, d.eyebrowThickness); continue; }

        if (key == "clothed") { ParseBool(value, d.clothed); continue; }
        if (key == "outfit") { ParseEnum(value, d.outfit); continue; }
        if (key == "topColor") { ParseVec3(value, d.topColor); continue; }
        if (key == "bottomColor") { ParseVec3(value, d.bottomColor); continue; }
        if (key == "shoeColor") { ParseVec3(value, d.shoeColor); continue; }
        if (key == "accentColor") { ParseVec3(value, d.accentColor); continue; }
        if (key == "topFabric") { ParseEnum(value, d.topFabric); continue; }
        if (key == "bottomFabric") { ParseEnum(value, d.bottomFabric); continue; }
        if (key == "sleeveLength") { ParseFloat(value, d.sleeveLength); continue; }
        if (key == "trouserLength") { ParseFloat(value, d.trouserLength); continue; }
        if (key == "garmentFit") { ParseFloat(value, d.garmentFit); continue; }
        if (key == "garmentWrinkles") { ParseFloat(value, d.garmentWrinkles); continue; }
        if (key == "garmentDirt") { ParseFloat(value, d.garmentDirt); continue; }
        if (key == "garmentWetness") { ParseFloat(value, d.garmentWetness); continue; }
        if (key == "hasJacket") { ParseBool(value, d.hasJacket); continue; }
        if (key == "hasGlasses") { ParseBool(value, d.hasGlasses); continue; }
        if (key == "hasHat") { ParseBool(value, d.hasHat); continue; }
        if (key == "hasWatch") { ParseBool(value, d.hasWatch); continue; }
        if (key == "anatomy") { ParseEnum(value, d.anatomy); continue; }
        if (key == "teethWhiteness") { ParseFloat(value, d.teethWhiteness); continue; }
        if (key == "teethCrowding") { ParseFloat(value, d.teethCrowding); continue; }
    }

    Sanitize(d);
    out = d;
    return true;
}

bool SaveDescriptor(const std::string& path, const ReHumanDescriptor& descriptor) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }
    file << SerializeDescriptor(descriptor);
    return static_cast<bool>(file);
}

bool LoadDescriptor(const std::string& path, ReHumanDescriptor& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return DeserializeDescriptor(buffer.str(), out);
}

bool ExportObj(const std::string& path,
               const ReHumanMesh& mesh,
               const ReHumanSkeleton& skeleton,
               const ReHumanDescriptor& descriptor) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return false;
    }
    const std::string base = StripExtension(path);
    const std::string objPath = base + ".obj";
    const std::string mtlPath = base + ".mtl";
    const std::string mtlName = base.substr(base.find_last_of("/\\") == std::string::npos
                                               ? 0
                                               : base.find_last_of("/\\") + 1) + ".mtl";

    std::ofstream mtl(mtlPath, std::ios::binary | std::ios::trunc);
    if (!mtl.is_open()) {
        return false;
    }
    mtl.precision(6);
    for (int slot = 0; slot < static_cast<int>(ReHumanMaterialSlot::Count); ++slot) {
        const ReHumanMaterialSlot material = static_cast<ReHumanMaterialSlot>(slot);
        const Vector3 color = MaterialColor(descriptor, material);
        mtl << "newmtl " << MaterialName(material) << '\n';
        mtl << "Kd " << color.x << ' ' << color.y << ' ' << color.z << '\n';
        mtl << "Ka 0 0 0\n";
        mtl << "Ks 0.04 0.04 0.04\n";
        mtl << "Ns 12\n";
        mtl << "d 1\n";
        mtl << "illum 2\n\n";
    }
    mtl.close();

    std::ofstream obj(objPath, std::ios::binary | std::ios::trunc);
    if (!obj.is_open()) {
        return false;
    }
    obj.precision(7);
    obj << "# ReHuman export\n";
    obj << "# descriptor=" << descriptor.name << " seed=" << descriptor.seed << '\n';
    obj << "# bones=" << skeleton.BoneCount()
        << " vertices=" << mesh.vertices.size()
        << " triangles=" << mesh.TriangleCount() << '\n';
    obj << "mtllib " << mtlName << '\n';

    for (const ReHumanVertex& vertex : mesh.vertices) {
        obj << "v " << vertex.position.x << ' ' << vertex.position.y << ' '
            << vertex.position.z << '\n';
    }
    for (const ReHumanVertex& vertex : mesh.vertices) {
        obj << "vt " << vertex.uv.x << ' ' << vertex.uv.y << '\n';
    }
    for (const ReHumanVertex& vertex : mesh.vertices) {
        obj << "vn " << vertex.normal.x << ' ' << vertex.normal.y << ' '
            << vertex.normal.z << '\n';
    }
    obj << "# skin weights: index x y z w0..w3 i0..i3\n";
    for (std::size_t index = 0; index < mesh.vertices.size(); ++index) {
        const ReHumanVertex& vertex = mesh.vertices[index];
        obj << "# w " << index + 1 << ' '
            << vertex.boneWeights[0] << ' ' << vertex.boneWeights[1] << ' '
            << vertex.boneWeights[2] << ' ' << vertex.boneWeights[3] << ' '
            << vertex.boneIndices[0] << ' ' << vertex.boneIndices[1] << ' '
            << vertex.boneIndices[2] << ' ' << vertex.boneIndices[3] << '\n';
    }

    for (const ReHumanSubmesh& submesh : mesh.submeshes) {
        obj << "g " << submesh.name << '\n';
        obj << "usemtl " << MaterialName(submesh.material) << '\n';
        const std::uint32_t end = std::min<std::uint32_t>(
            submesh.indexStart + submesh.indexCount,
            static_cast<std::uint32_t>(mesh.indices.size()));
        for (std::uint32_t index = submesh.indexStart; index + 2 < end; index += 3) {
            const std::uint32_t a = mesh.indices[index] + 1;
            const std::uint32_t b = mesh.indices[index + 1] + 1;
            const std::uint32_t c = mesh.indices[index + 2] + 1;
            // Plain indices keep the engine's simple OBJ importer compatible.
            obj << "f " << a << ' ' << b << ' ' << c << '\n';
        }
    }
    return static_cast<bool>(obj);
}

} // namespace ag3d::rehuman

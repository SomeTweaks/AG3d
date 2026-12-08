#include "src/Core/SceneSerializer.h"
// ProjectSerializer has no dedicated CMake test target; compiling its single
// translation unit here keeps the .agproj archive covered by the suite.
#include "src/Core/ProjectSerializer/ProjectSerializer.cpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

static void Require(bool condition) {
    if (!condition)
        std::abort();
}

static void TestProjectSerializer() {
    using namespace ProjectSerializer;
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ag3d_project_serializer_test.agproj";

    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 88.0f;

    std::vector<AgprojTerrainChunk> terrain = {
        {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    std::vector<AgprojModelRef> models = {
        {"Models/oak.obj", "Models/oak.agmat", {1.0f, 2.0f, 3.0f},
         {0.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    std::vector<AgprojInteriorZone> interiors = {
        {"zone_1", 2, {5.0f, 0.0f, 6.0f}, {8.0f, 3.0f, 9.0f}, 0.25f,
         {{"chair", {1.0f, 2.0f, 3.0f}}, {"lamp", {4.0f, 5.0f, 6.0f}}}}};
    std::vector<AgprojMapIcon> icons = {
        {3, "icon_1", {7.0f, 8.0f, 9.0f}, "Shop", 0.5f}};
    std::vector<AgprojBuilding> buildings = {
        {"bld_1", "Models/house.obj", {10.0f, 0.0f, 11.0f},
         {0.0f, 0.75f, 0.0f}, {2.0f, 2.0f, 2.0f}, "zone_1"}};
    std::vector<AgprojSplinePoint> splines = {
        {{12.0f, 1.0f, 13.0f}, 7.5f, 2.0f},
        {{14.0f, 1.0f, 15.0f}, 4.5f, 1.0f}};
    std::vector<AgprojVehicle> vehicles = {
        {"veh_1", "Models/car.obj", {16.0f, 0.5f, 17.0f}, 1.25f}};
    std::vector<AgprojMission> missions = {{"m_1", "Delivery"}};
    std::vector<AgprojAudioBinding> audio = {
        {"engine", "Audio/engine.wav", {18.0f, 1.0f, 19.0f}, true}};

    const AgprojArchive archive = BuildArchive(settings, terrain, models,
        interiors, icons, buildings, splines, vehicles, missions, audio);
    Require(archive.magic == 0x47504A41);
    Require(archive.version == 2);
    Require(archive.section_count == 10 && archive.sections.size() == 10);
    uint32_t nextOffset = 0;
    for (const auto& section : archive.sections) {
        Require(section.offset == nextOffset);   // sections are contiguous
        nextOffset = section.offset + section.size;
    }
    Require(nextOffset == archive.payload.size());

    Require(SaveArchive(archive, path.string()));
    AgprojArchive loaded;
    Require(LoadArchive(loaded, path.string()));
    Require(loaded.magic == archive.magic && loaded.version == 2);
    Require(loaded.sections.size() == archive.sections.size());
    Require(loaded.payload == archive.payload);

    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Require(FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size));
    EngineSettings restoredSettings;
    Require(DeserializeEngineSettingsPayload(data, size, restoredSettings) == size);
    Require(restoredSettings.rendering.fov == 88.0f);

    AgprojProjectData parsed;
    Require(ExtractArchiveSections(loaded, parsed));
    Require(parsed.terrain_chunks.size() == 1 &&
            parsed.terrain_chunks[0].resolution == 128u &&
            parsed.terrain_chunks[0].max_corner.z == 8.0f);
    Require(parsed.model_refs.size() == 1 &&
            parsed.model_refs[0].model_path == "Models/oak.obj" &&
            parsed.model_refs[0].agmat_path == "Models/oak.agmat" &&
            parsed.model_refs[0].transform_position.x == 1.0f);
    Require(parsed.interiors.size() == 1 &&
            parsed.interiors[0].id == "zone_1" &&
            parsed.interiors[0].preset_type == 2 &&
            parsed.interiors[0].prop_overrides.size() == 2 &&
            parsed.interiors[0].prop_overrides["lamp"].z == 6.0f);
    Require(parsed.map_icons.size() == 1 &&
            parsed.map_icons[0].id == "icon_1" &&
            parsed.map_icons[0].label == "Shop" &&
            parsed.map_icons[0].type == 3);
    Require(parsed.buildings.size() == 1 &&
            parsed.buildings[0].id == "bld_1" &&
            parsed.buildings[0].interior_zone_id == "zone_1" &&
            parsed.buildings[0].scale.y == 2.0f);
    Require(parsed.splines.size() == 2 &&
            parsed.splines[1].width == 4.5f &&
            parsed.splines[1].road_type == 1.0f);
    Require(parsed.vehicles.size() == 1 &&
            parsed.vehicles[0].id == "veh_1" &&
            parsed.vehicles[0].heading == 1.25f);
    Require(parsed.missions.size() == 1 &&
            parsed.missions[0].id == "m_1" &&
            parsed.missions[0].name == "Delivery");
    Require(parsed.audio_bindings.size() == 1 &&
            parsed.audio_bindings[0].sound_name == "engine" &&
            parsed.audio_bindings[0].wav_path == "Audio/engine.wav" &&
            parsed.audio_bindings[0].loop_enabled);

    // Legacy v1 archives (header + raw EngineSettings payload) stay loadable.
    {
        std::vector<uint8_t> legacyBlob(sizeof(EngineSettings));
        Require(SerializeEngineSettingsPayload(settings, legacyBlob.data(),
                                               static_cast<uint32_t>(legacyBlob.size())) != 0);
        std::ofstream legacy(path.string(), std::ios::binary);
        const uint32_t magic = 0x47504A41;
        const uint32_t version = 1;
        const uint32_t count = 1;
        legacy.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        legacy.write(reinterpret_cast<const char*>(&version), sizeof(version));
        legacy.write(reinterpret_cast<const char*>(&count), sizeof(count));
        legacy.write(reinterpret_cast<const char*>(legacyBlob.data()), legacyBlob.size());
    }
    AgprojArchive legacyLoaded;
    Require(LoadArchive(legacyLoaded, path.string()));
    Require(legacyLoaded.version == 1 && legacyLoaded.sections.size() == 1);
    Require(legacyLoaded.sections[0].section == AgprojSection::EngineSettings);
    Require(FindSectionPayload(legacyLoaded, AgprojSection::EngineSettings, data, size));
    Require(DeserializeEngineSettingsPayload(data, size, restoredSettings) == size);
    Require(restoredSettings.rendering.fov == 88.0f);

    // Unknown versions and truncated section tables are rejected.
    {
        std::ofstream future(path.string(), std::ios::binary);
        const uint32_t magic = 0x47504A41;
        const uint32_t version = 3;
        const uint32_t count = 0;
        future.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        future.write(reinterpret_cast<const char*>(&version), sizeof(version));
        future.write(reinterpret_cast<const char*>(&count), sizeof(count));
    }
    Require(!LoadArchive(loaded, path.string()));
    {
        std::ofstream corrupt(path.string(), std::ios::binary);
        const uint32_t magic = 0x47504A41;
        const uint32_t version = 2;
        const uint32_t count = 1;
        const uint32_t section = static_cast<uint32_t>(AgprojSection::Terrain);
        const uint32_t offset = 0;
        const uint32_t sizeField = 64;  // no payload follows
        corrupt.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        corrupt.write(reinterpret_cast<const char*>(&version), sizeof(version));
        corrupt.write(reinterpret_cast<const char*>(&count), sizeof(count));
        corrupt.write(reinterpret_cast<const char*>(&section), sizeof(section));
        corrupt.write(reinterpret_cast<const char*>(&offset), sizeof(offset));
        corrupt.write(reinterpret_cast<const char*>(&sizeField), sizeof(sizeField));
    }
    Require(!LoadArchive(loaded, path.string()));

    std::filesystem::remove(path);
}

int main() {
    using namespace ag3d::core;
    const std::filesystem::path base =
        std::filesystem::temp_directory_path() / "ag3d_scene_serializer_test";
    const auto scenePath = base.string() + ".AGSC";
    const auto packagePath = base.string() + ".AGPAK";
    const auto truncatedPath = base.string() + "_truncated.AGSC";
    std::string error;

    SceneDocument source;
    source.terrain.width = 5000.0f;
    source.terrain.depth = 6000.0f;
    source.terrain.resolution = 2;
    source.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    source.terrain.splatmap.resize(256u * 256u,
                                  {0.5f, 0.2f, 0.3f, 1.0f});
    source.water.exists = true;
    source.water.sizeX = 5000.0f;
    source.water.sizeZ = 6000.0f;
    source.water.paint.resize(128u * 128u, {0.1f, 0.2f, 0.3f, 1.0f});
    source.environment.windSpeed = 4.0f;
    source.entities.push_back({});
    source.entities[0].name = "Oak";
    source.entities[0].sourcePath = "Models/oak.obj";
    source.entities[0].position = {2.0f, 3.0f, 4.0f};
    source.entities[0].hasMaterialContainer = true;
    source.entities[0].containerType = 2;
    source.roads.push_back({
        "Highway",
        {{{1.0f, 2.0f, 3.0f}, 18.0f, 3.0f},
         {{4.0f, 5.0f, 6.0f}, 18.0f, 3.0f}}});
    source.cityLots.push_back({"Lot 1", {{0.0f, 0.0f}, {4.0f, 0.0f},
                                        {4.0f, 5.0f}}});
    source.cityLots[0].frontDirection = {0.0f, 1.0f};
    source.cityLots[0].boundsMinimum = {0.0f, 0.0f};
    source.cityLots[0].boundsMaximum = {4.0f, 5.0f};
    source.cityLots[0].districtType = 2;
    source.cityBoundary = {{-120.0f, -80.0f}, {120.0f, -80.0f},
                           {120.0f, 80.0f}, {-120.0f, 80.0f}};
    source.cityBoundaryClosed = true;
    source.cityGridSpacing = 90.0f;
    source.cityGridAngle = 0.14f;
    source.cityDistrictType = 2;
    source.assetArchives.push_back("world.AGPAK");
    source.trafficLaneNodes = {
        {{1.0f, 2.0f}, 0u, false},
        {{3.0f, 4.0f}, 0xffffffffu, true}};
    source.trafficLaneSplines = {
        {0u, 1u, 4u, true, {{1.0f, 2.0f}, {2.0f, 3.0f}, {3.0f, 4.0f}}}};

    Require(SaveScene(source, scenePath, error));
    SceneDocument loaded;
    Require(LoadScene(loaded, scenePath, error));
    Require(loaded.terrain.width == 5000.0f);
    Require(loaded.terrain.depth == 6000.0f);
    Require(loaded.terrain.heightmap == source.terrain.heightmap);
    Require(loaded.terrain.splatmap.size() == source.terrain.splatmap.size());
    Require(loaded.water.exists);
    Require(loaded.water.paint.size() == source.water.paint.size());
    Require(loaded.environment.windSpeed == 4.0f);
    Require(loaded.entities.size() == 1);
    Require(loaded.entities[0].name == "Oak");
    Require(loaded.entities[0].position[2] == 4.0f);
    Require(loaded.entities[0].hasMaterialContainer);
    Require(loaded.roads.size() == 1 && loaded.roads[0].points.size() == 2);
    Require(loaded.roads[0].points[0].roadType == 3.0f);
    Require(loaded.cityLots.size() == 1 &&
            loaded.cityLots[0].boundary.size() == 3);
    Require(loaded.cityLots[0].frontDirection[1] == 1.0f);
    Require(loaded.cityLots[0].boundsMaximum[1] == 5.0f);
    Require(loaded.cityLots[0].districtType == 2);
    Require(loaded.cityBoundary.size() == 4);
    Require(loaded.cityBoundaryClosed);
    Require(loaded.cityGridSpacing == 90.0f);
    Require(loaded.cityGridAngle == 0.14f);
    Require(loaded.cityDistrictType == 2);
    Require(loaded.assetArchives[0] == "world.AGPAK");
    Require(loaded.trafficLaneNodes.size() ==
            source.trafficLaneNodes.size());
    Require(loaded.trafficLaneNodes[0].position ==
            source.trafficLaneNodes[0].position);
    Require(loaded.trafficLaneNodes[1].boundary);
    Require(loaded.trafficLaneSplines.size() == 1);
    Require(loaded.trafficLaneSplines[0].fromNode == 0);
    Require(loaded.trafficLaneSplines[0].toNode == 1);
    Require(loaded.trafficLaneSplines[0].turn);
    Require(loaded.trafficLaneSplines[0].roadType == 4);
    Require(loaded.trafficLaneSplines[0].points ==
            source.trafficLaneSplines[0].points);

    std::vector<AssetPackageEntry> assets = {
        {"Models/oak.obj", AssetEntryType::RawFile, {1, 2, 3, 4}},
        {"Textures/oak.rgba", AssetEntryType::RawTexture, {9, 8, 7}}};
    Require(SaveAssetPackage(assets, packagePath, error));
    std::vector<AssetPackageEntry> loadedAssets;
    Require(LoadAssetPackage(loadedAssets, packagePath, error));
    Require(loadedAssets.size() == assets.size());
    Require(loadedAssets[0].name == assets[0].name);
    Require(loadedAssets[0].data == assets[0].data);
    Require(loadedAssets[1].type == AssetEntryType::RawTexture);
    Require(loadedAssets[1].data == assets[1].data);

    MeshAssetBuffers meshBuffers;
    meshBuffers.vertexStride = 12;
    meshBuffers.indexStride = 2;
    meshBuffers.vertices.resize(36, 0x5a);
    meshBuffers.indices = {0, 0, 1, 0, 2, 0};
    std::vector<std::uint8_t> meshPayload;
    Require(EncodeMeshAsset(meshBuffers, meshPayload, error));
    MeshAssetBuffers decodedMesh;
    Require(DecodeMeshAsset(meshPayload, decodedMesh, error));
    Require(decodedMesh.vertices == meshBuffers.vertices);
    Require(decodedMesh.indices == meshBuffers.indices);

    TextureAssetBuffer textureBuffer;
    textureBuffer.width = 2;
    textureBuffer.height = 2;
    textureBuffer.bytesPerPixel = 4;
    textureBuffer.pixelFormat = 28;
    textureBuffer.rowPitch = 8;
    textureBuffer.pixels = {1, 2, 3, 4, 5, 6, 7, 8,
                            9, 10, 11, 12, 13, 14, 15, 16};
    std::vector<std::uint8_t> texturePayload;
    Require(EncodeTextureAsset(textureBuffer, texturePayload, error));
    TextureAssetBuffer decodedTexture;
    Require(DecodeTextureAsset(texturePayload, decodedTexture, error));
    Require(decodedTexture.pixelFormat == 28);
    Require(decodedTexture.pixels == textureBuffer.pixels);

    SceneDocument invalid = source;
    invalid.terrain.heightmap.pop_back();
    const auto invalidScenePath = base.string() + "_invalid.AGSC";
    Require(!SaveScene(invalid, invalidScenePath, error));

    {
        std::ofstream truncated(truncatedPath, std::ios::binary);
        truncated << "AGSC";
    }
    SceneDocument unchanged;
    unchanged.cameraYaw = 27.0f;
    Require(!LoadScene(unchanged, truncatedPath, error));
    Require(unchanged.cameraYaw == 27.0f);

    std::vector<AssetPackageEntry> duplicates = {
        {"same", AssetEntryType::RawFile, {}},
        {"same", AssetEntryType::RawFile, {}}};
    Require(!SaveAssetPackage(duplicates, packagePath, error));

    std::filesystem::remove(scenePath);
    std::filesystem::remove(packagePath);
    std::filesystem::remove(truncatedPath);
    std::filesystem::remove(invalidScenePath);

    TestProjectSerializer();
    return 0;
}

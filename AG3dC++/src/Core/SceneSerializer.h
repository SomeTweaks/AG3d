#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ag3d::core {

struct SceneEntity {
    std::string name;
    std::string sourcePath;
    std::string albedoPath;
    std::string kind;
    std::array<float, 3> position{};
    std::array<float, 3> rotation{};
    std::array<float, 3> scale{1.0f, 1.0f, 1.0f};
    std::array<float, 4> tint{1.0f, 1.0f, 1.0f, 1.0f};
    bool visible = true;
    float audioRadius = 2.0f;
    bool hasMaterialContainer = false;
    float containerCapacity = 1.0f;
    float containerFill = 0.0f;
    std::uint32_t containerType = 0;
    float pourAngleThreshold = 65.0f;
};

struct SceneTerrain {
    float width = 0.0f;
    float depth = 0.0f;
    float heightScale = 1.0f;
    std::uint32_t resolution = 0;
    std::vector<float> heightmap;
    std::vector<std::array<float, 4>> splatmap;
};

struct SceneWater {
    bool exists = false;
    float level = 0.25f;
    float sizeX = 0.0f;
    float sizeZ = 0.0f;
    std::array<float, 4> color{0.10f, 0.32f, 0.42f, 1.0f};
    float opacity = 0.22f;
    float waveHeight = 0.32f;
    float waveSpeed = 1.15f;
    float waveScale = 0.85f;
    std::vector<std::array<float, 4>> paint;
};

struct SceneEnvironment {
    std::array<float, 3> sunDirection{0.16f, 0.34f, -0.93f};
    std::array<float, 4> sunColor{6.0f, 5.0f, 3.5f, 1.0f};
    std::array<float, 4> ambient{0.4f, 0.5f, 0.6f, 1.0f};
    std::array<float, 4> fogColor{0.58f, 0.62f, 0.70f, 1.0f};
    float exposure = 1.2f;
    float fogDensity = 0.00004f;
    float fogHeightFalloff = 0.014f;
    float fogAmount = 1.0f;
    std::array<float, 2> windDirection{0.8f, 0.6f};
    float windSpeed = 1.5f;
    float windGust = 0.22f;
    float windTurbulence = 0.35f;
};

struct SceneRoadPoint {
    std::array<float, 3> position{};
    float width = 0.0f;
    float roadType = 0.0f;
};

struct SceneRoadSpline {
    std::string name;
    std::vector<SceneRoadPoint> points;
};

struct SceneCityLot {
    std::string name;
    std::vector<std::array<float, 2>> boundary;
    std::array<float, 2> frontDirection{1.0f, 0.0f};
    std::array<float, 2> boundsMinimum{};
    std::array<float, 2> boundsMaximum{};
    std::uint32_t districtType = 1;
};

// A single procedurally generated building. The geometry itself is not stored:
// style/seed/footprint are enough to regenerate it deterministically, then the
// impact list is replayed to restore the damaged state.
struct SceneBuilding {
    std::uint32_t style = 0;
    std::uint32_t seed = 1;
    std::array<float, 3> position{};
    float yawRadians = 0.0f;
    float footprintWidth = 0.0f;
    float footprintDepth = 0.0f;
    int floors = 0;
    float litFraction = 0.55f;
    // x,y,z = world impact position, w = radius, and the fifth value is the
    // impulse. Impacts are replayed in order after regeneration.
    std::vector<std::array<float, 5>> impacts;
};

struct SceneTrafficLaneNode {
    std::array<float, 2> position{};
    std::uint32_t intersectionIndex = 0xffffffffu;
    bool boundary = false;
};

struct SceneTrafficLaneSpline {
    std::uint32_t fromNode = 0xffffffffu;
    std::uint32_t toNode = 0xffffffffu;
    std::uint32_t roadType = 1;
    bool turn = false;
    std::vector<std::array<float, 2>> points;
};

struct SceneDocument {
    SceneTerrain terrain;
    SceneWater water;
    SceneEnvironment environment;
    std::array<float, 3> cameraPosition{};
    float cameraYaw = 0.0f;
    float cameraPitch = 0.0f;
    std::vector<SceneEntity> entities;
    std::vector<SceneRoadSpline> roads;
    std::vector<SceneCityLot> cityLots;
    std::vector<std::array<float, 2>> cityBoundary;
    bool cityBoundaryClosed = false;
    float cityGridSpacing = 100.0f;
    float cityGridAngle = 0.0f;
    float cityLineJitter = 1.0f;
    float citySidewalkWidth = 2.0f;
    float cityShoulderWidth = 5.0f;
    std::uint32_t cityAvenueEvery = 4;
    std::uint32_t cityLotsPerBlockSide = 3;
    std::uint32_t cityGridSeed = 1337;
    std::uint32_t cityDistrictType = 1;
    std::vector<SceneBuilding> buildings;
    std::vector<std::string> assetArchives;
    std::vector<SceneTrafficLaneNode> trafficLaneNodes;
    std::vector<SceneTrafficLaneSpline> trafficLaneSplines;
};

enum class AssetEntryType : std::uint32_t {
    RawFile = 0,
    MeshVertexIndexData = 1,
    RawTexture = 2
};

struct AssetPackageEntry {
    std::string name;
    AssetEntryType type = AssetEntryType::RawFile;
    std::vector<std::uint8_t> data;
};

struct MeshAssetBuffers {
    std::uint32_t vertexStride = 0;
    std::uint32_t indexStride = 0;
    std::vector<std::uint8_t> vertices;
    std::vector<std::uint8_t> indices;
};

struct TextureAssetBuffer {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t bytesPerPixel = 0;
    std::uint32_t pixelFormat = 0;
    std::uint32_t rowPitch = 0;
    std::vector<std::uint8_t> pixels;
};

bool SaveScene(const SceneDocument& scene, const std::filesystem::path& path,
               std::string& error);
bool LoadScene(SceneDocument& scene, const std::filesystem::path& path,
               std::string& error);
bool EncodeMeshAsset(const MeshAssetBuffers& mesh,
                     std::vector<std::uint8_t>& payload, std::string& error);
bool DecodeMeshAsset(const std::vector<std::uint8_t>& payload,
                     MeshAssetBuffers& mesh, std::string& error);
bool EncodeTextureAsset(const TextureAssetBuffer& texture,
                        std::vector<std::uint8_t>& payload, std::string& error);
bool DecodeTextureAsset(const std::vector<std::uint8_t>& payload,
                        TextureAssetBuffer& texture, std::string& error);
bool SaveAssetPackage(const std::vector<AssetPackageEntry>& entries,
                      const std::filesystem::path& path, std::string& error);
bool LoadAssetPackage(std::vector<AssetPackageEntry>& entries,
                      const std::filesystem::path& path, std::string& error);

} // namespace ag3d::core

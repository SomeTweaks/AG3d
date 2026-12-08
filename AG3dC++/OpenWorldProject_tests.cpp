#include "OpenWorldProject.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace {

void RequireImpl(bool condition, const char* expression, int line)
{
    if (!condition) {
        throw std::runtime_error(
            "Open-world project test failed at line " + std::to_string(line) +
            ": " + expression);
    }
}

}

#define Require(condition) RequireImpl((condition), #condition, __LINE__)

int main()
{
    namespace fs = std::filesystem;
    const fs::path testPath = fs::temp_directory_path() /
        ("ag3d_project_test_" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
         ".agworld");

    OpenWorldProjectData original;
    original.hasTerrain = true;
    original.terrainGridCells = 256;
    original.terrainCellSize = 8.0f;
    original.camera.position = Vec3(12.5f, 90.0f, -44.0f);
    original.camera.yaw = 0.75f;
    original.camera.pitch = -0.3f;
    original.camera.moveSpeed = 140.0f;
    original.camera.lookSensitivity = 0.003f;
    original.modelPath = "Assets/large world/props.obj";
    original.placedModels.push_back({
        "Assets/large world/tree.obj", Vec3(12.0f, 4.0f, -8.0f)
    });
    original.placedModels[0].yawDegrees = 37.5f;
    original.placedModels[0].uniformScale = 1.75f;
    original.placedModels[0].visible = false;
    original.placedModels[0].useLPPE = false;
    original.placedModels[0].textureTiling = 3.25f;
    original.placedModels[0].texturePath = "Assets/large world/brick.png";
    original.foliageInstances.push_back(Vec3(6.0f, 3.0f, 9.0f));
    original.waterSources.push_back({
        Vec3(4.0f, 12.0f, 7.0f), Vec3(2.0f, 3.0f, 2.0f), 0.0f
    });
    original.terrainTexturePath = "Assets/terrain/grass.png";
    original.terrainPaintTexturePath = "Assets/terrain/rock.png";
    original.terrainTextureTiling = 9.0f;

    std::string error;
    Require(SaveOpenWorldProject(testPath.string(), original, error));

    OpenWorldProjectData loaded;
    if (!LoadOpenWorldProject(testPath.string(), loaded, error)) {
        throw std::runtime_error(error);
    }
    Require(loaded.terrainGridCells == original.terrainGridCells);
    Require(loaded.hasTerrain == original.hasTerrain);
    Require(loaded.terrainCellSize == original.terrainCellSize);
    Require(loaded.camera.position.x == original.camera.position.x);
    Require(loaded.camera.position.y == original.camera.position.y);
    Require(loaded.camera.position.z == original.camera.position.z);
    Require(loaded.camera.yaw == original.camera.yaw);
    Require(loaded.camera.pitch == original.camera.pitch);
    Require(loaded.camera.moveSpeed == original.camera.moveSpeed);
    Require(loaded.camera.lookSensitivity == original.camera.lookSensitivity);
    Require(loaded.modelPath == original.modelPath);
    Require(loaded.placedModels.size() == 1);
    Require(loaded.placedModels[0].path == original.placedModels[0].path);
    Require(loaded.placedModels[0].position.x == original.placedModels[0].position.x);
    Require(loaded.placedModels[0].position.y == original.placedModels[0].position.y);
    Require(loaded.placedModels[0].position.z == original.placedModels[0].position.z);
    Require(loaded.placedModels[0].yawDegrees == original.placedModels[0].yawDegrees);
    Require(loaded.placedModels[0].uniformScale == original.placedModels[0].uniformScale);
    Require(loaded.placedModels[0].visible == original.placedModels[0].visible);
    Require(loaded.placedModels[0].useLPPE == original.placedModels[0].useLPPE);
    Require(loaded.placedModels[0].textureTiling == original.placedModels[0].textureTiling);
    Require(loaded.placedModels[0].texturePath == original.placedModels[0].texturePath);
    Require(loaded.terrainTexturePath == original.terrainTexturePath);
    Require(loaded.terrainPaintTexturePath == original.terrainPaintTexturePath);
    Require(loaded.terrainTextureTiling == original.terrainTextureTiling);
    Require(loaded.foliageInstances.size() == 1);
    Require(loaded.foliageInstances[0].x == original.foliageInstances[0].x);
    Require(loaded.foliageInstances[0].y == original.foliageInstances[0].y);
    Require(loaded.foliageInstances[0].z == original.foliageInstances[0].z);
    Require(loaded.waterSources.size() == 1);
    Require(loaded.waterSources[0].position.y == original.waterSources[0].position.y);
    Require(loaded.waterSources[0].size.y == original.waterSources[0].size.y);

    OpenWorldProjectData editedTerrain;
    editedTerrain.hasTerrain = true;
    editedTerrain.terrainGridCells = 1;
    editedTerrain.terrainVertices = {
        {-2.0f, Vec4{0.1f, 0.2f, 0.3f, 1.0f}},
        {0.0f, Vec4{1.0f, 1.0f, 1.0f, 1.0f}},
        {3.5f, Vec4{0.4f, 0.5f, 0.6f, 1.0f}},
        {1.0f, Vec4{0.7f, 0.8f, 0.9f, 1.0f}}
    };
    Require(SaveOpenWorldProject(testPath.string(), editedTerrain, error));
    Require(LoadOpenWorldProject(testPath.string(), loaded, error));
    Require(loaded.terrainVertices.size() == 4);
    Require(loaded.terrainVertices[0].height == -2.0f);
    Require(loaded.terrainVertices[0].color.z == 0.3f);

    OpenWorldProjectData blankWorld;
    Require(!blankWorld.hasTerrain);
    Require(SaveOpenWorldProject(testPath.string(), blankWorld, error));
    Require(LoadOpenWorldProject(testPath.string(), loaded, error));
    Require(!loaded.hasTerrain);

    {
        std::ofstream malformed(testPath, std::ios::trunc);
        malformed << "AG3D_WORLD 99\n";
    }
    const uint32_t preservedGridSize = loaded.terrainGridCells;
    Require(!LoadOpenWorldProject(testPath.string(), loaded, error));
    Require(!error.empty());
    Require(loaded.terrainGridCells == preservedGridSize);

    {
        std::ofstream legacy(testPath, std::ios::trunc);
        legacy << "AG3D_WORLD 1\n"
               << "terrain 64 16\n"
               << "camera_position 0 90 -210\n"
               << "camera_rotation 0 -0.22\n"
               << "camera_controls 90 0.0025\n"
               << "model \"\"\n";
    }
    Require(LoadOpenWorldProject(testPath.string(), loaded, error));
    Require(loaded.hasTerrain);

    {
        std::ofstream legacy(testPath, std::ios::trunc);
        legacy << "AG3D_WORLD 3\n"
               << "terrain_enabled 1\n"
               << "terrain 64 16\n"
               << "camera_position 0 90 -210\n"
               << "camera_rotation 0 -0.22\n"
               << "camera_controls 90 0.0025\n"
               << "model \"\"\n"
               << "placed_models 1\n"
               << "placed_model \"legacy.obj\" 1 2 3\n";
    }
    Require(LoadOpenWorldProject(testPath.string(), loaded, error));
    Require(loaded.placedModels.size() == 1);
    Require(loaded.placedModels[0].yawDegrees == 0.0f);
    Require(loaded.placedModels[0].uniformScale == 1.0f);

    {
        std::ofstream legacy(testPath, std::ios::trunc);
        legacy << "AG3D_WORLD 7\n"
               << "terrain_enabled 1\n"
               << "terrain 64 16\n"
               << "camera_position 0 90 -210\n"
               << "camera_rotation 0 -0.22\n"
               << "camera_controls 90 0.0025\n"
               << "model \"\"\n"
               << "placed_models 1\n"
               << "placed_model \"legacy.obj\" 1 2 3 35 1.5\n"
               << "foliage_instances 0\n"
               << "water_sources 0\n"
               << "terrain_vertices 0\n";
    }
    Require(LoadOpenWorldProject(testPath.string(), loaded, error));
    Require(loaded.placedModels.size() == 1);
    Require(loaded.placedModels[0].yawDegrees == 35.0f);
    Require(loaded.placedModels[0].uniformScale == 1.5f);
    Require(loaded.placedModels[0].visible);
    Require(loaded.placedModels[0].useLPPE);

    OpenWorldProjectData invalid = original;
    invalid.terrainGridCells = 0;
    Require(!SaveOpenWorldProject(testPath.string(), invalid, error));
    Require(!error.empty());

    invalid = original;
    invalid.placedModels[0].position.x =
        std::numeric_limits<float>::infinity();
    Require(!SaveOpenWorldProject(testPath.string(), invalid, error));
    Require(!error.empty());

    invalid = original;
    invalid.placedModels[0].uniformScale = 0.0f;
    Require(!SaveOpenWorldProject(testPath.string(), invalid, error));
    Require(!error.empty());

    invalid = original;
    invalid.foliageInstances.resize(10001);
    Require(!SaveOpenWorldProject(testPath.string(), invalid, error));
    Require(!error.empty());

    fs::remove(testPath);
}

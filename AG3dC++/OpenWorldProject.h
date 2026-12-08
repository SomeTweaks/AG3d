#pragma once

#include "OpenWorldScene.h"
#include "WaterSimulation.h"

#include <cstdint>
#include <string>
#include <vector>

struct OpenWorldPlacedModel {
    std::string path;
    Vec3 position;
    float yawDegrees = 0.0f;
    float uniformScale = 1.0f;
    float textureTiling = 1.0f;
    bool visible = true;
    bool useLPPE = true;
    std::string texturePath;
};

struct OpenWorldTerrainVertex {
    float height = 0.0f;
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
};

struct OpenWorldProjectData {
    bool hasTerrain = false;
    uint32_t terrainGridCells = 128;
    float terrainCellSize = 16.0f;
    EditorCamera camera;
    std::string modelPath;
    std::vector<OpenWorldPlacedModel> placedModels;
    std::vector<Vec3> foliageInstances;
    std::vector<WaterSource> waterSources;
    std::vector<OpenWorldTerrainVertex> terrainVertices;
    std::string terrainTexturePath;
    std::string terrainPaintTexturePath;
    float terrainTextureTiling = 4.0f;
};

bool SaveOpenWorldProject(const std::string& path,
                          const OpenWorldProjectData& project,
                          std::string& error);
bool LoadOpenWorldProject(const std::string& path,
                          OpenWorldProjectData& project,
                          std::string& error);

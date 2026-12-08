#include "OpenWorldProject.h"

#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <utility>

namespace {

bool IsValid(const OpenWorldProjectData& project)
{
    const EditorCamera& camera = project.camera;
    return project.terrainGridCells > 0 &&
           project.terrainGridCells <= 1024 &&
           std::isfinite(project.terrainCellSize) &&
           project.terrainCellSize > 0.0f &&
           std::isfinite(camera.position.x) &&
           std::isfinite(camera.position.y) &&
           std::isfinite(camera.position.z) &&
           std::isfinite(camera.yaw) &&
           std::isfinite(camera.pitch) &&
           camera.pitch >= -1.5f &&
           camera.pitch <= 1.5f &&
           std::isfinite(camera.moveSpeed) &&
           camera.moveSpeed > 0.0f &&
           std::isfinite(camera.lookSensitivity) &&
           camera.lookSensitivity > 0.0f;
}

}

bool SaveOpenWorldProject(const std::string& path,
                          const OpenWorldProjectData& project,
                          std::string& error)
{
    if (!IsValid(project) || project.placedModels.size() > 100000 ||
        project.foliageInstances.size() > 10000 ||
        project.waterSources.size() > 4096 ||
        project.terrainVertices.size() > 1025ULL * 1025ULL ||
        (!project.terrainVertices.empty() &&
         (!project.hasTerrain ||
          project.terrainVertices.size() !=
              static_cast<size_t>(project.terrainGridCells + 1) *
              (project.terrainGridCells + 1)))) {
        error = "World settings contain invalid values";
        return false;
    }
    for (const OpenWorldPlacedModel& placedModel : project.placedModels) {
        if (placedModel.path.empty() ||
            !std::isfinite(placedModel.position.x) ||
            !std::isfinite(placedModel.position.y) ||
            !std::isfinite(placedModel.position.z) ||
            !std::isfinite(placedModel.yawDegrees) ||
            !std::isfinite(placedModel.uniformScale) ||
            placedModel.uniformScale < 0.01f ||
            placedModel.uniformScale > 100.0f ||
            !std::isfinite(placedModel.textureTiling) ||
            placedModel.textureTiling < 0.01f ||
            placedModel.textureTiling > 128.0f) {
            error = "Placed model contains invalid data";
            return false;
        }
    }
    for (const Vec3& position : project.foliageInstances) {
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            error = "Foliage instance contains invalid data";
            return false;
        }
    }
    for (const WaterSource& source : project.waterSources) {
        if (!std::isfinite(source.position.x) ||
            !std::isfinite(source.position.y) ||
            !std::isfinite(source.position.z) ||
            !std::isfinite(source.size.x) || !std::isfinite(source.size.y) ||
            !std::isfinite(source.size.z) || source.size.x <= 0.0f ||
            source.size.y <= 0.0f || source.size.z <= 0.0f) {
            error = "Water source contains invalid data";
            return false;
        }
    }
    for (const OpenWorldTerrainVertex& vertex : project.terrainVertices) {
        if (!std::isfinite(vertex.height) ||
            !std::isfinite(vertex.color.x) ||
            !std::isfinite(vertex.color.y) ||
            !std::isfinite(vertex.color.z) ||
            !std::isfinite(vertex.color.w)) {
            error = "Terrain contains invalid vertex data";
            return false;
        }
    }
    if (!std::isfinite(project.terrainTextureTiling) ||
        project.terrainTextureTiling < 0.01f ||
        project.terrainTextureTiling > 128.0f) {
        error = "Terrain texture tiling must be between 0.01 and 128";
        return false;
    }

    std::ofstream file(path, std::ios::out | std::ios::trunc);
    if (!file) {
        error = "Could not open project file for writing: " + path;
        return false;
    }

    const EditorCamera& camera = project.camera;
    file << "AG3D_WORLD 8\n"
         << "terrain_enabled " << (project.hasTerrain ? 1 : 0) << '\n'
         << "terrain " << project.terrainGridCells << ' '
         << std::setprecision(std::numeric_limits<float>::max_digits10)
         << project.terrainCellSize << '\n'
         << "camera_position " << camera.position.x << ' '
         << camera.position.y << ' ' << camera.position.z << '\n'
         << "camera_rotation " << camera.yaw << ' ' << camera.pitch << '\n'
         << "camera_controls " << camera.moveSpeed << ' '
         << camera.lookSensitivity << '\n'
         << "model " << std::quoted(project.modelPath) << '\n'
         << "placed_models " << project.placedModels.size() << '\n';
    for (const OpenWorldPlacedModel& placedModel : project.placedModels) {
        file << "placed_model " << std::quoted(placedModel.path) << ' '
             << placedModel.position.x << ' ' << placedModel.position.y << ' '
             << placedModel.position.z << ' ' << placedModel.yawDegrees << ' '
             << placedModel.uniformScale << ' ' << (placedModel.visible ? 1 : 0)
             << ' ' << (placedModel.useLPPE ? 1 : 0) << ' '
             << placedModel.textureTiling << ' '
             << std::quoted(placedModel.texturePath) << '\n';
    }
    file << "foliage_instances " << project.foliageInstances.size() << '\n';
    for (const Vec3& position : project.foliageInstances) {
        file << "foliage " << position.x << ' ' << position.y << ' '
             << position.z << '\n';
    }
    file << "water_sources " << project.waterSources.size() << '\n';
    for (const WaterSource& source : project.waterSources) {
        file << "water_source " << source.position.x << ' '
             << source.position.y << ' ' << source.position.z << ' '
             << source.size.x << ' ' << source.size.y << ' '
             << source.size.z << '\n';
    }
    file << "terrain_vertices " << project.terrainVertices.size() << '\n';
    for (const OpenWorldTerrainVertex& vertex : project.terrainVertices) {
        file << "terrain_vertex " << vertex.height << ' '
             << vertex.color.x << ' ' << vertex.color.y << ' '
             << vertex.color.z << ' ' << vertex.color.w << '\n';
    }
    file << "terrain_material " << std::quoted(project.terrainTexturePath) << ' '
         << std::quoted(project.terrainPaintTexturePath) << ' '
         << project.terrainTextureTiling << '\n';

    file.flush();
    if (!file) {
        error = "Failed while writing project file: " + path;
        return false;
    }
    error.clear();
    return true;
}

bool LoadOpenWorldProject(const std::string& path,
                          OpenWorldProjectData& project,
                          std::string& error)
{
    std::ifstream file(path);
    if (!file) {
        error = "Could not open project file: " + path;
        return false;
    }

    OpenWorldProjectData loaded;
    std::string magic;
    uint32_t version = 0;
    if (!(file >> magic >> version) || magic != "AG3D_WORLD" ||
        (version < 1 || version > 8)) {
        error = "Unsupported or invalid AG3D world file";
        return false;
    }

    std::string field;
    if (version >= 2) {
        int terrainEnabled = 0;
        if (!(file >> field >> terrainEnabled) || field != "terrain_enabled" ||
            (terrainEnabled != 0 && terrainEnabled != 1)) {
            error = "Project file has invalid landscape state";
            return false;
        }
        loaded.hasTerrain = terrainEnabled != 0;
    } else {
        loaded.hasTerrain = true;
    }

    if (!(file >> field >> loaded.terrainGridCells >> loaded.terrainCellSize) ||
        field != "terrain" ||
        !(file >> field >> loaded.camera.position.x >> loaded.camera.position.y >>
          loaded.camera.position.z) ||
        field != "camera_position" ||
        !(file >> field >> loaded.camera.yaw >> loaded.camera.pitch) ||
        field != "camera_rotation" ||
        !(file >> field >> loaded.camera.moveSpeed >> loaded.camera.lookSensitivity) ||
        field != "camera_controls" ||
        !(file >> field >> std::quoted(loaded.modelPath)) ||
        field != "model") {
        error = "Project file is incomplete or malformed";
        return false;
    }

    if (!IsValid(loaded)) {
        error = "Project file contains invalid world or camera settings";
        return false;
    }

    if (version >= 3) {
        size_t placedModelCount = 0;
        if (!(file >> field >> placedModelCount) || field != "placed_models" ||
            placedModelCount > 100000) {
            error = "Project file has an invalid placed-model count";
            return false;
        }
        loaded.placedModels.reserve(placedModelCount);
        for (size_t i = 0; i < placedModelCount; ++i) {
            OpenWorldPlacedModel placedModel;
            if (!(file >> field >> std::quoted(placedModel.path) >>
                  placedModel.position.x >> placedModel.position.y >>
                  placedModel.position.z) ||
                field != "placed_model" || placedModel.path.empty() ||
                !std::isfinite(placedModel.position.x) ||
                !std::isfinite(placedModel.position.y) ||
                !std::isfinite(placedModel.position.z)) {
                error = "Project file contains an invalid placed model";
                return false;
            }
            if (version >= 7 &&
                (!(file >> placedModel.yawDegrees >> placedModel.uniformScale) ||
                 !std::isfinite(placedModel.yawDegrees) ||
                 !std::isfinite(placedModel.uniformScale) ||
                 placedModel.uniformScale < 0.01f ||
                 placedModel.uniformScale > 100.0f)) {
                error = "Project file contains an invalid placed-model transform";
                return false;
            }
            if (version >= 8) {
                int visible = 1;
                int useLPPE = 1;
                if (!(file >> visible >> useLPPE >> placedModel.textureTiling >>
                      std::quoted(placedModel.texturePath)) ||
                    (visible != 0 && visible != 1) ||
                    (useLPPE != 0 && useLPPE != 1) ||
                    !std::isfinite(placedModel.textureTiling) ||
                    placedModel.textureTiling < 0.01f ||
                    placedModel.textureTiling > 128.0f) {
                    error = "Project file contains invalid model render settings";
                    return false;
                }
                placedModel.visible = visible != 0;
                placedModel.useLPPE = useLPPE != 0;
            }
            loaded.placedModels.push_back(std::move(placedModel));
        }
    }
    if (version >= 4) {
        size_t foliageCount = 0;
        if (!(file >> field >> foliageCount) || field != "foliage_instances" ||
            foliageCount > 10000) {
            error = "Project file has an invalid foliage-instance count";
            return false;
        }
        loaded.foliageInstances.reserve(foliageCount);
        for (size_t i = 0; i < foliageCount; ++i) {
            Vec3 position;
            if (!(file >> field >> position.x >> position.y >> position.z) ||
                field != "foliage" || !std::isfinite(position.x) ||
                !std::isfinite(position.y) || !std::isfinite(position.z)) {
                error = "Project file contains an invalid foliage instance";
                return false;
            }
            loaded.foliageInstances.push_back(position);
        }
    }
    if (version >= 5) {
        size_t sourceCount = 0;
        if (!(file >> field >> sourceCount) || field != "water_sources" ||
            sourceCount > 4096) {
            error = "Project file has an invalid water-source count";
            return false;
        }
        loaded.waterSources.reserve(sourceCount);
        for (size_t i = 0; i < sourceCount; ++i) {
            WaterSource source;
            if (!(file >> field >> source.position.x >> source.position.y >>
                  source.position.z >> source.size.x >> source.size.y >>
                  source.size.z) ||
                field != "water_source" ||
                !std::isfinite(source.position.x) ||
                !std::isfinite(source.position.y) ||
                !std::isfinite(source.position.z) ||
                !std::isfinite(source.size.x) ||
                !std::isfinite(source.size.y) ||
                !std::isfinite(source.size.z) ||
                source.size.x <= 0.0f || source.size.y <= 0.0f ||
                source.size.z <= 0.0f) {
                error = "Project file contains an invalid water source";
                return false;
            }
            loaded.waterSources.push_back(source);
        }
    }
    if (version >= 6) {
        size_t terrainVertexCount = 0;
        if (!(file >> field >> terrainVertexCount) ||
            field != "terrain_vertices" ||
            terrainVertexCount > 1025ULL * 1025ULL ||
            (!loaded.hasTerrain && terrainVertexCount != 0) ||
            (terrainVertexCount != 0 &&
             terrainVertexCount !=
                 static_cast<size_t>(loaded.terrainGridCells + 1) *
                 (loaded.terrainGridCells + 1))) {
            error = "Project file has invalid terrain vertex data";
            return false;
        }
        loaded.terrainVertices.reserve(terrainVertexCount);
        for (size_t i = 0; i < terrainVertexCount; ++i) {
            OpenWorldTerrainVertex vertex;
            if (!(file >> field >> vertex.height >> vertex.color.x >>
                  vertex.color.y >> vertex.color.z >> vertex.color.w) ||
                field != "terrain_vertex" || !std::isfinite(vertex.height) ||
                !std::isfinite(vertex.color.x) ||
                !std::isfinite(vertex.color.y) ||
                !std::isfinite(vertex.color.z) ||
                !std::isfinite(vertex.color.w)) {
                error = "Project file contains invalid terrain vertex data";
                return false;
            }
            loaded.terrainVertices.push_back(vertex);
        }
    }
    if (version >= 8) {
        if (!(file >> field >> std::quoted(loaded.terrainTexturePath) >>
              std::quoted(loaded.terrainPaintTexturePath) >>
              loaded.terrainTextureTiling) ||
            field != "terrain_material" ||
            !std::isfinite(loaded.terrainTextureTiling) ||
            loaded.terrainTextureTiling < 0.01f ||
            loaded.terrainTextureTiling > 128.0f) {
            error = "Project file contains invalid terrain material settings";
            return false;
        }
    }

    file >> std::ws;
    if (!file.eof()) {
        error = "Project file contains unexpected trailing data";
        return false;
    }
    project = std::move(loaded);
    error.clear();
    return true;
}

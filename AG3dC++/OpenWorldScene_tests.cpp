#include "OpenWorldScene.h"
#include "LPPE.h"

#include <cassert>
#include <cmath>
#include <stdexcept>

int main()
{
    const SubMesh terrain = BuildProceduralOpenWorldTerrain(4, 10.0f);
    assert(terrain.name == "Procedural Landscape");
    assert(terrain.cpuVertices.size() == 25);
    assert(terrain.cpuIndices.size() == 96);
    assert(terrain.vertexCount == terrain.cpuVertices.size());
    assert(terrain.indexCount == terrain.cpuIndices.size());
    for (const VertexLayout& vertex : terrain.cpuVertices) {
        assert(vertex.color.w == 0.0f);
    }

    for (const VertexLayout& vertex : terrain.cpuVertices) {
        assert(std::isfinite(vertex.position.x));
        assert(std::isfinite(vertex.position.y));
        assert(std::isfinite(vertex.position.z));
        const float normalLength = vertex.normal.length();
        assert(std::abs(normalLength - 1.0f) < 1.0e-4f);
    }

    for (uint32_t index : terrain.cpuIndices) {
        assert(index < terrain.cpuVertices.size());
    }

    SubMesh sculptTerrain = BuildProceduralOpenWorldTerrain(16, 8.0f);
    const float originalCenterHeight = sculptTerrain.cpuVertices[8 * 17 + 8].position.y;
    assert(SculptProceduralOpenWorldTerrain(
        sculptTerrain, 0.0f, 0.0f, 20.0f, 4.0f, false));
    assert(sculptTerrain.cpuVertices[8 * 17 + 8].position.y >
           originalCenterHeight + 3.9f);
    assert(!SculptProceduralOpenWorldTerrain(
        sculptTerrain, 500.0f, 500.0f, 20.0f, 4.0f, false));
    assert(SculptProceduralOpenWorldTerrain(
        sculptTerrain, 0.0f, 0.0f, 20.0f, 2.0f, true));
    const Vec4 paintColor{0.8f, 0.12f, 0.08f, 1.0f};
    assert(PaintProceduralOpenWorldTerrain(
        sculptTerrain, 0.0f, 0.0f, 20.0f, paintColor, 0.75f));
    assert(sculptTerrain.cpuVertices[8 * 17 + 8].color.x > 0.79f);
    assert(sculptTerrain.cpuVertices[0].color.x == 1.0f);
    assert(PaintProceduralOpenWorldTerrainTexture(
        sculptTerrain, 0.0f, 0.0f, 20.0f, 0.5f));
    assert(sculptTerrain.cpuVertices[8 * 17 + 8].color.w > 0.49f);
    assert(sculptTerrain.cpuVertices[0].color.w == 0.0f);
    assert(FillProceduralOpenWorldTerrainTexture(sculptTerrain, 1.0f));
    assert(sculptTerrain.cpuVertices[0].color.w == 1.0f);
    sculptTerrain.cpuVertices[8 * 17 + 8].position.y += 3.0f;
    assert(RecalculateProceduralOpenWorldTerrainNormals(sculptTerrain));
    for (const VertexLayout& vertex : sculptTerrain.cpuVertices) {
        assert(std::abs(vertex.normal.length() - 1.0f) < 1.0e-4f);
    }

    bool rejectedInvalidGrid = false;
    try {
        BuildProceduralOpenWorldTerrain(0, 10.0f);
    } catch (const std::invalid_argument&) {
        rejectedInvalidGrid = true;
    }
    assert(rejectedInvalidGrid);

    ModelHierarchy source;
    source.name = terrain.name;
    source.subMeshes.push_back(BuildProceduralOpenWorldTerrain(32, 16.0f));
    LPPEBuildSettings lppeSettings;
    lppeSettings.targetTrianglesPerCluster = 64;
    lppeSettings.maxLODLevels = 6;
    lppeSettings.baseVoxelFraction = 0.015f;
    lppeSettings.maxVoxelFraction = 0.2f;
    const std::shared_ptr<LPPEMesh> lppe =
        LPPEBuilder::BuildFromModelHierarchy(source, lppeSettings);
    assert(lppe->levels.size() > 1);
    assert(lppe->levels.front().indexCount == source.subMeshes.front().indexCount);
    assert(lppe->levels.back().indexCount < lppe->levels.front().indexCount);
}

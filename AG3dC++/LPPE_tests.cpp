#include "LPPE.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace {

void Require(bool condition)
{
    if (!condition) {
        std::abort();
    }
}

ModelHierarchy MakeGrid(uint32_t side)
{
    ModelHierarchy hierarchy;
    hierarchy.name = "LPPE grid test";
    SubMesh subMesh;
    for (uint32_t z = 0; z <= side; ++z) {
        for (uint32_t x = 0; x <= side; ++x) {
            VertexLayout vertex{};
            vertex.position = Vec3(
                static_cast<float>(x) / side,
                0.02f * std::sin(static_cast<float>(x + z)),
                static_cast<float>(z) / side);
            vertex.normal = Vec3(0.0f, 1.0f, 0.0f);
            vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
            vertex.texCoord = Vec2{
                static_cast<float>(x) / side,
                static_cast<float>(z) / side
            };
            subMesh.cpuVertices.push_back(vertex);
        }
    }

    const uint32_t row = side + 1;
    for (uint32_t z = 0; z < side; ++z) {
        for (uint32_t x = 0; x < side; ++x) {
            const uint32_t a = z * row + x;
            const uint32_t b = a + 1;
            const uint32_t c = a + row;
            const uint32_t d = c + 1;
            subMesh.cpuIndices.insert(subMesh.cpuIndices.end(), {a, c, b, b, c, d});
        }
    }
    hierarchy.subMeshes.push_back(std::move(subMesh));
    return hierarchy;
}

SubMesh MakeMillionTriangleGrid()
{
    constexpr uint32_t width = 1000;
    constexpr uint32_t height = 500;
    SubMesh subMesh;
    subMesh.name = "million triangle stress grid";
    subMesh.cpuVertices.reserve(static_cast<size_t>(width + 1) * (height + 1));
    for (uint32_t z = 0; z <= height; ++z) {
        for (uint32_t x = 0; x <= width; ++x) {
            VertexLayout vertex{};
            vertex.position = Vec3(
                static_cast<float>(x) / width, 0.0f,
                static_cast<float>(z) / height);
            vertex.normal = Vec3(0.0f, 1.0f, 0.0f);
            vertex.tangent = Vec3(1.0f, 0.0f, 0.0f);
            vertex.texCoord = Vec2{
                static_cast<float>(x) / width,
                static_cast<float>(z) / height
            };
            subMesh.cpuVertices.push_back(vertex);
        }
    }

    subMesh.cpuIndices.reserve(static_cast<size_t>(width) * height * 6);
    const uint32_t row = width + 1;
    for (uint32_t z = 0; z < height; ++z) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t a = z * row + x;
            const uint32_t b = a + 1;
            const uint32_t c = a + row;
            const uint32_t d = c + 1;
            subMesh.cpuIndices.insert(subMesh.cpuIndices.end(), {a, c, b, b, c, d});
        }
    }
    return subMesh;
}

}

int main()
{
    assert(!ShouldBuildLPPE(0));
    assert(!ShouldBuildLPPE(499));
    assert(ShouldBuildLPPE(500));

    LPPEBuildSettings settings;
    settings.targetTrianglesPerCluster = 64;
    settings.maxLODLevels = 8;
    settings.baseVoxelFraction = 0.03f;
    settings.maxVoxelFraction = 0.25f;
    auto mesh = LPPEBuilder::BuildFromModelHierarchy(MakeGrid(64), settings);

    assert(mesh);
    ModelHierarchy subMeshSource = MakeGrid(64);
    auto singleMesh = LPPEBuilder::BuildFromSubMesh(
        subMeshSource.subMeshes.front(), "single mesh test", settings);
    assert(singleMesh);
    assert(singleMesh->levels.size() == mesh->levels.size());
    assert(singleMesh->levels.front().indexCount == mesh->levels.front().indexCount);
    assert(!subMeshSource.subMeshes.front().cpuVertices.empty());
    assert(mesh->levels.size() > 1);
    assert(mesh->levels.front().indexCount == 64u * 64u * 6u);
    assert(mesh->levels.back().indexCount < mesh->levels.front().indexCount);
    assert(mesh->bounds.max.x > mesh->bounds.min.x);
    assert(mesh->clusters.size() > 0);

    float largestClusterXSpan = 0.0f;
    float largestClusterZSpan = 0.0f;
    for (const LPPECluster& cluster : mesh->clusters) {
        assert(cluster.indexCount % 3 == 0);
        assert(cluster.indexCount <= settings.targetTrianglesPerCluster * 3);
        assert(cluster.vertexOffset + cluster.vertexCount <= mesh->vertices.size());
        assert(cluster.indexOffset + cluster.indexCount <= mesh->indices.size());
        for (uint32_t i = cluster.indexOffset; i < cluster.indexOffset + cluster.indexCount; ++i) {
            assert(mesh->indices[i] >= cluster.vertexOffset);
            assert(mesh->indices[i] < cluster.vertexOffset + cluster.vertexCount);
        }
        if (cluster.lodLevel == 0) {
            largestClusterXSpan = std::max(
                largestClusterXSpan, cluster.bounds.max.x - cluster.bounds.min.x);
            largestClusterZSpan = std::max(
                largestClusterZSpan, cluster.bounds.max.z - cluster.bounds.min.z);
        }
    }
    assert(largestClusterXSpan < 16.0f);
    assert(largestClusterZSpan < 16.0f);
    assert(mesh->levels.front().vertexCount < mesh->levels.front().indexCount);

    const uint32_t nearLevel = mesh->SelectLevel(1.0f, 1.04719755f, 1080.0f, 1.0f);
    const uint32_t farLevel = mesh->SelectLevel(100000.0f, 1.04719755f, 1080.0f, 1.0f);
    assert(nearLevel < farLevel);
    assert(farLevel == mesh->levels.size() - 1);

    bool rejectedInvalidInput = false;
    try {
        mesh->SelectLevel(0.0f, 1.0f, 1080.0f, 1.0f);
    } catch (const std::invalid_argument&) {
        rejectedInvalidInput = true;
    }
    assert(rejectedInvalidInput);

    bool rejectedMissingDevice = false;
    try {
        LPPEGpuMesh::Upload(nullptr, *mesh);
    } catch (const std::invalid_argument&) {
        rejectedMissingDevice = true;
    }
    assert(rejectedMissingDevice);

    ModelHierarchy invalidHierarchy = MakeGrid(1);
    invalidHierarchy.subMeshes.front().cpuIndices.front() = UINT32_MAX;
    bool rejectedInvalidIndex = false;
    try {
        LPPEBuilder::BuildFromModelHierarchy(invalidHierarchy, settings);
    } catch (const std::out_of_range&) {
        rejectedInvalidIndex = true;
    }
    assert(rejectedInvalidIndex);

    ModelHierarchy millionTriangleHierarchy;
    millionTriangleHierarchy.name = "million triangle test";
    millionTriangleHierarchy.subMeshes.push_back(MakeMillionTriangleGrid());
    const size_t sourceIndexCount =
        millionTriangleHierarchy.subMeshes.front().cpuIndices.size();
    Require(sourceIndexCount / 3 == 1000000);
    const std::shared_ptr<LPPEMesh> largeMesh =
        LPPEBuilder::BuildFromModelHierarchy(millionTriangleHierarchy);
    // v22 fix: the empty placeholder levels[0] was removed from LPPE.cpp, so a
    // large mesh now has exactly one (coarse) level which is also the front.
    Require(largeMesh->levels.size() == 1);
    Require(largeMesh->levels.front().indexCount > 0);
    Require(largeMesh->levels.back().indexCount > 0);
    Require(largeMesh->levels.back().indexCount / 3 <= 200000);
    Require(largeMesh->levels.back().indexCount / 3 > 10000);
    Require(millionTriangleHierarchy.subMeshes.front().cpuIndices.size() ==
            sourceIndexCount);
    Require(largeMesh->SelectLevel(1.0f, 1.04719755f, 1080.0f, 1.5f) == 0);
    Require(largeMesh->SelectLevel(100000.0f, 1.04719755f, 1080.0f, 1.5f) == 0);
}

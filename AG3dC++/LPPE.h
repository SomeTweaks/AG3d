#pragma once

#include "ModelHierarchy.h"
#include <functional>
#include <memory>
#include <vector>

struct LPPEBuildSettings {
    uint32_t targetTrianglesPerCluster = 128;
    uint32_t maxLODLevels = 8;
    float lodGrowth = 2.0f;
    float baseVoxelFraction = 0.001f;
    float maxVoxelFraction = 0.04f;
};

bool ShouldBuildLPPE(uint64_t triangleCount);

struct LPPECluster {
    AABB bounds{};
    uint32_t vertexOffset = 0;
    uint32_t vertexCount = 0;
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    float maxEdgeLength = 0.0f;
    float maxGeometricError = 0.0f;
    uint32_t lodLevel = 0;
    uint16_t materialID = 0;
};

struct LPPELevel {
    uint32_t clusterStart = 0;
    uint32_t clusterCount = 0;
    uint32_t vertexStart = 0;
    uint32_t vertexCount = 0;
    uint32_t indexStart = 0;
    uint32_t indexCount = 0;
    float maxGeometricError = 0.0f;
};

struct LPPEMesh {
    std::string meshId;
    AABB bounds{};
    std::vector<VertexLayout> vertices;
    std::vector<uint32_t> indices;
    std::vector<LPPECluster> clusters;
    std::vector<LPPELevel> levels;

    uint32_t SelectLevel(float distance, float verticalFovRadians,
                         float viewportHeight, float maxErrorPixels) const;
};

class LPPEBuilder {
public:
    static std::shared_ptr<LPPEMesh> BuildFromModelHierarchy(
        const ModelHierarchy& hierarchy,
        const LPPEBuildSettings& settings = LPPEBuildSettings{});
    static std::shared_ptr<LPPEMesh> BuildFromSubMesh(
        const SubMesh& subMesh, const std::string& meshId,
        const LPPEBuildSettings& settings = LPPEBuildSettings{});
};

class LPPEGpuMesh {
public:
    static std::unique_ptr<LPPEGpuMesh> Upload(ID3D12Device* device, const LPPEMesh& mesh);

    ~LPPEGpuMesh();
    LPPEGpuMesh(const LPPEGpuMesh&) = delete;
    LPPEGpuMesh& operator=(const LPPEGpuMesh&) = delete;

    void DrawLevel(ID3D12GraphicsCommandList* commandList, uint32_t level,
                   const std::function<void(const LPPECluster&)>& beforeCluster = {}) const;
    uint32_t GetLevelCount() const { return static_cast<uint32_t>(m_levels.size()); }

private:
    LPPEGpuMesh() = default;

    ID3D12Resource* m_vertexBuffer = nullptr;
    ID3D12Resource* m_indexBuffer = nullptr;
    D3D12_VERTEX_BUFFER_VIEW m_vertexView{};
    D3D12_INDEX_BUFFER_VIEW m_indexView{};
    std::vector<LPPELevel> m_levels;
    std::vector<LPPECluster> m_clusters;
};

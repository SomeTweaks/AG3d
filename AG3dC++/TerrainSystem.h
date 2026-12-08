#pragma once
#include "WorldPartition.h"
#include "ModelHierarchy.h"
#include "Settings_fields.h"
#include <vector>
#include <string>
#include <memory>
#include <algorithm>

class TerrainSystem {
public:
    TerrainSystem(ID3D12Device* device, WorldPartition* partition);
    ~TerrainSystem();

    void Initialize();
    void Update(float dt);
    void Render(ID3D12GraphicsCommandList* cmdList, const Mat4& viewProj, Vec3 cameraPos);
    void SetHeightmap(const std::string& heightmapPath);
    void SetTexture(const std::string& texturePath);
    void SetDetailTexture(const std::string& texturePath);
    void SetSplatLayer(const std::string& layer1, const std::string& layer2, const std::string& layer3);

    // Editor functions
    void RenderEditorUI();
    void SetEditorCamera(Vec3 pos) { m_editorCameraPos = pos; }

private:
    ID3D12Device* m_device;
    WorldPartition* m_partition;
    
    // Terrain data
    std::string m_heightmapPath;
    std::string m_baseTexturePath;
    std::string m_detailTexturePath;
    std::vector<std::string> m_splatLayers;

    // GPU resources
    ID3D12Resource* m_heightmapResource = nullptr;
    ID3D12Resource* m_baseTextureResource = nullptr;
    ID3D12Resource* m_detailTextureResource = nullptr;
    ID3D12Resource* m_splatLayerResources[3] = { nullptr, nullptr, nullptr };

    // Mesh buffers
    ID3D12Resource* m_terrainMeshVB = nullptr;
    ID3D12Resource* m_terrainMeshIB = nullptr;

    // LOD levels
    std::vector<std::unique_ptr<struct TerrainLOD>> m_lodLevels;

    // Editor state
    Vec3 m_editorCameraPos{0,0,0};
};
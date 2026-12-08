#pragma once
// ...

class FoliageSystem {
public:
    FoliageSystem(WorldPartition* partition, const EngineConfig* config);
    void Initialize();
    void RenderInstanced(ID3D12GraphicsCommandList* cmdList, const Mat4& viewProj, Vec3 cameraPos);
    void PlaceFoliage(Vec3 worldPos, uint32_t typeId);
    void ClearAll();
    void RenderEditorUI();
    
private:
    WorldPartition* m_partition;
    const EngineConfig* m_config;
    
    struct FoliageInstance {
        Vec3 position;
        Vec3 rotation;
        float scale;
        uint32_t typeId;
    };
    
    struct FoliageType {
        std::string name;
        std::string assetPath;
        float density;
        float scaleMin, scaleMax;
        ID3D12Resource* vertexBuffer = nullptr;
        ID3D12Resource* indexBuffer = nullptr;
        uint32_t vertexCount = 0;
        uint32_t indexCount = 0;
    };
    
    std::vector<FoliageInstance> m_instances;
    std::vector<FoliageType> m_foliageTypes;
    
    Vec3 m_editorCameraPos{0,0,0};
};
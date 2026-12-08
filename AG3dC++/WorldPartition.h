#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <vector>
#include <string>
#include <unordered_map>
#include <mutex>
#include <queue>
#include <thread>
#include <atomic>
#include <shared_mutex>
#include <filesystem>
#include <memory>
#include <cstdint>
#include <cmath>
#include <condition_variable>
#include <functional>
#include "LPPE.h"

namespace fs = std::filesystem;

// =========================================================================
// WORLD PARTITION CONFIGURATION
// =========================================================================
struct WorldPartitionConfig {
    float cellSizeMeters = 500.0f;           // 500m x 500m cells
    int loadRadiusCells = 2;                 // Load 2 cells around camera (5x5 grid)
    int maxStreamingRequestsPerFrame = 4;    // Throttle async loads
    float lodTransitionDistance = 100.0f;    // Distance to start LOD fade
    uint64_t vramBudgetBytes = 6ULL * 1024 * 1024 * 1024; // 6GB
};

// =========================================================================
// CELL COORDINATE (Spatial Hash Key)
// =========================================================================
struct CellCoord {
    int32_t x, z;
    bool operator==(const CellCoord& other) const { return x == other.x && z == other.z; }
    bool operator!=(const CellCoord& other) const { return !(*this == other); }
};

struct CellCoordHash {
    size_t operator()(const CellCoord& c) const noexcept {
        return (static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32) ^ static_cast<uint32_t>(c.z);
    }
};

// =========================================================================
// STREAMABLE ASSET (Mesh, Texture, Terrain Tile, Foliage Instance Buffer)
// =========================================================================
enum class AssetType : uint8_t {
    StaticMesh,
    TerrainTile,
    FoliageInstances,
    RoadSegment,
    LPPECluster
};

struct StreamableAsset {
    std::string assetId;
    AssetType type;
    CellCoord cell;
    AABB bounds;
    
    // GPU Resources (owned by this asset)
    ID3D12Resource* vertexBuffer = nullptr;
    ID3D12Resource* indexBuffer = nullptr;
    ID3D12Resource* clusterBuffer = nullptr;      // For LPPE clusters
    ID3D12Resource* hierarchyBuffer = nullptr;    // BLAS / Cluster hierarchy
    ID3D12Resource* visibilityBuffer = nullptr;   // Visibility buffer (8-bit triangle IDs)
    
    // Streaming state
    std::atomic<bool> isLoaded{false};
    std::atomic<bool> isLoading{false};
    std::atomic<float> priority{0.0f};            // Distance-based priority
    uint64_t gpuMemorySize = 0;
    uint64_t lastUsedFrame = 0;
    
    // LOD
    struct LODLevel {
        uint32_t clusterStart = 0;
        uint32_t clusterCount = 0;
        float screenSizeThreshold = 0.0f;         // Projected screen area to switch
        float maxDeviation = 0.0f;                // Simplification error
    };
    std::vector<LODLevel> lodLevels;
    
    virtual ~StreamableAsset() {
        SafeRelease(vertexBuffer);
        SafeRelease(indexBuffer);
        SafeRelease(clusterBuffer);
        SafeRelease(hierarchyBuffer);
        SafeRelease(visibilityBuffer);
    }
    
    static void SafeRelease(ID3D12Resource*& res) {
        if (res) { res->Release(); res = nullptr; }
    }
};

// =========================================================================
// STREAMING REQUEST
// =========================================================================
struct StreamingRequest {
    CellCoord cell;
    AssetType type;
    std::string assetId;
    float priority = 0.0f;
    bool isLoad = true;  // false = unload
    std::shared_ptr<StreamableAsset> asset;
    std::function<std::shared_ptr<StreamableAsset>()> loadAsset;
    std::function<void(std::shared_ptr<StreamableAsset>)> onComplete;
    std::function<void(const std::string&)> onFailed;
};

// =========================================================================
// WORLD CELL
// =========================================================================
struct WorldCell {
    CellCoord coord;
    AABB worldBounds;
    
    // Assets in this cell
    std::vector<std::shared_ptr<StreamableAsset>> staticMeshes;
    std::shared_ptr<StreamableAsset> terrainTile;
    std::shared_ptr<StreamableAsset> foliageInstances;
    std::vector<std::shared_ptr<StreamableAsset>> roadSegments;
    std::vector<std::shared_ptr<LPPEMesh>> lppeMeshes;
    
    // State
    std::atomic<bool> isActive{false};
    std::atomic<int> refCount{0};
    uint64_t lastActiveFrame = 0;
    
    // Streaming
    std::vector<StreamingRequest> pendingRequests;
};

// =========================================================================
// WORLD PARTITION MANAGER
// =========================================================================
class WorldPartition {
public:
    WorldPartition(ID3D12Device* device, ID3D12CommandQueue* copyQueue, const WorldPartitionConfig& config);
    ~WorldPartition();
    
    // Initialize from world description (JSON, etc.)
    bool Initialize(const std::string& worldManifestPath);
    
    // Update streaming based on camera position
    void Update(Vec3 cameraPosition, uint64_t currentFrame);
    bool QueueStreamingRequest(StreamingRequest request);
    
    // Render visible cells (called from main render loop)
    void RenderVisibleCells(ID3D12GraphicsCommandList* cmdList, 
                           const Mat4& viewProj, 
                           Vec3 cameraPos,
                           ID3D12RootSignature* lppeRootSig,
                           ID3D12PipelineState* lppeMeshPSO,
                           ID3D12PipelineState* lppeCullPSO);
    
    // Editor integration
    void RenderEditorUI();
    void SetEditorCamera(Vec3 pos) { m_editorCameraPos = pos; }
    
    // Asset registration (called by editor when placing objects)
    void RegisterStaticMesh(const std::string& assetId, CellCoord cell, 
                           const std::shared_ptr<StreamableAsset>& asset);
    void RegisterLPPEMesh(const std::string& meshId, CellCoord cell,
                          const std::shared_ptr<LPPEMesh>& mesh);
    
    // Getters
    const WorldCell* GetCell(CellCoord coord) const;
    WorldCell* GetOrCreateCell(CellCoord coord);
    CellCoord WorldToCell(Vec3 worldPos) const;
    Vec3 CellToWorld(CellCoord coord) const;
    
    // Stats
    struct Stats {
        int activeCells = 0;
        int loadedAssets = 0;
        int lppeMeshes = 0;
        uint64_t vramUsed = 0;
        uint64_t vramBudget = 0;
        float streamingTimeMs = 0.0f;
    };
    Stats GetStats() const;
    
private:
    // Streaming thread
    void StreamingThreadFunc();
    void ProcessStreamingRequests();
    void LoadAssetAsync(const StreamingRequest& req);
    void UnloadAsset(const std::shared_ptr<StreamableAsset>& asset);
    
    // Cell management
    void UpdateActiveCells(Vec3 cameraPos);
    void ActivateCell(WorldCell* cell);
    void DeactivateCell(WorldCell* cell);
    float CalculateCellPriority(const WorldCell* cell, Vec3 cameraPos) const;
    
    // Data
    ID3D12Device* m_device = nullptr;
    ID3D12CommandQueue* m_copyQueue = nullptr;
    WorldPartitionConfig m_config;
    
    std::unordered_map<CellCoord, std::unique_ptr<WorldCell>, CellCoordHash> m_cells;
    mutable std::shared_mutex m_cellsMutex;
    
    // Streaming
    std::thread m_streamingThread;
    std::atomic<bool> m_streamingRunning{true};
    std::mutex m_requestMutex;
    std::queue<StreamingRequest> m_loadQueue;
    std::queue<StreamingRequest> m_unloadQueue;
    std::condition_variable m_requestCV;
    
    // Camera tracking
    Vec3 m_cameraPos{0,0,0};
    Vec3 m_editorCameraPos{0,0,0};
    CellCoord m_lastCameraCell{INT32_MAX, INT32_MAX};
    uint64_t m_frameIndex = 0;
    
    // Stats
    mutable std::mutex m_statsMutex;
    Stats m_stats{};
    
    // Upload heap for streaming
    ID3D12Resource* m_uploadBuffer = nullptr;
    size_t m_uploadBufferSize = 256 * 1024 * 1024; // 256MB upload buffer
    size_t m_uploadOffset = 0;
    std::mutex m_uploadMutex;
};

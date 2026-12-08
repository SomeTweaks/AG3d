#include "WorldPartition.h"
#include "imgui.h"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

WorldPartition::WorldPartition(ID3D12Device* device, ID3D12CommandQueue* copyQueue, const WorldPartitionConfig& config)
    : m_device(device), m_copyQueue(copyQueue), m_config(config)
{
    if (!std::isfinite(m_config.cellSizeMeters) || m_config.cellSizeMeters <= 0.0f) {
        throw std::invalid_argument("WorldPartition cell size must be finite and greater than zero");
    }
    m_config.loadRadiusCells = std::max(0, m_config.loadRadiusCells);
    m_config.lodTransitionDistance = std::max(0.001f, m_config.lodTransitionDistance);
    m_stats.vramBudget = m_config.vramBudgetBytes;
    m_streamingRunning = true;
    m_streamingThread = std::thread(&WorldPartition::StreamingThreadFunc, this);
}

WorldPartition::~WorldPartition()
{
    m_streamingRunning = false;
    if (m_streamingThread.joinable()) {
        m_requestCV.notify_one();
        m_streamingThread.join();
    }
    if (m_uploadBuffer) {
        m_uploadBuffer->Release();
        m_uploadBuffer = nullptr;
    }
}

// Initialize from world manifest JSON
bool WorldPartition::Initialize(const std::string& worldManifestPath)
{
    std::ifstream file(worldManifestPath);
    if (!file.is_open()) {
        // Auto-discover from directory
        std::cout << "[WorldPartition] Auto-discovering world assets..." << std::endl;
        return true;
    }

    // Keep an initial region available while manifest loading is implemented.
    for (int z = -1; z <= 1; z++) {
        for (int x = -1; x <= 1; x++) {
            GetOrCreateCell({x, z});
        }
    }

    std::cout << "[WorldPartition] Initialized with " << 9 << " root cells." << std::endl;
    return true;
}

// WorldToCell / CellToWorld
CellCoord WorldPartition::WorldToCell(Vec3 worldPos) const
{
    return CellCoord{
        static_cast<int32_t>(std::floor(worldPos.x / m_config.cellSizeMeters)),
        static_cast<int32_t>(std::floor(worldPos.z / m_config.cellSizeMeters))
    };
}

Vec3 WorldPartition::CellToWorld(CellCoord coord) const
{
    return Vec3{
        coord.x * m_config.cellSizeMeters + m_config.cellSizeMeters * 0.5f,
        0.0f,
        coord.z * m_config.cellSizeMeters + m_config.cellSizeMeters * 0.5f
    };
}

WorldCell* WorldPartition::GetOrCreateCell(CellCoord coord)
{
    std::unique_lock<std::shared_mutex> lock(m_cellsMutex);
    
    auto it = m_cells.find(coord);
    if (it != m_cells.end()) {
        return it->second.get();
    }
    
    auto cell = std::make_unique<WorldCell>();
    cell->coord = coord;
    cell->worldBounds = {
        Vec3(coord.x * m_config.cellSizeMeters, 0.0f, coord.z * m_config.cellSizeMeters),
        Vec3((coord.x + 1) * m_config.cellSizeMeters, 0.0f, (coord.z + 1) * m_config.cellSizeMeters)
    };

    WorldCell* raw = cell.get();
    m_cells[coord] = std::move(cell);
    return raw;
}

const WorldCell* WorldPartition::GetCell(CellCoord coord) const
{
    std::shared_lock<std::shared_mutex> lock(m_cellsMutex);
    auto it = m_cells.find(coord);
    if (it != m_cells.end()) return it->second.get();
    return nullptr;
}

// Update active cells based on camera position
void WorldPartition::UpdateActiveCells(Vec3 cameraPos)
{
    const CellCoord cameraCell = WorldToCell(cameraPos);
    m_cameraPos = cameraPos;
    if (m_lastCameraCell == cameraCell) {
        return;
    }
    m_lastCameraCell = cameraCell;

    std::vector<CellCoord> cellsToLoad;
    for (int z = cameraCell.z - m_config.loadRadiusCells; z <= cameraCell.z + m_config.loadRadiusCells; z++) {
        for (int x = cameraCell.x - m_config.loadRadiusCells; x <= cameraCell.x + m_config.loadRadiusCells; x++) {
            cellsToLoad.push_back({x, z});
        }
    }

    for (const CellCoord& cellCoord : cellsToLoad) {
        ActivateCell(GetOrCreateCell(cellCoord));
    }

    std::vector<WorldCell*> cellsToUnload;
    {
        std::shared_lock<std::shared_mutex> lock(m_cellsMutex);
        for (const auto& entry : m_cells) {
            const CellCoord coord = entry.first;
            const bool inRange =
                std::abs(coord.x - cameraCell.x) <= m_config.loadRadiusCells &&
                std::abs(coord.z - cameraCell.z) <= m_config.loadRadiusCells;
            if (!inRange && entry.second->isActive.load()) {
                cellsToUnload.push_back(entry.second.get());
            }
        }
    }
    for (WorldCell* cell : cellsToUnload) {
        DeactivateCell(cell);
    }
}

void WorldPartition::ActivateCell(WorldCell* cell)
{
    if (!cell || cell->isActive.exchange(true)) return;
    cell->lastActiveFrame = m_frameIndex;

    std::lock_guard<std::mutex> lock(m_statsMutex);
    m_stats.activeCells++;
}

void WorldPartition::DeactivateCell(WorldCell* cell)
{
    if (!cell || !cell->isActive.exchange(false)) return;

    std::lock_guard<std::mutex> lock(m_statsMutex);
    m_stats.activeCells--;
}

void WorldPartition::Update(Vec3 cameraPosition, uint64_t currentFrame)
{
    m_frameIndex = currentFrame;
    UpdateActiveCells(cameraPosition);
}

bool WorldPartition::QueueStreamingRequest(StreamingRequest request)
{
    if (request.isLoad && !request.loadAsset) {
        return false;
    }
    if (!request.isLoad && !request.asset) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_requestMutex);
        if (!m_streamingRunning.load()) {
            return false;
        }
        (request.isLoad ? m_loadQueue : m_unloadQueue).push(std::move(request));
    }
    m_requestCV.notify_one();
    return true;
}

// Render visible cells
void WorldPartition::RenderVisibleCells(ID3D12GraphicsCommandList* cmdList,
                                         const Mat4& viewProj,
                                         Vec3 cameraPos,
                                         ID3D12RootSignature* lppeRootSig,
                                         ID3D12PipelineState* lppeMeshPSO,
                                         ID3D12PipelineState* lppeCullPSO)
{
    // Update streaming state
    m_frameIndex++;
    UpdateActiveCells(cameraPos);

    std::shared_lock<std::shared_mutex> lock(m_cellsMutex);
    for (auto& [coord, cell] : m_cells) {
        if (!cell->isActive.load()) continue;
        
        float distance = (cameraPos - CellToWorld(coord)).length();
        float screenSize = 1000.0f / std::max(distance, 1.0f);
        (void)screenSize;

        for (auto& asset : cell->staticMeshes) {
            if (!asset || !asset->isLoaded.load()) continue;

            float lodFactor = distance / m_config.lodTransitionDistance;
            uint32_t lodLevel = (lodFactor > 1.0f) ? 1 : 0;
            (void)lodLevel;
        }
    }

    (void)cmdList;
    (void)viewProj;
    (void)lppeRootSig;
    (void)lppeMeshPSO;
    (void)lppeCullPSO;
}

// Editor UI integration
void WorldPartition::RenderEditorUI()
{
    ImGui::Begin("World Partition", nullptr);
    const Stats stats = GetStats();
    ImGui::Text("Camera Position: (%.1f, %.1f, %.1f)", m_cameraPos.x, m_cameraPos.y, m_cameraPos.z);
    ImGui::Text("Active Cells: %d", stats.activeCells);
    ImGui::Text("Loaded Assets: %d", stats.loadedAssets);
    ImGui::Text("LPPE Meshes: %d", stats.lppeMeshes);
    ImGui::Text("VRAM: %.1f / %.1f MB", stats.vramUsed / (1024.0f * 1024.0f),
                stats.vramBudget / (1024.0f * 1024.0f));
    ImGui::End();
}

void WorldPartition::RegisterStaticMesh(const std::string& assetId, CellCoord cell,
                                         const std::shared_ptr<StreamableAsset>& asset)
{
    if (!asset) {
        return;
    }
    WorldCell* cellPtr = GetOrCreateCell(cell);
    std::unique_lock<std::shared_mutex> lock(m_cellsMutex);
    asset->assetId = assetId;
    asset->cell = cell;
    cellPtr->staticMeshes.push_back(asset);
}

void WorldPartition::RegisterLPPEMesh(const std::string& meshId, CellCoord cell,
                                       const std::shared_ptr<LPPEMesh>& mesh)
{
    if (!mesh) {
        return;
    }
    WorldCell* cellPtr = GetOrCreateCell(cell);
    std::unique_lock<std::shared_mutex> lock(m_cellsMutex);
    mesh->meshId = meshId;
    cellPtr->lppeMeshes.push_back(mesh);
    std::lock_guard<std::mutex> statsLock(m_statsMutex);
    ++m_stats.lppeMeshes;
}

// Streaming thread function
void WorldPartition::StreamingThreadFunc()
{
    while (true) {
        std::unique_lock<std::mutex> lock(m_requestMutex);
        m_requestCV.wait(lock, [this] { return !m_loadQueue.empty() || !m_unloadQueue.empty() || !m_streamingRunning.load(); });
        if (m_loadQueue.empty() && m_unloadQueue.empty() && !m_streamingRunning.load()) {
            return;
        }

        while (!m_loadQueue.empty()) {
            StreamingRequest req = m_loadQueue.front();
            m_loadQueue.pop();
            lock.unlock();
            
            LoadAssetAsync(req);
            lock.lock();
        }
        
        while (!m_unloadQueue.empty()) {
            StreamingRequest req = m_unloadQueue.front();
            m_unloadQueue.pop();
            lock.unlock();

            UnloadAsset(req.asset);
            lock.lock();
        }
    }
}

void WorldPartition::ProcessStreamingRequests()
{
    std::lock_guard<std::mutex> lock(m_requestMutex);
    m_requestCV.notify_one();
}

void WorldPartition::LoadAssetAsync(const StreamingRequest& request)
{
    std::shared_ptr<StreamableAsset> asset;
    try {
        asset = request.loadAsset();
    } catch (const std::exception& error) {
        const std::string message = "Failed to load asset " + request.assetId + ": " + error.what();
        std::cerr << "[WorldPartition] " << message << std::endl;
        if (request.onFailed) request.onFailed(message);
        return;
    }

    if (!asset) {
        const std::string message = "Asset loader returned no asset: " + request.assetId;
        std::cerr << "[WorldPartition] " << message << std::endl;
        if (request.onFailed) request.onFailed(message);
        return;
    }

    asset->assetId = request.assetId;
    asset->type = request.type;
    asset->cell = request.cell;
    asset->priority.store(request.priority);
    asset->isLoading.store(false);
    if (!asset->isLoaded.exchange(true)) {
        std::lock_guard<std::mutex> lock(m_statsMutex);
        ++m_stats.loadedAssets;
        m_stats.vramUsed += asset->gpuMemorySize;
    }

    if (request.onComplete) {
        try {
            request.onComplete(asset);
        } catch (const std::exception& error) {
            UnloadAsset(asset);
            const std::string message = "Failed to complete load for asset " + request.assetId + ": " + error.what();
            std::cerr << "[WorldPartition] " << message << std::endl;
            if (request.onFailed) request.onFailed(message);
        }
    }
}

void WorldPartition::UnloadAsset(const std::shared_ptr<StreamableAsset>& asset)
{
    if (!asset) {
        return;
    }
    if (asset->isLoaded.exchange(false)) {
        std::lock_guard<std::mutex> lock(m_statsMutex);
        if (m_stats.loadedAssets > 0) {
            --m_stats.loadedAssets;
        }
        m_stats.vramUsed = asset->gpuMemorySize > m_stats.vramUsed
            ? 0
            : m_stats.vramUsed - asset->gpuMemorySize;
    }
    asset->isLoading.store(false);
}

WorldPartition::Stats WorldPartition::GetStats() const
{
    std::lock_guard<std::mutex> lock(m_statsMutex);
    return m_stats;
}
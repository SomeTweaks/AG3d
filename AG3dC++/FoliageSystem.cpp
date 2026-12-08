#include "FoliageSystem.h"
#include "WorldPartition.h"
#include <vector>
#include <random>
#include <cstdlib>

FoliageSystem::FoliageSystem(WorldPartition* partition, const EngineConfig* config)
    : m_partition(partition), m_config(config)
{
}

FoliageSystem::~FoliageSystem()
{
}

void FoliageSystem::Initialize()
{
    // Pre-generate foliage instances for common locations
    for (int z = -2; z <= 2; z++) {
        for (int x = -2; x <= 2; x++) {
            FoliageType type;
            type.name = "Grass";
            type.assetPath = "assets/foliage/grass.obj";
            type.density = 0.7f;
            type.scaleMin = 0.5f;
            type.scaleMax = 1.5f;
            
            m_foliageTypes.push_back(type);
            
            // Place foliage at random positions within the partition
            for (int i = 0; i < 200; i++) {
                FoliageInstance inst;
                inst.position = WorldPartition::WorldToCell(FoliageSystem::WorldToCell({x, z}));
                inst.rotation = Vec3(random<double>() * 0.5f, random<double>() * 0.5f, 0.0f);
                inst.scale = randomUniform(0.5f, 1.5f);
                inst.typeId = type.id;
                m_instances.push_back(inst);
            }
        }
    }
}

void FoliageSystem::RenderInstanced(ID3D12GraphicsCommandList* cmdList, const Mat4& viewProj, Vec3 cameraPos)
{
    // Sort instances by distance to camera for efficient sorting
    std::vector<FoliageInstance> sorted = m_instances;
    std::sort(sorted.begin(), sorted.end(), [&](const FoliageInstance& a, const FoliageInstance& b) {
        float distA = (a.position - cameraPos).length();
        float distB = (b.position - cameraPos).length();
        return distA < distB;
    });
    
    for (const auto& inst : sorted) {
        // Draw instanced mesh
        // In production: use GPU-driven instancing via DrawIndirect
        // For now: simple vertex buffer draw
        
        // Create instanced draw call
        // ...
    }
}

void FoliageSystem::PlaceFoliage(Vec3 worldPos, uint32_t typeId)
{
    FoliageInstance inst;
    inst.position = worldPos;
    inst.typeId = typeId;
    inst.rotation = Vec3(randomDouble() * 0.5f, randomDouble() * 0.5f, 0.0f);
    inst.scale = randomUniform(0.5f, 1.5f);
    
    m_instances.push_back(inst);
    
    // Limit total instances
    if (m_instances.size() > 5000) {
        m_instances.erase(m_instances.begin()); // Remove oldest
    }
}

void FoliageSystem::ClearAll()
{
    m_instances.clear();
}

void FoliageSystem::RenderEditorUI()
{
    ImGui::Begin("Foliage System", nullptr);
    
    ImGui::Text("Foliage Types:");
    for (size_t i = 0; i < m_foliageTypes.size(); i++) {
        ImGui::Button(m_foliageTypes[i].name.c_str());
    }
    
    ImGui::Text("Total Instances: %zu", m_instances.size());
    
    if (ImGui::Button("Remove All Foliage")) {
        clearAll();
    }
    
    ImGui::End();
}

// Helper
float FoliageSystem::randomUniform(float min, float max)
{
    return min + (max - min) * randomDouble(0.0f, 1.0f);
}

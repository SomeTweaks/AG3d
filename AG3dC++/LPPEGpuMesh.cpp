#include "LPPE.h"

#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

ID3D12Resource* CreateUploadBuffer(ID3D12Device* device, UINT64 byteSize, const char* label)
{
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = byteSize;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ID3D12Resource* resource = nullptr;
    const HRESULT result = device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr, IID_PPV_ARGS(&resource));
    if (FAILED(result)) {
        throw std::runtime_error(std::string("LPPE failed to create ") + label +
                                 " upload buffer (HRESULT " + std::to_string(result) + ")");
    }
    return resource;
}

void CopyToUploadBuffer(ID3D12Resource* resource, const void* data, size_t byteSize,
                        const char* label)
{
    void* mapped = nullptr;
    const D3D12_RANGE readRange{0, 0};
    const HRESULT result = resource->Map(0, &readRange, &mapped);
    if (FAILED(result)) {
        throw std::runtime_error(std::string("LPPE failed to map ") + label +
                                 " upload buffer (HRESULT " + std::to_string(result) + ")");
    }
    std::memcpy(mapped, data, byteSize);
    const D3D12_RANGE writtenRange{0, byteSize};
    resource->Unmap(0, &writtenRange);
}

} // namespace

LPPEGpuMesh::~LPPEGpuMesh()
{
    if (m_indexBuffer) {
        m_indexBuffer->Release();
    }
    if (m_vertexBuffer) {
        m_vertexBuffer->Release();
    }
}

std::unique_ptr<LPPEGpuMesh> LPPEGpuMesh::Upload(ID3D12Device* device, const LPPEMesh& mesh)
{
    if (!device) {
        throw std::invalid_argument("LPPE upload requires a valid D3D12 device");
    }
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.levels.empty() ||
        mesh.vertices.size() > std::numeric_limits<UINT>::max() / sizeof(VertexLayout) ||
        mesh.indices.size() > std::numeric_limits<UINT>::max() / sizeof(uint32_t)) {
        throw std::invalid_argument("LPPE mesh is empty or exceeds D3D12 input-assembler limits");
    }

    for (uint32_t index : mesh.indices) {
        if (index >= mesh.vertices.size()) {
            throw std::invalid_argument("LPPE mesh contains an index outside its vertex buffer");
        }
    }

    for (const LPPELevel& level : mesh.levels) {
        if (level.clusterStart > mesh.clusters.size() ||
            level.clusterCount > mesh.clusters.size() - level.clusterStart ||
            level.indexStart > mesh.indices.size() ||
            level.indexCount > mesh.indices.size() - level.indexStart) {
            throw std::invalid_argument("LPPE mesh contains an invalid LOD range");
        }
        for (uint32_t i = level.clusterStart; i < level.clusterStart + level.clusterCount; ++i) {
            const LPPECluster& cluster = mesh.clusters[i];
            if (cluster.indexOffset < level.indexStart ||
                cluster.indexOffset > level.indexStart + level.indexCount ||
                cluster.indexCount > level.indexStart + level.indexCount - cluster.indexOffset) {
                throw std::invalid_argument("LPPE cluster lies outside its LOD index range");
            }
        }
    }

    auto gpuMesh = std::unique_ptr<LPPEGpuMesh>(new LPPEGpuMesh());
    const UINT vertexBytes = static_cast<UINT>(mesh.vertices.size() * sizeof(VertexLayout));
    const UINT indexBytes = static_cast<UINT>(mesh.indices.size() * sizeof(uint32_t));

    gpuMesh->m_vertexBuffer = CreateUploadBuffer(device, vertexBytes, "vertex");
    gpuMesh->m_indexBuffer = CreateUploadBuffer(device, indexBytes, "index");
    CopyToUploadBuffer(gpuMesh->m_vertexBuffer, mesh.vertices.data(), vertexBytes, "vertex");
    CopyToUploadBuffer(gpuMesh->m_indexBuffer, mesh.indices.data(), indexBytes, "index");

    gpuMesh->m_vertexView.BufferLocation = gpuMesh->m_vertexBuffer->GetGPUVirtualAddress();
    gpuMesh->m_vertexView.SizeInBytes = vertexBytes;
    gpuMesh->m_vertexView.StrideInBytes = sizeof(VertexLayout);
    gpuMesh->m_indexView.BufferLocation = gpuMesh->m_indexBuffer->GetGPUVirtualAddress();
    gpuMesh->m_indexView.SizeInBytes = indexBytes;
    gpuMesh->m_indexView.Format = DXGI_FORMAT_R32_UINT;
    gpuMesh->m_levels = mesh.levels;
    gpuMesh->m_clusters = mesh.clusters;
    return gpuMesh;
}

void LPPEGpuMesh::DrawLevel(
    ID3D12GraphicsCommandList* commandList, uint32_t levelIndex,
    const std::function<void(const LPPECluster&)>& beforeCluster) const
{
    if (!commandList) {
        throw std::invalid_argument("LPPE draw requires a valid D3D12 command list");
    }
    if (levelIndex >= m_levels.size()) {
        throw std::out_of_range("LPPE LOD level is out of range");
    }
    if (!m_vertexBuffer || !m_indexBuffer) {
        throw std::logic_error("LPPE GPU mesh has no uploaded buffers");
    }

    const LPPELevel& level = m_levels[levelIndex];
    commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    commandList->IASetVertexBuffers(0, 1, &m_vertexView);
    commandList->IASetIndexBuffer(&m_indexView);

    for (uint32_t i = level.clusterStart; i < level.clusterStart + level.clusterCount; ++i) {
        const LPPECluster& cluster = m_clusters[i];
        if (cluster.indexCount == 0) {
            continue;
        }
        if (beforeCluster) {
            beforeCluster(cluster);
        }
        commandList->DrawIndexedInstanced(cluster.indexCount, 1, cluster.indexOffset, 0, 0);
    }
}

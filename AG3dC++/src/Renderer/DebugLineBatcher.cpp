#include "D3D12Device.h"
#include <AGMath.h>  // for float3, float4

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl.h>

DebugLineBatcher::DebugLineBatcher() = default;
DebugLineBatcher::~DebugLineBatcher() { Shutdown(); }

void DebugLineBatcher::Init(ID3D12Device* dev, uint32_t max_lines) {
    device = dev;
    max_vertex_count = max_lines * 2;  // two vertices per line
    vertex_stride = sizeof(DebugVertex);
    index_stride = 4;  // uint32

    // --- Vertex Buffer ---
    uint32_t vb_bytes = max_vertex_count * vertex_stride;
    HRESULT hr = device->CreateCommittedResource(
        &CD3D12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
        D3D12_HEAP_FLAG_NONE,
        &CD3D12_RESOURCE_DESC::Buffer(vb_bytes),
        D3D12_RESOURCE_STATE_VERTEX_BUFFER,
        nullptr,
        IID_PPV_ARGS(&vertex_buffer)
    );
    if (FAILED(hr)) return;

    // --- Index Buffer ---
    // We'll use a simple topology: line list, so indices = 2 * vertex_count, but
    // we can also just use the vertex buffer stride and DrawInstanced.
    // For simplicity, we create a large index buffer and use DrawInstanced.
    uint32_t ib_bytes = max_vertex_count * 2 * index_stride;  // 2 indices per line
    hr = device->CreateCommittedResource(
        &CD3D12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
        D3D12_HEAP_FLAG_NONE,
        &CD3D12_RESOURCE_DESC::Buffer(ib_bytes),
        D3D12_RESOURCE_STATE_INDEX_BUFFER,
        nullptr,
        IID_PPV_ARGS(&index_buffer_raw)
    );
    if (FAILED(hr)) return;

    // --- Vertex Heap (CBV/SRV/UAV or just a descriptor for the vertex buffer) ---
    D3D12_DESCRIPTOR_HEAP_DESC vh_desc = {};
    vh_desc.NumDescriptors = 1;
    vh_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    vh_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device->CreateDescriptorHeap(&vh_desc, IID_PPV_ARGS(&vertex_heap));
    if (FAILED(hr)) return;

    // Create view into the vertex buffer.
    D3D12_VERTEX_BUFFER_VIEW vbv = {};
    vbv.BufferLocation = vertex_buffer->GetGPUVirtualAddress();
    vbv.StrideInBytes = vertex_stride;
    vbv.SizeInBytes = vb_bytes;

    // Index buffer view (we'll just set it up; actual drawing may use DrawInstanced)
    D3D12_INDEX_BUFFER_VIEW ibv = {};
    ibv.BufferLocation = index_buffer_raw->GetGPUVirtualAddress();
    ibv.Format = DXGI_FORMAT_R32_UINT;
    ibv.SizeInBytes = ib_bytes;

    // Store sizes for later use.
    vb_size = vb_bytes;
    ib_size = ib_bytes;

    // Create the raw index buffer resource that the IBV points into (already done above).
}

void DebugLineBatcher::Shutdown() {
    vertex_buffer.Reset();
    index_buffer_raw.Reset();
    vertex_heap.Reset();
}

bool DebugLineBatcher::AddLine(float3 a, float3 b, float4 color) {
    if (!device || current_vertex_count >= max_vertex_count) return false;

    // Write vertex data directly into the buffer.
    // Map the subresource.
    float* vtx_ptr = nullptr;
    D3D12_RANGE read_range = { 0, 0 };
    HRESULT hr = vertex_buffer->Map(0, &read_range, reinterpret_cast<void**>(&vtx_ptr));
    if (FAILED(hr)) return false;

    // Write two vertices (position + color each).
    // Assuming DebugVertex layout: float3 pos + float4 color = 7 floats = 28 bytes.
    // But let's use the struct layout as defined.
    DebugVertex* verts = (DebugVertex*)vtx_ptr;
    // We'll append at the current offset.
    uint32_t offset = current_vertex_count * vertex_stride;

    verts[offset].pos = float4(a.x, a.y, a.z, 1.0f);
    verts[offset].color = color;
    verts[offset + 1].pos = float4(b.x, b.y, b.z, 1.0f);
    verts[offset + 1].color = color;

    vertex_buffer->Unmap(0, &read_range);
    current_vertex_count += 2;
    return true;
}

bool DebugLineBatcher::Submit(ID3D12GraphicsCommandList* cmd_list) {
    if (current_vertex_count == 0) return true;
    if (!vertex_buffer || !index_buffer_raw || !cmd_list) return false;

    // Set vertex buffer.
    UINT stride = vertex_stride;
    UINT offset = 0;
    cmd_list->IASetVertexBuffers(0, 1, &D3D12_VERTEX_BUFFER_VIEW{ vertex_buffer->GetGPUVirtualAddress(), stride, offset });

    // Set index buffer.
    cmd_list->IASetIndexBuffer(&D3D12_INDEX_BUFFER_VIEW{ index_buffer_raw->GetGPUVirtualAddress(), index_stride, 0 });

    // Setup primitive topology: line list.
    cmd_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);

    // Draw.
    cmd_list->DrawInstanced(current_vertex_count, 1, 0, 0);

    // Reset for next frame.
    current_vertex_count = 0;
    return true;
}
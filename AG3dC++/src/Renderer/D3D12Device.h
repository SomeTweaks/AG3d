#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl.h>
#include <string>
#include <vector>
#include <cstdint>

#include "../../Core/Math/AGMath.h"

// ---------------------------------------------------------------------
// D3D12 Device & Command Queue wrappers (renderer‑only, no simulation deps).
// ---------------------------------------------------------------------
using Microsoft::WRL::ComPtr;

struct D3D12DeviceResources {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> command_queue;
    ComPtr<IDXGISwapChain3> swap_chain;
    ComPtr<ID3D12CommandAllocator> cmd_allocator;
    ComPtr<ID3D12GraphicsCommandList> cmd_list;
    std::vector<ComPtr<ID3D12Resource>> back_buffers;
    D3D12_VIEWPORT viewport;
    D3D12_RECT scissor_rect;
    uint64_t rtv_heap_size = 0;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    ComPtr<ID3D12DescriptorHeap> dsv_heap;
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event;
    uint64_t fence_value = 0;
};

// ---------------------------------------------------------------------
// Shader blob helpers (dxc compilation at startup or via CMake custom cmd).
// ---------------------------------------------------------------------
bool CompileHLSL(const std::string& hlsl_path, const std::string& entry_point,
                 const std::string& target, std::vector<uint8_t>& out_blob);

bool CompileComputeShader(const std::string& hlsl_path, const std::string& entry_point,
                          const std::string& target, std::vector<uint8_t>& out_blob);

// ---------------------------------------------------------------------
// Root Signature & Pipeline State Object helpers.
// ---------------------------------------------------------------------
struct RootSignatureDesc {
    bool use_primitive_id = false;
    uint32_t num_descriptor_ranges = 0;
    bool use_cbv_srv_uav = true;
};

struct PSODesc {
    std::string vs_entry = "VSMain";
    std::string ps_entry = "PSMain";
    std::string gs_entry = "";
    std::string hs_entry = "";
    std::string ds_entry = "";
    D3D12_PRIMITIVE_TOPOLOGY_TYPE topo_type = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    bool blend_alpha_to_coverage = false;
    bool blend_independent_blend = false;
};

// Create a root signature; caller must Release.
HRESULT CreateRootSignature(ID3D12Device* device, const RootSignatureDesc& desc,
                              Microsoft::WRL::ComPtr<ID3D12RootSignature>& out_sig);

// Create a graphics PSO; caller must Release.
HRESULT CreateGraphicsPSO(ID3D12Device* device, const Microsoft::WRL::ComPtr<ID3D12RootSignature>& root_sig,
                          const PSODesc& pso_desc, const std::vector<uint8_t>& vs_blob,
                          const std::vector<uint8_t>& ps_blob,
                          Microsoft::WRL::ComPtr<ID3D12PipelineState>& out_pso);

// ---------------------------------------------------------------------
// Debug line batcher: records ID3D12GraphicsCommandList draw calls.
// Useful for gizmos, spline curves, trigger boxes, suspension rays.
// ---------------------------------------------------------------------
struct DebugVertex {
    float3 pos;   // use AGMath float3/float4 mapped, or float4
    float4 color;
};

struct DebugLineBatcher {
    // Must be initialized after the D3D12 device is ready.
    ID3D12Device* device = nullptr;
    Microsoft::WRL::ComPtr<ID3D12Resource> vertex_buffer;
    Microsoft::WRL::ComPtr<ID3D12Resource> index_buffer;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> vertex_heap;
    uint32_t vb_size = 0;
    uint32_t ib_size = 0;
    uint32_t vertex_stride = sizeof(DebugVertex);
    uint32_t current_vertex_count = 0;
    uint32_t max_vertex_count = 0;

    // Index buffer uses 32‑bit indices.
    Microsoft::WRL::ComPtr<ID3D12Resource> index_buffer_raw;
    uint32_t index_stride = 4;

    void Init(ID3D12Device* dev, uint32_t max_lines);
    void Shutdown();

    // Append a line segment (world-space). Returns true on success.
    bool AddLine(float3 a, float3 b, float4 color);

    // Finalize frame: close command list, draw.
    // Call after all AddLine() calls; resets for next frame.
    bool Submit(ID3D12GraphicsCommandList* cmd_list);
};
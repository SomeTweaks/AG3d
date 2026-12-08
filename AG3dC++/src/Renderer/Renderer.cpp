#include <d3d12.h>
#include <dxgi.h>
#include <wrl.h>
#include <windows.h>
#include <string>
#include <vector>
#include <optional>

// ---------------------------------------------------------------------
// Single global D3D12 device resources (initialized once at startup).
// ---------------------------------------------------------------------
static struct D3D12DeviceResources {
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> command_queue;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_chain;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> cmd_allocator;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmd_list;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> back_buffers;
    D3D12_VIEWPORT viewport;
    D3D12_RECT scissor_rect;
    uint64_t rtv_heap_size = 0;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsv_heap;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    HANDLE fence_event = nullptr;
    uint64_t fence_value = 0;
    uint32_t back_buffer_count = 0;
    uint32_t frame_index = 0;  // added for editor
} g_d3d12;

// --- Added globals for editor access ---
ID3D12Device* g_device = nullptr;
ID3D12GraphicsCommandList* g_cmd_list = nullptr;
ID3D12DescriptorHeap* g_rtv_heap = nullptr;
UINT g_rtv_desc_size = 0;
ID3D12CommandQueue* g_command_queue = nullptr;

// ---------------------------------------------------------------------
// Renderer entry points
// ---------------------------------------------------------------------
bool Renderer_Init(HWND hwnd, uint32_t width, uint32_t height) {
    HRESULT hr;

    // --- Create Device ---
    hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g_d3d12.device));
    if (FAILED(hr)) return false;

    // --- Command Queue ---
    D3D12_COMMAND_QUEUE_DESC queue_desc = {};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queue_desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    hr = g_d3d12.device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&g_d3d12.command_queue));
    if (FAILED(hr)) return false;

    // --- DXGI Factory ---
    Microsoft::WRL::ComPtr<IDXGIFactory> factory;
    hr = CreateDXGIFactory(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return false;

    // --- Swap Chain ---
    DXGI_SWAP_CHAIN_DESC swap_chain_desc = {};
    swap_chain_desc.BufferCount = 2;
    swap_chain_desc.BufferDesc.Width = width;
    swap_chain_desc.BufferDesc.Height = height;
    swap_chain_desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swap_chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap_chain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    hr = factory->CreateSwapChain(g_d3d12.command_queue.Get(), &swap_chain_desc, &g_d3d12.swap_chain);
    if (FAILED(hr)) return false;

    // Export to global for editor access.
    g_command_queue = g_d3d12.command_queue.Get();

    g_d3d12.back_buffer_count = 2;

    // --- RTV Heap ---
    g_d3d12.rtv_heap_size = g_d3d12.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc = {};
    rtv_heap_desc.NumDescriptors = g_d3d12.back_buffer_count;
    rtv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    hr = g_d3d12.device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&g_d3d12.rtv_heap));
    if (FAILED(hr)) return false;

    // --- Back-buffer RTVs ---
    for (uint32_t i = 0; i < g_d3d12.back_buffer_count; ++i) {
        hr = g_d3d12.swap_chain->GetBuffer(i, IID_PPV_ARGS(&g_d3d12.back_buffers[i]));
        if (FAILED(hr)) return false;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle = g_d3d12.rtv_heap->GetCPUDescriptorHandleForHeapStart();
        rtv_handle.ptr += i * g_d3d12.rtv_heap_size;
        g_d3d12.device->CreateRenderTargetView(g_d3d12.back_buffers[i].Get(), nullptr, rtv_handle);
    }

    // --- Map globals for editor access ---
    g_device = g_d3d12.device.Get();
    g_cmd_list = g_d3d12.cmd_list.Get();
    g_rtv_heap = g_d3d12.rtv_heap.Get();
    g_rtv_desc_size = g_d3d12.rtv_heap_size;

    // --- Command Allocator + List ---
    hr = g_d3d12.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                IID_PPV_ARGS(&g_d3d12.cmd_allocator));
    if (FAILED(hr)) return false;

    hr = g_d3d12.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             g_d3d12.cmd_allocator.Get(), nullptr,
                                             IID_PPV_ARGS(&g_d3d12.cmd_list));
    if (FAILED(hr)) return false;

    hr = g_d3d12.cmd_list->Close();
    if (FAILED(hr)) return false;

    // --- Fence + Event ---
    hr = g_d3d12.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_d3d12.fence));
    if (FAILED(hr)) return false;
    g_d3d12.fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (!g_d3d12.fence_event) return false;

    // --- Viewport & Scissor ---
    g_d3d12.viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    g_d3d12.scissor_rect = { 0, 0, (LONG)width, (LONG)height };

    /// --- Viewport & Scissor ---
    g_d3d12.viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };

    return true;
}

void Renderer_Shutdown() {
    if (g_d3d12.fence_event) CloseHandle(g_d3d12.fence_event);
    g_d3d12.cmd_list.Reset();
    g_d3d12.cmd_allocator.Reset();
    g_d3d12.rtv_heap.Reset();
    g_d3d12.dsv_heap.Reset();
    g_d3d12.fence.Reset();
    g_d3d12.swap_chain.Reset();
    g_d3d12.command_queue.Reset();
    g_d3d12.device.Reset();
}

bool Renderer_BeginFrame() {
    HRESULT hr = g_d3d12.cmd_allocator->Reset();
    if (FAILED(hr)) return false;
    hr = g_d3d12.cmd_list->Reset(g_d3d12.cmd_allocator.Get(), nullptr);
    if (FAILED(hr)) return false;
    return true;
}

bool Renderer_EndFrame() {
    // Present.
    UINT sync_interval = 0;
    UINT present_flags = 0;
    HRESULT hr = g_d3d12.swap_chain->Present(sync_interval, present_flags);
    if (FAILED(hr)) return false;

    // Signal fence.
    uint64_t wait_value = g_d3d12.fence_value + 1;
    g_d3d12.command_queue->Signal(g_d3d12.fence.Get(), wait_value);
    g_d3d12.fence_value = wait_value;

    // Wait for GPU to finish.
    if (g_d3d12.fence->GetCompletedValue() < wait_value) {
        g_d3d12.fence->SetEventOnCompletion(wait_value, g_d3d12.fence_event);
        WaitForSingleObject(g_d3d12.fence_event, INFINITE);
    }

    // Increment frame index for next iteration.
    g_d3d12.frame_index++;
    g_d3d12.fence_value++;
    return true;
}

ID3D12GraphicsCommandList* Renderer_GetCmdList() { return g_d3d12.cmd_list.Get(); }
ID3D12Device* Renderer_GetDevice() { return g_device; }
UINT Renderer_GetFrameIndex() { return g_d3d12.frame_index; }
D3D12_VIEWPORT Renderer_GetViewport() { return g_d3d12.viewport; }
D3D12_RECT Renderer_GetScissorRect() { return g_d3d12.scissor_rect; }
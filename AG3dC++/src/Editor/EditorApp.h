#pragma once

#include <d3d12.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ag3d::editor {

// Handles shared with the bootstrap (EditorMain.cpp): the D3D12 device, the
// shader-visible SRV heap used by ImGui, and its linear descriptor cursor.
struct GpuServices {
    ID3D12Device* device = nullptr;
    ID3D12DescriptorHeap* srvHeap = nullptr;
    UINT srvDescriptorSize = 0;
    UINT* srvCursor = nullptr;
    UINT srvCapacity = 0;
    DXGI_FORMAT rtvFormat = DXGI_FORMAT_UNKNOWN;
    // Command queue (for the GPU timestamp frequency) and the frame fence.
    // Both are optional: without them the renderer falls back to CPU-only
    // instrumentation.
    ID3D12CommandQueue* queue = nullptr;
    ID3D12Fence* fence = nullptr;
};

// The editor application: scene, 3D viewport renderer and all ImGui panels.
class EditorApp {
public:
    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    EditorApp() noexcept;
    ~EditorApp() noexcept;

    bool Initialize(const GpuServices& gpu, HWND hwnd, uint32_t width, uint32_t height);
    void Shutdown();

    // Called when the swap chain is resized.
    void Resize(uint32_t width, uint32_t height);

    // Builds the UI for the current ImGui frame.
    void Draw(float deltaSeconds);

    // Records the 3D scene into the open command list, inside the viewport rect.
    void Render3D(ID3D12GraphicsCommandList* commandList,
                  ID3D12Resource* renderTarget,
                  D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                  uint32_t frameIndex);

    bool IsInitialized() const { return m_initialized; }
    const std::string& LastError() const { return m_lastError; }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::string m_lastError;
    bool m_initialized = false;
};

} // namespace ag3d::editor

// ============================================================================
// AG3D World Editor
// A self-contained Win32 + DirectX 12 + Dear ImGui editor bootstrap.
//
// Build stamp: v22 - shutdown double-free of the cache-owned white Texture2D
// fixed (whiteTexture is now a non-owning alias of textureCache); winding
// contract unchanged (CULL_MODE_BACK, FrontCounterClockwise = FALSE). Title
// shows __DATE__/__TIME__ so a stale binary is obvious.
//
// Design notes:
//  * Device creation only requires D3D_FEATURE_LEVEL_11_0 and picks the first
//    hardware adapter reported by IDXGIFactory (EnumAdapters1), falling back to
//    the Microsoft WARP adapter. No vendor/GPU-name specific code paths.
//  * Every startup step is written (and flushed) to the editor log so failures
//    are diagnosable from disk alone.
//  * The main loop is a classic PeekMessage pump that exits on WM_QUIT.
// ============================================================================

#define NOMINMAX
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <dwmapi.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <dbghelp.h>
#include <wrl/client.h>
#pragma comment(lib, "dbghelp.lib")

#include <cstdio>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <share.h>
#include <string>
#include <vector>
#include <chrono>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx12.h"
#include "Editor/EditorApp.h"

// Implemented by imgui_impl_win32.cpp; declared manually as recommended by the
// Dear ImGui backend documentation.
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg,
                                                             WPARAM wParam, LPARAM lParam);

namespace ag3d {

// ============================================================================
// Startup log
// ============================================================================
static FILE* g_logFile = nullptr;
static bool g_logVerbose = false;

static void LogOpen() {
    CreateDirectoryA("F:/AG3D/Release", nullptr);
    // _SH_DENYNO lets other tools tail the log while the editor is running.
    g_logFile = _fsopen("F:/AG3D/Release/editor_log.txt", "w", _SH_DENYNO);
    if (g_logFile) {
        // Fully buffered: the previous unbuffered mode turned every trace line
        // into a synchronous WriteFile + FlushFileBuffers syscall. The editor
        // emits a handful of traces per frame, so that alone cost ~14 disk
        // round-trips every frame. Errors still flush explicitly.
        setvbuf(g_logFile, nullptr, _IOFBF, 1 << 16);
    }
}

static void LogClose() {
    if (g_logFile) {
        fflush(g_logFile);
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}

// Writes one line. The stream is buffered, so callers that need the text on
// disk immediately (errors, crashes) must use LogFlush afterwards.
void Log(const char* fmt, ...) {
    if (!g_logFile)
        return;
    va_list args;
    va_start(args, fmt);
    vfprintf(g_logFile, fmt, args);
    va_end(args);
    fputc('\n', g_logFile);
}

// Forces buffered log output to disk.
void LogFlush() {
    if (g_logFile)
        fflush(g_logFile);
}

// Verbose tracing is off by default; enabling it is opt-in so the frame loop
// never pays for trace formatting.
void SetLogVerbose(bool enabled) {
    g_logVerbose = enabled;
}

bool LogVerboseEnabled() {
    return g_logVerbose;
}

// Writes one line and flushes immediately. Used for diagnostics that must
// survive a crash.
void LogError(const char* fmt, ...) {
    if (!g_logFile)
        return;
    va_list args;
    va_start(args, fmt);
    vfprintf(g_logFile, fmt, args);
    va_end(args);
    fputc('\n', g_logFile);
    fflush(g_logFile);
}

// ============================================================================
// DirectX 12 application state
// ============================================================================
static const UINT kBackBufferCount = 2;
static const UINT kSrvHeapSize = 1024;
static const DXGI_FORMAT kBackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
static const D3D_FEATURE_LEVEL kMinFeatureLevel = D3D_FEATURE_LEVEL_11_0;

struct App {
    HINSTANCE hinstance = nullptr;
    HWND hwnd = nullptr;
    UINT width = 1600;
    UINT height = 900;
    std::string adapterName = "unknown";

    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapchain;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvHeap;
    UINT rtvDescriptorSize = 0;
    UINT srvDescriptorSize = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> backBuffers[kBackBufferCount];
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocators[kBackBufferCount];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmdList;

    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    UINT64 fenceValues[kBackBufferCount] = {};
    UINT64 fenceCounter = 0;
    HANDLE fenceEvent = nullptr;
    UINT frameIndex = 0;
    UINT srvCursor = 0;

    bool gpuReady = false;
    bool deviceLost = false;

    // Screenshot capture. The finished back buffer is copied into a staging
    // texture and written to a bitmap once the GPU has finished with it.
    Microsoft::WRL::ComPtr<ID3D12Resource> screenshotReadback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT screenshotFootprint = {};
    UINT64 screenshotBytes = 0;
    bool screenshotPending = false;
    std::string screenshotPath;
    UINT64 framesRendered = 0;
    UINT screenshotFrame = 180;

    void SaveScreenshot();

    bool imguiContext = false;
    bool imguiWin32 = false;
    bool imguiDx12 = false;

    UINT pendingWidth = 0;
    UINT pendingHeight = 0;

    // CPU breakdown of the submit path, averaged over a second.
    double waitMs = 0.0;
    double recordMs = 0.0;
    double presentMs = 0.0;
    int timingSamples = 0;

    // Frame pacing.
    //
    // Presenting with the default sync interval blocks until the vertical
    // blank, which serialises the CPU behind the display: the next frame
    // cannot even be recorded until the present returns, so the GPU goes
    // idle at the end of every frame and a frame that misses a single blank
    // drops to half rate. Instead the swap chain is presented without
    // vsync and the loop is paced against the display refresh period, which
    // keeps the pipeline full and the frame rate exact.
    double refreshHz = 0.0;
    LONGLONG qpcFrequency = 0;
    HANDLE paceTimer = nullptr;
    LONGLONG nextFrameDeadline = 0;

    bool CreateDevice();
    bool CreateSwapChain();
    bool CreateRenderTargets();

    void WaitForFrame();
    void WaitForGpu();
    void PaceFrame();
    void Resize(UINT newWidth, UINT newHeight);
    void RenderFrame(ImDrawData* drawData);
    void Shutdown();
};

static App g_app;
static ag3d::editor::EditorApp g_editor;

// ============================================================================
// ImGui SRV descriptor allocator (used for the font atlas / textures)
// ============================================================================
static void SrvAlloc(ImGui_ImplDX12_InitInfo* info,
                     D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                     D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
    App* app = static_cast<App*>(info->UserData);
    const UINT index = app->srvCursor % kSrvHeapSize;
    app->srvCursor = (app->srvCursor + 1) % kSrvHeapSize;

    D3D12_CPU_DESCRIPTOR_HANDLE cpu =
        app->srvHeap->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(index) * app->srvDescriptorSize;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu =
        app->srvHeap->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += static_cast<UINT64>(index) * app->srvDescriptorSize;

    if (outCpu)
        *outCpu = cpu;
    if (outGpu)
        *outGpu = gpu;
}

static void SrvFree(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE,
                    D3D12_GPU_DESCRIPTOR_HANDLE) {
    // The editor only ever holds the font atlas, so the tiny linear ring above
    // is sufficient and freeing is intentionally a no-op.
}

// ============================================================================
// Device / swap chain creation
// ============================================================================
bool App::CreateDevice() {
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        Log("ERROR: CreateDXGIFactory1 failed (hr=0x%08X)", static_cast<unsigned>(hr));
        return false;
    }

    // Pick the first hardware adapter that can create a D3D12 device at FL 11_0.
    // DXGI enumerates adapters in preference order, so adapter 0 is normally the
    // primary GPU; software adapters are skipped deliberately.
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    UINT adapterCount = 0;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        ++adapterCount;
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(adapter->GetDesc1(&desc))) {
            Log("   Adapter[%u]: GetDesc1 failed, skipped", i);
            adapter.Reset();
            continue;
        }

        char name[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name,
                            static_cast<int>(sizeof(name)), nullptr, nullptr);

        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            Log("   Adapter[%u]: %s (software, skipped)", i, name);
            adapter.Reset();
            continue;
        }

        HRESULT deviceHr = D3D12CreateDevice(adapter.Get(), kMinFeatureLevel,
                                             IID_PPV_ARGS(&device));
        if (SUCCEEDED(deviceHr)) {
            adapterName = name;
            Log("   Adapter[%u]: %s (selected)", i, adapterName.c_str());
            Log("   Feature level requested: 11_0");
            break;
        }

        Log("   Adapter[%u]: %s (D3D12CreateDevice hr=0x%08X)", i, name,
            static_cast<unsigned>(deviceHr));
        device.Reset();
        adapter.Reset();
    }

    if (!device) {
        // Universal fallback: the Windows Advanced Rasterization Platform.
        Microsoft::WRL::ComPtr<IDXGIAdapter> warp;
        HRESULT warpEnum = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp));
        if (SUCCEEDED(warpEnum)) {
            HRESULT warpHr = D3D12CreateDevice(warp.Get(), kMinFeatureLevel,
                                               IID_PPV_ARGS(&device));
            if (SUCCEEDED(warpHr)) {
                adapterName = "Microsoft Basic Render Driver (WARP)";
                Log("   Adapter: %s (fallback)", adapterName.c_str());
            } else {
                Log("   WARP adapter: D3D12CreateDevice hr=0x%08X",
                    static_cast<unsigned>(warpHr));
            }
        } else {
            Log("   EnumWarpAdapter failed (hr=0x%08X)", static_cast<unsigned>(warpEnum));
        }
    }

    if (!device) {
        // Last resort: let DXGI/D3D12 choose the default adapter itself. This
        // mirrors the canonical D3D12CreateDevice(nullptr, ...) path used by
        // the official samples and works even if enumeration is filtered.
        HRESULT nullHr = D3D12CreateDevice(nullptr, kMinFeatureLevel,
                                           IID_PPV_ARGS(&device));
        if (SUCCEEDED(nullHr)) {
            adapterName = "Default D3D12 adapter";
            Log("   Adapter: default D3D12 device (null adapter)");
        } else {
            Log("   Default device: D3D12CreateDevice hr=0x%08X (adapters seen: %u)",
                static_cast<unsigned>(nullHr), adapterCount);
        }
    }

    if (!device) {
        Log("ERROR: D3D12CreateDevice failed on every adapter (FL 11_0)");
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) {
        Log("ERROR: CreateCommandQueue failed (hr=0x%08X)", static_cast<unsigned>(hr));
        return false;
    }

    return true;
}

bool App::CreateSwapChain() {
    RECT client = {};
    GetClientRect(hwnd, &client);
    width = static_cast<UINT>(client.right - client.left);
    height = static_cast<UINT>(client.bottom - client.top);
    if (width == 0)
        width = 1600;
    if (height == 0)
        height = 900;

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.Format = kBackBufferFormat;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kBackBufferCount;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = 0;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapchain1;
    HRESULT hr = factory->CreateSwapChainForHwnd(queue.Get(), hwnd, &desc, nullptr,
                                                 nullptr, &swapchain1);
    if (FAILED(hr)) {
        Log("ERROR: CreateSwapChainForHwnd failed (hr=0x%08X)",
            static_cast<unsigned>(hr));
        return false;
    }
    hr = swapchain1.As(&swapchain);
    if (FAILED(hr)) {
        Log("ERROR: QueryInterface(IDXGISwapChain3) failed (hr=0x%08X)",
            static_cast<unsigned>(hr));
        return false;
    }

    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    // RTV descriptor heap.
    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
    rtvDesc.NumDescriptors = kBackBufferCount;
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    hr = device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&rtvHeap));
    if (FAILED(hr)) {
        Log("ERROR: CreateDescriptorHeap(RTV) failed (hr=0x%08X)",
            static_cast<unsigned>(hr));
        return false;
    }
    rtvDescriptorSize =
        device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    // Shader-visible SRV heap for ImGui textures.
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc = {};
    srvDesc.NumDescriptors = kSrvHeapSize;
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&srvHeap));
    if (FAILED(hr)) {
        Log("ERROR: CreateDescriptorHeap(SRV) failed (hr=0x%08X)",
            static_cast<unsigned>(hr));
        return false;
    }
    srvDescriptorSize = device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // One allocator per back buffer.
    for (UINT i = 0; i < kBackBufferCount; ++i) {
        hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            IID_PPV_ARGS(&allocators[i]));
        if (FAILED(hr)) {
            Log("ERROR: CreateCommandAllocator[%u] failed (hr=0x%08X)", i,
                static_cast<unsigned>(hr));
            return false;
        }
    }

    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                   allocators[0].Get(), nullptr,
                                   IID_PPV_ARGS(&cmdList));
    if (FAILED(hr)) {
        Log("ERROR: CreateCommandList failed (hr=0x%08X)", static_cast<unsigned>(hr));
        return false;
    }
    cmdList->Close();

    // Fence used to keep the CPU from running ahead of the GPU.
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) {
        Log("ERROR: CreateFence failed (hr=0x%08X)", static_cast<unsigned>(hr));
        return false;
    }
    fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!fenceEvent) {
        Log("ERROR: CreateEventW failed (error=%lu)", GetLastError());
        return false;
    }

    if (!CreateRenderTargets())
        return false;

    // Record the display refresh rate. The frame loop is paced against it so
    // that the output rate matches the display without the CPU having to
    // wait for the vertical blank inside Present.
    {
        LARGE_INTEGER frequency = {};
        if (QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0)
            qpcFrequency = frequency.QuadPart;

        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFOEXW monitorInfo = {};
        monitorInfo.cbSize = sizeof(monitorInfo);
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        if (monitor != nullptr &&
            GetMonitorInfoW(monitor, &monitorInfo) &&
            EnumDisplaySettingsW(monitorInfo.szDevice, ENUM_CURRENT_SETTINGS,
                                 &mode)) {
            double hz = static_cast<double>(mode.dmDisplayFrequency);
            if (hz > 1.0) {
                refreshHz = hz;
                Log("Display: %lux%lu @ %.1f Hz (refresh budget %.2f ms)",
                    mode.dmPelsWidth, mode.dmPelsHeight, hz, 1000.0 / hz);
            } else {
                Log("Display: %lux%lu @ (rate not reported)",
                    mode.dmPelsWidth, mode.dmPelsHeight);
            }
        }
        Log("Backbuffer: %ux%u", width, height);
    }

    // A high resolution waitable timer gives the pacing loop a sub
    // millisecond wake-up, which is what keeps the frame rate stable.
    paceTimer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
        TIMER_ALL_ACCESS);
    if (!paceTimer)
        paceTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

    frameIndex = swapchain->GetCurrentBackBufferIndex();
    gpuReady = true;
    return true;
}

bool App::CreateRenderTargets() {
    for (UINT i = 0; i < kBackBufferCount; ++i) {
        backBuffers[i].Reset();
        HRESULT hr = swapchain->GetBuffer(i, IID_PPV_ARGS(&backBuffers[i]));
        if (FAILED(hr)) {
            Log("ERROR: SwapChain::GetBuffer(%u) failed (hr=0x%08X)", i,
                static_cast<unsigned>(hr));
            return false;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE rtv =
            rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(i) * rtvDescriptorSize;
        device->CreateRenderTargetView(backBuffers[i].Get(), nullptr, rtv);
    }
    return true;
}

// ============================================================================
// Frame submission / presentation
// ============================================================================
void App::WaitForFrame() {
    if (!swapchain || !fence)
        return;

    frameIndex = swapchain->GetCurrentBackBufferIndex();
    if (fence->GetCompletedValue() < fenceValues[frameIndex]) {
        if (SUCCEEDED(fence->SetEventOnCompletion(fenceValues[frameIndex], fenceEvent)))
            WaitForSingleObject(fenceEvent, INFINITE);
    }
}

void App::WaitForGpu() {

    const UINT64 value = ++fenceCounter;
    if (FAILED(queue->Signal(fence.Get(), value)))
        return;
    if (fence->GetCompletedValue() < value) {
        if (FAILED(fence->SetEventOnCompletion(value, fenceEvent)))
            return;
        WaitForSingleObject(fenceEvent, INFINITE);
    }

    for (UINT i = 0; i < kBackBufferCount; ++i)
        fenceValues[i] = fenceCounter;
}

// Keeps the frame rate locked to the display refresh period.
//
// The swap chain is presented without vsync, so this is what limits the
// output rate. Sleeping on a high resolution waitable timer and spinning
// for the last fraction of a millisecond keeps the pacing accurate to well
// under a millisecond, which is what stops the frame times from drifting.
void App::PaceFrame() {
    if (refreshHz <= 1.0 || qpcFrequency <= 0)
        return;

    const LONGLONG period =
        static_cast<LONGLONG>(static_cast<double>(qpcFrequency) / refreshHz);
    if (period <= 0)
        return;

    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    if (nextFrameDeadline == 0) {
        nextFrameDeadline = now.QuadPart + period;
    } else {
        nextFrameDeadline += period;
    }

    LONGLONG remaining = nextFrameDeadline - now.QuadPart;
    if (remaining <= 0) {
        // The frame took longer than the refresh period: resynchronise
        // instead of trying to catch up with a burst of short frames.
        nextFrameDeadline = now.QuadPart + period;
        return;
    }

    // Sleep until close to the deadline, then spin for the remainder.
    const LONGLONG spinMargin = qpcFrequency / 2000; // 0.5 ms
    const LONGLONG sleepTicks = remaining - spinMargin;
    if (sleepTicks > 0 && paceTimer) {
        LARGE_INTEGER due = {};
        due.QuadPart = -sleepTicks;
        if (SetWaitableTimer(paceTimer, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(paceTimer, INFINITE);
    }
    do {
        QueryPerformanceCounter(&now);
    } while (now.QuadPart < nextFrameDeadline);
}

void App::Resize(UINT newWidth, UINT newHeight) {
    if (!gpuReady || !swapchain || newWidth == 0 || newHeight == 0)
        return;
    if (newWidth == width && newHeight == height)
        return;

    WaitForGpu();

    for (UINT i = 0; i < kBackBufferCount; ++i)
        backBuffers[i].Reset();

    HRESULT hr = swapchain->ResizeBuffers(kBackBufferCount, newWidth, newHeight,
                                          kBackBufferFormat, 0);
    if (FAILED(hr)) {
        Log("ERROR: ResizeBuffers(%ux%u) failed (hr=0x%08X)", newWidth, newHeight,
            static_cast<unsigned>(hr));
        return;
    }

    width = newWidth;
    height = newHeight;

    if (!CreateRenderTargets()) {
        deviceLost = true;
        return;
    }

    frameIndex = swapchain->GetCurrentBackBufferIndex();
}

void App::RenderFrame(ImDrawData* drawData) {
    // Per-frame traces are opt-in: formatting six trace lines every frame is
    // pure overhead in the shipping build.
    const bool verbose = LogVerboseEnabled();
    const auto waitStart = std::chrono::steady_clock::now();
    if (verbose)
        Log("RenderFrame: START frame=%u gpuReady=%d deviceLost=%d", frameIndex, gpuReady, deviceLost);
    if (!gpuReady || deviceLost) {
        Log("RenderFrame: EARLY RETURN gpuReady=%d deviceLost=%d", gpuReady, deviceLost);
        return;
    }

    WaitForFrame();
    const auto waitEnd = std::chrono::steady_clock::now();
    if (verbose)
        Log("RenderFrame: after WaitForFrame");

    // The screenshot copy was recorded in the previous frame, so the fence
    // above has already waited for the GPU to finish it.
    if (screenshotPending) {
        SaveScreenshot();
        screenshotPending = false;
    }

    ID3D12CommandAllocator* allocator = allocators[frameIndex].Get();
    HRESULT hrAlloc = allocator->Reset();
    HRESULT hrReset = cmdList->Reset(allocator, nullptr);
    if (FAILED(hrAlloc) || FAILED(hrReset)) {
        Log("ERROR: Command list reset failed for frame %u (alloc=0x%08X reset=0x%08X)", frameIndex, static_cast<unsigned>(hrAlloc), static_cast<unsigned>(hrReset));
        deviceLost = true;
        return;
    }
    if (verbose)
        Log("RenderFrame: cmdList reset OK");

    D3D12_RESOURCE_BARRIER barrierToTarget = {};
    barrierToTarget.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrierToTarget.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrierToTarget.Transition.pResource = backBuffers[frameIndex].Get();
    barrierToTarget.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrierToTarget.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrierToTarget.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmdList->ResourceBarrier(1, &barrierToTarget);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(frameIndex) * rtvDescriptorSize;
    cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

    // Dark slate #141418 (20, 20, 24).
    const float clearColor[4] = {20.0f / 255.0f, 20.0f / 255.0f, 24.0f / 255.0f,
                                 1.0f};
    cmdList->ClearRenderTargetView(rtv, clearColor, 0, nullptr);

    ID3D12DescriptorHeap* heaps[] = {srvHeap.Get()};
    cmdList->SetDescriptorHeaps(1, heaps);

    // 3D scene first (it clears to the sky colour and writes depth), then the
    // ImGui interface is composited on top with opaque panels.
    if (verbose)
        Log("RenderFrame: BEFORE g_editor.Render3D");
    g_editor.Render3D(cmdList.Get(), backBuffers[frameIndex].Get(), rtv, frameIndex);
    if (verbose)
        Log("RenderFrame: AFTER g_editor.Render3D");

    // Check for device removed after editor rendering
    if (device) {
        HRESULT reason = device->GetDeviceRemovedReason();
        if (FAILED(reason)) {
            Log("ERROR: Device removed after editor Render3D (reason=0x%08X)", static_cast<unsigned>(reason));
            deviceLost = true;
            return;
        }
    }

    if (drawData && drawData->CmdListsCount > 0)
        ImGui_ImplDX12_RenderDrawData(drawData, cmdList.Get());

    // Optional screenshot: the finished back buffer is copied into a staging
    // texture that is written to disk in the next frame, once the GPU is done
    // with it.
    ++framesRendered;
    if (!screenshotPath.empty() && framesRendered == screenshotFrame) {
        const D3D12_RESOURCE_DESC backDesc =
            backBuffers[frameIndex]->GetDesc();
        if (!screenshotReadback) {
            // A readback heap only accepts buffers, so the back buffer is
            // copied into a plain buffer with a placed footprint.
            device->GetCopyableFootprints(&backDesc, 0, 1, 0,
                                          &screenshotFootprint, nullptr,
                                          nullptr, &screenshotBytes);
            D3D12_HEAP_PROPERTIES heap = {};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC desc = {};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = screenshotBytes;
            desc.Height = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_UNKNOWN;
            desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            desc.Flags = D3D12_RESOURCE_FLAG_NONE;
            const HRESULT shotHr = device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&screenshotReadback));
            if (SUCCEEDED(shotHr)) {
                screenshotPending = true;
            } else {
                Log("ERROR: screenshot staging buffer creation failed "
                    "(hr=0x%08X bytes=%llu)",
                    static_cast<unsigned>(shotHr),
                    static_cast<unsigned long long>(screenshotBytes));
            }
        } else {
            screenshotPending = true;
        }
        if (screenshotPending) {
            D3D12_RESOURCE_BARRIER toCopy = {};
            toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            toCopy.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            toCopy.Transition.pResource = backBuffers[frameIndex].Get();
            toCopy.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmdList->ResourceBarrier(1, &toCopy);
            D3D12_TEXTURE_COPY_LOCATION destination = {};
            destination.pResource = screenshotReadback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = screenshotFootprint;
            D3D12_TEXTURE_COPY_LOCATION origin = {};
            origin.pResource = backBuffers[frameIndex].Get();
            origin.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            origin.SubresourceIndex = 0;
            cmdList->CopyTextureRegion(&destination, 0, 0, 0, &origin, nullptr);
            D3D12_RESOURCE_BARRIER back = toCopy;
            back.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            back.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            cmdList->ResourceBarrier(1, &back);
        }
    }

    D3D12_RESOURCE_BARRIER barrierToPresent = {};
    barrierToPresent.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrierToPresent.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrierToPresent.Transition.pResource = backBuffers[frameIndex].Get();
    barrierToPresent.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrierToPresent.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrierToPresent.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmdList->ResourceBarrier(1, &barrierToPresent);

    const HRESULT hrClose = cmdList->Close();
    if (FAILED(hrClose)) {
        Log("ERROR: Command list close failed (hr=0x%08X removed=0x%08X)",
            static_cast<unsigned>(hrClose),
            static_cast<unsigned>(device ? device->GetDeviceRemovedReason() : 0));
        deviceLost = true;
        return;
    }

    ID3D12CommandList* lists[] = {cmdList.Get()};
    queue->ExecuteCommandLists(1, lists);
    const auto recordEnd = std::chrono::steady_clock::now();

    // Check for device removed after GPU work
    if (device) {
        HRESULT reason = device->GetDeviceRemovedReason();
        if (FAILED(reason)) {
            Log("ERROR: Device removed after ExecuteCommandLists (reason=0x%08X)", static_cast<unsigned>(reason));
            deviceLost = true;
            return;
        }
    }

    // The swap chain is presented without vsync; the main loop paces the
    // frame rate against the display refresh period instead. Presenting with
    // the sync interval would block here until the vertical blank, which
    // serialises the CPU behind the display and leaves the GPU idle at the
    // end of every frame.
    const HRESULT hr = swapchain->Present(0, 0);
    const auto presentEnd = std::chrono::steady_clock::now();
    if (FAILED(hr)) {
        Log("ERROR: Present failed (hr=0x%08X)", static_cast<unsigned>(hr));
        deviceLost = true;
        return;
    }

    waitMs += std::chrono::duration<double, std::milli>(waitEnd - waitStart)
                   .count();
    recordMs += std::chrono::duration<double, std::milli>(presentEnd - waitEnd)
                     .count();
    presentMs += std::chrono::duration<double, std::milli>(presentEnd - recordEnd)
                      .count();
    if (++timingSamples >= 60) {
        Log("SUBMIT wait=%.2fms record=%.2fms present=%.2fms",
            waitMs / timingSamples, recordMs / timingSamples,
            presentMs / timingSamples);
        waitMs = 0.0;
        recordMs = 0.0;
        presentMs = 0.0;
        timingSamples = 0;
    }

    const UINT64 value = ++fenceCounter;
    if (FAILED(queue->Signal(fence.Get(), value))) {
        Log("ERROR: Queue::Signal failed");
        deviceLost = true;
        return;
    }
    fenceValues[frameIndex] = value;
    frameIndex = swapchain->GetCurrentBackBufferIndex();
}

// ============================================================================
// Screenshot capture
// ============================================================================
//
// The staging texture holds the back buffer in its native R8G8B8A8 layout.
// The file is written as an uncompressed 24 bit Windows bitmap, which every
// image tool reads and which needs no third party encoder.
void App::SaveScreenshot() {
    if (!screenshotReadback)
        return;

    void* mapped = nullptr;
    const D3D12_RANGE noRead = {0, 0};
    if (FAILED(screenshotReadback->Map(0, &noRead, &mapped)) || !mapped) {
        Log("ERROR: screenshot readback mapping failed");
        return;
    }

    const UINT imageWidth = static_cast<UINT>(screenshotFootprint.Footprint.Width);
    const UINT imageHeight = static_cast<UINT>(screenshotFootprint.Footprint.Height);
    const UINT rowPitch = screenshotFootprint.Footprint.RowPitch;
    const auto* source = static_cast<const unsigned char*>(mapped) +
                         screenshotFootprint.Offset;

    // The bitmap rows are padded to a four byte boundary and stored bottom up.
    const UINT bmpRowPitch = ((imageWidth * 3u) + 3u) & ~3u;
    const UINT64 pixelBytes = static_cast<UINT64>(bmpRowPitch) * imageHeight;
    const UINT64 fileSize = 54ull + pixelBytes;

    std::ofstream file(screenshotPath, std::ios::binary | std::ios::trunc);
    if (!file) {
        Log("ERROR: screenshot file '%s' could not be opened",
            screenshotPath.c_str());
        screenshotReadback->Unmap(0, nullptr);
        return;
    }

    auto putU16 = [&file](std::uint16_t value) {
        const unsigned char bytes[2] = {static_cast<unsigned char>(value & 0xFF),
                                        static_cast<unsigned char>((value >> 8) & 0xFF)};
        file.write(reinterpret_cast<const char*>(bytes), 2);
    };
    auto putU32 = [&file](std::uint32_t value) {
        const unsigned char bytes[4] = {
            static_cast<unsigned char>(value & 0xFF),
            static_cast<unsigned char>((value >> 8) & 0xFF),
            static_cast<unsigned char>((value >> 16) & 0xFF),
            static_cast<unsigned char>((value >> 24) & 0xFF)};
        file.write(reinterpret_cast<const char*>(bytes), 4);
    };

    file.write("BM", 2);
    putU32(static_cast<std::uint32_t>(fileSize));
    putU32(0);
    putU32(54);
    putU32(40);
    putU32(static_cast<std::uint32_t>(imageWidth));
    putU32(static_cast<std::uint32_t>(imageHeight));
    putU16(1);
    putU16(24);
    putU32(0);
    putU32(static_cast<std::uint32_t>(pixelBytes));
    putU32(2835);
    putU32(2835);
    putU32(0);
    putU32(0);

    std::vector<unsigned char> row(bmpRowPitch, 0);
    for (UINT y = 0; y < imageHeight; ++y) {
        // The staging texture is top down, the bitmap is bottom up.
        const unsigned char* src =
            source + static_cast<size_t>(imageHeight - 1 - y) * rowPitch;
        for (UINT x = 0; x < imageWidth; ++x) {
            row[x * 3 + 0] = src[x * 4 + 2]; // blue
            row[x * 3 + 1] = src[x * 4 + 1]; // green
            row[x * 3 + 2] = src[x * 4 + 0]; // red
        }
        file.write(reinterpret_cast<const char*>(row.data()),
                   static_cast<std::streamsize>(bmpRowPitch));
    }

    file.close();
    screenshotReadback->Unmap(0, nullptr);
    Log("Screenshot saved: %s (%ux%u)", screenshotPath.c_str(), imageWidth,
        imageHeight);
}

void App::Shutdown() {
    if (device && queue && fence)
        WaitForGpu();

    if (imguiDx12) {
        ImGui_ImplDX12_Shutdown();
        imguiDx12 = false;
    }
    if (imguiWin32) {
        ImGui_ImplWin32_Shutdown();
        imguiWin32 = false;
    }
    if (imguiContext) {
        ImGui::DestroyContext();
        imguiContext = false;
    }

    backBuffers[0].Reset();
    backBuffers[1].Reset();
    cmdList.Reset();
    for (UINT i = 0; i < kBackBufferCount; ++i)
        allocators[i].Reset();
    fence.Reset();
    srvHeap.Reset();
    rtvHeap.Reset();
    swapchain.Reset();
    queue.Reset();
    device.Reset();
    factory.Reset();

    if (fenceEvent) {
        CloseHandle(fenceEvent);
        fenceEvent = nullptr;
    }
    if (paceTimer) {
        CloseHandle(paceTimer);
        paceTimer = nullptr;
    }

    gpuReady = false;
}

// ============================================================================
// World editor UI
// ============================================================================
static void ApplyEditorStyle() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowRounding = 3.0f;
    style.ChildRounding = 3.0f;
    style.FrameRounding = 3.0f;
    style.GrabRounding = 3.0f;
    style.PopupRounding = 3.0f;
    style.ScrollbarRounding = 3.0f;
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.WindowPadding = ImVec2(10.0f, 10.0f);
    style.FramePadding = ImVec2(8.0f, 4.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = ImVec4(0.86f, 0.86f, 0.88f, 1.00f);
    colors[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.50f, 0.55f, 1.00f);
    colors[ImGuiCol_WindowBg] = ImVec4(0.078f, 0.078f, 0.094f, 1.00f);
    colors[ImGuiCol_ChildBg] = ImVec4(0.063f, 0.063f, 0.075f, 1.00f);
    colors[ImGuiCol_PopupBg] = ImVec4(0.10f, 0.10f, 0.12f, 1.00f);
    colors[ImGuiCol_Border] = ImVec4(0.20f, 0.20f, 0.24f, 1.00f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.13f, 0.16f, 1.00f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.18f, 0.22f, 1.00f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.22f, 0.27f, 1.00f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.09f, 0.09f, 0.11f, 1.00f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.12f, 0.12f, 0.15f, 1.00f);
    colors[ImGuiCol_MenuBarBg] = ImVec4(0.10f, 0.10f, 0.12f, 1.00f);
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.06f, 0.06f, 0.07f, 1.00f);
    colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.28f, 0.28f, 0.33f, 1.00f);
    colors[ImGuiCol_CheckMark] = ImVec4(0.95f, 0.62f, 0.28f, 1.00f);
    colors[ImGuiCol_SliderGrab] = ImVec4(0.85f, 0.52f, 0.22f, 1.00f);
    colors[ImGuiCol_SliderGrabActive] = ImVec4(0.95f, 0.62f, 0.28f, 1.00f);
    colors[ImGuiCol_Button] = ImVec4(0.20f, 0.20f, 0.25f, 1.00f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.85f, 0.52f, 0.22f, 0.45f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.85f, 0.52f, 0.22f, 0.65f);
    colors[ImGuiCol_Header] = ImVec4(0.85f, 0.52f, 0.22f, 0.35f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.85f, 0.52f, 0.22f, 0.50f);
    colors[ImGuiCol_HeaderActive] = ImVec4(0.85f, 0.52f, 0.22f, 0.65f);
    colors[ImGuiCol_Separator] = ImVec4(0.20f, 0.20f, 0.24f, 1.00f);
    colors[ImGuiCol_ResizeGrip] = ImVec4(0.85f, 0.52f, 0.22f, 0.25f);
    colors[ImGuiCol_Tab] = ImVec4(0.11f, 0.11f, 0.13f, 1.00f);
    colors[ImGuiCol_TabHovered] = ImVec4(0.85f, 0.52f, 0.22f, 0.40f);
}

struct WorldEditorUI {
    struct OutlinerItem {
        const char* name;
        const char* kind;
    };

    bool showOutliner = true;
    bool showInspector = true;
    bool showConsole = true;
    bool showAbout = false;

    int selected = 0;
    int renderMode = 0;
    float position[3] = {0.0f, 0.0f, 0.0f};
    float rotation[3] = {0.0f, 0.0f, 0.0f};
    float scale[3] = {1.0f, 1.0f, 1.0f};
    float sunAngle = 35.0f;
    float exposure = 1.0f;
    bool wireframe = false;
    bool showGrid = true;

    static constexpr int kItemCount = 6;

    void DrawMenuBar(App& app) {
        if (!ImGui::BeginMainMenuBar())
            return;

        if (ImGui::BeginMenu("File")) {
            ImGui::MenuItem("New Scene", "Ctrl+N");
            ImGui::MenuItem("Open Scene...", "Ctrl+O");
            ImGui::MenuItem("Save Scene", "Ctrl+S");
            ImGui::Separator();
            if (ImGui::MenuItem("Exit", "Alt+F4"))
                PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            ImGui::MenuItem("Undo", "Ctrl+Z");
            ImGui::MenuItem("Redo", "Ctrl+Y");
            ImGui::Separator();
            ImGui::MenuItem("Editor Preferences...");
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("World Outliner", nullptr, &showOutliner);
            ImGui::MenuItem("Inspector", nullptr, &showInspector);
            ImGui::MenuItem("Console", nullptr, &showConsole);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("About AG3D Editor"))
                showAbout = true;
            ImGui::EndMenu();
        }

        char status[128];
        snprintf(status, sizeof(status), "%.0f FPS  |  %.2f ms  |  DirectX 12",
                 ImGui::GetIO().Framerate, 1000.0f / ImGui::GetIO().Framerate);
        const float textWidth = ImGui::CalcTextSize(status).x;
        const float x = ImGui::GetWindowWidth() - textWidth - 16.0f;
        if (x > ImGui::GetCursorPosX()) {
            ImGui::SameLine(x);
            ImGui::TextDisabled("%s", status);
        } else {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", status);
        }

        ImGui::EndMainMenuBar();
    }

    void DrawOutliner(const ImVec2& pos, const ImVec2& size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("World Outliner", &showOutliner,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

        ImGui::TextDisabled("Scene Collection");
        ImGui::Separator();

        static const OutlinerItem items[kItemCount] = {
            {"Directional Light", "Light"},
            {"Sky Atmosphere", "Environment"},
            {"Player Start", "Gameplay"},
            {"World Terrain", "Terrain"},
            {"Ocean", "Water"},
            {"Warehouse_A", "Static Mesh"},
        };

        for (int i = 0; i < kItemCount; ++i) {
            ImGui::PushID(i);
            const bool isSelected = (selected == i);
            const float selectableWidth =
                ImGui::GetContentRegionAvail().x - 64.0f;
            if (ImGui::Selectable(items[i].name, isSelected, 0,
                                  ImVec2(selectableWidth > 40.0f ? selectableWidth : 0.0f,
                                         0.0f)))
                selected = i;
            ImGui::SameLine();
            ImGui::TextDisabled("%s", items[i].kind);
            ImGui::PopID();
        }

        ImGui::End();
    }

    void DrawInspector(const ImVec2& pos, const ImVec2& size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("Inspector", &showInspector,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

        static const OutlinerItem items[kItemCount] = {
            {"Directional Light", "Light"},
            {"Sky Atmosphere", "Environment"},
            {"Player Start", "Gameplay"},
            {"World Terrain", "Terrain"},
            {"Ocean", "Water"},
            {"Warehouse_A", "Static Mesh"},
        };

        ImGui::Text("%s", items[selected].name);
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", items[selected].kind);
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::DragFloat3("Position", position, 0.1f);
            ImGui::DragFloat3("Rotation", rotation, 0.5f);
            ImGui::DragFloat3("Scale", scale, 0.01f, 0.01f, 100.0f);
        }

        if (ImGui::CollapsingHeader("Environment", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat("Sun Angle", &sunAngle, 0.0f, 360.0f, "%.1f deg");
            ImGui::SliderFloat("Exposure", &exposure, 0.1f, 3.0f, "%.2f");
        }

        if (ImGui::CollapsingHeader("Rendering", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Combo("Shading", &renderMode, "Lit\0Unlit\0Normals\0");
            ImGui::Checkbox("Wireframe", &wireframe);
            ImGui::Checkbox("Show Grid", &showGrid);
        }

        ImGui::End();
    }

    void DrawViewport(const ImVec2& pos, const ImVec2& size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("Scene", nullptr,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

        ImGui::Button("Select");
        ImGui::SameLine();
        ImGui::Button("Move");
        ImGui::SameLine();
        ImGui::Button("Rotate");
        ImGui::SameLine();
        ImGui::Button("Scale");
        ImGui::SameLine();
        ImGui::TextDisabled("|  Perspective  |  %s",
                            wireframe ? "Wireframe" : "Shaded");
        ImGui::Separator();

        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        ImDrawList* draw = ImGui::GetWindowDrawList();

        if (avail.x > 4.0f && avail.y > 4.0f) {
            const ImVec2 max(origin.x + avail.x, origin.y + avail.y);
            draw->AddRectFilled(origin, max, IM_COL32(20, 20, 24, 255));

            if (showGrid) {
                const ImVec2 center(origin.x + avail.x * 0.5f,
                                    origin.y + avail.y * 0.5f);
                const ImU32 minor = IM_COL32(52, 52, 62, 255);
                const ImU32 major = IM_COL32(72, 72, 86, 255);
                const float step = 40.0f;

                for (float x = center.x; x < max.x; x += step)
                    draw->AddLine(ImVec2(x, origin.y), ImVec2(x, max.y), minor);
                for (float x = center.x - step; x > origin.x; x -= step)
                    draw->AddLine(ImVec2(x, origin.y), ImVec2(x, max.y), minor);
                for (float y = center.y; y < max.y; y += step)
                    draw->AddLine(ImVec2(origin.x, y), ImVec2(max.x, y), minor);
                for (float y = center.y - step; y > origin.y; y -= step)
                    draw->AddLine(ImVec2(origin.x, y), ImVec2(max.x, y), minor);

                draw->AddLine(ImVec2(origin.x, center.y), ImVec2(max.x, center.y), major);
                draw->AddLine(ImVec2(center.x, origin.y), ImVec2(center.x, max.y), major);

                // Simple axis gizmo.
                draw->AddLine(ImVec2(center.x, center.y), ImVec2(center.x + 90.0f, center.y),
                              IM_COL32(220, 80, 80, 255), 1.5f);
                draw->AddLine(ImVec2(center.x, center.y), ImVec2(center.x, center.y - 90.0f),
                              IM_COL32(90, 200, 90, 255), 1.5f);
                draw->AddCircleFilled(center, 3.0f, IM_COL32(224, 138, 60, 255));
            }

            draw->AddRect(origin, max, IM_COL32(60, 60, 72, 255));
            draw->AddText(ImVec2(origin.x + 14.0f, origin.y + 12.0f),
                          IM_COL32(190, 190, 200, 220), "AG3D World Editor");
            draw->AddText(ImVec2(origin.x + 14.0f, origin.y + 30.0f),
                          IM_COL32(130, 130, 145, 220),
                          "Scene is empty - select an entity to begin.");

            char viewportInfo[128];
            snprintf(viewportInfo, sizeof(viewportInfo), "%u x %u  |  #141418",
                     g_app.width, g_app.height);
            draw->AddText(ImVec2(origin.x + 14.0f, max.y - 26.0f),
                          IM_COL32(130, 130, 145, 220), viewportInfo);
        }

        ImGui::End();
    }

    void DrawConsole(const ImVec2& pos, const ImVec2& size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("Console", &showConsole,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

        ImGuiIO& io = ImGui::GetIO();
        ImGui::Text("FPS %.1f (%.2f ms)", io.Framerate, 1000.0f / io.Framerate);
        ImGui::SameLine(220.0f);
        ImGui::Text("Frame %u x %u", g_app.width, g_app.height);
        ImGui::SameLine(430.0f);
        ImGui::Text("Vertices %d", io.MetricsRenderVertices);
        ImGui::Separator();

        ImGui::BeginChild("##log", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
        ImGui::TextDisabled("[info] Renderer initialized (DirectX 12)");
        ImGui::TextDisabled("[info] ImGui context ready");
        ImGui::TextDisabled("[info] World streamer idle");
        ImGui::TextDisabled("[info] Adapter: %s", g_app.adapterName.c_str());
        ImGui::TextDisabled("[info] Ready.");
        ImGui::EndChild();

        ImGui::End();
    }

    void Draw(App& app) {
        DrawMenuBar(app);

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const ImVec2 origin = viewport->WorkPos;
        const ImVec2 area = viewport->WorkSize;

        const float leftWidth = 300.0f;
        const float rightWidth = 340.0f;
        float centerWidth = area.x - leftWidth - rightWidth;
        if (centerWidth < 320.0f)
            centerWidth = 320.0f;

        const float consoleHeight = 190.0f;
        float centerHeight = area.y - consoleHeight;
        if (centerHeight < 200.0f)
            centerHeight = area.y * 0.6f;

        if (showOutliner)
            DrawOutliner(origin, ImVec2(leftWidth, area.y));

        if (showInspector)
            DrawInspector(ImVec2(origin.x + area.x - rightWidth, origin.y),
                          ImVec2(rightWidth, area.y));

        DrawViewport(ImVec2(origin.x + leftWidth, origin.y),
                     ImVec2(centerWidth, centerHeight));

        if (showConsole)
            DrawConsole(ImVec2(origin.x + leftWidth, origin.y + centerHeight),
                        ImVec2(centerWidth, consoleHeight));

        if (showAbout) {
            ImGui::OpenPopup("About AG3D Editor");
            showAbout = false;
        }
        if (ImGui::BeginPopupModal("About AG3D Editor", nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("AG3D World Editor");
            ImGui::Separator();
            ImGui::Text("Win32 + DirectX 12 + Dear ImGui");
            ImGui::Text("GPU: %s", app.adapterName.c_str());
            ImGui::Spacing();
            if (ImGui::Button("Close", ImVec2(120.0f, 0.0f)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
};

static WorldEditorUI g_ui;

// ============================================================================
// Window procedure
// ============================================================================
static LRESULT WINAPI EditorWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_app.imguiWin32 &&
        ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
        return 1;

    switch (msg) {
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            g_app.pendingWidth = static_cast<UINT>(LOWORD(lParam));
            g_app.pendingHeight = static_cast<UINT>(HIWORD(lParam));
        }
        return 0;

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0u) == SC_KEYMENU) // Disable the Alt menu activation.
            return 0;
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace ag3d

// ============================================================================
// Entry point
// ============================================================================
namespace ag3d {

// Captures the call stack of a fatal exception. The Windows heap raises
// STATUS_HEAP_CORRUPTION as a regular exception, so a vectored handler sees
// it before the process is torn down.
extern "C" USHORT WINAPI CaptureStackBackTrace(DWORD framesToSkip,
                                               DWORD framesToCapture,
                                               PVOID* frames,
                                               PULONG context);

static LONG WINAPI CrashVectoredHandler(EXCEPTION_POINTERS* info) {
    if (!info || !info->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;
    const EXCEPTION_RECORD* record = info->ExceptionRecord;
    char buffer[4096] = {};
    int written = _snprintf_s(buffer, sizeof(buffer), _TRUNCATE,
                              "VEXCEPTION code=0x%08X address=%p flags=0x%08X\n",
                              record->ExceptionCode, record->ExceptionAddress,
                              record->ExceptionFlags);
    void* frames[48] = {};
    const USHORT captured = CaptureStackBackTrace(0, 48, frames, nullptr);
    // Resolve the frames against the program database next to the
    // executable. Without names and line numbers the trace is guesswork.
    const HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES);
    const BOOL symbolsReady = SymInitialize(process, nullptr, TRUE);
    for (USHORT i = 0; i < captured && written > 0 &&
                       written < static_cast<int>(sizeof(buffer)) - 400; ++i) {
        HMODULE module = nullptr;
        unsigned long long offset = 0;
        char moduleName[MAX_PATH] = {};
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(frames[i]), &module)) {
            offset = reinterpret_cast<unsigned long long>(frames[i]) -
                     reinterpret_cast<unsigned long long>(module);
            GetModuleFileNameA(module, moduleName, MAX_PATH);
        }
        char symbolName[MAX_SYM_NAME] = {};
        char sourceFile[MAX_PATH] = {};
        unsigned lineNumber = 0;
        if (symbolsReady) {
            SYMBOL_INFO_PACKAGE package = {};
            package.si.SizeOfStruct = sizeof(SYMBOL_INFO);
            package.si.MaxNameLen = MAX_SYM_NAME;
            DWORD64 displacement = 0;
            if (SymFromAddr(process,
                            reinterpret_cast<DWORD64>(frames[i]), &displacement,
                            &package.si)) {
                _snprintf_s(symbolName, sizeof(symbolName), _TRUNCATE, "%s",
                            package.si.Name);
            }
            IMAGEHLP_LINE64 line = {};
            line.SizeOfStruct = sizeof(line);
            DWORD lineDisplacement = 0;
            if (SymGetLineFromAddr64(process,
                                     reinterpret_cast<DWORD64>(frames[i]),
                                     &lineDisplacement, &line) &&
                line.FileName) {
                _snprintf_s(sourceFile, sizeof(sourceFile), _TRUNCATE, "%s",
                            line.FileName);
                lineNumber = line.LineNumber;
            }
        }
        // _snprintf_s returns -1 on truncation; adding it unchecked made
        // `written` negative and `sizeof(buffer) - written` wrap to a huge
        // size_t -> stack overflow inside the crash handler itself.
        const int n = _snprintf_s(buffer + written,
                                  sizeof(buffer) - static_cast<size_t>(written),
                                  _TRUNCATE, "  frame[%u] %s+0x%llX %s %s:%u\n", i,
                                  moduleName, offset, symbolName, sourceFile,
                                  lineNumber);
        if (n < 0)
            break;  // buffer full: stop appending frames
        written += n;
    }
    if (symbolsReady)
        SymCleanup(process);
    std::ofstream diag("F:/AG3D/Release/editor_crash.txt", std::ios::trunc);
    diag << buffer;
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace ag3d

int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    using namespace ag3d;

    LogOpen();
    Log("1. WinMain entered");
    AddVectoredExceptionHandler(1, CrashVectoredHandler);

    // Crash diagnostics. A heap corruption or an access violation inside the
    // renderer is hard to place without a debugger, so the faulting address
    // and a short stack trace are written to the log before the process dies.
    SetUnhandledExceptionFilter([](struct _EXCEPTION_POINTERS* info) -> LONG {
        char line[512] = {};
        void* fault = nullptr;
        unsigned int code = 0;
        if (info && info->ExceptionRecord) {
            fault = info->ExceptionRecord->ExceptionAddress;
            code = info->ExceptionRecord->ExceptionCode;
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                        "CRASH: exception=0x%08X address=%p",
                        code, fault);
        } else {
            _snprintf_s(line, sizeof(line), _TRUNCATE,
                        "CRASH: exception=0x%08X (no record)", code);
        }
        LogError("%s", line);
        // Module relative offset of the faulting address: with a program
        // database next to the executable this is enough to name the frame.
        if (fault) {
            HMODULE module = nullptr;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    reinterpret_cast<LPCWSTR>(fault), &module)) {
                char moduleName[MAX_PATH] = {};
                GetModuleFileNameA(module, moduleName, MAX_PATH);
                const auto offset = reinterpret_cast<const char*>(fault) -
                                    reinterpret_cast<const char*>(module);
                LogError("CRASH: module=%s offset=0x%llX", moduleName,
                         static_cast<unsigned long long>(offset));
            }
        }
        LogFlush();
        return EXCEPTION_EXECUTE_HANDLER;
    });

    g_app.hinstance = hInstance;

    auto fatal = [](const char* message) -> int {
        Log("FATAL: %s", message);
        // Drain the GPU before touching editor resources: Shutdown() unmaps
        // upload heaps and releases D3D12 objects, which is undefined while a
        // frame is still in flight (previously surfaced as 0xC0000374).
        g_app.WaitForGpu();
        g_editor.Shutdown();
        g_app.Shutdown();
        LogClose();
        MessageBoxA(g_app.hwnd, message, "AG3D Editor Error",
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return 1;
    };

    ImGui_ImplWin32_EnableDpiAwareness();

    // ---- Window class -----------------------------------------------------
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = EditorWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = L"AG3DEditorWindowClass";

    if (!RegisterClassExW(&wc))
        return fatal("Failed to register the editor window class.");

    RECT rect = {0, 0, 1600, 900};
    AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);

    wchar_t windowTitle[256];
    const char buildTime[] = "AG3D Editor - Built " __DATE__ " " __TIME__;
    int len = MultiByteToWideChar(CP_UTF8, 0, buildTime, -1, nullptr, 0);
    MultiByteToWideChar(CP_UTF8, 0, buildTime, -1, windowTitle, len);

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, windowTitle,
        WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, hInstance,
        nullptr);
    if (!hwnd)
        return fatal("Failed to create the editor window.");

    g_app.hwnd = hwnd;

    ShowWindow(hwnd, SW_SHOWMAXIMIZED);
    SetForegroundWindow(hwnd);
    UpdateWindow(hwnd);

    // Dark title bar (Windows 10 1809+ / Windows 11). Purely cosmetic.
    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkMode,
                          sizeof(darkMode));

    Log("2. Window created");

    // ---- DirectX 12 -------------------------------------------------------
    if (!g_app.CreateDevice())
        return fatal("DirectX 12 device creation failed (feature level 11_0).");
    Log("3. D3D12 device created");

    if (!g_app.CreateSwapChain())
        return fatal("DirectX 12 swap chain creation failed.");
    Log("4. SwapChain created");

    // ---- Dear ImGui -------------------------------------------------------
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    g_app.imguiContext = true;

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr; // The editor layout is computed every frame.
    ApplyEditorStyle();

    if (!ImGui_ImplWin32_Init(hwnd))
        return fatal("ImGui Win32 backend initialization failed.");
    g_app.imguiWin32 = true;

    ImGui_ImplDX12_InitInfo initInfo = {};
    initInfo.Device = g_app.device.Get();
    initInfo.CommandQueue = g_app.queue.Get();
    initInfo.NumFramesInFlight = static_cast<int>(kBackBufferCount);
    initInfo.RTVFormat = kBackBufferFormat;
    initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
    initInfo.UserData = &g_app;
    initInfo.SrvDescriptorHeap = g_app.srvHeap.Get();
    initInfo.SrvDescriptorAllocFn = SrvAlloc;
    initInfo.SrvDescriptorFreeFn = SrvFree;

    if (!ImGui_ImplDX12_Init(&initInfo))
        return fatal("ImGui DirectX 12 backend initialization failed.");
    g_app.imguiDx12 = true;

    // ---- Editor application ----------------------------------------------
    ag3d::editor::GpuServices services;
    services.device = g_app.device.Get();
    services.srvHeap = g_app.srvHeap.Get();
    services.srvDescriptorSize = g_app.srvDescriptorSize;
    services.srvCursor = &g_app.srvCursor;
    services.srvCapacity = kSrvHeapSize;
    services.rtvFormat = kBackBufferFormat;
    services.queue = g_app.queue.Get();
    services.fence = g_app.fence.Get();

    if (!g_editor.Initialize(services, hwnd, g_app.width, g_app.height)) {
        Log("ERROR: editor initialization failed: %s", g_editor.LastError().c_str());
        return fatal("Editor scene/renderer initialization failed. See editor_log.txt.");
    }
    Log("5b. Editor scene, landscape and water systems ready");

    Log("5. ImGui initialized");
    Log("   Render target: 0x%08X (dark slate #141418)", 0x141418);

    // Optional screenshot: AG3D_SCREENSHOT=<file.bmp> writes the finished
    // back buffer to disk once the scene has settled.
    if (const char* shot = std::getenv("AG3D_SCREENSHOT")) {
        if (*shot) {
            g_app.screenshotPath = shot;
            Log("Screenshot capture armed: %s", shot);
        }
    }
    if (const char* shotFrame = std::getenv("AG3D_SCREENSHOT_FRAME")) {
        const long f = std::atol(shotFrame);
        if (f > 0)
            g_app.screenshotFrame = static_cast<UINT>(f);
    }

    Log("6. Entering main loop");

    // ---- Main loop --------------------------------------------------------
    bool running = true;
    int frameCount = 0;
    int logFlushCounter = 0;
    // Headless harness: AG3D_QUIT_AFTER=<frames> — parsed once at startup,
    // not via std::getenv on every frame.
    long quitAfterLimit = 0;
    if (const char* quitAfter = std::getenv("AG3D_QUIT_AFTER")) {
        const long limit = std::atol(quitAfter);
        if (limit > 0)
            quitAfterLimit = limit;
    }
    // CPU breakdown of the frame. The GPU timestamps in the renderer only
    // cover the 3D pass, so these numbers are needed to tell whether a
    // missed frame budget is caused by the GPU or by the CPU side (the
    // ImGui user interface in particular).
    double uiMs = 0.0;
    double submitMs = 0.0;
    double frameMs = 0.0;
    int frameTimingCounter = 0;
    while (running) {
        MSG msg = {};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                Log("WM_QUIT received, frameCount=%d", frameCount);
                running = false;
                break;
            }
            if (msg.message == WM_CLOSE || msg.message == WM_DESTROY) {
                Log("Window close/destroy message: %u", msg.message);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running)
            break;

        if (LogVerboseEnabled())
            Log("MainLoop: after message pump, frameCount=%d", frameCount);

        // Apply a pending resize outside of the window procedure.
        if (g_app.pendingWidth != 0 && g_app.pendingHeight != 0) {
            const UINT newWidth = g_app.pendingWidth;
            const UINT newHeight = g_app.pendingHeight;
            g_app.pendingWidth = 0;
            g_app.pendingHeight = 0;
            if (!IsIconic(hwnd))
                g_app.Resize(newWidth, newHeight);
            g_editor.Resize(g_app.width, g_app.height);
        }

        if (IsIconic(hwnd)) {
            Sleep(10);
            continue;
        }

        const auto frameStart = std::chrono::steady_clock::now();
        ImGui_ImplDX12_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        g_editor.Draw(ImGui::GetIO().DeltaTime);

        ImGui::Render();
        const auto uiEnd = std::chrono::steady_clock::now();
        g_app.RenderFrame(ImGui::GetDrawData());
        const auto frameEnd = std::chrono::steady_clock::now();
        g_app.PaceFrame();

        uiMs += std::chrono::duration<double, std::milli>(uiEnd - frameStart)
                    .count();
        submitMs += std::chrono::duration<double, std::milli>(frameEnd - uiEnd)
                        .count();
        frameMs += std::chrono::duration<double, std::milli>(frameEnd - frameStart)
                       .count();
        if (++frameTimingCounter >= 60) {
            Log("CPUTIM ui=%.2fms submit=%.2fms frame=%.2fms",
                uiMs / frameTimingCounter, submitMs / frameTimingCounter,
                frameMs / frameTimingCounter);
            uiMs = 0.0;
            submitMs = 0.0;
            frameMs = 0.0;
            frameTimingCounter = 0;
        }

        if (g_app.deviceLost) {
            Log("ERROR: Graphics device lost; exiting main loop.");
            running = false;
        }

        ++frameCount;
        // Headless harness: exit cleanly once the requested number of frames
        // has been presented (screenshot runs, raycast self-tests).
        if (quitAfterLimit > 0 && frameCount >= quitAfterLimit) {
            Log("AG3D_QUIT_AFTER reached (%d frames), exiting.", frameCount);
            running = false;
        }

        // The log stream is fully buffered so the frame loop never pays for a
        // disk round-trip. Flush it about once a second so a crash still
        // leaves a useful trace without reintroducing the per-frame flush.
        if (++logFlushCounter >= 60) {
            logFlushCounter = 0;
            LogFlush();
        }
    }

    Log("7. Main loop exited");
    LogFlush();

    // ---- Shutdown ---------------------------------------------------------
    // Wait for all submitted work before EditorApp tears down mapped heaps
    // and releases device objects. (The 0xC0000374 heap corruption at exit
    // was a double-free of the cache-owned white Texture2D, not a GPU race;
    // fixed in EditorApp by making whiteTexture a non-owning alias.)
    g_app.WaitForGpu();
    g_editor.Shutdown();
    g_app.Shutdown();

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, hInstance);

    Log("8. Clean shutdown complete");
    LogClose();

    return 0;
}

// AG3D editor application: content browser, 3D viewport, landscape and water
// authoring. Implemented on top of the D3D12 device/swap chain owned by
// EditorMain.cpp.

// Forward declaration of the log function from EditorMain.cpp
namespace ag3d {
    void Log(const char* fmt, ...);
    void LogFlush();
    void LogError(const char* fmt, ...);
    void SetLogVerbose(bool enabled);
    bool LogVerboseEnabled();
}

#define NOMINMAX
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <commdlg.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "EditorApp.h"
#include "Shaders/SkyShaderSource.h"
#include "World/Foliage/ProceduralFoliageSystem.h"
#include "World/Foliage/ProceduralTreeGenerator.h"
#include "World/Terrain/LandscapeWorldPartition.h"
#include "Core/SceneSerializer.h"
#include "PCG/CityRoadGridGenerator.h"
#include "PCG/BuildingGenerator.h"
#include "Tools/ReHumanPanel.h"
#include "Characters/ReHuman/ReHumanCharacter.h"

#pragma warning(push, 0)
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#pragma warning(pop)

namespace ag3d::editor {

using namespace DirectX;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

// The scene is rendered into a linear HDR target and the post-processing
// chain turns it into the final display image. Every pipeline that draws
// into the scene has to declare this format, because a pipeline state and
// the render target it is used with must agree on the format.
static constexpr DXGI_FORMAT kSceneHdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

static bool SelectScenePath(HWND owner, bool save, fs::path& path) {
    std::array<wchar_t, 32768> filename{};
    const wchar_t filter[] =
        L"AG3D Scene (*.AGSC)\0*.AGSC\0All files (*.*)\0*.*\0\0";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = filename.data();
    dialog.nMaxFile = static_cast<DWORD>(filename.size());
    dialog.lpstrDefExt = L"AGSC";
    dialog.lpstrTitle = save ? L"Save Scene (.AGSC)" : L"Load Scene (.AGSC)";
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                   (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const BOOL selected = save ? GetSaveFileNameW(&dialog)
                               : GetOpenFileNameW(&dialog);
    if (!selected)
        return false;
    path = fs::path(filename.data());
    return true;
}

static const UINT kFrameCount = 2;
static const char* kAssetRoot = "F:/AG3D/assets";
static constexpr UINT kMaxFoliageColliders = 64;
static constexpr size_t kMaxMaterialParticles = 512;
static constexpr size_t kMaxSandSprayParticles = 512;
static constexpr size_t kMaxMaterialImpacts = 64;
static constexpr size_t kMaxCityBoundaryNodes = 512;
static constexpr UINT kParticleVerticesPerMesh = 24;
static constexpr UINT kMaxSandParticleVertices = static_cast<UINT>(
    (kMaxMaterialParticles + kMaxSandSprayParticles) * kParticleVerticesPerMesh);

// ============================================================================
// Shared vertex / constant data
// ============================================================================
struct MeshVertex {
    XMFLOAT3 position;
    XMFLOAT3 normal;
    XMFLOAT2 uv;
    XMFLOAT4 color;
};

struct LineVertex {
    XMFLOAT3 position;
    XMFLOAT4 color;
};

// Small HLSL-style helpers used by the time-of-day controller.
inline float smoothstep(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

struct FrameCB {
    XMFLOAT4X4 viewProj;
    XMFLOAT4X4 invViewProj;
    XMFLOAT4X4 lightViewProj;
    XMFLOAT4 cameraPos;
    XMFLOAT4 sunDir;
    XMFLOAT4 sunColor;
    XMFLOAT4 ambient;
    XMFLOAT4 misc; // x=time, y=width, z=height, w=exposure
    XMFLOAT4 fogColor;
    XMFLOAT4 fogParams; // x=water level, y=density, z=height falloff, w=amount
    XMFLOAT4 skyParams; // x=intensity
    XMFLOAT4 shadowParams; // x=texel, y=bias, z=strength, w=enabled
    XMFLOAT4 viewportRect;
};

struct ObjectCB {
    XMFLOAT4X4 world;
    XMFLOAT4 tint;
    XMFLOAT4 extra;
    XMFLOAT4 extra2;
    XMFLOAT4 extra3;
    // ReHuman materials read up to Extra5 (40 floats total); without these
    // the shader read past the 32 uploaded root constants (OOB constant read).
    XMFLOAT4 extra4;
    XMFLOAT4 extra5;
};

// Objects intersecting the water surface. Uploaded once per frame in an
// upload-heap CBV so the water shader can draw local ripples + foam rings.
static const UINT kMaxWaterInteractions = 64;
struct WaterInteractionCB {
    XMFLOAT4 centers[kMaxWaterInteractions]; // xyz = centre, w = waterline radius
    XMFLOAT4 params[kMaxWaterInteractions];  // Sand uses yz for footprint half-size, w for mode
    XMFLOAT4 countInfo;                      // x = active count
};

struct GpuMesh {
    ComPtr<ID3D12Resource> vertexBuffer;
    ComPtr<ID3D12Resource> indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW vertexView = {};
    D3D12_INDEX_BUFFER_VIEW indexView = {};
    UINT indexCount = 0;
    std::vector<MeshVertex> sourceVertices;
    std::vector<std::uint32_t> sourceIndices;
    XMFLOAT3 boundsMin = {};
    XMFLOAT3 boundsMax = {};
    XMFLOAT3 center = {};
    float radius = 0.0f;
    // Whether the model came with texture coordinates. A model without them
    // is drawn with a triplanar projection.
    bool hasUv = false;
};

struct TerrainGpuCell {
    GpuMesh mesh;
    GpuMesh grassMesh;
    GpuMesh treeMesh;
    std::uint8_t lod = 0xff;
    std::uint8_t treeLod = 0xff;
    std::uint64_t foliageRevision = 0;
    std::uint64_t grassTerrainRevision = 0;
    std::uint64_t terrainRevision = 0;
    std::uint64_t treeTerrainRevision = 0;
    std::uint64_t treeFoliageRevision = 0;
    bool grassBuilt = false;
    bool treeBuilt = false;
    float grassCenterX = 0.0f;
    float grassCenterZ = 0.0f;
    // Camera position the tree mesh was built for. Per-tree LOD means the
    // mesh has to be rebuilt when the camera has moved far enough for a
    // tree to change LOD.
    float treeCameraX = 0.0f;
    float treeCameraZ = 0.0f;
};

struct RetiredTerrainMesh {
    GpuMesh mesh;
    std::uint64_t releaseAfterFrame = 0;
};

struct alignas(256) FoliagePhysicsCB {
    XMFLOAT4 wind;                 // direction x/z, speed, gust
    XMFLOAT4 params;               // time, turbulence, collider count, reserved
    XMFLOAT4 colliders[kMaxFoliageColliders]; // x, z, radius, strength
    XMFLOAT4 padding[14];
};
static_assert(sizeof(FoliagePhysicsCB) == 1280);

struct Texture2D {
    ComPtr<ID3D12Resource> resource;
    ComPtr<ID3D12Resource> uploadBuffer;
    D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle = {};
    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle = {};
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints;
    std::vector<UINT> rows;
    std::vector<UINT64> rowSizes;
    UINT mipLevels = 1;
    int width = 0;
    int height = 0;
    bool uploaded = false;
    std::string error;
};

enum class ContainedType : int { None = 0, Water = 1, Sand = 2 };

struct MaterialContainer {
    float capacity = 1.0f;
    float fillAmount = 0.0f;
    ContainedType containedType = ContainedType::None;
    float pourAngleThreshold = 65.0f;
    XMFLOAT3 previousPosition = {};
    bool hasPreviousPosition = false;
};

struct ReHumanSubmeshData {
    std::shared_ptr<GpuMesh> mesh;
    ag3d::rehuman::ReHumanMaterialSlot materialSlot = ag3d::rehuman::ReHumanMaterialSlot::Skin;
    bool skinned = true;
    XMFLOAT4 extra = {0.48f, 0.65f, 0.35f, 0.6f};    // roughness, subsurface, oiliness, microNormal
    XMFLOAT4 extra2 = {0.0f, 0.0f, 0.0f, 1.0f};       // freckles, moles, wrinkles, poreScale
    XMFLOAT4 extra3 = {1.0f, 0.0f, 0.2f, 0.0f};       // subsurfaceRadius, tan, redness, unused
};

struct Entity {
    std::string name;
    std::string sourcePath;
    std::string albedoPath;
    // Cached GPU albedo for albedoPath (textureCache owns the object); avoids
    // rebuilding the cache key string for every entity every frame.
    Texture2D* albedoTexture = nullptr;
    std::string albedoTexturePath;
    std::string kind = "Model"; // Model | Audio | ReHuman
    std::shared_ptr<GpuMesh> mesh;
    XMFLOAT3 position = {0.0f, 0.0f, 0.0f};
    XMFLOAT3 rotation = {0.0f, 0.0f, 0.0f};
    XMFLOAT3 scale = {1.0f, 1.0f, 1.0f};
    XMFLOAT4 tint = {1.0f, 1.0f, 1.0f, 1.0f};
    bool visible = true;
    float audioRadius = 2.0f;
    XMFLOAT3 previousWaterCenter = {};
    bool hasPreviousWaterCenter = false;
    XMFLOAT3 previousSandPosition = {};
    bool hasPreviousSandPosition = false;
    bool hasSandContact = false;
    bool hasMaterialContainer = false;
    MaterialContainer materialContainer;

    // ReHuman-specific data
    std::vector<ReHumanSubmeshData> rehumanSubmeshes;
    std::shared_ptr<ag3d::rehuman::ReHumanCharacter> rehumanCharacter;
    ag3d::rehuman::ReHumanAnimInput rehumanAnimInput{};
    float rehumanTime = 0.0f;

    // Cached world transform. Building this matrix costs three matrix
    // multiplies plus a sin/cos pair, and the old code rebuilt it for the
    // frustum test, again for every submesh, and again in the shadow pass.
    // It is refreshed once per frame in Render3D.
    XMMATRIX world = XMMatrixIdentity();

    // Cached inverse world transform and conservative world-space AABB.
    // WaterSurfaceExposedAt() used to invert a matrix per obstacle per
    // query (O(particles x obstacles) matrix inversions per frame); it now
    // reuses these and rejects obstacles with a cheap AABB test first.
    XMMATRIX inverseWorld = XMMatrixIdentity();
    XMFLOAT3 worldBoundsMin = {};
    XMFLOAT3 worldBoundsMax = {};
    bool worldBoundsValid = false;
};

struct VisibleBuilding {
    std::uint32_t index = 0;
    int lod = 0;
};

struct MaterialParticle {
    XMFLOAT3 position = {};
    XMFLOAT3 velocity = {};
    ContainedType type = ContainedType::Water;
    float age = 0.0f;
    float lifetime = 2.5f;
    float size = 0.055f;
};

struct SandParticle {
    XMFLOAT3 position = {};
    XMFLOAT3 velocity = {};
    float size = 0.02f;
    float age = 0.0f;
    float lifetime = 1.4f;
    bool dust = false;
};

void AppendParticleOctahedron(std::vector<MeshVertex>& vertices,
                             const XMFLOAT3& center, float size,
                             const XMFLOAT4& color) {
    const XMFLOAT3 points[] = {
        {center.x, center.y + size, center.z},
        {center.x, center.y - size, center.z},
        {center.x + size, center.y, center.z},
        {center.x - size, center.y, center.z},
        {center.x, center.y, center.z + size},
        {center.x, center.y, center.z - size}};
    constexpr UINT faces[8][3] = {
        {0, 2, 4}, {0, 4, 3}, {0, 3, 5}, {0, 5, 2},
        {1, 4, 2}, {1, 3, 4}, {1, 5, 3}, {1, 2, 5}};
    for (const auto& face : faces) {
        const XMFLOAT3 a = points[face[0]];
        const XMFLOAT3 b = points[face[1]];
        const XMFLOAT3 c = points[face[2]];
        const XMVECTOR ab = XMVectorSubtract(XMLoadFloat3(&b), XMLoadFloat3(&a));
        const XMVECTOR ac = XMVectorSubtract(XMLoadFloat3(&c), XMLoadFloat3(&a));
        XMFLOAT3 normal;
        XMStoreFloat3(&normal, XMVector3Normalize(XMVector3Cross(ab, ac)));
        vertices.push_back({a, normal, {0.0f, 0.0f}, color});
        vertices.push_back({b, normal, {1.0f, 0.0f}, color});
        vertices.push_back({c, normal, {0.5f, 1.0f}, color});
    }
}

void AppendDustBillboard(std::vector<MeshVertex>& vertices,
                         const XMFLOAT3& center, float size,
                         const XMFLOAT3& cameraPosition,
                         const XMFLOAT4& color) {
    const XMVECTOR centerVector = XMLoadFloat3(&center);
    const XMVECTOR toCamera =
        XMVectorSubtract(XMLoadFloat3(&cameraPosition), centerVector);
    const XMVECTOR viewDirection =
        XMVectorGetX(XMVector3LengthSq(toCamera)) > 1.0e-5f
            ? XMVector3Normalize(toCamera)
            : XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
    const XMVECTOR worldUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    XMVECTOR right = XMVector3Cross(worldUp, viewDirection);
    if (XMVectorGetX(XMVector3LengthSq(right)) < 1.0e-5f)
        right = XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
    else
        right = XMVector3Normalize(right);
    const XMVECTOR up = XMVector3Normalize(
        XMVector3Cross(viewDirection, right));

    auto corner = [&](float rightScale, float upScale) {
        return XMVectorAdd(
            centerVector,
            XMVectorScale(
                XMVectorAdd(XMVectorScale(right, rightScale),
                            XMVectorScale(up, upScale)),
                size));
    };
    XMFLOAT3 bottomLeft, bottomRight, topRight, topLeft, normal;
    XMStoreFloat3(&bottomLeft, corner(-1.0f, -1.0f));
    XMStoreFloat3(&bottomRight, corner(1.0f, -1.0f));
    XMStoreFloat3(&topRight, corner(1.0f, 1.0f));
    XMStoreFloat3(&topLeft, corner(-1.0f, 1.0f));
    XMStoreFloat3(&normal, viewDirection);
    vertices.push_back({bottomLeft, normal, {0.0f, 1.0f}, color});
    vertices.push_back({bottomRight, normal, {1.0f, 1.0f}, color});
    vertices.push_back({topRight, normal, {1.0f, 0.0f}, color});
    vertices.push_back({bottomLeft, normal, {0.0f, 1.0f}, color});
    vertices.push_back({topRight, normal, {1.0f, 0.0f}, color});
    vertices.push_back({topLeft, normal, {0.0f, 0.0f}, color});
}

struct Entity;

struct MaterialImpact {
    XMFLOAT3 position = {};
    float strength = 0.0f;
    float radius = 0.5f;
    const Entity* source = nullptr;
};

struct Terrain {
    bool exists = false;
    UINT resolution = 129;
    float size = 5000.0f;
    float depth = 6000.0f;
    float heightScale = 1.0f;
    std::vector<float> heights;
    GpuMesh mesh;
    GpuMesh sandLodMesh;
    XMFLOAT2 sandLodCenter = {};
    std::uint64_t sandLodTerrainRevision = 0;
    std::uint64_t revision = 0;
    ag3d::world::terrain::LandscapeWorldPartition partition;
    std::vector<TerrainGpuCell> partitionMeshes;
    bool partitioned = false;
    bool dirty = false;
    XMFLOAT4 grassColor = {0.30f, 0.47f, 0.23f, 1.0f};
    XMFLOAT4 rockColor = {0.43f, 0.41f, 0.40f, 1.0f};
    XMFLOAT4 sandColor = {0.76f, 0.69f, 0.50f, 1.0f};
    XMFLOAT4 dirtColor = {0.55f, 0.45f, 0.35f, 1.0f};
    XMFLOAT4 asphaltColor = {0.30f, 0.30f, 0.30f, 1.0f};

    // R=grass, G=rock, B=interactive sand, A=paint coverage.
    static const UINT paintResolution = 256;
    std::vector<XMFLOAT4> paint;      // RGBA = layer weights
    bool paintDirty = false;
    bool paintMode = false;
    int paintLayer = 0; // 0=grass, 1=rock, 2=interactive sand
    float paintRadius = 10.0f;
    float paintStrength = 0.5f;
};

struct Water {
    bool exists = false;
    float level = 0.25f;
    float sizeX = 140.0f;
    float sizeZ = 140.0f;
    XMFLOAT4 color = {0.10f, 0.32f, 0.42f, 1.0f};
    float opacity = 0.22f;
    float waveHeight = 0.32f;
    float waveSpeed = 1.15f;
    float waveScale = 0.85f;
    GpuMesh mesh;

    // Painter: rgb = water type colour, a = coverage. Covers the landscape
    // extents so painted spots line up with world-space positions.
    static const UINT paintResolution = 128;
    std::vector<XMFLOAT4> paint;
    bool paintDirty = false;
    bool paintMode = false;
    XMFLOAT4 paintColor = {0.14f, 0.34f, 0.16f, 1.0f}; // swamp green
    float paintRadius = 12.0f;
    float paintStrength = 0.65f;
};

enum class AssetType { Folder, Model, Texture, Audio, Material, Scene, Other };

struct ContentEntry {
    fs::path path;
    std::string name;
    std::string pathString;
    bool isDirectory = false;
    AssetType type = AssetType::Other;
    uint64_t size = 0;
};

// ============================================================================
// Small utility helpers
// ============================================================================
static std::string ToLower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

static std::string FileName(const fs::path& path) {
    return path.filename().string();
}

static std::string StemName(const fs::path& path) {
    return path.stem().string();
}

static std::string FormatSize(uint64_t bytes) {
    char buffer[64];
    if (bytes >= 1024ull * 1024ull)
        snprintf(buffer, sizeof(buffer), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024ull)
        snprintf(buffer, sizeof(buffer), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    else
        snprintf(buffer, sizeof(buffer), "%llu B", static_cast<unsigned long long>(bytes));
    return buffer;
}

bool WriteFileIfMissing(const fs::path& path, const std::string& contents, bool binary = false) {
    if (fs::exists(path))
        return true;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, binary ? (std::ios::binary | std::ios::out) : std::ios::out);
    if (!out.is_open())
        return false;
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    return out.good();
}

static void WriteBmp(const fs::path& path, int width, int height,
                     const std::vector<unsigned char>& rgb) {
    if (fs::exists(path))
        return;
    const int rowSize = (width * 3 + 3) & ~3;
    const int pixelBytes = rowSize * height;
    const int fileSize = 54 + pixelBytes;

    std::vector<unsigned char> file(static_cast<size_t>(fileSize), 0);
    file[0] = 'B'; file[1] = 'M';
    std::memcpy(&file[2], &fileSize, 4);
    const int dataOffset = 54;
    std::memcpy(&file[10], &dataOffset, 4);
    const int headerSize = 40;
    std::memcpy(&file[14], &headerSize, 4);
    std::memcpy(&file[18], &width, 4);
    std::memcpy(&file[22], &height, 4);
    const short planes = 1, bpp = 24;
    std::memcpy(&file[26], &planes, 2);
    std::memcpy(&file[28], &bpp, 2);
    std::memcpy(&file[34], &pixelBytes, 4);

    for (int y = 0; y < height; ++y) {
        const int srcRow = (height - 1 - y) * width * 3;
        const int dstRow = 54 + y * rowSize;
        for (int x = 0; x < width; ++x) {
            const unsigned char* src = &rgb[static_cast<size_t>(srcRow + x * 3)];
            file[static_cast<size_t>(dstRow + x * 3 + 0)] = src[2]; // B
            file[static_cast<size_t>(dstRow + x * 3 + 1)] = src[1]; // G
            file[static_cast<size_t>(dstRow + x * 3 + 2)] = src[0]; // R
        }
    }

    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
}

static void WriteBeepWav(const fs::path& path) {
    if (fs::exists(path))
        return;
    const int sampleRate = 44100;
    const int samples = sampleRate / 4;
    const int dataSize = samples * 2;
    std::vector<unsigned char> file(44 + static_cast<size_t>(dataSize), 0);
    auto put32 = [&](int offset, uint32_t v) { std::memcpy(&file[offset], &v, 4); };
    auto put16 = [&](int offset, uint16_t v) { std::memcpy(&file[offset], &v, 2); };
    std::memcpy(&file[0], "RIFF", 4);
    put32(4, 36 + dataSize);
    std::memcpy(&file[8], "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1); // PCM
    put16(22, 1); // mono
    put32(24, sampleRate);
    put32(28, sampleRate * 2);
    put16(32, 2);
    put16(34, 16);
    std::memcpy(&file[36], "data", 4);
    put32(40, dataSize);
    for (int i = 0; i < samples; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        const int16_t sample = static_cast<int16_t>(std::sin(t * 6.283185307 * 440.0) * 9000);
        std::memcpy(&file[44 + i * 2], &sample, 2);
    }
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
}

// ============================================================================
// Procedural noise for terrain + sample assets
// ============================================================================
static float Hash01(int x, int y, int seed) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
                 static_cast<uint32_t>(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<float>(h & 0x00FFFFFFu) / static_cast<float>(0x00FFFFFFu);
}

static float ValueNoise(float x, float y, int seed) {
    const int xi = static_cast<int>(std::floor(x));
    const int yi = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(xi);
    const float fy = y - static_cast<float>(yi);
    const float sx = fx * fx * (3.0f - 2.0f * fx);
    const float sy = fy * fy * (3.0f - 2.0f * fy);
    const float a = Hash01(xi, yi, seed);
    const float b = Hash01(xi + 1, yi, seed);
    const float c = Hash01(xi, yi + 1, seed);
    const float d = Hash01(xi + 1, yi + 1, seed);
    return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
}

static float Fbm(float x, float y, int seed) {
    float total = 0.0f;
    float amplitude = 0.55f;
    float frequency = 1.0f;
    for (int i = 0; i < 4; ++i) {
        total += ValueNoise(x * frequency, y * frequency, seed + i * 131) * amplitude;
        amplitude *= 0.5f;
        frequency *= 2.07f;
    }
    return total;
}

static float SmoothStep(float edge0, float edge1, float x) {
    if (edge1 <= edge0)
        return x < edge0 ? 0.0f : 1.0f;
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// ============================================================================
// OBJ loader (positions, normals, uvs, per-vertex colours, quads/ngons)
// ============================================================================
bool LoadObjFile(const std::string& path, std::vector<MeshVertex>& outVertices,
                        std::vector<uint32_t>& outIndices, XMFLOAT3& outMin, XMFLOAT3& outMax,
                        bool& outHasUv,
                        std::string& outError) {
    std::ifstream file(path);
    if (!file.is_open()) {
        outError = "cannot open file";
        return false;
    }

    struct Pos { XMFLOAT3 p; XMFLOAT4 c; };
    std::vector<Pos> positions;
    std::vector<XMFLOAT3> normals;
    std::vector<XMFLOAT2> uvs;
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    std::unordered_map<std::string, uint32_t> dedup;

    std::string line;
    while (std::getline(file, line)) {
        if (line.empty())
            continue;
        if (line.rfind("v ", 0) == 0) {
            float x = 0, y = 0, z = 0, r = 1, g = 1, b = 1;
            const int read = sscanf_s(line.c_str() + 2, "%f %f %f %f %f %f", &x, &y, &z, &r, &g, &b);
            Pos pos;
            pos.p = {x, y, z};
            pos.c = (read >= 6) ? XMFLOAT4(r, g, b, 1.0f) : XMFLOAT4(1, 1, 1, 1);
            positions.push_back(pos);
        } else if (line.rfind("vn ", 0) == 0) {
            float x = 0, y = 0, z = 0;
            if (sscanf_s(line.c_str() + 3, "%f %f %f", &x, &y, &z) >= 3)
                normals.push_back({x, y, z});
        } else if (line.rfind("vt ", 0) == 0) {
            float u = 0, v = 0;
            if (sscanf_s(line.c_str() + 3, "%f %f", &u, &v) >= 2)
                uvs.push_back({u, 1.0f - v});
        } else if (line.rfind("f ", 0) == 0) {
            std::istringstream stream(line.substr(2));
            std::vector<std::string> tokens;
            std::string token;
            while (stream >> token)
                tokens.push_back(token);
            if (tokens.size() < 3)
                continue;

            std::vector<uint32_t> faceIndices;
            XMFLOAT3 faceNormal = {0, 1, 0};
            bool haveFaceNormal = false;

            std::vector<XMFLOAT3> facePositions;
            for (const std::string& t : tokens) {
                int vi = 0, ti = 0, ni = 0;
                const char* c = t.c_str();
                char* end = nullptr;
                vi = static_cast<int>(std::strtol(c, &end, 10));
                if (end && *end == '/') {
                    ++end;
                    if (*end != '/') {
                        ti = static_cast<int>(std::strtol(end, &end, 10));
                    }
                    if (end && *end == '/') {
                        ++end;
                        ni = static_cast<int>(std::strtol(end, &end, 10));
                    }
                }
                auto fix = [](int index, size_t count) -> int {
                    if (index < 0)
                        return static_cast<int>(count) + index;
                    return index - 1;
                };
                vi = fix(vi, positions.size());
                ti = (ti != 0) ? fix(ti, uvs.size()) : -1;
                ni = (ni != 0) ? fix(ni, normals.size()) : -1;
                if (vi < 0 || vi >= static_cast<int>(positions.size()))
                    continue;

                const Pos& source = positions[static_cast<size_t>(vi)];
                facePositions.push_back(source.p);

                MeshVertex vertex = {};
                vertex.position = source.p;
                vertex.color = source.c;
                vertex.normal = (ni >= 0 && ni < static_cast<int>(normals.size()))
                                    ? normals[static_cast<size_t>(ni)]
                                    : XMFLOAT3(0, 0, 0);
                vertex.uv = (ti >= 0 && ti < static_cast<int>(uvs.size()))
                                ? uvs[static_cast<size_t>(ti)]
                                : XMFLOAT2(0, 0);
                if (ni >= 0)
                    haveFaceNormal = true;

                char key[96];
                snprintf(key, sizeof(key), "%d/%d/%d", vi, ti, ni);
                auto found = dedup.find(key);
                if (found != dedup.end()) {
                    faceIndices.push_back(found->second);
                } else {
                    const uint32_t index = static_cast<uint32_t>(vertices.size());
                    vertices.push_back(vertex);
                    dedup.emplace(key, index);
                    faceIndices.push_back(index);
                }
            }

            if (facePositions.size() >= 3) {
                const XMVECTOR a = XMLoadFloat3(&facePositions[0]);
                const XMVECTOR b = XMLoadFloat3(&facePositions[1]);
                const XMVECTOR c = XMLoadFloat3(&facePositions[2]);
                XMFLOAT3 n;
                XMVECTOR ab = XMVectorSubtract(b, a);
                XMVECTOR ac = XMVectorSubtract(c, a);
                XMStoreFloat3(&n, XMVector3Normalize(XMVector3Cross(ab, ac)));
                faceNormal = n;
            }

            if (!haveFaceNormal) {
                for (uint32_t index : faceIndices)
                    vertices[index].normal = faceNormal;
            }

            for (size_t i = 2; i < faceIndices.size(); ++i) {
                indices.push_back(faceIndices[0]);
                indices.push_back(faceIndices[i - 1]);
                indices.push_back(faceIndices[i]);
            }
        }
    }

    if (vertices.empty() || indices.empty()) {
        outError = "no geometry";
        return false;
    }

    // Normalize smoothing: any zero normal gets the averaged face normal.
    for (MeshVertex& v : vertices) {
        XMFLOAT3 n = v.normal;
        if (n.x == 0.0f && n.y == 0.0f && n.z == 0.0f)
            v.normal = XMFLOAT3(0, 1, 0);
    }

    // Center on XZ, drop to Y=0 so models sit on the terrain.
    XMFLOAT3 mn = vertices[0].position;
    XMFLOAT3 mx = vertices[0].position;
    for (const MeshVertex& v : vertices) {
        mn.x = std::min(mn.x, v.position.x); mn.y = std::min(mn.y, v.position.y); mn.z = std::min(mn.z, v.position.z);
        mx.x = std::max(mx.x, v.position.x); mx.y = std::max(mx.y, v.position.y); mx.z = std::max(mx.z, v.position.z);
    }
    const float cx = (mn.x + mx.x) * 0.5f;
    const float cz = (mn.z + mx.z) * 0.5f;
    for (MeshVertex& v : vertices) {
        v.position.x -= cx;
        v.position.z -= cz;
        v.position.y -= mn.y;
    }
    outMin = {mn.x - cx, 0.0f, mn.z - cz};
    outMax = {mx.x - cx, mx.y - mn.y, mx.z - cz};

    outVertices = std::move(vertices);
    outIndices = std::move(indices);
    // A model without texture coordinates is drawn with a triplanar
    // projection, so the loader has to report whether the file had any.
    outHasUv = !uvs.empty();
    return true;
}

// ============================================================================
// Sample OBJ generation (crate, tree, rock, pillar)
// ============================================================================
struct ObjBuilder {
    std::ostringstream out;
    int base = 1;

    void Vertex(float x, float y, float z, float r = 1, float g = 1, float b = 1) {
        out << "v " << x << " " << y << " " << z << " " << r << " " << g << " " << b << "\n";
    }
    void Normal(float x, float y, float z) { out << "vn " << x << " " << y << " " << z << "\n"; }
    void Face3(int a, int b, int c) {
        out << "f " << (base + a) << " " << (base + b) << " " << (base + c) << "\n";
    }
    void Face3N(int a, int na, int b, int nb, int c, int nc) {
        out << "f " << (base + a) << "//" << (base + na) << " "
            << (base + b) << "//" << (base + nb) << " "
            << (base + c) << "//" << (base + nc) << "\n";
    }
    void End() { base += static_cast<int>(std::count(out.str().begin(), out.str().end(), '\n')); }
};

static std::string BuildCrateObj() {
    std::ostringstream o;
    // 24 vertices: 4 per face, with normals and UVs omitted (texture still works
    // via per-face planar UVs computed by the shader's uvScale for this asset).
    const float s = 0.8f;
    const float cr = 1.0f, cg = 1.0f, cb = 1.0f;
    struct Face { float n[3]; float p[4][3]; };
    const Face faces[6] = {
        {{ 0, 0, 1}, {{-s,-s, s},{ s,-s, s},{ s, s, s},{-s, s, s}}},
        {{ 0, 0,-1}, {{ s,-s,-s},{-s,-s,-s},{-s, s,-s},{ s, s,-s}}},
        {{ 1, 0, 0}, {{ s,-s, s},{ s,-s,-s},{ s, s,-s},{ s, s, s}}},
        {{-1, 0, 0}, {{-s,-s,-s},{-s,-s, s},{-s, s, s},{-s, s,-s}}},
        {{ 0, 1, 0}, {{-s, s, s},{ s, s, s},{ s, s,-s},{-s, s,-s}}},
        {{ 0,-1, 0}, {{-s,-s,-s},{ s,-s,-s},{ s,-s, s},{-s,-s, s}}},
    };
    int base = 1;
    for (const Face& f : faces) {
        for (int i = 0; i < 4; ++i)
            o << "v " << f.p[i][0] << " " << f.p[i][1] << " " << f.p[i][2] << " " << cr << " " << cg << " " << cb << "\n";
        o << "vn " << f.n[0] << " " << f.n[1] << " " << f.n[2] << "\n";
        // UVs per face (0,0)-(1,1) so the crate texture tiles once per face.
        const int uvBase = base + 4;
        o << "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n";
        for (int i = 0; i < 2; ++i) {
            const int i0 = i * 2, i1 = i * 2 + 1, i2 = i * 2 + 2;
            o << "f " << (base + i0) << "/" << (uvBase + i0) << "/" << base
              << " " << (base + i1) << "/" << (uvBase + i1) << "/" << base
              << " " << (base + i2) << "/" << (uvBase + i2) << "/" << base << "\n";
        }
        base += 8; // 4 vertices + 1 normal + 4 uvs = 9 lines; base math below is approximate
    }
    // The index offsets above assume 8 lines per face; keep geometry simple and
    // rebuild with an explicit sequential layout instead.
    std::ostringstream fixed;
    int vb = 1, nb = 1, tb = 1;
    for (const Face& f : faces) {
        for (int i = 0; i < 4; ++i)
            fixed << "v " << f.p[i][0] << " " << f.p[i][1] << " " << f.p[i][2] << " " << cr << " " << cg << " " << cb << "\n";
        fixed << "vn " << f.n[0] << " " << f.n[1] << " " << f.n[2] << "\n";
        fixed << "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n";
        const int n0 = nb, n1 = nb + 1, n2 = nb + 2;
        fixed << "f " << (vb + 0) << "/" << (tb + 0) << "/" << n0 << " "
              << (vb + 1) << "/" << (tb + 1) << "/" << n0 << " "
              << (vb + 2) << "/" << (tb + 2) << "/" << n0 << "\n";
        fixed << "f " << (vb + 0) << "/" << (tb + 0) << "/" << n0 << " "
              << (vb + 2) << "/" << (tb + 2) << "/" << n0 << " "
              << (vb + 3) << "/" << (tb + 3) << "/" << n0 << "\n";
        vb += 4; nb += 1; tb += 4;
    }
    return fixed.str();
}

static std::string BuildTreeObj() {
    std::ostringstream o;
    const auto tree = ag3d::world::foliage::ProceduralTreeGenerator::Generate(
        ag3d::world::foliage::TreeSpecies::Oak, 0x4f414b31u, 0);
    for (const auto& vertex : tree.vertices) {
        o << "v " << vertex.position[0] << " " << vertex.position[1] << " "
          << vertex.position[2] << " " << vertex.color[0] << " "
          << vertex.color[1] << " " << vertex.color[2] << "\n";
    }
    for (std::size_t i = 0; i + 2 < tree.indices.size(); i += 3) {
        o << "f " << tree.indices[i] + 1 << " " << tree.indices[i + 1] + 1
          << " " << tree.indices[i + 2] + 1 << "\n";
    }
    return o.str();
}

static std::string BuildRockObj() {
    std::ostringstream o;
    const int rings = 6, segments = 10;
    int base = 1;
    for (int r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / rings;
        const float phi = v * 3.14159265f;
        for (int s = 0; s < segments; ++s) {
            const float u = static_cast<float>(s) / segments;
            const float theta = u * 2.0f * 3.14159265f;
            const float noise = 0.82f + Fbm(u * 4.0f, v * 4.0f, 77) * 0.36f;
            const float x = std::sin(phi) * std::cos(theta) * 1.15f * noise;
            const float y = std::cos(phi) * 0.85f * noise + 0.9f;
            const float z = std::sin(phi) * std::sin(theta) * 1.15f * noise;
            const float shade = 0.36f + noise * 0.10f;
            o << "v " << x << " " << y << " " << z << " " << shade << " " << shade * 0.98f << " " << shade * 0.94f << "\n";
        }
    }
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const int s1 = (s + 1) % segments;
            const int a = base + r * segments + s;
            const int b = base + r * segments + s1;
            const int c = base + (r + 1) * segments + s;
            const int d = base + (r + 1) * segments + s1;
            o << "f " << a << " " << c << " " << b << "\n";
            o << "f " << b << " " << c << " " << d << "\n";
        }
    }
    return o.str();
}

static std::string BuildPillarObj() {
    std::ostringstream o;
    const int seg = 12;
    const float radius = 0.5f, height = 4.5f;
    int base = 1;
    for (int i = 0; i < seg; ++i) {
        const float a0 = (2.0f * 3.14159265f * i) / seg;
        const float a1 = (2.0f * 3.14159265f * (i + 1)) / seg;
        const float x0 = std::cos(a0) * radius, z0 = std::sin(a0) * radius;
        const float x1 = std::cos(a1) * radius, z1 = std::sin(a1) * radius;
        o << "v " << x0 << " 0 " << z0 << " 0.72 0.70 0.66\n";
        o << "v " << x1 << " 0 " << z1 << " 0.72 0.70 0.66\n";
        o << "v " << x1 << " " << height << " " << z1 << " 0.80 0.78 0.74\n";
        o << "v " << x0 << " " << height << " " << z0 << " 0.80 0.78 0.74\n";
        const int v = base + i * 4;
        o << "f " << v << " " << (v + 1) << " " << (v + 2) << "\n";
        o << "f " << v << " " << (v + 2) << " " << (v + 3) << "\n";
    }
    return o.str();
}

// ============================================================================
// Impl
// ============================================================================
struct EditorApp::Impl {
    GpuServices gpu = {};
    HWND hwnd = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    bool ready = false;
    std::string error;
    std::vector<std::string> console;

    // D3D12 pipeline
    ComPtr<ID3D12RootSignature> rootSignature;
    ComPtr<ID3D12PipelineState> psoLit;
    ComPtr<ID3D12PipelineState> psoProp;
    ComPtr<ID3D12PipelineState> psoBuilding;
    ComPtr<ID3D12PipelineState> psoBuildingGlass;
    ComPtr<ID3D12PipelineState> psoParticle;
    ComPtr<ID3D12PipelineState> psoBright;
    ComPtr<ID3D12PipelineState> psoDownsample;
    ComPtr<ID3D12PipelineState> psoUpsample;
    ComPtr<ID3D12PipelineState> psoComposite;
    ComPtr<ID3D12PipelineState> psoFxaa;
    ComPtr<ID3D12PipelineState> psoWater;
    ComPtr<ID3D12PipelineState> psoTreeFoliage;
    ComPtr<ID3D12PipelineState> psoRoad;
    ComPtr<ID3D12PipelineState> psoLine;
    ComPtr<ID3D12PipelineState> psoLineDisplay;
    ComPtr<ID3D12PipelineState> psoSky;
    ComPtr<ID3D12PipelineState> psoCloud;
    ComPtr<ID3D12PipelineState> psoCloudComposite;
    ComPtr<ID3D12PipelineState> psoWaterSimulation;
    ComPtr<ID3D12PipelineState> psoSandSimulation;
    ComPtr<ID3D12PipelineState> psoShadow;
    ComPtr<ID3D12PipelineState> psoTreeShadow;
    // ReHuman pipelines
    ComPtr<ID3D12PipelineState> psoReHumanSkin;
    ComPtr<ID3D12PipelineState> psoReHumanEye;
    ComPtr<ID3D12PipelineState> psoReHumanHair;
    ComPtr<ID3D12PipelineState> psoReHumanCloth;
    ComPtr<ID3D12PipelineState> psoReHumanSkinSkinned;
    ComPtr<ID3D12PipelineState> psoReHumanEyeSkinned;
    ComPtr<ID3D12PipelineState> psoReHumanHairSkinned;
    ComPtr<ID3D12PipelineState> psoReHumanClothSkinned;
    ComPtr<ID3D12DescriptorHeap> dsvHeap;
    ComPtr<ID3D12Resource> depthBuffer;
    D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = {};
    D3D12_CPU_DESCRIPTOR_HANDLE dsvReadOnlyHandle = {};
    D3D12_CPU_DESCRIPTOR_HANDLE depthSrvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE depthSrvGpu = {};
    D3D12_RESOURCE_STATES depthResourceState = D3D12_RESOURCE_STATE_DEPTH_WRITE;

    // Directional shadow map and the terrain height map used for water depth.
    ComPtr<ID3D12DescriptorHeap> shadowDsvHeap;
    ComPtr<ID3D12Resource> shadowMap;
    D3D12_CPU_DESCRIPTOR_HANDLE shadowDsv = {};
    D3D12_CPU_DESCRIPTOR_HANDLE shadowSrvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE shadowSrvGpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE heightSrvGpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE heightFallbackSrvGpu = {};
    ComPtr<ID3D12Resource> heightTexture;
    ComPtr<ID3D12Resource> heightUpload;
    void* heightMapped = nullptr;
    UINT heightRowPitch = 0;
    UINT heightResolution = 0;
    bool heightPending = false;
    bool heightUploaded = false;
    // Terrain revision the GPU height texture was last built from. The height
    // field only changes when the landscape is sculpted, so re-uploading it
    // every frame wasted a 513x513 float fill, a 1 MB GPU copy and two
    // resource barriers per frame.
    std::uint64_t heightTerrainRevision = 0;
    bool heightRevisionValid = false;
    bool shadowRead = false;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT heightFootprint = {};
    ComPtr<ID3D12Resource> heightFallback;

    // Precomputed 3D Perlin-Worley volume sampled by the cloud raymarch.
    ComPtr<ID3D12Resource> cloudNoiseTexture;
    ComPtr<ID3D12Resource> cloudNoiseUpload;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT cloudNoiseFootprint = {};
    D3D12_GPU_DESCRIPTOR_HANDLE cloudNoiseSrvGpu = {};
    void* cloudNoiseMapped = nullptr;
    bool cloudNoiseUploaded = false;

    // Camera-centered shallow-water state and per-frame interaction constants.
    static constexpr float kSimulationActiveRadius = 40.0f;
    static constexpr UINT kWaterSimulationSize = 256;
    static constexpr float kWaterSimulationExtent = kSimulationActiveRadius * 2.0f;
    ComPtr<ID3D12DescriptorHeap> waterSimulationRtvHeap;
    ComPtr<ID3D12Resource> waterSimulationState[2];
    D3D12_CPU_DESCRIPTOR_HANDLE waterSimulationRtv[2] = {};
    D3D12_GPU_DESCRIPTOR_HANDLE waterSimulationSrv[2] = {};
    D3D12_RESOURCE_STATES waterSimulationResourceState[2] = {
        D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET};
    UINT waterSimulationReadIndex = 0;
    bool waterSimulationInitialized = false;
    bool waterSimulationHasCenter = false;
    XMFLOAT2 waterSimulationCenter = {};
    float waterSimulationLastTime = 0.0f;
    static constexpr UINT kSandSimulationSize = 256;
    static constexpr float kSandSimulationExtent = kSimulationActiveRadius * 2.0f;
    ComPtr<ID3D12DescriptorHeap> sandSimulationRtvHeap;
    ComPtr<ID3D12Resource> sandSimulationState[2];
    D3D12_CPU_DESCRIPTOR_HANDLE sandSimulationRtv[2] = {};
    D3D12_GPU_DESCRIPTOR_HANDLE sandSimulationSrv[2] = {};
    D3D12_RESOURCE_STATES sandSimulationResourceState[2] = {
        D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET};
    UINT sandSimulationReadIndex = 0;
    bool sandSimulationInitialized = false;
    bool sandSimulationHasCenter = false;
    XMFLOAT2 sandSimulationCenter = {};
    float sandSimulationLastTime = 0.0f;
    std::uint64_t sandSimulationTerrainRevision = 0;
    ComPtr<ID3D12Resource> waterSceneColorTexture;
    D3D12_CPU_DESCRIPTOR_HANDLE waterSceneColorSrvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE waterSceneColorSrvGpu = {};
    D3D12_RESOURCE_STATES waterSceneColorState =
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    // ------------------------------------------------------------------
    // Post-processing.
    //
    // The scene is rendered into a linear HDR target and the post chain
    // turns it into the final display image: bright pass, bloom pyramid,
    // composite (filmic curve, vignette, grain) and an edge filter.
    //
    // The bloom pyramid holds four levels, starting at half resolution.
    // Every level represents the 3D viewport rectangle of the scene, so the
    // composite can look the bloom up with the same screen-space mapping it
    // uses for the scene itself.
    // ------------------------------------------------------------------
    static constexpr UINT kPostBloomLevels = 4;
    ComPtr<ID3D12Resource> sceneColorTexture;
    D3D12_CPU_DESCRIPTOR_HANDLE sceneColorSrvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE sceneColorSrvGpu = {};
    D3D12_CPU_DESCRIPTOR_HANDLE sceneColorRtvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE sceneColorRtvGpu = {};
    D3D12_RESOURCE_STATES sceneColorState =
        D3D12_RESOURCE_STATE_RENDER_TARGET;

    ComPtr<ID3D12Resource> bloomTexture[kPostBloomLevels];
    D3D12_CPU_DESCRIPTOR_HANDLE bloomSrvCpu[kPostBloomLevels] = {};
    D3D12_GPU_DESCRIPTOR_HANDLE bloomSrvGpu[kPostBloomLevels] = {};
    D3D12_CPU_DESCRIPTOR_HANDLE bloomRtvCpu[kPostBloomLevels] = {};
    D3D12_GPU_DESCRIPTOR_HANDLE bloomRtvGpu[kPostBloomLevels] = {};

    ComPtr<ID3D12Resource> ldrTexture;
    D3D12_CPU_DESCRIPTOR_HANDLE ldrSrvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE ldrSrvGpu = {};
    D3D12_CPU_DESCRIPTOR_HANDLE ldrRtvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE ldrRtvGpu = {};

    ComPtr<ID3D12DescriptorHeap> postRtvHeap;
    UINT postRtvDescriptorSize = 0;
    bool postProcessReady = false;

    // ------------------------------------------------------------------
    // Half resolution cloud buffer.
    //
    // The volumetric cloud raymarch is the most expensive shader in the
    // frame. Running it at half resolution cuts its pixel count by four,
    // which buys enough budget to double the step count. The result is a
    // cloud without the stepping of a coarse march and without the dither
    // pattern a jittered march shows at full resolution.
    //
    // The colour buffer holds the linear HDR cloud colour and its coverage,
    // the depth buffer holds the depth of the cloud so the resolve can hide
    // it behind the terrain.
    // ------------------------------------------------------------------
    ComPtr<ID3D12Resource> cloudColorTexture;
    ComPtr<ID3D12Resource> cloudDepthTexture;
    D3D12_CPU_DESCRIPTOR_HANDLE cloudColorSrvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE cloudColorSrvGpu = {};
    D3D12_CPU_DESCRIPTOR_HANDLE cloudDepthSrvCpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE cloudDepthSrvGpu = {};
    D3D12_CPU_DESCRIPTOR_HANDLE cloudColorRtvCpu = {};
    D3D12_CPU_DESCRIPTOR_HANDLE cloudDepthRtvCpu = {};
    D3D12_RESOURCE_STATES cloudColorState =
        D3D12_RESOURCE_STATE_RENDER_TARGET;
    D3D12_RESOURCE_STATES cloudDepthState =
        D3D12_RESOURCE_STATE_RENDER_TARGET;
    UINT cloudWidth = 0;
    UINT cloudHeight = 0;
    bool cloudBufferReady = false;

    // Post-processing settings, exposed in the editor UI.
    bool postBloomEnabled = true;
    // Tuned for crisp architecture: bloom is reserved for the sun, specular
    // glints and emissives — mullions, balcony edges and skyline silhouettes
    // must not bleed.
    float postBloomStrength = 0.26f;
    // The bloom threshold is applied to the exposed signal, so 1.0 is the
    // point where the filmic curve starts to clip. Only the sun, the
    // specular highlights and the emissive materials are meant to bloom.
    float postBloomThreshold = 1.12f;
    float postVignette = 0.28f;        // stronger cinematic vignette
    float postGrain = 0.018f;          // more film grain
    bool postFxaaEnabled = true;

    // Per-frame upload CBVs avoid overwriting interactions still read by the GPU.
    ComPtr<ID3D12Resource> waterInteractionCB[kFrameCount];
    void* waterInteractionMapped[kFrameCount] = {};
    D3D12_GPU_VIRTUAL_ADDRESS waterInteractionAddress[kFrameCount] = {};
    ComPtr<ID3D12Resource> sandInteractionCB[kFrameCount];
    void* sandInteractionMapped[kFrameCount] = {};
    D3D12_GPU_VIRTUAL_ADDRESS sandInteractionAddress[kFrameCount] = {};
    ComPtr<ID3D12Resource> paintTexture;
    ComPtr<ID3D12Resource> paintUpload;
    void* paintMapped = nullptr;
    UINT paintRowPitch = 0;
    UINT paintResolution = 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT paintFootprint = {};
    D3D12_GPU_DESCRIPTOR_HANDLE paintSrvGpu = {};
    bool paintPending = false;
    bool paintUploaded = false;

    // Terrain paint texture
    ComPtr<ID3D12Resource> terrainPaintTexture;
    ComPtr<ID3D12Resource> terrainPaintUpload;
    void* terrainPaintMapped = nullptr;
    UINT terrainPaintRowPitch = 0;
    UINT terrainPaintResolution = 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT terrainPaintFootprint = {};
    D3D12_GPU_DESCRIPTOR_HANDLE terrainPaintSrvGpu = {};
    bool terrainPaintPending = false;
    bool terrainPaintUploaded = false;

    Texture2D* grassTexture = nullptr;
    std::string grassTexturePath;  // cached once in EnsureAssetLibrary
    Texture2D* proceduralTerrainTexture = nullptr;
    ComPtr<ID3D12Resource> frameCB[kFrameCount];
    void* frameCBMapped[kFrameCount] = {};
    D3D12_GPU_VIRTUAL_ADDRESS frameCBAddress[kFrameCount] = {};
    ComPtr<ID3D12Resource> foliagePhysicsCB[kFrameCount];
    void* foliagePhysicsMapped[kFrameCount] = {};
    D3D12_GPU_VIRTUAL_ADDRESS foliagePhysicsAddress[kFrameCount] = {};

    ComPtr<ID3D12Resource> lineBuffer;
    void* lineMapped = nullptr;
    UINT lineCapacity = 0;
    D3D12_VERTEX_BUFFER_VIEW lineView = {};

    ComPtr<ID3D12Resource> gridBuffer;
    D3D12_VERTEX_BUFFER_VIEW gridView = {};
    UINT gridVertexCount = 0;

    // Reused per-frame scratch containers (avoid a heap allocation per frame).
    std::vector<LineVertex> overlayLines;
    std::vector<std::size_t> overlayVisibleNodes;
    std::vector<VisibleBuilding> visibleBuildingsScratch;

    // Non-owning alias: textureCache owns every Texture2D. Holding this in a
    // unique_ptr double-frees the object at Shutdown (0xC0000374).
    Texture2D* whiteTexture = nullptr;
    std::vector<Texture2D*> pendingTextures;
    std::unordered_map<std::string, std::unique_ptr<Texture2D>> textureCache;
    Texture2D* foliageAtlas = nullptr;
    Texture2D* grassBladeMaskAtlas = nullptr;
    Texture2D* treeBarkAlbedo = nullptr;
    Texture2D* treeBarkNormal = nullptr;
    Texture2D* treeBarkRoughness = nullptr;
    Texture2D* treeBarkHeight = nullptr;
    std::unordered_map<std::string, std::shared_ptr<GpuMesh>> meshCache;

    Terrain terrain;
    Water water;
    std::vector<ag3d::pcg::CityPoint> cityBoundary;
    ag3d::pcg::CityRoadGridSettings cityGridSettings;
    ag3d::pcg::CityRoadGrid cityRoadGrid;
    std::vector<ag3d::pcg::CityRoadSegment> authoredRoadSegments;
    std::vector<ag3d::pcg::CityPoint> roadDraft;
    std::vector<GpuMesh> cityRoadMeshes;
    std::vector<float> cityGradeBaseHeights;
    bool cityBoundaryDrawing = false;

    // ------------------------------------------------------------------
    //  Procedural city buildings
    // ------------------------------------------------------------------
    struct BuildingGpuEntry {
        std::shared_ptr<GpuMesh> lod[3];
        std::shared_ptr<GpuMesh> lodGlass[3];
        std::uint32_t revision[3] = {0xffffffffu, 0xffffffffu, 0xffffffffu};
        int selectedLod = -1;
    };
    ag3d::BuildingGenerator buildingGenerator;
    std::vector<BuildingGpuEntry> buildingMeshes;
    std::vector<std::vector<std::array<float, 5>>> buildingImpactHistory;
    ag3d::CityParams buildingCityParams;
    ag3d::BuildingParams buildingTestParams;
    // Tighter LOD distances: fewer high-detail blocks visible at once.
    float buildingLod0Distance = 70.0f;
    float buildingLod1Distance = 220.0f;
    int buildingLodUploadsThisFrame = 0;  // per-frame budget for LOD GPU uploads
    float buildingBlastRadius = 12.0f;
    float buildingBlastImpulse = 2500.0f;
    int buildingStyleUI = 0;
    int buildingFloorsUI = 0;
    float buildingLitFractionUI = 0.55f;
    bool showBuildings = true;
    bool roadDraftActive = false;
    bool intersectionPlacementActive = false;
    bool cityBoundaryClosed = false;
    bool cityGradeApplied = false;
    int cityBoundaryDraggedNode = -1;
    int cityDistrictType = 1;
    int manualRoadType = static_cast<int>(ag3d::pcg::CityRoadType::Avenue);
    float manualRoadWidth = 7.5f;
    float manualRoadStartOffset = 0.0f;
    float manualRoadEndOffset = 0.0f;
    std::vector<Entity> entities;
    std::shared_ptr<GpuMesh> testScoopBucketMesh;
    std::shared_ptr<GpuMesh> containerWaterPlaneMesh;
    std::shared_ptr<GpuMesh> containerSandPileMesh;
    std::vector<MaterialParticle> materialParticles;
    std::vector<SandParticle> sandSprayParticles;
    std::vector<MeshVertex> sandParticleDrawVertices;
    std::vector<const SandParticle*> sandDustDrawParticles;
    ComPtr<ID3D12Resource> sandParticleVertexBuffer[kFrameCount];
    void* sandParticleVertexMapped[kFrameCount] = {};
    D3D12_VERTEX_BUFFER_VIEW sandParticleVertexView[kFrameCount] = {};
    std::vector<MaterialImpact> pendingWaterImpacts;
    std::vector<MaterialImpact> pendingSandDeposits;
    float previousMaterialUpdateTime = 0.0f;
    float materialFrameDelta = 1.0f / 60.0f;
    int selectedEntity = -1;
    int selectionKind = 0; // 0 none, 1 entity, 2 terrain, 3 water

    // Camera
    XMFLOAT3 cameraPosition = {14.0f, 8.5f, 18.0f};
    float cameraYaw = -2.52f;
    float cameraPitch = 0.15f;
    float cameraFov = 60.0f * 3.14159265f / 180.0f;
    float cameraSpeed = 14.0f;

    XMFLOAT4X4 viewMatrix = {};
    XMFLOAT4X4 projMatrix = {};
    XMFLOAT4X4 viewProj = {};
    XMFLOAT4X4 invViewProj = {};

    // Viewport rect in screen pixels (set every frame by DrawScene).
    bool hasViewport = false;
    float viewportX = 0, viewportY = 0, viewportW = 0, viewportH = 0;
    float mouseViewportX = 0, mouseViewportY = 0;

    // The same rectangle in RENDER TARGET pixels. The 3D pass rasterises
    // exactly this rect inside the full-window scene texture, so the
    // raycast, the projection aspect and the GPU viewport all have to be
    // derived from these numbers - never from a mix of ImGui logical coords
    // and backbuffer pixels. Keeping one source of truth removes the
    // screen-space offset between the cursor and the picked point under
    // any DPI scaling.
    float renderRectX = 0, renderRectY = 0, renderRectW = 0, renderRectH = 0;
    float displayToRenderX = 1.0f, displayToRenderY = 1.0f;  // backbuffer / DisplaySize
    unsigned long long uiFrameCount = 0;
    bool rayTestDone = false;

    // UI state
    bool showOutliner = true;
    bool showRight = true;
    bool showBottom = true;
    int rightTab = 0;   // Inspector, Landscape, Water, City / Roads, ReHuman
    int bottomTab = 0;  // 0 Content Browser, 1 Console
    std::shared_ptr<ReHumanPanelState> reHumanPanel;
    int toolMode = 0;   // 0 Select, 1 Move, 2 Rotate, 3 Scale
    bool showGrid = false;
    bool showWorldPartitionGrid = false;
    bool showAbout = false;
    float time = 0.0f;
    float fps = 0.0f;
    XMFLOAT3 previousWaterCameraPosition = {};
    bool hasPreviousWaterCameraPosition = false;
    XMFLOAT3 previousSandCameraPosition = {};
    bool hasPreviousSandCameraPosition = false;
    float previousWaterInteractionTime = 0.0f;
    float lastShorelinePulseTime = 0.0f;
    bool waterSplashRequested = false;
    std::deque<RetiredTerrainMesh> retiredTerrainMeshes;
    std::uint64_t terrainRenderSerial = 0;
    ag3d::world::foliage::ProceduralFoliageSystem foliageSystem;
    bool foliageBrushEnabled = false;
    bool foliageEraseMode = false;
    float foliageLastPaintTime = -1.0f;
    float foliageBrushRadius = 6.0f;
    float foliageBrushDensity = 1.5f;
    float foliageBrushScale = 0.8f;
    int foliageBrushType = 0;
    int foliageTreeSpecies = 0;
    XMFLOAT3 foliageBrushHit = {};
    bool foliageBrushHitValid = false;
    std::uint32_t foliagePaintSeed = 37;
    XMFLOAT2 foliageWindDirection = {0.8f, 0.6f};
    float foliageWindSpeed = 1.5f;
    float foliageGustStrength = 0.22f;
    float foliageTurbulence = 0.35f;
    XMFLOAT3 environmentSunDirection = {0.42f, 0.28f, -0.88f};  // very low sun for dramatic golden hour
    XMFLOAT4 environmentSunColor = {7.0f, 4.8f, 2.4f, 1.0f};   // intense warm golden sunlight
    XMFLOAT4 environmentAmbient = {0.18f, 0.25f, 0.42f, 1.0f}; // deep blue sky ambient
    XMFLOAT4 environmentFogColor = {0.68f, 0.70f, 0.80f, 1.0f};
    float environmentExposure = 1.25f;
    float environmentFogDensity = 0.00018f;   // atmospheric haze for depth
    float environmentFogHeightFalloff = 0.025f;
    float environmentFogAmount = 0.18f;

    // Full time-of-day / weather controls (Environment panel).
    float environmentTimeOfDay = 17.6f;      // hours, 0..24
    float environmentCloudCoverage = 0.35f;   // 0 clear .. 1 storm
    float environmentNightFactor = 0.0f;      // derived, drives lit windows

    // ---------------------------------------------------------------------
    // Render instrumentation.
    //
    // The renderer had no visibility into its own cost: the only feedback
    // was the frame-rate EMA. These counters and the D3D12 timestamp query
    // heap make the cost of every pass measurable, which is the prerequisite
    // for any further optimisation work.
    // ---------------------------------------------------------------------
    struct RenderStats {
        // CPU time spent recording the command list, per pass (milliseconds).
        float cpuTotalMs = 0.0f;
        float cpuShadowMs = 0.0f;
        float cpuOpaqueMs = 0.0f;
        float cpuSkyMs = 0.0f;
        float cpuWaterMs = 0.0f;
        float cpuCloudMs = 0.0f;
        // GPU time per pass (milliseconds), from the timestamp query heap.
        float gpuTotalMs = 0.0f;
        float gpuShadowMs = 0.0f;
        float gpuTerrainMs = 0.0f;
        float gpuGrassMs = 0.0f;
        float gpuTreesMs = 0.0f;
        float gpuModelsMs = 0.0f;
        float gpuSkyMs = 0.0f;
        float gpuWaterMs = 0.0f;
        float gpuCloudMs = 0.0f;
        float gpuOverlayMs = 0.0f;
        float gpuWaterCopyMs = 0.0f;
        float gpuParticlesMs = 0.0f;
        // Per-frame counters.
        std::uint32_t drawCalls = 0;
        std::uint32_t shadowDraws = 0;
        std::uint32_t triangles = 0;
        std::uint32_t terrainTriangles = 0;
        std::uint32_t grassTriangles = 0;
        std::uint32_t treeTriangles = 0;
        std::uint32_t modelTriangles = 0;
        std::uint32_t stateChanges = 0;
        std::uint32_t culledEntities = 0;
        std::uint32_t visibleCells = 0;
        std::uint32_t totalCells = 0;
        std::uint32_t grassClumps = 0;
        bool gpuTimingsValid = false;
    };
    RenderStats renderStats;
    bool showRenderStats = false;
    int statsLogCounter = 0;

    // D3D12 timestamp queries. The heap is resolved into a small ring of
    // readback buffers; a slot is only read once the frame that wrote it is
    // guaranteed to have completed on the GPU.
    static constexpr UINT kRenderTimestampCount = 12;
    static constexpr UINT kRenderTimestampSlots = 3;
    ComPtr<ID3D12QueryHeap> timestampHeap;
    ComPtr<ID3D12Resource> timestampReadback[kRenderTimestampSlots];
    void* timestampMapped[kRenderTimestampSlots] = {};
    std::uint64_t timestampSlotFrame[kRenderTimestampSlots] = {};
    std::uint64_t renderFrameSerial = 0;
    double timestampFrequency = 0.0;
    bool timestampsSupported = false;

    // Helpers
    void EndRenderTimestamp(ID3D12GraphicsCommandList* cmd, UINT index) {
        if (timestampsSupported && timestampHeap)
            cmd->EndQuery(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                          index);
    }
    void ResolveRenderTimestamps(ID3D12GraphicsCommandList* cmd);
    void SampleRenderTimestamps();
    void CreateRenderTimestamps();

    // Landscape tooling
    int terrainTool = 0; // 0 Raise, 1 Lower, 2 Smooth, 3 Flatten
    float brushRadius = 10.0f;
    float brushStrength = 0.55f;
    bool strokeActive = false;
    float flattenHeight = 0.0f;
    XMFLOAT3 brushHit = {};
    bool brushHitValid = false;
    bool sculptMode = false;
    float terrainAmplitude = 3.2f;
    float terrainFrequency = 2.2f;
    int terrainSeed = 1337;

    // Water painting / interactivity
    bool waterPaintStroke = false;
    bool waterBrushHitValid = false;
    XMFLOAT3 waterBrushHit = {};

    // Terrain texture painting
    bool terrainPaintStroke = false;
    bool terrainBrushHitValid = false;
    XMFLOAT3 terrainBrushHit = {};

    // Camera navigation
    bool navLookActive = false;
    bool navPanActive = false;

    // Drag transform state
    bool transformDragging = false;
    ImVec2 transformDragStart = {};
    XMFLOAT3 transformStartPosition = {};
    XMFLOAT3 transformStartRotation = {};
    XMFLOAT3 transformStartScale = {};

    // Content browser
    fs::path assetRoot;
    fs::path currentDirectory;
    std::string searchText;
    int filter = 0; // 0 all, 1 models, 2 textures, 3 audio, 4 materials, 5 scenes
    std::vector<ContentEntry> entries;
    bool entriesDirty = true;
    std::string selectedAssetPath;
    std::string statusMessage;
    float statusTimer = 0.0f;
    char searchBuffer[128] = {};

    // Methods
    bool Initialize(const GpuServices& services, HWND window, uint32_t w, uint32_t h);
    void Shutdown();
    void Resize(uint32_t w, uint32_t h);

    bool CreatePipelines();
    bool CreateDepthBuffer();
    bool CreateFrameConstants();
    bool CreateLineBuffer(UINT capacity);
    bool CreateWhiteTexture();
    bool CreateFoliageAtlas();
    bool CreateGrassBladeMask();
    bool CreateCloudNoiseTexture();
    bool CreateWaterSimulation();
    bool CreateSandSimulation();
    bool CreateWaterSceneColorTexture();
    bool CreatePostProcessResources();
    bool CreateSandParticleBuffers();
    void RunWaterSimulation(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex);
    void RunSandSimulation(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex);
    Texture2D* CreateTexture(const std::string& key, const unsigned char* rgba, int width, int height);
    Texture2D* CreateProceduralTerrainTexture();
    bool CreateGrid();
    bool CreateShadowResources();
    bool CreateSkyRenderTarget();
    bool UpdateHeightTexture();
    void ProcessHeightTexture(ID3D12GraphicsCommandList* cmd);
    bool AllocateSrv(D3D12_CPU_DESCRIPTOR_HANDLE& cpu, D3D12_GPU_DESCRIPTOR_HANDLE& gpu);
    bool CreateShaderFromFile(const char* file, const char* entry, const char* target,
                              ComPtr<ID3DBlob>& outBlob,
                              const char* defineName = nullptr, const char* defineValue = "1");
    bool CreateShaderFromSource(const char* source, const char* file, const char* entry,
                                const char* target, ComPtr<ID3DBlob>& outBlob);

    Texture2D* LoadTexture(const std::string& path, int maxDimension);
    bool CreateMesh(const std::vector<MeshVertex>& vertices,
                    const std::vector<uint32_t>& indices, GpuMesh& outMesh);
    bool CreateReHumanMesh(const std::vector<ag3d::rehuman::ReHumanVertex>& vertices,
                           const std::vector<std::uint32_t>& indices, GpuMesh& outMesh);
    bool BuildReHumanGpuMeshes(Entity& entity);
    std::shared_ptr<GpuMesh> LoadModelMesh(const std::string& path);
    void AddReHumanEntity(const std::shared_ptr<ag3d::rehuman::ReHumanCharacter>& character,
                          const XMFLOAT3& position);
    void ProcessPendingTextures(ID3D12GraphicsCommandList* cmd);
    void ProcessCloudNoiseTexture(ID3D12GraphicsCommandList* cmd);
    void UploadLines(ID3D12GraphicsCommandList* cmd, const std::vector<LineVertex>& lines);

    void EnsureAssetLibrary();
    void RefreshEntries();
    void Log(const std::string& message);
    void SetStatus(const std::string& message);

    void NewScene();
    bool SaveSceneToPath(const fs::path& path);
    bool LoadSceneFromPath(const fs::path& path);
    void GenerateTerrain(UINT resolution, float size, float amplitude,
                         float frequency, UINT seed, float depth = 0.0f);
    void RebuildTerrainMesh();
    bool GenerateCityGrid(bool gradeTerrain);
    void CommitRoadDraft();
    void PlaceManualIntersection(const XMFLOAT3& hit);
    bool RebuildCityRoadMeshes();
    bool RefreshFoliageRoadExclusions();
    void ClearCityGrid(bool restoreTerrain);
    bool GenerateBuildings();
    void ApplyTimeOfDay();
    void ClearBuildings();
    bool UploadBuildingLod(uint32_t id, ag3d::LODLevel lod);
    void RebuildBuildingGpuMeshes();
    void RebuildDamagedBuildingMeshes();
    void AppendBuildingImpact(uint32_t index, const float impact[5]);
    bool ApplyBuildingImpactAt(const XMFLOAT3& position, float radius,
                               float impulse);
    void UpdateTerrainPartition();
    void UpdateFoliagePhysics(uint32_t frameIndex);
    float SampleTerrainHeight(float x, float z) const;
    bool WaterSurfaceExposedAt(float x, float z,
                               const Entity* ignoredEntity = nullptr) const;
    bool RaycastTerrain(const XMFLOAT3& origin, const XMFLOAT3& direction, XMFLOAT3& hit) const;
    void CreateWater();
    void RebuildWaterMesh();
    void AddModelEntity(const std::string& path, const XMFLOAT3& position);
    void AddAudioEntity(const std::string& path, const XMFLOAT3& position);
    void AddPrimitiveCube();
    void SpawnTestScoopBucket();
    bool CreateMaterialContainerVisuals();
    void UpdateMaterialContainers();
    void UpdateMaterialParticles();
    void UpdateSandSprayParticles();
    void EmitSandSpray(const XMFLOAT3& position, float halfWidth,
                       float halfDepth, const XMFLOAT3& movement,
                       float intensity, float seed);
    void DeleteSelected();
    void DuplicateSelected();
    void FocusSelected();
    void ApplyTerrainBrush(float worldX, float worldZ, float deltaSeconds);
    void PaintWater(float worldX, float worldZ);
    void UpdateWaterInteractions(uint32_t frameIndex);
    void UpdateSandInteractions(uint32_t frameIndex);
    bool UpdatePaintTexture();
    void ProcessPaintTexture(ID3D12GraphicsCommandList* cmd);
    bool UpdateTerrainPaintTexture();
    void ProcessTerrainPaintTexture(ID3D12GraphicsCommandList* cmd);
    void PaintTerrain(float worldX, float worldZ);

    XMFLOAT3 EntityCenter(const Entity& entity) const;
    int PickEntity(const XMFLOAT3& origin, const XMFLOAT3& direction) const;
    bool ScreenRay(ImVec2 canvasMin, ImVec2 canvasSize, XMFLOAT3& origin, XMFLOAT3& direction) const;
    void RecomputeCamera();

    void DrawMenuBar();
    void DrawOutliner(const ImVec2& pos, const ImVec2& size);
    void DrawRightPanel(const ImVec2& pos, const ImVec2& size);
    void DrawInspectorTab();
    void DrawLandscapeTab();
    void DrawWaterTab();
    void DrawCityRoadTab();
    void DrawScenePanel(const ImVec2& pos, const ImVec2& size, float deltaSeconds);
    void DrawBottomPanel(const ImVec2& pos, const ImVec2& size);
    void DrawContentBrowser();
    void DrawConsole();
    void DrawAboutModal();
    void HandleViewport(ImVec2 canvasMin, ImVec2 canvasSize, bool hovered,
                        bool active, float deltaSeconds);
    void ActivateContentEntry(const ContentEntry& entry);
    void DropAsset(const std::string& path, const XMFLOAT3& position);
    void ApplyStyle();

    void Render3D(ID3D12GraphicsCommandList* cmd, ID3D12Resource* renderTarget,
                  D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t frameIndex);
    void Draw(float deltaSeconds);
};

// ============================================================================
// Shaders
// ============================================================================

// Locates the directory that holds the runtime shaders.
//
// The editor compiles its shaders when it starts, so the directory has to be
// found without any user interaction. The lookup order is:
//
//   1. the AG3D_SHADER_DIR environment variable,
//   2. a "Shaders" folder next to the executable (a self-contained build),
//   3. the source tree.
//
// The result is cached because it is needed for every shader file.
static const std::string& ShaderDirectory() {
    static std::string cached;
    static bool resolved = false;
    if (resolved)
        return cached;
    resolved = true;

    const auto directoryExists = [](const std::string& path) {
        if (path.empty())
            return false;
        const DWORD attributes = GetFileAttributesA(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
               (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    };

    // 1. Explicit override.
    char environment[1024] = {};
    const DWORD length = GetEnvironmentVariableA(
        "AG3D_SHADER_DIR", environment, sizeof(environment));
    if (length > 0 && length < sizeof(environment)) {
        std::string path(environment, length);
        if (!path.empty() && path.back() != '/' && path.back() != '\\')
            path += '/';
        if (directoryExists(path)) {
            cached = path;
            ag3d::Log("Shader directory (environment): %s", cached.c_str());
            return cached;
        }
    }

    // 2. A Shaders folder next to the executable.
    char modulePath[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, modulePath, MAX_PATH) > 0) {
        std::string executable(modulePath);
        const std::size_t slash = executable.find_last_of("/\\");
        if (slash != std::string::npos) {
            std::string local = executable.substr(0, slash + 1) + "Shaders/";
            if (directoryExists(local)) {
                cached = local;
                ag3d::Log("Shader directory (executable): %s", cached.c_str());
                return cached;
            }
        }
    }

    // 3. The source tree.
    const std::string source = "F:/AG3D/AG3dC++/src/Shaders/";
    if (directoryExists(source)) {
        cached = source;
        ag3d::Log("Shader directory (source tree): %s", cached.c_str());
        return cached;
    }

    cached = source;
    ag3d::Log("Shader directory not found, falling back to %s",
              cached.c_str());
    return cached;
}

static HRESULT g_lastUploadHr = S_OK;

bool CreateUploadResource(ID3D12Device* device, UINT64 size,
                                 ComPtr<ID3D12Resource>& outResource, void** outMapped) {
    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = (size + 255ull) & ~255ull;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                 D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                 IID_PPV_ARGS(&outResource));
    g_lastUploadHr = hr;
    if (FAILED(hr))
        return false;

    if (outMapped) {
        void* mapped = nullptr;
        hr = outResource->Map(0, nullptr, &mapped);
        g_lastUploadHr = hr;
        if (FAILED(hr))
            return false;
        *outMapped = mapped;
    }
    return true;
}

static void DownscaleRgba(const unsigned char* source, int sourceWidth, int sourceHeight,
                          int maxDimension, std::vector<unsigned char>& out, int& outWidth,
                          int& outHeight) {
    const int largest = std::max(sourceWidth, sourceHeight);
    if (largest <= maxDimension) {
        out.assign(source, source + static_cast<size_t>(sourceWidth) * sourceHeight * 4);
        outWidth = sourceWidth;
        outHeight = sourceHeight;
        return;
    }

    const int factor = (largest + maxDimension - 1) / maxDimension;
    outWidth = std::max(1, sourceWidth / factor);
    outHeight = std::max(1, sourceHeight / factor);
    out.assign(static_cast<size_t>(outWidth) * outHeight * 4, 0);

    for (int y = 0; y < outHeight; ++y) {
        for (int x = 0; x < outWidth; ++x) {
            int r = 0, g = 0, b = 0, a = 0, count = 0;
            for (int sy = 0; sy < factor; ++sy) {
                for (int sx = 0; sx < factor; ++sx) {
                    const int px = x * factor + sx;
                    const int py = y * factor + sy;
                    if (px >= sourceWidth || py >= sourceHeight)
                        continue;
                    const unsigned char* p = &source[(static_cast<size_t>(py) * sourceWidth + px) * 4];
                    r += p[0]; g += p[1]; b += p[2]; a += p[3];
                    ++count;
                }
            }
            if (count == 0) count = 1;
            unsigned char* dst = &out[(static_cast<size_t>(y) * outWidth + x) * 4];
            dst[0] = static_cast<unsigned char>(r / count);
            dst[1] = static_cast<unsigned char>(g / count);
            dst[2] = static_cast<unsigned char>(b / count);
            dst[3] = static_cast<unsigned char>(a / count);
        }
    }
}

// ============================================================================
// Initialization and GPU resources
// ============================================================================
bool EditorApp::Impl::Initialize(const GpuServices& services, HWND window, uint32_t w, uint32_t h) {
    gpu = services;
    hwnd = window;
    width = w;
    height = h;

    if (!gpu.device || !gpu.srvHeap || !gpu.srvCursor || gpu.srvCapacity == 0) {
        error = "invalid GPU services";
        return false;
    }

    auto deviceState = [&](const char* step) {
        std::ofstream diag("F:/AG3D/Release/editor_diag.txt", std::ios::app);
        if (diag)
            diag << step << " reason=0x" << std::hex
                 << static_cast<unsigned>(gpu.device->GetDeviceRemovedReason()) << "\n";
    };
    {
        std::ofstream diag("F:/AG3D/Release/editor_diag.txt", std::ios::trunc);
        diag << "init start\n";
    }

    if (!CreateFrameConstants()) return false;
    deviceState("frame constants");
    if (!CreatePipelines()) return false;
    deviceState("pipelines");
    if (!CreateDepthBuffer()) return false;
    deviceState("depth buffer");
    if (!CreateShadowResources()) return false;
    deviceState("shadow resources");
    if (!CreateLineBuffer(32768)) return false;
    deviceState("line buffer");
    if (!CreateGrid()) return false;
    deviceState("grid");
    if (!CreateWhiteTexture()) return false;
    deviceState("white texture");
    if (!CreateFoliageAtlas()) return false;
    deviceState("foliage atlas");
    if (!CreateGrassBladeMask()) return false;
    deviceState("grass blade mask");
    if (!CreateCloudNoiseTexture()) return false;
    deviceState("cloud noise texture");
    if (!CreateWaterSimulation()) return false;
    deviceState("water simulation");
    if (!CreateSandSimulation()) return false;
    deviceState("sand simulation");
    // The post-processing targets have to exist before the water scene
    // colour, because the water refraction copy has to match the format of
    // the texture it copies from.
    if (!CreatePostProcessResources()) return false;
    deviceState("post-processing resources");
    if (!CreateWaterSceneColorTexture()) return false;
    deviceState("water scene color");
    if (!CreateMaterialContainerVisuals()) return false;
    deviceState("sand particle resources");
    if (!UpdateHeightTexture()) return false;
    deviceState("height texture");
    CreateRenderTimestamps();

    ApplyStyle();
    EnsureAssetLibrary();
    const fs::path barkTextureDir = assetRoot / "Textures" / "textures";
    treeBarkAlbedo = LoadTexture(
        (barkTextureDir / "pine_bark_diff_4k.jpg").string(), 2048);
    treeBarkNormal = LoadTexture(
        (barkTextureDir / "pine_bark_normal_2k.png").string(), 1024);
    treeBarkRoughness = LoadTexture(
        (barkTextureDir / "pine_bark_roughness_2k.png").string(), 1024);
    treeBarkHeight = LoadTexture(
        (barkTextureDir / "pine_bark_disp_4k.png").string(), 1024);
    if (!treeBarkAlbedo || !treeBarkNormal ||
        !treeBarkRoughness || !treeBarkHeight) {
        error = "failed to load tree bark PBR textures from " +
                barkTextureDir.string();
        return false;
    }
    RefreshEntries();
    NewScene();

    // Dev harness: AG3D_DEMO_CITY=1 spawns the default procedural city and
    // places the camera on a street so screenshot runs exercise the building,
    // glass and cloud depth paths without any manual UI interaction.
    if (std::getenv("AG3D_DEMO_CITY")) {
        cityBoundary = {{-420.0f, -360.0f}, {420.0f, -360.0f},
                        {420.0f, 360.0f}, {-420.0f, 360.0f}};
        cityBoundaryClosed = true;
        cityDistrictType = static_cast<int>(
            ag3d::pcg::CityDistrictType::DowntownHighRise);
        cityGridSettings.blockSpacing = 90.0f;
        cityGridSettings.lineJitter = 0.0f;
        cityGridSettings.waterfrontPromenade = false;
        if (GenerateCityGrid(false)) {
            buildingCityParams.blocksX = 4;
            buildingCityParams.blocksZ = 4;
            GenerateBuildings();
        }
        // Street-level demo camera: sit on the first generated road and look
        // straight down it, so screenshots always show asphalt/markings/curbs.
        if (!cityRoadGrid.roads.empty()) {
            const auto& road = cityRoadGrid.roads.front();
            const float dx = road.end.x - road.start.x;
            const float dz = road.end.z - road.start.z;
            const float len = std::sqrt(dx * dx + dz * dz);
            const float mx = (road.start.x + road.end.x) * 0.5f;
            const float mz = (road.start.z + road.end.z) * 0.5f;
            cameraPosition = {mx, SampleTerrainHeight(mx, mz) + 2.6f, mz};
            cameraYaw = len > 1.0e-3f ? std::atan2(dx, dz) : 0.0f;
            cameraPitch = -0.06f;
        } else {
            cameraPosition = {6.0f, 8.0f, -80.0f};
            cameraYaw = 0.10f;
            cameraPitch = 0.13f;
        }
        RecomputeCamera();
    }

    ready = true;
    RecomputeCamera();
    Log("Editor initialized: content browser, scene, landscape and water ready.");
    return true;
}

void EditorApp::Impl::Shutdown() {
    ready = false;
    pendingTextures.clear();
    textureCache.clear();
    meshCache.clear();
    entities.clear();
    terrain = Terrain{};
    water = Water{};
    lineBuffer.Reset();
    gridBuffer.Reset();
    depthBuffer.Reset();
    dsvHeap.Reset();
    dsvHandle = {};
    dsvReadOnlyHandle = {};
    depthSrvCpu = {};
    depthSrvGpu = {};
    depthResourceState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    rootSignature.Reset();
    psoLit.Reset();
    psoProp.Reset();
    psoBuilding.Reset();
    psoBuildingGlass.Reset();
    psoParticle.Reset();
    psoBright.Reset();
    psoDownsample.Reset();
    psoUpsample.Reset();
    psoComposite.Reset();
    psoFxaa.Reset();
    psoWater.Reset();
    psoTreeFoliage.Reset();
    psoLine.Reset();
    psoLineDisplay.Reset();
    psoSky.Reset();
    psoCloud.Reset();
    psoCloudComposite.Reset();
    psoWaterSimulation.Reset();
    psoSandSimulation.Reset();
    psoShadow.Reset();
    psoTreeShadow.Reset();
    foliageAtlas = nullptr;
    grassBladeMaskAtlas = nullptr;
    shadowMap.Reset();
    shadowDsvHeap.Reset();
    shadowDsv = {};
    shadowSrvCpu = {};
    shadowSrvGpu = {};
    shadowRead = false;
    if (heightUpload && heightMapped) {
        heightUpload->Unmap(0, nullptr);
        heightMapped = nullptr;
    }
    if (cloudNoiseUpload && cloudNoiseMapped) {
        cloudNoiseUpload->Unmap(0, nullptr);
        cloudNoiseMapped = nullptr;
    }
    cloudNoiseTexture.Reset();
    cloudNoiseUpload.Reset();
    cloudNoiseFootprint = {};
    cloudNoiseSrvGpu = {};
    cloudNoiseUploaded = false;
    heightTexture.Reset();
    heightUpload.Reset();
    heightResolution = 0;
    heightPending = false;
    heightUploaded = false;
    heightSrvGpu = {};
    heightFallback.Reset();
    heightFallbackSrvGpu = {};
    for (UINT i = 0; i < kFrameCount; ++i) {
        if (waterInteractionCB[i] && waterInteractionMapped[i]) {
            waterInteractionCB[i]->Unmap(0, nullptr);
            waterInteractionMapped[i] = nullptr;
        }
        waterInteractionCB[i].Reset();
        waterInteractionAddress[i] = 0;
        if (sandInteractionCB[i] && sandInteractionMapped[i]) {
            sandInteractionCB[i]->Unmap(0, nullptr);
            sandInteractionMapped[i] = nullptr;
        }
        sandInteractionCB[i].Reset();
        sandInteractionAddress[i] = 0;
    }
    for (UINT i = 0; i < 2; ++i) {
        waterSimulationState[i].Reset();
        waterSimulationRtv[i] = {};
        waterSimulationSrv[i] = {};
        waterSimulationResourceState[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }
    waterSimulationRtvHeap.Reset();
    waterSimulationReadIndex = 0;
    waterSimulationInitialized = false;
    waterSimulationHasCenter = false;
    waterSimulationLastTime = 0.0f;
    for (UINT i = 0; i < 2; ++i) {
        sandSimulationState[i].Reset();
        sandSimulationRtv[i] = {};
        sandSimulationSrv[i] = {};
        sandSimulationResourceState[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }
    sandSimulationRtvHeap.Reset();
    sandSimulationReadIndex = 0;
    sandSimulationInitialized = false;
    sandSimulationHasCenter = false;
    sandSimulationLastTime = 0.0f;
    waterSceneColorTexture.Reset();
    waterSceneColorSrvCpu = {};
    waterSceneColorSrvGpu = {};
    waterSceneColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    sceneColorTexture.Reset();
    sceneColorSrvCpu = {};
    sceneColorSrvGpu = {};
    sceneColorRtvCpu = {};
    sceneColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    for (UINT i = 0; i < kPostBloomLevels; ++i) {
        bloomTexture[i].Reset();
        bloomSrvCpu[i] = {};
        bloomSrvGpu[i] = {};
        bloomRtvCpu[i] = {};
    }
    ldrTexture.Reset();
    ldrSrvCpu = {};
    ldrSrvGpu = {};
    ldrRtvCpu = {};
    cloudColorTexture.Reset();
    cloudDepthTexture.Reset();
    cloudColorSrvCpu = {};
    cloudColorSrvGpu = {};
    cloudDepthSrvCpu = {};
    cloudDepthSrvGpu = {};
    cloudColorRtvCpu = {};
    cloudDepthRtvCpu = {};
    cloudColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cloudDepthState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cloudWidth = 0;
    cloudHeight = 0;
    cloudBufferReady = false;
    postRtvHeap.Reset();
    postRtvDescriptorSize = 0;
    postProcessReady = false;
    if (paintUpload && paintMapped) {
        paintUpload->Unmap(0, nullptr);
        paintMapped = nullptr;
    }
    paintTexture.Reset();
    paintUpload.Reset();
    paintResolution = 0;
    paintPending = false;
    paintUploaded = false;
    paintSrvGpu = {};

    terrainPaintTexture.Reset();
    if (terrainPaintUpload && terrainPaintMapped) {
        terrainPaintUpload->Unmap(0, nullptr);
        terrainPaintMapped = nullptr;
    }
    terrainPaintUpload.Reset();
    terrainPaintResolution = 0;
    terrainPaintPending = false;
    terrainPaintUploaded = false;
    terrainPaintSrvGpu = {};
    testScoopBucketMesh.reset();
    containerWaterPlaneMesh.reset();
    containerSandPileMesh.reset();
    materialParticles.clear();
    sandSprayParticles.clear();
    sandParticleDrawVertices.clear();
    sandDustDrawParticles.clear();
    for (UINT i = 0; i < kFrameCount; ++i) {
        if (sandParticleVertexBuffer[i] && sandParticleVertexMapped[i]) {
            sandParticleVertexBuffer[i]->Unmap(0, nullptr);
            sandParticleVertexMapped[i] = nullptr;
        }
        sandParticleVertexBuffer[i].Reset();
        sandParticleVertexView[i] = {};
    }
    pendingWaterImpacts.clear();
    pendingSandDeposits.clear();
    for (UINT i = 0; i < kFrameCount; ++i) {
        if (frameCBMapped[i] && frameCB[i]) {
            frameCB[i]->Unmap(0, nullptr);
            frameCBMapped[i] = nullptr;
        }
        frameCB[i].Reset();
        if (foliagePhysicsMapped[i] && foliagePhysicsCB[i]) {
            foliagePhysicsCB[i]->Unmap(0, nullptr);
            foliagePhysicsMapped[i] = nullptr;
        }
        foliagePhysicsCB[i].Reset();
    }
    // Unmap the timestamp readback buffers before releasing them: they are
    // persistently mapped, and destroying a mapped resource is the same
    // destroyed-while-mapped UB class as the old whiteTexture double-free.
    for (UINT slot = 0; slot < kRenderTimestampSlots; ++slot) {
        if (timestampReadback[slot] && timestampMapped[slot]) {
            timestampReadback[slot]->Unmap(0, nullptr);
            timestampMapped[slot] = nullptr;
        }
        timestampReadback[slot].Reset();
        timestampSlotFrame[slot] = 0;
    }
    whiteTexture = nullptr;
}

void EditorApp::Impl::Resize(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0)
        return;
    width = w;
    height = h;
    if (ready) {
        CreateDepthBuffer();
        CreatePostProcessResources();
        CreateWaterSceneColorTexture();
    }
}

bool EditorApp::Impl::CreateShaderFromFile(const char* file, const char* entry,
                                           const char* target, ComPtr<ID3DBlob>& outBlob,
                                           const char* defineName, const char* defineValue) {
    const std::string path = ShaderDirectory() + file;
    
    // Check file exists first
    DWORD attrs = GetFileAttributesA(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        std::string message = "SHADER FILE MISSING: " + path;
        error = message;
        ag3d::Log("%s", message.c_str());
        MessageBoxA(hwnd, message.c_str(), "Shader Load Error", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return false;
    }
    
    std::wstring wide(path.begin(), path.end());
    ComPtr<ID3DBlob> errors;
    D3D_SHADER_MACRO macros[2] = {};
    int macroCount = 0;
    if (defineName) {
        macros[0].Name = defineName;
        macros[0].Definition = defineValue;
        macroCount = 1;
    }
    const HRESULT hr = D3DCompileFromFile(
        wide.c_str(), macros,
        reinterpret_cast<ID3DInclude*>(D3D_COMPILE_STANDARD_FILE_INCLUDE), entry, target,
        D3DCOMPILE_ENABLE_STRICTNESS, 0, &outBlob, &errors);
    if (FAILED(hr)) {
        std::string message = "HLSL compile failed: " + path + " [" + entry + ", " + target + "]";
        if (defineName) message += " [" + std::string(defineName) + "=" + defineValue + "]";
        if (errors) {
            message += "\n";
            message.append(static_cast<const char*>(errors->GetBufferPointer()),
                           errors->GetBufferSize());
        }
        error = message;
        ag3d::Log("%s", message.c_str());
        MessageBoxA(hwnd, message.c_str(), "Shader Compile Error", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return false;
    }
    ag3d::Log("HLSL ok: %s [%s]%s", file, entry, defineName ? " [define]" : "");
    return true;
}

bool EditorApp::Impl::CreateShaderFromSource(const char* source, const char* file,
                                             const char* entry, const char* target,
                                             ComPtr<ID3DBlob>& outBlob) {
    const std::string path = ShaderDirectory() + file;
    ComPtr<ID3DBlob> errors;
    const HRESULT hr = D3DCompile(
        source, std::strlen(source), path.c_str(), nullptr,
        D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target, D3DCOMPILE_ENABLE_STRICTNESS,
        0, &outBlob, &errors);
    if (FAILED(hr)) {
        std::string message = "HLSL compile failed: " + path + " [" + entry + ", " + target + "]";
        if (errors) {
            message += "\n";
            message.append(static_cast<const char*>(errors->GetBufferPointer()),
                           errors->GetBufferSize());
        }
        error = message;
        ag3d::Log("%s", message.c_str());
        MessageBoxA(hwnd, message.c_str(), "Shader Compile Error",
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return false;
    }
    ag3d::Log("HLSL ok: %s [%s]", file, entry);
    return true;
}

bool EditorApp::Impl::AllocateSrv(D3D12_CPU_DESCRIPTOR_HANDLE& cpuOut,
                                  D3D12_GPU_DESCRIPTOR_HANDLE& gpuOut) {
    if (!gpu.srvHeap || !gpu.srvCursor || gpu.srvCapacity == 0)
        return false;
    const UINT index = (*gpu.srvCursor) % gpu.srvCapacity;
    (*gpu.srvCursor) = (*gpu.srvCursor + 1) % gpu.srvCapacity;
    cpuOut = gpu.srvHeap->GetCPUDescriptorHandleForHeapStart();
    cpuOut.ptr += static_cast<SIZE_T>(index) * gpu.srvDescriptorSize;
    gpuOut = gpu.srvHeap->GetGPUDescriptorHandleForHeapStart();
    gpuOut.ptr += static_cast<UINT64>(index) * gpu.srvDescriptorSize;
    return true;
}

bool EditorApp::Impl::CreateShadowResources() {
    const UINT shadowSize = 4096;  // 4x higher res for crisp shadows

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = shadowSize;
    desc.Height = shadowSize;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clear = {};
    clear.Format = DXGI_FORMAT_D32_FLOAT;
    clear.DepthStencil.Depth = 1.0f;

    HRESULT hr = gpu.device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
        IID_PPV_ARGS(&shadowMap));
    if (FAILED(hr)) {
        error = "shadow map creation failed";
        return false;
    }

    if (!shadowDsvHeap) {
        D3D12_DESCRIPTOR_HEAP_DESC dsvDesc = {};
        dsvDesc.NumDescriptors = 1;
        dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hr = gpu.device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&shadowDsvHeap));
        if (FAILED(hr)) {
            error = "shadow DSV heap creation failed";
            return false;
        }
    }
    shadowDsv = shadowDsvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv = {};
    dsv.Format = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    gpu.device->CreateDepthStencilView(shadowMap.Get(), &dsv, shadowDsv);

    if (!AllocateSrv(shadowSrvCpu, shadowSrvGpu)) {
        error = "shadow SRV allocation failed";
        return false;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R32_FLOAT;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    gpu.device->CreateShaderResourceView(shadowMap.Get(), &srv, shadowSrvCpu);
    return true;
}

bool EditorApp::Impl::UpdateHeightTexture() {
    UINT resolution = 2;
    const float* source = nullptr;
    if (terrain.exists && terrain.resolution >= 2 &&
        terrain.heights.size() == static_cast<size_t>(terrain.resolution) * terrain.resolution) {
        resolution = terrain.resolution;
        source = terrain.heights.data();
    }

    if (!heightTexture || resolution != heightResolution) {
        if (heightUpload && heightMapped) {
            heightUpload->Unmap(0, nullptr);
            heightMapped = nullptr;
        }
        heightTexture.Reset();
        heightUpload.Reset();
        heightResolution = resolution;

        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = resolution;
        desc.Height = resolution;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        HRESULT hr = gpu.device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&heightTexture));
        if (FAILED(hr)) {
            error = "height texture creation failed";
            return false;
        }

        heightRowPitch = (resolution * sizeof(float) + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                         ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        const UINT64 uploadSize = static_cast<UINT64>(heightRowPitch) * resolution;
        if (!CreateUploadResource(gpu.device, uploadSize, heightUpload, &heightMapped)) {
            error = "height upload buffer creation failed";
            return false;
        }

        heightFootprint = {};
        heightFootprint.Footprint.Format = DXGI_FORMAT_R32_FLOAT;
        heightFootprint.Footprint.Width = resolution;
        heightFootprint.Footprint.Height = resolution;
        heightFootprint.Footprint.Depth = 1;
        heightFootprint.Footprint.RowPitch = heightRowPitch;

        D3D12_CPU_DESCRIPTOR_HANDLE cpu;
        D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle;
        if (!AllocateSrv(cpu, gpuHandle)) {
            error = "height SRV allocation failed";
            return false;
        }
        heightSrvGpu = gpuHandle;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        gpu.device->CreateShaderResourceView(heightTexture.Get(), &srv, cpu);

        heightUploaded = false;
    }

    if (!heightMapped)
        return false;

    float* destination = static_cast<float*>(heightMapped);
    for (UINT z = 0; z < resolution; ++z) {
        float* row = reinterpret_cast<float*>(reinterpret_cast<unsigned char*>(destination) +
                                              static_cast<size_t>(z) * heightRowPitch);
        for (UINT x = 0; x < resolution; ++x) {
            float value = source ? source[static_cast<size_t>(z) * resolution + x] : -1000.0f;
            row[x] = value;
        }
    }
    heightPending = true;
    return true;
}

void EditorApp::Impl::ProcessHeightTexture(ID3D12GraphicsCommandList* cmd) {
    if (!heightPending || !heightTexture)
        return;

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = heightTexture.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (heightUploaded) {
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1, &barrier);
    }

    D3D12_TEXTURE_COPY_LOCATION destination = {};
    destination.pResource = heightTexture.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION source = {};
    source.pResource = heightUpload.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint = heightFootprint;
    cmd->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd->ResourceBarrier(1, &barrier);

    heightUploaded = true;
    heightPending = false;
}

bool EditorApp::Impl::UpdatePaintTexture() {
    if (!water.exists)
        return false;

    const UINT resolution = Water::paintResolution;
    const size_t texels = static_cast<size_t>(resolution) * resolution;
    if (water.paint.size() != texels) {
        water.paint.assign(texels, XMFLOAT4{0.0f, 0.0f, 0.0f, 0.0f});
        water.paintDirty = true;
    }

    if (!paintTexture || resolution != paintResolution) {
        if (paintUpload && paintMapped) {
            paintUpload->Unmap(0, nullptr);
            paintMapped = nullptr;
        }
        paintTexture.Reset();
        paintUpload.Reset();
        paintResolution = resolution;

        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = resolution;
        desc.Height = resolution;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        HRESULT hr = gpu.device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&paintTexture));
        if (FAILED(hr)) {
            error = "paint texture creation failed";
            return false;
        }

        paintRowPitch = (resolution * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                        ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        const UINT64 uploadSize = static_cast<UINT64>(paintRowPitch) * resolution;
        if (!CreateUploadResource(gpu.device, uploadSize, paintUpload, &paintMapped)) {
            error = "paint upload buffer creation failed";
            return false;
        }

        paintFootprint = {};
        paintFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        paintFootprint.Footprint.Width = resolution;
        paintFootprint.Footprint.Height = resolution;
        paintFootprint.Footprint.Depth = 1;
        paintFootprint.Footprint.RowPitch = paintRowPitch;

        D3D12_CPU_DESCRIPTOR_HANDLE cpu;
        D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle;
        if (!AllocateSrv(cpu, gpuHandle)) {
            error = "paint SRV allocation failed";
            return false;
        }
        paintSrvGpu = gpuHandle;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        gpu.device->CreateShaderResourceView(paintTexture.Get(), &srv, cpu);

        paintUploaded = false;
        water.paintDirty = true;
    }

    // Terrain paint texture initialization
    if (terrain.exists) {
        const UINT terrainRes = terrain.paintResolution;
        const size_t terrainTexels = static_cast<size_t>(terrainRes) * terrainRes;
        if (terrain.paint.size() != terrainTexels) {
            terrain.paint.assign(terrainTexels, XMFLOAT4{1.0f, 0.0f, 0.0f, 0.0f});
            terrain.paintDirty = true;
        }

        if (!terrainPaintTexture || terrainRes != terrainPaintResolution) {
            if (terrainPaintUpload && terrainPaintMapped) {
                terrainPaintUpload->Unmap(0, nullptr);
                terrainPaintMapped = nullptr;
            }
            terrainPaintTexture.Reset();
            terrainPaintUpload.Reset();
            terrainPaintResolution = terrainRes;

            D3D12_HEAP_PROPERTIES heap = {};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC desc = {};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width = terrainRes;
            desc.Height = terrainRes;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            HRESULT hr = gpu.device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&terrainPaintTexture));
            if (FAILED(hr)) {
                error = "terrain paint texture creation failed";
                return false;
            }

            terrainPaintRowPitch = (terrainRes * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                                   ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
            const UINT64 uploadSize = static_cast<UINT64>(terrainPaintRowPitch) * terrainRes;
            if (!CreateUploadResource(gpu.device, uploadSize, terrainPaintUpload, &terrainPaintMapped)) {
                error = "terrain paint upload buffer creation failed";
                return false;
            }

            terrainPaintFootprint = {};
            terrainPaintFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            terrainPaintFootprint.Footprint.Width = terrainRes;
            terrainPaintFootprint.Footprint.Height = terrainRes;
            terrainPaintFootprint.Footprint.Depth = 1;
            terrainPaintFootprint.Footprint.RowPitch = terrainPaintRowPitch;

            D3D12_CPU_DESCRIPTOR_HANDLE cpu;
            D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle;
            if (!AllocateSrv(cpu, gpuHandle)) {
                error = "terrain paint SRV allocation failed";
                return false;
            }
            terrainPaintSrvGpu = gpuHandle;
            D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
            srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            gpu.device->CreateShaderResourceView(terrainPaintTexture.Get(), &srv, cpu);

            terrainPaintUploaded = false;
            terrain.paintDirty = true;
        }
    }

    if (!paintMapped)
        return false;
    if (!water.paintDirty && paintUploaded)
        return false;

    unsigned char* destination = static_cast<unsigned char*>(paintMapped);
    for (UINT z = 0; z < resolution; ++z) {
        unsigned char* row = destination + static_cast<size_t>(z) * paintRowPitch;
        for (UINT x = 0; x < resolution; ++x) {
            const XMFLOAT4& c = water.paint[static_cast<size_t>(z) * resolution + x];
            row[x * 4 + 0] = static_cast<unsigned char>(std::clamp(c.x, 0.0f, 1.0f) * 255.0f);
            row[x * 4 + 1] = static_cast<unsigned char>(std::clamp(c.y, 0.0f, 1.0f) * 255.0f);
            row[x * 4 + 2] = static_cast<unsigned char>(std::clamp(c.z, 0.0f, 1.0f) * 255.0f);
            row[x * 4 + 3] = static_cast<unsigned char>(std::clamp(c.w, 0.0f, 1.0f) * 255.0f);
        }
    }
    paintPending = true;
    water.paintDirty = false;

    // Upload terrain paint
    if (terrain.exists && terrainPaintMapped && terrain.paintDirty) {
        unsigned char* terrainDest = static_cast<unsigned char*>(terrainPaintMapped);
        const UINT terrainRes = terrain.paintResolution;
        for (UINT z = 0; z < terrainRes; ++z) {
            unsigned char* row = terrainDest + static_cast<size_t>(z) * terrainPaintRowPitch;
            for (UINT x = 0; x < terrainRes; ++x) {
                const XMFLOAT4& c = terrain.paint[static_cast<size_t>(z) * terrainRes + x];
                row[x * 4 + 0] = static_cast<unsigned char>(std::clamp(c.x, 0.0f, 1.0f) * 255.0f);
                row[x * 4 + 1] = static_cast<unsigned char>(std::clamp(c.y, 0.0f, 1.0f) * 255.0f);
                row[x * 4 + 2] = static_cast<unsigned char>(std::clamp(c.z, 0.0f, 1.0f) * 255.0f);
                row[x * 4 + 3] = static_cast<unsigned char>(std::clamp(c.w, 0.0f, 1.0f) * 255.0f);
            }
        }
        terrainPaintPending = true;
        terrain.paintDirty = false;
    }

    return true;
}

void EditorApp::Impl::ProcessPaintTexture(ID3D12GraphicsCommandList* cmd) {
    if (!paintPending || !paintTexture)
        return;

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = paintTexture.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (paintUploaded) {
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1, &barrier);
    }

    D3D12_TEXTURE_COPY_LOCATION destination = {};
    destination.pResource = paintTexture.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION source = {};
    source.pResource = paintUpload.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint = paintFootprint;
    cmd->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd->ResourceBarrier(1, &barrier);

    paintUploaded = true;
    paintPending = false;
}

bool EditorApp::Impl::CreatePipelines() {
    ComPtr<ID3DBlob> terrainVS, terrainPS, shadowVS, waterVS, waterPS, waterSimVS,
        waterSimPS, sandSimVS, sandSimPS, treeVS, treePS, treeShadowVS,
        treeShadowPS, roadVS, roadPS, propVS, propPS, skyVS, skyPS, cloudPS,
        overlayVS, overlayPS;
    if (!CreateShaderFromFile("Terrain.hlsl", "VSMain", "vs_5_0", terrainVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("Terrain.hlsl", "PSMain", "ps_5_0", terrainPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("Terrain.hlsl", "VSShadow", "vs_5_0", shadowVS, nullptr, nullptr)) return false;
    // Static props use a dedicated lightweight shader. They used to be drawn
    // with the terrain pipeline, which made a crate pay for triplanar rock,
    // grass carpet detail and a volumetric cloud-shadow march.
    if (!CreateShaderFromFile("PropPBR.hlsl", "VSMain", "vs_5_0", propVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("PropPBR.hlsl", "PSMain", "ps_5_0", propPS, nullptr, nullptr)) return false;
    // Procedural buildings use their own material shader (interior-mapped
    // glass, weathered concrete, brushed metal) and a back-face-culled PSO.
    ComPtr<ID3DBlob> buildingVS, buildingPS;
    if (!CreateShaderFromFile("BuildingPBR.hlsl", "VSMain", "vs_5_0", buildingVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("BuildingPBR.hlsl", "PSMain", "ps_5_0", buildingPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("TreeFoliage.hlsl", "VSMain", "vs_5_0", treeVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("TreeFoliage.hlsl", "PSMain", "ps_5_0", treePS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("TreeFoliage.hlsl", "VSShadow", "vs_5_0",
                              treeShadowVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("TreeFoliage.hlsl", "PSShadow", "ps_5_0",
                              treeShadowPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("RoadPBR.hlsl", "VSMain", "vs_5_0", roadVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("RoadPBR.hlsl", "PSMain", "ps_5_0", roadPS, nullptr, nullptr)) return false;
    // v23: use the v22 water shader (Beer-Lambert + GGX glint + shore foam).
    if (!CreateShaderFromFile("v22\\WaterV2.hlsl", "VSMain", "vs_5_0", waterVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("v22\\WaterV2.hlsl", "PSMain", "ps_5_0", waterPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("WaterSimulation.hlsl", "VSMain", "vs_5_0",
                              waterSimVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("WaterSimulation.hlsl", "PSMain", "ps_5_0",
                              waterSimPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("TerrainSandSimulation.hlsl", "VSMain", "vs_5_0",
                              sandSimVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("TerrainSandSimulation.hlsl", "PSMain", "ps_5_0",
                              sandSimPS, nullptr, nullptr)) return false;
    // The sky shader is loaded from disk like every other shader. It used to
    // be compiled from the embedded copy in SkyShaderSource.h, which silently
    // diverged from AtmosphereSky.hlsl - edits to the file had no effect on
    // the shader that actually ran. SkyShaderSource.h is now regenerated from
    // the file by tools/sync_sky_shader.py and kept only as a fallback.
    // v23: use the v22 sky shader (horizon band, stars, richer clouds).
    if (!CreateShaderFromFile("v22\\AtmosphereSkyV2.hlsl", "VSMain", "vs_5_0", skyVS))
        return false;
    if (!CreateShaderFromFile("v22\\AtmosphereSkyV2.hlsl", "PSMain", "ps_5_0", skyPS))
        return false;
    if (!CreateShaderFromFile("v22\\AtmosphereSkyV2.hlsl", "PSCloud", "ps_5_0", cloudPS))
        return false;
    // The half resolution cloud buffer is resolved into the scene target by a
    // separate pass that reads the cloud colour, the cloud depth and the
    // scene depth.
    ComPtr<ID3DBlob> cloudCompositeVS, cloudCompositePS;
    if (!CreateShaderFromFile("CloudComposite.hlsl", "VSMain", "vs_5_0",
                              cloudCompositeVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("CloudComposite.hlsl", "PSMain", "ps_5_0",
                              cloudCompositePS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("Overlay.hlsl", "VSMain", "vs_5_0", overlayVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("Overlay.hlsl", "PSMain", "ps_5_0", overlayPS, nullptr, nullptr)) return false;

    // Post-processing chain.
    ComPtr<ID3DBlob> postVS, brightPS, downsamplePS, upsamplePS, compositePS,
        fxaaPS;
    // v23: use the v22 post chain (HBAO-lite SSAO, CAS sharpen, moon disc).
    if (!CreateShaderFromFile("v22\\PostV2.hlsl", "VSFullscreen", "vs_5_0", postVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("v22\\PostV2.hlsl", "PSBright", "ps_5_0", brightPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("v22\\PostV2.hlsl", "PSDownsample", "ps_5_0", downsamplePS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("v22\\PostV2.hlsl", "PSUpsample", "ps_5_0", upsamplePS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("v22\\PostV2.hlsl", "PSComposite", "ps_5_0", compositePS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("v22\\PostV2.hlsl", "PSFxaa", "ps_5_0", fxaaPS, nullptr, nullptr)) return false;

    // ReHuman shaders
    ComPtr<ID3DBlob> rehumanSkinVS, rehumanSkinPS, rehumanEyeVS, rehumanEyePS;
    ComPtr<ID3DBlob> rehumanHairVS, rehumanHairPS, rehumanClothVS, rehumanClothPS;
    if (!CreateShaderFromFile("ReHumanSkin.hlsl", "VSMain", "vs_5_0", rehumanSkinVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("ReHumanSkin.hlsl", "PSMain", "ps_5_0", rehumanSkinPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("ReHumanEye.hlsl", "VSMain", "vs_5_0", rehumanEyeVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("ReHumanEye.hlsl", "PSMain", "ps_5_0", rehumanEyePS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("ReHumanHair.hlsl", "VSMain", "vs_5_0", rehumanHairVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("ReHumanHair.hlsl", "PSMain", "ps_5_0", rehumanHairPS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("ReHumanCloth.hlsl", "VSMain", "vs_5_0", rehumanClothVS, nullptr, nullptr)) return false;
    if (!CreateShaderFromFile("ReHumanCloth.hlsl", "PSMain", "ps_5_0", rehumanClothPS, nullptr, nullptr)) return false;

    // ReHuman skinned variants (with REHUMAN_SKINNED define)
    ComPtr<ID3DBlob> rehumanSkinVSSkinned, rehumanSkinPSSkinned;
    ComPtr<ID3DBlob> rehumanEyeVSSkinned, rehumanEyePSSkinned;
    ComPtr<ID3DBlob> rehumanHairVSSkinned, rehumanHairPSSkinned;
    ComPtr<ID3DBlob> rehumanClothVSSkinned, rehumanClothPSSkinned;
    if (!CreateShaderFromFile("ReHumanSkin.hlsl", "VSMain", "vs_5_0", rehumanSkinVSSkinned, "REHUMAN_SKINNED", "1")) return false;
    if (!CreateShaderFromFile("ReHumanSkin.hlsl", "PSMain", "ps_5_0", rehumanSkinPSSkinned, "REHUMAN_SKINNED", "1")) return false;
    if (!CreateShaderFromFile("ReHumanEye.hlsl", "VSMain", "vs_5_0", rehumanEyeVSSkinned, "REHUMAN_SKINNED", "1")) return false;
    if (!CreateShaderFromFile("ReHumanEye.hlsl", "PSMain", "ps_5_0", rehumanEyePSSkinned, "REHUMAN_SKINNED", "1")) return false;
    if (!CreateShaderFromFile("ReHumanHair.hlsl", "VSMain", "vs_5_0", rehumanHairVSSkinned, "REHUMAN_SKINNED", "1")) return false;
    if (!CreateShaderFromFile("ReHumanHair.hlsl", "PSMain", "ps_5_0", rehumanHairPSSkinned, "REHUMAN_SKINNED", "1")) return false;
    if (!CreateShaderFromFile("ReHumanCloth.hlsl", "VSMain", "vs_5_0", rehumanClothVSSkinned, "REHUMAN_SKINNED", "1")) return false;
    if (!CreateShaderFromFile("ReHumanCloth.hlsl", "PSMain", "ps_5_0", rehumanClothPSSkinned, "REHUMAN_SKINNED", "1")) return false;

    D3D12_DESCRIPTOR_RANGE ranges[7] = {};
    for (UINT i = 0; i < 7; ++i) {
        ranges[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[i].NumDescriptors = 1;
        ranges[i].BaseShaderRegister = i;
        ranges[i].RegisterSpace = 0;
        ranges[i].OffsetInDescriptorsFromTableStart = 0;
    }

    D3D12_ROOT_PARAMETER parameters[11] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[0].Descriptor.ShaderRegister = 0;
    parameters[0].Descriptor.RegisterSpace = 0;
    parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable.NumDescriptorRanges = 1;
    parameters[1].DescriptorTable.pDescriptorRanges = &ranges[0];
    parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[2].Constants.ShaderRegister = 1;
    parameters[2].Constants.RegisterSpace = 0;
    parameters[2].Constants.Num32BitValues = 40;  // ObjectCB = 10 x float4 (ReHuman reads Extra5)
    parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[3].DescriptorTable.NumDescriptorRanges = 1;
    parameters[3].DescriptorTable.pDescriptorRanges = &ranges[1];
    parameters[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[4].DescriptorTable.NumDescriptorRanges = 1;
    parameters[4].DescriptorTable.pDescriptorRanges = &ranges[2];
    parameters[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    // Water mesh interactions (b2) + paintable colour map (t3).
    parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[5].Descriptor.ShaderRegister = 2;
    parameters[5].Descriptor.RegisterSpace = 0;
    parameters[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    parameters[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[6].DescriptorTable.NumDescriptorRanges = 1;
    parameters[6].DescriptorTable.pDescriptorRanges = &ranges[3];
    parameters[6].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    parameters[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[7].DescriptorTable.NumDescriptorRanges = 1;
    parameters[7].DescriptorTable.pDescriptorRanges = &ranges[4];
    parameters[7].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    parameters[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[8].DescriptorTable.NumDescriptorRanges = 1;
    parameters[8].DescriptorTable.pDescriptorRanges = &ranges[5];
    parameters[8].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    parameters[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[9].Descriptor.ShaderRegister = 3;
    parameters[9].Descriptor.RegisterSpace = 0;
    parameters[9].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    parameters[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[10].DescriptorTable.NumDescriptorRanges = 1;
    parameters[10].DescriptorTable.pDescriptorRanges = &ranges[6];
    parameters[10].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC samplers[3] = {};
    samplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[0].MipLODBias = 0.0f;
    samplers[0].MaxAnisotropy = 1;
    samplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    samplers[0].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
    samplers[0].MinLOD = 0.0f;
    samplers[0].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[0].ShaderRegister = 0;
    samplers[0].RegisterSpace = 0;
    samplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    samplers[1].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    samplers[1].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].MipLODBias = 0.0f;
    samplers[1].MaxAnisotropy = 1;
    samplers[1].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    samplers[1].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
    samplers[1].MinLOD = 0.0f;
    samplers[1].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[1].ShaderRegister = 1;
    samplers[1].RegisterSpace = 0;
    samplers[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    // Clamped linear sampler for the post-processing chain. The bloom
    // pyramid and the edge filter sample the borders of their source
    // textures, and a wrapping sampler would pull the opposite side of
    // the screen into those pixels.
    samplers[2].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samplers[2].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[2].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[2].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[2].MipLODBias = 0.0f;
    samplers[2].MaxAnisotropy = 1;
    samplers[2].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    samplers[2].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
    samplers[2].MinLOD = 0.0f;
    samplers[2].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[2].ShaderRegister = 2;
    samplers[2].RegisterSpace = 0;
    samplers[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rootDesc = {};
    rootDesc.NumParameters = 11;
    rootDesc.pParameters = parameters;
    rootDesc.NumStaticSamplers = 3;
    rootDesc.pStaticSamplers = samplers;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> signature, signatureErrors;
    HRESULT hr = D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
                                             &signature, &signatureErrors);
    if (FAILED(hr)) {
        error = "root signature serialization failed";
        if (signatureErrors)
            ag3d::Log("%s", static_cast<const char*>(signatureErrors->GetBufferPointer()));
        return false;
    }
    hr = gpu.device->CreateRootSignature(0, signature->GetBufferPointer(),
                                         signature->GetBufferSize(),
                                         IID_PPV_ARGS(&rootSignature));
    if (FAILED(hr)) {
        error = "CreateRootSignature failed";
        return false;
    }

    const D3D12_INPUT_ELEMENT_DESC meshLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    const D3D12_INPUT_ELEMENT_DESC lineLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    auto createPso = [&](ID3DBlob* vs, ID3DBlob* ps, const D3D12_INPUT_ELEMENT_DESC* layout,
                         UINT layoutCount, bool alphaBlend, bool depthWrite,
                         D3D12_PRIMITIVE_TOPOLOGY_TYPE topology,
                         ComPtr<ID3D12PipelineState>& outPso,
                         D3D12_CULL_MODE cullMode = D3D12_CULL_MODE_NONE) -> bool {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = rootSignature.Get();
        desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        desc.InputLayout = {layout, layoutCount};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = cullMode;
        desc.RasterizerState.FrontCounterClockwise = FALSE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask =
            depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.DepthStencilState.StencilEnable = FALSE;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = topology;
        desc.NumRenderTargets = 1;
        // Every pipeline built here draws into the linear HDR scene target.
        // The pipeline state has to agree with the format of the render
        // target it is used with, otherwise the driver writes the wrong
        // number of bytes per pixel.
        desc.RTVFormats[0] = kSceneHdrFormat;
        desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        desc.SampleDesc.Count = 1;
        // Always enable color writes; only enable blending when requested.
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (alphaBlend) {
            desc.BlendState.RenderTarget[0].BlendEnable = TRUE;
            desc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
            desc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            desc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
            desc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
            desc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
            desc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        }
        const HRESULT result = gpu.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&outPso));
        if (FAILED(result)) {
            error = "CreateGraphicsPipelineState failed";
            return false;
        }
        return true;
    };

    if (!createPso(terrainVS.Get(), terrainPS.Get(), meshLayout, 4, false, true,
                   D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoLit)) {
        error = "terrain pipeline creation failed";
        return false;
    }
    if (!createPso(roadVS.Get(), roadPS.Get(), meshLayout, 4, false, true,
                   D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoRoad)) {
        error = "road PBR pipeline creation failed";
        return false;
    }
    if (!createPso(propVS.Get(), propPS.Get(), meshLayout, 4, false, true,
                   D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoProp)) {
        error = "prop PBR pipeline creation failed";
        return false;
    }
    // Building geometry is emitted with clockwise front faces, so this PSO
    // culls back faces (the default rasteriser FrontCounterClockwise = FALSE).
    if (!createPso(buildingVS.Get(), buildingPS.Get(), meshLayout, 4, false,
                   true, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoBuilding,
                   D3D12_CULL_MODE_BACK)) {
        error = "building PBR pipeline creation failed";
        return false;
    }
    // Ground-floor shop glass: blended, depth-tested, no depth write. Drawn
    // after the opaque buildings so the modelled interiors read through.
    if (!createPso(buildingVS.Get(), buildingPS.Get(), meshLayout, 4, true,
                   false, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                   psoBuildingGlass, D3D12_CULL_MODE_BACK)) {
        error = "building glass pipeline creation failed";
        return false;
    }
    if (!createPso(treeVS.Get(), treePS.Get(), meshLayout, 4, false, true,
                   D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoTreeFoliage)) {
        error = "tree foliage pipeline creation failed";
        return false;
    }
    if (!createPso(terrainVS.Get(), terrainPS.Get(), meshLayout, 4, true, false,
                   D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoParticle)) {
        error = "sand particle pipeline creation failed";
        return false;
    }
    if (!createPso(waterVS.Get(), waterPS.Get(), meshLayout, 4, true, false,
                   D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoWater)) {
        error = "water pipeline creation failed";
        return false;
    }

    // Post-processing pipelines. They draw a full-screen triangle generated
    // from the vertex id, so they have no vertex input and no depth
    // attachment; the depth buffer stays bound but is neither tested nor
    // written.
    auto createPostPso = [&](ID3DBlob* ps, DXGI_FORMAT rtvFormat,
                              bool additiveBlend,
                              ComPtr<ID3D12PipelineState>& outPso) -> bool {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = rootSignature.Get();
        desc.VS = {postVS->GetBufferPointer(), postVS->GetBufferSize()};
        desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        desc.InputLayout = {nullptr, 0};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthEnable = FALSE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = rtvFormat;
        // The post passes never use the depth buffer, so the pipeline
        // declares no depth format and the passes bind no depth view.
        desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_ALL;
        if (additiveBlend) {
            desc.BlendState.RenderTarget[0].BlendEnable = TRUE;
            desc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
            desc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ONE;
            desc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
            desc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
            desc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ONE;
            desc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        }
        const HRESULT hr = gpu.device->CreateGraphicsPipelineState(
            &desc, IID_PPV_ARGS(&outPso));
        if (FAILED(hr)) {
            error = "post-processing pipeline creation failed";
            ag3d::Log("%s (0x%08X)", error.c_str(), static_cast<unsigned>(hr));
            return false;
        }
        return true;
    };

    static constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (!createPostPso(brightPS.Get(), kHdrFormat, false, psoBright) ||
        !createPostPso(downsamplePS.Get(), kHdrFormat, false, psoDownsample) ||
        !createPostPso(upsamplePS.Get(), kHdrFormat, true, psoUpsample) ||
        !createPostPso(compositePS.Get(), gpu.rtvFormat, false, psoComposite) ||
        !createPostPso(fxaaPS.Get(), gpu.rtvFormat, false, psoFxaa)) {
        return false;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC waterSimDesc = {};
    waterSimDesc.pRootSignature = rootSignature.Get();
    waterSimDesc.VS = {waterSimVS->GetBufferPointer(), waterSimVS->GetBufferSize()};
    waterSimDesc.PS = {waterSimPS->GetBufferPointer(), waterSimPS->GetBufferSize()};
    waterSimDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    waterSimDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    waterSimDesc.RasterizerState.DepthClipEnable = TRUE;
    waterSimDesc.DepthStencilState.DepthEnable = FALSE;
    waterSimDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    waterSimDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    waterSimDesc.BlendState.RenderTarget[0].RenderTargetWriteMask =
        D3D12_COLOR_WRITE_ENABLE_ALL;
    waterSimDesc.SampleMask = UINT_MAX;
    waterSimDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    waterSimDesc.NumRenderTargets = 1;
    waterSimDesc.RTVFormats[0] = DXGI_FORMAT_R16G16_FLOAT;
    waterSimDesc.DSVFormat = DXGI_FORMAT_UNKNOWN;
    waterSimDesc.SampleDesc.Count = 1;
    hr = gpu.device->CreateGraphicsPipelineState(&waterSimDesc,
                                                 IID_PPV_ARGS(&psoWaterSimulation));
    if (FAILED(hr)) {
        error = "water simulation pipeline creation failed";
        return false;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC sandSimDesc = waterSimDesc;
    sandSimDesc.VS = {sandSimVS->GetBufferPointer(), sandSimVS->GetBufferSize()};
    sandSimDesc.PS = {sandSimPS->GetBufferPointer(), sandSimPS->GetBufferSize()};
    hr = gpu.device->CreateGraphicsPipelineState(&sandSimDesc,
                                                 IID_PPV_ARGS(&psoSandSimulation));
    if (FAILED(hr)) {
        error = "sand simulation pipeline creation failed";
        return false;
    }
    if (!createPso(overlayVS.Get(), overlayPS.Get(), lineLayout, 2, true, false,
                   D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE, psoLine)) {
        error = "overlay pipeline creation failed";
        return false;
    }
    // The editor overlay is drawn on top of the finished image, so it uses
    // a variant of the shader that writes display-referred pixels, and it
    // renders into the backbuffer instead of the HDR scene target.
    ComPtr<ID3DBlob> overlayDisplayPS;
    if (!CreateShaderFromFile("Overlay.hlsl", "PSMain", "ps_5_0", overlayDisplayPS,
                               "OVERLAY_DISPLAY_SPACE", "1")) {
        return false;
    }
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = rootSignature.Get();
        desc.VS = {overlayVS->GetBufferPointer(), overlayVS->GetBufferSize()};
        desc.PS = {overlayDisplayPS->GetBufferPointer(),
                   overlayDisplayPS->GetBufferSize()};
        desc.InputLayout = {lineLayout, 2};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthEnable = FALSE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = gpu.rtvFormat;
        desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.BlendState.RenderTarget[0].BlendEnable = TRUE;
        desc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
        desc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        desc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
        desc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
        desc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        hr = gpu.device->CreateGraphicsPipelineState(&desc,
                                                     IID_PPV_ARGS(&psoLineDisplay));
        if (FAILED(hr)) {
            error = "display-space overlay pipeline creation failed";
            return false;
        }
    }

    // Sky background: clouds are composited separately with their raymarched depth.
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = rootSignature.Get();
        desc.VS = {skyVS->GetBufferPointer(), skyVS->GetBufferSize()};
        desc.PS = {skyPS->GetBufferPointer(), skyPS->GetBufferSize()};
        desc.InputLayout = {nullptr, 0};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthEnable = FALSE;                // Disable depth testing completely
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = kSceneHdrFormat;
        desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        desc.SampleDesc.Count = 1;
        hr = gpu.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&psoSky));
        if (FAILED(hr)) {
            error = "sky pipeline creation failed";
            MessageBoxA(hwnd, "Sky shader failed!", "Error", MB_OK);
            return false;
        }
    }

    // The volumetric cloud raymarch runs at half resolution and writes into
    // its own pair of targets: the linear HDR cloud colour with its coverage
    // and the depth of the cloud. The resolve pass then blends it into the
    // scene, so the cloud pipeline itself never touches the scene target.
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = rootSignature.Get();
        desc.VS = {skyVS->GetBufferPointer(), skyVS->GetBufferSize()};
        desc.PS = {cloudPS->GetBufferPointer(), cloudPS->GetBufferSize()};
        desc.InputLayout = {nullptr, 0};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        // The cloud target has no depth buffer: the occlusion against the
        // terrain is resolved in the composite pass from the depth values.
        desc.DepthStencilState.DepthEnable = FALSE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.BlendState.RenderTarget[1].RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = kSceneHdrFormat;
        desc.RTVFormats[1] = DXGI_FORMAT_R32_FLOAT;
        desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        hr = gpu.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&psoCloud));
        if (FAILED(hr)) {
            error = "cloud pipeline creation failed";
            MessageBoxA(hwnd, "Cloud shader failed!", "Error", MB_OK);
            return false;
        }
    }

    // The cloud resolve blends the half resolution buffer into the scene
    // target. The resolve writes the raymarched cloud depth to SV_Depth and
    // lets the hardware depth test reject fragments behind opaque geometry,
    // so a cloud can never composite over a building, terrain or water
    // surface. Depth writes are disabled: the cloud is a transparent overlay.
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = rootSignature.Get();
        desc.VS = {cloudCompositeVS->GetBufferPointer(),
                   cloudCompositeVS->GetBufferSize()};
        desc.PS = {cloudCompositePS->GetBufferPointer(),
                   cloudCompositePS->GetBufferSize()};
        desc.InputLayout = {nullptr, 0};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.DepthStencilState.StencilEnable = FALSE;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.BlendState.RenderTarget[0].BlendEnable = TRUE;
        desc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
        desc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        desc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
        // The alpha channel of the scene target is not used by the post
        // chain, so it is left alone.
        desc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ZERO;
        desc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ONE;
        desc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = kSceneHdrFormat;
        desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        desc.SampleDesc.Count = 1;
        hr = gpu.device->CreateGraphicsPipelineState(&desc,
                                                     IID_PPV_ARGS(&psoCloudComposite));
        if (FAILED(hr)) {
            error = "cloud composite pipeline creation failed";
            MessageBoxA(hwnd, "Cloud composite shader failed!", "Error", MB_OK);
            return false;
        }
    }

    // Shadow pass: depth only, slope-scaled bias.
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = rootSignature.Get();
        desc.VS = {shadowVS->GetBufferPointer(), shadowVS->GetBufferSize()};
        desc.PS = {nullptr, 0};
        desc.InputLayout = {meshLayout, 4};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.FrontCounterClockwise = FALSE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.RasterizerState.DepthBias = 1200;
        desc.RasterizerState.DepthBiasClamp = 0.0f;
        desc.RasterizerState.SlopeScaledDepthBias = 2.0f;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.DepthStencilState.StencilEnable = FALSE;
        desc.SampleMask = UINT_MAX;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 0;
        desc.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
        desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        desc.SampleDesc.Count = 1;
        hr = gpu.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&psoShadow));
        if (FAILED(hr)) {
            error = "shadow pipeline creation failed";
            return false;
        }
        desc.VS = {treeShadowVS->GetBufferPointer(),
                   treeShadowVS->GetBufferSize()};
        // Depth-only: the tree shadow pass only writes depth, so running a
        // pixel shader over every rasterised tree fragment is wasted work.
        desc.PS = {nullptr, 0};
        hr = gpu.device->CreateGraphicsPipelineState(
            &desc, IID_PPV_ARGS(&psoTreeShadow));
        if (FAILED(hr)) {
            error = "tree shadow pipeline creation failed";
            return false;
        }
    }

    // ReHuman pipelines
    {
        // Input layout for skinned meshes (with bone indices/weights)
        const D3D12_INPUT_ELEMENT_DESC skinnedLayout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        };

        // ReHuman Skin (unskinned - for static parts)
        if (!createPso(rehumanSkinVS.Get(), rehumanSkinPS.Get(), meshLayout, 4, false, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanSkin)) {
            error = "ReHuman Skin pipeline creation failed";
            return false;
        }
        // ReHuman Skin (skinned)
        if (!createPso(rehumanSkinVSSkinned.Get(), rehumanSkinPSSkinned.Get(), skinnedLayout, 6, false, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanSkinSkinned)) {
            error = "ReHuman Skin Skinned pipeline creation failed";
            return false;
        }
        // ReHuman Eye (unskinned)
        if (!createPso(rehumanEyeVS.Get(), rehumanEyePS.Get(), meshLayout, 4, true, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanEye)) {
            error = "ReHuman Eye pipeline creation failed";
            return false;
        }
        // ReHuman Eye (skinned)
        if (!createPso(rehumanEyeVSSkinned.Get(), rehumanEyePSSkinned.Get(), skinnedLayout, 6, true, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanEyeSkinned)) {
            error = "ReHuman Eye Skinned pipeline creation failed";
            return false;
        }
        // ReHuman Hair (unskinned - alpha tested)
        if (!createPso(rehumanHairVS.Get(), rehumanHairPS.Get(), meshLayout, 4, true, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanHair)) {
            error = "ReHuman Hair pipeline creation failed";
            return false;
        }
        // ReHuman Hair (skinned)
        if (!createPso(rehumanHairVSSkinned.Get(), rehumanHairPSSkinned.Get(), skinnedLayout, 6, true, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanHairSkinned)) {
            error = "ReHuman Hair Skinned pipeline creation failed";
            return false;
        }
        // ReHuman Cloth (unskinned)
        if (!createPso(rehumanClothVS.Get(), rehumanClothPS.Get(), meshLayout, 4, false, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanCloth)) {
            error = "ReHuman Cloth pipeline creation failed";
            return false;
        }
        // ReHuman Cloth (skinned)
        if (!createPso(rehumanClothVSSkinned.Get(), rehumanClothPSSkinned.Get(), skinnedLayout, 6, false, true,
                       D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, psoReHumanClothSkinned)) {
            error = "ReHuman Cloth Skinned pipeline creation failed";
            return false;
        }
    }

    return true;
}
bool EditorApp::Impl::CreateDepthBuffer() {
    if (!gpu.device)
        return false;

    depthBuffer.Reset();

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = std::max<uint32_t>(1, width);
    desc.Height = std::max<uint32_t>(1, height);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clear = {};
    clear.Format = DXGI_FORMAT_D32_FLOAT;
    clear.DepthStencil.Depth = 1.0f;

    HRESULT hr = gpu.device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
        IID_PPV_ARGS(&depthBuffer));
    if (FAILED(hr)) {
        error = "depth buffer creation failed";
        return false;
    }

    if (!dsvHeap) {
        D3D12_DESCRIPTOR_HEAP_DESC dsvDesc = {};
        dsvDesc.NumDescriptors = 2;
        dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hr = gpu.device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&dsvHeap));
        if (FAILED(hr)) {
            error = "DSV heap creation failed";
            return false;
        }
    }

    dsvHandle = dsvHeap->GetCPUDescriptorHandleForHeapStart();
    dsvReadOnlyHandle = dsvHandle;
    dsvReadOnlyHandle.ptr +=
        gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv = {};
    dsv.Format = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    gpu.device->CreateDepthStencilView(depthBuffer.Get(), &dsv, dsvHandle);
    dsv.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH;
    gpu.device->CreateDepthStencilView(depthBuffer.Get(), &dsv, dsvReadOnlyHandle);

    if (!depthSrvCpu.ptr && !AllocateSrv(depthSrvCpu, depthSrvGpu)) {
        error = "depth SRV allocation failed";
        ag3d::Log("%s", error.c_str());
        return false;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R32_FLOAT;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    gpu.device->CreateShaderResourceView(depthBuffer.Get(), &srv, depthSrvCpu);
    depthResourceState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    return true;
}

bool EditorApp::Impl::CreateFrameConstants() {
    for (UINT i = 0; i < kFrameCount; ++i) {
        if (!CreateUploadResource(gpu.device, sizeof(FrameCB), frameCB[i], &frameCBMapped[i])) {
            error = "frame constant buffer creation failed";
            return false;
        }
        frameCBAddress[i] = frameCB[i]->GetGPUVirtualAddress();
        std::memset(frameCBMapped[i], 0, sizeof(FrameCB));

        if (!CreateUploadResource(gpu.device, sizeof(FoliagePhysicsCB),
                                  foliagePhysicsCB[i], &foliagePhysicsMapped[i])) {
            error = "foliage physics buffer creation failed";
            return false;
        }
        foliagePhysicsAddress[i] =
            foliagePhysicsCB[i]->GetGPUVirtualAddress();
        std::memset(foliagePhysicsMapped[i], 0, sizeof(FoliagePhysicsCB));
    }

    for (UINT i = 0; i < kFrameCount; ++i) {
        if (!CreateUploadResource(gpu.device, sizeof(WaterInteractionCB),
                                  waterInteractionCB[i],
                                  &waterInteractionMapped[i])) {
            error = "water interaction buffer creation failed";
            return false;
        }
        waterInteractionAddress[i] = waterInteractionCB[i]->GetGPUVirtualAddress();
        std::memset(waterInteractionMapped[i], 0, sizeof(WaterInteractionCB));
        if (!CreateUploadResource(gpu.device, sizeof(WaterInteractionCB),
                                  sandInteractionCB[i],
                                  &sandInteractionMapped[i])) {
            error = "sand interaction buffer creation failed";
            return false;
        }
        sandInteractionAddress[i] = sandInteractionCB[i]->GetGPUVirtualAddress();
        std::memset(sandInteractionMapped[i], 0, sizeof(WaterInteractionCB));
    }
    return true;
}

bool EditorApp::Impl::CreateLineBuffer(UINT capacity) {
    lineCapacity = capacity;
    if (!CreateUploadResource(gpu.device, sizeof(LineVertex) * capacity, lineBuffer, &lineMapped)) {
        char message[160];
        snprintf(message, sizeof(message),
                 "line buffer creation failed: size=%llu hr=0x%08X reason=0x%08X",
                 static_cast<unsigned long long>(sizeof(LineVertex) * capacity),
                 static_cast<unsigned>(g_lastUploadHr),
                 static_cast<unsigned>(gpu.device->GetDeviceRemovedReason()));
        error = message;
        Log(message);
        return false;
    }
    lineView.BufferLocation = lineBuffer->GetGPUVirtualAddress();
    lineView.SizeInBytes = sizeof(LineVertex) * capacity;
    lineView.StrideInBytes = sizeof(LineVertex);
    return true;
}

bool EditorApp::Impl::CreateGrid() {
    std::vector<LineVertex> lines;
    const float extent = 60.0f;
    const float step = 2.0f;
    const XMFLOAT4 minor = {0.24f, 0.24f, 0.28f, 0.55f};
    const XMFLOAT4 major = {0.34f, 0.34f, 0.40f, 0.75f};

    for (float x = -extent; x <= extent; x += step) {
        const bool isMajor = std::fabs(std::fmod(x, 10.0f)) < 0.01f;
        const XMFLOAT4 color = isMajor ? major : minor;
        lines.push_back({{x, 0.02f, -extent}, color});
        lines.push_back({{x, 0.02f, extent}, color});
    }
    for (float z = -extent; z <= extent; z += step) {
        const bool isMajor = std::fabs(std::fmod(z, 10.0f)) < 0.01f;
        const XMFLOAT4 color = isMajor ? major : minor;
        lines.push_back({{-extent, 0.02f, z}, color});
        lines.push_back({{extent, 0.02f, z}, color});
    }

    // Axis lines.
    lines.push_back({{-extent, 0.03f, 0.0f}, {0.75f, 0.22f, 0.20f, 0.95f}});
    lines.push_back({{extent, 0.03f, 0.0f}, {0.75f, 0.22f, 0.20f, 0.95f}});
    lines.push_back({{0.0f, 0.03f, -extent}, {0.22f, 0.42f, 0.78f, 0.95f}});
    lines.push_back({{0.0f, 0.03f, extent}, {0.22f, 0.42f, 0.78f, 0.95f}});

    void* mapped = nullptr;
    if (!CreateUploadResource(gpu.device, sizeof(LineVertex) * lines.size(), gridBuffer, &mapped)) {
        error = "grid buffer creation failed";
        return false;
    }
    std::memcpy(mapped, lines.data(), sizeof(LineVertex) * lines.size());
    gridBuffer->Unmap(0, nullptr);

    gridView.BufferLocation = gridBuffer->GetGPUVirtualAddress();
    gridView.SizeInBytes = static_cast<UINT>(sizeof(LineVertex) * lines.size());
    gridView.StrideInBytes = sizeof(LineVertex);
    gridVertexCount = static_cast<UINT>(lines.size());
    return true;
}

bool EditorApp::Impl::CreateWhiteTexture() {
    const unsigned char white[4] = {255, 255, 255, 255};
    whiteTexture = CreateTexture("__white", white, 1, 1);
    if (!whiteTexture) {
        error = "white texture creation failed";
        ag3d::Log("ERROR: CreateWhiteTexture failed (inner error: %s)",
                  textureCache.count("__white") && textureCache["__white"]
                      ? textureCache["__white"]->error.c_str()
                      : "unknown");
        return false;
    }
    return true;
}

bool EditorApp::Impl::CreateFoliageAtlas() {
    const auto pixels =
        ag3d::world::foliage::ProceduralFoliageSystem::GenerateLeafTwigAtlas();
    foliageAtlas = CreateTexture(
        "__procedural_leaf_twig_atlas", pixels.data(),
        static_cast<int>(
            ag3d::world::foliage::ProceduralFoliageSystem::LeafTwigAtlasSize),
        static_cast<int>(
            ag3d::world::foliage::ProceduralFoliageSystem::LeafTwigAtlasSize));
    if (!foliageAtlas) {
        error = "procedural foliage atlas creation failed";
        return false;
    }
    return true;
}

bool EditorApp::Impl::CreateGrassBladeMask() {
    const auto pixels =
        ag3d::world::foliage::ProceduralFoliageSystem::
            GenerateGrassBladeMaskAtlas();
    grassBladeMaskAtlas = CreateTexture(
        "__procedural_grass_blade_mask",
        pixels.data(),
        static_cast<int>(ag3d::world::foliage::ProceduralFoliageSystem::
                             GrassBladeMaskAtlasSize),
        static_cast<int>(ag3d::world::foliage::ProceduralFoliageSystem::
                             GrassBladeMaskAtlasSize));
    if (!grassBladeMaskAtlas) {
        error = "procedural grass blade mask creation failed";
        return false;
    }
    return true;
}

bool EditorApp::Impl::CreateCloudNoiseTexture() {
    constexpr UINT size = 128;
    constexpr int lowFrequency = 6;
    constexpr int mediumFrequency = 12;
    constexpr int highFrequency = 24;

    auto wrapCell = [](int value, int period) {
        const int wrapped = value % period;
        return wrapped < 0 ? wrapped + period : wrapped;
    };
    auto hashCell = [](uint32_t x, uint32_t y, uint32_t z, uint32_t seed) {
        uint32_t hash = x * 0x8da6b343u ^ y * 0xd8163841u ^
                        z * 0xcb1ab31fu ^ seed;
        hash ^= hash >> 16;
        hash *= 0x7feb352du;
        hash ^= hash >> 15;
        hash *= 0x846ca68bu;
        return hash ^ (hash >> 16);
    };
    auto unitHash = [](uint32_t hash) {
        return static_cast<float>(hash & 0x00ffffffu) / 16777215.0f;
    };
    auto perlin = [&](int x, int y, int z, int frequency, uint32_t seed) {
        const float px = static_cast<float>(x) * frequency / size;
        const float py = static_cast<float>(y) * frequency / size;
        const float pz = static_cast<float>(z) * frequency / size;
        const int ix = static_cast<int>(std::floor(px));
        const int iy = static_cast<int>(std::floor(py));
        const int iz = static_cast<int>(std::floor(pz));
        const float fx = px - ix, fy = py - iy, fz = pz - iz;
        const auto fade = [](float t) {
            return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
        };
        const float u = fade(fx), v = fade(fy), w = fade(fz);

        auto corner = [&](int dx, int dy, int dz) {
            const uint32_t gx = static_cast<uint32_t>(wrapCell(ix + dx, frequency));
            const uint32_t gy = static_cast<uint32_t>(wrapCell(iy + dy, frequency));
            const uint32_t gz = static_cast<uint32_t>(wrapCell(iz + dz, frequency));
            const uint32_t h = hashCell(gx, gy, gz, seed) % 12u;
            float vx = 0.0f, vy = 0.0f, vz = 0.0f;
            switch (h) {
            case 0: vx = 1; vy = 1; break;
            case 1: vx = -1; vy = 1; break;
            case 2: vx = 1; vy = -1; break;
            case 3: vx = -1; vy = -1; break;
            case 4: vx = 1; vz = 1; break;
            case 5: vx = -1; vz = 1; break;
            case 6: vx = 1; vz = -1; break;
            case 7: vx = -1; vz = -1; break;
            case 8: vy = 1; vz = 1; break;
            case 9: vy = -1; vz = 1; break;
            case 10: vy = 1; vz = -1; break;
            default: vy = -1; vz = -1; break;
            }
            const float ox = fx - dx, oy = fy - dy, oz = fz - dz;
            return (vx * ox + vy * oy + vz * oz) * 0.70710678f;
        };

        const float x00 = corner(0, 0, 0) * (1.0f - u) + corner(1, 0, 0) * u;
        const float x10 = corner(0, 1, 0) * (1.0f - u) + corner(1, 1, 0) * u;
        const float x01 = corner(0, 0, 1) * (1.0f - u) + corner(1, 0, 1) * u;
        const float x11 = corner(0, 1, 1) * (1.0f - u) + corner(1, 1, 1) * u;
        const float y0 = x00 * (1.0f - v) + x10 * v;
        const float y1 = x01 * (1.0f - v) + x11 * v;
        return std::clamp(0.5f + 0.9f * (y0 * (1.0f - w) + y1 * w),
                          0.0f, 1.0f);
    };
    auto worleyDistance = [&](int x, int y, int z, int frequency, uint32_t seed) {
        const float px = static_cast<float>(x) * frequency / size;
        const float py = static_cast<float>(y) * frequency / size;
        const float pz = static_cast<float>(z) * frequency / size;
        const int ix = static_cast<int>(std::floor(px));
        const int iy = static_cast<int>(std::floor(py));
        const int iz = static_cast<int>(std::floor(pz));
        float nearestSquared = 4.0f;
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int cx = ix + dx;
                    const int cy = iy + dy;
                    const int cz = iz + dz;
                    const uint32_t h = hashCell(
                        static_cast<uint32_t>(wrapCell(cx, frequency)),
                        static_cast<uint32_t>(wrapCell(cy, frequency)),
                        static_cast<uint32_t>(wrapCell(cz, frequency)), seed);
                    const float fx = static_cast<float>(cx) +
                                     static_cast<float>(h & 1023u) / 1023.0f;
                    const float fy = static_cast<float>(cy) +
                                     static_cast<float>((h >> 10) & 1023u) / 1023.0f;
                    const float fz = static_cast<float>(cz) +
                                     static_cast<float>((h >> 20) & 1023u) / 1023.0f;
                    const float dxp = px - fx, dyp = py - fy, dzp = pz - fz;
                    nearestSquared = std::min(nearestSquared,
                                              dxp * dxp + dyp * dyp + dzp * dzp);
                }
            }
        }
        return std::clamp(std::sqrt(nearestSquared) / 1.5f, 0.0f, 1.0f);
    };

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    desc.Width = size;
    desc.Height = size;
    desc.DepthOrArraySize = static_cast<UINT16>(size);
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    HRESULT hr = gpu.device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
        IID_PPV_ARGS(&cloudNoiseTexture));
    if (FAILED(hr)) {
        error = "cloud 3D noise texture creation failed";
        ag3d::Log("%s (0x%08X)", error.c_str(), static_cast<unsigned>(hr));
        return false;
    }

    UINT rowCount = 0;
    UINT64 rowSize = 0;
    UINT64 uploadSize = 0;
    gpu.device->GetCopyableFootprints(&desc, 0, 1, 0, &cloudNoiseFootprint,
                                       &rowCount, &rowSize, &uploadSize);
    if (rowCount != size || rowSize < static_cast<UINT64>(size) * 4 ||
        cloudNoiseFootprint.Footprint.Depth != size) {
        error = "cloud 3D noise upload footprint is invalid";
        return false;
    }
    if (!CreateUploadResource(gpu.device, uploadSize, cloudNoiseUpload,
                              &cloudNoiseMapped)) {
        error = "cloud 3D noise upload buffer creation failed";
        ag3d::Log("%s (0x%08X)", error.c_str(),
                  static_cast<unsigned>(g_lastUploadHr));
        return false;
    }

    auto* mapped = static_cast<unsigned char*>(cloudNoiseMapped);
    const UINT rowPitch = cloudNoiseFootprint.Footprint.RowPitch;
    const size_t slicePitch = static_cast<size_t>(rowPitch) * size;
    auto generateSlices = [&](UINT startZ, UINT endZ) {
        for (UINT z = startZ; z < endZ; ++z) {
            for (UINT y = 0; y < size; ++y) {
                unsigned char* row = mapped + cloudNoiseFootprint.Offset +
                                     static_cast<size_t>(z) * slicePitch +
                                     static_cast<size_t>(y) * rowPitch;
                for (UINT x = 0; x < size; ++x) {
                    const float perlinLow = perlin(x, y, z, lowFrequency, 0x51f15e5du);
                    const float perlinMedium =
                        perlin(x, y, z, mediumFrequency, 0x3a9d2f17u);
                    const float worleyMedium =
                        worleyDistance(x, y, z, mediumFrequency, 0x7c31ab49u);
                    const float worleyHigh =
                        worleyDistance(x, y, z, highFrequency, 0x2d98c4e3u);
                    const float perlinWorley =
                        perlinLow * 0.72f + (1.0f - worleyMedium) * 0.28f;
                    const float mediumShape =
                        perlinMedium * 0.55f + (1.0f - worleyMedium) * 0.45f;
                    const size_t pixel = static_cast<size_t>(x) * 4;
                    row[pixel + 0] = static_cast<unsigned char>(
                        std::clamp(perlinWorley, 0.0f, 1.0f) * 255.0f + 0.5f);
                    row[pixel + 1] = static_cast<unsigned char>(
                        std::clamp(mediumShape, 0.0f, 1.0f) * 255.0f + 0.5f);
                    row[pixel + 2] = static_cast<unsigned char>(
                        std::clamp(worleyHigh, 0.0f, 1.0f) * 255.0f + 0.5f);
                    row[pixel + 3] = 255;
                }
            }
        }
    };

    const UINT workerCount = std::min(
        std::max(1u, std::thread::hardware_concurrency()), 8u);
    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    try {
        for (UINT worker = 0; worker < workerCount; ++worker) {
            const UINT startZ = size * worker / workerCount;
            const UINT endZ = size * (worker + 1) / workerCount;
            workers.emplace_back(generateSlices, startZ, endZ);
        }
    } catch (const std::system_error& exception) {
        for (std::thread& worker : workers)
            if (worker.joinable())
                worker.join();
        error = std::string("cloud noise worker startup failed: ") + exception.what();
        ag3d::Log("%s", error.c_str());
        return false;
    }
    for (std::thread& worker : workers)
        worker.join();

    D3D12_CPU_DESCRIPTOR_HANDLE cpu;
    if (!AllocateSrv(cpu, cloudNoiseSrvGpu)) {
        error = "cloud 3D noise SRV allocation failed";
        return false;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture3D.MipLevels = 1;
    gpu.device->CreateShaderResourceView(cloudNoiseTexture.Get(), &srv, cpu);
    ag3d::Log("Generated 128^3 Perlin-Worley cloud density texture");
    return true;
}

bool EditorApp::Impl::CreateWaterSimulation() {
    if (!gpu.device) {
        error = "water simulation requires a D3D12 device";
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
    rtvDesc.NumDescriptors = 2;
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    HRESULT hr = gpu.device->CreateDescriptorHeap(
        &rtvDesc, IID_PPV_ARGS(&waterSimulationRtvHeap));
    if (FAILED(hr)) {
        error = "water simulation RTV heap creation failed";
        return false;
    }

    const UINT rtvDescriptorSize =
        gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv =
        waterSimulationRtvHeap->GetCPUDescriptorHandleForHeapStart();

    for (UINT i = 0; i < 2; ++i) {
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = kWaterSimulationSize;
        desc.Height = kWaterSimulationSize;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R16G16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        hr = gpu.device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
            IID_PPV_ARGS(&waterSimulationState[i]));
        if (FAILED(hr)) {
            error = "water simulation texture creation failed";
            ag3d::Log("%s (0x%08X)", error.c_str(), static_cast<unsigned>(hr));
            return false;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE srvCpu = {};
        if (!AllocateSrv(srvCpu, waterSimulationSrv[i])) {
            error = "water simulation SRV allocation failed";
            return false;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R16G16_FLOAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        gpu.device->CreateShaderResourceView(waterSimulationState[i].Get(), &srv,
                                             srvCpu);

        waterSimulationRtv[i] = rtv;
        gpu.device->CreateRenderTargetView(waterSimulationState[i].Get(), nullptr, rtv);
        rtv.ptr += rtvDescriptorSize;
        waterSimulationResourceState[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }

    waterSimulationReadIndex = 0;
    waterSimulationInitialized = false;
    waterSimulationHasCenter = false;
    waterSimulationCenter = {};
    waterSimulationLastTime = 0.0f;
    return true;
}

bool EditorApp::Impl::CreateSandSimulation() {
    if (!gpu.device) {
        error = "sand simulation requires a D3D12 device";
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
    rtvDesc.NumDescriptors = 2;
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    HRESULT hr = gpu.device->CreateDescriptorHeap(
        &rtvDesc, IID_PPV_ARGS(&sandSimulationRtvHeap));
    if (FAILED(hr)) {
        error = "sand simulation RTV heap creation failed";
        return false;
    }

    const UINT descriptorSize =
        gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv =
        sandSimulationRtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < 2; ++i) {
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = kSandSimulationSize;
        desc.Height = kSandSimulationSize;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R16G16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        hr = gpu.device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
            IID_PPV_ARGS(&sandSimulationState[i]));
        if (FAILED(hr)) {
            error = "sand simulation texture creation failed";
            ag3d::Log("%s (0x%08X)", error.c_str(), static_cast<unsigned>(hr));
            return false;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE srvCpu = {};
        if (!AllocateSrv(srvCpu, sandSimulationSrv[i])) {
            error = "sand simulation SRV allocation failed";
            return false;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R16G16_FLOAT;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        gpu.device->CreateShaderResourceView(sandSimulationState[i].Get(), &srv,
                                             srvCpu);
        sandSimulationRtv[i] = rtv;
        gpu.device->CreateRenderTargetView(sandSimulationState[i].Get(), nullptr, rtv);
        rtv.ptr += descriptorSize;
        sandSimulationResourceState[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }

    sandSimulationReadIndex = 0;
    sandSimulationInitialized = false;
    sandSimulationHasCenter = false;
    sandSimulationCenter = {};
    sandSimulationLastTime = 0.0f;
    sandSimulationTerrainRevision = terrain.revision;
    return true;
}

void EditorApp::Impl::RunWaterSimulation(ID3D12GraphicsCommandList* cmd,
                                         uint32_t frameIndex) {
    if (!water.exists) {
        waterSimulationInitialized = false;
        waterSimulationHasCenter = false;
        return;
    }
    if (!cmd || frameIndex >= kFrameCount || !psoWaterSimulation ||
        !waterSimulationState[0] || !waterSimulationState[1] ||
        !waterInteractionAddress[frameIndex]) {
        error = "water simulation resources are unavailable";
        ag3d::Log("%s", error.c_str());
        return;
    }

    auto transition = [&](UINT index, D3D12_RESOURCE_STATES after) {
        const D3D12_RESOURCE_STATES before = waterSimulationResourceState[index];
        if (before == after)
            return;

        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = waterSimulationState[index].Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        cmd->ResourceBarrier(1, &barrier);
        waterSimulationResourceState[index] = after;
    };

    const float dt = std::clamp(
        time - waterSimulationLastTime, 1.0f / 240.0f, 1.0f / 30.0f);
    const float centerX = cameraPosition.x;
    const float centerZ = cameraPosition.z;
    const float storedPreviousCenterX =
        waterSimulationHasCenter ? waterSimulationCenter.x : centerX;
    const float storedPreviousCenterZ =
        waterSimulationHasCenter ? waterSimulationCenter.y : centerZ;

    D3D12_VIEWPORT viewport = {};
    viewport.Width = static_cast<float>(kWaterSimulationSize);
    viewport.Height = static_cast<float>(kWaterSimulationSize);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor = {
        0, 0, static_cast<LONG>(kWaterSimulationSize),
        static_cast<LONG>(kWaterSimulationSize)};

    ID3D12DescriptorHeap* heaps[] = {gpu.srvHeap};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootSignature(rootSignature.Get());
    cmd->SetPipelineState(psoWaterSimulation.Get());
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 0, nullptr);

    UINT readIndex = waterSimulationReadIndex;
    for (UINT substep = 0; substep < 2; ++substep) {
        const UINT writeIndex = 1u - readIndex;
        transition(readIndex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        transition(writeIndex, D3D12_RESOURCE_STATE_RENDER_TARGET);

        const bool firstSubstep = substep == 0;
        const float simConstants[12] = {
            dt * 0.5f,
            kWaterSimulationExtent / static_cast<float>(kWaterSimulationSize),
            kWaterSimulationExtent,
            waterSimulationInitialized ? 0.0f : 1.0f,
            centerX,
            centerZ,
            firstSubstep ? storedPreviousCenterX : centerX,
            firstSubstep ? storedPreviousCenterZ : centerZ,
            time - dt + dt * (static_cast<float>(substep) + 0.5f) * 0.5f,
            2.2f,
            2.8f,
            0.5f
        };

        cmd->SetGraphicsRootDescriptorTable(1, waterSimulationSrv[readIndex]);
        cmd->SetGraphicsRoot32BitConstants(2, 12, simConstants, 0);
        cmd->SetGraphicsRootConstantBufferView(5, waterInteractionAddress[frameIndex]);
        cmd->OMSetRenderTargets(1, &waterSimulationRtv[writeIndex], FALSE, nullptr);
        cmd->DrawInstanced(3, 1, 0, 0);

        transition(writeIndex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        readIndex = writeIndex;
    }

    waterSimulationReadIndex = readIndex;
    waterSimulationInitialized = true;
    waterSimulationHasCenter = true;
    waterSimulationCenter = {centerX, centerZ};
    waterSimulationLastTime = time;
}

void EditorApp::Impl::RunSandSimulation(ID3D12GraphicsCommandList* cmd,
                                         uint32_t frameIndex) {
    if (!terrain.exists) {
        sandSimulationInitialized = false;
        sandSimulationHasCenter = false;
        return;
    }
    if (!cmd || frameIndex >= kFrameCount || !psoSandSimulation ||
        !sandSimulationState[0] || !sandSimulationState[1] ||
        !sandInteractionAddress[frameIndex] || !terrainPaintTexture ||
        !terrainPaintSrvGpu.ptr || !heightTexture || !heightSrvGpu.ptr) {
        error = "sand simulation resources are unavailable";
        ag3d::Log("%s", error.c_str());
        return;
    }

    auto transition = [&](UINT index, D3D12_RESOURCE_STATES after) {
        const D3D12_RESOURCE_STATES before = sandSimulationResourceState[index];
        if (before == after)
            return;
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = sandSimulationState[index].Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        cmd->ResourceBarrier(1, &barrier);
        sandSimulationResourceState[index] = after;
    };

    const float dt = std::clamp(
        time - sandSimulationLastTime, 1.0f / 240.0f, 1.0f / 30.0f);
    const float centerX = cameraPosition.x;
    const float centerZ = cameraPosition.z;
    const bool reset = !sandSimulationInitialized ||
                       sandSimulationTerrainRevision != terrain.revision;
    const float previousCenterX =
        sandSimulationHasCenter && !reset ? sandSimulationCenter.x : centerX;
    const float previousCenterZ =
        sandSimulationHasCenter && !reset ? sandSimulationCenter.y : centerZ;

    D3D12_VIEWPORT viewport = {};
    viewport.Width = static_cast<float>(kSandSimulationSize);
    viewport.Height = static_cast<float>(kSandSimulationSize);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor = {
        0, 0, static_cast<LONG>(kSandSimulationSize),
        static_cast<LONG>(kSandSimulationSize)};
    ID3D12DescriptorHeap* heaps[] = {gpu.srvHeap};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootSignature(rootSignature.Get());
    cmd->SetPipelineState(psoSandSimulation.Get());
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 0, nullptr);

    const D3D12_RESOURCE_STATES shaderReadState =
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    UINT readIndex = sandSimulationReadIndex;
    for (UINT substep = 0; substep < 2; ++substep) {
        const UINT writeIndex = 1u - readIndex;
        transition(readIndex, shaderReadState);
        transition(writeIndex, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const bool firstSubstep = substep == 0;
        const float simConstants[16] = {
            dt * 0.5f,
            kSandSimulationExtent / static_cast<float>(kSandSimulationSize),
            kSandSimulationExtent,
            reset ? 1.0f : 0.0f,
            centerX,
            centerZ,
            firstSubstep ? previousCenterX : centerX,
            firstSubstep ? previousCenterZ : centerZ,
            time - dt + dt * (static_cast<float>(substep) + 0.5f) * 0.5f,
            terrain.size,
            water.exists ? water.level : 0.0f,
            water.exists ? 1.0f : 0.0f,
            firstSubstep ? 1.0f : 0.0f,
            terrain.depth, 0.0f, 0.0f
        };
        cmd->SetGraphicsRootDescriptorTable(1, sandSimulationSrv[readIndex]);
        cmd->SetGraphicsRoot32BitConstants(2, 16, simConstants, 0);
        cmd->SetGraphicsRootDescriptorTable(3, terrainPaintSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(4, heightSrvGpu);
        cmd->SetGraphicsRootConstantBufferView(5, sandInteractionAddress[frameIndex]);
        cmd->OMSetRenderTargets(1, &sandSimulationRtv[writeIndex], FALSE, nullptr);
        cmd->DrawInstanced(3, 1, 0, 0);
        transition(writeIndex, shaderReadState);
        readIndex = writeIndex;
    }

    sandSimulationReadIndex = readIndex;
    sandSimulationInitialized = true;
    sandSimulationHasCenter = true;
    sandSimulationCenter = {centerX, centerZ};
    sandSimulationLastTime = time;
    sandSimulationTerrainRevision = terrain.revision;
}

bool EditorApp::Impl::CreateWaterSceneColorTexture() {
    if (!gpu.device || width == 0 || height == 0 ||
        gpu.rtvFormat == DXGI_FORMAT_UNKNOWN) {
        error = "water scene-color texture has invalid dimensions or format";
        ag3d::Log("%s", error.c_str());
        return false;
    }

    waterSceneColorTexture.Reset();
    waterSceneColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    if (!waterSceneColorSrvCpu.ptr &&
        !AllocateSrv(waterSceneColorSrvCpu, waterSceneColorSrvGpu)) {
        error = "water scene-color SRV allocation failed";
        ag3d::Log("%s", error.c_str());
        return false;
    }

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    // The water refraction copy has to match the format of the texture it
    // copies from. The scene always lives in the linear HDR target, so the
    // copy is linear HDR as well.
    const DXGI_FORMAT copyFormat = kSceneHdrFormat;
    desc.Format = copyFormat;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    const HRESULT hr = gpu.device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
        IID_PPV_ARGS(&waterSceneColorTexture));
    if (FAILED(hr)) {
        error = "water scene-color texture creation failed";
        ag3d::Log("%s (0x%08X)", error.c_str(), static_cast<unsigned>(hr));
        return false;
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = copyFormat;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    gpu.device->CreateShaderResourceView(waterSceneColorTexture.Get(), &srv,
                                         waterSceneColorSrvCpu);
    return true;
}

// ---------------------------------------------------------------------------
// Post-processing targets.
//
//   sceneColor : full resolution, linear HDR (R16G16B16A16_FLOAT)
//   bloom[0..3]: half, quarter, eighth and sixteenth resolution, same format
//   ldr        : full resolution, display referred (R8G8B8A8_UNORM)
//
// Every bloom level holds the 3D viewport rectangle of the scene, so the
// composite can look the bloom up with the same screen-space mapping it
// uses for the scene itself.
// ---------------------------------------------------------------------------
bool EditorApp::Impl::CreatePostProcessResources() {
    // The chain can be thinned out with AG3D_NO_POST=1: the bloom and the
    // edge filter are switched off, but the composite always runs because
    // it owns the tonemap that the linear HDR scene needs.
    if (std::getenv("AG3D_NO_POST")) {
        postBloomEnabled = false;
        postFxaaEnabled = false;
    }

    if (!gpu.device || width == 0 || height == 0 ||
        gpu.rtvFormat == DXGI_FORMAT_UNKNOWN) {
        error = "post-processing has invalid dimensions or format";
        ag3d::Log("%s", error.c_str());
        return false;
    }

    sceneColorTexture.Reset();
    for (UINT i = 0; i < kPostBloomLevels; ++i)
        bloomTexture[i].Reset();
    ldrTexture.Reset();
    cloudColorTexture.Reset();
    cloudDepthTexture.Reset();
    cloudBufferReady = false;

    // The scene target, the four bloom levels, the LDR target and the two
    // half resolution cloud targets all need a render target descriptor.
    const UINT rtvCount = 1 + kPostBloomLevels + 1 + 2;
    if (!postRtvHeap ||
        postRtvHeap->GetDesc().NumDescriptors < rtvCount) {
        postRtvHeap.Reset();
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
        heapDesc.NumDescriptors = rtvCount;
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        const HRESULT hr = gpu.device->CreateDescriptorHeap(
            &heapDesc, IID_PPV_ARGS(&postRtvHeap));
        if (FAILED(hr)) {
            error = "post-processing RTV heap creation failed";
            ag3d::Log("%s (0x%08X)", error.c_str(), static_cast<unsigned>(hr));
            return false;
        }
    }
    postRtvDescriptorSize =
        gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvCursor =
        postRtvHeap->GetCPUDescriptorHandleForHeapStart();

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    auto createTarget = [&](UINT targetWidth, UINT targetHeight,
                             DXGI_FORMAT format,
                             ComPtr<ID3D12Resource>& resource,
                             D3D12_CPU_DESCRIPTOR_HANDLE& srvCpu,
                             D3D12_GPU_DESCRIPTOR_HANDLE& srvGpu,
                             D3D12_CPU_DESCRIPTOR_HANDLE& rtvCpu,
                             D3D12_RESOURCE_STATES initialState =
                                 D3D12_RESOURCE_STATE_RENDER_TARGET) -> bool {
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = std::max(targetWidth, 1u);
        desc.Height = std::max(targetHeight, 1u);
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        const HRESULT hr = gpu.device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc,
            initialState, nullptr,
            IID_PPV_ARGS(&resource));
        if (FAILED(hr)) {
            error = "post-processing target creation failed";
            ag3d::Log("%s (0x%08X)", error.c_str(), static_cast<unsigned>(hr));
            return false;
        }

        // The shader resource view descriptor is allocated once and reused
        // across resizes: the descriptor heap is a shared round-robin pool,
        // so allocating on every resize would slowly push the other
        // descriptors out of it.
        if (!srvCpu.ptr) {
            if (!AllocateSrv(srvCpu, srvGpu)) {
                error = "post-processing SRV allocation failed";
                ag3d::Log("%s", error.c_str());
                return false;
            }
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        gpu.device->CreateShaderResourceView(resource.Get(), &srv, srvCpu);

        rtvCpu = rtvCursor;
        gpu.device->CreateRenderTargetView(resource.Get(), nullptr, rtvCpu);
        rtvCursor.ptr += postRtvDescriptorSize;
        return true;
    };

    static constexpr DXGI_FORMAT kHdrFormat = kSceneHdrFormat;

    // The scene colour target starts out in the shader resource state. The
    // frame promotes it to a render target and the post-processing chain
    // demotes it again, so every transition really changes the state. A
    // transition that starts and ends in the same state is rejected by the
    // runtime when it is expressed with D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES.
    if (!createTarget(width, height, kSceneHdrFormat, sceneColorTexture,
                      sceneColorSrvCpu, sceneColorSrvGpu, sceneColorRtvCpu,
                      D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE))
        return false;
    sceneColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    UINT bloomWidth = std::max(width / 2, 1u);
    UINT bloomHeight = std::max(height / 2, 1u);
    for (UINT i = 0; i < kPostBloomLevels; ++i) {
        if (!createTarget(bloomWidth, bloomHeight, kHdrFormat, bloomTexture[i],
                          bloomSrvCpu[i], bloomSrvGpu[i], bloomRtvCpu[i]))
            return false;
        bloomWidth = std::max(bloomWidth / 2, 1u);
        bloomHeight = std::max(bloomHeight / 2, 1u);
    }

    if (!createTarget(width, height, gpu.rtvFormat, ldrTexture,
                      ldrSrvCpu, ldrSrvGpu, ldrRtvCpu))
        return false;

    // The cloud buffer holds the viewport rectangle at half resolution. It
    // is created at half the size of the whole scene target and the cloud
    // pass renders into the scaled viewport rectangle inside it, so the
    // resolve can use the same screen space coordinate for the cloud and
    // for the scene.
    const UINT cloudTargetWidth = std::max(width / 2, 1u);
    const UINT cloudTargetHeight = std::max(height / 2, 1u);
    if (!createTarget(cloudTargetWidth, cloudTargetHeight, kSceneHdrFormat,
                      cloudColorTexture, cloudColorSrvCpu, cloudColorSrvGpu,
                      cloudColorRtvCpu))
        return false;
    if (!createTarget(cloudTargetWidth, cloudTargetHeight, DXGI_FORMAT_R32_FLOAT,
                      cloudDepthTexture, cloudDepthSrvCpu, cloudDepthSrvGpu,
                      cloudDepthRtvCpu))
        return false;
    cloudWidth = cloudTargetWidth;
    cloudHeight = cloudTargetHeight;
    cloudColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cloudDepthState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cloudBufferReady = true;

    postProcessReady = true;
    return true;
}

Texture2D* EditorApp::Impl::CreateTexture(const std::string& key, const unsigned char* rgba,
                                          int textureWidth, int textureHeight) {
    auto found = textureCache.find(key);
    if (found != textureCache.end()) {
        return found->second.get();
    }

    auto texture = std::make_unique<Texture2D>();
    texture->width = textureWidth;
    texture->height = textureHeight;
    UINT largestDimension = static_cast<UINT>(
        std::max(textureWidth, textureHeight));
    texture->mipLevels = 1;
    while (largestDimension > 1) {
        largestDimension >>= 1;
        ++texture->mipLevels;
    }

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = static_cast<UINT>(textureWidth);
    desc.Height = static_cast<UINT>(textureHeight);
    desc.DepthOrArraySize = 1;
    desc.MipLevels = static_cast<UINT16>(texture->mipLevels);
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    HRESULT hr = gpu.device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
        IID_PPV_ARGS(&texture->resource));
    if (FAILED(hr)) {
        texture->error = "texture creation failed";
        textureCache.emplace(key, std::move(texture));
        return nullptr;
    }
    ag3d::Log("CreateTexture: %s (%dx%d, %u mips)", key.c_str(), textureWidth,
              textureHeight, texture->mipLevels);

    texture->footprints.resize(texture->mipLevels);
    texture->rows.resize(texture->mipLevels);
    texture->rowSizes.resize(texture->mipLevels);
    UINT64 uploadSize = 0;
    gpu.device->GetCopyableFootprints(
        &desc, 0, texture->mipLevels, 0, texture->footprints.data(),
        texture->rows.data(), texture->rowSizes.data(), &uploadSize);
    // Some drivers return a tight TotalBytes while still reporting an aligned
    // RowPitch in the footprints. Size the upload heap for the worst aligned
    // row so the defensive copy below can never overflow it.
    for (UINT mip = 0; mip < texture->mipLevels; ++mip) {
        const UINT64 end = static_cast<UINT64>(texture->footprints[mip].Offset) +
                           static_cast<UINT64>(texture->footprints[mip].Footprint.RowPitch) *
                               texture->rows[mip];
        uploadSize = std::max(uploadSize, end);
    }
    void* mapped = nullptr;
    if (!CreateUploadResource(gpu.device, uploadSize, texture->uploadBuffer, &mapped)) {
        texture->error = "texture upload buffer creation failed";
        textureCache.emplace(key, std::move(texture));
        return nullptr;
    }
    ag3d::Log("CreateTexture: %s upload buffer ready", key.c_str());

    std::vector<std::vector<unsigned char>> mipPixels(texture->mipLevels);
    std::vector<UINT> mipWidths(texture->mipLevels);
    std::vector<UINT> mipHeights(texture->mipLevels);
    mipWidths[0] = static_cast<UINT>(textureWidth);
    mipHeights[0] = static_cast<UINT>(textureHeight);
    mipPixels[0].assign(rgba, rgba + static_cast<size_t>(textureWidth) *
                                         textureHeight * 4);
    for (UINT mip = 1; mip < texture->mipLevels; ++mip) {
        const UINT previousWidth = mipWidths[mip - 1];
        const UINT previousHeight = mipHeights[mip - 1];
        const UINT mipWidth = std::max(previousWidth / 2, 1u);
        const UINT mipHeight = std::max(previousHeight / 2, 1u);
        mipWidths[mip] = mipWidth;
        mipHeights[mip] = mipHeight;
        mipPixels[mip].resize(static_cast<size_t>(mipWidth) * mipHeight * 4);
        for (UINT y = 0; y < mipHeight; ++y) {
            for (UINT x = 0; x < mipWidth; ++x) {
                for (UINT channel = 0; channel < 4; ++channel) {
                    UINT sum = 0;
                    for (UINT oy = 0; oy < 2; ++oy) {
                        for (UINT ox = 0; ox < 2; ++ox) {
                            const UINT sourceX = std::min(x * 2 + ox, previousWidth - 1);
                            const UINT sourceY = std::min(y * 2 + oy, previousHeight - 1);
                            sum += mipPixels[mip - 1][
                                (static_cast<size_t>(sourceY) * previousWidth + sourceX) *
                                    4 + channel];
                        }
                    }
                    mipPixels[mip][
                        (static_cast<size_t>(y) * mipWidth + x) * 4 + channel] =
                        static_cast<unsigned char>((sum + 2u) / 4u);
                }
            }
        }
    }

    auto* uploadBytes = static_cast<unsigned char*>(mapped);
    for (UINT mip = 0; mip < texture->mipLevels; ++mip) {
        const UINT rowBytes = mipWidths[mip] * 4;
        const UINT rowPitch = texture->footprints[mip].Footprint.RowPitch;
        // Defensive: never write past the upload heap even if a driver hands
        // back a malformed footprint layout.
        const UINT64 mipEnd = static_cast<UINT64>(texture->footprints[mip].Offset) +
                              static_cast<UINT64>(rowPitch) * mipHeights[mip];
        if (rowPitch < rowBytes || mipEnd > uploadSize) {
            texture->uploadBuffer->Unmap(0, nullptr);
            texture->error = "texture footprint exceeds upload buffer";
            ag3d::Log("ERROR: CreateTexture %s footprint exceeds upload buffer (rowPitch=%u rowBytes=%u mipEnd=%llu uploadSize=%llu)",
                      key.c_str(), rowPitch, rowBytes,
                      static_cast<unsigned long long>(mipEnd), uploadSize);
            textureCache.emplace(key, std::move(texture));
            return nullptr;
        }
        for (UINT y = 0; y < mipHeights[mip]; ++y) {
            std::memcpy(uploadBytes + texture->footprints[mip].Offset +
                            static_cast<size_t>(y) * rowPitch,
                        mipPixels[mip].data() +
                            static_cast<size_t>(y) * rowBytes,
                        rowBytes);
        }
    }
    texture->uploadBuffer->Unmap(0, nullptr);

    const UINT index = (*gpu.srvCursor) % gpu.srvCapacity;
    (*gpu.srvCursor) = (*gpu.srvCursor + 1) % gpu.srvCapacity;
    texture->cpuHandle = gpu.srvHeap->GetCPUDescriptorHandleForHeapStart();
    texture->cpuHandle.ptr += static_cast<SIZE_T>(index) * gpu.srvDescriptorSize;
    texture->gpuHandle = gpu.srvHeap->GetGPUDescriptorHandleForHeapStart();
    texture->gpuHandle.ptr += static_cast<UINT64>(index) * gpu.srvDescriptorSize;

    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = texture->mipLevels;
    gpu.device->CreateShaderResourceView(texture->resource.Get(), &srv, texture->cpuHandle);
    ag3d::Log("CreateTexture: %s shader resource view ready", key.c_str());

    Texture2D* raw = texture.get();
    textureCache.emplace(key, std::move(texture));
    pendingTextures.push_back(raw);
    return raw;
}

Texture2D* EditorApp::Impl::CreateProceduralTerrainTexture() {
    constexpr int textureSize = 1024;
    std::vector<unsigned char> pixels(
        static_cast<size_t>(textureSize) * textureSize * 4);
    auto tiledNoise = [](float u, float v, int frequency, int seed) {
        const float px = u * frequency;
        const float py = v * frequency;
        const int x0 = static_cast<int>(std::floor(px));
        const int y0 = static_cast<int>(std::floor(py));
        const float tx = px - x0;
        const float ty = py - y0;
        const float sx = tx * tx * (3.0f - 2.0f * tx);
        const float sy = ty * ty * (3.0f - 2.0f * ty);
        auto wrappedHash = [&](int x, int y) {
            const int wrappedX = (x % frequency + frequency) % frequency;
            const int wrappedY = (y % frequency + frequency) % frequency;
            return Hash01(wrappedX, wrappedY, seed);
        };
        const float a = wrappedHash(x0, y0);
        const float b = wrappedHash(x0 + 1, y0);
        const float c = wrappedHash(x0, y0 + 1);
        const float d = wrappedHash(x0 + 1, y0 + 1);
        return (a + (b - a) * sx) +
               ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
    };

    for (int y = 0; y < textureSize; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / textureSize;
        for (int x = 0; x < textureSize; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / textureSize;
            const float macro = tiledNoise(u, v, 4, 17);
            const float clump = tiledNoise(u, v, 16, 29);
            const float grain = tiledNoise(u, v, 96, 43);
            const float fine = tiledNoise(u, v, 384, 61);
            const float variation =
                0.42f * macro + 0.30f * clump + 0.20f * grain + 0.08f * fine;
            const size_t index = (static_cast<size_t>(y) * textureSize + x) * 4;
            pixels[index + 0] = static_cast<unsigned char>(
                std::clamp(34.0f + variation * 52.0f, 0.0f, 255.0f));
            pixels[index + 1] = static_cast<unsigned char>(
                std::clamp(58.0f + variation * 86.0f, 0.0f, 255.0f));
            pixels[index + 2] = static_cast<unsigned char>(
                std::clamp(22.0f + variation * 44.0f, 0.0f, 255.0f));
            pixels[index + 3] = static_cast<unsigned char>(
                std::clamp(202.0f + grain * 35.0f + fine * 18.0f,
                           0.0f, 255.0f));
        }
    }

    return CreateTexture("__procedural_terrain_albedo",
                         pixels.data(), textureSize, textureSize);
}

Texture2D* EditorApp::Impl::LoadTexture(const std::string& path, int maxDimension) {
    const std::string key = path + "#" + std::to_string(maxDimension);
    auto found = textureCache.find(key);
    if (found != textureCache.end()) {
        return found->second.get();
    }

    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!pixels) {
        ag3d::LogError("texture failed: %s (%s)", path.c_str(), stbi_failure_reason());
        textureCache.emplace(key, nullptr);
        return nullptr;
    }

    std::vector<unsigned char> scaled;
    int outW = w, outH = h;
    DownscaleRgba(pixels, w, h, maxDimension, scaled, outW, outH);
    stbi_image_free(pixels);

    return CreateTexture(key, scaled.data(), outW, outH);
}

bool EditorApp::Impl::CreateMesh(const std::vector<MeshVertex>& vertices,
                                 const std::vector<uint32_t>& indices, GpuMesh& outMesh) {
    if (vertices.empty() || indices.empty())
        return false;

    void* vertexMapped = nullptr;
    if (!CreateUploadResource(gpu.device, sizeof(MeshVertex) * vertices.size(),
                              outMesh.vertexBuffer, &vertexMapped))
        return false;
    std::memcpy(vertexMapped, vertices.data(), sizeof(MeshVertex) * vertices.size());
    outMesh.vertexBuffer->Unmap(0, nullptr);

    void* indexMapped = nullptr;
    if (!CreateUploadResource(gpu.device, sizeof(uint32_t) * indices.size(),
                              outMesh.indexBuffer, &indexMapped))
        return false;
    std::memcpy(indexMapped, indices.data(), sizeof(uint32_t) * indices.size());
    outMesh.indexBuffer->Unmap(0, nullptr);

    outMesh.vertexView.BufferLocation = outMesh.vertexBuffer->GetGPUVirtualAddress();
    outMesh.vertexView.SizeInBytes = static_cast<UINT>(sizeof(MeshVertex) * vertices.size());
    outMesh.vertexView.StrideInBytes = sizeof(MeshVertex);
    outMesh.indexView.BufferLocation = outMesh.indexBuffer->GetGPUVirtualAddress();
    outMesh.indexView.SizeInBytes = static_cast<UINT>(sizeof(uint32_t) * indices.size());
    outMesh.indexView.Format = DXGI_FORMAT_R32_UINT;
    outMesh.indexCount = static_cast<UINT>(indices.size());

    XMFLOAT3 mn = vertices[0].position;
    XMFLOAT3 mx = vertices[0].position;
    for (const MeshVertex& v : vertices) {
        mn.x = std::min(mn.x, v.position.x); mn.y = std::min(mn.y, v.position.y); mn.z = std::min(mn.z, v.position.z);
        mx.x = std::max(mx.x, v.position.x); mx.y = std::max(mx.y, v.position.y); mx.z = std::max(mx.z, v.position.z);
    }
    outMesh.boundsMin = mn;
    outMesh.boundsMax = mx;
    outMesh.center = {(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
    const float dx = mx.x - mn.x, dy = mx.y - mn.y, dz = mx.z - mn.z;
    outMesh.radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
    return true;
}

// Create GPU mesh from ReHuman mesh data (converts ReHumanVertex to MeshVertex)
bool EditorApp::Impl::CreateReHumanMesh(const std::vector<ag3d::rehuman::ReHumanVertex>& vertices,
                                        const std::vector<std::uint32_t>& indices,
                                        GpuMesh& outMesh) {
    if (vertices.empty() || indices.empty())
        return false;

    // Convert ReHumanVertex to MeshVertex (includes bone indices/weights)
    std::vector<MeshVertex> meshVertices;
    meshVertices.reserve(vertices.size());
    for (const auto& v : vertices) {
        MeshVertex mv;
        mv.position = {v.position.x, v.position.y, v.position.z};
        mv.normal = {v.normal.x, v.normal.y, v.normal.z};
        mv.uv = {v.uv.x, v.uv.y};
        mv.color = {v.color.x, v.color.y, v.color.z, v.color.w};
        // Note: tangent is in v.tangent (x,y,z,w where w is handedness)
        // We'll store tangent in a custom way if needed, but MeshVertex doesn't have tangent
        meshVertices.push_back(mv);
    }

    void* vertexMapped = nullptr;
    if (!CreateUploadResource(gpu.device, sizeof(MeshVertex) * meshVertices.size(),
                              outMesh.vertexBuffer, &vertexMapped))
        return false;
    std::memcpy(vertexMapped, meshVertices.data(), sizeof(MeshVertex) * meshVertices.size());
    outMesh.vertexBuffer->Unmap(0, nullptr);

    void* indexMapped = nullptr;
    if (!CreateUploadResource(gpu.device, sizeof(uint32_t) * indices.size(),
                              outMesh.indexBuffer, &indexMapped))
        return false;
    std::memcpy(indexMapped, indices.data(), sizeof(uint32_t) * indices.size());
    outMesh.indexBuffer->Unmap(0, nullptr);

    outMesh.vertexView.BufferLocation = outMesh.vertexBuffer->GetGPUVirtualAddress();
    outMesh.vertexView.SizeInBytes = static_cast<UINT>(sizeof(MeshVertex) * meshVertices.size());
    outMesh.vertexView.StrideInBytes = sizeof(MeshVertex);
    outMesh.indexView.BufferLocation = outMesh.indexBuffer->GetGPUVirtualAddress();
    outMesh.indexView.SizeInBytes = static_cast<UINT>(sizeof(uint32_t) * indices.size());
    outMesh.indexView.Format = DXGI_FORMAT_R32_UINT;
    outMesh.indexCount = static_cast<UINT>(indices.size());

    XMFLOAT3 mn = {vertices[0].position.x, vertices[0].position.y, vertices[0].position.z};
    XMFLOAT3 mx = {vertices[0].position.x, vertices[0].position.y, vertices[0].position.z};
    for (const auto& v : vertices) {
        mn.x = std::min(mn.x, v.position.x); mn.y = std::min(mn.y, v.position.y); mn.z = std::min(mn.z, v.position.z);
        mx.x = std::max(mx.x, v.position.x); mx.y = std::max(mx.y, v.position.y); mx.z = std::max(mx.z, v.position.z);
    }
    outMesh.boundsMin = {mn.x, mn.y, mn.z};
    outMesh.boundsMax = {mx.x, mx.y, mx.z};
    outMesh.center = {(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
    const float dx2 = mx.x - mn.x, dy2 = mx.y - mn.y, dz2 = mx.z - mn.z;
    outMesh.radius = 0.5f * std::sqrt(dx2 * dx2 + dy2 * dy2 + dz2 * dz2);
    return true;
}

// Build GPU submeshes from a ReHumanCharacter
bool EditorApp::Impl::BuildReHumanGpuMeshes(Entity& entity) {
    if (!entity.rehumanCharacter || !entity.rehumanCharacter->IsBuilt()) {
        return false;
    }

    const auto& mesh = entity.rehumanCharacter->Mesh();
    const auto& materials = entity.rehumanCharacter->Materials();

    entity.rehumanSubmeshes.clear();

    for (const auto& submesh : mesh.submeshes) {
        // Extract submesh vertices/indices
        std::vector<ag3d::rehuman::ReHumanVertex> subVerts;
        std::vector<std::uint32_t> subIndices;
        subVerts.reserve(submesh.indexCount / 3 * 3);
        subIndices.reserve(submesh.indexCount);

        for (std::uint32_t i = 0; i < submesh.indexCount; ++i) {
            const std::uint32_t idx = mesh.indices[submesh.indexStart + i];
            subVerts.push_back(mesh.vertices[idx]);
            subIndices.push_back(i);
        }

        auto gpuMesh = std::make_shared<GpuMesh>();
        if (!CreateReHumanMesh(subVerts, subIndices, *gpuMesh)) {
            return false;
        }

        ReHumanSubmeshData subData;
        subData.mesh = gpuMesh;
        subData.materialSlot = submesh.material;
        subData.skinned = true; // All ReHuman meshes are skinned

        // Set material constants based on material slot
        switch (submesh.material) {
        case ag3d::rehuman::ReHumanMaterialSlot::Skin:
            subData.extra = {materials.skin.roughness, materials.skin.subsurface,
                             materials.skin.oiliness, materials.skin.microNormal};
            subData.extra2 = {materials.skin.freckles, materials.skin.moles,
                              materials.skin.wrinkles, materials.skin.poreScale};
            subData.extra3 = {materials.skin.subsurfaceRadius, materials.skin.tan,
                              materials.skin.redness, 0.0f};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::EyeSclera:
            subData.extra = {materials.eye.pupilScale, materials.eye.limbalRing,
                             materials.eye.redness, materials.eye.wetness};
            subData.extra2 = {materials.eye.caustics, materials.eye.gloss,
                              materials.eye.irisDepth, materials.eye.ior};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::EyeIris:
            subData.extra = {materials.eye.pupilScale, materials.eye.limbalRing,
                             materials.eye.redness, materials.eye.wetness};
            subData.extra2 = {materials.eye.caustics, materials.eye.gloss,
                              materials.eye.irisDepth, materials.eye.ior};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::Hair:
        case ag3d::rehuman::ReHumanMaterialSlot::Eyebrows:
        case ag3d::rehuman::ReHumanMaterialSlot::Eyelashes:
            subData.extra = {materials.hair.roughness, materials.hair.shine,
                             materials.hair.frizz, materials.hair.anisotropy};
            subData.extra2 = {materials.hair.grey, materials.hair.density,
                              materials.hair.strandThicknessMicrons, 0.0f};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::TopGarment:
            subData.extra = {materials.top.roughness, materials.top.sheen,
                             materials.top.anisotropy, materials.top.weaveScale};
            subData.extra2 = {materials.top.wrinkles, materials.top.dirt,
                              materials.top.wetness, materials.top.thickness};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::BottomGarment:
            subData.extra = {materials.bottom.roughness, materials.bottom.sheen,
                             materials.bottom.anisotropy, materials.bottom.weaveScale};
            subData.extra2 = {materials.bottom.wrinkles, materials.bottom.dirt,
                              materials.bottom.wetness, materials.bottom.thickness};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::Shoes:
            subData.extra = {materials.shoes.roughness, materials.shoes.sheen,
                             materials.shoes.anisotropy, materials.shoes.weaveScale};
            subData.extra2 = {materials.shoes.wrinkles, materials.shoes.dirt,
                              materials.shoes.wetness, materials.shoes.thickness};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::Underwear:
            subData.extra = {materials.underwear.roughness, materials.underwear.sheen,
                             materials.underwear.anisotropy, materials.underwear.weaveScale};
            subData.extra2 = {materials.underwear.wrinkles, materials.underwear.dirt,
                              materials.underwear.wetness, materials.underwear.thickness};
            break;
        case ag3d::rehuman::ReHumanMaterialSlot::Accessory:
            subData.extra = {materials.top.roughness, materials.top.sheen,
                             materials.top.anisotropy, materials.top.weaveScale};
            subData.extra2 = {materials.top.wrinkles, materials.top.dirt,
                              materials.top.wetness, materials.top.thickness};
            break;
        default:
            subData.extra = {0.5f, 0.0f, 0.0f, 0.0f};
            subData.extra2 = {0.0f, 0.0f, 0.0f, 0.0f};
            break;
        }

        entity.rehumanSubmeshes.push_back(std::move(subData));
    }

    return true;
}

std::shared_ptr<GpuMesh> EditorApp::Impl::LoadModelMesh(const std::string& path) {
    auto found = meshCache.find(path);
    if (found != meshCache.end())
        return found->second;

    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    XMFLOAT3 mn = {}, mx = {};
    bool hasUv = false;
    std::string loadError;
    if (!LoadObjFile(path, vertices, indices, mn, mx, hasUv, loadError)) {
        SetStatus("Failed to load " + FileName(path) + ": " + loadError);
        meshCache[path] = nullptr;
        return nullptr;
    }

    auto mesh = std::make_shared<GpuMesh>();
    if (!CreateMesh(vertices, indices, *mesh)) {
        SetStatus("GPU upload failed for " + FileName(path));
        meshCache[path] = nullptr;
        return nullptr;
    }

    mesh->sourceVertices = vertices;
    mesh->sourceIndices = indices;
    mesh->hasUv = hasUv;
    meshCache[path] = mesh;
    return mesh;
}

void EditorApp::Impl::ProcessPendingTextures(ID3D12GraphicsCommandList* cmd) {
    for (Texture2D* texture : pendingTextures) {
        if (!texture || texture->uploaded)
            continue;

        for (UINT mip = 0; mip < texture->mipLevels; ++mip) {
            D3D12_TEXTURE_COPY_LOCATION destination = {};
            destination.pResource = texture->resource.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.SubresourceIndex = mip;

            D3D12_TEXTURE_COPY_LOCATION source = {};
            source.pResource = texture->uploadBuffer.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = texture->footprints[mip];

            cmd->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        }

        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = texture->resource.Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cmd->ResourceBarrier(1, &barrier);

        texture->uploaded = true;
    }
    pendingTextures.clear();
}

void EditorApp::Impl::ProcessCloudNoiseTexture(ID3D12GraphicsCommandList* cmd) {
    if (cloudNoiseUploaded || !cloudNoiseTexture || !cloudNoiseUpload)
        return;

    if (cloudNoiseMapped) {
        cloudNoiseUpload->Unmap(0, nullptr);
        cloudNoiseMapped = nullptr;
    }

    D3D12_TEXTURE_COPY_LOCATION destination = {};
    destination.pResource = cloudNoiseTexture.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION source = {};
    source.pResource = cloudNoiseUpload.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint = cloudNoiseFootprint;
    cmd->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = cloudNoiseTexture.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd->ResourceBarrier(1, &barrier);
    cloudNoiseUploaded = true;
}

void EditorApp::Impl::UploadLines(ID3D12GraphicsCommandList* cmd,
                                  const std::vector<LineVertex>& lines) {
    if (lines.empty() || !lineMapped || lines.size() > lineCapacity)
        return;
    std::memcpy(lineMapped, lines.data(), sizeof(LineVertex) * lines.size());
    lineView.SizeInBytes = static_cast<UINT>(sizeof(LineVertex) * lines.size());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
    cmd->IASetVertexBuffers(0, 1, &lineView);
    cmd->DrawInstanced(static_cast<UINT>(lines.size()), 1, 0, 0);
}

// ============================================================================
// Asset library + content browser scanning
// ============================================================================
void EditorApp::Impl::EnsureAssetLibrary() {
    assetRoot = fs::path(kAssetRoot);
    std::error_code ec;
    fs::create_directories(assetRoot / "Models", ec);
    fs::create_directories(assetRoot / "Textures", ec);
    fs::create_directories(assetRoot / "Audio", ec);
    fs::create_directories(assetRoot / "Scenes", ec);
    fs::create_directories(assetRoot / "Materials", ec);

    WriteFileIfMissing(assetRoot / "Models" / "crate.obj", BuildCrateObj());
    WriteFileIfMissing(assetRoot / "Models" / "tree_canopy.obj", BuildTreeObj());
    WriteFileIfMissing(assetRoot / "Models" / "rock.obj", BuildRockObj());
    WriteFileIfMissing(assetRoot / "Models" / "pillar.obj", BuildPillarObj());
    WriteBeepWav(assetRoot / "Audio" / "beep.wav");
    WriteFileIfMissing(assetRoot / "README.txt",
                       "AG3D project content\n"
                       "===================\n"
                       "Drop .obj models, textures (.png/.jpg/.bmp), audio (.wav) and\n"
                       ".agmat materials into these folders. The editor scans them\n"
                       "live. Drag a model into the scene viewport, or double-click it.\n");

    const fs::path woodPath = assetRoot / "Textures" / "crate_wood.bmp";
    if (!fs::exists(woodPath)) {
        const int size = 128;
        std::vector<unsigned char> rgb(static_cast<size_t>(size) * size * 3);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const int plank = x / 24;
                const float grain = Hash01(x / 3, y / 2, 17);
                const float seam = (x % 24 < 2) ? 0.55f : 1.0f;
                float r = (0.60f + grain * 0.10f) * seam;
                float g = (0.43f + grain * 0.08f) * seam;
                float b = (0.25f + grain * 0.05f) * seam;
                if (plank % 2) { r *= 0.94f; g *= 0.94f; b *= 0.94f; }
                unsigned char* p = &rgb[(static_cast<size_t>(y) * size + x) * 3];
                p[0] = static_cast<unsigned char>(std::clamp(r, 0.0f, 1.0f) * 255);
                p[1] = static_cast<unsigned char>(std::clamp(g, 0.0f, 1.0f) * 255);
                p[2] = static_cast<unsigned char>(std::clamp(b, 0.0f, 1.0f) * 255);
            }
        }
        WriteBmp(woodPath, size, size, rgb);
    }

    const fs::path grassPath = assetRoot / "Textures" / "grass.bmp";
    grassTexturePath = grassPath.string();
    if (!fs::exists(grassPath)) {
        const int size = 128;
        std::vector<unsigned char> rgb(static_cast<size_t>(size) * size * 3);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const float n = Fbm(x * 0.08f, y * 0.08f, 5) * 0.7f + Hash01(x, y, 9) * 0.3f;
                unsigned char* p = &rgb[(static_cast<size_t>(y) * size + x) * 3];
                p[0] = static_cast<unsigned char>((0.16f + n * 0.20f) * 255);
                p[1] = static_cast<unsigned char>((0.30f + n * 0.30f) * 255);
                p[2] = static_cast<unsigned char>((0.12f + n * 0.14f) * 255);
            }
        }
        WriteBmp(grassPath, size, size, rgb);
    }

    const fs::path checkerPath = assetRoot / "Textures" / "checker.bmp";
    if (!fs::exists(checkerPath)) {
        const int size = 128;
        std::vector<unsigned char> rgb(static_cast<size_t>(size) * size * 3);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const bool light = ((x / 16) + (y / 16)) % 2 == 0;
                unsigned char* p = &rgb[(static_cast<size_t>(y) * size + x) * 3];
                p[0] = light ? 210 : 90;
                p[1] = light ? 170 : 78;
                p[2] = light ? 110 : 70;
            }
        }
        WriteBmp(checkerPath, size, size, rgb);
    }

    // ------------------------------------------------------------------
    // Prop materials.
    //
    // The placeholder models are drawn with a triplanar projection, so they
    // need a texture that tiles in every direction. The values are linear
    // albedos: the texture is sampled as an ordinary UNORM texture, so a
    // byte of 77 means an albedo of 0.3 and not an sRGB value of 0.3.
    // ------------------------------------------------------------------
    const auto writePropTexture = [&](const char* fileName, float baseR,
                                      float baseG, float baseB,
                                      float mottle, float speckle,
                                      unsigned int seed) {
        const fs::path path = assetRoot / "Textures" / fileName;
        if (fs::exists(path))
            return;
        const int size = 256;
        std::vector<unsigned char> rgb(static_cast<size_t>(size) * size * 3);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                // Three scales of variation: broad patches, medium clumps and
                // a fine grain that keeps the surface from looking plastic.
                const float broad = Fbm(x * 0.018f, y * 0.018f, seed);
                const float medium = Fbm(x * 0.085f, y * 0.085f, seed + 7);
                const float fine = Hash01(x, y, seed + 19);
                const float variation =
                    (broad - 0.5f) * mottle + (medium - 0.5f) * mottle * 0.55f +
                    (fine - 0.5f) * speckle;
                unsigned char* p = &rgb[(static_cast<size_t>(y) * size + x) * 3];
                p[0] = static_cast<unsigned char>(
                    std::clamp(baseR + variation, 0.0f, 1.0f) * 255);
                p[1] = static_cast<unsigned char>(
                    std::clamp(baseG + variation * 0.97f, 0.0f, 1.0f) * 255);
                p[2] = static_cast<unsigned char>(
                    std::clamp(baseB + variation * 0.92f, 0.0f, 1.0f) * 255);
            }
        }
        WriteBmp(path, size, size, rgb);
    };
    // Weathered limestone for the pillars.
    writePropTexture("stone.bmp", 0.34f, 0.32f, 0.29f, 0.16f, 0.05f, 31u);
    // Coarse granite for the rocks, a touch darker and browner.
    writePropTexture("rock.bmp", 0.26f, 0.24f, 0.21f, 0.20f, 0.07f, 53u);
    // The neutral fallback for every model without a material of its own.
    writePropTexture("prop_default.bmp", 0.30f, 0.29f, 0.28f, 0.13f, 0.05f, 71u);

    if (currentDirectory.empty() || !fs::exists(currentDirectory)) {
        currentDirectory = assetRoot;
        entriesDirty = true;
    }
}

static AssetType ClassifyExtension(const std::string& extensionIn) {
    const std::string ext = ToLower(extensionIn);
    if (ext == ".obj" || ext == ".gltf" || ext == ".glb" || ext == ".fbx" || ext == ".stl")
        return AssetType::Model;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" ||
        ext == ".dds")
        return AssetType::Texture;
    if (ext == ".wav" || ext == ".mp3" || ext == ".ogg" || ext == ".flac")
        return AssetType::Audio;
    if (ext == ".agmat" || ext == ".mat")
        return AssetType::Material;
    if (ext == ".json" || ext == ".scene" || ext == ".agscene")
        return AssetType::Scene;
    return AssetType::Other;
}

void EditorApp::Impl::RefreshEntries() {
    entries.clear();
    std::error_code ec;
    if (!fs::exists(currentDirectory, ec)) {
        currentDirectory = assetRoot;
        entriesDirty = false;
        return;
    }

    const std::string needle = ToLower(searchText);
    for (const fs::directory_entry& entry : fs::directory_iterator(currentDirectory, ec)) {
        if (ec)
            break;
        const std::string name = FileName(entry.path());
        if (name.empty() || name[0] == '.')
            continue;

        ContentEntry content;
        content.path = entry.path();
        content.name = name;
        content.pathString = entry.path().string();
        content.isDirectory = entry.is_directory(ec);
        content.size = content.isDirectory ? 0 : entry.file_size(ec);
        content.type = content.isDirectory ? AssetType::Folder
                                           : ClassifyExtension(entry.path().extension().string());

        if (!needle.empty() && ToLower(name).find(needle) == std::string::npos)
            continue;

        bool keep = true;
        switch (filter) {
        case 1: keep = content.type == AssetType::Model; break;
        case 2: keep = content.type == AssetType::Texture; break;
        case 3: keep = content.type == AssetType::Audio; break;
        case 4: keep = content.type == AssetType::Material; break;
        case 5: keep = content.type == AssetType::Scene; break;
        default: break;
        }
        if (content.isDirectory && filter != 0)
            keep = true; // folders always visible while filtering
        if (!keep)
            continue;

        entries.push_back(std::move(content));
    }

    std::sort(entries.begin(), entries.end(), [](const ContentEntry& a, const ContentEntry& b) {
        if (a.isDirectory != b.isDirectory)
            return a.isDirectory;
        return ToLower(a.name) < ToLower(b.name);
    });
    entriesDirty = false;
}

void EditorApp::Impl::Log(const std::string& message) {
    console.push_back(message);
    if (console.size() > 200)
        console.erase(console.begin(), console.begin() + 50);
}

void EditorApp::Impl::SetStatus(const std::string& message) {
    statusMessage = message;
    statusTimer = 5.0f;
    Log(message);
}

void EditorApp::Impl::ApplyStyle() {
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

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = ImVec4(0.87f, 0.87f, 0.89f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.52f, 0.52f, 0.57f, 1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.078f, 0.078f, 0.094f, 1.00f);
    c[ImGuiCol_ChildBg] = ImVec4(0.063f, 0.063f, 0.075f, 1.00f);
    c[ImGuiCol_PopupBg] = ImVec4(0.10f, 0.10f, 0.12f, 1.00f);
    c[ImGuiCol_Border] = ImVec4(0.20f, 0.20f, 0.24f, 1.00f);
    c[ImGuiCol_FrameBg] = ImVec4(0.13f, 0.13f, 0.16f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.18f, 0.22f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.22f, 0.22f, 0.27f, 1.00f);
    c[ImGuiCol_TitleBg] = ImVec4(0.09f, 0.09f, 0.11f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.12f, 0.12f, 0.15f, 1.00f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.10f, 0.10f, 0.12f, 1.00f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.06f, 0.06f, 0.07f, 1.00f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.28f, 0.28f, 0.33f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(0.95f, 0.62f, 0.28f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.85f, 0.52f, 0.22f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.95f, 0.62f, 0.28f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.20f, 0.20f, 0.25f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.85f, 0.52f, 0.22f, 0.45f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.85f, 0.52f, 0.22f, 0.65f);
    c[ImGuiCol_Header] = ImVec4(0.85f, 0.52f, 0.22f, 0.35f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.85f, 0.52f, 0.22f, 0.50f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.85f, 0.52f, 0.22f, 0.65f);
    c[ImGuiCol_Separator] = ImVec4(0.20f, 0.20f, 0.24f, 1.00f);
    c[ImGuiCol_Tab] = ImVec4(0.11f, 0.11f, 0.13f, 1.00f);
    c[ImGuiCol_TabHovered] = ImVec4(0.85f, 0.52f, 0.22f, 0.40f);
}

// ============================================================================
// Scene math helpers
// ============================================================================
static XMFLOAT3 ForwardFromAngles(float yaw, float pitch) {
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), std::cos(yaw) * cp};
}

static XMFLOAT3 RightFromYaw(float yaw) {
    return {std::cos(yaw), 0.0f, -std::sin(yaw)};
}

static XMMATRIX XM_CALLCONV MakeWorldMatrix(const XMFLOAT3& position,
                                            const XMFLOAT3& rotationDegrees,
                                            const XMFLOAT3& scale) {
    return XMMatrixScaling(scale.x, scale.y, scale.z) *
           XMMatrixRotationRollPitchYaw(XMConvertToRadians(rotationDegrees.x),
                                        XMConvertToRadians(rotationDegrees.y),
                                        XMConvertToRadians(rotationDegrees.z)) *
           XMMatrixTranslation(position.x, position.y, position.z);
}

static XMFLOAT4 LerpColor(const XMFLOAT4& a, const XMFLOAT4& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
            a.w + (b.w - a.w) * t};
}

bool RaySphere(const XMFLOAT3& origin, const XMFLOAT3& direction,
                      const XMFLOAT3& center, float radius, float& outT) {
    const XMVECTOR o = XMLoadFloat3(&origin);
    const XMVECTOR d = XMLoadFloat3(&direction);
    const XMVECTOR c = XMLoadFloat3(&center);
    const XMVECTOR oc = XMVectorSubtract(o, c);
    const float b = XMVectorGetX(XMVector3Dot(oc, d));
    const float cc = XMVectorGetX(XMVector3Dot(oc, oc)) - radius * radius;
    const float disc = b * b - cc;
    if (disc < 0.0f)
        return false;
    const float root = std::sqrt(disc);
    float t = -b - root;
    if (t < 0.0f)
        t = -b + root;
    if (t < 0.0f)
        return false;
    outT = t;
    return true;
}

bool RayPlaneY(const XMFLOAT3& origin, const XMFLOAT3& direction,
                      float planeY, XMFLOAT3& hit) {
    if (std::fabs(direction.y) < 1e-6f)
        return false;
    const float t = (planeY - origin.y) / direction.y;
    if (t < 0.0f)
        return false;
    hit = {origin.x + direction.x * t, planeY, origin.z + direction.z * t};
    return true;
}

static void PushBoxLines(std::vector<LineVertex>& lines, const XMFLOAT4X4& world,
                         const XMFLOAT3& mn, const XMFLOAT3& mx, const XMFLOAT4& color) {
    const XMMATRIX matrix = XMLoadFloat4x4(&world);
    XMFLOAT3 corners[8];
    const float xs[2] = {mn.x, mx.x};
    const float ys[2] = {mn.y, mx.y};
    const float zs[2] = {mn.z, mx.z};
    for (int i = 0; i < 8; ++i) {
        XMFLOAT3 local = {xs[i & 1], ys[(i >> 1) & 1], zs[(i >> 2) & 1]};
        XMStoreFloat3(&corners[i],
                      XMVector3TransformCoord(XMLoadFloat3(&local), matrix));
    }
    static const int edges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0},
                                     {4, 5}, {5, 7}, {7, 6}, {6, 4},
                                     {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& edge : edges) {
        lines.push_back({corners[edge[0]], color});
        lines.push_back({corners[edge[1]], color});
    }
}

static void PushCircleLines(std::vector<LineVertex>& lines, const XMFLOAT3& center,
                            float radius, const XMFLOAT4& color, int segments = 48) {
    for (int i = 0; i < segments; ++i) {
        const float a0 = 2.0f * 3.14159265f * static_cast<float>(i) / segments;
        const float a1 = 2.0f * 3.14159265f * static_cast<float>(i + 1) / segments;
        lines.push_back({{center.x + std::cos(a0) * radius, center.y,
                          center.z + std::sin(a0) * radius},
                         color});
        lines.push_back({{center.x + std::cos(a1) * radius, center.y,
                          center.z + std::sin(a1) * radius},
                         color});
    }
}

// ============================================================================
// Scene contents
// ============================================================================
void EditorApp::Impl::NewScene() {
    ClearCityGrid(false);
    ClearBuildings();
    entities.clear();
    materialParticles.clear();
    sandSprayParticles.clear();
    pendingWaterImpacts.clear();
    pendingSandDeposits.clear();
    previousMaterialUpdateTime = time;
    terrain = Terrain{};
    water = Water{};
    selectedEntity = -1;
    selectionKind = 0;
    brushHitValid = false;
    brushHit = {};
    strokeActive = false;
    sculptMode = false;
    hasPreviousSandCameraPosition = false;
    foliageWindDirection = {0.8f, 0.6f};
    foliageWindSpeed = 1.5f;
    foliageGustStrength = 0.22f;
    foliageTurbulence = 0.35f;
    environmentSunDirection = {0.42f, 0.28f, -0.88f};
    environmentSunColor = {7.0f, 4.8f, 2.4f, 1.0f};
    environmentAmbient = {0.18f, 0.25f, 0.42f, 1.0f};
    environmentFogColor = {0.68f, 0.70f, 0.80f, 1.0f};
    environmentExposure = 1.25f;
    environmentFogDensity = 0.0018f;
    environmentFogHeightFalloff = 0.025f;
    environmentFogAmount = 0.18f;
    ApplyTimeOfDay();

    GenerateTerrain(513, 5000.0f, terrainAmplitude, terrainFrequency,
                    static_cast<UINT>(terrainSeed), 6000.0f);
    CreateWater();

    AddModelEntity((assetRoot / "Models" / "crate.obj").string(), {-3.0f, 0.0f, -2.0f});
    AddModelEntity((assetRoot / "Models" / "tree_canopy.obj").string(), {4.5f, 0.0f, 1.5f});
    AddModelEntity((assetRoot / "Models" / "rock.obj").string(), {-6.0f, 0.0f, 4.5f});
    AddModelEntity((assetRoot / "Models" / "pillar.obj").string(), {2.5f, 0.0f, -6.0f});
    AddAudioEntity((assetRoot / "Audio" / "beep.wav").string(), {7.0f, 0.0f, -3.0f});

    cameraPosition = {14.0f, 5.0f, 18.0f};
    cameraYaw = -2.52f;
    cameraPitch = 0.15f;
    selectedEntity = -1;
    selectionKind = 0;
    RecomputeCamera();
    Log("Scene created: terrain, water, 4 models, 1 audio emitter.");
}

void EditorApp::Impl::GenerateTerrain(UINT resolution, float size, float amplitude,
                                      float frequency, UINT seed, float depth) {
    ClearCityGrid(false);
    resolution = std::clamp<UINT>(resolution, 17, 513);
    size = std::clamp(size, 20.0f, 5000.0f);
    depth = std::clamp(depth > 0.0f ? depth : size, 20.0f, 6000.0f);

    terrain.resolution = resolution;
    terrain.size = size;
    terrain.depth = depth;
    terrain.exists = true;
    terrain.heightScale = 1.0f;
    if (water.exists) {
        water.sizeX = size;
        water.sizeZ = depth;
    }
    terrain.heights.assign(static_cast<size_t>(resolution) * resolution, 0.0f);

    // Start with an unpainted grass default; alpha stores painted coverage.
    const UINT paintRes = terrain.paintResolution;
    terrain.paint.assign(static_cast<size_t>(paintRes) * paintRes, XMFLOAT4{1,0,0,0});
    terrain.paintMode = false;
    terrain.paintLayer = 0;
    terrain.paintDirty = true;
    terrainPaintStroke = false;

    const float inv = 1.0f / static_cast<float>(resolution - 1);
    const int seedValue = static_cast<int>(seed);
    for (UINT z = 0; z < resolution; ++z) {
        for (UINT x = 0; x < resolution; ++x) {
            const float u = static_cast<float>(x) * inv;
            const float v = static_cast<float>(z) * inv;
            float base = (Fbm(u * frequency * 3.0f, v * frequency * 3.0f, seedValue) -
                          0.46f) *
                         amplitude * 1.9f;

            // Carve a lake into the far half of the landscape; the near half
            // stays dry so the camera and props sit on solid ground.
            const float lakeU = 0.46f;
            const float lakeV = 0.16f;
            const float lakeDistance =
                std::sqrt((u - lakeU) * (u - lakeU) * 1.10f +
                          (v - lakeV) * (v - lakeV) * 0.72f);
            const float lake = 1.0f - SmoothStep(0.04f, 0.20f, lakeDistance);
            const float basin =
                -3.4f +
                (Fbm(u * 7.0f + 11.3f, v * 7.0f + 4.7f, seedValue + 13) - 0.5f) * 1.6f;

            float h = base + 2.2f;
            h = h + (basin - h) * lake;
            terrain.heights[static_cast<size_t>(z) * resolution + x] = h;
        }
    }

    RebuildTerrainMesh();
    SetStatus("Landscape generated (" + std::to_string(resolution) + "x" +
              std::to_string(resolution) + ").");
}

bool EditorApp::Impl::SaveSceneToPath(const fs::path& path) {
    ag3d::core::SceneDocument document;
    if (terrain.exists) {
        document.terrain.width = terrain.size;
        document.terrain.depth = terrain.depth;
        document.terrain.heightScale = terrain.heightScale;
        document.terrain.resolution = terrain.resolution;
        document.terrain.heightmap = terrain.heights;
        document.terrain.splatmap.reserve(terrain.paint.size());
        for (const XMFLOAT4& weight : terrain.paint)
            document.terrain.splatmap.push_back(
                {weight.x, weight.y, weight.z, weight.w});
    }

    document.water.exists = water.exists;
    document.water.level = water.level;
    document.water.sizeX = water.sizeX;
    document.water.sizeZ = water.sizeZ;
    document.water.color = {water.color.x, water.color.y,
                            water.color.z, water.color.w};
    document.water.opacity = water.opacity;
    document.water.waveHeight = water.waveHeight;
    document.water.waveSpeed = water.waveSpeed;
    document.water.waveScale = water.waveScale;
    document.water.paint.reserve(water.paint.size());
    for (const XMFLOAT4& texel : water.paint)
        document.water.paint.push_back(
            {texel.x, texel.y, texel.z, texel.w});

    document.cameraPosition = {
        cameraPosition.x, cameraPosition.y, cameraPosition.z};
    document.cameraYaw = cameraYaw;
    document.cameraPitch = cameraPitch;
    document.environment.sunDirection = {
        environmentSunDirection.x, environmentSunDirection.y,
        environmentSunDirection.z};
    document.environment.sunColor = {
        environmentSunColor.x, environmentSunColor.y,
        environmentSunColor.z, environmentSunColor.w};
    document.environment.ambient = {
        environmentAmbient.x, environmentAmbient.y,
        environmentAmbient.z, environmentAmbient.w};
    document.environment.fogColor = {
        environmentFogColor.x, environmentFogColor.y,
        environmentFogColor.z, environmentFogColor.w};
    document.environment.exposure = environmentExposure;
    document.environment.fogDensity = environmentFogDensity;
    document.environment.fogHeightFalloff = environmentFogHeightFalloff;
    document.environment.fogAmount = environmentFogAmount;
    document.environment.windDirection = {
        foliageWindDirection.x, foliageWindDirection.y};
    document.environment.windSpeed = foliageWindSpeed;
    document.environment.windGust = foliageGustStrength;
    document.environment.windTurbulence = foliageTurbulence;
    document.cityGridSpacing = cityGridSettings.blockSpacing;
    document.cityGridAngle = cityGridSettings.angleRadians;
    document.cityLineJitter = cityGridSettings.lineJitter;
    document.citySidewalkWidth = cityGridSettings.sidewalkWidth;
    document.cityShoulderWidth = cityGridSettings.shoulderWidth;
    document.cityAvenueEvery = cityGridSettings.avenueEvery;
    document.cityLotsPerBlockSide = cityGridSettings.lotsPerBlockSide;
    document.cityGridSeed = cityGridSettings.seed;
    document.cityDistrictType = static_cast<std::uint32_t>(cityDistrictType);
    document.cityBoundary.reserve(cityBoundary.size());
    for (const ag3d::pcg::CityPoint& point : cityBoundary)
        document.cityBoundary.push_back({point.x, point.z});
    document.cityBoundaryClosed = cityBoundaryClosed;
    for (const ag3d::pcg::CityRoadSegment& road : cityRoadGrid.roads) {
        ag3d::core::SceneRoadSpline savedRoad;
        switch (road.type) {
            case ag3d::pcg::CityRoadType::Avenue:
                savedRoad.name = "Avenue";
                break;
            case ag3d::pcg::CityRoadType::Alley:
                savedRoad.name = "Alley";
                break;
            case ag3d::pcg::CityRoadType::Highway:
                savedRoad.name = "Highway";
                break;
            case ag3d::pcg::CityRoadType::Ramp:
                savedRoad.name = "Ramp";
                break;
            default:
                savedRoad.name = "Street";
                break;
        }
        savedRoad.points.push_back({
            {road.start.x, SampleTerrainHeight(road.start.x, road.start.z) +
                               road.startHeightOffset,
             road.start.z},
            road.width, static_cast<float>(road.type)});
        savedRoad.points.push_back({
            {road.end.x, SampleTerrainHeight(road.end.x, road.end.z) +
                             road.endHeightOffset,
             road.end.z},
            road.width, static_cast<float>(road.type)});
        document.roads.push_back(std::move(savedRoad));
    }
    for (const ag3d::pcg::CityLot& lot : cityRoadGrid.lots) {
        ag3d::core::SceneCityLot savedLot;
        savedLot.name = lot.name;
        savedLot.frontDirection = {
            lot.frontDirection.x, lot.frontDirection.z};
        savedLot.boundsMinimum = {
            lot.boundsMinimum.x, lot.boundsMinimum.z};
        savedLot.boundsMaximum = {
            lot.boundsMaximum.x, lot.boundsMaximum.z};
        savedLot.districtType = static_cast<std::uint32_t>(lot.district);
        savedLot.boundary.reserve(lot.boundary.size());
        for (const ag3d::pcg::CityPoint& point : lot.boundary)
            savedLot.boundary.push_back({point.x, point.z});
        document.cityLots.push_back(std::move(savedLot));
    }
    document.buildings.reserve(buildingGenerator.BuildingCount());
    for (std::size_t i = 0; i < buildingGenerator.BuildingCount(); ++i) {
        const ag3d::Building& building =
            buildingGenerator.Get(static_cast<uint32_t>(i));
        const ag3d::BuildingParams& params = building.Params();
        ag3d::core::SceneBuilding saved;
        saved.style = static_cast<std::uint32_t>(params.style);
        saved.seed = params.seed;
        saved.position = {params.position[0], params.position[1],
                          params.position[2]};
        saved.yawRadians = params.yawRadians;
        saved.footprintWidth = params.footprintWidth;
        saved.footprintDepth = params.footprintDepth;
        saved.floors = params.floors;
        saved.litFraction = params.litFraction;
        if (i < buildingImpactHistory.size())
            saved.impacts = buildingImpactHistory[i];
        document.buildings.push_back(std::move(saved));
    }
    document.trafficLaneNodes.reserve(cityRoadGrid.trafficLaneNodes.size());
    for (const ag3d::pcg::TrafficLaneNode& node :
         cityRoadGrid.trafficLaneNodes) {
        document.trafficLaneNodes.push_back({
            {node.position.x, node.position.z}, node.intersectionIndex,
            node.boundary});
    }
    document.trafficLaneSplines.reserve(
        cityRoadGrid.trafficLaneSplines.size());
    for (const ag3d::pcg::TrafficLaneSpline& spline :
         cityRoadGrid.trafficLaneSplines) {
        ag3d::core::SceneTrafficLaneSpline saved;
        saved.fromNode = spline.fromNode;
        saved.toNode = spline.toNode;
        saved.roadType = static_cast<std::uint32_t>(spline.roadType);
        saved.turn = spline.turn;
        saved.points.reserve(spline.points.size());
        for (const ag3d::pcg::CityPoint& point : spline.points)
            saved.points.push_back({point.x, point.z});
        document.trafficLaneSplines.push_back(std::move(saved));
    }

    for (const Entity& entity : entities) {
        ag3d::core::SceneEntity saved;
        saved.name = entity.name;
        saved.sourcePath = entity.sourcePath;
        saved.albedoPath = entity.albedoPath;
        saved.kind = entity.kind;
        saved.position = {entity.position.x, entity.position.y,
                          entity.position.z};
        saved.rotation = {entity.rotation.x, entity.rotation.y,
                          entity.rotation.z};
        saved.scale = {entity.scale.x, entity.scale.y, entity.scale.z};
        saved.tint = {entity.tint.x, entity.tint.y,
                      entity.tint.z, entity.tint.w};
        saved.visible = entity.visible;
        saved.audioRadius = entity.audioRadius;
        saved.hasMaterialContainer = entity.hasMaterialContainer;
        saved.containerCapacity = entity.materialContainer.capacity;
        saved.containerFill = entity.materialContainer.fillAmount;
        saved.containerType =
            static_cast<std::uint32_t>(entity.materialContainer.containedType);
        saved.pourAngleThreshold =
            entity.materialContainer.pourAngleThreshold;
        document.entities.push_back(std::move(saved));
    }

    const fs::path packagePath = path.parent_path() /
        (path.stem().wstring() + L".AGPAK");
    document.assetArchives.push_back(packagePath.filename().string());
    std::string errorMessage;
    std::vector<ag3d::core::AssetPackageEntry> assets;
    std::unordered_map<std::string, bool> includedPaths;
    for (const Entity& entity : entities) {
        for (const std::string* assetPath : {&entity.sourcePath,
                                             &entity.albedoPath}) {
            if (assetPath->empty() || includedPaths.count(*assetPath) != 0)
                continue;
            includedPaths.emplace(*assetPath, true);
            std::ifstream input(fs::path(*assetPath),
                                std::ios::binary | std::ios::ate);
            if (!input) {
                SetStatus("Could not package referenced asset: " + *assetPath);
                return false;
            }
            const std::streamoff length = input.tellg();
            if (length < 0 || static_cast<std::uint64_t>(length) >
                                  2ull * 1024ull * 1024ull * 1024ull) {
                SetStatus("Referenced asset has an invalid or excessive size: " +
                          *assetPath);
                return false;
            }
            ag3d::core::AssetPackageEntry entry;
            entry.name = *assetPath;
            entry.type = ag3d::core::AssetEntryType::RawFile;
            entry.data.resize(static_cast<std::size_t>(length));
            input.seekg(0, std::ios::beg);
            if (!entry.data.empty() &&
                !input.read(reinterpret_cast<char*>(entry.data.data()), length)) {
                SetStatus("Could not read referenced asset: " + *assetPath);
                return false;
            }
            assets.push_back(std::move(entry));
            if (assetPath == &entity.sourcePath && entity.mesh &&
                !entity.mesh->sourceVertices.empty() &&
                !entity.mesh->sourceIndices.empty()) {
                ag3d::core::MeshAssetBuffers meshBuffers;
                meshBuffers.vertexStride = sizeof(MeshVertex);
                meshBuffers.indexStride = sizeof(std::uint32_t);
                meshBuffers.vertices.resize(
                    entity.mesh->sourceVertices.size() * sizeof(MeshVertex));
                meshBuffers.indices.resize(
                    entity.mesh->sourceIndices.size() * sizeof(std::uint32_t));
                std::memcpy(meshBuffers.vertices.data(),
                            entity.mesh->sourceVertices.data(),
                            meshBuffers.vertices.size());
                std::memcpy(meshBuffers.indices.data(),
                            entity.mesh->sourceIndices.data(),
                            meshBuffers.indices.size());
                ag3d::core::AssetPackageEntry meshAsset;
                meshAsset.name = "meshbin:" + *assetPath;
                meshAsset.type =
                    ag3d::core::AssetEntryType::MeshVertexIndexData;
                if (!ag3d::core::EncodeMeshAsset(
                        meshBuffers, meshAsset.data, errorMessage)) {
                    SetStatus("Mesh packaging failed: " + errorMessage);
                    return false;
                }
                if (includedPaths.emplace(meshAsset.name, true).second)
                    assets.push_back(std::move(meshAsset));
            }
            if (assetPath == &entity.albedoPath) {
                int imageWidth = 0;
                int imageHeight = 0;
                unsigned char* rgba = stbi_load(
                    assetPath->c_str(), &imageWidth, &imageHeight, nullptr, 4);
                if (rgba) {
                    const std::uint64_t pixelBytes =
                        static_cast<std::uint64_t>(imageWidth) *
                        static_cast<std::uint64_t>(imageHeight) * 4u;
                    if (imageWidth > 0 && imageHeight > 0 &&
                        pixelBytes <= 2ull * 1024ull * 1024ull * 1024ull &&
                        static_cast<std::uint64_t>(imageWidth) * 4u <=
                            std::numeric_limits<std::uint32_t>::max()) {
                        ag3d::core::TextureAssetBuffer texture;
                        texture.width = static_cast<std::uint32_t>(imageWidth);
                        texture.height = static_cast<std::uint32_t>(imageHeight);
                        texture.bytesPerPixel = 4;
                        texture.pixelFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
                        texture.rowPitch = texture.width * 4u;
                        texture.pixels.assign(rgba, rgba + pixelBytes);
                        ag3d::core::AssetPackageEntry rawTexture;
                        rawTexture.name = "rawtexture:" + *assetPath;
                        rawTexture.type = ag3d::core::AssetEntryType::RawTexture;
                        if (!ag3d::core::EncodeTextureAsset(
                                texture, rawTexture.data, errorMessage)) {
                            stbi_image_free(rgba);
                            SetStatus("Texture packaging failed: " + errorMessage);
                            return false;
                        }
                        if (includedPaths.emplace(rawTexture.name, true).second)
                            assets.push_back(std::move(rawTexture));
                    }
                    stbi_image_free(rgba);
                }
            }
        }
    }

    if (!ag3d::core::SaveAssetPackage(assets, packagePath, errorMessage)) {
        SetStatus("AGPAK save failed: " + errorMessage);
        return false;
    }
    if (!ag3d::core::SaveScene(document, path, errorMessage)) {
        SetStatus("AGSC save failed: " + errorMessage);
        return false;
    }
    SetStatus("Scene saved: " + path.filename().string() + " (with " +
              packagePath.filename().string() + ").");
    return true;
}

bool EditorApp::Impl::LoadSceneFromPath(const fs::path& path) {
    ag3d::core::SceneDocument document;
    std::string errorMessage;
    if (!ag3d::core::LoadScene(document, path, errorMessage)) {
        SetStatus("AGSC load failed: " + errorMessage);
        return false;
    }
    if (document.terrain.resolution > 513 ||
        (document.terrain.resolution > 0 &&
         (document.terrain.width < 20.0f || document.terrain.width > 5000.0f ||
          document.terrain.depth < 20.0f || document.terrain.depth > 6000.0f))) {
        SetStatus("AGSC terrain dimensions or resolution are unsupported.");
        return false;
    }

    std::vector<ag3d::core::AssetPackageEntry> packagedAssets;
    for (const std::string& archiveName : document.assetArchives) {
        const fs::path archiveFileName(archiveName);
        if (archiveFileName.empty() || archiveFileName.is_absolute() ||
            archiveFileName.filename() != archiveFileName) {
            SetStatus("AGSC contains an invalid AGPAK reference.");
            return false;
        }
        const fs::path archivePath = path.parent_path() / archiveFileName;
        std::vector<ag3d::core::AssetPackageEntry> archiveEntries;
        if (!ag3d::core::LoadAssetPackage(archiveEntries, archivePath,
                                          errorMessage)) {
            SetStatus("AGPAK load failed: " + errorMessage);
            return false;
        }
        packagedAssets.insert(packagedAssets.end(),
                              std::make_move_iterator(archiveEntries.begin()),
                              std::make_move_iterator(archiveEntries.end()));
    }

    const auto resolveAsset = [&](std::string& assetPath) {
        if (assetPath.empty() || fs::exists(fs::path(assetPath)))
            return true;
        const auto found = std::find_if(
            packagedAssets.begin(), packagedAssets.end(),
            [&](const ag3d::core::AssetPackageEntry& entry) {
                return entry.name == assetPath;
            });
        if (found == packagedAssets.end())
            return false;
        const std::size_t assetHash = std::hash<std::string>{}(assetPath);
        const fs::path cacheDirectory =
            fs::temp_directory_path() / "AG3DSceneAssets" / path.stem();
        std::error_code fileError;
        fs::create_directories(cacheDirectory, fileError);
        if (fileError)
            return false;
        const fs::path cachedPath =
            cacheDirectory /
            (std::to_wstring(assetHash) + fs::path(assetPath).extension().wstring());
        std::ofstream output(cachedPath, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;
        if (!found->data.empty())
            output.write(reinterpret_cast<const char*>(found->data.data()),
                         static_cast<std::streamsize>(found->data.size()));
        output.flush();
        if (!output)
            return false;
        assetPath = cachedPath.string();
        return true;
    };

    std::vector<Entity> loadedEntities;
    loadedEntities.reserve(document.entities.size());
    for (const ag3d::core::SceneEntity& saved : document.entities) {
        Entity entity;
        entity.name = saved.name;
        entity.sourcePath = saved.sourcePath;
        entity.albedoPath = saved.albedoPath;
        entity.kind = saved.kind;
        if (!resolveAsset(entity.sourcePath) ||
            !resolveAsset(entity.albedoPath)) {
            SetStatus("A referenced scene asset is missing from its AGPAK.");
            return false;
        }
        if (entity.kind == "Model") {
            const std::string meshAssetName = "meshbin:" + saved.sourcePath;
            const auto meshAsset = std::find_if(
                packagedAssets.begin(), packagedAssets.end(),
                [&](const ag3d::core::AssetPackageEntry& entry) {
                    return entry.name == meshAssetName &&
                           entry.type ==
                               ag3d::core::AssetEntryType::MeshVertexIndexData;
                });
            if (meshAsset != packagedAssets.end()) {
                ag3d::core::MeshAssetBuffers buffers;
                if (!ag3d::core::DecodeMeshAsset(
                        meshAsset->data, buffers, errorMessage)) {
                    SetStatus("Packed mesh data is malformed: " + errorMessage);
                    return false;
                }
                if (buffers.vertexStride != sizeof(MeshVertex) ||
                    buffers.indexStride != sizeof(std::uint32_t) ||
                    buffers.vertices.size() % sizeof(MeshVertex) != 0 ||
                    buffers.indices.size() % sizeof(std::uint32_t) != 0) {
                    SetStatus("Packed mesh vertex/index layout is incompatible.");
                    return false;
                }
                std::vector<MeshVertex> vertices(
                    buffers.vertices.size() / sizeof(MeshVertex));
                std::vector<std::uint32_t> indices(
                    buffers.indices.size() / sizeof(std::uint32_t));
                std::memcpy(vertices.data(), buffers.vertices.data(),
                            buffers.vertices.size());
                std::memcpy(indices.data(), buffers.indices.data(),
                            buffers.indices.size());
                auto packedMesh = std::make_shared<GpuMesh>();
                if (!CreateMesh(vertices, indices, *packedMesh)) {
                    SetStatus("Could not upload packed model: " +
                              saved.sourcePath);
                    return false;
                }
                packedMesh->sourceVertices = std::move(vertices);
                packedMesh->sourceIndices = std::move(indices);
                meshCache[entity.sourcePath] = packedMesh;
                entity.mesh = std::move(packedMesh);
            } else {
                entity.mesh = LoadModelMesh(entity.sourcePath);
            }
            if (!entity.mesh) {
                SetStatus("Could not load scene model: " + entity.sourcePath);
                return false;
            }
            if (!entity.albedoPath.empty()) {
                const std::string textureAssetName =
                    "rawtexture:" + saved.albedoPath;
                const auto textureAsset = std::find_if(
                    packagedAssets.begin(), packagedAssets.end(),
                    [&](const ag3d::core::AssetPackageEntry& entry) {
                        return entry.name == textureAssetName &&
                               entry.type ==
                                   ag3d::core::AssetEntryType::RawTexture;
                    });
                if (textureAsset != packagedAssets.end()) {
                    ag3d::core::TextureAssetBuffer texture;
                    if (!ag3d::core::DecodeTextureAsset(
                            textureAsset->data, texture, errorMessage)) {
                        SetStatus("Packed texture data is invalid: " +
                                  errorMessage);
                        return false;
                    }
                    if (texture.bytesPerPixel != 4 ||
                        texture.pixelFormat !=
                            DXGI_FORMAT_R8G8B8A8_UNORM ||
                        texture.width >
                            static_cast<std::uint32_t>(
                                std::numeric_limits<int>::max()) ||
                        texture.height >
                            static_cast<std::uint32_t>(
                                std::numeric_limits<int>::max())) {
                        SetStatus("Packed texture format is unsupported.");
                        return false;
                    }
                    for (int maxDimension : {512, 1024}) {
                        std::vector<unsigned char> scaled;
                        int outputWidth = 0;
                        int outputHeight = 0;
                        DownscaleRgba(
                            texture.pixels.data(),
                            static_cast<int>(texture.width),
                            static_cast<int>(texture.height), maxDimension,
                            scaled, outputWidth, outputHeight);
                        const std::string cacheKey =
                            entity.albedoPath + "#" +
                            std::to_string(maxDimension);
                        if (!CreateTexture(cacheKey, scaled.data(),
                                           outputWidth, outputHeight)) {
                            SetStatus("Could not upload packed texture: " +
                                      saved.albedoPath);
                            return false;
                        }
                    }
                }
                LoadTexture(entity.albedoPath, 512);
            }
        }
        entity.position = {saved.position[0], saved.position[1],
                           saved.position[2]};
        entity.rotation = {saved.rotation[0], saved.rotation[1],
                           saved.rotation[2]};
        entity.scale = {saved.scale[0], saved.scale[1], saved.scale[2]};
        entity.tint = {saved.tint[0], saved.tint[1],
                       saved.tint[2], saved.tint[3]};
        entity.visible = saved.visible;
        entity.audioRadius = saved.audioRadius;
        entity.hasMaterialContainer = saved.hasMaterialContainer;
        entity.materialContainer.capacity = saved.containerCapacity;
        entity.materialContainer.fillAmount = saved.containerFill;
        entity.materialContainer.containedType =
            static_cast<ContainedType>(saved.containerType);
        entity.materialContainer.pourAngleThreshold =
            saved.pourAngleThreshold;
        loadedEntities.push_back(std::move(entity));
    }

    ClearCityGrid(false);
    terrain = Terrain{};
    if (document.terrain.resolution > 0) {
        terrain.exists = true;
        terrain.resolution = document.terrain.resolution;
        terrain.size = document.terrain.width;
        terrain.depth = document.terrain.depth;
        terrain.heightScale = document.terrain.heightScale;
        terrain.heights = std::move(document.terrain.heightmap);
        terrain.paint.reserve(document.terrain.splatmap.size());
        for (const auto& weight : document.terrain.splatmap)
            terrain.paint.push_back(
                {weight[0], weight[1], weight[2], weight[3]});
        terrain.paintDirty = true;
    }

    water = Water{};
    water.exists = document.water.exists;
    water.level = document.water.level;
    water.sizeX = document.water.sizeX;
    water.sizeZ = document.water.sizeZ;
    water.color = {document.water.color[0], document.water.color[1],
                   document.water.color[2], document.water.color[3]};
    water.opacity = document.water.opacity;
    water.waveHeight = document.water.waveHeight;
    water.waveSpeed = document.water.waveSpeed;
    water.waveScale = document.water.waveScale;
    water.paint.reserve(document.water.paint.size());
    for (const auto& texel : document.water.paint)
        water.paint.push_back({texel[0], texel[1], texel[2], texel[3]});
    water.paintDirty = true;
    entities = std::move(loadedEntities);

    environmentSunDirection = {
        document.environment.sunDirection[0],
        document.environment.sunDirection[1],
        document.environment.sunDirection[2]};
    environmentSunColor = {
        document.environment.sunColor[0], document.environment.sunColor[1],
        document.environment.sunColor[2], document.environment.sunColor[3]};
    environmentAmbient = {
        document.environment.ambient[0], document.environment.ambient[1],
        document.environment.ambient[2], document.environment.ambient[3]};
    environmentFogColor = {
        document.environment.fogColor[0], document.environment.fogColor[1],
        document.environment.fogColor[2], document.environment.fogColor[3]};
    environmentExposure = document.environment.exposure;
    environmentFogDensity = document.environment.fogDensity;
    environmentFogHeightFalloff = document.environment.fogHeightFalloff;
    environmentFogAmount = document.environment.fogAmount;
    foliageWindDirection = {document.environment.windDirection[0],
                            document.environment.windDirection[1]};
    foliageWindSpeed = document.environment.windSpeed;
    foliageGustStrength = document.environment.windGust;
    foliageTurbulence = document.environment.windTurbulence;
    cameraPosition = {document.cameraPosition[0], document.cameraPosition[1],
                      document.cameraPosition[2]};
    cameraYaw = document.cameraYaw;
    cameraPitch = document.cameraPitch;
    selectedEntity = -1;
    selectionKind = 0;
    materialParticles.clear();
    sandSprayParticles.clear();
    pendingWaterImpacts.clear();
    pendingSandDeposits.clear();
    hasPreviousWaterCameraPosition = false;
    hasPreviousSandCameraPosition = false;
    previousWaterInteractionTime = time;
    RebuildTerrainMesh();
    if (water.exists)
        RebuildWaterMesh();
    waterSimulationInitialized = false;
    waterSimulationHasCenter = false;
    sandSimulationInitialized = false;
    sandSimulationHasCenter = false;
    RecomputeCamera();
    cityGridSettings.blockSpacing = document.cityGridSpacing;
    cityGridSettings.angleRadians = document.cityGridAngle;
    cityGridSettings.lineJitter = document.cityLineJitter;
    cityGridSettings.sidewalkWidth = document.citySidewalkWidth;
    cityGridSettings.shoulderWidth = document.cityShoulderWidth;
    cityGridSettings.avenueEvery = document.cityAvenueEvery;
    cityGridSettings.lotsPerBlockSide = document.cityLotsPerBlockSide;
    cityGridSettings.seed = document.cityGridSeed;
    cityDistrictType = static_cast<int>(document.cityDistrictType);
    cityBoundary.reserve(document.cityBoundary.size());
    for (const auto& point : document.cityBoundary)
        cityBoundary.push_back({point[0], point[1]});
    cityBoundaryClosed = document.cityBoundaryClosed &&
                         cityBoundary.size() >= 3;
    bool cityGridLoadFailed = false;
    if (cityBoundaryClosed && terrain.exists) {
        if (!GenerateCityGrid(false)) {
            cityGridLoadFailed = true;
            cityBoundaryClosed = false;
        } else {
            if (!document.roads.empty()) {
                std::vector<ag3d::pcg::CityRoadSegment> savedRoads;
                for (const ag3d::core::SceneRoadSpline& road :
                     document.roads) {
                    for (std::size_t i = 0; i + 1 < road.points.size(); ++i) {
                        const auto& first = road.points[i];
                        const auto& second = road.points[i + 1];
                        const auto roadType = static_cast<
                            ag3d::pcg::CityRoadType>(std::clamp(
                                static_cast<int>(std::lround(first.roadType)),
                                0, 4));
                        savedRoads.push_back({
                            {first.position[0], first.position[2]},
                            {second.position[0], second.position[2]},
                            first.width > 0.0f ? first.width : 4.5f,
                            roadType,
                            first.position[1] -
                                SampleTerrainHeight(first.position[0],
                                                   first.position[2]),
                            second.position[1] -
                                SampleTerrainHeight(second.position[0],
                                                    second.position[2])});
                    }
                }
                if (!savedRoads.empty()) {
                    const std::vector<ag3d::pcg::CityRoadSegment>
                        generatedRoads = cityRoadGrid.roads;
                    const auto matchesGeneratedRoad =
                        [&](const ag3d::pcg::CityRoadSegment& saved) {
                            return std::any_of(
                                generatedRoads.begin(), generatedRoads.end(),
                                [&](const ag3d::pcg::CityRoadSegment& generatedRoad) {
                                    return std::fabs(saved.start.x -
                                                     generatedRoad.start.x) <
                                               0.01f &&
                                           std::fabs(saved.start.z -
                                                     generatedRoad.start.z) <
                                               0.01f &&
                                           std::fabs(saved.end.x -
                                                     generatedRoad.end.x) <
                                               0.01f &&
                                           std::fabs(saved.end.z -
                                                     generatedRoad.end.z) <
                                               0.01f &&
                                           saved.type == generatedRoad.type &&
                                           std::fabs(saved.width -
                                                     generatedRoad.width) <
                                               0.01f;
                                });
                        };
                    for (const auto& savedRoad : savedRoads) {
                        if (!matchesGeneratedRoad(savedRoad))
                            authoredRoadSegments.push_back(savedRoad);
                    }
                    cityRoadGrid.roads = std::move(savedRoads);
                    if (!authoredRoadSegments.empty())
                        cityRoadGrid.boundaryTriangles.clear();
                    if (!ag3d::pcg::CityRoadGridGenerator::
                            RebuildNetworkMetadata(cityRoadGrid)) {
                        cityGridLoadFailed = true;
                    } else {
                        RefreshFoliageRoadExclusions();
                        cityGridLoadFailed = !RebuildCityRoadMeshes();
                    }
                }
            }
            if (!document.trafficLaneNodes.empty()) {
                cityRoadGrid.trafficLaneNodes.clear();
                cityRoadGrid.trafficLaneNodes.reserve(
                    document.trafficLaneNodes.size());
                for (const ag3d::core::SceneTrafficLaneNode& node :
                     document.trafficLaneNodes) {
                    cityRoadGrid.trafficLaneNodes.push_back({
                        {node.position[0], node.position[1]},
                        node.intersectionIndex, node.boundary});
                }
                cityRoadGrid.trafficLaneSplines.clear();
                cityRoadGrid.trafficLaneSplines.reserve(
                    document.trafficLaneSplines.size());
                for (const ag3d::core::SceneTrafficLaneSpline& spline :
                     document.trafficLaneSplines) {
                    ag3d::pcg::TrafficLaneSpline loaded;
                    loaded.fromNode = spline.fromNode;
                    loaded.toNode = spline.toNode;
                    loaded.roadType = static_cast<
                        ag3d::pcg::CityRoadType>(spline.roadType);
                    loaded.turn = spline.turn;
                    loaded.points.reserve(spline.points.size());
                    for (const auto& point : spline.points)
                        loaded.points.push_back({point[0], point[1]});
                    cityRoadGrid.trafficLaneSplines.push_back(
                        std::move(loaded));
                }
            }
            if (cityRoadGrid.lots.size() == document.cityLots.size()) {
                for (std::size_t i = 0; i < cityRoadGrid.lots.size(); ++i) {
                    const ag3d::core::SceneCityLot& saved =
                        document.cityLots[i];
                    auto& lot = cityRoadGrid.lots[i];
                    lot.name = saved.name;
                    lot.frontDirection = {
                        saved.frontDirection[0], saved.frontDirection[1]};
                    lot.boundsMinimum = {
                        saved.boundsMinimum[0], saved.boundsMinimum[1]};
                    lot.boundsMaximum = {
                        saved.boundsMaximum[0], saved.boundsMaximum[1]};
                    lot.district =
                        static_cast<ag3d::pcg::CityDistrictType>(
                            saved.districtType);
                }
            }
        }
    } else if (terrain.exists && !document.roads.empty()) {
            cityRoadGrid = {};
            for (const ag3d::core::SceneRoadSpline& road : document.roads) {
                for (std::size_t i = 0; i + 1 < road.points.size(); ++i) {
                    const auto& first = road.points[i];
                    const auto& second = road.points[i + 1];
                    const auto roadType = static_cast<ag3d::pcg::CityRoadType>(
                        std::clamp(
                            static_cast<int>(std::lround(first.roadType)), 0, 4));
                    cityRoadGrid.roads.push_back({
                        {first.position[0], first.position[2]},
                        {second.position[0], second.position[2]},
                        first.width > 0.0f ? first.width : 4.5f,
                        roadType,
                        first.position[1] -
                            SampleTerrainHeight(first.position[0],
                                               first.position[2]),
                        second.position[1] -
                            SampleTerrainHeight(second.position[0],
                                                second.position[2])});
                }
            }
            if (!ag3d::pcg::CityRoadGridGenerator::RebuildNetworkMetadata(
                    cityRoadGrid)) {
                cityGridLoadFailed = true;
            } else {
                authoredRoadSegments = cityRoadGrid.roads;
                RefreshFoliageRoadExclusions();
                cityGridLoadFailed = !RebuildCityRoadMeshes();
            }
        }
    ClearBuildings();
    if (!document.buildings.empty()) {
        const std::size_t buildingCount = document.buildings.size();
        for (const ag3d::core::SceneBuilding& saved : document.buildings) {
            ag3d::BuildingParams params;
            params.style = static_cast<ag3d::DistrictStyle>(
                std::min<std::uint32_t>(saved.style, 3));
            params.seed = saved.seed;
            params.position[0] = saved.position[0];
            params.position[1] = saved.position[1];
            params.position[2] = saved.position[2];
            params.yawRadians = saved.yawRadians;
            params.footprintWidth = saved.footprintWidth;
            params.footprintDepth = saved.footprintDepth;
            params.floors = saved.floors;
            params.litFraction = std::clamp(saved.litFraction, 0.0f, 1.0f);
            buildingGenerator.AddBuilding(params);
        }
        buildingMeshes.resize(buildingCount);
        buildingImpactHistory.resize(buildingCount);
        for (std::size_t i = 0; i < buildingCount; ++i) {
            const ag3d::core::SceneBuilding& saved = document.buildings[i];
            buildingImpactHistory[i] = saved.impacts;
            for (const auto& impact : saved.impacts) {
                const float position[3] = {impact[0], impact[1], impact[2]};
                buildingGenerator.ApplyImpactDamage(position, impact[3],
                                                    impact[4]);
            }
        }
        RebuildBuildingGpuMeshes();
    } else if (!cityRoadGrid.lots.empty()) {
        // Scenes saved before buildings were serialized still get a full city
        // on the road-network lots instead of an empty default grid.
        GenerateBuildings();
    }
    SetStatus("Scene loaded: " + path.filename().string() +
              (cityGridLoadFailed ? " (city grid could not be rebuilt)." : "."));
    return true;
}

void EditorApp::Impl::RebuildTerrainMesh() {
    if (!terrain.exists || terrain.resolution < 2)
        return;

    const UINT res = terrain.resolution;
    if (terrain.heights.size() != static_cast<size_t>(res) * res)
        return;
    ++terrain.revision;

    auto retireMesh = [&](GpuMesh& mesh) {
        if (mesh.indexCount > 0) {
            retiredTerrainMeshes.push_back(
                {std::move(mesh), terrainRenderSerial + kFrameCount});
            mesh = GpuMesh{};
        }
    };

    terrain.partitioned = terrain.size > 0.0f;
    if (terrain.partitioned) {
        retireMesh(terrain.mesh);
        const auto cellCount = terrain.partition.Cells().size();
        if (terrain.partitionMeshes.size() != cellCount) {
            for (TerrainGpuCell& cell : terrain.partitionMeshes) {
                retireMesh(cell.mesh);
                retireMesh(cell.grassMesh);
                retireMesh(cell.treeMesh);
            }
            terrain.partitionMeshes.clear();
            terrain.partitionMeshes.resize(cellCount);
        } else {
            for (TerrainGpuCell& cell : terrain.partitionMeshes) {
                retireMesh(cell.mesh);
                retireMesh(cell.grassMesh);
                retireMesh(cell.treeMesh);
                cell.lod = 0xff;
                cell.treeLod = 0xff;
                cell.foliageRevision = 0;
                cell.grassTerrainRevision = 0;
                cell.terrainRevision = 0;
                cell.treeTerrainRevision = 0;
                cell.treeFoliageRevision = 0;
                cell.grassBuilt = false;
                cell.treeBuilt = false;
            }
        }
        terrain.dirty = false;
        return;
    }

    for (TerrainGpuCell& cell : terrain.partitionMeshes) {
        retireMesh(cell.mesh);
        retireMesh(cell.grassMesh);
        retireMesh(cell.treeMesh);
        cell.lod = 0xff;
        cell.treeLod = 0xff;
        cell.foliageRevision = 0;
        cell.grassTerrainRevision = 0;
        cell.terrainRevision = 0;
        cell.treeTerrainRevision = 0;
        cell.treeFoliageRevision = 0;
        cell.grassBuilt = false;
        cell.treeBuilt = false;
    }

    const UINT meshResolutionX = std::max(
        res, std::min<UINT>(
                 513, static_cast<UINT>(std::ceil(terrain.size / 0.25f)) + 1));
    const UINT meshResolutionZ = std::max(
        res, std::min<UINT>(
                 513, static_cast<UINT>(std::ceil(terrain.depth / 0.25f)) + 1));
    const float stepX = terrain.size / static_cast<float>(meshResolutionX - 1);
    const float stepZ = terrain.depth / static_cast<float>(meshResolutionZ - 1);
    const float halfX = terrain.size * 0.5f;
    const float halfZ = terrain.depth * 0.5f;

    std::vector<MeshVertex> vertices(
        static_cast<size_t>(meshResolutionX) * meshResolutionZ);
    std::vector<uint32_t> indices;
    indices.reserve(static_cast<size_t>(meshResolutionX - 1) *
                    (meshResolutionZ - 1) * 6);

    for (UINT z = 0; z < meshResolutionZ; ++z) {
        for (UINT x = 0; x < meshResolutionX; ++x) {
            const size_t index = static_cast<size_t>(z) * meshResolutionX + x;
            const float wx = -halfX + static_cast<float>(x) * stepX;
            const float wz = -halfZ + static_cast<float>(z) * stepZ;
            const float h = SampleTerrainHeight(wx, wz);

            const float hl = SampleTerrainHeight(std::max(-halfX, wx - stepX), wz);
            const float hr = SampleTerrainHeight(std::min(halfX, wx + stepX), wz);
            const float hu = SampleTerrainHeight(wx, std::max(-halfZ, wz - stepZ));
            const float hd = SampleTerrainHeight(wx, std::min(halfZ, wz + stepZ));

            XMFLOAT3 normal = {hl - hr, 2.0f * std::max(stepX, stepZ), hu - hd};
            XMVECTOR n = XMVector3Normalize(XMLoadFloat3(&normal));
            XMStoreFloat3(&normal, n);

            XMFLOAT4 color = terrain.grassColor;
            if (h < water.level + 0.55f) {
                const float t = (h - (water.level - 0.8f)) / 1.35f;
                color = LerpColor(terrain.sandColor, terrain.grassColor, t);
            }
            if (h > 2.1f) {
                const float t = (h - 2.1f) / 2.2f;
                color = LerpColor(color, terrain.rockColor, t);
            }
            const float shade = 0.86f + Hash01(static_cast<int>(x), static_cast<int>(z), 31) * 0.24f;
            color.x = std::clamp(color.x * shade, 0.0f, 1.0f);
            color.y = std::clamp(color.y * shade, 0.0f, 1.0f);
            color.z = std::clamp(color.z * shade, 0.0f, 1.0f);

            MeshVertex& vertex = vertices[index];
            vertex.position = {wx, h, wz};
            vertex.normal = normal;
            vertex.uv = {static_cast<float>(x) / (meshResolutionX - 1) * 12.0f,
                         static_cast<float>(z) / (meshResolutionZ - 1) * 12.0f};
            vertex.color = color;
        }
    }

    for (UINT z = 0; z + 1 < meshResolutionZ; ++z) {
        for (UINT x = 0; x + 1 < meshResolutionX; ++x) {
            const uint32_t a = static_cast<uint32_t>(z * meshResolutionX + x);
            const uint32_t b = a + 1;
            const uint32_t c = static_cast<uint32_t>((z + 1) * meshResolutionX + x);
            const uint32_t d = c + 1;
            indices.push_back(a);
            indices.push_back(c);
            indices.push_back(b);
            indices.push_back(b);
            indices.push_back(c);
            indices.push_back(d);
        }
    }

    CreateMesh(vertices, indices, terrain.mesh);
    terrain.dirty = false;
}

void EditorApp::Impl::ClearCityGrid(bool restoreTerrain) {
    if (restoreTerrain && cityGradeApplied &&
        cityGradeBaseHeights.size() == terrain.heights.size()) {
        terrain.heights = cityGradeBaseHeights;
        RebuildTerrainMesh();
    }
    cityGradeBaseHeights.clear();
    cityGradeApplied = false;
    for (GpuMesh& mesh : cityRoadMeshes) {
        if (mesh.indexCount > 0) {
            retiredTerrainMeshes.push_back(
                {std::move(mesh), terrainRenderSerial + kFrameCount});
        }
    }
    cityRoadMeshes.clear();
    cityRoadGrid = {};
    authoredRoadSegments.clear();
    roadDraft.clear();
    roadDraftActive = false;
    intersectionPlacementActive = false;
    RefreshFoliageRoadExclusions();
    cityBoundary.clear();
    cityBoundaryClosed = false;
    cityBoundaryDrawing = false;
    cityBoundaryDraggedNode = -1;
}

// ============================================================================
//  Procedural buildings
// ============================================================================
void EditorApp::Impl::ClearBuildings() {
    buildingGenerator.Clear();
    for (BuildingGpuEntry& entry : buildingMeshes) {
        for (int lod = 0; lod < 3; ++lod) {
            if (entry.lod[lod]) {
                retiredTerrainMeshes.push_back(
                    {std::move(*entry.lod[lod]),
                     terrainRenderSerial + kFrameCount});
                entry.lod[lod].reset();
            }
            if (entry.lodGlass[lod]) {
                retiredTerrainMeshes.push_back(
                    {std::move(*entry.lodGlass[lod]),
                     terrainRenderSerial + kFrameCount});
                entry.lodGlass[lod].reset();
            }
            entry.revision[lod] = 0xffffffffu;
        }
    }
    buildingMeshes.clear();
    buildingImpactHistory.clear();
}

bool EditorApp::Impl::UploadBuildingLod(uint32_t id, ag3d::LODLevel lod) {
    if (id >= buildingGenerator.BuildingCount() ||
        id >= buildingMeshes.size())
        return false;
    const ag3d::MeshData& source = buildingGenerator.GetMesh(id, lod);
    if (source.vertices.empty() || source.indices.empty())
        return false;

    static_assert(sizeof(ag3d::BuildingVertex) == sizeof(MeshVertex),
                  "BuildingVertex must match the editor vertex layout");

    auto uploadMesh = [&](const ag3d::MeshData& data)
        -> std::shared_ptr<GpuMesh> {
        if (data.vertices.empty() || data.indices.empty())
            return nullptr;
        std::vector<MeshVertex> vertices(data.vertices.size());
        std::memcpy(vertices.data(), data.vertices.data(),
                    sizeof(MeshVertex) * vertices.size());
        auto mesh = std::make_shared<GpuMesh>();
        if (!CreateMesh(vertices, data.indices, *mesh))
            return nullptr;
        mesh->hasUv = true;
        return mesh;
    };

    std::shared_ptr<GpuMesh> mesh = uploadMesh(source);
    if (!mesh)
        return false;

    BuildingGpuEntry& entry = buildingMeshes[id];
    const int index = static_cast<int>(lod);
    if (entry.lod[index]) {
        retiredTerrainMeshes.push_back(
            {std::move(*entry.lod[index]), terrainRenderSerial + kFrameCount});
    }
    entry.lod[index] = std::move(mesh);
    entry.revision[index] = source.version;

    std::shared_ptr<GpuMesh> glass =
        uploadMesh(buildingGenerator.GetGlassMesh(id, lod));
    if (entry.lodGlass[index]) {
        retiredTerrainMeshes.push_back(
            {std::move(*entry.lodGlass[index]),
             terrainRenderSerial + kFrameCount});
    }
    entry.lodGlass[index] = std::move(glass);
    return true;
}

void EditorApp::Impl::RebuildBuildingGpuMeshes() {
    const std::size_t count = buildingGenerator.BuildingCount();
    buildingMeshes.resize(count);
    buildingImpactHistory.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        for (int lod = 0; lod < 3; ++lod) {
            UploadBuildingLod(static_cast<uint32_t>(i),
                              static_cast<ag3d::LODLevel>(lod));
        }
    }
}

void EditorApp::Impl::RebuildDamagedBuildingMeshes() {
    for (uint32_t id : buildingGenerator.DamagedBuildings()) {
        if (id >= buildingMeshes.size())
            continue;
        for (int lod = 0; lod < 3; ++lod) {
            UploadBuildingLod(id, static_cast<ag3d::LODLevel>(lod));
        }
    }
}

void EditorApp::Impl::AppendBuildingImpact(uint32_t index,
                                           const float impact[5]) {
    if (index >= buildingImpactHistory.size())
        buildingImpactHistory.resize(index + 1);
    buildingImpactHistory[index].push_back(
        {impact[0], impact[1], impact[2], impact[3], impact[4]});
}

bool EditorApp::Impl::ApplyBuildingImpactAt(const XMFLOAT3& position,
                                            float radius, float impulse) {
    if (buildingGenerator.BuildingCount() == 0)
        return false;
    const float impact[3] = {position.x, position.y, position.z};
    const std::vector<ag3d::DebrisChunk> debris =
        buildingGenerator.ApplyImpactDamage(impact, radius, impulse);
    (void)debris;
    const std::vector<uint32_t>& damaged = buildingGenerator.DamagedBuildings();
    if (damaged.empty())
        return false;
    const float record[5] = {position.x, position.y, position.z, radius,
                             impulse};
    for (uint32_t id : damaged)
        AppendBuildingImpact(id, record);
    RebuildDamagedBuildingMeshes();
    SetStatus("Impact damaged " + std::to_string(damaged.size()) +
              " building(s).");
    return true;
}

void EditorApp::Impl::ApplyTimeOfDay() {
    // Sun path: 06:00 east horizon, 12:00 zenith, 18:00 west horizon,
    // midnight below the horizon (moonlight). Smooth in hour space.
    float hours = std::fmod(environmentTimeOfDay + 24.0f, 24.0f);
    const float phi = 3.14159265f * (hours - 6.0f) / 12.0f;  // 0@6h .. PI@18h
    const float elev = std::sin(phi);                        // +1 noon, -1 midnight
    const float az = std::cos(phi);
    XMFLOAT3 dir = {az * 0.82f, elev, -az * 0.35f - 0.25f};
    const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    environmentSunDirection = {dir.x / len, dir.y / len, dir.z / len};

    // Night factor drives window emissives and ambient.
    const float night = smoothstep(0.06f, -0.18f, elev);
    environmentNightFactor = night;

    // Sun/moon colour, ambient, fog and exposure per phase of day.
    const float golden = smoothstep(0.42f, 0.12f, elev) *
                         (1.0f - smoothstep(0.55f, 0.85f, elev));  // low sun
    if (night > 0.5f) {
        // Moonlight: dim cool directional light, deep blue ambience.
        environmentSunColor = {0.55f, 0.70f, 1.10f, 1.0f};
        environmentAmbient = {0.055f, 0.075f, 0.14f, 1.0f};
        environmentFogColor = {0.020f, 0.030f, 0.075f, 1.0f};
        environmentExposure = 1.05f;
        environmentFogDensity = 0.00010f;
    } else if (golden > 0.5f) {
        // Golden hour: low warm amber sun, peach horizon haze.
        environmentSunColor = {9.0f, 4.6f, 1.9f, 1.0f};
        environmentAmbient = {0.30f, 0.22f, 0.24f, 1.0f};
        environmentFogColor = {0.98f, 0.62f, 0.42f, 1.0f};
        environmentExposure = 1.28f;
        environmentFogDensity = 0.00035f;
    } else {
        // Day: warm daylight sun at ~4-5x intensity so sunlit surfaces pop,
        // brighter hemisphere sky fill (the shaders split it into sky blue
        // from +Y and warm ground bounce from -Y), and a proper daylight
        // exposure for the ACES filmic output curve in post-processing.
        const float dayK = std::clamp(elev, 0.0f, 1.0f);
        environmentSunColor = {4.6f + dayK * 0.4f, 4.30f + dayK * 0.3f,
                               3.85f + dayK * 0.2f, 1.0f};
        environmentAmbient = {0.34f + dayK * 0.22f, 0.40f + dayK * 0.24f,
                              0.56f + dayK * 0.28f, 1.0f};
        environmentFogColor = {0.68f + dayK * 0.08f, 0.72f + dayK * 0.06f,
                               0.82f + dayK * 0.05f, 1.0f};
        environmentExposure = 1.18f + dayK * 0.10f;
        environmentFogDensity = 0.00016f;
    }
}

bool EditorApp::Impl::GenerateBuildings() {
    ClearBuildings();

    std::uint32_t seed = buildingCityParams.seed;
    if (!cityRoadGrid.lots.empty()) {
        // Spawn strictly inside the road-network CityLots (all of them), facing
        // the nearest street with a clean sidewalk setback. This is the normal
        // path; the default grid is only used when no road spline exists.
        const std::size_t lotCount = std::min<std::size_t>(
            cityRoadGrid.lots.size(), 256);
        for (std::size_t i = 0; i < lotCount; ++i) {
            const ag3d::pcg::CityLot& lot = cityRoadGrid.lots[i];

            // Street-facing direction (unit). Fall back to -Z if degenerate.
            float fx = lot.frontDirection.x;
            float fz = lot.frontDirection.z;
            const float fLen = std::sqrt(fx * fx + fz * fz);
            if (fLen > 1.0e-4f) {
                fx /= fLen;
                fz /= fLen;
            } else {
                fx = 0.0f;
                fz = -1.0f;
            }
            // Width axis runs along the street frontage.
            const float wx = -fz;
            const float wz = fx;

            // Boundary centroid, then orientated extents so rotated road grids
            // still place buildings inside their lot polygon.
            float cx = 0.0f;
            float cz = 0.0f;
            for (const ag3d::pcg::CityPoint& point : lot.boundary) {
                cx += point.x;
                cz += point.z;
            }
            if (!lot.boundary.empty()) {
                const float inv = 1.0f /
                    static_cast<float>(lot.boundary.size());
                cx *= inv;
                cz *= inv;
            }
            float minW = std::numeric_limits<float>::max();
            float maxW = std::numeric_limits<float>::lowest();
            float minD = std::numeric_limits<float>::max();
            float maxD = std::numeric_limits<float>::lowest();
            for (const ag3d::pcg::CityPoint& point : lot.boundary) {
                const float dx = point.x - cx;
                const float dz = point.z - cz;
                const float pw = dx * wx + dz * wz;
                const float pd = dx * fx + dz * fz;
                minW = std::min(minW, pw);
                maxW = std::max(maxW, pw);
                minD = std::min(minD, pd);
                maxD = std::max(maxD, pd);
            }
            float extentW = maxW - minW;
            float extentD = maxD - minD;
            if (!(extentW > 1.0f))
                extentW = lot.boundsMaximum.x - lot.boundsMinimum.x;
            if (!(extentD > 1.0f))
                extentD = lot.boundsMaximum.z - lot.boundsMinimum.z;

            // Sidewalk setback: a little variety, always inside the lot bounds.
            const float setback = 0.74f +
                static_cast<float>((i * 37u) % 5u) * 0.012f;
            const float width = std::max(6.0f, extentW * setback);
            const float depth = std::max(6.0f, extentD * setback);

            // Building-local -Z faces the street; local +X runs along the
            // frontage. With the editor's left-handed yaw convention:
            const float yaw = std::atan2(-fx, -fz);

            // Centre of the oriented footprint rectangle inside the lot.
            const float midW = (minW + maxW) * 0.5f;
            const float midD = (minD + maxD) * 0.5f;
            const float px = cx + wx * midW + fx * midD;
            const float pz = cz + wz * midW + fz * midD;

            // Sample terrain at ALL FOUR footprint corners and sink the
            // building to the lowest one; the generator's foundation skirt
            // then reaches minGroundY - 2 m, so no corner can float on a hill.
            const float cy = std::cos(yaw);
            const float sy = std::sin(yaw);
            const float hw = width * 0.5f;
            const float hd = depth * 0.5f;
            float groundY = std::numeric_limits<float>::max();
            const float lx[2] = {-hw, hw};
            const float lz[2] = {-hd, hd};
            for (float a : lx) {
                for (float c : lz) {
                    const float cornerX = px + a * cy + c * sy;
                    const float cornerZ = pz - a * sy + c * cy;
                    groundY = std::min(groundY,
                                       SampleTerrainHeight(cornerX, cornerZ));
                }
            }
            if (groundY == std::numeric_limits<float>::max())
                groundY = SampleTerrainHeight(px, pz);

            ag3d::BuildingParams params;
            params.seed = seed + static_cast<uint32_t>(i) * 7919u;
            params.position[0] = px;
            params.position[1] = groundY;
            params.position[2] = pz;
            params.yawRadians = yaw;
            params.footprintWidth = width;
            params.footprintDepth = depth;
            params.litFraction = buildingLitFractionUI;

            int floors = 0;
            const uint32_t hsh =
                (seed * 2654435761u) ^ (static_cast<uint32_t>(i) * 2246822519u);
            switch (lot.district) {
                case ag3d::pcg::CityDistrictType::DowntownHighRise: {
                    // Dense multi-block skyscraper clustering: the five Miami
                    // downtown archetypes mixed with the legacy glass tower.
                    // Hero towers 24..53 floors, limestone filler 18..30.
                    static const ag3d::DistrictStyle kDowntown[8] = {
                        ag3d::DistrictStyle::ModernBalconyHighRise,
                        ag3d::DistrictStyle::DowntownDiagonalSlopedGlass,
                        ag3d::DistrictStyle::DowntownWhiteRibbedPodium,
                        ag3d::DistrictStyle::DowntownCantileveredCrown,
                        ag3d::DistrictStyle::DowntownCurvedSail,
                        ag3d::DistrictStyle::DowntownLimestoneBlock,
                        ag3d::DistrictStyle::ModernGlassTower,
                        ag3d::DistrictStyle::MiamiArtDeco};
                    params.style = kDowntown[hsh % 8u];
                    floors = params.style ==
                                     ag3d::DistrictStyle::DowntownLimestoneBlock
                                 ? 18 + static_cast<int>(hsh % 13u)
                                 : 24 + static_cast<int>(hsh % 30u);
                    break;
                }
                case ag3d::pcg::CityDistrictType::Industrial:
                    params.style = (hsh & 1u)
                                       ? ag3d::DistrictStyle::WaterfrontWarehouse
                                       : ag3d::DistrictStyle::Brutalist;
                    floors = 2 + static_cast<int>(hsh % 3u);
                    break;
                case ag3d::pcg::CityDistrictType::Suburban:
                    params.style = (hsh & 1u)
                                       ? ag3d::DistrictStyle::BrickWalkUp
                                       : ag3d::DistrictStyle::ArtNouveau;
                    floors = 2 + static_cast<int>(hsh % 5u);
                    break;
                case ag3d::pcg::CityDistrictType::MidtownShops:
                default: {
                    static const ag3d::DistrictStyle kMidtown[4] = {
                        ag3d::DistrictStyle::MidtownShopBlock,
                        ag3d::DistrictStyle::SteppedCivicCenter,
                        ag3d::DistrictStyle::BrickWalkUp,
                        ag3d::DistrictStyle::ArtNouveau};
                    params.style = kMidtown[hsh % 4u];
                    floors = 3 + static_cast<int>(hsh % 7u);
                    break;
                }
            }
            params.floors = floors;
            buildingGenerator.AddBuilding(params);
        }
    } else {
        buildingCityParams.litFraction = buildingLitFractionUI;
        buildingGenerator.GenerateCity(buildingCityParams);
    }

    if (buildingGenerator.BuildingCount() == 0) {
        SetStatus("No building lots found. Generate the city grid first.");
        return false;
    }
    RebuildBuildingGpuMeshes();
    SetStatus("Generated " +
              std::to_string(buildingGenerator.BuildingCount()) +
              " building(s).");
    return true;
}

bool EditorApp::Impl::GenerateCityGrid(bool gradeTerrain) {
    if (!terrain.exists || !cityBoundaryClosed || cityBoundary.size() < 3) {
        SetStatus("Draw and close a city boundary before generating roads.");
        return false;
    }

    ag3d::pcg::CityRoadGrid generated;
    std::string generationError;
    ag3d::pcg::CityRoadGridSettings genSettings = cityGridSettings;
    // Downtown gets a seawall promenade ring along the coast boundary.
    genSettings.waterfrontPromenade =
        static_cast<ag3d::pcg::CityDistrictType>(cityDistrictType) ==
        ag3d::pcg::CityDistrictType::DowntownHighRise;
    if (!ag3d::pcg::CityRoadGridGenerator::Generate(
            cityBoundary, genSettings,
            static_cast<ag3d::pcg::CityDistrictType>(cityDistrictType),
            generated, generationError)) {
        SetStatus("City grid generation failed: " + generationError);
        return false;
    }
    if (!authoredRoadSegments.empty()) {
        generated.roads.insert(generated.roads.end(),
                               authoredRoadSegments.begin(),
                               authoredRoadSegments.end());
        generated.boundaryTriangles.clear();
        if (!ag3d::pcg::CityRoadGridGenerator::RebuildNetworkMetadata(
                generated)) {
            SetStatus("City network contains invalid manually authored roads.");
            return false;
        }
    }

    std::vector<float> gradeBase;
    if (gradeTerrain) {
        if (cityGradeApplied &&
            cityGradeBaseHeights.size() == terrain.heights.size()) {
            gradeBase = cityGradeBaseHeights;
        } else {
            gradeBase = terrain.heights;
        }
        std::vector<float> gradedHeights = gradeBase;
        if (!ag3d::pcg::CityRoadGridGenerator::GradeTerrain(
                terrain.size, terrain.depth, terrain.resolution,
                gradedHeights, generated, cityGridSettings.shoulderWidth)) {
            SetStatus("City grid terrain grading failed.");
            return false;
        }
        terrain.heights = std::move(gradedHeights);
        cityGradeBaseHeights = std::move(gradeBase);
        cityGradeApplied = true;
        RebuildTerrainMesh();
    } else {
        cityGradeApplied = false;
        cityGradeBaseHeights.clear();
    }

    cityRoadGrid = std::move(generated);
    if (!RebuildCityRoadMeshes()) {
        cityRoadGrid = {};
        RefreshFoliageRoadExclusions();
        cityRoadMeshes.clear();
        if (gradeTerrain && cityGradeBaseHeights.size() == terrain.heights.size()) {
            terrain.heights = cityGradeBaseHeights;
            RebuildTerrainMesh();
        }
        cityGradeBaseHeights.clear();
        cityGradeApplied = false;
        SetStatus("City road mesh creation failed; the district was not generated.");
        return false;
    }
    if (!RefreshFoliageRoadExclusions()) {
        SetStatus("City grid generated, but foliage road-clearance data is invalid.");
        return false;
    }
    SetStatus("City grid generated: " +
              std::to_string(cityRoadGrid.roads.size()) + " roads, " +
              std::to_string(cityRoadGrid.lots.size()) + " buildable lots.");
    return true;
}

void EditorApp::Impl::CommitRoadDraft() {
    if (roadDraft.size() < 2) {
        SetStatus("Add at least two terrain points before finishing a road.");
        return;
    }

    const auto type = static_cast<ag3d::pcg::CityRoadType>(
        std::clamp(manualRoadType, 0, 4));
    const float width = std::clamp(manualRoadWidth, 2.0f, 30.0f);
    float totalLength = 0.0f;
    for (std::size_t i = 0; i + 1 < roadDraft.size(); ++i) {
        const float dx = roadDraft[i + 1].x - roadDraft[i].x;
        const float dz = roadDraft[i + 1].z - roadDraft[i].z;
        totalLength += std::sqrt(dx * dx + dz * dz);
    }
    if (totalLength <= 1.0f) {
        SetStatus("Road points are too close together to form a segment.");
        return;
    }
    std::vector<ag3d::pcg::CityRoadSegment> added;
    added.reserve(roadDraft.size() - 1);
    float traversed = 0.0f;
    for (std::size_t i = 0; i + 1 < roadDraft.size(); ++i) {
        const auto& start = roadDraft[i];
        const auto& end = roadDraft[i + 1];
        const float dx = end.x - start.x;
        const float dz = end.z - start.z;
        const float segmentLength = std::sqrt(dx * dx + dz * dz);
        const float segmentStartDistance = traversed;
        traversed += segmentLength;
        if (segmentLength < 1.0f)
            continue;
        added.push_back({
            start, end, width, type,
            std::lerp(manualRoadStartOffset, manualRoadEndOffset,
                      segmentStartDistance / totalLength),
            std::lerp(manualRoadStartOffset, manualRoadEndOffset,
                      traversed / totalLength)});
    }
    if (added.empty()) {
        SetStatus("Road points are too close together to form a segment.");
        return;
    }

    roadDraftActive = false;
    roadDraft.clear();
    authoredRoadSegments.insert(authoredRoadSegments.end(),
                                added.begin(), added.end());
    cityRoadGrid.roads.insert(cityRoadGrid.roads.end(),
                              added.begin(), added.end());
    cityRoadGrid.boundaryTriangles.clear();
    if (!ag3d::pcg::CityRoadGridGenerator::RebuildNetworkMetadata(
            cityRoadGrid)) {
        cityRoadGrid.roads.resize(cityRoadGrid.roads.size() - added.size());
        authoredRoadSegments.resize(
            authoredRoadSegments.size() - added.size());
        ag3d::pcg::CityRoadGridGenerator::RebuildNetworkMetadata(cityRoadGrid);
        SetStatus("Road creation failed: road data is invalid.");
        return;
    }
    if (!RebuildCityRoadMeshes()) {
        cityRoadGrid.roads.resize(cityRoadGrid.roads.size() - added.size());
        authoredRoadSegments.resize(
            authoredRoadSegments.size() - added.size());
        ag3d::pcg::CityRoadGridGenerator::RebuildNetworkMetadata(cityRoadGrid);
        RebuildCityRoadMeshes();
        SetStatus("Road mesh creation failed; the new road was discarded.");
        return;
    }
    if (!RefreshFoliageRoadExclusions()) {
        SetStatus("Road created, but foliage clearance data could not be updated.");
        return;
    }
    SetStatus("Manual road added. Crossings with roads at the same elevation form intersections.");
}

void EditorApp::Impl::PlaceManualIntersection(const XMFLOAT3& hit) {
    const float angle = cityGridSettings.angleRadians;
    ag3d::pcg::CityPoint center{hit.x, hit.z};
    ag3d::pcg::CityPoint axisU{std::cos(angle), std::sin(angle)};
    float nearestDistanceSquared = 100.0f;
    for (const ag3d::pcg::CityRoadSegment& road : cityRoadGrid.roads) {
        const float dx = road.end.x - road.start.x;
        const float dz = road.end.z - road.start.z;
        const float lengthSquared = dx * dx + dz * dz;
        if (lengthSquared <= 1.0f)
            continue;
        const float t = std::clamp(
            ((hit.x - road.start.x) * dx + (hit.z - road.start.z) * dz) /
                lengthSquared,
            0.0f, 1.0f);
        const float x = road.start.x + dx * t;
        const float z = road.start.z + dz * t;
        const float offsetX = hit.x - x;
        const float offsetZ = hit.z - z;
        const float distanceSquared = offsetX * offsetX + offsetZ * offsetZ;
        if (distanceSquared < nearestDistanceSquared) {
            nearestDistanceSquared = distanceSquared;
            center = {x, z};
            const float length = std::sqrt(lengthSquared);
            axisU = {dx / length, dz / length};
        }
    }
    const ag3d::pcg::CityPoint axisV{-axisU.z, axisU.x};
    const float halfLength = std::max(20.0f, manualRoadWidth * 2.0f);
    const auto point = [&](ag3d::pcg::CityPoint axis, float distance) {
        return ag3d::pcg::CityPoint{
            center.x + axis.x * distance, center.z + axis.z * distance};
    };
    const auto type = static_cast<ag3d::pcg::CityRoadType>(
        std::clamp(manualRoadType, 0, 4));
    const float width = std::clamp(manualRoadWidth, 2.0f, 30.0f);
    const float elevation = type == ag3d::pcg::CityRoadType::Ramp
        ? (manualRoadStartOffset + manualRoadEndOffset) * 0.5f
        : 0.0f;
    const std::array<ag3d::pcg::CityRoadSegment, 2> added{{
        {point(axisU, -halfLength), point(axisU, halfLength), width, type,
         elevation, elevation},
        {point(axisV, -halfLength), point(axisV, halfLength), width, type,
         elevation, elevation}}};
    authoredRoadSegments.insert(authoredRoadSegments.end(),
                                added.begin(), added.end());
    cityRoadGrid.roads.insert(cityRoadGrid.roads.end(),
                              added.begin(), added.end());
    cityRoadGrid.boundaryTriangles.clear();
    if (!ag3d::pcg::CityRoadGridGenerator::RebuildNetworkMetadata(
            cityRoadGrid) ||
        !RebuildCityRoadMeshes() ||
        !RefreshFoliageRoadExclusions()) {
        cityRoadGrid.roads.resize(cityRoadGrid.roads.size() - added.size());
        authoredRoadSegments.resize(
            authoredRoadSegments.size() - added.size());
        ag3d::pcg::CityRoadGridGenerator::RebuildNetworkMetadata(cityRoadGrid);
        RebuildCityRoadMeshes();
        RefreshFoliageRoadExclusions();
        SetStatus("Intersection placement failed; the new roads were discarded.");
        return;
    }
    SetStatus("Four-way intersection added at the selected terrain point.");
}

bool EditorApp::Impl::RefreshFoliageRoadExclusions() {
    using ag3d::world::foliage::FoliageExclusionSegment;
    std::vector<FoliageExclusionSegment> exclusions;
    exclusions.reserve(cityRoadGrid.roads.size() +
                       cityRoadGrid.intersections.size());
    for (const ag3d::pcg::CityRoadSegment& road : cityRoadGrid.roads) {
        exclusions.push_back({
            road.start.x, road.start.z, road.end.x, road.end.z,
            road.width * 0.5f + cityGridSettings.sidewalkWidth + 2.5f});
    }
    for (const ag3d::pcg::CityRoadIntersection& intersection :
         cityRoadGrid.intersections) {
        const float radius =
            std::max(intersection.axisUWidth, intersection.axisVWidth) * 0.5f +
            cityGridSettings.sidewalkWidth + 2.5f;
        exclusions.push_back({intersection.position.x, intersection.position.z,
                              intersection.position.x, intersection.position.z,
                              radius});
    }
    return foliageSystem.SetRoadExclusions(std::move(exclusions));
}

bool EditorApp::Impl::RebuildCityRoadMeshes() {
    for (GpuMesh& mesh : cityRoadMeshes) {
        if (mesh.indexCount > 0) {
            retiredTerrainMeshes.push_back(
                {std::move(mesh), terrainRenderSerial + kFrameCount});
        }
    }
    cityRoadMeshes.clear();
    if (cityRoadGrid.roads.empty() || !terrain.exists)
        return true;

    const auto& cells = terrain.partition.Cells();
    const bool partitioned = terrain.partitioned && !cells.empty();
    const std::size_t cellCount = partitioned ? cells.size() : 1;
    cityRoadMeshes.resize(cellCount);

    struct RoadPoint3 {
        ag3d::pcg::CityPoint horizontal;
        float y = 0.0f;
        float laneOffset = 0.0f;
        float roadWidth = 0.0f;
    };
    struct RoadCellBounds {
        float minX;
        float maxX;
        float minZ;
        float maxZ;
    };
    struct RoadIntersectionCut {
        float distance = 0.0f;
        std::size_t intersectionIndex = 0;
    };
    const auto clipSegment = [](ag3d::pcg::CityPoint start,
                                ag3d::pcg::CityPoint end,
                                const RoadCellBounds& bounds,
                                float& first, float& last) {
        const float deltaX = end.x - start.x;
        const float deltaZ = end.z - start.z;
        const float p[] = {-deltaX, deltaX, -deltaZ, deltaZ};
        const float q[] = {start.x - bounds.minX, bounds.maxX - start.x,
                           start.z - bounds.minZ, bounds.maxZ - start.z};
        first = 0.0f;
        last = 1.0f;
        for (int i = 0; i < 4; ++i) {
            if (std::fabs(p[i]) <= 1.0e-6f) {
                if (q[i] < 0.0f)
                    return false;
                continue;
            }
            const float ratio = q[i] / p[i];
            if (p[i] < 0.0f)
                first = std::max(first, ratio);
            else
                last = std::min(last, ratio);
            if (first > last)
                return false;
        }
        return last >= 0.0f && first <= 1.0f;
    };

    std::vector<std::vector<RoadIntersectionCut>> roadIntersectionCuts(
        cityRoadGrid.roads.size());
    for (std::size_t roadIndex = 0;
         roadIndex < cityRoadGrid.roads.size(); ++roadIndex) {
        const auto& road = cityRoadGrid.roads[roadIndex];
        if (std::fabs(road.startHeightOffset) > 0.05f ||
            std::fabs(road.endHeightOffset) > 0.05f)
            continue;
        const ag3d::pcg::CityPoint delta{
            road.end.x - road.start.x, road.end.z - road.start.z};
        const float length = std::sqrt(delta.x * delta.x + delta.z * delta.z);
        if (length <= 1.0e-3f)
            continue;
        const ag3d::pcg::CityPoint direction{
            delta.x / length, delta.z / length};
        for (std::size_t intersectionIndex = 0;
             intersectionIndex < cityRoadGrid.intersections.size();
             ++intersectionIndex) {
            const auto& intersection =
                cityRoadGrid.intersections[intersectionIndex];
            const ag3d::pcg::CityPoint relative{
                intersection.position.x - road.start.x,
                intersection.position.z - road.start.z};
            const float distance =
                relative.x * direction.x + relative.z * direction.z;
            const float lateral = std::fabs(
                direction.x * relative.z - direction.z * relative.x);
            if (distance > 0.1f && distance < length - 0.1f &&
                lateral < 0.15f)
                roadIntersectionCuts[roadIndex].push_back(
                    {distance, intersectionIndex});
        }
        std::sort(roadIntersectionCuts[roadIndex].begin(),
                  roadIntersectionCuts[roadIndex].end(),
                  [](const RoadIntersectionCut& a,
                     const RoadIntersectionCut& b) {
                      return a.distance < b.distance;
                  });
    }

    for (std::size_t cellIndex = 0; cellIndex < cellCount; ++cellIndex) {
        RoadCellBounds bounds{};
        if (partitioned) {
            const auto& cell = cells[cellIndex];
            bounds = {cell.minimum.x, cell.maximum.x,
                      cell.minimum.z, cell.maximum.z};
        } else {
            bounds = {-terrain.size * 0.5f, terrain.size * 0.5f,
                      -terrain.depth * 0.5f, terrain.depth * 0.5f};
        }

        std::vector<MeshVertex> vertices;
        std::vector<std::uint32_t> indices;
        // Lightweight street-prop boxes emitted into the same per-cell road
        // mesh. Both windings are pushed so a future PSO cull flip cannot hide
        // them; PCG caps the prop count.
        const auto pushPropVert = [&](XMFLOAT3 p, XMFLOAT3 n, float material) {
            vertices.push_back({p, n, {0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, material}});
        };
        const auto emitPropBox = [&](float cx, float cy, float cz,
                                     float hx, float hy, float hz,
                                     float yaw, float material) {
            const float cs = std::cos(yaw), sn = std::sin(yaw);
            const auto rot = [&](float x, float y, float z) {
                return XMFLOAT3{cx + x * cs + z * sn, cy + y, cz - x * sn + z * cs};
            };
            const auto rotN = [&](float x, float y, float z) {
                return XMFLOAT3{x * cs + z * sn, y, -x * sn + z * cs};
            };
            const XMFLOAT3 local[8] = {
                {-hx,-hy,-hz},{ hx,-hy,-hz},{ hx, hy,-hz},{-hx, hy,-hz},
                {-hx,-hy, hz},{ hx,-hy, hz},{ hx, hy, hz},{-hx, hy, hz}};
            const int faces[6][4] = {{4,5,6,7},{1,0,3,2},{5,1,2,6},{0,4,7,3},{7,6,2,3},{0,1,5,4}};
            const XMFLOAT3 nrm[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            for (int f = 0; f < 6; ++f) {
                const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
                for (int k = 0; k < 4; ++k) {
                    const XMFLOAT3& c = local[faces[f][k]];
                    pushPropVert(rot(c.x, c.y, c.z), rotN(nrm[f].x, nrm[f].y, nrm[f].z), material);
                }
                indices.push_back(base+0); indices.push_back(base+1); indices.push_back(base+2);
                indices.push_back(base+0); indices.push_back(base+2); indices.push_back(base+3);
                indices.push_back(base+0); indices.push_back(base+2); indices.push_back(base+1);
                indices.push_back(base+0); indices.push_back(base+3); indices.push_back(base+2);
            }
        };
        const auto appendPolygon = [&](std::vector<RoadPoint3> polygon,
                                       float material, XMFLOAT3 normal) {
            const auto clipSide = [&](bool clipX, float edge, bool keepGreater) {
                if (polygon.empty())
                    return;
                std::vector<RoadPoint3> clipped;
                RoadPoint3 previous = polygon.back();
                const auto coordinate = [clipX](const RoadPoint3& point) {
                    return clipX ? point.horizontal.x : point.horizontal.z;
                };
                const auto inside = [&](const RoadPoint3& point) {
                    return keepGreater ? coordinate(point) >= edge - 1.0e-4f
                                       : coordinate(point) <= edge + 1.0e-4f;
                };
                bool previousInside = inside(previous);
                for (const RoadPoint3& current : polygon) {
                    const bool currentInside = inside(current);
                    if (currentInside != previousInside) {
                        const float denominator =
                            coordinate(current) - coordinate(previous);
                        const float t = std::fabs(denominator) > 1.0e-6f
                            ? (edge - coordinate(previous)) / denominator
                            : 0.0f;
                        clipped.push_back({
                            {std::lerp(previous.horizontal.x,
                                       current.horizontal.x, t),
                             std::lerp(previous.horizontal.z,
                                       current.horizontal.z, t)},
                            std::lerp(previous.y, current.y, t),
                            std::lerp(previous.laneOffset,
                                      current.laneOffset, t),
                            std::lerp(previous.roadWidth,
                                      current.roadWidth, t)});
                    }
                    if (currentInside)
                        clipped.push_back(current);
                    previous = current;
                    previousInside = currentInside;
                }
                polygon = std::move(clipped);
            };
            clipSide(true, bounds.minX, true);
            clipSide(true, bounds.maxX, false);
            clipSide(false, bounds.minZ, true);
            clipSide(false, bounds.maxZ, false);
            if (polygon.size() < 3)
                return;
            const auto writePolygon = [&](const std::vector<RoadPoint3>& piece) {
                if (piece.size() < 3)
                    return;
                const std::uint32_t firstVertex =
                    static_cast<std::uint32_t>(vertices.size());
                for (const RoadPoint3& point : piece) {
                    const float minimumOffset =
                        material == 4.0f ? 0.32f
                        : material == 5.0f ? 0.0f
                        : material == 0.0f ? 0.25f
                                           : 0.28f;
                    const float outputY = material == 8.0f
                        ? point.y
                        : std::max(
                              point.y,
                              SampleTerrainHeight(point.horizontal.x,
                                                  point.horizontal.z) +
                                  minimumOffset);
                    vertices.push_back({
                        {point.horizontal.x, outputY, point.horizontal.z},
                        normal,
                        {point.horizontal.x * 0.12f,
                         point.horizontal.z * 0.12f},
                        {point.laneOffset, point.roadWidth, 1.0f, material}});
                }
                for (std::uint32_t i = 1;
                     i + 1 < static_cast<std::uint32_t>(piece.size()); ++i) {
                    indices.push_back(firstVertex);
                    indices.push_back(firstVertex + i);
                    indices.push_back(firstVertex + i + 1);
                }
            };

            if (cityRoadGrid.boundaryTriangles.empty() || material == 8.0f) {
                writePolygon(polygon);
                return;
            }
            float polygonMinX = std::numeric_limits<float>::max();
            float polygonMaxX = std::numeric_limits<float>::lowest();
            float polygonMinZ = std::numeric_limits<float>::max();
            float polygonMaxZ = std::numeric_limits<float>::lowest();
            for (const RoadPoint3& point : polygon) {
                polygonMinX = std::min(polygonMinX, point.horizontal.x);
                polygonMaxX = std::max(polygonMaxX, point.horizontal.x);
                polygonMinZ = std::min(polygonMinZ, point.horizontal.z);
                polygonMaxZ = std::max(polygonMaxZ, point.horizontal.z);
            }
            for (const auto& triangle : cityRoadGrid.boundaryTriangles) {
                float triangleMinX = triangle[0].x;
                float triangleMaxX = triangle[0].x;
                float triangleMinZ = triangle[0].z;
                float triangleMaxZ = triangle[0].z;
                for (std::size_t i = 1; i < triangle.size(); ++i) {
                    triangleMinX = std::min(triangleMinX, triangle[i].x);
                    triangleMaxX = std::max(triangleMaxX, triangle[i].x);
                    triangleMinZ = std::min(triangleMinZ, triangle[i].z);
                    triangleMaxZ = std::max(triangleMaxZ, triangle[i].z);
                }
                if (triangleMaxX < polygonMinX ||
                    triangleMinX > polygonMaxX ||
                    triangleMaxZ < polygonMinZ ||
                    triangleMinZ > polygonMaxZ)
                    continue;

                std::vector<RoadPoint3> clipped = polygon;
                for (std::size_t edge = 0;
                     edge < triangle.size() && !clipped.empty(); ++edge) {
                    const ag3d::pcg::CityPoint a = triangle[edge];
                    const ag3d::pcg::CityPoint b =
                        triangle[(edge + 1) % triangle.size()];
                    const ag3d::pcg::CityPoint direction{
                        b.x - a.x, b.z - a.z};
                    const auto signedDistance = [&](const RoadPoint3& point) {
                        const ag3d::pcg::CityPoint relative{
                            point.horizontal.x - a.x,
                            point.horizontal.z - a.z};
                        return direction.x * relative.z -
                               direction.z * relative.x;
                    };
                    std::vector<RoadPoint3> next;
                    RoadPoint3 previous = clipped.back();
                    float previousDistance = signedDistance(previous);
                    bool previousInside = previousDistance >= -1.0e-4f;
                    for (const RoadPoint3& current : clipped) {
                        const float currentDistance =
                            signedDistance(current);
                        const bool currentInside =
                            currentDistance >= -1.0e-4f;
                        if (currentInside != previousInside) {
                            const float denominator =
                                previousDistance - currentDistance;
                            const float t =
                                std::fabs(denominator) > 1.0e-6f
                                    ? previousDistance / denominator
                                    : 0.0f;
                            next.push_back({
                                {std::lerp(previous.horizontal.x,
                                           current.horizontal.x, t),
                                 std::lerp(previous.horizontal.z,
                                           current.horizontal.z, t)},
                                std::lerp(previous.y, current.y, t),
                                std::lerp(previous.laneOffset,
                                          current.laneOffset, t),
                                std::lerp(previous.roadWidth,
                                          current.roadWidth, t)});
                        }
                        if (currentInside)
                            next.push_back(current);
                        previous = current;
                        previousDistance = currentDistance;
                        previousInside = currentInside;
                    }
                    clipped = std::move(next);
                }
                writePolygon(clipped);
            }
        };
        const auto appendQuad = [&](RoadPoint3 a, RoadPoint3 b,
                                    RoadPoint3 c, RoadPoint3 d,
                                    float material, XMFLOAT3 normal) {
            appendPolygon({a, b, c, d}, material, normal);
        };
        const auto sampleRoadY = [&](ag3d::pcg::CityPoint point,
                                     float elevation) {
            return SampleTerrainHeight(point.x, point.z) + elevation;
        };
        const auto appendStrip = [&](ag3d::pcg::CityPoint start,
                                     ag3d::pcg::CityPoint end,
                                     float halfWidth, float lateralOffset,
                                     float startY, float endY,
                                     float material) {
            const float dx = end.x - start.x;
            const float dz = end.z - start.z;
            const float length = std::sqrt(dx * dx + dz * dz);
            if (length <= 1.0e-3f)
                return;
            const ag3d::pcg::CityPoint direction{dx / length, dz / length};
            const ag3d::pcg::CityPoint side{-direction.z, direction.x};
            const ag3d::pcg::CityPoint offset{
                side.x * lateralOffset, side.z * lateralOffset};
            const ag3d::pcg::CityPoint halfSide{
                side.x * halfWidth, side.z * halfWidth};
            const auto makePoint = [&](ag3d::pcg::CityPoint center,
                                       ag3d::pcg::CityPoint across,
                                       float y, float laneOffset) {
                return RoadPoint3{
                    {center.x + across.x, center.z + across.z}, y,
                    laneOffset, halfWidth * 2.0f};
            };
            appendQuad(makePoint(start, {offset.x - halfSide.x,
                                         offset.z - halfSide.z}, startY,
                                 lateralOffset - halfWidth),
                       makePoint(start, {offset.x + halfSide.x,
                                         offset.z + halfSide.z}, startY,
                                 lateralOffset + halfWidth),
                       makePoint(end, {offset.x - halfSide.x,
                                       offset.z - halfSide.z}, endY,
                                 lateralOffset - halfWidth),
                       makePoint(end, {offset.x + halfSide.x,
                                       offset.z + halfSide.z}, endY,
                                 lateralOffset + halfWidth),
                       material, {0.0f, 1.0f, 0.0f});
        };
        const auto appendRectangle = [&](ag3d::pcg::CityPoint center,
                                         ag3d::pcg::CityPoint axis,
                                         float halfLength, float halfWidth,
                                         float y, float material) {
            const float length = std::sqrt(axis.x * axis.x + axis.z * axis.z);
            if (length <= 1.0e-4f)
                return;
            axis.x /= length;
            axis.z /= length;
            const ag3d::pcg::CityPoint across{-axis.z, axis.x};
            const auto point = [&](float along, float lateral) {
                return RoadPoint3{{
                    center.x + axis.x * along + across.x * lateral,
                    center.z + axis.z * along + across.z * lateral}, y};
            };
            appendQuad(point(-halfLength, -halfWidth),
                       point(-halfLength, halfWidth),
                       point(halfLength, -halfWidth),
                       point(halfLength, halfWidth), material,
                       {0.0f, 1.0f, 0.0f});
        };

        for (std::size_t roadIndex = 0;
             roadIndex < cityRoadGrid.roads.size(); ++roadIndex) {
            const ag3d::pcg::CityRoadSegment& road =
                cityRoadGrid.roads[roadIndex];
            const ag3d::pcg::CityPoint delta{
                road.end.x - road.start.x, road.end.z - road.start.z};
            const float fullLength =
                std::sqrt(delta.x * delta.x + delta.z * delta.z);
            if (fullLength <= 1.0e-3f)
                continue;
            const float expansion =
                road.width * 0.5f + cityGridSettings.sidewalkWidth + 1.0f;
            const RoadCellBounds expanded{
                bounds.minX - expansion, bounds.maxX + expansion,
                bounds.minZ - expansion, bounds.maxZ + expansion};
            float first = 0.0f;
            float last = 1.0f;
            if (!clipSegment(road.start, road.end, expanded, first, last))
                continue;
            const ag3d::pcg::CityPoint start{
                road.start.x + delta.x * first,
                road.start.z + delta.z * first};
            const ag3d::pcg::CityPoint end{
                road.start.x + delta.x * last,
                road.start.z + delta.z * last};
            const float visibleStart = first * fullLength;
            const float visibleEnd = last * fullLength;
            const auto roadPointAt = [&](float distance) {
                return ag3d::pcg::CityPoint{
                    road.start.x + delta.x * (distance / fullLength),
                    road.start.z + delta.z * (distance / fullLength)};
            };
            const auto roadElevationAt = [&](float distance) {
                return std::lerp(road.startHeightOffset,
                                 road.endHeightOffset,
                                 std::clamp(distance / fullLength, 0.0f, 1.0f));
            };
            const auto forEachRoadSpan = [&](float trimRadius,
                                             const auto& drawSpan) {
                float cursor = visibleStart;
                for (const RoadIntersectionCut& cut :
                     roadIntersectionCuts[roadIndex]) {
                    const float cutStart = cut.distance - trimRadius;
                    const float cutEnd = cut.distance + trimRadius;
                    if (cutEnd <= cursor || cutStart >= visibleEnd)
                        continue;
                    drawSpan(cursor, std::clamp(cutStart, cursor, visibleEnd));
                    cursor = std::max(cursor, cutEnd);
                    if (cursor >= visibleEnd)
                        break;
                }
                drawSpan(std::min(cursor, visibleEnd), visibleEnd);
            };
            const auto appendRoadSpan = [&](float spanStart, float spanEnd) {
                if (spanEnd - spanStart <= 0.05f)
                    return;
                const ag3d::pcg::CityPoint a = roadPointAt(spanStart);
                const ag3d::pcg::CityPoint b = roadPointAt(spanEnd);
                const float elevationA = roadElevationAt(spanStart);
                const float elevationB = roadElevationAt(spanEnd);
                appendStrip(a, b, road.width * 0.5f, 0.0f,
                            SampleTerrainHeight(a.x, a.z) + elevationA + 0.06f,
                            SampleTerrainHeight(b.x, b.z) + elevationB + 0.06f,
                            0.0f);
                const ag3d::pcg::CityPoint roadDirection{
                    delta.x / fullLength, delta.z / fullLength};
                const ag3d::pcg::CityPoint roadSide{
                    -roadDirection.z, roadDirection.x};
                for (const float side : {-1.0f, 1.0f}) {
                    const auto skirtPoint = [&](ag3d::pcg::CityPoint center,
                                                float heightOffset) {
                        const ag3d::pcg::CityPoint horizontal{
                            center.x + roadSide.x * side * road.width * 0.5f,
                            center.z + roadSide.z * side * road.width * 0.5f};
                        const float distance = std::clamp(
                            ((center.x - road.start.x) * delta.x +
                             (center.z - road.start.z) * delta.z) /
                                fullLength,
                            0.0f, fullLength);
                        return RoadPoint3{
                            horizontal,
                            SampleTerrainHeight(horizontal.x, horizontal.z) +
                                (heightOffset > 0.0f
                                     ? roadElevationAt(distance) + heightOffset
                                     : heightOffset)};
                    };
                    appendQuad(
                        skirtPoint(a, 0.06f), skirtPoint(b, 0.06f),
                        skirtPoint(a, -0.25f), skirtPoint(b, -0.25f),
                        8.0f,
                        {roadSide.x * side, 0.0f, roadSide.z * side});
                }
            };
            constexpr float intersectionFilletRadius = 4.5f;
            // Markings must follow the same intersection-trimmed spans as the
            // asphalt. Drawing them from the raw clipped endpoints made paint
            // cross junctions and spill onto grass/sidewalk at cell borders.
            const auto appendMarkingSpan = [&](float halfWidth,
                                               float lateralOffset,
                                               float material) {
                forEachRoadSpan(intersectionFilletRadius,
                                [&](float spanStart, float spanEnd) {
                    if (spanEnd - spanStart <= 0.05f)
                        return;
                    const ag3d::pcg::CityPoint a = roadPointAt(spanStart);
                    const ag3d::pcg::CityPoint b = roadPointAt(spanEnd);
                    appendStrip(a, b, halfWidth, lateralOffset,
                                SampleTerrainHeight(a.x, a.z) +
                                    roadElevationAt(spanStart) + 0.32f,
                                SampleTerrainHeight(b.x, b.z) +
                                    roadElevationAt(spanEnd) + 0.32f,
                                material);
                });
            };
            const auto appendDashedSpan = [&](float halfWidth,
                                              float lateralOffset,
                                              float material) {
                forEachRoadSpan(intersectionFilletRadius,
                                [&](float spanStart, float spanEnd) {
                    if (spanEnd - spanStart <= 0.05f)
                        return;
                    for (float dashStart =
                             std::floor(spanStart / 8.0f) * 8.0f;
                         dashStart < spanEnd; dashStart += 8.0f) {
                        const float vs = std::max(dashStart, spanStart);
                        const float ve = std::min(dashStart + 3.2f, spanEnd);
                        if (ve - vs < 0.1f)
                            continue;
                        const ag3d::pcg::CityPoint a = roadPointAt(vs);
                        const ag3d::pcg::CityPoint b = roadPointAt(ve);
                        appendStrip(a, b, halfWidth, lateralOffset,
                                    SampleTerrainHeight(a.x, a.z) +
                                        roadElevationAt(vs) + 0.32f,
                                    SampleTerrainHeight(b.x, b.z) +
                                        roadElevationAt(ve) + 0.32f,
                                    material);
                    }
                });
            };
            forEachRoadSpan(intersectionFilletRadius,
                            appendRoadSpan);
            const ag3d::pcg::CityPoint direction{
                delta.x / fullLength, delta.z / fullLength};
            const ag3d::pcg::CityPoint across{-direction.z, direction.x};
            const bool hasSidewalk =
                road.type != ag3d::pcg::CityRoadType::Highway &&
                road.type != ag3d::pcg::CityRoadType::Ramp;
            if (hasSidewalk) {
            for (const float side : {-1.0f, 1.0f}) {
                const XMFLOAT3 curbNormal{
                    -across.x * side, 0.0f, -across.z * side};
                forEachRoadSpan(
                    intersectionFilletRadius +
                        cityGridSettings.sidewalkWidth + 0.3f,
                    [&](float spanStart, float spanEnd) {
                        if (spanEnd - spanStart <= 0.05f)
                            return;
                        const ag3d::pcg::CityPoint a =
                            roadPointAt(spanStart);
                        const ag3d::pcg::CityPoint b = roadPointAt(spanEnd);
                        const float groundA = SampleTerrainHeight(a.x, a.z) +
                                              roadElevationAt(spanStart);
                        const float groundB = SampleTerrainHeight(b.x, b.z) +
                                              roadElevationAt(spanEnd);
                        appendStrip(
                            a, b, cityGridSettings.sidewalkWidth * 0.5f,
                            side * (road.width * 0.5f +
                                    cityGridSettings.sidewalkWidth * 0.5f + 0.3f),
                            groundA + cityRoadGrid.curbHeight,
                            groundB + cityRoadGrid.curbHeight, 4.0f);
                    });
                forEachRoadSpan(
                    intersectionFilletRadius,
                    [&](float spanStart, float spanEnd) {
                        if (spanEnd - spanStart <= 0.05f)
                            return;
                        const ag3d::pcg::CityPoint a =
                            roadPointAt(spanStart);
                        const ag3d::pcg::CityPoint b = roadPointAt(spanEnd);
                        const ag3d::pcg::CityPoint inner{
                            across.x * side * road.width * 0.5f,
                            across.z * side * road.width * 0.5f};
                        const ag3d::pcg::CityPoint outer{
                            across.x * side * (road.width * 0.5f + 0.24f),
                            across.z * side * (road.width * 0.5f + 0.24f)};
                        const float groundA =
                            SampleTerrainHeight(a.x, a.z);
                        const float groundB =
                            SampleTerrainHeight(b.x, b.z);
                        const auto curbPoint = [](ag3d::pcg::CityPoint center,
                                                  ag3d::pcg::CityPoint offset,
                                                  float y) {
                            return RoadPoint3{{center.x + offset.x,
                                               center.z + offset.z}, y};
                        };
                        appendQuad(
                            curbPoint(a, inner, groundA),
                            curbPoint(a, outer, groundA),
                            curbPoint(b, inner, groundB),
                            curbPoint(b, outer, groundB),
                            5.0f, curbNormal);
                        appendQuad(
                            curbPoint(a, inner, groundA + cityRoadGrid.curbHeight),
                            curbPoint(a, outer, groundA + cityRoadGrid.curbHeight),
                            curbPoint(b, inner, groundB + cityRoadGrid.curbHeight),
                            curbPoint(b, outer, groundB + cityRoadGrid.curbHeight),
                            5.0f, {0.0f, 1.0f, 0.0f});
                    });
            }
            }

            if (road.type == ag3d::pcg::CityRoadType::Avenue ||
                road.type == ag3d::pcg::CityRoadType::Highway) {
                appendMarkingSpan(0.075f, -0.14f, 1.0f);
                appendMarkingSpan(0.075f,  0.14f, 1.0f);
                if (road.type == ag3d::pcg::CityRoadType::Highway) {
                    for (const float laneOffset : {
                             -road.width * 0.25f, road.width * 0.25f})
                        appendMarkingSpan(0.055f, laneOffset, 2.0f);
                } else {
                    // 4-6 lane avenue: dashed white lane dividers so the
                    // road width reads as real traffic lanes.
                    const float laneStart = first * fullLength;
                    const float laneEnd = last * fullLength;
                    const int totalLanes = std::max<int>(
                        1, road.forwardLanes + road.backwardLanes);
                    for (int divider = 1; divider < totalLanes; ++divider) {
                        if (!road.isOneWay && road.backwardLanes > 0 &&
                            divider == road.forwardLanes)
                            continue;  // median is the double yellow pair
                        const float laneOffset =
                            -road.width * 0.5f + road.width * divider / totalLanes;
                        for (float dashStart =
                                 std::floor(laneStart / 8.0f) * 8.0f;
                             dashStart < laneEnd; dashStart += 8.0f) {
                            const float vs =
                                std::max(dashStart, laneStart);
                            const float ve =
                                std::min(dashStart + 3.2f, laneEnd);
                            if (ve - vs < 0.1f)
                                continue;
                            const float t0 = vs / fullLength;
                            const float t1 = ve / fullLength;
                            appendStrip(
                                {road.start.x + delta.x * t0,
                                 road.start.z + delta.z * t0},
                                {road.start.x + delta.x * t1,
                                 road.start.z + delta.z * t1},
                                0.06f, laneOffset,
                                std::lerp(SampleTerrainHeight(road.start.x, road.start.z),
                                          SampleTerrainHeight(road.end.x, road.end.z),
                                          t0) +
                                    roadElevationAt(vs) + 0.32f,
                                std::lerp(SampleTerrainHeight(road.start.x, road.start.z),
                                          SampleTerrainHeight(road.end.x, road.end.z),
                                          t1) +
                                    roadElevationAt(ve) + 0.32f,
                                2.0f);
                        }
                    }
                }
            } else if (road.type == ag3d::pcg::CityRoadType::Street ||
                       road.type == ag3d::pcg::CityRoadType::Ramp ||
                       road.type == ag3d::pcg::CityRoadType::Alley) {
                if (!road.isOneWay && road.backwardLanes > 0) {
                    appendMarkingSpan(0.035f, -0.075f, 1.0f);
                    appendMarkingSpan(0.035f,  0.075f, 1.0f);
                }
                const float localStart = first * fullLength;
                const float localEnd = last * fullLength;
                for (float dashStart = std::floor(localStart / 8.0f) * 8.0f;
                     dashStart < localEnd; dashStart += 8.0f) {
                    const float visibleStart = std::max(dashStart, localStart);
                    const float visibleEnd =
                        std::min(dashStart + 3.2f, localEnd);
                    if (visibleEnd - visibleStart < 0.1f)
                        continue;
                    const float t0 = visibleStart / fullLength;
                    const float t1 = visibleEnd / fullLength;
                    const ag3d::pcg::CityPoint dashA{
                        road.start.x + delta.x * t0,
                        road.start.z + delta.z * t0};
                    const ag3d::pcg::CityPoint dashB{
                        road.start.x + delta.x * t1,
                        road.start.z + delta.z * t1};
                    const float y0 = std::lerp(
                        SampleTerrainHeight(road.start.x, road.start.z),
                        SampleTerrainHeight(road.end.x, road.end.z), t0) +
                        roadElevationAt(visibleStart) +
                        0.32f;
                    const float y1 = std::lerp(
                        SampleTerrainHeight(road.start.x, road.start.z),
                        SampleTerrainHeight(road.end.x, road.end.z), t1) +
                        roadElevationAt(visibleEnd) + 0.32f;
                    appendStrip(dashA, dashB, 0.07f, 0.0f,
                                y0, y1, 2.0f);
                }
            }

            if (!hasSidewalk)
                continue;
            const float drainSide =
                (roadIndex % 2 == 0) ? -1.0f : 1.0f;
            for (float distance = std::ceil(visibleStart / 32.0f) * 32.0f;
                 distance < visibleEnd; distance += 32.0f) {
                const float t = distance / fullLength;
                const ag3d::pcg::CityPoint center{
                    road.start.x + delta.x * t +
                        across.x * drainSide * (road.width * 0.5f + 0.34f),
                    road.start.z + delta.z * t +
                        across.z * drainSide * (road.width * 0.5f + 0.34f)};
                const float y = std::lerp(
                    SampleTerrainHeight(road.start.x, road.start.z),
                    SampleTerrainHeight(road.end.x, road.end.z), t) + 0.17f;
                appendRectangle(center, direction, 0.65f, 0.16f,
                                y, 7.0f);
            }
            for (float distance = std::ceil(visibleStart / 120.0f) * 120.0f;
                 distance < visibleEnd; distance += 120.0f) {
                const float t = distance / fullLength;
                const ag3d::pcg::CityPoint center{
                    road.start.x + delta.x * t +
                        across.x * (road.width * 0.5f - 1.0f),
                    road.start.z + delta.z * t +
                        across.z * (road.width * 0.5f - 1.0f)};
                const float y = std::lerp(
                    SampleTerrainHeight(road.start.x, road.start.z),
                    SampleTerrainHeight(road.end.x, road.end.z), t) + 0.16f;
                constexpr int segments = 12;
                for (int segment = 0; segment < segments; ++segment) {
                    const float a0 = 6.28318530718f * segment / segments;
                    const float a1 = 6.28318530718f * (segment + 1) / segments;
                    appendPolygon({
                        {{center.x, center.z}, y},
                        {{center.x + std::cos(a0) * 0.55f,
                          center.z + std::sin(a0) * 0.55f}, y},
                        {{center.x + std::cos(a1) * 0.55f,
                          center.z + std::sin(a1) * 0.55f}, y}},
                        6.0f, {0.0f, 1.0f, 0.0f});
                }
            }
        }

        for (const ag3d::pcg::CityRoadIntersection& intersection :
             cityRoadGrid.intersections) {
            if (intersection.position.x < bounds.minX - 12.0f ||
                intersection.position.x > bounds.maxX + 12.0f ||
                intersection.position.z < bounds.minZ - 12.0f ||
                intersection.position.z > bounds.maxZ + 12.0f)
                continue;
            constexpr float filletRadius = 4.5f;
            ag3d::pcg::CityPoint axisU = intersection.axisUDirection;
            ag3d::pcg::CityPoint axisV = intersection.axisVDirection;
            const float axisULength =
                std::sqrt(axisU.x * axisU.x + axisU.z * axisU.z);
            const float axisVLength =
                std::sqrt(axisV.x * axisV.x + axisV.z * axisV.z);
            if (axisULength <= 1.0e-4f || axisVLength <= 1.0e-4f)
                continue;
            axisU.x /= axisULength;
            axisU.z /= axisULength;
            axisV.x /= axisVLength;
            axisV.z /= axisVLength;
            const float axisProjection =
                axisU.x * axisV.x + axisU.z * axisV.z;
            axisV.x -= axisU.x * axisProjection;
            axisV.z -= axisU.z * axisProjection;
            const float orthogonalVLength =
                std::sqrt(axisV.x * axisV.x + axisV.z * axisV.z);
            if (orthogonalVLength <= 1.0e-4f)
                continue;
            axisV.x /= orthogonalVLength;
            axisV.z /= orthogonalVLength;
            const float halfU = intersection.axisUWidth * 0.5f;
            const float halfV = intersection.axisVWidth * 0.5f;
            const auto localToWorld = [&](float u, float v) {
                return ag3d::pcg::CityPoint{
                    intersection.position.x + axisU.x * u + axisV.x * v,
                    intersection.position.z + axisU.z * u + axisV.z * v};
            };
            const auto appendIntersectionRect = [&](float minU, float minV,
                                                    float maxU, float maxV) {
                const auto point = [&](float u, float v) {
                    const ag3d::pcg::CityPoint world = localToWorld(u, v);
                    return RoadPoint3{
                        world, SampleTerrainHeight(world.x, world.z) +
                                   intersection.elevationOffset + 0.06f};
                };
                appendQuad(point(minU, minV), point(minU, maxV),
                           point(maxU, minV), point(maxU, maxV),
                           0.0f, {0.0f, 1.0f, 0.0f});
            };
            // The road-span meshes already cover the approach legs through
            // their intersection cuts. Avoid oversized overlapping fill
            // rectangles here; they previously blanketed sidewalk corners.
            appendIntersectionRect(-halfV, -halfU, halfV, halfU);

            const bool pedestrianJunction =
                intersection.axisUType != ag3d::pcg::CityRoadType::Highway &&
                intersection.axisUType != ag3d::pcg::CityRoadType::Ramp &&
                intersection.axisVType != ag3d::pcg::CityRoadType::Highway &&
                intersection.axisVType != ag3d::pcg::CityRoadType::Ramp;
            if (false && pedestrianJunction) {
            const float sidewalkWidth = cityGridSettings.sidewalkWidth;
            constexpr int filletSegments = 8;
            constexpr float halfPi = 1.57079632679f;
            for (const float signU : {-1.0f, 1.0f}) {
                for (const float signV : {-1.0f, 1.0f}) {
                    const float centerU = signU *
                        (halfV + filletRadius + sidewalkWidth + 0.3f);
                    const float centerV = signV *
                        (halfU + filletRadius + sidewalkWidth + 0.3f);
                    const float startAngle = signU > 0.0f
                        ? 3.14159265359f : 0.0f;
                    const float angleDirection = signU * signV;
                    for (int segment = 0; segment < filletSegments;
                         ++segment) {
                        const float angle0 = startAngle +
                            angleDirection * halfPi * segment /
                                filletSegments;
                        const float angle1 = startAngle +
                            angleDirection * halfPi * (segment + 1) /
                                filletSegments;
                        const auto arcPoint = [&](float centerU,
                                                  float centerV,
                                                  float radius,
                                                  float angle) {
                            return localToWorld(
                                centerU + std::cos(angle) * radius,
                                centerV + std::sin(angle) * radius);
                        };
                        const ag3d::pcg::CityPoint inner0 = arcPoint(
                            centerU, centerV, filletRadius, angle0);
                        const ag3d::pcg::CityPoint inner1 = arcPoint(
                            centerU, centerV, filletRadius, angle1);
                        const ag3d::pcg::CityPoint outer0 = arcPoint(
                            centerU, centerV,
                            filletRadius + sidewalkWidth, angle0);
                        const ag3d::pcg::CityPoint outer1 = arcPoint(
                            centerU, centerV,
                            filletRadius + sidewalkWidth, angle1);
                        const auto surfacePoint = [&](ag3d::pcg::CityPoint p) {
                            return RoadPoint3{
                                p, SampleTerrainHeight(p.x, p.z) + 0.18f};
                        };
                        appendQuad(surfacePoint(inner0), surfacePoint(outer0),
                                   surfacePoint(inner1), surfacePoint(outer1),
                                   4.0f, {0.0f, 1.0f, 0.0f});

                        const ag3d::pcg::CityPoint curbOuter0 = arcPoint(
                            centerU, centerV,
                            filletRadius + sidewalkWidth - 0.24f, angle0);
                        const ag3d::pcg::CityPoint curbOuter1 = arcPoint(
                            centerU, centerV,
                            filletRadius + sidewalkWidth - 0.24f, angle1);
                        const float ground0 =
                            SampleTerrainHeight(outer0.x, outer0.z);
                        const float ground1 =
                            SampleTerrainHeight(outer1.x, outer1.z);
                        const auto atHeight = [](ag3d::pcg::CityPoint p,
                                                 float y) {
                            return RoadPoint3{p, y};
                        };
                        const float normalAngle = (angle0 + angle1) * 0.5f;
                        const ag3d::pcg::CityPoint radial =
                            localToWorld(std::cos(normalAngle),
                                         std::sin(normalAngle));
                        const XMFLOAT3 curbNormal{
                            radial.x - intersection.position.x, 0.0f,
                            radial.z - intersection.position.z};
                        appendQuad(atHeight(outer0, ground0 + 0.03f),
                                   atHeight(outer1, ground1 + 0.03f),
                                   atHeight(outer0, ground0 + 0.24f),
                                   atHeight(outer1, ground1 + 0.24f),
                                   5.0f, curbNormal);
                        appendQuad(
                            atHeight(outer0, ground0 + 0.24f),
                            atHeight(curbOuter0, ground0 + 0.24f),
                            atHeight(outer1, ground1 + 0.24f),
                            atHeight(curbOuter1, ground1 + 0.24f),
                            5.0f, {0.0f, 1.0f, 0.0f});
                    }
                }
            }
            }
            const auto addCrosswalk = [&](ag3d::pcg::CityPoint roadDirection,
                                          ag3d::pcg::CityPoint crossDirection,
                                          float roadWidth,
                                          float crossingWidth) {
                const float directionLength = std::sqrt(
                    roadDirection.x * roadDirection.x +
                    roadDirection.z * roadDirection.z);
                const float crossLength = std::sqrt(
                    crossDirection.x * crossDirection.x +
                    crossDirection.z * crossDirection.z);
                if (directionLength <= 1.0e-4f || crossLength <= 1.0e-4f)
                    return;
                roadDirection.x /= directionLength;
                roadDirection.z /= directionLength;
                crossDirection.x /= crossLength;
                crossDirection.z /= crossLength;
                for (const float side : {-1.0f, 1.0f}) {
                    const ag3d::pcg::CityPoint bandCenter{
                        intersection.position.x +
                            crossDirection.x * side *
                                (crossingWidth * 0.5f + 1.7f),
                        intersection.position.z +
                            crossDirection.z * side *
                                (crossingWidth * 0.5f + 1.7f)};
                    for (int stripe = -3; stripe <= 3; ++stripe) {
                        const ag3d::pcg::CityPoint center{
                            bandCenter.x + roadDirection.x * stripe * 0.82f,
                            bandCenter.z + roadDirection.z * stripe * 0.82f};
                        appendRectangle(center, roadDirection, 0.22f,
                                        std::max(roadWidth * 0.5f - 0.35f,
                                                 0.5f),
                                        sampleRoadY(
                                            center,
                                            0.16f +
                                                intersection.elevationOffset),
                                        3.0f);
                    }
                }
            };
            if (false && pedestrianJunction) {
                addCrosswalk(axisU, axisV,
                             intersection.axisUWidth,
                             intersection.axisVWidth);
                addCrosswalk(axisV, axisU,
                             intersection.axisVWidth,
                             intersection.axisUWidth);
            }

        }

        // Deterministic street dressing from the PCG road graph. Each prop is
        // dropped into the terrain cell that owns its XZ position, so culling
        // stays per-cell and draw calls do not grow.
        for (const ag3d::pcg::CityStreetProp& prop : cityRoadGrid.streetProps) {
            const float px = prop.position.x;
            const float pz = prop.position.z;
            if (px < bounds.minX - 3.0f || px > bounds.maxX + 3.0f ||
                pz < bounds.minZ - 3.0f || pz > bounds.maxZ + 3.0f)
                continue;
            const float gy = SampleTerrainHeight(px, pz) + 0.02f;
            const float s = std::max(0.25f, prop.scale);
            const float yaw = prop.yaw;
            switch (prop.type) {
                case ag3d::pcg::CityStreetPropType::Lamppost:
                    emitPropBox(px, gy + 2.2f * s, pz, 0.06f * s, 2.2f * s, 0.06f * s, yaw, 6.0f);
                    emitPropBox(px + std::sin(yaw) * 0.9f * s, gy + 4.3f * s,
                                pz + std::cos(yaw) * 0.9f * s,
                                0.9f * s, 0.05f * s, 0.05f * s, yaw, 6.0f);
                    break;
                case ag3d::pcg::CityStreetPropType::TrafficLight:
                    emitPropBox(px, gy + 1.6f * s, pz, 0.05f * s, 1.6f * s, 0.05f * s, yaw, 6.0f);
                    emitPropBox(px, gy + 3.15f * s, pz, 0.16f * s, 0.48f * s, 0.10f * s, yaw, 7.0f);
                    break;
                case ag3d::pcg::CityStreetPropType::Bench:
                    emitPropBox(px, gy + 0.45f * s, pz, 0.85f * s, 0.05f * s, 0.28f * s, yaw, 4.0f);
                    emitPropBox(px - std::sin(yaw) * 0.7f * s, gy + 0.22f * s,
                                pz - std::cos(yaw) * 0.7f * s, 0.05f * s, 0.22f * s, 0.22f * s, yaw, 6.0f);
                    emitPropBox(px + std::sin(yaw) * 0.7f * s, gy + 0.22f * s,
                                pz + std::cos(yaw) * 0.7f * s, 0.05f * s, 0.22f * s, 0.22f * s, yaw, 6.0f);
                    break;
                case ag3d::pcg::CityStreetPropType::TrashBin:
                    emitPropBox(px, gy + 0.40f * s, pz, 0.28f * s, 0.40f * s, 0.28f * s, yaw, 7.0f);
                    break;
                case ag3d::pcg::CityStreetPropType::FireHydrant:
                    emitPropBox(px, gy + 0.30f * s, pz, 0.16f * s, 0.30f * s, 0.16f * s, yaw, 6.0f);
                    break;
                case ag3d::pcg::CityStreetPropType::PalmTree:
                    emitPropBox(px, gy + 1.6f * s, pz, 0.13f * s, 1.6f * s, 0.13f * s, yaw, 5.0f);
                    for (int k = 0; k < 4; ++k)
                        emitPropBox(px, gy + 3.1f * s, pz, 1.35f * s, 0.04f * s, 0.22f * s,
                                    yaw + 0.7853981634f * k, 4.0f);
                    break;
                case ag3d::pcg::CityStreetPropType::ParkedCar:
                    emitPropBox(px, gy + 0.62f * s, pz, 2.05f * s, 0.48f * s, 0.88f * s, yaw, 6.0f);
                    emitPropBox(px - std::sin(yaw) * 0.25f * s, gy + 1.12f * s,
                                pz - std::cos(yaw) * 0.25f * s, 1.15f * s, 0.34f * s, 0.78f * s, yaw, 6.0f);
                    break;
            }
        }

        if (!vertices.empty() && !CreateMesh(vertices, indices,
                                             cityRoadMeshes[cellIndex])) {
            for (GpuMesh& mesh : cityRoadMeshes) {
                if (mesh.indexCount > 0) {
                    retiredTerrainMeshes.push_back(
                        {std::move(mesh), terrainRenderSerial + kFrameCount});
                }
            }
            cityRoadMeshes.clear();
            return false;
        }
    }
    return true;
}

void EditorApp::Impl::UpdateTerrainPartition() {
    while (!retiredTerrainMeshes.empty() &&
           retiredTerrainMeshes.front().releaseAfterFrame <= terrainRenderSerial) {
        retiredTerrainMeshes.pop_front();
    }
    if (!terrain.exists)
        return;

    const float lodCenterX = std::round(cameraPosition.x / 8.0f) * 8.0f;
    const float lodCenterZ = std::round(cameraPosition.z / 8.0f) * 8.0f;
    if (terrain.sandLodMesh.indexCount == 0 ||
        terrain.sandLodTerrainRevision != terrain.revision ||
        terrain.sandLodCenter.x != lodCenterX ||
        terrain.sandLodCenter.y != lodCenterZ) {
        constexpr float patchHalfExtent = 16.0f;
        constexpr float targetSpacing = 0.25f;
        const float terrainHalfX = terrain.size * 0.5f;
        const float terrainHalfZ = terrain.depth * 0.5f;
        const float minimumX = std::max(-terrainHalfX, lodCenterX - patchHalfExtent);
        const float maximumX = std::min(terrainHalfX, lodCenterX + patchHalfExtent);
        const float minimumZ = std::max(-terrainHalfZ, lodCenterZ - patchHalfExtent);
        const float maximumZ = std::min(terrainHalfZ, lodCenterZ + patchHalfExtent);
        if (minimumX < maximumX && minimumZ < maximumZ) {
            const UINT intervalsX = static_cast<UINT>(
                std::ceil((maximumX - minimumX) / targetSpacing));
            const UINT intervalsZ = static_cast<UINT>(
                std::ceil((maximumZ - minimumZ) / targetSpacing));
            const UINT width = intervalsX + 1;
            const UINT depth = intervalsZ + 1;
            const float stepX = (maximumX - minimumX) / intervalsX;
            const float stepZ = (maximumZ - minimumZ) / intervalsZ;
            std::vector<MeshVertex> vertices(
                static_cast<size_t>(width) * depth);
            std::vector<uint32_t> indices;
            indices.reserve(static_cast<size_t>(intervalsX) * intervalsZ * 6);

            for (UINT z = 0; z < depth; ++z) {
                const float worldZ = minimumZ + static_cast<float>(z) * stepZ;
                for (UINT x = 0; x < width; ++x) {
                    const float worldX = minimumX + static_cast<float>(x) * stepX;
                    const float height = SampleTerrainHeight(worldX, worldZ);
                    const float left = SampleTerrainHeight(
                        std::max(minimumX, worldX - stepX), worldZ);
                    const float right = SampleTerrainHeight(
                        std::min(maximumX, worldX + stepX), worldZ);
                    const float up = SampleTerrainHeight(
                        worldX, std::max(minimumZ, worldZ - stepZ));
                    const float down = SampleTerrainHeight(
                        worldX, std::min(maximumZ, worldZ + stepZ));
                    const float normalStepX =
                        std::max(std::min(maximumX, worldX + stepX) -
                                     std::max(minimumX, worldX - stepX),
                                 1.0e-4f);
                    const float normalStepZ =
                        std::max(std::min(maximumZ, worldZ + stepZ) -
                                     std::max(minimumZ, worldZ - stepZ),
                                 1.0e-4f);
                    XMFLOAT3 normal = {
                        (left - right) / normalStepX, 1.0f,
                        (up - down) / normalStepZ};
                    XMStoreFloat3(&normal,
                                  XMVector3Normalize(XMLoadFloat3(&normal)));

                    XMFLOAT4 color = terrain.grassColor;
                    if (height < water.level + 0.55f) {
                        const float blend =
                            (height - (water.level - 0.8f)) / 1.35f;
                        color = LerpColor(terrain.sandColor,
                                          terrain.grassColor, blend);
                    }
                    if (height > 2.1f) {
                        const float blend = (height - 2.1f) / 2.2f;
                        color = LerpColor(color, terrain.rockColor, blend);
                    }
                    const float shade =
                        0.88f + Hash01(static_cast<int>(std::floor(worldX)),
                                       static_cast<int>(std::floor(worldZ)),
                                       31) * 0.20f;
                    color.x = std::clamp(color.x * shade, 0.0f, 1.0f);
                    color.y = std::clamp(color.y * shade, 0.0f, 1.0f);
                    color.z = std::clamp(color.z * shade, 0.0f, 1.0f);
                    vertices[static_cast<size_t>(z) * width + x] = {
                        {worldX, height, worldZ}, normal,
                        {static_cast<float>(x) / intervalsX * 12.0f,
                         static_cast<float>(z) / intervalsZ * 12.0f},
                        color};
                }
            }

            for (UINT z = 0; z < intervalsZ; ++z) {
                for (UINT x = 0; x < intervalsX; ++x) {
                    const uint32_t a = z * width + x;
                    const uint32_t b = a + 1;
                    const uint32_t c = a + width;
                    const uint32_t d = c + 1;
                    indices.insert(indices.end(), {a, c, b, b, c, d});
                }
            }

            GpuMesh replacement;
            if (CreateMesh(vertices, indices, replacement)) {
                if (terrain.sandLodMesh.indexCount > 0) {
                    retiredTerrainMeshes.push_back(
                        {std::move(terrain.sandLodMesh),
                         terrainRenderSerial + kFrameCount});
                }
                terrain.sandLodMesh = std::move(replacement);
                terrain.sandLodCenter = {lodCenterX, lodCenterZ};
                terrain.sandLodTerrainRevision = terrain.revision;
            } else {
                error = "local sand LOD mesh creation failed";
                ag3d::Log("%s", error.c_str());
            }
        }
    }

    if (!terrain.partitioned)
        return;

    const XMFLOAT4X4& m = viewProj;
    auto makePlane = [](float x, float y, float z, float d) {
        ag3d::world::terrain::LandscapePlane plane;
        plane.normal = {x, y, z};
        plane.distance = d;
        const float length = std::sqrt(x * x + y * y + z * z);
        if (length > 1.0e-6f) {
            plane.normal.x /= length;
            plane.normal.y /= length;
            plane.normal.z /= length;
            plane.distance /= length;
        }
        return plane;
    };
    const std::array<ag3d::world::terrain::LandscapePlane, 6> frustum = {{
        makePlane(m._11 + m._14, m._21 + m._24, m._31 + m._34, m._41 + m._44),
        makePlane(m._14 - m._11, m._24 - m._21, m._34 - m._31, m._44 - m._41),
        makePlane(m._12 + m._14, m._22 + m._24, m._32 + m._34, m._42 + m._44),
        makePlane(m._14 - m._12, m._24 - m._22, m._34 - m._32, m._44 - m._42),
        makePlane(m._13, m._23, m._33, m._43),
        makePlane(m._14 - m._13, m._24 - m._23, m._34 - m._33, m._44 - m._43)}};
    terrain.partition.Update(
        {cameraPosition.x, cameraPosition.y, cameraPosition.z}, frustum,
        std::min(1600.0f, std::max(
            144.0f, std::max(terrain.size, terrain.depth) * 0.75f + 128.0f)));

    const float halfX = terrain.size * 0.5f;
    const float halfZ = terrain.depth * 0.5f;
    std::size_t terrainBuildsRemaining = 8;
    std::size_t grassBuildsRemaining = 2;
    std::size_t treeBuildsRemaining = 4;
    const auto& cells = terrain.partition.Cells();
    if (terrain.partitionMeshes.size() != cells.size())
        terrain.partitionMeshes.resize(cells.size());

    auto retireMesh = [&](GpuMesh& mesh) {
        if (mesh.indexCount > 0) {
            retiredTerrainMeshes.push_back(
                {std::move(mesh), terrainRenderSerial + kFrameCount});
            mesh = GpuMesh{};
        }
    };
    auto uploadFoliage = [&](const ag3d::world::foliage::FoliageMeshData& data,
                             GpuMesh& target) {
        if (data.vertices.empty() || data.indices.empty())
            return false;
        std::vector<MeshVertex> vertices;
        vertices.reserve(data.vertices.size());
        for (const auto& source : data.vertices) {
            vertices.push_back({
                {source.position[0], source.position[1], source.position[2]},
                {source.normal[0], source.normal[1], source.normal[2]},
                {source.uv[0], source.uv[1]},
                {source.color[0], source.color[1], source.color[2], source.color[3]}});
        }
        GpuMesh replacement;
        if (!CreateMesh(vertices, data.indices, replacement))
            return false;
        retireMesh(target);
        target = std::move(replacement);
        return true;
    };

    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto& cell = cells[i];
        TerrainGpuCell& gpuCell = terrain.partitionMeshes[i];
        if (!cell.loaded) {
            retireMesh(gpuCell.mesh);
            retireMesh(gpuCell.grassMesh);
            retireMesh(gpuCell.treeMesh);
            gpuCell.lod = 0xff;
            gpuCell.treeLod = 0xff;
            gpuCell.foliageRevision = 0;
            gpuCell.grassTerrainRevision = 0;
            gpuCell.terrainRevision = 0;
            gpuCell.treeTerrainRevision = 0;
            gpuCell.treeFoliageRevision = 0;
            gpuCell.grassBuilt = false;
            gpuCell.treeBuilt = false;
            continue;
        }
        if (!cell.visible)
            continue;

        auto clipped = cell;
        clipped.minimum.x = std::max(clipped.minimum.x, -halfX);
        clipped.minimum.z = std::max(clipped.minimum.z, -halfZ);
        clipped.maximum.x = std::min(clipped.maximum.x, halfX);
        clipped.maximum.z = std::min(clipped.maximum.z, halfZ);
        if (clipped.minimum.x >= clipped.maximum.x ||
            clipped.minimum.z >= clipped.maximum.z)
            continue;

        if ((gpuCell.mesh.indexCount == 0 || gpuCell.lod != cell.lod) &&
            terrainBuildsRemaining > 0) {
            constexpr std::uint32_t samples =
                ag3d::world::terrain::LandscapeWorldPartition::SamplesPerCell;
            std::vector<float> heights(static_cast<std::size_t>(samples) * samples);
            for (std::uint32_t z = 0; z < samples; ++z) {
                const float wz = clipped.minimum.z +
                    (clipped.maximum.z - clipped.minimum.z) *
                        (static_cast<float>(z) / (samples - 1));
                for (std::uint32_t x = 0; x < samples; ++x) {
                    const float wx = clipped.minimum.x +
                        (clipped.maximum.x - clipped.minimum.x) *
                            (static_cast<float>(x) / (samples - 1));
                    heights[static_cast<std::size_t>(z) * samples + x] =
                        SampleTerrainHeight(wx, wz);
                }
            }

            const auto generated =
                ag3d::world::terrain::LandscapeWorldPartition::BuildCellLodMesh(
                    clipped, cell.lod, heights);
            std::vector<MeshVertex> vertices;
            vertices.reserve(generated.vertices.size());
            for (const auto& source : generated.vertices) {
                const float height = source.position.y;
                XMFLOAT4 color = terrain.grassColor;
                if (height < water.level + 0.55f) {
                    const float blend = (height - (water.level - 0.8f)) / 1.35f;
                    color = LerpColor(terrain.sandColor, terrain.grassColor, blend);
                }
                if (height > 2.1f) {
                    const float blend = (height - 2.1f) / 2.2f;
                    color = LerpColor(color, terrain.rockColor, blend);
                }
                const float shade = 0.88f +
                    Hash01(static_cast<int>(std::floor(source.position.x)),
                           static_cast<int>(std::floor(source.position.z)), 31) * 0.20f;
                color.x = std::clamp(color.x * shade, 0.0f, 1.0f);
                color.y = std::clamp(color.y * shade, 0.0f, 1.0f);
                color.z = std::clamp(color.z * shade, 0.0f, 1.0f);
                vertices.push_back({
                    {source.position.x, source.position.y, source.position.z},
                    {source.normal.x, source.normal.y, source.normal.z},
                    {source.u * 12.0f, source.v * 12.0f},
                    {color.x, color.y, color.z, 1.0f}});
            }
            GpuMesh replacement;
            if (CreateMesh(vertices, generated.indices, replacement)) {
                retireMesh(gpuCell.mesh);
                gpuCell.mesh = std::move(replacement);
                gpuCell.lod = cell.lod;
                gpuCell.terrainRevision = terrain.revision;
                --terrainBuildsRemaining;
            } else {
                ag3d::Log("Failed to upload landscape cell (%u,%u) LOD %u",
                          cell.x, cell.z, static_cast<unsigned>(cell.lod));
            }
        }

        const ag3d::world::foliage::FoliageBounds foliageBounds = {
            clipped.minimum.x, clipped.minimum.z,
            clipped.maximum.x, clipped.maximum.z};
        const bool nearGrass = cell.distance <= 18.0f;
        // Grass clumps live on a world-anchored lattice, so the patch only
        // has to be rebuilt when the placement disc actually moves. The disc
        // centre is snapped to a 12 m grid: without the snap every 8 m of
        // camera travel invalidated every nearby cell and forced a full
        // grass rebuild (a ~25 MB upload plus ~5,000 clump constructions).
        // Snapping keeps the disc covering the camera (radius 18 m) while
        // cutting the rebuild rate by a third.
        constexpr float kGrassSnap = 12.0f;
        const float grassCenterX =
            std::floor(cameraPosition.x / kGrassSnap) * kGrassSnap +
            kGrassSnap * 0.5f;
        const float grassCenterZ =
            std::floor(cameraPosition.z / kGrassSnap) * kGrassSnap +
            kGrassSnap * 0.5f;
        const bool grassCenterMoved =
            grassCenterX != gpuCell.grassCenterX ||
            grassCenterZ != gpuCell.grassCenterZ;
        if (!nearGrass) {
            retireMesh(gpuCell.grassMesh);
            gpuCell.foliageRevision = foliageSystem.Revision();
            gpuCell.grassTerrainRevision = terrain.revision;
            gpuCell.grassBuilt = false;
        } else if (grassBuildsRemaining > 0 &&
                   (!gpuCell.grassBuilt ||
                    gpuCell.foliageRevision != foliageSystem.Revision() ||
                    gpuCell.grassTerrainRevision != terrain.revision ||
                    (nearGrass && grassCenterMoved))) {
            const std::uint32_t seed =
                static_cast<std::uint32_t>(terrainSeed) ^
                (cell.x * 73856093u) ^ (cell.z * 19349663u);
            const auto sampleGrassWeight = [&](float x, float z) {
                if (SampleTerrainHeight(x, z) <= water.level + 0.35f)
                    return 0.0f;
                const UINT resolution = Terrain::paintResolution;
                const std::size_t texelCount =
                    static_cast<std::size_t>(resolution) * resolution;
                if (terrain.paint.size() != texelCount)
                    return 1.0f;
                const float halfTerrainX = terrain.size * 0.5f;
                const float halfTerrainZ = terrain.depth * 0.5f;
                const float fx = std::clamp(
                    (x + halfTerrainX) / terrain.size * (resolution - 1),
                    0.0f, static_cast<float>(resolution - 1));
                const float fz = std::clamp(
                    (z + halfTerrainZ) / terrain.depth * (resolution - 1),
                    0.0f, static_cast<float>(resolution - 1));
                const UINT x0 = static_cast<UINT>(fx);
                const UINT z0 = static_cast<UINT>(fz);
                const UINT x1 = std::min(x0 + 1, resolution - 1);
                const UINT z1 = std::min(z0 + 1, resolution - 1);
                const float tx = fx - static_cast<float>(x0);
                const float tz = fz - static_cast<float>(z0);
                const auto channelAt = [&](UINT sx, UINT sz, int channel) {
                    const XMFLOAT4& paint = terrain.paint[
                        static_cast<std::size_t>(sz) * resolution + sx];
                    return channel == 0 ? paint.x
                         : channel == 1 ? paint.y : paint.z;
                };
                const auto sampleChannel = [&](int channel) {
                    const float lower = std::lerp(
                        channelAt(x0, z0, channel),
                        channelAt(x1, z0, channel), tx);
                    const float upper = std::lerp(
                        channelAt(x0, z1, channel),
                        channelAt(x1, z1, channel), tx);
                    return std::lerp(lower, upper, tz);
                };
                const float grassWeight = sampleChannel(0);
                const float rockWeight = sampleChannel(1);
                const float sandWeight = sampleChannel(2);
                const float totalWeight =
                    std::max(grassWeight + rockWeight + sandWeight, 1.0e-4f);
                const float normalizedGrass = grassWeight / totalWeight;
                const float normalizedSand = sandWeight / totalWeight;
                if (normalizedGrass <= 0.3f || normalizedSand > 0.25f)
                    return 0.0f;
                return normalizedGrass;
            };
            const float patchArea =
                std::max((foliageBounds.maximumX - foliageBounds.minimumX) *
                             (foliageBounds.maximumZ - foliageBounds.minimumZ),
                         1.0f);
            constexpr float grassRadius = 18.0f;
            constexpr float expectedRadialRetention = 0.71f;
            const float grassDiskArea =
                3.14159265358979323846f * grassRadius * grassRadius;
            const std::uint32_t automaticClumpCount = nearGrass
                ? static_cast<std::uint32_t>(std::min(
                      std::ceil(3000.0f * patchArea /
                                (grassDiskArea * expectedRadialRetention)),
                      98304.0f))
                : 0u;
            auto grassData = foliageSystem.BuildGrassPatch(
                foliageBounds,
                [&](float x, float z) { return SampleTerrainHeight(x, z); },
                seed, automaticClumpCount,
                grassCenterX, grassCenterZ, grassRadius,
                sampleGrassWeight);
            bool built = grassData.vertices.empty();
            if (grassData.vertices.empty()) {
                retireMesh(gpuCell.grassMesh);
            } else {
                built = uploadFoliage(grassData, gpuCell.grassMesh);
                if (!built)
                    ag3d::Log("Failed to upload foliage for landscape cell (%u,%u)",
                              cell.x, cell.z);
            }
            if (built) {
                gpuCell.foliageRevision = foliageSystem.Revision();
                gpuCell.grassTerrainRevision = terrain.revision;
                gpuCell.grassBuilt = true;
                gpuCell.grassCenterX = grassCenterX;
                gpuCell.grassCenterZ = grassCenterZ;
                --grassBuildsRemaining;
            }
        }

        const bool withinTreeRange = cell.distance <= 350.0f;
        if (!withinTreeRange) {
            retireMesh(gpuCell.treeMesh);
            gpuCell.treeLod = 0xff;
            gpuCell.treeBuilt = false;
        }
        // The tree geometry now uses a per-tree LOD, so the cell-level LOD
        // only decides the fallback level and the rebuild trigger. The mesh
        // is rebuilt when the camera has moved far enough for a tree inside
        // the cell to change level.
        const std::uint8_t treeLod = cell.distance < 25.0f ? 0
                                     : cell.distance < 60.0f ? 1
                                     : cell.distance < 80.0f ? 2 : 3;
        const float treeCameraDeltaX = cameraPosition.x - gpuCell.treeCameraX;
        const float treeCameraDeltaZ = cameraPosition.z - gpuCell.treeCameraZ;
        const bool treeCameraMoved =
            treeCameraDeltaX * treeCameraDeltaX +
            treeCameraDeltaZ * treeCameraDeltaZ > 576.0f; // 24 m
        if (withinTreeRange && treeBuildsRemaining > 0 &&
            (!gpuCell.treeBuilt || gpuCell.treeLod != treeLod ||
             treeCameraMoved ||
             gpuCell.treeTerrainRevision != terrain.revision ||
             gpuCell.treeFoliageRevision != foliageSystem.Revision())) {
            ag3d::world::foliage::FoliageMeshData treeData;
            const std::uint32_t seed =
                static_cast<std::uint32_t>(terrainSeed) ^
                (cell.x * 2654435761u) ^ (cell.z * 2246822519u);
            const float marginX = std::min(
                12.0f, (clipped.maximum.x - clipped.minimum.x) * 0.2f);
            const float marginZ = std::min(
                12.0f, (clipped.maximum.z - clipped.minimum.z) * 0.2f);
            const float usableWidth = std::max(
                0.0f, clipped.maximum.x - clipped.minimum.x - marginX * 2.0f);
            const float usableDepth = std::max(
                0.0f, clipped.maximum.z - clipped.minimum.z - marginZ * 2.0f);
            const std::uint32_t treeColumns = std::clamp(
                static_cast<std::uint32_t>(std::ceil(usableWidth / 24.0f)),
                1u, 5u);
            const std::uint32_t treeRows = std::clamp(
                static_cast<std::uint32_t>(std::ceil(usableDepth / 24.0f)),
                1u, 5u);
            for (std::uint32_t treeIndex = 0;
                 treeIndex < treeColumns * treeRows; ++treeIndex) {
                const std::uint32_t column = treeIndex % treeColumns;
                const std::uint32_t row = treeIndex / treeColumns;
                const float jitterX = 0.16f + 0.68f *
                    Hash01(static_cast<int>(cell.x * treeColumns + column),
                           static_cast<int>(cell.z * treeRows + row),
                           static_cast<int>(seed));
                const float jitterZ = 0.16f + 0.68f *
                    Hash01(static_cast<int>(cell.x * treeColumns + column),
                           static_cast<int>(cell.z * treeRows + row),
                           static_cast<int>(seed ^ 0x9e3779b9u));
                const float x = clipped.minimum.x + marginX +
                    (static_cast<float>(column) + jitterX) *
                        (usableWidth / treeColumns);
                const float z = clipped.minimum.z + marginZ +
                    (static_cast<float>(row) + jitterZ) *
                        (usableDepth / treeRows);
                const float ground = SampleTerrainHeight(x, z);
                const float slopeX = SampleTerrainHeight(x + 1.0f, z) -
                                     SampleTerrainHeight(x - 1.0f, z);
                const float slopeZ = SampleTerrainHeight(x, z + 1.0f) -
                                     SampleTerrainHeight(x, z - 1.0f);
                if (foliageSystem.IsRoadExcluded(x, z) ||
                    ground <= water.level + 0.8f ||
                    slopeX * slopeX + slopeZ * slopeZ > 1.8f)
                    continue;

                const std::uint32_t placementSeed = static_cast<std::uint32_t>(
                    Hash01(static_cast<int>(treeIndex),
                           static_cast<int>(seed), 131) * 4294967295.0f);
                const auto species =
                    static_cast<ag3d::world::foliage::TreeSpecies>(
                        placementSeed % 8u);
                // Per-tree LOD: the detailed crown is only built for the
                // trees the camera can resolve. A single landscape cell is
                // 128 m across, so a cell-level LOD gave full-detail trees
                // to every tree inside it, including the distant ones.
                const float treeDistanceX = x - cameraPosition.x;
                const float treeDistanceZ = z - cameraPosition.z;
                const std::uint8_t instanceLod =
                    ag3d::world::foliage::ProceduralTreeGenerator::LodForDistance(
                        std::sqrt(treeDistanceX * treeDistanceX +
                                  treeDistanceZ * treeDistanceZ));
                const auto tree =
                    ag3d::world::foliage::ProceduralTreeGenerator::Generate(
                        species, placementSeed, instanceLod);
                const float yaw = Hash01(
                    static_cast<int>(placementSeed), static_cast<int>(cell.x),
                    static_cast<int>(cell.z)) * 6.28318530718f;
                const float scale = 0.75f + Hash01(
                    static_cast<int>(placementSeed ^ 0xA511E9B3u),
                    static_cast<int>(treeIndex), 71) * 0.60f;
                const float tiltX = (Hash01(
                    static_cast<int>(placementSeed ^ 0x63D83595u),
                    static_cast<int>(treeIndex), 13) - 0.5f) * 0.10f;
                const float tiltZ = (Hash01(
                    static_cast<int>(placementSeed ^ 0xB5297A4Du),
                    static_cast<int>(treeIndex), 29) - 0.5f) * 0.10f;
                const float c = std::cos(yaw), s = std::sin(yaw);
                const float cx = std::cos(tiltX), sx = std::sin(tiltX);
                const float cz = std::cos(tiltZ), sz = std::sin(tiltZ);
                const std::uint32_t vertexOffset =
                    static_cast<std::uint32_t>(treeData.vertices.size());
                for (auto vertex : tree.vertices) {
                    const float localX = vertex.position[0] * scale;
                    const float localY = vertex.position[1] * scale;
                    const float localZ = vertex.position[2] * scale;
                    const float yawX = localX * c + localZ * s;
                    const float yawZ = -localX * s + localZ * c;
                    const float tiltY = localY * cx - yawZ * sx;
                    const float tiltXz = localY * sx + yawZ * cx;
                    vertex.position[0] = x + yawX * cz - tiltY * sz;
                    vertex.position[1] = ground + yawX * sz + tiltY * cz;
                    vertex.position[2] = z + tiltXz;
                    const float normalX = vertex.normal[0] * c +
                                          vertex.normal[2] * s;
                    const float normalZ = -vertex.normal[0] * s +
                                          vertex.normal[2] * c;
                    const float normalYAfterTilt =
                        vertex.normal[1] * cx - normalZ * sx;
                    const float normalZAfterTilt =
                        vertex.normal[1] * sx + normalZ * cx;
                    vertex.normal[0] = normalX * cz -
                                       normalYAfterTilt * sz;
                    vertex.normal[1] = normalX * sz +
                                       normalYAfterTilt * cz;
                    vertex.normal[2] = normalZAfterTilt;
                    treeData.vertices.push_back(vertex);
                }
                for (const std::uint32_t index : tree.indices)
                    treeData.indices.push_back(vertexOffset + index);
            }

            const auto paintedTrees = foliageSystem.BuildPaintedTreePatch(
                foliageBounds,
                [&](float x, float z) { return SampleTerrainHeight(x, z); },
                seed ^ 0x7f4a7c15u, treeLod,
                cameraPosition.x, cameraPosition.z, true);
            const std::uint32_t paintedVertexOffset =
                static_cast<std::uint32_t>(treeData.vertices.size());
            treeData.vertices.insert(treeData.vertices.end(),
                                     paintedTrees.vertices.begin(),
                                     paintedTrees.vertices.end());
            for (const std::uint32_t index : paintedTrees.indices)
                treeData.indices.push_back(paintedVertexOffset + index);

            bool built = treeData.vertices.empty();
            if (treeData.vertices.empty()) {
                retireMesh(gpuCell.treeMesh);
            } else {
                built = uploadFoliage(treeData, gpuCell.treeMesh);
                if (!built)
                    ag3d::Log("Failed to upload trees for landscape cell (%u,%u)",
                              cell.x, cell.z);
            }
            if (built) {
                gpuCell.treeLod = treeLod;
                gpuCell.treeTerrainRevision = terrain.revision;
                gpuCell.treeFoliageRevision = foliageSystem.Revision();
                gpuCell.treeCameraX = cameraPosition.x;
                gpuCell.treeCameraZ = cameraPosition.z;
                gpuCell.treeBuilt = true;
                --treeBuildsRemaining;
            }
        }
    }
}

void EditorApp::Impl::UpdateFoliagePhysics(uint32_t frameIndex) {
    if (frameIndex >= kFrameCount || !foliagePhysicsMapped[frameIndex])
        return;

    FoliagePhysicsCB constants{};
    float dirX = foliageWindDirection.x;
    float dirZ = foliageWindDirection.y;
    const float directionLength = std::sqrt(dirX * dirX + dirZ * dirZ);
    if (directionLength > 1.0e-4f) {
        dirX /= directionLength;
        dirZ /= directionLength;
    } else {
        dirX = 1.0f;
        dirZ = 0.0f;
    }
    constants.wind = {dirX, dirZ,
                      std::clamp(foliageWindSpeed, 0.0f, 20.0f),
                      std::clamp(foliageGustStrength, 0.0f, 3.0f)};
    constants.params = {time, std::clamp(foliageTurbulence, 0.0f, 2.0f),
                        0.0f, 0.0f};

    UINT count = 0;
    constants.colliders[count++] = {
    cameraPosition.x, cameraPosition.z, 2.5f, 1.0f};
    for (const Entity& entity : entities) {
        if (!entity.visible || !entity.mesh || count >= kMaxFoliageColliders)
            continue;
        const float scale = std::max({std::fabs(entity.scale.x),
                                      std::fabs(entity.scale.y),
                                      std::fabs(entity.scale.z)});
        const float radius = std::clamp(entity.mesh->radius * scale, 0.35f, 2.5f);
        constants.colliders[count++] = {
            entity.position.x, entity.position.z, radius, 1.0f};
    }
    constants.params.z = static_cast<float>(count);
    std::memcpy(foliagePhysicsMapped[frameIndex], &constants, sizeof(constants));
}

float EditorApp::Impl::SampleTerrainHeight(float x, float z) const {
    if (!terrain.exists || terrain.resolution < 2)
        return 0.0f;
    const UINT res = terrain.resolution;
    if (terrain.heights.size() != static_cast<size_t>(res) * res)
        return 0.0f;

    const float halfX = terrain.size * 0.5f;
    const float halfZ = terrain.depth * 0.5f;
    const float stepX = terrain.size / static_cast<float>(res - 1);
    const float stepZ = terrain.depth / static_cast<float>(res - 1);
    const float fx = (x + halfX) / stepX;
    const float fz = (z + halfZ) / stepZ;
    if (fx < 0.0f || fz < 0.0f || fx > static_cast<float>(res - 1) ||
        fz > static_cast<float>(res - 1))
        return 0.0f;

    const int x0 = std::clamp(static_cast<int>(fx), 0, static_cast<int>(res) - 1);
    const int z0 = std::clamp(static_cast<int>(fz), 0, static_cast<int>(res) - 1);
    const int x1 = std::min(x0 + 1, static_cast<int>(res) - 1);
    const int z1 = std::min(z0 + 1, static_cast<int>(res) - 1);
    const float tx = fx - static_cast<float>(x0);
    const float tz = fz - static_cast<float>(z0);

    auto at = [&](int xx, int zz) {
        return terrain.heights[static_cast<size_t>(zz) * res + xx];
    };
    const float h00 = at(x0, z0), h10 = at(x1, z0), h01 = at(x0, z1), h11 = at(x1, z1);
    const float h0 = h00 + (h10 - h00) * tx;
    const float h1 = h01 + (h11 - h01) * tx;
    return h0 + (h1 - h0) * tz;
}

bool EditorApp::Impl::WaterSurfaceExposedAt(
    float x, float z, const Entity* ignoredEntity) const {
    if (!water.exists || std::fabs(x) > water.sizeX * 0.5f ||
        std::fabs(z) > water.sizeZ * 0.5f)
        return false;

    const bool terrainCoversPoint =
        terrain.exists && std::fabs(x) <= terrain.size * 0.5f &&
        std::fabs(z) <= terrain.depth * 0.5f;
    const float ground = terrainCoversPoint
                             ? SampleTerrainHeight(x, z)
                             : water.level - 4.0f;
    if (water.level <= ground + 0.05f)
        return false;

    const XMFLOAT3 worldStart = {x, ground + 0.05f, z};
    const XMFLOAT3 worldEnd = {x, water.level, z};
    for (const Entity& obstacle : entities) {
        if (&obstacle == ignoredEntity || !obstacle.visible ||
            !obstacle.mesh || obstacle.mesh->indexCount == 0 ||
            std::fabs(obstacle.scale.x) < 1.0e-5f ||
            std::fabs(obstacle.scale.y) < 1.0e-5f ||
            std::fabs(obstacle.scale.z) < 1.0e-5f)
            continue;

        // Cheap rejection: the query segment is vertical, so if the point is
        // outside the obstacle's conservative world AABB in X/Z, or the
        // segment's Y range misses the AABB, the exact OBB test below cannot
        // report an intersection. This skips the matrix transform and the
        // slab test for the vast majority of obstacles.
        if (obstacle.worldBoundsValid) {
            if (x < obstacle.worldBoundsMin.x || x > obstacle.worldBoundsMax.x ||
                z < obstacle.worldBoundsMin.z || z > obstacle.worldBoundsMax.z)
                continue;
            const float segmentLow = std::min(worldStart.y, worldEnd.y);
            const float segmentHigh = std::max(worldStart.y, worldEnd.y);
            if (segmentHigh < obstacle.worldBoundsMin.y ||
                segmentLow > obstacle.worldBoundsMax.y)
                continue;
        }

        // The per-frame cache is only valid for entities that were present
        // when it was built; fall back to an inline inversion otherwise.
        XMMATRIX fallbackInverse = XMMatrixIdentity();
        const XMMATRIX* inverseWorld = &obstacle.inverseWorld;
        if (!obstacle.worldBoundsValid) {
            XMVECTOR determinant;
            fallbackInverse = XMMatrixInverse(
                &determinant,
                MakeWorldMatrix(obstacle.position, obstacle.rotation,
                                obstacle.scale));
            if (std::fabs(XMVectorGetX(determinant)) < 1.0e-8f)
                continue;
            inverseWorld = &fallbackInverse;
        }

        XMFLOAT3 localStart, localEnd;
        XMStoreFloat3(&localStart, XMVector3TransformCoord(
            XMLoadFloat3(&worldStart), *inverseWorld));
        XMStoreFloat3(&localEnd, XMVector3TransformCoord(
            XMLoadFloat3(&worldEnd), *inverseWorld));
        const float start[3] = {localStart.x, localStart.y, localStart.z};
        const float direction[3] = {
            localEnd.x - localStart.x,
            localEnd.y - localStart.y,
            localEnd.z - localStart.z};
        const float minimum[3] = {
            obstacle.mesh->boundsMin.x,
            obstacle.mesh->boundsMin.y,
            obstacle.mesh->boundsMin.z};
        const float maximum[3] = {
            obstacle.mesh->boundsMax.x,
            obstacle.mesh->boundsMax.y,
            obstacle.mesh->boundsMax.z};

        float entry = 0.0f;
        float exit = 1.0f;
        bool intersects = true;
        for (int axis = 0; axis < 3; ++axis) {
            if (std::fabs(direction[axis]) < 1.0e-6f) {
                if (start[axis] < minimum[axis] ||
                    start[axis] > maximum[axis]) {
                    intersects = false;
                    break;
                }
                continue;
            }

            float nearValue =
                (minimum[axis] - start[axis]) / direction[axis];
            float farValue =
                (maximum[axis] - start[axis]) / direction[axis];
            if (nearValue > farValue)
                std::swap(nearValue, farValue);
            entry = std::max(entry, nearValue);
            exit = std::min(exit, farValue);
            if (entry > exit) {
                intersects = false;
                break;
            }
        }
        if (intersects && exit >= 0.0f && entry <= 1.0f)
            return false;
    }

    return true;
}

bool EditorApp::Impl::RaycastTerrain(const XMFLOAT3& origin, const XMFLOAT3& direction,
                                     XMFLOAT3& hit) const {
    if (!terrain.exists)
        return false;

    const float maxDistance = 8000.0f;
    float previousT = 0.0f;
    float previousDiff = origin.y - SampleTerrainHeight(origin.x, origin.z);
    if (previousDiff <= 0.0f) {
        // Already below the surface: accept the current point when inside bounds.
        hit = origin;
        return true;
    }

    for (float t = 2.0f; t < maxDistance; t += 2.0f) {
        const XMFLOAT3 p = {origin.x + direction.x * t, origin.y + direction.y * t,
                            origin.z + direction.z * t};
        const float diff = p.y - SampleTerrainHeight(p.x, p.z);
        if (previousDiff > 0.0f && diff <= 0.0f) {
            float a = previousT, b = t;
            for (int i = 0; i < 12; ++i) {
                const float m = (a + b) * 0.5f;
                const XMFLOAT3 q = {origin.x + direction.x * m,
                                    origin.y + direction.y * m,
                                    origin.z + direction.z * m};
                if (q.y - SampleTerrainHeight(q.x, q.z) > 0.0f)
                    a = m;
                else
                    b = m;
            }
            hit = {origin.x + direction.x * b, origin.y + direction.y * b,
                   origin.z + direction.z * b};
            hit.y = SampleTerrainHeight(hit.x, hit.z);
            return true;
        }
        previousDiff = diff;
        previousT = t;
    }
    return false;
}

void EditorApp::Impl::CreateWater() {
    water = Water{};
    water.exists = true;
    water.level = 0.0f;
    lastShorelinePulseTime = time;
    waterSplashRequested = false;
    hasPreviousWaterCameraPosition = false;
    water.sizeX = terrain.exists ? terrain.size : 140.0f;
    water.sizeZ = terrain.exists ? terrain.depth : 140.0f;
    water.paint.assign(static_cast<size_t>(Water::paintResolution) * Water::paintResolution,
                       XMFLOAT4{0.0f, 0.0f, 0.0f, 0.0f});
    water.paintDirty = true;
    RebuildWaterMesh();
    SetStatus("Water created. Adjust it in the Water tab.");
}

void EditorApp::Impl::RebuildWaterMesh() {
    if (!water.exists)
        return;

    constexpr int localResolution = 256;
    constexpr int farSegmentsPerSide = 64;
    constexpr int resolution = localResolution + farSegmentsPerSide * 2;
    constexpr float localHalfExtent = 30.0f;
    constexpr float farHalfExtent = 15000.0f;

    std::vector<float> coordinates;
    coordinates.reserve(resolution + 1);
    for (int i = farSegmentsPerSide; i > 0; --i) {
        const float t = static_cast<float>(i) / farSegmentsPerSide;
        coordinates.push_back(-localHalfExtent -
                              (farHalfExtent - localHalfExtent) * t * t);
    }
    for (int i = 0; i <= localResolution; ++i) {
        const float t = static_cast<float>(i) / localResolution;
        coordinates.push_back(-localHalfExtent + 2.0f * localHalfExtent * t);
    }
    for (int i = 1; i <= farSegmentsPerSide; ++i) {
        const float t = static_cast<float>(i) / farSegmentsPerSide;
        coordinates.push_back(localHalfExtent +
                              (farHalfExtent - localHalfExtent) * t * t);
    }

    std::vector<MeshVertex> vertices;
    const size_t side = static_cast<size_t>(resolution + 1);
    vertices.reserve(side * side);
    for (int z = 0; z <= resolution; ++z) {
        for (int x = 0; x <= resolution; ++x) {
            const float localX = coordinates[static_cast<size_t>(x)];
            const float localZ = coordinates[static_cast<size_t>(z)];
            MeshVertex vertex = {};
            vertex.position = {localX, water.level, localZ};
            vertex.normal = {0.0f, 1.0f, 0.0f};
            vertex.uv = {localX / 32.0f, localZ / 32.0f};
            vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};
            vertices.push_back(vertex);
        }
    }

    std::vector<uint32_t> indices;
    indices.reserve(static_cast<size_t>(resolution) * resolution * 6);
    for (int z = 0; z < resolution; ++z) {
        for (int x = 0; x < resolution; ++x) {
            const uint32_t a = static_cast<uint32_t>(z * (resolution + 1) + x);
            const uint32_t b = a + 1;
            const uint32_t c = a + static_cast<uint32_t>(resolution + 1);
            const uint32_t d = c + 1;
            indices.push_back(a);
            indices.push_back(b);
            indices.push_back(c);
            indices.push_back(b);
            indices.push_back(d);
            indices.push_back(c);
        }
    }

    CreateMesh(vertices, indices, water.mesh);
}

void EditorApp::Impl::AddModelEntity(const std::string& path, const XMFLOAT3& position) {
    std::shared_ptr<GpuMesh> mesh = LoadModelMesh(path);
    if (!mesh) {
        SetStatus("Could not load model: " + path);
        return;
    }

    Entity entity;
    const std::string baseName = StemName(fs::path(path));
    entity.name = baseName;
    int suffix = 1;
    while (std::any_of(entities.begin(), entities.end(),
                       [&](const Entity& e) { return e.name == entity.name; })) {
        entity.name = baseName + " " + std::to_string(++suffix);
    }
    entity.sourcePath = path;
    entity.kind = "Model";
    entity.mesh = mesh;
    entity.position = position;
    entity.position.y =
        std::max(SampleTerrainHeight(position.x, position.z),
                 water.exists ? water.level + 0.05f : -1000.0f) +
        0.02f;

    // Pick a material for the model. The placeholder assets are recognised
    // by name; everything else falls back to a neutral surface. Without a
    // material the props would be sampled from the white fallback texture
    // and read as flat, glowing silhouettes.
    const std::string lowerName = ToLower(baseName);
    const fs::path textureRoot = assetRoot / "Textures";
    if (lowerName.find("crate") != std::string::npos) {
        entity.albedoPath = (textureRoot / "crate_wood.bmp").string();
    } else if (lowerName.find("pillar") != std::string::npos ||
               lowerName.find("column") != std::string::npos) {
        entity.albedoPath = (textureRoot / "stone.bmp").string();
    } else if (lowerName.find("rock") != std::string::npos ||
               lowerName.find("boulder") != std::string::npos) {
        entity.albedoPath = (textureRoot / "rock.bmp").string();
    } else {
        entity.albedoPath = (textureRoot / "prop_default.bmp").string();
    }
    LoadTexture(entity.albedoPath, 512);

    // The tint is the albedo of the material. The values are low enough for
    // a surface in direct sunlight to stay below the point where the
    // filmic curve clips, which is what keeps ordinary objects from
    // looking like light sources.
    entity.tint = {0.62f, 0.62f, 0.62f, 1.0f};

    entities.push_back(std::move(entity));
    selectedEntity = static_cast<int>(entities.size()) - 1;
    selectionKind = 1;
}

void EditorApp::Impl::AddReHumanEntity(const std::shared_ptr<ag3d::rehuman::ReHumanCharacter>& character,
                                       const XMFLOAT3& position) {
    if (!character || !character->IsBuilt()) {
        SetStatus("Invalid ReHuman character");
        return;
    }

    Entity entity;
    const std::string baseName = character->Descriptor().name;
    entity.name = baseName;
    int suffix = 1;
    while (std::any_of(entities.begin(), entities.end(),
                       [&](const Entity& e) { return e.name == entity.name; })) {
        entity.name = baseName + " " + std::to_string(++suffix);
    }
    entity.sourcePath = "ReHuman:" + character->Descriptor().name;
    entity.kind = "ReHuman";
    entity.position = position;
    entity.position.y =
        std::max(SampleTerrainHeight(position.x, position.z),
                 water.exists ? water.level + 0.05f : -1000.0f) +
        0.02f;
    entity.rehumanCharacter = character;

    // Set up default animation input (idle)
    entity.rehumanAnimInput = {};
    entity.rehumanAnimInput.grounded = true;
    entity.rehumanAnimInput.speed = 0.0f;
    entity.rehumanTime = 0.0f;

    // Build GPU submeshes
    if (!BuildReHumanGpuMeshes(entity)) {
        SetStatus("Failed to build ReHuman GPU meshes");
        return;
    }

    entities.push_back(std::move(entity));
    selectedEntity = static_cast<int>(entities.size()) - 1;
    selectionKind = 1;
    SetStatus("ReHuman created: " + character->Descriptor().name);
}

void EditorApp::Impl::AddAudioEntity(const std::string& path, const XMFLOAT3& position) {
    Entity entity;
    entity.name = StemName(fs::path(path));
    entity.sourcePath = path;
    entity.kind = "Audio";
    entity.position = position;
    entity.position.y =
        std::max(SampleTerrainHeight(position.x, position.z),
                 water.exists ? water.level + 0.05f : -1000.0f) +
        0.02f;
    entity.audioRadius = 3.0f;
    entities.push_back(std::move(entity));
    selectedEntity = static_cast<int>(entities.size()) - 1;
    selectionKind = 1;
    SetStatus("Audio emitter added: " + FileName(fs::path(path)));
}

void EditorApp::Impl::AddPrimitiveCube() {
    const XMFLOAT3 forward = ForwardFromAngles(cameraYaw, cameraPitch);
    XMFLOAT3 position = {cameraPosition.x + forward.x * 8.0f, 0.0f,
                         cameraPosition.z + forward.z * 8.0f};
    AddModelEntity((assetRoot / "Models" / "crate.obj").string(), position);
}

bool EditorApp::Impl::CreateSandParticleBuffers() {
    if (!gpu.device) {
        error = "sand particle buffers require a D3D12 device";
        return false;
    }

    const UINT bufferSize = static_cast<UINT>(
        sizeof(MeshVertex) * kMaxSandParticleVertices);
    for (UINT i = 0; i < kFrameCount; ++i) {
        if (sandParticleVertexBuffer[i])
            continue;
        if (!CreateUploadResource(gpu.device, bufferSize,
                                  sandParticleVertexBuffer[i],
                                  &sandParticleVertexMapped[i])) {
            error = "sand particle vertex buffer creation failed";
            ag3d::Log("%s (0x%08X)", error.c_str(),
                      static_cast<unsigned>(g_lastUploadHr));
            return false;
        }
        sandParticleVertexView[i] = {
            sandParticleVertexBuffer[i]->GetGPUVirtualAddress(),
            bufferSize,
            static_cast<UINT>(sizeof(MeshVertex))};
    }
    return true;
}

bool EditorApp::Impl::CreateMaterialContainerVisuals() {
    auto makeVertex = [](const XMFLOAT3& position, const XMFLOAT3& normal,
                         const XMFLOAT2& uv, const XMFLOAT4& color) {
        return MeshVertex{position, normal, uv, color};
    };
    auto addTriangle = [&](std::vector<MeshVertex>& vertices,
                           std::vector<uint32_t>& indices,
                           const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c,
                           const XMFLOAT4& color) {
        const XMFLOAT3 ab = {b.x - a.x, b.y - a.y, b.z - a.z};
        const XMFLOAT3 ac = {c.x - a.x, c.y - a.y, c.z - a.z};
        XMFLOAT3 normal = {ab.y * ac.z - ab.z * ac.y,
                           ab.z * ac.x - ab.x * ac.z,
                           ab.x * ac.y - ab.y * ac.x};
        const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y +
                                       normal.z * normal.z);
        if (length > 1e-5f) {
            normal.x /= length;
            normal.y /= length;
            normal.z /= length;
        } else {
            normal = {0.0f, 1.0f, 0.0f};
        }
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        vertices.push_back(makeVertex(a, normal, {0.0f, 0.0f}, color));
        vertices.push_back(makeVertex(b, normal, {1.0f, 0.0f}, color));
        vertices.push_back(makeVertex(c, normal, {0.5f, 1.0f}, color));
        indices.insert(indices.end(), {base, base + 1, base + 2});
    };

    if (!containerWaterPlaneMesh) {
        std::vector<MeshVertex> vertices;
        std::vector<uint32_t> indices;
        const XMFLOAT4 color = {1, 1, 1, 1};
        const XMFLOAT3 normal = {0, 1, 0};
        vertices.push_back(makeVertex({-1, 0, -1}, normal, {0, 0}, color));
        vertices.push_back(makeVertex({-1, 0, 1}, normal, {0, 1}, color));
        vertices.push_back(makeVertex({1, 0, 1}, normal, {1, 1}, color));
        vertices.push_back(makeVertex({1, 0, -1}, normal, {1, 0}, color));
        indices = {0, 1, 2, 0, 2, 3};
        containerWaterPlaneMesh = std::make_shared<GpuMesh>();
        if (!CreateMesh(vertices, indices, *containerWaterPlaneMesh)) {
            containerWaterPlaneMesh.reset();
            SetStatus("Could not create the container water visual.");
            return false;
        }
    }

    if (!containerSandPileMesh) {
        std::vector<MeshVertex> vertices;
        std::vector<uint32_t> indices;
        const XMFLOAT4 color = {0.95f, 0.78f, 0.49f, 1.0f};
        const XMFLOAT3 p0 = {-1.0f, 0.0f, -1.0f};
        const XMFLOAT3 p1 = {1.0f, 0.0f, -1.0f};
        const XMFLOAT3 p2 = {1.0f, 0.0f, 1.0f};
        const XMFLOAT3 p3 = {-1.0f, 0.0f, 1.0f};
        const XMFLOAT3 peak = {0.0f, 1.0f, 0.0f};
        addTriangle(vertices, indices, p0, p1, peak, color);
        addTriangle(vertices, indices, p1, p2, peak, color);
        addTriangle(vertices, indices, p2, p3, peak, color);
        addTriangle(vertices, indices, p3, p0, peak, color);
        containerSandPileMesh = std::make_shared<GpuMesh>();
        if (!CreateMesh(vertices, indices, *containerSandPileMesh)) {
            containerSandPileMesh.reset();
            SetStatus("Could not create the container sand visual.");
            return false;
        }
    }

    if (!CreateSandParticleBuffers())
        return false;
    sandParticleDrawVertices.reserve(kMaxSandParticleVertices);
    materialParticles.reserve(kMaxMaterialParticles);
    sandSprayParticles.reserve(kMaxSandSprayParticles);
    sandDustDrawParticles.reserve(kMaxSandSprayParticles);
    return true;
}

void EditorApp::Impl::SpawnTestScoopBucket() {
    if (!testScoopBucketMesh) {
        auto makeVertex = [](const XMFLOAT3& position, const XMFLOAT3& normal,
                             const XMFLOAT2& uv, const XMFLOAT4& color) {
            return MeshVertex{position, normal, uv, color};
        };
        std::vector<MeshVertex> vertices;
        std::vector<uint32_t> indices;
        auto addQuad = [&](const XMFLOAT3& a, const XMFLOAT3& b,
                           const XMFLOAT3& c, const XMFLOAT3& d,
                           const XMFLOAT3& normal) {
            const uint32_t base = static_cast<uint32_t>(vertices.size());
            const XMFLOAT4 color = {0.54f, 0.59f, 0.63f, 1.0f};
            vertices.push_back(makeVertex(a, normal, {0, 0}, color));
            vertices.push_back(makeVertex(b, normal, {1, 0}, color));
            vertices.push_back(makeVertex(c, normal, {1, 1}, color));
            vertices.push_back(makeVertex(d, normal, {0, 1}, color));
            indices.insert(indices.end(), {base, base + 1, base + 2,
                                           base, base + 2, base + 3});
        };

        addQuad({-0.48f, 0.05f, -0.42f}, {0.48f, 0.05f, -0.42f},
                {0.48f, 0.05f, 0.36f}, {-0.48f, 0.05f, 0.36f},
                {0, 1, 0});
        addQuad({-0.48f, 0.05f, -0.42f}, {0.48f, 0.05f, -0.42f},
                {0.42f, 0.76f, -0.46f}, {-0.42f, 0.76f, -0.46f},
                {0, 0, -1});
        addQuad({-0.48f, 0.05f, 0.36f}, {-0.48f, 0.05f, -0.42f},
                {-0.42f, 0.76f, -0.46f}, {-0.62f, 0.56f, 0.42f},
                {-1, 0, 0});
        addQuad({0.48f, 0.05f, -0.42f}, {0.48f, 0.05f, 0.36f},
                {0.62f, 0.56f, 0.42f}, {0.42f, 0.76f, -0.46f},
                {1, 0, 0});
        addQuad({-0.62f, 0.05f, 0.40f}, {0.62f, 0.05f, 0.40f},
                {0.62f, 0.13f, 0.48f}, {-0.62f, 0.13f, 0.48f},
                {0, 0, 1});
        testScoopBucketMesh = std::make_shared<GpuMesh>();
        if (!CreateMesh(vertices, indices, *testScoopBucketMesh)) {
            testScoopBucketMesh.reset();
            SetStatus("Could not create the test scoop bucket.");
            return;
        }
    }
    if (!CreateMaterialContainerVisuals())
        return;

    const XMFLOAT3 forward = ForwardFromAngles(cameraYaw, 0.0f);
    XMFLOAT3 position = {cameraPosition.x + forward.x * 4.0f, 0.0f,
                         cameraPosition.z + forward.z * 4.0f};
    position.y = SampleTerrainHeight(position.x, position.z) + 0.03f;

    Entity entity;
    entity.name = "Test Scoop Bucket";
    int suffix = 1;
    while (std::any_of(entities.begin(), entities.end(),
                       [&](const Entity& existing) { return existing.name == entity.name; })) {
        entity.name = "Test Scoop Bucket " + std::to_string(++suffix);
    }
    entity.sourcePath = "Procedural test scoop";
    entity.mesh = testScoopBucketMesh;
    entity.position = position;
    entity.tint = {0.78f, 0.86f, 0.90f, 1.0f};
    entity.hasMaterialContainer = true;
    entity.materialContainer.capacity = 20.0f;
    entity.materialContainer.fillAmount = 0.0f;
    entity.materialContainer.containedType = ContainedType::Sand;
    entity.materialContainer.pourAngleThreshold = 65.0f;
    entities.push_back(std::move(entity));
    selectedEntity = static_cast<int>(entities.size()) - 1;
    selectionKind = 1;
    SetStatus("Test scoop bucket spawned. Drag it through painted sand or water.");
}

void EditorApp::Impl::UpdateMaterialContainers() {
    const float dt = std::clamp(time - previousMaterialUpdateTime,
                                1.0f / 240.0f, 1.0f / 20.0f);
    materialFrameDelta = dt;
    previousMaterialUpdateTime = time;

    for (Entity& entity : entities) {
        if (!entity.hasMaterialContainer || !entity.mesh)
            continue;
        MaterialContainer& container = entity.materialContainer;
        container.capacity = std::clamp(container.capacity, 0.01f, 100000.0f);
        container.fillAmount = std::clamp(container.fillAmount, 0.0f,
                                          container.capacity);
        const XMFLOAT3 currentPosition = entity.position;
        const XMFLOAT3 delta = container.hasPreviousPosition
            ? XMFLOAT3{currentPosition.x - container.previousPosition.x,
                       currentPosition.y - container.previousPosition.y,
                       currentPosition.z - container.previousPosition.z}
            : XMFLOAT3{};

        const float pitch = XMConvertToRadians(entity.rotation.x);
        const float roll = XMConvertToRadians(entity.rotation.z);
        const float upDot = std::clamp(std::cos(pitch) * std::cos(roll), -1.0f, 1.0f);
        const float tiltAngle = XMConvertToDegrees(std::acos(upDot));
        const float verticalScale = std::fabs(entity.scale.y);
        const float bottomOffset = entity.mesh->boundsMin.y * verticalScale;
        const float previousBottom = container.previousPosition.y + bottomOffset;
        const float currentBottom = currentPosition.y + bottomOffset;
        const float verticalSpeed = delta.y / dt;
        const XMFLOAT3 center = EntityCenter(entity);

        if (entity.visible && container.hasPreviousPosition &&
            container.containedType == ContainedType::Water && water.exists &&
            tiltAngle < container.pourAngleThreshold &&
            previousBottom < water.level && currentBottom >= water.level &&
            verticalSpeed > 0.05f &&
            std::fabs(currentPosition.x) <= water.sizeX * 0.5f &&
            std::fabs(currentPosition.z) <= water.sizeZ * 0.5f &&
            WaterSurfaceExposedAt(center.x, center.z, &entity) &&
            container.fillAmount < container.capacity) {
            const float capture = std::clamp(0.08f + verticalSpeed * 0.035f,
                                             0.08f, 0.35f);
            container.fillAmount = std::min(
                container.capacity,
                container.fillAmount + container.capacity * capture);
            if (pendingWaterImpacts.size() < kMaxMaterialImpacts) {
                pendingWaterImpacts.push_back(
                    {{center.x, water.level, center.z},
                     std::clamp(verticalSpeed * 0.22f, 0.2f, 1.4f), 1.0f,
                     &entity});
            }
        }

        container.previousPosition = currentPosition;
        container.hasPreviousPosition = true;
        if (!entity.visible || container.fillAmount <= 0.0f ||
            container.containedType == ContainedType::None ||
            tiltAngle < container.pourAngleThreshold ||
            materialParticles.size() >= kMaxMaterialParticles)
            continue;

        const float dumpAmount = std::min(
            container.fillAmount, container.capacity * dt * 2.0f);
        const UINT desiredCount =
            container.containedType == ContainedType::Sand
                ? std::clamp<UINT>(
                      static_cast<UINT>(std::ceil(
                          dumpAmount / container.capacity * 420.0f)),
                      4, 24)
                : std::clamp<UINT>(
                      static_cast<UINT>(std::ceil(
                          dumpAmount / container.capacity * 18.0f)),
                      1, 4);
        const float centerX =
            (entity.mesh->boundsMin.x + entity.mesh->boundsMax.x) * 0.5f;
        const float centerY =
            entity.mesh->boundsMin.y +
            (entity.mesh->boundsMax.y - entity.mesh->boundsMin.y) * 0.82f;
        const float centerZ = entity.mesh->boundsMax.z;
        const XMFLOAT3 localLip = {centerX, centerY, centerZ};
        const XMMATRIX world =
            MakeWorldMatrix(entity.position, entity.rotation, entity.scale);
        XMFLOAT3 spawnPosition;
        XMStoreFloat3(&spawnPosition,
                      XMVector3TransformCoord(XMLoadFloat3(&localLip), world));
        XMFLOAT3 forward;
        XMStoreFloat3(&forward, XMVector3Normalize(XMVector3TransformNormal(
                                    XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), world)));
        UINT emitted = 0;
        for (UINT i = 0; i < desiredCount &&
                         materialParticles.size() < kMaxMaterialParticles; ++i) {
            const float seed = time * 13.0f + static_cast<float>(i) * 5.7f +
                               entity.position.x * 0.31f + entity.position.z * 0.17f;
            const float scatterX = std::sin(seed) * 0.42f;
            const float scatterZ = std::cos(seed * 1.37f) * 0.42f;
            MaterialParticle particle;
            particle.position = spawnPosition;
            particle.velocity = {forward.x * 1.55f + scatterX,
                                 forward.y * 1.55f + 1.35f +
                                     std::fabs(std::sin(seed * 0.71f)) * 0.5f,
                                 forward.z * 1.55f + scatterZ};
            particle.type = container.containedType;
            particle.lifetime = 2.5f;
            particle.size = container.containedType == ContainedType::Sand
                                ? 0.014f + std::fabs(std::sin(seed * 0.93f)) * 0.012f
                                : 0.055f;
            materialParticles.push_back(particle);
            ++emitted;
        }
        if (emitted > 0 && container.containedType == ContainedType::Sand) {
            EmitSandSpray(spawnPosition, 0.18f, 0.18f, forward, 0.4f,
                          time + entity.position.x * 0.31f +
                              entity.position.z * 0.17f);
        }
        if (emitted > 0)
            container.fillAmount = std::max(
                0.0f, container.fillAmount -
                          dumpAmount * static_cast<float>(emitted) /
                              static_cast<float>(desiredCount));
    }
}

void EditorApp::Impl::UpdateMaterialParticles() {
    const float dt = materialFrameDelta;
    for (MaterialParticle& particle : materialParticles) {
        const float previousY = particle.position.y;
        particle.age += dt;
        particle.velocity.y -= 9.81f * dt;
        particle.position.x += particle.velocity.x * dt;
        particle.position.y += particle.velocity.y * dt;
        particle.position.z += particle.velocity.z * dt;

        if (particle.type == ContainedType::Water && water.exists &&
            previousY > water.level && particle.position.y <= water.level &&
            std::fabs(particle.position.x) <= water.sizeX * 0.5f &&
            std::fabs(particle.position.z) <= water.sizeZ * 0.5f &&
            pendingWaterImpacts.size() < kMaxMaterialImpacts) {
            if (WaterSurfaceExposedAt(particle.position.x,
                                      particle.position.z)) {
                const float speed = std::sqrt(
                    particle.velocity.x * particle.velocity.x +
                    particle.velocity.y * particle.velocity.y +
                    particle.velocity.z * particle.velocity.z);
                pendingWaterImpacts.push_back(
                    {{particle.position.x, water.level, particle.position.z},
                     std::clamp(speed * 0.10f, 0.16f, 1.1f), 0.45f});
            }
            particle.age = particle.lifetime;
        }

        if (particle.type == ContainedType::Sand && terrain.exists &&
            particle.position.y <=
                SampleTerrainHeight(particle.position.x, particle.position.z) &&
            pendingSandDeposits.size() < kMaxMaterialImpacts) {
            const float speed = std::sqrt(
                particle.velocity.x * particle.velocity.x +
                particle.velocity.y * particle.velocity.y +
                particle.velocity.z * particle.velocity.z);
            pendingSandDeposits.push_back(
                {{particle.position.x,
                  SampleTerrainHeight(particle.position.x, particle.position.z),
                  particle.position.z},
                 std::clamp(0.015f + speed * 0.002f, 0.02f, 0.08f), 0.34f});
            particle.age = particle.lifetime;
        }
    }
    materialParticles.erase(
        std::remove_if(materialParticles.begin(), materialParticles.end(),
                       [](const MaterialParticle& particle) {
                           return particle.age >= particle.lifetime;
                       }),
        materialParticles.end());
}

void EditorApp::Impl::EmitSandSpray(const XMFLOAT3& position, float halfWidth,
                                    float halfDepth, const XMFLOAT3& movement,
                                    float intensity, float seed) {
    if (!terrain.exists)
        return;

    intensity = std::clamp(intensity, 0.0f, 1.0f);
    const UINT grainCount = static_cast<UINT>(
        std::clamp(12.0f + intensity * 20.0f, 12.0f, 32.0f));
    for (UINT i = 0; i < grainCount &&
                     sandSprayParticles.size() < kMaxSandSprayParticles; ++i) {
        const float phase = seed * 1.73f + static_cast<float>(i) * 2.399963f;
        const float directionX = std::cos(phase);
        const float directionZ = std::sin(phase);
        const float speed = 0.45f + std::fabs(std::sin(phase * 2.17f)) *
                                        (0.65f + intensity * 1.4f);
        SandParticle grain;
        grain.position = {position.x + directionX * halfWidth * 0.88f,
                          position.y + 0.015f,
                          position.z + directionZ * halfDepth * 0.88f};
        grain.velocity = {directionX * speed - movement.x * 0.3f,
                          0.28f + std::fabs(std::cos(phase * 1.31f)) *
                                      (0.45f + intensity * 0.9f),
                          directionZ * speed - movement.z * 0.3f};
        grain.size = 0.008f + std::fabs(std::sin(phase * 2.91f)) * 0.015f;
        grain.lifetime = 0.9f + std::fabs(std::cos(phase * 0.81f)) * 0.75f;
        sandSprayParticles.push_back(grain);
    }

    const UINT dustCount = 2u + static_cast<UINT>(intensity * 3.0f);
    for (UINT i = 0; i < dustCount &&
                     sandSprayParticles.size() < kMaxSandSprayParticles; ++i) {
        const float phase = seed * 2.31f + static_cast<float>(i) * 3.17f;
        SandParticle dust;
        dust.position = {position.x + std::cos(phase) * halfWidth * 0.35f,
                         position.y + 0.025f,
                         position.z + std::sin(phase) * halfDepth * 0.35f};
        dust.velocity = {std::cos(phase) * 0.42f - movement.x * 0.15f,
                         0.30f + std::fabs(std::sin(phase)) * 0.48f,
                         std::sin(phase) * 0.42f - movement.z * 0.15f};
        dust.size = 0.055f + std::fabs(std::cos(phase * 1.7f)) * 0.09f;
        dust.lifetime = 0.65f + std::fabs(std::sin(phase * 1.2f)) * 0.65f;
        dust.dust = true;
        sandSprayParticles.push_back(dust);
    }
}

void EditorApp::Impl::UpdateSandSprayParticles() {
    const float dt = materialFrameDelta;
    for (SandParticle& particle : sandSprayParticles) {
        particle.age += dt;
        if (particle.dust) {
            const float drag = std::exp(-2.8f * dt);
            particle.velocity.x *= drag;
            particle.velocity.z *= drag;
            particle.velocity.y *= std::exp(-1.6f * dt);
            particle.velocity.y -= 2.4f * dt;
        } else {
            particle.velocity.y -= 9.81f * dt;
        }
        particle.position.x += particle.velocity.x * dt;
        particle.position.y += particle.velocity.y * dt;
        particle.position.z += particle.velocity.z * dt;

        const float ground = SampleTerrainHeight(
            particle.position.x, particle.position.z);
        if (particle.position.y <= ground) {
            if (!particle.dust &&
                pendingSandDeposits.size() < kMaxMaterialImpacts) {
                const float speed = std::sqrt(
                    particle.velocity.x * particle.velocity.x +
                    particle.velocity.y * particle.velocity.y +
                    particle.velocity.z * particle.velocity.z);
                pendingSandDeposits.push_back(
                    {{particle.position.x, ground, particle.position.z},
                     std::clamp(0.025f + speed * 0.018f, 0.02f, 0.12f),
                     0.24f});
            }
            particle.age = particle.lifetime;
        }
    }
    sandSprayParticles.erase(
        std::remove_if(sandSprayParticles.begin(), sandSprayParticles.end(),
                       [](const SandParticle& particle) {
                           return particle.age >= particle.lifetime;
                       }),
        sandSprayParticles.end());
}

void EditorApp::Impl::DeleteSelected() {
    if (selectionKind == 1 && selectedEntity >= 0 &&
        selectedEntity < static_cast<int>(entities.size())) {
        entities.erase(entities.begin() + selectedEntity);
        selectedEntity = -1;
        selectionKind = 0;
        SetStatus("Entity deleted.");
    } else if (selectionKind == 2) {
        terrain = Terrain{};
        selectionKind = 0;
        brushHitValid = false;
        SetStatus("Landscape deleted.");
    } else if (selectionKind == 3) {
        water = Water{};
        selectionKind = 0;
        SetStatus("Water deleted.");
    }
}

void EditorApp::Impl::DuplicateSelected() {
    if (selectionKind != 1 || selectedEntity < 0 ||
        selectedEntity >= static_cast<int>(entities.size()))
        return;
    Entity copy = entities[static_cast<size_t>(selectedEntity)];
    copy.name += " Copy";
    copy.position.x += 1.6f;
    copy.position.z += 1.2f;
    entities.push_back(std::move(copy));
    selectedEntity = static_cast<int>(entities.size()) - 1;
    SetStatus("Entity duplicated.");
}

void EditorApp::Impl::FocusSelected() {
    XMFLOAT3 center = {0.0f, 0.0f, 0.0f};
    float radius = 8.0f;
    if (selectionKind == 1 && selectedEntity >= 0 &&
        selectedEntity < static_cast<int>(entities.size())) {
        center = EntityCenter(entities[static_cast<size_t>(selectedEntity)]);
        if (entities[static_cast<size_t>(selectedEntity)].mesh)
            radius = std::max(2.0f, entities[static_cast<size_t>(selectedEntity)].mesh->radius);
    } else if (selectionKind == 2 && terrain.exists) {
        center = {0.0f, 0.0f, 0.0f};
        radius = std::max(terrain.size, terrain.depth) * 0.22f;
    } else if (selectionKind == 3 && water.exists) {
        center = {0.0f, water.level, 0.0f};
        radius = water.sizeX * 0.22f;
    }

    const float distance = radius * 3.2f + 4.0f;
    cameraPosition = {center.x, center.y + distance * 0.55f, center.z + distance};
    XMFLOAT3 direction = {center.x - cameraPosition.x, center.y - cameraPosition.y,
                          center.z - cameraPosition.z};
    const float length = std::sqrt(direction.x * direction.x + direction.y * direction.y +
                                   direction.z * direction.z);
    if (length > 0.001f) {
        direction.x /= length;
        direction.y /= length;
        direction.z /= length;
        cameraYaw = std::atan2(direction.x, direction.z);
        cameraPitch = std::asin(std::clamp(direction.y, -1.0f, 1.0f));
    }
    RecomputeCamera();
}

void EditorApp::Impl::ApplyTerrainBrush(float worldX, float worldZ, float deltaSeconds) {
    if (!terrain.exists || terrain.resolution < 2)
        return;
    cityGradeBaseHeights.clear();
    cityGradeApplied = false;

    const UINT res = terrain.resolution;
    const float halfX = terrain.size * 0.5f;
    const float halfZ = terrain.depth * 0.5f;
    const float stepX = terrain.size / static_cast<float>(res - 1);
    const float stepZ = terrain.depth / static_cast<float>(res - 1);
    const float radius = std::max(0.5f, brushRadius);
    const float dt = std::clamp(deltaSeconds, 1.0f / 240.0f, 1.0f / 20.0f);

    const int minX = std::clamp(static_cast<int>(std::floor((worldX - radius + halfX) / stepX)),
                                0, static_cast<int>(res) - 1);
    const int maxX = std::clamp(static_cast<int>(std::ceil((worldX + radius + halfX) / stepX)),
                                0, static_cast<int>(res) - 1);
    const int minZ = std::clamp(static_cast<int>(std::floor((worldZ - radius + halfZ) / stepZ)),
                                0, static_cast<int>(res) - 1);
    const int maxZ = std::clamp(static_cast<int>(std::ceil((worldZ + radius + halfZ) / stepZ)),
                                0, static_cast<int>(res) - 1);

    std::vector<float> snapshot;
    if (terrainTool == 2)
        snapshot = terrain.heights;

    for (int z = minZ; z <= maxZ; ++z) {
        for (int x = minX; x <= maxX; ++x) {
            const float wx = -halfX + static_cast<float>(x) * stepX;
            const float wz = -halfZ + static_cast<float>(z) * stepZ;
            const float dx = wx - worldX, dz = wz - worldZ;
            const float distance = std::sqrt(dx * dx + dz * dz);
            if (distance > radius)
                continue;

            const float falloff = 1.0f - distance / radius;
            const float weight = std::clamp(falloff * falloff * brushStrength * dt * 6.0f,
                                            0.0f, 1.0f);
            float& height = terrain.heights[static_cast<size_t>(z) * res + x];

            switch (terrainTool) {
            case 0: // raise
                height += weight * 2.4f;
                break;
            case 1: // lower
                height -= weight * 2.4f;
                break;
            case 2: { // smooth
                float sum = 0.0f;
                int count = 0;
                for (int oz = -1; oz <= 1; ++oz) {
                    for (int ox = -1; ox <= 1; ++ox) {
                        const int sx = std::clamp(x + ox, 0, static_cast<int>(res) - 1);
                        const int sz = std::clamp(z + oz, 0, static_cast<int>(res) - 1);
                        sum += snapshot[static_cast<size_t>(sz) * res + sx];
                        ++count;
                    }
                }
                height += (sum / static_cast<float>(count) - height) *
                          std::clamp(weight * 2.0f, 0.0f, 1.0f);
                break;
            }
            case 3: // flatten
                height += (flattenHeight - height) *
                          std::clamp(weight * 2.0f, 0.0f, 1.0f);
                break;
            default:
                break;
            }
            height = std::clamp(height, -100.0f, 200.0f);
        }
    }

    RebuildTerrainMesh();
}

void EditorApp::Impl::PaintWater(float worldX, float worldZ) {
    if (!water.exists)
        return;

    const UINT res = Water::paintResolution;
    const size_t texels = static_cast<size_t>(res) * res;
    if (water.paint.size() != texels)
        water.paint.assign(texels, XMFLOAT4{0.0f, 0.0f, 0.0f, 0.0f});

    const float worldWidth = terrain.exists ? terrain.size : 160.0f;
    const float worldDepth = terrain.exists ? terrain.depth : 160.0f;
    const float halfX = worldWidth * 0.5f;
    const float halfZ = worldDepth * 0.5f;
    const float stepX = worldWidth / static_cast<float>(res - 1);
    const float stepZ = worldDepth / static_cast<float>(res - 1);
    const float radius = std::max(0.5f, water.paintRadius);

    const int minX = std::clamp(static_cast<int>(std::floor((worldX - radius + halfX) / stepX)),
                                0, static_cast<int>(res) - 1);
    const int maxX = std::clamp(static_cast<int>(std::ceil((worldX + radius + halfX) / stepX)),
                                0, static_cast<int>(res) - 1);
    const int minZ = std::clamp(static_cast<int>(std::floor((worldZ - radius + halfZ) / stepZ)),
                                0, static_cast<int>(res) - 1);
    const int maxZ = std::clamp(static_cast<int>(std::ceil((worldZ + radius + halfZ) / stepZ)),
                                0, static_cast<int>(res) - 1);

    for (int z = minZ; z <= maxZ; ++z) {
        for (int x = minX; x <= maxX; ++x) {
            const float wx = -halfX + static_cast<float>(x) * stepX;
            const float wz = -halfZ + static_cast<float>(z) * stepZ;
            const float dx = wx - worldX, dz = wz - worldZ;
            const float distance = std::sqrt(dx * dx + dz * dz);
            if (distance > radius)
                continue;

            const float falloff = 1.0f - distance / radius;
            const float weight =
                std::clamp(falloff * falloff * water.paintStrength, 0.0f, 1.0f);
            XMFLOAT4& texel = water.paint[static_cast<size_t>(z) * res + x];
            texel.x += (water.paintColor.x - texel.x) * weight;
            texel.y += (water.paintColor.y - texel.y) * weight;
            texel.z += (water.paintColor.z - texel.z) * weight;
            texel.w = std::clamp(texel.w + weight * 0.9f, 0.0f, 1.0f);
        }
    }
    water.paintDirty = true;
}

// Terrain texture paint ---------------------------------------------------
bool EditorApp::Impl::UpdateTerrainPaintTexture() {
    if (!terrain.exists)
        return false;

    const UINT resolution = terrain.paintResolution;
    const size_t texels = static_cast<size_t>(resolution) * resolution;
    if (terrain.paint.size() != texels) {
        terrain.paint.assign(texels, XMFLOAT4{1.0f, 0.0f, 0.0f, 0.0f});
        terrain.paintDirty = true;
    }

    if (!terrainPaintTexture || resolution != terrainPaintResolution) {
        if (terrainPaintUpload && terrainPaintMapped) {
            terrainPaintUpload->Unmap(0, nullptr);
            terrainPaintMapped = nullptr;
        }
        terrainPaintTexture.Reset();
        terrainPaintUpload.Reset();
        terrainPaintResolution = resolution;

        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = resolution;
        desc.Height = resolution;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        HRESULT hr = gpu.device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&terrainPaintTexture));
        if (FAILED(hr)) {
            error = "terrain paint texture creation failed";
            return false;
        }

        terrainPaintRowPitch = (resolution * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                               ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        const UINT64 uploadSize = static_cast<UINT64>(terrainPaintRowPitch) * resolution;
        if (!CreateUploadResource(gpu.device, uploadSize, terrainPaintUpload, &terrainPaintMapped)) {
            error = "terrain paint upload buffer creation failed";
            return false;
        }

        terrainPaintFootprint = {};
        terrainPaintFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        terrainPaintFootprint.Footprint.Width = resolution;
        terrainPaintFootprint.Footprint.Height = resolution;
        terrainPaintFootprint.Footprint.Depth = 1;
        terrainPaintFootprint.Footprint.RowPitch = terrainPaintRowPitch;

        D3D12_CPU_DESCRIPTOR_HANDLE cpu;
        D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle;
        if (!AllocateSrv(cpu, gpuHandle)) {
            error = "terrain paint SRV allocation failed";
            return false;
        }
        terrainPaintSrvGpu = gpuHandle;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        gpu.device->CreateShaderResourceView(terrainPaintTexture.Get(), &srv, cpu);

        terrainPaintUploaded = false;
        terrain.paintDirty = true;
    }

    if (!terrainPaintMapped)
        return false;
    if (!terrain.paintDirty && terrainPaintUploaded)
        return false;

    unsigned char* destination = static_cast<unsigned char*>(terrainPaintMapped);
    for (UINT z = 0; z < resolution; ++z) {
        unsigned char* row = destination + static_cast<size_t>(z) * terrainPaintRowPitch;
        for (UINT x = 0; x < resolution; ++x) {
            const XMFLOAT4& c = terrain.paint[static_cast<size_t>(z) * resolution + x];
            row[x * 4 + 0] = static_cast<unsigned char>(std::clamp(c.x, 0.0f, 1.0f) * 255.0f);
            row[x * 4 + 1] = static_cast<unsigned char>(std::clamp(c.y, 0.0f, 1.0f) * 255.0f);
            row[x * 4 + 2] = static_cast<unsigned char>(std::clamp(c.z, 0.0f, 1.0f) * 255.0f);
            row[x * 4 + 3] = static_cast<unsigned char>(std::clamp(c.w, 0.0f, 1.0f) * 255.0f);
        }
    }
    terrainPaintPending = true;
    terrain.paintDirty = false;
    return true;
}

void EditorApp::Impl::ProcessTerrainPaintTexture(ID3D12GraphicsCommandList* cmd) {
    if (!terrainPaintPending || !terrainPaintTexture)
        return;

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = terrainPaintTexture.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (terrainPaintUploaded) {
        barrier.Transition.StateBefore =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1, &barrier);
    }

    D3D12_TEXTURE_COPY_LOCATION destination = {};
    destination.pResource = terrainPaintTexture.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    destination.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION source = {};
    source.pResource = terrainPaintUpload.Get();
    source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    source.PlacedFootprint = terrainPaintFootprint;
    cmd->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter =
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    cmd->ResourceBarrier(1, &barrier);

    terrainPaintUploaded = true;
    terrainPaintPending = false;
}

void EditorApp::Impl::PaintTerrain(float worldX, float worldZ) {
    if (!terrain.exists)
        return;

    const UINT res = terrain.paintResolution;
    const size_t texels = static_cast<size_t>(res) * res;
    if (terrain.paint.size() != texels)
        terrain.paint.assign(texels, XMFLOAT4{1.0f, 0.0f, 0.0f, 0.0f});

    const float halfX = terrain.size * 0.5f;
    const float halfZ = terrain.depth * 0.5f;
    const float stepX = terrain.size / static_cast<float>(res - 1);
    const float stepZ = terrain.depth / static_cast<float>(res - 1);
    const float radius = std::max(
        terrain.paintRadius, std::max(stepX, stepZ) * 0.72f);

    const int minX = std::clamp(static_cast<int>(std::floor((worldX - radius + halfX) / stepX)),
                                0, static_cast<int>(res) - 1);
    const int maxX = std::clamp(static_cast<int>(std::ceil((worldX + radius + halfX) / stepX)),
                                0, static_cast<int>(res) - 1);
    const int minZ = std::clamp(static_cast<int>(std::floor((worldZ - radius + halfZ) / stepZ)),
                                0, static_cast<int>(res) - 1);
    const int maxZ = std::clamp(static_cast<int>(std::ceil((worldZ + radius + halfZ) / stepZ)),
                                0, static_cast<int>(res) - 1);

    XMFLOAT3 layerColor = {1.0f, 0.0f, 0.0f};
    switch (terrain.paintLayer) {
        case 0: layerColor = {1.0f, 0.0f, 0.0f}; break;
        case 1: layerColor = {0.0f, 1.0f, 0.0f}; break;
        case 2: layerColor = {0.0f, 0.0f, 1.0f}; break;
    }

    for (int z = minZ; z <= maxZ; ++z) {
        for (int x = minX; x <= maxX; ++x) {
            const float wx = -halfX + static_cast<float>(x) * stepX;
            const float wz = -halfZ + static_cast<float>(z) * stepZ;
            const float dx = wx - worldX, dz = wz - worldZ;
            const float distance = std::sqrt(dx * dx + dz * dz);
            if (distance > radius)
                continue;

            const float falloff = 1.0f - distance / radius;
            const float weight = std::clamp(falloff * falloff * terrain.paintStrength, 0.0f, 1.0f);
            XMFLOAT4& texel = terrain.paint[static_cast<size_t>(z) * res + x];
            
            texel.x += (layerColor.x - texel.x) * weight;
            texel.y += (layerColor.y - texel.y) * weight;
            texel.z += (layerColor.z - texel.z) * weight;
            const float total = texel.x + texel.y + texel.z;
            if (total > 1e-5f) {
                texel.x /= total;
                texel.y /= total;
                texel.z /= total;
            }
            texel.w += (1.0f - texel.w) * weight;
        }
    }
    terrain.paintDirty = true;
}

void EditorApp::Impl::UpdateWaterInteractions(uint32_t frameIndex) {
    if (frameIndex >= kFrameCount || !waterInteractionMapped[frameIndex])
        return;

    WaterInteractionCB cb = {};
    UINT count = 0;
    const float elapsed = std::clamp(
        time - previousWaterInteractionTime, 1.0f / 240.0f, 1.0f / 20.0f);
    if (water.exists) {
        if (waterSplashRequested) {
            if (WaterSurfaceExposedAt(cameraPosition.x, cameraPosition.z)) {
                cb.centers[count] =
                    {cameraPosition.x, water.level, cameraPosition.z, 2.4f};
                cb.params[count] = {2.2f, 1.0f, time * 1.7f, 1.0f};
                ++count;
            }
            waterSplashRequested = false;
        }

        for (const MaterialImpact& impact : pendingWaterImpacts) {
            if (count >= kMaxWaterInteractions)
                break;
            const float dx = impact.position.x - cameraPosition.x;
            const float dz = impact.position.z - cameraPosition.z;
            if (dx * dx + dz * dz >
                kSimulationActiveRadius * kSimulationActiveRadius)
                continue;
            if (!WaterSurfaceExposedAt(impact.position.x, impact.position.z,
                                       impact.source))
                continue;
            cb.centers[count] = {impact.position.x, water.level,
                                 impact.position.z, impact.radius};
            cb.params[count] = {impact.strength, 1.0f,
                                time * 1.7f + static_cast<float>(count), 1.0f};
            ++count;
        }

        for (Entity& entity : entities) {
            if (!entity.mesh)
                continue;

            const XMFLOAT3 center = EntityCenter(entity);
            const XMFLOAT3 delta = entity.hasPreviousWaterCenter
                                       ? XMFLOAT3{
                                             center.x - entity.previousWaterCenter.x,
                                             center.y - entity.previousWaterCenter.y,
                                             center.z - entity.previousWaterCenter.z}
                                       : XMFLOAT3{};
            entity.previousWaterCenter = center;
            entity.hasPreviousWaterCenter = true;

            if (!entity.visible || entity.mesh->indexCount == 0)
                continue;
            const float dx = center.x - cameraPosition.x;
            const float dz = center.z - cameraPosition.z;
            if (dx * dx + dz * dz >
                kSimulationActiveRadius * kSimulationActiveRadius)
                continue;

            const float scale = std::max({std::fabs(entity.scale.x),
                                          std::fabs(entity.scale.y),
                                          std::fabs(entity.scale.z)});
            const float radius = std::max(0.4f, entity.mesh->radius * scale * 1.02f);
            const float contactWidth =
                std::max(0.05f, (entity.mesh->boundsMax.x - entity.mesh->boundsMin.x) *
                                    std::fabs(entity.scale.x));
            const float contactDepth =
                std::max(0.05f, (entity.mesh->boundsMax.z - entity.mesh->boundsMin.z) *
                                    std::fabs(entity.scale.z));
            const float contactArea = contactWidth * contactDepth;
            const float contactRadius = std::max(0.25f, std::sqrt(contactArea) * 0.5f);
            const float bottom = center.y - radius;
            const float top = center.y + radius;

            if (bottom > water.level || top < water.level - 4.0f)
                continue;

            const float movement = std::sqrt(delta.x * delta.x + delta.y * delta.y +
                                             delta.z * delta.z);
            if (movement <= 0.001f || count >= kMaxWaterInteractions - 1)
                continue;

            const float speed = movement / elapsed;
            const float kineticEnergy = contactArea * speed * speed;
            const bool forcefulImpact = speed >= 1.2f;
            const float impulse = forcefulImpact
                                      ? std::clamp(0.12f +
                                                       std::sqrt(kineticEnergy) * 0.12f,
                                                   0.12f, 3.2f)
                                      : std::min(0.10f, speed * 0.08f);
            if (!WaterSurfaceExposedAt(center.x, center.z, &entity))
                continue;

            cb.centers[count] = {center.x, water.level, center.z,
                                 contactRadius};
            const float foamStrength = forcefulImpact
                                           ? std::clamp(kineticEnergy * 0.002f,
                                                        0.2f, 1.0f)
                                           : 0.10f;
            cb.params[count] = {impulse, foamStrength,
                                time * 1.7f + static_cast<float>(count), 0.0f};
            ++count;
        }

        const float dx = cameraPosition.x - previousWaterCameraPosition.x;
        const float dy = cameraPosition.y - previousWaterCameraPosition.y;
        const float dz = cameraPosition.z - previousWaterCameraPosition.z;
        const float movement = hasPreviousWaterCameraPosition
                                   ? std::sqrt(dx * dx + dy * dy + dz * dz)
                                   : 0.0f;
        const float speed = movement / elapsed;
        const bool cameraNearSurface =
            cameraPosition.y <= water.level + 3.0f &&
            cameraPosition.y >= water.level - 3.0f;
        if (cameraNearSurface && movement > 0.001f &&
            count < kMaxWaterInteractions &&
            WaterSurfaceExposedAt(cameraPosition.x, cameraPosition.z)) {
            cb.centers[count] = {cameraPosition.x, water.level, cameraPosition.z, 1.8f};
            const float impulse = std::clamp(speed * 0.3f, 0.05f, 1.8f);
            cb.params[count] = {impulse, std::clamp(impulse * 0.8f, 0.15f, 1.0f),
                                time * 1.7f, 0.0f};
            ++count;
        }
    }
    pendingWaterImpacts.clear();

    cb.countInfo = {static_cast<float>(count), 0.0f, 0.0f, 0.0f};
    std::memcpy(waterInteractionMapped[frameIndex], &cb, sizeof(cb));
    previousWaterCameraPosition = cameraPosition;
    hasPreviousWaterCameraPosition = true;
    previousWaterInteractionTime = time;
}

void EditorApp::Impl::UpdateSandInteractions(uint32_t frameIndex) {
    if (frameIndex >= kFrameCount || !sandInteractionMapped[frameIndex])
        return;

    WaterInteractionCB cb = {};
    UINT count = 0;
    auto sandWeightAt = [&](float worldX, float worldZ) {
        const UINT resolution = terrain.paintResolution;
        if (!terrain.exists || terrain.size <= 0.0f ||
            terrain.paint.size() != static_cast<size_t>(resolution) * resolution)
            return 0.0f;
        const float u = worldX / terrain.size + 0.5f;
        const float v = worldZ / terrain.depth + 0.5f;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
            return 0.0f;

        const float x = u * static_cast<float>(resolution - 1);
        const float z = v * static_cast<float>(resolution - 1);
        const UINT x0 = static_cast<UINT>(x);
        const UINT z0 = static_cast<UINT>(z);
        const UINT x1 = std::min(x0 + 1, resolution - 1);
        const UINT z1 = std::min(z0 + 1, resolution - 1);
        const float tx = x - static_cast<float>(x0);
        const float tz = z - static_cast<float>(z0);
        auto sample = [&](UINT sx, UINT sz) {
            const XMFLOAT4& texel =
                terrain.paint[static_cast<size_t>(sz) * resolution + sx];
            return texel.z * texel.w;
        };
        const float top = sample(x0, z0) * (1.0f - tx) + sample(x1, z0) * tx;
        const float bottom = sample(x0, z1) * (1.0f - tx) + sample(x1, z1) * tx;
        return top * (1.0f - tz) + bottom * tz;
    };

    const XMFLOAT3 cameraDelta = hasPreviousSandCameraPosition
        ? XMFLOAT3{cameraPosition.x - previousSandCameraPosition.x,
                   cameraPosition.y - previousSandCameraPosition.y,
                   cameraPosition.z - previousSandCameraPosition.z}
        : XMFLOAT3{};
    const float cameraMovement = std::sqrt(
        cameraDelta.x * cameraDelta.x + cameraDelta.y * cameraDelta.y +
        cameraDelta.z * cameraDelta.z);
    const float cameraGround = SampleTerrainHeight(cameraPosition.x, cameraPosition.z);
    const bool cameraNearGround = cameraPosition.y >= cameraGround - 0.5f &&
                                  cameraPosition.y <= cameraGround + 2.5f;
    if (cameraNearGround && cameraMovement > 0.001f &&
        sandWeightAt(cameraPosition.x, cameraPosition.z) > 0.2f) {
        cb.centers[count] = {cameraPosition.x, cameraGround, cameraPosition.z, 0.35f};
        cb.params[count] = {0.80f, 0.0f, 0.0f, 0.0f};
        ++count;
    }
    previousSandCameraPosition = cameraPosition;
    hasPreviousSandCameraPosition = true;

    for (Entity& entity : entities) {
        if (!entity.mesh) {
            entity.hasSandContact = false;
            continue;
        }
        const XMFLOAT3 currentPosition = entity.position;
        const XMFLOAT3 delta = entity.hasPreviousSandPosition
            ? XMFLOAT3{currentPosition.x - entity.previousSandPosition.x,
                       currentPosition.y - entity.previousSandPosition.y,
                       currentPosition.z - entity.previousSandPosition.z}
            : XMFLOAT3{};
        entity.previousSandPosition = currentPosition;
        entity.hasPreviousSandPosition = true;

        if (!entity.visible || entity.mesh->indexCount == 0) {
            entity.hasSandContact = false;
            continue;
        }
        if (count >= kMaxWaterInteractions)
            continue;
        const float movement = std::sqrt(delta.x * delta.x + delta.y * delta.y +
                                         delta.z * delta.z);

        const XMFLOAT3 entityCenter = EntityCenter(entity);
        const float worldX = entityCenter.x;
        const float worldZ = entityCenter.z;
        const float cameraOffsetX = worldX - cameraPosition.x;
        const float cameraOffsetZ = worldZ - cameraPosition.z;
        if (cameraOffsetX * cameraOffsetX + cameraOffsetZ * cameraOffsetZ >
            kSimulationActiveRadius * kSimulationActiveRadius) {
            entity.hasSandContact = false;
            continue;
        }
        if (sandWeightAt(worldX, worldZ) <= 0.2f) {
            entity.hasSandContact = false;
            continue;
        }
        const float ground = SampleTerrainHeight(worldX, worldZ);
        const float scaleY = std::fabs(entity.scale.y);
        const float boundsBottom =
            entity.position.y + entity.mesh->boundsMin.y * scaleY;
        const float boundsTop =
            entity.position.y + entity.mesh->boundsMax.y * scaleY;
        if (boundsBottom > ground + 0.85f || boundsTop < ground - 0.5f) {
            entity.hasSandContact = false;
            continue;
        }

        const float contactWidth =
            std::max(0.05f, (entity.mesh->boundsMax.x - entity.mesh->boundsMin.x) *
                                std::fabs(entity.scale.x));
        const float contactDepth =
            std::max(0.05f, (entity.mesh->boundsMax.z - entity.mesh->boundsMin.z) *
                                std::fabs(entity.scale.z));
        const float contactArea = contactWidth * contactDepth;
        const float yaw = XMConvertToRadians(entity.rotation.y);
        const float halfWidth = std::max(
            0.15f, 0.5f * (contactWidth * std::fabs(std::cos(yaw)) +
                           contactDepth * std::fabs(std::sin(yaw))));
        const float halfDepth = std::max(
            0.15f, 0.5f * (contactDepth * std::fabs(std::cos(yaw)) +
                           contactWidth * std::fabs(std::sin(yaw))));

        if (movement <= 0.001f) {
            if (entity.hasSandContact || boundsBottom > ground + 0.1f)
                continue;
            entity.hasSandContact = true;
            cb.centers[count] = {worldX, ground, worldZ, 0.35f};
            cb.params[count] = {0.56f, halfWidth, halfDepth, 0.0f};
            ++count;
            continue;
        }
        entity.hasSandContact = boundsBottom <= ground + 0.1f;

        const float areaScale = std::clamp(std::sqrt(contactArea), 0.5f, 2.0f);
        const bool scoopingSand =
            entity.hasMaterialContainer &&
            entity.materialContainer.containedType == ContainedType::Sand;
        if (scoopingSand) {
            const float horizontalMovement =
                std::sqrt(delta.x * delta.x + delta.z * delta.z);
            if (horizontalMovement > 0.001f &&
                boundsBottom <= ground + 0.25f &&
                entity.materialContainer.fillAmount <
                    entity.materialContainer.capacity) {
                const float strength =
                    std::clamp(0.80f + horizontalMovement * 0.8f,
                               0.80f, 1.2f);
                const float scoopedAmount =
                    horizontalMovement * contactWidth * 0.12f;
                entity.materialContainer.fillAmount = std::min(
                    entity.materialContainer.capacity,
                    entity.materialContainer.fillAmount + scoopedAmount);
                cb.centers[count] = {
                    worldX, ground, worldZ,
                    std::clamp(contactWidth * 0.65f, 0.35f, 1.5f)};
                cb.params[count] = {strength, halfWidth, halfDepth, 1.0f};
                ++count;
                EmitSandSpray(
                    {worldX, ground, worldZ}, halfWidth, halfDepth, delta,
                    std::clamp(horizontalMovement * 2.5f, 0.2f, 1.0f),
                    time + worldX * 0.31f + worldZ * 0.17f);
                continue;
            }
        }

        const float strength =
            std::clamp(0.78f + movement * 0.18f * areaScale,
                       0.78f, 1.2f);
        cb.centers[count] = {worldX, ground, worldZ, 0.35f};
        cb.params[count] = {strength, halfWidth, halfDepth, 0.0f};
        ++count;
        if (movement > 0.001f) {
            EmitSandSpray(
                {worldX, ground, worldZ}, halfWidth, halfDepth, delta,
                std::clamp(movement * 2.5f, 0.2f, 1.0f),
                time + worldX * 0.31f + worldZ * 0.17f);
        }
    }

    for (const MaterialImpact& deposit : pendingSandDeposits) {
        if (count >= kMaxWaterInteractions)
            break;
        const float dx = deposit.position.x - cameraPosition.x;
        const float dz = deposit.position.z - cameraPosition.z;
        if (dx * dx + dz * dz >
            kSimulationActiveRadius * kSimulationActiveRadius)
            continue;
        if (sandWeightAt(deposit.position.x, deposit.position.z) <= 0.2f)
            continue;
        cb.centers[count] = {deposit.position.x, deposit.position.y,
                             deposit.position.z, deposit.radius};
        cb.params[count] = {deposit.strength, 0.0f, 0.0f, 2.0f};
        ++count;
    }
    pendingSandDeposits.clear();

    cb.countInfo = {static_cast<float>(count), 0.0f, 0.0f, 0.0f};
    std::memcpy(sandInteractionMapped[frameIndex], &cb, sizeof(cb));
}

// ============================================================================
// Picking and camera
// ============================================================================
XMFLOAT3 EditorApp::Impl::EntityCenter(const Entity& entity) const {
    if (!entity.mesh)
        return {entity.position.x, entity.position.y + entity.scale.y,
                entity.position.z};
    const XMMATRIX world = MakeWorldMatrix(entity.position, entity.rotation, entity.scale);
    XMFLOAT3 center;
    XMStoreFloat3(&center, XMVector3TransformCoord(XMLoadFloat3(&entity.mesh->center), world));
    return center;
}

int EditorApp::Impl::PickEntity(const XMFLOAT3& origin, const XMFLOAT3& direction) const {
    int best = -1;
    float bestT = std::numeric_limits<float>::max();
    for (size_t i = 0; i < entities.size(); ++i) {
        const Entity& entity = entities[i];
        if (!entity.visible)
            continue;
        float t = 0.0f;
        if (entity.mesh) {
            const float scale = std::max({std::fabs(entity.scale.x),
                                          std::fabs(entity.scale.y),
                                          std::fabs(entity.scale.z), 0.05f});
            const float radius = std::max(0.35f, entity.mesh->radius * scale * 1.05f);
            if (RaySphere(origin, direction, EntityCenter(entity), radius, t) && t < bestT) {
                bestT = t;
                best = static_cast<int>(i);
            }
        } else {
            XMFLOAT3 center = entity.position;
            center.y += 0.6f;
            if (RaySphere(origin, direction, center, std::max(0.5f, entity.audioRadius), t) &&
                t < bestT) {
                bestT = t;
                best = static_cast<int>(i);
            }
        }
    }
    return best;
}

bool EditorApp::Impl::ScreenRay(ImVec2 canvasMin, ImVec2 canvasSize,
                                XMFLOAT3& origin, XMFLOAT3& direction) const {
    if (canvasSize.x < 1.0f || canvasSize.y < 1.0f)
        return false;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Convert the cursor from ImGui display coordinates into render target
    // pixels and build the NDC strictly relative to the rect the GPU
    // actually rasterises (renderRect). Fall back to the logical canvas
    // only when the physical rect has not been established yet.
    const float rectX = renderRectW > 1.0f ? renderRectX : canvasMin.x;
    const float rectY = renderRectH > 1.0f ? renderRectY : canvasMin.y;
    const float rectW = renderRectW > 1.0f ? renderRectW : canvasSize.x;
    const float rectH = renderRectH > 1.0f ? renderRectH : canvasSize.y;
    const float mouseX =
        renderRectW > 1.0f ? mouse.x * displayToRenderX : mouse.x;
    const float mouseY =
        renderRectH > 1.0f ? mouse.y * displayToRenderY : mouse.y;
    const float ndcX = ((mouseX - rectX) / rectW) * 2.0f - 1.0f;
    const float ndcY = 1.0f - ((mouseY - rectY) / rectH) * 2.0f;
    const XMMATRIX inverse = XMLoadFloat4x4(&invViewProj);
    const XMVECTOR nearPoint =
        XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 0.0f, 1.0f), inverse);
    const XMVECTOR farPoint =
        XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 1.0f, 1.0f), inverse);
    XMStoreFloat3(&origin, nearPoint);
    XMFLOAT3 farPosition;
    XMStoreFloat3(&farPosition, farPoint);
    direction = {farPosition.x - origin.x, farPosition.y - origin.y,
                 farPosition.z - origin.z};
    const float length = std::sqrt(direction.x * direction.x + direction.y * direction.y +
                                   direction.z * direction.z);
    if (length < 0.0001f)
        return false;
    direction.x /= length;
    direction.y /= length;
    direction.z /= length;
    return true;
}

void EditorApp::Impl::RecomputeCamera() {
    // Aspect of the exact rectangle the GPU rasterises, so the projection
    // can never disagree with the D3D viewport (even under non-uniform DPI).
    const float aspect = (renderRectW > 1.0f && renderRectH > 1.0f)
                             ? renderRectW / renderRectH
                             : (viewportW > 1.0f && viewportH > 1.0f)
                                   ? viewportW / viewportH
                                   : (height > 0 ? static_cast<float>(width) / height
                                                 : 1.777f);
    cameraPitch = std::clamp(cameraPitch, -1.45f, 1.45f);

    const XMFLOAT3 forward = ForwardFromAngles(cameraYaw, cameraPitch);
    const XMVECTOR eye = XMLoadFloat3(&cameraPosition);
    const XMVECTOR target = XMVectorAdd(eye, XMVectorSet(forward.x, forward.y, forward.z, 0.0f));
    const XMMATRIX view = XMMatrixLookAtLH(eye, target, XMVectorSet(0, 1, 0, 0));
    const XMMATRIX projection =
        XMMatrixPerspectiveFovLH(cameraFov, aspect, 0.1f, 10000.0f);
    const XMMATRIX vp = view * projection;

    XMStoreFloat4x4(&viewMatrix, view);
    XMStoreFloat4x4(&projMatrix, projection);
    XMStoreFloat4x4(&viewProj, vp);
    XMStoreFloat4x4(&invViewProj, XMMatrixInverse(nullptr, vp));
}

// ============================================================================
// Menu, outliner, inspector panels
// ============================================================================
void EditorApp::Impl::DrawMenuBar() {
    if (!ImGui::BeginMainMenuBar())
        return;

    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Scene", "Ctrl+N"))
            NewScene();
        ImGui::Separator();
        if (ImGui::MenuItem("Save Scene (.AGSC)")) {
            fs::path scenePath;
            if (SelectScenePath(hwnd, true, scenePath))
                SaveSceneToPath(scenePath);
        }
        if (ImGui::MenuItem("Load Scene (.AGSC)")) {
            fs::path scenePath;
            if (SelectScenePath(hwnd, false, scenePath))
                LoadSceneFromPath(scenePath);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Exit"))
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, selectionKind == 1))
            DuplicateSelected();
        if (ImGui::MenuItem("Delete", "Del", false, selectionKind != 0))
            DeleteSelected();
        if (ImGui::MenuItem("Focus Selected", "F", false, selectionKind != 0))
            FocusSelected();
        ImGui::Separator();
        if (ImGui::MenuItem("Add Cube"))
            AddPrimitiveCube();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Outliner", nullptr, &showOutliner);
        ImGui::MenuItem("Inspector / Tools", nullptr, &showRight);
        ImGui::MenuItem("Content Browser", nullptr, &showBottom);
        ImGui::MenuItem("Show Grid", nullptr, &showGrid);
        ImGui::MenuItem("World Partition Grid", "F2", &showWorldPartitionGrid);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Landscape")) {
        if (ImGui::MenuItem("Create / Regenerate"))
            GenerateTerrain(terrain.resolution ? terrain.resolution : 513,
                            terrain.size > 0.0f ? terrain.size : 5000.0f,
                            terrainAmplitude, terrainFrequency,
                            static_cast<UINT>(terrainSeed), terrain.depth);
        if (ImGui::MenuItem("Sculpt Mode", nullptr, &sculptMode))
            selectionKind = sculptMode ? 2 : selectionKind;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Water")) {
        if (ImGui::MenuItem("Create Water"))
            CreateWater();
        if (ImGui::MenuItem("Delete Water", nullptr, false, water.exists)) {
            water = Water{};
            if (selectionKind == 3)
                selectionKind = 0;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("About AG3D"))
            showAbout = true;
        ImGui::EndMenu();
    }

    char fpsText[64];
    snprintf(fpsText, sizeof(fpsText), "%.0f FPS  |  %.1f ms", fps,
             fps > 0.0f ? 1000.0f / fps : 0.0f);
    const float textWidth = ImGui::CalcTextSize(fpsText).x;
    ImGui::SameLine(ImGui::GetWindowWidth() - textWidth - 16.0f);
    ImGui::TextDisabled("%s", fpsText);

    ImGui::EndMainMenuBar();
}

void EditorApp::Impl::DrawOutliner(const ImVec2& pos, const ImVec2& size) {
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!ImGui::Begin("Outliner", nullptr, flags)) {
        ImGui::End();
        return;
    }

    ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.28f, 1.0f), "SCENE");
    if (ImGui::Selectable("Landscape", selectionKind == 2))
        selectionKind = terrain.exists ? 2 : selectionKind;
    if (ImGui::Selectable("Water", selectionKind == 3))
        selectionKind = water.exists ? 3 : selectionKind;
    if (ImGui::Selectable("(Clear selection)", selectionKind == 0))
        selectionKind = 0;

    ImGui::Separator();
    ImGui::TextDisabled("ENTITIES (%d)", static_cast<int>(entities.size()));

    if (ImGui::Button("Add")) {
        ImGui::OpenPopup("add_entity");
    }
    ImGui::SameLine();
    if (ImGui::Button("Duplicate"))
        DuplicateSelected();
    ImGui::SameLine();
    if (ImGui::Button("Delete"))
        DeleteSelected();

    if (ImGui::BeginPopup("add_entity")) {
        if (ImGui::MenuItem("Cube")) {
            AddModelEntity((assetRoot / "Models" / "crate.obj").string(), {0, 0, 0});
        }
        if (ImGui::MenuItem("Tree")) {
            AddModelEntity((assetRoot / "Models" / "tree_canopy.obj").string(), {0, 0, 0});
        }
        if (ImGui::MenuItem("Rock")) {
            AddModelEntity((assetRoot / "Models" / "rock.obj").string(), {0, 0, 0});
        }
        if (ImGui::MenuItem("Pillar")) {
            AddModelEntity((assetRoot / "Models" / "pillar.obj").string(), {0, 0, 0});
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Audio Emitter")) {
            AddAudioEntity((assetRoot / "Audio" / "beep.wav").string(),
                           {cameraPosition.x, 0.0f, cameraPosition.z});
        }
        ImGui::EndPopup();
    }

    ImGui::BeginChild("##entity_list", ImVec2(0, 0), ImGuiChildFlags_None);
    for (size_t i = 0; i < entities.size(); ++i) {
        Entity& entity = entities[i];
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Checkbox("##visible", &entity.visible)) {
        }
        ImGui::SameLine();
        const bool selected = selectionKind == 1 && selectedEntity == static_cast<int>(i);
        if (ImGui::Selectable(entity.name.c_str(), selected)) {
            selectedEntity = static_cast<int>(i);
            selectionKind = 1;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\n%s", entity.kind.c_str(),
                              entity.sourcePath.empty() ? "(no source)" : entity.sourcePath.c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::End();
}

void EditorApp::Impl::DrawRightPanel(const ImVec2& pos, const ImVec2& size) {
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!ImGui::Begin("InspectorPanel", nullptr, flags)) {
        ImGui::End();
        return;
    }

    if (ImGui::BeginTabBar("##right_tabs")) {
        if (ImGui::BeginTabItem("Inspector")) {
            DrawInspectorTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Landscape")) {
            DrawLandscapeTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Water")) {
            DrawWaterTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("City / Roads")) {
            DrawCityRoadTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("ReHuman")) {
            if (!reHumanPanel) {
                reHumanPanel = CreateReHumanPanelState();
                SetReHumanPanelOutputDirectory(*reHumanPanel,
                                               (assetRoot / "Models").string());
                // Point to the GLB base human folder (sculpted meshes)
                SetReHumanPanelBaseTemplatePath(*reHumanPanel,
                                                (assetRoot / "ReHuman Base").string());
            }
            if (DrawReHumanPanel(*reHumanPanel)) {
                auto character = GetReHumanCharacter(*reHumanPanel);
                if (character && character->IsBuilt()) {
                    const XMFLOAT3 forward = ForwardFromAngles(cameraYaw, cameraPitch);
                    const XMFLOAT3 position = {
                        cameraPosition.x + forward.x * 3.0f, 0.0f,
                        cameraPosition.z + forward.z * 3.0f};
                    AddReHumanEntity(character, position);
                    SetStatus("ReHuman created: " + character->Descriptor().name);
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
}

void EditorApp::Impl::DrawInspectorTab() {
    if (selectionKind == 0 || (selectionKind == 1 &&
                               (selectedEntity < 0 ||
                                selectedEntity >= static_cast<int>(entities.size())))) {
        ImGui::TextWrapped("Nothing selected.");
        ImGui::Separator();
        ImGui::TextWrapped("Camera: WASD + right mouse look, Q/E up and down, wheel to zoom, "
                           "middle mouse to pan.");
        ImGui::TextWrapped("Select an entity in the viewport or outliner. Drag models from "
                           "the Content Browser into the scene.");
        ImGui::Separator();
        ImGui::Text("Entities: %d", static_cast<int>(entities.size()));
        if (terrain.exists)
            ImGui::Text("Landscape: %u x %u (%.0f x %.0f m)",
                        terrain.resolution, terrain.resolution,
                        terrain.size, terrain.depth);
        if (water.exists)
            ImGui::Text("Water level: %.2f", water.level);
        return;
    }

    if (selectionKind == 1) {
        Entity& entity = entities[static_cast<size_t>(selectedEntity)];
        ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.28f, 1.0f), "%s", entity.name.c_str());
        ImGui::TextDisabled("%s  |  %s", entity.kind.c_str(),
                            entity.sourcePath.empty() ? "built-in" : FileName(fs::path(entity.sourcePath)).c_str());
        ImGui::Separator();
        ImGui::TextDisabled("TRANSFORM");

        if (ImGui::DragFloat3("Position", &entity.position.x, 0.05f)) {
        }
        if (ImGui::DragFloat3("Rotation", &entity.rotation.x, 0.5f)) {
        }
        if (ImGui::DragFloat3("Scale", &entity.scale.x, 0.02f, 0.02f, 100.0f)) {
        }
        if (ImGui::Button("Snap to ground")) {
            entity.position.y = SampleTerrainHeight(entity.position.x, entity.position.z);
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset transform")) {
            entity.rotation = {0, 0, 0};
            entity.scale = {1, 1, 1};
        }

        ImGui::Separator();
        ImGui::TextDisabled("MATERIAL");
        ImGui::ColorEdit4("Tint", &entity.tint.x);

        if (entity.kind == "Audio") {
            ImGui::SliderFloat("Emitter radius", &entity.audioRadius, 0.5f, 30.0f);
        } else {
            if (!entity.albedoPath.empty())
                ImGui::TextWrapped("Albedo: %s", FileName(fs::path(entity.albedoPath)).c_str());
            else
                ImGui::TextDisabled("Albedo: vertex colours / white");

            const bool textureSelected =
                !selectedAssetPath.empty() &&
                ClassifyExtension(fs::path(selectedAssetPath).extension().string()) ==
                    AssetType::Texture;
            ImGui::BeginDisabled(!textureSelected);
            if (ImGui::Button("Use selected texture")) {
                entity.albedoPath = selectedAssetPath;
                LoadTexture(entity.albedoPath, 1024);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Clear texture")) {
                entity.albedoPath.clear();
            }
        }

        ImGui::Separator();
        ImGui::TextDisabled("PHYSICS COMPONENTS");
        ImGui::BeginDisabled(!entity.mesh);
        if (ImGui::Checkbox("MaterialContainer", &entity.hasMaterialContainer) &&
            entity.hasMaterialContainer) {
            entity.materialContainer = MaterialContainer{};
            if (!CreateMaterialContainerVisuals())
                entity.hasMaterialContainer = false;
        }
        ImGui::EndDisabled();
        if (entity.hasMaterialContainer && entity.mesh) {
            MaterialContainer& container = entity.materialContainer;
            ImGui::DragFloat("Capacity", &container.capacity, 0.1f, 0.01f, 100000.0f);
            container.capacity = std::clamp(container.capacity, 0.01f, 100000.0f);
            container.fillAmount =
                std::clamp(container.fillAmount, 0.0f, container.capacity);
            ImGui::SliderFloat("Fill Amount", &container.fillAmount, 0.0f,
                               container.capacity);
            int containedType = static_cast<int>(container.containedType);
            static const char* containedTypes[] = {"None", "Water", "Sand"};
            if (ImGui::Combo("Contained Type", &containedType, containedTypes, 3))
                container.containedType = static_cast<ContainedType>(containedType);
            ImGui::SliderFloat("Pour Angle Threshold",
                               &container.pourAngleThreshold, 30.0f, 150.0f,
                               "%.0f deg");
            ImGui::TextDisabled(
                "Scrape interactive sand, lift through water, then tilt to pour.");
        }

        ImGui::Separator();
        ImGui::TextDisabled("ACTIONS");
        if (ImGui::Button("Duplicate"))
            DuplicateSelected();
        ImGui::SameLine();
        if (ImGui::Button("Focus"))
            FocusSelected();
        ImGui::SameLine();
        if (ImGui::Button("Delete"))
            DeleteSelected();

        if (ImGui::Button("Drop to landscape centre")) {
            entity.position.x = 0.0f;
            entity.position.z = 0.0f;
            entity.position.y = SampleTerrainHeight(0.0f, 0.0f);
        }
        return;
    }

    if (selectionKind == 2) {
        ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.28f, 1.0f), "Landscape");
        if (!terrain.exists) {
            ImGui::TextWrapped("No landscape in the scene.");
            if (ImGui::Button("Create landscape"))
                GenerateTerrain(513, 5000.0f, terrainAmplitude, terrainFrequency,
                                static_cast<UINT>(terrainSeed), 6000.0f);
            return;
        }
        ImGui::Text("Resolution: %u x %u", terrain.resolution, terrain.resolution);
        ImGui::Text("Size: %.0f x %.0f m", terrain.size, terrain.depth);
        ImGui::Text("Water level: %.2f", water.level);
        ImGui::Separator();
        ImGui::Checkbox("Sculpt brush enabled", &sculptMode);
        ImGui::TextWrapped("Sculpting happens in the viewport while a landscape is selected. "
                           "The Landscape tab holds the full brush settings.");
        if (ImGui::Button("Rebuild normals"))
            RebuildTerrainMesh();
        return;
    }

    if (selectionKind == 3) {
        ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.28f, 1.0f), "Water");
        ImGui::Text("Level: %.2f", water.level);
        ImGui::Text("Size: %.0f x %.0f m", water.sizeX, water.sizeZ);
        ImGui::TextWrapped("Open the Water tab for colour, waves and opacity.");
        return;
    }
}

void EditorApp::Impl::DrawLandscapeTab() {
    ImGui::TextDisabled("GENERATION");
    static const char* resolutions[] = {"65 x 65", "129 x 129", "257 x 257", "513 x 513"};
    static const UINT resolutionValues[] = {65, 129, 257, 513};
    int resolutionIndex = 1;
    for (int i = 0; i < 4; ++i) {
        if (terrain.exists && terrain.resolution == resolutionValues[i])
            resolutionIndex = i;
    }
    if (ImGui::Combo("Resolution", &resolutionIndex, resolutions, 4)) {
    }
    ImGui::DragFloat("Terrain width", &terrain.size, 1.0f, 20.0f, 5000.0f);
    if (terrain.size < 20.0f)
        terrain.size = 20.0f;
    ImGui::DragFloat("Terrain depth", &terrain.depth, 1.0f, 20.0f, 6000.0f);
    if (terrain.depth < 20.0f)
        terrain.depth = 20.0f;
    ImGui::TextDisabled("5 x 6 km world partition: 40 x 47 cells, nominally 128 m each.");
    ImGui::DragFloat("Height amplitude", &terrainAmplitude, 0.05f, 0.1f, 30.0f);
    ImGui::DragFloat("Noise frequency", &terrainFrequency, 0.02f, 0.1f, 12.0f);
    ImGui::DragInt("Seed", &terrainSeed, 1, 1, 100000);
    if (ImGui::Button("Generate / Regenerate landscape")) {
        GenerateTerrain(resolutionValues[resolutionIndex], terrain.size,
                        terrainAmplitude, terrainFrequency,
                        static_cast<UINT>(terrainSeed), terrain.depth);
        selectionKind = 2;
    }

    ImGui::Separator();
    ImGui::TextDisabled("SCULPT BRUSH");
    if (ImGui::Checkbox("Enable sculpt brush (LMB in viewport)", &sculptMode) &&
        sculptMode) {
        terrain.paintMode = false;
        water.paintMode = false;
        foliageBrushEnabled = false;
    }
    static const char* tools[] = {"Raise", "Lower", "Smooth", "Flatten"};
    terrainTool = std::clamp(terrainTool, 0, 3);
    ImGui::Combo("Sculpt tool", &terrainTool, tools, 4);
    ImGui::SliderFloat("Radius", &brushRadius, 1.0f, 40.0f);
    ImGui::SliderFloat("Strength", &brushStrength, 0.05f, 2.0f);
    if (terrainTool == 3)
        ImGui::DragFloat("Flatten height", &flattenHeight, 0.05f, -20.0f, 40.0f);
    if (ImGui::Checkbox("Terrain Paint Brush (LMB in viewport)",
                        &terrain.paintMode) && terrain.paintMode) {
        sculptMode = false;
        water.paintMode = false;
        foliageBrushEnabled = false;
    }
    if (terrain.paintMode) {
        ImGui::Separator();
        ImGui::TextDisabled("TERRAIN MATERIAL PAINT");
        static const char* layers[] = {"Grass", "Rock", "Interactive Sand"};
        terrain.paintLayer = std::clamp(terrain.paintLayer, 0, 2);
        ImGui::Combo("Material", &terrain.paintLayer, layers, 3);
        const float minimumPaintRadius =
            std::max(terrain.size, terrain.depth) /
            static_cast<float>(terrain.paintResolution - 1) * 0.72f;
        terrain.paintRadius = std::max(terrain.paintRadius, minimumPaintRadius);
        ImGui::SliderFloat("Paint radius", &terrain.paintRadius,
                           minimumPaintRadius, 60.0f);
        ImGui::SliderFloat("Strength", &terrain.paintStrength, 0.05f, 1.0f);
        ImGui::TextDisabled("Left-click and drag to paint material and sand.");
        if (terrain.paintLayer == 2)
            ImGui::TextDisabled("50m sand field, 32m x 32m / 0.25m camera LOD, ballistic grain spray.");
    }

    ImGui::Separator();
    ImGui::TextDisabled("APPEARANCE");
    ImGui::ColorEdit3("Grass", &terrain.grassColor.x);
    ImGui::ColorEdit3("Rock", &terrain.rockColor.x);
    ImGui::ColorEdit3("Sand", &terrain.sandColor.x);
    ImGui::ColorEdit3("Dirt", &terrain.dirtColor.x);
    ImGui::ColorEdit3("Asphalt", &terrain.asphaltColor.x);

    ImGui::Separator();
    ImGui::TextDisabled("FOLIAGE");
    if (ImGui::Checkbox("Foliage paint brush (LMB)", &foliageBrushEnabled) &&
        foliageBrushEnabled) {
        sculptMode = false;
        terrain.paintMode = false;
        water.paintMode = false;
    }
    if (foliageBrushEnabled) {
        if (ImGui::Button(foliageEraseMode ? "Erase mode" : "Paint mode"))
            foliageEraseMode = !foliageEraseMode;
        static const char* foliageTypes[] = {"Grass", "Bushes", "Trees"};
        ImGui::Combo("Plant type", &foliageBrushType, foliageTypes,
                     static_cast<int>(std::size(foliageTypes)));
        ImGui::SliderFloat("Brush radius", &foliageBrushRadius, 1.0f, 35.0f);
        ImGui::SliderFloat("Density", &foliageBrushDensity, 0.1f, 8.0f);
        ImGui::SliderFloat("Scale", &foliageBrushScale, 0.5f, 1.2f);
        if (foliageBrushType == 2) {
            static const char* treeSpecies[] = {
                "Oak", "Pine", "Coastal Palm", "Broadleaf",
                "Cypress", "Willow", "Acacia", "Birch"};
            ImGui::Combo("Tree species", &foliageTreeSpecies, treeSpecies,
                         static_cast<int>(std::size(treeSpecies)));
        }
    }
    ImGui::Text("Painted plants: %zu", foliageSystem.PaintedInstances().size());
    ImGui::DragFloat2("Wind direction XZ", &foliageWindDirection.x, 0.02f, -1.0f, 1.0f);
    ImGui::SliderFloat("Wind speed", &foliageWindSpeed, 0.0f, 8.0f);
    ImGui::SliderFloat("Gust strength", &foliageGustStrength, 0.0f, 1.5f);
    ImGui::SliderFloat("Turbulence", &foliageTurbulence, 0.0f, 1.0f);
    ImGui::TextDisabled("Grass and procedural trees stream with terrain cells.");

    ImGui::Separator();
    if (ImGui::Button("Reset heights")) {
        if (terrain.exists) {
            cityGradeBaseHeights.clear();
            cityGradeApplied = false;
            std::fill(terrain.heights.begin(), terrain.heights.end(), 0.0f);
            RebuildTerrainMesh();
            SetStatus("Landscape heights reset.");
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete landscape")) {
        ClearCityGrid(false);
        terrain = Terrain{};
        selectionKind = 0;
    }
}

void EditorApp::Impl::DrawWaterTab() {
    if (!water.exists) {
        ImGui::TextWrapped("The scene has no water yet.");
        if (ImGui::Button("Create water body")) {
            CreateWater();
            selectionKind = 3;
        }
        if (ImGui::Button("[Spawn Test Scoop Bucket]"))
            SpawnTestScoopBucket();
        return;
    }

    bool changed = false;
    ImGui::TextDisabled("BODY");
    changed |= ImGui::DragFloat("Level", &water.level, 0.02f, -50.0f, 100.0f);
    changed |= ImGui::DragFloat("Size X", &water.sizeX, 0.5f, 5.0f, 2000.0f);
    changed |= ImGui::DragFloat("Size Z", &water.sizeZ, 0.5f, 5.0f, 2000.0f);
    if (changed)
        RebuildWaterMesh();

    ImGui::Separator();
    ImGui::TextDisabled("LOOK");
    ImGui::ColorEdit4("Water colour", &water.color.x);
    ImGui::SliderFloat("Opacity (transparency)", &water.opacity, 0.05f, 1.0f);
    ImGui::SliderFloat("Wave height", &water.waveHeight, 0.0f, 1.5f);
    ImGui::SliderFloat("Wave speed", &water.waveSpeed, 0.0f, 8.0f);
    ImGui::SliderFloat("Wave scale", &water.waveScale, 0.0f, 2.0f);
    if (ImGui::Button("Drop splash impulse")) {
        waterSplashRequested = true;
        SetStatus("Splash impulse queued at the camera.");
    }
    ImGui::TextDisabled("256x256 elastic wave patch, 50m across; low-cost swell beyond it.");
    ImGui::TextDisabled("Moving camera and submerged models inject kinetic wave impulses.");
    if (ImGui::Button("[Spawn Test Scoop Bucket]"))
        SpawnTestScoopBucket();

    ImGui::Separator();
    ImGui::TextDisabled("PAINT WATER TYPE");
    if (ImGui::Checkbox("Paint brush (LMB on water)", &water.paintMode) &&
        water.paintMode) {
        sculptMode = false;
        terrain.paintMode = false;
        foliageBrushEnabled = false;
    }
    ImGui::ColorEdit4("Paint colour", &water.paintColor.x);
    if (ImGui::Button("Swamp"))
        water.paintColor = {0.14f, 0.34f, 0.16f, 1.0f};
    ImGui::SameLine();
    if (ImGui::Button("Tropical"))
        water.paintColor = {0.04f, 0.46f, 0.42f, 1.0f};
    ImGui::SameLine();
    if (ImGui::Button("Muddy"))
        water.paintColor = {0.30f, 0.26f, 0.14f, 1.0f};
    ImGui::SliderFloat("Paint radius", &water.paintRadius, 1.0f, 60.0f);
    ImGui::SliderFloat("Paint strength", &water.paintStrength, 0.05f, 1.5f);
    ImGui::TextDisabled("Drag over the water to paint swamps, reefs or murk.");
    if (ImGui::Button("Clear painted water")) {
        std::fill(water.paint.begin(), water.paint.end(),
                  XMFLOAT4{0.0f, 0.0f, 0.0f, 0.0f});
        water.paintDirty = true;
        SetStatus("Painted water cleared.");
    }

    ImGui::Separator();
    if (ImGui::Button("Focus water"))
        FocusSelected();
    ImGui::SameLine();
    if (ImGui::Button("Delete water")) {
        water = Water{};
        selectionKind = 0;
    }
}

void EditorApp::Impl::DrawCityRoadTab() {
    ImGui::TextDisabled("CITY DISTRICT");
    if (!terrain.exists) {
        ImGui::TextWrapped("Create a landscape before drawing a city boundary.");
        return;
    }

    if (ImGui::Button("[Draw City Boundary Spline]")) {
        if (cityBoundaryClosed)
            ClearCityGrid(true);
        roadDraftActive = false;
        intersectionPlacementActive = false;
        roadDraft.clear();
        cityBoundary.clear();
        cityBoundaryClosed = false;
        cityBoundaryDrawing = true;
        cityBoundaryDraggedNode = -1;
        sculptMode = false;
        terrain.paintMode = false;
        water.paintMode = false;
        foliageBrushEnabled = false;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(cityBoundary.size() < 3 || cityBoundaryClosed);
    if (ImGui::Button("Close Boundary")) {
        cityBoundaryClosed = true;
        cityBoundaryDrawing = false;
    }
    ImGui::EndDisabled();
    if (cityBoundaryDrawing)
        ImGui::TextWrapped("Click the terrain to add control points; click the first point to close.");
    else if (!cityBoundaryClosed)
        ImGui::TextWrapped("Draw a closed polygon directly on the terrain.");
    else
        ImGui::Text("Boundary nodes: %zu", cityBoundary.size());

    const char* districts[] = {
        "Downtown High-Rise", "Midtown Shops", "Industrial", "Suburban"};
    cityDistrictType = std::clamp(cityDistrictType, 0, 3);
    ImGui::Combo("District type", &cityDistrictType, districts, 4);
    ImGui::DragFloat("Block spacing", &cityGridSettings.blockSpacing,
                     1.0f, 40.0f, 250.0f, "%.0f m");
    float angleDegrees = cityGridSettings.angleRadians * 57.2957795f;
    if (ImGui::DragFloat("Grid angle", &angleDegrees, 0.1f, -45.0f, 45.0f,
                         "%.1f deg"))
        cityGridSettings.angleRadians = angleDegrees * 0.0174532925f;
    ImGui::DragFloat("Street variation", &cityGridSettings.lineJitter,
                     0.1f, 0.0f, 10.0f, "%.1f m");
    ImGui::DragFloat("Sidewalk width", &cityGridSettings.sidewalkWidth,
                     0.1f, 0.5f, 6.0f, "%.1f m");
    int lotsPerBlockSide =
        static_cast<int>(cityGridSettings.lotsPerBlockSide);
    if (ImGui::DragInt("Lots per block side", &lotsPerBlockSide, 1, 1, 8))
        cityGridSettings.lotsPerBlockSide =
            static_cast<std::uint32_t>(lotsPerBlockSide);

    ImGui::BeginDisabled(!cityBoundaryClosed || cityBoundary.size() < 3);
    if (ImGui::Button("Clear / Regenerate Grid")) {
        if (GenerateCityGrid(true) && !cityRoadGrid.lots.empty())
            GenerateBuildings();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Clear Boundary")) {
        ClearCityGrid(true);
        SetStatus("City boundary and authored roads cleared.");
    }

    ImGui::Separator();
    ImGui::TextDisabled("MANUAL ROADS");
    const char* roadTypes[] = {
        "Avenue", "Street", "Alley", "Highway", "Ramp"};
    manualRoadType = std::clamp(manualRoadType, 0, 4);
    if (ImGui::Combo("Road type", &manualRoadType, roadTypes, 5)) {
        const float defaultWidths[] = {7.5f, 4.5f, 4.5f, 18.0f, 8.5f};
        manualRoadWidth = defaultWidths[manualRoadType];
        if (manualRoadType == static_cast<int>(ag3d::pcg::CityRoadType::Highway)) {
            manualRoadStartOffset = 8.0f;
            manualRoadEndOffset = 8.0f;
        } else if (manualRoadType == static_cast<int>(ag3d::pcg::CityRoadType::Ramp)) {
            manualRoadStartOffset = 0.0f;
            manualRoadEndOffset = 8.0f;
        } else {
            manualRoadStartOffset = 0.0f;
            manualRoadEndOffset = 0.0f;
        }
    }
    ImGui::DragFloat("Road width", &manualRoadWidth, 0.1f, 2.0f, 30.0f,
                     "%.1f m");
    if (manualRoadType == static_cast<int>(ag3d::pcg::CityRoadType::Highway) ||
        manualRoadType == static_cast<int>(ag3d::pcg::CityRoadType::Ramp)) {
        ImGui::DragFloat("Start elevation", &manualRoadStartOffset,
                         0.25f, 0.0f, 50.0f, "%.1f m");
        ImGui::DragFloat("End elevation", &manualRoadEndOffset,
                         0.25f, 0.0f, 50.0f, "%.1f m");
    }
    if (ImGui::Button(roadDraftActive ? "Restart Road" : "Draw Road")) {
        roadDraft.clear();
        roadDraftActive = true;
        intersectionPlacementActive = false;
        cityBoundaryDrawing = false;
        cityBoundaryDraggedNode = -1;
        sculptMode = false;
        terrain.paintMode = false;
        water.paintMode = false;
        foliageBrushEnabled = false;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!roadDraftActive || roadDraft.size() < 2);
    if (ImGui::Button("Finish Road"))
        CommitRoadDraft();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Place 4-way Intersection")) {
        roadDraft.clear();
        roadDraftActive = false;
        intersectionPlacementActive = true;
        cityBoundaryDrawing = false;
        cityBoundaryDraggedNode = -1;
        sculptMode = false;
        terrain.paintMode = false;
        water.paintMode = false;
        foliageBrushEnabled = false;
    }
    if (roadDraftActive || intersectionPlacementActive) {
        ImGui::SameLine();
        if (ImGui::Button("Cancel Road Tool")) {
            roadDraftActive = false;
            intersectionPlacementActive = false;
            roadDraft.clear();
        }
    }
    if (roadDraftActive)
        ImGui::Text("Click terrain to add road control points (%zu).",
                    roadDraft.size());
    else if (intersectionPlacementActive)
        ImGui::Text("Click terrain to place a four-way junction.");
    else
        ImGui::TextDisabled(
            "At-grade road crossings create intersections automatically.");
    ImGui::TextDisabled(
        "Ramps interpolate their elevation from the first to last control point.");

    if (!cityRoadGrid.roads.empty()) {
        ImGui::Separator();
        ImGui::Text("Road segments: %zu", cityRoadGrid.roads.size());
        ImGui::Text("Intersections: %zu", cityRoadGrid.intersections.size());
        ImGui::Text("Traffic lane splines: %zu",
                    cityRoadGrid.trafficLaneSplines.size());
        ImGui::Text("Buildable lots: %zu", cityRoadGrid.lots.size());
        ImGui::TextDisabled(
            "7.5 m avenues, variable blocks, rounded corners; roads suppress foliage.");
    }

    ImGui::Separator();
    ImGui::TextDisabled("PROCEDURAL BUILDINGS");
    ImGui::Checkbox("Show buildings", &showBuildings);
    ImGui::SliderFloat("Lit window fraction", &buildingLitFractionUI,
                       0.0f, 1.0f, "%.2f");
    ImGui::DragFloat("LOD0 distance", &buildingLod0Distance, 2.0f, 20.0f,
                     600.0f, "%.0f m");
    ImGui::DragFloat("LOD1 distance", &buildingLod1Distance, 4.0f, 40.0f,
                     1500.0f, "%.0f m");

    if (ImGui::CollapsingHeader("Default grid (used when no city lots)")) {
        ImGui::DragInt("Blocks X", &buildingCityParams.blocksX, 1, 1, 24);
        ImGui::DragInt("Blocks Z", &buildingCityParams.blocksZ, 1, 1, 24);
        ImGui::DragFloat("Block size", &buildingCityParams.blockSize, 1.0f,
                         20.0f, 200.0f, "%.0f m");
        ImGui::DragFloat("Street width", &buildingCityParams.streetWidth, 0.5f,
                         4.0f, 60.0f, "%.0f m");
        ImGui::DragScalar("City seed",
                          ImGuiDataType_U32, &buildingCityParams.seed, 1.0f);
        ImGui::Checkbox("Waterfront row",
                        &buildingCityParams.waterfrontRow);
    }

    if (ImGui::Button("[Generate City Buildings]"))
        GenerateBuildings();
    ImGui::SameLine();
    ImGui::BeginDisabled(buildingGenerator.BuildingCount() == 0);
    if (ImGui::Button("[Clear Buildings]")) {
        ClearBuildings();
        SetStatus("Buildings cleared.");
    }
    ImGui::EndDisabled();

    ImGui::Separator();
    ImGui::TextDisabled("ENVIRONMENT / TIME & WEATHER");
    if (ImGui::Button("[Morning]")) {
        environmentTimeOfDay = 8.0f;
        ApplyTimeOfDay();
    }
    ImGui::SameLine();
    if (ImGui::Button("[Midday]")) {
        environmentTimeOfDay = 12.0f;
        ApplyTimeOfDay();
    }
    ImGui::SameLine();
    if (ImGui::Button("[Golden Hour Sunset]")) {
        environmentTimeOfDay = 18.3f;
        ApplyTimeOfDay();
    }
    ImGui::SameLine();
    if (ImGui::Button("[Night]")) {
        environmentTimeOfDay = 23.0f;
        ApplyTimeOfDay();
    }
    if (ImGui::SliderFloat("Time of day", &environmentTimeOfDay, 0.0f, 24.0f,
                           "%.2f h"))
        ApplyTimeOfDay();
    ImGui::SliderFloat("Cloud coverage", &environmentCloudCoverage, 0.0f, 1.0f,
                       "%.2f");
    ImGui::TextDisabled(
        "0.0 clear sky, 0.5 scattered, 1.0 heavy overcast storm clouds.");
    ImGui::Text("Sun elevation: %.1f deg, night factor %.2f",
                std::asin(std::clamp(environmentSunDirection.y, -1.0f, 1.0f)) *
                        57.2957795f,
                environmentNightFactor);

    ImGui::Separator();
    ImGui::TextDisabled("DESTRUCTION TEST");
    ImGui::DragFloat("Blast radius", &buildingBlastRadius, 0.5f, 1.0f, 60.0f,
                     "%.1f m");
    ImGui::DragFloat("Blast impulse", &buildingBlastImpulse, 25.0f, 50.0f,
                     20000.0f, "%.0f");
    ImGui::BeginDisabled(buildingGenerator.BuildingCount() == 0);
    if (ImGui::Button("[Test Impact Destruction]")) {
        // Blast the building nearest to the camera at mid height.
        float bestDistance = std::numeric_limits<float>::max();
        XMFLOAT3 bestTarget = {cameraPosition.x, cameraPosition.y,
                               cameraPosition.z};
        for (std::size_t i = 0; i < buildingGenerator.BuildingCount(); ++i) {
            const ag3d::Building& building =
                buildingGenerator.Get(static_cast<uint32_t>(i));
            float mn[3];
            float mx[3];
            building.WorldBounds(mn, mx);
            const XMFLOAT3 center = {(mn[0] + mx[0]) * 0.5f,
                                     mn[1] + (mx[1] - mn[1]) * 0.55f,
                                     (mn[2] + mx[2]) * 0.5f};
            const float dx = center.x - cameraPosition.x;
            const float dy = center.y - cameraPosition.y;
            const float dz = center.z - cameraPosition.z;
            const float distance = dx * dx + dy * dy + dz * dz;
            if (distance < bestDistance) {
                bestDistance = distance;
                bestTarget = center;
            }
        }
        ApplyBuildingImpactAt(bestTarget, buildingBlastRadius,
                              buildingBlastImpulse);
    }
    ImGui::EndDisabled();
    if (buildingGenerator.BuildingCount() > 0) {
        ImGui::Text("Buildings: %zu", buildingGenerator.BuildingCount());
        ImGui::TextDisabled(
            "Impacts breach structural cells, drop unsupported floors and "
            "spawn falling debris; the new state is saved with the scene.");
    }
}

// ============================================================================
// Viewport
// ============================================================================
void EditorApp::Impl::DrawScenePanel(const ImVec2& pos, const ImVec2& size,
                                     float deltaSeconds) {
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoBackground |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus |
                                   ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse;
    if (!ImGui::Begin("##SceneViewport", nullptr, flags)) {
        ImGui::End();
        ImGui::PopStyleVar();
        hasViewport = false;
        return;
    }

    const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
    const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
    viewportX = canvasMin.x;
    viewportY = canvasMin.y;
    viewportW = canvasSize.x;
    viewportH = canvasSize.y;
    hasViewport = canvasSize.x > 8.0f && canvasSize.y > 8.0f;

    // Mirror the canvas into render target pixels. This is the single
    // source of truth for the GPU viewport (Render3D), the projection
    // aspect (RecomputeCamera) and the picking ray (ScreenRay).
    {
        const ImGuiIO& vio = ImGui::GetIO();
        displayToRenderX =
            (vio.DisplaySize.x > 0.0f)
                ? static_cast<float>(width) / vio.DisplaySize.x : 1.0f;
        displayToRenderY =
            (vio.DisplaySize.y > 0.0f)
                ? static_cast<float>(height) / vio.DisplaySize.y : 1.0f;
        renderRectX = canvasMin.x * displayToRenderX;
        renderRectY = canvasMin.y * displayToRenderY;
        renderRectW = canvasSize.x * displayToRenderX;
        renderRectH = canvasSize.y * displayToRenderY;
    }
    ++uiFrameCount;

    // AG3D_RAYTEST=1: once the layout has settled, measure in pixels how far
    // a picking ray lands from the cursor under the exact rect the GPU
    // rasterises. A nonzero value means click and render disagree.
    if (hasViewport && !rayTestDone &&
        std::getenv("AG3D_RAYTEST") && uiFrameCount >= 150) {
        rayTestDone = true;
        float maxErr = 0.0f;
        float meanErr = 0.0f;
        int samples = 0;
        for (int gy = 0; gy < 5; ++gy) {
            for (int gx = 0; gx < 9; ++gx) {
                const ImVec2 m(canvasMin.x + (gx + 0.5f) / 9.0f * canvasSize.x,
                              canvasMin.y + (gy + 0.5f) / 5.0f * canvasSize.y);
                const float mx = m.x * displayToRenderX;
                const float my = m.y * displayToRenderY;
                const float ndcX = ((mx - renderRectX) / renderRectW) * 2.0f - 1.0f;
                const float ndcY =
                    1.0f - ((my - renderRectY) / renderRectH) * 2.0f;
                // Where the GPU puts that NDC inside the scene texture:
                const float px =
                    renderRectX + (ndcX * 0.5f + 0.5f) * renderRectW;
                const float py =
                    renderRectY + (0.5f - ndcY * 0.5f) * renderRectH;
                // Back to ImGui display coordinates:
                const float sx = px / displayToRenderX;
                const float sy = py / displayToRenderY;
                const float err =
                    std::sqrt((sx - m.x) * (sx - m.x) + (sy - m.y) * (sy - m.y));
                maxErr = std::max(maxErr, err);
                meanErr += err;
                ++samples;
            }
        }
        if (samples > 0)
            meanErr /= static_cast<float>(samples);
        ag3d::Log(
            "RAYTEST frame=%llu canvas=(%.1f,%.1f %.1fx%.1f) "
            "renderRect=(%.1f,%.1f %.1fx%.1f) backbuffer=%dx%d "
            "displaySize=(%.1f,%.1f) scale=(%.4f,%.4f) "
            "rayRoundTrip maxErr=%.3fpx meanErr=%.3fpx samples=%d",
            uiFrameCount, canvasMin.x, canvasMin.y, canvasSize.x, canvasSize.y,
            renderRectX, renderRectY, renderRectW, renderRectH, width, height,
            ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y,
            displayToRenderX, displayToRenderY, maxErr, meanErr, samples);
    }

    // Reserve the whole canvas first (also the drag-and-drop target), then draw
    // the overlay widgets on top of it.
    ImGui::Dummy(canvasSize);
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("AG3D_ASSET")) {
            const std::string path(static_cast<const char*>(payload->Data),
                                   static_cast<size_t>(payload->DataSize) - 1);
            XMFLOAT3 origin, direction;
            XMFLOAT3 dropPosition = {0.0f, 0.0f, 0.0f};
            if (ScreenRay(canvasMin, canvasSize, origin, direction)) {
                XMFLOAT3 hit;
                if (RaycastTerrain(origin, direction, hit)) {
                    dropPosition = hit;
                } else if (RayPlaneY(origin, direction, 0.0f, hit)) {
                    dropPosition = hit;
                }
            }
            DropAsset(path, dropPosition);
        }
        ImGui::EndDragDropTarget();
    }

    // Overlay toolbar.
    ImGui::SetCursorScreenPos(ImVec2(canvasMin.x + 10.0f, canvasMin.y + 10.0f));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 3.0f));
    if (ImGui::Button("Select"))
        toolMode = 0;
    ImGui::SameLine();
    if (ImGui::Button("Move"))
        toolMode = 1;
    ImGui::SameLine();
    if (ImGui::Button("Rotate"))
        toolMode = 2;
    ImGui::SameLine();
    if (ImGui::Button("Scale"))
        toolMode = 3;
    ImGui::SameLine();
    ImGui::Checkbox("Grid", &showGrid);
    ImGui::SameLine();
    ImGui::Checkbox("Stats", &showRenderStats);
    ImGui::PopStyleVar();
    ImGui::EndGroup();

    const ImGuiIO& io = ImGui::GetIO();
    const bool overToolbar = io.MousePos.x >= canvasMin.x + 6.0f &&
                             io.MousePos.x <= canvasMin.x + 430.0f &&
                             io.MousePos.y >= canvasMin.y + 6.0f &&
                             io.MousePos.y <= canvasMin.y + 40.0f;
    const bool inside = io.MousePos.x >= canvasMin.x &&
                        io.MousePos.y >= canvasMin.y &&
                        io.MousePos.x < canvasMin.x + canvasSize.x &&
                        io.MousePos.y < canvasMin.y + canvasSize.y;
    const bool viewportHovered = inside && !overToolbar && hasViewport;

    if (hasViewport)
        RecomputeCamera();
    HandleViewport(canvasMin, canvasSize, viewportHovered, hasViewport, deltaSeconds);
    if (hasViewport)
        RecomputeCamera();

    // Bottom-left HUD (draw-list only: no cursor movement / bounds changes).
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    char hud[160];
    snprintf(hud, sizeof(hud), "%s  |  %.0f FPS  |  %s",
             toolMode == 0 ? "Select" : toolMode == 1 ? "Move" : toolMode == 2 ? "Rotate" : "Scale", fps,
             selectionKind == 1 && selectedEntity >= 0 &&
                     selectedEntity < static_cast<int>(entities.size())
                 ? entities[static_cast<size_t>(selectedEntity)].name.c_str()
                 : selectionKind == 2 ? "Landscape" : selectionKind == 3 ? "Water" : "Nothing selected");
    drawList->AddText(ImVec2(canvasMin.x + 12.0f, canvasMin.y + canvasSize.y - 26.0f),
                      IM_COL32(230, 230, 235, 220), hud);

    // Detailed render statistics (toggle with the "Stats" checkbox).
    if (showRenderStats) {
        const float lineHeight = ImGui::GetFontSize() + 3.0f;
        const float baseX = canvasMin.x + 12.0f;
        float baseY = canvasMin.y + 48.0f;
        char line[256];
        const ImU32 valueColor = IM_COL32(184, 219, 255, 242);
        const ImU32 labelColor = IM_COL32(148, 153, 168, 242);

        auto row = [&](const char* label, const char* value) {
            drawList->AddText(ImVec2(baseX, baseY), labelColor, label);
            drawList->AddText(ImVec2(baseX + 108.0f, baseY), valueColor, value);
            baseY += lineHeight;
        };

        snprintf(line, sizeof(line), "CPU record %.2f ms", renderStats.cpuTotalMs);
        row("CPU", line);
        snprintf(line, sizeof(line), "GPU total %.2f ms",
                renderStats.gpuTotalMs);
        row("GPU", line);
        snprintf(line, sizeof(line), "shadow %.2f", renderStats.gpuShadowMs);
        row("  GPU shadow", line);
        snprintf(line, sizeof(line), "sky %.2f", renderStats.gpuSkyMs);
        row("  GPU sky", line);
        snprintf(line, sizeof(line), "terrain %.2f", renderStats.gpuTerrainMs);
        row("  GPU terrain", line);
        snprintf(line, sizeof(line), "grass %.2f", renderStats.gpuGrassMs);
        row("  GPU grass", line);
        snprintf(line, sizeof(line), "trees %.2f", renderStats.gpuTreesMs);
        row("  GPU trees", line);
        snprintf(line, sizeof(line), "models %.2f", renderStats.gpuModelsMs);
        row("  GPU models", line);
        snprintf(line, sizeof(line), "copy %.2f", renderStats.gpuWaterCopyMs);
        row("  GPU refraction", line);
        snprintf(line, sizeof(line), "water %.2f", renderStats.gpuWaterMs);
        row("  GPU water", line);
        snprintf(line, sizeof(line), "particles %.2f", renderStats.gpuParticlesMs);
        row("  GPU particles", line);
        snprintf(line, sizeof(line), "clouds %.2f", renderStats.gpuCloudMs);
        row("  GPU clouds", line);
        snprintf(line, sizeof(line), "overlay %.2f", renderStats.gpuOverlayMs);
        row("  GPU overlay", line);
        snprintf(line, sizeof(line), "%u", renderStats.drawCalls);
        row("Draw calls", line);
        snprintf(line, sizeof(line), "%u (%.1f M tris)",
                renderStats.triangles,
                static_cast<double>(renderStats.triangles) / 1000000.0);
        row("Triangles", line);
        snprintf(line, sizeof(line), "ter %u  grass %u  tree %u  model %u",
                renderStats.terrainTriangles, renderStats.grassTriangles,
                renderStats.treeTriangles, renderStats.modelTriangles);
        row("  by category", line);
        snprintf(line, sizeof(line), "%u / %u cells", renderStats.visibleCells,
                renderStats.totalCells);
        row("Terrain cells", line);
        snprintf(line, sizeof(line), "%u clumps", renderStats.grassClumps);
        row("Grass", line);
        snprintf(line, sizeof(line), "%u culled", renderStats.culledEntities);
        row("Entities culled", line);
    }

    if (statusTimer > 0.0f)
        drawList->AddText(ImVec2(canvasMin.x + 12.0f, canvasMin.y + canvasSize.y - 46.0f),
                          IM_COL32(250, 180, 90, 230), statusMessage.c_str());

    ImGui::End();
    ImGui::PopStyleVar();
}

void EditorApp::Impl::HandleViewport(ImVec2 canvasMin, ImVec2 canvasSize,
                                     bool hovered, bool active, float deltaSeconds) {
    if (!active)
        return;

    ImGuiIO& io = ImGui::GetIO();
    if (hovered && ImGui::IsKeyPressed(ImGuiKey_F2))
        showWorldPartitionGrid = !showWorldPartitionGrid;

    // Right mouse: look around, WASD/QE: fly.
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        navLookActive = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
        navLookActive = false;

    if (navLookActive) {
        cameraYaw += io.MouseDelta.x * 0.0042f;
        cameraPitch -= io.MouseDelta.y * 0.0042f;
        cameraPitch = std::clamp(cameraPitch, -1.45f, 1.45f);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);

        const float speed = cameraSpeed * (io.KeyShift ? 3.5f : 1.0f) *
                            std::clamp(deltaSeconds, 0.0f, 0.1f);
        const XMFLOAT3 forward = ForwardFromAngles(cameraYaw, cameraPitch);
        const XMFLOAT3 right = RightFromYaw(cameraYaw);
        if (ImGui::IsKeyDown(ImGuiKey_W)) {
            cameraPosition.x += forward.x * speed;
            cameraPosition.y += forward.y * speed;
            cameraPosition.z += forward.z * speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_S)) {
            cameraPosition.x -= forward.x * speed;
            cameraPosition.y -= forward.y * speed;
            cameraPosition.z -= forward.z * speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_D)) {
            cameraPosition.x += right.x * speed;
            cameraPosition.z += right.z * speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_A)) {
            cameraPosition.x -= right.x * speed;
            cameraPosition.z -= right.z * speed;
        }
        if (ImGui::IsKeyDown(ImGuiKey_E))
            cameraPosition.y += speed;
        if (ImGui::IsKeyDown(ImGuiKey_Q))
            cameraPosition.y -= speed;
    }

    // Middle mouse: pan.
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
        navPanActive = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle))
        navPanActive = false;
    if (navPanActive) {
        const XMFLOAT3 right = RightFromYaw(cameraYaw);
        const float panScale = cameraSpeed * 0.0022f;
        cameraPosition.x += (-right.x * io.MouseDelta.x) * panScale;
        cameraPosition.z += (-right.z * io.MouseDelta.x) * panScale;
        cameraPosition.y += io.MouseDelta.y * panScale;
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }

    // Wheel: dolly.
    if (hovered && io.MouseWheel != 0.0f) {
        const XMFLOAT3 forward = ForwardFromAngles(cameraYaw, cameraPitch);
        const float amount = io.MouseWheel * 2.2f;
        cameraPosition.x += forward.x * amount;
        cameraPosition.y += forward.y * amount;
        cameraPosition.z += forward.z * amount;
    }

    // The camera may have moved above (look / pan / dolly). Refresh the
    // matrices NOW so every picking ray below is built from the exact
    // view the renderer will use at the end of this frame - otherwise a
    // click while flying lands offset from the cursor.
    if (navLookActive || navPanActive || (hovered && io.MouseWheel != 0.0f))
        RecomputeCamera();

    const auto projectBoundaryNode = [&](const ag3d::pcg::CityPoint& point,
                                         ImVec2& screen) {
        const float y = SampleTerrainHeight(point.x, point.z) + 0.25f;
        const XMVECTOR clip = XMVector4Transform(
            XMVectorSet(point.x, y, point.z, 1.0f),
            XMLoadFloat4x4(&viewProj));
        XMFLOAT4 projected;
        XMStoreFloat4(&projected, clip);
        if (projected.w <= 1.0e-4f)
            return false;
        const float ndcX = projected.x / projected.w;
        const float ndcY = projected.y / projected.w;
        const float ndcZ = projected.z / projected.w;
        if (ndcZ < 0.0f || ndcZ > 1.0f)
            return false;
        screen = {canvasMin.x + (ndcX * 0.5f + 0.5f) * canvasSize.x,
                  canvasMin.y + (0.5f - ndcY * 0.5f) * canvasSize.y};
        return true;
    };
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        (roadDraftActive || intersectionPlacementActive)) {
        XMFLOAT3 origin, direction, hit;
        if (ScreenRay(canvasMin, canvasSize, origin, direction) &&
            RaycastTerrain(origin, direction, hit)) {
            if (intersectionPlacementActive) {
                PlaceManualIntersection(hit);
                intersectionPlacementActive = false;
            } else if (roadDraft.size() < kMaxCityBoundaryNodes) {
                roadDraft.push_back({hit.x, hit.z});
            } else {
                SetStatus("Road draft reached the 512-point editor limit.");
            }
        }
        return;
    }
    if (cityBoundaryDraggedNode >= 0) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            cityBoundaryDraggedNode = -1;
        } else if (hovered) {
            XMFLOAT3 origin, direction, hit;
            if (ScreenRay(canvasMin, canvasSize, origin, direction) &&
                RaycastTerrain(origin, direction, hit)) {
                auto& node = cityBoundary[
                    static_cast<std::size_t>(cityBoundaryDraggedNode)];
                node = {hit.x, hit.z};
            }
        }
        return;
    }

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        cityBoundaryDrawing) {
        XMFLOAT3 origin, direction, hit;
        if (ScreenRay(canvasMin, canvasSize, origin, direction) &&
            RaycastTerrain(origin, direction, hit)) {
            bool closedByClick = false;
            if (cityBoundary.size() >= 3) {
                ImVec2 firstScreen;
                if (projectBoundaryNode(cityBoundary.front(), firstScreen)) {
                    const float dx = io.MousePos.x - firstScreen.x;
                    const float dy = io.MousePos.y - firstScreen.y;
                    closedByClick = dx * dx + dy * dy <= 16.0f * 16.0f;
                }
            }
            if (closedByClick) {
                cityBoundaryClosed = true;
                cityBoundaryDrawing = false;
                SetStatus("City boundary closed.");
            } else {
                int nearestNode = -1;
                float nearestDistanceSquared = 14.0f * 14.0f;
                for (std::size_t i = 0; i < cityBoundary.size(); ++i) {
                    ImVec2 nodeScreen;
                    if (!projectBoundaryNode(cityBoundary[i], nodeScreen))
                        continue;
                    const float dx = io.MousePos.x - nodeScreen.x;
                    const float dy = io.MousePos.y - nodeScreen.y;
                    const float distanceSquared = dx * dx + dy * dy;
                    if (distanceSquared < nearestDistanceSquared) {
                        nearestDistanceSquared = distanceSquared;
                        nearestNode = static_cast<int>(i);
                    }
                }
                if (nearestNode >= 0) {
                    cityBoundaryDraggedNode = nearestNode;
                } else if (cityBoundary.size() < kMaxCityBoundaryNodes) {
                    cityBoundary.push_back({hit.x, hit.z});
                } else {
                    SetStatus("City boundary reached the 512-point editor limit.");
                }
            }
        }
        return;
    }

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        cityBoundaryClosed) {
        int nearestNode = -1;
        float nearestDistanceSquared = 14.0f * 14.0f;
        for (std::size_t i = 0; i < cityBoundary.size(); ++i) {
            ImVec2 nodeScreen;
            if (!projectBoundaryNode(cityBoundary[i], nodeScreen))
                continue;
            const float dx = io.MousePos.x - nodeScreen.x;
            const float dy = io.MousePos.y - nodeScreen.y;
            const float distanceSquared = dx * dx + dy * dy;
            if (distanceSquared < nearestDistanceSquared) {
                nearestDistanceSquared = distanceSquared;
                nearestNode = static_cast<int>(i);
            }
        }
        if (nearestNode >= 0) {
            cityBoundaryDraggedNode = nearestNode;
            return;
        }
    }

    if (terrain.exists && foliageBrushEnabled) {
        XMFLOAT3 origin, direction, hit;
        const bool validHit =
            ScreenRay(canvasMin, canvasSize, origin, direction) &&
            RaycastTerrain(origin, direction, hit) &&
            (!water.exists || hit.y > water.level + 0.1f);
        foliageBrushHitValid = validHit;
        if (validHit)
            foliageBrushHit = hit;

        const bool clicked = hovered &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left) && validHit;
        const bool dragging = hovered &&
            ImGui::IsMouseDown(ImGuiMouseButton_Left) && validHit;
        if (clicked)
            selectionKind = 2;
        if (dragging && (clicked || time - foliageLastPaintTime >= 0.12f)) {
            if (foliageEraseMode) {
                foliageSystem.Erase(foliageBrushHit.x, foliageBrushHit.z,
                                    foliageBrushRadius);
            } else {
                foliageSystem.Paint(foliageBrushHit.x, foliageBrushHit.z,
                                    foliageBrushRadius, foliageBrushDensity,
                                    foliageBrushScale, foliagePaintSeed++,
                                    static_cast<ag3d::world::foliage::FoliagePaintType>(
                                        foliageBrushType),
                                    static_cast<ag3d::world::foliage::TreeSpecies>(
                                        foliageTreeSpecies));
            }
            foliageLastPaintTime = time;
        }
    } else {
        foliageBrushHitValid = false;
    }

    // Water painting takes priority over the terrain sculpt brush.
    if (water.exists && water.paintMode) {
        XMFLOAT3 origin, direction;
        XMFLOAT3 hit;
        const bool haveRay = ScreenRay(canvasMin, canvasSize, origin, direction);
        const bool overWater =
            haveRay && RayPlaneY(origin, direction, water.level, hit) &&
            std::fabs(hit.x) <= water.sizeX * 0.5f &&
            std::fabs(hit.z) <= water.sizeZ * 0.5f;
        if (hovered && overWater) {
            waterBrushHit = hit;
            waterBrushHitValid = true;
        } else {
            waterBrushHitValid = overWater;
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && overWater) {
            selectionKind = 3;
            waterPaintStroke = true;
            PaintWater(hit.x, hit.z);
        }
        if (waterPaintStroke && ImGui::IsMouseDown(ImGuiMouseButton_Left) && overWater)
            PaintWater(hit.x, hit.z);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            waterPaintStroke = false;
    } else {
        waterBrushHitValid = false;
        waterPaintStroke = false;
    }

    // Terrain texture painting
    if (terrain.exists && terrain.paintMode) {
        XMFLOAT3 origin, direction;
        XMFLOAT3 hit;
        const bool haveRay = ScreenRay(canvasMin, canvasSize, origin, direction);
        if (haveRay && RaycastTerrain(origin, direction, hit)) {
            terrainBrushHit = hit;
            terrainBrushHitValid = true;
        } else {
            terrainBrushHitValid = false;
        }
        if (hovered && terrainBrushHitValid &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            selectionKind = 2;
            terrainPaintStroke = true;
            PaintTerrain(hit.x, hit.z);
        }
        if (terrainPaintStroke && terrainBrushHitValid &&
            ImGui::IsMouseDown(ImGuiMouseButton_Left))
            PaintTerrain(hit.x, hit.z);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            terrainPaintStroke = false;
    } else {
        terrainBrushHitValid = false;
        terrainPaintStroke = false;
    }

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        XMFLOAT3 origin, direction;
        if (ScreenRay(canvasMin, canvasSize, origin, direction)) {
            if (!water.paintMode && !terrain.paintMode && sculptMode && terrain.exists) {
                XMFLOAT3 hit;
                if (RaycastTerrain(origin, direction, hit)) {
                    brushHit = hit;
                    brushHitValid = true;
                    selectionKind = 2;
                    strokeActive = true;
                    ApplyTerrainBrush(hit.x, hit.z, deltaSeconds);
                }
            } else if (toolMode == 0) {
                const int hitEntity = PickEntity(origin, direction);
                if (hitEntity >= 0) {
                    selectedEntity = hitEntity;
                    selectionKind = 1;
                } else {
                    XMFLOAT3 hit;
                    if (terrain.exists && RaycastTerrain(origin, direction, hit)) {
                        selectionKind = 2;
                        brushHit = hit;
                        brushHitValid = true;
                    } else if (water.exists &&
                               RayPlaneY(origin, direction, water.level, hit) &&
                               std::fabs(hit.x) <= water.sizeX * 0.5f &&
                               std::fabs(hit.z) <= water.sizeZ * 0.5f) {
                        selectionKind = 3;
                    } else {
                        selectionKind = 0;
                        selectedEntity = -1;
                    }
                }
            } else if (selectionKind == 1 && selectedEntity >= 0 &&
                       selectedEntity < static_cast<int>(entities.size())) {
                const Entity& entity = entities[static_cast<size_t>(selectedEntity)];
                transformDragging = true;
                transformDragStart = io.MousePos;
                transformStartPosition = entity.position;
                transformStartRotation = entity.rotation;
                transformStartScale = entity.scale;
                if (toolMode == 1)
                    RayPlaneY(origin, direction, entity.position.y, brushHit);
            }
        }
    }

    if (!water.paintMode && sculptMode && hovered &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        XMFLOAT3 origin, direction;
        if (terrain.exists && ScreenRay(canvasMin, canvasSize, origin, direction)) {
            XMFLOAT3 hit;
            if (RaycastTerrain(origin, direction, hit)) {
                brushHit = hit;
                brushHitValid = true;
            }
        }
    }

    if (!water.paintMode && sculptMode && strokeActive &&
        ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        XMFLOAT3 origin, direction;
        if (ScreenRay(canvasMin, canvasSize, origin, direction)) {
            XMFLOAT3 hit;
            if (RaycastTerrain(origin, direction, hit)) {
                brushHit = hit;
                brushHitValid = true;
                ApplyTerrainBrush(hit.x, hit.z, deltaSeconds);
            }
        }
    }

    if (transformDragging && selectionKind == 1 && selectedEntity >= 0 &&
        selectedEntity < static_cast<int>(entities.size())) {
        Entity& entity = entities[static_cast<size_t>(selectedEntity)];
        if (toolMode == 1) {
            XMFLOAT3 origin, direction, hit;
            if (ScreenRay(canvasMin, canvasSize, origin, direction) &&
                RayPlaneY(origin, direction, transformStartPosition.y, hit)) {
                entity.position.x =
                    transformStartPosition.x + (hit.x - brushHit.x);
                entity.position.z =
                    transformStartPosition.z + (hit.z - brushHit.z);
            }
        } else if (toolMode == 2) {
            entity.rotation.y =
                transformStartRotation.y + (io.MousePos.x - transformDragStart.x) * 0.4f;
        } else if (toolMode == 3) {
            const float factor = std::clamp(
                1.0f + (transformDragStart.y - io.MousePos.y) * 0.006f, 0.05f, 25.0f);
            entity.scale = {transformStartScale.x * factor,
                            transformStartScale.y * factor,
                            transformStartScale.z * factor};
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }

    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        transformDragging = false;
        strokeActive = false;
    }

    if (!hovered)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
}

// ============================================================================
// Content browser / console
// ============================================================================
void EditorApp::Impl::DrawContentBrowser() {
    if (ImGui::Button("Up")) {
        if (currentDirectory != assetRoot) {
            fs::path parent = currentDirectory.parent_path();
            if (parent.empty() || parent.string().size() < assetRoot.string().size())
                parent = assetRoot;
            currentDirectory = parent;
            entriesDirty = true;
        }
    }
    ImGui::SameLine();
    std::error_code ec;
    const fs::path relative = fs::relative(currentDirectory, assetRoot, ec);
    std::string display = "assets";
    if (!ec && !relative.empty() && relative != ".")
        display += "/" + relative.generic_string();
    ImGui::TextUnformatted(display.c_str());
    ImGui::SameLine();
    if (ImGui::Button("Refresh"))
        entriesDirty = true;

    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::InputTextWithHint("##search", "Search assets...", searchBuffer,
                                 sizeof(searchBuffer))) {
        searchText = searchBuffer;
        entriesDirty = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    static const char* filters[] = {"All files", "Models", "Textures", "Audio",
                                    "Materials", "Scenes"};
    if (ImGui::Combo("##filter", &filter, filters, 6))
        entriesDirty = true;

    ImGui::Separator();
    if (entriesDirty)
        RefreshEntries();

    if (entries.empty()) {
        ImGui::TextDisabled("This folder is empty. Drop assets into %s",
                            currentDirectory.string().c_str());
        return;
    }

    ImGui::BeginChild("##asset_grid", ImVec2(0, 0), ImGuiChildFlags_None);
    const float cellWidth = 104.0f;
    const float cellHeight = 112.0f;
    const float available = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, static_cast<int>((available + 8.0f) /
                                                     (cellWidth + 8.0f)));

    for (size_t i = 0; i < entries.size(); ++i) {
        const ContentEntry& entry = entries[i];
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 cellStart = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##cell", ImVec2(cellWidth, cellHeight));
        const bool hovered = ImGui::IsItemHovered();
        const bool selected = selectedAssetPath == entry.pathString;

        if (ImGui::IsItemClicked()) {
            selectedAssetPath = entry.pathString;
            if (!entry.isDirectory)
                SetStatus(entry.name + " selected (" + FormatSize(entry.size) + ")");
        }
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            ActivateContentEntry(entry);

        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload("AG3D_ASSET", entry.pathString.c_str(),
                                      entry.pathString.size() + 1);
            ImGui::TextUnformatted(entry.name.c_str());
            ImGui::TextDisabled("Drop into the scene");
            ImGui::EndDragDropSource();
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 a = cellStart;
        const ImVec2 b = ImVec2(cellStart.x + cellWidth, cellStart.y + cellHeight);
        const ImU32 background = selected ? IM_COL32(78, 56, 26, 235)
                                          : hovered ? IM_COL32(48, 48, 60, 235)
                                                    : IM_COL32(30, 30, 38, 220);
        drawList->AddRectFilled(a, b, background, 4.0f);
        drawList->AddRect(a, b, selected ? IM_COL32(240, 160, 60, 255)
                                         : IM_COL32(60, 60, 72, 255),
                          4.0f);

        const ImVec2 imageMin = ImVec2(a.x + 8.0f, a.y + 8.0f);
        const ImVec2 imageMax = ImVec2(b.x - 8.0f, a.y + 76.0f);
        if (entry.type == AssetType::Texture) {
            Texture2D* texture = LoadTexture(entry.pathString, 96);
            if (texture && texture->uploaded && texture->gpuHandle.ptr != 0) {
                drawList->AddImage(
                    ImTextureRef(static_cast<ImTextureID>(texture->gpuHandle.ptr)),
                    imageMin, imageMax);
            } else {
                drawList->AddRectFilled(imageMin, imageMax, IM_COL32(55, 55, 68, 255), 2.0f);
            }
        } else {
            const char* glyph = entry.isDirectory ? "DIR"
                                : entry.type == AssetType::Model ? "3D"
                                : entry.type == AssetType::Audio ? "WAV"
                                : entry.type == AssetType::Material ? "MAT"
                                : entry.type == AssetType::Scene ? "SCN" : "?";
            drawList->AddRectFilled(imageMin, imageMax, IM_COL32(42, 42, 54, 255), 2.0f);
            const ImVec2 glyphSize = ImGui::CalcTextSize(glyph);
            drawList->AddText(ImVec2((imageMin.x + imageMax.x - glyphSize.x) * 0.5f,
                                     (imageMin.y + imageMax.y - glyphSize.y) * 0.5f),
                              IM_COL32(230, 170, 90, 255), glyph);
        }

        const char* label = entry.name.c_str();
        drawList->PushClipRect(a, b, true);
        drawList->AddText(ImVec2(a.x + 6.0f, b.y - 24.0f), IM_COL32(230, 230, 235, 255),
                          label);
        drawList->PopClipRect();

        if (hovered)
            ImGui::SetTooltip("%s\n%s", entry.pathString.c_str(),
                              entry.isDirectory ? "Folder" : FormatSize(entry.size).c_str());

        ImGui::PopID();
        if ((i + 1) % static_cast<size_t>(columns) != 0 && i + 1 < entries.size())
            ImGui::SameLine();
    }
    ImGui::EndChild();
}

void EditorApp::Impl::DrawConsole() {
    if (ImGui::Button("Clear")) {
        console.clear();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%d messages", static_cast<int>(console.size()));
    ImGui::Separator();
    ImGui::BeginChild("##console", ImVec2(0, 0), ImGuiChildFlags_None);
    for (const std::string& line : console)
        ImGui::TextUnformatted(line.c_str());
    ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}

void EditorApp::Impl::DrawBottomPanel(const ImVec2& pos, const ImVec2& size) {
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!ImGui::Begin("BottomPanel", nullptr, flags)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("##bottom_tabs")) {
        if (ImGui::BeginTabItem("Content Browser")) {
            DrawContentBrowser();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Console")) {
            DrawConsole();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void EditorApp::Impl::DrawAboutModal() {
    if (showAbout) {
        ImGui::OpenPopup("About AG3D");
        showAbout = false;
    }
    if (ImGui::BeginPopupModal("About AG3D", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.28f, 1.0f), "AG3D World Editor");
        ImGui::Separator();
        ImGui::TextWrapped("DirectX 12 editor with a content browser, model import, "
                           "landscape sculpting and a water body editor.");
        ImGui::TextWrapped("Right mouse: look. WASD/QE: fly. Wheel: zoom. "
                           "Middle mouse: pan. Drag assets into the viewport.");
        ImGui::Separator();
        if (ImGui::Button("Close"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void EditorApp::Impl::ActivateContentEntry(const ContentEntry& entry) {
    if (entry.isDirectory) {
        currentDirectory = entry.path;
        entriesDirty = true;
        return;
    }

    const XMFLOAT3 forward = ForwardFromAngles(cameraYaw, cameraPitch);
    XMFLOAT3 position = {cameraPosition.x + forward.x * 7.0f, 0.0f,
                         cameraPosition.z + forward.z * 7.0f};

    switch (entry.type) {
    case AssetType::Model:
        AddModelEntity(entry.pathString, position);
        break;
    case AssetType::Texture:
        if (selectionKind == 1 && selectedEntity >= 0 &&
            selectedEntity < static_cast<int>(entities.size())) {
            Entity& entity = entities[static_cast<size_t>(selectedEntity)];
            entity.albedoPath = entry.pathString;
            LoadTexture(entry.pathString, 1024);
            SetStatus("Material updated: " + entry.name);
        } else {
            selectedAssetPath = entry.pathString;
            SetStatus(entry.name + " selected. Select an entity to assign it.");
        }
        break;
    case AssetType::Audio:
        AddAudioEntity(entry.pathString, position);
        break;
    default:
        SetStatus("No importer for " + entry.name + " yet.");
        break;
    }
}

void EditorApp::Impl::DropAsset(const std::string& path, const XMFLOAT3& position) {
    const AssetType type = ClassifyExtension(fs::path(path).extension().string());
    if (type == AssetType::Model) {
        AddModelEntity(path, position);
        SetStatus("Dropped model: " + FileName(fs::path(path)));
    } else if (type == AssetType::Texture) {
        if (selectionKind == 1 && selectedEntity >= 0 &&
            selectedEntity < static_cast<int>(entities.size())) {
            entities[static_cast<size_t>(selectedEntity)].albedoPath = path;
            LoadTexture(path, 1024);
            SetStatus("Texture assigned: " + FileName(fs::path(path)));
        } else {
            SetStatus("Select an entity first, then drop a texture on it.");
        }
        selectedAssetPath = path;
    } else if (type == AssetType::Audio) {
        AddAudioEntity(path, position);
    } else {
        SetStatus("Unsupported asset: " + FileName(fs::path(path)));
    }
}

// ============================================================================
// Frame UI
// ============================================================================
void EditorApp::Impl::Draw(float deltaSeconds) {
    if (!ready)
        return;

    time += deltaSeconds;
    if (deltaSeconds > 0.0001f)
        fps += (1.0f / deltaSeconds - fps) * 0.08f;
    if (statusTimer > 0.0f)
        statusTimer -= deltaSeconds;

    // Periodically log the render statistics. This makes the cost of every
    // pass measurable without having to open the viewport overlay, which is
    // what the performance work is based on.
    if (++statsLogCounter >= 60) {
        statsLogCounter = 0;
        ag3d::Log(
            "RENDER fps=%.0f cpu=%.2fms gpu=%.2fms shadow=%.2f sky=%.2f "
            "terrain=%.2f grass=%.2f trees=%.2f models=%.2f copy=%.2f "
            "water=%.2f parts=%.2f cloud=%.2f over=%.2f draws=%u "
            "tris=%u(t=%u g=%u r=%u m=%u) cells=%u/%u clumps=%u",
            fps, renderStats.cpuTotalMs, renderStats.gpuTotalMs,
            renderStats.gpuShadowMs, renderStats.gpuSkyMs,
            renderStats.gpuTerrainMs, renderStats.gpuGrassMs,
            renderStats.gpuTreesMs, renderStats.gpuModelsMs,
            renderStats.gpuWaterCopyMs, renderStats.gpuWaterMs,
            renderStats.gpuParticlesMs, renderStats.gpuCloudMs,
            renderStats.gpuOverlayMs, renderStats.drawCalls,
            renderStats.triangles,
            renderStats.terrainTriangles, renderStats.grassTriangles,
            renderStats.treeTriangles, renderStats.modelTriangles,
            renderStats.visibleCells, renderStats.totalCells,
            renderStats.grassClumps);
    }

    // Update ReHuman animations (idle breathing, blinking, hair sway)
    for (auto& entity : entities) {
        if (entity.kind == "ReHuman" && entity.rehumanCharacter && entity.rehumanCharacter->IsBuilt()) {
            entity.rehumanTime += deltaSeconds;
            // Set up idle animation input
            entity.rehumanAnimInput.grounded = true;
            entity.rehumanAnimInput.speed = 0.0f;
            entity.rehumanAnimInput.forward = 0.0f;
            entity.rehumanAnimInput.right = 0.0f;
            entity.rehumanAnimInput.sprint = false;
            entity.rehumanAnimInput.crouch = false;
            entity.rehumanAnimInput.jump = false;
            entity.rehumanAnimInput.verticalSpeed = 0.0f;
            entity.rehumanAnimInput.turnRate = 0.0f;
            entity.rehumanAnimInput.speech = 0.0f;
            entity.rehumanAnimInput.wind = {0.0f, 0.0f, 0.0f};

            // Step the animator
            const auto pose = entity.rehumanCharacter->Update(deltaSeconds, entity.rehumanAnimInput);
            // The pose contains bone transforms, breathing, blink, jawOpen, hairSway, clothFlutter
            // These would need to be applied to the GPU mesh for skinned rendering
            // For now, we just tick the simulation so hair/cloth physics update
            (void)pose;
        }
    }

    DrawMenuBar();

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 workPos = viewport->WorkPos;
    const ImVec2 workSize = viewport->WorkSize;

    static bool layoutLogged = false;
    if (!layoutLogged) {
        layoutLogged = true;
        char layoutText[256];
        snprintf(layoutText, sizeof(layoutText),
                 "layout: display=%.0fx%.0f framebufferScale=%.2f,%.2f "
                 "work=%.0f,%.0f %.0fx%.0f panels=%d%d%d",
                 ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y,
                 ImGui::GetIO().DisplayFramebufferScale.x,
                 ImGui::GetIO().DisplayFramebufferScale.y, workPos.x, workPos.y,
                 workSize.x, workSize.y, showOutliner ? 1 : 0, showRight ? 1 : 0,
                 showBottom ? 1 : 0);
        Log(layoutText);
    }

    const float leftWidth = 250.0f;
    const float rightWidth = 350.0f;
    const float bottomHeight = 250.0f;

    if (showOutliner) {
        DrawOutliner(workPos, ImVec2(leftWidth, workSize.y));
    }
    if (showRight) {
        DrawRightPanel(ImVec2(workPos.x + workSize.x - rightWidth, workPos.y),
                       ImVec2(rightWidth, workSize.y));
    }

    const float centreX = workPos.x + (showOutliner ? leftWidth : 0.0f);
    const float centreWidth =
        workSize.x - (showOutliner ? leftWidth : 0.0f) - (showRight ? rightWidth : 0.0f);
    const float bottomSpace = showBottom ? bottomHeight : 0.0f;

    const ImVec2 scenePos(centreX, workPos.y);
    const ImVec2 sceneSize(std::max(64.0f, centreWidth),
                           std::max(64.0f, workSize.y - bottomSpace));
    DrawScenePanel(scenePos, sceneSize, deltaSeconds);

    if (showBottom) {
        DrawBottomPanel(ImVec2(centreX, workPos.y + workSize.y - bottomHeight),
                        ImVec2(std::max(64.0f, centreWidth), bottomHeight));
    }

    DrawAboutModal();
}

// ============================================================================
// 3D rendering
// ============================================================================

// Creates the timestamp query heap and the readback ring used to measure GPU
// time per pass. Timestamps are optional: if the device or driver refuses
// them the renderer simply keeps CPU-side instrumentation.
void EditorApp::Impl::CreateRenderTimestamps() {
    timestampsSupported = false;
    if (!gpu.device)
        return;

    D3D12_QUERY_HEAP_DESC heapDesc = {};
    heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    heapDesc.Count = kRenderTimestampCount;
    HRESULT hr = gpu.device->CreateQueryHeap(
        &heapDesc, IID_PPV_ARGS(&timestampHeap));
    if (FAILED(hr)) {
        timestampHeap.Reset();
        ag3d::Log("Render timestamps unavailable: CreateQueryHeap failed "
                  "(hr=0x%08X)", static_cast<unsigned>(hr));
        return;
    }

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = sizeof(std::uint64_t) * kRenderTimestampCount;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    for (UINT slot = 0; slot < kRenderTimestampSlots; ++slot) {
        hr = gpu.device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&timestampReadback[slot]));
        if (FAILED(hr)) {
            timestampReadback[slot].Reset();
            timestampsSupported = false;
            return;
        }
        timestampMapped[slot] = nullptr;
        hr = timestampReadback[slot]->Map(0, nullptr, &timestampMapped[slot]);
        if (FAILED(hr)) {
            timestampReadback[slot].Reset();
            timestampsSupported = false;
            return;
        }
    }

    if (gpu.queue) {
        UINT64 frequency = 0;
        if (SUCCEEDED(gpu.queue->GetTimestampFrequency(&frequency)) &&
            frequency > 0)
            timestampFrequency = static_cast<double>(frequency);
    }
    if (timestampFrequency <= 0.0)
        timestampFrequency = 1.0e9; // assume nanoseconds when unknown

    timestampsSupported = true;
    ag3d::Log("Render timestamps enabled (frequency=%.0f Hz)", timestampFrequency);
}

// Records the timestamp resolve + copy for the current frame.
void EditorApp::Impl::ResolveRenderTimestamps(ID3D12GraphicsCommandList* cmd) {
    if (!timestampsSupported || !timestampHeap || !cmd)
        return;
    const UINT slot = static_cast<UINT>(renderFrameSerial % kRenderTimestampSlots);
    if (!timestampReadback[slot])
        return;

    // D3D12 resolves the query heap straight into the readback buffer.
    cmd->ResolveQueryData(timestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0,
                           kRenderTimestampCount, timestampReadback[slot].Get(),
                           0);
    timestampSlotFrame[slot] = renderFrameSerial;
}

// Reads back the timestamps of the oldest completed frame and turns them into
// per-pass millisecond figures.
void EditorApp::Impl::SampleRenderTimestamps() {
    if (!timestampsSupported)
        return;

    // A slot can only be read once the frame that wrote it is guaranteed to
    // have finished on the GPU. The bootstrap waits for the frame fence
    // before recording a new frame, so waiting three frames is conservative.
    constexpr std::uint64_t kSafeFrameDelay = 3;
    for (UINT slot = 0; slot < kRenderTimestampSlots; ++slot) {
        if (!timestampMapped[slot] || timestampSlotFrame[slot] == 0)
            continue;
        if (renderFrameSerial < timestampSlotFrame[slot] + kSafeFrameDelay)
            continue;

        const auto* ticks = static_cast<const std::uint64_t*>(timestampMapped[slot]);
        const auto toMs = [&](std::uint64_t begin, std::uint64_t end) {
            if (end <= begin)
                return 0.0f;
            return static_cast<float>(
                (static_cast<double>(end - begin) / timestampFrequency) * 1000.0);
        };
        // Timestamp layout:
        //   0 frame start, 1 after shadow, 2 after sky, 3 after terrain,
        //   4 after grass, 5 after trees, 6 after models, 7 after the water
        //   refraction copy, 8 after the water surface, 9 after the sand
        //   particles, 10 after the clouds, 11 frame end.
        const float gpuTotal = toMs(ticks[0], ticks[11]);
        const float gpuShadow = toMs(ticks[0], ticks[1]);
        const float gpuSky = toMs(ticks[1], ticks[2]);
        const float gpuTerrain = toMs(ticks[2], ticks[3]);
        const float gpuGrass = toMs(ticks[3], ticks[4]);
        const float gpuTrees = toMs(ticks[4], ticks[5]);
        const float gpuModels = toMs(ticks[5], ticks[6]);
        const float gpuWaterCopy = toMs(ticks[6], ticks[7]);
        const float gpuWater = toMs(ticks[7], ticks[8]);
        const float gpuParticles = toMs(ticks[8], ticks[9]);
        const float gpuCloud = toMs(ticks[9], ticks[10]);
        const float gpuOverlay = toMs(ticks[10], ticks[11]);

        // Exponential smoothing keeps the readout stable.
        const float blend = 0.12f;
        auto smooth = [&](float& target, float value) {
            target += (value - target) * blend;
        };
        smooth(renderStats.gpuTotalMs, gpuTotal);
        smooth(renderStats.gpuShadowMs, gpuShadow);
        smooth(renderStats.gpuSkyMs, gpuSky);
        smooth(renderStats.gpuTerrainMs, gpuTerrain);
        smooth(renderStats.gpuGrassMs, gpuGrass);
        smooth(renderStats.gpuTreesMs, gpuTrees);
        smooth(renderStats.gpuModelsMs, gpuModels);
        smooth(renderStats.gpuWaterMs, gpuWater);
        smooth(renderStats.gpuCloudMs, gpuCloud);
        smooth(renderStats.gpuOverlayMs, gpuOverlay);
        renderStats.gpuWaterCopyMs = gpuWaterCopy;
        renderStats.gpuParticlesMs = gpuParticles;
        renderStats.gpuTimingsValid = gpuTotal > 0.0f;
    }
}

void EditorApp::Impl::Render3D(ID3D12GraphicsCommandList* cmd,
                               ID3D12Resource* renderTarget,
                               D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t frameIndex) {
    if (!ready || !cmd || !hasViewport)
        return;
    if (viewportW < 8.0f || viewportH < 8.0f)
        return;
    if (!depthBuffer)
        return;

    ++terrainRenderSerial;
    ++renderFrameSerial;
    const auto cpuFrameStart = std::chrono::steady_clock::now();
    const auto cpuMark = [&](float& slot) {
        const auto now = std::chrono::steady_clock::now();
        slot = static_cast<float>(
            std::chrono::duration<double, std::milli>(now - cpuFrameStart).count());
    };
    // Reset the per-frame counters (the smoothed timings are kept).
    renderStats.drawCalls = 0;
    buildingLodUploadsThisFrame = 0;
    renderStats.shadowDraws = 0;
    renderStats.triangles = 0;
    renderStats.terrainTriangles = 0;
    renderStats.grassTriangles = 0;
    renderStats.treeTriangles = 0;
    renderStats.modelTriangles = 0;
    renderStats.stateChanges = 0;
    renderStats.culledEntities = 0;
    renderStats.visibleCells = 0;
    renderStats.totalCells = 0;
    renderStats.grassClumps = 0;

    EndRenderTimestamp(cmd, 0);
    UpdateTerrainPartition();
    UpdateFoliagePhysics(frameIndex);

    // Refresh the cached world transform for every entity once per frame.
    // Everything downstream (frustum culling, shadow pass, object constants,
    // water surface queries) reuses it instead of rebuilding the matrix
    // repeatedly.
    for (Entity& entity : entities) {
        entity.world = MakeWorldMatrix(entity.position, entity.rotation, entity.scale);
        entity.worldBoundsValid = false;
        if (!entity.mesh || entity.mesh->indexCount == 0)
            continue;
        XMVECTOR determinant;
        entity.inverseWorld = XMMatrixInverse(&determinant, entity.world);
        if (std::fabs(XMVectorGetX(determinant)) < 1.0e-8f)
            continue;
        // Conservative world-space AABB of the mesh bounds: transform the
        // eight local corners and take the extents.
        XMFLOAT3 minimum = entity.mesh->boundsMin;
        XMFLOAT3 maximum = entity.mesh->boundsMax;
        bool first = true;
        for (int corner = 0; corner < 8; ++corner) {
            const XMFLOAT3 local = {
                (corner & 1) ? maximum.x : minimum.x,
                (corner & 2) ? maximum.y : minimum.y,
                (corner & 4) ? maximum.z : minimum.z};
            XMFLOAT3 worldCorner;
            XMStoreFloat3(&worldCorner,
                          XMVector3Transform(XMLoadFloat3(&local), entity.world));
            if (first) {
                minimum = worldCorner;
                maximum = worldCorner;
                first = false;
            } else {
                minimum.x = std::min(minimum.x, worldCorner.x);
                minimum.y = std::min(minimum.y, worldCorner.y);
                minimum.z = std::min(minimum.z, worldCorner.z);
                maximum.x = std::max(maximum.x, worldCorner.x);
                maximum.y = std::max(maximum.y, worldCorner.y);
                maximum.z = std::max(maximum.z, worldCorner.z);
            }
        }
        entity.worldBoundsMin = minimum;
        entity.worldBoundsMax = maximum;
        entity.worldBoundsValid = true;
    }

    // Keep the terrain height field on the GPU: the water shader uses it for
    // depth-based colour and shoreline foam. The field is static between
    // sculpts, so only re-upload it when the landscape revision changes.
    if (terrain.exists &&
        (!heightRevisionValid || heightTerrainRevision != terrain.revision)) {
        if (UpdateHeightTexture()) {
            heightTerrainRevision = terrain.revision;
            heightRevisionValid = true;
        }
    }

    // Load the terrain albedo before the texture upload pass so it can be
    // copied and transitioned in this same command list.
    if (grassTexturePath.empty())
        grassTexturePath = (assetRoot / "Textures" / "grass.bmp").string();
    Texture2D* grass = LoadTexture(grassTexturePath, 512);
    if (!grass) {
        if (!proceduralTerrainTexture)
            proceduralTerrainTexture = CreateProceduralTerrainTexture();
        grass = proceduralTerrainTexture;
    }

    ProcessCloudNoiseTexture(cmd);
    ProcessPendingTextures(cmd);
    ProcessHeightTexture(cmd);
    UpdatePaintTexture();
    ProcessPaintTexture(cmd);
    UpdateTerrainPaintTexture();
    ProcessTerrainPaintTexture(cmd);
    UpdateMaterialContainers();
    UpdateMaterialParticles();
    UpdateSandSprayParticles();
    UpdateWaterInteractions(frameIndex);
    UpdateSandInteractions(frameIndex);
    RunWaterSimulation(cmd, frameIndex);
    RunSandSimulation(cmd, frameIndex);

    ImGuiIO& io = ImGui::GetIO();
    // The GPU viewport is exactly the rect the raycast and the projection
    // use (renderRect, established by DrawScenePanel). Recompute it here
    // only as a fallback when the UI has not produced one yet.
    const float scaleX =
        (renderRectW > 1.0f) ? 1.0f
                              : ((io.DisplaySize.x > 0.0f)
                                     ? width / io.DisplaySize.x : 1.0f);
    const float scaleY =
        (renderRectH > 1.0f) ? 1.0f
                              : ((io.DisplaySize.y > 0.0f)
                                     ? height / io.DisplaySize.y : 1.0f);

    RECT scissor = {};
    if (renderRectW > 1.0f && renderRectH > 1.0f) {
        scissor.left = static_cast<LONG>(renderRectX);
        scissor.top = static_cast<LONG>(renderRectY);
        scissor.right = static_cast<LONG>(renderRectX + renderRectW);
        scissor.bottom = static_cast<LONG>(renderRectY + renderRectH);
    } else {
        scissor.left = static_cast<LONG>(viewportX * scaleX);
        scissor.top = static_cast<LONG>(viewportY * scaleY);
        scissor.right = static_cast<LONG>((viewportX + viewportW) * scaleX);
        scissor.bottom = static_cast<LONG>((viewportY + viewportH) * scaleY);
    }
    if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
        return;

    D3D12_VIEWPORT d3dViewport = {};
    d3dViewport.TopLeftX = static_cast<float>(scissor.left);
    d3dViewport.TopLeftY = static_cast<float>(scissor.top);
    d3dViewport.Width = static_cast<float>(scissor.right - scissor.left);
    d3dViewport.Height = static_cast<float>(scissor.bottom - scissor.top);
    d3dViewport.MinDepth = 0.0f;
    d3dViewport.MaxDepth = 1.0f;

    // ---- Lighting / atmosphere constants -------------------------------
    const XMVECTOR sunDirV =
        XMVector3Normalize(XMLoadFloat3(&environmentSunDirection));
    XMFLOAT4 sunDir;
    XMStoreFloat4(&sunDir, sunDirV);

    const XMFLOAT4 sunColor = environmentSunColor;
    const XMFLOAT4 ambient = environmentAmbient;
    const float exposure = environmentExposure;
    const float terrainSize = terrain.exists ? terrain.size : 160.0f;
    const float terrainDepth = terrain.exists ? terrain.depth : 160.0f;

    const bool underwater = water.exists && cameraPosition.y < water.level;

    // Orthographic sun frustum fitted to the camera neighbourhood. The old
    // setup covered the whole world (6.5 km for a 5 km landscape) with a
    // 1024 map, i.e. ~6 m per texel: the shadows were both blurry and
    // useless. Fitting the frustum to a few hundred metres around the camera
    // gives sub-texel accuracy AND lets the shadow pass cull casters.
    static constexpr float kShadowMapSize = 4096.0f;
    static constexpr float kShadowExtent = 220.0f; // half-width of the light box
    const float lightExtent = std::min(
        std::max(terrainSize * 0.62f, 40.0f), kShadowExtent);
    // Centre the light box on the camera, snapped to the shadow texel grid so
    // the shadow edges do not shimmer as the camera moves.
    const float texelWorld = (lightExtent * 2.0f) / kShadowMapSize;
    const float lightCenterX =
        std::round(cameraPosition.x / texelWorld) * texelWorld;
    const float lightCenterZ =
        std::round(cameraPosition.z / texelWorld) * texelWorld;
    const XMVECTOR lightCenter = XMVectorSet(lightCenterX, 2.0f, lightCenterZ, 0.0f);
    const XMVECTOR lightEye = XMVectorAdd(lightCenter, XMVectorScale(sunDirV, lightExtent * 1.7f));
    const XMMATRIX lightView = XMMatrixLookAtLH(lightEye, lightCenter,
                                                XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    const XMMATRIX lightProj = XMMatrixOrthographicLH(
        lightExtent * 2.0f, lightExtent * 2.0f, 1.0f, lightExtent * 4.0f);

    FrameCB frame = {};
    XMStoreFloat4x4(&frame.viewProj, XMLoadFloat4x4(&viewProj));
    XMStoreFloat4x4(&frame.invViewProj, XMLoadFloat4x4(&invViewProj));
    XMStoreFloat4x4(&frame.lightViewProj, XMMatrixMultiply(lightView, lightProj));
    frame.cameraPos = {cameraPosition.x, cameraPosition.y, cameraPosition.z, 1.0f};
    frame.sunDir = sunDir;
    frame.sunColor = sunColor;
    frame.ambient = ambient;
    frame.misc = {time, static_cast<float>(width), static_cast<float>(height), exposure};
    frame.fogColor = environmentFogColor;
    frame.fogParams = {water.exists ? water.level : 0.0f,
                       environmentFogDensity, environmentFogHeightFalloff,
                       environmentFogAmount};
    frame.skyParams = {1.0f, underwater ? 1.0f : 0.0f,
                       water.exists ? 1.0f : 0.0f, environmentCloudCoverage};
    frame.shadowParams = {1.0f / kShadowMapSize, 0.0012f, 0.92f, 1.0f};
    frame.viewportRect = {d3dViewport.TopLeftX, d3dViewport.TopLeftY,
                          d3dViewport.Width, d3dViewport.Height};

    auto applyObject = [&](const XMFLOAT3& position, const XMFLOAT3& rotation,
                           const XMFLOAT3& scale, const XMFLOAT4& tint,
                           const XMFLOAT4& extra, const XMFLOAT4& extra2,
                           XMFLOAT4 extra3 = {}) {
        ObjectCB object = {};
        XMStoreFloat4x4(&object.world, MakeWorldMatrix(position, rotation, scale));
        object.tint = tint;
        object.extra = extra;
        object.extra2 = extra2;
        object.extra3 = extra3;
        // extra4/extra5 stay zeroed; ReHuman materials read them but tolerate 0.
        cmd->SetGraphicsRoot32BitConstants(2, 40, &object, 0);
    };

    // Same, but reuses a prebuilt world matrix (see Entity::world).
    auto applyObjectMatrix = [&](const XMMATRIX& world, const XMFLOAT4& tint,
                                 const XMFLOAT4& extra, const XMFLOAT4& extra2,
                                 XMFLOAT4 extra3 = {}) {
        ObjectCB object = {};
        XMStoreFloat4x4(&object.world, world);
        object.tint = tint;
        object.extra = extra;
        object.extra2 = extra2;
        object.extra3 = extra3;
        cmd->SetGraphicsRoot32BitConstants(2, 40, &object, 0);
    };

    Texture2D* white = whiteTexture;
    const D3D12_GPU_DESCRIPTOR_HANDLE whiteHandle =
        white ? white->gpuHandle : gpu.srvHeap->GetGPUDescriptorHandleForHeapStart();
    const D3D12_GPU_DESCRIPTOR_HANDLE grassHandle =
        grass ? grass->gpuHandle : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE foliageAtlasHandle =
        foliageAtlas ? foliageAtlas->gpuHandle : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE treeBarkAlbedoHandle =
        treeBarkAlbedo ? treeBarkAlbedo->gpuHandle : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE treeBarkNormalHandle =
        treeBarkNormal ? treeBarkNormal->gpuHandle : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE treeBarkRoughnessHandle =
        treeBarkRoughness ? treeBarkRoughness->gpuHandle : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE treeBarkHeightHandle =
        treeBarkHeight ? treeBarkHeight->gpuHandle : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE grassBladeMaskHandle =
        grassBladeMaskAtlas ? grassBladeMaskAtlas->gpuHandle : grassHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE shadowHandle =
        shadowSrvGpu.ptr ? shadowSrvGpu : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE heightHandle =
        (heightTexture && heightSrvGpu.ptr) ? heightSrvGpu : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE paintHandle =
        (paintTexture && paintSrvGpu.ptr) ? paintSrvGpu : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE terrainPaintHandle =
        terrainPaintTexture && terrainPaintSrvGpu.ptr ? terrainPaintSrvGpu : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE sandStateHandle =
        sandSimulationInitialized
            ? sandSimulationSrv[sandSimulationReadIndex] : whiteHandle;
    const D3D12_GPU_DESCRIPTOR_HANDLE waterStateHandle =
        waterSimulationInitialized
            ? waterSimulationSrv[waterSimulationReadIndex] : whiteHandle;
    const XMFLOAT4 sandObjectParams = {
        sandSimulationCenter.x, sandSimulationCenter.y,
        kSandSimulationExtent,
        sandSimulationInitialized ? 1.0f : 0.0f};
    const XMFLOAT4 terrainObjectParams = {
        terrain.size, water.level,
        waterSimulationInitialized ? 1.0f : 0.0f, 1.0f};
    const XMFLOAT4 terrainWaveCenterParams = {
        waterSimulationCenter.x, waterSimulationCenter.y, terrain.depth, 0.0f};
    const XMFLOAT4 terrainPatchWaveParams = {
        waterSimulationCenter.x, waterSimulationCenter.y, terrain.depth, 1.0f};

    auto setFrame = [&]() {
        if (frameIndex < kFrameCount && frameCBMapped[frameIndex])
            std::memcpy(frameCBMapped[frameIndex], &frame, sizeof(frame));
        else
            ag3d::LogError("ERROR: frameCBMapped[%u] is null!", frameIndex);
        cmd->SetGraphicsRootSignature(rootSignature.Get());
        ID3D12DescriptorHeap* heaps[] = {gpu.srvHeap};
        cmd->SetDescriptorHeaps(1, heaps);
        cmd->SetGraphicsRootConstantBufferView(0, frameCBAddress[frameIndex]);
        cmd->SetGraphicsRootConstantBufferView(
            9, foliagePhysicsAddress[frameIndex]);
    };

    // ------------------------------------------------------------------
    // Shadow pass: render landscape + models from the sun into the map.
    // ------------------------------------------------------------------
    if (shadowMap && shadowDsv.ptr) {
        auto transitionShadow = [&](D3D12_RESOURCE_STATES before,
                                    D3D12_RESOURCE_STATES after) {
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = shadowMap.Get();
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = after;
            cmd->ResourceBarrier(1, &barrier);
        };

        if (shadowRead)
            transitionShadow(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                             D3D12_RESOURCE_STATE_DEPTH_WRITE);

        // The viewport MUST match the shadow map resolution: the previous
        // 2048x2048 viewport on a 1024x1024 map rasterised only the
        // top-left quadrant of the light frustum.
        D3D12_VIEWPORT shadowViewport = {};
        shadowViewport.Width = kShadowMapSize;
        shadowViewport.Height = kShadowMapSize;
        shadowViewport.MinDepth = 0.0f;
        shadowViewport.MaxDepth = 1.0f;
        D3D12_RECT shadowScissor = {0, 0,
                                    static_cast<LONG>(kShadowMapSize),
                                    static_cast<LONG>(kShadowMapSize)};

        cmd->OMSetRenderTargets(0, nullptr, FALSE, &shadowDsv);
        cmd->ClearDepthStencilView(shadowDsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0,
                                   nullptr);
        cmd->RSSetViewports(1, &shadowViewport);
        cmd->RSSetScissorRects(1, &shadowScissor);
        setFrame();
        cmd->SetPipelineState(psoShadow.Get());
        cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
        cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
        cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
        cmd->SetGraphicsRootDescriptorTable(7, terrainPaintHandle);
        cmd->SetGraphicsRootDescriptorTable(8, sandStateHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        if (terrain.exists) {
            // Light-frustum cull: only casters inside the shadow box can
            // affect the shadow map. The old camera-distance test drew ~30
            // LOD0 terrain cells (32k triangles each) into a map that only
            // covers the light box.
            const float shadowCullRadius = lightExtent * 1.5f;
            const float shadowCullRadiusSq = shadowCullRadius * shadowCullRadius;
            if (terrain.partitioned) {
                const auto& cells = terrain.partition.Cells();
                for (std::size_t i = 0; i < cells.size(); ++i) {
                    const TerrainGpuCell& gpuCell = terrain.partitionMeshes[i];
                    if (!cells[i].visible)
                        continue;
                    const float cellRadius = 0.5f * std::sqrt(
                        (cells[i].maximum.x - cells[i].minimum.x) *
                            (cells[i].maximum.x - cells[i].minimum.x) +
                        (cells[i].maximum.z - cells[i].minimum.z) *
                            (cells[i].maximum.z - cells[i].minimum.z));
                    const float cellCenterX = (cells[i].minimum.x + cells[i].maximum.x) * 0.5f;
                    const float cellCenterZ = (cells[i].minimum.z + cells[i].maximum.z) * 0.5f;
                    const float dx = cellCenterX - lightCenterX;
                    const float dz = cellCenterZ - lightCenterZ;
                    const bool insideShadowBox =
                        (dx * dx + dz * dz) <= (shadowCullRadiusSq + cellRadius * cellRadius);
                    if (!insideShadowBox)
                        continue;
                    if (gpuCell.mesh.indexCount > 0 &&
                        cells[i].distance <= 250.0f) {
                        applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                                    sandObjectParams, {terrain.size, water.level, 0.0f, 1.0f},
                                    {0.0f, 0.0f, terrain.depth, 0.0f});
                        cmd->IASetVertexBuffers(0, 1, &gpuCell.mesh.vertexView);
                        cmd->IASetIndexBuffer(&gpuCell.mesh.indexView);
                        cmd->DrawIndexedInstanced(gpuCell.mesh.indexCount, 1, 0, 0, 0);
                    }
                    if (gpuCell.treeMesh.indexCount > 0 &&
                        cells[i].distance <= 45.0f) {
                        cmd->SetPipelineState(psoTreeShadow.Get());
                        cmd->SetGraphicsRootDescriptorTable(1,
                                                            foliageAtlasHandle);
                        applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1},
                                    {1, 1, 1, 1}, {1.0f, 0.92f, 0.0f, 0.0f},
                                    {terrain.size, water.level, 0.0f, 0.0f},
                                    {0.0f, 0.0f, terrain.depth, 0.0f});
                        cmd->IASetVertexBuffers(0, 1,
                                                &gpuCell.treeMesh.vertexView);
                        cmd->IASetIndexBuffer(&gpuCell.treeMesh.indexView);
                        cmd->DrawIndexedInstanced(
                            gpuCell.treeMesh.indexCount, 1, 0, 0, 0);
                        cmd->SetPipelineState(psoShadow.Get());
                        cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
                    }
                }
            } else if (terrain.mesh.indexCount > 0) {
                applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                            sandObjectParams, {terrain.size, water.level, 0.0f, 1.0f},
                            {0.0f, 0.0f, terrain.depth, 0.0f});
                cmd->IASetVertexBuffers(0, 1, &terrain.mesh.vertexView);
                cmd->IASetIndexBuffer(&terrain.mesh.indexView);
                cmd->DrawIndexedInstanced(terrain.mesh.indexCount, 1, 0, 0, 0);
            }
            if (terrain.sandLodMesh.indexCount > 0) {
                applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                            sandObjectParams,
                            {terrain.size, water.level, 0.0f, 1.0f},
                            {0.0f, 0.0f, terrain.depth, 1.0f});
                cmd->IASetVertexBuffers(0, 1,
                                        &terrain.sandLodMesh.vertexView);
                cmd->IASetIndexBuffer(&terrain.sandLodMesh.indexView);
                cmd->DrawIndexedInstanced(
                    terrain.sandLodMesh.indexCount, 1, 0, 0, 0);
            }
        }

        for (const Entity& entity : entities) {
            if (!entity.visible)
                continue;

            if (entity.kind == "ReHuman" && !entity.rehumanSubmeshes.empty()) {
                const float dx = entity.position.x - cameraPosition.x;
                const float dz = entity.position.z - cameraPosition.z;
                if (dx * dx + dz * dz > 45.0f * 45.0f)
                    continue;

                for (const auto& submesh : entity.rehumanSubmeshes) {
                    if (!submesh.mesh || submesh.mesh->indexCount == 0)
                        continue;
                    applyObjectMatrix(entity.world,
                                     {1, 1, 1, 1}, {0, 0, 0, 0}, {0, 0, 0, 0});
                    cmd->IASetVertexBuffers(0, 1, &submesh.mesh->vertexView);
                    cmd->IASetIndexBuffer(&submesh.mesh->indexView);
                    cmd->DrawIndexedInstanced(submesh.mesh->indexCount, 1, 0, 0, 0);
                }
            } else if (entity.mesh && entity.mesh->indexCount > 0) {
                const float dx = entity.position.x - cameraPosition.x;
                const float dz = entity.position.z - cameraPosition.z;
                if (dx * dx + dz * dz > 45.0f * 45.0f)
                    continue;
                applyObjectMatrix(entity.world,
                                  {1, 1, 1, 1}, {0, 0, 0, 0}, {0, 0, 0, 0});
                cmd->IASetVertexBuffers(0, 1, &entity.mesh->vertexView);
                cmd->IASetIndexBuffer(&entity.mesh->indexView);
                cmd->DrawIndexedInstanced(entity.mesh->indexCount, 1, 0, 0, 0);
            }

            if (entity.hasMaterialContainer &&
                entity.materialContainer.containedType != ContainedType::None &&
                entity.materialContainer.fillAmount > 0.0f &&
                containerWaterPlaneMesh && containerSandPileMesh) {
                const float fillRatio = std::clamp(
                    entity.materialContainer.fillAmount /
                        std::max(entity.materialContainer.capacity, 0.01f),
                    0.0f, 1.0f);
                const XMMATRIX entityWorld =
                    MakeWorldMatrix(entity.position, entity.rotation, entity.scale);
                const float interiorBottom = entity.mesh->boundsMin.y + 0.08f;
                const float interiorHeight = std::max(
                    (entity.mesh->boundsMax.y - entity.mesh->boundsMin.y) * 0.72f,
                    0.08f);
                const XMFLOAT3 localCenter = {
                    0.0f, interiorBottom + interiorHeight * fillRatio, -0.035f};
                XMFLOAT3 contentPosition;
                XMStoreFloat3(&contentPosition,
                              XMVector3TransformCoord(XMLoadFloat3(&localCenter),
                                                      entityWorld));
                const XMFLOAT3 contentScale = {
                    std::fabs(entity.scale.x) * 0.37f,
                    std::max(interiorHeight * fillRatio * 0.5f, 0.035f),
                    std::fabs(entity.scale.z) * 0.30f};
                cmd->SetPipelineState(psoProp.Get());
                if (entity.materialContainer.containedType == ContainedType::Water) {
                    applyObject(contentPosition, entity.rotation,
                                {contentScale.x, 1.0f, contentScale.z},
                                {0.08f, 0.43f, 0.62f, 1.0f},
                                {1.0f, 0.65f, 1.0f, 1.0f}, {0, 0, 0, 0});
                    cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
                    cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
                    cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
                    cmd->IASetVertexBuffers(0, 1, &containerWaterPlaneMesh->vertexView);
                    cmd->IASetIndexBuffer(&containerWaterPlaneMesh->indexView);
                    cmd->DrawIndexedInstanced(containerWaterPlaneMesh->indexCount, 1, 0, 0, 0);
                } else {
                    const XMFLOAT3 localPileCenter = {
                        0.0f, interiorBottom + interiorHeight * fillRatio * 0.18f,
                        -0.035f};
                    XMFLOAT3 pilePosition;
                    XMStoreFloat3(&pilePosition,
                                  XMVector3TransformCoord(
                                      XMLoadFloat3(&localPileCenter), entityWorld));
                    applyObject(pilePosition, entity.rotation,
                                {contentScale.x, contentScale.y, contentScale.z},
                                {1.0f, 0.84f, 0.60f, 1.0f},
                                {1.0f, 0.65f, 1.0f, 1.0f}, {0, 0, 0, 0});
                    cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
                    cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
                    cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
                    cmd->IASetVertexBuffers(0, 1, &containerSandPileMesh->vertexView);
                    cmd->IASetIndexBuffer(&containerSandPileMesh->indexView);
                    cmd->DrawIndexedInstanced(containerSandPileMesh->indexCount, 1, 0, 0, 0);
                }
            }
        }

        transitionShadow(D3D12_RESOURCE_STATE_DEPTH_WRITE,
                         D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        shadowRead = true;
    }
    EndRenderTimestamp(cmd, 1);
    cpuMark(renderStats.cpuShadowMs);

    // ------------------------------------------------------------------
    // Main colour pass.
    //
    // The scene is rendered into a linear HDR target when the
    // post-processing chain is available. The chain then combines it with
    // the bloom, applies the filmic curve and writes the final image to
    // the backbuffer.
    // ------------------------------------------------------------------
    const float darkClear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    D3D12_CPU_DESCRIPTOR_HANDLE sceneRtv = rtv;
    const bool hdrSceneTarget = postProcessReady && sceneColorTexture;
    if (hdrSceneTarget) {
        // The barrier is only emitted when the state really changes. The
        // target is created in the shader resource state, so the first frame
        // promotes it, and the post chain demotes it again at the end of the
        // frame. If the chain is switched off the target simply stays in the
        // render target state and no barrier is needed.
        if (sceneColorState != D3D12_RESOURCE_STATE_RENDER_TARGET) {
            D3D12_RESOURCE_BARRIER sceneBarrier = {};
            sceneBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            sceneBarrier.Transition.pResource = sceneColorTexture.Get();
            sceneBarrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            sceneBarrier.Transition.StateBefore = sceneColorState;
            sceneBarrier.Transition.StateAfter =
                D3D12_RESOURCE_STATE_RENDER_TARGET;
            cmd->ResourceBarrier(1, &sceneBarrier);
            sceneColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        }
        sceneRtv = sceneColorRtvCpu;
    }
    cmd->OMSetRenderTargets(1, &sceneRtv, FALSE, &dsvHandle);
    // The viewport and scissor must be restored BEFORE the clears: clears are
    // scissor-rect bound, and the shadow pass left a 2048x2048 scissor active,
    // so the colour/depth clears were covering the wrong region.
    cmd->RSSetViewports(1, &d3dViewport);
    cmd->RSSetScissorRects(1, &scissor);
    cmd->ClearRenderTargetView(sceneRtv, darkClear, 0, nullptr);
    cmd->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    setFrame(); // Upload frame constants
    cmd->SetGraphicsRootDescriptorTable(7, terrainPaintHandle);
    cmd->SetGraphicsRootDescriptorTable(8, sandStateHandle);
    cmd->SetGraphicsRootDescriptorTable(10, waterStateHandle);

    // 1. Sky pass: full-screen triangle with depth testing COMPLETELY DISABLED.
    // PSO has DepthEnable = FALSE, DepthWriteMask = ZERO, CullMode = NONE.
    // Sky draws first (after clear), terrain/water overwrite with depth < 1.0.
    if (!psoSky) {
        ag3d::LogError("ERROR: psoSky is null!");
    } else {
        cmd->SetPipelineState(psoSky.Get());
        cmd->SetGraphicsRootDescriptorTable(1, cloudNoiseSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
        cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetVertexBuffers(0, 0, nullptr);
        cmd->DrawInstanced(3, 1, 0, 0);
        ++renderStats.drawCalls;
    }
    EndRenderTimestamp(cmd, 2);
    cpuMark(renderStats.cpuSkyMs);

    // DEBUG: Test clear after sky to see if sky drew
    // const float testClear[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    // cmd->ClearRenderTargetView(rtv, testClear, 0, nullptr);
    // ag3d::Log("DEBUG: Red clear after sky");

    // 2. Grid overlay.
    if (showGrid) {
        cmd->SetPipelineState(psoLine.Get());
        applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                    {0, 0, 0, 0}, {0, 0, 0, 0});
        cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
        cmd->IASetVertexBuffers(0, 1, &gridView);
        cmd->DrawInstanced(gridVertexCount, 1, 0, 0);
    }

    // 3. Landscape with PBR lighting + shadows.
    if (terrain.exists && terrain.partitioned) {
        const auto& cells = terrain.partition.Cells();
        renderStats.totalCells = static_cast<std::uint32_t>(cells.size());
        bool boundTerrainState = false;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const TerrainGpuCell& gpuCell = terrain.partitionMeshes[i];
            if (!cells[i].visible || gpuCell.mesh.indexCount == 0)
                continue;
            ++renderStats.visibleCells;
            if (!boundTerrainState) {
                cmd->SetPipelineState(psoLit.Get());
                applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                            sandObjectParams, terrainObjectParams,
                            terrainWaveCenterParams);
                cmd->SetGraphicsRootDescriptorTable(1, grassHandle);
                cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
                cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
                cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
                cmd->SetGraphicsRootDescriptorTable(7, terrainPaintHandle);
                cmd->SetGraphicsRootDescriptorTable(8, sandStateHandle);
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                boundTerrainState = true;
            }
            cmd->IASetVertexBuffers(0, 1, &gpuCell.mesh.vertexView);
            cmd->IASetIndexBuffer(&gpuCell.mesh.indexView);
            cmd->DrawIndexedInstanced(gpuCell.mesh.indexCount, 1, 0, 0, 0);
            ++renderStats.drawCalls;
            renderStats.triangles += gpuCell.mesh.indexCount / 3;
            renderStats.terrainTriangles += gpuCell.mesh.indexCount / 3;
        }
        EndRenderTimestamp(cmd, 3);
        bool boundGrassState = false;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const TerrainGpuCell& gpuCell = terrain.partitionMeshes[i];
            if (!cells[i].visible || gpuCell.grassMesh.indexCount == 0 ||
                cells[i].distance > 60.0f)
                continue;
            if (!boundGrassState) {
                cmd->SetPipelineState(psoLit.Get());
                applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                            {1.0f, 0.82f, 0.0f, 0.0f},
                            {terrain.size, water.level, 1.0f, 0.0f});
                cmd->SetGraphicsRootDescriptorTable(1, grassBladeMaskHandle);
                cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
                cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
                cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                boundGrassState = true;
            }
            cmd->IASetVertexBuffers(0, 1, &gpuCell.grassMesh.vertexView);
            cmd->IASetIndexBuffer(&gpuCell.grassMesh.indexView);
            cmd->DrawIndexedInstanced(
                gpuCell.grassMesh.indexCount, 1, 0, 0, 0);
            ++renderStats.drawCalls;
            renderStats.triangles += gpuCell.grassMesh.indexCount / 3;
            renderStats.grassTriangles += gpuCell.grassMesh.indexCount / 3;
            // 24 blades of 6 vertices each.
            renderStats.grassClumps +=
                gpuCell.grassMesh.indexCount / (24u * 6u);
        }
        EndRenderTimestamp(cmd, 4);
        bool boundTreeState = false;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const TerrainGpuCell& gpuCell = terrain.partitionMeshes[i];
            if (!cells[i].visible || gpuCell.treeMesh.indexCount == 0)
                continue;
            if (!boundTreeState) {
                cmd->SetPipelineState(psoTreeFoliage.Get());
                applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                            {1.8f, 0.82f, 0.035f, 0.96f},
                            {terrain.size, water.level, 0.0f, 0.0f});
                cmd->SetGraphicsRootDescriptorTable(1, foliageAtlasHandle);
                cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
                cmd->SetGraphicsRootDescriptorTable(4, treeBarkAlbedoHandle);
                cmd->SetGraphicsRootDescriptorTable(6, treeBarkNormalHandle);
                cmd->SetGraphicsRootDescriptorTable(7, treeBarkRoughnessHandle);
                cmd->SetGraphicsRootDescriptorTable(8, treeBarkHeightHandle);
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                boundTreeState = true;
            }
            cmd->IASetVertexBuffers(0, 1, &gpuCell.treeMesh.vertexView);
            cmd->IASetIndexBuffer(&gpuCell.treeMesh.indexView);
            cmd->DrawIndexedInstanced(
                gpuCell.treeMesh.indexCount, 1, 0, 0, 0);
            ++renderStats.drawCalls;
            renderStats.triangles += gpuCell.treeMesh.indexCount / 3;
            renderStats.treeTriangles += gpuCell.treeMesh.indexCount / 3;
        }
        EndRenderTimestamp(cmd, 5);
    } else if (terrain.exists && terrain.mesh.indexCount > 0) {
        cmd->SetPipelineState(psoLit.Get());
        applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                    sandObjectParams, terrainObjectParams,
                    terrainWaveCenterParams);
        cmd->SetGraphicsRootDescriptorTable(1, grassHandle);
        cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
        cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
        cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(7, terrainPaintHandle);
        cmd->SetGraphicsRootDescriptorTable(8, sandStateHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetVertexBuffers(0, 1, &terrain.mesh.vertexView);
        cmd->IASetIndexBuffer(&terrain.mesh.indexView);
        cmd->DrawIndexedInstanced(terrain.mesh.indexCount, 1, 0, 0, 0);
    }
    if (terrain.exists && terrain.sandLodMesh.indexCount > 0) {
        cmd->SetPipelineState(psoLit.Get());
        applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                    sandObjectParams, terrainObjectParams,
                    terrainPatchWaveParams);
        cmd->SetGraphicsRootDescriptorTable(1, grassHandle);
        cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
        cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
        cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(7, terrainPaintHandle);
        cmd->SetGraphicsRootDescriptorTable(8, sandStateHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetVertexBuffers(0, 1, &terrain.sandLodMesh.vertexView);
        cmd->IASetIndexBuffer(&terrain.sandLodMesh.indexView);
        cmd->DrawIndexedInstanced(terrain.sandLodMesh.indexCount, 1, 0, 0, 0);
    }

    if (psoRoad && !cityRoadMeshes.empty()) {
        cmd->SetPipelineState(psoRoad.Get());
        applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                    {0, 0, 0, 0}, {0, 0, 0, 0});
        cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
        cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (terrain.partitioned) {
            const auto& cells = terrain.partition.Cells();
            const std::size_t count =
                std::min(cells.size(), cityRoadMeshes.size());
            for (std::size_t i = 0; i < count; ++i) {
                if (!cells[i].visible || cityRoadMeshes[i].indexCount == 0)
                    continue;
                cmd->IASetVertexBuffers(0, 1,
                                        &cityRoadMeshes[i].vertexView);
                cmd->IASetIndexBuffer(&cityRoadMeshes[i].indexView);
                cmd->DrawIndexedInstanced(
                    cityRoadMeshes[i].indexCount, 1, 0, 0, 0);
            }
        } else if (cityRoadMeshes.front().indexCount > 0) {
            cmd->IASetVertexBuffers(0, 1, &cityRoadMeshes.front().vertexView);
            cmd->IASetIndexBuffer(&cityRoadMeshes.front().indexView);
            cmd->DrawIndexedInstanced(
                cityRoadMeshes.front().indexCount, 1, 0, 0, 0);
        }
    }

    // 4. Models and props.
    const XMFLOAT4X4& cameraViewProjection = viewProj;
    const auto makeCameraPlane = [](float x, float y, float z, float d) {
        ag3d::world::terrain::LandscapePlane plane;
        plane.normal = {x, y, z};
        plane.distance = d;
        const float planeLength = std::sqrt(x * x + y * y + z * z);
        if (planeLength > 1.0e-6f) {
            plane.normal.x /= planeLength;
            plane.normal.y /= planeLength;
            plane.normal.z /= planeLength;
            plane.distance /= planeLength;
        }
        return plane;
    };
    const std::array<ag3d::world::terrain::LandscapePlane, 6> cameraFrustum = {{
        makeCameraPlane(cameraViewProjection._11 + cameraViewProjection._14,
                        cameraViewProjection._21 + cameraViewProjection._24,
                        cameraViewProjection._31 + cameraViewProjection._34,
                        cameraViewProjection._41 + cameraViewProjection._44),
        makeCameraPlane(cameraViewProjection._14 - cameraViewProjection._11,
                        cameraViewProjection._24 - cameraViewProjection._21,
                        cameraViewProjection._34 - cameraViewProjection._31,
                        cameraViewProjection._44 - cameraViewProjection._41),
        makeCameraPlane(cameraViewProjection._12 + cameraViewProjection._14,
                        cameraViewProjection._22 + cameraViewProjection._24,
                        cameraViewProjection._32 + cameraViewProjection._34,
                        cameraViewProjection._42 + cameraViewProjection._44),
        makeCameraPlane(cameraViewProjection._14 - cameraViewProjection._12,
                        cameraViewProjection._24 - cameraViewProjection._22,
                        cameraViewProjection._34 - cameraViewProjection._32,
                        cameraViewProjection._44 - cameraViewProjection._42),
        makeCameraPlane(cameraViewProjection._13, cameraViewProjection._23,
                        cameraViewProjection._33, cameraViewProjection._43),
        makeCameraPlane(cameraViewProjection._14 - cameraViewProjection._13,
                        cameraViewProjection._24 - cameraViewProjection._23,
                        cameraViewProjection._34 - cameraViewProjection._33,
                        cameraViewProjection._44 - cameraViewProjection._43)}};
    const auto isEntityInCameraFrustum = [&cameraFrustum](
        const Entity& entity) {
        const XMFLOAT3 localCenter = {
            (entity.mesh->boundsMin.x + entity.mesh->boundsMax.x) * 0.5f,
            (entity.mesh->boundsMin.y + entity.mesh->boundsMax.y) * 0.5f,
            (entity.mesh->boundsMin.z + entity.mesh->boundsMax.z) * 0.5f};
        XMFLOAT3 worldCenter;
        XMStoreFloat3(
            &worldCenter,
            XMVector3Transform(XMLoadFloat3(&localCenter), entity.world));
        const float halfX =
            (entity.mesh->boundsMax.x - entity.mesh->boundsMin.x) * 0.5f;
        const float halfY =
            (entity.mesh->boundsMax.y - entity.mesh->boundsMin.y) * 0.5f;
        const float halfZ =
            (entity.mesh->boundsMax.z - entity.mesh->boundsMin.z) * 0.5f;
        const float maxScale = std::max(
            {std::abs(entity.scale.x), std::abs(entity.scale.y),
             std::abs(entity.scale.z)});
        const float radius = std::sqrt(halfX * halfX + halfY * halfY +
                                       halfZ * halfZ) * maxScale;
        for (const auto& plane : cameraFrustum) {
            const float distance =
                plane.normal.x * worldCenter.x +
                plane.normal.y * worldCenter.y +
                plane.normal.z * worldCenter.z + plane.distance;
            if (distance < -radius)
                return false;
        }
        return true;
    };
    for (Entity& entity : entities) {
        if (!entity.visible)
            continue;

        if (entity.kind == "ReHuman" && !entity.rehumanSubmeshes.empty()) {
            // Render ReHuman with proper shaders per submesh
            for (const auto& submesh : entity.rehumanSubmeshes) {
                if (!submesh.mesh || submesh.mesh->indexCount == 0)
                    continue;

                // Frustum culling using submesh bounds
                const XMFLOAT3 localCenter = {
                    (submesh.mesh->boundsMin.x + submesh.mesh->boundsMax.x) * 0.5f,
                    (submesh.mesh->boundsMin.y + submesh.mesh->boundsMax.y) * 0.5f,
                    (submesh.mesh->boundsMin.z + submesh.mesh->boundsMax.z) * 0.5f};
                XMFLOAT3 worldCenter;
                XMStoreFloat3(&worldCenter, XMVector3Transform(XMLoadFloat3(&localCenter),
                                                              entity.world));
                const float halfX = (submesh.mesh->boundsMax.x - submesh.mesh->boundsMin.x) * 0.5f;
                const float halfY = (submesh.mesh->boundsMax.y - submesh.mesh->boundsMin.y) * 0.5f;
                const float halfZ = (submesh.mesh->boundsMax.z - submesh.mesh->boundsMin.z) * 0.5f;
                const float maxScale = std::max({std::fabs(entity.scale.x), std::fabs(entity.scale.y), std::fabs(entity.scale.z)});
                const float radius = std::sqrt(halfX * halfX + halfY * halfY + halfZ * halfZ) * maxScale;
                bool inFrustum = true;
                for (const auto& plane : cameraFrustum) {
                    const float distance = plane.normal.x * worldCenter.x + plane.normal.y * worldCenter.y + plane.normal.z * worldCenter.z + plane.distance;
                    if (distance < -radius) { inFrustum = false; break; }
                }
                if (!inFrustum) continue;

                // Select appropriate PSO - use UNSKINNED PSOs since vertex data is MeshVertex format (no bone indices/weights)
                ID3D12PipelineState* pso = nullptr;
                switch (submesh.materialSlot) {
                case ag3d::rehuman::ReHumanMaterialSlot::Skin:
                    pso = psoReHumanSkin.Get();
                    break;
                case ag3d::rehuman::ReHumanMaterialSlot::EyeSclera:
                case ag3d::rehuman::ReHumanMaterialSlot::EyeIris:
                    pso = psoReHumanEye.Get();
                    break;
                case ag3d::rehuman::ReHumanMaterialSlot::Hair:
                case ag3d::rehuman::ReHumanMaterialSlot::Eyebrows:
                case ag3d::rehuman::ReHumanMaterialSlot::Eyelashes:
                    pso = psoReHumanHair.Get();
                    break;
                case ag3d::rehuman::ReHumanMaterialSlot::TopGarment:
                case ag3d::rehuman::ReHumanMaterialSlot::BottomGarment:
                case ag3d::rehuman::ReHumanMaterialSlot::Shoes:
                case ag3d::rehuman::ReHumanMaterialSlot::Underwear:
                case ag3d::rehuman::ReHumanMaterialSlot::Accessory:
                    pso = psoReHumanCloth.Get();
                    break;
                default:
                    pso = psoProp.Get();
                    break;
                }

                if (!pso) pso = psoProp.Get();

                cmd->SetPipelineState(pso);
                applyObjectMatrix(entity.world, entity.tint,
                                  submesh.extra, submesh.extra2, submesh.extra3);
                cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);  // t0 Albedo
                cmd->SetGraphicsRootDescriptorTable(3, shadowHandle); // t1 ShadowMap
                cmd->SetGraphicsRootDescriptorTable(4, whiteHandle);  // t2 MicroNormal (white since we don't have it)
                cmd->SetGraphicsRootDescriptorTable(6, whiteHandle);  // t3 DetailMask (white since we don't have it)
                cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                cmd->IASetVertexBuffers(0, 1, &submesh.mesh->vertexView);
                cmd->IASetIndexBuffer(&submesh.mesh->indexView);
                cmd->DrawIndexedInstanced(submesh.mesh->indexCount, 1, 0, 0, 0);
                ++renderStats.drawCalls;
                renderStats.triangles += submesh.mesh->indexCount / 3;
                renderStats.modelTriangles += submesh.mesh->indexCount / 3;
            }
        } else if (entity.mesh && entity.mesh->indexCount > 0) {
            if (!isEntityInCameraFrustum(entity)) {
                ++renderStats.culledEntities;
                continue;
            }
            Texture2D* albedo = white;
            if (!entity.albedoPath.empty()) {
                if (entity.albedoTexturePath != entity.albedoPath) {
                    entity.albedoTexturePath = entity.albedoPath;
                    entity.albedoTexture = LoadTexture(entity.albedoPath, 1024);
                }
                if (entity.albedoTexture)
                    albedo = entity.albedoTexture;
            }
            const D3D12_GPU_DESCRIPTOR_HANDLE handle =
                albedo ? albedo->gpuHandle : whiteHandle;
            // Static props use the dedicated prop pipeline. The terrain
            // pipeline is a landscape shader and made every prop pay for
            // triplanar rock, grass carpet detail and a volumetric
            // cloud-shadow march.
            //
            // A model without texture coordinates is drawn with a triplanar
            // projection, which is what keeps it from being sampled from a
            // single texel.
            const float triplanar = entity.mesh->hasUv ? 0.0f : 1.0f;
            cmd->SetPipelineState(psoProp.Get());
            applyObjectMatrix(entity.world, entity.tint,
                              {1.0f, 0.65f, triplanar, 1.0f}, {0, 0, 0, 0});
            cmd->SetGraphicsRootDescriptorTable(1, handle);
            cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
            cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
            cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->IASetVertexBuffers(0, 1, &entity.mesh->vertexView);
            cmd->IASetIndexBuffer(&entity.mesh->indexView);
            cmd->DrawIndexedInstanced(entity.mesh->indexCount, 1, 0, 0, 0);
            ++renderStats.drawCalls;
            renderStats.triangles += entity.mesh->indexCount / 3;
            renderStats.modelTriangles += entity.mesh->indexCount / 3;
        }
    }

    // ------------------------------------------------------------------
    //  Procedural city buildings: frustum culling + distance-based LOD.
    // ------------------------------------------------------------------
    // Real bay / floor spacing for the shader's parallax rooms. Side walls
    // (normal ~X) use the Z-axis bay width, front/back walls use the X-axis
    // bay width, so the procedural mullions line up with the glazing.
    auto buildingFrameParams = [](const ag3d::Building& building,
                                  XMFLOAT4& out) {
        float bayX = 3.2f;
        float bayZ = 3.2f;
        float floorHeight = 4.0f;
        float bestHeight = -1.0f;
        const auto& tiers = building.Tiers();
        for (const ag3d::Tier& tier : tiers) {
            const float total = tier.TotalHeight();
            if (total > bestHeight) {
                bestHeight = total;
                if (tier.IsCurved()) {
                    const float w = tier.x1 - tier.x0;
                    const float d = tier.z1 - tier.z0;
                    float perimeter = 2.0f * (w + d);
                    if (tier.shape == ag3d::TierShape::Cylinder) {
                        perimeter = 3.14159265f * std::min(w, d);
                    } else if (tier.shape == ag3d::TierShape::Oval) {
                        const float a = 0.5f * w;
                        const float b = 0.5f * d;
                        perimeter = 3.14159265f *
                                    (3.0f * (a + b) -
                                     std::sqrt((3.0f * a + b) *
                                               (a + 3.0f * b)));
                    }
                    const float segments = static_cast<float>(
                        std::max(1, tier.radialSegments));
                    bayX = bayZ = perimeter / segments;
                } else {
                    if (tier.bays[0] > 0)
                        bayX = (tier.x1 - tier.x0) /
                               static_cast<float>(tier.bays[0]);
                    if (tier.bays[1] > 0)
                        bayZ = (tier.z1 - tier.z0) /
                               static_cast<float>(tier.bays[1]);
                }
            }
        }
        bool upperFloor = false;
        for (const ag3d::Tier& tier : tiers) {
            if (!tier.isGround && tier.floors > 0) {
                floorHeight = tier.floorHeight;
                upperFloor = true;
                break;
            }
        }
        if (!upperFloor && !tiers.empty())
            floorHeight = tiers.front().floorHeight;
        bayX = std::clamp(bayX, 1.5f, 12.0f);
        bayZ = std::clamp(bayZ, 1.5f, 12.0f);
        floorHeight = std::clamp(floorHeight, 2.4f, 8.0f);
        out = {bayX, floorHeight, bayZ, 0.0f};
    };

    std::vector<VisibleBuilding>& visibleBuildings = visibleBuildingsScratch;
    visibleBuildings.clear();

    if (showBuildings && psoBuilding && buildingGenerator.BuildingCount() > 0) {
        cmd->SetPipelineState(psoBuilding.Get());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for (std::size_t i = 0; i < buildingGenerator.BuildingCount() &&
                               i < buildingMeshes.size();
             ++i) {
            const ag3d::Building& building = buildingGenerator.Get(
                static_cast<uint32_t>(i));
            float worldMin[3];
            float worldMax[3];
            building.WorldBounds(worldMin, worldMax);
            const XMFLOAT3 center = {(worldMin[0] + worldMax[0]) * 0.5f,
                                     (worldMin[1] + worldMax[1]) * 0.5f,
                                     (worldMin[2] + worldMax[2]) * 0.5f};
            const float dx = worldMax[0] - worldMin[0];
            const float dy = worldMax[1] - worldMin[1];
            const float dz = worldMax[2] - worldMin[2];
            const float radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
            bool visible = true;
            for (const auto& plane : cameraFrustum) {
                const float distance =
                    plane.normal.x * center.x + plane.normal.y * center.y +
                    plane.normal.z * center.z + plane.distance;
                if (distance < -radius) {
                    visible = false;
                    break;
                }
            }
            if (!visible) {
                ++renderStats.culledEntities;
                continue;
            }

            const float cameraPos[3] = {cameraPosition.x, cameraPosition.y,
                                        cameraPosition.z};
            const ag3d::LODLevel lod = buildingGenerator.SelectLOD(
                static_cast<uint32_t>(i), cameraPos, buildingLod0Distance,
                buildingLod1Distance);
            BuildingGpuEntry& entry = buildingMeshes[i];
            const int lodIndex = static_cast<int>(lod);
            // Budget LOD uploads per frame: CreateCommittedResource inside the
            // render loop stalls the GPU; one upload per frame keeps 30+ FPS.
            if (!entry.lod[lodIndex] && buildingLodUploadsThisFrame < 2) {
                UploadBuildingLod(static_cast<uint32_t>(i), lod);
                ++buildingLodUploadsThisFrame;
            }
            std::shared_ptr<GpuMesh> mesh = entry.lod[lodIndex];
            if (!mesh || mesh->indexCount == 0) {
                // Fall back to any already-uploaded LOD this frame.
                for (int fallback = lodIndex + 1; fallback < 3; ++fallback) {
                    if (entry.lod[fallback] && entry.lod[fallback]->indexCount > 0) {
                        mesh = entry.lod[fallback];
                        break;
                    }
                }
            }
            if (!mesh || mesh->indexCount == 0)
                continue;

            const ag3d::BuildingParams& params = building.Params();
            const XMFLOAT3 position = {params.position[0], params.position[1],
                                       params.position[2]};
            const XMFLOAT3 rotation = {
                0.0f, params.yawRadians * 57.2957795f, 0.0f};
            const XMFLOAT3 scale = {1.0f, 1.0f, 1.0f};
            XMFLOAT4 frameParams;
            buildingFrameParams(building, frameParams);
            applyObject(position, rotation, scale, {1.0f, 1.0f, 1.0f, 1.0f},
                        {1.0f, 0.8f, 0.0f, 1.0f},
                        {static_cast<float>(params.seed),
                         std::min(1.0f, params.litFraction +
                                            environmentNightFactor * 0.55f),
                         0.0f, 0.0f},
                        frameParams);
            cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
            cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
            cmd->SetGraphicsRootDescriptorTable(4, whiteHandle);
            cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
            cmd->IASetVertexBuffers(0, 1, &mesh->vertexView);
            cmd->IASetIndexBuffer(&mesh->indexView);
            cmd->DrawIndexedInstanced(mesh->indexCount, 1, 0, 0, 0);
            ++renderStats.drawCalls;
            renderStats.triangles += mesh->indexCount / 3;
            renderStats.modelTriangles += mesh->indexCount / 3;
            visibleBuildings.push_back(
                {static_cast<std::uint32_t>(i), lodIndex});
        }

        // Ground-floor shop glazing: blended, depth-tested, no depth writes.
        // The opaque interiors were already drawn, so tiles, pillars, counters
        // and signs read through the tinted 0.35-alpha glass.
        if (psoBuildingGlass) {
            cmd->SetPipelineState(psoBuildingGlass.Get());
            for (const VisibleBuilding& visibleBuilding : visibleBuildings) {
                BuildingGpuEntry& entry =
                    buildingMeshes[visibleBuilding.index];
                const std::shared_ptr<GpuMesh>& glass =
                    entry.lodGlass[visibleBuilding.lod];
                if (!glass || glass->indexCount == 0)
                    continue;
                const ag3d::Building& building = buildingGenerator.Get(
                    visibleBuilding.index);
                const ag3d::BuildingParams& params = building.Params();
                const XMFLOAT3 position = {params.position[0],
                                           params.position[1],
                                           params.position[2]};
                const XMFLOAT3 rotation = {
                    0.0f, params.yawRadians * 57.2957795f, 0.0f};
                const XMFLOAT3 scale = {1.0f, 1.0f, 1.0f};
                XMFLOAT4 frameParams;
                buildingFrameParams(building, frameParams);
                // Mark this draw as the split shopfront-glass mesh so the
                // shader uses the open storefront response and 0.35 alpha.
                frameParams.w = 1.0f;
                applyObject(position, rotation, scale,
                            {1.0f, 1.0f, 1.0f, 1.0f},
                            {1.0f, 0.8f, 0.0f, 1.0f},
                            {static_cast<float>(params.seed),
                             std::min(1.0f, params.litFraction +
                                                environmentNightFactor * 0.55f),
                             0.0f, 0.0f},
                            frameParams);
                cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
                cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
                cmd->SetGraphicsRootDescriptorTable(4, whiteHandle);
                cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);
                cmd->IASetVertexBuffers(0, 1, &glass->vertexView);
                cmd->IASetIndexBuffer(&glass->indexView);
                cmd->DrawIndexedInstanced(glass->indexCount, 1, 0, 0, 0);
                ++renderStats.drawCalls;
                renderStats.triangles += glass->indexCount / 3;
                renderStats.modelTriangles += glass->indexCount / 3;
            }
        }
    }
    EndRenderTimestamp(cmd, 6);
    cpuMark(renderStats.cpuOpaqueMs);

    // Capture the opaque scene before water so refraction can show the same
    // landscape and props that the camera is already seeing.
    //
    // With the post-processing chain the scene lives in the linear HDR
    // target, so that is what gets copied. The copy only works when both
    // textures have the same format, so the water scene colour follows the
    // format of whichever target the scene was rendered into.
    const bool useWaterSceneColor = water.exists && water.mesh.indexCount > 0 &&
                                    renderTarget && waterSceneColorTexture &&
                                    hdrSceneTarget &&
                                    !std::getenv("AG3D_NO_WATER_COPY");
    if (useWaterSceneColor) {
        ID3D12Resource* copySourceResource = sceneColorTexture.Get();
        cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        D3D12_RESOURCE_BARRIER barriers[3] = {};
        barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[0].Transition.pResource = copySourceResource;
        barriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[1].Transition.pResource = waterSceneColorTexture.Get();
        barriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[1].Transition.StateBefore = waterSceneColorState;
        barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        barriers[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[2].Transition.pResource = depthBuffer.Get();
        barriers[2].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[2].Transition.StateBefore = depthResourceState;
        barriers[2].Transition.StateAfter =
            D3D12_RESOURCE_STATE_DEPTH_READ |
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cmd->ResourceBarrier(3, barriers);
        depthResourceState = barriers[2].Transition.StateAfter;
        // Copy only the viewport rectangle instead of the whole backbuffer:
        // the previous full CopyResource moved ~8 MB per frame at 1080p even
        // though only the viewport is ever sampled.
        D3D12_TEXTURE_COPY_LOCATION copyDestination = {};
        copyDestination.pResource = waterSceneColorTexture.Get();
        copyDestination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        copyDestination.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION copySource = {};
        copySource.pResource = copySourceResource;
        copySource.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        copySource.SubresourceIndex = 0;
        D3D12_BOX copyBox = {};
        copyBox.left = static_cast<UINT>(scissor.left);
        copyBox.top = static_cast<UINT>(scissor.top);
        copyBox.right = static_cast<UINT>(scissor.right);
        copyBox.bottom = static_cast<UINT>(scissor.bottom);
        copyBox.back = 1;
        cmd->CopyTextureRegion(&copyDestination,
                               static_cast<UINT>(scissor.left),
                               static_cast<UINT>(scissor.top), 0,
                               &copySource, &copyBox);

        barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cmd->ResourceBarrier(2, barriers);
        waterSceneColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        if (hdrSceneTarget)
            sceneColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        cmd->OMSetRenderTargets(1, &sceneRtv, FALSE, &dsvReadOnlyHandle);
        cmd->RSSetViewports(1, &d3dViewport);
        cmd->RSSetScissorRects(1, &scissor);
    }
    EndRenderTimestamp(cmd, 7);

    // 5. Interactive near-field water fades into the analytical far ocean.
    if (water.exists && water.mesh.indexCount > 0) {
        cmd->SetPipelineState(psoWater.Get());
        applyObject({cameraPosition.x, 0.0f, cameraPosition.z}, {0, 0, 0},
                    {1, 1, 1}, water.color,
                    {water.waveScale, water.waveSpeed, water.waveHeight,
                     water.opacity},
                    {terrainSize, water.level, 0.75f, 0.0f},
                    {0.0f, 0.0f, terrainDepth, 0.0f});
        cmd->SetGraphicsRootConstantBufferView(5, waterInteractionAddress[frameIndex]);
        cmd->SetGraphicsRootDescriptorTable(1, cloudNoiseSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(3, waterSimulationSrv[waterSimulationReadIndex]);
        cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
        cmd->SetGraphicsRootDescriptorTable(6, paintHandle);
        cmd->SetGraphicsRootDescriptorTable(
            7, useWaterSceneColor ? waterSceneColorSrvGpu : whiteHandle);
        cmd->SetGraphicsRootDescriptorTable(
            8, useWaterSceneColor ? depthSrvGpu : whiteHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetVertexBuffers(0, 1, &water.mesh.vertexView);
        cmd->IASetIndexBuffer(&water.mesh.indexView);
        cmd->DrawIndexedInstanced(water.mesh.indexCount, 1, 0, 0, 0);
    }
    EndRenderTimestamp(cmd, 8);

    if (sandParticleVertexMapped[frameIndex]) {
        sandParticleDrawVertices.clear();
        for (const MaterialParticle& particle : materialParticles) {
            const XMFLOAT4 color = particle.type == ContainedType::Water
                ? XMFLOAT4{0.12f, 0.62f, 0.88f, 1.0f}
                : XMFLOAT4{0.66f, 0.40f, 0.17f, 1.0f};
            AppendParticleOctahedron(sandParticleDrawVertices,
                                     particle.position, particle.size, color);
        }
        for (const SandParticle& particle : sandSprayParticles) {
            if (particle.dust)
                continue;
            AppendParticleOctahedron(
                sandParticleDrawVertices, particle.position, particle.size,
                {0.66f, 0.40f, 0.17f, 1.0f});
        }
        const UINT opaqueVertexCount =
            static_cast<UINT>(sandParticleDrawVertices.size());

        sandDustDrawParticles.clear();
        for (const SandParticle& particle : sandSprayParticles) {
            if (particle.dust)
                sandDustDrawParticles.push_back(&particle);
        }
        std::sort(sandDustDrawParticles.begin(), sandDustDrawParticles.end(),
                  [&](const SandParticle* a, const SandParticle* b) {
                      const float ax = a->position.x - cameraPosition.x;
                      const float ay = a->position.y - cameraPosition.y;
                      const float az = a->position.z - cameraPosition.z;
                      const float bx = b->position.x - cameraPosition.x;
                      const float by = b->position.y - cameraPosition.y;
                      const float bz = b->position.z - cameraPosition.z;
                      return ax * ax + ay * ay + az * az >
                             bx * bx + by * by + bz * bz;
                  });
        for (const SandParticle* particle : sandDustDrawParticles) {
            const float fade = 1.0f -
                std::clamp(particle->age / particle->lifetime, 0.0f, 1.0f);
            AppendDustBillboard(
                sandParticleDrawVertices, particle->position, particle->size,
                cameraPosition, {0.72f, 0.51f, 0.27f, 0.28f * fade});
        }

        if (!sandParticleDrawVertices.empty() && frameIndex < kFrameCount &&
            sandParticleVertexMapped[frameIndex]) {
            const size_t drawCount = std::min<size_t>(
                sandParticleDrawVertices.size(), kMaxSandParticleVertices);
            const UINT vertexCount = static_cast<UINT>(drawCount);
            std::memcpy(sandParticleVertexMapped[frameIndex],
                        sandParticleDrawVertices.data(),
                        drawCount * sizeof(MeshVertex));
            cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
            cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->IASetVertexBuffers(0, 1,
                                    &sandParticleVertexView[frameIndex]);
            cmd->IASetIndexBuffer(nullptr);
            if (opaqueVertexCount > 0) {
                applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                            {1.0f, 1.0f, 0.0f, 0.0f}, {0, 0, 0, 0},
                            {0.0f, 0.0f, 1.0f, 0.0f});
                cmd->SetPipelineState(psoLit.Get());
                cmd->DrawInstanced(opaqueVertexCount, 1, 0, 0);
            }
            if (vertexCount > opaqueVertexCount) {
                applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                            {1.0f, 1.0f, 0.0f, 0.0f}, {0, 0, 0, 0},
                            {1.0f, 0.0f, 1.0f, 0.0f});
                cmd->SetPipelineState(psoParticle.Get());
                cmd->DrawInstanced(vertexCount - opaqueVertexCount, 1,
                                   opaqueVertexCount, 0);
            }
        }
    }
    EndRenderTimestamp(cmd, 9);

    // 6. Volumetric clouds can appear in front of terrain and water.
    //
    // The raymarch runs at half resolution into its own colour and depth
    // targets, and a resolve pass blends the result into the scene. The
    // resolve hides the cloud behind the terrain by comparing the cloud
    // depth with the depth of the scene.
    cpuMark(renderStats.cpuWaterMs);
    if (psoCloud && psoCloudComposite && cloudBufferReady && hdrSceneTarget) {
        // The cloud targets are read by the resolve, so they have to be in
        // the shader resource state. The transition is only emitted when the
        // state really changes: a transition that starts and ends in the
        // same state is rejected by the runtime when it is expressed with
        // D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES.
        D3D12_RESOURCE_BARRIER cloudBarriers[2] = {};
        cloudBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cloudBarriers[0].Transition.pResource = cloudColorTexture.Get();
        cloudBarriers[0].Transition.Subresource =
            D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cloudBarriers[0].Transition.StateBefore = cloudColorState;
        cloudBarriers[0].Transition.StateAfter =
            D3D12_RESOURCE_STATE_RENDER_TARGET;
        cloudBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cloudBarriers[1].Transition.pResource = cloudDepthTexture.Get();
        cloudBarriers[1].Transition.Subresource =
            D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cloudBarriers[1].Transition.StateBefore = cloudDepthState;
        cloudBarriers[1].Transition.StateAfter =
            D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (cloudColorState != D3D12_RESOURCE_STATE_RENDER_TARGET)
            cmd->ResourceBarrier(1, &cloudBarriers[0]);
        if (cloudDepthState != D3D12_RESOURCE_STATE_RENDER_TARGET)
            cmd->ResourceBarrier(1, &cloudBarriers[1]);
        cloudColorState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        cloudDepthState = D3D12_RESOURCE_STATE_RENDER_TARGET;

        // The colour buffer is cleared to transparent black and the depth
        // buffer to the far plane, so a pixel without a cloud compares
        // against the far plane and never hides the scene.
        const float clearZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const float clearOne[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        cmd->ClearRenderTargetView(cloudColorRtvCpu, clearZero, 0, nullptr);
        cmd->ClearRenderTargetView(cloudDepthRtvCpu, clearOne, 0, nullptr);

        // The cloud pass renders into the viewport rectangle scaled to half
        // resolution, so the resolve can use the same screen space
        // coordinate for the cloud and for the scene.
        D3D12_VIEWPORT cloudViewport = d3dViewport;
        cloudViewport.TopLeftX = d3dViewport.TopLeftX * 0.5f;
        cloudViewport.TopLeftY = d3dViewport.TopLeftY * 0.5f;
        cloudViewport.Width = d3dViewport.Width * 0.5f;
        cloudViewport.Height = d3dViewport.Height * 0.5f;
        D3D12_RECT cloudScissor = {};
        cloudScissor.left = scissor.left / 2;
        cloudScissor.top = scissor.top / 2;
        cloudScissor.right = scissor.right / 2;
        cloudScissor.bottom = scissor.bottom / 2;

        D3D12_CPU_DESCRIPTOR_HANDLE cloudRtvHandles[2] = {
            cloudColorRtvCpu, cloudDepthRtvCpu};
        cmd->OMSetRenderTargets(2, cloudRtvHandles, FALSE, nullptr);
        cmd->RSSetViewports(1, &cloudViewport);
        cmd->RSSetScissorRects(1, &cloudScissor);
        cmd->SetPipelineState(psoCloud.Get());
        cmd->SetGraphicsRootDescriptorTable(1, cloudNoiseSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(3, shadowHandle);
        cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetVertexBuffers(0, 0, nullptr);
        cmd->DrawInstanced(3, 1, 0, 0);
        ++renderStats.drawCalls;

        // Hand the cloud buffer to the resolve.
        cloudBarriers[0].Transition.StateBefore = cloudColorState;
        cloudBarriers[0].Transition.StateAfter =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cloudBarriers[1].Transition.StateBefore = cloudDepthState;
        cloudBarriers[1].Transition.StateAfter =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cmd->ResourceBarrier(2, cloudBarriers);
        cloudColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cloudDepthState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        // The resolve reads the depth of the scene to hide the cloud behind
        // the terrain, so the depth buffer has to be readable as a texture.
        // The depth view has to be the read-only one: the resource is in the
        // read state and a writable view would contradict it.
        const D3D12_RESOURCE_STATES readableDepth =
            D3D12_RESOURCE_STATE_DEPTH_READ |
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        if (depthResourceState != readableDepth) {
            D3D12_RESOURCE_BARRIER depthBarrier = {};
            depthBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            depthBarrier.Transition.pResource = depthBuffer.Get();
            depthBarrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            depthBarrier.Transition.StateBefore = depthResourceState;
            depthBarrier.Transition.StateAfter = readableDepth;
            cmd->ResourceBarrier(1, &depthBarrier);
            depthResourceState = readableDepth;
        }

        // The resolve needs the viewport rectangle and the size of the
        // scene target. They travel in the post-processing constant block.
        float cloudPostData[32] = {};
        cloudPostData[8] = static_cast<float>(scissor.left);
        cloudPostData[9] = static_cast<float>(scissor.top);
        cloudPostData[10] = static_cast<float>(scissor.right - scissor.left);
        cloudPostData[11] = static_cast<float>(scissor.bottom - scissor.top);
        cloudPostData[16] = static_cast<float>(width);
        cloudPostData[17] = static_cast<float>(height);
        cloudPostData[20] = static_cast<float>(cloudWidth);
        cloudPostData[21] = static_cast<float>(cloudHeight);
        cmd->SetGraphicsRoot32BitConstants(2, 32, cloudPostData, 0);

        cmd->OMSetRenderTargets(1, &sceneRtv, FALSE, &dsvReadOnlyHandle);
        cmd->RSSetViewports(1, &d3dViewport);
        cmd->RSSetScissorRects(1, &scissor);
        cmd->SetPipelineState(psoCloudComposite.Get());
        cmd->SetGraphicsRootDescriptorTable(1, cloudColorSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(3, cloudDepthSrvGpu);
        cmd->SetGraphicsRootDescriptorTable(4, depthSrvGpu);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->IASetVertexBuffers(0, 0, nullptr);
        cmd->DrawInstanced(3, 1, 0, 0);
        ++renderStats.drawCalls;

        // The depth texture is not read again this frame, so the descriptor
        // is released before the depth buffer goes back to the write state.
        cmd->SetGraphicsRootDescriptorTable(4, whiteHandle);
    }
    EndRenderTimestamp(cmd, 10);
    cpuMark(renderStats.cpuCloudMs);

    // ------------------------------------------------------------------
    // 7. Post-processing.
    //
    // The scene target is linear HDR, so this is where the image finally
    // becomes display referred:
    //
    //   bright pass -> downsample chain -> upsample chain -> composite
    //   composite   -> filmic curve, vignette, grain -> LDR target
    //   LDR target  -> edge filter -> backbuffer
    //
    // Every bloom level holds the 3D viewport rectangle of the scene, so
    // the composite looks the bloom up with the same screen-space mapping
    // it uses for the scene itself.
    // ------------------------------------------------------------------
    if (hdrSceneTarget && psoComposite) {
        // The scene colour is sampled by the bright pass and the composite.
        D3D12_RESOURCE_BARRIER sceneBarrier = {};
        sceneBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        sceneBarrier.Transition.pResource = sceneColorTexture.Get();
        sceneBarrier.Transition.Subresource =
            D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        sceneBarrier.Transition.StateBefore = sceneColorState;
        sceneBarrier.Transition.StateAfter =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cmd->ResourceBarrier(1, &sceneBarrier);
        sceneColorState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        // Transition the depth buffer to SRV for SSAO/DoF in the composite.
        if (depthBuffer) {
            D3D12_RESOURCE_BARRIER depthBarrier = {};
            depthBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            depthBarrier.Transition.pResource = depthBuffer.Get();
            depthBarrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            depthBarrier.Transition.StateBefore =
                D3D12_RESOURCE_STATE_DEPTH_WRITE;
            depthBarrier.Transition.StateAfter =
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            cmd->ResourceBarrier(1, &depthBarrier);
        }

        struct PostTarget {
            UINT width;
            UINT height;
        };
        const PostTarget bloomTargets[kPostBloomLevels] = {
            {std::max(width / 2, 1u), std::max(height / 2, 1u)},
            {std::max(width / 4, 1u), std::max(height / 4, 1u)},
            {std::max(width / 8, 1u), std::max(height / 8, 1u)},
            {std::max(width / 16, 1u), std::max(height / 16, 1u)},
        };

        // The post-processing parameters travel as root constants.
        float postData[32] = {};
        postData[0] = postBloomThreshold;  // postA.x
        postData[1] = 0.55f;               // postA.y (soft knee)
        postData[4] = postBloomEnabled ? postBloomStrength : 0.0f;  // postB.x
        postData[5] = postVignette;                            // postB.y
        postData[6] = postGrain;                               // postB.z
        postData[7] = postFxaaEnabled ? 1.0f : 0.0f;          // postB.w
        postData[8] = static_cast<float>(scissor.left);       // postC.x
        postData[9] = static_cast<float>(scissor.top);        // postC.y
        postData[10] = static_cast<float>(scissor.right - scissor.left);
        postData[11] = static_cast<float>(scissor.bottom - scissor.top);
        // The editor background: the same dark slate the backbuffer is
        // cleared with, so the 3D viewport blends into the panels.
        postData[12] = 20.0f / 255.0f;
        postData[13] = 20.0f / 255.0f;
        postData[14] = 24.0f / 255.0f;
        postData[16] = static_cast<float>(width);   // postE.x
        postData[17] = static_cast<float>(height);  // postE.y

        // Runs one full-screen pass. The destination is given as a
        // descriptor plus its size; the sources are the three descriptor
        // tables the post shaders read from (t0, t1, t2).
        const auto runPostPass = [&](ID3D12PipelineState* pso,
                                      D3D12_CPU_DESCRIPTOR_HANDLE destinationRtv,
                                      UINT destinationWidth,
                                      UINT destinationHeight,
                                      D3D12_GPU_DESCRIPTOR_HANDLE source0,
                                      UINT sourceWidth, UINT sourceHeight,
                                      D3D12_GPU_DESCRIPTOR_HANDLE source1,
                                      D3D12_GPU_DESCRIPTOR_HANDLE source2) {
            // The viewport covers the whole destination.
            D3D12_VIEWPORT targetViewport = {};
            targetViewport.Width = static_cast<float>(destinationWidth);
            targetViewport.Height = static_cast<float>(destinationHeight);
            targetViewport.MinDepth = 0.0f;
            targetViewport.MaxDepth = 1.0f;
            D3D12_RECT targetScissor = {0, 0, static_cast<LONG>(destinationWidth),
                                        static_cast<LONG>(destinationHeight)};
            cmd->RSSetViewports(1, &targetViewport);
            cmd->RSSetScissorRects(1, &targetScissor);
            // The post passes never touch the depth buffer.
            cmd->OMSetRenderTargets(1, &destinationRtv, FALSE, nullptr);

            // Texel size of the source texture drives the filter kernels.
            postData[2] = 1.0f / static_cast<float>(std::max(sourceWidth, 1u));
            postData[3] = 1.0f / static_cast<float>(std::max(sourceHeight, 1u));
            cmd->SetGraphicsRoot32BitConstants(2, 32, postData, 0);
            cmd->SetGraphicsRootDescriptorTable(1, source0);
            cmd->SetGraphicsRootDescriptorTable(3, source1);
            cmd->SetGraphicsRootDescriptorTable(4, source2);
            cmd->SetPipelineState(pso);
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->IASetVertexBuffers(0, 0, nullptr);
            cmd->DrawInstanced(3, 1, 0, 0);
            ++renderStats.drawCalls;
        };

        // Moves a bloom level between the render target and the shader
        // resource state. The levels are written and read in turn, so the
        // transitions have to be interleaved with the passes.
        //
        // The levels start out in the render target state, which is how
        // they were created.
        D3D12_RESOURCE_STATES bloomState[kPostBloomLevels] = {
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_RENDER_TARGET,
        };
        const auto setBloomState = [&](UINT level, D3D12_RESOURCE_STATES state) {
            if (bloomState[level] == state)
                return;
            D3D12_RESOURCE_BARRIER barrier = {};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = bloomTexture[level].Get();
            barrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = bloomState[level];
            barrier.Transition.StateAfter = state;
            cmd->ResourceBarrier(1, &barrier);
            bloomState[level] = state;
        };

        // The bloom source of the composite. When the bloom is switched off
        // the pyramid is not built at all and the composite reads the 1x1
        // white texture instead; with a bloom strength of zero it adds
        // nothing.
        D3D12_GPU_DESCRIPTOR_HANDLE bloomSource = whiteHandle;

        if (postBloomEnabled) {
            // Bright pass: the scene becomes the first (half resolution)
            // bloom level.
            setBloomState(0, D3D12_RESOURCE_STATE_RENDER_TARGET);
            runPostPass(psoBright.Get(), bloomRtvCpu[0], bloomTargets[0].width,
                        bloomTargets[0].height, sceneColorSrvGpu, width, height,
                        whiteHandle, whiteHandle);

            // Downsample chain.
            for (UINT i = 1; i < kPostBloomLevels; ++i) {
                setBloomState(i - 1, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                setBloomState(i, D3D12_RESOURCE_STATE_RENDER_TARGET);
                runPostPass(psoDownsample.Get(), bloomRtvCpu[i], bloomTargets[i].width,
                            bloomTargets[i].height, bloomSrvGpu[i - 1],
                            bloomTargets[i - 1].width, bloomTargets[i - 1].height,
                            whiteHandle, whiteHandle);
            }

            // Upsample chain: each level is added onto the next larger one.
            for (UINT i = kPostBloomLevels - 1; i > 0; --i) {
                setBloomState(i, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                setBloomState(i - 1, D3D12_RESOURCE_STATE_RENDER_TARGET);
                runPostPass(psoUpsample.Get(), bloomRtvCpu[i - 1],
                            bloomTargets[i - 1].width, bloomTargets[i - 1].height,
                            bloomSrvGpu[i], bloomTargets[i].width,
                            bloomTargets[i].height, whiteHandle, whiteHandle);
            }

            setBloomState(0, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            bloomSource = bloomSrvGpu[0];
        }

        // Composite: scene + bloom -> filmic curve -> LDR target.
        {
            D3D12_RESOURCE_BARRIER ldrBarrier = {};
            ldrBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            ldrBarrier.Transition.pResource = ldrTexture.Get();
            ldrBarrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            ldrBarrier.Transition.StateBefore =
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ldrBarrier.Transition.StateAfter =
                D3D12_RESOURCE_STATE_RENDER_TARGET;
            cmd->ResourceBarrier(1, &ldrBarrier);
        }
        // PostProcess.hlsl declares DepthTexture at t3 (root parameter 6),
        // while runPostPass's third source table is t2 (root parameter 4).
        // Bind the real scene depth to t3 for the composite so SSAO/DoF/
        // god-rays/sun-occlusion read D32 depth instead of LDR colour.
        cmd->SetGraphicsRootDescriptorTable(6, depthSrvGpu);
        runPostPass(psoComposite.Get(), ldrRtvCpu, width, height,
                    sceneColorSrvGpu, width, height, bloomSource,
                    depthSrvGpu);

        // Edge filter: LDR -> backbuffer.
        {
            D3D12_RESOURCE_BARRIER ldrBarrier = {};
            ldrBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            ldrBarrier.Transition.pResource = ldrTexture.Get();
            ldrBarrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            ldrBarrier.Transition.StateBefore =
                D3D12_RESOURCE_STATE_RENDER_TARGET;
            ldrBarrier.Transition.StateAfter =
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            cmd->ResourceBarrier(1, &ldrBarrier);
        }
        runPostPass(psoFxaa.Get(), rtv, width, height, whiteHandle, width,
                    height, whiteHandle, ldrSrvGpu);
        // Restore the descriptor tables the rest of the frame expects.
        cmd->SetGraphicsRootDescriptorTable(4, heightHandle);
        cmd->SetGraphicsRootDescriptorTable(6, cloudNoiseSrvGpu);

        // Transition depth back to write state for the next frame.
        if (depthBuffer) {
            D3D12_RESOURCE_BARRIER depthBack = {};
            depthBack.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            depthBack.Transition.pResource = depthBuffer.Get();
            depthBack.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            depthBack.Transition.StateBefore =
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            depthBack.Transition.StateAfter =
                D3D12_RESOURCE_STATE_DEPTH_WRITE;
            cmd->ResourceBarrier(1, &depthBack);
        }
    }

    // 7. Overlay lines: selection, emitters, brush.
    std::vector<LineVertex>& lines = overlayLines;
    overlayLines.clear();

    for (const Entity& entity : entities) {
        if (entity.kind != "Audio" || !entity.visible)
            continue;
        const XMFLOAT4 color = {0.30f, 0.85f, 0.95f, 0.9f};
        PushCircleLines(lines, {entity.position.x, entity.position.y + 0.05f,
                                entity.position.z},
                        entity.audioRadius, color);
        lines.push_back({{entity.position.x, entity.position.y + 0.05f, entity.position.z},
                         color});
        lines.push_back({{entity.position.x, entity.position.y + 1.8f, entity.position.z},
                         color});
    }

    if (selectionKind == 1 && selectedEntity >= 0 &&
        selectedEntity < static_cast<int>(entities.size())) {
        const Entity& entity = entities[static_cast<size_t>(selectedEntity)];
        if (entity.mesh) {
            XMFLOAT4X4 world;
            XMStoreFloat4x4(&world, MakeWorldMatrix(entity.position, entity.rotation,
                                                    entity.scale));
            PushBoxLines(lines, world, entity.mesh->boundsMin, entity.mesh->boundsMax,
                         {1.0f, 0.62f, 0.20f, 1.0f});
        }
    }

    if (sculptMode && brushHitValid && terrain.exists) {
        PushCircleLines(lines, {brushHit.x, brushHit.y + 0.12f, brushHit.z},
                        brushRadius, {1.0f, 0.72f, 0.25f, 1.0f});
        lines.push_back({{brushHit.x, brushHit.y, brushHit.z},
                         {1.0f, 0.72f, 0.25f, 1.0f}});
        lines.push_back({{brushHit.x, brushHit.y + 3.0f, brushHit.z},
                         {1.0f, 0.72f, 0.25f, 0.5f}});
    }

    if (foliageBrushEnabled && foliageBrushHitValid) {
        const XMFLOAT4 color = foliageEraseMode
            ? XMFLOAT4{1.0f, 0.35f, 0.28f, 1.0f}
            : XMFLOAT4{0.42f, 0.95f, 0.36f, 1.0f};
        PushCircleLines(lines,
                        {foliageBrushHit.x, foliageBrushHit.y + 0.15f,
                         foliageBrushHit.z},
                        foliageBrushRadius, color);
    }

    if (!cityBoundary.empty()) {
        const XMFLOAT4 boundaryColor = cityBoundaryClosed
            ? XMFLOAT4{0.20f, 0.82f, 1.0f, 1.0f}
            : XMFLOAT4{1.0f, 0.72f, 0.20f, 1.0f};
        const std::size_t edgeCount = cityBoundary.size() -
            (cityBoundaryClosed ? 0u : 1u);
        for (std::size_t i = 0; i < edgeCount; ++i) {
            const auto& a = cityBoundary[i];
            const auto& b = cityBoundary[(i + 1) % cityBoundary.size()];
            lines.push_back({{a.x, SampleTerrainHeight(a.x, a.z) + 0.28f,
                             a.z}, boundaryColor});
            lines.push_back({{b.x, SampleTerrainHeight(b.x, b.z) + 0.28f,
                             b.z}, boundaryColor});
        }
        const std::size_t nodeStride = std::max<std::size_t>(
            1, (cityBoundary.size() + kMaxCityBoundaryNodes - 1) /
                   kMaxCityBoundaryNodes);
        std::vector<std::size_t>& visibleNodes = overlayVisibleNodes;
        overlayVisibleNodes.clear();
        for (std::size_t i = 0; i < cityBoundary.size(); i += nodeStride)
            visibleNodes.push_back(i);
        if (visibleNodes.back() != cityBoundary.size() - 1)
            visibleNodes.push_back(cityBoundary.size() - 1);
        if (cityBoundaryDraggedNode >= 0 &&
            std::find(visibleNodes.begin(), visibleNodes.end(),
                      static_cast<std::size_t>(cityBoundaryDraggedNode)) ==
                visibleNodes.end())
            visibleNodes.push_back(
                static_cast<std::size_t>(cityBoundaryDraggedNode));
        for (const std::size_t i : visibleNodes) {
            const auto& node = cityBoundary[i];
            const float y = SampleTerrainHeight(node.x, node.z) + 0.34f;
            const XMFLOAT4 nodeColor =
                static_cast<int>(i) == cityBoundaryDraggedNode
                    ? XMFLOAT4{1.0f, 0.88f, 0.18f, 1.0f}
                    : boundaryColor;
            PushCircleLines(lines, {node.x, y, node.z}, 0.9f, nodeColor, 16);
            lines.push_back({{node.x, y, node.z}, nodeColor});
            lines.push_back({{node.x, y + 1.8f, node.z}, nodeColor});
        }
    }

    if (!roadDraft.empty()) {
        const XMFLOAT4 draftColor{1.0f, 0.48f, 0.12f, 1.0f};
        for (std::size_t i = 0; i < roadDraft.size(); ++i) {
            const auto& point = roadDraft[i];
            const float y = SampleTerrainHeight(point.x, point.z) + 0.38f;
            PushCircleLines(lines, {point.x, y, point.z}, 0.7f,
                            draftColor, 16);
            if (i > 0) {
                const auto& previous = roadDraft[i - 1];
                lines.push_back({
                    {previous.x,
                     SampleTerrainHeight(previous.x, previous.z) + 0.38f,
                     previous.z},
                    draftColor});
                lines.push_back({{point.x, y, point.z}, draftColor});
            }
        }
    }

    if (water.exists && water.paintMode && waterBrushHitValid) {
        const XMFLOAT4 color = {0.35f, 0.95f, 0.55f, 1.0f};
        PushCircleLines(lines,
                        {waterBrushHit.x, water.level + 0.08f, waterBrushHit.z},
                        water.paintRadius, color);
        lines.push_back({{waterBrushHit.x, water.level + 0.08f, waterBrushHit.z}, color});
        lines.push_back({{waterBrushHit.x, water.level + 2.5f, waterBrushHit.z}, color});
    }

    if (terrain.exists && terrain.paintMode && terrainBrushHitValid) {
        const XMFLOAT4 color = {0.95f, 0.75f, 0.25f, 1.0f};
        PushCircleLines(lines,
                        {terrainBrushHit.x, terrainBrushHit.y + 0.08f, terrainBrushHit.z},
                        terrain.paintRadius, color);
        lines.push_back({{terrainBrushHit.x, terrainBrushHit.y + 0.08f, terrainBrushHit.z}, color});
        lines.push_back({{terrainBrushHit.x, terrainBrushHit.y + 2.5f, terrainBrushHit.z}, color});
    }

    if (selectionKind == 3 && water.exists) {
        const XMFLOAT4 color = {0.35f, 0.85f, 1.0f, 0.9f};
        const float halfX = water.sizeX * 0.5f, halfZ = water.sizeZ * 0.5f;
        const float y = water.level + 0.06f;
        lines.push_back({{-halfX, y, -halfZ}, color});
        lines.push_back({{halfX, y, -halfZ}, color});
        lines.push_back({{halfX, y, -halfZ}, color});
        lines.push_back({{halfX, y, halfZ}, color});
        lines.push_back({{halfX, y, halfZ}, color});
        lines.push_back({{-halfX, y, halfZ}, color});
        lines.push_back({{-halfX, y, halfZ}, color});
        lines.push_back({{-halfX, y, -halfZ}, color});
    }

    if (showWorldPartitionGrid) {
        constexpr float worldHalfX = 2500.0f;
        constexpr float worldHalfZ = 3000.0f;
        constexpr float cellSize = 128.0f;
        constexpr float gridOriginX = -2560.0f;
        constexpr float gridOriginZ = -3008.0f;
        const XMFLOAT4 color = {0.25f, 0.72f, 1.0f, 0.48f};
        for (int i = 0; i <= 40; ++i) {
            const float edge = gridOriginX + static_cast<float>(i) * cellSize;
            const float clampedEdge = std::clamp(edge, -worldHalfX, worldHalfX);
            const float gridY = terrainAmplitude + 0.5f;
            lines.push_back({{clampedEdge, gridY, -worldHalfZ}, color});
            lines.push_back({{clampedEdge, gridY, worldHalfZ}, color});
        }
        for (int i = 0; i <= 47; ++i) {
            const float edge = gridOriginZ + static_cast<float>(i) * cellSize;
            const float clampedEdge = std::clamp(edge, -worldHalfZ, worldHalfZ);
            const float gridY = terrainAmplitude + 0.5f;
            lines.push_back({{-worldHalfX, gridY, clampedEdge}, color});
            lines.push_back({{worldHalfX, gridY, clampedEdge}, color});
        }
    }

    if (!lines.empty()) {
        // The overlay is drawn on top of the finished image, so it writes
        // display-referred pixels.
        cmd->SetPipelineState(psoLineDisplay.Get());
        applyObject({0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1},
                    {0, 0, 0, 0}, {0, 0, 0, 0});
        cmd->SetGraphicsRootDescriptorTable(1, whiteHandle);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
        UploadLines(cmd, lines);
        ++renderStats.drawCalls;
    }

    // Restore state for the ImGui pass.
    D3D12_VIEWPORT fullViewport = {};
    fullViewport.Width = static_cast<float>(width);
    fullViewport.Height = static_cast<float>(height);
    fullViewport.MinDepth = 0.0f;
    fullViewport.MaxDepth = 1.0f;
    D3D12_RECT fullScissor = {0, 0, static_cast<LONG>(width),
                              static_cast<LONG>(height)};
    cmd->RSSetViewports(1, &fullViewport);
    cmd->RSSetScissorRects(1, &fullScissor);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    // The next frame writes the depth buffer again, so it has to go back to
    // the depth write state. The cloud resolve may have left it readable.
    if (depthResourceState != D3D12_RESOURCE_STATE_DEPTH_WRITE) {
        D3D12_RESOURCE_BARRIER depthBarrier = {};
        depthBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        depthBarrier.Transition.pResource = depthBuffer.Get();
        depthBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        depthBarrier.Transition.StateBefore = depthResourceState;
        depthBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        cmd->ResourceBarrier(1, &depthBarrier);
        depthResourceState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    }
    EndRenderTimestamp(cmd, 11);
    // Sample BEFORE resolving: the resolve overwrites the slot that the
    // readback belongs to, so reading afterwards would always pick up the
    // command that was just recorded but has not run on the GPU yet.
    SampleRenderTimestamps();
    ResolveRenderTimestamps(cmd);
    cpuMark(renderStats.cpuTotalMs);
}
// ============================================================================
// Public EditorApp API
// ============================================================================
EditorApp::EditorApp() noexcept = default;
EditorApp::~EditorApp() noexcept = default;

bool EditorApp::Initialize(const GpuServices& gpu, HWND hwnd, uint32_t width,
                           uint32_t height) {
    m_impl = std::make_unique<Impl>();
    if (!m_impl->Initialize(gpu, hwnd, width, height)) {
        m_lastError = m_impl->error;
        // Run the full teardown so persistently-mapped upload/readback buffers
        // are unmapped before their ComPtrs die (destroyed-while-mapped UB).
        m_impl->Shutdown();
        m_impl.reset();
        m_initialized = false;
        return false;
    }
    m_initialized = true;
    return true;
}

void EditorApp::Shutdown() {
    if (m_impl) {
        m_impl->Shutdown();
        m_impl.reset();
    }
    m_initialized = false;
}

void EditorApp::Resize(uint32_t width, uint32_t height) {
    if (m_impl)
        m_impl->Resize(width, height);
}

void EditorApp::Draw(float deltaSeconds) {
    if (m_impl)
        m_impl->Draw(deltaSeconds);
}

void EditorApp::Render3D(ID3D12GraphicsCommandList* commandList,
                         ID3D12Resource* renderTarget,
                         D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t frameIndex) {
    if (m_impl)
        m_impl->Render3D(commandList, renderTarget, rtv, frameIndex);
}

} // namespace ag3d::editor

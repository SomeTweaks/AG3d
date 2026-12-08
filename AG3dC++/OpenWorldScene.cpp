#include "OpenWorldScene.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {

Vec3 Normalize(Vec3 value)
{
    const float length = value.length();
    return length > 1.0e-6f ? value * (1.0f / length) : Vec3(0.0f, 0.0f, 1.0f);
}

float TerrainHeight(float x, float z)
{
    return 16.0f * std::sin(x * 0.0035f) * std::cos(z * 0.003f) +
           5.0f * std::sin((x + z) * 0.009f) +
           3.0f * std::cos(z * 0.006f - x * 0.004f);
}

Vec3 TerrainNormal(float x, float z)
{
    const float ridge = z * 0.006f - x * 0.004f;
    const float dx = 0.056f * std::cos(x * 0.0035f) * std::cos(z * 0.003f) +
                     0.045f * std::cos((x + z) * 0.009f) +
                     0.012f * std::sin(ridge);
    const float dz = -0.048f * std::sin(x * 0.0035f) * std::sin(z * 0.003f) +
                     0.045f * std::cos((x + z) * 0.009f) -
                     0.018f * std::sin(ridge);
    return Normalize(Vec3(-dx, 1.0f, -dz));
}

}

void EditorCamera::Update(HWND window, float deltaSeconds, bool enabled)
{
    if (!window || !enabled) {
        wasLookEnabled = false;
        return;
    }

    deltaSeconds = std::clamp(deltaSeconds, 0.0f, 0.1f);
    RECT clientRect{};
    if (!GetClientRect(window, &clientRect)) {
        return;
    }
    POINT center{
        (clientRect.right - clientRect.left) / 2,
        (clientRect.bottom - clientRect.top) / 2
    };
    POINT cursor{};
    if (!GetCursorPos(&cursor) || !ScreenToClient(window, &cursor)) {
        return;
    }

    if (!wasLookEnabled) {
        wasLookEnabled = true;
        POINT screenCenter = center;
        if (ClientToScreen(window, &screenCenter)) {
            SetCursorPos(screenCenter.x, screenCenter.y);
        }
    } else {
        yaw += static_cast<float>(cursor.x - center.x) * lookSensitivity;
        pitch -= static_cast<float>(cursor.y - center.y) * lookSensitivity;
        pitch = std::clamp(pitch, -1.5f, 1.5f);
        POINT screenCenter = center;
        if (ClientToScreen(window, &screenCenter)) {
            SetCursorPos(screenCenter.x, screenCenter.y);
        }
    }

    const float cosPitch = std::cos(pitch);
    const Vec3 forward{
        std::sin(yaw) * cosPitch,
        std::sin(pitch),
        std::cos(yaw) * cosPitch
    };
    const Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
    Vec3 movement{};
    if (GetAsyncKeyState('W') & 0x8000) movement = movement + forward;
    if (GetAsyncKeyState('S') & 0x8000) movement = movement - forward;
    if (GetAsyncKeyState('D') & 0x8000) movement = movement + right;
    if (GetAsyncKeyState('A') & 0x8000) movement = movement - right;
    if (GetAsyncKeyState('E') & 0x8000) movement.y += 1.0f;
    if (GetAsyncKeyState('Q') & 0x8000) movement.y -= 1.0f;

    if (movement.length() > 1.0e-6f) {
        const float speedMultiplier = (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 3.0f : 1.0f;
        position = position + Normalize(movement) * (moveSpeed * speedMultiplier * deltaSeconds);
    }
}

Mat4 EditorCamera::GetViewMatrix() const
{
    const float cosPitch = std::cos(pitch);
    const Vec3 forward{
        std::sin(yaw) * cosPitch,
        std::sin(pitch),
        std::cos(yaw) * cosPitch
    };
    return Mat4::LookAtLH(position, position + forward, Vec3(0.0f, 1.0f, 0.0f));
}

SubMesh BuildProceduralOpenWorldTerrain(uint32_t gridCells, float cellSize)
{
    if (gridCells == 0 || gridCells > 1024 || !std::isfinite(cellSize) || cellSize <= 0.0f) {
        throw std::invalid_argument("Open-world terrain grid settings are invalid");
    }

    SubMesh terrain;
    terrain.name = "Procedural Landscape";
    terrain.material.baseColorFactor = Vec4{0.22f, 0.34f, 0.18f, 1.0f};
    terrain.material.metallicFactor = 0.0f;
    terrain.material.roughnessFactor = 0.95f;

    const uint32_t side = gridCells + 1;
    const float halfExtent = static_cast<float>(gridCells) * cellSize * 0.5f;
    terrain.cpuVertices.reserve(static_cast<size_t>(side) * side);
    terrain.cpuIndices.reserve(static_cast<size_t>(gridCells) * gridCells * 6);

    for (uint32_t z = 0; z < side; ++z) {
        for (uint32_t x = 0; x < side; ++x) {
            const float worldX = static_cast<float>(x) * cellSize - halfExtent;
            const float worldZ = static_cast<float>(z) * cellSize - halfExtent;
            VertexLayout vertex{};
            vertex.position = Vec3(worldX, TerrainHeight(worldX, worldZ), worldZ);
            vertex.texCoord = Vec2{static_cast<float>(x) / 8.0f, static_cast<float>(z) / 8.0f};
            vertex.color.w = 0.0f;
            vertex.normal = TerrainNormal(worldX, worldZ);
            const Vec3 tangent = Normalize(Vec3(1.0f, 0.0f,
                0.056f * std::cos(worldX * 0.0035f) * std::cos(worldZ * 0.003f)));
            vertex.tangent = tangent;
            terrain.cpuVertices.push_back(vertex);
        }
    }

    for (uint32_t z = 0; z < gridCells; ++z) {
        for (uint32_t x = 0; x < gridCells; ++x) {
            const uint32_t a = z * side + x;
            const uint32_t b = a + 1;
            const uint32_t c = a + side;
            const uint32_t d = c + 1;
            terrain.cpuIndices.insert(terrain.cpuIndices.end(), {a, c, b, b, c, d});
        }
    }

    terrain.vertexCount = static_cast<uint32_t>(terrain.cpuVertices.size());
    terrain.indexCount = static_cast<uint32_t>(terrain.cpuIndices.size());
    return terrain;
}

float SampleProceduralOpenWorldTerrainHeight(float x, float z)
{
    return TerrainHeight(x, z);
}

bool RecalculateProceduralOpenWorldTerrainNormals(SubMesh& terrain)
{
    const uint32_t side = static_cast<uint32_t>(
        std::sqrt(static_cast<double>(terrain.cpuVertices.size())));
    if (side < 2 || static_cast<size_t>(side) * side != terrain.cpuVertices.size()) {
        return false;
    }

    for (uint32_t z = 0; z < side; ++z) {
        for (uint32_t x = 0; x < side; ++x) {
            const uint32_t left = z * side + (x > 0 ? x - 1 : x);
            const uint32_t right = z * side + std::min(x + 1, side - 1);
            const uint32_t back = (z > 0 ? z - 1 : z) * side + x;
            const uint32_t front = std::min(z + 1, side - 1) * side + x;
            const Vec3 dx = terrain.cpuVertices[right].position -
                            terrain.cpuVertices[left].position;
            const Vec3 dz = terrain.cpuVertices[front].position -
                            terrain.cpuVertices[back].position;
            terrain.cpuVertices[z * side + x].normal = dz.cross(dx).normalize();
        }
    }
    terrain.vertexCount = static_cast<uint32_t>(terrain.cpuVertices.size());
    terrain.indexCount = static_cast<uint32_t>(terrain.cpuIndices.size());
    return true;
}

bool SculptProceduralOpenWorldTerrain(SubMesh& terrain, float centerX,
                                      float centerZ, float radius,
                                      float strength, bool lowerTerrain)
{
    const uint32_t side = static_cast<uint32_t>(
        std::sqrt(static_cast<double>(terrain.cpuVertices.size())));
    if (side < 2 || static_cast<size_t>(side) * side != terrain.cpuVertices.size() ||
        !std::isfinite(centerX) || !std::isfinite(centerZ) ||
        !std::isfinite(radius) || radius <= 0.0f ||
        !std::isfinite(strength) || strength <= 0.0f) {
        return false;
    }

    float spacing = std::numeric_limits<float>::max();
    for (uint32_t x = 1; x < side; ++x) {
        const float delta = terrain.cpuVertices[x].position.x -
                            terrain.cpuVertices[x - 1].position.x;
        if (std::isfinite(delta) && std::abs(delta) > 1.0e-5f) {
            spacing = std::min(spacing, std::abs(delta));
        }
    }
    if (!std::isfinite(spacing) || spacing == std::numeric_limits<float>::max()) {
        return false;
    }

    const float direction = lowerTerrain ? -1.0f : 1.0f;
    bool changed = false;
    for (VertexLayout& vertex : terrain.cpuVertices) {
        const float dx = vertex.position.x - centerX;
        const float dz = vertex.position.z - centerZ;
        const float distance = std::sqrt(dx * dx + dz * dz);
        if (distance >= radius) {
            continue;
        }
        const float t = std::clamp(1.0f - distance / radius, 0.0f, 1.0f);
        const float falloff = t * t * (3.0f - 2.0f * t);
        vertex.position.y += direction * strength * falloff;
        changed = true;
    }

    if (!changed) {
        return false;
    }

    return RecalculateProceduralOpenWorldTerrainNormals(terrain);
}

bool PaintProceduralOpenWorldTerrain(SubMesh& terrain, float centerX,
                                     float centerZ, float radius,
                                     Vec4 color, float opacity)
{
    const uint32_t side = static_cast<uint32_t>(
        std::sqrt(static_cast<double>(terrain.cpuVertices.size())));
    if (side < 2 || static_cast<size_t>(side) * side != terrain.cpuVertices.size() ||
        !std::isfinite(centerX) || !std::isfinite(centerZ) ||
        !std::isfinite(radius) || radius <= 0.0f ||
        !std::isfinite(color.x) || !std::isfinite(color.y) ||
        !std::isfinite(color.z) || !std::isfinite(color.w) ||
        !std::isfinite(opacity) || opacity <= 0.0f || opacity > 1.0f) {
        return false;
    }

    bool changed = false;
    for (VertexLayout& vertex : terrain.cpuVertices) {
        const float dx = vertex.position.x - centerX;
        const float dz = vertex.position.z - centerZ;
        const float distance = std::sqrt(dx * dx + dz * dz);
        if (distance >= radius) {
            continue;
        }
        const float t = std::clamp(1.0f - distance / radius, 0.0f, 1.0f);
        const float weight = opacity * t * t * (3.0f - 2.0f * t);
        vertex.color.x += (color.x - vertex.color.x) * weight;
        vertex.color.y += (color.y - vertex.color.y) * weight;
        vertex.color.z += (color.z - vertex.color.z) * weight;
        changed = true;
    }
    return changed;
}

bool PaintProceduralOpenWorldTerrainTexture(SubMesh& terrain, float centerX,
                                            float centerZ, float radius,
                                            float opacity)
{
    const uint32_t side = static_cast<uint32_t>(
        std::sqrt(static_cast<double>(terrain.cpuVertices.size())));
    if (side < 2 || static_cast<size_t>(side) * side != terrain.cpuVertices.size() ||
        !std::isfinite(centerX) || !std::isfinite(centerZ) ||
        !std::isfinite(radius) || radius <= 0.0f ||
        !std::isfinite(opacity) || opacity <= 0.0f) {
        return false;
    }

    opacity = std::clamp(opacity, 0.0f, 1.0f);
    bool changed = false;
    for (VertexLayout& vertex : terrain.cpuVertices) {
        const float dx = vertex.position.x - centerX;
        const float dz = vertex.position.z - centerZ;
        const float distance = std::sqrt(dx * dx + dz * dz);
        if (distance >= radius) {
            continue;
        }
        const float t = std::clamp(1.0f - distance / radius, 0.0f, 1.0f);
        const float falloff = t * t * (3.0f - 2.0f * t);
        const float blend = opacity * falloff;
        vertex.color.w += (1.0f - vertex.color.w) * blend;
        changed = changed || blend > 0.0f;
    }
    return changed;
}

bool FillProceduralOpenWorldTerrainTexture(SubMesh& terrain, float weight)
{
    if (terrain.cpuVertices.empty() || !std::isfinite(weight)) {
        return false;
    }
    weight = std::clamp(weight, 0.0f, 1.0f);
    for (VertexLayout& vertex : terrain.cpuVertices) {
        vertex.color.w = weight;
    }
    return true;
}

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace ag3d::world::terrain {

struct LandscapeVector3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct LandscapePlane {
    LandscapeVector3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;

    [[nodiscard]] float SignedDistance(const LandscapeVector3& point) const noexcept {
        return normal.x * point.x + normal.y * point.y +
               normal.z * point.z + distance;
    }
};

struct LandscapePartitionCell {
    std::uint32_t x = 0;
    std::uint32_t z = 0;
    LandscapeVector3 minimum{};
    LandscapeVector3 maximum{};
    float distance = 0.0f;
    std::uint8_t lod = 0;
    bool loaded = false;
    bool visible = false;
};

struct LandscapeVertex {
    LandscapeVector3 position{};
    LandscapeVector3 normal{0.0f, 1.0f, 0.0f};
    float u = 0.0f;
    float v = 0.0f;
};

struct LandscapeLodMesh {
    std::vector<LandscapeVertex> vertices;
    std::vector<std::uint32_t> indices;
};

class LandscapeWorldPartition final {
public:
    static constexpr float WorldSizeX = 5000.0f;
    static constexpr float WorldSizeZ = 6000.0f;
    static constexpr float NominalCellSize = 128.0f;
    static constexpr std::uint32_t GridDimensionX = 40;
    static constexpr std::uint32_t GridDimensionZ = 47;
    static constexpr std::uint32_t GridDimension = GridDimensionX;
    static constexpr std::uint32_t SamplesPerCell = 129;

    LandscapeWorldPartition();

    void Update(const LandscapeVector3& cameraPosition,
                const std::array<LandscapePlane, 6>& frustum,
                float streamRadius);

    [[nodiscard]] const std::vector<LandscapePartitionCell>& Cells() const noexcept {
        return m_cells;
    }

    [[nodiscard]] static std::uint8_t LodForDistance(float distance) noexcept;
    [[nodiscard]] static LandscapeLodMesh BuildCellLodMesh(
        const LandscapePartitionCell& cell,
        std::uint8_t lod,
        const std::vector<float>& heights,
        float skirtDepth = 32.0f);

private:
    [[nodiscard]] static bool IntersectsFrustum(
        const LandscapePartitionCell& cell,
        const std::array<LandscapePlane, 6>& frustum) noexcept;

    std::vector<LandscapePartitionCell> m_cells;
};

} // namespace ag3d::world::terrain

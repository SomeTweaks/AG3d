#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

// Forward declaration to avoid dependency on PCG module
namespace ag3d::pcg {
struct CityRoadGrid;
}

namespace ag3d::world::foliage {

struct FoliageBounds {
    float minimumX = 0.0f;
    float minimumZ = 0.0f;
    float maximumX = 0.0f;
    float maximumZ = 0.0f;
};

struct FoliageExclusionSegment {
    float startX = 0.0f;
    float startZ = 0.0f;
    float endX = 0.0f;
    float endZ = 0.0f;
    float radius = 0.0f;
};

struct FoliageVertex {
    float position[3]{};
    float normal[3]{0.0f, 1.0f, 0.0f};
    float uv[2]{};
    float color[4]{};
};

struct FoliageMeshData {
    std::vector<FoliageVertex> vertices;
    std::vector<std::uint32_t> indices;
};

enum class FoliagePaintType : std::uint8_t {
    Grass,
    Bush,
    Tree
};

enum class TreeSpecies : std::uint8_t {
    Oak,
    Pine,
    Palm,
    Broadleaf,
    Cypress,
    Willow,
    Acacia,
    Birch,
    LiveOak
};

struct WindSwayParams {
    float frequency = 0.5f;
    float amplitude = 0.1f;
    float phase = 0.0f;
    float speed = 1.0f;
};

enum class BiomeType : std::uint8_t {
    TemperateForest,
    BorealForest,
    TropicalRainforest,
    Savanna,
    Desert,
    Grassland,
    Mediterranean,
    Urban
};

struct BiomeParameters {
    BiomeType biome = BiomeType::TemperateForest;
    float treeDensity = 1.0f;
    float grassDensity = 1.0f;
    float bushDensity = 1.0f;
    float windStrength = 1.0f;
};

struct PaintedFoliage {
    float x = 0.0f;
    float z = 0.0f;
    float heightScale = 1.0f;
    FoliagePaintType type = FoliagePaintType::Grass;
    TreeSpecies species = TreeSpecies::Oak;
    WindSwayParams windSway{};
};

class ProceduralFoliageSystem final {
public:
    static constexpr std::uint32_t LeafTwigAtlasSize = 512;
    static constexpr std::uint32_t GrassBladeMaskAtlasSize = 512;

    using HeightSampler = std::function<float(float, float)>;
    using GrassWeightSampler = std::function<float(float, float)>;

    [[nodiscard]] static std::vector<std::uint8_t> GenerateLeafTwigAtlas(
        std::uint32_t seed = 0x4c454146u);
    [[nodiscard]] static std::vector<std::uint8_t> GenerateGrassBladeMaskAtlas(
        std::uint32_t seed = 0x47524153u);

    void Paint(float centerX, float centerZ, float radius,
               float density, float heightScale, std::uint32_t seed,
               FoliagePaintType type = FoliagePaintType::Grass,
               TreeSpecies species = TreeSpecies::Oak);
    void Erase(float centerX, float centerZ, float radius);
    bool SetRoadExclusions(
        std::vector<FoliageExclusionSegment> exclusions);
    [[nodiscard]] bool IsRoadExcluded(float x, float z) const noexcept;

    // Converts a CityRoadGrid (from PCG) into foliage exclusion segments.
    // Roads + sidewalks become exclusion zones so foliage never spawns on pavement.
    // sidewalkExtra extends the exclusion past the road edge (meters).
    bool SetRoadExclusionsFromCityGrid(
        const ag3d::pcg::CityRoadGrid& grid,
        float sidewalkExtra = 0.5f);

    [[nodiscard]] bool HasPaintedInBounds(const FoliageBounds& bounds) const;
    [[nodiscard]] FoliageMeshData BuildGrassPatch(
        const FoliageBounds& bounds,
        const HeightSampler& sampleHeight,
        std::uint32_t seed,
        std::uint32_t automaticClumpCount = 192,
        float automaticCenterX = 0.0f,
        float automaticCenterZ = 0.0f,
        float automaticRadius = 0.0f,
        const GrassWeightSampler& sampleGrassWeight = {},
        const BiomeParameters& biome = {}) const;
    [[nodiscard]] FoliageMeshData BuildPaintedTreePatch(
        const FoliageBounds& bounds,
        const HeightSampler& sampleHeight,
        std::uint32_t seed,
        std::uint8_t lod,
        float cameraX = 0.0f,
        float cameraZ = 0.0f,
        bool perTreeLod = false,
        const BiomeParameters& biome = {}) const;

    [[nodiscard]] const std::vector<PaintedFoliage>& PaintedInstances() const noexcept {
        return m_painted;
    }

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }

private:
    std::vector<PaintedFoliage> m_painted;
    std::unordered_map<std::uint64_t, std::vector<PaintedFoliage>> m_paintedTiles;
    std::vector<FoliageExclusionSegment> m_roadExclusions;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>>
        m_roadExclusionTiles;
    std::uint64_t m_revision = 0;
};

} // namespace ag3d::world::foliage

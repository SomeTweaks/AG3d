#include "src/World/Foliage/ProceduralFoliageSystem.h"
#include "src/World/Foliage/ProceduralTreeGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

namespace {

void RequireAt(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "Foliage test failed at line %d\n", line);
        std::abort();
    }
}

#define Require(condition) RequireAt((condition), __LINE__)

}

int main() {
    using namespace ag3d::world::foliage;

    ProceduralFoliageSystem foliage;
    foliage.Paint(0.0f, 0.0f, 8.0f, 1.5f, 0.8f, 91u);
    foliage.Paint(-130.0f, 0.0f, 5.0f, 1.5f, 0.8f, 92u);
    Require(!foliage.PaintedInstances().empty());
    Require(foliage.HasPaintedInBounds({-10.0f, -10.0f, 10.0f, 10.0f}));
    Require(foliage.HasPaintedInBounds({-140.0f, -10.0f, -120.0f, 10.0f}));
    const auto revision = foliage.Revision();

    // Default biome (TemperateForest) for backward compatibility
    const BiomeParameters defaultBiome{};
    const auto grass = foliage.BuildGrassPatch(
        {-12.0f, -12.0f, 12.0f, 12.0f},
        [](float, float) { return 1.0f; }, 13u, 32u, 0.0f, 0.0f, 0.0f, nullptr, defaultBiome);
    Require(!grass.vertices.empty());
    Require(!grass.indices.empty());
    for (const std::uint32_t index : grass.indices)
        Require(index < grass.vertices.size());
    ProceduralFoliageSystem tuftSystem;
    const auto singleTuft = tuftSystem.BuildGrassPatch(
        {-12.0f, -12.0f, 12.0f, 12.0f},
        [](float, float) { return 0.0f; }, 13u, 1u, 0.0f, 0.0f, 0.0f, nullptr, defaultBiome);
    Require(singleTuft.vertices.size() == 24u * 6u);
    Require(singleTuft.indices.size() == 24u * 12u);
    float tuftMaximumHeight = 0.0f;
    float tuftMinimumX = singleTuft.vertices.front().position[0];
    float tuftMaximumX = tuftMinimumX;
    float tuftMinimumZ = singleTuft.vertices.front().position[2];
    float tuftMaximumZ = tuftMinimumZ;
    for (const FoliageVertex& vertex : singleTuft.vertices) {
        tuftMaximumHeight = std::max(tuftMaximumHeight, vertex.position[1]);
        tuftMinimumX = std::min(tuftMinimumX, vertex.position[0]);
        tuftMaximumX = std::max(tuftMaximumX, vertex.position[0]);
        tuftMinimumZ = std::min(tuftMinimumZ, vertex.position[2]);
        tuftMaximumZ = std::max(tuftMaximumZ, vertex.position[2]);
    }
    Require(tuftMaximumHeight >= 0.15f && tuftMaximumHeight <= 0.45f);
    Require(tuftMaximumX - tuftMinimumX >= 0.6f);
    Require(tuftMaximumZ - tuftMinimumZ >= 0.6f);

    ProceduralFoliageSystem maskedFoliage;
    const auto maskedGrass = maskedFoliage.BuildGrassPatch(
        {-12.0f, -12.0f, 12.0f, 12.0f},
        [](float, float) { return 1.0f; }, 13u, 32u,
        0.0f, 0.0f, 0.0f,
        [](float, float) { return 0.3f; }, defaultBiome);
    Require(maskedGrass.vertices.empty());
    maskedFoliage.Paint(0.0f, 0.0f, 3.0f, 1.0f, 0.8f, 14u);
    const auto maskedPaintedGrass = maskedFoliage.BuildGrassPatch(
        {-4.0f, -4.0f, 4.0f, 4.0f},
        [](float, float) { return 1.0f; }, 15u, 0u,
        0.0f, 0.0f, 0.0f,
        [](float, float) { return 0.0f; }, defaultBiome);
    Require(maskedPaintedGrass.vertices.empty());

    const auto foliageAtlas = ProceduralFoliageSystem::GenerateLeafTwigAtlas();
    Require(foliageAtlas.size() ==
            ProceduralFoliageSystem::LeafTwigAtlasSize *
                ProceduralFoliageSystem::LeafTwigAtlasSize * 4u);
    std::size_t transparentAtlasPixels = 0;
    std::size_t opaqueAtlasPixels = 0;
    for (std::size_t pixel = 3; pixel < foliageAtlas.size(); pixel += 4) {
        transparentAtlasPixels += foliageAtlas[pixel] == 0;
        opaqueAtlasPixels += foliageAtlas[pixel] == 255;
    }
    Require(transparentAtlasPixels > 0 && opaqueAtlasPixels > 10000);

    const auto grassMaskAtlas =
        ProceduralFoliageSystem::GenerateGrassBladeMaskAtlas();
    Require(grassMaskAtlas.size() ==
            ProceduralFoliageSystem::GrassBladeMaskAtlasSize *
                ProceduralFoliageSystem::GrassBladeMaskAtlasSize * 4u);
    std::size_t transparentGrassPixels = 0;
    std::size_t opaqueGrassPixels = 0;
    for (std::size_t pixel = 3; pixel < grassMaskAtlas.size(); pixel += 4) {
        transparentGrassPixels += grassMaskAtlas[pixel] == 0;
        opaqueGrassPixels += grassMaskAtlas[pixel] == 255;
    }
    Require(transparentGrassPixels > 10000 && opaqueGrassPixels > 10000);

    ProceduralFoliageSystem distantPaint;
    distantPaint.Paint(10.0f, 0.0f, 0.1f, 8.0f, 0.8f, 31u);
    const auto distantPaintMesh = distantPaint.BuildGrassPatch(
        {9.0f, -1.0f, 11.0f, 1.0f},
        [](float, float) { return 1.0f; }, 32u, 0u,
        0.0f, 0.0f, 1.0f, nullptr, defaultBiome);
    Require(distantPaintMesh.vertices.empty());

    ProceduralFoliageSystem paintTypes;
    paintTypes.Paint(0.0f, 0.0f, 4.0f, 1.5f, 0.8f, 27u,
                     FoliagePaintType::Bush);
    paintTypes.Paint(8.0f, 0.0f, 4.0f, 1.5f, 0.9f, 28u,
                     FoliagePaintType::Tree, TreeSpecies::Palm);
    const auto paintedBush = paintTypes.BuildGrassPatch(
        {-8.0f, -8.0f, 16.0f, 8.0f},
        [](float, float) { return 1.0f; }, 13u, 0u, 0.0f, 0.0f, 0.0f, nullptr, defaultBiome);
    const auto paintedTrees = paintTypes.BuildPaintedTreePatch(
        {-8.0f, -8.0f, 16.0f, 8.0f},
        [](float, float) { return 1.0f; }, 13u, 1u, 0.0f, 0.0f, false, defaultBiome);
    Require(!paintedBush.vertices.empty() && !paintedBush.indices.empty());
    Require(!paintedTrees.vertices.empty() && !paintedTrees.indices.empty());
    for (const std::uint32_t index : paintedTrees.indices)
        Require(index < paintedTrees.vertices.size());
    const auto revisionBeforeRoadClearance = paintTypes.Revision();
    Require(paintTypes.SetRoadExclusions({{-10.0f, 0.0f, 10.0f, 0.0f, 5.0f}}));
    Require(paintTypes.Revision() > revisionBeforeRoadClearance);
    Require(paintTypes.IsRoadExcluded(0.0f, 4.0f));
    Require(!paintTypes.IsRoadExcluded(0.0f, 5.1f));
    const auto clearedBush = paintTypes.BuildGrassPatch(
        {-8.0f, -8.0f, 16.0f, 8.0f},
        [](float, float) { return 1.0f; }, 13u, 0u, 0.0f, 0.0f, 0.0f, nullptr, defaultBiome);
    Require(clearedBush.vertices.empty());
    const auto clearedTrees = paintTypes.BuildPaintedTreePatch(
        {-8.0f, -8.0f, 16.0f, 8.0f},
        [](float, float) { return 1.0f; }, 13u, 1u, 0.0f, 0.0f, false, defaultBiome);
    Require(clearedTrees.vertices.empty());

    foliage.Erase(0.0f, 0.0f, 200.0f);
    Require(foliage.PaintedInstances().empty());
    Require(foliage.Revision() > revision);

    const auto oakNear = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 0);
    const auto oakFar = ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 42u, 3);
    Require(!oakNear.vertices.empty() && !oakNear.indices.empty());
    Require(oakFar.vertices.size() < oakNear.vertices.size());
    std::size_t canopyVertices = 0;
    for (const FoliageVertex& vertex : oakNear.vertices) {
        if (vertex.color[3] > 0.5f)
            ++canopyVertices;
    }
    Require(canopyVertices > 1000);
    float treeBaseHeight = 0.0f;
    for (const FoliageVertex& vertex : oakNear.vertices)
        treeBaseHeight = std::min(treeBaseHeight, vertex.position[1]);
    Require(treeBaseHeight <= -0.79f);
    float farExtentX = 0.0f;
    float farExtentZ = 0.0f;
    for (const FoliageVertex& vertex : oakFar.vertices) {
        farExtentX = std::max(farExtentX, std::abs(vertex.position[0]));
        farExtentZ = std::max(farExtentZ, std::abs(vertex.position[2]));
    }
    Require(farExtentX > 1.5f && farExtentZ > 1.5f);
    for (const std::uint32_t index : oakNear.indices)
        Require(index < oakNear.vertices.size());
    std::size_t farCanopyVertices = 0;
    for (const FoliageVertex& vertex : oakFar.vertices)
        farCanopyVertices += vertex.color[3] > 0.5f;
    Require(farCanopyVertices == 8);

    // Test all 9 species (including LiveOak)
    std::array<FoliageMeshData, 9> variants;
    for (std::uint32_t species = 0; species < variants.size(); ++species)
        variants[species] = ProceduralTreeGenerator::Generate(
            static_cast<TreeSpecies>(species), 42u, 0);
    const auto oakLeaf = std::find_if(
        variants[static_cast<std::size_t>(TreeSpecies::Oak)].vertices.begin(),
        variants[static_cast<std::size_t>(TreeSpecies::Oak)].vertices.end(),
        [](const FoliageVertex& vertex) { return vertex.color[3] > 0.5f; });
    const auto pineLeaf = std::find_if(
        variants[static_cast<std::size_t>(TreeSpecies::Pine)].vertices.begin(),
        variants[static_cast<std::size_t>(TreeSpecies::Pine)].vertices.end(),
        [](const FoliageVertex& vertex) { return vertex.color[3] > 0.5f; });
    Require(oakLeaf != variants[0].vertices.end());
    Require(pineLeaf != variants[1].vertices.end());
    Require(oakLeaf->color[1] != pineLeaf->color[1]);
    
    // Test LiveOak has distinct shape (broader crown)
    const auto liveOak = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 0);
    float liveOakMaxX = 0.0f, liveOakMaxZ = 0.0f;
    for (const FoliageVertex& vertex : liveOak.vertices) {
        liveOakMaxX = std::max(liveOakMaxX, std::abs(vertex.position[0]));
        liveOakMaxZ = std::max(liveOakMaxZ, std::abs(vertex.position[2]));
    }
    Require(liveOakMaxX > 2.0f && liveOakMaxZ > 2.0f); // Broad spreading crown
    
    const auto oakDifferentSeed =
        ProceduralTreeGenerator::Generate(TreeSpecies::Oak, 43u, 0);
    bool seedChangesShape = oakDifferentSeed.vertices.size() != oakNear.vertices.size();
    for (std::size_t vertex = 0;
         !seedChangesShape && vertex < oakNear.vertices.size(); ++vertex) {
        const auto& original = oakNear.vertices[vertex];
        const auto& varied = oakDifferentSeed.vertices[vertex];
        seedChangesShape = original.position[0] != varied.position[0] ||
                           original.position[1] != varied.position[1] ||
                           original.position[2] != varied.position[2];
    }
    Require(seedChangesShape);
    for (std::size_t first = 0; first < variants.size(); ++first) {
        for (std::size_t second = first + 1; second < variants.size(); ++second) {
            bool identical = variants[first].vertices.size() ==
                                 variants[second].vertices.size() &&
                             variants[first].indices == variants[second].indices;
            if (identical) {
                for (std::size_t vertex = 0;
                     vertex < variants[first].vertices.size(); ++vertex) {
                    const auto& a = variants[first].vertices[vertex];
                    const auto& b = variants[second].vertices[vertex];
                    if (a.position[0] != b.position[0] ||
                        a.position[1] != b.position[1] ||
                        a.position[2] != b.position[2]) {
                        identical = false;
                        break;
                    }
                }
            }
            Require(!identical);
        }
    }

    // Test wind sway parameters
    const auto oakWind = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Oak, 42u);
    const auto palmWind = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Palm, 42u);
    const auto willowWind = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::Willow, 42u);
    const auto liveOakWind = ProceduralTreeGenerator::ComputeWindSwayParams(TreeSpecies::LiveOak, 42u);
    Require(oakWind.frequency > 0.0f && oakWind.amplitude > 0.0f);
    Require(palmWind.amplitude > oakWind.amplitude); // Palm sways more
    Require(willowWind.amplitude > oakWind.amplitude); // Willow sways more
    Require(liveOakWind.amplitude < oakWind.amplitude); // LiveOak is sturdier
    Require(oakWind.phase >= 0.0f && oakWind.phase <= 2.0f * 3.14159265f);

    // Test biome density multipliers
    const BiomeParameters desertBiome{BiomeType::Desert, 1.0f, 1.0f, 1.0f, 1.0f};
    const BiomeParameters grasslandBiome{BiomeType::Grassland, 1.0f, 1.0f, 1.0f, 1.0f};
    const BiomeParameters borealBiome{BiomeType::BorealForest, 1.0f, 1.0f, 1.0f, 1.0f};
    
    // Desert should have less grass
    ProceduralFoliageSystem desertFoliage;
    const auto desertGrass = desertFoliage.BuildGrassPatch(
        {-12.0f, -12.0f, 12.0f, 12.0f},
        [](float, float) { return 1.0f; }, 13u, 32u, 0.0f, 0.0f, 0.0f, nullptr, desertBiome);
    
    // Grassland should have more grass
    ProceduralFoliageSystem grasslandFoliage;
    const auto grasslandGrass = grasslandFoliage.BuildGrassPatch(
        {-12.0f, -12.0f, 12.0f, 12.0f},
        [](float, float) { return 1.0f; }, 13u, 32u, 0.0f, 0.0f, 0.0f, nullptr, grasslandBiome);
    
    // Boreal should have more trees
    ProceduralFoliageSystem borealFoliage;
    const auto borealTrees = borealFoliage.BuildPaintedTreePatch(
        {-8.0f, -8.0f, 16.0f, 8.0f},
        [](float, float) { return 1.0f; }, 13u, 1u, 0.0f, 0.0f, false, borealBiome);
    
    // Grassland should have fewer trees
    ProceduralFoliageSystem grasslandFoliage2;
    const auto grasslandTrees = grasslandFoliage2.BuildPaintedTreePatch(
        {-8.0f, -8.0f, 16.0f, 8.0f},
        [](float, float) { return 1.0f; }, 13u, 1u, 0.0f, 0.0f, false, grasslandBiome);
    
    // Note: These are painted trees, so biome density doesn't affect painted instances
    // but automatic clumps would be affected. Test automatic grass instead.
    Require(grasslandGrass.vertices.size() > desertGrass.vertices.size());

    // Test LOD progression for LiveOak
    const auto liveOakLod0 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 0);
    const auto liveOakLod1 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 1);
    const auto liveOakLod2 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 2);
    const auto liveOakLod3 = ProceduralTreeGenerator::Generate(TreeSpecies::LiveOak, 42u, 3);
    Require(liveOakLod1.vertices.size() < liveOakLod0.vertices.size());
    Require(liveOakLod2.vertices.size() < liveOakLod1.vertices.size());
    Require(liveOakLod3.vertices.size() < liveOakLod2.vertices.size());

    // Test that Paint generates wind sway params
    ProceduralFoliageSystem windTest;
    windTest.Paint(0.0f, 0.0f, 5.0f, 1.0f, 1.0f, 999u, FoliagePaintType::Tree, TreeSpecies::Oak);
    const auto instances = windTest.PaintedInstances();
    Require(!instances.empty());
    Require(instances[0].windSway.frequency > 0.0f);
    Require(instances[0].windSway.amplitude > 0.0f);
    Require(instances[0].windSway.phase >= 0.0f && instances[0].windSway.phase <= 2.0f * 3.14159265f);

    return 0;
}

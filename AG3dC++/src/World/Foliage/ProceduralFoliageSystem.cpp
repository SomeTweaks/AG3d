#include "ProceduralFoliageSystem.h"
#include "ProceduralTreeGenerator.h"
#include "PCG/CityRoadGridGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace ag3d::world::foliage {
namespace {

constexpr float Pi = 3.14159265358979323846f;
constexpr float PaintedTileSize = 128.0f;
constexpr std::size_t MaxPaintedGrass = 12000;
constexpr std::size_t MaxPaintedBushes = 4000;
constexpr std::size_t MaxPaintedTrees = 600;

int TileCoordinate(float position) noexcept {
    return static_cast<int>(std::floor(position / PaintedTileSize));
}

std::uint64_t TileKey(int x, int z) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) |
           static_cast<std::uint32_t>(z);
}

std::uint32_t Hash(std::uint32_t value) noexcept {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

// 2D spatial hash: mixes a world-space lattice cell with a seed so that a
// given lattice slot always produces the same random value, independently of
// the order in which the slots are visited.
std::uint32_t Hash2D(int x, int z, std::uint32_t seed) noexcept {
    std::uint32_t h = seed ^ 0x9e3779b9u;
    h ^= static_cast<std::uint32_t>(x) * 0x85ebca6bu;
    h = Hash(h);
    h ^= static_cast<std::uint32_t>(z) * 0xc2b2ae35u;
    return Hash(h);
}

float UnitFloat(std::uint32_t value) noexcept {
    return static_cast<float>(Hash(value) >> 8) * (1.0f / 16777216.0f);
}

void SetAtlasPixel(std::vector<std::uint8_t>& pixels, int x, int y,
                   int red, int green, int blue) {
    constexpr int size = static_cast<int>(
        ProceduralFoliageSystem::LeafTwigAtlasSize);
    if (x < 0 || y < 0 || x >= size || y >= size)
        return;
    const std::size_t offset =
        (static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x)) * 4;
    pixels[offset] = static_cast<std::uint8_t>(std::clamp(red, 0, 255));
    pixels[offset + 1] = static_cast<std::uint8_t>(std::clamp(green, 0, 255));
    pixels[offset + 2] = static_cast<std::uint8_t>(std::clamp(blue, 0, 255));
    pixels[offset + 3] = 255;
}

void RasterTwigStem(std::vector<std::uint8_t>& pixels, int tileX, int tileY,
                    float startX, float startY, float endX, float endY,
                    std::uint32_t seed) {
    const float dx = endX - startX;
    const float dy = endY - startY;
    const int steps = std::max(1, static_cast<int>(
        std::ceil(std::sqrt(dx * dx + dy * dy) * 2.0f)));
    const int red = 28 + static_cast<int>(UnitFloat(seed + 3u) * 18.0f);
    const int green = 66 + static_cast<int>(UnitFloat(seed + 7u) * 28.0f);
    const int blue = 20 + static_cast<int>(UnitFloat(seed + 11u) * 16.0f);
    for (int step = 0; step <= steps; ++step) {
        const float t = static_cast<float>(step) / static_cast<float>(steps);
        const int x = static_cast<int>(std::lround(startX + dx * t));
        const int y = static_cast<int>(std::lround(startY + dy * t));
        SetAtlasPixel(pixels, tileX + x, tileY + y, red, green, blue);
    }
}

void RasterTwigLeaf(std::vector<std::uint8_t>& pixels, int tileX, int tileY,
                    float baseX, float baseY, float tipX, float tipY,
                    float width, std::uint32_t seed) {
    const float dx = tipX - baseX;
    const float dy = tipY - baseY;
    const float length = std::sqrt(dx * dx + dy * dy);
    if (length < 1.0f)
        return;
    const float directionX = dx / length;
    const float directionY = dy / length;
    const float perpendicularX = -directionY;
    const float perpendicularY = directionX;
    std::array<std::array<float, 2>, 14> polygon{};
    for (int i = 0; i <= 6; ++i) {
        const float t = static_cast<float>(i) / 6.0f;
        const float serration = (i == 0 || i == 6) ? 0.0f
            : ((i & 1) == 0 ? 1.0f : 0.76f);
        const float halfWidth = std::sin(t * 3.14159265f) * width * serration;
        const float centerX = baseX + dx * t;
        const float centerY = baseY + dy * t;
        polygon[static_cast<std::size_t>(i)] = {
            centerX + perpendicularX * halfWidth,
            centerY + perpendicularY * halfWidth};
        polygon[static_cast<std::size_t>(13 - i)] = {
            centerX - perpendicularX * halfWidth,
            centerY - perpendicularY * halfWidth};
    }

    float minX = 64.0f, minY = 64.0f, maxX = 0.0f, maxY = 0.0f;
    for (const auto& point : polygon) {
        minX = std::min(minX, point[0]);
        minY = std::min(minY, point[1]);
        maxX = std::max(maxX, point[0]);
        maxY = std::max(maxY, point[1]);
    }
    const int red = 30 + static_cast<int>(UnitFloat(seed + 3u) * 22.0f);
    const int green = 92 + static_cast<int>(UnitFloat(seed + 7u) * 68.0f);
    const int blue = 24 + static_cast<int>(UnitFloat(seed + 11u) * 25.0f);
    const int startX = std::max(2, static_cast<int>(std::floor(minX)));
    const int endX = std::min(61, static_cast<int>(std::ceil(maxX)));
    const int startY = std::max(2, static_cast<int>(std::floor(minY)));
    const int endY = std::min(61, static_cast<int>(std::ceil(maxY)));
    for (int y = startY; y <= endY; ++y) {
        for (int x = startX; x <= endX; ++x) {
            bool inside = false;
            for (std::size_t i = 0, j = polygon.size() - 1;
                 i < polygon.size(); j = i++) {
                const auto& a = polygon[i];
                const auto& b = polygon[j];
                if (((a[1] > static_cast<float>(y)) !=
                     (b[1] > static_cast<float>(y))) &&
                    static_cast<float>(x) <
                        (b[0] - a[0]) * (static_cast<float>(y) - a[1]) /
                            (b[1] - a[1] + 1e-5f) + a[0])
                    inside = !inside;
            }
            if (inside)
                SetAtlasPixel(pixels, tileX + x, tileY + y,
                              red, green, blue);
        }
    }

    auto drawLine = [&](float x0, float y0, float x1, float y1,
                        float radius, int r, int g, int b) {
        const float lineX = x1 - x0;
        const float lineY = y1 - y0;
        const float lineLengthSq = lineX * lineX + lineY * lineY;
        const int xBegin = std::max(2, static_cast<int>(
            std::floor(std::min(x0, x1) - radius)));
        const int xEnd = std::min(61, static_cast<int>(
            std::ceil(std::max(x0, x1) + radius)));
        const int yBegin = std::max(2, static_cast<int>(
            std::floor(std::min(y0, y1) - radius)));
        const int yEnd = std::min(61, static_cast<int>(
            std::ceil(std::max(y0, y1) + radius)));
        for (int py = yBegin; py <= yEnd; ++py) {
            for (int px = xBegin; px <= xEnd; ++px) {
                const float t = std::clamp(
                    ((static_cast<float>(px) - x0) * lineX +
                     (static_cast<float>(py) - y0) * lineY) /
                        std::max(lineLengthSq, 1e-4f),
                    0.0f, 1.0f);
                const float ex = static_cast<float>(px) - (x0 + lineX * t);
                const float ey = static_cast<float>(py) - (y0 + lineY * t);
                if (ex * ex + ey * ey <= radius * radius)
                    SetAtlasPixel(pixels, tileX + px, tileY + py, r, g, b);
            }
        }
    };
    drawLine(baseX, baseY, tipX, tipY, 0.65f,
             std::min(red + 44, 170), std::min(green + 38, 210),
             std::min(blue + 35, 130));
    for (int vein = 1; vein <= 3; ++vein) {
        const float t = static_cast<float>(vein) * 0.22f;
        const float centerX = baseX + dx * t;
        const float centerY = baseY + dy * t;
        const float halfWidth = std::sin(t * 3.14159265f) * width * 0.72f;
        const float endT = std::min(t + 0.20f, 0.9f);
        const float endX = baseX + dx * endT;
        const float endY = baseY + dy * endT;
        const float sideX = perpendicularX * halfWidth;
        const float sideY = perpendicularY * halfWidth;
        drawLine(centerX, centerY, endX + sideX, endY + sideY,
                 0.38f, std::min(red + 35, 150),
                 std::min(green + 28, 190), std::min(blue + 28, 120));
        drawLine(centerX, centerY, endX - sideX, endY - sideY,
                 0.38f, std::min(red + 35, 150),
                 std::min(green + 28, 190), std::min(blue + 28, 120));
    }
}

FoliageVertex MakeVertex(float x, float y, float z,
                         float nx, float ny, float nz,
                         float u, float v, float shade, float role) {
    FoliageVertex vertex{};
    vertex.position[0] = x;
    vertex.position[1] = y;
    vertex.position[2] = z;
    vertex.normal[0] = nx;
    vertex.normal[1] = ny;
    vertex.normal[2] = nz;
    vertex.uv[0] = u;
    vertex.uv[1] = v;
    vertex.color[0] = 0.19f * shade;
    vertex.color[1] = 0.43f * shade;
    vertex.color[2] = 0.11f * shade;
    vertex.color[3] = role;
    return vertex;
}

void AppendBlade(FoliageMeshData& mesh, float x, float y, float z,
                 float angle, float height, float width, float curvature,
                 float shade, float role, std::uint32_t maskTile) {
    const float sideX = std::cos(angle);
    const float sideZ = -std::sin(angle);
    const float leanX = std::cos(angle + 0.9f) * curvature;
    const float leanZ = std::sin(angle + 0.9f) * curvature;
    const float normalX = std::sin(angle);
    const float normalZ = std::cos(angle);
    const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
    constexpr float heights[] = {0.0f, 0.52f, 1.0f};
    constexpr float tileSize = 1.0f / 8.0f;
    constexpr float tileInset =
        2.0f / static_cast<float>(
            ProceduralFoliageSystem::GrassBladeMaskAtlasSize);
    const float tileU = static_cast<float>(maskTile % 8u) * tileSize;
    const float tileV = static_cast<float>(maskTile / 8u) * tileSize;

    for (std::uint32_t ring = 0; ring < 3; ++ring) {
        const float t = heights[ring];
        const float taper = std::max(0.035f, 1.0f - t * 0.96f);
        const float centerX = x + leanX * t * t;
        const float centerZ = z + leanZ * t * t;
        const float halfWidth = width * taper * 0.5f;
        const float centerY = y + height * t;
        mesh.vertices.push_back(MakeVertex(
            centerX - sideX * halfWidth, centerY, centerZ - sideZ * halfWidth,
            normalX, 0.18f, normalZ, tileU + tileInset,
            tileV + tileInset + t * (tileSize - tileInset * 2.0f),
            shade, role));
        mesh.vertices.push_back(MakeVertex(
            centerX + sideX * halfWidth, centerY, centerZ + sideZ * halfWidth,
            normalX, 0.18f, normalZ,
            tileU + tileSize - tileInset,
            tileV + tileInset + t * (tileSize - tileInset * 2.0f),
            shade, role));
    }

    for (std::uint32_t segment = 0; segment < 2; ++segment) {
        const std::uint32_t a = first + segment * 2;
        const std::uint32_t b = a + 1;
        const std::uint32_t c = a + 2;
        const std::uint32_t d = a + 3;
        mesh.indices.insert(mesh.indices.end(),
                            {a, c, b, b, c, d});
    }
}

void AppendClump(FoliageMeshData& mesh, float x, float z, float y,
                 float heightScale, bool tall, std::uint32_t seed,
                 float role) {
    constexpr std::uint32_t bladeCount = 24;
    for (std::uint32_t blade = 0; blade < bladeCount; ++blade) {
        const float angle =
            2.0f * Pi * (static_cast<float>(blade) +
                         UnitFloat(seed + blade * 19u + 7u) * 0.72f) /
            static_cast<float>(bladeCount);
        const float heightVariation = UnitFloat(seed + blade * 31u + 3u);
        const float height = tall
            ? std::clamp(heightScale * (0.72f + heightVariation * 0.56f),
                         0.5f, 1.2f)
            : 0.15f + heightVariation * 0.30f;
        const float width = 0.015f + UnitFloat(seed + blade * 43u + 2u) * 0.009f;
        const float curvature =
            height * (0.18f + UnitFloat(seed + blade * 53u) * 0.38f);
        const float shade = 0.82f + UnitFloat(seed + blade * 61u) * 0.35f;
        const float spread = std::sqrt(UnitFloat(seed + blade * 67u + 5u)) *
                             (tall ? 0.30f : 0.40f);
        const float bladeX = x + std::cos(angle) * spread;
        const float bladeZ = z + std::sin(angle) * spread;
        AppendBlade(mesh, bladeX, y, bladeZ, angle, height, width,
                    curvature, shade, role,
                    Hash(seed + blade * 73u + 17u) % 64u);
    }
}

void AppendBush(FoliageMeshData& mesh, float x, float y, float z,
                float scale, std::uint32_t seed) {
    const float centerY = y + scale * 0.35f;
    const float radius = scale * 0.60f;
    constexpr std::uint32_t cardCount = 12;
    for (std::uint32_t card = 0; card < cardCount; ++card) {
        const float azimuth = UnitFloat(seed + card * 17u) * 2.0f * Pi;
        const float elevation = 0.12f +
            UnitFloat(seed + card * 29u + 1u) * 1.30f;
        const float horizontal = std::cos(elevation);
        const float nx = horizontal * std::cos(azimuth);
        const float ny = std::sin(elevation);
        const float nz = horizontal * std::sin(azimuth);
        const float cx = x + nx * radius * 0.43f;
        const float cy = centerY + ny * radius * 0.43f;
        const float cz = z + nz * radius * 0.43f;
        const float angle = azimuth + Pi * 0.5f;
        const float halfWidth = scale *
            (0.22f + UnitFloat(seed + card * 37u + 2u) * 0.16f);
        const float halfHeight = scale *
            (0.14f + UnitFloat(seed + card * 41u + 3u) * 0.12f);
        const float sideX = std::cos(angle) * halfWidth;
        const float sideZ = -std::sin(angle) * halfWidth;
        const float upX = nx * halfHeight * 0.25f;
        const float upY = halfHeight;
        const float upZ = nz * halfHeight * 0.25f;
        const float positions[4][3] = {
            {cx - sideX, cy - upY, cz - sideZ},
            {cx + sideX, cy - upY, cz + sideZ},
            {cx - sideX + upX, cy + upY, cz - sideZ + upZ},
            {cx + sideX + upX, cy + upY, cz + sideZ + upZ}};
        const std::uint32_t first =
            static_cast<std::uint32_t>(mesh.vertices.size());
        const float shade = 0.78f +
            UnitFloat(seed + card * 47u + 4u) * 0.35f;
        for (std::uint32_t vertexIndex = 0; vertexIndex < 4; ++vertexIndex) {
            const float dx = positions[vertexIndex][0] - x;
            const float dy = positions[vertexIndex][1] - centerY;
            const float dz = positions[vertexIndex][2] - z;
            const float normalLength = std::sqrt(dx * dx + dy * dy + dz * dz);
            FoliageVertex vertex{};
            for (int axis = 0; axis < 3; ++axis)
                vertex.position[axis] = positions[vertexIndex][axis];
            vertex.normal[0] = dx / std::max(normalLength, 1e-4f);
            vertex.normal[1] = dy / std::max(normalLength, 1e-4f);
            vertex.normal[2] = dz / std::max(normalLength, 1e-4f);
            vertex.uv[0] = (vertexIndex & 1u) ? 1.0f : 0.0f;
            vertex.uv[1] = (vertexIndex & 2u) ? 1.0f : 0.0f;
            vertex.color[0] = 0.11f * shade;
            vertex.color[1] = 0.32f * shade;
            vertex.color[2] = 0.075f * shade;
            vertex.color[3] = 0.9f;
            mesh.vertices.push_back(vertex);
        }
        mesh.indices.insert(mesh.indices.end(),
                            {first, first + 2, first + 1,
                             first + 1, first + 2, first + 3});
    }
}

// Biome/species helpers (defined here so they're available to class methods).
// Biome-driven species mix: each biome has a weighted list of tree species.
struct SpeciesWeight {
    TreeSpecies species;
    float weight;
};

const SpeciesWeight kBiomeSpeciesMix[][8] = {
    // TemperateForest
    {{TreeSpecies::Oak, 0.35f}, {TreeSpecies::Broadleaf, 0.25f}, {TreeSpecies::Birch, 0.20f},
     {TreeSpecies::Pine, 0.10f}, {TreeSpecies::Cypress, 0.05f}, {TreeSpecies::Willow, 0.03f},
     {TreeSpecies::Acacia, 0.01f}, {TreeSpecies::Palm, 0.01f}},
    // BorealForest
    {{TreeSpecies::Pine, 0.45f}, {TreeSpecies::Cypress, 0.25f}, {TreeSpecies::Birch, 0.20f},
     {TreeSpecies::Broadleaf, 0.05f}, {TreeSpecies::Oak, 0.03f}, {TreeSpecies::Willow, 0.02f},
     {TreeSpecies::Acacia, 0.0f}, {TreeSpecies::Palm, 0.0f}},
    // TropicalRainforest
    {{TreeSpecies::Broadleaf, 0.35f}, {TreeSpecies::Palm, 0.25f}, {TreeSpecies::Acacia, 0.20f},
     {TreeSpecies::Cypress, 0.10f}, {TreeSpecies::Willow, 0.05f}, {TreeSpecies::Oak, 0.03f},
     {TreeSpecies::Birch, 0.02f}, {TreeSpecies::Pine, 0.0f}},
    // Savanna
    {{TreeSpecies::Acacia, 0.50f}, {TreeSpecies::Palm, 0.20f}, {TreeSpecies::Broadleaf, 0.15f},
     {TreeSpecies::Oak, 0.10f}, {TreeSpecies::Birch, 0.03f}, {TreeSpecies::Cypress, 0.02f},
     {TreeSpecies::Willow, 0.0f}, {TreeSpecies::Pine, 0.0f}},
    // Desert
    {{TreeSpecies::Acacia, 0.40f}, {TreeSpecies::Palm, 0.30f}, {TreeSpecies::Cypress, 0.20f},
     {TreeSpecies::Broadleaf, 0.10f}, {TreeSpecies::Oak, 0.0f}, {TreeSpecies::Pine, 0.0f},
     {TreeSpecies::Birch, 0.0f}, {TreeSpecies::Willow, 0.0f}},
    // Grassland
    {{TreeSpecies::Oak, 0.30f}, {TreeSpecies::Birch, 0.25f}, {TreeSpecies::Broadleaf, 0.20f},
     {TreeSpecies::Acacia, 0.15f}, {TreeSpecies::Pine, 0.05f}, {TreeSpecies::Cypress, 0.03f},
     {TreeSpecies::Willow, 0.02f}, {TreeSpecies::Palm, 0.0f}},
    // Mediterranean
    {{TreeSpecies::Cypress, 0.35f}, {TreeSpecies::Oak, 0.25f}, {TreeSpecies::Pine, 0.20f},
     {TreeSpecies::Broadleaf, 0.10f}, {TreeSpecies::Acacia, 0.05f}, {TreeSpecies::Birch, 0.03f},
     {TreeSpecies::Palm, 0.02f}, {TreeSpecies::Willow, 0.0f}},
    // Urban (ornamental mix, LiveOak featured)
    {{TreeSpecies::LiveOak, 0.30f}, {TreeSpecies::Oak, 0.20f}, {TreeSpecies::Palm, 0.15f},
     {TreeSpecies::Broadleaf, 0.15f}, {TreeSpecies::Cypress, 0.10f}, {TreeSpecies::Acacia, 0.05f},
     {TreeSpecies::Birch, 0.03f}, {TreeSpecies::Willow, 0.02f}}
};

TreeSpecies SelectSpeciesForBiome(BiomeType biome, std::uint32_t seed) noexcept {
    const std::uint32_t index = static_cast<std::uint32_t>(biome);
    if (index >= 8u) return TreeSpecies::Oak;
    const auto& mix = kBiomeSpeciesMix[index];
    float acc = 0.0f;
    const float r = UnitFloat(seed);
    for (const auto& sw : mix) {
        acc += sw.weight;
        if (r <= acc) return sw.species;
    }
    return TreeSpecies::Oak;
}

float BiomeDensityMultiplier(BiomeType biome, FoliagePaintType type) noexcept {
    switch (biome) {
        case BiomeType::TemperateForest: return type == FoliagePaintType::Tree ? 1.0f : 1.0f;
        case BiomeType::BorealForest: return type == FoliagePaintType::Tree ? 1.2f : 0.6f;
        case BiomeType::TropicalRainforest: return type == FoliagePaintType::Tree ? 1.5f : 1.3f;
        case BiomeType::Savanna: return type == FoliagePaintType::Tree ? 0.6f : 1.4f;
        case BiomeType::Desert: return type == FoliagePaintType::Tree ? 0.3f : 0.2f;
        case BiomeType::Grassland: return type == FoliagePaintType::Tree ? 0.5f : 1.5f;
        case BiomeType::Mediterranean: return type == FoliagePaintType::Tree ? 0.8f : 1.0f;
        case BiomeType::Urban: return type == FoliagePaintType::Tree ? 0.4f : 0.3f;
        default: return 1.0f;
    }
}

// Wind sway parameters per species (base values, scaled by biome windStrength).
WindSwayParams BaseWindSwayForSpecies(TreeSpecies species) noexcept {
    switch (species) {
        case TreeSpecies::Oak: return {0.45f, 0.12f, 0.0f, 0.9f};
        case TreeSpecies::Pine: return {0.55f, 0.15f, 0.0f, 1.1f};
        case TreeSpecies::Palm: return {0.35f, 0.25f, 0.0f, 0.7f};
        case TreeSpecies::Broadleaf: return {0.50f, 0.10f, 0.0f, 1.0f};
        case TreeSpecies::Cypress: return {0.40f, 0.08f, 0.0f, 0.8f};
        case TreeSpecies::Willow: return {0.30f, 0.30f, 0.0f, 0.6f};
        case TreeSpecies::Acacia: return {0.60f, 0.18f, 0.0f, 1.2f};
        case TreeSpecies::Birch: return {0.65f, 0.20f, 0.0f, 1.3f};
        case TreeSpecies::LiveOak: return {0.35f, 0.08f, 0.0f, 0.7f};
        default: return {0.5f, 0.1f, 0.0f, 1.0f};
    }
}

} // namespace

std::vector<std::uint8_t> ProceduralFoliageSystem::GenerateLeafTwigAtlas(
    std::uint32_t seed) {
    constexpr int atlasSize = static_cast<int>(LeafTwigAtlasSize);
    constexpr int tileSize = atlasSize / 8;
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(atlasSize) * atlasSize * 4, 0);
    for (int tileY = 0; tileY < 8; ++tileY) {
        for (int tileX = 0; tileX < 8; ++tileX) {
            const std::uint32_t tileSeed =
                seed ^ static_cast<std::uint32_t>(tileY * 8 + tileX) *
                           0x9e3779b9u;
            constexpr int twigCount = 3;
            for (int twig = 0; twig < twigCount; ++twig) {
                const std::uint32_t twigSeed =
                    tileSeed + static_cast<std::uint32_t>(twig) * 0x85ebca6bu;
                const float centerX = 13.0f + static_cast<float>(twig) * 19.0f +
                    (UnitFloat(twigSeed + 13u) - 0.5f) * 3.0f;
                const float lean = (UnitFloat(twigSeed + 17u) - 0.5f) * 5.0f;
                const float phase = UnitFloat(twigSeed + 23u) * 6.0f;
                const float startX = centerX + lean;
                const float endX = centerX - lean * 0.25f;
                RasterTwigStem(pixels, tileX * tileSize, tileY * tileSize,
                               startX, 61.0f, endX, 5.0f, twigSeed);

                const int leafCount = 10 +
                    static_cast<int>(UnitFloat(twigSeed + 29u) * 7.0f);
                for (int leaf = 0; leaf < leafCount; ++leaf) {
                    const float t = static_cast<float>(leaf) /
                                    static_cast<float>(leafCount - 1);
                    const float baseY = 58.0f - t * 49.0f;
                    const float baseX = centerX + lean * (1.0f - t) +
                        std::sin(t * 5.1f + phase) * 1.4f;
                    const float side = (leaf & 1) == 0 ? -1.0f : 1.0f;
                    const float leafLength =
                        8.0f + UnitFloat(twigSeed + leaf * 31u + 37u) * 6.0f;
                    const float tipX = baseX + side * leafLength * 0.86f;
                    const float tipY = baseY - leafLength * 0.45f;
                    const float leafWidth =
                        2.0f + UnitFloat(twigSeed + leaf * 41u + 43u) * 1.7f;
                    RasterTwigLeaf(pixels, tileX * tileSize, tileY * tileSize,
                                   baseX, baseY, tipX, tipY, leafWidth,
                                   twigSeed + leaf * 101u);
                }
            }
        }
    }
    return pixels;
}

std::vector<std::uint8_t> ProceduralFoliageSystem::GenerateGrassBladeMaskAtlas(
    std::uint32_t seed) {
    constexpr int atlasSize = static_cast<int>(GrassBladeMaskAtlasSize);
    constexpr int tileCount = 8;
    constexpr int tileSize = atlasSize / tileCount;
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(atlasSize) * atlasSize * 4, 255);
    for (int tileY = 0; tileY < tileCount; ++tileY) {
        for (int tileX = 0; tileX < tileCount; ++tileX) {
            const std::uint32_t tileSeed =
                Hash(seed ^ static_cast<std::uint32_t>(tileY * tileCount + tileX) *
                                 0x9e3779b9u);
            const float curve = (UnitFloat(tileSeed + 3u) - 0.5f) * 0.20f;
            const float phase = UnitFloat(tileSeed + 7u) * 2.0f * Pi;
            const float widthScale = 0.78f + UnitFloat(tileSeed + 11u) * 0.38f;
            for (int y = 0; y < tileSize; ++y) {
                const float v = (static_cast<float>(y) + 0.5f) / tileSize;
                const float center = 0.5f + curve * v * v +
                    std::sin(v * 5.2f + phase) * 0.018f;
                const float halfWidth = widthScale *
                    (0.34f * std::pow(1.0f - v, 0.82f) + 0.006f);
                for (int x = 0; x < tileSize; ++x) {
                    const float u = (static_cast<float>(x) + 0.5f) / tileSize;
                    const float edgePixels =
                        (halfWidth - std::fabs(u - center)) * tileSize;
                    const float alpha = std::clamp(edgePixels + 0.5f, 0.0f, 1.0f);
                    const std::size_t pixel =
                        (static_cast<std::size_t>(tileY * tileSize + y) *
                             atlasSize +
                         static_cast<std::size_t>(tileX * tileSize + x)) * 4;
                    pixels[pixel + 3] = static_cast<std::uint8_t>(
                        std::lround(alpha * 255.0f));
                }
            }
        }
    }
    return pixels;
}

void ProceduralFoliageSystem::Paint(float centerX, float centerZ, float radius,
                                    float density, float heightScale,
                                    std::uint32_t seed,
                                    FoliagePaintType type,
                                    TreeSpecies species) {
    radius = std::max(radius, 0.1f);
    density = std::clamp(density, 0.0f, 8.0f);
    heightScale = std::clamp(heightScale, 0.5f, 1.2f);
    const float densityScale = type == FoliagePaintType::Tree ? 0.025f
                              : type == FoliagePaintType::Bush ? 0.08f
                                                              : 0.18f;
    const std::size_t requested = static_cast<std::size_t>(
        std::ceil(Pi * radius * radius * density * densityScale));
    const std::size_t typeCount = static_cast<std::size_t>(std::count_if(
        m_painted.begin(), m_painted.end(),
        [type](const PaintedFoliage& instance) { return instance.type == type; }));
    const std::size_t typeLimit = type == FoliagePaintType::Tree
        ? MaxPaintedTrees
        : type == FoliagePaintType::Bush ? MaxPaintedBushes : MaxPaintedGrass;
    const std::size_t available = typeCount < typeLimit ? typeLimit - typeCount : 0;
    const std::size_t count = std::min(requested, available);
    if (count == 0)
        return;

    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t index = static_cast<std::uint32_t>(i);
        const float angle = UnitFloat(seed + index * 2u) * 2.0f * Pi;
        const float radial = std::sqrt(UnitFloat(seed + index * 2u + 1u)) * radius;
        PaintedFoliage instance{
            centerX + std::cos(angle) * radial,
            centerZ + std::sin(angle) * radial,
            heightScale, type, species};
        // Generate deterministic wind sway params per instance.
        const auto quantize = [](float position) {
            return static_cast<std::uint32_t>(
                static_cast<std::int32_t>(std::floor(position * 31.7f)));
        };
        const std::uint32_t instanceSeed = Hash(quantize(instance.x) ^
            static_cast<std::uint32_t>(
                static_cast<std::int32_t>(std::floor(instance.z * 57.3f))) ^ seed);
        instance.windSway = BaseWindSwayForSpecies(species);
        instance.windSway.phase = UnitFloat(instanceSeed) * 2.0f * Pi;
        instance.windSway.frequency *= (0.85f + UnitFloat(instanceSeed + 1u) * 0.3f);
        instance.windSway.amplitude *= (0.85f + UnitFloat(instanceSeed + 2u) * 0.3f);
        m_painted.push_back(instance);
        m_paintedTiles[TileKey(TileCoordinate(instance.x),
                               TileCoordinate(instance.z))].push_back(instance);
    }
    ++m_revision;
}

void ProceduralFoliageSystem::Erase(float centerX, float centerZ, float radius) {
    radius = std::max(radius, 0.0f);
    const float radiusSquared = radius * radius;
    const int minTileX = TileCoordinate(centerX - radius);
    const int maxTileX = TileCoordinate(centerX + radius);
    const int minTileZ = TileCoordinate(centerZ - radius);
    const int maxTileZ = TileCoordinate(centerZ + radius);
    for (int tileZ = minTileZ; tileZ <= maxTileZ; ++tileZ) {
        for (int tileX = minTileX; tileX <= maxTileX; ++tileX) {
            const auto found = m_paintedTiles.find(TileKey(tileX, tileZ));
            if (found == m_paintedTiles.end())
                continue;
            auto& tile = found->second;
            std::erase_if(tile, [&](const PaintedFoliage& instance) {
                const float dx = instance.x - centerX;
                const float dz = instance.z - centerZ;
                return dx * dx + dz * dz <= radiusSquared;
            });
            if (tile.empty())
                m_paintedTiles.erase(found);
        }
    }

    const std::size_t oldCount = m_painted.size();
    std::erase_if(m_painted, [&](const PaintedFoliage& instance) {
        const float dx = instance.x - centerX;
        const float dz = instance.z - centerZ;
        return dx * dx + dz * dz <= radiusSquared;
    });
    if (m_painted.size() != oldCount)
        ++m_revision;
}

bool ProceduralFoliageSystem::SetRoadExclusions(
    std::vector<FoliageExclusionSegment> exclusions) {
    for (const FoliageExclusionSegment& segment : exclusions) {
        if (!std::isfinite(segment.startX) ||
            !std::isfinite(segment.startZ) ||
            !std::isfinite(segment.endX) ||
            !std::isfinite(segment.endZ) ||
            !std::isfinite(segment.radius) || segment.radius < 0.0f ||
            segment.radius > 1000000.0f ||
            std::fabs(segment.startX) > 1000000.0f ||
            std::fabs(segment.startZ) > 1000000.0f ||
            std::fabs(segment.endX) > 1000000.0f ||
            std::fabs(segment.endZ) > 1000000.0f)
            return false;
    }
    const bool unchanged =
        exclusions.size() == m_roadExclusions.size() &&
        std::equal(exclusions.begin(), exclusions.end(),
                   m_roadExclusions.begin(),
                   [](const FoliageExclusionSegment& a,
                      const FoliageExclusionSegment& b) {
                       return a.startX == b.startX && a.startZ == b.startZ &&
                              a.endX == b.endX && a.endZ == b.endZ &&
                              a.radius == b.radius;
                   });
    if (unchanged)
        return true;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> tiles;
    for (std::size_t index = 0; index < exclusions.size(); ++index) {
        const FoliageExclusionSegment& segment = exclusions[index];
        const int minimumX = TileCoordinate(
            std::min(segment.startX, segment.endX) - segment.radius);
        const int maximumX = TileCoordinate(
            std::max(segment.startX, segment.endX) + segment.radius);
        const int minimumZ = TileCoordinate(
            std::min(segment.startZ, segment.endZ) - segment.radius);
        const int maximumZ = TileCoordinate(
            std::max(segment.startZ, segment.endZ) + segment.radius);
        if (static_cast<std::int64_t>(maximumX) - minimumX > 1000 ||
            static_cast<std::int64_t>(maximumZ) - minimumZ > 1000)
            return false;
        for (int tileZ = minimumZ; tileZ <= maximumZ; ++tileZ) {
            for (int tileX = minimumX; tileX <= maximumX; ++tileX)
                tiles[TileKey(tileX, tileZ)].push_back(index);
        }
    }
    m_roadExclusions = std::move(exclusions);
    m_roadExclusionTiles = std::move(tiles);
    ++m_revision;
    return true;
}

bool ProceduralFoliageSystem::SetRoadExclusionsFromCityGrid(
    const ag3d::pcg::CityRoadGrid& grid,
    float sidewalkExtra) {
    std::vector<FoliageExclusionSegment> exclusions;
    exclusions.reserve(grid.roads.size() + grid.intersections.size() * 2);

    // Road segments: width/2 + sidewalkWidth + extra
    for (const auto& road : grid.roads) {
        const float halfWidth = road.width * 0.5f;
        const float exclusionRadius = halfWidth + grid.sidewalkWidth + sidewalkExtra;
        exclusions.push_back({
            road.start.x, road.start.z,
            road.end.x, road.end.z,
            exclusionRadius
        });
    }

    // Intersections: approximate as capsules covering the crossing area
    for (const auto& inter : grid.intersections) {
        const float radiusU = inter.axisUWidth * 0.5f + grid.sidewalkWidth + sidewalkExtra;
        const float radiusV = inter.axisVWidth * 0.5f + grid.sidewalkWidth + sidewalkExtra;
        const float radius = std::max(radiusU, radiusV);
        // Add a short segment in each axis direction to form a cross-shaped exclusion
        exclusions.push_back({
            inter.position.x - radius, inter.position.z,
            inter.position.x + radius, inter.position.z,
            radius
        });
        exclusions.push_back({
            inter.position.x, inter.position.z - radius,
            inter.position.x, inter.position.z + radius,
            radius
        });
    }

    return SetRoadExclusions(std::move(exclusions));
}

bool ProceduralFoliageSystem::IsRoadExcluded(float x, float z) const noexcept {
    if (!std::isfinite(x) || !std::isfinite(z) ||
        std::fabs(x) > 1000000.0f || std::fabs(z) > 1000000.0f)
        return false;
    const auto found = m_roadExclusionTiles.find(
        TileKey(TileCoordinate(x), TileCoordinate(z)));
    if (found == m_roadExclusionTiles.end())
        return false;
    for (const std::size_t index : found->second) {
        const FoliageExclusionSegment& segment = m_roadExclusions[index];
        const float dx = segment.endX - segment.startX;
        const float dz = segment.endZ - segment.startZ;
        const float lengthSquared = dx * dx + dz * dz;
        const float t = lengthSquared > 1.0e-6f
            ? std::clamp(((x - segment.startX) * dx +
                          (z - segment.startZ) * dz) / lengthSquared,
                         0.0f, 1.0f)
            : 0.0f;
        const float nearestX = segment.startX + dx * t;
        const float nearestZ = segment.startZ + dz * t;
        const float offsetX = x - nearestX;
        const float offsetZ = z - nearestZ;
        if (offsetX * offsetX + offsetZ * offsetZ <=
            segment.radius * segment.radius)
            return true;
    }
    return false;
}

bool ProceduralFoliageSystem::HasPaintedInBounds(
    const FoliageBounds& bounds) const {
    if (bounds.maximumX < bounds.minimumX || bounds.maximumZ < bounds.minimumZ)
        return false;
    for (int tileZ = TileCoordinate(bounds.minimumZ);
         tileZ <= TileCoordinate(bounds.maximumZ); ++tileZ) {
        for (int tileX = TileCoordinate(bounds.minimumX);
             tileX <= TileCoordinate(bounds.maximumX); ++tileX) {
            const auto found = m_paintedTiles.find(TileKey(tileX, tileZ));
            if (found == m_paintedTiles.end())
                continue;
            for (const PaintedFoliage& instance : found->second) {
                if (instance.x >= bounds.minimumX && instance.x <= bounds.maximumX &&
                    instance.z >= bounds.minimumZ && instance.z <= bounds.maximumZ)
                    return true;
            }
        }
    }
    return false;
}

FoliageMeshData ProceduralFoliageSystem::BuildGrassPatch(
    const FoliageBounds& bounds,
    const HeightSampler& sampleHeight,
    std::uint32_t seed,
    std::uint32_t automaticClumpCount,
    float automaticCenterX,
    float automaticCenterZ,
    float automaticRadius,
    const GrassWeightSampler& sampleGrassWeight,
    const BiomeParameters& biome) const {
    FoliageMeshData mesh;
    if (!sampleHeight || bounds.maximumX <= bounds.minimumX ||
        bounds.maximumZ <= bounds.minimumZ)
        return mesh;

    automaticClumpCount = std::min(automaticClumpCount, 98304u);
    // Apply biome density multiplier to automatic clump count
    const float grassDensityMult = BiomeDensityMultiplier(biome.biome, FoliagePaintType::Grass);
    automaticClumpCount = static_cast<std::uint32_t>(
        std::ceil(automaticClumpCount * grassDensityMult));

    std::size_t paintedInBounds = 0;
    for (int tileZ = TileCoordinate(bounds.minimumZ);
         tileZ <= TileCoordinate(bounds.maximumZ); ++tileZ) {
        for (int tileX = TileCoordinate(bounds.minimumX);
             tileX <= TileCoordinate(bounds.maximumX); ++tileX) {
            const auto found = m_paintedTiles.find(TileKey(tileX, tileZ));
            if (found == m_paintedTiles.end())
                continue;
            for (const PaintedFoliage& instance : found->second) {
                if (instance.x >= bounds.minimumX && instance.x <= bounds.maximumX &&
                    instance.z >= bounds.minimumZ && instance.z <= bounds.maximumZ &&
                    instance.type != FoliagePaintType::Tree)
                    ++paintedInBounds;
            }
        }
    }
    float expectedAutomatic = static_cast<float>(automaticClumpCount);
    if (automaticRadius > 0.0f) {
        const float patchArea = (bounds.maximumX - bounds.minimumX) *
                                (bounds.maximumZ - bounds.minimumZ);
        const float circleArea = Pi * automaticRadius * automaticRadius;
        expectedAutomatic *= std::min(circleArea / std::max(patchArea, 1.0f), 1.0f) *
                             0.8f;
    }
    const std::size_t expectedClumps =
        static_cast<std::size_t>(std::ceil(expectedAutomatic));
    mesh.vertices.reserve(expectedClumps * 144u + paintedInBounds * 144u);
    mesh.indices.reserve(expectedClumps * 288u + paintedInBounds * 288u);

    // ---------------------------------------------------------------------
    // Automatic clump placement.
    //
    // Performance: the candidate slots used to be generated as a grid over
    // the WHOLE cell and then filtered against the placement disc. For a
    // 128 m cell that produced up to 68,000 candidates of which only the
    // ~4,200 inside the 18 m disc could survive - the other 94% still paid
    // for a paint lookup, a road-exclusion test and five terrain height
    // samples before being thrown away.
    //
    // The slots are now a WORLD-ANCHORED lattice and only the slots that can
    // intersect the placement disc are visited. The lattice pitch is chosen
    // so the resulting clump density is identical to the old full-cell grid,
    // and anchoring it in world space means clumps keep their position when
    // the camera moves and the patch has to be rebuilt.
    // ---------------------------------------------------------------------
    const float boundsWidth = bounds.maximumX - bounds.minimumX;
    const float boundsDepth = bounds.maximumZ - bounds.minimumZ;
    if (automaticClumpCount > 0 && boundsWidth > 0.0f && boundsDepth > 0.0f) {
        const float patchArea = boundsWidth * boundsDepth;
        // Lattice pitch: one candidate slot per (patchArea / clumpCount) m^2.
        const float latticePitch = std::sqrt(
            patchArea / static_cast<float>(automaticClumpCount));
        const float invPitch = 1.0f / std::max(latticePitch, 1.0e-4f);

        // Visit only the lattice slots whose jittered position can fall in
        // the placement disc (or the whole cell when no disc is used).
        int minimumIndexX = static_cast<int>(
            std::floor(bounds.minimumX * invPitch));
        int maximumIndexX = static_cast<int>(
            std::ceil(bounds.maximumX * invPitch));
        int minimumIndexZ = static_cast<int>(
            std::floor(bounds.minimumZ * invPitch));
        int maximumIndexZ = static_cast<int>(
            std::ceil(bounds.maximumZ * invPitch));
        if (automaticRadius > 0.0f) {
            minimumIndexX = static_cast<int>(std::floor(
                (automaticCenterX - automaticRadius - latticePitch) * invPitch));
            maximumIndexX = static_cast<int>(std::floor(
                (automaticCenterX + automaticRadius) * invPitch));
            minimumIndexZ = static_cast<int>(std::floor(
                (automaticCenterZ - automaticRadius - latticePitch) * invPitch));
            maximumIndexZ = static_cast<int>(std::floor(
                (automaticCenterZ + automaticRadius) * invPitch));
        }
        // A pathological radius/cell combination must never explode the
        // iteration count.
        constexpr std::int64_t kMaxLatticeSlots = 1ll << 20;
        const std::int64_t spanX = static_cast<std::int64_t>(maximumIndexX) -
                                   minimumIndexX + 1;
        const std::int64_t spanZ = static_cast<std::int64_t>(maximumIndexZ) -
                                   minimumIndexZ + 1;
        if (spanX > 0 && spanZ > 0 && spanX * spanZ <= kMaxLatticeSlots) {
            for (int indexZ = minimumIndexZ; indexZ <= maximumIndexZ; ++indexZ) {
                for (int indexX = minimumIndexX; indexX <= maximumIndexX; ++indexX) {
                    const std::uint32_t slotSeed =
                        Hash2D(indexX, indexZ, seed);
                    const float x = static_cast<float>(indexX) * latticePitch +
                        UnitFloat(slotSeed ^ 0x0000a11fu) * latticePitch;
                    const float z = static_cast<float>(indexZ) * latticePitch +
                        UnitFloat(slotSeed ^ 0x0000b22fu) * latticePitch;
                    if (x < bounds.minimumX || x > bounds.maximumX ||
                        z < bounds.minimumZ || z > bounds.maximumZ)
                        continue;
                    const float dx = x - automaticCenterX;
                    const float dz = z - automaticCenterZ;
                    if (automaticRadius > 0.0f) {
                        const float distance = std::sqrt(dx * dx + dz * dz);
                        if (distance > automaticRadius)
                            continue;
                        const float fadeT = std::clamp(
                            (distance - automaticRadius * 0.65f) /
                                (automaticRadius * 0.35f),
                            0.0f, 1.0f);
                        const float fade =
                            1.0f - fadeT * fadeT * (3.0f - 2.0f * fadeT);
                        if (UnitFloat(slotSeed ^ 0x0000c33fu) > fade)
                            continue;
                    }
                    if (sampleGrassWeight && sampleGrassWeight(x, z) <= 0.3f)
                        continue;
                    if (IsRoadExcluded(x, z))
                        continue;
                    const float centerHeight = sampleHeight(x, z);
                    const float slopeX =
                        sampleHeight(x + 0.5f, z) - sampleHeight(x - 0.5f, z);
                    const float slopeZ =
                        sampleHeight(x, z + 0.5f) - sampleHeight(x, z - 0.5f);
                    if (slopeX * slopeX + slopeZ * slopeZ > 1.2f)
                        continue;
                    // Vary clump height and role based on biome wind
                    const float windRole = biome.windStrength * 0.72f;
                    AppendClump(mesh, x, z, centerHeight, 1.0f, false,
                                slotSeed, windRole);
                }
            }
        }
    }

    for (int tileZ = TileCoordinate(bounds.minimumZ);
         tileZ <= TileCoordinate(bounds.maximumZ); ++tileZ) {
        for (int tileX = TileCoordinate(bounds.minimumX);
             tileX <= TileCoordinate(bounds.maximumX); ++tileX) {
            const auto found = m_paintedTiles.find(TileKey(tileX, tileZ));
            if (found == m_paintedTiles.end())
                continue;
            for (const PaintedFoliage& instance : found->second) {
                if (instance.x < bounds.minimumX || instance.x > bounds.maximumX ||
                    instance.z < bounds.minimumZ || instance.z > bounds.maximumZ)
                    continue;
                if (instance.type == FoliagePaintType::Tree)
                    continue;
                if (IsRoadExcluded(instance.x, instance.z))
                    continue;
                if (instance.type == FoliagePaintType::Grass &&
                    sampleGrassWeight &&
                    sampleGrassWeight(instance.x, instance.z) <= 0.3f)
                    continue;
                const auto quantize = [](float position) {
                    return static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(std::floor(position * 31.7f)));
                };
                const std::uint32_t stableSeed =
                    Hash(quantize(instance.x) ^
                         static_cast<std::uint32_t>(
                             static_cast<std::int32_t>(
                                 std::floor(instance.z * 57.3f))) ^ seed);
                if (automaticRadius > 0.0f) {
                    const float dx = instance.x - automaticCenterX;
                    const float dz = instance.z - automaticCenterZ;
                    const float distance = std::sqrt(dx * dx + dz * dz);
                    if (distance > automaticRadius)
                        continue;
                    const float fadeT = std::clamp(
                        (distance - automaticRadius * 0.80f) /
                            (automaticRadius * 0.20f),
                        0.0f, 1.0f);
                    const float fade =
                        1.0f - fadeT * fadeT * (3.0f - 2.0f * fadeT);
                    if (UnitFloat(stableSeed + 47u) > fade)
                        continue;
                }
                if (instance.type == FoliagePaintType::Bush) {
                    AppendBush(mesh, instance.x, sampleHeight(instance.x, instance.z),
                               instance.z, instance.heightScale, stableSeed);
                } else {
                    const float windRole = biome.windStrength * 0.82f;
                    AppendClump(mesh, instance.x, instance.z,
                                sampleHeight(instance.x, instance.z),
                                instance.heightScale, true, stableSeed, windRole);
                }
            }
        }
    }
    return mesh;
}

FoliageMeshData ProceduralFoliageSystem::BuildPaintedTreePatch(
    const FoliageBounds& bounds,
    const HeightSampler& sampleHeight,
    std::uint32_t seed,
    std::uint8_t lod,
    float cameraX,
    float cameraZ,
    bool perTreeLod,
    const BiomeParameters& biome) const {
    FoliageMeshData mesh;
    if (!sampleHeight || bounds.maximumX <= bounds.minimumX ||
        bounds.maximumZ <= bounds.minimumZ)
        return mesh;

    for (int tileZ = TileCoordinate(bounds.minimumZ);
         tileZ <= TileCoordinate(bounds.maximumZ); ++tileZ) {
        for (int tileX = TileCoordinate(bounds.minimumX);
             tileX <= TileCoordinate(bounds.maximumX); ++tileX) {
            const auto found = m_paintedTiles.find(TileKey(tileX, tileZ));
            if (found == m_paintedTiles.end())
                continue;
            for (const PaintedFoliage& instance : found->second) {
                if (instance.type != FoliagePaintType::Tree ||
                    instance.x < bounds.minimumX || instance.x > bounds.maximumX ||
                    instance.z < bounds.minimumZ || instance.z > bounds.maximumZ ||
                    IsRoadExcluded(instance.x, instance.z))
                    continue;

                const std::uint32_t instanceSeed = Hash(
                    seed ^ static_cast<std::uint32_t>(
                               static_cast<std::int32_t>(
                                   std::floor(instance.x * 31.7f))) ^
                    static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(
                            std::floor(instance.z * 57.3f))));
                // Per-tree LOD: the detailed crown is only worth building for
                // the trees the camera can actually resolve.
                const std::uint8_t instanceLod = perTreeLod
                    ? ProceduralTreeGenerator::LodForDistance(
                        std::sqrt((instance.x - cameraX) * (instance.x - cameraX) +
                                  (instance.z - cameraZ) * (instance.z - cameraZ)))
                    : lod;
                const FoliageMeshData tree = ProceduralTreeGenerator::Generate(
                    instance.species, instanceSeed, instanceLod);
                const float ground = sampleHeight(instance.x, instance.z);
                const float yaw = UnitFloat(instanceSeed + 7u) * 2.0f * Pi;
                const float scale = instance.heightScale *
                    (0.75f + UnitFloat(instanceSeed + 13u) * 0.60f);
                const float tiltX = (UnitFloat(instanceSeed + 19u) - 0.5f) * 0.10f;
                const float tiltZ = (UnitFloat(instanceSeed + 23u) - 0.5f) * 0.10f;
                const float cy = std::cos(yaw), sy = std::sin(yaw);
                const float cx = std::cos(tiltX), sx = std::sin(tiltX);
                const float cz = std::cos(tiltZ), sz = std::sin(tiltZ);
                const std::uint32_t vertexOffset =
                    static_cast<std::uint32_t>(mesh.vertices.size());
                for (FoliageVertex vertex : tree.vertices) {
                    const float localX = vertex.position[0] * scale;
                    const float localY = vertex.position[1] * scale;
                    const float localZ = vertex.position[2] * scale;
                    const float yawX = localX * cy + localZ * sy;
                    const float yawZ = -localX * sy + localZ * cy;
                    const float tiltY = localY * cx - yawZ * sx;
                    const float tiltZ = localY * sx + yawZ * cx;
                    vertex.position[0] = instance.x + yawX * cz - tiltY * sz;
                    vertex.position[1] = ground + yawX * sz + tiltY * cz;
                    vertex.position[2] = instance.z + tiltZ;

                    const float normalX =
                        vertex.normal[0] * cy + vertex.normal[2] * sy;
                    const float normalZ =
                        -vertex.normal[0] * sy + vertex.normal[2] * cy;
                    const float normalYAfterTilt =
                        vertex.normal[1] * cx - normalZ * sx;
                    const float normalZAfterTilt =
                        vertex.normal[1] * sx + normalZ * cx;
                    vertex.normal[0] =
                        normalX * cz - normalYAfterTilt * sz;
                    vertex.normal[1] =
                        normalX * sz + normalYAfterTilt * cz;
                    vertex.normal[2] = normalZAfterTilt;
                    mesh.vertices.push_back(vertex);
                }
                for (const std::uint32_t index : tree.indices)
                    mesh.indices.push_back(vertexOffset + index);
            }
        }
    }
    return mesh;
}

} // namespace ag3d::world::foliage

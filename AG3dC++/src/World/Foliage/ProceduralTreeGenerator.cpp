#include "ProceduralTreeGenerator.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ag3d::world::foliage {
namespace {

constexpr float Pi = 3.14159265358979323846f;

std::uint32_t Hash(std::uint32_t value) noexcept {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

float Random01(std::uint32_t value) noexcept {
    return static_cast<float>(Hash(value) >> 8) * (1.0f / 16777216.0f);
}

void AddTriangle(FoliageMeshData& mesh, std::uint32_t a, std::uint32_t b,
                 std::uint32_t c) {
    mesh.indices.insert(mesh.indices.end(), {a, b, c});
}

void AddCylinder(FoliageMeshData& mesh, const float from[3], const float to[3],
                float radius0, float radius1, std::uint32_t seed,
                const float color[3], std::uint32_t sides = 6,
                float collarRadius = 0.0f, float collarLength = 0.0f) {
    float axis[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] +
                                   axis[2] * axis[2]);
    if (length < 1.0e-4f)
        return;
    for (float& value : axis)
        value /= length;

    float reference[3] = {0.0f, 1.0f, 0.0f};
    if (std::fabs(axis[1]) > 0.92f)
        reference[0] = 1.0f, reference[1] = 0.0f;
    float tangent[3] = {
        axis[1] * reference[2] - axis[2] * reference[1],
        axis[2] * reference[0] - axis[0] * reference[2],
        axis[0] * reference[1] - axis[1] * reference[0]};
    const float tangentLength = std::sqrt(tangent[0] * tangent[0] +
                                          tangent[1] * tangent[1] +
                                          tangent[2] * tangent[2]);
    for (float& value : tangent)
        value /= tangentLength;
    const float bitangent[3] = {
        axis[1] * tangent[2] - axis[2] * tangent[1],
        axis[2] * tangent[0] - axis[0] * tangent[2],
        axis[0] * tangent[1] - axis[1] * tangent[0]};
    const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
    const float twist = Random01(seed) * 2.0f * Pi;
    const bool hasCollar = collarRadius > radius0 && collarLength > 0.0f;
    const std::uint32_t ringCount = hasCollar ? 10u : 4u;
    const float collarEnd = std::clamp(collarLength, 0.05f, 0.75f);

    for (std::uint32_t ring = 0; ring < ringCount; ++ring) {
        const float t = static_cast<float>(ring) / static_cast<float>(ringCount - 1);
        const float bend = std::sin(t * Pi) * length * 0.045f;
        const float baseRadius = radius0 + (radius1 - radius0) * t;
        float radius = baseRadius;
        float radiusDerivative = radius1 - radius0;
        // Blend the branch collar into the shaft without a hard radius step.
        if (hasCollar && t < collarEnd) {
            const float u = t / collarEnd;
            const float blend = u * u * (3.0f - 2.0f * u);
            const float blendDerivative = 6.0f * u * (1.0f - u) / collarEnd;
            radius = collarRadius + (baseRadius - collarRadius) * blend;
            radiusDerivative = (radius1 - radius0) * blend +
                (baseRadius - collarRadius) * blendDerivative;
        }
        for (std::uint32_t side = 0; side <= sides; ++side) {
            const float angle = twist + 2.0f * Pi *
                static_cast<float>(side) / static_cast<float>(sides);
            const float n0 = std::cos(angle);
            const float n1 = std::sin(angle);
            const float irregularity = 1.0f + 0.035f *
                std::sin(angle * 3.0f + twist + t * 1.7f);
            const float radial[3] = {
                tangent[0] * n0 + bitangent[0] * n1,
                tangent[1] * n0 + bitangent[1] * n1,
                tangent[2] * n0 + bitangent[2] * n1};
            const float centerX = from[0] + axis[0] * length * t + tangent[0] * bend;
            const float centerY = from[1] + axis[1] * length * t + tangent[1] * bend;
            const float centerZ = from[2] + axis[2] * length * t + tangent[2] * bend;
            FoliageVertex vertex{};
            const float ringRadius = radius * irregularity;
            vertex.position[0] = centerX + radial[0] * ringRadius;
            vertex.position[1] = centerY + radial[1] * ringRadius;
            vertex.position[2] = centerZ + radial[2] * ringRadius;
            const float normalSlope = radiusDerivative / length;
            const float normal[3] = {
                radial[0] - axis[0] * normalSlope,
                radial[1] - axis[1] * normalSlope,
                radial[2] - axis[2] * normalSlope};
            const float normalLength = std::sqrt(
                normal[0] * normal[0] + normal[1] * normal[1] +
                normal[2] * normal[2]);
            vertex.normal[0] = normal[0] / normalLength;
            vertex.normal[1] = normal[1] / normalLength;
            vertex.normal[2] = normal[2] / normalLength;
            vertex.uv[0] = static_cast<float>(side) / static_cast<float>(sides);
            vertex.uv[1] = t;
            vertex.color[0] = color[0];
            vertex.color[1] = color[1];
            vertex.color[2] = color[2];
            vertex.color[3] = 0.18f;
            mesh.vertices.push_back(vertex);
        }
    }

    const std::uint32_t row = sides + 1;
    for (std::uint32_t ring = 0; ring + 1 < ringCount; ++ring) {
        for (std::uint32_t side = 0; side < sides; ++side) {
            const std::uint32_t a = first + ring * row + side;
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + row;
            const std::uint32_t d = c + 1;
            AddTriangle(mesh, a, c, b);
            AddTriangle(mesh, b, c, d);
        }
    }
}

template <typename CenterAt>
void AddCurvedTrunk(FoliageMeshData& mesh, std::uint32_t seed,
                    float treeHeight, bool palm, const float color[3],
                    std::uint32_t sides, CenterAt&& centerAt) {
    constexpr std::uint32_t ringCount = 12;
    std::array<std::array<float, 3>, ringCount + 1> centers{};
    for (std::uint32_t ring = 0; ring <= ringCount; ++ring) {
        const float t = static_cast<float>(ring) /
                        static_cast<float>(ringCount);
        centers[ring] = centerAt(t);
    }

    const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
    const std::uint32_t row = sides + 1;
    const float twist = Random01(seed + 83u) * 2.0f * Pi;
    for (std::uint32_t ring = 0; ring <= ringCount; ++ring) {
        const std::uint32_t before = ring == 0 ? 0u : ring - 1u;
        const std::uint32_t after =
            ring == ringCount ? ringCount : ring + 1u;
        float axis[3] = {
            centers[after][0] - centers[before][0],
            centers[after][1] - centers[before][1],
            centers[after][2] - centers[before][2]};
        const float axisLength = std::sqrt(
            axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
        for (float& component : axis)
            component /= std::max(axisLength, 1.0e-5f);

        float reference[3] = {0.0f, 0.0f, 1.0f};
        if (std::fabs(axis[2]) > 0.92f)
            reference[0] = 1.0f, reference[2] = 0.0f;
        float tangent[3] = {
            axis[1] * reference[2] - axis[2] * reference[1],
            axis[2] * reference[0] - axis[0] * reference[2],
            axis[0] * reference[1] - axis[1] * reference[0]};
        const float tangentLength = std::sqrt(
            tangent[0] * tangent[0] + tangent[1] * tangent[1] +
            tangent[2] * tangent[2]);
        for (float& component : tangent)
            component /= std::max(tangentLength, 1.0e-5f);
        const float bitangent[3] = {
            axis[1] * tangent[2] - axis[2] * tangent[1],
            axis[2] * tangent[0] - axis[0] * tangent[2],
            axis[0] * tangent[1] - axis[1] * tangent[0]};
        const float t = static_cast<float>(ring) /
                        static_cast<float>(ringCount);
        const float radius = (palm ? 0.34f - 0.20f * t
                                   : 0.48f - 0.34f * t) * 0.45f;
        for (std::uint32_t side = 0; side <= sides; ++side) {
            const float angle = twist + 2.0f * Pi *
                static_cast<float>(side) / static_cast<float>(sides);
            const float n0 = std::cos(angle);
            const float n1 = std::sin(angle);
            const float nx = tangent[0] * n0 + bitangent[0] * n1;
            const float ny = tangent[1] * n0 + bitangent[1] * n1;
            const float nz = tangent[2] * n0 + bitangent[2] * n1;
            const float irregularity =
                1.0f + 0.025f * std::sin(angle * 3.0f + twist + t * 1.7f);
            FoliageVertex vertex{};
            vertex.position[0] =
                centers[ring][0] + nx * radius * irregularity;
            vertex.position[1] =
                centers[ring][1] + ny * radius * irregularity;
            vertex.position[2] =
                centers[ring][2] + nz * radius * irregularity;
            vertex.normal[0] = nx;
            vertex.normal[1] = ny;
            vertex.normal[2] = nz;
            vertex.uv[0] = static_cast<float>(side) /
                           static_cast<float>(sides);
            vertex.uv[1] = t * treeHeight;
            vertex.color[0] = color[0];
            vertex.color[1] = color[1];
            vertex.color[2] = color[2];
            vertex.color[3] = 0.18f;
            mesh.vertices.push_back(vertex);
        }
    }

    for (std::uint32_t ring = 0; ring < ringCount; ++ring) {
        for (std::uint32_t side = 0; side < sides; ++side) {
            const std::uint32_t a = first + ring * row + side;
            const std::uint32_t b = a + 1;
            const std::uint32_t c = a + row;
            const std::uint32_t d = c + 1;
            AddTriangle(mesh, a, c, b);
            AddTriangle(mesh, b, c, d);
        }
    }
}

void AddLeafCard(FoliageMeshData& mesh, float x, float y, float z,
                 float width, float height, float angle, float shade,
                 float canopyCenterY, std::uint32_t atlasTile,
                 float pitch = 0.0f, const float* tint = nullptr) {
    const float sideX = std::cos(angle) * width * 0.5f;
    const float sideZ = -std::sin(angle) * width * 0.5f;
    const float riseX = std::cos(angle) * std::sin(pitch);
    const float riseY = std::cos(pitch);
    const float riseZ = std::sin(angle) * std::sin(pitch);
    const std::uint32_t first = static_cast<std::uint32_t>(mesh.vertices.size());
    const float positions[4][3] = {
        {x - sideX, y, z - sideZ},
        {x + sideX, y, z + sideZ},
        {x + riseX * height - sideX * 0.35f,
         y + riseY * height, z + riseZ * height - sideZ * 0.35f},
        {x + riseX * height + sideX * 0.35f,
         y + riseY * height, z + riseZ * height + sideZ * 0.35f}};
    for (std::uint32_t i = 0; i < 4; ++i) {
        FoliageVertex vertex{};
        for (int axis = 0; axis < 3; ++axis) {
            vertex.position[axis] = positions[i][axis];
        }
        const float dx = positions[i][0];
        const float dy = positions[i][1] - canopyCenterY;
        const float dz = positions[i][2];
        const float normalLength = std::sqrt(dx * dx + dy * dy + dz * dz);
        vertex.normal[0] = dx / std::max(normalLength, 1e-4f);
        vertex.normal[1] = dy / std::max(normalLength, 1e-4f);
        vertex.normal[2] = dz / std::max(normalLength, 1e-4f);
        const float tileSize = 1.0f / 8.0f;
        const float inset = 2.0f /
            static_cast<float>(ProceduralFoliageSystem::LeafTwigAtlasSize);
        const float tileU = static_cast<float>(atlasTile % 8u) * tileSize;
        const float tileV = static_cast<float>(atlasTile / 8u) * tileSize;
        vertex.uv[0] = tileU + ((i & 1u) ? tileSize - inset : inset);
        vertex.uv[1] = tileV + ((i & 2u) ? tileSize - inset : inset);
        vertex.color[0] = (tint ? tint[0] : 0.16f) * shade;
        vertex.color[1] = (tint ? tint[1] : 0.40f) * shade;
        vertex.color[2] = (tint ? tint[2] : 0.09f) * shade;
        vertex.color[3] = 1.0f;
        mesh.vertices.push_back(vertex);
    }
    AddTriangle(mesh, first, first + 2, first + 1);
    AddTriangle(mesh, first + 1, first + 2, first + 3);
}

void AddLeafCluster(FoliageMeshData& mesh, float x, float y, float z,
                    float scale, float shade, std::uint32_t seed, bool pine,
                    float canopyCenterY, TreeSpecies species) {
    const std::uint32_t cardCount = pine ? 2u : 3u;
    float tint[3] = {0.16f, 0.40f, 0.09f};
    if (species == TreeSpecies::Pine || species == TreeSpecies::Cypress) {
        tint[0] = 0.12f;
        tint[1] = 0.34f;
        tint[2] = 0.11f;
    } else if (species == TreeSpecies::Willow) {
        tint[0] = 0.19f;
        tint[1] = 0.43f;
        tint[2] = 0.12f;
    } else if (species == TreeSpecies::Birch) {
        tint[0] = 0.18f;
        tint[1] = 0.42f;
        tint[2] = 0.14f;
    } else if (species == TreeSpecies::Palm || species == TreeSpecies::Acacia) {
        tint[0] = 0.18f;
        tint[1] = 0.41f;
        tint[2] = 0.10f;
    }
    for (std::uint32_t card = 0; card < cardCount; ++card) {
        const float cardSeed = static_cast<float>(card);
        const float offsetX = (Random01(seed + card * 17u) - 0.5f) * scale * 0.45f;
        const float offsetY = (Random01(seed + card * 23u + 1u) - 0.5f) * scale * 0.45f;
        const float offsetZ = (Random01(seed + card * 31u + 2u) - 0.5f) * scale * 0.45f;
        const float angle = Random01(seed + card * 37u + 3u) * Pi +
                            cardSeed * (Pi / static_cast<float>(cardCount));
        const float width = scale * (pine ? 0.72f : 1.12f) *
                            (0.82f + Random01(seed + card * 41u + 4u) * 0.36f);
        const float height = scale * (pine ? 1.42f : 1.18f) *
                             (0.82f + Random01(seed + card * 43u + 5u) * 0.36f);
        const float pitchRange = pine ? 0.72f : 1.20f;
        const float pitchBias = pine ? 0.18f
                              : species == TreeSpecies::Willow ? -0.16f
                              : 0.0f;
        const float pitch = pitchBias +
            (Random01(seed + card * 59u + 8u) - 0.5f) * pitchRange;
        AddLeafCard(mesh, x + offsetX, y + offsetY, z + offsetZ,
                    width, height, angle,
                    shade * (0.78f + Random01(seed + card * 47u + 6u) * 0.38f),
                    canopyCenterY, Hash(seed + card * 53u + 7u) % 64u,
                    pitch, tint);
    }
}

} // namespace

FoliageMeshData ProceduralTreeGenerator::Generate(
    TreeSpecies species, std::uint32_t seed, std::uint8_t lod) {
    FoliageMeshData mesh;
    lod = std::min<std::uint8_t>(lod, 3);
    const bool palm = species == TreeSpecies::Palm;
    const bool pine = species == TreeSpecies::Pine;
    const bool broadleaf = species == TreeSpecies::Broadleaf;
    const bool cypress = species == TreeSpecies::Cypress;
    const bool willow = species == TreeSpecies::Willow;
    const bool acacia = species == TreeSpecies::Acacia;
    const bool birch = species == TreeSpecies::Birch;
    const bool liveOak = species == TreeSpecies::LiveOak;
    const bool conifer = pine || cypress;
    const float treeHeight = palm ? 9.0f + Random01(seed) * 2.0f
                            : pine ? 9.0f + Random01(seed) * 2.5f
                            : cypress ? 10.0f + Random01(seed) * 2.5f
                            : willow ? 7.0f + Random01(seed) * 2.0f
                            : acacia ? 7.5f + Random01(seed) * 2.0f
                            : birch ? 8.5f + Random01(seed) * 2.2f
                            : liveOak ? 8.0f + Random01(seed) * 1.5f
                                    : 7.5f + Random01(seed) * 2.5f;
    float trunkColor[3] = {0.24f, 0.15f, 0.085f};
    if (birch) {
        trunkColor[0] = 0.53f;
        trunkColor[1] = 0.47f;
        trunkColor[2] = 0.34f;
    } else if (liveOak) {
        trunkColor[0] = 0.28f;
        trunkColor[1] = 0.18f;
        trunkColor[2] = 0.10f;
    }
    const float trunkPhase = Random01(seed + 83u) * 2.0f * Pi;
    const float trunkCurveScale = cypress ? 0.52f : pine ? 0.72f
                                  : willow ? 1.28f : liveOak ? 0.6f : 1.0f;
    const float canopyCenterT = palm ? 0.82f
                              : pine || cypress ? 0.69f
                              : willow ? 0.65f
                              : acacia ? 0.76f
                              : liveOak ? 0.58f : 0.74f;
    const float canopyCenterY =
        treeHeight * canopyCenterT - 0.8f * (1.0f - canopyCenterT);
    const auto trunkCenterAt = [&](float t) {
        return std::array<float, 3>{
            t * (std::sin(trunkPhase + t * 2.6f) * 0.52f +
                 std::sin(trunkPhase * 1.7f + t * 5.2f) * 0.14f) *
                trunkCurveScale,
            treeHeight * t - 0.8f * (1.0f - t),
            t * (std::cos(trunkPhase * 0.8f + t * 2.1f) * 0.42f +
                 std::sin(trunkPhase + t * 4.7f) * 0.12f) *
                trunkCurveScale};
    };

    if (lod == 3) {
        const auto trunkTop = trunkCenterAt(palm ? 0.74f : 0.62f);
        const float trunkBase[3] = {0.0f, -0.8f, 0.0f};
        AddCylinder(mesh, trunkBase, trunkTop.data(),
                    (palm ? 0.30f : 0.36f) * 0.45f, 0.041f, seed,
                    trunkColor, 5u);
        const float crownT = palm ? 0.70f : 0.48f;
        const float crownY = treeHeight * crownT - 0.8f * (1.0f - crownT);
        const float crownWidth = (cypress ? 2.1f
                                   : pine ? 2.8f
                                   : acacia ? 4.8f
                                   : willow ? 4.2f
                                   : palm ? 4.0f : 3.8f) * 1.8f;
        const float crownHeight = treeHeight * (cypress ? 0.66f
                                               : pine ? 0.60f
                                               : willow ? 0.48f
                                               : acacia ? 0.36f
                                               : palm ? 0.26f : 0.46f);
        for (std::uint32_t card = 0; card < 2; ++card) {
            AddLeafCard(mesh, 0.0f, crownY, 0.0f,
                        crownWidth, crownHeight,
                        static_cast<float>(card) * Pi * 0.5f, 0.95f,
                        crownY + crownHeight * 0.5f,
                        Hash(seed + card * 13u) % 64u);
        }
        return mesh;
    }

    AddCurvedTrunk(mesh, seed, treeHeight, palm, trunkColor,
                   lod >= 2 ? 6u : 12u, trunkCenterAt);

    if (lod < 2 && !palm) {
        for (std::uint32_t root = 0; root < 4; ++root) {
            const float angle = 2.0f * Pi * static_cast<float>(root) / 4.0f +
                                Random01(seed + root * 13u) * 0.4f;
            const auto innerCenter = trunkCenterAt(0.08f);
            const float inner[3] = {
                innerCenter[0] + std::cos(angle) * 0.12f,
                std::max(innerCenter[1] + 0.08f, -0.05f),
                innerCenter[2] + std::sin(angle) * 0.12f};
            const float outerRoot[3] = {
                innerCenter[0] + std::cos(angle) * 0.78f,
                -0.8f,
                innerCenter[2] + std::sin(angle) * 0.78f};
            AddCylinder(mesh, inner, outerRoot, 0.12f, 0.015f,
                        seed + root + 2u, trunkColor, 5u);
        }
    }

    const std::uint32_t leavesPerBranch[] = {7, 4, 2};
    const std::uint32_t branchLevels = palm ? 1u
        : lod == 0 ? 4u : (lod == 1 ? 3u : 1u);
    std::uint32_t ordinal = 0;
    const std::uint32_t branchCount = palm ? 7u
        : conifer ? (cypress ? 6u : 8u)
        : willow ? 9u : acacia ? 8u : broadleaf ? 8u : 7u;
    for (std::uint32_t level = 0; level < branchLevels; ++level) {
        const float levelT = palm ? 0.82f
                            : acacia ? 0.64f + 0.09f * level
                            : conifer ? 0.30f + 0.19f * level
                            : willow ? 0.36f + 0.16f * level
                            : 0.39f + 0.19f * level;
        const float crownTaper = conifer ? 1.0f - (cypress ? 0.38f : 0.30f) * level
                                         : 1.0f;
        const float branchLengthBase = palm ? 2.8f
                                      : cypress ? 1.55f * crownTaper
                                      : pine ? 2.35f * crownTaper
                                      : willow ? 2.8f
                                      : acacia ? 3.0f
                                      : broadleaf ? 2.65f : 2.2f;
        const std::uint32_t count = branchCount - (level > 1 ? 2u : 0u);
        for (std::uint32_t branch = 0; branch < count; ++branch) {
            const std::uint32_t branchSeed = seed + ordinal * 17u;
            const float verticalT = std::clamp(
                levelT + (Random01(branchSeed + 5u) - 0.5f) * 0.38f,
                0.18f, 0.98f);
            const float angle =
                Random01(branchSeed + 9u) * 2.0f * Pi;
            const float branchLength = branchLengthBase *
                (0.82f + Random01(branchSeed + 13u) * 0.36f);
            const auto trunkStart = trunkCenterAt(verticalT);
            const float start[3] = {
                trunkStart[0], trunkStart[1], trunkStart[2]};
            const float end[3] = {
                start[0] + std::cos(angle) * branchLength,
                start[1] +
                    (palm ? 0.12f
                     : willow ? -branchLength * 0.12f
                     : acacia ? branchLength * 0.12f
                     : conifer ? branchLength * 0.42f
                               : branchLength * 0.46f),
                start[2] + std::sin(angle) * branchLength};
            AddCylinder(mesh, start, end, palm ? 0.075f : 0.085f,
                        0.022f, seed + ordinal, trunkColor, lod >= 2 ? 4u : 7u,
                        palm ? 0.11f : (conifer ? 0.125f : 0.15f), 0.24f);

            const std::uint32_t secondaryCount = lod == 0 ? 3u : (lod == 1 ? 2u : 1u);
            for (std::uint32_t secondary = 0; secondary < secondaryCount; ++secondary) {
                const float along = 0.30f + 0.24f * secondary;
                const float side = (secondary & 1u) == 0u ? 1.0f : -1.0f;
                const float secondaryAngle = angle + side *
                    (0.85f + Random01(seed + ordinal * 19u + secondary) * 0.35f);
                const float secondaryLength =
                    branchLength * (conifer ? 0.48f : willow ? 0.64f : 0.56f) *
                    (1.0f - along * 0.22f);
                const float secondaryStart[3] = {
                    start[0] + (end[0] - start[0]) * along,
                    start[1] + (end[1] - start[1]) * along,
                    start[2] + (end[2] - start[2]) * along};
                const float secondaryEnd[3] = {
                    secondaryStart[0] + std::cos(secondaryAngle) * secondaryLength,
                    secondaryStart[1] +
                        (willow ? -secondaryLength * 0.28f
                         : acacia ? secondaryLength * 0.08f
                         : conifer ? secondaryLength * 0.42f
                                   : secondaryLength * 0.52f),
                    secondaryStart[2] + std::sin(secondaryAngle) * secondaryLength};
                AddCylinder(mesh, secondaryStart, secondaryEnd,
                            palm ? 0.032f : 0.042f, 0.012f,
                            seed + ordinal * 7u + secondary + 1u,
                            trunkColor, lod >= 2 ? 3u : 5u,
                            palm ? 0.045f : 0.064f, 0.22f);
                if (!palm) {
                    const float jointScale = conifer ? 0.36f : 0.46f;
                    AddLeafCluster(
                        mesh, secondaryStart[0] +
                                  (secondaryEnd[0] - secondaryStart[0]) * 0.55f,
                        secondaryStart[1] +
                                  (secondaryEnd[1] - secondaryStart[1]) * 0.55f,
                        secondaryStart[2] +
                                  (secondaryEnd[2] - secondaryStart[2]) * 0.55f,
                        jointScale, 0.92f, branchSeed + secondary * 61u + 31u,
                        conifer, canopyCenterY, species);
                    AddLeafCluster(
                        mesh, secondaryEnd[0], secondaryEnd[1], secondaryEnd[2],
                        jointScale * 1.12f, 0.95f,
                        branchSeed + secondary * 67u + 47u, conifer,
                        canopyCenterY, species);
                }

                if (!palm && lod < 2) {
                    for (std::uint32_t tertiary = 0;
                         tertiary < (lod == 0 ? 2u : 1u); ++tertiary) {
                        const float tertiaryT = 0.38f + 0.32f * tertiary;
                        const float tertiarySide =
                            (tertiary & 1u) == 0u ? 1.0f : -1.0f;
                        const float tertiaryAngle = secondaryAngle +
                            tertiarySide * (0.68f +
                                Random01(seed + ordinal * 23u + tertiary) * 0.42f);
                        const float tertiaryLength = secondaryLength *
                            (0.44f + Random01(seed + ordinal * 29u + tertiary) * 0.12f);
                        const float tertiaryStart[3] = {
                            secondaryStart[0] +
                                (secondaryEnd[0] - secondaryStart[0]) * tertiaryT,
                            secondaryStart[1] +
                                (secondaryEnd[1] - secondaryStart[1]) * tertiaryT,
                            secondaryStart[2] +
                                (secondaryEnd[2] - secondaryStart[2]) * tertiaryT};
                        const float tertiaryEnd[3] = {
                            tertiaryStart[0] + std::cos(tertiaryAngle) * tertiaryLength,
                            tertiaryStart[1] + tertiaryLength * 0.64f,
                            tertiaryStart[2] + std::sin(tertiaryAngle) * tertiaryLength};
                        AddCylinder(mesh, tertiaryStart, tertiaryEnd, 0.038f,
                                    0.008f, seed + ordinal * 31u + tertiary,
                                    trunkColor, 4u, 0.048f, 0.20f);
                        AddLeafCluster(
                            mesh, tertiaryEnd[0], tertiaryEnd[1], tertiaryEnd[2],
                            conifer ? 0.27f : 0.35f, 0.92f,
                            branchSeed + tertiary * 73u + secondary * 83u,
                            conifer, canopyCenterY, species);

                        if (lod == 0) {
                            for (std::uint32_t twig = 0; twig < 2; ++twig) {
                                const float twigSide = twig == 0 ? 1.0f : -1.0f;
                                const float twigAngle = tertiaryAngle +
                                    twigSide * (0.82f +
                                        Random01(seed + ordinal * 37u + twig) * 0.35f);
                                const float twigLength = tertiaryLength * 0.46f;
                                const float twigStart[3] = {
                                    tertiaryStart[0] +
                                        (tertiaryEnd[0] - tertiaryStart[0]) * 0.58f,
                                    tertiaryStart[1] +
                                        (tertiaryEnd[1] - tertiaryStart[1]) * 0.58f,
                                    tertiaryStart[2] +
                                        (tertiaryEnd[2] - tertiaryStart[2]) * 0.58f};
                                const float twigEnd[3] = {
                                    twigStart[0] + std::cos(twigAngle) * twigLength,
                                    twigStart[1] + twigLength * 0.58f,
                                    twigStart[2] + std::sin(twigAngle) * twigLength};
                                AddCylinder(mesh, twigStart, twigEnd, 0.014f,
                                            0.003f, seed + ordinal * 41u + twig,
                                            trunkColor, 3u);
                            }
                        }
                    }
                }
            }

            const std::uint32_t leafCount = palm
                ? (lod == 0 ? 12u : (lod == 1 ? 6u : 3u))
                : leavesPerBranch[lod];
            for (std::uint32_t leaf = 0; leaf < leafCount; ++leaf) {
                const float t = 0.45f + 0.55f *
                    Random01(seed + ordinal * 31u + leaf * 7u);
                const float lx = start[0] + (end[0] - start[0]) * t;
                const float ly = start[1] + (end[1] - start[1]) * t;
                const float lz = start[2] + (end[2] - start[2]) * t;
                const float leafShade = 0.72f + Random01(seed + ordinal * 11u + leaf) * 0.42f;
                if (palm) {
                    const float frondLength =
                        (1.4f + Random01(seed + ordinal * 23u + leaf) * 0.7f) *
                        1.8f;
                    AddLeafCard(mesh, lx, ly, lz, 0.40f, frondLength,
                                angle + (Random01(seed + leaf * 13u) - 0.5f) * 1.0f,
                                leafShade, canopyCenterY,
                                (seed + ordinal * 7u + leaf) % 64u);
                } else {
                    const float clusterScale = cypress ? 0.54f
                                               : pine ? 0.65f
                                               : willow ? 1.05f
                                               : acacia ? 1.04f
                                               : broadleaf || species == TreeSpecies::Oak
                                                     ? 0.94f : 0.78f;
                    AddLeafCluster(mesh, lx, ly, lz, clusterScale, leafShade,
                                   seed + ordinal * 101u + leaf * 17u,
                                   conifer, canopyCenterY, species);
                }
            }
            ++ordinal;
        }
    }

    if (!palm) {
        const auto crownCenter = trunkCenterAt(canopyCenterT);
        const std::uint32_t clusterCount =
            lod == 0 ? 72u : (lod == 1 ? 30u : 8u);
        const float crownRadiusX = conifer ? (pine ? 1.65f : 1.30f)
                                   : willow ? 2.8f
                                   : acacia ? 2.7f
                                   : liveOak ? 3.5f : 2.45f;
        const float crownRadiusZ = crownRadiusX *
            (0.82f + Random01(seed + 107u) * 0.32f);
        const float crownRadiusY = treeHeight *
            (acacia ? 0.18f : conifer ? 0.27f : liveOak ? 0.30f : 0.25f);
        for (std::uint32_t cluster = 0; cluster < clusterCount; ++cluster) {
            const std::uint32_t clusterSeed = seed + cluster * 97u + 211u;
            const float vertical = Random01(clusterSeed + 3u) * 2.0f - 1.0f;
            const float angle = Random01(clusterSeed + 7u) * 2.0f * Pi;
            const float radius = 0.48f + Random01(clusterSeed + 11u) * 0.52f;
            const float horizontal = std::sqrt(
                std::max(0.0f, 1.0f - vertical * vertical)) * radius;
            const float x = crownCenter[0] +
                std::cos(angle) * crownRadiusX * horizontal;
            const float y = crownCenter[1] + vertical * crownRadiusY;
            const float z = crownCenter[2] +
                std::sin(angle) * crownRadiusZ * horizontal;
            const float scale = (0.68f + Random01(clusterSeed + 17u) * 0.42f) *
                                (conifer ? 0.82f : 1.0f);
            const float shade = 0.76f + Random01(clusterSeed + 23u) * 0.42f;
            AddLeafCluster(mesh, x, y, z, scale, shade, clusterSeed,
                           conifer, canopyCenterY, species);
        }
    }
    return mesh;
}

WindSwayParams ProceduralTreeGenerator::ComputeWindSwayParams(
    TreeSpecies species, std::uint32_t seed) noexcept {
    WindSwayParams params;
    switch (species) {
        case TreeSpecies::Oak:
            params = {0.45f, 0.12f, 0.0f, 0.9f};
            break;
        case TreeSpecies::Pine:
            params = {0.55f, 0.15f, 0.0f, 1.1f};
            break;
        case TreeSpecies::Palm:
            params = {0.35f, 0.25f, 0.0f, 0.7f};
            break;
        case TreeSpecies::Broadleaf:
            params = {0.50f, 0.10f, 0.0f, 1.0f};
            break;
        case TreeSpecies::Cypress:
            params = {0.40f, 0.08f, 0.0f, 0.8f};
            break;
        case TreeSpecies::Willow:
            params = {0.30f, 0.30f, 0.0f, 0.6f};
            break;
        case TreeSpecies::Acacia:
            params = {0.60f, 0.18f, 0.0f, 1.2f};
            break;
        case TreeSpecies::Birch:
            params = {0.65f, 0.20f, 0.0f, 1.3f};
            break;
        case TreeSpecies::LiveOak:
            params = {0.35f, 0.08f, 0.0f, 0.7f};
            break;
        default:
            params = {0.5f, 0.1f, 0.0f, 1.0f};
            break;
    }
    // Add deterministic per-instance variation
    params.phase = Random01(seed) * 2.0f * Pi;
    params.frequency *= 0.85f + Random01(seed + 1u) * 0.3f;
    params.amplitude *= 0.85f + Random01(seed + 2u) * 0.3f;
    params.speed *= 0.9f + Random01(seed + 3u) * 0.2f;
    return params;
}

} // namespace ag3d::world::foliage

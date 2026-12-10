#include "LPPE.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

bool ShouldBuildLPPE(uint64_t triangleCount)
{
    return triangleCount >= 500;
}
#include <tuple>

namespace {

struct SimplifiedGeometry {
    std::vector<VertexLayout> vertices;
    std::vector<uint32_t> indices;
    float maxError = 0.0f;
};

struct VertexKey {
    int64_t x, y, z, u, v, nx, ny, nz, r, g, b, a;
    bool operator==(const VertexKey& other) const {
        return x == other.x && y == other.y && z == other.z &&
               u == other.u && v == other.v && nx == other.nx &&
               ny == other.ny && nz == other.nz && r == other.r &&
               g == other.g && b == other.b && a == other.a;
    }
};

struct VertexKeyHash {
    size_t operator()(const VertexKey& key) const {
        size_t hash = 0;
        const int64_t values[] = {key.x, key.y, key.z, key.u, key.v, key.nx,
                                  key.ny, key.nz, key.r, key.g, key.b, key.a};
        for (const int64_t value : values) {
            hash ^= std::hash<int64_t>{}(value) + 0x9e3779b9u +
                    (hash << 6) + (hash >> 2);
        }
        return hash;
    }
};

struct TriangleKey {
    std::array<uint32_t, 3> indices;
    bool operator==(const TriangleKey& other) const {
        return indices == other.indices;
    }
};

struct TriangleKeyHash {
    size_t operator()(const TriangleKey& key) const {
        size_t hash = std::hash<uint32_t>{}(key.indices[0]);
        hash ^= std::hash<uint32_t>{}(key.indices[1]) + 0x9e3779b9u +
                (hash << 6) + (hash >> 2);
        hash ^= std::hash<uint32_t>{}(key.indices[2]) + 0x9e3779b9u +
                (hash << 6) + (hash >> 2);
        return hash;
    }
};

struct VertexAccumulator {
    Vec3 position{};
    Vec3 normal{};
    Vec3 tangent{};
    Vec2 texCoord{};
    Vec4 color{0.0f, 0.0f, 0.0f, 0.0f};
    uint32_t count = 0;
};

Vec3 Add(Vec3 a, Vec3 b) { return Vec3(a.x + b.x, a.y + b.y, a.z + b.z); }
Vec3 Subtract(Vec3 a, Vec3 b) { return Vec3(a.x - b.x, a.y - b.y, a.z - b.z); }
Vec3 Multiply(Vec3 a, float scale) { return Vec3(a.x * scale, a.y * scale, a.z * scale); }
float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float Length(Vec3 value) { return std::sqrt(std::max(0.0f, Dot(value, value))); }
Vec3 NormalizeOr(Vec3 value, Vec3 fallback) {
    const float length = Length(value);
    return length > 1.0e-6f ? Multiply(value, 1.0f / length) : fallback;
}
bool IsFinite(Vec3 value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}
int64_t Quantize(float value, float step) {
    const long double quantized = std::floor(static_cast<long double>(value) / step);
    if (!std::isfinite(quantized) ||
        quantized < static_cast<long double>(std::numeric_limits<int64_t>::min()) ||
        quantized > static_cast<long double>(std::numeric_limits<int64_t>::max())) {
        throw std::out_of_range("LPPE vertex coordinate exceeds supported quantization range");
    }
    return static_cast<int64_t>(quantized);
}

SimplifiedGeometry Simplify(
    const SubMesh& source, float voxelSize, bool keepSource,
    size_t maxUniqueVertices = std::numeric_limits<size_t>::max(),
    bool coarseAttributes = false)
{
    SimplifiedGeometry result;
    const size_t indexCount = source.cpuIndices.empty()
        ? source.cpuVertices.size()
        : source.cpuIndices.size();
    if (indexCount % 3 != 0) {
        throw std::invalid_argument("LPPE source mesh index count must be divisible by 3");
    }
    if (source.cpuVertices.empty()) {
        return result;
    }

    Vec3 min = source.cpuVertices.front().position;
    Vec3 max = min;
    for (const VertexLayout& vertex : source.cpuVertices) {
        if (!IsFinite(vertex.position) || !IsFinite(vertex.normal) ||
            !IsFinite(vertex.tangent) || !std::isfinite(vertex.texCoord.u) ||
            !std::isfinite(vertex.texCoord.v) ||
            !std::isfinite(vertex.color.x) || !std::isfinite(vertex.color.y) ||
            !std::isfinite(vertex.color.z) || !std::isfinite(vertex.color.w)) {
            throw std::invalid_argument("LPPE source mesh contains non-finite vertex data");
        }
        min.x = std::min(min.x, vertex.position.x);
        min.y = std::min(min.y, vertex.position.y);
        min.z = std::min(min.z, vertex.position.z);
        max.x = std::max(max.x, vertex.position.x);
        max.y = std::max(max.y, vertex.position.y);
        max.z = std::max(max.z, vertex.position.z);
    }

    if (keepSource || voxelSize <= 0.0f) {
        result.vertices = source.cpuVertices;
        result.indices.reserve(indexCount);
        for (size_t i = 0; i < indexCount; ++i) {
            const uint32_t index = source.cpuIndices.empty()
                ? static_cast<uint32_t>(i)
                : source.cpuIndices[i];
            if (index >= source.cpuVertices.size()) {
                throw std::out_of_range("LPPE source mesh contains an invalid vertex index");
            }
            result.indices.push_back(index);
        }
        return result;
    }

    const float uvStep = std::max(
        voxelSize / std::max(Length(Subtract(max, min)), 1.0e-6f) *
            (coarseAttributes ? 2.0f : 1.0f),
        1.0e-5f);
    std::unordered_map<VertexKey, uint32_t, VertexKeyHash> vertexMap;
    vertexMap.reserve(std::min(source.cpuVertices.size(), maxUniqueVertices));
    std::vector<VertexAccumulator> accumulators;
    accumulators.reserve(std::min(source.cpuVertices.size(), maxUniqueVertices));
    std::vector<uint32_t> remapped(source.cpuVertices.size());

    for (size_t i = 0; i < source.cpuVertices.size(); ++i) {
        const VertexLayout& vertex = source.cpuVertices[i];
        const VertexKey key{
            Quantize(vertex.position.x, voxelSize),
            Quantize(vertex.position.y, voxelSize),
            Quantize(vertex.position.z, voxelSize),
            Quantize(vertex.texCoord.u, uvStep),
            Quantize(vertex.texCoord.v, uvStep),
            Quantize(vertex.normal.x, coarseAttributes ? 0.5f : 0.25f),
            Quantize(vertex.normal.y, coarseAttributes ? 0.5f : 0.25f),
            Quantize(vertex.normal.z, coarseAttributes ? 0.5f : 0.25f),
            Quantize(vertex.color.x, coarseAttributes ? 0.25f : 0.05f),
            Quantize(vertex.color.y, coarseAttributes ? 0.25f : 0.05f),
            Quantize(vertex.color.z, coarseAttributes ? 0.25f : 0.05f),
            Quantize(vertex.color.w, coarseAttributes ? 0.25f : 0.05f)
        };
        auto found = vertexMap.find(key);
        if (found == vertexMap.end()) {
            if (accumulators.size() >= maxUniqueVertices) {
                throw std::length_error("LPPE large-mesh LOD exceeded its vertex-memory budget");
            }
            found = vertexMap.emplace(
                key, static_cast<uint32_t>(accumulators.size())).first;
            accumulators.push_back({});
        }
        const uint32_t mappedIndex = found->second;
        VertexAccumulator& accumulator = accumulators[mappedIndex];
        accumulator.position = Add(accumulator.position, vertex.position);
        accumulator.normal = Add(accumulator.normal, vertex.normal);
        accumulator.tangent = Add(accumulator.tangent, vertex.tangent);
        accumulator.texCoord.u += vertex.texCoord.u;
        accumulator.texCoord.v += vertex.texCoord.v;
        accumulator.color.x += vertex.color.x;
        accumulator.color.y += vertex.color.y;
        accumulator.color.z += vertex.color.z;
        accumulator.color.w += vertex.color.w;
        ++accumulator.count;
        remapped[i] = mappedIndex;
    }

    result.vertices.reserve(accumulators.size());
    for (const VertexAccumulator& accumulator : accumulators) {
        VertexLayout vertex{};
        const float inverseCount = 1.0f / static_cast<float>(accumulator.count);
        vertex.position = Multiply(accumulator.position, inverseCount);
        vertex.normal = NormalizeOr(Multiply(accumulator.normal, inverseCount), Vec3(0, 1, 0));
        vertex.tangent = NormalizeOr(Multiply(accumulator.tangent, inverseCount), Vec3(1, 0, 0));
        vertex.texCoord.u = accumulator.texCoord.u * inverseCount;
        vertex.texCoord.v = accumulator.texCoord.v * inverseCount;
        vertex.color.x = accumulator.color.x * inverseCount;
        vertex.color.y = accumulator.color.y * inverseCount;
        vertex.color.z = accumulator.color.z * inverseCount;
        vertex.color.w = accumulator.color.w * inverseCount;
        result.vertices.push_back(vertex);
    }
    for (size_t i = 0; i < source.cpuVertices.size(); ++i) {
        result.maxError = std::max(result.maxError, Length(Subtract(
            source.cpuVertices[i].position, result.vertices[remapped[i]].position)));
    }

    result.indices.reserve(indexCount);
    std::unordered_set<TriangleKey, TriangleKeyHash> seenTriangles;
    seenTriangles.reserve(indexCount / 3);
    for (size_t i = 0; i < indexCount; i += 3) {
        uint32_t sourceIndices[3];
        for (size_t corner = 0; corner < 3; ++corner) {
            sourceIndices[corner] = source.cpuIndices.empty()
                ? static_cast<uint32_t>(i + corner)
                : source.cpuIndices[i + corner];
            if (sourceIndices[corner] >= source.cpuVertices.size()) {
                throw std::out_of_range("LPPE source mesh contains an invalid vertex index");
            }
        }

        const uint32_t a = remapped[sourceIndices[0]];
        const uint32_t b = remapped[sourceIndices[1]];
        const uint32_t c = remapped[sourceIndices[2]];
        if (a == b || b == c || c == a) {
            const Vec3 p0 = source.cpuVertices[sourceIndices[0]].position;
            const Vec3 p1 = source.cpuVertices[sourceIndices[1]].position;
            const Vec3 p2 = source.cpuVertices[sourceIndices[2]].position;
            result.maxError = std::max(result.maxError, Length(Subtract(p0, p1)));
            result.maxError = std::max(result.maxError, Length(Subtract(p1, p2)));
            result.maxError = std::max(result.maxError, Length(Subtract(p2, p0)));
            continue;
        }
        TriangleKey face{{a, b, c}};
        std::sort(face.indices.begin(), face.indices.end());
        if (!seenTriangles.emplace(face).second) {
            continue;
        }
        result.indices.insert(result.indices.end(), {a, b, c});
    }

    return result;
}

SimplifiedGeometry BuildLargeMeshLOD(const SubMesh& source)
{
    constexpr size_t maxUniqueVertices = 250000;
    const size_t indexCount = source.cpuIndices.empty()
        ? source.cpuVertices.size() : source.cpuIndices.size();
    if (indexCount / 3 < 500) {
        return Simplify(source, 0.0f, true);
    }

    Vec3 boundsMin = source.cpuVertices.front().position;
    Vec3 boundsMax = boundsMin;
    for (const VertexLayout& vertex : source.cpuVertices) {
        if (!IsFinite(vertex.position)) {
            throw std::invalid_argument("LPPE source mesh contains non-finite vertex data");
        }
        boundsMin.x = std::min(boundsMin.x, vertex.position.x);
        boundsMin.y = std::min(boundsMin.y, vertex.position.y);
        boundsMin.z = std::min(boundsMin.z, vertex.position.z);
        boundsMax.x = std::max(boundsMax.x, vertex.position.x);
        boundsMax.y = std::max(boundsMax.y, vertex.position.y);
        boundsMax.z = std::max(boundsMax.z, vertex.position.z);
    }
    const float diagonal = std::max(Length(Subtract(boundsMax, boundsMin)), 1.0e-6f);
    const size_t sourceTriangleCount = indexCount / 3;
    for (const float voxelFraction : {0.004f, 0.008f, 0.016f}) {
        try {
            SimplifiedGeometry geometry = Simplify(
                source, diagonal * voxelFraction, false,
                maxUniqueVertices, true);
            if (geometry.indices.size() / 3 < sourceTriangleCount) {
                return geometry;
            }
        } catch (const std::length_error&) {
            continue;
        }
    }
    throw std::runtime_error(
        "LPPE could not produce a reduced LOD within the large-mesh memory budget");
}

void AppendClusters(LPPEMesh& mesh, const SimplifiedGeometry& geometry,
                    uint32_t lodLevel, uint16_t materialId, uint32_t triangleLimit)
{
    const size_t triangleCount = geometry.indices.size() / 3;
    if (triangleCount == 0) {
        return;
    }
    if (triangleCount > std::numeric_limits<uint32_t>::max()) {
        throw std::invalid_argument("LPPE triangle count exceeds supported cluster indexing");
    }

    struct TriangleCenter {
        uint32_t triangleIndex;
        Vec3 position;
    };
    std::vector<TriangleCenter> centers;
    centers.reserve(triangleCount);
    for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
        const uint32_t i0 = geometry.indices[triangle * 3];
        const uint32_t i1 = geometry.indices[triangle * 3 + 1];
        const uint32_t i2 = geometry.indices[triangle * 3 + 2];
        centers.push_back({
            static_cast<uint32_t>(triangle),
            Multiply(Add(Add(geometry.vertices[i0].position,
                             geometry.vertices[i1].position),
                         geometry.vertices[i2].position),
                     1.0f / 3.0f)
        });
    }

    std::vector<uint32_t> order(triangleCount);
    std::iota(order.begin(), order.end(), 0u);
    std::vector<std::pair<size_t, size_t>> ranges;
    std::function<void(size_t, size_t)> splitRange =
        [&](size_t begin, size_t end) {
            if (end - begin <= triangleLimit) {
                ranges.emplace_back(begin, end);
                return;
            }

            Vec3 minimum = centers[order[begin]].position;
            Vec3 maximum = minimum;
            for (size_t i = begin + 1; i < end; ++i) {
                const Vec3 point = centers[order[i]].position;
                minimum.x = std::min(minimum.x, point.x);
                minimum.y = std::min(minimum.y, point.y);
                minimum.z = std::min(minimum.z, point.z);
                maximum.x = std::max(maximum.x, point.x);
                maximum.y = std::max(maximum.y, point.y);
                maximum.z = std::max(maximum.z, point.z);
            }

            const float extentX = maximum.x - minimum.x;
            const float extentY = maximum.y - minimum.y;
            const float extentZ = maximum.z - minimum.z;
            const int axis = extentY > extentX && extentY >= extentZ ? 1 :
                             extentZ > extentX && extentZ > extentY ? 2 : 0;
            const size_t middle = begin + (end - begin) / 2;
            const auto coordinate = [axis](Vec3 point) {
                return axis == 0 ? point.x : (axis == 1 ? point.y : point.z);
            };
            std::nth_element(order.begin() + begin, order.begin() + middle,
                             order.begin() + end,
                [&](uint32_t a, uint32_t b) {
                    const float ca = coordinate(centers[a].position);
                    const float cb = coordinate(centers[b].position);
                    return ca == cb ? centers[a].triangleIndex <
                                          centers[b].triangleIndex
                                    : ca < cb;
                });
            splitRange(begin, middle);
            splitRange(middle, end);
        };
    splitRange(0, triangleCount);

    for (const auto& range : ranges) {
        const size_t firstTriangle = range.first;
        const size_t endTriangle = range.second;
        LPPECluster cluster{};
        cluster.vertexOffset = static_cast<uint32_t>(mesh.vertices.size());
        cluster.indexOffset = static_cast<uint32_t>(mesh.indices.size());
        cluster.lodLevel = lodLevel;
        cluster.materialID = materialId;
        cluster.maxGeometricError = geometry.maxError;

        bool hasBounds = false;
        std::unordered_map<uint32_t, uint32_t> clusterVertices;
        clusterVertices.reserve((endTriangle - firstTriangle) * 3);
        for (size_t triangle = firstTriangle; triangle < endTriangle; ++triangle) {
            const size_t sourceTriangle = centers[order[triangle]].triangleIndex;
            const uint32_t sourceIndices[3] = {
                geometry.indices[sourceTriangle * 3],
                geometry.indices[sourceTriangle * 3 + 1],
                geometry.indices[sourceTriangle * 3 + 2]
            };
            Vec3 trianglePositions[3];
            for (size_t corner = 0; corner < 3; ++corner) {
                const uint32_t sourceIndex = sourceIndices[corner];
                auto vertex = clusterVertices.find(sourceIndex);
                if (vertex == clusterVertices.end()) {
                    const uint32_t meshIndex =
                        static_cast<uint32_t>(mesh.vertices.size());
                    mesh.vertices.push_back(geometry.vertices[sourceIndex]);
                    vertex = clusterVertices.emplace(sourceIndex, meshIndex).first;
                }
                mesh.indices.push_back(vertex->second);
                const VertexLayout& vertexData = geometry.vertices[sourceIndex];
                trianglePositions[corner] = vertexData.position;

                if (!hasBounds) {
                    cluster.bounds.min = cluster.bounds.max = vertexData.position;
                    hasBounds = true;
                } else {
                    cluster.bounds.min.x = std::min(cluster.bounds.min.x, vertexData.position.x);
                    cluster.bounds.min.y = std::min(cluster.bounds.min.y, vertexData.position.y);
                    cluster.bounds.min.z = std::min(cluster.bounds.min.z, vertexData.position.z);
                    cluster.bounds.max.x = std::max(cluster.bounds.max.x, vertexData.position.x);
                    cluster.bounds.max.y = std::max(cluster.bounds.max.y, vertexData.position.y);
                    cluster.bounds.max.z = std::max(cluster.bounds.max.z, vertexData.position.z);
                }
            }
            cluster.maxEdgeLength = std::max(cluster.maxEdgeLength,
                Length(Subtract(trianglePositions[0], trianglePositions[1])));
            cluster.maxEdgeLength = std::max(cluster.maxEdgeLength,
                Length(Subtract(trianglePositions[1], trianglePositions[2])));
            cluster.maxEdgeLength = std::max(cluster.maxEdgeLength,
                Length(Subtract(trianglePositions[2], trianglePositions[0])));
        }

        cluster.vertexCount = static_cast<uint32_t>(mesh.vertices.size()) - cluster.vertexOffset;
        cluster.indexCount = static_cast<uint32_t>(mesh.indices.size()) - cluster.indexOffset;
        mesh.clusters.push_back(cluster);
    }
}

} // namespace

uint32_t LPPEMesh::SelectLevel(float distance, float verticalFovRadians,
                               float viewportHeight, float maxErrorPixels) const
{
    if (levels.empty()) {
        return 0;
    }
    if (!std::isfinite(distance) || !std::isfinite(verticalFovRadians) ||
        !std::isfinite(viewportHeight) || !std::isfinite(maxErrorPixels) ||
        distance <= 0.0f || verticalFovRadians <= 0.0f ||
        verticalFovRadians >= 3.14159265f || viewportHeight <= 0.0f ||
        maxErrorPixels < 0.0f) {
        throw std::invalid_argument("LPPE LOD selection requires valid camera and pixel-budget values");
    }

    const float pixelsPerWorldUnit =
        viewportHeight / (2.0f * std::tan(verticalFovRadians * 0.5f) * distance);
    uint32_t selectedLevel = 0;
    for (uint32_t level = 1; level < levels.size(); ++level) {
        if (levels[level].maxGeometricError * pixelsPerWorldUnit <= maxErrorPixels) {
            selectedLevel = level;
        }
    }
    return selectedLevel;
}

namespace {
std::shared_ptr<LPPEMesh> BuildFromSubMeshes(
    const std::vector<const SubMesh*>& subMeshes, const std::string& meshId,
    const LPPEBuildSettings& settings);
}

std::shared_ptr<LPPEMesh> LPPEBuilder::BuildFromModelHierarchy(
    const ModelHierarchy& hierarchy, const LPPEBuildSettings& settings)
{
    std::vector<const SubMesh*> subMeshes;
    subMeshes.reserve(hierarchy.subMeshes.size());
    for (const SubMesh& subMesh : hierarchy.subMeshes) {
        subMeshes.push_back(&subMesh);
    }
    return BuildFromSubMeshes(subMeshes, hierarchy.name, settings);
}

std::shared_ptr<LPPEMesh> LPPEBuilder::BuildFromSubMesh(
    const SubMesh& subMesh, const std::string& meshId,
    const LPPEBuildSettings& settings)
{
    return BuildFromSubMeshes(std::vector<const SubMesh*>{&subMesh}, meshId, settings);
}

namespace {
std::shared_ptr<LPPEMesh> BuildFromSubMeshes(
    const std::vector<const SubMesh*>& subMeshes, const std::string& meshId,
    const LPPEBuildSettings& settings)
{
    if (settings.targetTrianglesPerCluster == 0 ||
        settings.maxLODLevels == 0 || settings.maxLODLevels > 16 ||
        !std::isfinite(settings.lodGrowth) || settings.lodGrowth <= 1.0f ||
        !std::isfinite(settings.baseVoxelFraction) || settings.baseVoxelFraction <= 0.0f ||
        !std::isfinite(settings.maxVoxelFraction) ||
        settings.maxVoxelFraction < settings.baseVoxelFraction ||
        settings.maxVoxelFraction > 1.0f) {
        throw std::invalid_argument("LPPE build settings are outside supported limits");
    }

    auto mesh = std::make_shared<LPPEMesh>();
    mesh->meshId = meshId;
    if (subMeshes.empty()) {
        return mesh;
    }

    Vec3 boundsMin{1.0e30f, 1.0e30f, 1.0e30f};
    Vec3 boundsMax{-1.0e30f, -1.0e30f, -1.0e30f};
    bool hasBounds = false;
    uint64_t totalTriangles = 0;
    for (const SubMesh* subMeshPointer : subMeshes) {
        const SubMesh& subMesh = *subMeshPointer;
        const size_t indexCount = subMesh.cpuIndices.empty()
            ? subMesh.cpuVertices.size() : subMesh.cpuIndices.size();
        if (indexCount % 3 != 0) {
            throw std::invalid_argument("LPPE source mesh index count must be divisible by 3");
        }
        for (const uint32_t index : subMesh.cpuIndices) {
            if (index >= subMesh.cpuVertices.size()) {
                throw std::out_of_range("LPPE source mesh contains an invalid vertex index");
            }
        }
        totalTriangles += indexCount / 3;
        for (const VertexLayout& vertex : subMesh.cpuVertices) {
            hasBounds = true;
            boundsMin.x = std::min(boundsMin.x, vertex.position.x);
            boundsMin.y = std::min(boundsMin.y, vertex.position.y);
            boundsMin.z = std::min(boundsMin.z, vertex.position.z);
            boundsMax.x = std::max(boundsMax.x, vertex.position.x);
            boundsMax.y = std::max(boundsMax.y, vertex.position.y);
            boundsMax.z = std::max(boundsMax.z, vertex.position.z);
        }
    }
    if (!hasBounds) {
        return mesh;
    }
    mesh->bounds = {boundsMin, boundsMax};
    const float meshDiagonal = std::max(Length(Subtract(boundsMax, boundsMin)), 1.0e-6f);
    if (!std::isfinite(meshDiagonal)) {
        throw std::invalid_argument("LPPE source mesh bounds exceed supported numeric range");
    }

    if (totalTriangles >= 100000) {
        // (v22 fix: do NOT push an empty placeholder level here — levels[0]
        // stayed empty and any consumer reading level 0 drew nothing.)
        LPPELevel coarseLevel{};
        coarseLevel.vertexStart = static_cast<uint32_t>(mesh->vertices.size());
        coarseLevel.indexStart = static_cast<uint32_t>(mesh->indices.size());
        coarseLevel.clusterStart = static_cast<uint32_t>(mesh->clusters.size());

        for (size_t subMeshIndex = 0; subMeshIndex < subMeshes.size(); ++subMeshIndex) {
            const SubMesh& subMesh = *subMeshes[subMeshIndex];
            if (subMesh.cpuVertices.empty()) {
                continue;
            }
            if (subMeshIndex > UINT16_MAX) {
                throw std::invalid_argument("LPPE supports at most 65536 material slots");
            }
            SimplifiedGeometry geometry = BuildLargeMeshLOD(subMesh);
            coarseLevel.maxGeometricError = std::max(
                coarseLevel.maxGeometricError, geometry.maxError);
            AppendClusters(*mesh, geometry, 1, static_cast<uint16_t>(subMeshIndex),
                           settings.targetTrianglesPerCluster);
        }

        coarseLevel.clusterCount =
            static_cast<uint32_t>(mesh->clusters.size()) - coarseLevel.clusterStart;
        coarseLevel.vertexCount =
            static_cast<uint32_t>(mesh->vertices.size()) - coarseLevel.vertexStart;
        coarseLevel.indexCount =
            static_cast<uint32_t>(mesh->indices.size()) - coarseLevel.indexStart;
        mesh->levels.push_back(coarseLevel);
        return mesh;
    }

    for (uint32_t lod = 0; lod < settings.maxLODLevels; ++lod) {
        LPPELevel level{};
        level.vertexStart = static_cast<uint32_t>(mesh->vertices.size());
        level.indexStart = static_cast<uint32_t>(mesh->indices.size());
        level.clusterStart = static_cast<uint32_t>(mesh->clusters.size());

        for (size_t subMeshIndex = 0; subMeshIndex < subMeshes.size(); ++subMeshIndex) {
            const SubMesh& subMesh = *subMeshes[subMeshIndex];
            if (subMesh.cpuVertices.empty()) {
                continue;
            }
            if (subMeshIndex > UINT16_MAX) {
                throw std::invalid_argument("LPPE supports at most 65536 material slots");
            }

            const float fraction = lod == 0 ? 0.0f :
                std::min(settings.maxVoxelFraction,
                         settings.baseVoxelFraction * std::pow(settings.lodGrowth, static_cast<float>(lod - 1)));
            SimplifiedGeometry geometry = Simplify(subMesh, meshDiagonal * fraction, lod == 0);
            if (lod > 0) {
                level.maxGeometricError = std::max(level.maxGeometricError, geometry.maxError);
            }
            AppendClusters(*mesh, geometry, lod, static_cast<uint16_t>(subMeshIndex),
                           settings.targetTrianglesPerCluster);
        }

        level.clusterCount = static_cast<uint32_t>(mesh->clusters.size()) - level.clusterStart;
        level.vertexCount = static_cast<uint32_t>(mesh->vertices.size()) - level.vertexStart;
        level.indexCount = static_cast<uint32_t>(mesh->indices.size()) - level.indexStart;
        if (lod > 0 && level.indexCount >= mesh->levels.back().indexCount) {
            mesh->vertices.resize(level.vertexStart);
            mesh->indices.resize(level.indexStart);
            mesh->clusters.resize(level.clusterStart);
            break;
        }
        mesh->levels.push_back(level);
    }

    return mesh;
}
}

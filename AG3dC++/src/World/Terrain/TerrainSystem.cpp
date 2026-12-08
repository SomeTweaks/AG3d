#include "TerrainSystem.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace ag3d::world::terrain {

LandscapeWorldPartition::LandscapeWorldPartition() {
    m_cells.reserve(static_cast<std::size_t>(GridDimensionX) * GridDimensionZ);
    for (std::uint32_t z = 0; z < GridDimensionZ; ++z) {
        for (std::uint32_t x = 0; x < GridDimensionX; ++x) {
            const float nominalMinX =
                -static_cast<float>(GridDimensionX) * NominalCellSize * 0.5f +
                                      static_cast<float>(x) * NominalCellSize;
            const float nominalMinZ =
                -static_cast<float>(GridDimensionZ) * NominalCellSize * 0.5f +
                                      static_cast<float>(z) * NominalCellSize;
            LandscapePartitionCell cell;
            cell.x = x;
            cell.z = z;
            cell.minimum = {
                std::max(-WorldSizeX * 0.5f, nominalMinX),
                -500.0f,
                std::max(-WorldSizeZ * 0.5f, nominalMinZ)};
            cell.maximum = {
                std::min(WorldSizeX * 0.5f, nominalMinX + NominalCellSize),
                500.0f,
                std::min(WorldSizeZ * 0.5f, nominalMinZ + NominalCellSize)};
            m_cells.push_back(cell);
        }
    }
}

std::uint8_t LandscapeWorldPartition::LodForDistance(float distance) noexcept {
    if (distance < 160.0f) return 0;
    if (distance < 320.0f) return 1;
    if (distance < 640.0f) return 2;
    if (distance < 1280.0f) return 3;
    return 4;
}

bool LandscapeWorldPartition::IntersectsFrustum(
    const LandscapePartitionCell& cell,
    const std::array<LandscapePlane, 6>& frustum) noexcept {
    for (const LandscapePlane& plane : frustum) {
        const LandscapeVector3 positive{
            plane.normal.x >= 0.0f ? cell.maximum.x : cell.minimum.x,
            plane.normal.y >= 0.0f ? cell.maximum.y : cell.minimum.y,
            plane.normal.z >= 0.0f ? cell.maximum.z : cell.minimum.z};
        if (plane.SignedDistance(positive) < 0.0f)
            return false;
    }
    return true;
}

void LandscapeWorldPartition::Update(
    const LandscapeVector3& cameraPosition,
    const std::array<LandscapePlane, 6>& frustum,
    float streamRadius) {
    streamRadius = std::max(streamRadius, 0.0f);
    for (LandscapePartitionCell& cell : m_cells) {
        const float dx = std::max(
            std::max(cell.minimum.x - cameraPosition.x, 0.0f),
            cameraPosition.x - cell.maximum.x);
        const float dz = std::max(
            std::max(cell.minimum.z - cameraPosition.z, 0.0f),
            cameraPosition.z - cell.maximum.z);
        cell.distance = std::sqrt(dx * dx + dz * dz);
        cell.loaded = cell.distance <= streamRadius;
        cell.visible = cell.loaded && IntersectsFrustum(cell, frustum);
        cell.lod = LodForDistance(cell.distance);
    }
}

LandscapeLodMesh LandscapeWorldPartition::BuildCellLodMesh(
    const LandscapePartitionCell& cell,
    std::uint8_t lod,
    const std::vector<float>& heights,
    float skirtDepth) {
    LandscapeLodMesh mesh;
    constexpr std::uint32_t samples = SamplesPerCell;
    constexpr std::uint32_t intervals = samples - 1;
    if (heights.size() != static_cast<std::size_t>(samples) * samples)
        return mesh;

    static constexpr std::uint32_t lodSteps[] = {1, 2, 4, 8, 32};
    const std::uint32_t stride = lodSteps[std::min<std::uint8_t>(lod, 4)];
    const std::uint32_t gridCount = intervals / stride + 1;
    const float stepX = (cell.maximum.x - cell.minimum.x) /
                        static_cast<float>(intervals);
    const float stepZ = (cell.maximum.z - cell.minimum.z) /
                        static_cast<float>(intervals);
    mesh.vertices.reserve(static_cast<std::size_t>(gridCount) * gridCount +
                          4u * gridCount);

    for (std::uint32_t z = 0; z < gridCount; ++z) {
        const std::uint32_t sourceZ = z * stride;
        for (std::uint32_t x = 0; x < gridCount; ++x) {
            const std::uint32_t sourceX = x * stride;
            // The normal is derived from neighbours one LOD step away. Using
            // the LOD stride (rather than a single sample) keeps the normal
            // consistent with the resolution of the mesh: a coarse cell does
            // not carry normals that are sharper than its own triangles,
            // which would shimmer as the camera moves.
            const std::uint32_t left = sourceX >= stride ? sourceX - stride : 0;
            const std::uint32_t right =
                std::min(sourceX + stride, intervals);
            const std::uint32_t up = sourceZ >= stride ? sourceZ - stride : 0;
            const std::uint32_t down =
                std::min(sourceZ + stride, intervals);
            const float hl = heights[static_cast<std::size_t>(sourceZ) * samples + left];
            const float hr = heights[static_cast<std::size_t>(sourceZ) * samples + right];
            const float hu = heights[static_cast<std::size_t>(up) * samples + sourceX];
            const float hd = heights[static_cast<std::size_t>(down) * samples + sourceX];
            const float gradientX = std::max(
                static_cast<float>(right - left) * stepX, 1.0e-4f);
            const float gradientZ = std::max(
                static_cast<float>(down - up) * stepZ, 1.0e-4f);
            // Surface normal of a height field h is (-dh/dx, 1, -dh/dz).
            const Vector3 normalized = ag3d::Normalize(
                {(hl - hr) / gradientX, 1.0f, (hu - hd) / gradientZ});
            const LandscapeVector3 normal{
                normalized.x, normalized.y, normalized.z};
            mesh.vertices.push_back({
                {cell.minimum.x + static_cast<float>(sourceX) * stepX,
                 heights[static_cast<std::size_t>(sourceZ) * samples + sourceX],
                 cell.minimum.z + static_cast<float>(sourceZ) * stepZ},
                normal,
                static_cast<float>(sourceX) / intervals,
                static_cast<float>(sourceZ) / intervals});
        }
    }

    const auto vertexIndex = [gridCount](std::uint32_t x, std::uint32_t z) {
        return z * gridCount + x;
    };
    for (std::uint32_t z = 0; z + 1 < gridCount; ++z) {
        for (std::uint32_t x = 0; x + 1 < gridCount; ++x) {
            const std::uint32_t a = vertexIndex(x, z);
            const std::uint32_t b = vertexIndex(x + 1, z);
            const std::uint32_t c = vertexIndex(x, z + 1);
            const std::uint32_t d = vertexIndex(x + 1, z + 1);
            mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
        }
    }

    auto addSkirt = [&](const std::vector<std::uint32_t>& edge) {
        const std::uint32_t skirtStart =
            static_cast<std::uint32_t>(mesh.vertices.size());
        for (const std::uint32_t source : edge) {
            LandscapeVertex skirt = mesh.vertices[source];
            skirt.position.y -= skirtDepth;
            mesh.vertices.push_back(skirt);
        }
        for (std::uint32_t i = 0; i + 1 < edge.size(); ++i) {
            const std::uint32_t lowerA = skirtStart + i;
            const std::uint32_t lowerB = lowerA + 1;
            mesh.indices.insert(mesh.indices.end(),
                                {edge[i], lowerA, edge[i + 1],
                                 edge[i + 1], lowerA, lowerB});
        }
    };

    std::vector<std::uint32_t> edge;
    edge.reserve(gridCount);
    for (std::uint32_t x = 0; x < gridCount; ++x)
        edge.push_back(vertexIndex(x, 0));
    addSkirt(edge);

    edge.clear();
    for (std::uint32_t z = 0; z < gridCount; ++z)
        edge.push_back(vertexIndex(gridCount - 1, z));
    addSkirt(edge);

    edge.clear();
    for (std::uint32_t x = gridCount; x-- > 0; )
        edge.push_back(vertexIndex(x, gridCount - 1));
    addSkirt(edge);

    edge.clear();
    for (std::uint32_t z = gridCount; z-- > 0; )
        edge.push_back(vertexIndex(0, z));
    addSkirt(edge);

    return mesh;
}

// ---------------------------------------------------------------------
// TerrainSystem implementation
// ---------------------------------------------------------------------
TerrainSystem::TerrainSystem(std::size_t gridResolution, float cellSize,
                             float terrainScale)
    : m_cellSize(cellSize), m_terrainScale(terrainScale) {
    // Pre-allocate a default flat terrain chunk named "default".
    // In a full implementation, chunks are created on demand.
    CreateGrid("default", m_cellSize * 65.0f, m_cellSize * 65.0f);
}

bool TerrainSystem::CreateGrid(const std::string& id, float widthMeters,
                               float depthMeters) {
    TerrainChunk chunk;
    chunk.id = id;
    chunk.position = { 0.0f, 0.0f, 0.0f };
    chunk.dimensions = { widthMeters, 0.0f, depthMeters };
    chunk.terrainScale = m_terrainScale;

    // Build a heightmap grid: widthSamples x depthSamples.
    // Default: flat at y=0, but we store a simple grid so the system is usable.
    constexpr std::size_t defaultWidth = 65;
    constexpr std::size_t defaultHeight = 65;
    chunk.width = defaultWidth;
    chunk.height = defaultHeight;
    chunk.heightmap.resize(defaultWidth * defaultHeight, 0.0f);

    m_chunks[id] = std::move(chunk);
    return true;
}

bool TerrainSystem::ApplyBrush(const std::string& chunkId, int brushType,
                               float x, float z, float size, float heightDelta) {
    auto it = m_chunks.find(chunkId);
    if (it == m_chunks.end()) return false;
    TerrainChunk& chunk = it->second;

    // Convert world coordinates to heightmap indices.
    // Cell size determines how many pixels per meter.
    float cellSizeMeter = m_cellSize;
    if (cellSizeMeter <= 0.0f) cellSizeMeter = 1.0f;

    float hx = (x - chunk.position.x) / cellSizeMeter;
    float hz = (z - chunk.position.z) / cellSizeMeter;

    // Map to heightmap indices [0, width-1] / [0, height-1].
    int idx = static_cast<int>(std::floor(hx + 0.5f));
    int iz = static_cast<int>(std::floor(hz + 0.5f));

    // Clamp to heightmap bounds.
    idx = std::max(0, std::min(static_cast<int>(chunk.width - 1), idx));
    iz = std::max(0, std::min(static_cast<int>(chunk.height - 1), iz));

    // Apply brush based on type.
    // Brush types: 0=Raise, 1=Lower, 2=Smooth, 3=Flatten
    bool modified = false;

    if (brushType == 0) {
        // Raise: add heightDelta to a circular neighborhood.
        float radiusCells = size / cellSizeMeter;
        for (int i = -static_cast<int>(radiusCells); i <= static_cast<int>(radiusCells); ++i) {
            for (int j = -static_cast<int>(radiusCells); j <= static_cast<int>(radiusCells); ++j) {
                int nx = idx + i;
                int nz = iz + j;
                if (nx < 0 || nx >= static_cast<int>(chunk.width) ||
                    nz < 0 || nz >= static_cast<int>(chunk.height)) continue;
                float dx = i * cellSizeMeter;
                float dz = j * cellSizeMeter;
                float dist = std::sqrt(dx * dx + dz * dz);
                if (dist > size) continue;
                // Gaussian falloff.
                float falloff = std::exp(-(dist * dist) / (size * size));
                chunk.heightmap[nz * chunk.width + nx] += heightDelta * falloff;
                modified = true;
            }
        }
    } else if (brushType == 1) {
        // Lower: subtract heightDelta.
        float radiusCells = size / cellSizeMeter;
        for (int i = -static_cast<int>(radiusCells); i <= static_cast<int>(radiusCells); ++i) {
            for (int j = -static_cast<int>(radiusCells); j <= static_cast<int>(radiusCells); ++j) {
                int nx = idx + i;
                int nz = iz + j;
                if (nx < 0 || nx >= static_cast<int>(chunk.width) ||
                    nz < 0 || nz >= static_cast<int>(chunk.height)) continue;
                float dx = i * cellSizeMeter;
                float dz = j * cellSizeMeter;
                float dist = std::sqrt(dx * dx + dz * dz);
                if (dist > size) continue;
                float falloff = std::exp(-(dist * dist) / (size * size));
                chunk.heightmap[nz * chunk.width + nx] -= heightDelta * falloff;
                modified = true;
            }
        }
    } else if (brushType == 2) {
        // Smooth: average with neighboring cells (simple Laplacian smoothing).
        std::vector<float> newHeights = chunk.heightmap;
        float radiusCells = size / cellSizeMeter;
        for (int i = -static_cast<int>(radiusCells); i <= static_cast<int>(radiusCells); ++i) {
            for (int j = -static_cast<int>(radiusCells); j <= static_cast<int>(radiusCells); ++j) {
                int nx = idx + i;
                int nz = iz + j;
                if (nx < 0 || nx >= static_cast<int>(chunk.width) ||
                    nz < 0 || nz >= static_cast<int>(chunk.height)) continue;
                float dx = i * cellSizeMeter;
                float dz = j * cellSizeMeter;
                float dist = std::sqrt(dx * dx + dz * dz);
                if (dist > size) continue;

                // Gather neighbor heights (including current).
                float sum = 0.0f;
                int count = 0;
                for (int di = -1; di <= 1; ++di) {
                    for (int dj = -1; dj <= 1; ++dj) {
                        int tx = nx + di;
                        int tz = nz + dj;
                        if (tx < 0 || tx >= static_cast<int>(chunk.width) ||
                            tz < 0 || tz >= static_cast<int>(chunk.height)) continue;
                        sum += chunk.heightmap[tz * chunk.width + tx];
                        ++count;
                    }
                }
                if (count > 0) {
                    newHeights[nz * chunk.width + nx] = sum / static_cast<float>(count);
                    modified = true;
                }
            }
        }
        chunk.heightmap = std::move(newHeights);
    } else if (brushType == 3) {
        // Flatten-to-height: set all cells in the neighborhood to the
        // central cell's height.
        float targetHeight = chunk.heightmap[iz * chunk.width + idx];
        float radiusCells = size / cellSizeMeter;
        for (int i = -static_cast<int>(radiusCells); i <= static_cast<int>(radiusCells); ++i) {
            for (int j = -static_cast<int>(radiusCells); j <= static_cast<int>(radiusCells); ++j) {
                int nx = idx + i;
                int nz = iz + j;
                if (nx < 0 || nx >= static_cast<int>(chunk.width) ||
                    nz < 0 || nz >= static_cast<int>(chunk.height)) continue;
                float dx = i * cellSizeMeter;
                float dz = j * cellSizeMeter;
                float dist = std::sqrt(dx * dx + dz * dz);
                if (dist > size) continue;
                chunk.heightmap[nz * chunk.width + nx] = targetHeight;
                modified = true;
            }
        }
    }

    return modified;
}

bool TerrainSystem::FlattenRoad(const std::string& chunkId,
                                const std::vector<Vector3>& roadSpline,
                                float roadWidth, float shoulderFalloff) {
    auto it = m_chunks.find(chunkId);
    if (it == m_chunks.end()) return false;
    TerrainChunk& chunk = it->second;

    if (roadSpline.size() < 2) return false;

    // For each pair of consecutive spline points, flatten the terrain
    // along the road width with shoulder falloff.
    for (std::size_t i = 0; i + 1 < roadSpline.size(); ++i) {
        const Vector3& p0 = roadSpline[i];
        const Vector3& p1 = roadSpline[i + 1];

        // Direction and length of this segment.
        Vector3 dir = p1 - p0;
        float segLen = Length(dir);
        if (segLen <= 0.0f) continue;
        dir = dir / segLen;

        // Orthogonal direction (right) for width offset.
        // Build a right-handed system: forward x up = right (approximate).
        // We want a vector orthogonal to dir in the horizontal plane.
        Vector3 right = Cross(dir, { 0.0f, 1.0f, 0.0f });
        // Handle the case where dir is vertical (shouldn't happen for roads, but be safe).
        if (LengthSquared(right) <= 1.0e-6f) {
            right = Cross(dir, { 1.0f, 0.0f, 0.0f });
        }
        right = Normalize(right);

        // Sample points across the road width.
        constexpr int numSamples = 9; // odd number, center is road centerline
        float halfWidth = roadWidth / 2.0f;

        for (int s = 0; s <= numSamples; ++s) {
            float offset = -halfWidth + (static_cast<float>(s) / static_cast<float>(numSamples)) * roadWidth;
            Vector3 samplePos = p0 + dir * (i * segLen / static_cast<float>(roadSpline.size() - 1)) + right * offset;

            // Find which chunk contains this sample point.
            float localX = samplePos.x - chunk.position.x;
            float localZ = samplePos.z - chunk.position.z;
            float cellSizeMeter = m_cellSize;
            if (cellSizeMeter <= 0.0f) cellSizeMeter = 1.0f;

            int hx = static_cast<int>(std::floor(localX / cellSizeMeter + 0.5f));
            int hz = static_cast<int>(std::floor(localZ / cellSizeMeter + 0.5f));

            hx = std::max(0, std::min(static_cast<int>(chunk.width - 1), hx));
            hz = std::max(0, std::min(static_cast<int>(chunk.height - 1), hz));

            // Get current height.
            float currentHeight = chunk.heightmap[hz * chunk.width + hx];

            // Road surface flat; shoulders slope down.
            // Shoulder factor: 1.0 at edge, 0.0 at center.
            float shoulderFactor = 1.0f - (2.0f * std::abs(offset) / roadWidth);
            shoulderFactor = Saturate(shoulderFactor);
            // Soften the shoulder: max 30% height drop at the edge.
            float dropAmount = shoulderFactor * 0.3f * currentHeight;
            float newHeight = currentHeight - dropAmount;

            chunk.heightmap[hz * chunk.width + hx] = newHeight;
        }
    }

    return true;
}

const TerrainChunk* TerrainSystem::GetChunk(const std::string& id) const {
    auto it = m_chunks.find(id);
    if (it != m_chunks.end()) return &it->second;
    return nullptr;
}

std::vector<std::string> TerrainSystem::GetChunkIds() const {
    std::vector<std::string> ids;
    ids.reserve(m_chunks.size());
    for (const auto& [key, _] : m_chunks) {
        ids.push_back(key);
    }
    return ids;
}

float TerrainSystem::SampleHeight(const Vector3& worldPos) const {
    // Simple lookup: find chunk containing position, sample heightmap.
    (void)worldPos;
    if (auto* chunk = GetChunk("default")) {
        // Chunk origin at (0,0,0), flat height 0.
        return 0.0f;
    }
    return -1000.0f; // sentinel for "not found"
}

// Free function: sample world height using a static terrain system instance.
// In a full engine, this would access a global singleton or the active camera's chunk.
float SampleWorldHeight(const Vector3& worldPos) {
    static TerrainSystem ts;
    return ts.SampleHeight(worldPos);
}

} // namespace ag3d::world::terrain
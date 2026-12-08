#pragma once

#include "../../Core/Math/AGMath.h"
#include "LandscapeWorldPartition.h"

#include <string>
#include <vector>
#include <map>
#include <unordered_map>

namespace ag3d::world::terrain {

// Terrain chunk data.
struct TerrainChunk {
    std::string id;                  // Unique chunk identifier (grid coordinate)
    Vector3 position;                // World position (lower-left corner)
    Vector3 dimensions;              // Size in X, Y (height), Z
    std::vector<float> heightmap;    // Height values [width * height]
    std::size_t width;               // Number of sample points across X
    std::size_t height;              // Number of sample points across Z
    float terrainScale;              // Scale factor applied to heightmap
};

// Terrain system: chunked world-partition terrain with LOD, brushes, and spline road flattening.
class TerrainSystem final {
public:
    explicit TerrainSystem(std::size_t gridResolution = 256,
                           float cellSize = 50.0f,
                           float terrainScale = 1.0f);

    // Create a new flat terrain grid.
    bool CreateGrid(const std::string& id, float widthMeters, float depthMeters);

    // Brush operations on a chunk (Raise/Lower/Smooth/Flatten).
    bool ApplyBrush(const std::string& chunkId, int brushType,
                    float x, float z, float size, float heightDelta);

    // Spline road auto-flattening: conform terrain along a procedural spline.
    bool FlattenRoad(const std::string& chunkId,
                     const std::vector<Vector3>& roadSpline,
                     float roadWidth, float shoulderFalloff);

    // Get chunk (const).
    [[nodiscard]] const TerrainChunk* GetChunk(const std::string& id) const;

    // Get all chunk IDs.
    [[nodiscard]] std::vector<std::string> GetChunkIds() const;

    // Height at world position (with chunk lookup).
    [[nodiscard]] float SampleHeight(const Vector3& worldPos) const;

    // Height at local chunk coordinate.
    [[nodiscard]] float SampleHeightLocal(const TerrainChunk& chunk,
                                          float localX, float localZ) const;

    // Get the terrain scale factor.
    [[nodiscard]] float GetTerrainScale() const { return m_terrainScale; }

private:
    float m_cellSize;
    float m_terrainScale;
    std::map<std::string, TerrainChunk> m_chunks;
};

// ---------------------------------------------------------------------
// Height sampling (heightmap-based, for culling/LOD).
// ---------------------------------------------------------------------
// Sample the height at a world position across all active chunks.
// Returns the highest valid height found.
float SampleWorldHeight(const Vector3& worldPos);

// ---------------------------------------------------------------------
// Terrain chunk LOD and culling helpers (CPU-side broad phase).
// ---------------------------------------------------------------------
// Return the chunk ID containing the given world position, or empty string.
std::string GetChunkIdForPosition(const Vector3& worldPos);

// ---------------------------------------------------------------------
// Coastline & pier builder (lightweight, spline-based).
// ---------------------------------------------------------------------
struct CoastlineSegment {
    Vector3 start, end;      // segment world endpoints
    float sandWidth;         // sand transition strip width
    float foamHeight;        // foam line height above water
    std::vector<Vector3> pierPositions; // spaced pier placement points
};
std::vector<CoastlineSegment> BuildCoastline(const std::vector<Vector3>& shorelineSpline,
                                            float sandStripWidth,
                                            float foamHeight,
                                            float pierSpacing,
                                            uint32_t pierType); // index into a prefab library

} // namespace ag3d::world::terrain
// =============================================================================
//  v22/BridgeGenerator.h
//  AG3D — deterministic overpass / bridge mesh generator (agent C, v22)
//
//  Builds a grade-separated bridge deck between two road endpoints:
//    * continuous deck surface (top, bottom, side skirts) as one watertight
//      station list [ approach ramp | main span | exit ramp ],
//    * parapet railings with LOD0 posting,
//    * pylons (beam girder) or towers + stay cables (cable stayed),
//    * approach ramps descending to grade 0 at a bounded gradient.
//
//  Height continuity: the deck centreline is
//      y(t) = lerp(y0, y1, t) + camber * 4 * t * (1 - t),   t in [0, 1]
//  so y(0) == start height and y(1) == end height EXACTLY, and the midspan
//  height is raised to the requested clearance above grade when needed.
//
//  Conventions (match BuildingGenerator / engine):
//    * Y-up, LEFT-HANDED, CLOCKWISE front-face winding
//      (D3D12 default: FrontCounterClockwise = FALSE, CullMode = BACK).
//    * WORLD-space output. BridgeVertex is 48 bytes, same layout as
//      BuildingVertex; UVs in meters for fixed-texel tiling.
//    * yaw is radians around +Y, forward = (sin yaw, 0, cos yaw).
//    * 100% deterministic: DeterministicRng / HashCombine only.
// =============================================================================

#pragma once

#include "src/Core/Math/AGMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::pcg::v22 {

// -----------------------------------------------------------------------------
//  Public constants
// -----------------------------------------------------------------------------
inline constexpr float kBridgeRailingHeight   = 1.1f;
inline constexpr float kBridgeRailingThickness = 0.22f;

// -----------------------------------------------------------------------------
//  Vertex / mesh (48-byte convention identical to BuildingVertex)
// -----------------------------------------------------------------------------
struct BridgeVertex {
    float pos[3];
    float normal[3];
    float uv[2];
    float color[4];  // RGB = material tint, A = material slot (engine slot IDs)
};
static_assert(sizeof(BridgeVertex) == 48, "BridgeVertex must be tightly packed 48 bytes");

struct BridgeMeshData {
    using VertexType = BridgeVertex;
    std::vector<BridgeVertex>   vertices;
    std::vector<std::uint32_t>  indices;

    void        Clear() { vertices.clear(); indices.clear(); }
    std::size_t TriangleCount() const { return indices.size() / 3; }
    bool        Empty() const { return indices.empty(); }
};

enum class BridgeStyle : std::uint8_t { BeamGirder = 0, CableStayed = 1 };
enum class BridgeLOD : std::uint8_t { LOD0 = 0, LOD1 = 1 };

// -----------------------------------------------------------------------------
//  Parameters
// -----------------------------------------------------------------------------
struct BridgeParams {
    float         start[3]       = {0.0f, 6.0f, 0.0f};  // deck centreline endpoint (world)
    float         end[3]         = {60.0f, 7.0f, 0.0f}; // deck centreline endpoint (world)
    float         startYaw       = 0.0f;                // road forward at start
    float         endYaw         = 0.0f;                // road forward at end
    float         deckWidth      = 9.0f;                // clamped [4, 30]
    float         clearance      = 5.2f;                // min midspan height above grade
    float         deckThickness  = 1.1f;                // clamped [0.4, 3]
    std::uint32_t seed           = 5;
    BridgeStyle   style          = BridgeStyle::BeamGirder;
    int           pylons         = 0;                   // 0 = automatic from span length
    bool          railings       = true;
    bool          ramps          = true;                // approach ramps down to grade 0
    float         maxGrade       = 0.08f;               // clamped [0.02, 0.15]
};

// -----------------------------------------------------------------------------
//  Result
// -----------------------------------------------------------------------------
struct BridgeResult {
    BridgeMeshData lod[2];            // [LOD0, LOD1]
    float          length = 0.0f;     // plan length of the main span
    float          camber = 0.0f;
    float          rampStartLength = 0.0f;  // 0 when no start ramp
    float          rampEndLength = 0.0f;    // 0 when no end ramp
    float          startHeight = 0.0f;
    float          endHeight = 0.0f;
    // Clamped endpoints (internal, exposed for hashing / validation).
    float          s0[3] = {0, 0, 0};
    float          s1[3] = {0, 0, 0};
    BridgeParams   params{};

    /// Exact deck centreline point of the MAIN span, t in [0, 1].
    void  SampleCenterline(float t, float out[3]) const;
    /// Deck centreline height of the main span at t (endpoints exact).
    float DeckY(float t) const;
};

// -----------------------------------------------------------------------------
//  Generator
// -----------------------------------------------------------------------------
class BridgeGenerator final {
public:
    /// Deterministic bridge meshes for both LODs.
    static BridgeResult Generate(const BridgeParams& params);
};

}  // namespace ag3d::pcg::v22

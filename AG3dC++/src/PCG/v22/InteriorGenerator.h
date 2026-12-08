// =============================================================================
//  v22/InteriorGenerator.h
//  AG3D — deterministic building interior floor-plan generator (agent C, v22)
//
//  Given a rectangular building footprint, a floor count and a seed, produces
//  a complete interior layout as PURE DATA:
//    * typed rooms (lobby / office / apartment / shop / parking / corridor /
//      stairwell / elevator shaft) stored as XZ rectangles per floor,
//    * a door connectivity graph (every room of a floor reaches every other
//      room of the same floor through the corridor hub),
//    * stair runs between every pair of adjacent floors,
//    * one elevator shaft spanning all floors,
//    * an optional simple quad mesh (slabs, walls with door openings, stair
//      steps) for quick visualisation.
//
//  Conventions (match BuildingGenerator / engine):
//    * Y-up, LEFT-HANDED, CLOCKWISE front-face winding
//      (D3D12 default: FrontCounterClockwise = FALSE, CullMode = BACK).
//    * Coordinates are BUILDING-LOCAL: origin = centre of the footprint at
//      street level (X = width, Z = depth, -Z = front facade). Floor 0 is the
//      (tall) ground floor, negative floor indices are basements.
//    * InteriorVertex is 48 bytes with the same layout as BuildingVertex.
//    * yaw is radians around +Y, forward = (sin yaw, 0, cos yaw).
//    * 100% deterministic: DeterministicRng / HashCombine from AGMath.h only;
//      no <random>, no system time, no renderer includes.
// =============================================================================

#pragma once

#include "src/Core/Math/AGMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::pcg::v22 {

// -----------------------------------------------------------------------------
//  Public constants
// -----------------------------------------------------------------------------
inline constexpr std::uint32_t kInteriorNoRoom           = 0xFFFFFFFFu;  // exterior / invalid
inline constexpr float          kInteriorDoorHeight      = 2.1f;         // personnel doors
inline constexpr float          kInteriorEntranceWidth   = 2.8f;         // lobby entrance (kDoorWidth)
inline constexpr float          kInteriorWallInset       = 0.06f;        // half of the 0.12 m finish thickness

// -----------------------------------------------------------------------------
//  Vertex / mesh (48-byte convention identical to BuildingVertex)
// -----------------------------------------------------------------------------
struct InteriorVertex {
    float pos[3];
    float normal[3];
    float uv[2];
    float color[4];  // RGB = material tint, A = material slot (engine slot IDs)
};
static_assert(sizeof(InteriorVertex) == 48, "InteriorVertex must be tightly packed 48 bytes");

struct InteriorMeshData {
    using VertexType = InteriorVertex;
    std::vector<InteriorVertex> vertices;
    std::vector<std::uint32_t>  indices;

    void        Clear() { vertices.clear(); indices.clear(); }
    std::size_t TriangleCount() const { return indices.size() / 3; }
    bool        Empty() const { return indices.empty(); }
};

// -----------------------------------------------------------------------------
//  Data model
// -----------------------------------------------------------------------------
enum class InteriorRoomType : std::uint8_t {
    Lobby         = 0,
    Office        = 1,
    Apartment     = 2,
    Shop          = 3,
    Parking       = 4,
    Corridor      = 5,
    Stairwell     = 6,
    ElevatorShaft = 7
};

enum class InteriorKind : std::uint8_t {
    Office      = 0,  // offices above ground, retail on the ground floor
    Residential = 1,  // apartments above ground, retail on the ground floor
    MixedUse    = 2   // same as Residential (retail podium + apartments)
};

// One room on one floor. The XZ rectangle is nominal: shared walls between
// adjacent rooms touch exactly (the mesh insets wall planes by
// kInteriorWallInset into each room so coplanar faces never overlap).
struct InteriorRoom {
    std::uint32_t   id = 0;
    InteriorRoomType type = InteriorRoomType::Office;
    std::int32_t    floorIndex = 0;                  // -parkingLevels .. floors-1
    float           minX = 0, minZ = 0, maxX = 0, maxZ = 0;
    float           baseY = 0;                       // floor level of this room
    float           height = 3.2f;                   // clear height of this floor
};

// A doorway. (x, z) is the centre point on the NOMINAL wall line, y the centre
// height. axis 0 = wall runs along X (plane z = const), axis 1 = wall runs
// along Z (plane x = const). yaw faces AWAY from roomA's interior.
struct InteriorDoor {
    std::uint32_t roomA = 0;
    std::uint32_t roomB = kInteriorNoRoom;           // kInteriorNoRoom => exterior door
    float         x = 0, y = 0, z = 0;
    float         width = 1.1f;
    float         height = kInteriorDoorHeight;
    float         yaw = 0.0f;
    std::uint8_t  axis = 0;
    bool          exterior = false;
};

// One stair flight between two adjacent floors (same stairwell XZ on all
// floors; ascent direction alternates per floor). Steps ascend along +/-X.
struct InteriorStairRun {
    std::int32_t fromFloor = 0, toFloor = 1;
    float        baseY = 0, topY = 0;
    float        x = 0;              // leading edge of the first step (local)
    float        z = 0;              // stair centre line (local)
    float        width = 1.2f;       // stair width along Z
    float        runLength = 5.6f;   // total run along X
    float        yaw = 1.57079637f;  // +pi/2 ascends +X, -pi/2 ascends -X
    float        stepRise = 0.16f;
    float        stepRun = 0.28f;    // tread depth
    int          steps = 20;
};

// One elevator shaft spanning every floor (walls are emitted per floor).
struct InteriorElevator {
    float        x = 0, z = 0;       // shaft centre (local)
    float        width = 6.0f, depth = 3.4f;
    std::int32_t bottomFloor = 0;
    std::int32_t topFloor = 0;
};

// -----------------------------------------------------------------------------
//  Parameters
// -----------------------------------------------------------------------------
struct InteriorParams {
    float         footprintWidth    = 24.0f;  // X extent (m), clamped [8, 200]
    float         footprintDepth    = 18.0f;  // Z extent (m), clamped [8, 200]
    int           floors            = 5;      // above-ground floors, clamped [1, 40]
    int           parkingLevels     = 0;      // basement floors, clamped [0, 2]
    std::uint32_t seed              = 1;
    InteriorKind  kind              = InteriorKind::Office;
    float         floorHeight       = 3.2f;   // clamped [2.6, 6]
    float         groundFloorHeight = 4.2f;   // clamped [3.2, 8]
    float         basementHeight    = 3.5f;   // clamped [2.8, 6]
    float         corridorWidth     = 2.8f;   // clamped [2.2, 6]
    bool          emitMesh          = true;
};

// -----------------------------------------------------------------------------
//  Result
// -----------------------------------------------------------------------------
struct InteriorLayout {
    std::vector<InteriorRoom>     rooms;
    std::vector<InteriorDoor>     doors;
    std::vector<InteriorStairRun> stairs;
    std::vector<InteriorElevator> elevators;
    InteriorMeshData              mesh;      // empty when params.emitMesh == false
    int                           floorCount = 0;  // total floors incl. basements
    float                         minHeight = 0;
    float                         maxHeight = 0;
};

// -----------------------------------------------------------------------------
//  Generator
// -----------------------------------------------------------------------------
class InteriorGenerator final {
public:
    /// Deterministic interior layout. Same params + seed => bit-identical output.
    static InteriorLayout Generate(const InteriorParams& params);

    /// Floor line of a floor index (basements negative), matching the engine's
    /// convention: floor 0 sits at y = 0 and uses groundFloorHeight.
    static float FloorBaseY(const InteriorParams& params, int floorIndex);
    /// Clear height of a floor index (ground floor is the tall one).
    static float FloorHeight(const InteriorParams& params, int floorIndex);
};

}  // namespace ag3d::pcg::v22

#pragma once

#include <cstdint>
#include <array>
#include <string>
#include <vector>

namespace ag3d::pcg {

struct CityPoint {
    float x = 0.0f;
    float z = 0.0f;
};

enum class CityRoadType : std::uint8_t {
    Avenue = 0,
    Street = 1,
    Alley = 2,
    Highway = 3,
    Ramp = 4,
    // Pedestrian-only waterfront segment; appended to preserve serialized IDs.
    Promenade = 5
};

enum class CityDistrictType : std::uint8_t {
    DowntownHighRise = 0,
    MidtownShops = 1,
    Industrial = 2,
    Suburban = 3
};

struct CityRoadSegment {
    CityPoint start;
    CityPoint end;
    float width = 4.5f;
    CityRoadType type = CityRoadType::Street;
    float startHeightOffset = 0.0f;
    float endHeightOffset = 0.0f;
    // Traffic topology is explicit and stable for future routing. Lanes are
    // counted in the segment's start->end direction and its reverse.
    std::uint8_t forwardLanes = 1;
    std::uint8_t backwardLanes = 1;
    bool isOneWay = false;
};

struct CityRoadIntersection {
    CityPoint position;
    CityPoint axisUDirection;
    CityPoint axisVDirection;
    float axisUWidth = 4.5f;
    float axisVWidth = 4.5f;
    float elevationOffset = 0.0f;
    CityRoadType axisUType = CityRoadType::Street;
    CityRoadType axisVType = CityRoadType::Street;
};

struct CityLot {
    std::string name;
    std::vector<CityPoint> boundary;
    CityPoint frontDirection;
    CityPoint boundsMinimum;
    CityPoint boundsMaximum;
    CityDistrictType district = CityDistrictType::MidtownShops;
    // v22: deterministic per-lot building placement hint (editor may adopt it
    // instead of re-deriving placement). buildingStyleHint holds an
    // ag3d::DistrictStyle value (kept as uint8 so this header stays decoupled
    // from BuildingGenerator.h).
    std::uint8_t buildingStyleHint = 0;
    CityPoint buildingCenter{0.0f, 0.0f};
    float buildingYaw = 0.0f;
    float buildingFootprintX = 0.0f;
    float buildingFootprintZ = 0.0f;
};

struct TrafficLaneNode {
    CityPoint position;
    std::uint32_t intersectionIndex = 0xffffffffu;
    bool boundary = false;
};

struct TrafficLaneSpline {
    std::uint32_t fromNode = 0xffffffffu;
    std::uint32_t toNode = 0xffffffffu;
    CityRoadType roadType = CityRoadType::Street;
    bool turn = false;
    std::vector<CityPoint> points;
    std::uint8_t laneIndex = 0;
};

enum class RoadTurn : std::uint8_t { Left, Straight, Right };

struct RoadTurnConnection {
    std::uint32_t intersectionIndex = 0xffffffffu;
    std::uint32_t incomingNode = 0xffffffffu;
    std::uint32_t outgoingNode = 0xffffffffu;
    std::uint32_t splineIndex = 0xffffffffu;
    std::uint8_t incomingLane = 0;
    std::uint8_t outgoingLane = 0;
    RoadTurn turn = RoadTurn::Straight;
};

// Compact lane-level graph. `splines` owns geometry; turnConnections lists
// only legal movements and is directly consumable by A* / traffic AI.
struct RoadGraph {
    std::vector<TrafficLaneNode> nodes;
    std::vector<TrafficLaneSpline> splines;
    std::vector<RoadTurnConnection> turnConnections;
};

// Deterministic street dressing (v21, extended v22). Deliberately a plain
// enum so the renderer integration can switch on the enumerators directly.
// `yaw` is radians around +Y (Y-up, left-handed): forward = (sin(yaw), 0,
// cos(yaw)). Positions are world-space XZ.
enum CityStreetPropType {
    Lamppost = 0,
    TrafficLight,
    Bench,
    TrashBin,
    FireHydrant,
    PalmTree,
    ParkedCar,
    // v22 appended prop kinds (legacy IDs unchanged; older renderers simply
    // skip the new enumerators):
    StreetSign = 7,
    Bollard = 8,
    BusShelter = 9,
    Planter = 10,
    CafeUmbrella = 11,
    Mailbox = 12
};

struct CityStreetProp {
    CityPoint position;
    float yaw = 0.0f;
    CityStreetPropType type = CityStreetPropType::Lamppost;
    float scale = 1.0f;
    // 0xffffffffu when the prop is not attached to that element.
    std::uint32_t roadIndex = 0xffffffffu;
    std::uint32_t intersectionIndex = 0xffffffffu;
};

// v22: painted road markings emitted as data alongside streetProps, so the
// renderer / traffic AI can consume center dashes, lane dividers, edge lines,
// crosswalk zebras, stop lines, turn arrows and parking boxes without
// re-deriving them. All positions are world-space XZ, on the road surface.
enum class CityRoadMarkingType : std::uint8_t {
    CenterDash = 0,       // dashed centre line of a two-way road
    LaneDivider = 1,      // dashed divider between same-direction lanes
    EdgeLine = 2,         // solid (chunked) line near the asphalt edge
    CrosswalkStripe = 3,  // one zebra stripe of a pedestrian crossing
    StopLine = 4,         // stop bar before an intersection
    TurnArrowLeft = 5,
    TurnArrowStraight = 6,
    TurnArrowRight = 7,
    ParkingBox = 8        // outline of one kerbside parking slot
};

struct CityRoadMarking {
    CityPoint position;  // centre of the marking, world XZ
    float yaw = 0.0f;    // forward = (sin(yaw), 0, cos(yaw))
    float length = 3.0f; // extent along forward (m)
    float width = 0.12f; // extent across (m)
    CityRoadMarkingType type = CityRoadMarkingType::CenterDash;
    std::uint32_t roadIndex = 0xffffffffu;
    std::uint32_t intersectionIndex = 0xffffffffu;
};

struct CityRoadGridSettings {
    float blockSpacing = 100.0f;
    float angleRadians = 0.0f;
    float lineJitter = 1.0f;
    float sidewalkWidth = 2.0f;
    float shoulderWidth = 5.0f;
    std::uint32_t avenueEvery = 4;
    std::uint32_t lotsPerBlockSide = 3;
    std::uint32_t seed = 1337;
    bool waterfrontPromenade = false;
};

struct CityRoadGrid {
    std::vector<CityRoadSegment> roads;
    std::vector<CityRoadIntersection> intersections;
    std::vector<CityLot> lots;
    std::vector<std::array<CityPoint, 3>> boundaryTriangles;
    std::vector<TrafficLaneNode> trafficLaneNodes;
    std::vector<TrafficLaneSpline> trafficLaneSplines;
    RoadGraph roadGraph;
    // Deterministic street dressing emitted by
    // CityRoadGridGenerator::Generate (lampposts, traffic lights, benches,
    // bins, hydrants, palms, parked cars, signs, bollards, shelters, planters,
    // umbrellas, mailboxes). Bounded to 4096 entries.
    std::vector<CityStreetProp> streetProps;
    // v22: painted markings (dashes, edge lines, crosswalks, stop lines, turn
    // arrows, parking boxes) emitted by Generate. Bounded to 16384 entries.
    // Cleared by RebuildNetworkMetadata like streetProps (derived data owned
    // by Generate).
    std::vector<CityRoadMarking> roadMarkings;
    // Effective values after district-specific clamping. Mesh rebuilds must use
    // these rather than the unclamped UI request so every lot meets a sidewalk.
    float sidewalkWidth = 2.0f;
    float curbHeight = 0.15f;
};

class CityRoadGridGenerator final {
public:
    static bool Generate(const std::vector<CityPoint>& closedBoundary,
                         const CityRoadGridSettings& settings,
                         CityDistrictType district,
                         CityRoadGrid& output, std::string& error);

    static bool GradeTerrain(float terrainWidth, float terrainDepth,
                             std::uint32_t resolution,
                             std::vector<float>& heights,
                             const CityRoadGrid& grid,
                             float shoulderWidth);

    [[nodiscard]] static bool ContainsPoint(
        const std::vector<CityPoint>& polygon, CityPoint point) noexcept;
    static bool RebuildNetworkMetadata(CityRoadGrid& grid);
};

} // namespace ag3d::pcg

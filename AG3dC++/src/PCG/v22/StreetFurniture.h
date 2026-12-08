// =============================================================================
//  v22/StreetFurniture.h
//  AG3D — deterministic street-prop placement along lane splines (agent C, v22)
//
//  Places lampposts, benches, trash bins, hydrants and traffic lights along
//  road lane splines:
//    * lampposts every lamppostSpacing meters, alternating road sides,
//    * benches every benchSpacing meters on one deterministic side per spline,
//      each with a trash bin a fixed offset further along,
//    * hydrants every hydrantSpacing meters on the opposite side,
//    * traffic lights only at spline ends flagged as intersections, facing the
//      oncoming traffic.
//  Clearance rules: props sit roadWidth/2 + sidewalkOffset laterally off the
//  centreline, are never placed inside the intersection clearance zone (except
//  traffic lights) and are kept away from spline corners (kinks) by a
//  visibility margin.
//
//  Conventions (match CityRoadGridGenerator v21/v22 dressing):
//    * positions are WORLD-space XZ, y = road surface height at the prop,
//    * yaw is radians around +Y, forward = (sin yaw, 0, cos yaw),
//    * 100% deterministic: DeterministicRng / HashCombine only.
// =============================================================================

#pragma once

#include "src/Core/Math/AGMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::pcg::v22 {

// -----------------------------------------------------------------------------
//  Data model
// -----------------------------------------------------------------------------
enum class StreetPropKind : std::uint8_t {
    Lamppost    = 0,
    TrafficLight = 1,
    Bench       = 2,
    TrashBin    = 3,
    FireHydrant = 4,
    Bollard     = 5,   // reserved for future placement rules
    Planter     = 6    // reserved for future placement rules
};

struct StreetProp {
    StreetPropKind type = StreetPropKind::Lamppost;
    float        pos[3] = {0.0f, 0.0f, 0.0f};  // world; y = ground/road height
    float        yaw = 0.0f;                   // forward = (sin yaw, 0, cos yaw)
    float        scale = 1.0f;
    std::uint32_t splineIndex = 0;
    float        arcLength = 0.0f;             // distance along the lane spline (m)
};

// Polyline point; y is the road surface height (0 for flat ground).
struct SplinePoint {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

// One lane spline (centreline of the lane band). Flags mark ends that touch an
// intersection; traffic lights are only emitted there.
struct LaneSpline {
    std::vector<SplinePoint> points;      // >= 2 points for placement
    float roadWidth = 7.0f;               // full asphalt width (m)
    bool  startAtIntersection = false;
    bool  endAtIntersection = false;
};

// -----------------------------------------------------------------------------
//  Parameters
// -----------------------------------------------------------------------------
struct StreetFurnitureParams {
    std::uint32_t seed = 99;
    float         lamppostSpacing = 28.0f;       // clamped >= 4
    float         benchSpacing = 44.0f;          // clamped >= 6
    float         hydrantSpacing = 68.0f;        // clamped >= 8
    float         sidewalkOffset = 1.1f;         // clearance beyond the road edge
    float         intersectionClearance = 7.0f;  // no props this close to a flagged end
    std::uint32_t maxPropsPerSpline = 96;
};

// -----------------------------------------------------------------------------
//  Generator
// -----------------------------------------------------------------------------
class StreetFurnitureGenerator final {
public:
    /// Deterministic prop instances for all splines. Never throws, skips
    /// degenerate splines (< 2 points or < 1 m long).
    static std::vector<StreetProp> Generate(
        const std::vector<LaneSpline>& splines,
        const StreetFurnitureParams& params);
};

}  // namespace ag3d::pcg::v22

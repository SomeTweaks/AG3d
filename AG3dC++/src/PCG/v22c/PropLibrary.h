#pragma once

#include "src/Core/Math/AGMath.h"

#include "src/PCG/CityRoadGridGenerator.h"

#include <cstdint>
#include <array>
#include <vector>

namespace ag3d::pcg::v22c {

// -----------------------------------------------------------------------------
// PropCatalogEntry — per‑type footprint, height, lateral clearance, weight.
// -----------------------------------------------------------------------------
struct PropCatalogEntry {
    float footprint;   // base spacing footprint along a spline (metres)
    float height;      // prop vertical height (metres)
    float clearance;   // minimum lateral clearance from lane centreline (metres)
    float weight;      // deterministic priority / density weight
};

// -----------------------------------------------------------------------------
// Catalog of all CityStreetPropType entries. Size must match the enum
// (Lamppost=0 … Mailbox=12).  Access by static_cast<std::size_t>(type).
// -----------------------------------------------------------------------------
constexpr std::array<PropCatalogEntry, 13> PropCatalog = {{
    // Lamppost = 0
    {2.5f, 4.0f, 1.5f, 1.0f},
    // TrafficLight = 1
    {1.2f, 3.5f, 1.0f, 1.0f},
    // Bench = 2
    {1.8f, 1.2f, 0.8f, 1.0f},
    // TrashBin = 3
    {0.6f, 1.0f, 0.5f, 1.0f},
    // FireHydrant = 4
    {0.8f, 2.5f, 0.8f, 1.0f},
    // PalmTree = 5
    {2.0f, 8.0f, 2.0f, 0.8f},
    // ParkedCar = 6
    {3.5f, 1.5f, 1.8f, 1.2f},
    // StreetSign = 7
    {1.5f, 2.0f, 0.7f, 1.0f},
    // Bollard = 8
    {0.8f, 1.0f, 0.5f, 1.0f},
    // BusShelter = 9
    {3.0f, 3.5f, 2.5f, 0.9f},
    // Planter = 10
    {2.5f, 1.2f, 1.5f, 1.0f},
    // CafeUmbrella = 11
    {1.5f, 2.5f, 1.0f, 0.9f},
    // Mailbox = 12
    {0.5f, 1.0f, 0.5f, 1.0f}
}};

// Static assert to guard catalog/enum sync.
struct PropCatalogSizeCheck {
    static_assert(static_cast<std::size_t>(CityStreetPropType::Mailbox) + 1 ==
                      std::size(PropCatalog),
                  "PropCatalog must have an entry for every CityStreetPropType value");
};

// -----------------------------------------------------------------------------
// Placement parameters — all deterministic, seed-driven.
// -----------------------------------------------------------------------------
struct PropPlacementParams {
    std::uint32_t seed = 1337;
    float spacingJitter = 0.5f;      // max jitter distance around ideal spot (m)
    std::uint32_t maxPropsPerSpline = 128;
    float minSpacing = 1.0f;         // minimum centre‑to‑centre spacing (m)
    float maxLateralOffset = 5.0f;   // max absolute lateral offset from centreline (m)
};

// -----------------------------------------------------------------------------
// A single deterministic prop instance.
// -----------------------------------------------------------------------------
struct PlacedProp {
    CityStreetPropType type = CityStreetPropType::Lamppost;
    float position[3] = {0.0f, 0.0f, 0.0f};  // world XZ, y = road surface height
    float yaw = 0.0f;                         // radians around +Y, forward = (sin yaw, 0, cos yaw)
    float scale = 1.0f;
    float arcLength = 0.0f;                   // distance along spline (m), valid for AlongSpline zone
    enum class Zone : std::uint8_t {
        AlongSpline = 0,
        AtIntersectionStart = 1,
        AtIntersectionEnd = 2
    } zone = Zone::AlongSpline;
};

// -----------------------------------------------------------------------------
// Place props along a single lane spline using deterministic RNG.
// The spline is given as a list of CityPoint (XZ), y‑coordinate is assumed to be
// road height supplied separately or derived from the spline's implicit ground plane.
// -----------------------------------------------------------------------------
std::vector<PlacedProp> PlacePropsAlongSpline(
    const std::vector<CityPoint>& splinePoints,
    float roadWidth,
    const PropPlacementParams& params,
    std::uint32_t splineIndex);

// -----------------------------------------------------------------------------
// Place props at an intersection.  Traffic lights go at the flagged ends;
// other prop types are scattered around the intersection perimeter respecting
// clearance zones.  The intersection is described by CityRoadIntersection.
// -----------------------------------------------------------------------------
std::vector<PlacedProp> PlacePropsAtIntersection(
    const CityRoadIntersection& intersection,
    float roadWidth,
    const PropPlacementParams& params,
    std::uint32_t splineIndex);

// -----------------------------------------------------------------------------
// Generate the full street‑prop catalogue for a whole road grid.
// Roads and intersections data comes from CityRoadGridGenerator output.
// -----------------------------------------------------------------------------
std::vector<PlacedProp> GenerateStreetProps(
    const std::vector<CityRoadSegment>& roads,
    const std::vector<CityRoadIntersection>& intersections,
    const CityRoadGridSettings& settings);

} // namespace ag3d::pcg::v22c
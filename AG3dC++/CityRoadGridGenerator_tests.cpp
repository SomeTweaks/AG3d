#include "src/PCG/CityRoadGridGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <vector>

using namespace ag3d::pcg;

static void Require(bool condition) {
    if (!condition)
        std::abort();
}

static float DistanceToPolygon(const std::vector<CityPoint>& polygon,
                               CityPoint point) {
    float best = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const CityPoint a = polygon[i];
        const CityPoint b = polygon[(i + 1) % polygon.size()];
        const float dx = b.x - a.x;
        const float dz = b.z - a.z;
        const float lengthSquared = dx * dx + dz * dz;
        float t = 0.0f;
        if (lengthSquared > 0.0f)
            t = std::clamp(((point.x - a.x) * dx + (point.z - a.z) * dz) /
                               lengthSquared,
                           0.0f, 1.0f);
        const float ex = point.x - (a.x + dx * t);
        const float ez = point.z - (a.z + dz * t);
        best = std::min(best, std::sqrt(ex * ex + ez * ez));
    }
    return best;
}

static bool InsideOrOn(const std::vector<CityPoint>& polygon, CityPoint point) {
    if (CityRoadGridGenerator::ContainsPoint(polygon, point))
        return true;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const CityPoint a = polygon[i];
        const CityPoint b = polygon[(i + 1) % polygon.size()];
        const float dx = b.x - a.x;
        const float dz = b.z - a.z;
        const float cross = dx * (point.z - a.z) - dz * (point.x - a.x);
        const float dot = (point.x - a.x) * dx + (point.z - a.z) * dz;
        if (std::fabs(cross) < 0.01f &&
            dot >= -0.01f && dot <= dx * dx + dz * dz + 0.01f)
            return true;
    }
    return false;
}

int main() {
    const std::vector<CityPoint> boundary{
        {-220.0f, -180.0f}, {220.0f, -180.0f},
        {220.0f, 180.0f}, {-220.0f, 180.0f}};
    CityRoadGridSettings settings;
    settings.blockSpacing = 80.0f;
    settings.lineJitter = 0.0f;

    CityRoadGrid grid;
    std::string error;
    Require(CityRoadGridGenerator::Generate(
        boundary, settings, CityDistrictType::MidtownShops, grid, error));
    Require(!grid.roads.empty());
    Require(!grid.intersections.empty());
    Require(!grid.lots.empty());
    Require(!grid.trafficLaneNodes.empty());
    Require(!grid.trafficLaneSplines.empty());
    bool foundTurnSpline = false;
    for (const TrafficLaneSpline& spline : grid.trafficLaneSplines) {
        Require(spline.fromNode < grid.trafficLaneNodes.size());
        Require(spline.toNode < grid.trafficLaneNodes.size());
        Require(spline.points.size() >= 2);
        Require(spline.points.front().x ==
                grid.trafficLaneNodes[spline.fromNode].position.x);
        Require(spline.points.front().z ==
                grid.trafficLaneNodes[spline.fromNode].position.z);
        Require(spline.points.back().x ==
                grid.trafficLaneNodes[spline.toNode].position.x);
        Require(spline.points.back().z ==
                grid.trafficLaneNodes[spline.toNode].position.z);
        foundTurnSpline |= spline.turn && spline.points.size() > 2;
    }
    Require(foundTurnSpline);

    bool foundAvenue = false;
    bool foundNarrowRoad = false;
    for (const CityRoadSegment& road : grid.roads) {
        Require(CityRoadGridGenerator::ContainsPoint(
                    boundary, {(road.start.x + road.end.x) * 0.5f,
                               (road.start.z + road.end.z) * 0.5f}) ||
                std::fabs(road.start.x - 220.0f) < 0.01f ||
                std::fabs(road.start.x + 220.0f) < 0.01f);
        if (road.type == CityRoadType::Avenue) {
            foundAvenue = true;
            // Wide 4-6 lane asphalt avenue (~14..21 m).
            Require(road.width >= 14.0f && road.width <= 21.0f);
        } else {
            foundNarrowRoad = true;
            Require(std::fabs(road.width - 4.5f) < 0.01f);
        }
    }
    Require(foundAvenue && foundNarrowRoad);
    Require(grid.boundaryTriangles.size() == boundary.size() - 2);
    for (const CityLot& lot : grid.lots) {
        Require(lot.boundary.size() >= 3);
        Require(lot.district == CityDistrictType::MidtownShops);
        Require(std::isfinite(lot.frontDirection.x));
        Require(std::isfinite(lot.boundsMinimum.x));
        Require(lot.boundsMaximum.x >= lot.boundsMinimum.x);
    }
    std::vector<CityPoint> explicitlyClosed = boundary;
    explicitlyClosed.push_back(boundary.front());
    const CityPoint repeatedFirst = explicitlyClosed.front();
    explicitlyClosed.insert(explicitlyClosed.begin() + 1, repeatedFirst);
    CityRoadGrid closedGrid;
    Require(CityRoadGridGenerator::Generate(
        explicitlyClosed, settings, CityDistrictType::Suburban,
        closedGrid, error));
    Require(closedGrid.boundaryTriangles.size() == boundary.size() - 2);

    const std::vector<CityPoint> concaveBoundary{
        {-150.0f, -150.0f}, {150.0f, -150.0f},
        {150.0f, -50.0f}, {-50.0f, -50.0f},
        {-50.0f, 150.0f}, {-150.0f, 150.0f}};
    CityRoadGrid concaveGrid;
    Require(CityRoadGridGenerator::Generate(
        concaveBoundary, settings, CityDistrictType::Industrial,
        concaveGrid, error));
    Require(concaveGrid.boundaryTriangles.size() ==
            concaveBoundary.size() - 2);
    CityRoadGrid repeatedGrid;
    Require(CityRoadGridGenerator::Generate(
        concaveBoundary, settings, CityDistrictType::Industrial,
        repeatedGrid, error));
    Require(repeatedGrid.roads.size() == concaveGrid.roads.size());
    Require(repeatedGrid.lots.size() == concaveGrid.lots.size());
    Require(repeatedGrid.trafficLaneSplines.size() ==
            concaveGrid.trafficLaneSplines.size());
    for (std::size_t i = 0; i < concaveGrid.roads.size(); ++i) {
        Require(concaveGrid.roads[i].start.x == repeatedGrid.roads[i].start.x);
        Require(concaveGrid.roads[i].end.z == repeatedGrid.roads[i].end.z);
    }
    CityRoadGridSettings variedSettings = settings;
    variedSettings.seed += 1u;
    CityRoadGrid variedGrid;
    Require(CityRoadGridGenerator::Generate(
        boundary, variedSettings, CityDistrictType::MidtownShops,
        variedGrid, error));
    bool differentLayout = variedGrid.roads.size() != grid.roads.size();
    for (std::size_t i = 0;
         !differentLayout && i < grid.roads.size(); ++i) {
        differentLayout = grid.roads[i].start.x != variedGrid.roads[i].start.x ||
                          grid.roads[i].start.z != variedGrid.roads[i].start.z;
    }
    Require(differentLayout);
    for (const CityLot& lot : concaveGrid.lots) {
        for (std::size_t i = 0; i < lot.boundary.size(); ++i) {
            const CityPoint a = lot.boundary[i];
            const CityPoint b = lot.boundary[(i + 1) % lot.boundary.size()];
            for (float t : {0.25f, 0.5f, 0.75f}) {
                Require(InsideOrOn(concaveBoundary,
                                   {std::lerp(a.x, b.x, t),
                                    std::lerp(a.z, b.z, t)}));
            }
        }
    }

    const std::vector<CityPoint> bowTie{
        {-20.0f, -20.0f}, {20.0f, 20.0f},
        {-20.0f, 20.0f}, {20.0f, -20.0f}};
    CityRoadGrid invalid;
    Require(!CityRoadGridGenerator::Generate(
        bowTie, settings, CityDistrictType::Industrial, invalid, error));
    Require(!error.empty());
    const std::vector<CityPoint> crossingPolygon{
        {0.0f, 0.0f}, {30.0f, 30.0f}, {0.0f, 30.0f},
        {30.0f, 0.0f}, {40.0f, 20.0f}};
    Require(!CityRoadGridGenerator::Generate(
        crossingPolygon, settings, CityDistrictType::Industrial,
        invalid, error));
    CityRoadGridSettings invalidSettings = settings;
    invalidSettings.blockSpacing =
        std::numeric_limits<float>::quiet_NaN();
    Require(!CityRoadGridGenerator::Generate(
        boundary, invalidSettings, CityDistrictType::Industrial,
        invalid, error));

    CityRoadGrid gradeGrid;
    gradeGrid.roads.push_back(
        {{-8.0f, 0.0f}, {8.0f, 0.0f}, 4.5f, CityRoadType::Street});
    constexpr std::uint32_t resolution = 17;
    std::vector<float> heights(resolution * resolution, 0.0f);
    for (std::uint32_t z = 0; z < resolution; ++z) {
        for (std::uint32_t x = 0; x < resolution; ++x)
            heights[static_cast<std::size_t>(z) * resolution + x] =
                static_cast<float>(z);
    }
    Require(CityRoadGridGenerator::GradeTerrain(
        16.0f, 16.0f, resolution, heights, gradeGrid, 3.0f));
    const std::size_t roadCenter =
        static_cast<std::size_t>(8) * resolution + 8;
    Require(std::fabs(heights[roadCenter] - 8.0f) < 0.01f);
    Require(heights[static_cast<std::size_t>(0) * resolution + 8] == 0.0f);

    CityRoadGrid authoredGrid;
    authoredGrid.roads = {
        {{-20.0f, 0.0f}, {20.0f, 0.0f}, 18.0f,
         CityRoadType::Highway},
        {{0.0f, -20.0f}, {0.0f, 20.0f}, 8.5f,
         CityRoadType::Ramp}};
    Require(CityRoadGridGenerator::RebuildNetworkMetadata(authoredGrid));
    Require(authoredGrid.intersections.size() == 1);
    Require(authoredGrid.intersections[0].axisUType ==
            CityRoadType::Highway);
    Require(authoredGrid.intersections[0].axisVType == CityRoadType::Ramp);
    Require(!authoredGrid.trafficLaneSplines.empty());

    authoredGrid.roads[1].startHeightOffset = 5.0f;
    authoredGrid.roads[1].endHeightOffset = 5.0f;
    Require(CityRoadGridGenerator::RebuildNetworkMetadata(authoredGrid));
    Require(authoredGrid.intersections.empty());

    authoredGrid.roads = {
        {{0.0f, 0.0f}, {10.0f, 0.0f}, 4.5f, CityRoadType::Street},
        {{10.0f, 0.0f}, {10.0f, 10.0f}, 4.5f, CityRoadType::Street}};
    Require(CityRoadGridGenerator::RebuildNetworkMetadata(authoredGrid));
    Require(authoredGrid.intersections.empty());

    // Waterfront esplanade: downtown grids get a promenade ribbon along the
    // boundary, and the effective raised curb height is 0.15 m.
    CityRoadGridSettings promoSettings = settings;
    promoSettings.waterfrontPromenade = true;
    CityRoadGrid promoGrid;
    Require(CityRoadGridGenerator::Generate(
        boundary, promoSettings, CityDistrictType::DowntownHighRise,
        promoGrid, error));
    bool foundPromenade = false;
    for (const CityRoadSegment& road : promoGrid.roads) {
        if (road.type == CityRoadType::Promenade) {
            foundPromenade = true;
            Require(road.width >= 6.0f && road.width <= 12.0f);
        }
    }
    Require(foundPromenade);
    Require(std::fabs(promoGrid.curbHeight - 0.15f) < 1.0e-6f);
    Require(promoGrid.sidewalkWidth == settings.sidewalkWidth);

    // --- v21 street dressing: deterministic props on the sample grid ---
    Require(!grid.streetProps.empty());
    Require(grid.streetProps.size() <= 4096u);
    std::size_t lamppostCount = 0;
    std::size_t trafficLightCount = 0;
    std::size_t parkedCarCount = 0;
    std::size_t palmCount = 0;
    std::size_t benchCount = 0;
    std::size_t trashBinCount = 0;
    std::size_t hydrantCount = 0;
    std::size_t streetSignCount = 0;
    std::size_t bollardCount = 0;
    std::size_t busShelterCount = 0;
    std::size_t planterCount = 0;
    std::size_t cafeUmbrellaCount = 0;
    std::size_t mailboxCount = 0;
    for (const CityStreetProp& prop : grid.streetProps) {
        Require(std::isfinite(prop.position.x));
        Require(std::isfinite(prop.position.z));
        Require(std::isfinite(prop.yaw));
        Require(std::isfinite(prop.scale) && prop.scale > 0.0f);
        Require(static_cast<unsigned>(prop.type) <=
                static_cast<unsigned>(CityStreetPropType::Mailbox));
        if (prop.roadIndex != 0xffffffffu)
            Require(prop.roadIndex < grid.roads.size());
        if (prop.intersectionIndex != 0xffffffffu)
            Require(prop.intersectionIndex < grid.intersections.size());
        // Within or near the city boundary.
        Require(CityRoadGridGenerator::ContainsPoint(boundary,
                                                     prop.position) ||
                DistanceToPolygon(boundary, prop.position) <= 2.0f);
        switch (prop.type) {
            case CityStreetPropType::Lamppost:
                ++lamppostCount;
                break;
            case CityStreetPropType::TrafficLight:
                ++trafficLightCount;
                break;
            case CityStreetPropType::ParkedCar: {
                ++parkedCarCount;
                // Never blocking an intersection: >= 5 m from every center.
                for (const CityRoadIntersection& intersection :
                     grid.intersections) {
                    const float dx =
                        prop.position.x - intersection.position.x;
                    const float dz =
                        prop.position.z - intersection.position.z;
                    Require(dx * dx + dz * dz >= 25.0f);
                }
                break;
            }
            case CityStreetPropType::PalmTree:
                ++palmCount;
                break;
            case CityStreetPropType::Bench:
                ++benchCount;
                break;
            case CityStreetPropType::TrashBin:
                ++trashBinCount;
                break;
            case CityStreetPropType::FireHydrant:
                ++hydrantCount;
                break;
            case CityStreetPropType::StreetSign:
                ++streetSignCount;
                break;
            case CityStreetPropType::Bollard:
                ++bollardCount;
                break;
            case CityStreetPropType::BusShelter:
                ++busShelterCount;
                break;
            case CityStreetPropType::Planter:
                ++planterCount;
                break;
            case CityStreetPropType::CafeUmbrella:
                ++cafeUmbrellaCount;
                break;
            case CityStreetPropType::Mailbox:
                ++mailboxCount;
                break;
            default:
                break;
        }
    }
    Require(lamppostCount > 0);
    Require(trafficLightCount > 0);
    Require(parkedCarCount > 0);
    Require(palmCount > 0); // midtown lots
    // New v22 prop types should also appear (at least some of them)
    Require(benchCount + trashBinCount + hydrantCount + streetSignCount +
            bollardCount + busShelterCount + planterCount + cafeUmbrellaCount +
            mailboxCount > 0);

    // The waterfront grid gets palms along the promenade ribbon.
    std::size_t promoPalmCount = 0;
    for (const CityStreetProp& prop : promoGrid.streetProps)
        if (prop.type == CityStreetPropType::PalmTree)
            ++promoPalmCount;
    Require(!promoGrid.streetProps.empty());
    Require(promoPalmCount > 0);

    // Deterministic across two Generate calls with identical inputs.
    CityRoadGrid gridAgain;
    Require(CityRoadGridGenerator::Generate(
        boundary, settings, CityDistrictType::MidtownShops, gridAgain,
        error));
    Require(gridAgain.streetProps.size() == grid.streetProps.size());
    for (std::size_t i = 0; i < grid.streetProps.size(); ++i) {
        const CityStreetProp& a = grid.streetProps[i];
        const CityStreetProp& b = gridAgain.streetProps[i];
        Require(a.position.x == b.position.x);
        Require(a.position.z == b.position.z);
        Require(a.yaw == b.yaw);
        Require(a.type == b.type);
        Require(a.scale == b.scale);
        Require(a.roadIndex == b.roadIndex);
        Require(a.intersectionIndex == b.intersectionIndex);
    }

    // --- v22: lot building placement hints ---
    for (const CityLot& lot : grid.lots) {
        Require(std::isfinite(lot.buildingCenter.x));
        Require(std::isfinite(lot.buildingCenter.z));
        Require(std::isfinite(lot.buildingYaw));
        Require(lot.buildingFootprintX >= 6.0f);
        Require(lot.buildingFootprintZ >= 6.0f);
        Require(lot.buildingStyleHint != 0);
    }

    // --- v22: intersection curb fillets & crossing markings ---
    Require(!grid.roadMarkings.empty());
    Require(grid.roadMarkings.size() <= 16384u);
    std::size_t edgeLineCount = 0;
    std::size_t crosswalkCount = 0;
    std::size_t stopLineCount = 0;
    std::size_t centerDashCount = 0;
    std::size_t laneDividerCount = 0;
    std::size_t turnArrowCount = 0;
    std::size_t parkingBoxCount = 0;
    for (const CityRoadMarking& mark : grid.roadMarkings) {
        Require(std::isfinite(mark.position.x));
        Require(std::isfinite(mark.position.z));
        Require(std::isfinite(mark.yaw));
        Require(mark.length > 0.0f);
        Require(mark.width > 0.0f);
        switch (mark.type) {
            case CityRoadMarkingType::EdgeLine:
                ++edgeLineCount;
                break;
            case CityRoadMarkingType::CrosswalkStripe:
                ++crosswalkCount;
                break;
            case CityRoadMarkingType::StopLine:
                ++stopLineCount;
                break;
            case CityRoadMarkingType::CenterDash:
                ++centerDashCount;
                break;
            case CityRoadMarkingType::LaneDivider:
                ++laneDividerCount;
                break;
            case CityRoadMarkingType::TurnArrowLeft:
            case CityRoadMarkingType::TurnArrowStraight:
            case CityRoadMarkingType::TurnArrowRight:
                ++turnArrowCount;
                break;
            case CityRoadMarkingType::ParkingBox:
                ++parkingBoxCount;
                break;
            default:
                break;
        }
    }
    Require(edgeLineCount > 0);       // curb fillets + road edge lines
    Require(crosswalkCount > 0);      // zebra crossings
    Require(stopLineCount > 0);       // stop bars
    Require(centerDashCount > 0);     // center dashes on two-way roads
    Require(laneDividerCount > 0);    // lane dividers on multi-lane roads
    Require(turnArrowCount > 0);      // turn arrows at avenue intersections
    Require(parkingBoxCount > 0);     // parking boxes on streets

    // Waterfront grid also gets intersection detail.
    Require(!promoGrid.roadMarkings.empty());

    return 0;
}

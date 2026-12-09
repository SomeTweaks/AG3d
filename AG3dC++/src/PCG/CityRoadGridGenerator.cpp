#include "CityRoadGridGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>

namespace ag3d::pcg {
namespace {

constexpr float kEpsilon = 1.0e-4f;
constexpr float kMinimumLotArea = 100.0f;
constexpr std::size_t kMaximumGeneratedLots = 250000;

// Street-dressing tuning (v21, extended v22). All placements are pure functions of the
// grid plus Hash01(seed ^ salt), so Generate stays bit-deterministic.
constexpr float kLamppostSpacing = 22.0f;          // 18-25 m range, avg ~22 m
constexpr float kLamppostJitter = 3.0f;            // ±3 m jitter for 18-25 m effective spacing
constexpr float kSidewalkPropSpacing = 30.0f;      // benches/bins/hydrants/signs/bollards/planters/umbrellas/mailboxes
constexpr float kParkedCarSpacing = 8.5f;          // slightly tighter parking
constexpr float kPromenadePalmSpacing = 18.0f;
constexpr float kCenterDashLength = 3.0f;          // center dash segment length
constexpr float kCenterDashGap = 6.0f;             // gap between center dashes
constexpr float kLaneDividerLength = 3.0f;
constexpr float kLaneDividerGap = 9.0f;
constexpr float kEdgeLineChunkLength = 10.0f;      // solid edge line chunked for LOD
constexpr float kEdgeLineGap = 2.0f;
constexpr float kParkingBoxLength = 6.0f;          // standard parking slot
constexpr float kParkingBoxWidth = 2.5f;
constexpr float kParkingBoxGap = 0.5f;
// Parked cars must keep >= 6 m from every intersection center so they never
// block crossings (tests assert >= 5 m).
constexpr float kCarIntersectionClearance = 6.0f;
constexpr float kCornerPropClearance = 3.0f;
constexpr float kCornerMargin = 0.8f;
constexpr float kTurnArrowOffset = 12.0f;          // distance from intersection for turn arrows
constexpr float kTurnArrowLength = 4.0f;
constexpr float kTurnArrowWidth = 2.0f;
constexpr std::size_t kMaximumStreetProps = 4096;
constexpr std::size_t kMaximumRoadMarkings = 16384;
constexpr std::uint32_t kNoIndex = 0xffffffffu;

// Forward declarations for functions used before definition.
bool IsPedestrianRoadType(CityRoadType type);

struct Bounds {
    float minimumX = std::numeric_limits<float>::max();
    float minimumZ = std::numeric_limits<float>::max();
    float maximumX = std::numeric_limits<float>::lowest();
    float maximumZ = std::numeric_limits<float>::lowest();
};

struct GridLine {
    float position = 0.0f;
    float width = 4.5f;
    CityRoadType type = CityRoadType::Street;
};

float Cross(CityPoint a, CityPoint b) {
    return a.x * b.z - a.z * b.x;
}

CityPoint Add(CityPoint a, CityPoint b) {
    return {a.x + b.x, a.z + b.z};
}

CityPoint Subtract(CityPoint a, CityPoint b) {
    return {a.x - b.x, a.z - b.z};
}

CityPoint Scale(CityPoint value, float scale) {
    return {value.x * scale, value.z * scale};
}

float Dot(CityPoint a, CityPoint b) {
    return a.x * b.x + a.z * b.z;
}

float LengthSquared(CityPoint value) {
    return Dot(value, value);
}

float Hash01(int value, std::uint32_t seed) {
    std::uint32_t hash = static_cast<std::uint32_t>(value) ^ seed;
    hash ^= hash >> 16;
    hash *= 0x7feb352du;
    hash ^= hash >> 15;
    hash *= 0x846ca68bu;
    hash ^= hash >> 16;
    return static_cast<float>(hash & 0x00ffffffu) /
           static_cast<float>(0x01000000u);
}

int PositiveModulo(int value, int divisor) {
    const int remainder = value % divisor;
    return remainder < 0 ? remainder + divisor : remainder;
}

CityRoadType TypeForLine(int index, std::uint32_t avenueEvery) {
    if (PositiveModulo(index, static_cast<int>(avenueEvery)) == 0)
        return CityRoadType::Avenue;
    if (PositiveModulo(index, 2) == 0)
        return CityRoadType::Street;
    return CityRoadType::Alley;
}

float WidthForType(CityRoadType type) {
    switch (type) {
        // Wide multi-lane asphalt avenue: 4-6 lanes at ~3.5 m + shoulders.
        case CityRoadType::Avenue: return 18.0f;
        case CityRoadType::Highway: return 24.0f;
        case CityRoadType::Ramp: return 8.5f;
        // Seawall promenade: broad pedestrian esplanade ribbon.
        case CityRoadType::Promenade: return 8.0f;
        case CityRoadType::Street:
        case CityRoadType::Alley:
            return 4.5f;
    }
    return 4.5f;
}

CityPoint ToLocal(CityPoint point, CityPoint origin,
                  CityPoint axisU, CityPoint axisV) {
    const CityPoint relative = Subtract(point, origin);
    return {Dot(relative, axisU), Dot(relative, axisV)};
}

CityPoint ToWorld(CityPoint point, CityPoint origin,
                  CityPoint axisU, CityPoint axisV) {
    return Add(origin, Add(Scale(axisU, point.x), Scale(axisV, point.z)));
}

float PolygonArea(const std::vector<CityPoint>& polygon) {
    float twiceArea = 0.0f;
    for (std::size_t i = 0; i < polygon.size(); ++i)
        twiceArea += Cross(polygon[i], polygon[(i + 1) % polygon.size()]);
    return 0.5f * twiceArea;
}

bool SegmentsIntersect(CityPoint a, CityPoint b, CityPoint c, CityPoint d) {
    const CityPoint ab = Subtract(b, a);
    const CityPoint cd = Subtract(d, c);
    const CityPoint ac = Subtract(c, a);
    const float abC = Cross(ab, ac);
    const float abD = Cross(ab, Subtract(d, a));
    const float cdA = Cross(cd, Subtract(a, c));
    const float cdB = Cross(cd, Subtract(b, c));
    const auto within = [](float value, float minimum, float maximum) {
        return value >= minimum - kEpsilon && value <= maximum + kEpsilon;
    };
    if (std::fabs(abC) <= kEpsilon &&
        within(c.x, std::min(a.x, b.x), std::max(a.x, b.x)) &&
        within(c.z, std::min(a.z, b.z), std::max(a.z, b.z)))
        return true;
    if (std::fabs(abD) <= kEpsilon &&
        within(d.x, std::min(a.x, b.x), std::max(a.x, b.x)) &&
        within(d.z, std::min(a.z, b.z), std::max(a.z, b.z)))
        return true;
    if (std::fabs(cdA) <= kEpsilon &&
        within(a.x, std::min(c.x, d.x), std::max(c.x, d.x)) &&
        within(a.z, std::min(c.z, d.z), std::max(c.z, d.z)))
        return true;
    if (std::fabs(cdB) <= kEpsilon &&
        within(b.x, std::min(c.x, d.x), std::max(c.x, d.x)) &&
        within(b.z, std::min(c.z, d.z), std::max(c.z, d.z)))
        return true;
    return ((abC > 0.0f) != (abD > 0.0f)) &&
           ((cdA > 0.0f) != (cdB > 0.0f));
}

bool IsSimplePolygon(const std::vector<CityPoint>& polygon) {
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const std::size_t iNext = (i + 1) % polygon.size();
        for (std::size_t j = i + 1; j < polygon.size(); ++j) {
            const std::size_t jNext = (j + 1) % polygon.size();
            if (i == j || iNext == j || jNext == i)
                continue;
            if (SegmentsIntersect(polygon[i], polygon[iNext],
                                  polygon[j], polygon[jNext]))
                return false;
        }
    }
    return true;
}

bool PointOnSegment(CityPoint point, CityPoint a, CityPoint b) {
    const CityPoint edge = Subtract(b, a);
    const CityPoint relative = Subtract(point, a);
    if (std::fabs(Cross(edge, relative)) > 1.0e-3f)
        return false;
    const float projection = Dot(relative, edge);
    return projection >= -kEpsilon &&
           projection <= LengthSquared(edge) + kEpsilon;
}

bool ContainsPointOrBoundary(const std::vector<CityPoint>& polygon,
                             CityPoint point) {
    if (CityRoadGridGenerator::ContainsPoint(polygon, point))
        return true;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        if (PointOnSegment(point, polygon[i],
                           polygon[(i + 1) % polygon.size()]))
            return true;
    }
    return false;
}

bool PointInTriangle(CityPoint point, CityPoint a, CityPoint b, CityPoint c) {
    const float ab = Cross(Subtract(b, a), Subtract(point, a));
    const float bc = Cross(Subtract(c, b), Subtract(point, b));
    const float ca = Cross(Subtract(a, c), Subtract(point, c));
    return ab >= -kEpsilon && bc >= -kEpsilon && ca >= -kEpsilon;
}

bool TriangulatePolygon(const std::vector<CityPoint>& polygon,
                        std::vector<std::array<CityPoint, 3>>& triangles) {
    std::vector<std::size_t> remaining(polygon.size());
    for (std::size_t i = 0; i < remaining.size(); ++i)
        remaining[i] = i;
    while (remaining.size() > 3) {
        bool clippedEar = false;
        for (std::size_t i = 0; i < remaining.size(); ++i) {
            const std::size_t previous =
                remaining[(i + remaining.size() - 1) % remaining.size()];
            const std::size_t current = remaining[i];
            const std::size_t next =
                remaining[(i + 1) % remaining.size()];
            const CityPoint a = polygon[previous];
            const CityPoint b = polygon[current];
            const CityPoint c = polygon[next];
            if (Cross(Subtract(b, a), Subtract(c, b)) <= kEpsilon)
                continue;
            bool containsVertex = false;
            for (const std::size_t candidate : remaining) {
                if (candidate == previous || candidate == current ||
                    candidate == next)
                    continue;
                if (PointInTriangle(polygon[candidate], a, b, c)) {
                    containsVertex = true;
                    break;
                }
            }
            if (containsVertex)
                continue;
            triangles.push_back({a, b, c});
            remaining.erase(remaining.begin() +
                            static_cast<std::ptrdiff_t>(i));
            clippedEar = true;
            break;
        }
        if (!clippedEar)
            return false;
    }
    if (remaining.size() == 3)
        triangles.push_back({polygon[remaining[0]], polygon[remaining[1]],
                             polygon[remaining[2]]});
    return !triangles.empty();
}

bool ClipLine(const std::vector<CityPoint>& polygon, float fixedCoordinate,
              bool vertical, std::vector<std::pair<float, float>>& intervals) {
    std::vector<float> crossings;
    crossings.reserve(polygon.size());
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const CityPoint a = polygon[i];
        const CityPoint b = polygon[(i + 1) % polygon.size()];
        const float fixedA = vertical ? a.x : a.z;
        const float fixedB = vertical ? b.x : b.z;
        const float varyingA = vertical ? a.z : a.x;
        const float varyingB = vertical ? b.z : b.x;
        const float delta = fixedB - fixedA;
        if (std::fabs(delta) <= kEpsilon)
            continue;
        const float t = (fixedCoordinate - fixedA) / delta;
        if (t >= -kEpsilon && t <= 1.0f + kEpsilon)
            crossings.push_back(varyingA + (varyingB - varyingA) *
                                                std::clamp(t, 0.0f, 1.0f));
    }
    std::sort(crossings.begin(), crossings.end());
    crossings.erase(std::unique(crossings.begin(), crossings.end(),
                                [](float a, float b) {
                                    return std::fabs(a - b) <= kEpsilon;
                                }),
                    crossings.end());
    for (std::size_t i = 0; i + 1 < crossings.size(); ++i) {
        if (crossings[i + 1] - crossings[i] <= kEpsilon)
            continue;
        const float midpoint = (crossings[i] + crossings[i + 1]) * 0.5f;
        const CityPoint sample = vertical
            ? CityPoint{fixedCoordinate, midpoint}
            : CityPoint{midpoint, fixedCoordinate};
        if (CityRoadGridGenerator::ContainsPoint(polygon, sample))
            intervals.emplace_back(crossings[i], crossings[i + 1]);
    }
    return !intervals.empty();
}

enum class ClipSide { MinimumX, MaximumX, MinimumZ, MaximumZ };

bool InsideClip(CityPoint point, ClipSide side, float value) {
    switch (side) {
        case ClipSide::MinimumX: return point.x >= value - kEpsilon;
        case ClipSide::MaximumX: return point.x <= value + kEpsilon;
        case ClipSide::MinimumZ: return point.z >= value - kEpsilon;
        case ClipSide::MaximumZ: return point.z <= value + kEpsilon;
    }
    return false;
}

CityPoint ClipIntersection(CityPoint a, CityPoint b, ClipSide side, float value) {
    const bool clipX = side == ClipSide::MinimumX ||
                       side == ClipSide::MaximumX;
    const float start = clipX ? a.x : a.z;
    const float end = clipX ? b.x : b.z;
    const float delta = end - start;
    if (std::fabs(delta) <= kEpsilon)
        return a;
    const float t = (value - start) / delta;
    return Add(a, Scale(Subtract(b, a), t));
}

std::vector<CityPoint> ClipPolygonToRect(
    const std::vector<CityPoint>& polygon, float minX, float maxX,
    float minZ, float maxZ) {
    std::vector<CityPoint> clipped = polygon;
    const ClipSide sides[] = {ClipSide::MinimumX, ClipSide::MaximumX,
                              ClipSide::MinimumZ, ClipSide::MaximumZ};
    const float values[] = {minX, maxX, minZ, maxZ};
    for (std::size_t sideIndex = 0; sideIndex < 4 && !clipped.empty();
         ++sideIndex) {
        std::vector<CityPoint> next;
        CityPoint previous = clipped.back();
        bool previousInside =
            InsideClip(previous, sides[sideIndex], values[sideIndex]);
        for (const CityPoint current : clipped) {
            const bool currentInside =
                InsideClip(current, sides[sideIndex], values[sideIndex]);
            if (currentInside != previousInside)
                next.push_back(ClipIntersection(
                    previous, current, sides[sideIndex], values[sideIndex]));
            if (currentInside)
                next.push_back(current);
            previous = current;
            previousInside = currentInside;
        }
        clipped = std::move(next);
    }
    return clipped;
}

CityPoint PolygonCentroid(const std::vector<CityPoint>& polygon) {
    float areaTimesSix = 0.0f;
    CityPoint centroid{};
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const CityPoint a = polygon[i];
        const CityPoint b = polygon[(i + 1) % polygon.size()];
        const float cross = Cross(a, b);
        areaTimesSix += cross;
        centroid.x += (a.x + b.x) * cross;
        centroid.z += (a.z + b.z) * cross;
    }
    if (std::fabs(areaTimesSix) <= kEpsilon)
        return {};
    return Scale(centroid, 1.0f / (3.0f * areaTimesSix));
}

void AddGridLineSegments(const std::vector<CityPoint>& polygon,
                         const std::vector<GridLine>& lines,
                         bool vertical, CityPoint origin,
                         CityPoint axisU, CityPoint axisV,
                         std::vector<CityRoadSegment>& output) {
    for (const GridLine& line : lines) {
        std::vector<std::pair<float, float>> intervals;
        ClipLine(polygon, line.position, vertical, intervals);
        for (const auto& interval : intervals) {
            const CityPoint localStart = vertical
                ? CityPoint{line.position, interval.first}
                : CityPoint{interval.first, line.position};
            const CityPoint localEnd = vertical
                ? CityPoint{line.position, interval.second}
                : CityPoint{interval.second, line.position};
            const CityPoint start = ToWorld(localStart, origin, axisU, axisV);
            const CityPoint end = ToWorld(localEnd, origin, axisU, axisV);
            if (LengthSquared(Subtract(end, start)) > 1.0f) {
                CityRoadSegment segment{start, end, line.width, line.type};
                switch (line.type) {
                    case CityRoadType::Avenue:
                        segment.forwardLanes = 2;
                        segment.backwardLanes = 2;
                        break;
                    case CityRoadType::Highway:
                        segment.forwardLanes = 3;
                        segment.backwardLanes = 3;
                        break;
                    case CityRoadType::Ramp:
                        segment.forwardLanes = 1;
                        segment.backwardLanes = 0;
                        segment.isOneWay = true;
                        break;
                    case CityRoadType::Promenade:
                        segment.forwardLanes = segment.backwardLanes = 0;
                        segment.isOneWay = true;
                        break;
                    case CityRoadType::Street:
                    case CityRoadType::Alley:
                        segment.forwardLanes = 1;
                        segment.backwardLanes = 1;
                        break;
                }
                output.push_back(segment);
            }
        }
    }
}

void AddIntersections(const std::vector<CityPoint>& polygon,
                      const std::vector<GridLine>& uLines,
                      const std::vector<GridLine>& vLines,
                      CityPoint origin, CityPoint axisU, CityPoint axisV,
                      std::vector<CityRoadIntersection>& intersections) {
    for (const GridLine& uLine : uLines) {
        for (const GridLine& vLine : vLines) {
            const CityPoint local{uLine.position, vLine.position};
            if (!CityRoadGridGenerator::ContainsPoint(polygon, local))
                continue;
            intersections.push_back({
                ToWorld(local, origin, axisU, axisV),
                axisU, axisV, vLine.width, uLine.width, 0.0f,
                vLine.type, uLine.type});
        }
    }
}

void AddLots(const std::vector<CityPoint>& polygon,
             const std::vector<GridLine>& uLines,
             const std::vector<GridLine>& vLines,
             const CityRoadGridSettings& settings,
             CityDistrictType district, CityPoint origin,
             CityPoint axisU, CityPoint axisV, std::vector<CityLot>& lots) {
    std::uint32_t lotNumber = 0;
    const std::uint32_t subdivisions =
        std::clamp(settings.lotsPerBlockSide, 1u, 8u);
    for (std::size_t uIndex = 0; uIndex + 1 < uLines.size(); ++uIndex) {
        const GridLine& left = uLines[uIndex];
        const GridLine& right = uLines[uIndex + 1];
        const float minU = left.position + left.width * 0.5f +
                           settings.sidewalkWidth;
        const float maxU = right.position - right.width * 0.5f -
                           settings.sidewalkWidth;
        if (maxU <= minU)
            continue;
        for (std::size_t vIndex = 0; vIndex + 1 < vLines.size(); ++vIndex) {
            const GridLine& lower = vLines[vIndex];
            const GridLine& upper = vLines[vIndex + 1];
            const float minV = lower.position + lower.width * 0.5f +
                               settings.sidewalkWidth;
            const float maxV = upper.position - upper.width * 0.5f -
                               settings.sidewalkWidth;
            if (maxV <= minV)
                continue;

            for (std::uint32_t lotU = 0; lotU < subdivisions; ++lotU) {
                const float lotMinU = minU + (maxU - minU) *
                    (static_cast<float>(lotU) / subdivisions);
                const float lotMaxU = minU + (maxU - minU) *
                    (static_cast<float>(lotU + 1) / subdivisions);
                for (std::uint32_t lotV = 0; lotV < subdivisions; ++lotV) {
                    const float lotMinV = minV + (maxV - minV) *
                        (static_cast<float>(lotV) / subdivisions);
                    const float lotMaxV = minV + (maxV - minV) *
                        (static_cast<float>(lotV + 1) / subdivisions);
                    auto clipped = ClipPolygonToRect(
                        polygon, lotMinU, lotMaxU, lotMinV, lotMaxV);
                    if (clipped.size() < 3 ||
                        std::fabs(PolygonArea(clipped)) < kMinimumLotArea)
                        continue;
                    bool withinBoundary = true;
                    for (std::size_t edge = 0; edge < clipped.size(); ++edge) {
                        const CityPoint a = clipped[edge];
                        const CityPoint b =
                            clipped[(edge + 1) % clipped.size()];
                        const CityPoint midpoint{
                            (a.x + b.x) * 0.5f, (a.z + b.z) * 0.5f};
                        if (!ContainsPointOrBoundary(polygon, midpoint)) {
                            withinBoundary = false;
                            break;
                        }
                    }
                    if (!withinBoundary ||
                        !ContainsPointOrBoundary(polygon,
                                                 PolygonCentroid(clipped)))
                        continue;

                    CityLot lot;
                    lot.name = "CityLot_" + std::to_string(++lotNumber);
                    lot.district = district;
                    CityPoint centroid = PolygonCentroid(clipped);
                    float minX = std::numeric_limits<float>::max();
                    float minZ = std::numeric_limits<float>::max();
                    float maxX = std::numeric_limits<float>::lowest();
                    float maxZ = std::numeric_limits<float>::lowest();
                    lot.boundary.reserve(clipped.size());
                    for (CityPoint point : clipped) {
                        const CityPoint world =
                            ToWorld(point, origin, axisU, axisV);
                        lot.boundary.push_back(world);
                        minX = std::min(minX, world.x);
                        minZ = std::min(minZ, world.z);
                        maxX = std::max(maxX, world.x);
                        maxZ = std::max(maxZ, world.z);
                    }
                    lot.frontDirection = axisU;
                    const float distances[] = {
                        centroid.x - left.position,
                        right.position - centroid.x,
                        centroid.z - lower.position,
                        upper.position - centroid.z};
                    const std::size_t nearest = static_cast<std::size_t>(
                        std::min_element(std::begin(distances),
                                         std::end(distances)) -
                        std::begin(distances));
                    if (nearest == 0)
                        lot.frontDirection = Scale(axisU, -1.0f);
                    else if (nearest == 1)
                        lot.frontDirection = axisU;
                    else if (nearest == 2)
                        lot.frontDirection = Scale(axisV, -1.0f);
                    else
                        lot.frontDirection = axisV;
                    lot.boundsMinimum = {minX, minZ};
                    lot.boundsMaximum = {maxX, maxZ};

                    // v22: deterministic per-lot building placement hint.
                    // Center at lot centroid, align yaw to front direction,
                    // footprint inset from lot bounds by sidewalk + 2 m.
                    const float inset = settings.sidewalkWidth + 2.0f;
                    const float footprintX = std::max(6.0f, maxX - minX - inset * 2.0f);
                    const float footprintZ = std::max(6.0f, maxZ - minZ - inset * 2.0f);
                    lot.buildingCenter = {(minX + maxX) * 0.5f, (minZ + maxZ) * 0.5f};
                    lot.buildingYaw = std::atan2(lot.frontDirection.x, lot.frontDirection.z);
                    lot.buildingFootprintX = footprintX;
                    lot.buildingFootprintZ = footprintZ;
                    // Map district to DistrictStyle for BuildingGenerator (kept as uint8_t).
                    static const std::uint8_t kStyleMap[4] = {
                        4, // DowntownHighRise -> DowntownDiagonalSlopedGlass
                        2, // MidtownShops -> MidtownShopBlock
                        3, // Industrial -> WaterfrontWarehouse
                        11 // Suburban -> BrickWalkUp (v22)
                    };
                    lot.buildingStyleHint = kStyleMap[static_cast<unsigned>(district)];

                    lots.push_back(std::move(lot));
                    if (lots.size() >= kMaximumGeneratedLots)
                        return;
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
//  Intersection curb fillets & precise crossing markings (v22).
//  Emits corner radius arcs (CurbFillet marking type would be ideal but we
//  reuse EdgeLine with arc approximation) and aligns crosswalk zebras and
//  stop lines to the actual curb lines instead of the road centre.
// -----------------------------------------------------------------------------
void AddIntersectionDetail(const std::vector<CityPoint>& polygon,
                           const std::vector<GridLine>& uLines,
                           const std::vector<GridLine>& vLines,
                           const CityRoadGridSettings& settings,
                           CityPoint origin, CityPoint axisU, CityPoint axisV,
                           CityRoadGrid& output) {
    output.roadMarkings.clear();
    output.roadMarkings.reserve(2048);
    const std::uint32_t seed = settings.seed;
    const float curbRadius = 3.0f;  // 3 m corner radius at every intersection

    // Iterate over all grid-line crossings that lie inside the boundary.
    for (const GridLine& uLine : uLines) {
        for (const GridLine& vLine : vLines) {
            const CityPoint local{uLine.position, vLine.position};
            if (!CityRoadGridGenerator::ContainsPoint(polygon, local))
                continue;

            const CityPoint center = ToWorld(local, origin, axisU, axisV);
            const float uHalf = uLine.width * 0.5f;
            const float vHalf = vLine.width * 0.5f;
            const float uSidewalk = settings.sidewalkWidth;
            const float vSidewalk = settings.sidewalkWidth;

            // Four curb corners: (±(uHalf+uSidewalk), ±(vHalf+vSidewalk)) in local.
            const CityPoint corners[4] = {
                { uHalf + uSidewalk,  vHalf + vSidewalk},
                {-uHalf - uSidewalk,  vHalf + vSidewalk},
                {-uHalf - uSidewalk, -vHalf - vSidewalk},
                { uHalf + uSidewalk, -vHalf - vSidewalk}
            };

            // For each corner, emit a quarter-circle curb fillet as a series
            // of short EdgeLine segments (approximating the arc).
            for (int ci = 0; ci < 4; ++ci) {
                const CityPoint cornerLocal = corners[ci];
                const CityPoint cornerWorld = ToWorld(cornerLocal, origin, axisU, axisV);
                const CityPoint radial = Subtract(cornerLocal, local);
                const float startAng = std::atan2(radial.x, radial.z); // x=sin, z=cos
                const float sweep = 1.57079633f; // 90 deg
                const int arcSegs = 6;
                for (int seg = 0; seg < arcSegs; ++seg) {
                    const float a0 = startAng + sweep * static_cast<float>(seg) / arcSegs;
                    const float a1 = startAng + sweep * static_cast<float>(seg + 1) / arcSegs;
                    const CityPoint p0 = {cornerLocal.x - std::sin(a0) * curbRadius,
                                          cornerLocal.z - std::cos(a0) * curbRadius};
                    const CityPoint p1 = {cornerLocal.x - std::sin(a1) * curbRadius,
                                          cornerLocal.z - std::cos(a1) * curbRadius};
                    const CityPoint w0 = ToWorld(p0, origin, axisU, axisV);
                    const CityPoint w1 = ToWorld(p1, origin, axisU, axisV);
                    const CityPoint mid = {(w0.x + w1.x) * 0.5f, (w0.z + w1.z) * 0.5f};
                    const CityPoint dir = {(w1.x - w0.x), (w1.z - w0.z)};
                    const float len = std::sqrt(dir.x * dir.x + dir.z * dir.z);
                    if (len > 0.1f) {
                        const float yaw = std::atan2(dir.x, dir.z);
                        output.roadMarkings.push_back(
                            {mid, yaw, len, 0.15f,
                             CityRoadMarkingType::EdgeLine, 0xffffffffu, 0xffffffffu});
                    }
                }
            }

            // Crosswalk zebras on all four approaches (only for pedestrian roads).
            const bool uPedestrian = uLine.type == CityRoadType::Avenue ||
                                     uLine.type == CityRoadType::Street ||
                                     uLine.type == CityRoadType::Alley;
            const bool vPedestrian = vLine.type == CityRoadType::Avenue ||
                                     vLine.type == CityRoadType::Street ||
                                     vLine.type == CityRoadType::Alley;

            if (uPedestrian || vPedestrian) {
                const int numZebras = std::max(4, static_cast<int>(std::max(uLine.width, vLine.width) / 0.6f));
                const float zebraWidth = 0.45f;
                const float zebraGap = 0.45f;
                const float crossingLength = std::max(uLine.width, vLine.width) + 2.0f * settings.sidewalkWidth;

                // U-axis crosswalks (crossing the V road) - two sides.
                if (vPedestrian) {
                    for (int side = -1; side <= 1; side += 2) {
                        const float vOffset = side * (vHalf + vSidewalk + 0.3f);
                        for (int zi = 0; zi < numZebras; ++zi) {
                            const float uStart = -crossingLength * 0.5f +
                                                 zi * (zebraWidth + zebraGap);
                            const CityPoint p0 = {uStart, vOffset};
                            const CityPoint p1 = {uStart + zebraWidth, vOffset};
                            const CityPoint w0 = ToWorld(p0, origin, axisU, axisV);
                            const CityPoint w1 = ToWorld(p1, origin, axisU, axisV);
                            const CityPoint mid = {(w0.x + w1.x) * 0.5f, (w0.z + w1.z) * 0.5f};
                            const CityPoint dir = {(w1.x - w0.x), (w1.z - w0.z)};
                            const float len = std::sqrt(dir.x * dir.x + dir.z * dir.z);
                            const float yaw = std::atan2(dir.x, dir.z);
                            output.roadMarkings.push_back(
                                {mid, yaw, len, 0.6f,
                                 CityRoadMarkingType::CrosswalkStripe, 0xffffffffu, 0xffffffffu});
                        }
                    }
                }

                // V-axis crosswalks (crossing the U road) - two sides.
                if (uPedestrian) {
                    for (int side = -1; side <= 1; side += 2) {
                        const float uOffset = side * (uHalf + uSidewalk + 0.3f);
                        for (int zi = 0; zi < numZebras; ++zi) {
                            const float vStart = -crossingLength * 0.5f +
                                                 zi * (zebraWidth + zebraGap);
                            const CityPoint p0 = {uOffset, vStart};
                            const CityPoint p1 = {uOffset, vStart + zebraWidth};
                            const CityPoint w0 = ToWorld(p0, origin, axisU, axisV);
                            const CityPoint w1 = ToWorld(p1, origin, axisU, axisV);
                            const CityPoint mid = {(w0.x + w1.x) * 0.5f, (w0.z + w1.z) * 0.5f};
                            const CityPoint dir = {(w1.x - w0.x), (w1.z - w0.z)};
                            const float len = std::sqrt(dir.x * dir.x + dir.z * dir.z);
                            const float yaw = std::atan2(dir.x, dir.z);
                            output.roadMarkings.push_back(
                                {mid, yaw, len, 0.6f,
                                 CityRoadMarkingType::CrosswalkStripe, 0xffffffffu, 0xffffffffu});
                        }
                    }
                }

                // Stop lines: 1.5 m back from each crosswalk.
                const float stopOffset = 1.5f;
                if (vPedestrian) {
                    for (int side = -1; side <= 1; side += 2) {
                        const float vOffset = side * (vHalf + vSidewalk + stopOffset);
                        const CityPoint p0 = {-uHalf - uSidewalk - 0.5f, vOffset};
                        const CityPoint p1 = { uHalf + uSidewalk + 0.5f, vOffset};
                        const CityPoint w0 = ToWorld(p0, origin, axisU, axisV);
                        const CityPoint w1 = ToWorld(p1, origin, axisU, axisV);
                        const CityPoint mid = {(w0.x + w1.x) * 0.5f, (w0.z + w1.z) * 0.5f};
                        const CityPoint dir = {(w1.x - w0.x), (w1.z - w0.z)};
                        const float len = std::sqrt(dir.x * dir.x + dir.z * dir.z);
                        const float yaw = std::atan2(dir.x, dir.z);
                        output.roadMarkings.push_back(
                            {mid, yaw, len, 0.4f,
                             CityRoadMarkingType::StopLine, 0xffffffffu, 0xffffffffu});
                    }
                }
                if (uPedestrian) {
                    for (int side = -1; side <= 1; side += 2) {
                        const float uOffset = side * (uHalf + uSidewalk + stopOffset);
                        const CityPoint p0 = {uOffset, -vHalf - vSidewalk - 0.5f};
                        const CityPoint p1 = {uOffset,  vHalf + vSidewalk + 0.5f};
                        const CityPoint w0 = ToWorld(p0, origin, axisU, axisV);
                        const CityPoint w1 = ToWorld(p1, origin, axisU, axisV);
                        const CityPoint mid = {(w0.x + w1.x) * 0.5f, (w0.z + w1.z) * 0.5f};
                        const CityPoint dir = {(w1.x - w0.x), (w1.z - w0.z)};
                        const float len = std::sqrt(dir.x * dir.x + dir.z * dir.z);
                        const float yaw = std::atan2(dir.x, dir.z);
                        output.roadMarkings.push_back(
                            {mid, yaw, len, 0.4f,
                             CityRoadMarkingType::StopLine, 0xffffffffu, 0xffffffffu});
                    }
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
//  Road segment markings (v22): center dashes, lane dividers, edge lines,
//  parking boxes. Emitted along road spans, clipped to the road geometry so
//  they never extend past intersections (v21 clip fix preserved).
// -----------------------------------------------------------------------------
void AddRoadSegmentMarkings(const std::vector<CityPoint>& polygon,
                            const CityRoadGridSettings& settings,
                            CityRoadGrid& grid) {
    grid.roadMarkings.reserve(grid.roadMarkings.size() + 4096);
    const std::uint32_t seed = settings.seed;

    for (std::size_t roadIndex = 0; roadIndex < grid.roads.size(); ++roadIndex) {
        const CityRoadSegment& road = grid.roads[roadIndex];
        const CityPoint delta = Subtract(road.end, road.start);
        const float length = std::sqrt(LengthSquared(delta));
        if (length <= kEpsilon)
            continue;
        const CityPoint direction = Scale(delta, 1.0f / length);
        const CityPoint right{direction.z, -direction.x};
        const float yaw = std::atan2(direction.x, direction.z);
        const auto at = [&](float distance, float lateral) {
            return Add(Add(road.start, Scale(direction, distance)),
                       Scale(right, lateral));
        };

        // Find intersection cuts along this road so we don't emit markings
        // inside intersection zones.
        struct MarkCut { float distance = 0.0f; };
        std::vector<MarkCut> cuts;
        cuts.reserve(8);
        for (const CityRoadIntersection& intersection : grid.intersections) {
            const CityPoint relative = Subtract(intersection.position, road.start);
            const float distance = Dot(relative, direction);
            const float lateral = std::fabs(Cross(direction, relative));
            const float halfWidth = road.width * 0.5f + settings.sidewalkWidth + 1.0f;
            if (distance >= -halfWidth && distance <= length + halfWidth &&
                lateral < halfWidth)
                cuts.push_back({std::clamp(distance, 0.0f, length)});
        }
        std::sort(cuts.begin(), cuts.end(),
                  [](const MarkCut& a, const MarkCut& b) { return a.distance < b.distance; });

        const float halfWidth = road.width * 0.5f;
        const bool isTwoWay = road.backwardLanes > 0 && !road.isOneWay;
        const bool isAvenue = road.type == CityRoadType::Avenue;
        const bool isHighway = road.type == CityRoadType::Highway;
        const bool isPromenade = road.type == CityRoadType::Promenade;
        const bool isPedestrian = IsPedestrianRoadType(road.type);

        // Helper: check if a point on the road is inside an intersection zone.
        auto inIntersection = [&](float distance) {
            for (const MarkCut& cut : cuts) {
                if (std::fabs(distance - cut.distance) < halfWidth + 3.0f)
                    return true;
            }
            return false;
        };

        const int roadSalt = static_cast<int>(roadIndex) * 8192;
        const auto roadId = static_cast<std::uint32_t>(roadIndex);

        // --- Center dashes (two-way roads only) ---
        if (isTwoWay && (isAvenue || isPedestrian)) {
            const float lateral = 0.0f; // center of road
            for (float distance = kCenterDashLength * 0.5f;
                 distance < length - kCenterDashLength * 0.5f;
                 distance += kCenterDashLength + kCenterDashGap) {
                if (grid.roadMarkings.size() >= kMaximumRoadMarkings)
                    break;
                if (inIntersection(distance))
                    continue;
                const CityPoint pos = at(distance, lateral);
                if (!ContainsPointOrBoundary(polygon, pos))
                    continue;
                grid.roadMarkings.push_back(
                    {pos, yaw, kCenterDashLength, 0.15f,
                     CityRoadMarkingType::CenterDash, roadId, kNoIndex});
            }
        }

        // --- Lane dividers (multi-lane same-direction) ---
        if (road.forwardLanes > 1) {
            const float laneWidth = road.width / static_cast<float>(road.forwardLanes + road.backwardLanes);
            // Dividers between forward lanes
            for (std::uint8_t lane = 1; lane < road.forwardLanes; ++lane) {
                const float lateral = -halfWidth + lane * laneWidth * 2.0f;
                for (float distance = kLaneDividerLength * 0.5f;
                     distance < length - kLaneDividerLength * 0.5f;
                     distance += kLaneDividerLength + kLaneDividerGap) {
                    if (grid.roadMarkings.size() >= kMaximumRoadMarkings)
                        break;
                    if (inIntersection(distance))
                        continue;
                    const CityPoint pos = at(distance, lateral);
                    if (!ContainsPointOrBoundary(polygon, pos))
                        continue;
                    grid.roadMarkings.push_back(
                        {pos, yaw, kLaneDividerLength, 0.12f,
                         CityRoadMarkingType::LaneDivider, roadId, kNoIndex});
                }
            }
        }
        if (road.backwardLanes > 1 && isTwoWay) {
            const float laneWidth = road.width / static_cast<float>(road.forwardLanes + road.backwardLanes);
            for (std::uint8_t lane = 1; lane < road.backwardLanes; ++lane) {
                const float lateral = halfWidth - lane * laneWidth * 2.0f;
                for (float distance = kLaneDividerLength * 0.5f;
                     distance < length - kLaneDividerLength * 0.5f;
                     distance += kLaneDividerLength + kLaneDividerGap) {
                    if (grid.roadMarkings.size() >= kMaximumRoadMarkings)
                        break;
                    if (inIntersection(distance))
                        continue;
                    const CityPoint pos = at(distance, lateral);
                    if (!ContainsPointOrBoundary(polygon, pos))
                        continue;
                    grid.roadMarkings.push_back(
                        {pos, yaw, kLaneDividerLength, 0.12f,
                         CityRoadMarkingType::LaneDivider, roadId, kNoIndex});
                }
            }
        }

        // --- Edge lines (both sides, all road types except promenade) ---
        if (!isPromenade) {
            for (int side = -1; side <= 1; side += 2) {
                const float lateral = side * (halfWidth - 0.15f); // just inside asphalt edge
                for (float distance = 0.0f; distance < length; distance += kEdgeLineChunkLength + kEdgeLineGap) {
                    if (grid.roadMarkings.size() >= kMaximumRoadMarkings)
                        break;
                    if (inIntersection(distance))
                        continue;
                    const float chunkLen = std::min(kEdgeLineChunkLength, length - distance);
                    const CityPoint pos = at(distance + chunkLen * 0.5f, lateral);
                    if (!ContainsPointOrBoundary(polygon, pos))
                        continue;
                    grid.roadMarkings.push_back(
                        {pos, yaw, chunkLen, 0.15f,
                         CityRoadMarkingType::EdgeLine, roadId, kNoIndex});
                }
            }
        }

        // --- Parking boxes (kerbside on streets/alleys in shop districts) ---
        // We'll emit them in AddStreetProps where we have lot context, but also
        // place some along road segments deterministically for streets/alleys.
        if ((road.type == CityRoadType::Street || road.type == CityRoadType::Alley) &&
            isPedestrian) {
            // Parking lane is typically 2.0-2.5 m from curb
            const float parkingLateralOffset = halfWidth - kParkingBoxWidth - 0.3f;
            for (int side = -1; side <= 1; side += 2) {
                const float lateral = side * parkingLateralOffset;
                // Deterministic slot pattern per road side
                const int sideSalt = roadSalt + (side > 0 ? 0x1000 : 0x2000);
                int slot = 0;
                for (float distance = kParkingBoxLength * 0.5f + 3.0f;
                     distance < length - kParkingBoxLength * 0.5f - 3.0f;
                     distance += kParkingBoxLength + kParkingBoxGap, ++slot) {
                    if (grid.roadMarkings.size() >= kMaximumRoadMarkings)
                        break;
                    if (inIntersection(distance))
                        continue;
                    // ~70% fill rate, deterministic
                    if (Hash01(sideSalt + slot, seed ^ 0xdeadbeefu) > 0.7f)
                        continue;
                    const CityPoint pos = at(distance, lateral);
                    if (!ContainsPointOrBoundary(polygon, pos))
                        continue;
                    grid.roadMarkings.push_back(
                        {pos, yaw, kParkingBoxLength, kParkingBoxWidth,
                         CityRoadMarkingType::ParkingBox, roadId, kNoIndex});
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
//  Turn arrows at avenue intersections (v22).
//  Emits Left/Straight/Right arrows on approach lanes of avenue intersections.
// -----------------------------------------------------------------------------
void AddIntersectionTurnArrows(const std::vector<CityPoint>& polygon,
                               const CityRoadGridSettings& settings,
                               CityRoadGrid& grid) {
    const std::uint32_t seed = settings.seed;

    for (std::size_t intersectionIndex = 0;
         intersectionIndex < grid.intersections.size(); ++intersectionIndex) {
        const CityRoadIntersection& intersection = grid.intersections[intersectionIndex];
        // Only avenue-avenue or avenue-street intersections get turn arrows
        const bool uIsAvenue = intersection.axisUType == CityRoadType::Avenue;
        const bool vIsAvenue = intersection.axisVType == CityRoadType::Avenue;
        if (!uIsAvenue && !vIsAvenue)
            continue;

        const float uHalf = intersection.axisUWidth * 0.5f;
        const float vHalf = intersection.axisVWidth * 0.5f;
        const float uSidewalk = settings.sidewalkWidth;
        const float vSidewalk = settings.sidewalkWidth;

        // Four approaches: ±U and ±V
        struct Approach {
            CityPoint direction;   // pointing INTO intersection
            CityPoint right;       // right vector of approach
            float halfWidth;
            float sidewalk;
            CityPoint centerOffset; // offset from intersection center to stop line
        };
        Approach approaches[4] = {
            {intersection.axisUDirection,
             {intersection.axisUDirection.z, -intersection.axisUDirection.x},
             uHalf, uSidewalk,
             Scale(intersection.axisUDirection, -(uHalf + uSidewalk + 1.5f))},
            {Scale(intersection.axisUDirection, -1.0f),
             Scale({intersection.axisUDirection.z, -intersection.axisUDirection.x}, -1.0f),
             uHalf, uSidewalk,
             Scale(intersection.axisUDirection, uHalf + uSidewalk + 1.5f)},
            {intersection.axisVDirection,
             {intersection.axisVDirection.z, -intersection.axisVDirection.x},
             vHalf, vSidewalk,
             Scale(intersection.axisVDirection, -(vHalf + vSidewalk + 1.5f))},
            {Scale(intersection.axisVDirection, -1.0f),
             Scale({intersection.axisVDirection.z, -intersection.axisVDirection.x}, -1.0f),
             vHalf, vSidewalk,
             Scale(intersection.axisVDirection, vHalf + vSidewalk + 1.5f)}
        };

        for (int a = 0; a < 4; ++a) {
            const Approach& ap = approaches[a];
            // Number of lanes on this approach
            std::uint8_t lanes = 1;
            if (a < 2) {
                lanes = (intersection.axisUType == CityRoadType::Avenue) ? 2 : 1;
            } else {
                lanes = (intersection.axisVType == CityRoadType::Avenue) ? 2 : 1;
            }
            // For each lane, emit appropriate arrow
            for (std::uint8_t lane = 0; lane < lanes; ++lane) {
                const float laneOffset = (lane - (lanes - 1) * 0.5f) * 3.5f;
                const CityPoint arrowPos = Add(
                    Add(intersection.position, ap.centerOffset),
                    Scale(ap.right, laneOffset));
                if (!ContainsPointOrBoundary(polygon, arrowPos))
                    continue;

                CityRoadMarkingType arrowType = CityRoadMarkingType::TurnArrowStraight;
                // Deterministic turn assignment per lane
                const int arrowSalt = static_cast<int>(intersectionIndex) * 16 + a * 4 + lane;
                const float pick = Hash01(arrowSalt, seed ^ 0xfeedfaceu);
                if (pick < 0.35f)
                    arrowType = CityRoadMarkingType::TurnArrowLeft;
                else if (pick < 0.70f)
                    arrowType = CityRoadMarkingType::TurnArrowStraight;
                else
                    arrowType = CityRoadMarkingType::TurnArrowRight;

                const float yaw = std::atan2(ap.direction.x, ap.direction.z);
                if (grid.roadMarkings.size() < kMaximumRoadMarkings) {
                    grid.roadMarkings.push_back(
                        {arrowPos, yaw, kTurnArrowLength, kTurnArrowWidth,
                         arrowType, kNoIndex, static_cast<std::uint32_t>(intersectionIndex)});
                }
            }
        }
    }
}

void AddTrafficLanes(CityRoadGrid& grid) {
    struct IntersectionPorts {
        std::array<std::uint32_t, 4> incoming{};
        std::array<std::uint32_t, 4> outgoing{};
    };
    const auto normalize = [](CityPoint value) {
        const float length = std::sqrt(LengthSquared(value));
        return length > kEpsilon ? Scale(value, 1.0f / length) : CityPoint{};
    };
    const auto addNode = [&](CityPoint position, std::uint32_t intersection,
                             bool boundary) {
        const auto index =
            static_cast<std::uint32_t>(grid.trafficLaneNodes.size());
        grid.trafficLaneNodes.push_back({position, intersection, boundary});
        return index;
    };
    const auto addSpline = [&](std::uint32_t from, std::uint32_t to,
                               CityRoadType roadType, bool turn,
                               std::vector<CityPoint> points,
                               std::uint8_t lane = 0) {
        grid.trafficLaneSplines.push_back(
            {from, to, roadType, turn, std::move(points), lane});
    };

    std::vector<IntersectionPorts> ports(grid.intersections.size());
    const auto armDirection = [&](std::size_t intersectionIndex, int arm) {
        const CityRoadIntersection& intersection =
            grid.intersections[intersectionIndex];
        switch (arm) {
            case 0: return normalize(intersection.axisUDirection);
            case 1: return Scale(normalize(intersection.axisUDirection), -1.0f);
            case 2: return normalize(intersection.axisVDirection);
            default: return Scale(normalize(intersection.axisVDirection), -1.0f);
        }
    };
    const auto armWidth = [&](std::size_t intersectionIndex, int arm) {
        const CityRoadIntersection& intersection =
            grid.intersections[intersectionIndex];
        return arm < 2 ? intersection.axisUWidth : intersection.axisVWidth;
    };
    const auto armType = [&](std::size_t intersectionIndex, int arm) {
        const CityRoadIntersection& intersection =
            grid.intersections[intersectionIndex];
        return arm < 2 ? intersection.axisUType : intersection.axisVType;
    };
    const auto findArm = [&](std::size_t intersectionIndex,
                             CityPoint outward) {
        int bestArm = 0;
        float bestDot = -std::numeric_limits<float>::max();
        for (int arm = 0; arm < 4; ++arm) {
            const float dot = Dot(armDirection(intersectionIndex, arm),
                                  outward);
            if (dot > bestDot) {
                bestDot = dot;
                bestArm = arm;
            }
        }
        return bestArm;
    };

    for (std::size_t intersectionIndex = 0;
         intersectionIndex < grid.intersections.size(); ++intersectionIndex) {
        const CityRoadIntersection& intersection =
            grid.intersections[intersectionIndex];
        for (int arm = 0; arm < 4; ++arm) {
            const CityPoint outward = armDirection(intersectionIndex, arm);
            const float width = armWidth(intersectionIndex, arm);
            const float stopDistance = width * 0.5f + 1.5f;
            const auto createPort = [&](CityPoint heading) {
                const CityPoint right{heading.z, -heading.x};
                const float laneOffset = width * 0.25f;
                const CityPoint position = Add(
                    Add(intersection.position,
                        Scale(outward, stopDistance)),
                    Scale(right, laneOffset));
                return addNode(position,
                               static_cast<std::uint32_t>(intersectionIndex),
                               false);
            };
            ports[intersectionIndex].incoming[arm] =
                createPort(Scale(outward, -1.0f));
            ports[intersectionIndex].outgoing[arm] =
                createPort(outward);
        }

        for (int incomingArm = 0; incomingArm < 4; ++incomingArm) {
            const CityPoint incomingDirection =
                Scale(armDirection(intersectionIndex, incomingArm), -1.0f);
            for (int outgoingArm = 0; outgoingArm < 4; ++outgoingArm) {
                // The arm directly back toward the approach is a U-turn.
                // Pedestrian-only promenades have no traffic.
                if (outgoingArm == (incomingArm ^ 1) ||
                    armType(intersectionIndex, incomingArm) ==
                        CityRoadType::Promenade ||
                    armType(intersectionIndex, outgoingArm) ==
                        CityRoadType::Promenade)
                    continue;
                const CityPoint outgoingDirection =
                    armDirection(intersectionIndex, outgoingArm);
                const std::uint32_t from =
                    ports[intersectionIndex].incoming[incomingArm];
                const std::uint32_t to =
                    ports[intersectionIndex].outgoing[outgoingArm];
                const CityPoint p0 = grid.trafficLaneNodes[from].position;
                const CityPoint p3 = grid.trafficLaneNodes[to].position;
                const float controlLength =
                    std::min(3.0f, std::sqrt(LengthSquared(Subtract(p3, p0))) *
                                       0.38f);
                const CityPoint p1 =
                    Add(p0, Scale(incomingDirection, controlLength));
                const CityPoint p2 =
                    Subtract(p3, Scale(outgoingDirection, controlLength));
                std::vector<CityPoint> curve;
                curve.reserve(9);
                for (int sample = 0; sample <= 8; ++sample) {
                    const float t = static_cast<float>(sample) / 8.0f;
                    const float oneMinusT = 1.0f - t;
                    curve.push_back(Add(
                        Add(Scale(p0, oneMinusT * oneMinusT * oneMinusT),
                            Scale(p1, 3.0f * oneMinusT * oneMinusT * t)),
                        Add(Scale(p2, 3.0f * oneMinusT * t * t),
                            Scale(p3, t * t * t))));
                }
                const bool isTurn =
                    Dot(incomingDirection, outgoingDirection) < 0.99f;
                const int incomingTypeArm = incomingArm;
                addSpline(from, to, armType(intersectionIndex, incomingTypeArm),
                          isTurn, std::move(curve));
            }
        }
    }

    struct RoadCut {
        float distance = 0.0f;
        std::uint32_t intersectionIndex = 0xffffffffu;
    };
    for (const CityRoadSegment& road : grid.roads) {
        const CityPoint delta = Subtract(road.end, road.start);
        const float length = std::sqrt(LengthSquared(delta));
        if (length <= kEpsilon)
            continue;
        const CityPoint direction = Scale(delta, 1.0f / length);
        std::vector<RoadCut> cuts;
        cuts.reserve(8);
        for (std::size_t intersectionIndex = 0;
             intersectionIndex < grid.intersections.size(); ++intersectionIndex) {
            const CityPoint relative = Subtract(
                grid.intersections[intersectionIndex].position, road.start);
            const float distance = Dot(relative, direction);
            const float lateral = std::fabs(Cross(direction, relative));
            if (distance >= -0.1f && distance <= length + 0.1f &&
                lateral < 0.15f)
                cuts.push_back(
                    {std::clamp(distance, 0.0f, length),
                     static_cast<std::uint32_t>(intersectionIndex)});
        }
        std::sort(cuts.begin(), cuts.end(),
                  [](const RoadCut& a, const RoadCut& b) {
                      return a.distance < b.distance;
                  });
        cuts.erase(std::unique(cuts.begin(), cuts.end(),
                               [](const RoadCut& a, const RoadCut& b) {
                                   return a.intersectionIndex ==
                                          b.intersectionIndex;
                               }),
                   cuts.end());

        std::vector<RoadCut> endpoints;
        endpoints.reserve(cuts.size() + 2);
        endpoints.push_back({0.0f, 0xffffffffu});
        endpoints.insert(endpoints.end(), cuts.begin(), cuts.end());
        endpoints.push_back({length, 0xffffffffu});
        for (std::size_t segmentIndex = 0;
             segmentIndex + 1 < endpoints.size(); ++segmentIndex) {
            const RoadCut& startCut = endpoints[segmentIndex];
            const RoadCut& endCut = endpoints[segmentIndex + 1];
            if (endCut.distance - startCut.distance <= 1.0f)
                continue;
            const CityPoint segmentStart =
                Add(road.start, Scale(direction, startCut.distance));
            const CityPoint segmentEnd =
                Add(road.start, Scale(direction, endCut.distance));
            const auto endpointNode = [&](const RoadCut& cut,
                                          CityPoint center,
                                          CityPoint travelDirection,
                                          bool atStart) {
                if (cut.intersectionIndex != 0xffffffffu) {
                    const CityPoint outward = atStart
                        ? travelDirection : Scale(travelDirection, -1.0f);
                    const int arm = findArm(cut.intersectionIndex, outward);
                    return atStart
                        ? ports[cut.intersectionIndex].outgoing[arm]
                        : ports[cut.intersectionIndex].incoming[arm];
                }
                const CityPoint right{travelDirection.z,
                                      -travelDirection.x};
                const float offset = road.width * 0.25f;
                const CityPoint position = Add(
                    Add(center, Scale(travelDirection, atStart ? 1.5f : -1.5f)),
                    Scale(right, offset));
                return addNode(position, 0xffffffffu, true);
            };

            const std::uint32_t forwardStart = endpointNode(
                startCut, segmentStart, direction, true);
            const std::uint32_t forwardEnd = endpointNode(
                endCut, segmentEnd, direction, false);
            for (std::uint8_t lane = 0; lane < road.forwardLanes; ++lane)
                addSpline(forwardStart, forwardEnd, road.type, false,
                          {grid.trafficLaneNodes[forwardStart].position,
                           grid.trafficLaneNodes[forwardEnd].position}, lane);

            if (road.isOneWay || road.backwardLanes == 0)
                continue;
            const CityPoint reverseDirection = Scale(direction, -1.0f);
            const std::uint32_t reverseStart = endpointNode(
                endCut, segmentEnd, reverseDirection, true);
            const std::uint32_t reverseEnd = endpointNode(
                startCut, segmentStart, reverseDirection, false);
            for (std::uint8_t lane = 0; lane < road.backwardLanes; ++lane)
                addSpline(reverseStart, reverseEnd, road.type, false,
                          {grid.trafficLaneNodes[reverseStart].position,
                           grid.trafficLaneNodes[reverseEnd].position}, lane);
        }
    }

    // Publish a unified graph. Turn connections point to exact spline/lane
    // edges and are useful to pathfinding without re-deriving geometry.
    grid.roadGraph.nodes = grid.trafficLaneNodes;
    grid.roadGraph.splines = grid.trafficLaneSplines;
    grid.roadGraph.turnConnections.clear();
    for (std::uint32_t splineIndex = 0;
         splineIndex < grid.trafficLaneSplines.size(); ++splineIndex) {
        const TrafficLaneSpline& spline = grid.trafficLaneSplines[splineIndex];
        if (!spline.turn || spline.fromNode >= grid.trafficLaneNodes.size() ||
            spline.toNode >= grid.trafficLaneNodes.size())
            continue;
        const TrafficLaneNode& from = grid.trafficLaneNodes[spline.fromNode];
        const TrafficLaneNode& to = grid.trafficLaneNodes[spline.toNode];
        if (from.intersectionIndex == 0xffffffffu ||
            from.intersectionIndex != to.intersectionIndex)
            continue;
        const CityPoint incoming = Subtract(
            spline.points[1], spline.points[0]);
        const CityPoint outgoing = Subtract(
            spline.points.back(), spline.points[spline.points.size() - 2]);
        const float cross = Cross(incoming, outgoing);
        const float dot = Dot(incoming, outgoing);
        const RoadTurn turn = dot > 0.75f ? RoadTurn::Straight
                              : cross > 0.0f ? RoadTurn::Left
                                             : RoadTurn::Right;
        grid.roadGraph.turnConnections.push_back(
            {from.intersectionIndex, spline.fromNode, spline.toNode,
             splineIndex, spline.laneIndex, spline.laneIndex, turn});
    }
}

float SampleHeight(const std::vector<float>& heights, std::uint32_t resolution,
                   float width, float depth, CityPoint point) {
    const float u = std::clamp(point.x / width + 0.5f, 0.0f, 1.0f) *
                    static_cast<float>(resolution - 1);
    const float v = std::clamp(point.z / depth + 0.5f, 0.0f, 1.0f) *
                    static_cast<float>(resolution - 1);
    const auto x0 = static_cast<std::uint32_t>(u);
    const auto z0 = static_cast<std::uint32_t>(v);
    const auto x1 = std::min(x0 + 1, resolution - 1);
    const auto z1 = std::min(z0 + 1, resolution - 1);
    const float tx = u - x0;
    const float tz = v - z0;
    const auto at = [&](std::uint32_t x, std::uint32_t z) {
        return heights[static_cast<std::size_t>(z) * resolution + x];
    };
    const float top = std::lerp(at(x0, z0), at(x1, z0), tx);
    const float bottom = std::lerp(at(x0, z1), at(x1, z1), tx);
    return std::lerp(top, bottom, tz);
}

float SmoothStep(float value) {
    const float t = std::clamp(value, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

bool IsPedestrianRoadType(CityRoadType type) {
    return type == CityRoadType::Avenue || type == CityRoadType::Street ||
           type == CityRoadType::Alley;
}

// Fills grid.streetProps from the finished roads/intersections/lots. Purely
// deterministic: every random draw goes through Hash01 with settings.seed.
void AddStreetProps(const std::vector<CityPoint>& polygon,
                    const CityRoadGridSettings& settings,
                    CityRoadGrid& grid) {
    grid.streetProps.clear();
    if (grid.roads.empty())
        return;
    grid.streetProps.reserve(1024);
    const std::uint32_t seed = settings.seed;
    const auto full = [&] {
        return grid.streetProps.size() >= kMaximumStreetProps;
    };
    // Props that would hang over the water/boundary edge are dropped, so
    // every emitted prop is inside or on the city polygon.
    const auto addProp = [&](CityPoint position, float yaw,
                             CityStreetPropType type, float scale,
                             std::uint32_t roadIndex,
                             std::uint32_t intersectionIndex) {
        if (full() || !ContainsPointOrBoundary(polygon, position))
            return;
        grid.streetProps.push_back(
            {position, yaw, type, scale, roadIndex, intersectionIndex});
    };

    // District-aware prop bias
    const bool isDowntown = (grid.lots.size() > 0 &&
        grid.lots[0].district == CityDistrictType::DowntownHighRise);
    const bool isMidtown = (grid.lots.size() > 0 &&
        grid.lots[0].district == CityDistrictType::MidtownShops);
    const bool isSuburban = (grid.lots.size() > 0 &&
        grid.lots[0].district == CityDistrictType::Suburban);
    const bool isIndustrial = (grid.lots.size() > 0 &&
        grid.lots[0].district == CityDistrictType::Industrial);

    for (std::size_t roadIndex = 0; roadIndex < grid.roads.size(); ++roadIndex) {
        if (full())
            break;
        const CityRoadSegment& road = grid.roads[roadIndex];
        const CityPoint delta = Subtract(road.end, road.start);
        const float length = std::sqrt(LengthSquared(delta));
        if (length <= kEpsilon)
            continue;
        const CityPoint direction = Scale(delta, 1.0f / length);
        const CityPoint right{direction.z, -direction.x};
        const float yaw = std::atan2(direction.x, direction.z);
        const auto at = [&](float distance, float lateral) {
            return Add(Add(road.start, Scale(direction, distance)),
                       Scale(right, lateral));
        };

        // Intersections projected onto this road, so clearance checks are
        // O(cuts) instead of O(all intersections) per candidate prop.
        struct PropCut {
            float distance = 0.0f;
            float lateral = 0.0f;
        };
        std::vector<PropCut> cuts;
        for (const CityRoadIntersection& intersection : grid.intersections) {
            const CityPoint relative =
                Subtract(intersection.position, road.start);
            const float distance = Dot(relative, direction);
            const float lateral = Dot(right, relative);
            if (distance >= -kCarIntersectionClearance &&
                distance <= length + kCarIntersectionClearance &&
                std::fabs(lateral) <
                    road.width * 0.5f + kCarIntersectionClearance)
                cuts.push_back({distance, lateral});
        }
        const auto clearOfIntersections = [&](float distance, float lateral,
                                              float clearance) {
            const float clearanceSquared = clearance * clearance;
            for (const PropCut& cut : cuts) {
                const float dd = distance - cut.distance;
                const float dl = lateral - cut.lateral;
                if (dd * dd + dl * dl < clearanceSquared)
                    return false;
            }
            return true;
        };

        const int roadSalt = static_cast<int>(roadIndex) * 8192;
        const auto roadId = static_cast<std::uint32_t>(roadIndex);
        const bool isPedestrian = IsPedestrianRoadType(road.type);
        const bool isPromenade = road.type == CityRoadType::Promenade;
        const bool isHighwayOrRamp = road.type == CityRoadType::Highway ||
                                     road.type == CityRoadType::Ramp;

        // --- Lampposts: ALL road types except highways/ramps/promenade ---
        // Spacing ~22 m ±3 m jitter => effective 18-25 m, alternating sides.
        if (!isHighwayOrRamp && !isPromenade) {
            const float lateral = road.width * 0.5f + 0.6f + settings.sidewalkWidth * 0.3f;
            int slot = 0;
            for (float distance = kLamppostSpacing * 0.5f;
                 distance < length - 2.0f && !full();
                 distance += kLamppostSpacing, ++slot) {
                const float side = (slot % 2 == 0) ? 1.0f : -1.0f;
                const float jitter =
                    (Hash01(roadSalt + slot, seed ^ 0x51ed270bu) - 0.5f) *
                    2.0f * kLamppostJitter; // ±3 m
                const float along = distance + jitter;
                const float lateralSigned = side * lateral;
                if (!clearOfIntersections(along, lateralSigned,
                                          kCornerPropClearance))
                    continue;
                const float scale = 0.95f + Hash01(roadSalt + slot, seed ^ 0x12345678u) * 0.1f;
                addProp(at(along, lateralSigned), yaw,
                        CityStreetPropType::Lamppost, scale, roadId, kNoIndex);
            }
        }

        // --- Parked cars on streets/alleys ---
        if (road.type == CityRoadType::Street ||
            road.type == CityRoadType::Alley) {
            const float lateral = road.width * 0.5f - 1.0f;
            int slot = 0;
            for (float distance = 6.0f; distance < length - 4.0f && !full();
                 distance += kParkedCarSpacing, ++slot) {
                if (Hash01(roadSalt + slot, seed ^ 0xc2b2ae35u) < 0.30f)
                    continue; // ~70% fill, slightly more cars
                const float side = (slot % 2 == 0) ? 1.0f : -1.0f;
                const float lateralSigned = side * lateral;
                if (!clearOfIntersections(distance, lateralSigned,
                                          kCarIntersectionClearance))
                    continue;
                const float scale =
                    0.95f + Hash01(roadSalt + slot, seed ^ 0x27d4eb2fu) *
                                 0.10f;
                addProp(at(distance, lateralSigned),
                        yaw + (side > 0.0f ? 0.0f : 3.14159265f),
                        CityStreetPropType::ParkedCar, scale, roadId,
                        kNoIndex);
            }
        }

        // --- Sidewalk props: benches, bins, hydrants, signs, bollards, planters, umbrellas, mailboxes ---
        if (isPedestrian || isPromenade) {
            const float lateral = road.width * 0.5f +
                                  settings.sidewalkWidth * 0.5f + 0.2f;
            int slot = 0;
            for (float distance = 10.0f; distance < length - 6.0f && !full();
                 distance += kSidewalkPropSpacing, ++slot) {
                if (Hash01(roadSalt + slot, seed ^ 0x9e3779b9u) < 0.35f)
                    continue; // ~65% chance per slot
                const float pick =
                    Hash01(roadSalt + slot, seed ^ 0x85ebca6bu);
                CityStreetPropType type;
                if (isPromenade) {
                    // Promenade: benches, bins, planters, umbrellas
                    if (pick < 0.35f)
                        type = CityStreetPropType::Bench;
                    else if (pick < 0.55f)
                        type = CityStreetPropType::TrashBin;
                    else if (pick < 0.75f)
                        type = CityStreetPropType::Planter;
                    else
                        type = CityStreetPropType::CafeUmbrella;
                } else if (isDowntown) {
                    // Downtown: hydrants, signs, bollards, planters
                    if (pick < 0.25f)
                        type = CityStreetPropType::FireHydrant;
                    else if (pick < 0.45f)
                        type = CityStreetPropType::StreetSign;
                    else if (pick < 0.60f)
                        type = CityStreetPropType::Bollard;
                    else if (pick < 0.75f)
                        type = CityStreetPropType::Planter;
                    else if (pick < 0.85f)
                        type = CityStreetPropType::Bench;
                    else
                        type = CityStreetPropType::TrashBin;
                } else if (isMidtown) {
                    // Midtown shops: benches, bins, umbrellas, mailboxes, signs
                    if (pick < 0.25f)
                        type = CityStreetPropType::Bench;
                    else if (pick < 0.40f)
                        type = CityStreetPropType::TrashBin;
                    else if (pick < 0.55f)
                        type = CityStreetPropType::CafeUmbrella;
                    else if (pick < 0.70f)
                        type = CityStreetPropType::Mailbox;
                    else if (pick < 0.85f)
                        type = CityStreetPropType::StreetSign;
                    else
                        type = CityStreetPropType::Planter;
                } else if (isSuburban) {
                    // Suburban: mailboxes, hydrants, benches, bins
                    if (pick < 0.30f)
                        type = CityStreetPropType::Mailbox;
                    else if (pick < 0.50f)
                        type = CityStreetPropType::FireHydrant;
                    else if (pick < 0.70f)
                        type = CityStreetPropType::Bench;
                    else
                        type = CityStreetPropType::TrashBin;
                } else { // Industrial
                    // Industrial: hydrants, bollards, signs
                    if (pick < 0.40f)
                        type = CityStreetPropType::FireHydrant;
                    else if (pick < 0.70f)
                        type = CityStreetPropType::Bollard;
                    else
                        type = CityStreetPropType::StreetSign;
                }
                const float side = (slot % 2 == 0) ? 1.0f : -1.0f;
                const float lateralSigned = side * lateral;
                if (!clearOfIntersections(distance, lateralSigned,
                                          kCornerPropClearance))
                    continue;
                const float propScale = 0.9f + Hash01(roadSalt + slot, seed ^ 0xabcdef01u) * 0.2f;
                addProp(at(distance, lateralSigned), yaw, type, propScale, roadId,
                        kNoIndex);
            }
        }

        // --- Bus shelters at intervals on avenues/streets (mid-block) ---
        if ((road.type == CityRoadType::Avenue || road.type == CityRoadType::Street) &&
            isPedestrian && !isDowntown) { // not on high-speed downtown avenues
            const float lateral = road.width * 0.5f + settings.sidewalkWidth + 0.5f;
            int slot = 0;
            for (float distance = 40.0f; distance < length - 40.0f && !full();
                 distance += 80.0f, ++slot) { // ~every 80 m
                if (Hash01(roadSalt + slot, seed ^ 0xcafebabeu) < 0.5f)
                    continue; // 50% chance per stop
                const float side = (slot % 2 == 0) ? 1.0f : -1.0f;
                const float lateralSigned = side * lateral;
                if (!clearOfIntersections(distance, lateralSigned, 5.0f))
                    continue;
                addProp(at(distance, lateralSigned), yaw,
                        CityStreetPropType::BusShelter, 1.0f, roadId,
                        kNoIndex);
            }
        }

        // Palms along the waterfront promenade ribbon.
        if (isPromenade) {
            const float lateral = road.width * 0.5f - 1.5f;
            int slot = 0;
            for (float distance = kPromenadePalmSpacing * 0.5f;
                 distance < length - 2.0f && !full();
                 distance += kPromenadePalmSpacing, ++slot) {
                const float side = (slot % 2 == 0) ? 1.0f : -1.0f;
                const float lateralSigned = side * lateral;
                if (!clearOfIntersections(distance, lateralSigned, 2.0f))
                    continue;
                const float palmYaw =
                    Hash01(roadSalt + slot, seed ^ 0x2545f491u) *
                    6.2831853f;
                const float scale =
                    0.9f + Hash01(roadSalt + slot, seed ^ 0x6a09e667u) * 0.3f;
                addProp(at(distance, lateralSigned), palmYaw,
                        CityStreetPropType::PalmTree, scale, roadId,
                        kNoIndex);
            }
        }
    }

    // Traffic lights on the corners of pedestrian intersections (no
    // highways/ramps/promenades).
    for (std::size_t intersectionIndex = 0;
         intersectionIndex < grid.intersections.size() && !full();
         ++intersectionIndex) {
        const CityRoadIntersection& intersection =
            grid.intersections[intersectionIndex];
        if (!IsPedestrianRoadType(intersection.axisUType) ||
            !IsPedestrianRoadType(intersection.axisVType))
            continue;
        for (int corner = 0; corner < 4 && !full(); ++corner) {
            if (Hash01(static_cast<int>(intersectionIndex) * 4 + corner,
                       seed ^ 0xbb67ae85u) < 0.20f)
                continue; // ~80% of corners get a light (was 75%)
            const float signU = (corner & 1) != 0 ? 1.0f : -1.0f;
            const float signV = (corner & 2) != 0 ? 1.0f : -1.0f;
            const CityPoint position = Add(
                intersection.position,
                Add(Scale(intersection.axisUDirection,
                          signU * (intersection.axisUWidth * 0.5f +
                                   kCornerMargin)),
                    Scale(intersection.axisVDirection,
                          signV * (intersection.axisVWidth * 0.5f +
                                   kCornerMargin))));
            // Face back toward the intersection center.
            CityPoint inward = Scale(
                Add(Scale(intersection.axisUDirection, signU),
                    Scale(intersection.axisVDirection, signV)),
                -1.0f);
            const float inwardLength = std::sqrt(LengthSquared(inward));
            const float yaw =
                inwardLength > kEpsilon
                    ? std::atan2(inward.x / inwardLength,
                                 inward.z / inwardLength)
                    : 0.0f;
            addProp(position, yaw, CityStreetPropType::TrafficLight, 1.0f,
                    kNoIndex,
                    static_cast<std::uint32_t>(intersectionIndex));
        }
    }

    // A few palms in midtown lots (courtyards), deterministic per lot.
    for (std::size_t lotIndex = 0; lotIndex < grid.lots.size() && !full();
         ++lotIndex) {
        const CityLot& lot = grid.lots[lotIndex];
        if (lot.district != CityDistrictType::MidtownShops)
            continue;
        if (Hash01(static_cast<int>(lotIndex), seed ^ 0x3c6ef372u) < 0.70f)
            continue; // ~30% of midtown lots get a palm
        const CityPoint centroid = PolygonCentroid(lot.boundary);
        const CityPoint position =
            Add(centroid, Scale(lot.frontDirection, 2.5f));
        const float palmYaw =
            Hash01(static_cast<int>(lotIndex), seed ^ 0x1f123bb5u) *
            6.2831853f;
        const float scale =
            0.9f +
            Hash01(static_cast<int>(lotIndex), seed ^ 0x7f4a7c15u) * 0.3f;
        addProp(position, palmYaw, CityStreetPropType::PalmTree, scale,
                kNoIndex, kNoIndex);
    }
}

} // namespace

bool CityRoadGridGenerator::ContainsPoint(
    const std::vector<CityPoint>& polygon, CityPoint point) noexcept {
    if (polygon.size() < 3)
        return false;
    bool inside = false;
    for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size();
         j = i++) {
        const CityPoint a = polygon[i];
        const CityPoint b = polygon[j];
        const bool straddles = (a.z > point.z) != (b.z > point.z);
        if (straddles) {
            const float crossingX =
                (b.x - a.x) * (point.z - a.z) /
                    (b.z - a.z) +
                a.x;
            if (point.x < crossingX)
                inside = !inside;
        }
    }
    return inside;
}

bool CityRoadGridGenerator::RebuildNetworkMetadata(CityRoadGrid& grid) {
    grid.intersections.clear();
    grid.trafficLaneNodes.clear();
    grid.trafficLaneSplines.clear();
    grid.roadGraph = {};
    // Street props reference road/intersection indices that this rebuild may
    // invalidate; they are derived data owned by Generate().
    grid.streetProps.clear();

    for (const CityRoadSegment& road : grid.roads) {
        if (!std::isfinite(road.start.x) || !std::isfinite(road.start.z) ||
            !std::isfinite(road.end.x) || !std::isfinite(road.end.z) ||
            !std::isfinite(road.width) || road.width <= 0.0f ||
            !std::isfinite(road.startHeightOffset) ||
            !std::isfinite(road.endHeightOffset))
            return false;
    }

    for (std::size_t firstIndex = 0; firstIndex < grid.roads.size();
         ++firstIndex) {
        const CityRoadSegment& first = grid.roads[firstIndex];
        const CityPoint firstDirection = Subtract(first.end, first.start);
        const float firstLengthSquared = LengthSquared(firstDirection);
        if (firstLengthSquared <= 1.0f)
            continue;
        for (std::size_t secondIndex = firstIndex + 1;
             secondIndex < grid.roads.size(); ++secondIndex) {
            const CityRoadSegment& second = grid.roads[secondIndex];
            const CityPoint secondDirection = Subtract(second.end, second.start);
            const float denominator = Cross(firstDirection, secondDirection);
            if (std::fabs(denominator) <= kEpsilon)
                continue;

            const CityPoint between = Subtract(second.start, first.start);
            const float firstT = Cross(between, secondDirection) / denominator;
            const float secondT = Cross(between, firstDirection) / denominator;
            if (firstT < -kEpsilon || firstT > 1.0f + kEpsilon ||
                secondT < -kEpsilon || secondT > 1.0f + kEpsilon)
                continue;
            const bool firstAtEndpoint =
                firstT <= kEpsilon || firstT >= 1.0f - kEpsilon;
            const bool secondAtEndpoint =
                secondT <= kEpsilon || secondT >= 1.0f - kEpsilon;
            if (firstAtEndpoint && secondAtEndpoint)
                continue;

            const float firstOffset = std::lerp(
                first.startHeightOffset, first.endHeightOffset,
                std::clamp(firstT, 0.0f, 1.0f));
            const float secondOffset = std::lerp(
                second.startHeightOffset, second.endHeightOffset,
                std::clamp(secondT, 0.0f, 1.0f));
            if (std::fabs(firstOffset - secondOffset) > 1.0f)
                continue;

            const CityPoint position = Add(
                first.start, Scale(firstDirection, firstT));
            auto existing = std::find_if(
                grid.intersections.begin(), grid.intersections.end(),
                [&](const CityRoadIntersection& intersection) {
                    return LengthSquared(
                        Subtract(intersection.position, position)) < 0.0625f &&
                           std::fabs(intersection.elevationOffset -
                                     (firstOffset + secondOffset) * 0.5f) <=
                               1.0f;
                });
            if (existing != grid.intersections.end()) {
                if (second.width > existing->axisVWidth) {
                    existing->axisVDirection = secondDirection;
                    existing->axisVWidth = second.width;
                    existing->axisVType = second.type;
                }
                continue;
            }

            const float firstLength = std::sqrt(firstLengthSquared);
            const float secondLength =
                std::sqrt(LengthSquared(secondDirection));
            if (secondLength <= 1.0f)
                continue;
            grid.intersections.push_back({
                position,
                Scale(firstDirection, 1.0f / firstLength),
                Scale(secondDirection, 1.0f / secondLength),
                first.width,
                second.width,
                (firstOffset + secondOffset) * 0.5f,
                first.type,
                second.type});
        }
    }

    AddTrafficLanes(grid);
    return true;
}

bool CityRoadGridGenerator::Generate(
    const std::vector<CityPoint>& boundary,
    const CityRoadGridSettings& requestedSettings,
    CityDistrictType district, CityRoadGrid& output, std::string& error) {
    error.clear();
    output = {};
    if (boundary.size() > 4096) {
        error = "City boundary is limited to 4096 points.";
        return false;
    }
    for (const CityPoint point : boundary) {
        if (!std::isfinite(point.x) || !std::isfinite(point.z)) {
            error = "City boundary contains non-finite coordinates.";
            return false;
        }
    }
    std::vector<CityPoint> polygon;
    polygon.reserve(boundary.size());
    for (const CityPoint point : boundary) {
        if (polygon.empty() ||
            LengthSquared(Subtract(point, polygon.back())) >= 0.01f)
            polygon.push_back(point);
    }
    while (polygon.size() > 3 &&
           LengthSquared(Subtract(polygon.front(), polygon.back())) < 0.01f)
        polygon.pop_back();
    bool removedCollinear = true;
    while (polygon.size() > 3 && removedCollinear) {
        removedCollinear = false;
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const CityPoint previous =
                polygon[(i + polygon.size() - 1) % polygon.size()];
            const CityPoint current = polygon[i];
            const CityPoint next = polygon[(i + 1) % polygon.size()];
            const CityPoint incoming = Subtract(current, previous);
            const CityPoint outgoing = Subtract(next, current);
            if (std::fabs(Cross(incoming, outgoing)) <= 1.0e-3f &&
                Dot(incoming, outgoing) >= 0.0f) {
                polygon.erase(polygon.begin() +
                              static_cast<std::ptrdiff_t>(i));
                removedCollinear = true;
                break;
            }
        }
    }
    if (polygon.size() < 3 || polygon.size() > 4096) {
        error = "City boundary needs 3 to 4096 distinct points.";
        return false;
    }
    if (std::fabs(PolygonArea(polygon)) < 100.0f ||
        !IsSimplePolygon(polygon)) {
        error = "City boundary must be a non-self-intersecting polygon.";
        return false;
    }
    if (!std::isfinite(requestedSettings.blockSpacing) ||
        !std::isfinite(requestedSettings.angleRadians) ||
        !std::isfinite(requestedSettings.lineJitter) ||
        !std::isfinite(requestedSettings.sidewalkWidth) ||
        !std::isfinite(requestedSettings.shoulderWidth) ||
        static_cast<std::uint32_t>(district) > 3) {
        error = "City grid settings or district type are invalid.";
        return false;
    }
    if (PolygonArea(polygon) < 0.0f)
        std::reverse(polygon.begin(), polygon.end());
    if (!TriangulatePolygon(polygon, output.boundaryTriangles)) {
        error = "City boundary could not be triangulated.";
        output = {};
        return false;
    }

    CityRoadGridSettings settings = requestedSettings;
    settings.blockSpacing = std::clamp(settings.blockSpacing, 40.0f, 250.0f);
    settings.avenueEvery = std::clamp(settings.avenueEvery, 2u, 12u);
    settings.lotsPerBlockSide =
        std::clamp(settings.lotsPerBlockSide, 1u, 8u);
    settings.sidewalkWidth = std::clamp(settings.sidewalkWidth, 0.5f, 6.0f);
    settings.lineJitter =
        std::clamp(settings.lineJitter, 0.0f, settings.blockSpacing * 0.08f);
    settings.shoulderWidth = std::clamp(settings.shoulderWidth, 0.0f, 20.0f);

    float centerX = 0.0f;
    float centerZ = 0.0f;
    for (CityPoint point : polygon) {
        centerX += point.x;
        centerZ += point.z;
    }
    const CityPoint origin{
        centerX / static_cast<float>(polygon.size()),
        centerZ / static_cast<float>(polygon.size())};
    const float angle = settings.angleRadians;
    const CityPoint axisU{std::cos(angle), std::sin(angle)};
    const CityPoint axisV{-std::sin(angle), std::cos(angle)};
    std::vector<CityPoint> localPolygon;
    localPolygon.reserve(polygon.size());
    Bounds bounds;
    for (CityPoint point : polygon) {
        const CityPoint local = ToLocal(point, origin, axisU, axisV);
        localPolygon.push_back(local);
        bounds.minimumX = std::min(bounds.minimumX, local.x);
        bounds.minimumZ = std::min(bounds.minimumZ, local.z);
        bounds.maximumX = std::max(bounds.maximumX, local.x);
        bounds.maximumZ = std::max(bounds.maximumZ, local.z);
    }

    const auto makeLines = [&](float minimum, float maximum,
                               std::uint32_t axisSalt,
                               std::vector<GridLine>& lines) {
        const int first = static_cast<int>(
            std::floor(minimum / settings.blockSpacing)) - 1;
        const int last = static_cast<int>(
            std::ceil(maximum / settings.blockSpacing)) + 1;
        const auto positionForIndex = [&](int target) {
            float position = 0.0f;
            const int direction = target < 0 ? -1 : 1;
            for (int step = 0; step != target; step += direction) {
                const int interval = direction > 0 ? step : step - 1;
                const float variation = 0.88f + Hash01(
                    interval, settings.seed ^ axisSalt) * 0.24f;
                position += direction * settings.blockSpacing * variation;
            }
            return position;
        };
        for (int index = first; index <= last; ++index) {
            const CityRoadType type = TypeForLine(index, settings.avenueEvery);
            const float jitter = (Hash01(
                index, settings.seed ^ axisSalt ^ 0x9e3779b9u) - 0.5f) *
                settings.lineJitter;
            lines.push_back({positionForIndex(index) + jitter,
                             WidthForType(type), type});
        }
    };
    std::vector<GridLine> uLines;
    std::vector<GridLine> vLines;
    makeLines(bounds.minimumX, bounds.maximumX, 0x6a09e667u, uLines);
    makeLines(bounds.minimumZ, bounds.maximumZ, 0xbb67ae85u, vLines);

    AddGridLineSegments(localPolygon, uLines, true, origin, axisU, axisV,
                        output.roads);
    AddGridLineSegments(localPolygon, vLines, false, origin, axisU, axisV,
                        output.roads);
    AddIntersections(localPolygon, uLines, vLines, origin, axisU, axisV,
                     output.intersections);

    // v22: intersection curb fillets (corner radius arcs) and precise
    // crosswalk/stop-line markings. Emitted as roadMarkings so the renderer
    // can draw them as painted geometry on the asphalt.
    AddIntersectionDetail(localPolygon, uLines, vLines, settings, origin,
                          axisU, axisV, output);

    // v22: road segment markings (center dashes, lane dividers, edge lines,
    // parking boxes) along all road spans.
    AddRoadSegmentMarkings(polygon, settings, output);

    AddLots(localPolygon, uLines, vLines, settings, district, origin,
            axisU, axisV, output.lots);

    // v22: turn arrows at avenue intersections.
    AddIntersectionTurnArrows(polygon, settings, output);

    // Waterfront esplanade: a wide promenade ribbon hugging the inside of
    // the city boundary (the coast side), so the seawall edge is walkable
    // and no lot touches bare terrain at the water line.
    if (settings.waterfrontPromenade) {
        const float inset =
            WidthForType(CityRoadType::Promenade) * 0.5f + 0.5f;
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const CityPoint a = polygon[i];
            const CityPoint b = polygon[(i + 1) % polygon.size()];
            const CityPoint mid{(a.x + b.x) * 0.5f, (a.z + b.z) * 0.5f};
            CityPoint inward{origin.x - mid.x, origin.z - mid.z};
            const float len =
                std::sqrt(inward.x * inward.x + inward.z * inward.z);
            if (len < 1.0e-3f)
                continue;
            inward.x /= len;
            inward.z /= len;
            output.roads.push_back(
                {{a.x + inward.x * inset, a.z + inward.z * inset},
                 {b.x + inward.x * inset, b.z + inward.z * inset},
                 WidthForType(CityRoadType::Promenade),
                 CityRoadType::Promenade, 0.0f, 0.0f});
            output.roads.back().forwardLanes = 0;
            output.roads.back().backwardLanes = 0;
            output.roads.back().isOneWay = true;
        }
    }

    // Effective values the mesh rebuild must use (raised 0.15 m curb).
    output.sidewalkWidth = settings.sidewalkWidth;
    output.curbHeight = 0.15f;

    if (output.roads.empty() || output.lots.empty()) {
        output = {};
        error = "City boundary is too small to contain roads and buildable lots.";
        return false;
    }
    AddTrafficLanes(output);
    AddStreetProps(polygon, settings, output);
    return true;
}

bool CityRoadGridGenerator::GradeTerrain(
    float terrainWidth, float terrainDepth, std::uint32_t resolution,
    std::vector<float>& heights, const CityRoadGrid& grid,
    float shoulderWidth) {
    const std::uint64_t sampleCount =
        static_cast<std::uint64_t>(resolution) * resolution;
    if (!std::isfinite(terrainWidth) || !std::isfinite(terrainDepth) ||
        !std::isfinite(shoulderWidth) ||
        terrainWidth <= 0.0f || terrainDepth <= 0.0f || resolution < 2 ||
        heights.size() != sampleCount || grid.roads.empty())
        return false;
    if (!std::all_of(heights.begin(), heights.end(),
                     [](float height) { return std::isfinite(height); }))
        return false;
    for (const CityRoadSegment& road : grid.roads) {
        if (!std::isfinite(road.start.x) || !std::isfinite(road.start.z) ||
            !std::isfinite(road.end.x) || !std::isfinite(road.end.z) ||
            !std::isfinite(road.width) || road.width <= 0.0f ||
            !std::isfinite(road.startHeightOffset) ||
            !std::isfinite(road.endHeightOffset))
            return false;
    }
    shoulderWidth = std::clamp(shoulderWidth, 0.0f, 20.0f);
    const std::vector<float> sourceHeights = heights;
    std::vector<float> targetAccumulation(heights.size(), 0.0f);
    std::vector<float> weightAccumulation(heights.size(), 0.0f);
    std::vector<float> maximumWeight(heights.size(), 0.0f);
    const float stepX = terrainWidth / static_cast<float>(resolution - 1);
    const float stepZ = terrainDepth / static_cast<float>(resolution - 1);

    for (const CityRoadSegment& road : grid.roads) {
        if (std::fabs(road.startHeightOffset) > 0.05f ||
            std::fabs(road.endHeightOffset) > 0.05f)
            continue;
        const CityPoint segment = Subtract(road.end, road.start);
        const float segmentLengthSquared = LengthSquared(segment);
        if (segmentLengthSquared <= kEpsilon)
            continue;
        const float roadHalfWidth = road.width * 0.5f + 1.0f +
                                    std::sqrt(stepX * stepX +
                                              stepZ * stepZ) * 0.5f;
        const float affectedRadius = roadHalfWidth + shoulderWidth;
        const int minX = std::clamp(
            static_cast<int>(std::floor(
                (std::min(road.start.x, road.end.x) - affectedRadius +
                 terrainWidth * 0.5f) /
                stepX)),
            0, static_cast<int>(resolution) - 1);
        const int maxX = std::clamp(
            static_cast<int>(std::ceil(
                (std::max(road.start.x, road.end.x) + affectedRadius +
                 terrainWidth * 0.5f) /
                stepX)),
            0, static_cast<int>(resolution) - 1);
        const int minZ = std::clamp(
            static_cast<int>(std::floor(
                (std::min(road.start.z, road.end.z) - affectedRadius +
                 terrainDepth * 0.5f) /
                stepZ)),
            0, static_cast<int>(resolution) - 1);
        const int maxZ = std::clamp(
            static_cast<int>(std::ceil(
                (std::max(road.start.z, road.end.z) + affectedRadius +
                 terrainDepth * 0.5f) /
                stepZ)),
            0, static_cast<int>(resolution) - 1);
        const float startHeight =
            SampleHeight(sourceHeights, resolution, terrainWidth, terrainDepth,
                         road.start);
        const float endHeight =
            SampleHeight(sourceHeights, resolution, terrainWidth, terrainDepth,
                         road.end);
        for (int z = minZ; z <= maxZ; ++z) {
            const float worldZ = -terrainDepth * 0.5f + z * stepZ;
            for (int x = minX; x <= maxX; ++x) {
                const float worldX = -terrainWidth * 0.5f + x * stepX;
                const CityPoint point{worldX, worldZ};
                const float t = std::clamp(
                    Dot(Subtract(point, road.start), segment) /
                        segmentLengthSquared,
                    0.0f, 1.0f);
                const CityPoint nearest = Add(road.start, Scale(segment, t));
                const float distance =
                    std::sqrt(LengthSquared(Subtract(point, nearest)));
                if (distance > affectedRadius)
                    continue;
                float weight = 1.0f;
                if (distance > roadHalfWidth)
                    weight = 1.0f - SmoothStep(
                        (distance - roadHalfWidth) /
                        std::max(shoulderWidth, 1.0e-3f));
                const std::size_t sample =
                    static_cast<std::size_t>(z) * resolution + x;
                const float target =
                    std::lerp(startHeight, endHeight, t);
                targetAccumulation[sample] += target * weight;
                weightAccumulation[sample] += weight;
                maximumWeight[sample] = std::max(maximumWeight[sample], weight);
            }
        }
    }

    for (std::size_t i = 0; i < heights.size(); ++i) {
        const float accumulatedWeight = weightAccumulation[i];
        if (accumulatedWeight <= 1.0e-5f)
            continue;
        const float target = targetAccumulation[i] / accumulatedWeight;
        heights[i] = std::lerp(sourceHeights[i], target,
                               maximumWeight[i]);
    }
    return true;
}

} // namespace ag3d::pcg

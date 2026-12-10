#include "PCG/v22c/PropLibrary.h"

#include <algorithm>
#include <cmath>

namespace ag3d::pcg::v22c {

// -----------------------------------------------------------------------------
// Helper: build cumulative arc‑length table for a spline.
// -----------------------------------------------------------------------------
static std::vector<float> BuildArcLengthTable(const std::vector<CityPoint>& points) {
    std::size_t n = points.size();
    if (n < 2) return {};
    std::vector<float> arc(n, 0.0f);
    for (std::size_t i = 1; i < n; ++i) {
        float dx = points[i].x - points[i - 1].x;
        float dz = points[i].z - points[i - 1].z;
        arc[i] = arc[i - 1] + std::sqrt(dx * dx + dz * dz);
    }
    return arc;
}

// -----------------------------------------------------------------------------
// Helper: given arc length s, find position and tangent yaw along the spline.
// -----------------------------------------------------------------------------
static void PointAtArcLength(const std::vector<CityPoint>& points,
                              const std::vector<float>& arc,
                              float s,
                              CityPoint& outPos,
                              float& outYaw) {
    std::size_t n = points.size();
    if (n < 2) {
        outPos = ag3d::pcg::CityPoint{0.0f, 0.0f};
        outYaw = 0.0f;
        return;
    }
    const float total = arc.back();
    if (s <= 0.0f) {
        outPos = points.front();
        outYaw = 0.0f;
        return;
    }
    if (s >= total) {
        outPos = points.back();
        const std::size_t last = n - 1;
        outYaw = std::atan2(points[last].x - points[last - 1].x,
                            points[last].z - points[last - 1].z);
        return;
    }

    // binary search for the segment where arc[i] <= s < arc[i+1].
    // Upper-mid variant so lo always advances (no infinite loop).
    std::size_t lo = 1, hi = n - 1;
    while (lo < hi) {
        std::size_t mid = lo + (hi - lo + 1) / 2;
        if (arc[mid] <= s)
            lo = mid;
        else
            hi = mid - 1;
    }
    // The caller indexes arc[i+1]/points[i+1], so keep i <= n-2.
    if (lo > n - 2)
        lo = n - 2;
    const std::size_t i = lo;
    const float segLen = std::max(arc[i + 1] - arc[i], 1.0e-5f);
    const float t = (s - arc[i]) / segLen;
    const CityPoint& p0 = points[i];
    const CityPoint& p1 = points[i + 1];
    outPos.x = p0.x + (p1.x - p0.x) * t;
    outPos.z = p0.z + (p1.z - p0.z) * t;
    outYaw = std::atan2(p1.x - p0.x, p1.z - p0.z);
}

// -----------------------------------------------------------------------------
// Determine the lateral side (+1 or -1) for a prop type on a given spline.
// Uses HashCombine for deterministic side selection.
// side = +1 means right-of-forward, -1 means left-of-forward.
// -----------------------------------------------------------------------------
static int SideForType(std::uint32_t seed, std::size_t typeIdx) {
    std::uint32_t h = ag3d::HashCombine(seed, static_cast<std::uint32_t>(typeIdx));
    // Use low 15 bits to pick +1 or -1
    int side = ((h & 0x7FFF) < 0x4000) ? 1 : -1;
    return side;
}

// -----------------------------------------------------------------------------
// Place props along a single lane spline using deterministic RNG.
// -----------------------------------------------------------------------------
std::vector<PlacedProp> PlacePropsAlongSpline(
    const std::vector<CityPoint>& splinePoints,
    float roadWidth,
    const PropPlacementParams& params,
    std::uint32_t splineIndex) {

    std::vector<PlacedProp> out;

    std::size_t np = splinePoints.size();
    if (np < 2) return out;

    // Arc‑length table
    auto arc = BuildArcLengthTable(splinePoints);
    const float total = arc.back();
    if (total < 1.0f) return out;

    const float latClearance = roadWidth * 0.5f + params.minSpacing;
    const float maxLat = std::min(latClearance, params.maxLateralOffset);

    // Deterministic RNG seeded per spline
    ag3d::DeterministicRng rng(
        ag3d::HashCombine(params.seed, splineIndex + 1));

    // Place each prop type at its characteristic spacing.
    for (std::size_t t = 0; t < 13; ++t) {
        CityStreetPropType type = static_cast<CityStreetPropType>(t);
        const PropCatalogEntry& cat = PropCatalog[t];

        float baseSpacing = cat.footprint;
        if (baseSpacing <= 0.0f) baseSpacing = 1.0f;

        // Max props on this spline for this type, weighted by density.
        // NOTE: float->uint truncation here deleted every weight<1.0 type
        // (PalmTree 0.8, BusShelter 0.9, CafeUmbrella 0.9) from all cities.
        std::uint32_t maxProps = params.maxPropsPerSpline;
        if (cat.weight > 0.0f) {
            maxProps = std::max(1u, static_cast<std::uint32_t>(
                std::ceil(static_cast<float>(maxProps) * cat.weight)));
        }

        // Deterministic start offset along the spline.
        // Use Hash01 to get a repeatable [0,1) factor, then scale by footprint.
        float startFrac = static_cast<float>(ag3d::Hash32(
            ag3d::HashCombine(params.seed, splineIndex + 10 + t)) % 1000u) / 1000.0f;
        float startS = startFrac * baseSpacing;

        if (startS > total) startS = std::fmod(startS, total);

        std::uint32_t count = 0;
        for (float s = startS; s <= total - 0.5f; s += baseSpacing) {
            if (count >= maxProps) break;

            // Lateral offset: at least cat.clearance m from the centreline,
            // capped by the road-edge bound and maxLateralOffset.
            float lateralMag = std::max(cat.clearance,
                                        std::min(latClearance, params.maxLateralOffset));

            // Deterministic side for this type on this spline.
            int side = SideForType(params.seed, t);
            float lateral = lateralMag * side;

            // Small deterministic jitter along the spline.
            float jitterS = rng.NextFloat01() * params.spacingJitter;
            if (count % 2 == 1) jitterS = -jitterS;

            CityPoint pos;
            float yaw;
            PointAtArcLength(splinePoints, arc, s + jitterS, pos, yaw);

            // Apply lateral offset vector perpendicular to forward direction.
            float forwardX = std::sin(yaw);
            float forwardZ = std::cos(yaw);
            // Right‑hand normal in XZ (90° clockwise from forward).
            float rightX = forwardZ;
            float rightZ = -forwardX;
            float offsetX = rightX * lateral;
            float offsetZ = rightZ * lateral;

            pos.x += offsetX;
            pos.z += offsetZ;

            // Scale with small deterministic variation.
            float scale = 0.9f + rng.NextFloat01() * 0.2f;

            PlacedProp pr;
            pr.type = type;
            pr.position[0] = pos.x;
            pr.position[2] = pos.z;
            pr.position[1] = 0.0f;
            pr.yaw = yaw;
            pr.scale = scale;
            pr.arcLength = s;
            pr.zone = PlacedProp::Zone::AlongSpline;
            out.push_back(pr);

            ++count;
        }
    }

    // Sort by arcLength for deterministic ordering.
    std::sort(out.begin(), out.end(),
              [](const PlacedProp& a, const PlacedProp& b) { return a.arcLength < b.arcLength; });

    // Deduplicate props whose centres are closer than minSpacing.
    std::vector<PlacedProp> deduped;
    for (const auto& p : out) {
        bool tooClose = false;
        for (const auto& q : deduped) {
            float dx = p.position[0] - q.position[0];
            float dz = p.position[2] - q.position[2];
            if (dx * dx + dz * dz < params.minSpacing * params.minSpacing) {
                tooClose = true;
                break;
            }
        }
        if (!tooClose) deduped.push_back(p);
    }
    return deduped;
}

// -----------------------------------------------------------------------------
// Place props at an intersection.
// -----------------------------------------------------------------------------
std::vector<PlacedProp> PlacePropsAtIntersection(
    const CityRoadIntersection& intersection,
    float roadWidth,
    const PropPlacementParams& params,
    std::uint32_t splineIndex) {

    std::vector<PlacedProp> out;

    const float totalClearance = roadWidth * 0.5f + params.minSpacing;
    const float innerClearance = std::max(totalClearance - 1.0f, 0.0f);

    CityPoint centre = intersection.position;

    // Normalise axis direction vectors (XZ only).
    CityPoint axisU = intersection.axisUDirection;
    CityPoint axisV = intersection.axisVDirection;
    float lenU = std::hypot(axisU.x, axisU.z);
    float lenV = std::hypot(axisV.x, axisV.z);
    if (lenU > 0.0f) { axisU.x /= lenU; axisU.z /= lenU; }
    if (lenV > 0.0f) { axisV.x /= lenV; axisV.z /= lenV; }

    // Deterministic RNG for this intersection.
    ag3d::DeterministicRng rng(
        ag3d::HashCombine(params.seed, splineIndex + 100));

    // Traffic lights at flagged ends (inset 1.0 m from centre).
    {
        float s = 1.0f;
        CityPoint pos;
        pos.x = centre.x + axisU.x * s;
        pos.z = centre.z + axisU.z * s;
        float yaw = std::atan2(axisU.x, axisU.z);
        PlacedProp pl;
        pl.type = CityStreetPropType::TrafficLight;
        pl.position[0] = pos.x;
        pl.position[2] = pos.z;
        pl.position[1] = 0.0f;
        pl.yaw = yaw;
        pl.scale = 1.0f;
        pl.arcLength = s;
        pl.zone = PlacedProp::Zone::AtIntersectionStart;
        out.push_back(pl);
    }
    {
        float s = -1.0f;
        CityPoint pos;
        pos.x = centre.x + axisU.x * s;
        pos.z = centre.z + axisU.z * s;
        float yaw = std::atan2(axisU.x, axisU.z);
        PlacedProp pl;
        pl.type = CityStreetPropType::TrafficLight;
        pl.position[0] = pos.x;
        pl.position[2] = pos.z;
        pl.position[1] = 0.0f;
        pl.yaw = yaw;
        pl.scale = 1.0f;
        pl.arcLength = s;
        pl.zone = PlacedProp::Zone::AtIntersectionEnd;
        out.push_back(pl);
    }

    // Scatter 8 perimeter props at deterministic angular intervals.
    const std::size_t perimeterCount = 8;
    for (std::size_t i = 0; i < perimeterCount; ++i) {
        // Angular jitter derived from hash so it's repeatable per seed+i.
        float angle = (kTwoPi * i) / perimeterCount +
                      rng.NextFloat01() * kHalfPi;
        float r = std::min(innerClearance, 5.0f);
        float cx = centre.x + std::cos(angle) * r;
        float cz = centre.z + std::sin(angle) * r;
        float yaw = angle + kHalfPi;  // face radially outward

        // Choose prop type deterministically from the 13 catalog entries.
        std::uint32_t typeHash = ag3d::HashCombine(params.seed, splineIndex + 100 + i);
        std::size_t typeIdx = (typeHash % 13);
        CityStreetPropType type = static_cast<CityStreetPropType>(typeIdx);

        const PropCatalogEntry& cat = PropCatalog[static_cast<std::size_t>(type)];

        PlacedProp pl;
        pl.type = type;
        pl.position[0] = cx;
        pl.position[2] = cz;
        pl.position[1] = 0.0f;
        pl.yaw = yaw;
        // Scale based on catalog weight (smaller weight => smaller scale).
        pl.scale = 0.85f + (cat.weight / 2.0f) * 0.2f;
        pl.arcLength = 0.0f;
        pl.zone = PlacedProp::Zone::AtIntersectionStart;
        out.push_back(pl);
    }

    // Sort by distance from intersection centre.
    std::sort(out.begin(), out.end(),
              [&centre](const PlacedProp& a, const PlacedProp& b) {
                  return std::hypot(a.position[0] - centre.x,
                                    a.position[2] - centre.z) <
                         std::hypot(b.position[0] - centre.x,
                                      b.position[2] - centre.z);
              });

    return out;
}

// -----------------------------------------------------------------------------
// Generate the full street‑prop catalogue for a whole road grid.
// -----------------------------------------------------------------------------
std::vector<PlacedProp> GenerateStreetProps(
    const std::vector<CityRoadSegment>& roads,
    const std::vector<CityRoadIntersection>& intersections,
    const CityRoadGridSettings& settings) {

    std::vector<PlacedProp> allProps;

    for (std::size_t r = 0; r < roads.size(); ++r) {
        const auto& seg = roads[r];
        // Build a minimal 2‑point centreline from segment start/end.
        std::vector<CityPoint> centreline = {
            {seg.start.x, seg.start.z},
            {seg.end.x, seg.end.z}
        };

        PropPlacementParams params;
        params.seed = settings.seed;
        params.maxPropsPerSpline = 64;

        auto splineProps = PlacePropsAlongSpline(centreline, seg.width, params, static_cast<std::uint32_t>(r));
        allProps.insert(allProps.end(), splineProps.begin(), splineProps.end());
    }

    // Intersection props.
    for (std::size_t i = 0; i < intersections.size(); ++i) {
        PropPlacementParams iparams;
        iparams.seed = settings.seed;
        iparams.maxPropsPerSpline = 16;
        auto interProps = PlacePropsAtIntersection(intersections[i], 4.5f, iparams, static_cast<std::uint32_t>(i));
        allProps.insert(allProps.end(), interProps.begin(), interProps.end());
    }

    // Hard cap as per CityRoadGrid spec.
    if (allProps.size() > 4096) {
        allProps.resize(4096);
    }

    // Final deterministic sort by position magnitude.
    std::sort(allProps.begin(), allProps.end(),
              [](const PlacedProp& a, const PlacedProp& b) {
                  return std::hypot(a.position[0], a.position[2]) <
                         std::hypot(b.position[0], b.position[2]);
              });

    return allProps;
}

} // namespace ag3d::pcg::v22c
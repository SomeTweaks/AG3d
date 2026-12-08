// =============================================================================
//  v22/StreetFurniture.cpp
//  Implementation of the deterministic street-prop placement.
// =============================================================================

#include "PCG/v22/StreetFurniture.h"

#include <algorithm>
#include <cmath>

namespace ag3d::pcg::v22 {
namespace {

constexpr float kBinOffsetFromBench = 2.4f;   // trash bin sits this far past a bench
constexpr float kCornerMargin = 1.0f;         // extra visibility margin at kinks
constexpr float kTrafficLightInset = 4.0f;    // distance from the flagged end
constexpr float kTrafficLightLateral = 0.7f;  // beyond the road edge

}  // namespace

std::vector<StreetProp> StreetFurnitureGenerator::Generate(
    const std::vector<LaneSpline>& splines, const StreetFurnitureParams& paramsIn) {
    StreetFurnitureParams p = paramsIn;
    p.lamppostSpacing = std::max(p.lamppostSpacing, 4.0f);
    p.benchSpacing = std::max(p.benchSpacing, 6.0f);
    p.hydrantSpacing = std::max(p.hydrantSpacing, 8.0f);
    p.sidewalkOffset = std::clamp(p.sidewalkOffset, 0.3f, 6.0f);
    p.intersectionClearance = std::max(p.intersectionClearance, 2.0f);

    std::vector<StreetProp> out;
    for (std::uint32_t si = 0; si < splines.size(); ++si) {
        const LaneSpline& sp = splines[si];
        const std::size_t np = sp.points.size();
        if (np < 2) continue;

        // Cumulative arc length.
        std::vector<float> arc(np, 0.0f);
        for (std::size_t i = 1; i < np; ++i) {
            const float dx = sp.points[i].x - sp.points[i - 1].x;
            const float dz = sp.points[i].z - sp.points[i - 1].z;
            arc[i] = arc[i - 1] + std::sqrt(dx * dx + dz * dz);
        }
        const float total = arc.back();
        if (total < 1.0f) continue;

        const float width = std::max(sp.roadWidth, 3.0f);
        const float lat = width * 0.5f + p.sidewalkOffset;
        DeterministicRng rng(HashCombine(p.seed, si + 1));

        auto segYaw = [&](std::size_t i) {
            return std::atan2(sp.points[i + 1].x - sp.points[i].x,
                              sp.points[i + 1].z - sp.points[i].z);
        };
        auto pointAt = [&](float s, float& yawOut) -> SplinePoint {
            std::size_t i = 0;
            while (i + 2 < np && arc[i + 1] < s) ++i;
            const float segLen = std::max(arc[i + 1] - arc[i], 1.0e-5f);
            const float t = std::clamp((s - arc[i]) / segLen, 0.0f, 1.0f);
            SplinePoint r{};
            r.x = sp.points[i].x + (sp.points[i + 1].x - sp.points[i].x) * t;
            r.y = sp.points[i].y + (sp.points[i + 1].y - sp.points[i].y) * t;
            r.z = sp.points[i].z + (sp.points[i + 1].z - sp.points[i].z) * t;
            yawOut = segYaw(i);
            return r;
        };
        // Clearance rules: kink visibility margin + intersection zones.
        auto blocked = [&](float s) {
            for (std::size_t k = 1; k + 1 < np; ++k) {
                if (std::fabs(s - arc[k]) < lat + kCornerMargin) return true;
            }
            if (sp.startAtIntersection && s < p.intersectionClearance) return true;
            if (sp.endAtIntersection && s > total - p.intersectionClearance) return true;
            return false;
        };

        std::uint32_t count = 0;
        auto emit = [&](StreetPropKind kind, const SplinePoint& pt, float tanYaw,
                        float side, float faceYaw, float s) {
            if (count >= p.maxPropsPerSpline) return;
            ++count;
            StreetProp pr{};
            pr.type = kind;
            pr.pos[0] = pt.x + std::cos(tanYaw) * lat * side;
            pr.pos[1] = pt.y;
            pr.pos[2] = pt.z - std::sin(tanYaw) * lat * side;
            pr.yaw = faceYaw;
            pr.scale = 0.95f + rng.NextFloat01() * 0.10f;
            pr.splineIndex = si;
            pr.arcLength = s;
            out.push_back(pr);
        };

        // Lampposts: exact spacing, alternating sides.
        {
            int i = 0;
            for (float s = p.lamppostSpacing * 0.5f; s <= total - 0.5f;
                 s += p.lamppostSpacing, ++i) {
                if (blocked(s)) continue;
                const float side = (i % 2 == 0) ? 1.0f : -1.0f;
                float yaw = 0.0f;
                const SplinePoint pt = pointAt(s, yaw);
                emit(StreetPropKind::Lamppost, pt, yaw, side,
                     yaw - side * kHalfPi + rng.NextRange(-0.05f, 0.05f), s);
            }
        }
        // Benches + bins: one deterministic side per spline.
        {
            const float benchSide = (si % 2 == 0) ? 1.0f : -1.0f;
            for (float s = p.benchSpacing * 0.6f; s <= total - 1.0f;
                 s += p.benchSpacing) {
                if (blocked(s)) continue;
                float yaw = 0.0f;
                const SplinePoint pt = pointAt(s, yaw);
                emit(StreetPropKind::Bench, pt, yaw, benchSide,
                     yaw - benchSide * kHalfPi + rng.NextRange(-0.07f, 0.07f), s);
                const float binS = s + kBinOffsetFromBench;
                if (binS <= total - 0.5f && !blocked(binS)) {
                    float yaw2 = 0.0f;
                    const SplinePoint pt2 = pointAt(binS, yaw2);
                    emit(StreetPropKind::TrashBin, pt2, yaw2, benchSide,
                         yaw2 - benchSide * kHalfPi, binS);
                }
            }
        }
        // Hydrants: opposite side from the benches.
        {
            const float hydrantSide = (si % 2 == 0) ? -1.0f : 1.0f;
            for (float s = p.hydrantSpacing * 0.5f; s <= total - 0.5f;
                 s += p.hydrantSpacing) {
                if (blocked(s)) continue;
                float yaw = 0.0f;
                const SplinePoint pt = pointAt(s, yaw);
                emit(StreetPropKind::FireHydrant, pt, yaw, hydrantSide, yaw, s);
            }
        }
        // Traffic lights at flagged intersection ends, facing oncoming traffic.
        if (sp.startAtIntersection) {
            float yaw = 0.0f;
            const SplinePoint pt = pointAt(kTrafficLightInset, yaw);
            emit(StreetPropKind::TrafficLight, pt, yaw, 1.0f, yaw + kPi,
                 kTrafficLightInset);
        }
        if (sp.endAtIntersection) {
            float yaw = 0.0f;
            const SplinePoint pt = pointAt(total - kTrafficLightInset, yaw);
            emit(StreetPropKind::TrafficLight, pt, yaw, 1.0f, yaw + kPi,
                 total - kTrafficLightInset);
        }
    }
    return out;
}

}  // namespace ag3d::pcg::v22

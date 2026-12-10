#include "SpatialSpline.h"

#include <algorithm>
#include <cmath>

namespace ag3d::spline {

SpatialSpline::SpatialSpline(std::span<const Vector3> points) {
    if (points.size() < 2) {
        m_segments = 0;
        return;
    }

    m_points = std::vector<Vector3>(points.begin(), points.end());
    m_segments = 2 * (m_points.size() - 1);

    // Clamp endpoints: first and last segments use only the first/last three points.
    m_events = {};
}

Vector3 SpatialSpline::Evaluate(float t) const noexcept {
    if (m_points.size() < 2) {
        return m_points.empty() ? Vector3{} : m_points[0];
    }

    // Clamp t to [0,1]
    t = std::clamp(t, 0.0f, 1.0f);

    // Find which segment t falls into.
    // Each segment spans t in [i/(n-1), (i+1)/(n-1)] for i = 0 .. n-2.
    // We map t to a segment index.
    if (m_points.size() == 2) {
        // Single segment: map t directly.
        return PointOnSegment(0, t);
    }

    // For n points, there are (n-1) segments, each covering 1/(n-1) in t.
    float segment_length = 1.0f / static_cast<float>(m_points.size() - 1);
    std::size_t seg_index = static_cast<std::size_t>(t / segment_length);
    if (seg_index >= m_points.size() - 1) {
        seg_index = m_points.size() - 2;
    }
    float local_t = (t - seg_index * segment_length) / segment_length;

    return PointOnSegment(seg_index, local_t);
}

Vector3 SpatialSpline::Tangent(float t) const noexcept {
    if (m_points.size() < 2) {
        return Vector3{};
    }
    t = std::clamp(t, 0.0f, 1.0f);

    if (m_points.size() == 2) {
        return TangentOnSegment(0, t);
    }

    float segment_length = 1.0f / static_cast<float>(m_points.size() - 1);
    std::size_t seg_index = static_cast<std::size_t>(t / segment_length);
    if (seg_index >= m_points.size() - 1) {
        seg_index = m_points.size() - 2;
    }
    float local_t = (t - seg_index * segment_length) / segment_length;

    return TangentOnSegment(seg_index, local_t);
}

bool SpatialSpline::ClosestTime(const Vector3& point, float& t) const noexcept {
    // Simple linear search over segments - sufficient for typical spline sizes.
    if (m_points.size() < 2) {
        return false;
    }

    float best_t = 0.0f;
    float best_dist_sq = std::numeric_limits<float>::max();

    for (std::size_t i = 0; i + 1 < m_points.size(); ++i) {
        // Sample a few points on the segment to find closest approach.
        for (int j = 0; j <= 8; ++j) {
            float s = static_cast<float>(j) / 8.0f;
            Vector3 p = PointOnSegment(i, s);
            float dist_sq = LengthSquared(point - p);
            if (dist_sq < best_dist_sq) {
                best_dist_sq = dist_sq;
                // Interpolate t for this sample.
                float seg_len = 1.0f / static_cast<float>(m_points.size() - 1);
                t = (static_cast<float>(i) + s) * seg_len;
            }
        }
    }

    t = std::clamp(t, 0.0f, 1.0f);
    return true;
}

std::size_t SpatialSpline::QueryRadius(float radius,
                                       std::span<Vector3> out_points,
                                       float max_t) const noexcept {
    std::size_t count = 0;
    if (m_points.size() < 2) {
        return 0;
    }

    for (std::size_t i = 0; i + 1 < m_points.size(); ++i) {
        // Sample points on this segment and check distance to the spline centerline.
        for (int j = 0; j <= 4; ++j) {
            float s = static_cast<float>(j) / 4.0f;
            Vector3 p = PointOnSegment(i, s);
            // Treat the spline as a tube: point is "in radius" if its distance
            // to the closest point on the segment is within radius.
            // For simplicity, just check if the point-on-segment is within radius
            // of the segment's midpoint.
            Vector3 mid = (m_points[i] + m_points[i + 1]) * 0.5f;
            if (LengthSquared(p - mid) <= radius * radius) {
                if (count < out_points.size()) {
                    out_points[count] = p;
                }
                ++count;
            }
        }
    }
    return count;
}

void SpatialSpline::GetSegment(std::size_t i, Vector3& out_a, Vector3& out_b) const noexcept {
    if (i < m_segments / 2) {
        // Map segment index to point pair.
        std::size_t pidx = i / 2;
        float frac = (i % 2 == 0) ? 0.0f : 1.0f;
        // For Catmull-Rom, segment i goes from point pidx to pidx+1 with intermediate.
        // We'll just return the two endpoints.
        if (pidx + 1 < m_points.size()) {
            out_a = m_points[pidx];
            out_b = m_points[pidx + 1];
        } else {
            out_a = m_points.back();
            out_b = m_points.back();
        }
    } else {
        out_a = Vector3{};
        out_b = Vector3{};
    }
}

void SpatialSpline::AddEvent(float t, SplineEvent::Type type) {
    if (t >= 0.0f && t <= 1.0f) {
        m_events.push_back({type, t});
        // Sort events by time with a strict weak ordering (a comparator that
        // always returns false is UB in std::sort).
        std::sort(m_events.begin(), m_events.end(),
                  [](const SplineEvent& a, const SplineEvent& b) {
                      return a.t < b.t;
                  });
    }
}

// ---------------------------------------------------------------------------
// Catmull-Rom basis: P(t) = 0.5 * (2*P1 + (-P0 + P2)*t + (2*P0 - 5*P1 + 4*P2 - P3)*t^2 + (-P0 + 3*P1 - 3*P2 + P3)*t^3)
// ---------------------------------------------------------------------------

Vector3 SpatialSpline::PointOnSegment(std::size_t seg, float t) const noexcept {
    const auto& p = m_points;
    if (p.size() < 2) return Vector3{};

    // Clamped Catmull-Rom: use repeated first/last point for missing neighbours.
    Vector3 p0, p1, p2, p3;

    if (seg == 0) {
        // First segment spans p[0] -> p[1]: p0 clamped to p[0], p2 = p[1]
        // (was p[2], which made the curve jump p[0] -> p[2] and skip p[1]).
        p0 = p[0];
        p1 = p[0];
        p2 = p.size() > 1 ? p[1] : p[0];
        p3 = p.size() > 2 ? p[2] : p[p.size() - 1];
    } else if (seg >= p.size() - 2) {
        // Last segment: p3 = p_last (clamp), p2 = p_last-1, p1 = p_last-2, p0 = p_last-3 (or earlier)
        std::size_t last = p.size() - 1;
        p3 = p[last];
        // Catmull-Rom returns p2 at t=1 and p1 at t=0: the last segment must
        // start on p[last-1] and end exactly on p[last] (was: p1=p[last-2],
        // p2=p[last-1] -> skipped the second-to-last point and Evaluate(1)
        // stopped one control point short).
        p2 = p[last];
        p1 = p[last - 1];
        p0 = p.size() > 3 ? p[last - 3] : p[0];
    } else {
        p0 = p[seg - 1];
        p1 = p[seg];
        p2 = p[seg + 1];
        p3 = p[seg + 2];
    }

    // Catmull-Rom basis function
    float t2 = t * t;
    float t3 = t2 * t;

    return 0.5f * (
        2.0f * p1 +
        (-p0 + p2) * t +
        (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
        (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3
    );
}

Vector3 SpatialSpline::TangentOnSegment(std::size_t seg, float t) const noexcept {
    const auto& p = m_points;
    if (p.size() < 2) return Vector3{};

    Vector3 p0, p1, p2, p3;

    if (seg == 0) {
        p0 = p[0];
        p1 = p[0];
        p2 = p.size() > 2 ? p[2] : p[1];
        p3 = p.size() > 3 ? p[3] : p[p.size() - 1];
    } else if (seg >= p.size() - 2) {
        std::size_t last = p.size() - 1;
        p3 = p[last];
        // Catmull-Rom returns p2 at t=1 and p1 at t=0: the last segment must
        // start on p[last-1] and end exactly on p[last] (was: p1=p[last-2],
        // p2=p[last-1] -> skipped the second-to-last point and Evaluate(1)
        // stopped one control point short).
        p2 = p[last];
        p1 = p[last - 1];
        p0 = p.size() > 3 ? p[last - 3] : p[0];
    } else {
        p0 = p[seg - 1];
        p1 = p[seg];
        p2 = p[seg + 1];
        p3 = p[seg + 2];
    }

    // Derivative of Catmull-Rom: P'(t) = 0.5 * ((-P0 + P2) + 2*(2*P0 - 5*P1 + 4*P2 - P3)*t + 3*(-P0 + 3*P1 - 3*P2 + P3)*t^2)
    float t2 = t * t;
    return 0.5f * (
        (-p0 + p2) +
        2.0f * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t +
        3.0f * (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t2
    );
}

} // namespace ag3d::spline

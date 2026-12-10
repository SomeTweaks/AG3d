#pragma once

#include "../../Core/Math/AGMath.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ag3d::spline {

// A trigger event attachable to a spline node.
struct SplineEvent {
    enum class Type {
        SpawnNPC,
        TriggerPoliceChase,
        Explosion,
        CameraFlythrough,
        DeliveryPoint,
    };
    Type type;
    float t = 0.0f;  // normalized spline position [0,1] the event fires at
    // Additional data depending on type can be added here.
};

// Catmull-Rom spline in 3D, determined by a sequence of control points.
// All math is renderer-free and deterministic.
class SpatialSpline final {
public:
    // Build a spline from a list of points. The spline will pass through
    // all intermediate points (Catmull-Rom with clamped endpoints).
    explicit SpatialSpline(std::span<const Vector3> points);

    // Evaluate the spline position at a given normalized time [0,1].
    [[nodiscard]] Vector3 Evaluate(float t) const noexcept;

    // Evaluate the spline tangent at a given normalized time [0,1].
    [[nodiscard]] Vector3 Tangent(float t) const noexcept;

    // Find the closest point on the spline to a given world point, and
    // return the normalized time t along the spline (0..1).
    [[nodiscard]] bool ClosestTime(const Vector3& point, float& t) const noexcept;

    // Query radius around the spline (tube search).
    [[nodiscard]] std::size_t QueryRadius(float radius,
                                          std::span<Vector3> out_points,
                                          float max_t = 1.0f) const noexcept;

    // Number of segments in the spline (2 * (points - 1) for Catmull-Rom).
    [[nodiscard]] std::size_t SegmentCount() const noexcept { return m_segments; }

    // Get the i-th segment's start and end points.
    [[nodiscard]] void GetSegment(std::size_t i, Vector3& out_a, Vector3& out_b) const noexcept;

    // Add a SplineEvent at the given normalized time (0..1).
    void AddEvent(float t, SplineEvent::Type type);

    // Get all events sorted by time.
    [[nodiscard]] std::vector<SplineEvent> Events() const noexcept { return m_events; }

private:
    std::vector<Vector3> m_points;
    std::vector<SplineEvent> m_events;
    std::size_t m_segments{0};

    // Catmull-Rom basis matrix evaluation.
    [[nodiscard]] Vector3 PointOnSegment(std::size_t seg, float t) const noexcept;
    [[nodiscard]] Vector3 TangentOnSegment(std::size_t seg, float t) const noexcept;
};

} // namespace ag3d::spline

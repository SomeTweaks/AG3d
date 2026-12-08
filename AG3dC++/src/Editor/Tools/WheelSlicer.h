#pragma once

#include "../../Core/Math/AGMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::editor::tools {

// Represents a cylindrical wheel slice defined by a center point, radius, and
// height axis. The cylinder is defined in world space.
struct CylinderSlice {
    Vector3 center;      // Cylinder center position
    Vector3 axis;        // Cylinder up direction (usually Y-up)
    float radius;        // Cylinder radius
    float height;        // Cylinder half-height (full height = 2 * height)
    uint32_t id;         // Index identifying which wheel (FL, FR, RL, RR)
};

// Represents a sliced wheel sub-mesh with its own pivot/origin.
// The pivot is auto-computed as the geometric centre of the sliced vertices.
struct SlicedWheel {
    std::vector<Vector3> vertices;  // sliced triangle vertices
    std::vector<uint32_t> indices;  // triangle indices (from original mesh)
    Vector3 pivot;                  // auto-computed pivot centre
    float radius;                   // auto-computed from vertices
};

// Represents the result of a wheel slicing operation.
// The chassis is the original mesh minus all points/faces inside any of the 4
// cylinders. Each wheel is one of the 4 sliced cylinders.
struct WheelSlicingResult {
    // The remaining chassis mesh (vertices and indices, excluding wheel volumes)
    std::vector<Vector3> chassis_vertices;
    std::vector<uint32_t> chassis_indices;

    // The 4 sliced wheels
    SlicedWheel wheels[4];  // [0]=FrontLeft, [1]=FrontRight, [2]=RearLeft, [3]=RearRight

    // Suspension attachment points (one per wheel, in chassis local space)
    Vector3 suspension_attachment_points[4];

    // Custom vehicle name
    std::string vehicle_name;
};

// Slice a monolithic vehicle mesh using 4 bounding cylinders.
// - Cyliders are positioned/oriented by the user in world space.
// - All triangles inside each cylinder are carved out and form one wheel.
// - The remaining chassis mesh has all wheel volumes removed.
// - Suspension attachment points are auto-computed as the centre of each wheel's
//   base ring (the circle where the wheel meets the chassis).
// - Vehicle name is set by the user.
WheelSlicingResult SliceVehicleByCylinders(
    const std::vector<Vector3>& mesh_vertices,
    const std::vector<uint32_t>& mesh_indices,
    const std::array<CylinderSlice, 4>& cylinders,
    const std::string& vehicle_name);

// Compute the suspension attachment point for a given wheel.
// The attachment point is the centre of the wheel's base disc, projected onto
// the chassis along the cylinder axis.
// world_cylinder_center = wheel centre in world space
// world_cylinder_axis = wheel up direction in world space
// Return value is in chassis local space (inverse of the chassis transform).
// If the chassis has no transform given, world space is assumed and the result
// is the world-space centre of the wheel base.
Vector3 ComputeSuspensionAttachmentPoint(
    const CylinderSlice& wheel,
    const Vector3& chassis_centre);

} // namespace ag3d::editor::tools

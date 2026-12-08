#pragma once

#include "../../Core/Math/EngineTypes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace ag3d::world {

inline constexpr float kEpsilon = 1.0e-6f;

[[nodiscard]] inline constexpr float Saturate(float value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
}

[[nodiscard]] inline constexpr float Lerp(float from, float to, float t) noexcept {
    return from + (to - from) * Saturate(t);
}

[[nodiscard]] inline float MoveTowards(float current, float target, float maxDelta) noexcept {
    if (std::abs(target - current) <= maxDelta) {
        return target;
    }
    return current + std::copysign(maxDelta, target - current);
}

[[nodiscard]] inline constexpr Vector3 operator+(const Vector3& lhs, const Vector3& rhs) noexcept {
    return {lhs.x + rhs.x, lhs.y + rhs.y, lhs.z + rhs.z};
}

[[nodiscard]] inline constexpr Vector3 operator-(const Vector3& lhs, const Vector3& rhs) noexcept {
    return {lhs.x - rhs.x, lhs.y - rhs.y, lhs.z - rhs.z};
}

[[nodiscard]] inline constexpr Vector3 operator-(const Vector3& value) noexcept {
    return {-value.x, -value.y, -value.z};
}

[[nodiscard]] inline constexpr Vector3 operator*(const Vector3& value, float scalar) noexcept {
    return {value.x * scalar, value.y * scalar, value.z * scalar};
}

[[nodiscard]] inline constexpr Vector3 operator*(float scalar, const Vector3& value) noexcept {
    return value * scalar;
}

[[nodiscard]] inline constexpr Vector3 operator/(const Vector3& value, float scalar) noexcept {
    return {value.x / scalar, value.y / scalar, value.z / scalar};
}

inline constexpr Vector3& operator+=(Vector3& lhs, const Vector3& rhs) noexcept {
    lhs.x += rhs.x;
    lhs.y += rhs.y;
    lhs.z += rhs.z;
    return lhs;
}

inline constexpr Vector3& operator-=(Vector3& lhs, const Vector3& rhs) noexcept {
    lhs.x -= rhs.x;
    lhs.y -= rhs.y;
    lhs.z -= rhs.z;
    return lhs;
}

[[nodiscard]] inline constexpr float Dot(const Vector3& lhs, const Vector3& rhs) noexcept {
    return lhs.x * rhs.x + lhs.y * rhs.y + lhs.z * rhs.z;
}

[[nodiscard]] inline constexpr Vector3 Cross(const Vector3& lhs, const Vector3& rhs) noexcept {
    return {
        lhs.y * rhs.z - lhs.z * rhs.y,
        lhs.z * rhs.x - lhs.x * rhs.z,
        lhs.x * rhs.y - lhs.y * rhs.x,
    };
}

[[nodiscard]] inline constexpr float LengthSquared(const Vector3& value) noexcept {
    return Dot(value, value);
}

[[nodiscard]] inline float Length(const Vector3& value) noexcept {
    return std::sqrt(LengthSquared(value));
}

[[nodiscard]] inline float DistanceSquared(const Vector3& lhs, const Vector3& rhs) noexcept {
    return LengthSquared(lhs - rhs);
}

[[nodiscard]] inline float Distance(const Vector3& lhs, const Vector3& rhs) noexcept {
    return std::sqrt(DistanceSquared(lhs, rhs));
}

[[nodiscard]] inline Vector3 Normalize(const Vector3& value, const Vector3& fallback = {0.0f, 0.0f, 1.0f}) noexcept {
    const float lengthSquared = LengthSquared(value);
    if (lengthSquared <= kEpsilon * kEpsilon) {
        return fallback;
    }
    return value / std::sqrt(lengthSquared);
}

struct Aabb {
    Vector3 minimum{};
    Vector3 maximum{};

    [[nodiscard]] Vector3 Center() const noexcept {
        return (minimum + maximum) * 0.5f;
    }

    [[nodiscard]] Vector3 Extents() const noexcept {
        return (maximum - minimum) * 0.5f;
    }

    [[nodiscard]] bool IsValid() const noexcept {
        return minimum.x <= maximum.x
            && minimum.y <= maximum.y
            && minimum.z <= maximum.z;
    }

    [[nodiscard]] bool Contains(const Vector3& point) const noexcept {
        return point.x >= minimum.x && point.x <= maximum.x
            && point.y >= minimum.y && point.y <= maximum.y
            && point.z >= minimum.z && point.z <= maximum.z;
    }

    [[nodiscard]] bool Contains(const Aabb& bounds) const noexcept {
        return bounds.minimum.x >= minimum.x && bounds.maximum.x <= maximum.x
            && bounds.minimum.y >= minimum.y && bounds.maximum.y <= maximum.y
            && bounds.minimum.z >= minimum.z && bounds.maximum.z <= maximum.z;
    }

    [[nodiscard]] bool Overlaps(const Aabb& bounds) const noexcept {
        return minimum.x <= bounds.maximum.x && maximum.x >= bounds.minimum.x
            && minimum.y <= bounds.maximum.y && maximum.y >= bounds.minimum.y
            && minimum.z <= bounds.maximum.z && maximum.z >= bounds.minimum.z;
    }

    [[nodiscard]] float DistanceSquaredTo(const Vector3& point) const noexcept {
        const float dx = point.x < minimum.x
            ? minimum.x - point.x
            : (point.x > maximum.x ? point.x - maximum.x : 0.0f);
        const float dy = point.y < minimum.y
            ? minimum.y - point.y
            : (point.y > maximum.y ? point.y - maximum.y : 0.0f);
        const float dz = point.z < minimum.z
            ? minimum.z - point.z
            : (point.z > maximum.z ? point.z - maximum.z : 0.0f);
        return dx * dx + dy * dy + dz * dz;
    }

    [[nodiscard]] float DistanceTo(const Vector3& point) const noexcept {
        return std::sqrt(DistanceSquaredTo(point));
    }

    void Expand(float amount) noexcept {
        const float padding = std::max(0.0f, amount);
        minimum -= Vector3{padding, padding, padding};
        maximum += Vector3{padding, padding, padding};
    }

    [[nodiscard]] static Aabb Union(const Aabb& lhs, const Aabb& rhs) noexcept {
        Aabb result;
        result.minimum = {
            std::min(lhs.minimum.x, rhs.minimum.x),
            std::min(lhs.minimum.y, rhs.minimum.y),
            std::min(lhs.minimum.z, rhs.minimum.z),
        };
        result.maximum = {
            std::max(lhs.maximum.x, rhs.maximum.x),
            std::max(lhs.maximum.y, rhs.maximum.y),
            std::max(lhs.maximum.z, rhs.maximum.z),
        };
        return result;
    }
};

[[nodiscard]] inline Aabb NormalizeBounds(const Aabb& bounds) noexcept {
    Aabb result;
    result.minimum = {
        std::min(bounds.minimum.x, bounds.maximum.x),
        std::min(bounds.minimum.y, bounds.maximum.y),
        std::min(bounds.minimum.z, bounds.maximum.z),
    };
    result.maximum = {
        std::max(bounds.minimum.x, bounds.maximum.x),
        std::max(bounds.minimum.y, bounds.maximum.y),
        std::max(bounds.minimum.z, bounds.maximum.z),
    };

    if (result.maximum.x - result.minimum.x <= kEpsilon) {
        result.minimum.x -= 0.001f;
        result.maximum.x += 0.001f;
    }
    if (result.maximum.y - result.minimum.y <= kEpsilon) {
        result.minimum.y -= 0.001f;
        result.maximum.y += 0.001f;
    }
    if (result.maximum.z - result.minimum.z <= kEpsilon) {
        result.minimum.z -= 0.001f;
        result.maximum.z += 0.001f;
    }
    return result;
}

[[nodiscard]] inline Aabb MakeAabb(const Vector3& center, float radius) noexcept {
    const float extent = std::max(0.0f, radius);
    return NormalizeBounds({
        center - Vector3{extent, extent, extent},
        center + Vector3{extent, extent, extent},
    });
}

[[nodiscard]] inline Aabb MakeAabb(const Vector3& minimum, const Vector3& maximum) noexcept {
    return NormalizeBounds({minimum, maximum});
}

[[nodiscard]] inline Aabb DefaultWorldBounds() noexcept {
    return {
        {-10000.0f, -2000.0f, -10000.0f},
        {10000.0f, 4000.0f, 10000.0f},
    };
}

struct Plane {
    Vector3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;

    [[nodiscard]] float SignedDistance(const Vector3& point) const noexcept {
        return Dot(normal, point) + distance;
    }

    void Normalize() noexcept {
        const float length = Length(normal);
        if (length <= kEpsilon) {
            normal = {0.0f, 1.0f, 0.0f};
            distance = 0.0f;
            return;
        }
        const float inverse = 1.0f / length;
        normal = normal * inverse;
        distance *= inverse;
    }
};

// Plane-based view frustum. Planes use the convention dot(normal, point) +
// distance >= 0 for points inside the volume.
struct Frustum {
    std::array<Plane, 6> planes{};

    [[nodiscard]] bool ContainsPoint(const Vector3& point) const noexcept {
        for (const Plane& plane : planes) {
            if (plane.SignedDistance(point) < 0.0f) {
                return false;
            }
        }
        return true;
    }

    // Conservative AABB test: a box is rejected only when its positive vertex is
    // fully outside one plane. This never culls a visible box.
    [[nodiscard]] bool Intersects(const Aabb& bounds) const noexcept {
        for (const Plane& plane : planes) {
            const Vector3 positive{
                plane.normal.x >= 0.0f ? bounds.maximum.x : bounds.minimum.x,
                plane.normal.y >= 0.0f ? bounds.maximum.y : bounds.minimum.y,
                plane.normal.z >= 0.0f ? bounds.maximum.z : bounds.minimum.z,
            };
            if (plane.SignedDistance(positive) < 0.0f) {
                return false;
            }
        }
        return true;
    }

    // Matrix4x4 is interpreted as m[row][col] with column-vector clip-space
    // math. Set zeroToOneDepth for D3D-style [0, 1] depth ranges.
    [[nodiscard]] static Frustum FromViewProjection(
        const Matrix4x4& matrix,
        bool zeroToOneDepth = true) noexcept {
        const float* rows[4] = {
            matrix.m[0],
            matrix.m[1],
            matrix.m[2],
            matrix.m[3],
        };

        auto combine = [&rows](int lhs, float lhsSign, int rhs, float rhsSign) {
            Plane plane;
            plane.normal = {
                rows[lhs][0] * lhsSign + rows[rhs][0] * rhsSign,
                rows[lhs][1] * lhsSign + rows[rhs][1] * rhsSign,
                rows[lhs][2] * lhsSign + rows[rhs][2] * rhsSign,
            };
            plane.distance = rows[lhs][3] * lhsSign + rows[rhs][3] * rhsSign;
            plane.Normalize();
            return plane;
        };

        Frustum frustum;
        frustum.planes[0] = combine(3, 1.0f, 0, 1.0f); // left
        frustum.planes[1] = combine(3, 1.0f, 0, -1.0f); // right
        frustum.planes[2] = combine(3, 1.0f, 1, 1.0f); // bottom
        frustum.planes[3] = combine(3, 1.0f, 1, -1.0f); // top
        frustum.planes[4] = zeroToOneDepth
            ? combine(2, 1.0f, 2, 0.0f) // near: row2
            : combine(3, 1.0f, 2, 1.0f); // near: row3 + row2
        frustum.planes[5] = combine(3, 1.0f, 2, -1.0f); // far
        return frustum;
    }
};

} // namespace ag3d::world

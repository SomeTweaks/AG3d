#pragma once

// Shared deterministic math primitives for ag3dc++ simulation modules.
// Header-only, renderer-free and platform-free. Existing modules keep their
// local math headers; new modules use this one so tuning structs and tests
// share exactly the same operators and numerical conventions.

#include "EngineTypes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace ag3d {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;
inline constexpr float kHalfPi = 1.57079632679489661923f;
inline constexpr float kEpsilon = 1.0e-6f;
inline constexpr float kDegreesToRadians = kPi / 180.0f;
inline constexpr float kRadiansToDegrees = 180.0f / kPi;

[[nodiscard]] inline constexpr float Saturate(float value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
}

[[nodiscard]] inline constexpr float Lerp(float from, float to, float t) noexcept {
    return from + (to - from) * Saturate(t);
}

[[nodiscard]] inline constexpr float SmoothStep(float t) noexcept {
    const float clamped = Saturate(t);
    return clamped * clamped * (3.0f - 2.0f * clamped);
}

[[nodiscard]] inline constexpr float SmootherStep(float t) noexcept {
    const float clamped = Saturate(t);
    return clamped * clamped * clamped * (clamped * (clamped * 6.0f - 15.0f) + 10.0f);
}

[[nodiscard]] inline float MoveTowards(float current, float target, float maxDelta) noexcept {
    if (std::abs(target - current) <= maxDelta) {
        return target;
    }
    return current + std::copysign(maxDelta, target - current);
}

[[nodiscard]] inline float Wrap(float value, float period) noexcept {
    if (period <= kEpsilon) {
        return 0.0f;
    }
    float wrapped = std::fmod(value, period);
    if (wrapped < 0.0f) {
        wrapped += period;
    }
    return wrapped;
}

[[nodiscard]] inline float WrapAngle(float radians) noexcept {
    return Wrap(radians + kPi, kTwoPi) - kPi;
}

[[nodiscard]] inline float DegreesToRadians(float degrees) noexcept {
    return degrees * kDegreesToRadians;
}

[[nodiscard]] inline float RadiansToDegrees(float radians) noexcept {
    return radians * kRadiansToDegrees;
}

[[nodiscard]] inline bool ApproxEqual(float lhs, float rhs, float epsilon = 1.0e-4f) noexcept {
    return std::abs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------------------
// Vector3
// ---------------------------------------------------------------------------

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

[[nodiscard]] inline constexpr Vector3 operator*(const Vector3& lhs, const Vector3& rhs) noexcept {
    return {lhs.x * rhs.x, lhs.y * rhs.y, lhs.z * rhs.z};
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

inline constexpr Vector3& operator*=(Vector3& lhs, float scalar) noexcept {
    lhs.x *= scalar;
    lhs.y *= scalar;
    lhs.z *= scalar;
    return lhs;
}

[[nodiscard]] inline constexpr bool operator==(const Vector3& lhs, const Vector3& rhs) noexcept {
    return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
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

[[nodiscard]] inline Vector3 Normalize(const Vector3& value, const Vector3& fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    const float lengthSquared = LengthSquared(value);
    if (lengthSquared <= kEpsilon * kEpsilon) {
        return fallback;
    }
    return value / std::sqrt(lengthSquared);
}

[[nodiscard]] inline Vector3 SafeNormalize(const Vector3& value) noexcept {
    return Normalize(value, {0.0f, 0.0f, 0.0f});
}

[[nodiscard]] inline constexpr Vector3 Lerp(const Vector3& from, const Vector3& to, float t) noexcept {
    return from + (to - from) * Saturate(t);
}

[[nodiscard]] inline constexpr Vector3 Min(const Vector3& lhs, const Vector3& rhs) noexcept {
    return {std::min(lhs.x, rhs.x), std::min(lhs.y, rhs.y), std::min(lhs.z, rhs.z)};
}

[[nodiscard]] inline constexpr Vector3 Max(const Vector3& lhs, const Vector3& rhs) noexcept {
    return {std::max(lhs.x, rhs.x), std::max(lhs.y, rhs.y), std::max(lhs.z, rhs.z)};
}

[[nodiscard]] inline Vector3 Abs(const Vector3& value) noexcept {
    return {std::abs(value.x), std::abs(value.y), std::abs(value.z)};
}

[[nodiscard]] inline Vector3 Reflect(const Vector3& direction, const Vector3& normal) noexcept {
    return direction - normal * (2.0f * Dot(direction, normal));
}

[[nodiscard]] inline Vector3 ProjectOnPlane(const Vector3& vector, const Vector3& normal) noexcept {
    return vector - normal * Dot(vector, normal);
}

[[nodiscard]] inline Vector3 AnyOrthogonal(const Vector3& axis) noexcept {
    const Vector3 normalized = Normalize(axis, {0.0f, 1.0f, 0.0f});
    const Vector3 reference = std::abs(normalized.y) < 0.9f
        ? Vector3{0.0f, 1.0f, 0.0f}
        : Vector3{1.0f, 0.0f, 0.0f};
    return Normalize(Cross(normalized, reference));
}

[[nodiscard]] inline bool IsFinite(const Vector3& value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

// ---------------------------------------------------------------------------
// Quaternion (x, y, z, w), radians, right-handed, column-vector convention.
// ---------------------------------------------------------------------------

struct Quat;
[[nodiscard]] inline constexpr Quat operator*(const Quat& lhs, const Quat& rhs) noexcept;

[[nodiscard]] inline Matrix4x4 MatrixIdentity() noexcept;

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    [[nodiscard]] static constexpr Quat Identity() noexcept { return {}; }

    [[nodiscard]] static Quat FromAxisAngle(const Vector3& axis, float radians) noexcept {
        const Vector3 normalized = Normalize(axis, {0.0f, 1.0f, 0.0f});
        const float half = radians * 0.5f;
        const float sine = std::sin(half);
        return {normalized.x * sine, normalized.y * sine, normalized.z * sine, std::cos(half)};
    }

    [[nodiscard]] static Quat FromEuler(float pitch, float yaw, float roll) noexcept {
        const Quat qx = FromAxisAngle({1.0f, 0.0f, 0.0f}, pitch);
        const Quat qy = FromAxisAngle({0.0f, 1.0f, 0.0f}, yaw);
        const Quat qz = FromAxisAngle({0.0f, 0.0f, 1.0f}, roll);
        return qy * qx * qz;
    }

    [[nodiscard]] Quat Normalized() const noexcept {
        const float lengthSquared = x * x + y * y + z * z + w * w;
        if (lengthSquared <= kEpsilon * kEpsilon) {
            return Identity();
        }
        const float inverse = 1.0f / std::sqrt(lengthSquared);
        return {x * inverse, y * inverse, z * inverse, w * inverse};
    }

    [[nodiscard]] Quat Conjugate() const noexcept { return {-x, -y, -z, w}; }

    [[nodiscard]] Vector3 Rotate(const Vector3& value) const noexcept {
        const Vector3 u{x, y, z};
        const Vector3 t = Cross(u, value) * 2.0f;
        return value + t * w + Cross(u, t);
    }

    [[nodiscard]] Matrix4x4 ToMatrix() const noexcept;
};

[[nodiscard]] inline Matrix4x4 Quat::ToMatrix() const noexcept {
    const Quat q = Normalized();
    const float xx = q.x * q.x;
    const float yy = q.y * q.y;
    const float zz = q.z * q.z;
    const float xy = q.x * q.y;
    const float xz = q.x * q.z;
    const float yz = q.y * q.z;
    const float wx = q.w * q.x;
    const float wy = q.w * q.y;
    const float wz = q.w * q.z;

    Matrix4x4 result = MatrixIdentity();
    result.m[0][0] = 1.0f - 2.0f * (yy + zz);
    result.m[0][1] = 2.0f * (xy - wz);
    result.m[0][2] = 2.0f * (xz + wy);
    result.m[1][0] = 2.0f * (xy + wz);
    result.m[1][1] = 1.0f - 2.0f * (xx + zz);
    result.m[1][2] = 2.0f * (yz - wx);
    result.m[2][0] = 2.0f * (xz - wy);
    result.m[2][1] = 2.0f * (yz + wx);
    result.m[2][2] = 1.0f - 2.0f * (xx + yy);
    return result;
}

[[nodiscard]] inline constexpr Quat operator*(const Quat& lhs, const Quat& rhs) noexcept {
    return {
        lhs.w * rhs.x + lhs.x * rhs.w + lhs.y * rhs.z - lhs.z * rhs.y,
        lhs.w * rhs.y - lhs.x * rhs.z + lhs.y * rhs.w + lhs.z * rhs.x,
        lhs.w * rhs.z + lhs.x * rhs.y - lhs.y * rhs.x + lhs.z * rhs.w,
        lhs.w * rhs.w - lhs.x * rhs.x - lhs.y * rhs.y - lhs.z * rhs.z,
    };
}

[[nodiscard]] inline Quat Slerp(const Quat& from, const Quat& to, float t) noexcept {
    Quat a = from.Normalized();
    Quat b = to.Normalized();
    float cosine = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (cosine < 0.0f) {
        b = {-b.x, -b.y, -b.z, -b.w};
        cosine = -cosine;
    }
    if (cosine > 0.9995f) {
        return Quat{
            Lerp(a.x, b.x, t),
            Lerp(a.y, b.y, t),
            Lerp(a.z, b.z, t),
            Lerp(a.w, b.w, t),
        }.Normalized();
    }
    const float angle = std::acos(std::clamp(cosine, -1.0f, 1.0f));
    const float sine = std::sin(angle);
    const float weightA = std::sin((1.0f - Saturate(t)) * angle) / sine;
    const float weightB = std::sin(Saturate(t) * angle) / sine;
    return Quat{
        a.x * weightA + b.x * weightB,
        a.y * weightA + b.y * weightB,
        a.z * weightA + b.z * weightB,
        a.w * weightA + b.w * weightB,
    }.Normalized();
}

// ---------------------------------------------------------------------------
// Matrices. EngineTypes::Matrix4x4 is m[row][column], column-vector math.
// ---------------------------------------------------------------------------

[[nodiscard]] inline Matrix4x4 MatrixIdentity() noexcept {
    Matrix4x4 result{};
    result.m[0][0] = 1.0f;
    result.m[1][1] = 1.0f;
    result.m[2][2] = 1.0f;
    result.m[3][3] = 1.0f;
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixMultiply(const Matrix4x4& lhs, const Matrix4x4& rhs) noexcept {
    Matrix4x4 result{};
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += lhs.m[row][k] * rhs.m[k][column];
            }
            result.m[row][column] = sum;
        }
    }
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixTranslation(const Vector3& translation) noexcept {
    Matrix4x4 result = MatrixIdentity();
    result.m[0][3] = translation.x;
    result.m[1][3] = translation.y;
    result.m[2][3] = translation.z;
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixScale(const Vector3& scale) noexcept {
    Matrix4x4 result{};
    result.m[0][0] = scale.x;
    result.m[1][1] = scale.y;
    result.m[2][2] = scale.z;
    result.m[3][3] = 1.0f;
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixRotationX(float radians) noexcept {
    Matrix4x4 result = MatrixIdentity();
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    result.m[1][1] = c;
    result.m[1][2] = -s;
    result.m[2][1] = s;
    result.m[2][2] = c;
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixRotationY(float radians) noexcept {
    Matrix4x4 result = MatrixIdentity();
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    result.m[0][0] = c;
    result.m[0][2] = s;
    result.m[2][0] = -s;
    result.m[2][2] = c;
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixRotationZ(float radians) noexcept {
    Matrix4x4 result = MatrixIdentity();
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    result.m[0][0] = c;
    result.m[0][1] = -s;
    result.m[1][0] = s;
    result.m[1][1] = c;
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixTranspose(const Matrix4x4& value) noexcept {
    Matrix4x4 result{};
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            result.m[row][column] = value.m[column][row];
        }
    }
    return result;
}

[[nodiscard]] inline Vector3 TransformPoint(const Matrix4x4& matrix, const Vector3& point) noexcept {
    const float x = matrix.m[0][0] * point.x + matrix.m[0][1] * point.y + matrix.m[0][2] * point.z + matrix.m[0][3];
    const float y = matrix.m[1][0] * point.x + matrix.m[1][1] * point.y + matrix.m[1][2] * point.z + matrix.m[1][3];
    const float z = matrix.m[2][0] * point.x + matrix.m[2][1] * point.y + matrix.m[2][2] * point.z + matrix.m[2][3];
    const float w = matrix.m[3][0] * point.x + matrix.m[3][1] * point.y + matrix.m[3][2] * point.z + matrix.m[3][3];
    if (std::abs(w) > kEpsilon && std::abs(w - 1.0f) > kEpsilon) {
        const float inverse = 1.0f / w;
        return {x * inverse, y * inverse, z * inverse};
    }
    return {x, y, z};
}

[[nodiscard]] inline Vector3 TransformDirection(const Matrix4x4& matrix, const Vector3& direction) noexcept {
    return {
        matrix.m[0][0] * direction.x + matrix.m[0][1] * direction.y + matrix.m[0][2] * direction.z,
        matrix.m[1][0] * direction.x + matrix.m[1][1] * direction.y + matrix.m[1][2] * direction.z,
        matrix.m[2][0] * direction.x + matrix.m[2][1] * direction.y + matrix.m[2][2] * direction.z,
    };
}

[[nodiscard]] inline Matrix4x4 MatrixLookAt(const Vector3& eye, const Vector3& target, const Vector3& up) noexcept {
    const Vector3 forward = Normalize(target - eye, {0.0f, 0.0f, 1.0f});
    const Vector3 right = Normalize(Cross(forward, up), {1.0f, 0.0f, 0.0f});
    const Vector3 correctedUp = Cross(right, forward);

    Matrix4x4 result = MatrixIdentity();
    result.m[0][0] = right.x;
    result.m[0][1] = right.y;
    result.m[0][2] = right.z;
    result.m[1][0] = correctedUp.x;
    result.m[1][1] = correctedUp.y;
    result.m[1][2] = correctedUp.z;
    result.m[2][0] = -forward.x;
    result.m[2][1] = -forward.y;
    result.m[2][2] = -forward.z;
    result.m[0][3] = -Dot(right, eye);
    result.m[1][3] = -Dot(correctedUp, eye);
    result.m[2][3] = Dot(forward, eye);
    return result;
}

// D3D-style projection: depth in [0, 1], +Z forward in view space.
[[nodiscard]] inline Matrix4x4 MatrixPerspectiveFov(
    float verticalFovRadians,
    float aspectRatio,
    float nearPlane,
    float farPlane) noexcept {
    Matrix4x4 result{};
    const float tanHalf = std::tan(std::max(verticalFovRadians, 1.0e-3f) * 0.5f);
    const float safeAspect = std::max(aspectRatio, 1.0e-4f);
    result.m[0][0] = 1.0f / (safeAspect * tanHalf);
    result.m[1][1] = 1.0f / tanHalf;
    result.m[2][2] = farPlane / (farPlane - nearPlane);
    result.m[2][3] = -(farPlane * nearPlane) / (farPlane - nearPlane);
    result.m[3][2] = 1.0f;
    return result;
}

[[nodiscard]] inline Matrix4x4 MatrixOrthographic(
    float width,
    float height,
    float nearPlane,
    float farPlane) noexcept {
    Matrix4x4 result = MatrixIdentity();
    result.m[0][0] = 2.0f / std::max(width, 1.0e-4f);
    result.m[1][1] = 2.0f / std::max(height, 1.0e-4f);
    result.m[2][2] = 1.0f / std::max(farPlane - nearPlane, 1.0e-4f);
    result.m[2][3] = -nearPlane / std::max(farPlane - nearPlane, 1.0e-4f);
    return result;
}

// ---------------------------------------------------------------------------
// Bounds, rays, planes and primitive intersections.
// ---------------------------------------------------------------------------

struct Aabb {
    Vector3 minimum{};
    Vector3 maximum{};

    [[nodiscard]] Vector3 Center() const noexcept { return (minimum + maximum) * 0.5f; }
    [[nodiscard]] Vector3 Extents() const noexcept { return (maximum - minimum) * 0.5f; }
    [[nodiscard]] Vector3 Size() const noexcept { return maximum - minimum; }

    [[nodiscard]] bool IsValid() const noexcept {
        return minimum.x <= maximum.x && minimum.y <= maximum.y && minimum.z <= maximum.z;
    }

    [[nodiscard]] bool Contains(const Vector3& point) const noexcept {
        return point.x >= minimum.x && point.x <= maximum.x
            && point.y >= minimum.y && point.y <= maximum.y
            && point.z >= minimum.z && point.z <= maximum.z;
    }

    [[nodiscard]] bool Contains(const Aabb& other) const noexcept {
        return other.minimum.x >= minimum.x && other.maximum.x <= maximum.x
            && other.minimum.y >= minimum.y && other.maximum.y <= maximum.y
            && other.minimum.z >= minimum.z && other.maximum.z <= maximum.z;
    }

    [[nodiscard]] bool Overlaps(const Aabb& other) const noexcept {
        return minimum.x <= other.maximum.x && maximum.x >= other.minimum.x
            && minimum.y <= other.maximum.y && maximum.y >= other.minimum.y
            && minimum.z <= other.maximum.z && maximum.z >= other.minimum.z;
    }

    void Expand(float amount) noexcept {
        const float padding = std::max(0.0f, amount);
        minimum -= Vector3{padding, padding, padding};
        maximum += Vector3{padding, padding, padding};
    }

    [[nodiscard]] Aabb Expanded(float amount) const noexcept {
        Aabb result = *this;
        result.Expand(amount);
        return result;
    }

    [[nodiscard]] Vector3 ClosestPoint(const Vector3& point) const noexcept {
        return {
            std::clamp(point.x, minimum.x, maximum.x),
            std::clamp(point.y, minimum.y, maximum.y),
            std::clamp(point.z, minimum.z, maximum.z),
        };
    }

    [[nodiscard]] float DistanceSquaredTo(const Vector3& point) const noexcept {
        return DistanceSquared(ClosestPoint(point), point);
    }

    [[nodiscard]] float DistanceTo(const Vector3& point) const noexcept {
        return std::sqrt(DistanceSquaredTo(point));
    }

    [[nodiscard]] static Aabb Union(const Aabb& lhs, const Aabb& rhs) noexcept {
        return {Min(lhs.minimum, rhs.minimum), Max(lhs.maximum, rhs.maximum)};
    }

    [[nodiscard]] static Aabb FromCenterExtents(const Vector3& center, const Vector3& extents) noexcept {
        return {center - extents, center + extents};
    }
};

[[nodiscard]] inline Aabb NormalizeAabb(const Aabb& bounds) noexcept {
    Aabb result{Min(bounds.minimum, bounds.maximum), Max(bounds.minimum, bounds.maximum)};
    const float minimumExtent = 0.001f;
    for (int axis = 0; axis < 3; ++axis) {
        float* low = axis == 0 ? &result.minimum.x : (axis == 1 ? &result.minimum.y : &result.minimum.z);
        float* high = axis == 0 ? &result.maximum.x : (axis == 1 ? &result.maximum.y : &result.maximum.z);
        if (*high - *low <= minimumExtent) {
            *low -= minimumExtent * 0.5f;
            *high += minimumExtent * 0.5f;
        }
    }
    return result;
}

[[nodiscard]] inline Aabb MakeAabb(const Vector3& center, float radius) noexcept {
    const float extent = std::max(0.0f, radius);
    return NormalizeAabb({center - Vector3{extent, extent, extent}, center + Vector3{extent, extent, extent}});
}

struct Ray {
    Vector3 origin{};
    Vector3 direction{0.0f, 0.0f, 1.0f};

    [[nodiscard]] Vector3 At(float distance) const noexcept {
        return origin + direction * distance;
    }
};

struct RayHit {
    bool hit = false;
    float distance = std::numeric_limits<float>::max();
    Vector3 point{};
    Vector3 normal{0.0f, 1.0f, 0.0f};
    std::uint32_t id = 0xFFFFFFFFu;
};

// Slab test. direction need not be normalized; distance is returned in units of
// |direction| when normalizedDirection is false.
[[nodiscard]] inline RayHit IntersectRayAabb(
    const Ray& ray,
    const Aabb& bounds,
    float maxDistance = std::numeric_limits<float>::max(),
    bool normalizedDirection = true) noexcept {
    RayHit result;
    float tMin = 0.0f;
    float tMax = maxDistance;
    int hitAxis = -1;
    float hitSign = 0.0f;

    for (int axis = 0; axis < 3; ++axis) {
        const float origin = axis == 0 ? ray.origin.x : (axis == 1 ? ray.origin.y : ray.origin.z);
        const float direction = axis == 0 ? ray.direction.x : (axis == 1 ? ray.direction.y : ray.direction.z);
        const float minimum = axis == 0 ? bounds.minimum.x : (axis == 1 ? bounds.minimum.y : bounds.minimum.z);
        const float maximum = axis == 0 ? bounds.maximum.x : (axis == 1 ? bounds.maximum.y : bounds.maximum.z);

        if (std::abs(direction) <= kEpsilon) {
            if (origin < minimum || origin > maximum) {
                return result;
            }
            continue;
        }

        const float inverse = 1.0f / direction;
        float tNear = (minimum - origin) * inverse;
        float tFar = (maximum - origin) * inverse;
        float sign = -1.0f;
        if (tNear > tFar) {
            std::swap(tNear, tFar);
            sign = 1.0f;
        }
        if (tNear > tMin) {
            tMin = tNear;
            hitAxis = axis;
            hitSign = sign;
        }
        tMax = std::min(tMax, tFar);
        if (tMin > tMax) {
            return result;
        }
    }

    result.hit = true;
    result.distance = tMin;
    result.point = ray.At(tMin);
    if (hitAxis >= 0) {
        result.normal = {0.0f, 0.0f, 0.0f};
        if (hitAxis == 0) result.normal.x = hitSign;
        if (hitAxis == 1) result.normal.y = hitSign;
        if (hitAxis == 2) result.normal.z = hitSign;
    } else {
        result.normal = -Normalize(ray.direction);
    }
    if (!normalizedDirection && tMin != 0.0f) {
        // Distance in world units for non-normalized directions.
        result.distance = tMin * Length(ray.direction);
        result.point = ray.At(tMin);
    }
    return result;
}

[[nodiscard]] inline RayHit IntersectRaySphere(const Ray& ray, const Vector3& center, float radius) noexcept {
    RayHit result;
    const Vector3 offset = ray.origin - center;
    const float a = Dot(ray.direction, ray.direction);
    if (a <= kEpsilon) {
        return result;
    }
    const float b = 2.0f * Dot(offset, ray.direction);
    const float c = Dot(offset, offset) - radius * radius;
    const float discriminant = b * b - 4.0f * a * c;
    if (discriminant < 0.0f) {
        return result;
    }
    const float root = std::sqrt(discriminant);
    float t = (-b - root) / (2.0f * a);
    if (t < 0.0f) {
        t = (-b + root) / (2.0f * a);
    }
    if (t < 0.0f) {
        return result;
    }
    result.hit = true;
    result.distance = t;
    result.point = ray.At(t);
    result.normal = Normalize(result.point - center);
    return result;
}

struct Plane {
    Vector3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;

    [[nodiscard]] float SignedDistance(const Vector3& point) const noexcept {
        return Dot(normal, point) + distance;
    }

    [[nodiscard]] Vector3 Project(const Vector3& point) const noexcept {
        return point - normal * SignedDistance(point);
    }

    void Normalize() noexcept {
        const float length = Length(normal);
        if (length <= kEpsilon) {
            normal = {0.0f, 1.0f, 0.0f};
            distance = 0.0f;
            return;
        }
        const float inverse = 1.0f / length;
        normal *= inverse;
        distance *= inverse;
    }

    [[nodiscard]] static Plane FromPointNormal(const Vector3& point, const Vector3& normal) noexcept {
        Plane plane;
        plane.normal = ag3d::Normalize(normal);
        plane.distance = -Dot(plane.normal, point);
        return plane;
    }
};

[[nodiscard]] inline RayHit IntersectRayPlane(const Ray& ray, const Plane& plane) noexcept {
    RayHit result;
    const float denominator = Dot(plane.normal, ray.direction);
    if (std::abs(denominator) <= kEpsilon) {
        return result;
    }
    const float t = -(Dot(plane.normal, ray.origin) + plane.distance) / denominator;
    if (t < 0.0f) {
        return result;
    }
    result.hit = true;
    result.distance = t;
    result.point = ray.At(t);
    result.normal = plane.normal;
    return result;
}

struct Sphere {
    Vector3 center{};
    float radius = 1.0f;
};

struct Capsule {
    Vector3 a{};
    Vector3 b{};
    float radius = 0.5f;
};

[[nodiscard]] inline Vector3 ClosestPointOnSegment(const Vector3& point, const Vector3& a, const Vector3& b) noexcept {
    const Vector3 ab = b - a;
    const float denominator = Dot(ab, ab);
    if (denominator <= kEpsilon * kEpsilon) {
        return a;
    }
    const float t = Saturate(Dot(point - a, ab) / denominator);
    return a + ab * t;
}

[[nodiscard]] inline float DistanceSquaredToSegment(const Vector3& point, const Vector3& a, const Vector3& b) noexcept {
    return DistanceSquared(point, ClosestPointOnSegment(point, a, b));
}

[[nodiscard]] inline float SegmentSegmentDistanceSquared(
    const Vector3& p1,
    const Vector3& q1,
    const Vector3& p2,
    const Vector3& q2) noexcept {
    const Vector3 d1 = q1 - p1;
    const Vector3 d2 = q2 - p2;
    const Vector3 r = p1 - p2;
    const float a = Dot(d1, d1);
    const float e = Dot(d2, d2);
    const float f = Dot(d2, r);

    float s = 0.0f;
    float t = 0.0f;

    if (a <= kEpsilon && e <= kEpsilon) {
        return DistanceSquared(p1, p2);
    }
    if (a <= kEpsilon) {
        t = Saturate(f / e);
    } else {
        const float c = Dot(d1, r);
        if (e <= kEpsilon) {
            s = Saturate(-c / a);
        } else {
            const float b = Dot(d1, d2);
            const float denominator = a * e - b * b;
            if (denominator > kEpsilon) {
                s = Saturate((b * f - c * e) / denominator);
            }
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = Saturate(-c / a);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = Saturate((b - c) / a);
            }
        }
    }

    const Vector3 closest1 = p1 + d1 * s;
    const Vector3 closest2 = p2 + d2 * t;
    return DistanceSquared(closest1, closest2);
}

// Conservative capsule-vs-AABB test: the capsule is treated as a segment
// swept by a sphere, so the segment is tested against the box expanded by the
// capsule radius. Returns the closest separating direction when requested.
[[nodiscard]] inline bool CapsuleOverlapsAabb(
    const Capsule& capsule,
    const Aabb& bounds,
    Vector3* outNormal = nullptr) noexcept {
    const Aabb expanded = bounds.Expanded(capsule.radius);
    const Vector3 delta = capsule.b - capsule.a;
    const float segmentLengthSquared = Dot(delta, delta);

    bool overlaps = false;
    if (segmentLengthSquared <= kEpsilon * kEpsilon) {
        overlaps = expanded.Contains(capsule.a);
    } else {
        Ray ray{capsule.a, delta};
        const RayHit hit = IntersectRayAabb(ray, expanded, 1.0f, false);
        overlaps = hit.hit || expanded.Contains(capsule.a);
    }

    if (!overlaps) {
        return false;
    }

    if (outNormal != nullptr) {
        const Vector3 closestOnSegment = ClosestPointOnSegment(bounds.Center(), capsule.a, capsule.b);
        const Vector3 closestOnBox = bounds.ClosestPoint(closestOnSegment);
        Vector3 direction = closestOnSegment - closestOnBox;
        if (LengthSquared(direction) <= kEpsilon * kEpsilon) {
            // Segment point is inside the box: push out along the least
            // penetrating face.
            const Vector3 extents = bounds.Extents();
            const Vector3 local = closestOnSegment - bounds.Center();
            const float distances[3] = {
                extents.x - std::abs(local.x),
                extents.y - std::abs(local.y),
                extents.z - std::abs(local.z),
            };
            int axis = 0;
            if (distances[1] < distances[axis]) axis = 1;
            if (distances[2] < distances[axis]) axis = 2;
            direction = {0.0f, 0.0f, 0.0f};
            if (axis == 0) direction.x = local.x >= 0.0f ? 1.0f : -1.0f;
            if (axis == 1) direction.y = local.y >= 0.0f ? 1.0f : -1.0f;
            if (axis == 2) direction.z = local.z >= 0.0f ? 1.0f : -1.0f;
        }
        *outNormal = Normalize(direction, {0.0f, 1.0f, 0.0f});
    }
    return true;
}

// ---------------------------------------------------------------------------
// Deterministic hashing and RNG.
// ---------------------------------------------------------------------------

[[nodiscard]] inline std::uint32_t Hash32(std::uint32_t value) noexcept {
    value ^= value >> 16u;
    value *= 0x7FEB352Du;
    value ^= value >> 15u;
    value *= 0x846CA68Bu;
    value ^= value >> 16u;
    return value;
}

[[nodiscard]] inline std::uint32_t HashCombine(std::uint32_t seed, std::uint32_t value) noexcept {
    return Hash32(seed ^ (value + 0x9E3779B9u + (seed << 6u) + (seed >> 2u)));
}

[[nodiscard]] inline float HashToFloat01(std::uint32_t hash) noexcept {
    return static_cast<float>(hash >> 8u) * (1.0f / 16777216.0f);
}

class DeterministicRng final {
public:
    explicit constexpr DeterministicRng(std::uint32_t seed = 0x9E3779B9u) noexcept
        : m_state(seed == 0u ? 0x6D2B79F5u : seed) {}

    [[nodiscard]] std::uint32_t NextUInt32() noexcept {
        std::uint32_t value = m_state;
        value ^= value << 13u;
        value ^= value >> 17u;
        value ^= value << 5u;
        m_state = value;
        return value;
    }

    [[nodiscard]] float NextFloat01() noexcept {
        return static_cast<float>(NextUInt32() >> 8u) * (1.0f / 16777216.0f);
    }

    [[nodiscard]] float NextRange(float minimum, float maximum) noexcept {
        return minimum + (maximum - minimum) * NextFloat01();
    }

    [[nodiscard]] int NextInt(int minimumInclusive, int maximumExclusive) noexcept {
        if (maximumExclusive <= minimumInclusive) {
            return minimumInclusive;
        }
        const std::uint32_t span = static_cast<std::uint32_t>(maximumExclusive - minimumInclusive);
        return minimumInclusive + static_cast<int>(NextUInt32() % span);
    }

    void SetState(std::uint32_t state) noexcept { m_state = state == 0u ? 0x6D2B79F5u : state; }
    [[nodiscard]] std::uint32_t State() const noexcept { return m_state; }

private:
    std::uint32_t m_state;
};

} // namespace ag3d

#pragma once

#include "../../Core/Math/EngineTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ag3d::gameplay {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;
inline constexpr float kEpsilon = 1.0e-6f;

[[nodiscard]] inline constexpr float DegreesToRadians(float degrees) noexcept {
    return degrees * (kPi / 180.0f);
}

[[nodiscard]] inline constexpr float RadiansToDegrees(float radians) noexcept {
    return radians * (180.0f / kPi);
}

[[nodiscard]] inline constexpr float Saturate(float value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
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

inline constexpr Vector3& operator*=(Vector3& value, float scalar) noexcept {
    value.x *= scalar;
    value.y *= scalar;
    value.z *= scalar;
    return value;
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

[[nodiscard]] inline Vector3 Normalize(const Vector3& value, const Vector3& fallback = {0.0f, 0.0f, 1.0f}) noexcept {
    const float lengthSquared = LengthSquared(value);
    if (lengthSquared <= kEpsilon * kEpsilon) {
        return fallback;
    }
    return value / std::sqrt(lengthSquared);
}

[[nodiscard]] inline Vector3 Lerp(const Vector3& from, const Vector3& to, float t) noexcept {
    return from + (to - from) * Saturate(t);
}

[[nodiscard]] inline float MoveTowards(float current, float target, float maxDelta) noexcept {
    if (std::abs(target - current) <= maxDelta) {
        return target;
    }
    return current + std::copysign(maxDelta, target - current);
}

[[nodiscard]] inline Vector3 AnyPerpendicular(const Vector3& value) noexcept {
    const Vector3 direction = Normalize(value);
    const Vector3 reference = std::abs(direction.y) < 0.9f
        ? Vector3{0.0f, 1.0f, 0.0f}
        : Vector3{1.0f, 0.0f, 0.0f};
    return Normalize(Cross(direction, reference), Vector3{1.0f, 0.0f, 0.0f});
}

[[nodiscard]] inline Vector3 RotateAroundAxis(
    const Vector3& value,
    const Vector3& axis,
    float radians) noexcept {
    const Vector3 unitAxis = Normalize(axis);
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    return value * cosine
        + Cross(unitAxis, value) * sine
        + unitAxis * (Dot(unitAxis, value) * (1.0f - cosine));
}

[[nodiscard]] inline Vector3 RotateTowards(
    const Vector3& from,
    const Vector3& to,
    float maxRadians) noexcept {
    const Vector3 fromDirection = Normalize(from);
    const Vector3 toDirection = Normalize(to, fromDirection);

    if (maxRadians <= 0.0f) {
        return fromDirection;
    }

    const float cosine = std::clamp(Dot(fromDirection, toDirection), -1.0f, 1.0f);
    const float angle = std::acos(cosine);
    if (angle <= maxRadians + kEpsilon) {
        return toDirection;
    }

    Vector3 axis = Cross(fromDirection, toDirection);
    if (LengthSquared(axis) <= kEpsilon * kEpsilon) {
        axis = AnyPerpendicular(fromDirection);
    }
    return RotateAroundAxis(fromDirection, axis, maxRadians);
}

[[nodiscard]] inline Vector3 ApplyViewRecoil(
    const Vector3& direction,
    float yawDegrees,
    float pitchDegrees) noexcept {
    Vector3 result = Normalize(direction);

    if (std::abs(yawDegrees) > kEpsilon) {
        result = RotateAroundAxis(result, Vector3{0.0f, 1.0f, 0.0f}, DegreesToRadians(yawDegrees));
    }

    if (std::abs(pitchDegrees) > kEpsilon) {
        Vector3 pitchAxis = Cross(result, Vector3{0.0f, 1.0f, 0.0f});
        if (LengthSquared(pitchAxis) <= kEpsilon * kEpsilon) {
            pitchAxis = Vector3{1.0f, 0.0f, 0.0f};
        }
        result = RotateAroundAxis(result, pitchAxis, DegreesToRadians(pitchDegrees));
    }

    return Normalize(result, Normalize(direction));
}

[[nodiscard]] inline std::uint32_t MixSeed(std::uint32_t seed, std::uint32_t value) noexcept {
    seed ^= value + 0x9E3779B9u + (seed << 6u) + (seed >> 2u);
    return seed;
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

    [[nodiscard]] float NextSignedFloat() noexcept {
        return NextFloat01() * 2.0f - 1.0f;
    }

private:
    std::uint32_t m_state;
};

[[nodiscard]] inline Vector3 SampleCone(
    const Vector3& axis,
    float halfAngleRadians,
    DeterministicRng& rng) noexcept {
    const Vector3 forward = Normalize(axis);
    if (halfAngleRadians <= 0.0f) {
        return forward;
    }

    const float clampedAngle = std::clamp(halfAngleRadians, 0.0f, kPi);
    const float cosineLimit = std::cos(clampedAngle);
    const float radialSample = rng.NextFloat01();
    const float cosineTheta = 1.0f - radialSample * (1.0f - cosineLimit);
    const float sineTheta = std::sqrt(std::max(0.0f, 1.0f - cosineTheta * cosineTheta));
    const float azimuth = rng.NextFloat01() * kTwoPi;

    const Vector3 right = AnyPerpendicular(forward);
    const Vector3 up = Cross(forward, right);

    return Normalize(
        forward * cosineTheta
            + right * (std::cos(azimuth) * sineTheta)
            + up * (std::sin(azimuth) * sineTheta),
        forward);
}

} // namespace ag3d::gameplay

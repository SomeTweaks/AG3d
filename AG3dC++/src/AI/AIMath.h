#pragma once

#include "../Core/Math/EngineTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ag3d::ai {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;
inline constexpr float kEpsilon = 1.0e-6f;

[[nodiscard]] inline constexpr float Saturate(float value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
}

[[nodiscard]] inline constexpr float DegreesToRadians(float degrees) noexcept {
    return degrees * (kPi / 180.0f);
}

[[nodiscard]] inline constexpr float RadiansToDegrees(float radians) noexcept {
    return radians * (180.0f / kPi);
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

[[nodiscard]] inline float DistanceSquared(const Vector3& lhs, const Vector3& rhs) noexcept {
    return LengthSquared(lhs - rhs);
}

[[nodiscard]] inline float Distance(const Vector3& lhs, const Vector3& rhs) noexcept {
    return Length(lhs - rhs);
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

[[nodiscard]] inline float WrapAngle(float radians) noexcept {
    radians = std::fmod(radians + kPi, kTwoPi);
    if (radians < 0.0f) {
        radians += kTwoPi;
    }
    return radians - kPi;
}

// Yaw is measured from +Z toward +X. This matches the engine's forward convention
// used by the weapon and projectile systems.
[[nodiscard]] inline float YawFromDirectionXZ(const Vector3& direction) noexcept {
    return std::atan2(direction.x, direction.z);
}

[[nodiscard]] inline Vector3 DirectionFromYawXZ(float yawRadians) noexcept {
    return {std::sin(yawRadians), 0.0f, std::cos(yawRadians)};
}

[[nodiscard]] inline Vector3 RightFromForwardXZ(const Vector3& forward) noexcept {
    const Vector3 flatForward = Normalize({forward.x, 0.0f, forward.z}, {0.0f, 0.0f, 1.0f});
    return Normalize(Cross(Vector3{0.0f, 1.0f, 0.0f}, flatForward), {1.0f, 0.0f, 0.0f});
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

} // namespace ag3d::ai

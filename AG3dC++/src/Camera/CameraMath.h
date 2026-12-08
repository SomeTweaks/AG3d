#pragma once

#include "../Core/Math/EngineTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ag3d::camera {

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

[[nodiscard]] inline float Lerp(float from, float to, float t) noexcept {
    return from + (to - from) * Saturate(t);
}

[[nodiscard]] inline float MoveTowards(float current, float target, float maxDelta) noexcept {
    if (std::abs(target - current) <= maxDelta) {
        return target;
    }
    return current + std::copysign(maxDelta, target - current);
}

[[nodiscard]] inline Vector3 MoveTowards(const Vector3& current, const Vector3& target, float maxDelta) noexcept {
    const Vector3 delta = target - current;
    const float distance = Length(delta);
    if (distance <= maxDelta || distance <= kEpsilon) {
        return target;
    }
    return current + delta * (maxDelta / distance);
}

[[nodiscard]] inline float WrapAngle(float radians) noexcept {
    radians = std::fmod(radians + kPi, kTwoPi);
    if (radians < 0.0f) {
        radians += kTwoPi;
    }
    return radians - kPi;
}

// Yaw is measured from +Z toward +X.
[[nodiscard]] inline float YawFromDirectionXZ(const Vector3& direction) noexcept {
    return std::atan2(direction.x, direction.z);
}

[[nodiscard]] inline Vector3 DirectionFromYawXZ(float yawRadians) noexcept {
    return {std::sin(yawRadians), 0.0f, std::cos(yawRadians)};
}

// Positive pitch looks up. The returned forward vector points where the camera
// looks, so camera positions are generally computed as pivot - forward * distance.
[[nodiscard]] inline Vector3 DirectionFromYawPitch(float yawRadians, float pitchRadians) noexcept {
    const float cosPitch = std::cos(pitchRadians);
    return {
        std::sin(yawRadians) * cosPitch,
        std::sin(pitchRadians),
        std::cos(yawRadians) * cosPitch,
    };
}

[[nodiscard]] inline float PitchFromDirection(const Vector3& direction) noexcept {
    return std::asin(std::clamp(direction.y, -1.0f, 1.0f));
}

[[nodiscard]] inline Vector3 RightFromYawXZ(float yawRadians) noexcept {
    return {std::cos(yawRadians), 0.0f, -std::sin(yawRadians)};
}

[[nodiscard]] inline Vector3 UpFromForward(const Vector3& forward, const Vector3& right) noexcept {
    return Normalize(Cross(forward, right), {0.0f, 1.0f, 0.0f});
}

[[nodiscard]] inline Vector3 RotateAroundAxis(
    const Vector3& value,
    const Vector3& axis,
    float radians) noexcept {
    const Vector3 unitAxis = Normalize(axis, {0.0f, 1.0f, 0.0f});
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    return value * cosine
        + Cross(unitAxis, value) * sine
        + unitAxis * (Dot(unitAxis, value) * (1.0f - cosine));
}

// Semi-implicit spring-damper used for camera interpolation. Large frame deltas
// are sub-stepped so the integration remains stable and frame-rate independent.
struct Vector3Spring {
    Vector3 value{};
    Vector3 velocity{};
};

struct ScalarSpring {
    float value = 0.0f;
    float velocity = 0.0f;
};

[[nodiscard]] inline Vector3 SpringStep(
    Vector3Spring& spring,
    const Vector3& target,
    float stiffness,
    float damping,
    float deltaSeconds) noexcept {
    const float delta = std::max(0.0f, deltaSeconds);
    if (delta <= 0.0f) {
        return spring.value;
    }

    const int substeps = std::max(1, static_cast<int>(std::ceil(delta / (1.0f / 120.0f))));
    const float step = delta / static_cast<float>(substeps);
    const float safeStiffness = std::max(0.0f, stiffness);
    const float safeDamping = std::max(0.0f, damping);

    for (int i = 0; i < substeps; ++i) {
        const Vector3 acceleration =
            (target - spring.value) * safeStiffness - spring.velocity * safeDamping;
        spring.velocity += acceleration * step;
        spring.value += spring.velocity * step;
    }

    return spring.value;
}

[[nodiscard]] inline float SpringStep(
    ScalarSpring& spring,
    float target,
    float stiffness,
    float damping,
    float deltaSeconds) noexcept {
    const float delta = std::max(0.0f, deltaSeconds);
    if (delta <= 0.0f) {
        return spring.value;
    }

    const int substeps = std::max(1, static_cast<int>(std::ceil(delta / (1.0f / 120.0f))));
    const float step = delta / static_cast<float>(substeps);
    const float safeStiffness = std::max(0.0f, stiffness);
    const float safeDamping = std::max(0.0f, damping);

    for (int i = 0; i < substeps; ++i) {
        const float acceleration =
            (target - spring.value) * safeStiffness - spring.velocity * safeDamping;
        spring.velocity += acceleration * step;
        spring.value += spring.velocity * step;
    }

    return spring.value;
}

// Deterministic gradient (Perlin) noise. The permutation table is generated from
// a fixed seed, so the same seed always yields the same shake pattern.
class PerlinNoise final {
public:
    explicit PerlinNoise(std::uint32_t seed = 0x9E3779B9u) noexcept {
        std::uint32_t permutation[256];
        for (std::uint32_t index = 0; index < 256u; ++index) {
            permutation[index] = index;
        }

        std::uint32_t state = seed == 0u ? 0x6D2B79F5u : seed;
        for (int index = 255; index > 0; --index) {
            state ^= state << 13u;
            state ^= state >> 17u;
            state ^= state << 5u;
            const std::uint32_t swapIndex = state % static_cast<std::uint32_t>(index + 1);
            const std::uint32_t temporary = permutation[index];
            permutation[index] = permutation[swapIndex];
            permutation[swapIndex] = temporary;
        }

        for (int index = 0; index < 512; ++index) {
            m_permutation[index] = permutation[index & 255];
        }
    }

    [[nodiscard]] float Noise(float x, float y, float z) const noexcept {
        const int xi = FastFloor(x) & 255;
        const int yi = FastFloor(y) & 255;
        const int zi = FastFloor(z) & 255;

        const float xf = x - std::floor(x);
        const float yf = y - std::floor(y);
        const float zf = z - std::floor(z);

        const float u = Fade(xf);
        const float v = Fade(yf);
        const float w = Fade(zf);

        const int aaa = m_permutation[m_permutation[m_permutation[xi] + yi] + zi];
        const int aba = m_permutation[m_permutation[m_permutation[xi] + yi + 1] + zi];
        const int aab = m_permutation[m_permutation[m_permutation[xi] + yi] + zi + 1];
        const int abb = m_permutation[m_permutation[m_permutation[xi] + yi + 1] + zi + 1];
        const int baa = m_permutation[m_permutation[m_permutation[xi + 1] + yi] + zi];
        const int bba = m_permutation[m_permutation[m_permutation[xi + 1] + yi + 1] + zi];
        const int bab = m_permutation[m_permutation[m_permutation[xi + 1] + yi] + zi + 1];
        const int bbb = m_permutation[m_permutation[m_permutation[xi + 1] + yi + 1] + zi + 1];

        const float x1 = Lerp(
            Lerp(Grad(aaa, xf, yf, zf), Grad(baa, xf - 1.0f, yf, zf), u),
            Lerp(Grad(aba, xf, yf - 1.0f, zf), Grad(bba, xf - 1.0f, yf - 1.0f, zf), u),
            v);
        const float x2 = Lerp(
            Lerp(Grad(aab, xf, yf, zf - 1.0f), Grad(bab, xf - 1.0f, yf, zf - 1.0f), u),
            Lerp(Grad(abb, xf, yf - 1.0f, zf - 1.0f), Grad(bbb, xf - 1.0f, yf - 1.0f, zf - 1.0f), u),
            v);

        return Lerp(x1, x2, w);
    }

    [[nodiscard]] float Noise1(float x) const noexcept {
        return Noise(x, 0.137f, 0.711f);
    }

private:
    [[nodiscard]] static int FastFloor(float value) noexcept {
        const int truncated = static_cast<int>(value);
        return value < static_cast<float>(truncated) ? truncated - 1 : truncated;
    }

    [[nodiscard]] static float Fade(float t) noexcept {
        return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    }

    [[nodiscard]] static float Grad(int hash, float x, float y, float z) noexcept {
        switch (hash & 15) {
        case 0: return x + y;
        case 1: return -x + y;
        case 2: return x - y;
        case 3: return -x - y;
        case 4: return x + z;
        case 5: return -x + z;
        case 6: return x - z;
        case 7: return -x - z;
        case 8: return y + z;
        case 9: return -y + z;
        case 10: return y - z;
        case 11: return -y - z;
        case 12: return y + x;
        case 13: return -y + z;
        case 14: return y - x;
        default: return -y - z;
        }
    }

    std::uint32_t m_permutation[512]{};
};

} // namespace ag3d::camera

#pragma once

#include "../../Core/Math/EngineTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ag3d::environment {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;
inline constexpr float kEpsilon = 1.0e-6f;
inline constexpr float kHoursPerDay = 24.0f;

[[nodiscard]] inline constexpr float Saturate(float value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
}

[[nodiscard]] inline constexpr float DegreesToRadians(float degrees) noexcept {
    return degrees * (kPi / 180.0f);
}

[[nodiscard]] inline constexpr float RadiansToDegrees(float radians) noexcept {
    return radians * (180.0f / kPi);
}

[[nodiscard]] inline constexpr float SmoothStep01(float value) noexcept {
    const float t = Saturate(value);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] inline constexpr float Lerp(float from, float to, float t) noexcept {
    return from + (to - from) * Saturate(t);
}

[[nodiscard]] inline float WrapHours(float hours) noexcept {
    float wrapped = std::fmod(hours, kHoursPerDay);
    if (wrapped < 0.0f) {
        wrapped += kHoursPerDay;
    }
    return wrapped;
}

[[nodiscard]] inline float WrapDegrees(float degrees) noexcept {
    float wrapped = std::fmod(degrees, 360.0f);
    if (wrapped < 0.0f) {
        wrapped += 360.0f;
    }
    return wrapped;
}

[[nodiscard]] inline float WrapSignedDegrees(float degrees) noexcept {
    float wrapped = std::fmod(degrees + 180.0f, 360.0f);
    if (wrapped < 0.0f) {
        wrapped += 360.0f;
    }
    return wrapped - 180.0f;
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

[[nodiscard]] inline Vector3 Normalize(const Vector3& value, const Vector3& fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    const float lengthSquared = LengthSquared(value);
    if (lengthSquared <= kEpsilon * kEpsilon) {
        return fallback;
    }
    return value / std::sqrt(lengthSquared);
}

// Azimuth follows the engine's yaw convention: 0 degrees points toward +Z
// (north), 90 degrees toward +X (east). Elevation is positive above the horizon.
[[nodiscard]] inline Vector3 DirectionFromAzimuthElevation(
    float azimuthDegrees,
    float elevationDegrees) noexcept {
    const float azimuth = DegreesToRadians(azimuthDegrees);
    const float elevation = DegreesToRadians(elevationDegrees);
    const float horizontal = std::cos(elevation);
    return {
        std::sin(azimuth) * horizontal,
        std::sin(elevation),
        std::cos(azimuth) * horizontal,
    };
}

[[nodiscard]] inline float AzimuthFromDirection(const Vector3& direction) noexcept {
    return WrapDegrees(RadiansToDegrees(std::atan2(direction.x, direction.z)));
}

struct Color3 {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

[[nodiscard]] inline constexpr Color3 operator+(const Color3& lhs, const Color3& rhs) noexcept {
    return {lhs.r + rhs.r, lhs.g + rhs.g, lhs.b + rhs.b};
}

[[nodiscard]] inline constexpr Color3 operator-(const Color3& lhs, const Color3& rhs) noexcept {
    return {lhs.r - rhs.r, lhs.g - rhs.g, lhs.b - rhs.b};
}

[[nodiscard]] inline constexpr Color3 operator*(const Color3& value, float scalar) noexcept {
    return {value.r * scalar, value.g * scalar, value.b * scalar};
}

[[nodiscard]] inline constexpr Color3 operator*(float scalar, const Color3& value) noexcept {
    return value * scalar;
}

[[nodiscard]] inline constexpr Color3 operator*(const Color3& lhs, const Color3& rhs) noexcept {
    return {lhs.r * rhs.r, lhs.g * rhs.g, lhs.b * rhs.b};
}

[[nodiscard]] inline constexpr Color3 operator/(const Color3& value, float scalar) noexcept {
    return {value.r / scalar, value.g / scalar, value.b / scalar};
}

inline constexpr Color3& operator+=(Color3& lhs, const Color3& rhs) noexcept {
    lhs.r += rhs.r;
    lhs.g += rhs.g;
    lhs.b += rhs.b;
    return lhs;
}

[[nodiscard]] inline Color3 Lerp(const Color3& from, const Color3& to, float t) noexcept {
    return from + (to - from) * Saturate(t);
}

[[nodiscard]] inline Color3 Multiply(const Color3& lhs, const Color3& rhs) noexcept {
    return lhs * rhs;
}

[[nodiscard]] inline Color3 MaxColor(const Color3& value, float minimum) noexcept {
    return {
        std::max(value.r, minimum),
        std::max(value.g, minimum),
        std::max(value.b, minimum),
    };
}

[[nodiscard]] inline float Luminance(const Color3& color) noexcept {
    return 0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b;
}

// Cubic Hermite used by the cyclic keyframe splines. Tangents are expressed in
// value-per-hour, so duration converts them into the local 0..1 segment space.
[[nodiscard]] inline constexpr float CubicHermite(
    float p0,
    float m0,
    float p1,
    float m1,
    float t,
    float duration) noexcept {
    const float t2 = t * t;
    const float t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    return h00 * p0 + h10 * duration * m0 + h01 * p1 + h11 * duration * m1;
}

[[nodiscard]] inline Color3 CubicHermite(
    const Color3& p0,
    const Color3& m0,
    const Color3& p1,
    const Color3& m1,
    float t,
    float duration) noexcept {
    return {
        CubicHermite(p0.r, m0.r, p1.r, m1.r, t, duration),
        CubicHermite(p0.g, m0.g, p1.g, m1.g, t, duration),
        CubicHermite(p0.b, m0.b, p1.b, m1.b, t, duration),
    };
}

// Deterministic xorshift RNG shared by the environment systems.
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

private:
    std::uint32_t m_state;
};

// Deterministic gradient noise for wind gusts and weather variation.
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
        return Noise(x, 0.317f, 0.731f);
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

} // namespace ag3d::environment

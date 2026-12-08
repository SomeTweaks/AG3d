#pragma once

#include "AtmosphereMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::environment {

struct ColorKeyframe {
    float hour = 0.0f;
    Color3 color{};
};

struct ScalarKeyframe {
    float hour = 0.0f;
    float value = 0.0f;
};

// Plain tuning data. Scalar fields can be bound directly to ImGui sliders.
// Keyframe vectors are copied into sorted splines by the TimeCycle; call
// TimeCycle::Refresh() after editing them through the non-const tuning accessor.
struct TimeCycleTuning {
    float latitudeDegrees = 40.0f;
    float longitudeDegrees = 0.0f;
    int dayOfYear = 172;
    float hoursPerSecond = 0.02f;
    float startHour = 12.0f;
    float moonPhaseOffset = 0.0f;
    float starIntensity = 1.0f;

    std::vector<ColorKeyframe> zenithColors = {
        {0.0f, {0.010f, 0.018f, 0.055f}},
        {4.5f, {0.015f, 0.025f, 0.075f}},
        {6.0f, {0.090f, 0.060f, 0.160f}},
        {7.0f, {0.180f, 0.320f, 0.620f}},
        {12.0f, {0.160f, 0.380f, 0.850f}},
        {17.0f, {0.180f, 0.340f, 0.720f}},
        {18.5f, {0.220f, 0.180f, 0.320f}},
        {20.0f, {0.040f, 0.050f, 0.140f}},
        {22.0f, {0.012f, 0.020f, 0.060f}},
    };

    std::vector<ColorKeyframe> horizonColors = {
        {0.0f, {0.045f, 0.055f, 0.110f}},
        {4.5f, {0.100f, 0.100f, 0.180f}},
        {6.0f, {0.800f, 0.320f, 0.160f}},
        {7.0f, {0.950f, 0.680f, 0.420f}},
        {12.0f, {0.620f, 0.780f, 0.960f}},
        {17.0f, {0.920f, 0.700f, 0.460f}},
        {18.5f, {0.900f, 0.320f, 0.120f}},
        {20.0f, {0.080f, 0.090f, 0.180f}},
        {22.0f, {0.050f, 0.060f, 0.120f}},
    };

    std::vector<ColorKeyframe> ambientColors = {
        {0.0f, {0.100f, 0.130f, 0.220f}},
        {5.0f, {0.130f, 0.150f, 0.240f}},
        {6.0f, {0.450f, 0.320f, 0.300f}},
        {7.0f, {0.620f, 0.650f, 0.720f}},
        {12.0f, {0.680f, 0.760f, 0.880f}},
        {17.0f, {0.700f, 0.660f, 0.620f}},
        {18.5f, {0.550f, 0.380f, 0.300f}},
        {20.0f, {0.160f, 0.180f, 0.280f}},
        {22.0f, {0.110f, 0.140f, 0.230f}},
    };

    std::vector<ScalarKeyframe> sunIntensity = {
        {0.0f, 0.0f},
        {4.5f, 0.0f},
        {5.5f, 0.02f},
        {6.2f, 0.18f},
        {7.0f, 0.55f},
        {9.0f, 0.90f},
        {12.0f, 1.0f},
        {15.0f, 0.95f},
        {17.0f, 0.70f},
        {18.0f, 0.28f},
        {18.8f, 0.04f},
        {19.5f, 0.0f},
        {22.0f, 0.0f},
    };

    std::vector<ScalarKeyframe> moonIntensity = {
        {0.0f, 0.12f},
        {5.0f, 0.05f},
        {6.0f, 0.0f},
        {18.0f, 0.0f},
        {19.0f, 0.04f},
        {21.0f, 0.10f},
        {23.0f, 0.12f},
    };

    std::vector<ScalarKeyframe> ambientIntensity = {
        {0.0f, 0.10f},
        {5.0f, 0.12f},
        {6.0f, 0.28f},
        {7.0f, 0.62f},
        {12.0f, 0.82f},
        {17.0f, 0.70f},
        {18.5f, 0.42f},
        {20.0f, 0.18f},
        {22.0f, 0.11f},
    };

    std::vector<ScalarKeyframe> fogDensity = {
        {0.0f, 0.010f},
        {5.0f, 0.016f},
        {6.0f, 0.020f},
        {8.0f, 0.007f},
        {12.0f, 0.0035f},
        {17.0f, 0.007f},
        {19.0f, 0.014f},
        {22.0f, 0.010f},
    };

    std::vector<ScalarKeyframe> fogStart = {
        {0.0f, 12.0f},
        {5.0f, 18.0f},
        {6.0f, 28.0f},
        {8.0f, 90.0f},
        {12.0f, 140.0f},
        {17.0f, 100.0f},
        {19.0f, 45.0f},
        {22.0f, 22.0f},
    };

    std::vector<ScalarKeyframe> fogEnd = {
        {0.0f, 380.0f},
        {5.0f, 420.0f},
        {6.0f, 480.0f},
        {8.0f, 950.0f},
        {12.0f, 1300.0f},
        {17.0f, 1050.0f},
        {19.0f, 720.0f},
        {22.0f, 520.0f},
    };

    std::vector<ScalarKeyframe> exposureEV = {
        {0.0f, 0.65f},
        {5.0f, 0.50f},
        {6.0f, 0.15f},
        {8.0f, -0.15f},
        {12.0f, -0.35f},
        {17.0f, -0.10f},
        {19.0f, 0.35f},
        {22.0f, 0.60f},
    };

    std::vector<ScalarKeyframe> contrast = {
        {0.0f, 1.02f},
        {6.0f, 1.06f},
        {12.0f, 1.00f},
        {18.0f, 1.05f},
        {22.0f, 1.02f},
    };
};

struct CelestialPosition {
    float azimuthDegrees = 0.0f;
    float elevationDegrees = 0.0f;
    float declinationDegrees = 0.0f;
    float hourAngleDegrees = 0.0f;
};

struct TimeCycleState {
    float hour = 0.0f;
    float dayFraction = 0.0f;

    float sunAzimuthDegrees = 0.0f;
    float sunElevationDegrees = 0.0f;
    float moonAzimuthDegrees = 0.0f;
    float moonElevationDegrees = 0.0f;
    float moonPhase = 0.5f;

    Vector3 sunDirection{0.0f, 1.0f, 0.0f};
    Vector3 moonDirection{0.0f, 1.0f, 0.0f};

    Color3 zenithColor{};
    Color3 horizonColor{};
    Color3 ambientColor{};
    Color3 sunColor{};
    Color3 moonColor{};
    Color3 fogColor{};

    float sunIntensity = 0.0f;
    float moonIntensity = 0.0f;
    float ambientIntensity = 0.0f;
    float starVisibility = 0.0f;
    float exposureEV = 0.0f;
    float contrast = 1.0f;

    float fogDensity = 0.0f;
    float fogStart = 0.0f;
    float fogEnd = 0.0f;
};

// Deterministic 24-hour time cycle with cyclic cubic-Hermite keyframes and a
// simplified solar/lunar ephemeris. No renderer or platform dependency.
class TimeCycle final {
public:
    explicit TimeCycle(TimeCycleTuning tuning = {});

    void Reset();
    void SetTuning(const TimeCycleTuning& tuning);
    void Refresh();

    [[nodiscard]] TimeCycleTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const TimeCycleTuning& Tuning() const noexcept { return m_tuning; }

    void SetHour(float hour) noexcept;
    void AdvanceHours(float hours) noexcept;
    [[nodiscard]] float Hour() const noexcept { return m_hour; }

    // Advances by tuning.hoursPerSecond * deltaSeconds and returns the new state.
    [[nodiscard]] TimeCycleState Update(float deltaSeconds) noexcept;
    [[nodiscard]] TimeCycleState Evaluate(float hour) const noexcept;

    [[nodiscard]] CelestialPosition ComputeSunPosition(float hour) const noexcept;
    [[nodiscard]] CelestialPosition ComputeMoonPosition(float hour, float moonPhase) const noexcept;
    [[nodiscard]] float ComputeMoonPhase() const noexcept;

private:
    struct ColorCurve {
        std::vector<ColorKeyframe> keys;
        [[nodiscard]] Color3 Evaluate(float hour) const noexcept;
    };

    struct ScalarCurve {
        std::vector<ScalarKeyframe> keys;
        [[nodiscard]] float Evaluate(float hour) const noexcept;
    };

    TimeCycleTuning m_tuning;
    float m_hour = 12.0f;

    ColorCurve m_zenith;
    ColorCurve m_horizon;
    ColorCurve m_ambient;
    ScalarCurve m_sunIntensity;
    ScalarCurve m_moonIntensity;
    ScalarCurve m_ambientIntensity;
    ScalarCurve m_fogDensity;
    ScalarCurve m_fogStart;
    ScalarCurve m_fogEnd;
    ScalarCurve m_exposureEV;
    ScalarCurve m_contrast;
};

} // namespace ag3d::environment

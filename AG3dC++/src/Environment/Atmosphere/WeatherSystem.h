#pragma once

#include "TimeCycle.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace ag3d::environment {

enum class WeatherPreset : std::uint8_t {
    Clear = 0,
    Overcast,
    TropicalStorm,
    Foggy,
    NeonNight,
};

inline constexpr std::size_t kWeatherPresetCount = 5;

struct WeatherPresetDefinition {
    float cloudCover = 0.1f;
    float precipitation = 0.0f;
    float fogDensityMultiplier = 1.0f;
    float fogStartScale = 1.0f;
    float fogEndScale = 1.0f;
    float windDirectionDegrees = 45.0f;
    float windSpeed = 2.5f;
    float gustAmplitude = 0.2f;
    float gustFrequency = 0.25f;
    float wetnessGain = 0.0f;
    float puddleGain = 0.0f;
    float ambientMultiplier = 1.0f;
    float sunMultiplier = 1.0f;
    float exposureBias = 0.0f;
    float stormIntensity = 0.0f;
    Color3 skyTint{1.0f, 1.0f, 1.0f};
    Color3 fogTint{1.0f, 1.0f, 1.0f};
};

[[nodiscard]] inline std::array<WeatherPresetDefinition, kWeatherPresetCount>
DefaultWeatherPresets() {
    std::array<WeatherPresetDefinition, kWeatherPresetCount> presets{};

    WeatherPresetDefinition clear;
    clear.cloudCover = 0.10f;
    clear.precipitation = 0.0f;
    clear.fogDensityMultiplier = 0.80f;
    clear.fogStartScale = 1.10f;
    clear.fogEndScale = 1.20f;
    clear.windDirectionDegrees = 45.0f;
    clear.windSpeed = 2.5f;
    clear.gustAmplitude = 0.20f;
    clear.gustFrequency = 0.20f;
    clear.ambientMultiplier = 1.0f;
    clear.sunMultiplier = 1.0f;
    presets[0] = clear;

    WeatherPresetDefinition overcast;
    overcast.cloudCover = 0.85f;
    overcast.precipitation = 0.05f;
    overcast.fogDensityMultiplier = 1.40f;
    overcast.fogStartScale = 0.80f;
    overcast.fogEndScale = 0.80f;
    overcast.windDirectionDegrees = 60.0f;
    overcast.windSpeed = 6.0f;
    overcast.gustAmplitude = 0.35f;
    overcast.gustFrequency = 0.30f;
    overcast.wetnessGain = 0.05f;
    overcast.puddleGain = 0.01f;
    overcast.ambientMultiplier = 0.85f;
    overcast.sunMultiplier = 0.35f;
    overcast.exposureBias = 0.15f;
    overcast.skyTint = {0.78f, 0.80f, 0.84f};
    overcast.fogTint = {0.85f, 0.87f, 0.90f};
    presets[1] = overcast;

    WeatherPresetDefinition storm;
    storm.cloudCover = 1.0f;
    storm.precipitation = 1.0f;
    storm.fogDensityMultiplier = 2.40f;
    storm.fogStartScale = 0.60f;
    storm.fogEndScale = 0.45f;
    storm.windDirectionDegrees = 110.0f;
    storm.windSpeed = 24.0f;
    storm.gustAmplitude = 0.90f;
    storm.gustFrequency = 0.55f;
    storm.wetnessGain = 0.40f;
    storm.puddleGain = 0.08f;
    storm.ambientMultiplier = 0.55f;
    storm.sunMultiplier = 0.15f;
    storm.exposureBias = 0.35f;
    storm.stormIntensity = 1.0f;
    storm.skyTint = {0.42f, 0.48f, 0.58f};
    storm.fogTint = {0.52f, 0.57f, 0.63f};
    presets[2] = storm;

    WeatherPresetDefinition foggy;
    foggy.cloudCover = 0.50f;
    foggy.precipitation = 0.0f;
    foggy.fogDensityMultiplier = 5.0f;
    foggy.fogStartScale = 0.25f;
    foggy.fogEndScale = 0.22f;
    foggy.windDirectionDegrees = 20.0f;
    foggy.windSpeed = 1.2f;
    foggy.gustAmplitude = 0.10f;
    foggy.gustFrequency = 0.10f;
    foggy.ambientMultiplier = 0.90f;
    foggy.sunMultiplier = 0.50f;
    foggy.exposureBias = 0.12f;
    foggy.skyTint = {0.82f, 0.83f, 0.84f};
    foggy.fogTint = {0.85f, 0.86f, 0.87f};
    presets[3] = foggy;

    WeatherPresetDefinition neon;
    neon.cloudCover = 0.30f;
    neon.precipitation = 0.12f;
    neon.fogDensityMultiplier = 2.0f;
    neon.fogStartScale = 0.50f;
    neon.fogEndScale = 0.55f;
    neon.windDirectionDegrees = 300.0f;
    neon.windSpeed = 3.5f;
    neon.gustAmplitude = 0.30f;
    neon.gustFrequency = 0.35f;
    neon.wetnessGain = 0.04f;
    neon.puddleGain = 0.02f;
    neon.ambientMultiplier = 0.90f;
    neon.sunMultiplier = 0.70f;
    neon.exposureBias = 0.45f;
    neon.stormIntensity = 0.10f;
    neon.skyTint = {0.85f, 0.60f, 1.00f};
    neon.fogTint = {0.72f, 0.36f, 0.92f};
    presets[4] = neon;

    return presets;
}

// Plain tuning data. Preset definitions are public so an editor can tweak every
// weather value; the numeric fields are intended for ImGui sliders.
struct WeatherSystemTuning {
    float transitionSeconds = 18.0f;
    float gustStrengthMultiplier = 1.0f;
    float gustDirectionDegrees = 18.0f;
    float wetnessAccumulationMultiplier = 1.0f;
    float dryingRate = 0.06f;
    float puddleEvaporationRate = 0.02f;
    float puddleWetnessThreshold = 0.35f;
    float maxWindSpeed = 45.0f;
    float lightningMinIntervalSeconds = 4.0f;
    float lightningMaxIntervalSeconds = 14.0f;
    float lightningFlashSeconds = 0.18f;
    std::uint32_t seed = 0xA57E1B3Du;
    std::array<WeatherPresetDefinition, kWeatherPresetCount> presets =
        DefaultWeatherPresets();
};

struct WeatherState {
    WeatherPreset preset = WeatherPreset::Clear;
    bool transitioning = false;
    float transitionAlpha = 1.0f;

    float cloudCover = 0.0f;
    float precipitation = 0.0f;
    float fogDensityMultiplier = 1.0f;
    float fogStartScale = 1.0f;
    float fogEndScale = 1.0f;

    float windDirectionDegrees = 0.0f;
    float windSpeed = 0.0f;
    float windGust = 0.0f;
    Vector3 windVector{};

    float wetness = 0.0f;
    float puddles = 0.0f;

    float ambientMultiplier = 1.0f;
    float sunMultiplier = 1.0f;
    float exposureBias = 0.0f;
    float stormIntensity = 0.0f;
    float lightningFlash = 0.0f;

    Color3 skyTint{1.0f, 1.0f, 1.0f};
    Color3 fogTint{1.0f, 1.0f, 1.0f};
};

// Deterministic weather state machine with preset blending, gusting wind,
// wetness/puddle accumulation and lightning. Fixed-step and server safe.
class WeatherSystem final {
public:
    explicit WeatherSystem(
        WeatherSystemTuning tuning = {},
        WeatherPreset initialPreset = WeatherPreset::Clear);

    void Reset(WeatherPreset preset = WeatherPreset::Clear);
    void SetSeed(std::uint32_t seed) noexcept;

    void SetPreset(WeatherPreset preset);
    void SnapToPreset(WeatherPreset preset);
    void NextPreset();

    [[nodiscard]] WeatherPreset TargetPreset() const noexcept { return m_preset; }
    [[nodiscard]] bool Transitioning() const noexcept { return m_transitioning; }
    [[nodiscard]] const WeatherState& State() const noexcept { return m_state; }

    [[nodiscard]] WeatherSystemTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const WeatherSystemTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] WeatherPresetDefinition& PresetDefinition(WeatherPreset preset) noexcept;
    [[nodiscard]] const WeatherPresetDefinition& PresetDefinition(WeatherPreset preset) const noexcept;

    [[nodiscard]] WeatherState Update(float deltaSeconds);

    [[nodiscard]] static const char* PresetName(WeatherPreset preset) noexcept;

private:
    [[nodiscard]] WeatherPresetDefinition BlendDefinitions(
        const WeatherPresetDefinition& from,
        const WeatherPresetDefinition& to,
        float t) const noexcept;

    void RebuildState(WeatherPresetDefinition definition) noexcept;

    WeatherSystemTuning m_tuning;
    DeterministicRng m_rng;
    PerlinNoise m_noise;

    WeatherPreset m_preset = WeatherPreset::Clear;
    WeatherPresetDefinition m_from{};
    WeatherPresetDefinition m_to{};
    WeatherState m_state{};

    float m_transitionElapsed = 0.0f;
    float m_windTime = 0.0f;
    float m_wetness = 0.0f;
    float m_puddles = 0.0f;
    float m_flashTimer = 0.0f;
    float m_flashRemaining = 0.0f;
    float m_flashStrength = 0.0f;
    bool m_transitioning = false;
};

// Convenience composition used by the renderer: combines the clear-sky time
// cycle with the current weather modifiers into a single atmosphere state.
[[nodiscard]] inline TimeCycleState ApplyWeatherToTimeCycle(
    const TimeCycleState& sky,
    const WeatherState& weather) {
    TimeCycleState result = sky;

    result.fogDensity = std::max(
        0.0f,
        result.fogDensity * weather.fogDensityMultiplier);
    result.fogStart = std::max(
        0.0f,
        result.fogStart * weather.fogStartScale);
    result.fogEnd = std::max(
        result.fogStart + 1.0f,
        result.fogEnd * weather.fogEndScale);

    result.sunIntensity = Saturate(result.sunIntensity * weather.sunMultiplier);
    result.ambientIntensity = Saturate(
        result.ambientIntensity * weather.ambientMultiplier
        + weather.lightningFlash * 0.35f);
    result.exposureEV += weather.exposureBias;
    result.starVisibility = Saturate(result.starVisibility * weather.skyTint.b);

    result.zenithColor = Multiply(result.zenithColor, weather.skyTint);
    result.horizonColor = Multiply(result.horizonColor, weather.skyTint);
    result.ambientColor = Multiply(result.ambientColor, weather.skyTint);
    result.fogColor = Multiply(result.fogColor, weather.fogTint);

    return result;
}

} // namespace ag3d::environment

#include "WeatherSystem.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ag3d::environment {

namespace {

[[nodiscard]] std::size_t PresetIndex(WeatherPreset preset) noexcept {
    const std::size_t index = static_cast<std::size_t>(preset);
    return index < kWeatherPresetCount ? index : 0;
}

[[nodiscard]] float BlendAngle(float from, float to, float t) noexcept {
    return WrapDegrees(from + WrapSignedDegrees(to - from) * Saturate(t));
}

} // namespace

WeatherSystem::WeatherSystem(WeatherSystemTuning tuning, WeatherPreset initialPreset)
    : m_tuning(std::move(tuning)),
      m_rng(m_tuning.seed),
      m_noise(m_tuning.seed) {
    Reset(initialPreset);
}

void WeatherSystem::Reset(WeatherPreset preset) {
    m_preset = preset;
    m_from = PresetDefinition(preset);
    m_to = m_from;
    m_transitionElapsed = 0.0f;
    m_transitioning = false;
    m_windTime = 0.0f;
    m_wetness = 0.0f;
    m_puddles = 0.0f;
    m_flashTimer = 0.0f;
    m_flashRemaining = 0.0f;
    m_flashStrength = 0.0f;
    m_rng = DeterministicRng(m_tuning.seed);
    m_noise = PerlinNoise(m_tuning.seed);
    RebuildState(m_to);
}

void WeatherSystem::SetSeed(std::uint32_t seed) noexcept {
    m_tuning.seed = seed == 0u ? 0xA57E1B3Du : seed;
    m_rng = DeterministicRng(m_tuning.seed);
    m_noise = PerlinNoise(m_tuning.seed);
}

void WeatherSystem::SetPreset(WeatherPreset preset) {
    if (m_preset == preset && !m_transitioning) {
        return;
    }

    const float duration = std::max(0.0f, m_tuning.transitionSeconds);
    const float rawAlpha = duration <= kEpsilon
        ? 1.0f
        : Saturate(m_transitionElapsed / duration);
    const WeatherPresetDefinition current = BlendDefinitions(
        m_from,
        m_to,
        SmoothStep01(rawAlpha));

    m_preset = preset;
    m_from = current;
    m_to = PresetDefinition(preset);
    m_transitionElapsed = 0.0f;
    m_transitioning = duration > kEpsilon;

    if (!m_transitioning) {
        m_from = m_to;
        RebuildState(m_to);
    }
}

void WeatherSystem::SnapToPreset(WeatherPreset preset) {
    m_preset = preset;
    m_from = PresetDefinition(preset);
    m_to = m_from;
    m_transitionElapsed = 0.0f;
    m_transitioning = false;
    RebuildState(m_to);
}

void WeatherSystem::NextPreset() {
    const int next = (static_cast<int>(m_preset) + 1)
        % static_cast<int>(kWeatherPresetCount);
    SetPreset(static_cast<WeatherPreset>(next));
}

WeatherPresetDefinition& WeatherSystem::PresetDefinition(WeatherPreset preset) noexcept {
    return m_tuning.presets[PresetIndex(preset)];
}

const WeatherPresetDefinition& WeatherSystem::PresetDefinition(WeatherPreset preset) const noexcept {
    return m_tuning.presets[PresetIndex(preset)];
}

const char* WeatherSystem::PresetName(WeatherPreset preset) noexcept {
    switch (preset) {
    case WeatherPreset::Clear: return "Clear";
    case WeatherPreset::Overcast: return "Overcast";
    case WeatherPreset::TropicalStorm: return "TropicalStorm";
    case WeatherPreset::Foggy: return "Foggy";
    case WeatherPreset::NeonNight: return "NeonNight";
    }
    return "Clear";
}

WeatherPresetDefinition WeatherSystem::BlendDefinitions(
    const WeatherPresetDefinition& from,
    const WeatherPresetDefinition& to,
    float t) const noexcept {
    const float blend = Saturate(t);

    WeatherPresetDefinition result;
    result.cloudCover = Lerp(from.cloudCover, to.cloudCover, blend);
    result.precipitation = Lerp(from.precipitation, to.precipitation, blend);
    result.fogDensityMultiplier = Lerp(
        from.fogDensityMultiplier, to.fogDensityMultiplier, blend);
    result.fogStartScale = Lerp(from.fogStartScale, to.fogStartScale, blend);
    result.fogEndScale = Lerp(from.fogEndScale, to.fogEndScale, blend);
    result.windDirectionDegrees = BlendAngle(
        from.windDirectionDegrees, to.windDirectionDegrees, blend);
    result.windSpeed = Lerp(from.windSpeed, to.windSpeed, blend);
    result.gustAmplitude = Lerp(from.gustAmplitude, to.gustAmplitude, blend);
    result.gustFrequency = Lerp(from.gustFrequency, to.gustFrequency, blend);
    result.wetnessGain = Lerp(from.wetnessGain, to.wetnessGain, blend);
    result.puddleGain = Lerp(from.puddleGain, to.puddleGain, blend);
    result.ambientMultiplier = Lerp(
        from.ambientMultiplier, to.ambientMultiplier, blend);
    result.sunMultiplier = Lerp(from.sunMultiplier, to.sunMultiplier, blend);
    result.exposureBias = Lerp(from.exposureBias, to.exposureBias, blend);
    result.stormIntensity = Lerp(from.stormIntensity, to.stormIntensity, blend);
    result.skyTint = Lerp(from.skyTint, to.skyTint, blend);
    result.fogTint = Lerp(from.fogTint, to.fogTint, blend);
    return result;
}

void WeatherSystem::RebuildState(WeatherPresetDefinition definition) noexcept {
    m_state = {};
    m_state.preset = m_preset;
    m_state.transitioning = false;
    m_state.transitionAlpha = 1.0f;
    m_state.cloudCover = definition.cloudCover;
    m_state.precipitation = definition.precipitation;
    m_state.fogDensityMultiplier = definition.fogDensityMultiplier;
    m_state.fogStartScale = definition.fogStartScale;
    m_state.fogEndScale = definition.fogEndScale;
    m_state.windDirectionDegrees = WrapDegrees(definition.windDirectionDegrees);
    m_state.windSpeed = std::clamp(
        definition.windSpeed,
        0.0f,
        std::max(0.0f, m_tuning.maxWindSpeed));
    m_state.windGust = 0.0f;
    m_state.windVector = DirectionFromAzimuthElevation(
        m_state.windDirectionDegrees, 0.0f) * m_state.windSpeed;
    m_state.wetness = m_wetness;
    m_state.puddles = m_puddles;
    m_state.ambientMultiplier = definition.ambientMultiplier;
    m_state.sunMultiplier = definition.sunMultiplier;
    m_state.exposureBias = definition.exposureBias;
    m_state.stormIntensity = definition.stormIntensity;
    m_state.lightningFlash = 0.0f;
    m_state.skyTint = definition.skyTint;
    m_state.fogTint = definition.fogTint;
}

WeatherState WeatherSystem::Update(float deltaSeconds) {
    const float delta = std::max(0.0f, deltaSeconds);
    const float duration = std::max(0.0f, m_tuning.transitionSeconds);

    if (m_transitioning) {
        m_transitionElapsed += delta;
        if (duration <= kEpsilon || m_transitionElapsed >= duration) {
            m_transitionElapsed = duration;
            m_transitioning = false;
        }
    }

    const float rawAlpha = duration <= kEpsilon
        ? 1.0f
        : Saturate(m_transitionElapsed / duration);
    const float blendAlpha = SmoothStep01(rawAlpha);

    WeatherPresetDefinition current = m_transitioning
        ? BlendDefinitions(m_from, m_to, blendAlpha)
        : m_to;

    m_windTime += delta;
    const float gustFrequency = std::max(0.01f, current.gustFrequency);
    const float gustNoise = m_noise.Noise1(m_windTime * gustFrequency);
    const float gust = gustNoise
        * std::max(0.0f, current.gustAmplitude)
        * std::max(0.0f, m_tuning.gustStrengthMultiplier);

    const float windSpeed = std::clamp(
        std::max(0.0f, current.windSpeed) * (1.0f + gust),
        0.0f,
        std::max(0.0f, m_tuning.maxWindSpeed));
    const float directionNoise = m_noise.Noise1(m_windTime * gustFrequency + 37.0f);
    const float windDirection = WrapDegrees(
        current.windDirectionDegrees
        + directionNoise * m_tuning.gustDirectionDegrees);

    const float precipitation = Saturate(current.precipitation);
    if (precipitation > 0.01f) {
        m_wetness += precipitation
            * std::max(0.0f, current.wetnessGain)
            * std::max(0.0f, m_tuning.wetnessAccumulationMultiplier)
            * delta;
    } else {
        m_wetness -= std::max(0.0f, m_tuning.dryingRate) * delta;
    }
    m_wetness = Saturate(m_wetness);

    const float puddleThreshold = std::clamp(
        m_tuning.puddleWetnessThreshold,
        0.0f,
        0.99f);
    if (m_wetness > puddleThreshold) {
        const float excess = (m_wetness - puddleThreshold)
            / std::max(1.0e-4f, 1.0f - puddleThreshold);
        m_puddles += excess
            * std::max(0.0f, current.puddleGain)
            * delta;
    } else {
        m_puddles -= std::max(0.0f, m_tuning.puddleEvaporationRate) * delta;
    }
    m_puddles = Saturate(m_puddles);

    const float storm = Saturate(current.stormIntensity);
    if (storm > 0.01f) {
        m_flashRemaining = std::max(0.0f, m_flashRemaining - delta);
        m_flashTimer -= delta;

        if (m_flashTimer <= 0.0f && m_flashRemaining <= 0.0f) {
            m_flashRemaining = std::max(0.01f, m_tuning.lightningFlashSeconds);
            m_flashStrength = 0.4f + 0.6f * m_rng.NextFloat01();

            const float minimumInterval = std::max(
                0.05f,
                m_tuning.lightningMinIntervalSeconds);
            const float maximumInterval = std::max(
                minimumInterval,
                m_tuning.lightningMaxIntervalSeconds);
            const float interval = Lerp(
                minimumInterval,
                maximumInterval,
                m_rng.NextFloat01()) / std::max(0.1f, storm);
            m_flashTimer = interval;
        }
    } else {
        m_flashTimer = 0.0f;
        m_flashRemaining = 0.0f;
    }

    const float flashSeconds = std::max(0.01f, m_tuning.lightningFlashSeconds);
    const float lightningFlash = m_flashRemaining > 0.0f
        ? m_flashStrength * Saturate(m_flashRemaining / flashSeconds)
        : 0.0f;

    m_state.preset = m_preset;
    m_state.transitioning = m_transitioning;
    m_state.transitionAlpha = m_transitioning ? blendAlpha : 1.0f;
    m_state.cloudCover = current.cloudCover;
    m_state.precipitation = current.precipitation;
    m_state.fogDensityMultiplier = current.fogDensityMultiplier;
    m_state.fogStartScale = current.fogStartScale;
    m_state.fogEndScale = current.fogEndScale;
    m_state.windDirectionDegrees = windDirection;
    m_state.windSpeed = windSpeed;
    m_state.windGust = gust;
    m_state.windVector = DirectionFromAzimuthElevation(windDirection, 0.0f)
        * windSpeed;
    m_state.wetness = m_wetness;
    m_state.puddles = m_puddles;
    m_state.ambientMultiplier = current.ambientMultiplier;
    m_state.sunMultiplier = current.sunMultiplier;
    m_state.exposureBias = current.exposureBias;
    m_state.stormIntensity = current.stormIntensity;
    m_state.lightningFlash = lightningFlash;
    m_state.skyTint = current.skyTint;
    m_state.fogTint = current.fogTint;

    return m_state;
}

} // namespace ag3d::environment

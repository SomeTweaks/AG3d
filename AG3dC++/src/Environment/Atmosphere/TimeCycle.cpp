#include "TimeCycle.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ag3d::environment {

namespace {

template <typename Key, typename GetValue>
auto EvaluateCyclic(const std::vector<Key>& keys, float hour, GetValue getValue)
    -> decltype(getValue(keys[0])) {
    using Value = decltype(getValue(keys[0]));

    if (keys.empty()) {
        return Value{};
    }
    if (keys.size() == 1) {
        return getValue(keys[0]);
    }

    const int count = static_cast<int>(keys.size());
    const float wrappedHour = WrapHours(hour);

    int segment = -1;
    float segmentStart = 0.0f;
    float segmentEnd = 0.0f;
    float localHour = wrappedHour;

    for (int index = 0; index < count; ++index) {
        segmentStart = keys[static_cast<std::size_t>(index)].hour;
        segmentEnd = index + 1 < count
            ? keys[static_cast<std::size_t>(index + 1)].hour
            : keys.front().hour + kHoursPerDay;
        localHour = wrappedHour;
        if (localHour < segmentStart) {
            localHour += kHoursPerDay;
        }
        if (localHour >= segmentStart - 1.0e-5f
            && localHour <= segmentEnd + 1.0e-5f) {
            segment = index;
            break;
        }
    }

    if (segment < 0) {
        return getValue(keys.front());
    }

    const float duration = segmentEnd - segmentStart;
    if (duration <= 1.0e-5f) {
        return getValue(keys[static_cast<std::size_t>(segment)]);
    }

    const int previousIndex = (segment + count - 1) % count;
    const int nextIndex = (segment + 1) % count;
    const int nextNextIndex = (segment + 2) % count;

    float previousHour = keys[static_cast<std::size_t>(previousIndex)].hour;
    float nextHour = keys[static_cast<std::size_t>(nextIndex)].hour;
    float nextNextHour = keys[static_cast<std::size_t>(nextNextIndex)].hour;

    while (previousHour >= segmentStart) {
        previousHour -= kHoursPerDay;
    }
    while (nextHour <= segmentStart) {
        nextHour += kHoursPerDay;
    }
    while (nextNextHour <= nextHour) {
        nextNextHour += kHoursPerDay;
    }

    const Value previousValue = getValue(keys[static_cast<std::size_t>(previousIndex)]);
    const Value startValue = getValue(keys[static_cast<std::size_t>(segment)]);
    const Value endValue = getValue(keys[static_cast<std::size_t>(nextIndex)]);
    const Value nextNextValue = getValue(keys[static_cast<std::size_t>(nextNextIndex)]);

    const float previousSpan = std::max(nextHour - previousHour, 1.0e-5f);
    const float nextSpan = std::max(nextNextHour - segmentStart, 1.0e-5f);
    const Value startTangent = (endValue - previousValue) / previousSpan;
    const Value endTangent = (nextNextValue - startValue) / nextSpan;

    const float t = Saturate((localHour - segmentStart) / duration);
    return CubicHermite(startValue, startTangent, endValue, endTangent, t, duration);
}

template <typename Key>
void SanitizeKeys(std::vector<Key>& keys) {
    for (Key& key : keys) {
        key.hour = WrapHours(key.hour);
    }

    std::sort(
        keys.begin(),
        keys.end(),
        [](const Key& lhs, const Key& rhs) { return lhs.hour < rhs.hour; });

    std::vector<Key> unique;
    unique.reserve(keys.size());
    for (const Key& key : keys) {
        if (!unique.empty() && std::abs(key.hour - unique.back().hour) <= 1.0e-4f) {
            unique.back() = key;
        } else {
            unique.push_back(key);
        }
    }
    keys = std::move(unique);
}

[[nodiscard]] float SunDeclinationDegrees(int dayOfYear) noexcept {
    return 23.44f * std::sin(
        kTwoPi * (static_cast<float>(dayOfYear) - 81.0f) / 365.24f);
}

[[nodiscard]] CelestialPosition ComputeCelestial(
    float declinationDegrees,
    float hourAngleDegrees,
    float latitudeDegrees) noexcept {
    const float latitude = DegreesToRadians(
        std::clamp(latitudeDegrees, -89.0f, 89.0f));
    const float declination = DegreesToRadians(declinationDegrees);
    const float hourAngle = DegreesToRadians(hourAngleDegrees);

    const float sinLatitude = std::sin(latitude);
    const float cosLatitude = std::cos(latitude);
    const float sinDeclination = std::sin(declination);
    const float cosDeclination = std::cos(declination);

    const float sinElevation = sinLatitude * sinDeclination
        + cosLatitude * cosDeclination * std::cos(hourAngle);
    const float elevation = std::asin(std::clamp(sinElevation, -1.0f, 1.0f));
    const float cosElevation = std::cos(elevation);

    float azimuth = 0.0f;
    if (cosElevation > 1.0e-5f) {
        const float sinAzimuth = -cosDeclination * std::sin(hourAngle) / cosElevation;
        const float cosAzimuth = (sinDeclination
            - sinLatitude * sinElevation) / (cosLatitude * cosElevation);
        azimuth = std::atan2(sinAzimuth, cosAzimuth);
    }

    CelestialPosition position;
    position.azimuthDegrees = WrapDegrees(RadiansToDegrees(azimuth));
    position.elevationDegrees = RadiansToDegrees(elevation);
    position.declinationDegrees = declinationDegrees;
    position.hourAngleDegrees = hourAngleDegrees;
    return position;
}

} // namespace

Color3 TimeCycle::ColorCurve::Evaluate(float hour) const noexcept {
    return EvaluateCyclic(
        keys,
        hour,
        [](const ColorKeyframe& key) { return key.color; });
}

float TimeCycle::ScalarCurve::Evaluate(float hour) const noexcept {
    return EvaluateCyclic(
        keys,
        hour,
        [](const ScalarKeyframe& key) { return key.value; });
}

TimeCycle::TimeCycle(TimeCycleTuning tuning)
    : m_tuning(std::move(tuning)),
      m_hour(WrapHours(m_tuning.startHour)) {
    Refresh();
}

void TimeCycle::Reset() {
    m_hour = WrapHours(m_tuning.startHour);
}

void TimeCycle::SetTuning(const TimeCycleTuning& tuning) {
    m_tuning = tuning;
    Refresh();
}

void TimeCycle::Refresh() {
    m_zenith.keys = m_tuning.zenithColors;
    m_horizon.keys = m_tuning.horizonColors;
    m_ambient.keys = m_tuning.ambientColors;
    m_sunIntensity.keys = m_tuning.sunIntensity;
    m_moonIntensity.keys = m_tuning.moonIntensity;
    m_ambientIntensity.keys = m_tuning.ambientIntensity;
    m_fogDensity.keys = m_tuning.fogDensity;
    m_fogStart.keys = m_tuning.fogStart;
    m_fogEnd.keys = m_tuning.fogEnd;
    m_exposureEV.keys = m_tuning.exposureEV;
    m_contrast.keys = m_tuning.contrast;

    SanitizeKeys(m_zenith.keys);
    SanitizeKeys(m_horizon.keys);
    SanitizeKeys(m_ambient.keys);
    SanitizeKeys(m_sunIntensity.keys);
    SanitizeKeys(m_moonIntensity.keys);
    SanitizeKeys(m_ambientIntensity.keys);
    SanitizeKeys(m_fogDensity.keys);
    SanitizeKeys(m_fogStart.keys);
    SanitizeKeys(m_fogEnd.keys);
    SanitizeKeys(m_exposureEV.keys);
    SanitizeKeys(m_contrast.keys);
}

void TimeCycle::SetHour(float hour) noexcept {
    m_hour = WrapHours(hour);
}

void TimeCycle::AdvanceHours(float hours) noexcept {
    m_hour = WrapHours(m_hour + hours);
}

TimeCycleState TimeCycle::Update(float deltaSeconds) noexcept {
    const float delta = std::max(0.0f, deltaSeconds);
    AdvanceHours(delta * m_tuning.hoursPerSecond);
    return Evaluate(m_hour);
}

CelestialPosition TimeCycle::ComputeSunPosition(float hour) const noexcept {
    const float declination = SunDeclinationDegrees(m_tuning.dayOfYear);
    const float hourAngle = WrapSignedDegrees(
        15.0f * (WrapHours(hour) - 12.0f) + m_tuning.longitudeDegrees);
    return ComputeCelestial(declination, hourAngle, m_tuning.latitudeDegrees);
}

float TimeCycle::ComputeMoonPhase() const noexcept {
    float phase = std::fmod(
        (static_cast<float>(m_tuning.dayOfYear) - 1.0f) / 29.530588f
            + m_tuning.moonPhaseOffset,
        1.0f);
    if (phase < 0.0f) {
        phase += 1.0f;
    }
    return phase;
}

CelestialPosition TimeCycle::ComputeMoonPosition(float hour, float moonPhase) const noexcept {
    const float declination = SunDeclinationDegrees(m_tuning.dayOfYear);
    const float sunHourAngle = 15.0f * (WrapHours(hour) - 12.0f)
        + m_tuning.longitudeDegrees;
    const float phase = moonPhase - std::floor(moonPhase);

    const float moonHourAngle = WrapSignedDegrees(
        sunHourAngle + 360.0f * phase);
    const float moonDeclination = declination
        + 5.14f * std::sin(
            kTwoPi * (static_cast<float>(m_tuning.dayOfYear) / 27.321661f + phase));

    return ComputeCelestial(moonDeclination, moonHourAngle, m_tuning.latitudeDegrees);
}

TimeCycleState TimeCycle::Evaluate(float hour) const noexcept {
    const float wrappedHour = WrapHours(hour);

    TimeCycleState state;
    state.hour = wrappedHour;
    state.dayFraction = wrappedHour / kHoursPerDay;

    const CelestialPosition sun = ComputeSunPosition(wrappedHour);
    state.moonPhase = ComputeMoonPhase();
    const CelestialPosition moon = ComputeMoonPosition(wrappedHour, state.moonPhase);

    state.sunAzimuthDegrees = sun.azimuthDegrees;
    state.sunElevationDegrees = sun.elevationDegrees;
    state.moonAzimuthDegrees = moon.azimuthDegrees;
    state.moonElevationDegrees = moon.elevationDegrees;
    state.sunDirection = DirectionFromAzimuthElevation(
        sun.azimuthDegrees, sun.elevationDegrees);
    state.moonDirection = DirectionFromAzimuthElevation(
        moon.azimuthDegrees, moon.elevationDegrees);

    state.zenithColor = MaxColor(m_zenith.Evaluate(wrappedHour), 0.0f);
    state.horizonColor = MaxColor(m_horizon.Evaluate(wrappedHour), 0.0f);
    state.ambientColor = MaxColor(m_ambient.Evaluate(wrappedHour), 0.0f);

    const float horizonFade = Saturate((sun.elevationDegrees + 1.0f) / 3.0f);
    state.sunIntensity = Saturate(m_sunIntensity.Evaluate(wrappedHour))
        * horizonFade;

    const float moonBrightness = 1.0f - std::abs(2.0f * state.moonPhase - 1.0f);
    const float moonHorizonFade = Saturate((moon.elevationDegrees + 2.0f) / 8.0f);
    state.moonIntensity = Saturate(m_moonIntensity.Evaluate(wrappedHour))
        * moonHorizonFade
        * (0.25f + 0.75f * moonBrightness);

    state.ambientIntensity = Saturate(m_ambientIntensity.Evaluate(wrappedHour));
    state.starVisibility = Saturate(-sun.elevationDegrees / 12.0f)
        * Saturate(m_tuning.starIntensity);
    state.exposureEV = m_exposureEV.Evaluate(wrappedHour);
    state.contrast = std::max(0.1f, m_contrast.Evaluate(wrappedHour));

    state.fogDensity = std::max(0.0f, m_fogDensity.Evaluate(wrappedHour));
    state.fogStart = std::max(0.0f, m_fogStart.Evaluate(wrappedHour));
    state.fogEnd = std::max(
        state.fogStart + 1.0f,
        m_fogEnd.Evaluate(wrappedHour));

    state.fogColor = MaxColor(
        Lerp(state.horizonColor, state.ambientColor, 0.5f),
        0.0f);

    const float warm = 1.0f - Saturate(sun.elevationDegrees / 30.0f);
    state.sunColor = {
        1.0f,
        Lerp(0.82f, 0.52f, warm),
        Lerp(0.70f, 0.24f, warm),
    };
    state.moonColor = {0.55f, 0.65f, 0.95f};

    return state;
}

} // namespace ag3d::environment

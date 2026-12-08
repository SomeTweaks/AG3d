#include "Environment/Atmosphere/TimeCycle.h"
#include "Environment/Atmosphere/WeatherSystem.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool NearColor(
    const ag3d::environment::Color3& lhs,
    const ag3d::environment::Color3& rhs,
    float epsilon = 1.0e-3f) {
    return Near(lhs.r, rhs.r, epsilon)
        && Near(lhs.g, rhs.g, epsilon)
        && Near(lhs.b, rhs.b, epsilon);
}

void TestSunAndMoon() {
    using namespace ag3d::environment;

    TimeCycleTuning tuning;
    tuning.latitudeDegrees = 40.0f;
    tuning.longitudeDegrees = 0.0f;
    tuning.dayOfYear = 172;
    tuning.hoursPerSecond = 0.0f;
    tuning.startHour = 12.0f;

    TimeCycle cycle(tuning);
    const TimeCycleState noon = cycle.Evaluate(12.0f);
    const TimeCycleState midnight = cycle.Evaluate(0.0f);
    const TimeCycleState morning = cycle.Evaluate(6.0f);

    Check(noon.sunElevationDegrees > 60.0f,
        "summer noon sun should be high at latitude 40");
    Check(noon.sunElevationDegrees <= 90.0f, "sun elevation should stay within range");
    Check(noon.sunAzimuthDegrees > 150.0f && noon.sunAzimuthDegrees < 210.0f,
        "noon sun should be roughly south");
    Check(morning.sunElevationDegrees > 0.0f,
        "summer sunrise should already be above the horizon at 06:00");
    Check(morning.sunElevationDegrees < noon.sunElevationDegrees,
        "morning sun should be lower than noon sun");
    Check(morning.sunAzimuthDegrees < 150.0f,
        "morning sun should be in the eastern half of the sky");
    Check(midnight.sunElevationDegrees < 0.0f,
        "midnight sun should be below the horizon");

    Check(noon.sunIntensity > midnight.sunIntensity + 0.5f,
        "sun intensity should peak during the day");
    Check(noon.ambientIntensity > midnight.ambientIntensity,
        "ambient light should be brighter during the day");
    Check(noon.starVisibility < 0.05f, "stars should be hidden at noon");
    Check(midnight.starVisibility > 0.5f, "stars should be visible at midnight");
    Check(noon.fogEnd > noon.fogStart, "fog end should follow fog start");
    Check(noon.contrast > 0.5f, "contrast should be a positive ACES parameter");
    Check(noon.moonPhase >= 0.0f && noon.moonPhase < 1.0f,
        "moon phase should be normalized");
    Check(Near(Length(noon.sunDirection), 1.0f, 0.01f),
        "sun direction should be a unit vector");
    Check(Near(Length(noon.moonDirection), 1.0f, 0.01f),
        "moon direction should be a unit vector");

    const TimeCycleState noonAgain = cycle.Evaluate(12.0f);
    Check(Near(noon.sunElevationDegrees, noonAgain.sunElevationDegrees),
        "sun position should be deterministic");
    Check(NearColor(noon.zenithColor, noonAgain.zenithColor),
        "sky colors should be deterministic");
}

void TestTimeAdvanceAndColors() {
    using namespace ag3d::environment;

    TimeCycleTuning tuning;
    tuning.hoursPerSecond = 1.0f;
    tuning.startHour = 6.0f;

    TimeCycle cycle(tuning);
    Check(Near(cycle.Hour(), 6.0f), "time cycle should start at the tuned hour");

    const TimeCycleState advanced = cycle.Update(2.0f);
    Check(Near(cycle.Hour(), 8.0f), "update should advance by hoursPerSecond");
    Check(Near(advanced.hour, 8.0f), "returned state should match the advanced hour");

    cycle.SetHour(25.0f);
    Check(Near(cycle.Hour(), 1.0f), "set hour should wrap into the 24-hour day");
    cycle.AdvanceHours(-2.0f);
    Check(Near(cycle.Hour(), 23.0f), "negative advance should wrap backwards");
    static_cast<void>(cycle.Update(-1.0f));
    Check(Near(cycle.Hour(), 23.0f), "negative delta should not move time backwards");

    const TimeCycleState noon = cycle.Evaluate(12.0f);
    const TimeCycleState night = cycle.Evaluate(0.0f);
    Check(noon.zenithColor.b > night.zenithColor.b,
        "noon zenith should be bluer than the night zenith");
    Check(noon.horizonColor.r > night.horizonColor.r,
        "noon horizon should be brighter than the night horizon");

    const TimeCycleState nearKey = cycle.Evaluate(12.0f);
    const TimeCycleState justAfterKey = cycle.Evaluate(12.001f);
    Check(NearColor(nearKey.zenithColor, justAfterKey.zenithColor, 0.01f),
        "color spline should be continuous across a keyframe");
    Check(NearColor(nearKey.horizonColor, justAfterKey.horizonColor, 0.01f),
        "horizon spline should be continuous across a keyframe");

    Check(noon.fogDensity > 0.0f, "fog density should remain positive");
    Check(noon.fogStart >= 0.0f, "fog start should be non-negative");
    Check(noon.fogEnd > noon.fogStart, "fog end should exceed fog start");

    TimeCycleTuning edited = tuning;
    edited.starIntensity = 0.0f;
    cycle.SetTuning(edited);
    Check(Near(cycle.Evaluate(0.0f).starVisibility, 0.0f),
        "star intensity slider should control night stars");
}

void TestWeatherPresets() {
    using namespace ag3d::environment;

    WeatherSystemTuning tuning;
    tuning.transitionSeconds = 1.0f;
    tuning.lightningMinIntervalSeconds = 0.10f;
    tuning.lightningMaxIntervalSeconds = 0.20f;

    WeatherSystem weather(tuning, WeatherPreset::Clear);
    WeatherState clear = weather.Update(1.0f / 60.0f);
    Check(clear.preset == WeatherPreset::Clear, "weather should start on the clear preset");
    Check(clear.cloudCover < 0.2f, "clear weather should have little cloud cover");
    Check(clear.precipitation < 0.01f, "clear weather should not rain");
    Check(clear.windSpeed > 0.0f, "clear weather should still have a light wind");

    weather.SnapToPreset(WeatherPreset::TropicalStorm);
    const WeatherState storm = weather.Update(1.0f / 60.0f);
    Check(storm.preset == WeatherPreset::TropicalStorm,
        "snap should switch the active preset");
    Check(storm.cloudCover > 0.95f, "tropical storm should be fully overcast");
    Check(storm.precipitation > 0.95f, "tropical storm should have heavy rain");
    Check(storm.stormIntensity > 0.9f, "tropical storm should expose storm intensity");
    Check(storm.fogDensityMultiplier > 2.0f, "tropical storm should thicken fog");
    Check(storm.windSpeed > 10.0f, "tropical storm should have strong wind");
    Check(Length(storm.windVector) > 5.0f, "storm wind vector should be significant");
    Check(std::strcmp(WeatherSystem::PresetName(WeatherPreset::TropicalStorm), "TropicalStorm") == 0,
        "preset names should be stable for UI labels");

    WeatherState wet = storm;
    for (int tick = 0; tick < 300; ++tick) {
        wet = weather.Update(1.0f / 60.0f);
    }
    Check(wet.wetness > 0.5f, "rain should accumulate road wetness");
    Check(wet.puddles > 0.2f, "sustained rain should accumulate puddles");

    bool sawLightning = false;
    for (int tick = 0; tick < 300; ++tick) {
        const WeatherState state = weather.Update(1.0f / 60.0f);
        if (state.lightningFlash > 0.0f) {
            sawLightning = true;
        }
    }
    Check(sawLightning, "tropical storm should produce deterministic lightning flashes");
}

void TestWeatherTransitionsAndWind() {
    using namespace ag3d::environment;

    WeatherSystemTuning tuning;
    tuning.transitionSeconds = 1.0f;
    tuning.lightningMinIntervalSeconds = 0.1f;
    tuning.lightningMaxIntervalSeconds = 0.2f;

    WeatherSystem weather(tuning, WeatherPreset::Clear);
    weather.SetPreset(WeatherPreset::TropicalStorm);
    Check(weather.Transitioning(), "setting a preset should begin a transition");

    const WeatherState early = weather.Update(0.05f);
    Check(early.transitioning, "state should report an active transition");
    Check(early.transitionAlpha < 0.5f, "early transition should be partial");
    Check(early.cloudCover < 0.8f, "weather should blend rather than snap");

    WeatherState completed = early;
    for (int tick = 0; tick < 120; ++tick) {
        completed = weather.Update(1.0f / 60.0f);
    }
    Check(!weather.Transitioning(), "transition should complete after its duration");
    Check(Near(completed.transitionAlpha, 1.0f), "completed transition should report full alpha");
    Check(completed.cloudCover > 0.9f, "completed transition should reach the storm preset");

    weather.NextPreset();
    Check(weather.TargetPreset() == WeatherPreset::Foggy,
        "next preset should cycle through the preset list");

    WeatherSystem gusting(tuning, WeatherPreset::Clear);
    float maximumGust = 0.0f;
    WeatherState gustState = gusting.State();
    for (int tick = 0; tick < 900; ++tick) {
        gustState = gusting.Update(1.0f / 60.0f);
        maximumGust = std::max(maximumGust, std::abs(gustState.windGust));
    }
    Check(maximumGust > 0.01f, "wind should gust over time");
    Check(gustState.windSpeed >= 0.0f && gustState.windSpeed <= tuning.maxWindSpeed,
        "wind speed should stay within its tuning bounds");
    Check(Near(Length(gustState.windVector), gustState.windSpeed, 0.01f),
        "horizontal wind vector should match wind speed");

    weather.SnapToPreset(WeatherPreset::Clear);
    WeatherState drying = weather.State();
    for (int tick = 0; tick < 1200; ++tick) {
        drying = weather.Update(1.0f / 60.0f);
    }
    Check(drying.wetness < 0.05f, "clear weather should dry the road");
}

void TestWeatherDeterminismAndComposition() {
    using namespace ag3d::environment;

    WeatherSystemTuning tuning;
    tuning.transitionSeconds = 0.0f;
    tuning.lightningMinIntervalSeconds = 0.1f;
    tuning.lightningMaxIntervalSeconds = 0.2f;

    WeatherSystem first(tuning, WeatherPreset::Clear);
    WeatherSystem second(tuning, WeatherPreset::Clear);
    first.SnapToPreset(WeatherPreset::TropicalStorm);
    second.SnapToPreset(WeatherPreset::TropicalStorm);

    for (int tick = 0; tick < 240; ++tick) {
        static_cast<void>(first.Update(1.0f / 60.0f));
        static_cast<void>(second.Update(1.0f / 60.0f));
    }

    const WeatherState a = first.State();
    const WeatherState b = second.State();
    Check(Near(a.cloudCover, b.cloudCover), "weather blending should be deterministic");
    Check(Near(a.windSpeed, b.windSpeed), "wind simulation should be deterministic");
    Check(Near(a.windDirectionDegrees, b.windDirectionDegrees),
        "wind direction should be deterministic");
    Check(Near(a.wetness, b.wetness), "wetness should be deterministic");
    Check(Near(a.puddles, b.puddles), "puddle accumulation should be deterministic");
    Check(Near(a.lightningFlash, b.lightningFlash),
        "lightning should be deterministic for a fixed seed");

    TimeCycleTuning timeTuning;
    TimeCycle cycle(timeTuning);
    const TimeCycleState sky = cycle.Evaluate(12.0f);

    WeatherSystem foggy(tuning, WeatherPreset::Foggy);
    const WeatherState fogState = foggy.Update(1.0f / 60.0f);
    const TimeCycleState combined = ApplyWeatherToTimeCycle(sky, fogState);

    Check(combined.fogDensity > sky.fogDensity,
        "weather composition should thicken clear-sky fog");
    Check(combined.fogEnd < sky.fogEnd,
        "foggy weather should shorten the fog end distance");
    Check(Near(combined.exposureEV, sky.exposureEV + fogState.exposureBias),
        "weather composition should add its exposure bias");
    Check(combined.sunIntensity <= sky.sunIntensity + 0.001f,
        "foggy weather should reduce direct sun intensity");
}

void TestPresetSliders() {
    using namespace ag3d::environment;

    WeatherSystemTuning tuning;
    tuning.transitionSeconds = 0.0f;
    tuning.presets[0].cloudCover = 0.42f;
    tuning.presets[0].windDirectionDegrees = 123.0f;

    WeatherSystem weather(tuning, WeatherPreset::Clear);
    const WeatherState state = weather.Update(1.0f / 60.0f);
    Check(Near(state.cloudCover, 0.42f), "preset definitions should be editable through tuning");
    Check(Near(state.windDirectionDegrees, 123.0f, 25.0f),
        "edited preset wind direction should reach the state");

    WeatherPresetDefinition& definition = weather.PresetDefinition(WeatherPreset::Foggy);
    definition.fogDensityMultiplier = 7.5f;
    weather.SnapToPreset(WeatherPreset::Foggy);
    Check(Near(weather.State().fogDensityMultiplier, 7.5f),
        "preset trigger should read the latest tuning values");
}

} // namespace

int main() {
    TestSunAndMoon();
    TestTimeAdvanceAndColors();
    TestWeatherPresets();
    TestWeatherTransitionsAndWind();
    TestWeatherDeterminismAndComposition();
    TestPresetSliders();

    if (g_failures == 0) {
        std::cout << "All atmosphere tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " atmosphere test(s) failed.\n";
    return 1;
}

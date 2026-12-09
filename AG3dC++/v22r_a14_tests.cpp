// AG3D v22r_a14 Test Suite

#include " pch.h\

#include <cmath>

#include <cstdio>

#include <cstdlib>



namespace ag3d::test::v22r_a14 {

// AudioV22 Determinism Tests

void TestOscillatorDeterminism() {

    using namespace ag3d::audio;

    OscillatorTuning tuning;

    tuning.waveform = Waveform::Sine;

    tuning.frequency = 440.0f;

    tuning.noiseSeed = 0xDEAD10DEu;

    tuning.pulseWidth = 0.5f;

    tuning.noiseRate = 0.5f;

    Oscillator osc1(tuning);

    Oscillator osc2(tuning);

    const int sampleCount = 1024;

    float samples1[sampleCount];

    float samples2[sampleCount];

    for (int i = 0; i < sampleCount; ++i) {

        samples1[i] = osc1.NextSample();

        samples2[i] = osc2.NextSample();

    }

    for (int i = 0; i < sampleCount; ++i) {

        if (std::abs(samples1[i] - samples2[i]) > 1.0e-5f) {

            // Determinism failure

        }

}

// ReHumanSkeleton Tests

void TestSkeletonRestDirection() {

    using namespace ag3d::rehuman;

    ReHumanSkeleton skeleton;

}

void TestSkeletonBoneAccess() {

    using namespace ag3d::rehuman;

    ReHumanSkeleton skeleton;

    for (int i = 0; i < (int)ReHumanBone::Count; ++i) {

        auto& bone = skeleton.m_bones[i];

        (void)bone;

    }

// TimeCycle Tests

void TestTimeCycleDeterminism() {

    using namespace ag3d::environment;

    TimeCycleTuning tuning;

    tuning.latitudeDegrees = 40.0f;

    tuning.longitudeDegrees = 0.0f;

    tuning.startHour = 12.0f;

    tuning.zenithColors = {};

    tuning.horizonColors = {};

    tuning.ambientColors = {};

    tuning.fogDensity = {};

    tuning.fogStart = {};

    tuning.fogEnd = {};

    tuning.exposureEV = {};

    tuning.contrast = {};

    tuning.dayOfYear = 172;

    tuning.moonPhaseOffset = 0.0f;

    tuning.starIntensity = 1.0f;

    TimeCycle cycle1(tuning);

    TimeCycle cycle2(tuning);

    for (float hour : {0.0f, 6.0f, 12.0f, 18.0f, 24.0f}) {

        auto state1 = cycle1.Evaluate(hour);

        auto state2 = cycle2.Evaluate(hour);

        if (std::abs(state1.hour - state2.hour) > 1.0e-5f) {}

        if (std::abs(state1.sunElevationDegrees - state2.sunElevationDegrees) > 1.0e-3f) {}

        }

void TestTimeCycleSanitizeKeys() {

    // Test SanitizeKeys handling

}

// EditorMain Security Tests

void TestEditorPaceFrame() {

    // Review: PaceFrame uses QueryPerformanceCounter and waitable timers

}

void TestEditorSaveScreenshot() {

    // Review: SaveScreenshot writes BMP files

}

int main() {

    int failures = 0;


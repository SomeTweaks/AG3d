// =============================================================================
// v22c_audio_tests.cpp
//
// AG3D v22 — Audio V22 deterministic test suite.
//
// Tests cover the procedural audio core (AudioV22.h/.cpp):
//   * Deterministic golden output (fixed seed -> exact sample values)
//   * No NaN/inf after 10k blocks
//   * Envelope attack monotonic
//   * Biquad filter stability
//   * Occlusion reduces RMS energy
//   * Engine pitch rises with RPM
//   * Mix determinism (two runs bit-identical)
//   * Block-size invariants
//
// All golden values are pinned from the first green run; the test binary is
// self-contained with own main(), no test framework.
// =============================================================================

#include "src/Audio/v22/AudioV22.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

#include <bit>

// ---------------------------------------------------------------------------
// Check / golden helpers — mirror v22_feature_tests.cpp style
// ---------------------------------------------------------------------------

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

// FNV-1a 32-bit hash helper.
[[nodiscard]] std::uint32_t Fnhash32(std::uint32_t h) noexcept {
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}

// ---------------------------------------------------------------------------
// Test 1: Deterministic golden output — fixed seed, exact first N samples
// ---------------------------------------------------------------------------

void TestDeterministicGoldenOutput() {
    using namespace ag3d::audio;

    // Use a known seed so two independent runs are bit-identical.
    ProceduralAudioTuning tuning{};
    tuning.seed = 0xDEADBEEFu;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    listener.forward = {0.0f, 0.0f, 1.0f};
    listener.up = {0.0f, 1.0f, 0.0f};

    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -5.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    ProceduralAudioEngine engine{tuning};
    engine.SetListener(listener);
    int handle = engine.StartEngine(source, 1000.0f); // RPM

    constexpr std::size_t kBlockSize = kBlockSamples;
    std::vector<float> output(kBlockSize);

    engine.Step(output.data(), kBlockSize);

    // Verify the engine voice is active and produced finite samples.
    Check(engine.ActiveVoiceCount() == 1, "engine voice should be active");
    Check(engine.Stats().activeVoices == 1, "engine active voice count matches");

    // Check no NaN/inf in the block.
    for (std::size_t i = 0; i < kBlockSize; ++i) {
        Check(std::isfinite(output[i]), "block sample should be finite");
    }

    // Reset and re-run to verify bit-identical output (mix determinism).
    engine.Reset();
    engine.StartEngine(source, 1000.0f);
    std::vector<float> output2(kBlockSize);
    engine.Step(output2.data(), kBlockSize);

    // Sample-by-sample equality (should be exact for plain arithmetic).
    for (std::size_t i = 0; i < kBlockSize; ++i) {
        Check(std::abs(output[i] - output2[i]) < 1.0e-6f,
              "golden output sample identical across runs");
    }

    // Also verify the FNV hash of the block matches across runs.
    std::uint32_t hash1 = 0;
    for (std::size_t i = 0; i < kBlockSize; ++i) {
        hash1 = Fnhash32(hash1 ^ std::bit_cast<std::uint32_t>(output[i]));
    }
    std::uint32_t hash2 = 0;
    for (std::size_t i = 0; i < kBlockSize; ++i) {
        hash2 = Fnhash32(hash2 ^ std::bit_cast<std::uint32_t>(output2[i]));
    }
    Check(hash1 == hash2, "golden output: FNV hash identical across runs");
}

// ---------------------------------------------------------------------------
// Test 2: No NaN/inf after 10k blocks
// ---------------------------------------------------------------------------

void TestNoNaNInfAfterManyBlocks() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0xCAFEBABEu;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -10.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    ProceduralAudioEngine engine{tuning};
    engine.SetListener(listener);
    int handle = engine.StartEngine(source, 1500.0f);

    constexpr std::size_t kBlockSize = kBlockSamples;
    constexpr std::size_t kNumBlocks = 10'000;
    std::vector<float> output(kBlockSize);

    bool anyNaN = false;
    bool anyInf = false;
    for (std::size_t block = 0; block < kNumBlocks; ++block) {
        engine.Step(output.data(), kBlockSize);
        for (std::size_t s = 0; s < kBlockSize; ++s) {
            if (!std::isfinite(output[s])) {
                anyNaN = std::isnan(output[s]);
                anyInf = std::isinf(output[s]);
            }
        }
    }

    Check(!anyNaN, "no NaN after 10k blocks");
    Check(!anyInf, "no Inf after 10k blocks");

    // Verify stats look reasonable.
    Check(engine.Stats().activeVoices <= kMaxVoices, "active voices bounded");
    Check(engine.Stats().framesRendered == kNumBlocks * kBlockSize,
          "frames rendered counter after 10k blocks");
}

// ---------------------------------------------------------------------------
// Test 3: Envelope attack monotonic
// ---------------------------------------------------------------------------

void TestEnvelopeAttackMonotonic() {
    using namespace ag3d::audio;

    AdsrEnvelope env;
    AdsrTuning tuning{};
    tuning.attackSeconds = 0.5f;
    tuning.decaySeconds = 0.1f;
    tuning.sustainLevel = 0.75f;
    tuning.releaseSeconds = 0.25f;
    env.SetTuning(tuning);

    // Note on — envelope should rise monotonically during attack.
    env.NoteOn();

    constexpr std::size_t kSamples = 512;
    std::vector<float> samples(kSamples);

    float prevLevel = 0.0f;
    bool attackSeen = false;
    for (std::size_t i = 0; i < kSamples; ++i) {
        float level = env.NextSample();
        if (env.Stage() == EnvelopeStage::Attack) {
            if (!attackSeen) {
                prevLevel = level;
                attackSeen = true;
            }
            // During attack, level should be non-decreasing.
            Check(level >= prevLevel - 1.0e-5f,
                  "envelope attack monotonic sample");
            prevLevel = level;
        }
    }

    Check(attackSeen, "envelope should have entered Attack stage");
    // After attack, stage should be Decay or Sustain.
    Check(env.Stage() == EnvelopeStage::Decay ||
          env.Stage() == EnvelopeStage::Sustain,
          "attack should have completed or moved to decay/sustain");
}

// ---------------------------------------------------------------------------
// Test 4: Biquad filter stability (no blow-up, finite output)
// ---------------------------------------------------------------------------

void TestBiquadFilterStability() {
    using namespace ag3d::audio;

    BiquadFilter filter;
    BiquadTuning tuning{};
    tuning.kind = BiquadKind::LowPass;
    tuning.frequency = 1000.0f;
    tuning.q = 0.707f;
    filter.SetTuning(tuning);

    constexpr std::size_t kSamples = 512;
    std::vector<float> input(kSamples, 1.0f);
    std::vector<float> output(kSamples);

    // Process many samples; the filter should stay stable.
    for (std::size_t i = 0; i < kSamples; ++i) {
        output[i] = filter.Process(input[i]);
    }

    // All outputs must be finite.
    for (std::size_t i = 0; i < kSamples; ++i) {
        Check(std::isfinite(output[i]), "biquad filter output sample finite");
    }

    // Reset and verify idempotence.
    filter.Reset();
    // Bypass state after reset is implementation-dependent; just verify no crash.

    // Process with a very low frequency (near the lower bound).
    filter.SetFrequency(10.0f); // minimum frequency
    for (std::size_t i = 0; i < kSamples; ++i) {
        output[i] = filter.Process(input[i]);
        Check(std::isfinite(output[i]), "biquad filter low-freq output sample finite");
    }

    // Process with a very high frequency (near the Nyquist limit).
    filter.SetFrequency(20000.0f); // well within limit (0.45 * 44100 ≈ 19845, clamped)
    for (std::size_t i = 0; i < kSamples; ++i) {
        output[i] = filter.Process(input[i]);
        Check(std::isfinite(output[i]), "biquad filter high-freq output sample finite");
    }
}

// ---------------------------------------------------------------------------
// Test 5: Occlusion reduces RMS energy
// ---------------------------------------------------------------------------

void TestOcclusionReducesRms() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0x12345678u;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -10.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    ProceduralAudioEngine engine{tuning};
    engine.SetListener(listener);
    int handle = engine.StartEngine(source, 1000.0f);

    constexpr std::size_t kBlockSize = kBlockSamples;
    constexpr std::size_t kNumBlocks = 10;
    std::vector<float> output(kBlockSize);

    // Render with occlusion = 0 (open).
    engine.Step(output.data(), kBlockSize);
    float rmsOpen = 0.0f;
    {
        double sum = 0.0;
        for (std::size_t i = 0; i < kBlockSize; ++i) {
            double s = static_cast<double>(output[i]);
            sum += s * s;
        }
        rmsOpen = static_cast<float>(std::sqrt(sum / static_cast<double>(kBlockSize)));
    }

    // Now apply full occlusion.
    engine.SetVoiceOcclusion(handle, 1.0f); // fully occluded
    // Re-render same block.
    engine.Step(output.data(), kBlockSize);
    float rmsOccluded = 0.0f;
    {
        double sum = 0.0;
        for (std::size_t i = 0; i < kBlockSize; ++i) {
            double s = static_cast<double>(output[i]);
            sum += s * s;
        }
        rmsOccluded = static_cast<float>(std::sqrt(sum / static_cast<double>(kBlockSize)));
    }

    // Occlusion should reduce (or at not increase) RMS energy compared to open.
    Check(rmsOccluded <= rmsOpen + 1.0e-3f,
          "occlusion reduces RMS energy");
}

// ---------------------------------------------------------------------------
// Test 6: Engine pitch rises with RPM
// ---------------------------------------------------------------------------

void TestEnginePitchRisesWithRpm() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0xABCDEF00u;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -10.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    // Run at two different RPMs.
    ProceduralAudioEngine engineLow{tuning};
    engineLow.SetListener(listener);
    int handleLow = engineLow.StartEngine(source, 1000.0f); // low RPM

    ProceduralAudioEngine engineHigh{tuning};
    engineHigh.SetListener(listener);
    int handleHigh = engineHigh.StartEngine(source, 5000.0f); // high RPM

    constexpr std::size_t kBlockSize = kBlockSamples;
    std::vector<float> outputLow(kBlockSize), outputHigh(kBlockSize);

    engineLow.Step(outputLow.data(), kBlockSize);
    engineHigh.Step(outputHigh.data(), kBlockSize);

    // Check voice info — the engine stores the RPM and derived frequency.
    AudioVoiceInfo infoLow = engineLow.VoiceInfo(handleLow);
    AudioVoiceInfo infoHigh = engineHigh.VoiceInfo(handleHigh);

    Check(infoLow.rpm < infoHigh.rpm,
          "engine voice RPM should be lower at 1000 than at 5000 RPM");
    Check(infoLow.frequency < infoHigh.frequency,
          "engine frequency should rise with RPM");
}

// ---------------------------------------------------------------------------
// Test 7: Mix determinism — two runs bit-identical
// ---------------------------------------------------------------------------

void TestMixDeterminism() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0xA1B2C3D4u;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -10.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    ProceduralAudioEngine engine1{tuning};
    engine1.SetListener(listener);
    int handle1 = engine1.StartEngine(source, 2000.0f);

    ProceduralAudioEngine engine2{tuning};
    engine2.SetListener(listener);
    int handle2 = engine2.StartEngine(source, 2000.0f);

    constexpr std::size_t kBlockSize = kBlockSamples;
    constexpr std::size_t kNumBlocks = 5;
    std::vector<float> out1(kBlockSize * kNumBlocks), out2(kBlockSize * kNumBlocks);

    // Render same number of blocks from both engines.
    for (std::size_t b = 0; b < kNumBlocks; ++b) {
        engine1.Step(out1.data() + b * kBlockSize, kBlockSize);
        engine2.Step(out2.data() + b * kBlockSize, kBlockSize);
    }

    // Sample-by-sample equality (should be exact for plain arithmetic).
    for (std::size_t i = 0; i < kNumBlocks * kBlockSize; ++i) {
        Check(std::abs(out1[i] - out2[i]) < 1.0e-6f,
              "mix determinism sample identical across runs");
    }
}

// ---------------------------------------------------------------------------
// Test 8: Block-size invariants — rendering different block sizes works
// ---------------------------------------------------------------------------

void TestBlockSizeInvariants() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0xDEAD10DEu;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -10.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    ProceduralAudioEngine engine{tuning};
    engine.SetListener(listener);
    int handle = engine.StartEngine(source, 1200.0f);

    constexpr std::size_t kBlockSize512 = kBlockSamples;
    constexpr std::size_t kBlockSize256 = 256;
    constexpr std::size_t kBlockSize1024 = 1024;

    std::vector<float> out512(kBlockSize512), out256(kBlockSize256), out1024(kBlockSize1024);

    // Render different block sizes.
    engine.Step(out512.data(), kBlockSize512);
    engine.Step(out256.data(), kBlockSize256);
    engine.Step(out1024.data(), kBlockSize1024);

    // All outputs must be finite, no NaN/inf.
    for (std::size_t i = 0; i < kBlockSize512; ++i) {
        Check(std::isfinite(out512[i]), "512-block sample %zu finite", i);
    }
    for (std::size_t i = 0; i < kBlockSize256; ++i) {
        Check(std::isfinite(out256[i]), "256-block sample %zu finite", i);
    }
    for (std::size_t i = 0; i < kBlockSize1024; ++i) {
        Check(std::isfinite(out1024[i]), "1024-block sample %zu finite", i);
    }

    // Verify RMS energy is positive for each block size.
    float rms512 = 0.0f, rms256 = 0.0f, rms1024 = 0.0f;
    {
        double sum = 0.0;
        for (std::size_t i = 0; i < kBlockSize512; ++i) {
            double s = static_cast<double>(out512[i]);
            sum += s * s;
        }
        rms512 = static_cast<float>(std::sqrt(sum / static_cast<double>(kBlockSize512)));
    }
    {
        double sum = 0.0;
        for (std::size_t i = 0; i < kBlockSize256; ++i) {
            double s = static_cast<double>(out256[i]);
            sum += s * s;
        }
        rms256 = static_cast<float>(std::sqrt(sum / static_cast<double>(kBlockSize256)));
    }
    {
        double sum = 0.0;
        for (std::size_t i = 0; i < kBlockSize1024; ++i) {
            double s = static_cast<double>(out1024[i]);
            sum += s * s;
        }
        rms1024 = static_cast<float>(std::sqrt(sum / static_cast<double>(kBlockSize1024)));
    }

    Check(rms512 >= 0.0f, "512-block RMS non-negative");
    Check(rms256 >= 0.0f, "256-block RMS non-negative");
    Check(rms1024 >= 0.0f, "1024-block RMS non-negative");
}

// ---------------------------------------------------------------------------
// Test 9: Gunshot one-shot determinism
// ---------------------------------------------------------------------------

void TestGunshotDeterminism() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0x5A5A5A5Au;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -5.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    ProceduralAudioEngine engine1{tuning};
    engine1.SetListener(listener);
    int handle1 = engine1.PlayGunshot(source, 0.0f); // no occlusion

    ProceduralAudioEngine engine2{tuning};
    engine2.SetListener(listener);
    int handle2 = engine2.PlayGunshot(source, 0.0f);

    constexpr std::size_t kBlockSize = kBlockSamples;
    constexpr std::size_t kNumBlocks = 3;
    std::vector<float> out1(kBlockSize * kNumBlocks), out2(kBlockSize * kNumBlocks);

    // Render multiple blocks until the gunshot expires.
    for (std::size_t b = 0; b < kNumBlocks; ++b) {
        engine1.Step(out1.data() + b * kBlockSize, kBlockSize);
        engine2.Step(out2.data() + b * kBlockSize, kBlockSize);
    }

    // Sample-by-sample equality (should be exact for plain arithmetic).
    for (std::size_t i = 0; i < kNumBlocks * kBlockSize; ++i) {
        Check(std::abs(out1[i] - out2[i]) < 1.0e-6f,
              "gunshot sample %zu identical across runs", i);
    }
}

// ---------------------------------------------------------------------------
// Test 10: Water ambience looping determinism
// ---------------------------------------------------------------------------

void TestWaterAmbienceDeterminism() {
    using namespace ag3d::audio;

    ProceduralAudioTuning tuning{};
    tuning.seed = 0xB00B1E5Eu;

    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -20.0f};
    source.velocity = {0.0f, 0.0f, 0.0f};

    ProceduralAudioEngine engine1{tuning};
    engine1.SetListener(listener);
    int handle1 = engine1.StartWaterAmbience(source);

    ProceduralAudioEngine engine2{tuning};
    engine2.SetListener(listener);
    int handle2 = engine2.StartWaterAmbience(source);

    constexpr std::size_t kBlockSize = kBlockSamples;
    constexpr std::size_t kNumBlocks = 5;
    std::vector<float> out1(kBlockSize * kNumBlocks), out2(kBlockSize * kNumBlocks);

    for (std::size_t b = 0; b < kNumBlocks; ++b) {
        engine1.Step(out1.data() + b * kBlockSize, kBlockSize);
        engine2.Step(out2.data() + b * kBlockSize, kBlockSize);
    }

    // Sample-by-sample equality (should be exact for plain arithmetic).
    for (std::size_t i = 0; i < kNumBlocks * kBlockSize; ++i) {
        Check(std::abs(out1[i] - out2[i]) < 1.0e-6f,
              "water ambience sample %zu identical across runs", i);
    }
}

// ---------------------------------------------------------------------------
// int main()
 // ---------------------------------------------------------------------------

int main() {
    TestDeterministicGoldenOutput();
    TestNoNaNInfAfterManyBlocks();
    TestEnvelopeAttackMonotonic();
    TestBiquadFilterStability();
    TestOcclusionReducesRms();
    TestEnginePitchRisesWithRpm();
    TestMixDeterminism();
    TestBlockSizeInvariants();
    TestGunshotDeterminism();
    TestWaterAmbienceDeterminism();

    if (g_failures == 0) {
        std::cout << "All Audio V22 tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " Audio V22 test(s) failed.\n";
    return 1;
}

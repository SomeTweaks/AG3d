#pragma once

// ===========================================================================
// AudioV22.h - deterministic, renderer-free procedural audio core.
//
// This is the Phase 2 "AudioAcoustics" foundation described in
// ENGINE_DOCS.md: wall occlusion muffling, reverb zones (feedback comb +
// allpass), procedural engine RPM pitch, and distant gunshot echo tails.
//
// Hard constraints (see docs/AUDIO_v22.md):
//   * C++20, no platform headers, no miniaudio / D3D / OS calls.
//   * The only dependency is Core/Math/AGMath.h (Vector3, Saturate, Wrap,
//     Lerp, DeterministicRng, ...). No rand(), no time(), no static mutable
//     state, so two instances driven identically are bit-identical.
//   * Fixed sample rate (44100) and fixed block size (512 samples). Every
//     DSP object advances exactly one sample per call, in a caller
//     controlled order.
//   * Everything is plain public data (tuning structs) so an editor / ImGui
//     layer can bind directly.
//
// Nothing in here touches a device: the engine renders mono float blocks in
// [-1, 1] into a caller supplied buffer.
// ===========================================================================

#include "Core/Math/AGMath.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace ag3d::audio {

// ---------------------------------------------------------------------------
// Fixed audio constants. The sample rate is deliberately not configurable:
// every phase increment, filter coefficient and delay length is a compile
// time anchored function of it, which is what makes the whole graph
// bit-reproducible.
// ---------------------------------------------------------------------------

inline constexpr int kSampleRate = 44100;
inline constexpr int kBlockSamples = 512;
inline constexpr float kInvSampleRate = 1.0f / static_cast<float>(kSampleRate);
inline constexpr int kMaxVoices = 32;
inline constexpr float kSpeedOfSound = 343.0f;

enum class Waveform : std::uint8_t { Sine, Saw, Square, Triangle, Noise };
enum class BiquadKind : std::uint8_t { LowPass, HighPass, BandPass };
enum class EnvelopeStage : std::uint8_t { Idle, Attack, Decay, Sustain, Release };
enum class VoiceKind : std::uint8_t {
    Silent = 0,
    Engine,
    Gunshot,
    Footstep,
    Blip,
    WaterAmbience,
};

// ---------------------------------------------------------------------------
// Small helpers shared by every DSP object.
// ---------------------------------------------------------------------------

[[nodiscard]] inline float NoiseSampleFrom(DeterministicRng& rng) noexcept {
    return rng.NextFloat01() * 2.0f - 1.0f;
}

[[nodiscard]] inline float SafeFrequency(float hz) noexcept {
    if (!std::isfinite(hz)) {
        return 0.0f;
    }
    return std::clamp(hz, 0.0f, 20000.0f);
}

// Interpolates between two cutoffs geometrically, which is how a designer
// expects filter sweeps to behave (linear Hz sweeps sound wrong).
[[nodiscard]] inline float MixExponential(float from, float to, float t) noexcept {
    const float a = std::log(std::max(from, 1.0f));
    const float b = std::log(std::max(to, 1.0f));
    return std::exp(a + (b - a) * Saturate(t));
}

// Cubic-rational soft clipper (Pade approximation of tanh) followed by a hard
// clamp. Pure arithmetic, no libm dependency, and guaranteed finite output.
[[nodiscard]] inline float SoftClip(float sample) noexcept {
    if (!std::isfinite(sample)) {
        return 0.0f;
    }
    const float x = std::clamp(sample, -16.0f, 16.0f);
    const float xx = x * x;
    const float shaped = x * (27.0f + xx) / (27.0f + 9.0f * xx);
    return std::clamp(shaped, -1.0f, 1.0f);
}

// ---------------------------------------------------------------------------
// Oscillator
// ---------------------------------------------------------------------------

struct OscillatorTuning {
    Waveform waveform = Waveform::Sine;
    float frequency = 440.0f;
    float pulseWidth = 0.5f;    // square duty cycle, 0.05 .. 0.95
    float phaseOffset = 0.0f;  // 0..1, applied by Reset()
    // Playback rate of the noise stream, in draws per sample. A value of 1.0
    // makes the noise oscillator emit exactly the raw DeterministicRng
    // sequence; anything else pitch-shifts the noise (used for Doppler).
    float noiseRate = 1.0f;
    std::uint32_t noiseSeed = 0x51ED5EEDu;
};

// Phase deterministic oscillator. Periodic waveforms advance a [0,1) phase by
// frequency / sampleRate; the phase is normalised down with a bounded loop, so
// the output is a pure function of (seed, frequency, sample index).
class Oscillator {
public:
    Oscillator() noexcept;
    explicit Oscillator(const OscillatorTuning& tuning) noexcept;

    void Reset() noexcept;
    void SetTuning(const OscillatorTuning& tuning) noexcept;
    [[nodiscard]] const OscillatorTuning& Tuning() const noexcept { return m_tuning; }

    void SetWaveform(Waveform waveform) noexcept { m_tuning.waveform = waveform; }
    void SetFrequency(float hz) noexcept { m_tuning.frequency = SafeFrequency(hz); }
    void SetNoiseRate(float rate) noexcept {
        m_tuning.noiseRate = std::clamp(rate, 0.001f, 8.0f);
    }

    [[nodiscard]] float Frequency() const noexcept { return m_tuning.frequency; }
    [[nodiscard]] float Phase() const noexcept { return m_phase; }
    [[nodiscard]] std::uint32_t NoiseSeed() const noexcept { return m_tuning.noiseSeed; }

    // Renders one sample and advances the oscillator state by 1/kSampleRate.
    [[nodiscard]] float NextSample() noexcept;

private:
    [[nodiscard]] float NextNoiseSample() noexcept;
    void AdvancePhase() noexcept;

    OscillatorTuning m_tuning{};
    float m_phase = 0.0f;
    float m_noiseCursor = 0.0f;
    float m_noisePrevious = 0.0f;
    float m_noiseCurrent = 0.0f;
    DeterministicRng m_rng{};
};

// ---------------------------------------------------------------------------
// ADSR envelope
// ---------------------------------------------------------------------------

struct AdsrTuning {
    float attackSeconds = 0.05f;
    float decaySeconds = 0.12f;
    float sustainLevel = 0.75f;
    float releaseSeconds = 0.25f;
};

// Linear-segment ADSR with an explicit Idle stage so looping voices can be
// parked deterministically. Level is clamped to [0,1].
class AdsrEnvelope {
public:
    void Reset() noexcept;
    void SetTuning(const AdsrTuning& tuning) noexcept;
    [[nodiscard]] const AdsrTuning& Tuning() const noexcept { return m_tuning; }

    void NoteOn() noexcept;
    void NoteOff() noexcept;

    [[nodiscard]] float NextSample() noexcept;
    [[nodiscard]] float Level() const noexcept { return m_level; }
    [[nodiscard]] EnvelopeStage Stage() const noexcept { return m_stage; }
    [[nodiscard]] bool IsActive() const noexcept { return m_stage != EnvelopeStage::Idle; }

private:
    AdsrTuning m_tuning{};
    EnvelopeStage m_stage = EnvelopeStage::Idle;
    float m_level = 0.0f;
    float m_stageSeconds = 0.0f;
    float m_releaseStart = 0.0f;
};

// ---------------------------------------------------------------------------
// Biquad filter (RBJ cookbook, transposed direct form II)
// ---------------------------------------------------------------------------

struct BiquadTuning {
    BiquadKind kind = BiquadKind::LowPass;
    float frequency = 1000.0f;
    float q = 0.707f;
};

class BiquadFilter {
public:
    void Reset() noexcept;
    void SetTuning(const BiquadTuning& tuning) noexcept;
    [[nodiscard]] const BiquadTuning& Tuning() const noexcept { return m_tuning; }

    void SetKind(BiquadKind kind) noexcept;
    void SetFrequency(float hz) noexcept;
    void SetQ(float q) noexcept;

    [[nodiscard]] float Frequency() const noexcept { return m_tuning.frequency; }
    [[nodiscard]] bool IsBypassed() const noexcept { return m_bypass; }

    // Filters one sample. Non-finite input or internal blow-ups are folded to
    // zero and reset the state, so the filter can never propagate NaN/inf.
    [[nodiscard]] float Process(float input) noexcept;

private:
    void Recompute() noexcept;

    BiquadTuning m_tuning{};
    float m_b0 = 1.0f;
    float m_b1 = 0.0f;
    float m_b2 = 0.0f;
    float m_a1 = 0.0f;
    float m_a2 = 0.0f;
    float m_z1 = 0.0f;
    float m_z2 = 0.0f;
    float m_appliedFrequency = -1.0f;
    bool m_dirty = true;
    bool m_bypass = true;
};

// ---------------------------------------------------------------------------
// Delay line (used for gunshot echo tails and reverb pre-delay)
// ---------------------------------------------------------------------------

class DelayLine {
public:
    static constexpr int kMaxSamples = 4096; // ~92.9 ms

    void Reset() noexcept;
    void SetDelaySamples(int samples) noexcept;
    [[nodiscard]] int DelaySamples() const noexcept { return m_delaySamples; }
    [[nodiscard]] int CapacitySamples() const noexcept { return kMaxSamples; }

    // Writes input + delayed*feedback into the line and returns the delayed
    // value read *before* the write.
    [[nodiscard]] float Process(float input, float feedback) noexcept;

private:
    std::array<float, kMaxSamples> m_buffer{};
    int m_writeIndex = 0;
    int m_delaySamples = 1024;
};

// ---------------------------------------------------------------------------
// Schroeder reverb: 4 feedback combs (damped) -> 3 series allpass, with a
// pre-delay line in front. Memory is fixed, allocation free, deterministic.
// ---------------------------------------------------------------------------

struct ReverbTuning {
    float roomSize = 0.72f;          // 0..1, drives comb feedback and spread
    float damping = 0.4f;            // 0..1, high frequency decay in combs
    float predelaySeconds = 0.02f;
    float wetLevel = 0.3f;
};

class SchroederReverb {
public:
    void Reset() noexcept;
    void SetTuning(const ReverbTuning& tuning) noexcept;
    [[nodiscard]] const ReverbTuning& Tuning() const noexcept { return m_tuning; }
    [[nodiscard]] float WetLevel() const noexcept { return m_tuning.wetLevel; }

    // Returns the wet (reverb only) contribution for one input sample.
    [[nodiscard]] float Process(float input) noexcept;

private:
    static constexpr int kCombCount = 4;
    static constexpr int kAllpassCount = 3;
    static constexpr int kMaxCombSamples = 1700;
    static constexpr int kMaxAllpassSamples = 900;

    struct CombFilter {
        std::array<float, kMaxCombSamples> buffer{};
        int writeIndex = 0;
        int delaySamples = 1024;
        float feedback = 0.8f;
        float damp2 = 0.2f;
        float damp1 = 0.8f;
        float store = 0.0f;
        [[nodiscard]] float Process(float input) noexcept;
    };

    struct AllpassFilter {
        std::array<float, kMaxAllpassSamples> buffer{};
        int writeIndex = 0;
        int delaySamples = 512;
        static constexpr float kFeedback = 0.5f;
        [[nodiscard]] float Process(float input) noexcept;
    };

    void Reconfigure() noexcept;

    ReverbTuning m_tuning{};
    std::array<CombFilter, kCombCount> m_combs{};
    std::array<AllpassFilter, kAllpassCount> m_allpasses{};
    DelayLine m_predelay{};
    float m_appliedRoomSize = -1.0f;
};

// ---------------------------------------------------------------------------
// Occlusion (muffling) filter
// ---------------------------------------------------------------------------

// Occlusion is caller supplied: gameplay/editor code owns the raycasts and
// feeds a 0..1 "how much geometry is between the listener and this source"
// factor. The core only owns the acoustic consequence.
struct OcclusionTuning {
    float openCutoffHz = 18000.0f;   // cutoff at occlusion 0
    float occludedCutoffHz = 620.0f; // cutoff at occlusion 1
    float minGain = 0.2f;            // gain multiplier at occlusion 1
    float q = 0.9f;
};

class OcclusionFilter {
public:
    void Reset() noexcept;
    void SetTuning(const OcclusionTuning& tuning) noexcept;
    [[nodiscard]] const OcclusionTuning& Tuning() const noexcept { return m_tuning; }

    void SetOcclusion(float occlusion) noexcept;

    [[nodiscard]] float Gain() const noexcept { return m_gain; }
    [[nodiscard]] float Occlusion() const noexcept { return m_occlusion; }

    // Applies the muffling lowpass and the through-wall gain.
    [[nodiscard]] float Process(float input) noexcept {
        return m_filter.Process(input) * m_gain;
    }

private:
    OcclusionTuning m_tuning{};
    BiquadFilter m_filter{};
    float m_gain = 1.0f;
    float m_occlusion = -1.0f;
};

// ---------------------------------------------------------------------------
// Harmonic stack - the "harmonics" part of the engine RPM mapping.
// ---------------------------------------------------------------------------

class HarmonicStack {
public:
    static constexpr int kMaxHarmonics = 6;

    void Reset() noexcept;
    void SetFrequency(float hz) noexcept;
    void SetHarmonicCount(int count) noexcept;
    void SetHarmonicAmplitudes(float tilt) noexcept;
    [[nodiscard]] int HarmonicCount() const noexcept { return m_count; }
    [[nodiscard]] float Frequency() const noexcept { return m_frequency; }

    [[nodiscard]] float NextSample() noexcept;

private:
    std::array<float, kMaxHarmonics> m_amplitudes{};
    std::array<float, kMaxHarmonics> m_phases{};
    float m_frequency = 440.0f;
    float m_appliedTilt = -1.0f;
    int m_count = kMaxHarmonics;
};

// ---------------------------------------------------------------------------
// Spatialisation
// ---------------------------------------------------------------------------

struct AudioListener {
    Vector3 position{0.0f, 0.0f, 0.0f};
    Vector3 velocity{0.0f, 0.0f, 0.0f};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    Vector3 up{0.0f, 1.0f, 0.0f};
};

struct AudioSourceDesc {
    Vector3 position{0.0f, 0.0f, 0.0f};
    Vector3 velocity{0.0f, 0.0f, 0.0f};
};

struct SpatialTuning {
    float speedOfSound = kSpeedOfSound;
    float referenceDistance = 1.5f; // metres; no attenuation below this
    float rolloff = 1.0f;           // inverse distance exponent
    float maxDistance = 150.0f;     // metres; attenuation floor reached past this
    float minGain = 0.0f;           // attenuation floor (0 = silent far away)
    float maxDopplerScale = 2.5f;   // symmetric clamp on the pitch ratio
};

// Inverse distance curve with a smooth fade to minGain past maxDistance.
[[nodiscard]] inline float DistanceGain(const SpatialTuning& tuning, float distance) noexcept {
    const float d = std::max(distance, 0.0f);
    float gain = 1.0f;
    if (d > tuning.referenceDistance) {
        const float rolloff = std::max(std::abs(tuning.rolloff), 1.0e-4f);
        gain = tuning.referenceDistance /
               (tuning.referenceDistance + rolloff * (d - tuning.referenceDistance));
    }
    const float maxDistance = std::max(tuning.maxDistance, tuning.referenceDistance + 1.0e-3f);
    if (d > maxDistance) {
        const float fadeLength = std::max(maxDistance * 0.25f, 1.0f);
        const float floor = Saturate(tuning.minGain);
        gain = floor + (gain - floor) * Saturate(1.0f - (d - maxDistance) / fadeLength);
    }
    return Saturate(gain);
}

// Classic two-sided Doppler: observer closing speed raises the pitch, source
// closing speed raises it too, and both are clamped so the result is finite.
[[nodiscard]] inline float DopplerPitchScale(const SpatialTuning& tuning,
                                            const AudioListener& listener,
                                            const AudioSourceDesc& source) noexcept {
    const float c = std::max(std::abs(tuning.speedOfSound), 1.0f);
    const Vector3 toSource = source.position - listener.position;
    const Vector3 direction = Normalize(toSource, {0.0f, 0.0f, 1.0f});
    const float observerClosing = Dot(listener.velocity, direction);
    const float sourceClosing = Dot(source.velocity, direction);
    float denominator = c - sourceClosing;
    if (std::abs(denominator) < 16.0f) {
        denominator = (denominator < 0.0f) ? -16.0f : 16.0f;
    }
    float scale = (c + observerClosing) / denominator;
    const float limit = std::clamp(std::abs(tuning.maxDopplerScale), 0.05f, 8.0f);
    scale = std::clamp(scale, 1.0f / limit, limit);
    return std::isfinite(scale) ? scale : 1.0f;
}

// ---------------------------------------------------------------------------
// Engine RPM mapping
// ---------------------------------------------------------------------------

struct EngineTuning {
    float idleRpm = 800.0f;
    float redlineRpm = 7000.0f;
    float cylinders = 4.0f;          // 4-stroke firing = rpm/60 * cylinders/2
    int harmonicCount = 4;           // audible harmonics of the firing tone
    float harmonicTilt = 1.35f;      // amplitude of harmonic k ~ 1/k^tilt
    float idleCutoffHz = 620.0f;     // engine body lowpass at idle
    float redlineCutoffHz = 5200.0f; // engine body lowpass at redline
    float loadNoise = 0.35f;         // intake/turbo noise at full load
    float idleNoiseCutoffHz = 1400.0f;
    float redlineNoiseCutoffHz = 9000.0f;
    float level = 0.7f;
    float reverbSend = 0.04f;
    AdsrTuning envelope{};           // spool-up when the engine voice starts
    std::uint32_t seed = 0xE0E0E0u;
};

// 4-stroke firing frequency: revolutions per second, times half the cylinder
// count (one power stroke per two revolutions per cylinder).
[[nodiscard]] inline float EngineFiringFrequency(float rpm, float cylinders) noexcept {
    const float cyl = std::max(cylinders, 1.0f);
    const float safe = std::max(rpm, 0.0f);
    return (safe / 60.0f) * (cyl * 0.5f);
}

[[nodiscard]] inline float EngineRpmFromThrottle(const EngineTuning& tuning, float throttle) noexcept {
    const float t = Saturate(throttle);
    const float idle = std::max(tuning.idleRpm, 0.0f);
    const float redline = std::max(tuning.redlineRpm, idle);
    const float shaped = t * t * (3.0f - 2.0f * t); // smoothstep on the pedal
    return idle + (redline - idle) * shaped;
}

[[nodiscard]] inline float EngineRpmNormalised(const EngineTuning& tuning, float rpm) noexcept {
    const float idle = std::max(tuning.idleRpm, 0.0f);
    const float redline = std::max(tuning.redlineRpm, idle + 1.0e-3f);
    return Saturate((rpm - idle) / (redline - idle));
}

// ---------------------------------------------------------------------------
// Gunshot (one shot): noise crack + low thump + echo tail
// ---------------------------------------------------------------------------

struct GunshotTuning {
    float durationSeconds = 0.85f;      // lifetime of the direct sound
    float tailSeconds = 0.4f;           // extra time the echo tail rings
    float crackLevel = 1.0f;
    float crackDecaySeconds = 0.035f;
    float crackHighpassHz = 900.0f;     // shaping of the muzzle crack
    float thumpLevel = 0.8f;
    float thumpFrequency = 92.0f;
    float thumpDecaySeconds = 0.12f;
    float echoDelaySeconds = 0.085f;    // ~29 m round trip
    float echoFeedback = 0.42f;
    float echoLevel = 0.55f;
    float tailHighpassHz = 3200.0f;     // crack HP, open at the muzzle
    float tailLowpassHz = 2400.0f;      // muffling sweep over the tail
    float tailLowpassEndHz = 420.0f;
    float reverbSend = 0.08f;
    std::uint32_t seed = 0x9A17BEEu;
};

// ---------------------------------------------------------------------------
// Footstep (one shot)
// ---------------------------------------------------------------------------

struct FootstepTuning {
    float durationSeconds = 0.16f;
    float scratchLevel = 0.85f;
    float scratchDecaySeconds = 0.05f;
    float softScratchCutoffHz = 700.0f;  // surfaceSoftness = 1
    float hardScratchCutoffHz = 6500.0f; // surfaceSoftness = 0
    float thumpLevel = 0.55f;
    float thumpFrequency = 118.0f;
    float thumpDecaySeconds = 0.045f;
    float reverbSend = 0.05f;
    std::uint32_t seed = 0xF0075EEDu;
};

// ---------------------------------------------------------------------------
// Water ambience bed (looping)
// ---------------------------------------------------------------------------

struct WaterAmbienceTuning {
    float lowpassHz = 380.0f;      // deep water bed
    float swirlLowpassHz = 1400.0f;// lapping detail band
    float swirlLfoHz = 0.11f;      // slow wash motion
    float swirlLfoDepthHz = 900.0f;
    float lowLevel = 0.6f;
    float swirlLevel = 0.45f;
    float level = 0.5f;
    float reverbSend = 0.0f;
    AdsrTuning envelope{};         // fade in/out when the bed is started/stopped
    std::uint32_t lowSeed = 0x4A2DBEEu;
    std::uint32_t swirlSeed = 0x77A1F00Du;
};

// ---------------------------------------------------------------------------
// Master tuning + stats
// ---------------------------------------------------------------------------

struct ProceduralAudioTuning {
    float masterGain = 0.9f;
    float occlusionSmoothingSeconds = 0.02f;
    std::uint32_t seed = 0x2233A11u;

    SpatialTuning spatial{};
    ReverbTuning reverb{};
    OcclusionTuning occlusion{};
    EngineTuning engine{};
    GunshotTuning gunshot{};
    FootstepTuning footstep{};
    WaterAmbienceTuning water{};
};

struct AudioEngineStats {
    std::size_t activeVoices = 0;
    std::size_t loopingVoices = 0;
    std::size_t oneShotVoices = 0;
    float lastPeak = 0.0f;
    float lastRms = 0.0f;
    float lastWet = 0.0f;
    std::uint64_t framesRendered = 0;
};

// Per-voice read back for editor meters / debug overlays.
struct AudioVoiceInfo {
    VoiceKind kind = VoiceKind::Silent;
    bool active = false;
    bool loops = false;
    float remainingSeconds = 0.0f;
    float level = 1.0f;
    float occlusion = 0.0f;
    float distance = 0.0f;
    float distanceGain = 1.0f;
    float dopplerScale = 1.0f;
    float rpm = 0.0f;
    float frequency = 0.0f;
    Vector3 position{};
};

// ---------------------------------------------------------------------------
// ProceduralAudioEngine - the voice pool + fixed graph.
// ---------------------------------------------------------------------------

class ProceduralAudioEngine {
public:
    explicit ProceduralAudioEngine(const ProceduralAudioTuning& tuning = {});
    ~ProceduralAudioEngine();

    ProceduralAudioEngine(const ProceduralAudioEngine&) = delete;
    ProceduralAudioEngine& operator=(const ProceduralAudioEngine&) = delete;
    ProceduralAudioEngine(ProceduralAudioEngine&&) noexcept;
    ProceduralAudioEngine& operator=(ProceduralAudioEngine&&) noexcept;

    // Clears voices, the reverb tail and the RNG counters. Listener pose and
    // tuning are preserved.
    void Reset() noexcept;

    [[nodiscard]] const ProceduralAudioTuning& Tuning() const noexcept;
    [[nodiscard]] ProceduralAudioTuning& Tuning() noexcept;

    void SetListener(const AudioListener& listener) noexcept;
    [[nodiscard]] const AudioListener& Listener() const noexcept;

    // One-shot voices. Return a voice handle (>= 0) or -1 when the pool is
    // full. occlusion is the caller supplied 0..1 wall factor.
    [[nodiscard]] int PlayGunshot(const AudioSourceDesc& source, float occlusion = 0.0f) noexcept;
    [[nodiscard]] int PlayFootstep(const AudioSourceDesc& source,
                                   float surfaceSoftness = 0.5f,
                                   float occlusion = 0.0f) noexcept;
    [[nodiscard]] int PlayBlip(const AudioSourceDesc& source,
                              float frequency = 440.0f,
                              float durationSeconds = 0.2f,
                              Waveform waveform = Waveform::Sine,
                              float occlusion = 0.0f) noexcept;

    // Looping voices.
    [[nodiscard]] int StartEngine(const AudioSourceDesc& source, float rpm) noexcept;
    [[nodiscard]] int StartWaterAmbience(const AudioSourceDesc& source) noexcept;

    void StopVoice(int handle) noexcept;
    [[nodiscard]] bool IsVoiceActive(int handle) const noexcept;
    [[nodiscard]] int ActiveVoiceCount() const noexcept;
    [[nodiscard]] int VoiceCount() const noexcept { return kMaxVoices; }

    void SetVoicePosition(int handle, const Vector3& position) noexcept;
    void SetVoiceVelocity(int handle, const Vector3& velocity) noexcept;
    void SetVoiceEngineRpm(int handle, float rpm) noexcept;
    void SetVoiceEngineLoad(int handle, float load) noexcept;
    void SetVoiceOcclusion(int handle, float occlusion) noexcept;
    void SetVoiceLevel(int handle, float level) noexcept;
    void SetVoiceReverbSend(int handle, float send) noexcept;

    // Renders a mono block into output[0 .. sampleCount). The engine time base
    // is always 1/kSampleRate per sample, so any sampleCount is usable, but
    // the engine's contract (and the default) is kBlockSamples (512).
    void Step(float* output, std::size_t sampleCount = static_cast<std::size_t>(kBlockSamples)) noexcept;

    [[nodiscard]] const AudioEngineStats& Stats() const noexcept;
    [[nodiscard]] AudioVoiceInfo VoiceInfo(int handle) const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace ag3d::audio
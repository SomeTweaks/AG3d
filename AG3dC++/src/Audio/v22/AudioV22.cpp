#include "AudioV22.h"

// ---------------------------------------------------------------------------
// AudioV22.cpp - implementation of the deterministic procedural audio core.
//
// Every function here is a pure function of {tuning, seed, state advanced by
// whole samples}. There are no globals, no threads, no time sources and no
// platform calls, so the render of a block depends only on the sequence of
// calls that produced it.
// ---------------------------------------------------------------------------

namespace ag3d::audio {

// ===========================================================================
// Oscillator
// ===========================================================================

Oscillator::Oscillator() noexcept = default;

Oscillator::Oscillator(const OscillatorTuning& tuning) noexcept {
    SetTuning(tuning);
}

void Oscillator::Reset() noexcept {
    m_phase = Wrap(m_tuning.phaseOffset, 1.0f);
    m_rng.SetState(m_tuning.noiseSeed);
    m_noiseCursor = 0.0f;
    m_noiseCurrent = NoiseSampleFrom(m_rng);
    m_noisePrevious = m_noiseCurrent;
}

void Oscillator::SetTuning(const OscillatorTuning& tuning) noexcept {
    m_tuning = tuning;
    m_tuning.frequency = SafeFrequency(m_tuning.frequency);
    m_tuning.pulseWidth = std::clamp(m_tuning.pulseWidth, 0.05f, 0.95f);
    m_tuning.noiseRate = std::clamp(m_tuning.noiseRate, 0.001f, 8.0f);
    Reset();
}

void Oscillator::AdvancePhase() noexcept {
    m_phase += m_tuning.frequency * kInvSampleRate;
    while (m_phase >= 1.0f) {
        m_phase -= 1.0f;
    }
    while (m_phase < 0.0f) {
        m_phase += 1.0f;
    }
}

float Oscillator::NextNoiseSample() noexcept {
    m_noiseCursor += m_tuning.noiseRate;
    if (m_noiseCursor >= 1.0f) {
        m_noisePrevious = m_noiseCurrent;
        m_noiseCurrent = NoiseSampleFrom(m_rng);
        m_noiseCursor -= 1.0f;
    }
    const float t = Saturate(m_noiseCursor);
    return m_noisePrevious + (m_noiseCurrent - m_noisePrevious) * t;
}

float Oscillator::NextSample() noexcept {
    switch (m_tuning.waveform) {
        case Waveform::Noise:
            return NextNoiseSample();
        case Waveform::Sine: {
            const float value = std::sin(kTwoPi * m_phase);
            AdvancePhase();
            return value;
        }
        case Waveform::Saw: {
            const float value = 2.0f * m_phase - 1.0f;
            AdvancePhase();
            return value;
        }
        case Waveform::Square: {
            const float value = (m_phase < m_tuning.pulseWidth) ? 1.0f : -1.0f;
            AdvancePhase();
            return value;
        }
        case Waveform::Triangle: {
            const float value = (m_phase < 0.5f) ? (4.0f * m_phase - 1.0f) : (3.0f - 4.0f * m_phase);
            AdvancePhase();
            return value;
        }
        default:
            break;
    }
    return 0.0f;
}

// ===========================================================================
// ADSR envelope
// ===========================================================================

void AdsrEnvelope::Reset() noexcept {
    m_stage = EnvelopeStage::Idle;
    m_level = 0.0f;
    m_stageSeconds = 0.0f;
    m_releaseStart = 0.0f;
}

void AdsrEnvelope::SetTuning(const AdsrTuning& tuning) noexcept {
    m_tuning = tuning;
    m_tuning.attackSeconds = std::max(m_tuning.attackSeconds, 0.0f);
    m_tuning.decaySeconds = std::max(m_tuning.decaySeconds, 0.0f);
    m_tuning.releaseSeconds = std::max(m_tuning.releaseSeconds, 0.0f);
    m_tuning.sustainLevel = Saturate(m_tuning.sustainLevel);
}

void AdsrEnvelope::NoteOn() noexcept {
    m_stage = EnvelopeStage::Attack;
    m_stageSeconds = 0.0f;
}

void AdsrEnvelope::NoteOff() noexcept {
    if (m_stage == EnvelopeStage::Idle) {
        return;
    }
    m_stage = EnvelopeStage::Release;
    m_stageSeconds = 0.0f;
    m_releaseStart = m_level;
}

float AdsrEnvelope::NextSample() noexcept {
    const float dt = kInvSampleRate;
    switch (m_stage) {
        case EnvelopeStage::Idle:
            return 0.0f;
        case EnvelopeStage::Attack: {
            m_stageSeconds += dt;
            if (m_tuning.attackSeconds <= 0.0f) {
                m_level = 1.0f;
                m_stage = EnvelopeStage::Decay;
                m_stageSeconds = 0.0f;
                return m_level;
            }
            m_level = Saturate(m_stageSeconds / m_tuning.attackSeconds);
            if (m_level >= 1.0f) {
                m_stage = EnvelopeStage::Decay;
                m_stageSeconds = 0.0f;
            }
            return m_level;
        }
        case EnvelopeStage::Decay: {
            m_stageSeconds += dt;
            const float decay = m_tuning.decaySeconds;
            const float sustain = m_tuning.sustainLevel;
            if (decay <= 0.0f) {
                m_level = sustain;
                m_stage = EnvelopeStage::Sustain;
                m_stageSeconds = 0.0f;
                return m_level;
            }
            m_level = 1.0f + (sustain - 1.0f) * Saturate(m_stageSeconds / decay);
            if (m_stageSeconds >= decay) {
                m_level = sustain;
                m_stage = EnvelopeStage::Sustain;
                m_stageSeconds = 0.0f;
            }
            return m_level;
        }
        case EnvelopeStage::Sustain:
            m_level = m_tuning.sustainLevel;
            return m_level;
        case EnvelopeStage::Release: {
            m_stageSeconds += dt;
            const float release = m_tuning.releaseSeconds;
            if (release <= 0.0f) {
                m_level = 0.0f;
                m_stage = EnvelopeStage::Idle;
                return m_level;
            }
            m_level = m_releaseStart * Saturate(1.0f - m_stageSeconds / release);
            if (m_stageSeconds >= release) {
                m_level = 0.0f;
                m_stage = EnvelopeStage::Idle;
            }
            return m_level;
        }
        default:
            break;
    }
    return 0.0f;
}

// ===========================================================================
// Biquad
// ===========================================================================

void BiquadFilter::Reset() noexcept {
    m_z1 = 0.0f;
    m_z2 = 0.0f;
    if (m_bypass) {
        m_b0 = 1.0f;
        m_b1 = 0.0f;
        m_b2 = 0.0f;
        m_a1 = 0.0f;
        m_a2 = 0.0f;
    }
}

void BiquadFilter::SetTuning(const BiquadTuning& tuning) noexcept {
    m_tuning = tuning;
    m_tuning.kind = tuning.kind;
    m_tuning.frequency = std::clamp(tuning.frequency, 10.0f, 0.45f * static_cast<float>(kSampleRate));
    m_tuning.q = std::clamp(tuning.q, 0.05f, 24.0f);
    m_appliedFrequency = -1.0f;
    m_dirty = true;
    Recompute();
}

void BiquadFilter::SetKind(BiquadKind kind) noexcept {
    if (m_tuning.kind == kind) {
        return;
    }
    m_tuning.kind = kind;
    m_appliedFrequency = -1.0f;
    m_dirty = true;
    Recompute();
}

void BiquadFilter::SetFrequency(float hz) noexcept {
    const float clamped = std::clamp(hz, 10.0f, 0.45f * static_cast<float>(kSampleRate));
    const float previous = m_appliedFrequency;
    if (previous > 0.0f && std::abs(clamped - previous) <= 1.0e-3f * std::max(previous, 1.0f)) {
        // Relative change below 0.1%: keep the current coefficients. This keeps
        // slow occlusion sweeps cheap without changing the audible result.
        m_tuning.frequency = clamped;
        return;
    }
    m_tuning.frequency = clamped;
    m_dirty = true;
    Recompute();
}

void BiquadFilter::SetQ(float q) noexcept {
    const float clamped = std::clamp(q, 0.05f, 24.0f);
    if (m_appliedFrequency > 0.0f && std::abs(clamped - m_tuning.q) <= 1.0e-4f) {
        m_tuning.q = clamped;
        return;
    }
    m_tuning.q = clamped;
    m_dirty = true;
    Recompute();
}

void BiquadFilter::Recompute() noexcept {
    if (!m_dirty) {
        return;
    }
    m_dirty = false;
    const float fs = static_cast<float>(kSampleRate);
    const float f0 = std::clamp(m_tuning.frequency, 10.0f, 0.45f * fs);
    const float q = std::clamp(m_tuning.q, 0.05f, 24.0f);
    const float w0 = kTwoPi * f0 / fs;
    const float cosw0 = std::cos(w0);
    const float alpha = std::sin(w0) / (2.0f * q);

    float b0 = 0.0f;
    float b1 = 0.0f;
    float b2 = 0.0f;
    float a0 = 1.0f + alpha;
    float a1 = -2.0f * cosw0;
    float a2 = 1.0f - alpha;

    switch (m_tuning.kind) {
        case BiquadKind::LowPass:
            b0 = (1.0f - cosw0) * 0.5f;
            b1 = 1.0f - cosw0;
            b2 = (1.0f - cosw0) * 0.5f;
            break;
        case BiquadKind::HighPass:
            b0 = (1.0f + cosw0) * 0.5f;
            b1 = -(1.0f + cosw0);
            b2 = (1.0f + cosw0) * 0.5f;
            break;
        case BiquadKind::BandPass:
            b0 = alpha;
            b1 = 0.0f;
            b2 = -alpha;
            break;
        default:
            break;
    }

    if (!std::isfinite(b0) || !std::isfinite(b1) || !std::isfinite(b2) ||
        !std::isfinite(a0) || !std::isfinite(a1) || !std::isfinite(a2) ||
        std::abs(a0) < 1.0e-9f) {
        m_bypass = true;
        m_b0 = 1.0f;
        m_b1 = 0.0f;
        m_b2 = 0.0f;
        m_a1 = 0.0f;
        m_a2 = 0.0f;
        m_z1 = 0.0f;
        m_z2 = 0.0f;
        return;
    }

    m_bypass = false;
    m_b0 = b0 / a0;
    m_b1 = b1 / a0;
    m_b2 = b2 / a0;
    m_a1 = a1 / a0;
    m_a2 = a2 / a0;
    m_appliedFrequency = f0;
}

float BiquadFilter::Process(float input) noexcept {
    if (m_dirty) {
        Recompute();
    }
    if (m_bypass) {
        m_z1 = 0.0f;
        m_z2 = 0.0f;
        return std::isfinite(input) ? input : 0.0f;
    }
    const float x = std::isfinite(input) ? input : 0.0f;
    const float y = m_b0 * x + m_z1;
    m_z1 = m_b1 * x - m_a1 * y + m_z2;
    m_z2 = m_b2 * x - m_a2 * y;
    if (!std::isfinite(y)) {
        m_z1 = 0.0f;
        m_z2 = 0.0f;
        return 0.0f;
    }
    return std::clamp(y, -16.0f, 16.0f);
}

// ===========================================================================
// Delay line
// ===========================================================================

void DelayLine::Reset() noexcept {
    m_buffer.fill(0.0f);
    m_writeIndex = 0;
}

void DelayLine::SetDelaySamples(int samples) noexcept {
    m_delaySamples = std::clamp(samples, 0, kMaxSamples - 1);
}

float DelayLine::Process(float input, float feedback) noexcept {
    const float x = std::isfinite(input) ? input : 0.0f;
    const float fb = std::clamp(feedback, -0.98f, 0.98f);
    const int readIndex = (m_writeIndex - m_delaySamples + kMaxSamples) % kMaxSamples;
    const float delayed = m_buffer[static_cast<std::size_t>(readIndex)];
    float next = x + delayed * fb;
    if (!std::isfinite(next)) {
        next = 0.0f;
    }
    m_buffer[static_cast<std::size_t>(m_writeIndex)] = std::clamp(next, -8.0f, 8.0f);
    m_writeIndex = (m_writeIndex + 1) % kMaxSamples;
    return delayed;
}

// ===========================================================================
// Schroeder reverb
// ===========================================================================

float SchroederReverb::CombFilter::Process(float input) noexcept {
    const float x = std::isfinite(input) ? input : 0.0f;
    const int readIndex = (writeIndex - delaySamples + kMaxCombSamples) % kMaxCombSamples;
    const float read = buffer[static_cast<std::size_t>(readIndex)];
    // Damped feedback: the one-pole store acts as the classic Freeverb
    // "room damping" filter inside the comb loop.
    store = read * damp2 + store * damp1;
    float next = x + read * feedback;
    if (!std::isfinite(next)) {
        next = 0.0f;
    }
    buffer[static_cast<std::size_t>(writeIndex)] = std::clamp(next, -8.0f, 8.0f);
    writeIndex = (writeIndex + 1) % kMaxCombSamples;
    return std::isfinite(store) ? std::clamp(store, -8.0f, 8.0f) : 0.0f;
}

float SchroederReverb::AllpassFilter::Process(float input) noexcept {
    const float x = std::isfinite(input) ? input : 0.0f;
    const int readIndex = (writeIndex - delaySamples + kMaxAllpassSamples) % kMaxAllpassSamples;
    const float read = buffer[static_cast<std::size_t>(readIndex)];
    const float output = read - x;
    float next = x + read * kFeedback;
    if (!std::isfinite(next)) {
        next = 0.0f;
    }
    buffer[static_cast<std::size_t>(writeIndex)] = std::clamp(next, -8.0f, 8.0f);
    writeIndex = (writeIndex + 1) % kMaxAllpassSamples;
    return std::isfinite(output) ? output : 0.0f;
}

void SchroederReverb::Reconfigure() noexcept {
    const float roomSize = Saturate(m_tuning.roomSize);
    const float spread = 0.55f + 0.9f * roomSize; // 0.55 .. 1.45
    static const int kCombBase[kCombCount] = {1116, 1188, 1277, 1356};
    static const int kAllpassBase[kAllpassCount] = {556, 441, 341};
    for (int i = 0; i < kCombCount; ++i) {
        const int samples = static_cast<int>(static_cast<float>(kCombBase[i]) * spread);
        m_combs[static_cast<std::size_t>(i)].delaySamples = std::clamp(samples, 1, kMaxCombSamples - 1);
        m_combs[static_cast<std::size_t>(i)].feedback = std::clamp(0.7f + 0.25f * roomSize, 0.0f, 0.97f);
    }
    for (int i = 0; i < kAllpassCount; ++i) {
        const int samples = static_cast<int>(static_cast<float>(kAllpassBase[i]) * spread);
        m_allpasses[static_cast<std::size_t>(i)].delaySamples = std::clamp(samples, 1, kMaxAllpassSamples - 1);
    }
    const float damping = Saturate(m_tuning.damping);
    for (auto& comb : m_combs) {
        comb.damp2 = damping;
        comb.damp1 = 1.0f - damping;
    }
    const int predelay = static_cast<int>(std::max(m_tuning.predelaySeconds, 0.0f) *
                                          static_cast<float>(kSampleRate));
    m_predelay.SetDelaySamples(std::clamp(predelay, 0, DelayLine::kMaxSamples - 1));
    m_appliedRoomSize = roomSize;
}

void SchroederReverb::Reset() noexcept {
    for (auto& comb : m_combs) {
        comb.buffer.fill(0.0f);
        comb.writeIndex = 0;
        comb.store = 0.0f;
    }
    for (auto& allpass : m_allpasses) {
        allpass.buffer.fill(0.0f);
        allpass.writeIndex = 0;
    }
    m_predelay.Reset();
    Reconfigure();
    m_appliedRoomSize = m_tuning.roomSize;
}

void SchroederReverb::SetTuning(const ReverbTuning& tuning) noexcept {
    m_tuning = tuning;
    m_tuning.roomSize = Saturate(m_tuning.roomSize);
    m_tuning.damping = Saturate(m_tuning.damping);
    m_tuning.predelaySeconds = std::clamp(m_tuning.predelaySeconds, 0.0f, 0.09f);
    m_tuning.wetLevel = std::clamp(m_tuning.wetLevel, 0.0f, 2.0f);
    Reconfigure();
}

float SchroederReverb::Process(float input) noexcept {
    const float x = std::isfinite(input) ? std::clamp(input, -8.0f, 8.0f) : 0.0f;
    const float pre = m_predelay.Process(x, 0.0f);
    float output = 0.0f;
    for (auto& comb : m_combs) {
        output += comb.Process(pre);
    }
    for (auto& allpass : m_allpasses) {
        output = allpass.Process(output);
    }
    if (!std::isfinite(output)) {
        Reset();
        return 0.0f;
    }
    return std::clamp(output, -4.0f, 4.0f);
}

// ===========================================================================
// Occlusion filter
// ===========================================================================

void OcclusionFilter::Reset() noexcept {
    m_filter.Reset();
    m_gain = 1.0f;
    m_occlusion = -1.0f;
}

void OcclusionFilter::SetTuning(const OcclusionTuning& tuning) noexcept {
    m_tuning = tuning;
    m_tuning.openCutoffHz = std::clamp(m_tuning.openCutoffHz, 60.0f, 20000.0f);
    m_tuning.occludedCutoffHz = std::clamp(m_tuning.occludedCutoffHz, 40.0f, m_tuning.openCutoffHz);
    m_tuning.minGain = Saturate(m_tuning.minGain);
    m_tuning.q = std::clamp(m_tuning.q, 0.05f, 24.0f);
    m_filter.SetKind(BiquadKind::LowPass);
    m_filter.SetQ(m_tuning.q);
    m_occlusion = -1.0f;
}

void OcclusionFilter::SetOcclusion(float occlusion) noexcept {
    const float t = Saturate(occlusion);
    m_gain = Lerp(1.0f, m_tuning.minGain, t);
    m_occlusion = t;
    m_filter.SetFrequency(MixExponential(m_tuning.openCutoffHz, m_tuning.occludedCutoffHz, t));
    m_filter.SetQ(m_tuning.q);
}

// ===========================================================================
// Harmonic stack
// ===========================================================================

void HarmonicStack::Reset() noexcept {
    for (auto& phase : m_phases) {
        phase = 0.0f;
    }
    m_frequency = 440.0f;
}

void HarmonicStack::SetFrequency(float hz) noexcept {
    m_frequency = SafeFrequency(hz);
}

void HarmonicStack::SetHarmonicCount(int count) noexcept {
    const int clamped = std::clamp(count, 1, kMaxHarmonics);
    if (clamped != m_count) {
        m_count = clamped;
        m_appliedTilt = -1.0f;
    }
}

void HarmonicStack::SetHarmonicAmplitudes(float tilt) noexcept {
    const float clamped = std::clamp(tilt, 0.25f, 4.0f);
    if (m_appliedTilt > 0.0f && std::abs(clamped - m_appliedTilt) <= 1.0e-4f) {
        return;
    }
    m_appliedTilt = clamped;
    float sum = 0.0f;
    for (int k = 0; k < kMaxHarmonics; ++k) {
        const float amplitude = (k < m_count) ? std::pow(1.0f / static_cast<float>(k + 1), clamped) : 0.0f;
        m_amplitudes[static_cast<std::size_t>(k)] = amplitude;
        sum += amplitude;
    }
    if (sum <= 1.0e-6f) {
        m_amplitudes[0] = 1.0f;
        return;
    }
    const float normalise = 1.0f / sum;
    for (auto& amplitude : m_amplitudes) {
        amplitude *= normalise;
    }
}

float HarmonicStack::NextSample() noexcept {
    float sum = 0.0f;
    for (int k = 0; k < m_count; ++k) {
        const std::size_t index = static_cast<std::size_t>(k);
        const float amplitude = m_amplitudes[index];
        if (amplitude <= 0.0f) {
            continue;
        }
        sum += amplitude * std::sin(kTwoPi * m_phases[index]);
        m_phases[index] += m_frequency * static_cast<float>(k + 1) * kInvSampleRate;
        while (m_phases[index] >= 1.0f) {
            m_phases[index] -= 1.0f;
        }
    }
    return std::isfinite(sum) ? sum : 0.0f;
}

// ===========================================================================
// Voice pool
// ===========================================================================

namespace {

struct AudioVoice {
    VoiceKind kind = VoiceKind::Silent;
    bool active = false;
    bool loops = false;
    float remainingSeconds = 0.0f;
    float level = 1.0f;
    float reverbSend = 0.0f;
    float occlusion = 0.0f;
    float occlusionSmooth = 0.0f;
    float distance = 0.0f;
    float distanceGain = 1.0f;
    float dopplerScale = 1.0f;
    float rpm = 0.0f;
    float load = 0.0f;
    float baseFrequency = 440.0f;
    float footVariant = 0.0f;
    float burstEnv = 0.0f;
    float thumpEnv = 0.0f;
    float burstDecay = 0.0f;
    float thumpDecay = 0.0f;
    float lfoPhase = 0.0f;

    Vector3 position{};
    Vector3 velocity{};

    Oscillator osc{};      // thump / LFO carrying periodic voice
    Oscillator lowOsc{};   // water ambience deep bed
    Oscillator noise{};    // transients and ambience detail
    HarmonicStack harmonics{};
    BiquadFilter tone{};     // shaping lowpass (body / tail)
    BiquadFilter bandFilter{}; // crack highpass / intake band
    OcclusionFilter occlusionFilter{};
    AdsrEnvelope envelope{};
    DelayLine echo{};
};

} // namespace

// ===========================================================================
// ProceduralAudioEngine::Impl
// ===========================================================================

struct ProceduralAudioEngine::Impl {
    ProceduralAudioTuning tuning{};
    AudioListener listener{};
    std::vector<AudioVoice> voices;
    SchroederReverb reverb{};
    AudioEngineStats stats{};
    std::uint32_t triggerCounter = 0;
    std::uint32_t stepCounter = 0;

    Impl() : voices(static_cast<std::size_t>(kMaxVoices)) { Reset(); }

    void Reset() noexcept;
    void RenderSamples(float* output, int count) noexcept;

    [[nodiscard]] std::uint32_t NextSeed() noexcept {
        ++triggerCounter;
        return HashCombine(tuning.seed, triggerCounter);
    }

    [[nodiscard]] int Allocate(VoiceKind kind,
                               const AudioSourceDesc& source,
                               float occlusion,
                               float level,
                               float reverbSend,
                               bool loops) noexcept;

    [[nodiscard]] int PlayGunshot(const AudioSourceDesc& source, float occlusion) noexcept;
    [[nodiscard]] int PlayFootstep(const AudioSourceDesc& source,
                                  float surfaceSoftness,
                                  float occlusion) noexcept;
    [[nodiscard]] int PlayBlip(const AudioSourceDesc& source,
                               float frequency,
                               float durationSeconds,
                               Waveform waveform,
                               float occlusion) noexcept;
    [[nodiscard]] int StartEngine(const AudioSourceDesc& source, float rpm) noexcept;
    [[nodiscard]] int StartWaterAmbience(const AudioSourceDesc& source) noexcept;

    [[nodiscard]] float RenderVoice(AudioVoice& v, float doppler) noexcept;

private:
    [[nodiscard]] float RenderEngine(AudioVoice& v, float doppler) noexcept;
    [[nodiscard]] float RenderGunshot(AudioVoice& v, float doppler) noexcept;
    [[nodiscard]] float RenderFootstep(AudioVoice& v, float doppler) noexcept;
    [[nodiscard]] float RenderWaterAmbience(AudioVoice& v, float doppler) noexcept;
    [[nodiscard]] float RenderBlip(AudioVoice& v, float doppler) noexcept;
};

void ProceduralAudioEngine::Impl::Reset() noexcept {
    voices.assign(static_cast<std::size_t>(kMaxVoices), AudioVoice{});
    reverb.SetTuning(tuning.reverb);
    reverb.Reset();
    stats = AudioEngineStats{};
    triggerCounter = 0;
    stepCounter = 0;
}

int ProceduralAudioEngine::Impl::Allocate(VoiceKind kind,
                                         const AudioSourceDesc& source,
                                         float occlusion,
                                         float level,
                                         float reverbSend,
                                         bool loops) noexcept {
    for (int index = 0; index < kMaxVoices; ++index) {
        AudioVoice& slot = voices[static_cast<std::size_t>(index)];
        if (slot.active) {
            continue;
        }
        slot = AudioVoice{};
        slot.kind = kind;
        slot.loops = loops;
        slot.position = source.position;
        slot.velocity = source.velocity;
        slot.occlusion = Saturate(occlusion);
        slot.occlusionSmooth = slot.occlusion;
        slot.level = std::clamp(level, 0.0f, 4.0f);
        slot.reverbSend = std::clamp(reverbSend, 0.0f, 1.0f);
        slot.occlusionFilter.SetTuning(tuning.occlusion);
        slot.occlusionFilter.SetOcclusion(slot.occlusion);
        return index;
    }
    return -1;
}

int ProceduralAudioEngine::Impl::PlayGunshot(const AudioSourceDesc& source,
                                            float occlusion) noexcept {
    const GunshotTuning& t = tuning.gunshot;
    const int handle = Allocate(VoiceKind::Gunshot, source, occlusion, 1.0f, t.reverbSend, false);
    if (handle < 0) {
        return -1;
    }
    AudioVoice& v = voices[static_cast<std::size_t>(handle)];
    v.noise.SetTuning({.waveform = Waveform::Noise, .noiseSeed = NextSeed()});
    v.osc.SetTuning({.waveform = Waveform::Sine, .frequency = t.thumpFrequency, .noiseSeed = NextSeed()});
    v.tone.SetTuning({.kind = BiquadKind::LowPass, .frequency = t.tailLowpassHz, .q = 0.707f});
    v.bandFilter.SetTuning({.kind = BiquadKind::HighPass, .frequency = t.crackHighpassHz, .q = 0.9f});
    v.burstEnv = 1.0f;
    v.thumpEnv = 1.0f;
    v.burstDecay = std::exp(-kInvSampleRate / std::max(t.crackDecaySeconds, 1.0e-4f));
    v.thumpDecay = std::exp(-kInvSampleRate / std::max(t.thumpDecaySeconds, 1.0e-4f));
    v.echo.Reset();
    v.echo.SetDelaySamples(static_cast<int>(t.echoDelaySeconds * static_cast<float>(kSampleRate)));
    v.remainingSeconds = std::max(t.durationSeconds + t.tailSeconds, 0.0f);
    return handle;
}

int ProceduralAudioEngine::Impl::PlayFootstep(const AudioSourceDesc& source,
                                             float surfaceSoftness,
                                             float occlusion) noexcept {
    const FootstepTuning& t = tuning.footstep;
    const int handle =
        Allocate(VoiceKind::Footstep, source, occlusion, 1.0f, t.reverbSend, false);
    if (handle < 0) {
        return -1;
    }
    AudioVoice& v = voices[static_cast<std::size_t>(handle)];
    v.noise.SetTuning({.waveform = Waveform::Noise, .noiseSeed = NextSeed()});
    v.osc.SetTuning({.waveform = Waveform::Sine, .frequency = t.thumpFrequency, .noiseSeed = NextSeed()});
    // Soft surfaces (carpet, sand, water) kill the high scratch band.
    const float softness = Saturate(surfaceSoftness);
    const float cutoff = MixExponential(t.hardScratchCutoffHz, t.softScratchCutoffHz, softness);
    v.tone.SetTuning({.kind = BiquadKind::LowPass, .frequency = cutoff, .q = 0.707f});
    v.bandFilter.SetTuning({.kind = BiquadKind::LowPass, .frequency = cutoff, .q = 1.1f});
    v.burstEnv = 1.0f;
    v.thumpEnv = 1.0f;
    v.burstDecay = std::exp(-kInvSampleRate / std::max(t.scratchDecaySeconds, 1.0e-4f));
    v.thumpDecay = std::exp(-kInvSampleRate / std::max(t.thumpDecaySeconds, 1.0e-4f));
    // Deterministic heel/toe variation: alternating steps get a slightly
    // different thump pitch so footsteps do not read as a machine gun.
    v.footVariant = ((stepCounter++ % 2u) == 0u) ? 0.035f : -0.035f;
    v.remainingSeconds = std::max(t.durationSeconds, 0.0f);
    return handle;
}

int ProceduralAudioEngine::Impl::PlayBlip(const AudioSourceDesc& source,
                                         float frequency,
                                         float durationSeconds,
                                         Waveform waveform,
                                         float occlusion) noexcept {
    const int handle =
        Allocate(VoiceKind::Blip, source, occlusion, 1.0f, 0.0f, false);
    if (handle < 0) {
        return -1;
    }
    AudioVoice& v = voices[static_cast<std::size_t>(handle)];
    v.baseFrequency = SafeFrequency(frequency);
    v.osc.SetTuning({.waveform = waveform,
                     .frequency = v.baseFrequency,
                     .noiseSeed = NextSeed()});
    v.tone.SetTuning({.kind = BiquadKind::LowPass, .frequency = 18000.0f, .q = 0.707f});
    const float duration = std::clamp(durationSeconds, 0.01f, 8.0f);
    v.burstEnv = 1.0f;
    // Decay so that the blip is comfortably audible at the end of its life.
    v.burstDecay = std::exp(-kInvSampleRate / std::max(duration * 0.35f, 1.0e-4f));
    v.remainingSeconds = duration;
    return handle;
}

int ProceduralAudioEngine::Impl::StartEngine(const AudioSourceDesc& source,
                                            float rpm) noexcept {
    const EngineTuning& t = tuning.engine;
    const int handle = Allocate(VoiceKind::Engine, source, 0.0f, t.level, t.reverbSend, true);
    if (handle < 0) {
        return -1;
    }
    AudioVoice& v = voices[static_cast<std::size_t>(handle)];
    v.rpm = std::clamp(rpm, 0.0f, std::max(t.redlineRpm, 0.0f));
    v.load = EngineRpmNormalised(t, v.rpm);
    v.noise.SetTuning({.waveform = Waveform::Noise, .noiseSeed = NextSeed()});
    v.tone.SetTuning({.kind = BiquadKind::LowPass, .frequency = t.idleCutoffHz, .q = 0.9f});
    v.bandFilter.SetTuning({.kind = BiquadKind::LowPass,
                            .frequency = t.idleNoiseCutoffHz,
                            .q = 0.707f});
    v.envelope.SetTuning(t.envelope);
    v.envelope.NoteOn();
    v.harmonics.Reset();
    v.harmonics.SetHarmonicCount(t.harmonicCount);
    v.harmonics.SetHarmonicAmplitudes(t.harmonicTilt);
    return handle;
}

int ProceduralAudioEngine::Impl::StartWaterAmbience(const AudioSourceDesc& source) noexcept {
    const WaterAmbienceTuning& t = tuning.water;
    const int handle = Allocate(VoiceKind::WaterAmbience, source, 0.0f, t.level, t.reverbSend, true);
    if (handle < 0) {
        return -1;
    }
    AudioVoice& v = voices[static_cast<std::size_t>(handle)];
    v.lowOsc.SetTuning({.waveform = Waveform::Noise, .noiseSeed = t.lowSeed});
    v.osc.SetTuning({.waveform = Waveform::Noise, .noiseSeed = t.swirlSeed});
    v.tone.SetTuning({.kind = BiquadKind::LowPass, .frequency = t.lowpassHz, .q = 0.707f});
    v.bandFilter.SetTuning({.kind = BiquadKind::LowPass, .frequency = t.swirlLowpassHz, .q = 0.707f});
    v.envelope.SetTuning(t.envelope);
    v.envelope.NoteOn();
    return handle;
}

float ProceduralAudioEngine::Impl::RenderVoice(AudioVoice& v, float doppler) noexcept {
    switch (v.kind) {
        case VoiceKind::Engine:
            return RenderEngine(v, doppler);
        case VoiceKind::Gunshot:
            return RenderGunshot(v, doppler);
        case VoiceKind::Footstep:
            return RenderFootstep(v, doppler);
        case VoiceKind::Blip:
            return RenderBlip(v, doppler);
        case VoiceKind::WaterAmbience:
            return RenderWaterAmbience(v, doppler);
        case VoiceKind::Silent:
        default:
            return 0.0f;
    }
}

float ProceduralAudioEngine::Impl::RenderEngine(AudioVoice& v, float doppler) noexcept {
    const EngineTuning& t = tuning.engine;
    const float rpmNormalised = EngineRpmNormalised(t, v.rpm);
    v.harmonics.SetHarmonicCount(t.harmonicCount);
    v.harmonics.SetHarmonicAmplitudes(t.harmonicTilt);
    v.harmonics.SetFrequency(EngineFiringFrequency(v.rpm, t.cylinders) * doppler);
    v.tone.SetFrequency(MixExponential(t.idleCutoffHz, t.redlineCutoffHz, rpmNormalised));
    v.bandFilter.SetFrequency(
        MixExponential(t.idleNoiseCutoffHz, t.redlineNoiseCutoffHz, rpmNormalised));
    v.noise.SetNoiseRate(doppler);
    const float body = v.harmonics.NextSample();
    const float intake = v.bandFilter.Process(v.noise.NextSample()) * t.loadNoise * Saturate(v.load);
    return v.tone.Process(body + intake) * v.envelope.NextSample();
}

float ProceduralAudioEngine::Impl::RenderGunshot(AudioVoice& v, float doppler) noexcept {
    const GunshotTuning& t = tuning.gunshot;
    v.burstEnv *= v.burstDecay;
    v.thumpEnv *= v.thumpDecay;
    v.noise.SetNoiseRate(doppler);
    v.osc.SetFrequency(SafeFrequency(t.thumpFrequency * doppler));

    const bool directActive = v.remainingSeconds >= t.durationSeconds;
    float sample = 0.0f;
    if (directActive) {
        const float crack = v.bandFilter.Process(v.noise.NextSample());
        const float thump = v.osc.NextSample();
        sample = crack * t.crackLevel * v.burstEnv + thump * t.thumpLevel * v.thumpEnv;
    }

    const float life = Saturate(v.remainingSeconds /
                                std::max(t.durationSeconds + t.tailSeconds, 1.0e-4f));
    v.tone.SetFrequency(MixExponential(t.tailLowpassHz, t.tailLowpassEndHz, 1.0f - life));
    sample = v.tone.Process(sample);

    // Distant echo: the (muffled) direct signal goes into a feedback delay
    // line, and the tail keeps ringing after the direct sound has stopped.
    const float echoed = v.echo.Process(sample * t.echoLevel, t.echoFeedback);
    if (!directActive) {
        return echoed;
    }
    return sample + echoed;
}

float ProceduralAudioEngine::Impl::RenderFootstep(AudioVoice& v, float doppler) noexcept {
    const FootstepTuning& t = tuning.footstep;
    v.burstEnv *= v.burstDecay;
    v.thumpEnv *= v.thumpDecay;
    v.noise.SetNoiseRate(doppler);
    v.osc.SetFrequency(SafeFrequency(t.thumpFrequency * (1.0f + v.footVariant) * doppler));
    const float scratch = v.tone.Process(v.noise.NextSample());
    const float thump = v.osc.NextSample();
    return scratch * t.scratchLevel * v.burstEnv + thump * t.thumpLevel * v.thumpEnv;
}

float ProceduralAudioEngine::Impl::RenderWaterAmbience(AudioVoice& v, float doppler) noexcept {
    const WaterAmbienceTuning& t = tuning.water;
    v.lowOsc.SetNoiseRate(doppler);
    v.osc.SetNoiseRate(doppler);
    const float deep = v.tone.Process(v.lowOsc.NextSample());
    v.lfoPhase = Wrap(v.lfoPhase + t.swirlLfoHz * kInvSampleRate, 1.0f);
    const float lfo = 0.5f + 0.5f * std::sin(kTwoPi * v.lfoPhase);
    v.bandFilter.SetFrequency(t.swirlLowpassHz + t.swirlLfoDepthHz * lfo);
    const float lap = v.bandFilter.Process(v.osc.NextSample());
    return (deep * t.lowLevel + lap * t.swirlLevel) * v.envelope.NextSample();
}

float ProceduralAudioEngine::Impl::RenderBlip(AudioVoice& v, float doppler) noexcept {
    v.osc.SetFrequency(v.baseFrequency * doppler);
    v.burstEnv *= v.burstDecay;
    return v.osc.NextSample() * v.burstEnv;
}

void ProceduralAudioEngine::Impl::RenderSamples(float* output, int count) noexcept {
    if (output == nullptr || count <= 0) {
        return;
    }
    const float occlusionAlpha =
        1.0f - std::exp(-kInvSampleRate / std::max(tuning.occlusionSmoothingSeconds, 1.0e-4f));
    float peak = 0.0f;
    double sumSquares = 0.0;
    std::size_t activeVoices = 0;
    std::size_t loopingVoices = 0;
    std::size_t oneShotVoices = 0;
    float lastWet = 0.0f;

    for (int sample = 0; sample < count; ++sample) {
        listener.position = listener.position + listener.velocity * kInvSampleRate;
        float dry = 0.0f;
        float wetSum = 0.0f;
        activeVoices = 0;
        loopingVoices = 0;
        oneShotVoices = 0;

        for (int index = 0; index < kMaxVoices; ++index) {
            AudioVoice& v = voices[static_cast<std::size_t>(index)];
            if (!v.active) {
                continue;
            }
            // Voice lifetime bookkeeping happens before rendering so a voice
            // that expires on this sample does not contribute.
            if (v.loops) {
                if (!v.envelope.IsActive()) {
                    v.active = false;
                    v.kind = VoiceKind::Silent;
                    continue;
                }
            } else if (v.remainingSeconds <= 0.0f) {
                v.active = false;
                v.kind = VoiceKind::Silent;
                continue;
            }

            v.position = v.position + v.velocity * kInvSampleRate;
            const AudioSourceDesc source{v.position, v.velocity};
            v.dopplerScale = DopplerPitchScale(tuning.spatial, listener, source);
            v.distance = Distance(listener.position, v.position);
            v.distanceGain = DistanceGain(tuning.spatial, v.distance);
            v.occlusionSmooth += (v.occlusion - v.occlusionSmooth) * occlusionAlpha;
            v.occlusionFilter.SetOcclusion(v.occlusionSmooth);

            const float rendered = RenderVoice(v, v.dopplerScale);
            const float gain = v.distanceGain * v.occlusionFilter.Gain() * v.level;
            const float positioned = v.occlusionFilter.Process(rendered) * gain;
            dry += positioned;
            wetSum += positioned * v.reverbSend;

            if (v.loops) {
                ++loopingVoices;
            } else {
                v.remainingSeconds -= kInvSampleRate;
                ++oneShotVoices;
            }
            ++activeVoices;
        }

        const float wet = reverb.Process(wetSum);
        lastWet = wet;
        const float mixed = (dry + wet * reverb.WetLevel()) * tuning.masterGain;
        const float shaped = SoftClip(mixed);
        output[static_cast<std::size_t>(sample)] = shaped;
        peak = std::max(peak, std::abs(shaped));
        sumSquares += static_cast<double>(shaped) * static_cast<double>(shaped);
    }

    stats.activeVoices = activeVoices;
    stats.loopingVoices = loopingVoices;
    stats.oneShotVoices = oneShotVoices;
    stats.lastPeak = peak;
    stats.lastRms = static_cast<float>(std::sqrt(sumSquares / static_cast<double>(count)));
    stats.lastWet = lastWet;
    stats.framesRendered += static_cast<std::uint64_t>(count);
}

// ===========================================================================
// ProceduralAudioEngine
// ===========================================================================

ProceduralAudioEngine::ProceduralAudioEngine(const ProceduralAudioTuning& tuning) {
    m_impl = std::make_unique<Impl>();
    m_impl->tuning = tuning;
    m_impl->tuning.occlusionSmoothingSeconds =
        std::max(m_impl->tuning.occlusionSmoothingSeconds, 1.0e-4f);
    m_impl->Reset();
}

ProceduralAudioEngine::~ProceduralAudioEngine() = default;

ProceduralAudioEngine::ProceduralAudioEngine(ProceduralAudioEngine&& other) noexcept = default;

ProceduralAudioEngine& ProceduralAudioEngine::operator=(ProceduralAudioEngine&& other) noexcept =
    default;

void ProceduralAudioEngine::Reset() noexcept {
    m_impl->Reset();
}

const ProceduralAudioTuning& ProceduralAudioEngine::Tuning() const noexcept {
    return m_impl->tuning;
}

ProceduralAudioTuning& ProceduralAudioEngine::Tuning() noexcept {
    return m_impl->tuning;
}

void ProceduralAudioEngine::SetListener(const AudioListener& listener) noexcept {
    m_impl->listener = listener;
}

const AudioListener& ProceduralAudioEngine::Listener() const noexcept {
    return m_impl->listener;
}

int ProceduralAudioEngine::PlayGunshot(const AudioSourceDesc& source, float occlusion) noexcept {
    return m_impl->PlayGunshot(source, occlusion);
}

int ProceduralAudioEngine::PlayFootstep(const AudioSourceDesc& source,
                                       float surfaceSoftness,
                                       float occlusion) noexcept {
    return m_impl->PlayFootstep(source, surfaceSoftness, occlusion);
}

int ProceduralAudioEngine::PlayBlip(const AudioSourceDesc& source,
                                   float frequency,
                                   float durationSeconds,
                                   Waveform waveform,
                                   float occlusion) noexcept {
    return m_impl->PlayBlip(source, frequency, durationSeconds, waveform, occlusion);
}

int ProceduralAudioEngine::StartEngine(const AudioSourceDesc& source, float rpm) noexcept {
    return m_impl->StartEngine(source, rpm);
}

int ProceduralAudioEngine::StartWaterAmbience(const AudioSourceDesc& source) noexcept {
    return m_impl->StartWaterAmbience(source);
}

void ProceduralAudioEngine::StopVoice(int handle) noexcept {
    Impl& impl = *m_impl;
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    AudioVoice& v = impl.voices[static_cast<std::size_t>(handle)];
    if (!v.active) {
        return;
    }
    if (v.loops) {
        v.envelope.NoteOff(); // falling edge, then the voice parks itself
        return;
    }
    v.active = false;
    v.kind = VoiceKind::Silent;
}

bool ProceduralAudioEngine::IsVoiceActive(int handle) const noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return false;
    }
    return m_impl->voices[static_cast<std::size_t>(handle)].active;
}

int ProceduralAudioEngine::ActiveVoiceCount() const noexcept {
    int active = 0;
    for (const AudioVoice& v : m_impl->voices) {
        if (v.active) {
            ++active;
        }
    }
    return active;
}

void ProceduralAudioEngine::SetVoicePosition(int handle, const Vector3& position) noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    m_impl->voices[static_cast<std::size_t>(handle)].position = position;
}

void ProceduralAudioEngine::SetVoiceVelocity(int handle, const Vector3& velocity) noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    m_impl->voices[static_cast<std::size_t>(handle)].velocity = velocity;
}

void ProceduralAudioEngine::SetVoiceEngineRpm(int handle, float rpm) noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    const EngineTuning& t = m_impl->tuning.engine;
    AudioVoice& v = m_impl->voices[static_cast<std::size_t>(handle)];
    v.rpm = std::clamp(rpm, 0.0f, std::max(t.redlineRpm, 0.0f));
}

void ProceduralAudioEngine::SetVoiceEngineLoad(int handle, float load) noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    m_impl->voices[static_cast<std::size_t>(handle)].load = Saturate(load);
}

void ProceduralAudioEngine::SetVoiceOcclusion(int handle, float occlusion) noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    m_impl->voices[static_cast<std::size_t>(handle)].occlusion = Saturate(occlusion);
}

void ProceduralAudioEngine::SetVoiceLevel(int handle, float level) noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    m_impl->voices[static_cast<std::size_t>(handle)].level = std::clamp(level, 0.0f, 4.0f);
}

void ProceduralAudioEngine::SetVoiceReverbSend(int handle, float send) noexcept {
    if (handle < 0 || handle >= kMaxVoices) {
        return;
    }
    m_impl->voices[static_cast<std::size_t>(handle)].reverbSend = std::clamp(send, 0.0f, 1.0f);
}

void ProceduralAudioEngine::Step(float* output, std::size_t sampleCount) noexcept {
    if (output == nullptr || sampleCount == 0) {
        return;
    }
    const int count = static_cast<int>(std::min<std::size_t>(sampleCount, 0x7fffffffu));
    m_impl->RenderSamples(output, count);
}

const AudioEngineStats& ProceduralAudioEngine::Stats() const noexcept {
    return m_impl->stats;
}

AudioVoiceInfo ProceduralAudioEngine::VoiceInfo(int handle) const noexcept {
    AudioVoiceInfo info{};
    if (handle < 0 || handle >= kMaxVoices) {
        return info;
    }
    const AudioVoice& v = m_impl->voices[static_cast<std::size_t>(handle)];
    info.kind = v.kind;
    info.active = v.active;
    info.loops = v.loops;
    info.remainingSeconds = v.remainingSeconds;
    info.level = v.level;
    info.occlusion = v.occlusionSmooth;
    info.distance = v.distance;
    info.distanceGain = v.distanceGain;
    info.dopplerScale = v.dopplerScale;
    info.rpm = v.rpm;
    info.frequency = v.harmonics.Frequency();
    info.position = v.position;
    return info;
}

} // namespace ag3d::audio
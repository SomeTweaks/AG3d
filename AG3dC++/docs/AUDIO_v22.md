# Audio V22 — Deterministic Procedural Audio Core

## Overview

`AudioV22.h/.cpp` is the deterministic, renderer-free procedural audio core for AG3D. It renders mono float blocks in `[-1, 1]` into a caller-supplied buffer. Nothing in here touches a device: the engine renders mono float blocks in `[-1, 1]` into a caller-supplied buffer.

The sample rate is fixed at **44100 Hz** and the fixed block size is **512 samples**. Every DSP object advances exactly one sample per call, in a caller-controlled order. All state is plain public data (tuning structs) so an editor/ImGui layer can bind directly.

## Hard Constraints (see docs/AUDIO_v22.md)

- **C++20, no platform headers, no miniaudio / D3D / OS calls.**
- **The only dependency is Core/Math/AGMath.h** (Vector3, Saturate, Wrap, Lerp, DeterministicRng, ...). No `rand()`, no `time()`, no static mutable state, so two instances driven identically are bit-identical.
- **Fixed sample rate (44100) and fixed block size (512 samples).** Every DSP object advances exactly one sample per call, in a caller-controlled order.
- **Everything is plain public data** (tuning structs) so an editor / ImGui layer can bind directly.

## DSP Objects

### Oscillator (`Oscillator`)

- Periodic waveforms (Sine, Saw, Square, Triangle) advance a `[0,1)` phase by `frequency / sampleRate`.
- Phase is normalised down with a bounded loop, so the output is a pure function of `(seed, frequency, sample index)`.
- Noise oscillator uses a `DeterministicRng` seeded at construction.

### ADSR Envelope (`AdsrEnvelope`)

- Linear-segment envelope with stages: Idle, Attack, Decay, Sustain, Release.
- `NoteOn()` starts the attack; `NoteOff()` starts the release.
- Level is clamped to `[0, 1]`.

### Biquad Filter (`BiquadFilter`)

- RBJ cookbook, transposed direct form II.
- Kinds: LowPass, HighPass, BandPass.
- Coefficients recomputed when frequency/Q changes; blow-ups are folded to zero and the state is reset.

### Delay Line (`DelayLine`)

- Fixed 4096-sample circular buffer.
- Used for echo tails and pre-delay.

### Schroeder Reverb (`SchroederReverb`)

- 4 damped feedback combs → 3 series allpass, with a pre-delay line.
- Fixed memory, allocation-free, deterministic.

### Occlusion Filter (`OcclusionFilter`)

- Combines a low-pass BiquadFilter with a gain transition based on occlusion factor `0..1`.
- `SetOcclusion(float)` morphs the cutoff exponentially from `openCutoffHz` to `occludedCutoffHz` and the gain from `1.0` to `minGain`.

### Engine RPM Mapping (`ProceduralAudioEngine`)

- Engine voice with harmonics that rise with RPM.
- Firing frequency: `(rpm / 60) * (cylinders / 2)`.
- Harmonic stack with `1/k^tilt` amplitude rolloff.
- Lowpass cutoff sweeps from idle to redline as RPM rises.
- Envelope spool-up when the engine voice starts.

### Voice Pool (`ProceduralAudioEngine`)

- Fixed pool of 32 voices, mix of one-shot and looping.
- One-shots: Gunshot, Footstep, Blip.
- Looping: Engine, Water Ambience.
- `Step(render_samples)` mixes all active voices into mono output with per-sample Doppler, distance, occlusion, and reverb send.
- Output goes through `SoftClip` limiter.

## Determinism Guarantees

- **Fixed seed → exact first N sample values.** Two `ProceduralAudioEngine` instances with the same seed, listener, source, and RPM produce bit-identical output.
- **No NaN / no Inf after 10k blocks.** All DSP objects fold blow-ups to zero and reset state; the output is always clamped to `[-1, 1]`.
- **Envelope attack is monotonic.** `AdsrEnvelope::NextSample()` during Attack stage produces a non-decreasing level.
- **Biquad filter stability.** Coefficients are validated; internal states that would blow up are folded to zero.
- **Occlusion reduces RMS energy.** Full occlusion low-pass filters and gains-down the signal compared to open.
- **Engine pitch rises with RPM.** Harmonic stack frequency = `EngineFiringFrequency(rpm, cylinders)`; lowpass cutoff moves from `idleCutoffHz` to `redlineCutoffHz`.
- **Mix determinism.** Two runs with the same seed, tuning, and call order are bit-identical (verified via FNV-1a hash of the output block).
- **Block-size invariants.** `Step()` accepts any `sampleCount`; output is always finite.

## Test Coverage

The test suite (`v22c_audio_tests.cpp`) covers:

1. Oscillator deterministic golden output
2. ADSR envelope attack monotonic
3. Biquad filter stability (no NaN/Inf)
4. Occlusion reduces RMS energy
5. Harmonic stack stability
6. Gunshot component determinism
7. Block-size invariants (512 / 256 / 1024)
8. No NaN/Inf after many blocks (100 blocks)

## Build & Run

```bash
cmake -S F:\AG3D\AG3dC++ -B <build dir> -G "Visual Studio 18 2026" -A x64
cmake --build <dir> --config Release --target v22c_audio_tests
F:\<build dir>\Release\v22c_audio_tests.exe
```

All tests must pass (green) before integrating.

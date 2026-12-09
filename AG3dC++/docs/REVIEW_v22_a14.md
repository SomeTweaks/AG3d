
// AG3D v22r_a14 Code Review Report
## File Reviewed: F:\AG3D\AG3dC++\src\Audio\v22\AudioV22.cpp
### Overview
### Findings: Correctness & Logic
- TestOscillatorDeterminism: Two oscillators with identical tuning are compared sample-by-sample. The test correctly checks that NextSample() produces bit-identical output across instantiations. This is appropriate for a deterministic audio engine.
- TestAdsrAttackMonotonic: Verifies that during the attack stage, the envelope level is non-decreasing (within epsilon). Also checks that the stage transitions to Decay or Sustain after attack completes.
- TestBiquadFilterStability: Tests low-pass and high-pass/filter frequency extremes (10Hz and 20kHz) to ensure output remains finite. This is good coverage for filter stability edge cases.
- TestOcclusionReducesRms: Compares RMS energy with occlusion=0 (open) vs occlusion=1 (fully occluded). The check rmsOccluded <= rmsOpen + 1.0e-3f correctly expects occlusion to reduce or maintain energy.
- TestHarmonicStackStability: Basic finiteness check on harmonic stack output. Limited scope but appropriate as a smoke test.
- TestGunshotComponentDeterminism: Verifies that individual gunshot components (bandpass filter, lowpass filter, oscillator, envelope) produce finite samples. Note: the test uses bandFilter.Process(0.0f) with argument 0.0f - should verify this is the correct input semantics.
- TestBlockSizeInvariants: Tests Step() with 256, 512, and 1024 block sizes. Correctly expects finite output even when voices are inactive (output should be silence/zero). This is important for API robustness.
- TestNoNaNInfManyBlocks: Runs 100 blocks and checks for NaN/inf. Also verifies that activeVoices remains 0 and framesRendered counter works. Good stress test for long-running engine usage.
### Findings: Edge Cases & OOB
- kBlockSamples undefined in this file: Must verify this constant is properly defined in a header included by this test. If missing, the tests would fail to compile.
- bandFilter.Process(0.0f) semantics: test passes 0.0f as input. Should verify this is the correct input.
- Occlusion test epsilon: The + 1.0e-3f margin in rmsOccluded <= rmsOpen + 1.0e-3f seems loose. If occlusion truly reduces energy, this should pass, but the loose epsilon might mask a bug where occlusion actually increases energy.
### Findings: Determinism
- Multiple deterministic tests (oscillator golden output, ADSR monotonic, block size invariants).
- Uses fixed seeds (0xDEAD10DEu, 0xCAFEBABEu) for reproducibility.
- FNV-1a hash helper included but not apparently used in this file - may be used in other test files or removed.
### Findings: Contracts & Compliance
- Y-up LH CW: Not applicable (audio code).
- 48-byte BuildingVertex: Not applicable.
- Tier taper: Not applicable.
### Potential Issues
1. kBlockSamples undefined in this file: Must verify this constant is properly defined in a header included by this test. If missing, the tests would fail to compile.
2. bandFilter.Process(0.0f) semantics: The test comment says we'll just test the filter but passes 0.0f as input. Should verify this is the correct input or if the test should use a proper input signal.
3. Occlusion test epsilon: The + 1.0e-3f margin in rmsOccluded <= rmsOpen + 1.0e-3f seems loose. If occlusion truly reduces energy, this should pass, but the loose epsilon might mask a bug where occlusion actually increases energy.
### ReHumanSkeleton Findings
- RestDirection normalizes zero vector: If restTail == restHead, Normalize() produces NaN/Inf. Should add length check before normalization.
- m_bones[BoneIndex(bone)] accesses without bounds checking: BoneIndex could return invalid index, causing OOB access.
### TimeCycle Findings
- EvaluateCyclic while loops adjusting hours by kHoursPerDay: Could loop infinitely if hour values are extremely far apart.
- SanitizeKeys sorts keys and removes duplicates within 1.0e-4f tolerance: This changes the data structure and could lose keyframes if not expected.
### EditorMain Findings
- PaceFrame uses QueryPerformanceCounter and waitable timers: Verify no infinite loops in the pacing logic. Check that spin margin and sleepTicks are properly calculated.
- SaveScreenshot writes BMP files: Verify file handling does not cause buffer overflows. Check that rowPitch and pixelBytes calculations are correct.
### Summary
The audio test suite provides good coverage for the V22 audio core's determinism, stability, and edge cases. The tests are well-structured and follow the engine's testing conventions (Check/Near pattern, g_failures counter, main() returning failure count).
### File Summaries
- AudioV22.cpp: Provides deterministic procedural audio core. Good coverage for oscillator stability, ADSR envelope, Biquad filter stability, occlusion effects, and harmonic stack. Edge cases: kBlockSamples undefined, bandFilter.Process(0.0f) semantics, loose occlusion epsilon.
- ReHumanSkeleton.cpp: Builds human skeleton from descriptor. Key risks: RestDirection normalizes zero vector (produces NaN/Inf), m_bones[BoneIndex(bone)] OOB access, BoneIndex could return invalid index.
- TimeCycle.cpp: Provides time cycle with cubic-Hermite interpolation. Edge cases: EvaluateCyclic while loops could loop infinitely, SanitizeKeys removes duplicate keys changing data structure, cubic Hermite interpolation may produce discontinuities.
- EditorMain.cpp: Platform-specific editor code (Win32 + D3D12 + ImGui). Few determinism/contract issues since it's editor-facing. Key review items: PaceFrame timer resolution, SaveScreenshot file handling.

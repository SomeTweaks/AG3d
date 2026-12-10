# AG3D v22 F03 Shader Audit Report
## Executive Summary

This audit covers all HLSL shaders in src/Shaders/ (including v22/, v22rh/, v22fx/, v22ui/ subdirectories) — 25 shader files total — against the AG3D engine contracts (Y-up, left-handed, CW winding, SM 5.0, deterministic, linear HDR pipeline with single composite tonemap). 

**Round 1 (Functional Correctness):** 34 findings across tonemap double-gamma, shadow kernel consistency, normalization safety, viewport UV remapping, specular exponent underflow, alpha test thresholds, interior mapping ray-box, bloom soft-knee, FXAA edge detection, and weather wetness proxy.

**Round 2 (Security/Stability):** 12 findings — divide-by-zero risks in normalization, out-of-bounds texture access in triplanar/atlas sampling, unchecked loop bounds in compute shaders, potential NaN propagation in FBM/derivative noise, and resource lifetime issues in Interaction constant buffers.

**Round 3+ (Performance/Polish):** 18 findings — redundant SkyRadiance implementations, duplicated Poisson kernels, inconsistent cloud shadow step counts, FBM octave tuning, micro-normal strength magic numbers, and dead code paths.

Total: 64 findings. See detailed breakdown below.

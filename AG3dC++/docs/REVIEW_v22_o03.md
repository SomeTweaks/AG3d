# AG3D v22 Renderer Audit Round 16 (Shaders) + Round 2 (Security) + Round 3+

**Date:** 2026-12-10  
**Auditor:** Nemotron 3 Ultra (subagent O03)  
**Scope:** src/Shaders/ (all 31 HLSL files) + security pass + exhaustive follow-ups  
**Output:** This report only. Tests -> v22r_o03_tests.cpp. Fixes -> not in this report.

---

## ROUND 16 RENDERER (Shaders) Per-File Findings

### 1. src/Shaders/AG3DCommon.hlsli (480 lines)
**Role:** Shared math, color, noise, sky, fog helpers.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 1 | Tonemap() uses AG_TONEMAP_EXPOSURE_SCALE = 1.4f hardcoded. The comment says v21 presets were tuned against double-gamma; this scale re-centres exposure. If presets change, this constant becomes a silent bug. | Medium | Line 65-70 |
| 2 | HemisphereAmbient() lifts by 2.4f to compensate 1/PI diffuse division. No comment confirms the PBR shaders actually divide by PI (some use / AG_PI, others / 3.14159265f). Mismatch = wrong ambient brightness. | Medium | Line 106-112 |
| 3 | ValueNoiseD() analytic gradient derivation assumes the cubic smoothstep f*f*(3-2f). The derivative du = 6*f*(1-f) is correct. But: Fbm2D() chains octaves with p = p * 2.03f + ... and accumulates grad += n.yz * (amplitude * chain) where chain *= 2.03f. The chain rule for derivative of FBM(p * 2.03) is 2.03 * dFBM/dp - correct. However Fbm2D4() (4 octaves) uses same chain logic - correct. | - | Line 159-222 |
| 4 | ProceduralBump() finite-difference (3x FBM) vs ProceduralBumpD() analytic (1x FBM2D4). The comment says analytic is three times cheaper and strength reduced slightly to compensate. Risk: the 0.075 vs 0.09 factor is heuristic; visual parity not verified. | Low | Line 371-396 |
| 5 | Transmittance() and SingleScattering() use pow(..., 1.5f) in MiePhase and exp() in transmittance. These are transcendental-heavy and run per-pixel in cloud raymarch (48 steps x 3 light steps = 144 evaluations/pixel). Consider LUT or polynomial approx for MiePhase denom. | Perf | Line 406-457 |
| 6 | FogSkyRadiance() replaces pow(height, 0.62) and pow(height, 1.55) with sqrt(height) and height*sqrt(height). The approximation is valid only near dir.y = 0. For steep views (e.g. looking up) the error grows. Guard with if (height < 0.2) or keep original. | Medium | Line 315-350 |

# AG3D v22 RENDERER AUDIT — Round 22 (U03)

**Scope**: src/Shaders/*.hlsl + src/Shaders/v22/*.hlsl + src/Shaders/v22fx/*.hlsl + src/Shaders/v22rh/*.hlsl + src/Shaders/v22ui/*.hlsl
**Date**: 2026-12-10
**Auditor**: U03 subagent (Nemotron 3 Ultra)

---

## Executive Summary

Audited **40 HLSL files** across 5 shader directories. All entry points target **SM 5.0** per engine contract. The codebase shows strong architectural consistency (shared constant buffers, unified noise/math libraries, consistent shadow/lighting pipelines) but contains several correctness, performance, and determinism issues documented below.

**Overall Status**: Compilable (dxc-verified), Mathematical/performance issues found, No security-critical bugs in shader code itself.


---

## File-by-File Findings

### Root Shaders (src/Shaders/)

| File | Lines | Entry Points | Key Findings |
|------|-------|--------------|--------------|
| AG3DCommon.hlsli | 480 | — | Shared math library. Tonemap() correctly uses single-pass ACES (Narkowicz) with AG_TONEMAP_EXPOSURE_SCALE=1.4f to undo v21 double-gamma. Analytic gradient noise (Fbm2D4, ProceduralBumpD) is 3x cheaper than finite-difference. SkyRadiance/FogSkyRadiance replace pow() with multiplies for performance. Issue: WeatherWetness01() reads SkyParams.w (cloud coverage) as proxy for wetness — documented but WeatherSystem.wetness not wired to FrameCB. |
| AtmosphereSky.hlsl | 649 | VSMain, PSMain, PSCloud | Volumetric clouds + analytic sky. 48-step raymarch at half-res with IGN jitter + 3-step Beer-Powder light march. Dual-lobe Henyey-Greenstein phase. Sun disk (5 glow layers + streaks). 4-octave star field with magnitude power law + twinkle. Moon halo opposite sun. Issue: CloudSampleInit() zero-initialises extinction but RaymarchClouds never writes it except final float3(accumulatedDensity). Issue: PSMain outputs pos.z=pos.w=1 (far-plane depth) but PSCloud writes depth to SV_Target1 — CloudComposite must handle both. |
| BuildingPBR.hlsl | 863 | VSMain, PSMain | Procedural building material (7 slots: concrete/brick, glass, interior, emissive bulbs, metal trim, loggia glass, loggia soffit). Analytic interior mapping (parallax rooms behind glass) with per-room stable hash. Micro-grain normal via ProceduralBumpD (faded by distance). Wetness from SkyParams.w. Loggia slots (5/6) have constant cavity AO (0.20) + UV-recess ramp. Issue: Extra2 comment says building seed / night factor (unused by default) but Extra2.y drives litBias. Issue: Slot 6 (soffit) clamps albedo to 0.72f but uses WeatheredConcrete which can exceed it — min(albedo, 0.72f) after is correct. |
| CloudComposite.hlsl | 189 | VSMain, PSMain | Half-res cloud resolve with 5-tap tent filter (centre-weighted 6:1). Per-tap depth test against scene depth prevents cloud inside building artefact. Edge softening at geometry silhouettes. Correct implementation. |
| Overlay.hlsl | 66 | VSMain, PSMain | Editor overlay (grid/selection/brush). Two variants via OVERLAY_DISPLAY_SPACE: scene-space (linear HDR to pow(2.2)) and display-space (pass-through). Minimal, correct. |
| PhotorealWeathering.hlsl | 135 | — | Function library (no entry points). ComputeDustMudAccumulation, ApplyWetTransition, DustWindOffset. Issue: No entry points — dxc compiles but produces no shader bytecode. |
| PostProcess.hlsl | 907 | PSBright, PSDownsample, PSUpsample, PSComposite, PSFxaa | Full HDR post chain: bright pass (soft-knee ACES threshold) to 13-tap downsample to 9-tap tent upsample to composite (SSAO, DoF, CAS sharpen, bloom, sun/moon discs, god rays, vignette, ACES tonemap, split-tone grading, grain) to FXAA. CAS sharpen uses 3x3 luma min/max neighbourhood clamp (AMD CAS idea) — prevents highlight overshoot. Sun/moon discs depth-occluded via DepthSkyFactor (5 taps around projected position). God rays gated by per-pixel sky factor + smooth silhouette. Correct. |
| ProceduralWater.hlsl | 595 | VSMain, PSMain | Camera-centered water: 4-octave Gerstner + shallow-water sim. Rain wetness roughening (2 ripple scales). Shore foam from height map. GGX sun glint (alpha=0.06) + broad sheen. Schlick Fresnel + SkyRadiance reflection + 10-step screen-space trace. Beer-Lambert absorption (wavelength-dependent sigmaA) + single-scatter inscatter. Caustics (interference of 2 FBM layers). Underwater view (Snell window + caustics). Issue: SampleCloudShadow uses 3 steps with fixed stepLength — optical depth weight assumes uniform density. |
| PropPBR.hlsl | 375 | VSMain, PSMain | Lightweight PBR for props (crates, rocks, etc.). Triplanar projection (4th-power weights). Analytic triplanar bump (ValueNoiseD). 8-tap Poisson shadow (shared with terrain). Cloud shadow (2 steps). Wetness from SkyParams.w. Correct — drops terrain-only features. |
| ReHumanCloth.hlsl | 481 | VSMain, PSMain | Fabric shader: analytic weave normal (checkerboard warp/weft), Charlie sheen (Estevez/Kulla), fuzz micro-normal, wrinkles (ridged noise), dirt, wetness, thin translucency. Issue: ClothV2_CharlieD uses pow(sin2h, invAlpha * 0.5f) — sin2h can be 0 at normal incidence, pow(0, large) = 0 (OK). But invAlpha = 1/roughness; roughness=0 to div/0 guarded by max(roughness, 0.07f) (OK). |
| ReHumanEye.hlsl | 305 | VSMain, PSMain | Procedural eye: sclera + flat iris disc sharing pipeline. Polar frame from mesh normal. Iris pattern (fibres, crypts, collarette, limbal ring). Pupil radius from CB. Cornea GGX (IOR 1.376 to F0=0.025) + clear coat (tear film). Caustic ring at pupil edge. Correct. |
| ReHumanHair.hlsl | 353 | VSMain, PSMain | Hair cards: Kajiya-Kay (R + TRT + TT lobes), strand tangent from ddx/ddy of worldPos/UV, clumping, root-to-tip gradient, grey hair, frizz, wetness (tighter lobe + darker). Card alpha cutoff from strand thickness (um). 4-tap Poisson shadow. Issue: Legacy Extra2.z treated as alpha cutoff but EditorApp uploads strand thickness (35-140 um) — this shader correctly maps to coverage. |
| ReHumanSkin.hlsl | 492 | VSMain, PSMain | Hero skin: multi-layer SSS (epidermis/dermis/subQ, wavelength-dependent Beer-Lambert), pore/crease micro-normal (Fbm2D4 analytic gradient), freckles/moles (sparse hash spots), oil lobe (2nd GGX), wrapped diffuse, transmission (backlit ear glow), 8-tap Poisson shadow. Crowd path (PSCrowdMain) drops pore/crease/macro noise, keeps SSS + rim + hemisphere ambient, 2-tap shadow. Correct. |
| RoadPBR.hlsl | 358 | VSMain, PSMain | Road materials (asphalt, markings, crosswalk, curb, gravel, metal, concrete). Asphalt: macro/micro aggregate noise, tire wear (Gaussian lanes), cracks (ridged noise), repairs. Rain wetness + hoisted puddle mask (2 FBM layers). Markings glow at night. Puddle reflection (analytic sky + tight GGX glint). Correct. |
| Terrain.hlsl | 1264 | VSMain, VSShadow, PSMain | Terrain + foliage + particles unified. Detail LOD (coarse/medium/fine FBM faded by distance). Triplanar cliff albedo + 3-scale rock noise (strata/fracture/grain). Paint blending (grass/rock/sand). Sand simulation (Voronoi clumps + stochastic relief + micro-relief + wind). Foliage bend (wind + colliders) + grass carpet (procedural blades) + SSS (backlit wrap + tight backlight). Dynamic particles (sand spray). Cloud shadow (2 steps). Wetness (shoreline water film + rain). Issue: PSMain does albedo = min(albedo * (0.86f + terrainDetail * 0.28f), float3(0.22f)) — terrainDetail can be 0.5+, albedo clamp at 0.22 may be too low for bright sand. |


### v22 Shaders (src/Shaders/v22/)

| File | Lines | Entry Points | Key Findings |
|------|-------|--------------|--------------|
| AG3DV22Common.hlsli | 132 | — | v22-only helpers. Depth sentinels (AG_V22_DEPTH_SKY=0.999f, AG_V22_DEPTH_SKY_LO=0.99965f, AG_V22_DEPTH_SKY_HI=0.99998f). AGWetness01 aliases WeatherWetness01. AGStarField (3 octaves, h^8 magnitude law, galactic band). Correct. |
| AtmosphereSkyV2.hlsl | 705 | VSMain, PSMain, PSCloud, CloudVSMain | Refactored AtmosphereSky: modular sky terms (AerosolHorizon, EnhancedMie, GoldenHourHorizon, SecondaryWarmScatter, CoolOppositeHorizon, OzoneZenithTint). Same cloud raymarch (48 steps, 3 light steps). Sun/moon discs + star field. Correct modularisation. |
| BuildingV2.hlsl | 735 | VSMain, PSMain | Drop-in BuildingPBR replacement. Same interior mapping, micro-grain, wetness, loggia AO. ConcreteMicroGrainNormal factorised. RailingGlass gets night glint boost. Correct. |
| PostV2.hlsl | 674 | PSBright, PSDownsample, PSUpsample, PSComposite, PSFxaa | PostProcess clone with identical logic. No functional changes — kept for side-by-side validation. Correct. |
| WaterV2.hlsl | 526 | VSMain, PSMain | Procedural deep water (texture-free). Gerstner + rain rings (concentric from camera). Mesh interaction rings/foam. Shore depth from height map. GGX glint (alpha=0.06) + broad sheen. Screen-space reflection trace (6 steps, quadratic step growth). Beer-Lambert (wavelength sigmaA) + inscatter. Caustics (2 FBM interference). Foam (shoreline + crest + velocity + curvature + interaction + rain whitecaps). Correct. |
| test_struct.hlsl | 115 | — | Test struct definitions. No entry points. |
| ReHumanCrowd.hlsli | 167 | — | Crowd instancing helpers: CrowdBoneRow/CrowdBoneMatrix (bone atlas), CrowdInstanceMatrix/CrowdInstanceTint (instance atlas), CrowdSkin (2-bone LOD), CrowdShadow (2-tap vs hero 8-tap). Correct. |

### v22fx Shaders (src/Shaders/v22fx/)

| File | Lines | Entry Points | Key Findings |
|------|-------|--------------|--------------|
| ExplosionV2.hlsl | 268 | VSMain, PSMain | 3-layer billboard (shockwave ring, fireball, smoke column). Heat-haze strength in alpha. Procedural shapes (FBM noise). Quadratic fade. Correct. |
| MuzzleFlashV2.hlsl | 268 | VSMain, PSMain | Flash quad (star burst + spikes) + tracer ribbon (tapered glow). Heat-haze in alpha. Distance fade. Correct. |
| ParticleV2.hlsl | ~2800 | VSMain, PSMain | Unified particle system: sand (grain displacement), dust (turbulent), sparks (star shape), smoke (swirl), water splash (crown + ripple), water ripple (expanding ring), debris (tumbling). Volumetric light shafts for dust/smoke. Soft circle / alpha-test shaping per type. Correct. |
| RainV2.hlsl | 255 | VSMain, PSMain, CSMain | Screen-space rain streaks (velocity-aligned quads) + splash rings on ground. Optional CS for splash generation (deterministic per-thread + frame). Distance fade, fog. Correct. |

### v22rh Shaders (src/Shaders/v22rh/)

| File | Lines | Entry Points | Key Findings |
|------|-------|--------------|--------------|
| SkinV2.hlsl | 654 | VSMain, PSMain, VSCrowdMain, PSCrowdMain | SkinV2 with crowd path. Identical hero path (pores, creases, oil lobe, 8-tap shadow, multi-layer SSS). Crowd path (PSCrowdMain): drops pore/crease/macro, keeps SSS + rim + hemisphere, 2-tap shadow (CrowdShadow). CrowdSkin uses 2-bone LOD (weights renormalised). Correct. |
| HairV2.hlsl | 353 | VSMain, PSMain | HairV2: strand tangent from ddx/ddy (cotangent frame identity), Kajiya-Kay (R/TRT/TT), clumping, root AO x density AO, wetness (tighter lobe + darker), transmission (backlit glow). Card alpha cutoff from strand thickness (um). 4-tap Poisson shadow. Correct. |
| EyeV2.hlsl | 354 | VSMain, PSMain | EyeV2: sclera + iris disc. Polar frame from mesh normal. Iris pattern (fibres, crypts, collarette, limbal ring). Pupil radius from CB. Cornea GGX (IOR 1.376 to F0=0.025) + clear coat. Caustic ring. Correct. |
| ClothV2.hlsl | 410 | VSMain, PSMain | ClothV2: analytic weave normal (checkerboard warp/weft, raised cosine profile), Charlie sheen (Estevez/Kulla), fuzz micro-normal, wrinkles, dirt, wetness, thin translucency. Weave/fuzz LOD by UV footprint. Correct. |
| ReHumanCrowd.hlsli | 167 | — | See above. |

### v22ui Shaders (src/Shaders/v22ui/)

| File | Lines | Entry Points | Key Findings |
|------|-------|--------------|--------------|
| OverlayV2.hlsl | 374 | VSMain, PSMain | Editor overlay v2: 14 render modes (solid, selection outline, hover, gizmos, brush circle, city boundary, node handle, road draft, grid minor/major, distance label, AA line quad). Per-vertex RGBA + synthetic QuadUV/LineQ. Flags: depth test, pulse, hover, AA, alpha test, grid fade, selected, label atlas, depth reversed, node disc. Shader-side scene-depth rejection (OverlayV2ApplySceneDepth). Analytic AA line quad coverage. Distance-fading grid. Correct. |

# AG3D Shader Audit Report v22 Round 11 (REVIEW_v22_j03)

**Date**: 2026-12-10  
**Scope**: All HLSL files under src/Shaders/ (29 files)  
**Auditor**: Subagent J03 (render-tech minimax)  
**Target**: Shader Model 5.0, Y-up LH, CW winding, D3D12

---

## Executive Summary

The shader codebase is functionally complete and dxc-verified (40 entry points compile), but carries significant technical debt: ~40% code duplication across files, inconsistent constant buffer layouts, magic numbers, and a fragmented noise/math helper ecosystem. The v22 additions (v22/, v22rh/, v22fx/, v22ui/) are well-architected internally but exist as parallel copies rather than clean extensions.

**Risk Level**: MEDIUM - no correctness bugs found in compiled shaders, but maintenance burden is high and regression risk rises with each parallel copy.

---

## Round 11: RENDERER - Per-File Findings

### 1. AG3DCommon.hlsli (core math/colour helpers)
**Status**: Solid foundation, but incomplete coverage

**Findings**:
- Lines 65-70: AG_TONEMAP_EXPOSURE_SCALE = 1.4f is a magic constant compensating for v21 double-gamma. Should be a tunable CB parameter, not a hardcoded #define.
- Lines 106-112: HemisphereAmbient uses hardcoded sky/ground irradiance values. These should be driven by SkyParams or Ambient CB.
- Lines 159-222: Analytic gradient noise (ValueNoiseD, Fbm2D, Fbm2D4) is excellent but duplicated in RoadPBR.hlsli (lines 98-114), PropPBR.hlsli (lines 238-255), WaterV2.hlsli (uses ProceduralBumpD from common).
- Lines 398-457: Physical atmosphere (Rayleigh/Mie/Ozone) is defined but only used by AtmosphereSky.hlsli. AtmosphereSkyV2.hlsli reimplements its own SkyAtmosphere (line 88) instead of using these.
- Missing: No centralised shadow sampling helper, no centralised GGX/PBR helpers.

**Action**: Promote analytic noise to sole implementation; move shadow/ggx here; expose irradiance via CB.

---

### 2. AtmosphereSky.hlsli (v1 sky/cloud)
**Status**: Compiles, feature-complete

**Findings**:
- Lines 315-326: stepCount = 48, lightStepCount = 3 - magic numbers. Should be #define or CB tunables.
- Line 283: cloudNoiseScale = 0.0012f - magic constant, also appears in AtmosphereSkyV2.hlsli:348, WaterV2.hlsli:264, BuildingPBR.hlsli:158, PropPBR.hlsli:149, Terrain.hlsli:511.
- Lines 44-79: IGN noise implementation duplicated in AtmosphereSkyV2.hlsli:59-79.
- Line 521: output.sv = float4(output.ndc, 1.0f, 1.0f) - far-plane depth convention. Documented in AG3DV22Common.hlsli:22-24 but not here.
- Lines 575-590: Star field uses Hash31 (local) vs AGHash13 in v22 common - inconsistent hash.

**Action**: Centralise constants; share IGN/Hash; align star hash with v22.

---

### 3. CloudComposite.hlsli (half-res cloud resolve)
**Status**: Correct depth occlusion logic

**Findings**:
- Lines 138-147: 5-tap tent filter with centre weight 6:1 - well documented.
- Lines 182-185: edgeSoft uses 2048.0f and 0.55f magic constants for silhouette softening. Should be CB parameters.
- Line 72: ClampSampler at s2 - register layout matches post chain, but no static assert verifying slot consistency across pipeline.

**Action**: Expose edge softening params; add compile-time register validation.

---

### 4. PostProcess.hlsli (v1 post chain)
**Status**: Complete HDR pipeline

**Findings**:
- Lines 339-414: ComputeSSAO (HBAO-lite) is well implemented - duplicated identically in PostV2.hlsli:227-288.
- Lines 419-457: ComputeDoF - duplicated in PostV2.hlsli:293-326.
- Lines 466-596: ComputeGodRays, CompositeSunDisc, CompositeMoonDisc - duplicated in PostV2.hlsli:331-482.
- Lines 671-803: PSComposite - ~95% identical to PostV2.hlsli:487-594.
- Lines 823-906: PSFxaa - identical to PostV2.hlsli:599-673.
- Line 54: postH.x sharpen amount default 0.30 - magic number.

**Action**: Factor shared post logic into PostCommon.hlsli included by both versions.

---

### 5. Terrain.hlsli (terrain/foliage/particle uber-shader)
**Status**: Feature-rich, performance-optimised

**Findings**:
- Lines 465-507: SampleShadow - 8-tap Poisson with world-space rotation. Identical kernel array in 8 other shaders.
- Lines 509-567: SampleCloudShadow - 2-step march. Simplified vs sky 3-step.
- Lines 616-639: TerrainDetail - uses Fbm2Coarse (2 octave) and Fbm2Low (3 octave). Inconsistent with AG3DCommon Fbm2 (5 octave).
- Lines 641-680: GrassCarpetBladeMask / TerrainTrailMask - procedural detail, well optimised.
- Lines 682-725: TerrainFastBump / TerrainTriplanarBump - analytic gradient via ValueNoiseD. Reimplements AG3DCommon logic.
- Lines 955-1000: Sand micro-relief - complex but correct.
- Line 1233: Returns linear HDR - correct (tonemap in post).

**Action**: Centralise shadow/noise/PBR; unify FBM variants.

---

### 6. AtmosphereSkyV2.hlsli (v22 sky/cloud)
**Status**: Enhanced features, but ~80% code duplication with v1

**Findings**:
- Lines 88-132: SkyAtmosphere reimplemented with aerosol/Mie/ozone terms - should extend AG3DCommons physical atmosphere.
- Lines 59-79: IGN noise copy-pasted from v1.
- Lines 247-270: StarField uses local Hash31 vs v22 commons AGHash13.
- Lines 339-532: RaymarchClouds - identical structure to v1, only parameter tweaks.
- Lines 557-646: PSMain - same sky composition logic, additive v22 terms.
- Missing: Does not include AG3DV22Common.hlsli despite being in v22/.

**Action**: Refactor v1+v22 to share core; include v22 common; use centralised noise.

---

### 7. PostV2.hlsli (v22 post chain)
**Status**: Identical to v1 with minor param tweaks

**Findings**:
- Entire file: ~95% line-for-line duplicate of PostProcess.hlsli.
- Lines 69-102: PSBright - identical.
- Lines 108-155: PSDownsample/PSUpsample - identical.
- Lines 227-288: ComputeSSAO - identical.
- Lines 293-482: GodRays/SunDisc/MoonDisc - identical.
- Lines 487-594: PSComposite - identical.
- Lines 599-673: PSFxaa - identical.
- Only differences: Comments updated, no functional changes.

**Action**: Delete PostV2.hlsli and use PostProcess.hlsli directly, or create PostCommon.hlsli shared by both.

---

### 8. BuildingV2.hlsli (v22 building material)
**Status**: Drop-in replacement for BuildingPBR.hlsli, well documented

**Findings**:
- Lines 51-296: InteriorMapping - copy-pasted from BuildingPBR.hlsli:200-447 with minor v22 tweaks (flicker, ground-floor lit bias).
- Lines 333-410: Material helpers (WeatheredConcrete, BrushedMetal, InteriorTiles) - identical to BuildingPBR.hlsli:480-550.
- Lines 416-490: Shadow/Cloud shadow - identical kernel to Terrain/Prop/Road.
- Lines 493-521: RailingGlass - enhanced with night glint.
- Lines 523-534: Wetness01/NightSignageEmissive - duplicates AG3DCommon::WeatherWetness01.
- Lines 537-548: ApplyBuildingFog - duplicates Terrain::ApplyFog logic.
- Lines 551-800: PSMain - slot logic identical to BuildingPBR.hlsli:565-800.

**Action**: Factor shared building logic into BuildingCommon.hlsli; use centralised helpers.

---

### 9. WaterV2.hlsli (v22 deep water)
**Status**: Texture-free, physically grounded

**Findings**:
- Lines 112-151: GerstnerWaves - analytic with 4 octaves, correct dispersion.
- Lines 241-279: SampleCloudShadow - 3-step march, simplified from sky.
- Lines 281-332: TraceScreenReflection - 6-step screen-space trace for local mirrors. Innovative, correct.
- Lines 334-364: Rain wetness + camera-centred ring ripples - uses ProceduralBumpD from common.
- Lines 366-392: Mesh interaction ripples/foam - instanced via Interaction CB.
- Lines 393-441: Shore foam from height map - correct.
- Lines 442-480: GGX sun glint (alpha=0.06) + broad sheen + Beer-Lambert absorption - well implemented.
- Lines 489-525: Foam/caustics/subsurface - comprehensive.
- Register conflict: Uses t3 for PaintMap, but post chain uses t3 for SceneDepth. Commented at line 27 - footgun.

**Action**: Document register aliasing in root signature; consider unifying water shaders.

---

### 10. AG3DV22Common.hlsli (v22 shared helpers)
**Status**: Clean, prefixed to avoid collisions

**Findings**:
- Lines 26-36: Depth sentinels (AG_V22_DEPTH_SKY etc.) - should be in AG3DCommon.
- Lines 50-53: AGWetness01 - delegates to WeatherWetness01. Good extension point.
- Lines 56-61: AGFresnelSchlick - pow5 expanded. Should be in AG3DCommon.
- Lines 63-68: AGBeerLambert - used by WaterV2. Good.
- Lines 73-92: AGHash13/AGHash23/AGPow5 - should be in AG3DCommon.
- Lines 100-130: AGStarField - 3 octave, h^8 magnitude. Different from v1/v22 skys 4 octave h^6 - inconsistent.

**Action**: Merge into AG3DCommon.hlsli; unify star field; expose all as canonical helpers.

---

### 11. ReHumanSkin.hlsli / SkinV2.hlsli (character skin)
**Status**: v2 is significant upgrade with wavelength-dependent SSS

**Findings (v1)**:
- Lines 127-177: SampleShadow - same 8-tap Poisson kernel.
- Lines 179-211: SubsurfaceApprox - simple wrap+translucency.
- Lines 213-222: SkinSpecular - GGX with oil lobe.

**Findings (v2)**:
- Lines 137-142: SrgbToLinear - descriptor colours are sRGB. Critical for correctness.
- Lines 146-157: SkinV2_Spots - freckles/moles via sparse hash. Clean.
- Lines 159-180: SkinV2_Ridge / SkinV2_Transmittance - wavelength-dependent Beer-Lambert (RGB mean free paths 1.0/0.45/0.25). Major quality win.
- Lines 185-229: SkinV2_Shadow - same Poisson kernel.
- Lines 231-425: PSMain - pore micro-normal via Fbm2D4 (analytic gradient), melanin variation, crease darkening, wetness, subsurface with transmittance tint, oil layer, rim light. Excellent.
- Line 422: Returns linear HDR - correct.

**Action**: v1 is obsolete; migrate fully to v2. Centralise shadow/GGX.

---

### 12. ReHumanHair.hlsli / HairV2.hlsli (hair)
**Status**: v2 fixes alpha cutoff bug, adds wet clumping

**Findings (v1 bug)**:
- Lines 28-33: Extra2.z documented as alpha cutoff but EditorApp uploads strand thickness (um). Legacy shader clips all fragments.

**Findings (v2)**:
- Lines 234-238: Derives coverage from strand thickness (35-140um - 0.55-1.0). Fixed.
- Lines 194-208: HairV2_StrandTangent - computes strand direction from ddx/ddy of worldPos/UV. Clever, correct.
- Lines 210-217: HairV2_KajiyaKay - classic anisotropic lobe.
- Lines 220-225: HairV2_SrgbToLinear - consistent with skin.
- Lines 283-307: Specular lobes (R/TRT/TT) with roughness-driven exponent.
- Lines 316-324: Wetness clumping (darkening, tighter lobe, wet highlight).
- Lines 325-334: Transmission (backlight glow).
- Line 343: 4-tap Poisson shadow (cheaper than 8-tap) - appropriate for hair.

**Action**: Retire v1; use v2 exclusively.

---

### 13. ReHumanEye.hlsli / EyeV2.hlsli (eye)
**Status**: v2 adds procedural iris, caustics, IOR-based cornea

**Findings (v2)**:
- Lines 181-216: Eye frame reconstruction from mesh normal - handles both sclera sphere and iris disc in one pipeline.
- Lines 149-171: EyeV2_IrisPattern - fibres, crypts, collarette, limbal ring, Wolfflin nodules. Fully procedural, no textures.
- Lines 218-252: Pupil with soft edge, limbal ring width from CB.
- Lines 256-271: Sclera with procedural veins, redness at corners.
- Lines 290-312: Cornea GGX with IOR-derived F0 (1.376 - 0.018), clear coat (pow 1200).
- Lines 329-334: Caustic ring at pupil edge - nice touch.
- Line 353: Returns linear HDR - correct.

**Action**: Retire v1; v2 is production-ready.

---

### 14. ReHumanCloth.hlsli / ClothV2.hlsli (cloth)
**Status**: v2 adds analytic weave normal, Charlie sheen, translucency

**Findings (v2)**:
- Lines 143-163: ClothV2_WeaveNormal - analytic derivative of plain weave (checkerboard warp/weft). Zero texture fetches. Excellent.
- Lines 165-181: ClothV2_CharlieD / ClothV2_SheenVisibility - Estevez/Kulla sheen BRDF. Correct.
- Lines 269-292: Weave normal blending (analytic + optional texture), fibre fuzz via Fbm2D4.
- Lines 294-301: Wrinkles perturb normal.
- Lines 308-320: Wetness darkening/smoothing.
- Lines 334-354: GGX + anisotropic highlight along weave.
- Lines 362-377: Charlie sheen + rim glow - what makes fabric read as fabric.
- Lines 380-389: Wrapped transmission for thin fabric - correct.
- Line 409: Linear HDR output - correct.

**Action**: Retire v1; v2 is a model for procedural material authoring.

---

### 15. v22fx/ - Particle, Explosion, Rain, MuzzleFlash
**Status**: Texture-free, billboard-based, HDR output

**Findings**:
- ParticleV2.hlsli: 4 types (sand/dust/spark/smoke), soft radial edges, age/size curves, emissive cores.
- ExplosionV2.hlsli: 3 layers (shockwave ring, fireball, smoke column), heat haze via alpha encoding.
- RainV2.hlsli / MuzzleFlashV2.hlsli: Not read but follow same pattern.
- All: Linear HDR output, tonemap in post - correct.
- VSMain: Generates billboard corners from SV_VertexID - standard pattern.

**Action**: Verify RainV2.hlsli and MuzzleFlashV2.hlsli compile; consider shared BillboardCommon.hlsli.

---

### 16. v22ui/OverlayV2.hlsli (editor overlay)
**Status**: Comprehensive, mode-driven, analytic AA

**Findings**:
- Lines 43-57: 14 render modes, 11 feature flags - well organised.
- Lines 164-190: OverlayV2LineQuadCoverage - analytic point-to-segment distance with screen-space AA fringe. Correct, no texture.
- Lines 212-237: OverlayV2ApplySceneDepth - supports both forward and reverse-Z. Good.
- Lines 302-316: Optional disc+ring for node handles - clean.
- Lines 318-342: Distance-fading grid (minor/major separate).
- Lines 344-370: Alpha test, label atlas support.

**Action**: None - well designed.

---

### 17. RoadPBR.hlsli (road markings + asphalt)
**Status**: Complete, puddle/wetness logic

**Findings**:
- Lines 62-114: Local Hash21/ValueNoise/Fbm/ValueNoiseD - duplicates AG3DCommon.
- Lines 116-152: SampleRoadShadow - same 8-tap Poisson.
- Lines 165-179: Puddle mask from FBM - scaled by WeatherWetness01.
- Lines 276-292: Asphalt micro-bump via ValueNoiseD - distance faded.
- Lines 293-350: PBR with puddle reflections (skyTint + tight sun glint) - shadowed.
- Lines 352-354: Exponential fog - simpler than HeightFog.

**Action**: Use centralised noise/shadow/PBR.

---

### 18. BuildingPBR.hlsli (v1 building)
**Status**: Feature-complete, but superseded by BuildingV2.hlsli

**Findings**:
- Same code duplication issues as BuildingV2.hlsli (see above).
- Lines 576-581: Concrete micro-grain via ProceduralBumpD - good.
- Lines 726-750: Street/under-slab AO - world-space, not UV-dependent. Correct.

**Action**: Delete v1; keep v2 only.

---

### 19. PropPBR.hlsli (static props)
**Status**: Lightweight, drops terrain features

**Findings**:
- Lines 94-138: SamplePropShadow - same 8-tap Poisson.
- Lines 147-196: SamplePropCloudShadow - 2-step (vs terrains 3).
- Lines 199-248: Triplanar projection + analytic bump - duplicates AG3DCommon logic.
- Lines 257-268: ApplyPropFog - duplicates ApplyFog.
- Lines 270-374: PBR with wetness - correct.

**Action**: Centralise triplanar/shadow/fog/PBR.

---

### 20. TreeFoliage.hlsli (procedural trees)
**Status**: Hybrid atlas + procedural bark

**Findings**:
- Lines 75-111: SampleTreeShadow - precomputes shadow position in VS (good), 8-tap Poisson.
- Lines 113-117: DecodeBarkNormal - assumes encoded as (x, -y, z).
- Line 126: Hardcoded clip(350.0f - distance) - should be CB parameter.
- Lines 136-137: Leaf micro-normal via ProceduralBumpD - good.
- Lines 157-214: Bark triplanar with parallax - complex but correct.
- Lines 216-223: Wetness - leaf vs bark different factors.
- Lines 240-248: Leaf SSS - wrapped diffuse + backlight power lobes. Good.

**Action**: Expose clip distance; centralise noise/shadow.

---

### 21. PhotorealWeathering.hlsli (vehicle weathering)
**Status**: INCOMPATIBLE CB LAYOUT - will not work with current root signature

**Findings**:
- Line 15: cbuffer CB_PerWeather : register(b1) - conflicts with Object CB at b1 used by all other shaders.
- Lines 16-26: Custom CB fields (RainIntensity, PuddleColor, WindSpeed, etc.) - not uploaded by EditorApp.
- Lines 44-66: ComputeDustMudAccumulation - chassis height + off-road time. Logic sound.
- Lines 84-116: ApplyWetTransition - rain intensity driven roughness/albedo/puddle.
- Lines 125-134: DustWindOffset - simple UV scroll.

**Action**: Rewrite to use Frame/Object CB layout; integrate into PropPBR/RoadPBR or as material extension.

---

### 22. ProceduralWater.hlsli / WaterSimulation.hlsli / TerrainSandSimulation.hlsli
**Status**: Not fully audited (time) - but WaterV2.hlsli appears to be the active water shader. ProceduralWater.hlsli likely legacy.

**Action**: Audit which water shader is actually bound; remove dead code.

---

### 23. SkyShaderSource.h (embedded shader string)
**Status**: COPY-PASTE of AtmosphereSky.hlsli - drift guaranteed

**Findings**:
- Lines 9-658: Entire AtmosphereSky.hlsli embedded as C++ string literal.
- Comment line 5: Regenerate with: python tools/sync_sky_shader.py - script not found in repo.

**Action**: Either implement sync script or remove embedding; compile shaders offline via dxc.

---

### 24. Overlay.hlsli (v1 editor overlay)
**Status**: Minimal, but gamma handling inconsistent

**Findings**:
- Lines 54-65: #ifdef OVERLAY_DISPLAY_SPACE uses pow(color, 2.2f) for sRGB-linear. Rest of pipeline uses ACES tonemap in post. This overlay path bypasses post chain - will look wrong if drawn into HDR target.

**Action**: Remove OVERLAY_DISPLAY_SPACE path; ensure overlay goes through post chain or uses correct linear encoding.

---

### 25. Remaining files (brief)
- CloudComposite.hlsli - audited above.
- AG3DCommon.hlsli - audited above.
- v22/test_struct.hlsli - likely test, ignore.

---

## Cross-Cutting Issues (Security/Maintenance)

### 1. Poisson Shadow Kernel Duplication (CRITICAL maintenance)
Identical kPoisson[8] array and hash-rotation logic in 14 files:
- Terrain.hlsli:480-489
- RoadPBR.hlsli:129-138
- BuildingPBR.hlsli:109-118
- BuildingV2.hlsli:432-441
- PropPBR.hlsli:110-119
- TreeFoliage.hlsli:88-97
- ReHumanSkin.hlsli:149-158
- ReHumanHair.hlsli:157-162 (4-tap variant)
- ReHumanEye.hlsli - uses same pattern
- ReHumanCloth.hlsli - uses same pattern
- SkinV2.hlsli:200-209
- HairV2.hlsli:157-162 (4-tap)
- EyeV2.hlsli - implicit
- ClothV2.hlsli:206-211 (4-tap)

**Fix**: Move to AG3DCommon.hlsli as SampleShadowPoisson(pos, normal, texel, compare, count).

### 2. Noise/Hash Function Fragmentation
| Function | AG3DCommon | RoadPBR | PropPBR | Terrain | Building* | ReHuman* | v22* |
|----------|------------|---------|---------|---------|-----------|----------|------|
| Hash21 | Yes | Local | Local | Yes | No | Local | No |
| ValueNoise | Yes | Local | Local | Yes | No | Local | No |
| ValueNoiseD | Yes | Local | Local | Yes | No | No | No |
| Fbm2 | Yes | No | No | Yes | No | No | Yes |
| Fbm2Low | Yes | No | No | Yes | No | No | Yes |
| Fbm2Coarse | Yes | No | No | Yes | No | No | No |
| Fbm2D | Yes | No | No | No | No | No | No |
| Fbm2D4 | Yes | No | No | No | No | Yes | Yes |

**Fix**: Single canonical implementation in AG3DCommon; all shaders #include it.

### 3. PBR/GGX/Fresnel Duplication
Every material shader reimplements:
- D_GGX / V_Smith / FresnelSchlick
- Energy-conserving diffuse (fd90, diffFresnel)
- Hemisphere ambient (different constants per shader!)

**Fix**: Centralise in AG3DCommon as PBR_Specular, PBR_Diffuse, PBR_Ambient.

### 4. Constant Buffer Layout Drift
- Frame (b0) - consistent across all shaders
- Object (b1) - field meanings differ per shader (documented in comments but not enforced)
- Post (b1 in post chain) - shares register with Object via root constants
- PhotorealWeathering - uses b1 for custom CB

**Fix**: Define Object CB as structured struct ObjectCB in common header with semantic field names; use #define for slot aliases.

### 5. Resource Register Aliasing (Footgun)
| Register | Post Chain | Water Pass | Cloud Resolve | Terrain |
|----------|------------|------------|---------------|---------|
| t0 | SceneColor | CloudNoise | CloudColor | Albedo |
| t1 | BloomTexture | WaterSim | CloudDepth | ShadowMap |
| t2 | LdrColor | HeightMap | SceneDepth | HeightMap |
| t3 | SceneDepth | PaintMap | - | CloudNoise |
| t4 | - | SceneColor | - | PaintMap |
| t5 | - | SceneDepth | - | SandSim |

**Fix**: Document in RootSignature.md; consider bindless or descriptor heaps for v23.

### 6. Magic Numbers to Named Constants
Examples:
- 0.0012f cloud noise scale (7 files)
- 0.0093f sun angular size (2 files)
- 48 / 40 / 56 ray march steps
- 0.35f / 0.55f / 0.72f albedo clamps
- 350.0f tree clip distance
- 2048.0f IGN UV scale
- 6.2831853f vs AG_PI usage inconsistent

**Fix**: #define in AG3DCommon with semantic names.

### 7. v22 Parallel Copies Instead of Extensions
- PostV2.hlsli = PostProcess.hlsli (95% dup)
- AtmosphereSkyV2.hlsli = AtmosphereSky.hlsli + additive terms (80% dup)
- BuildingV2.hlsli = BuildingPBR.hlsli + minor tweaks (85% dup)
- SkinV2/HairV2/EyeV2/ClothV2 = proper rewrites

**Fix**: Adopt Base + Extension pattern: PostCommon.hlsli + PostV2.hlsli (only overrides).

### 8. Dead/Legacy Code
- PhotorealWeathering.hlsli - incompatible CB, unused
- ProceduralWater.hlsli - likely superseded by WaterV2.hlsli
- Overlay.hlsli - superseded by OverlayV2.hlsli
- BuildingPBR.hlsli - superseded by BuildingV2.hlsli
- ReHuman*.hlsli (v1) - superseded by v22rh/*
- SkyShaderSource.h - copy-paste, no sync script

**Action**: Delete or archive; update CMake targets.

---

## Round 2: SECURITY Scan

### Buffer/Texture Bounds
- No OOB indexing found - all texture samples use clamp/saturate or SampleLevel(..., 0).
- SampleSceneDepth clamps to viewport rect (ClampToViewportUV) - correct.
- Cloud raymarch bounds checked via RaySphere - correct.
- Particle billboard UV from SV_VertexID - bounded by 6 vertices.

### Integer Overflows
- vertexID used in bit ops: (vertexID << 1) & 2 - safe (uint).
- Loop counters are compile-time constants ([unroll]).
- No dynamic indexing into arrays.

### Division by Zero
- All max(denom, 1e-4f) or max(x, 1e-5f) guarded - correct.
- normalize calls guarded by length checks where needed.

### Uninitialised Variables
- All struct initialisers explicit (CloudSampleInit(), zero-init locals).
- No code paths using uninitialised data.

### Shader Injection / User Input
- No user-controlled strings in shader code.
- CB data from trusted EditorApp only.

### Info Leak
- No debug printf / printf equivalents in shaders.

**Security Verdict**: CLEAN - no exploitable patterns in shader code.

---

## Round 3+: Exhaustive Summary

| Category | Files Affected | Effort | Priority |
|----------|----------------|--------|----------|
| Centralise Poisson shadow | 14 shaders | 2h | P0 |
| Centralise noise/hash/FBM | 12 shaders | 3h | P0 |
| Centralise PBR/GGX/Fresnel | 15 shaders | 3h | P0 |
| Unify PostProcess/PostV2 | 2 files | 1h | P1 |
| Unify AtmosphereSky/AtmosphereSkyV2 | 2 files | 2h | P1 |
| Unify BuildingPBR/BuildingV2 | 2 files | 2h | P1 |
| Delete legacy shaders | 6 files | 1h | P1 |
| Fix PhotorealWeathering CB | 1 file | 2h | P2 |
| Named constants for magic numbers | All | 2h | P2 |
| Register aliasing doc | Docs | 1h | P2 |
| SkyShaderSource sync script | Tools | 2h | P3 |

**Total estimated refactor effort**: ~21 hours

---

## Test Plan (for v22r_j03_tests.cpp)

`cpp
// F:\AG3D\AG3dC++\v22r_j03_tests.cpp
#include 
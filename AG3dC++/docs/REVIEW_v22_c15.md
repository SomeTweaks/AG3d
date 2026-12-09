# AG3D v22 RENDERER Round 2 Audit Report
Date: 2026-12-09
Auditor: AG3D audit agent
Scope: All 28 HLSL files under src/Shaders

## EXECUTIVE SUMMARY
- Total files audited: 28 HLSL files
- Critical findings: 2 (Fbm2D4 duplication, ConcreteMicroGrainNormal duplication)
- High findings: 4 (ReHumanHair Extra2.z bug, SM 6.0+ comment, CloudComposite CB duplication, legacy Overlay dual gamma)
- Medium findings: 7 (AG3DCommon gaps, hardcoded bias, cloud shadow steps, FogParams overload, SkyParams overload, Overlay dual gamma, RainV2 CSMain)
- Low/Info: 6 (ApproxEqual unused, PhotorealWeathering SM6 comment, website SM6 claim, TreeFoliage cull distance, BuildingV2 storefront threshold, determinism helpers)
- Overall: Production-ready with caveats; 2 blocking issues for SM 5.0 compliance.
## FINDINGS BY FILE (One file per section, short findings)

### 1. AtmosphereSky.hlsl (Legacy)
- CB Layout: Frame (b0) + Object (b1) matches standard
- Texture slots: t0=CloudNoiseTexture, s0=LinearSampler
- Shadow: None (sky pass draws before depth)
- SM 5.0: Clean
- AG3DCommon: Included
- Entry points: VSMain, PSMain, PSCloud
- Matrix packing: #pragma pack_matrix(row_major)
- Issues: Pow(muSun, 1024.0f) high exponent; consider clamp for precision safety (Low)

### 2. BuildingPBR.hlsl
- CB Layout: Standard Frame + Object
- Texture slots: t0=Albedo, t1=ShadowMap, t3=CloudNoiseTexture
- Samplers: s0=Linear, s1=ShadowSampler (comparison)
- Shadow: 8-tap rotated Poisson (matches Terrain/Prop/Road)
- Cloud shadow: 3-step march
- Interior mapping: Procedural 3D (slot 1 glass, slot 5 loggia)
- v22 features: Micro-grain normal (ProceduralBumpD), wetness via SkyParams.w
- Albedo clamp: White concrete ceiling at 0.72 with 0.62 floor lift
- Issues: Slot 6 AO uses UV.x in metres with 1.8m hardcoded (Medium: should be CB tunable); Extra3.w > 0.5f storefront split magic 0.5 threshold (Low)

### 3. CloudComposite.hlsl
- CB Layout: Frame (b0) + Post (b1) with viewport rect + sizes
- Texture slots: t0=CloudColor, t1=CloudDepth, t2=SceneDepth, s2=ClampSampler
- Resolve: 5-tap tent filter (center-weighted 6:1) with per-tap depth test
- Edge softening: edgeSoft = saturate((sceneDepthCenter - cloudDepth) * 2048.0f + 0.55f)
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, PSMain
- Matrix packing: OK
- Issues: postC.xy viewport min, postC.zw size duplicated in Frame CB viewportRect but different layout (Medium: deduplicate)

### 4. Overlay.hlsl (Legacy editor overlay)
- CB Layout: Standard Frame + Object
- Entry points: VSMain, PSMain (with OVERLAY_DISPLAY_SPACE define)
- Gamma handling: OVERLAY_DISPLAY_SPACE sRGB/linear split dual-path maintenance risk (Medium)
- SM 5.0: Clean, AG3DCommon included
- Matrix packing: OK
- Issues: No AA, no depth test, no hover/pulse; v22ui/OverlayV2 supersedes (Info)

### 5. PhotorealWeathering.hlsl
- NO ENTRY POINTS - header-only library
- SM 6.0+ claimed in header comment but code is SM 5.0 compatible
- Issues: Comment says Shader Model 6.0+ but uses only SM 5.0 constructs (doc bug) (Low)

### 6. ProceduralWater.hlsl (Legacy)
- CB Layout: Frame + Object + Interaction (b2)
- Texture slots: t0=CloudNoise, t1=WaterSim, t2=HeightMap, t3=PaintMap, t4=SceneColor, t5=SceneDepth
- Gerstner: 4 waves + shallow-water sim blend
- Interaction: 64 max, ripples + foam rings
- Beer-Lambert: Wavelength-dependent sigmaA
- GGX glint: a2g=0.0036f (alpha 0.06) + broad sheen
- Screen-space reflection: 10-step quadratic march
- Foam: Shoreline + crest + velocity + curvature + interaction
- Rain wetness: WeatherWetness01(SkyParams.w) + ring ripples
- Underwater: Refracted Snell window + caustics
- SM 5.0: Clean, AG3DCommon included
- Issues: stepLength = (rayEnd - rayStart) / 3.0f hardcoded 3 steps for cloud shadow (Medium: should be tunable)

### 7. PropPBR.hlsl
- CB Layout: Standard Frame + Object
- Shadow: 8-tap Poisson (matches Building/Terrain)
- Cloud shadow: 2-step (vs 3 in Building) - justified for props
- Triplanar: Weight^4 blend, skips <0.02f weight axes
- Wetness: WeatherWetness01(SkyParams.w) - albedo 0.7x, roughness 0.32, spec+0.5
- Fog: HeightFog + horizon mist
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, PSMain
- Matrix packing: OK
- Issues: Extra.z triplanar blend 0/1 switch no smooth blend (Low); specScale clamped 0..1 but multiplied by 3.0f in specular (Low)

### 8. ReHumanEye.hlsl (Legacy)
- CB Layout: Standard Frame + Object + Bones (b2, skinned)
- Texture slots: t0=Albedo, t1=ShadowMap, t2=IrisTexture, t3=ScleraTexture
- Geometry: Two submeshes (sclera sphere + iris disc) sharing pipeline
- Iris pattern: Procedural fibres/crypts/collarette/limbal ring
- Cornea: IOR-driven F0 (1.376), clear coat wetness
- Caustic: Light through pupil onto sclera
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, PSMain
- Matrix packing: OK
- Issues: Extra2.w = IOR (1.376) hardcoded in C++ upload (OK); Extra3.z = limbal ring width tunable

### 9. ReHumanCloth.hlsl (Legacy)
- CB Layout: Standard Frame + Object + Bones (b2)
- Texture slots: t0=Albedo, t1=ShadowMap, t2=WeaveNormal, t3=DetailMask
- Weave: Analytic normal (warp/weft cosine) + optional texture blend
- Charlie sheen: Estevez-Kulla + Neubelt visibility
- Translucency: Wrapped transmission through cloth
- Wetness: Darkening + smoothing + water film highlight
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, PSMain
- Matrix packing: OK
- Issues: DetailMask modulates weave visibility - editor binds white (neutral)

### 10. ReHumanHair.hlsl (Legacy)
- CB Layout: Standard Frame + Object + Bones (b2)
- Texture slots: t0=Albedo, t1=ShadowMap, t2=CardAlpha, t3=FlowNoise
- Strand tangent: Reconstructed from screen-space derivatives (no tangent attr)
- Kajiya-Kay: R (220..90 exp) + TRT (shifted) + TT (12)
- Per-strand AO: Root + density
- Wet clumping: clumpNoise + Extra3.x
- Grey/frizz: Hash-based
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, PSMain
- Matrix packing: OK
- CRITICAL: Extra2.z legacy = alpha cutoff (70) vs upload = microns (35..140) - legacy bug (High); v22rh/HairV2 fixes this

### 11. ReHumanSkin.hlsl (Legacy)
- CB Layout: Standard Frame + Object + Bones (b2)
- Texture slots: t0=Albedo, t1=ShadowMap, t2=MicroNormal, t3=DetailMask
- Micro-detail: Fbm2D4 analytic gradient (value + slope) - 1 eval vs 3 finite-diff
- Subsurface: Wrapped diffuse + Beer-Lambert per-channel (RGB mfp 1.0/0.45/0.25)
- Oil layer: Second specular lobe (roughness 0.09, F0 0.05)
- Wetness: Darkens albedo 0.72x, pores collapse 0.35x, roughness 0.04x
- Shadow: 8-tap Poisson (same kernel as Building)
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, PSMain
- Matrix packing: OK
- Issues: Fbm2D4 not in AG3DCommon (local copy) - code dup (Low); Extra2.w pore scale tunable

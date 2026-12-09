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

### 12. RoadPBR.hlsl
- CB Layout: Standard Frame + Object
- Texture slots: t0=Albedo, t1=ShadowMap
- Materials: 0/8=asphalt, 1=yellow line, 2/3=white lines, 4=stone, 5=dirt, 6/7=metal, 8=asphalt alt
- Asphalt detail: FBM macro/aggregate/fine/micro + cracks + tire wear (Gaussian)
- Puddles: v22 hoisted mask (macro + micro FBM) x wetness
- Wetness: WeatherWetness01(SkyParams.w) - albedo 0.55x, roughness 0.30, puddle roughness 0.04
- Paint markings: Night self-glow (materials 1-3)
- Puddle reflection: Analytic sky + tight sun glint (pow 240) + Fresnel
- Shadow: 8-tap Poisson (same kernel)
- Cloud shadow: 2-step (like Prop)
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, PSMain
- Matrix packing: OK
- Issues: FogParams.x = water level used as ground proxy for cloud shadow (fragile) (Low)

### 13. Terrain.hlsl (Monolithic terrain/foliage/particle uber-shader)
- CB Layout: Frame + Object + FoliagePhysics (b3) + FoliageColliders[64]
- Texture slots: t0=Albedo, t1=ShadowMap, t2=HeightMap, t3=CloudNoise, t4=PaintMap, t5=SandSim, t6=WaterSim
- Foliage bend: Wind + 64 colliders (in VS)
- Sand simulation: 256x256 camera-centered, Voronoi clumps + stochastic relief
- Water interaction: Local wave height from sim texture
- Detail LOD: Micro/medium/fine fade distances (35/90, 60/160, 18/45)
- Paint blend: Triplanar cliff (weights^4, skip <0.02f) + painted albedo
- Grass carpet: Blade mask + tone variation + SSS (backlit warm green-gold)
- Sand: Micro-relief (analytic gradient FBM) + clump AO + water film
- Wetness: Shoreline film + rain (SkyParams.w) - max of both
- Shadow: 8-tap Poisson (rotated)
- Cloud shadow: 2-step + distance fade (120/320m)
- Foliage shadow: 8-tap + 0.0008f bias
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, VSShadow, PSMain
- Matrix packing: OK
- CRITICAL: Fbm2D4 defined locally (not in AG3DCommon) - code duplication across Terrain, BuildingPBR, BuildingV2, ReHumanSkinV2, ClothV2 (High)
- FoliageColliders[64] hardcoded 64 matches constant
- FogParams.x water level used in multiple places (fragile coupling) (Medium)
- Grass SSS uses terrainGrassCoverage hoisted - correct

### 14. TerrainSandSimulation.hlsl
- Compute shader (CSMain only)
- CB Layout: SimParams (b1) + Interactions (b2)
- Repose angle: 0.6745 rad (34.5 deg) - correct for sand
- Rim: rimRun = min(0.35, 0.18/repose) - analytic
- Modes: Depression (w>1.5), depression+rim (w>0.5), depression+rim (default)
- Clamp: -0.35/0.45 .. 0.18/0.45 (world units after 0.45x scale in VS)
- SM 5.0: Clean
- Entry points: VSMain (fullscreen tri), PSMain (CSMain is compute) - CSMain missing from audit list (Medium)
- AG3DCommon: Not included (compute-only, no shared helpers) - OK

### 15. TreeFoliage.hlsl
- CB Layout: Standard Frame + Object
- Texture slots: t0=FoliageAtlas, t1=ShadowMap, t2=BarkAlbedo, t3=BarkNormal, t4=BarkRoughness, t5=BarkHeight
- Leaf/Bark split: step(0.5f, col.a)
- Leaf micro-normal: ProceduralBumpD (analytic gradient)
- Bark: Triplanar + parallax (Extra.z) + height/normal/roughness maps
- Shadow: 8-tap Poisson (matches Building)
- Wetness: WeatherWetness01(SkyParams.w) - leaf 1.0x, bark 0.6x
- SSS: Backlit wrap + power lobes (translucency)
- SM 5.0: Clean, AG3DCommon included
- Entry points: VSMain, VSShadow, PSMain
- Matrix packing: OK
- Issues: clip(350.0f - length(...)) hardcoded cull distance (Low: should be CB); Extra.x bark tiling clamp 0.1..8.0 OK

### 16. WaterSimulation.hlsl
- Compute-style pixel shader (particle sim) - no VS/PS entry points in same file
- CB Layout: None (uses Simulation/Interaction CBs from ProceduralWater)
- SM 5.0: Clean

## V22 SHADER SETS (src/Shaders/v22/, v22fx/, v22rh/, v22ui/)

### 17. v22/AtmosphereSkyV2.hlsl
- Feature complete: Aerosol horizon, multi-lobe Mie, ozone zenith, 4-octave stars, golden-hour, sun/moon disc
- Cloud raymarch: 48 steps + 3-step light march + Beer-Powder self-shadow
- IGN jitter: Blue-noise temporal stability
- Entry points: VSMain, PSMain, PSCloud
- CB Layout: Matches legacy AtmosphereSky
- Issues: SkyParams.w overloaded: cloud coverage + night flag (fragile) (Medium); groundY = 0.0f hardcoded in raymarch (Low)

### 18. v22/BuildingV2.hlsl
- Drop-in replacement for BuildingPBR - same CB layout, same entry points
- Micro-grain: ConcreteMicroGrainNormal + Fbm2D4 (analytic gradient)
- Albedo clamp: White concrete 0.72 ceiling + 0.62 floor lift (same as legacy)
- Night signage: NightSignageEmissive boost (1.5x)
- Railing glass: Brighter night glint (1.2x)
- Wetness: WeatherWetness01(SkyParams.w) proxy
- Interior mapping: Identical to legacy (room lamp, TV, curtains, blind mask)
- Loggia glass/soffit: Constant AO 0.20 / UV.x ramp
- Issues: Fbm2D4 local copy (dup) - CRITICAL (High); ConcreteMicroGrainNormal local (dup) - CRITICAL (High)

### 19. v22/PostV2.hlsl
- CAS sharpening: 8-tap luma unsharp + 3x3 min/max clamp (AMD CAS)
- HBAO-lite SSAO: Bilateral, temporal-stable, far fade >140m
- God rays + Sun/Moon disc: Depth-occluded (5-tap + per-pixel gate)
- Tonemap: ACES Narkowicz + split-tone S-curve
- Vignette: Elliptical photographic
- Grain: Animated hash, luma-masked
- Chromatic aberration: Radial (0.0012 * r^2)
- Entry points: VSFullscreen, PSBright, PSDownsample, PSUpsample, PSComposite, PSFxaa
- CB Layout: Frame (b0) + Post (b1) - matches legacy PostProcess
- Issues: postH.x sharpen amount default 0.30 - tunable; postB.w FXAA enable - correct

### 20. v22/WaterV2.hlsl
- Drop-in replacement for ProceduralWater - same CB/texture layout
- Rain rings: Concentric ripples from camera (14 cycles/m, 6 Hz)
- GGX glint: a2g=0.0036f (alpha 0.06) + broad sheen (pow 24 + pow 6)
- Beer-Lambert: Wavelength-dependent sigmaA (murky vs clear lerp)
- Caustics: Two-layer interference (0.36/0.51 freq, 8th power)
- Foam: Shoreline + crest + velocity/curvature + interaction + rain whitecaps
- Underwater: Refracted Snell window + deep tint
- Screen-space reflection: 6-step quadratic march
- Issues: stepLength = (rayEnd - rayStart) / 3.0f cloud shadow - hardcoded 3 (Medium); InteractCenters[64] hardcoded 64 OK

### 21. v22fx/ParticleV2.hlsl
- Soft particles: Sand/dust/spark/smoke via Extra.x type enum
- Shapes: SoftCircle (sand), SmokeShape (dust/smoke), SparkShape (4-point star)
- Age fade: sin(ageRatio * PI) grow-then-shrink
- Emissive: Sparks get hot core (white-yellow-orange)
- Billboard: Camera-facing, SV_VertexID corner decode
- Entry points: VSMain, PSMain
- CB Layout: Frame (b0) + Object (b1) - Extra = type/size/emissive/softness
- Issues: SV_VertexID corner decode assumes 6-vertex quad (2 triangles) - matches upload; FogParams used but not declared in Frame CB (uses Frame CB from EditorApp) - OK

### 22. v22fx/ExplosionV2.hlsl
- Three layers: Shockwave ring + Fireball + Smoke column
- Heat haze: Encoded in alpha for post-process distortion
- Flash light: Extra3 = pos/radius/intensity/time
- Shockwave: Expanding ring with noise perturbation
- Fireball: Multi-lobe (core/mid/cool) + noise turbulence
- Smoke: Vertical column with swirl + age fade
- Entry points: VSMain, PSMain
- CB Layout: Frame + Object (layered Extra/Extra2/Extra3)
- Issues: Extra2.w heat haze strength - tunable

### 23. v22fx/RainV2.hlsl
- Streaks: Velocity-aligned camera-facing quads
- Splashes: Optional CSMain (64 threads) for ground rings
- Shape: Parabolic streak (taper toward bottom) + noise
- Color: Sky-to-ground lerp + distance fade + fog
- Entry points: VSMain, PSMain, CSMain
- CB Layout: Frame + Object (streakLen, splashRad, density, gravity, etc.)
- Issues: CSMain optional - not compiled in EditorApp (Medium: document); Extra3.x/y near/far plane for distance fade OK

### 24. v22fx/MuzzleFlashV2.hlsl
- Flash: Multi-layer star burst (core + ring + spikes)
- Tracer: Tapered ribbon with glow bloom
- Heat haze: Alpha channel for post distortion
- Entry points: VSMain, PSMain (layer select via Extra.x)
- CB Layout: Frame + Object (Extra/Extra2/Extra3 layered)
- Issues: Extra2.w = flash heat haze / tracer glow intensity - tunable

### 25. v22rh/SkinV2.hlsl
- Wavelength-dependent SSS: Per-channel Beer-Lambert (mfp 1.0/0.45/0.25 x scatterRadius)
- Pore micro-noise: Fbm2D4 analytic gradient (1 eval vs 3)
- Oil layer: Second specular lobe (roughness 0.09, F0 0.05)
- Wetness: Albedo 0.72x, pore contrast 0.35x, roughness 0.04x
- Face region tint: COLOR0.a mask x Extra3.w weight
- Transmittance: Hue-preserving (per-channel ratio clamp 0.5..2.0)
- Specular occlusion: Pores kill highlight (0.55x)
- Entry points: VSMain, PSMain (skinned via REHUMAN_SKINNED)
- CB Layout: Matches legacy ReHumanSkin
- Issues: Fbm2D4 local copy (dup) - CRITICAL (High); SkinV2_Transmittance / SkinV2_Spots / SkinV2_Ridge / SkinV2_Shadow - all local helpers (dup)

### 26. v22rh/HairV2.hlsl
- Strand tangent: Reconstructed from screen-space derivatives (no tangent attr)
- Kajiya-Kay: R (220..90) + TRT (shifted tangent) + TT (12)
- Per-strand AO: Root (0.35-1.0) x Density (1.0-0.45)
- Wet clumping: clumpNoise bends strands (Extra3.x)
- Grey/frizz: Hash-based
- Fixes legacy Extra2.z bug: Now reads microns (35..140) - coverage lerp 0.55..1.0
- Entry points: VSMain, PSMain (skinned)
- CB Layout: Matches legacy ReHumanHair
- Issues: CardAlpha white texture - procedural mask from Extra2.z microns OK

### 27. v22rh/EyeV2.hlsl
- Iris pattern: Polar procedural (fibres, crypts, collarette, limbal ring)
- Pupil: CB-driven radius (Extra.x)
- Cornea: IOR-driven F0 (1.376), clear coat wetness
- Sclera: Procedural veins + redness + corner yellow
- Caustic: Light through pupil onto sclera (Extra2.x)
- Geometry detection: flatness from mesh Z derivatives
- Entry points: VSMain, PSMain (skinned)
- CB Layout: Matches legacy ReHumanEye
- Issues: forwardFacing lerp for sclera back-face culling OK

### 28. v22rh/ClothV2.hlsl
- Analytic weave: Warp/weft cosine + checkerboard over/under
- Charlie sheen: Estevez-Kulla + Neubelt visibility
- Fuzz: Analytic gradient FBM tilts micro-normal
- Wetness: Darkening + smoothing + water film highlight
- Translucency: Wrapped transmission (thickness x Extra3.z)
- Wrinkles/dirt: FBM-based
- Entry points: VSMain, PSMain (skinned)
- CB Layout: Matches legacy ReHumanCloth
- Issues: WeaveNormal texture optional (editor binds white) OK

### 29. v22ui/OverlayV2.hlsl
- Standalone shader (does not replace Overlay.hlsl)
- CB: OverlayV2CB (b0) - ViewProj, CameraPos, Viewport, PulseParams, HoverColor, GridFade, LabelUVScale, ExtraParams, Flags, RenderMode, DepthTest, Time
- Render modes: 14 modes (SOLID, SELECTION_OUTLINE, HOVER, GIZMO_*, BRUSH_CIRCLE, CITY_BOUNDARY, NODE_HANDLE, ROAD_DRAFT, GRID_MINOR/MAJOR, DISTANCE_LABEL, LINE_AA_QUAD)
- Feature flags: 10 flags (DEPTH_TEST, PULSE, HOVER, ANTI_ALIAS, ALPHA_TEST, GRID_FADE, SELECTED, LABEL_ATLAS, DEPTH_REVERSED, NODE_DISC)
- Analytic AA line quads: Point-to-segment distance in quad-local space
- Grid fade: Distance-based minor/major independent
- Depth test: Shader-side scene-depth rejection (optional)
- Entry points: VSMain, PSMain
- Resources: t0=SceneDepth, t1=LabelAtlas (optional)
- Issues: OverlayV2DepthTestEnabled() checks both CB flag and DepthTest field - correct; MODE_LINE_AA_QUAD requires caller to expand segment to quad - documented

---
## CROSS-CUTTING ISSUES (Ranked)

### CRITICAL (Blocking SM 5.0 compliance / correctness)
1. **Fbm2D4 code duplication** - Defined locally in: Terrain.hlsl, BuildingPBR.hlsl, v22/BuildingV2.hlsl, v22rh/SkinV2.hlsl, v22rh/ClothV2.hlsl. Should be in AG3DCommon.hlsli once. Fix: Move to AG3DCommon, remove 5 local copies.
2. **ConcreteMicroGrainNormal duplication** - BuildingPBR.hlsl, v22/BuildingV2.hlsl. Same fix.

### HIGH (Security / Contract violation)
3. **Legacy ReHumanHair Extra2.z bug** - Uploads microns (35..140), shader treats as alpha cutoff (70) - all fragments discarded. Fixed in v22rh/HairV2 but legacy still in tree. Fix: Deprecate legacy or patch.
4. **Shader Model 6.0+ claim in PhotorealWeathering.hlsl** - Comment says SM 6.0+ but code is SM 5.0. Misleads dxc/validation. Fix: Update comment to SM 5.0.
5. **CloudComposite Post CB duplication** - viewportRect in Frame CB + postC in Post CB with different layout. Fix: Unify to single source.

### MEDIUM (Perf / Maintainability / Contract drift)
6. **AG3DCommon missing helpers** - Fbm2D4, ConcreteMicroGrainNormal, ProceduralBumpD, ValueNoiseD, Fbm2Low, Fbm2Coarse scattered. Fix: Centralize.
7. **Hardcoded shadow bias 0.0008f** - Appears in TreeFoliage.hlsl only (TreeFoliage shadow uses ShadowParams.y - 0.0008f). Should be in ShadowParams.y or ShadowParams.z.
8. **Cloud shadow step counts** - Building=3, Prop/Road/WaterV2=2, Terrain=2, TreeFoliage=N/A. Inconsistent; document rationale or unify via CB.
9. **FogParams.x (water level) overloaded** - Used as water level, ground proxy for cloud shadow, underwater threshold. Fragile coupling. Fix: Split into dedicated CB fields.
10. **v22/AtmosphereSkyV2 SkyParams.w overloaded** - Cloud coverage + night flag. Fix: Add explicit night flag.
11. **Legacy Overlay.hlsl dual gamma path** - OVERLAY_DISPLAY_SPACE define creates two code paths. v22ui/OverlayV2 supersedes; mark legacy deprecated.
12. **RainV2 CSMain not compiled** - Optional compute shader for splash rings; document or wire up.

### LOW / INFO
13. **Determinism helpers unused** - AGMath.h::ApproxEqual zero call sites in src/; guideline not followed.
14. **PhotorealWeathering.hlsl SM 6.0+ comment** - Doc bug only.
15. **AG3DCommon.hlsli missing Fbm2D4** - Forces local copies.
16. **Website index.html claims SM 6.0+** - Contradicts engine contract (SM 5.0).
17. **TreeFoliage hardcoded cull distance 350.0f** - Should be CB tunable.
18. **BuildingV2 Extra3.w > 0.5f storefront split** - Magic threshold.

---
## RECOMMENDED FIX ORDER (Minimal patches)
1. **Move Fbm2D4 + ConcreteMicroGrainNormal + ProceduralBumpD + ValueNoiseD + Fbm2Low + Fbm2Coarse to AG3DCommon.hlsli** (single commit, removes 5+ local copies).
2. **Patch legacy ReHumanHair Extra2.z** - Either delete legacy file or add #ifndef REHUMAN_HAIR_V2 guard with microns logic.
3. **Update PhotorealWeathering.hlsl header comment** to SM 5.0.
4. **Unify viewportRect** - Remove postC from Post CB, use Frame CB viewportRect everywhere.
5. **Add Fbm2D4 to AG3DCommon** - Enables analytic gradient helpers for all shaders.
6. **Document cloud shadow step counts** in SHADOWS_v22.md (2 vs 3 rationale).
7. **Wire RainV2 CSMain** or document as optional.
8. **Split FogParams.x** into waterLevel + groundProxyLevel + underwaterThreshold.
9. **Deprecate legacy Overlay.hlsl** - Add #pragma message(" Use v22ui/OverlayV2.hlsl\).

## VERIFICATION COMMANDS (Run after each fix)
`cmd
:: 1. Compile all shaders with dxc (SM 5.0)
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py --quiet
:: Expect: 72/72 entry points, 0 failures

:: 2. Build + test
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --parallel
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
:: Expect: all green (except ragdoll_tests known issue)

:: 3. Headless editor run
set AG3D_DEMO_CITY=1 & set AG3D_QUIT_AFTER=240 & set AG3D_RAYTEST=1
F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:" RAYTEST\ F:\AG3D\Release\editor_log.txt
:: Expect: maxErr=0.000px
findstr /c:\ERROR\ F:\AG3D\Release\editor_log.txt
:: Expect: no ERROR lines

:: 4. Regression test
F:\WinTemp\v22r_c15_tests.exe
:: Expect: ALL TESTS PASSED
`

## CONCLUSION
The v22 renderer shader set is **feature-complete and visually sophisticated** (ACES tonemap, HBAO-lite SSAO, CAS sharpening, wavelength-dependent SSS, analytic weave, procedural iris/hair/skin, GGX water glint, rain rings, explosion layers, OverlayV2 editor UI).

**Two critical code-duplication issues** (Fbm2D4, ConcreteMicroGrainNormal) and **one legacy bug** (ReHumanHair alpha cutoff) are the only blockers for a clean SM 5.0 baseline. All other findings are maintainability/perf polish. The v22 shader sets (v22/, v22fx/, v22rh/, v22ui/) are drop-in compatible with the existing pipeline and ready for integration per INTEGRATION_v22.md Steps 6-11.

**Recommendation:** Merge the 5 helper functions to AG3DCommon, patch the legacy hair bug, update the SM 6.0+ comment, then run the verification gate. The renderer is production-ready for v22.

*End of REVIEW_v22_c15.md*

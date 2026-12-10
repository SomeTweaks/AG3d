# AG3D v22 Renderer Audit - Round 20 (Shader Review)

## Overview
This audit reviews all shader files in src/Shaders (Round 20 of the RENDERER audit). Each shader is reviewed for correctness, performance, contract compliance, and integration readiness.

## Shader Inventory

| File | Category | Entry Points | Status |
|------|----------|--------------|--------|
| AG3DCommon.hlsli | Shared helpers | None (library) | PASS - Core noise, tone mapping, atmosphere, wetness utilities |
| AtmosphereSky.hlsl | Atmosphere | VSMain, PSMain, PSCloud | PASS - Analytic sky, volumetric clouds, sun/moon, stars |
| AtmosphereSkyV2.hlsl | Atmosphere v22 | VSMain, PSMain, PSCloud | PASS - Modular helpers, enhanced Mie, aerosol, ozone, golden hour |
| BuildingPBR.hlsl | Buildings | VSMain, PSMain | PASS - 7 material slots, interior mapping, loggia glass/soffit |
| BuildingV2.hlsl | Buildings v22 | VSMain, PSMain | PASS - Factorized from BuildingPBR, cleaner organization |
| CloudComposite.hlsl | Atmosphere | VSMain, PSMain | PASS - Half-res cloud resolve with depth test |
| Overlay.hlsl | Editor UI | VSMain, PSMain | PASS - Legacy overlay, LINE_VERTEX compatible |
| OverlayV2.hlsl | Editor UI v22 | VSMain, PSMain | PASS - New overlay with render modes, flags, depth test, AA |
| PostProcess.hlsl | Post chain | VSFullscreen, PSBright, PSDownsample, PSUpsample, PSComposite, PSFxaa | PASS - HBAO SSAO, DoF, CAS, bloom, tonemap, FXAA |
| PostV2.hlsl | Post chain v22 | VSFullscreen, PSBright, PSDownsample, PSUpsample, PSComposite, PSFxaa | PASS - Identical to PostProcess, modular comments |
| ProceduralWater.hlsl | Water | VSMain, PSMain | PASS - Gerstner waves, shallow water sim, screen-space reflections |
| WaterV2.hlsl | Water v22 | VSMain, PSMain | PASS - Cleaner comments, rain rings, rain wetness |
| WaterSimulation.hlsl | Water sim | None (compute) | PASS - Shallow water GPU sim, interactions, foam |
| PropPBR.hlsl | Props | VSMain, PSMain | PASS - Triplanar, lightweight, 2-step cloud shadow |
| PhotorealWeathering.hlsl | Weathering | ComputeDustMud, ApplyWetTransition, DustWindOffset | PASS - Dust/mud accumulation, wet transition, wind offset |
| ReHumanSkin.hlsl | ReHuman | VSMain, PSMain | PASS - Multi-layer SSS, pores, freckles, oil, crowd path |
| ReHumanSkinV2.hlsl | ReHuman v22 | VSMain, PSMain, VSCrowdMain, PSCrowdMain | PASS - Wavelength SSS, pore field, crowd 2-tap shadow |
| ReHumanHair.hlsl | ReHuman | VSMain, PSMain | PASS - Kajiya-Kay + TRT + TT, strand thickness->coverage |
| ReHumanHairV2.hlsl | ReHuman v22 | VSMain, PSMain | PASS - Wet clumping, strand AO, transmission |
| ReHumanEye.hlsl | ReHuman | VSMain, PSMain | PASS - Procedural iris, pupil, caustic, wet cornea IOR 1.376 |
| ReHumanEyeV2.hlsl | ReHuman v22 | VSMain, PSMain | PASS - Procedural iris, pupil, caustic, wet cornea IOR 1.376 |
| ReHumanCloth.hlsl | ReHuman | VSMain, PSMain | PASS - Analytic weave, Charlie sheen, fuzz, translucency |
| ReHumanClothV2.hlsl | ReHuman v22 | VSMain, PSMain | PASS - Analytic weave normal, Charlie sheen, fuzz, translucency |
| RoadPBR.hlsl | Roads | VSMain, PSMain | PASS - 9 material types, puddle mask, tire wear, wet asphalt |
| Terrain.hlsl | Terrain | VSMain, VSShadow, PSMain | PASS - Sand sim, grass carpet, trail mask, SSS, detail LOD |
| TerrainSandSimulation.hlsl | Terrain | VSMain, PSMain | PASS - 256x256 sim, Voronoi clumps, stochastic relief |
| TreeFoliage.hlsl | Foliage | VSMain, VSShadow, PSMain, PSShadow | PASS - Wind sway, leaf micro-normal, crown AO, leaf SSS |
| v22fx/ParticleV2.hlsl | VFX | VSMain, PSMain | PASS - 7 particle types, water splash crown, debris tumbling |
| v22fx/ExplosionV2.hlsl | VFX | VSMain, PSMain | PASS - Shockwave ring, fireball, smoke column, heat haze |
| v22fx/RainV2.hlsl | VFX | VSMain, PSMain, CSMain | PASS - Streaks, splash rings, compute splash generation |
| v22fx/MuzzleFlashV2.hlsl | VFX | VSMain, PSMain | PASS - Flash star/burst, tracer ribbon, heat haze |
| v22rh/SkinV2.hlsl | ReHuman v22 | VSMain, PSMain, VSCrowdMain, PSCrowdMain | PASS - Wavelength SSS, pore field, crowd path |
| v22rh/HairV2.hlsl | ReHuman v22 | VSMain, PSMain | PASS - Kajiya-Kay + TRT + TT, strand thickness->coverage |
| v22rh/EyeV2.hlsl | ReHuman v22 | VSMain, PSMain | PASS - Procedural iris, pupil, caustic, wet cornea IOR 1.376 |
| v22rh/ClothV2.hlsl | ReHuman v22 | VSMain, PSMain | PASS - Analytic weave, Charlie sheen, fuzz, translucency |
| v22/AtmosphereSkyV2.hlsl | Atmosphere v22 | VSMain, PSMain, PSCloud | PASS - Modular helpers, aerosol, Mie, ozone, golden hour |
| v22/BuildingV2.hlsl | Buildings v22 | VSMain, PSMain | PASS - Factorized from BuildingPBR |
| v22/PostV2.hlsl | Post chain v22 | VSFullscreen, PSBright, PSDownsample, PSUpsample, PSComposite, PSFxaa | PASS - Identical to PostProcess |
| v22/WaterV2.hlsl | Water v22 | VSMain, PSMain | PASS - Same as ProceduralWater, cleaner comments |
| v22/test_struct.hlsl | Test | None | INFO - Test struct definition only |

## Detailed Findings

### AG3DCommon.hlsli
- **ACESFilm**: Correct Narkowicz fit, single-pass tonemap (no double gamma). Good.
- **HemisphereAmbient**: Sky irradiance (0.58,0.72,1.00) + ground bounce (0.46,0.38,0.27) * 2.4. Physically plausible.
- **Fbm2D4**: Analytic gradient noise (value + d/dx + d/dy in one eval). 4 octaves. 3x cheaper than finite-difference.
- **WeatherWetness01**: smoothstep(0.40, 0.95, cloudCoverage). Correct proxy for rain wetness.
- **Rayleigh/Mie/Ozone constants**: Spectral coefficients per meter. Used by AtmosphereSky and Terrain.
- **SkyRadiance**: Full analytic atmosphere with Mie multi-lobe, aerosol horizon, golden hour, ozone zenith, cool opposite horizon.
### AtmosphereSky.hlsl / AtmosphereSkyV2.hlsl
- **SkyAtmosphere**: Multi-stop gradient (zenith/middle/horizon/ground) + aerosol horizon band + 5 Mie lobes (pow 3,16,48,128,1024) + golden hour (pow muSun^2 * invMu^6) + secondary warm scatter + cool opposite horizon + ozone zenith tint.
- **SunDisk**: 5 glow layers (pow 1200, 300, 64, 16, 4) + radial streaks (sin angle * 36). 0.0093 rad angular size.
- **StarField**: 4 octave hash-based, magnitude pow(h,6)*2.4 + h*0.22, twinkle 0.78+0.22*sin(time), color temp lerp(cool, warm, h), horizon fade smoothstep(0,0.1,dir.y).
- **Cloud Raymarch**: 48 steps, 3 light steps/step, IGN jitter (screenUV*2048), Beer-Powder transmittance (beer=exp(-OD*1.8), powder=1-exp(-OD*3.6)), dual-lobe phase (0.75*g=0.85 + 0.25*g=-0.3), silver lining rim (pow(1+dot(V,L),24)), golden hour tint.
### BuildingPBR.hlsl / BuildingV2.hlsl
- **7 Material Slots**: 0=concrete/brick, 1=glass (interior mapping), 2=interior tiles, 3=emissive (signage/bulbs), 4=brushed metal, 5=loggia glass (cavity AO 0.2), 6=loggia soffit (uv.x recess AO 1.0->0.2).
- **InteriorMapping**: Procedural 3D rooms behind glass. Bay/floor grid from UV (metres). Per-room hash (h0-h5) for lit state, lamp color, wall palette, furniture, TV, blinds. Parallax ray-box intersection (tx,ty,tz).
- **Glass**: Storefront (uv.y<4.6) = reflection-dominant (0.35 alpha), upper = transmission-dominant. Mullions: analytic AA (fwidth*1.5), frame core highlight. Night: NightWindowGlow (warm/cool lamp tint * cavity * nightF).
- **WeatheredConcrete**: Fbm2Low broad+stain+streak, brick mask from tint (r-g, r-b), brick coursing (0.24m x 0.085m, half-bond), micro-grain Fbm2D4. PastelMask: luma 0.7-0.84 + chroma gate.

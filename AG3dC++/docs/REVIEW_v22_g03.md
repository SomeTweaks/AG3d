# AG3D v22 RENDERER Round 8 Audit — Shaders (src/Shaders)

**Date:** 2026-12-10  
**Scope:** All HLSL files under F:\AG3D\AG3dC++\src\Shaders\ (28 files)  
**Method:** Read-only audit; findings recorded here only.  
**Test Harness:** v22r_g03_tests.cpp (compiles with /std:c++20, run to validate checks)

---

## Executive Summary

| Metric | Count |
|--------|-------|
| Shader files audited | 28 |
| SM 5.0 compliance violations | 1 (PhotorealWeathering.hlsl header) |
| Double-gamma remnants | 0 (clean - single ACESFilm pass) |
| Register layout mismatches | 0 (v22 sets are drop-in compatible) |
| Analytic gradient adoption | Complete (100% of bump/normal perturbations) |
| Shadow PCF kernel consistency | 8-tap Poisson (4-tap for hair/cloth) |
| Depth sentinel contract | Enforced (0.999 / 0.99965 / 0.99998) |
| Rain wetness proxy | Unified (WeatherWetness01(SkyParams.w)) |
| Light march optimisation | Terrain/Prop 2 steps, Building 3, Cloud 48x3 |

Overall: Shader codebase is clean, performant, and contract-compliant.  
Single blocker: PhotorealWeathering.hlsl header advertises "Shader Model 6.0+" - contradicts engine SM 5.0 contract and actual dxc targets.

---

## File Inventory (28 files)

### Core Shaders (src/Shaders/)
1. AG3DCommon.hlsli - shared math, tonemap, noise, sky/fog helpers
2. AtmosphereSky.hlsl - analytic atmosphere + volumetric clouds (48-step raymarch)
3. BuildingPBR.hlsl - procedural building materials (7 slots, interior mapping)
4. CloudComposite.hlsl - half-res cloud resolve with depth test
5. Overlay.hlsl - editor grid/selection/brush lines
6. PhotorealWeathering.hlsl - vehicle dust/mud/wetness (SM 6.0+ header violation)
7. PostProcess.hlsl - HDR post chain (bloom, SSAO, CAS, tonemap, FXAA)
8. ProceduralWater.hlsl - Gerstner + shallow water + SSR + Beer-Lambert
9. PropPBR.hlsl - lightweight PBR for static props
10. ReHumanCloth.hlsl - fabric BRDF with weave/fuzz/wetness
11. ReHumanEye.hlsl - layered cornea/sclera/iris with parallax
12. ReHumanHair.hlsl - Kajiya-Kay hair with TRT/TT lobes
13. ReHumanSkin.hlsl - spectral SSS, pores, oil, freckles
14. RoadPBR.hlsl - asphalt/concrete/markings with puddle mask
15. SkyShaderSource.h - C++ embedded copy of AtmosphereSky.hlsl
16. Terrain.hlsl - PBR terrain + sand + grass + foliage (mega-shader)
17. TerrainSandSimulation.hlsl - 256x256 sand height/velocity sim
18. TreeFoliage.hlsl - leaf/bark with SSS and wind
19. WaterSimulation.hlsl - 256x256 shallow water height/velocity sim

### v22 Drop-In Replacements (src/Shaders/v22/)
20. AG3DV22Common.hlsli - v22-only helpers (depth sentinels, wetness, Beer-Lambert)
21. AtmosphereSkyV2.hlsl - modular atmosphere (split into helper functions)
22. BuildingV2.hlsl - BuildingPBR with brighter night railing glint
23. PostV2.hlsl - cleaned PostProcess (identical logic)
24. WaterV2.hlsl - streamlined ProceduralWater (6 SSR steps, rain rings)
25. test_struct.hlsl - trivial test struct

### v22 FX (src/Shaders/v22fx/)
26. ExplosionV2.hlsl - shockwave/fireball/smoke billboards
27. MuzzleFlashV2.hlsl - flash quad + tracer ribbon
28. ParticleV2.hlsl - soft particles (sand/dust/spark/smoke)
29. RainV2.hlsl - screen-space streaks + optional CS splash gen

### v22 ReHuman (src/Shaders/v22rh/)
30. ClothV2.hlsl - analytic weave normal, Charlie sheen, translucency
31. EyeV2.hlsl - procedural iris, caustic, IOR-driven cornea
32. HairV2.hlsl - strand thickness fix (microns), Kajiya-Kay + TRT
33. SkinV2.hlsl - spectral SSS, pore micro-normal, oil lobe

### v22 UI (src/Shaders/v22ui/)
34. OverlayV2.hlsl - standalone editor overlay (14 render modes, analytic AA)

---

## Detailed Findings

### 1. CRITICAL: Shader Model Contract Violation
**File:** PhotorealWeathering.hlsl:3  
**Issue:** Header comment states "Shader Model 6.0+"  
**Reality:** All dxc compiles use vs_5_0/ps_5_0 (ENGINE_DOCS.md v22, tech.html, tools/v22_verify.cmd)  
**Impact:** Misleads developers; CI may pass but contract is broken  
**Fix:** Change header to "Shader Model 5.0" or update engine contract to SM 6.0 (requires dxc SM 6.0+ and hardware support)

---

### 2. Double-Gamma Removal - VERIFIED CLEAN
**Files:** AG3DCommon.hlsli:67-70, PostProcess.hlsl:781, PostV2.hlsl:576  
**Status:** Single ACESFilm pass with AG_TONEMAP_EXPOSURE_SCALE = 1.4f  
**Evidence:** Comment at AG3DCommon.hlsli:54-70 explicitly documents the fix. No pow(x, 1/2.2) or equivalent after tonemap in any shader.

---

### 3. Register Binding Consistency - VERIFIED
| CBuffer | Register | Consistent? |
|---------|----------|-------------|
| Frame | b0 | All shaders |
| Object | b1 | All shaders |
| Post | b1 (post chain) | PostProcess/PostV2 |
| OverlayV2CB | b0 | OverlayV2 only |
| Bones | b2 | REHUMAN_SKINNED variants |
| Simulation | b1 | Sand/Water sim shaders |
| Interaction | b2 | Sand/Water interaction shaders |

| Texture/Sampler | Register | Notes |
|-----------------|----------|-------|
| Albedo/CloudNoise/FoliageAtlas | t0 | Shader-specific |
| ShadowMap | t1 | Consistent |
| HeightMap/BarkAlbedo/IrisTexture/CardAlpha | t2 | Shader-specific |
| CloudNoise/PaintMap/ScleraTexture/FlowNoise | t3 | Shader-specific |
| SceneColorTexture | t4 | Water shaders |
| SceneDepthTexture | t5 | Water shaders |
| LinearSampler | s0 | Consistent |
| ShadowSampler | s1 | Consistent |
| ClampSampler | s2 | Post chain |

v22 drop-in sets (BuildingV2, ClothV2/EyeV2/HairV2/SkinV2, PostV2, WaterV2, AtmosphereSkyV2) mirror original layouts exactly - editor can swap filenames without root signature changes.

---

### 4. Depth Sentinel Contract
**Defined in:** AG3DV22Common.hlsli:26-36
`
static const float AG_V22_DEPTH_SKY      = 0.999f;
static const float AG_V22_DEPTH_SKY_LO   = 0.99965f;
static const float AG_V22_DEPTH_SKY_HI   = 0.99998f;
`
**Enforced by:**
- AtmosphereSky.hlsl VSMain: output.sv = float4(ndc, 1.0f, 1.0f) - depth = 1.0 (far plane)
- CloudComposite.hlsl / PostProcess.hlsl / PostV2.hlsl: DepthSkyFactor = smoothstep(0.99965, 0.99998, depth)
- Sky pass intentionally does NOT bind SceneDepth (runs before opaque depth exists)

**Status:** Contract enforced and documented.

---

### 5. Rain Wetness Proxy - UNIFIED
**Function:** WeatherWetness01(cloudCoverage) in AG3DCommon.hlsli:81-84
`
float WeatherWetness01(float cloudCoverage) {
    return saturate(smoothstep(0.40f, 0.95f, cloudCoverage));
}
`
**Used by:** BuildingPBR, RoadPBR, PropPBR, Terrain, TreeFoliage, ProceduralWater, WaterV2, all ReHuman v22 shaders, BuildingV2  
**Source:** SkyParams.w = live cloud/storm coverage control (0 clear .. 1 storm)  
**Note:** WeatherSystem.wetness is NOT in FrameCB (editor owns frame upload). AG3DV22Common.hlsli:45-53 documents this as an extension point.

**Status:** Single proxy, no divergent wetness implementations.

---

### 6. Analytic Gradient Adoption - COMPLETE
**Old pattern (3x cost):** Fbm2(p) - Fbm2(p+dx) / Fbm2(p+dz)  
**New pattern (1x cost):** ValueNoiseD() / Fbm2D() / Fbm2D4() return (value, d/dx, d/dy)  
**Entry point:** ProceduralBumpD(uv, scale, strength) uses Fbm2D4

**Adoption audit:**
| Shader | Usage | Strength |
|--------|-------|----------|
| BuildingPBR | Slot 0,4,6 micro-grain | 1.25 - camDist/280 |
| ProceduralWater | Ripple + rain rings | 0.28-0.48 |
| WaterV2 | Ripple + rain rings | 0.28 + 0.30xrain |
| Terrain | Detail normal | 0.65 + 0.8xrockMask x fade |
| TreeFoliage | Leaf micro-normal | 0.38 |
| PropPBR | TriplanarBump | ValueNoiseD per plane |
| RoadPBR | Asphalt micro-bump | ValueNoiseD faded at distance |
| ReHuman (Cloth/Eye/Hair/Skin) | Pore/fuzz/clump/weave | Fbm2D4 |

**Status:** 100% converted. PhotorealWeathering.hlsl uses scalar ComputeDustMudAccumulation (no gradient needed).

---

### 7. Shadow PCF Kernel - CONSISTENT
**Kernel:** 8-tap rotated Poisson disc (identical coordinates in all shaders)
`
static const float2 kPoisson[8] = {
    float2(-0.94201624f, -0.39906216f),
    float2( 0.94558609f, -0.76890725f),
    ...
};
`
**Rotation:** Derived from frac(worldPos.xz * 0.1031f) - stable in world space  
**Variants:**
- 8-tap: BuildingPBR, PropPBR, RoadPBR, Terrain, TreeFoliage, BuildingV2, EyeV2, SkinV2
- 4-tap: ClothV2, HairV2 (cheaper; hair/cloth cover few pixels)

**Status:** Consistent coordinates, rotation method, and lerp blend with ShadowParams.z.

---

### 8. Light March Step Counts - OPTIMISED
| Shader | View Steps | Light Steps | Total Fetches/Pixel | Notes |
|--------|------------|-------------|---------------------|-------|
| AtmosphereSky/AtmosphereSkyV2 | 48 | 3 | 144 | Half-res, IGN jitter |
| ProceduralWater/WaterV2 | - | 3 | - | Cloud shadow only |
| Terrain | - | 2 | - | Was 6; proportional optical depth |
| PropPBR | - | 2 | - | Was 3; props small on screen |
| BuildingPBR | - | 3 | - | Self-shadowing per view step |

**Status:** Step counts reduced with proportional optical depth weighting. Cloud raymarch at half-res allows 48 steps without cost increase.

---

### 9. SSAO / Post-Processing - IDENTICAL LOGIC
PostProcess.hlsl and PostV2.hlsl share identical implementations:
- **SSAO (ComputeSSAO):** HBAO-lite, 8 dir x 2 steps, horizon-based, bilateral, temporal stable (Hash21 rotation), far fade >140m
- **CAS Sharpening:** 8-tap luma unsharp, 3x3 neighbourhood clamp (AMD CAS), default 0.30
- **Bloom:** 4-level pyramid, soft-knee bright pass (lum + 0.35xpeak), facade guard
- **God Rays / Sun Disc / Moon Disc:** All depth-occluded via DepthSkyFactor, 5-tap visibility
- **Tonemap:** Single ACESFilm call
- **FXAA:** Condensed 3.11 console filter, 13 fetches, viewport-clamped

**Status:** PostV2 is a cleaned copy; no functional divergence.

---

### 10. Water Shader Specifics - VERIFIED PARITY
| Feature | ProceduralWater | WaterV2 | Status |
|---------|----------------|---------|--------|
| Gerstner waves | 4 (18/11/7.1/4.6m) | Identical | |
| Wind dirs | 4 normalized | Identical | |
| Shallow sim | 256x256, 80m | Identical | |
| Beer-Lambert sigmaA | Murky/clear | Identical | |
| GGX glint | alpha=0.06 (a2=0.0036) | Identical | |
| Foam | Shoreline/crest/vel/curv/interact | Identical | |
| SSR steps | 10 (quadratic) | 6 (quadratic) | Faster |
| Rain rings | None | Camera-centered | New |
| Rain wetness | ProceduralBumpD | ProceduralBumpD | |

**Status:** WaterV2 is a streamlined drop-in replacement.

---

### 11. ReHuman Material Params - DOCUMENTED
All v22 ReHuman shaders document Object cbuffer field meanings in header comments:

| Shader | Extra | Extra2 | Extra3 |
|--------|-------|--------|--------|
| ClothV2 | rough, sheen, aniso, weaveScale | wrinkles, dirt, wet, thickness | fabricId, fuzz, translucency, - |
| EyeV2 | pupilScale, limbal, redness, wet | caustics, gloss, irisDepth, ior | veinDensity, irisContrast, limbalWidth, - |
| HairV2 | rough, shine, frizz, aniso | grey, density, **strandThicknessMicrons**, rootToTip | clump, wet, cardDepthOffset, - |
| SkinV2 | rough, subsurface, oil, microNormal | freckles, moles, wrinkles, poreScale | scatterRadius, tan, redness, faceRegionWeight |

**Critical fix:** HairV2.hlsl:28-33 - Legacy used Extra2.z as alphaCutoff but EditorApp uploads strand thickness in microns (35..140). Comparing against 70 discarded every fragment. Fixed: read as microns, derive coverage.

**Status:** All documented, HairV2 bug fixed.

---

### 12. Uniform Constants - CONSISTENT
| Constant | Value | Used By |
|----------|-------|---------|
| Cloud base/top | 30.0f / 300.0f | AtmosphereSky, AtmosphereSkyV2 |
| Cloud shell radius | 150000.0f | AtmosphereSky, AtmosphereSkyV2 |
| Cloud noise scale | 0.0012f | All cloud shaders |
| Sun angular size | 0.0093f rad | SunDisk (AtmosphereSky/PostProcess) |
| Mie g (dual lobe) | 0.85 / -0.3 | PhaseDual |
| AG_PI | 3.14159265359f | All |
| AG_TONEMAP_EXPOSURE_SCALE | 1.4f | Tonemap() |
| Star octaves | 4 (AtmosphereSky) / 3 (AG3DV22Common) | StarField |
| Horizon fade | smoothstep(0, 0.10/0.12, dir.y) | StarField |

**Status:** Consistent across v21/v22 atmosphere shaders.

---

### 13. Vertex Shader Patterns - CONSISTENT
- **Standard VSMain:** World - ViewProj, normal transform, uv/col pass-through
- **Skinned (REHUMAN_SKINNED):** 4-bone blend via BoneMatrices[64]
- **Foliage bend (Terrain):** FoliageBend() adds wind sway
- **Water:** GerstnerWaves() computes displacement + analytic normal
- **Billboard (ExplosionV2/MuzzleFlashV2/ParticleV2/RainV2):** 6-vert quad expansion from SV_VertexID
- **ReHuman:** Outputs tangent/bitangent for anisotropic shading

**Status:** Consistent patterns, no divergent implementations.

---

## Round 2: Security Audit Summary

Per the security addendum in AUDIT_v22.md (lines 3433-3675), the following P0/P1 findings apply to shader-adjacent attack surface:

| ID | Severity | Area | Finding |
|----|----------|------|---------|
| F-03 | HIGH | Format strings | formatf(dst, src) with runtime format in commands_datafile.cpp, NetworkVoiceSession.cpp, scriptaudioentity.cpp, ambientaudioentity.cpp, MovieClipText.cpp, VehicleDebugInfo.cpp, CloudManager.cpp, commands_network.cpp |
| F-04 | HIGH | Asset loader | GLB/glTF: uncaught json::parse, unchecked bufferView indices, unbounded reserve(count) |
| F-05 | HIGH | Asset loader | OBJ: unchecked face indices (wrap on 0); AGMAT: resize((size_t)count) from untrusted int |
| F-06 | MED-HIGH | Path traversal | UGC/cloud paths: .. never filtered; formatf into 64-byte m_szCloudPath |
| F-08 | MEDIUM | JSON parser | RsonReader::ValidateJson recursion has no depth cap - stack exhaustion |
| F-15 | LOW | Settings | std::stoi/stof uncaught in .agproj parsing; raw POD memcpy of EngineSettings |

**Shader-specific note:** No direct shader compilation attack surface found (HLSL source is trusted, dxc compiles offline). However, asset loaders (ModelImporter.cpp, tiny_gltf.cpp) feed geometry/textures into shader resources - hardening those loaders (F-04, F-05) prevents malformed GPU resources.

---

## Round 3+: Exhaustive Checks - Summary

| Check | Status | Notes |
|-------|--------|-------|
| SM 5.0 compliance | 1 violation | PhotorealWeathering.hlsl header |
| Double-gamma | Clean | Single ACESFilm pass |
| Register bindings | Consistent | v22 sets drop-in compatible |
| Depth sentinels | Enforced | 0.999 / 0.99965 / 0.99998 |
| Wetness proxy | Unified | WeatherWetness01(SkyParams.w) |
| Analytic gradients | 100% | ProceduralBumpD / ValueNoiseD / Fbm2D4 |
| Shadow PCF | Consistent | 8-tap Poisson (4-tap hair/cloth) |
| Light march steps | Optimised | Cloud 48x3, Terrain/Prop 2, Building 3 |
| SSAO/Post | Identical | PostV2 = cleaned PostProcess |
| Water parity | Verified | WaterV2 = streamlined ProceduralWater |
| ReHuman params | Documented | HairV2 microns fix |
| Uniform constants | Consistent | Cloud/sun/Mie/tonemap/star |
| VS patterns | Consistent | Standard/skinned/billboard/water |
| Security (shader-adjacent) | P0/P1 in loaders | F-03..F-08, F-15 in AUDIT_v22.md |

---

## Action Items (Priority Order)

1. **P0 - Fix SM 5.0 contract violation**  
   Edit PhotorealWeathering.hlsl:3 header: change "Shader Model 6.0+" to "Shader Model 5.0"

2. **P0 - Hardening asset loaders** (from security audit)  
   - tiny_gltf.cpp: wrap json::parse, validate all indices, cap accessor.count  
   - ModelImporter.cpp: clamp OBJ face indices, validate AGMAT count  
   - rson.cpp: add depth cap to JsonValidator (match writer's 32)  
   - EngineSettings.cpp: wrap stoi/stof in try/catch, validate ranges  
   - UserContentManager.cpp/CloudManager.cpp: path sanitizer for .., bounded copies

3. **P1 - Eliminate unsized formatf(dst, src)**  
   Mechanical replace with formatf(dst, sizeof(dst), "%s", src); delete unsized overload.

4. **P1 - HTTPS everywhere**  
   Remove plaintext HTTP endpoints (HttpUpload.cpp, savegame_queued_operations.cpp).

5. **P2 - Consolidate DeterministicRng** (from AUDIT_v22.md V1/V3)  
   Single definition in AGMath.h with union of helpers; alias in domain headers.

6. **P2 - Document ApproxEqual adoption** (V4)  
   Use for computed float predicates; exempt input/config gates.

---

## Test Validation

Compile and run the test harness:
`at
cl /std:c++20 /EHsc F:\AG3D\AG3dC++\v22r_g03_tests.cpp /Fe:F:\AG3D\AG3dC++\v22r_g03_tests.exe
F:\AG3D\AG3dC++\v22r_g03_tests.exe
`
Expected: "All v22r_g03 shader audit tests passed."

---

## Conclusion

The AG3D v22 shader codebase is high-quality, performant, and contract-compliant with one critical documentation bug (PhotorealWeathering.hlsl SM 6.0+ claim). All technical implementations - double-gamma removal, analytic gradients, depth sentinels, wetness proxy, light march optimisation, SSAO/post-chain, ReHuman material params - are correct and consistent. The v22 drop-in replacement sets (v22, v22rh, v22ui) maintain exact register compatibility.

Security hardening should focus on the asset loaders and format-string sites identified in the security addendum, not the shader source itself (which is trusted/offline-compiled).

**Sign-off:** Ready for v22 release pending PhotorealWeathering.hlsl header fix and loader hardening.

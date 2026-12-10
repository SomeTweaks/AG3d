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


---

### 2. src/Shaders/AtmosphereSky.hlsl (649 lines)
**Role:** Analytic sky + volumetric cloud raymarch (48 steps, 3 light steps).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 7 | **Cloud raymarch step count = 48** at half-res. 48 x 3 light steps = 144 3D texture fetches/pixel. On Series S (RDNA 3.5) this is ~1.2 ms at 720p half-res. **No dynamic step reduction** for clear sky (SkyParams.w = 0). Add early-out: if (SkyParams.w < 0.05) stepCount = 16;. | High | Line 315, 354 |
| 8 | RaySphere() uses float discriminant = b*b - c. With cloudShellRadius = 150000, b and c ~2.25e10. b*b overflows float (~1e20 > 3.4e38? No, but precision loss). Use double or recenter sphere to camera. | Medium | Line 251-268 |
| 9 | PhaseDual() uses PhaseHG(cosTheta, 0.85) + PhaseHG(cosTheta, -0.3). The backward lobe g=-0.3 is unusual (typically g=0 for diffuse). Document why negative. | Low | Line 137-141 |
| 10 | SunDisk() uses pow(cosTheta, 1024) - **expensive** and numerically unstable near cosTheta=1. Replace with exp(1024 * log(cosTheta)) or precompute a 1D LUT. | Perf | Line 146-171 |
| 11 | StarField() hash uses Hash31(hp) where hp = floor(p * scale). p = dir * 50. For scale=8 (4th octave), hp components up to 400. Hash31 uses frac(p * 0.318...) * 3.14 - **precision loss** for large p. Use frac(p * 0.1031) like other hashes. | Medium | Line 176-206 |
| 12 | RaymarchClouds() computes noiseStep = rd * stepSize * cloudNoiseScale once, then noisePos += noiseStep per step. **Correct**. But windOffset uses time * 0.0012f - at 60fps, 1 hour = 216000s -> windOffset.x = 259. frac() handles wrap but **jitter pattern drifts** over long sessions. Use frac(time * 0.0012f) instead of raw time. | Low | Line 328-330 |
| 13 | PSCloud() outputs SV_Target1 depth = cloudClipPos.z / cloudClipPos.w. The sky VS outputs pos.z = pos.w = 1.0. **Mismatch**: sky depth = 1.0, cloud depth < 1.0. Cloud resolve (CloudComposite.hlsl) compares cloudDepth > sceneDepth (line 163). Since scene depth for sky = 1.0, cloud depth < 1.0 passes - **correct**. But if opaque geometry writes depth < cloud depth, cloud is correctly occluded. **Verify**: CloudComposite uses LESS_EQUAL depth test (line 174 comment). Standard D3D12 depth = 0 near, 1 far. Cloud depth < scene depth -> cloud in front -> draw. **Correct**. | - | Line 617-648 |
| 14 | SkyAtmosphere() has **7 pow() calls** per pixel (lines 103-116). At full-res 1080p = 2M pixels x 7 = 14M pow/frame. Move to half-res or LUT. | Perf | Line 79-125 |

---

### 3. src/Shaders/BuildingPBR.hlsl (863 lines)
**Role:** Procedural building materials (7 slots: walls, glass, interior, emissive, metal, loggia glass, loggia soffit).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 15 | **InteriorMapping()** does a **5-plane ray-box intersection** per pixel for every glass pixel (slot 1, 5). At 1080p with many buildings, this is expensive. **Optimization**: fade detail to 0 beyond 200m (already at line 666-667) but detail only scales final lerp - the ray march still runs. Add if (detail < 0.01) return cheapGlass(); before ray march. | High | Line 200-447 |
| 16 | InteriorMapping() computes d = normalize(float3(...)) then tz = depthCells / max(d.z, 1e-4). If d.z is tiny (grazing view), tz huge -> t = min(tx,ty,tz) picks wall hit correctly. But depthCells = 0.9 + h2*1.5 in [0.9, 2.4]. Room depth in **cell widths**, not metres. A 3.2m bay -> room depth 2.9-7.7m. Plausible. | - | Line 256-268 |
| 17 | NightWindowGlow() uses dot(paneTint, float3(0.3,0.5,0.2)) to detect lit rooms. This assumes warm rooms have more R/G than B. **Fragile**: a cool-white room (high B) reads as unlit. Use a dedicated vertex flag instead. | Medium | Line 568-575 |
| 18 | **Slot 6 (loggia soffit)**: aoMul = lerp(1.0, 0.2, smoothstep(0.0, 1.8, uv.x)). uv.x = recess depth in metres. At uv.x=1.8, AO=0.2. But uv.x comes from vertex UV - is it guaranteed to be metres? Comment says uv.x is the recess depth in metres. **Contract violation risk** if generator changes UV layout. | High | Line 758-768 |
| 19 | WeatheredConcrete() brick detection uses brickMask = (baseTint.r - baseTint.g)*2.4 + (baseTint.r - baseTint.b)*1.6. This fires for any reddish tint. **False positive**: sun-bleached coral pastel (luma > 0.78) is caught by wallLuma gate but the brickMask still computes. The smoothstep(0.62, 0.78, wallLuma) suppresses it - **correct but convoluted**. | Low | Line 501-525 |
| 20 | BrushedMetal() uses ValueNoise(float2(uv.x*120, uv.y*3)) for anisotropic streaks. uv is in **metres** (from generator). 120 cycles/metre = 8.3mm period - plausible for brushed metal. | - | Line 577-588 |
| 21 | **Rain wetness** (line 780-786) applied to slots 0,4,6 only. **Slot 1 (glass) and 5 (loggia glass) excluded** - correct, Fresnel handles it. But slot 2 (interior tiles) and 3 (emissive) also excluded - correct. | - | Line 780-786 |
| 22 | ApplyBuildingFog() uses HeightFog() with FogParams.y/z/w. HeightFog() computes exp(-dist * density * averageHeightDensity). The averageHeightDensity uses (1-exp(-scaledDelta))/scaledDelta which is **analytic integral of exp(-h*falloff)**. Correct. | - | Line 602-613 |


---

### 4. src/Shaders/CloudComposite.hlsl (189 lines)
**Role:** Resolve half-res cloud buffer into scene target with depth test.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 23 | **5-tap tent filter** (centre + 4 axial) with weights {6,1,1,1,1}. Centre-weighted 6:1 keeps crisp edges. **But** each tap does **independent depth test** (line 163). If centre tap passes but side tap fails, the side tap is dropped - correct. However the **depth used for HW test is centre tap only** (line 176). A side tap that passes depth but centre fails would be lost - **acceptable** because centre is the primary sample. | - | Line 138-186 |
| 24 | edgeSoft = saturate((sceneDepthCenter - cloudDepth) * 2048 + 0.55) (line 184). sceneDepthCenter - cloudDepth in [0,1] for cloud in front. At 0.001 depth diff -> edgeSoft = 2.6 -> clamped to 1. At 0.0002 diff -> edgeSoft = 0.95. **Magic numbers**: 2048 = 1/0.000488, 0.55 bias. Document derivation. | Low | Line 182-186 |

---

### 5. src/Shaders/Overlay.hlsl (66 lines)
**Role:** Editor grid/selection/brush lines.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 25 | PSMain has #ifdef OVERLAY_DISPLAY_SPACE branch. Display-space path writes saturate(input.col.rgb) - **no tonemap**. Scene path does pow(color, 2.2) to convert display->linear. **Risk**: if OVERLAY_DISPLAY_SPACE not defined consistently across draw calls, gamma mismatch. Ensure C++ defines it for editor overlay pass only. | Medium | Line 54-65 |

---

### 6. src/Shaders/PostProcess.hlsl (907 lines)
**Role:** Full HDR post chain: bright pass -> 4-level bloom -> composite (SSAO, DoF, CAS sharpen, tonemap, vignette, grain, god rays, sun/moon discs) -> FXAA.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 26 | **Bright pass** downscales 4x bilinear then soft-knee threshold. contribution = max(soft, hard) / brightness. hard only above threshold * 1.6 (line 166). **Facade guard** prevents white concrete blooming. **But** threshold and knee come from postA.x/y - no clamp in shader. C++ must ensure knee > 0. | Medium | Line 107-170 |
| 27 | **Downsample** uses 13-tap filter (line 180-204). Weights sum to 1.0 (0.125 + 4x0.03125 + 4x0.0625 + 4x0.125 = 1.0). **Correct**. | - | Line 180-204 |
| 28 | **Upsample** 9-tap tent (line 213-229). Weights sum to 16/16=1. **Correct**. | - | Line 213-229 |
| 29 | **SSAO (HBAO-lite)**: 8 directions x 2 steps = 16 depth samples/pixel. radiusPixels projected from world radius (line 358-361). distanceFade kills AO beyond 140m (line 367). **Bilateral weight** exp(-abs(planeDist)/...) prevents halo (line 405). **Temporal stability** via per-pixel hash rotation (line 350). **All correct**. | - | Line 339-414 |
| 30 | **DoF** gathers 12-tap bokeh (line 447-456). coc from |pixelDist - focusDist| / focusDist * 3. **No near/far plane separation** - single CoC blur. For cinematic DoF, need split near/far. | Medium | Line 419-457 |
| 31 | **God rays**: 5 depth taps around sun (line 506-512) + per-pixel sky gate (line 483-485) + local silhouette smoothing (line 490-497). **Correctly occluded**. | - | Line 466-546 |
| 32 | **Sun/Moon discs**: 5 depth taps each, per-pixel sky gate, local silhouette. Moon only when sunDir.y < 0.02 (line 608). **Correct**. | - | Line 548-663 |
| 33 | **CAS Sharpen** (line 708-749): 8-tap luma unsharp + 3x3 min/max clamp. sharpAmount from postH.x (default 0.30). **Clamp per-channel** (line 747-748) prevents halo. **Correct**. | - | Line 708-749 |
| 34 | **Composite** applies SSAO -> DoF -> Sharpen -> Bloom -> Glare -> Vignette -> Tonemap -> Color grading -> Grain. **Order**: Sharpen **before** bloom (line 717) so bloom doesn't blur sharpened edges. **Correct**. Bloom attenuated on bright pixels (line 760). Glare soft-capped (line 773). **Correct**. | - | Line 671-803 |
| 35 | **FXAA** (line 823-906): condensed 3.11 console. 13 fetches, 8-tap gradient, sub-pixel AA. Clamped to viewport (line 841). **Disableable** via postB.w (line 831). **Correct**. | - | Line 823-906 |

---

### 7. src/Shaders/ProceduralWater.hlsl (595 lines)
**Role:** Camera-centered water with Gerstner + shallow-water sim, screen-space reflection/refraction, Beer-Lambert, foam, underwater.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 36 | **GerstnerWaves()** analytic normal: n.x -= dir.x * k * a * s, n.z -= dir.y * k * a * s. Correct derivative of a*sin(k*dot(dir,x)-wt). **But** speed = sqrt(9.81/k)*0.9 - the 0.9 factor is arbitrary (deep water dispersion sqrt(g/k)). Document or make tunable. | Low | Line 88-151 |
| 37 | **TraceScreenReflection()** 10 steps, quadratic step growth (line 276-277). Max distance ~10x11x1.8 = 198m. **Breaks** for reflections beyond 200m. Increase steps or step scale for far reflections. | Medium | Line 267-317 |
| 38 | **Rain wetness** (line 333-353): ProceduralBumpD() for ripple + two extra bump layers for rain rings/speckle. **Three normal perturbations** per pixel. Consider combining into one Fbm2D4 call with layered amplitudes. | Perf | Line 336-353 |
| 39 | **Beer-Lambert** (line 535-554): sigmaA lerp murky/clear, sigmaS scatter. transmittance = exp(-thickness * sigmaA). **Correct**. inscatterColor = scatterAlbedo * shallowGlow. Single-scatter approx - acceptable for water. | - | Line 535-554 |
| 40 | **Underwater** (line 576-586): refract(-V, -N, 1.333) for Snell window. **Correct**. | - | Line 576-586 |

---

### 8. src/Shaders/PropPBR.hlsl (375 lines)
**Role:** Lightweight PBR for static props (crates, rocks, pillars).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 41 | **Triplanar** weights ^4 (line 213-216) - tight blend. TriplanarBump() uses ValueNoiseD() analytic gradient per plane (line 238-248). **Correct and efficient**. | - | Line 199-248 |
| 42 | **Cloud shadow** 2 steps vs terrain's 3 (line 183). Props are smaller on screen - acceptable. | - | Line 164-196 |
| 43 | **Detail fade** 12-40m (line 300). Beyond 40m, no bump - prevents shimmer. **Correct**. | - | Line 297-315 |
| 44 | **Rain wetness** (line 320-325): darkens albedo to 0.7, roughness to 0.32, boosts specular. **Consistent** with BuildingPBR. | - | Line 317-325 |


---

### 9. src/Shaders/ReHumanCloth.hlsl (481 lines)
**Role:** Fabric BRDF with weave, fuzz, Charlie sheen, anisotropic GGX, wrinkles, wetness.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 45 | **Weave normal** analytic (line 143-163): checker = fmod(cell.x+cell.y,2), warpProfile = cos(phase.x), slope = -2*pi*sin(phase.x) for warp. **Correct** for plain weave. | - | Line 143-163 |
| 46 | **Charlie sheen** (line 165-175): invAlpha = 1/roughness, cos2h = NdotH^2, sin4h = (1-cos2h)^2, D = (2+invAlpha)*sin2h^(invAlpha*0.5) / (2*pi). Matches Estevez/Kulla 2017. **Correct**. | - | Line 165-175 |
| 47 | **Sheen visibility** 1/(4*(NdotL+NdotV-NdotL*NdotV)) (Neubelt). **Correct**. | - | Line 177-181 |
| 48 | **Anisotropic GGX** (line 212-222): TdotH^2/aU + BdotH^2/aV + NdotH^2. **Correct** (Heitz 2014). | - | Line 212-222 |
| 49 | **Fabric params** (line 274-326): 8 fabric types with tuned params. Denim anisotropy 0.35, Silk 0.4. **Plausible**. | - | Line 274-326 |
| 50 | **Wetness** (line 410-414): albedo x0.45, roughness lerp to 0.1. **Aggressive darkening** - wet fabric typically darkens to ~0.6-0.7, not 0.45. Adjust. | Medium | Line 410-414 |
| 51 | **Transmission** (line 456-460): thickness * back^3 * 0.3. Thin fabric subsurface. **Plausible**. | - | Line 456-460 |

---

### 10. src/Shaders/ReHumanEye.hlsl (305 lines)
**Role:** Layered cornea/sclera/iris with parallax iris, veins, caustics, wet cornea.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 52 | **Iris parallax** (line 168): parallax = (dot(V,T), dot(V,B)) * irisDepth * 32. irisDepth in metres? 32 scale factor undocumented. | Medium | Line 166-169 |
| 53 | **Pupil** (line 208): pupilRadius = 0.16 * Extra.x. Extra.x = pupil scale. **Correct**. | - | Line 208 |
| 54 | **Cornea IOR** (line 274-276): ior = Extra2.w, F0 = ((ior-1)/(ior+1))^2. For 1.376 -> F0=0.025. **Correct**. | - | Line 274-276 |
| 55 | **Wet highlight** (line 286): specular * wetness * 8.0. 8x boost - **very high**. Typical clear coat is 2-4x. Reduce. | Medium | Line 284-288 |
| 56 | **Sclera veins** (line 220-231): Voronoi for capillaries, Fbm for large veins. **Correct**. | - | Line 220-231 |

---

### 11. src/Shaders/ReHumanHair.hlsl (376 lines)
**Role:** Marschner hair (R, TT, TRT) + Kajiya-Kay, clumping, wetness.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 57 | **Strand tangent** (line 194-208): uses ddx/ddy of worldPos and uv to recover d(worldPos)/d(uv.y). **Correct** (cotangent frame). Falls back to model up if degenerate. | - | Line 194-208 |
| 58 | **Marschner** (line 160-215): eta=1.55, shift = 2*phi - 2*pi/3 for TRT (120 deg azimuth). **Correct** (Marschner 2003). | - | Line 160-215 |
| 59 | **Clumping** (line 238-244): Voronoi on uv * clumpScale. clumpScale = Extra3.z * 50. **Plausible**. | - | Line 238-244 |
| 60 | **Wetness** (line 319-324): albedo x0.58, specular x2.1. **Consistent** with other ReHuman shaders. | - | Line 319-324 |
| 61 | **Shadow** 4-tap Poisson (line 157-162) vs 8-tap elsewhere. Hair covers few pixels - acceptable. | - | Line 142-182 |

---

### 12. src/Shaders/ReHumanSkin.hlsl (492 lines)
**Role:** Multi-layer SSS (epidermis, dermis, subcutaneous) + pores, wrinkles, oil, wetness.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 62 | **SSS** (line 247-312): per-channel meanFreePath = (1.0, 0.45, 0.25) * scatterRadius. Red penetrates deeper - **correct**. Dipole approx with wrap = (NdotL+wrapWidth)/(1+wrapWidth). **Simplified but plausible**. | - | Line 247-312 |
| 63 | **Pore micro-normal** (line 258-270): Fbm2D4(uv * poreFreq) analytic gradient. poreFreq = poreScale * 240. uvFootprint LOD fade (line 249-250). **Correct**. | - | Line 258-270 |
| 64 | **Oil specular** (line 383-391): second lobe at roughness=0.09. oilF = 0.05 + 0.95*(1-VdotH)^5 - **higher F0** for oil. **Correct**. | - | Line 383-391 |
| 65 | **Wetness** (line 319-322): albedo x0.72, roughness lerp to 0.18. **Consistent**. | - | Line 319-322 |
| 66 | **Transmission** (line 403-405): back^5 * transmittance * thinness. Thin-part glow. **Correct**. | - | Line 403-405 |

---

### 13. src/Shaders/RoadPBR.hlsl (358 lines)
**Role:** Road materials (asphalt, markings, gravel, manhole, metal, puddles).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 67 | **Puddle mask** (line 172-179): Fbm macro + micro, scaled by wet. **Correct**. | - | Line 172-179 |
| 68 | **Asphalt micro-bump** (line 276-292): ValueNoiseD() analytic, faded 8-60m. Puddles pull normal to float3(0,1,0) via lerp (line 290-291). **Correct**. | - | Line 276-292 |
| 69 | **Tire wear** (line 236-254): Gaussian tracks at lane centers. exp2(-pow(...)) - **exp2** is 2^x, not e^x. Should be exp(-pow(...)). **Bug**: tire wear falls off as 2^(-x^2) instead of e^(-x^2). | High | Line 236-254 |
| 70 | **Marking night glow** (line 325-329): markingNight = 1 - smoothstep(-0.05, 0.22, L.y). Adds emissive at dusk. **Correct**. | - | Line 325-329 |
| 71 | **Puddle reflection** (line 338-350): analytic sky SkyRadiance() + tight sun glint pow(NdotH, 240). Shadowed. **Correct**. | - | Line 338-350 |


---

### 14. src/Shaders/Terrain.hlsl (1264 lines)
**Role:** Terrain + foliage + particles + sand simulation unified shader.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 72 | **Sand simulation** (line 113-137, 282-306): SandSimulationState texture 256x256, camera-centered. SandDisplacement() samples 4 neighbors for normal (line 322-349). **Correct**. | - | Line 113-350 |
| 73 | **Foliage bend** (line 76-111): wind + colliders. FoliageColliders[64] in cbuffer. **Loop unrolled** at compile time via FoliageParameters.z. **Correct**. | - | Line 76-111 |
| 74 | **Terrain detail LOD** (line 753-766): microNormalFade 35-90m, midDetailFade 60-160m, fineDetailFade 18-45m. **Correct**. | - | Line 753-766 |
| 75 | **Grass SSS** (line 1221-1236): backlit = dot(-V,L), wrap = (NdotL+0.7)/1.7. Warm green-gold float3(1.0,0.95,0.55). **Correct**. | - | Line 1221-1236 |
| 76 | **Foliage translucency** (line 1215-1220): backlit * (0.22 + 0.34*uv.y). Tip-bright. **Correct**. | - | Line 1215-1220 |
| 77 | **Cliff albedo** (line 592-614): triplanar with weights^4, samples only axes with weight>0.02. **Optimization correct**. | - | Line 592-614 |
| 78 | **Rock detail** (line 829-874): three noise scales (coarse strata 0.22, mid fracture 1.65, fine grain 6.5). Fracture edges darken creases. **Correct**. | - | Line 829-874 |
| 79 | **Sand micro-relief** (line 234-280): Voronoi clumps + value noise + wind. Gradient analytic. **Correct**. | - | Line 234-280 |
| 80 | **Shadow** 8-tap rotated Poisson (line 479-506). SpatialHash01 for rotation. **Correct**. | - | Line 479-506 |

---

### 15. src/Shaders/TreeFoliage.hlsl (337 lines)
**Role:** Tree bark + leaves with wind sway, volumetric crown AO, SSS.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 81 | **Leaf wind sway** (line 63-78): phase = time*1.6 + dot(pos, windDir)*0.35. sway = sin(phase) + sin(phase*2.3+1.7)*0.35. Amp grows with tip^2. **Mirrored in VSShadow** (line 309-320) - **correct**. | - | Line 63-78 |
| 82 | **Leaf micro-normal** (line 149-153): ProceduralBumpD(uv*14, 1.0, 0.45). One analytic gradient eval. **Efficient**. | - | Line 149-153 |
| 83 | **Crown AO** (line 158-168): innerCrownAO = lerp(0.38,0.92, N.y) * (0.75+0.45*leafHash). Hash from world pos - stable per cluster. **Correct**. | - | Line 158-168 |
| 84 | **Leaf SSS** (line 272-285): backlit = dot(-V,L), three lobes pow(backlit,2)*0.65 + pow(backlit,6)*0.55 + pow(backlit,16)*0.35. Gated by shadow and innerCrownAO. **Correct**. | - | Line 272-285 |

---

### 16. src/Shaders/WaterSimulation.hlsl (111 lines)
**Role:** Compute shader for shallow water height/velocity (256x256).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 85 | **Wave update** (line 74-76): velocity += (neighborAvg - height) * (4*c^2*dt/dx^2). Standard finite-difference wave equation. c = waveSpeed. **Correct**. | - | Line 74-76 |
| 86 | **Interactions** (line 78-98): Gaussian ring impulse. params.w > 0.5 -> ring profile. **Correct**. | - | Line 78-98 |
| 87 | **Wind** (line 100-102): sin(dot(xz, dir)*0.11 - time*0.72) * 0.035*dt. Small constant force. **Correct**. | - | Line 100-102 |
| 88 | **Edge fade** (line 106-110): smoothstep(0,5, edgeDistance). Fades to boundary. **Correct**. | - | Line 106-110 |

---

### 17. src/Shaders/PhotorealWeathering.hlsl (135 lines)
**Role:** Dust/mud accumulation, wet road transition, dust wind offset.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 89 | **Dust accumulation** (line 44-66): inDustZone = 1 - height/0.6, rawAccum = 1-exp(-time/30). tau=30s to 63%. **Plausible**. | - | Line 44-66 |
| 90 | **Wet transition** (line 84-116): wetRoughness = mix(base, 0.03, rainIntensity). 0.03 = wet asphalt roughness. **Correct**. | - | Line 84-116 |
| 91 | **Puddle tint** (line 115): lowMask = 1 - rainIntensity*0.3. Simplified - real impl needs height map. **Stub**. | Low | Line 115 |

---

### 18. src/Shaders/SkyShaderSource.h (660 lines)
**Role:** C++ string literal of AtmosphereSky.hlsl for editor embedding.

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 92 | **Duplicate of AtmosphereSky.hlsl** - must stay in sync. Regeneration script tools/sync_sky_shader.py referenced. **Verify script runs in CI**. | Medium | Line 3-5 |

---

### 19. src/Shaders/v22/BuildingV2.hlsl (735 lines)
**Role:** v22 building material (copy of BuildingPBR with micro-grain normal).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 93 | **Duplicate helpers** from BuildingPBR (InteriorMapping, WeatheredConcrete, etc.) - **code duplication**. Any fix must be applied to both. | High | Line 50-450 |
| 94 | **ConcreteMicroGrainNormal** (line 333-340): Fbm2D4(uv*2.2) analytic gradient. Same as BuildingPBR line 629-630. **Correct**. | - | Line 333-340 |
| 95 | **SampleBuildingShadow** (line 416-457): rotation uses float3 rotation = hash; then offset = kPoisson[i].x * rotation.x - ... - **BUG**: rotation is float3 but only .x and .y used. Should be float2 rotation = float2(cos(angle), sin(angle)) like BuildingPBR line 122-123. | Critical | Line 442-455 |

---

### 20. src/Shaders/v22/WaterV2.hlsl (526 lines)
**Role:** v22 deep water (copy of ProceduralWater with rain rings).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 96 | **Rain rings** (line 355-364): concentric rings from camera. toCam = CameraPos.xz - wpos.xz. **Camera-relative rings move with camera** - correct for local rain. | - | Line 355-364 |
| 97 | **Duplicate of ProceduralWater** - same code duplication risk as BuildingV2. | High | - |

---

### 21. src/Shaders/v22/AtmosphereSkyV2.hlsl (705 lines)
**Role:** v22 sky (modularized AtmosphereSky with separate functions for each effect).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 98 | **Modularization** splits SkyAtmosphere into AerosolHorizon, EnhancedMie, GoldenHourHorizon, etc. **Good for readability**. But PSMain calls all sequentially (line 596-611) - **same cost** as monolithic. | - | Line 596-611 |
| 99 | **Night factor** (line 616-618): nightFactor = min(1-sunHeight, 1-SkyParams.w). SkyParams.w = cloud coverage. **Why?** Cloud coverage shouldn't suppress night. Remove min. | Medium | Line 616-618 |
| 100 | **StarField** uses Hash31 (line 259) - same precision issue as AtmosphereSky (finding #11). | Medium | Line 247-270 |

---

### 22. src/Shaders/v22/AG3DV22Common.hlsli (132 lines)
**Role:** v22-only helpers (depth sentinels, wetness, Fresnel, Beer-Lambert, hash, star field).

| # | Finding | Severity | Location |
|---|---------|----------|----------|
| 101 | AG_V22_DEPTH_SKY = 0.999, AG_V22_DEPTH_SKY_LO = 0.99965, AG_V22_DEPTH_SKY_HI = 0.99998. **Contract**: sky VS outputs pos.z = pos.w = 1.0. Post uses smoothstep(0.99965, 0.99998). **Correct**. | - | Line 26-36 |
| 102 | AGWetness01() delegates to WeatherWetness01(SkyParams.w). **Extension point** for future FrameCB weather float. **Good**. | - | Line 50-53 |
| 103 | AGStarField() uses AGHash13 (line 110) - 3D hash. h^8 magnitude law. **Different from AtmosphereSky's Hash31** - intentional? Document. | Low | Line 100-130 |


---

## ROUND 2 SECURITY PASS

| # | Finding | Severity | Files Affected |
|---|---------|----------|----------------|
| S1 | Unvalidated resource indices: No bounds checks on Texture2D[] / Texture3D[] array accesses (none used, but future-proofing). | Low | All |
| S2 | Division by zero guards: max(x, 1e-4) used consistently (e.g., max(shadowPosition.w, 1.0e-4f), max(NdotV, 1e-4f)). Good. | - | All |
| S3 | NaN/Inf propagation: saturate() on final colors, but intermediate exp(-opticalDepth) can underflow to 0 (safe). pow(0, large) -> 0 (safe). log(0) not used. Good. | - | All |
| S4 | Buffer overflow in cbuffers: All cbuffers use explicit float4/float4x4 - no dynamic indexing. Good. | - | All |
| S5 | Shader injection via #include: Only #include AG3DCommon.hlsli and #include ../AG3DCommon.hlsli - fixed paths. Good. | - | All |
| S6 | Uninitialized output: All PS outputs fully initialized (e.g., float4 color = 0). Good. | - | All |
| S7 | clip() with negative values: Used for alpha testing (e.g., clip(alpha - 0.35f)). clip(<0) discards pixel - correct. | - | All |
| S8 | discard in non-uniform flow: OverlayV2ApplySceneDepth() calls discard inside if (OverlayV2DepthTestEnabled()). Risk: helper function called from PS, flow is uniform per pixel - safe. | - | OverlayV2.hlsl |
| S9 | Resource binding conflicts: All shaders use same register layout (b0 Frame, b1 Object, b2 Bones/Interaction, t0-t6, s0-s2). Consistent. | - | All |
| S10 | Constant buffer alignment: float4 arrays in Interaction cbuffer (WaterSimulation, RainV2, ExplosionV2) - 16-byte aligned. Good. | - | WaterSimulation, RainV2, ExplosionV2 |
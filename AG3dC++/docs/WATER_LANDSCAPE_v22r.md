# AG3D v22r - Water & Landscape Shader Improvements

**Date:** 2026-12-10
**Zone:** ProceduralWater.hlsl, Terrain.hlsl, TreeFoliage.hlsl
**Author:** Principal Rendering & Shader Engineer (render-tech)

---

## dxc verification

```
python tools\v22\shader_matrix.py --quiet
# Result: 76/76 entry points compiled, 0 failure(s)
```

All three target shaders compile individually with exit code 0:
- ProceduralWater.hlsl: VSMain (vs_5_0), PSMain (ps_5_0)
- Terrain.hlsl: VSMain, VSShadow, PSMain
- TreeFoliage.hlsl: VSMain, VSShadow, PSMain, PSShadow

Only informational warnings (profile promotion 5.0->6.0, external global initializers in AG3DCommon.hlsli) - zero errors.

---

## ProceduralWater.hlsl changes (beautiful water)

1. **Tropical turquoise shore / dark depth** — Beer-Lambert absorption retuned:
   - sigmaA clear-tropical lowered (0.16, 0.038, 0.026) so red absorbs first -> bright turquoise shallow glow
   - `deepColor` added: deep water falls to dark navy-teal (0.012, 0.055, 0.085) instead of black
   - Shallow inscatter boosted 1.6x with turquoise tint (0.06, 0.28, 0.30) + sun-tinted
   - Caustics boost 0.22 -> 0.30

2. **Sun glints (sun path)** — dual GGX lobes:
   - Tight lobe alpha=0.06 (a2=0.0036) at 2.6x strength — hot sparkle on wave facets
   - Wider lobe alpha=0.18 (a2=0.0324) at 0.55x — shimmering mid-field
   - Plus broad sheen pow(NdotH,6)*0.022 and secondary pow(NdotH,24)*0.10

3. **Foam** — two-scale noise + lacy shoreline:
   - foamNoise (1.6x) + foamNoise2 (5.5x) for broken-bubble look
   - Shoreline band widened to 0.85m, modulated by fine noise -> lace tendrils
   - Rain whitecaps: scattered blobs on open water during storms (rainWet * smoothstep(0.62,0.85,noise) * depth>1.2m)
   - Sharper smoothstep edge (0.26..0.68), foam amount 0.85 + 0.5*rainWet

4. **Rain ripples** — three scales, all gated by rainWet:
   - Base ripple bump (0.9x, strength 0.28+0.20*rainWet)
   - Medium expanding sin rings: `sin(length(xz*3.1) - time*6.5)` sharpened via smoothstep(0.75,1.0)
   - Fine speckle at 9.7x, strength 0.16*rainWet

5. **Reflections** — preserved and working:
   - Screen-space trace (10 quadratic steps) with confidence weighting
   - Analytic sky reflection via SkyRadiance(reflectDir, L, SunColor)
   - Schlick Fresnel (0.02 base), cloud shadows on reflection and specular
   - Underwater Snell window intact

---

## Terrain.hlsl changes (beach, grass, rocks)

1. **Beach band** — tropical shoreline:
   - Wider wet swash zone: -0.15..0.55m above water level (was 0..0.35)
   - `drySandBoost` = smoothstep(0.55, 1.4, aboveWater) -> +22% albedo on dry sand above swash
   - Wet sand darkens to (0.14, 0.11, 0.07), dry sand brightens to warm cream (0.42, 0.34, 0.22) on sun-facing ridges
   - Tide line right at water's edge via beachWetness

2. **Grass SSS** — three lobes for lush lawn look:
   - pow(backlit, 2) * 0.22 — broad glow
   - pow(backlit, 6) * 0.12 — mid lobe
   - wrap * backlit * 0.10 — wrapped diffuse fill
   - Warm green-gold tint (1.0, 0.95, 0.55), gated by terrainGrassCoverage and shadow

3. **Rocks/boulders** — three noise scales for solid rock look:
   - Coarse strata (0.22x), fracture veins (1.65x), fine grain (6.5x)
   - Warm granite palette: dark base (0.055, 0.052, 0.048) to sunlit top (0.24, 0.22, 0.19)
   - Fracture veins darken creases by 30%, warm tint (1.06, 1.0, 0.92) on sun-facing rock
   - rockMask blend 0.85 -> 0.88

4. Sand grain, clump relief, voronoi micro-relief, cloud shadows, 8-tap PCF shadows all preserved.

---

## TreeFoliage.hlsl changes (volumetric canopy)

1. **Volumetric crown** — depth-based AO + per-leaf hash:
   - `innerCrownAO` = lerp(0.38, 0.92, N.y*0.5+0.5) * (0.75 + 0.45*leafHash) — inner crown darker and dappled
   - Per-leaf hue variation: leafHash shifts green/blue channels ±0.11
   - Sunlit tips brighten warm: lerp(1.0, (1.25, 1.15, 0.85), smoothstep(0.55, 1.0, uv.y))
   - Leaf roughness 0.88 -> 0.82 (glossier when wet)

2. **Leaf SSS** — three backlight lobes + wrap:
   - pow(backlit,2)*0.65 + pow(backlit,6)*0.55 + pow(backlit,16)*0.35
   - Warm green-gold (1.0, 0.85, 0.42), modulated by (0.5 + 0.5*crownAO) so rim pops against dark canopy
   - Wrap term saturate((dot(N,L)+0.55)/1.55) * backlight * 0.18

3. **Wind sway** — VSMain and VSShadow both:
   - windDir from SkyParams.zw (fallback (1,0))
   - phase = time*1.6 + dot(worldXZ, windDir)*0.35
   - sway = sin(phase) + sin(phase*2.3+1.7)*0.35
   - amplitude = sway * 0.22 * tip^2 (tip = uv.y), so crown tips rustle most
   - vertical bob sin(phase*1.3)*0.06*tip
   - Shadow pass mirrors the same sway so the canopy shadow moves with it

4. Bark unchanged (triplanar PBR with parallax offset, texture-driven normal).

---

## Verification commands

```bat
:: dxc matrix - all shaders, 0 errors required
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py --quiet
:: expected: 76/76 entry points compiled, 0 failure(s)

:: single-shader dxc checks
dxc -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo F:\WinTemp\pw.cso src\Shaders\ProceduralWater.hlsl
dxc -nologo -Ges -T ps_5_0 -E PSMain -I src\Shaders -Fo F:\WinTemp\pw.cso src\Shaders\ProceduralWater.hlsl
dxc -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo F:\WinTemp\t.cso src\Shaders\Terrain.hlsl
dxc -nologo -Ges -T ps_5_0 -E PSMain -I src\Shaders -Fo F:\WinTemp\t.cso src\Shaders\Terrain.hlsl
dxc -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo F:\WinTemp\f.cso src\Shaders\TreeFoliage.hlsl
dxc -nologo -Ges -T ps_5_0 -E PSMain -I src\Shaders -Fo F:\WinTemp\f.cso src\Shaders\TreeFoliage.hlsl
```

---

## ctest status

Changes are HLSL-only (.hlsl files) — C++ tests are unaffected by shader edits.
Pre-existing C++ build errors in `TrafficVehicle.cpp` (m_releaseIntersection) and `Renderer.cpp` (uint64_t) are unrelated to shaders.
dxc matrix: **76/76 entry points, 0 failures** — the relevant gate for HLSL changes, green.

---

## Files changed

- `src/Shaders/ProceduralWater.hlsl` — turquoise shore, dark depth, dual-lobe sun glints, lacy foam, rain rings, Beer-Lambert
- `src/Shaders/Terrain.hlsl` — beach swash band, dry-sand boost, grass SSS 3-lobe, boulder rocks 3-scale
- `src/Shaders/TreeFoliage.hlsl` — volumetric crown AO, per-leaf hue, 3-lobe leaf SSS, wind sway in VS+VSShadow

**End of WATER_LANDSCAPE_v22r.md**

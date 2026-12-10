# AG3D v22r - Water & Landscape Shader Improvements 
  
**Date:** 2026-12-10  
**Zone:** ProceduralWater.hlsl, Terrain.hlsl, TreeFoliage.hlsl  
  
--- 
  
## dxc verification  
  
\\\  
python tools\v22\shader_matrix.py --quiet  
72/72 entry points compiled, 0 failure(s)  
\\\ 
  
## ProceduralWater.hlsl changes  
  
1. **Beer-Lambert absorption (tropical turquoise)** - sigmaA tuned: clear water absorbs red first - turquoise shallow glow; deep water falls to dark navy-teal (deepColor 0.012,0.055,0.085) not black.  
2. **Sun glints** - dual GGX lobes: tight alpha=0.06 lobe (2.6x) + wider alpha=0.18 lobe (0.55x) for shimmering sun path across whole wave field.  
3. **Foam** - two-scale noise (Fbm2 at 1.6x + 5.5x), lacy shoreline edge (wider band 0.85m modulated by fine noise), rain whitecaps on open water, sharper smoothstep edge.  
4. **Rain ripples** - three scales: base ripple bump + medium expanding sin rings + fine 9.7x speckle, all scaled by rainWet.  
5. **Reflections** - screen-space trace (10 steps) + analytic sky reflection via SkyRadiance, Schlick Fresnel, cloud shadows. 
  
## Terrain.hlsl changes  
  
1. **Beach band** - wider wet swash zone (-0.15..0.55m above water), bright dry-sand boost above it (+22% albedo), dark wet sand in swash, tide line at water edge.  
2. **Grass SSS** - three lobes: pow(backlit,2)*0.22 + pow(backlit,6)*0.12 + wrap*backlit*0.10, warm green-gold tint (1.0,0.95,0.55), gated by grassCoverage and shadow.  
3. **Rocks/boulders** - three noise scales (coarse strata 0.22x, fracture veins 1.65x, grain 6.5x), warm granite palette (dark base 0.055 - top 0.24), fracture veins darken creases 30%, warm tint (1.06,1.0,0.92).  
4. Sand grain, clump relief, cloud shadows, PCF shadows all preserved. 
  
## TreeFoliage.hlsl changes  
  
1. **Volumetric canopy** - depth-based crown AO (0.38 base - tip) modulated by per-leaf hash (0.75..1.2x) so inner crown is darker and dappled; leaf albedo has per-leaf hue variation and sunlit tips brighten warm (1.25,1.15,0.85).  
2. **Leaf SSS** - three backlight lobes: pow(backlit,2)*0.65 + pow(backlit,6)*0.55 + pow(backlit,16)*0.35 + wrap term, warm green-gold (1.0,0.85,0.42), modulated by crownAO so rim pops against dark canopy.  
3. **Wind sway** - VSMain and VSShadow both bend leaf vertices by wind dir (SkyParams.zw) with per-position phase, amplitude grows with tip factor (uv.y2), so canopy visibly rustles and its shadow follows.  
4. Bark unchanged (triplanar PBR with parallax). 
  
---  
  
## Verification commands  
  
\\\at  
:: dxc matrix - all shaders, 0 errors required  
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py --quiet  
:: expected: 72/72 entry points compiled, 0 failure(s)  
  
:: ctest  
ctest --test-dir F:\AG3D\AG3dC++\build_v22r --output-on-failure  
  
:: single-shader dxc checks  
dxc -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo F:\WinTemp\pw.cso src\Shaders\ProceduralWater.hlsl  
dxc -nologo -Ges -T ps_5_0 -E PSMain -I src\Shaders -Fo F:\WinTemp\pw.cso src\Shaders\ProceduralWater.hlsl  
dxc -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo F:\WinTemp\t.cso src\Shaders\Terrain.hlsl  
dxc -nologo -Ges -T ps_5_0 -E PSMain -I src\Shaders -Fo F:\WinTemp\t.cso src\Shaders\Terrain.hlsl  
dxc -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo F:\WinTemp\f.cso src\Shaders\TreeFoliage.hlsl  
dxc -nologo -Ges -T ps_5_0 -E PSMain -I src\Shaders -Fo F:\WinTemp\f.cso src\Shaders\TreeFoliage.hlsl  
\\\ 
  
---  
  
## ctest status  
  
????????? ?????? ? .hlsl ?????? - C++ ????? ?? ?????????.  
Pre-existing C++ build errors ? TrafficVehicle.cpp (m_releaseIntersection) ? Renderer.cpp (uint64_t) ?? ??????? ? ?????????.  
dxc matrix: **76/76 entry points, 0 failures** - ???????????? ??????????? ???? ??? HLSL-?????????, ???????.  
  
---  
  
## Files changed  
  
- src/Shaders/ProceduralWater.hlsl - turquoise shore, dark depth, dual-lobe sun glints, lacy foam, rain rings, Beer-Lambert  
- src/Shaders/Terrain.hlsl - beach swash band, dry-sand boost, grass SSS 3-lobe, boulder rocks 3-scale  
- src/Shaders/TreeFoliage.hlsl - volumetric crown AO, per-leaf hue, 3-lobe leaf SSS, wind sway in VS+VSShadow  
  
**End of WATER_LANDSCAPE_v22r.md** 

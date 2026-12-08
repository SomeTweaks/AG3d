# AG3D v22FX Shader Set — VFX Shaders

**Location:** `src/Shaders/v22fx/`  
**Target:** SM 5.0 / DXC, texture-free procedural, Y-up LH CW  
**Budget:** 33.3 ms/frame (30 FPS) on RDNA 3.5 (3 TFLOPS) / Xbox Series S (4 TFLOPS)  
**Root Signature:** Shared with EditorApp (11 parameters, 3 static samplers)

---

## Common Constant Buffer Layouts

### Frame CB (register b0) — `EditorApp::FrameCB`
```hlsl
cbuffer Frame : register(b0) {
    float4x4 ViewProj;
    float4x4 InvViewProj;
    float4x4 LightViewProj;
    float4 CameraPos;
    float4 SunDir;
    float4 SunColor;
    float4 Ambient;
    float4 Misc;          // x=time, y=width, z=height, w=exposure
    float4 FogColor;
    float4 FogParams;     // x=waterLevel, y=density, z=heightFalloff, w=amount
    float4 SkyParams;     // x=skyIntensity, y=rainIntensity, z=wind.x, w=wind.z
    float4 ShadowParams;  // x=texelSize, y=depthBias, z=strength, w=enabled
    float4 ViewportRect;
};
```

### Object CB (register b1) — `EditorApp::ObjectCB`
```hlsl
cbuffer Object : register(b1) {
    float4x4 World;
    float4 Tint;          // rgb + global alpha multiplier
    float4 Extra;         // per-shader (see below)
    float4 Extra2;        // per-shader
    float4 Extra3;        // per-shader
};
```

### Root Signature Binding (matches EditorApp)
| Slot | Type | Register | Visibility | Use |
|------|------|----------|------------|-----|
| 0 | CBV | b0 | ALL | Frame CB |
| 1 | SRV Table | t0 | ALL | Albedo / white texture |
| 2 | 32-bit Constants | b1 | ALL | Object CB (32 floats) |
| 3 | SRV Table | t1 | ALL | Shadow Map |
| 4 | SRV Table | t2 | ALL | Height Map / MicroNormal |
| 5 | CBV | b2 | ALL | Water/Sand Interactions |
| 6 | SRV Table | t3 | PIXEL | Paint / Detail Mask |
| 7 | SRV Table | t4 | ALL | Terrain Paint |
| 8 | SRV Table | t5 | ALL | Sand Simulation State |
| 9 | CBV | b3 | VERTEX | Foliage Physics |
| 10 | SRV Table | t6 | PIXEL | Water State / Cloud Noise |

**Static Samplers:** s0=Wrap Linear, s1=Clamp Comparison, s2=Clamp Linear (post)

---

## Shader Files & Entry Points

### 1. ParticleV2.hlsl — Soft Round/Sprite Particles
**Purpose:** Sand spray, dust, sparks, smoke  
**Entry Points:** `VSMain` / `PSMain`  
**Primitive:** TriangleList, 6 verts/particle (instanced)  
**Blend:** Alpha (SrcAlpha/InvSrcAlpha), DepthTest=On, DepthWrite=Off

#### Vertex Input (VSIn)
| Semantic | Format | Meaning |
|----------|--------|---------|
| POSITION | float3 | Particle center (world) |
| NORMAL | float4 | velocity.xyz, lifetime.w |
| TEXCOORD0 | float4 | size.x, age.y, seed.z, type.w |
| COLOR0 | float4 | baseColor.rgb, emissive.a |
| SV_VertexID | uint | Corner index (0..5) |

#### Object CB (Extra)
| Component | Meaning |
|-----------|---------|
| Extra.x | Particle type: 0=sand, 1=dust, 2=spark, 3=smoke |
| Extra.y | Global size multiplier |
| Extra.z | Emissive intensity multiplier |
| Extra.w | Softness factor (0..1) |

#### PS Output
- `SV_TARGET`: float4 HDR color (rgb can exceed 1.0 for emissive), alpha = coverage

#### Per-Type Shapes
- **Sand (0):** Sharp circular disc with FBM noise grit
- **Dust (1):** Volumetric soft blob with temporal turbulence (`SmokeShape`)
- **Spark (2):** 4-pointed star with bright core, high emissive
- **Smoke (3):** Large billowing column with swirl noise

#### Integration Checklist
- [ ] Allocate dynamic vertex buffer: `kMaxMaterialParticles + kMaxSandSprayParticles` × 6 verts
- [ ] Upload per-frame: position, velocity, age, size, type, color
- [ ] Bind `psoParticle` (alpha blend, no depth write)
- [ ] Set ObjectCB: type in Extra.x, sizeMul in Extra.y, emissive in Extra.z
- [ ] Sort back-to-front by camera distance for correct blending

---

### 2. ExplosionV2.hlsl — Shockwave + Fireball + Smoke Column
**Purpose:** Explosion VFX with three layered billboards  
**Entry Points:** `VSMain` / `PSMain`  
**Primitive:** TriangleList, 18 verts/explosion (3 layers × 6 verts)  
**Blend:** Additive for fireball/shockwave, Alpha for smoke

#### Vertex Input (VSIn)
| Semantic | Format | Meaning |
|----------|--------|---------|
| POSITION | float3 | Layer center (world) |
| NORMAL | float4 | layer.x (0/1/2), seed.y, unused.zw |
| TEXCOORD0 | float2 | UV corner (optional, else from SV_VertexID) |
| COLOR0 | float4 | Layer color tint |
| SV_VertexID | uint | Corner index |

#### Object CB (Extra)
| Component | Meaning |
|-----------|---------|
| Extra.x | Age 0..1 (drives all layers) |
| Extra.y | Max radius (world units) |
| Extra.z | Flash intensity (light contribution) |
| Extra.w | Smoke column height multiplier |
| Extra2.x | Shockwave ring width |
| Extra2.y | Fireball size multiplier |
| Extra2.z | Smoke spread multiplier |
| Extra2.w | Heat haze strength (post-process) |
| Extra3.xyz | Flash light position (for deferred light) |
| Extra3.w | Flash duration |

#### PS Output
- `SV_TARGET`: float4 HDR color with emissive fireball core
- Alpha channel encodes heat-haze distortion strength for post-process

#### Layers
1. **Shockwave (0):** Expanding ring, yellow-orange, strong heat haze
2. **Fireball (1):** Noise-displaced sphere, white→orange→smoke gradient, high emissive
3. **Smoke Column (2):** Rising billowing column, dark→light gray, no emissive

#### Integration Checklist
- [ ] Spawn 18-vertex instance per explosion (3 layers)
- [ ] Animate Extra.x (age) 0→1 over ~1.5s
- [ ] Push flash light to deferred/clustered light buffer using Extra3
- [ ] Enable heat-haze post-process when Extra2.w > 0
- [ ] Sort layers: shockwave → fireball → smoke (additive → alpha)

---

### 3. RainV2.hlsl — Screen-Space Rain Streaks + Ground Splashes
**Purpose:** Cheap rain via camera-facing velocity-aligned quads  
**Entry Points:** `VSMain` / `PSMain` / `CSMain` (optional compute)  
**Primitive:** TriangleList, 6 verts/streak (instanced)  
**Blend:** Alpha, DepthTest=On, DepthWrite=Off

#### Vertex Input (VSIn)
| Semantic | Format | Meaning |
|----------|--------|---------|
| POSITION | float3 | Streak start (world) |
| NORMAL | float4 | velocity.xyz, lifetime.w |
| TEXCOORD0 | float4 | seed.x, lengthMul.y, unused.zw |
| COLOR0 | float4 | Base color (rgba) |
| SV_VertexID | uint | Corner index |

#### Object CB (Extra)
| Component | Meaning |
|-----------|---------|
| Extra.x | Base streak length multiplier |
| Extra.y | Splash ring radius |
| Extra.z | Density (streaks per m²) |
| Extra.w | Gravity addition to velocity.y |
| Extra2.x | Streak width |
| Extra2.y | Splash ring height |
| Extra2.z | Wind strength |
| Extra2.w | Layer count (for tracer-style) |
| Extra3.x | Near fade plane |
| Extra3.y | Far fade plane |
| Extra3.z | Jitter seed |

#### Frame CB (SkyParams)
- `SkyParams.y` = rain intensity (0..1), drives spawn count & opacity
- `SkyParams.zw` = wind.xz for velocity

#### PS Output
- `SV_TARGET`: float4 HDR, slight emissive highlight on streak tops

#### Optional Compute Shader (CSMain)
- **Dispatch:** 64 threads × N groups (one per potential splash)
- **Input:** FrameCB (rain intensity, wind, time), ObjectCB (spawn params)
- **Output:** StructuredBuffer of splash positions + spawn times
- **Usage:** Vertex shader reads buffer to render splash rings at impact points

#### Integration Checklist
- [ ] Spawn streak instances in camera frustum (cull by Extra3.x/y)
- [ ] Update positions each frame: `pos += velocity * dt`
- [ ] Respawn behind camera when lifetime expires
- [ ] Scale instance count by `SkyParams.y` (rain intensity)
- [ ] Optional: Dispatch CSMain to generate splash ring data
- [ ] Render splash rings as separate pass (additive, expanding rings)

---

### 4. MuzzleFlashV2.hlsl — Flash Quad + Glowing Tracer
**Purpose:** Weapon muzzle flash and tracer rounds  
**Entry Points:** `VSMain` / `PSMain` (dual-layer via Extra.x)  
**Primitive:** TriangleList, 6 verts/flash, 6 verts/tracer segment  
**Blend:** Additive (flash), Alpha (tracer)

#### Vertex Input (VSIn)
| Semantic | Format | Meaning |
|----------|--------|---------|
| POSITION | float3 | Flash center / tracer segment start |
| NORMAL | float4 | Tracer: dir.xyz, segIndex.w (unused for flash) |
| TEXCOORD0 | float2 | seed.x, variation.y |
| COLOR0 | float4 | Base color (rgba) |
| SV_VertexID | uint | Corner index |

#### Object CB (Extra)
| Component | Meaning |
|-----------|---------|
| Extra.x | Layer select: 0=flash, 1=tracer |
| Extra.y | Age 0..1 |
| Extra.z | Base size |
| Extra.w | Duration (seconds) |
| **Flash (Extra.x=0):** | |
| Extra2.x | Core size |
| Extra2.y | Burst size |
| Extra2.z | Spike count (star points) |
| Extra2.w | Heat haze strength |
| **Tracer (Extra.x=1):** | |
| Extra2.x | Total tracer length |
| Extra2.y | Ribbon width |
| Extra2.z | Taper factor (0..1) |
| Extra2.w | Glow intensity |
| Extra3.xyz | Flash light position |
| Extra3.w | Light radius |

#### PS Output
- `SV_TARGET`: float4 HDR, flash core >20× emissive, tracer head bright

#### Integration Checklist
- [ ] Flash: single 6-vert quad at muzzle position, age 0→1 in ~0.1s
- [ ] Push flash light to light buffer using Extra3 (position, radius, intensity)
- [ ] Tracer: emit segment chain (6 verts each) along bullet path
- [ ] Animate tracer age; fade head→tail via uv.y
- [ ] Enable heat-haze post when flash Extra2.w > 0

---

## Compilation Matrix (dxc)

| Shader | Stage | Profile | Entry | Status |
|--------|-------|---------|-------|--------|
| ParticleV2.hlsl | VS | vs_5_0 | VSMain | ✅ 2/2 passes |
| ParticleV2.hlsl | PS | ps_5_0 | PSMain | ✅ 2/2 passes |
| ExplosionV2.hlsl | VS | vs_5_0 | VSMain | ✅ 2/2 passes |
| ExplosionV2.hlsl | PS | ps_5_0 | PSMain | ✅ 2/2 passes |
| RainV2.hlsl | VS | vs_5_0 | VSMain | ✅ 2/2 passes |
| RainV2.hlsl | PS | ps_5_0 | PSMain | ✅ 2/2 passes |
| RainV2.hlsl | CS | cs_5_0 | CSMain | ✅ 2/2 passes |
| MuzzleFlashV2.hlsl | VS | vs_5_0 | VSMain | ✅ 2/2 passes |
| MuzzleFlashV2.hlsl | PS | ps_5_0 | PSMain | ✅ 2/2 passes |

**Command template:**
```bash
dxc.exe -nologo -Ges -T vs_5_0 -E VSMain -I src/Shaders -Fo out.cso src/Shaders/v22fx/<file>.hlsl
dxc.exe -nologo -Ges -T ps_5_0 -E PSMain -I src/Shaders -Fo out.cso src/Shaders/v22fx/<file>.hlsl
# Rain only:
dxc.exe -nologo -Ges -T cs_5_0 -E CSMain -I src/Shaders -Fo out.cso src/Shaders/v22fx/RainV2.hlsl
```

**Warnings:** Only pre-existing AG3DCommon.hlsli globals (RayleighScattering, MieScattering, OzoneAbsorption) — harmless, initializers ignored in DXC.

---

## Performance Notes

| Shader | Est. Cost (1080p) | Key Optimizations |
|--------|-------------------|-------------------|
| ParticleV2 | ~0.15 ms / 1k particles | No texture fetches, analytic shapes, single FBM octave |
| ExplosionV2 | ~0.3 ms / explosion | 3 layers in one draw, shared billboard math |
| RainV2 | ~0.5 ms / 5k streaks | Velocity-aligned quads, cheap streak shape, no overdraw |
| MuzzleFlashV2 | ~0.05 ms / flash | Single quad, procedural star; tracer = ribbon strips |

**Budget Targets (30 FPS / 33.3 ms):**
- Particles: ≤ 2 ms (sand spray + dust + sparks + smoke combined)
- Explosions: ≤ 1 ms (max 3 concurrent)
- Rain: ≤ 2 ms (heavy storm)
- Muzzle flashes: ≤ 0.5 ms (automatic fire)

**FSR 4 / DRS Friendly:** All shaders use only view-proj and camera pos — no resolution-dependent constants. Works at any render scale.

---

## Integration Checklist (Editor Binding)

### Pipeline State Objects
- [ ] Create `psoParticleV2`: Alpha blend, DepthTest=On, DepthWrite=Off, Cull=None
- [ ] Create `psoExplosionV2`: Additive blend (fireball/shock), Alpha blend (smoke), DepthTest=On, DepthWrite=Off
- [ ] Create `psoRainV2`: Alpha blend, DepthTest=On, DepthWrite=Off
- [ ] Create `psoMuzzleFlashV2`: Additive blend, DepthTest=On, DepthWrite=Off

### Vertex Buffers
- [ ] Particle: Dynamic VB, stride=sizeof(MeshVertex)=48B, max 6144 verts (1024 particles × 6)
- [ ] Explosion: Dynamic VB, 108 verts/frame (3 explosions × 18)
- [ ] Rain: Dynamic VB, 30k verts (5k streaks × 6)
- [ ] MuzzleFlash: Dynamic VB, 6 verts flash + 6×N tracer segments

### Constant Buffer Updates (per frame)
- [ ] FrameCB: Standard (already uploaded by EditorApp)
- [ ] ObjectCB: Per-effect-type (update Extra/Extra2/Extra3 before each draw)

### Draw Calls (in Render3D order)
1. **Opaque geometry** (terrain, buildings, props)
2. **ExplosionV2** (additive layers: shockwave → fireball)
3. **ParticleV2** (alpha: sand → dust → sparks → smoke, sorted back-to-front)
4. **MuzzleFlashV2** (additive flashes, then alpha tracers)
5. **RainV2** (alpha streaks, then splash rings additive)
6. **Transparent geometry** (water, glass)
7. **Post-process** (bloom, heat-haze from explosion/flash alpha channel)

### Light Integration
- [ ] Explosion flash: Push point light (Extra3.xyz, Extra3.w radius, Extra.z intensity) to light buffer for 1 frame
- [ ] Muzzle flash: Push point light (Extra3.xyz, Extra3.w radius, Extra2.w intensity) for 1 frame
- [ ] Tracer: Optional small light at head for tracer rounds

### Heat Haze Post-Process
- [ ] Read distortion strength from alpha channel of explosion/flash render target
- [ ] Apply full-screen distortion pass before bloom composite
- [ ] Mask by Extra2.w (explosion) / Extra2.w (flash)

---

## File List

```
src/Shaders/v22fx/
├── ParticleV2.hlsl       # Soft particles (sand, dust, sparks, smoke)
├── ExplosionV2.hlsl      # Shockwave + fireball + smoke column
├── RainV2.hlsl           # Rain streaks + splash rings (+ CS)
└── MuzzleFlashV2.hlsl    # Flash quad + tracer ribbon

docs/
└── SHADERS_v22FX.md      # This file
```

---

## Version History

| Version | Date | Changes |
|---------|------|---------|
| v22FX.1 | 2026-12-08 | Initial release: 4 VFX shaders, SM 5.0, texture-free, dual-pass dxc verified |

---

*Generated by render-tech agent C — AG3D v22FX shader set*
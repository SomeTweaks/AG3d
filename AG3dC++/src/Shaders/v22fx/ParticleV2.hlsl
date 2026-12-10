// ---------------------------------------------------------------------------
// ParticleV2.hlsl - Soft Round/Sprite Particles (sand spray, dust, sparks, smoke, water splash)
//   * Procedural camera-facing billboards with per-particle size/age/color/fade
//   * NEW: Water splash particles with crown formation and ripple interaction
//   * NEW: Sand spray with grain displacement and settling
//   * NEW: Debris particles with physics-based tumbling
//   * Alpha soft edge via smoothstep radial falloff
//   * Optional emissive for sparks/fireflies
//   * Texture-free, SM 5.0, Y-up LH CW
//   * Entry points: VSMain / PSMain
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

#include "../AG3DCommon.hlsli"

// Frame constant buffer (register b0) - matches EditorApp::FrameCB
cbuffer Frame : register(b0)
{
    float4x4 ViewProj;
    float4x4 InvViewProj;
    float4x4 LightViewProj;
    float4 CameraPos;
    float4 SunDir;
    float4 SunColor;
    float4 Ambient;
    float4 Misc;          // x=time, y=width, z=height, w=exposure
    float4 FogColor;
    float4 FogParams;     // x=water level, y=density, z=height falloff, w=amount
    float4 SkyParams;     // x=sky intensity, y=rain intensity, z=wind.x, w=wind.z
    float4 ShadowParams;  // x=texel size, y=depth bias, z=strength, w=enabled
    float4 ViewportRect;
}

// Object constant buffer (register b1) - matches EditorApp::ObjectCB
// Extra.x = particle type (0=sand, 1=dust, 2=spark, 3=smoke, 4=water_splash, 5=water_ripple, 6=debris)
// Extra.y = global size multiplier
// Extra.z = emissive intensity multiplier
// Extra.w = softness factor (0..1)
cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // rgb + global alpha multiplier
    float4 Extra;         // per-shader (see above)
    float4 Extra2;
    float4 Extra3;
}

// Per-instance data passed via vertex attributes (instanced draw)
// POSITION  = Particle center (world)
// NORMAL    = velocity.xyz, lifetime.w
// TEXCOORD0 = size.x, age.y, seed.z, type.w
// COLOR0    = baseColor.rgb, emissive.a
// SV_VertexID = Corner index (0..5)

struct VSIn
{
    float3 pos     : POSITION;   // particle center
    float4 velLife : NORMAL;     // velocity.xyz, lifetime.w
    float4 param   : TEXCOORD0;  // size.x, age.y, seed.z, type.w
    float4 col     : COLOR0;     // baseColor.rgb, emissive.a
    uint   vID     : SV_VertexID;
};

struct VSOut
{
    float4 sv      : SV_POSITION;
    float3 wpos    : TEXCOORD0;
    float2 uv      : TEXCOORD1;
    float4 col     : TEXCOORD2;
    float4 ageLife : TEXCOORD3;  // x=age/life, y=size, z=type, w=emissive
    float  depth   : TEXCOORD4;  // for soft particles
    float3 velocity: TEXCOORD5;  // for motion-based effects
};

// Hash for procedural variation
float Hash11(float p)
{
    p = frac(p * 0.1031f);
    p *= p + 33.33f;
    p *= p + p;
    return frac(p);
}

float Hash13(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.yzx + 33.33f);
    return frac((p.x + p.y) * p.z);
}

float3 Hash33(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.yzx + 33.33f);
    p = frac((p.xxy + p.yxx) * p.zyx);
    return p;
}

// Smooth radial falloff for soft particle edges
float SoftCircle(float2 uv, float softness)
{
    float d = length(uv * 2.0f - 1.0f);
    return 1.0f - smoothstep(1.0f - softness, 1.0f, d);
}

// Sparkle shape for spark particles
float SparkShape(float2 uv, float seed)
{
    float2 c = uv * 2.0f - 1.0f;
    float a = atan2(c.y, c.x);
    float r = length(c);
    float points = 4.0f;
    float star = cos(a * points + Hash11(seed) * 0.5f) * 0.5f + 0.5f;
    return smoothstep(0.3f, 0.0f, r * (1.0f + star * 0.5f));
}

// Smoke/dust soft blob with temporal turbulence
float SmokeShape(float2 uv, float seed, float time)
{
    float2 c = uv * 2.0f - 1.0f;
    float r = length(c);
    float a = atan2(c.y, c.x);
    float turb = sin(a * 3.0f + time * 0.5f + Hash11(seed * 7.3f)) * 0.15f;
    float n = Fbm2Low(float2(uv.x * 4.0f + time * 0.1f, uv.y * 4.0f - time * 0.07f) + seed * 13.7f);
    return smoothstep(1.0f, 0.3f + turb, r + n * 0.2f);
}

// ============ NEW: Water Splash Crown Shape ============
// Simulates the crown formation when a droplet hits water surface
float WaterSplashCrown(float2 uv, float age, float seed)
{
    float2 c = uv * 2.0f - 1.0f;
    float r = length(c);
    float a = atan2(c.y, c.x);
    
    // Crown: multiple outward spikes that grow then collapse
    float crownPhase = age * AG_PI * 2.0f; // 0->2PI over lifetime
    float crownRadius = crownPhase * 0.8f;
    float crownWidth = 0.08f * (1.0f - age);
    
    // Base ring
    float ring = 1.0f - smoothstep(crownRadius - crownWidth, crownRadius + crownWidth, r);
    
    // Spike modulation (8-12 spikes for crown)
    float spikeCount = 10.0f + Hash11(seed) * 4.0f;
    float spikes = cos(a * spikeCount + crownPhase * 2.0f) * 0.5f + 0.5f;
    spikes = pow(spikes, 3.0f) * (1.0f - age);
    
    // Central jet (upward splash)
    float jet = 1.0f - smoothstep(0.0f, 0.15f * (1.0f - age * 0.5f), r);
    jet *= (1.0f - age) * 2.0f;
    
    // Ripple waves on surface
    float ripple = sin(r * 30.0f - age * 20.0f + seed) * 0.1f * (1.0f - age);
    ripple *= smoothstep(0.3f, 1.0f, r);
    
    float shape = max(ring * (1.0f + spikes * 0.5f), jet) + ripple;
    
    // Add noise for organic feel
    float n = Fbm2Low(uv * 6.0f + float2(Misc.x * 0.5f, -Misc.x * 0.3f) + seed * 7.3f);
    shape *= lerp(1.0f, 0.7f, n * 0.3f);
    
    return saturate(shape);
}

// ============ NEW: Water Droplet Ripple ============
// Expanding ring ripple from droplet impact
float WaterRipple(float2 uv, float age, float seed, float maxRadius)
{
    float r = length(uv * 2.0f - 1.0f);
    float rippleR = age * maxRadius;
    float rippleWidth = 0.04f;
    float d = abs(r - rippleR);
    float ring = 1.0f - smoothstep(0.0f, rippleWidth, d);
    ring *= 1.0f - smoothstep(0.5f, 1.0f, age);
    return ring;
}

// ============ NEW: Sand Spray with Grain Displacement ============
float SandSprayShape(float2 uv, float age, float seed, float3 velocity)
{
    float2 c = uv * 2.0f - 1.0f;
    float r = length(c);
    float a = atan2(c.y, c.x);
    
    // Elliptical shape stretched along velocity direction
    float3 velDir = normalize(velocity);
    float2 stretchDir = normalize(float2(velDir.x, velDir.z));
    float stretch = dot(float2(cos(a), sin(a)), stretchDir);
    float ellipticalR = r * (1.0f - stretch * 0.3f);
    
    // Irregular edge with grain displacement
    float n1 = Fbm2Low(uv * 8.0f + seed * 13.7f);
    float n2 = Fbm2Low(uv * 16.0f - seed * 7.3f);
    float edge = 1.0f - smoothstep(0.85f, 1.0f, ellipticalR - n1 * 0.12f - n2 * 0.06f);
    
    // Settling: particles flatten over time
    float settle = 1.0f - age * 0.5f;
    edge *= settle;
    
    // Velocity-based internal flow lines
    float flow = sin(r * 20.0f - a * 5.0f - age * 10.0f) * 0.1f * (1.0f - age);
    
    return edge + flow;
}

// ============ NEW: Debris Tumbling ============
float DebrisShape(float2 uv, float age, float seed, float3 velocity, float3 angularVel)
{
    float2 c = uv * 2.0f - 1.0f;
    float r = length(c);
    float a = atan2(c.y, c.x);
    
    // Tumbling rotation over time
    float tumbleAngle = age * length(angularVel) * 10.0f + seed * 7.3f;
    float2 rotated = float2(
        cos(tumbleAngle) * c.x - sin(tumbleAngle) * c.y,
        sin(tumbleAngle) * c.x + cos(tumbleAngle) * c.y
    );
    
    // Irregular polygon-ish shape
    float n = Fbm2Low(rotated * 5.0f + seed * 11.3f);
    float shape = 1.0f - smoothstep(0.8f, 1.0f, length(rotated) - n * 0.15f);
    
    // Angular velocity based size modulation
    shape *= 1.0f - age * 0.2f;
    
    return shape;
}

// ============ NEW: Volumetric Light Scattering for Particles ============
// Computes light shaft contribution for dust/smoke in directional light
float3 ComputeLightShaft(float3 worldPos, float3 viewDir, float density)
{
    // Simplified volumetric scattering for particle clouds
    float cosTheta = dot(normalize(SunDir.xyz), -viewDir);
    float phase = RayleighPhase(cosTheta);
    
    // Single scattering approximation
    float3 scatter = SunColor.rgb * phase * density * 0.1f;
    
    // Mie forward scattering for dust
    float miePhase = MiePhase(cosTheta, 0.76f).x;
    scatter += SunColor.rgb * miePhase * density * 0.05f;
    
    return scatter;
}

VSOut VSMain(VSIn input)
{
    VSOut output;
    
    float3 worldPos = input.pos;
    float3 velocity = input.velLife.xyz;
    float lifetime = input.velLife.w;
    float size = input.param.x;
    float age = input.param.y;
    float seed = input.param.z;
    float ptype = input.param.w;
    
    float4 baseColor = input.col;
    float emissive = baseColor.a;
    
    // Age ratio [0,1]
    float ageRatio = (lifetime > 0.001f) ? saturate(age / lifetime) : 0.0f;
    
    // Size curve: start small, grow, then shrink
    float sizeCurve = sin(ageRatio * AG_PI); // 0->1->0
    float currentSize = size * sizeCurve * Extra.y;
    
    // Camera-facing billboard
    float3 toCamera = CameraPos.xyz - worldPos;
    float distToCamera = length(toCamera);
    float3 viewDir = normalize(toCamera);
    float3 worldUp = float3(0.0f, 1.0f, 0.0f);
    float3 right = normalize(cross(worldUp, viewDir));
    if (length(right) < 0.001f)
        right = float3(1.0f, 0.0f, 0.0f);
    float3 up = normalize(cross(viewDir, right));
    
    // Decode UV from vertex ID (6 verts per quad: 2 triangles)
    uint corner = input.vID % 6u;
    float2 corners[6] = {
        float2(-1, -1), float2(1, -1), float2(1, 1),
        float2(-1, -1), float2(1, 1), float2(-1, 1)
    };
    float2 uv = corners[corner] * 0.5f + 0.5f;
    
    // Apply billboard offset
    float3 offset = (right * (uv.x - 0.5f) + up * (uv.y - 0.5f)) * currentSize * 2.0f;
    worldPos += offset;
    
    output.wpos = worldPos;
    output.sv = mul(float4(worldPos, 1.0f), ViewProj);
    output.uv = uv;
    output.col = baseColor;
    output.ageLife = float4(ageRatio, currentSize, ptype, emissive * Extra.z);
    output.depth = output.sv.z / output.sv.w;
    output.velocity = velocity;
    
    return output;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float ageRatio = input.ageLife.x;
    float size = input.ageLife.y;
    float ptype = input.ageLife.z;
    float emissive = input.ageLife.w;
    
    float4 color = input.col;
    float alpha = color.a * Tint.a;
    
    // Type-specific shaping
    float shape = 1.0f;
    float softness = Extra.w;
    float3 velocity = input.velocity;
    
    if (ptype < 0.5f) {
        // Sand (0) - sharp with grain displacement
        shape = SandSprayShape(input.uv, ageRatio, color.r, velocity);
        softness = 0.3f;
    }
    else if (ptype < 1.5f) {
        // Dust (1) - very soft, turbulent
        shape = SmokeShape(input.uv, color.r * 31.7f, Misc.x);
        softness = 1.0f;
    }
    else if (ptype < 2.5f) {
        // Sparks (2) - star shaped, bright core
        shape = SparkShape(input.uv, color.r * 13.3f);
        // Add bright core
        float core = 1.0f - smoothstep(0.3f, 0.0f, length(input.uv * 2.0f - 1.0f));
        color.rgb = lerp(color.rgb, float3(1.0f, 0.9f, 0.6f), core * 0.5f);
        emissive = max(emissive, core * 2.0f);
    }
    else if (ptype < 3.5f) {
        // Smoke (3) - large soft blob with swirl
        shape = SmokeShape(input.uv, color.r * 7.3f, Misc.x);
        softness = 1.0f;
    }
    else if (ptype < 4.5f) {
        // ============ NEW: Water Splash (4) ============
        shape = WaterSplashCrown(input.uv, ageRatio, color.r);
        // Ripple ring underneath
        float ripple = WaterRipple(input.uv, ageRatio, color.r, 1.5f);
        shape = max(shape, ripple * 0.5f);
        
        // Water color: clear with sky reflection
        float3 waterColor = lerp(float3(0.1f, 0.2f, 0.35f), SkyParams.xxx * float3(0.6f, 0.7f, 0.9f), 0.5f);
        color.rgb = lerp(color.rgb, waterColor, 0.7f);
        emissive = 0.0f;
        softness = 0.2f;
    }
    else if (ptype < 5.5f) {
        // ============ NEW: Water Droplet Ripple (5) ============
        shape = WaterRipple(input.uv, ageRatio, color.r, 2.0f);
        color.rgb = lerp(float3(0.1f, 0.2f, 0.35f), SkyParams.xxx * float3(0.6f, 0.7f, 0.9f), 0.3f);
        emissive = 0.0f;
        softness = 0.1f;
    }
    else if (ptype < 6.5f) {
        // ============ NEW: Debris (6) ============
        shape = DebrisShape(input.uv, ageRatio, color.r, velocity, float3(0, 5, 0));
        // Debris color from base
        emissive = 0.0f;
        softness = 0.5f;
    }
    else {
        // Default fallback
        shape = SoftCircle(input.uv, softness);
    }
    
    // Age fade
    float fade = 1.0f - smoothstep(0.7f, 1.0f, ageRatio);
    alpha *= fade * shape;
    
    // Volumetric light scattering for dust/smoke
    float3 lightShaft = float3(0, 0, 0);
    if (ptype > 0.5f && ptype < 3.5f) { // dust or smoke
        float density = shape * alpha * 0.5f;
        lightShaft = ComputeLightShaft(input.wpos, normalize(CameraPos.xyz - input.wpos), density);
    }
    
    // Fog integration for distant particles
    float fog = HeightFog(input.wpos, CameraPos.xyz, FogParams.y, FogParams.z);
    color.rgb = lerp(color.rgb, FogColor.rgb, fog * 0.5f);
    alpha *= (1.0f - fog * 0.3f);
    
    // HDR output: emissive goes above 1.0 for emissive
    float3 hdrColor = color.rgb * color.a + float3(emissive, emissive * 0.8f, emissive * 0.4f) * emissive;
    hdrColor += lightShaft * alpha;
    
    return float4(hdrColor, alpha);
}

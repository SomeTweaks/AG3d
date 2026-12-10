// ---------------------------------------------------------------------------
// ParticleV2.hlsl - Soft round/sprite particles (sand spray, dust, sparks, smoke)
//   * Procedural camera-facing billboards with per-particle size/age/color/fade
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
    float4 SkyParams;     // x=intensity
    float4 ShadowParams;  // x=texel size, y=depth bias, z=strength, w=enabled
    float4 ViewportRect;
};

// Object constant buffer (register b1) - matches EditorApp::ObjectCB
// Extra.x = particle type (0=sand, 1=dust, 2=spark, 3=smoke)
// Extra.y = global size multiplier
// Extra.z = emissive intensity
// Extra.w = softness factor (0..1)
cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // rgb + global alpha multiplier
    float4 Extra;         // particle type, size mul, emissive, softness
    float4 Extra2;
    float4 Extra3;
};

// Per-instance data passed via vertex attributes (instanced draw)
// POSITION  = particle center (world space)
// NORMAL    = velocity (xyz) + lifetime (w)
// TEXCOORD0 = size (x), age (y), random seed (z), type (w)
// COLOR0    = base color (rgb), emissive multiplier (a)

struct VSIn
{
    float3 pos     : POSITION;   // particle center
    float4 velLife : NORMAL;     // velocity.xyz, lifetime.w
    float4 param   : TEXCOORD0;  // size.x, age.y, seed.z, type.w
    float4 col     : COLOR0;     // base color.rgb, emissive.a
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
    // 4-pointed star with noise perturbation
    float points = 4.0f;
    float star = cos(a * points + Hash11(seed) * 0.5f) * 0.5f + 0.5f;
    return smoothstep(0.3f, 0.0f, r * (1.0f + star * 0.5f));
}

// Smoke/dust soft blob with internal turbulence
float SmokeShape(float2 uv, float seed, float time)
{
    float2 c = uv * 2.0f - 1.0f;
    float r = length(c);
    float a = atan2(c.y, c.x);
    // Add subtle turbulence
    float turb = sin(a * 3.0f + time * 0.5f + Hash11(seed * 7.3f)) * 0.15f;
    float n = Fbm2Low(float2(uv.x * 4.0f + time * 0.1f, uv.y * 4.0f - time * 0.07f) + seed * 13.7f);
    return smoothstep(1.0f, 0.3f + turb + n * 0.2f, r);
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
    
    // Size fade: start small, grow, then shrink
    float sizeCurve = sin(ageRatio * AG_PI); // 0->1->0
    float currentSize = size * sizeCurve * Extra.y;
    
    // Camera-facing billboard
    float3 toCamera = CameraPos.xyz - worldPos;
    float distToCamera = length(toCamera);
    float3 viewDir = normalize(toCamera);
    
    // Build billboard basis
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
    
    if (ptype < 0.5f) {
        // Sand spray - sharp edges, slight noise
        shape = SoftCircle(input.uv, softness * 0.5f);
        float n = Fbm2Low(input.uv * 8.0f + color.r * 17.3f);
        shape *= lerp(1.0f, 0.7f, n * 0.3f);
    }
    else if (ptype < 1.5f) {
        // Dust - very soft, turbulent
        shape = SmokeShape(input.uv, color.r * 31.7f, Misc.x);
        softness = 1.0f;
    }
    else if (ptype < 2.5f) {
        // Sparks - star shaped, bright core
        shape = SparkShape(input.uv, color.r * 13.3f);
        // Add bright core
        float core = 1.0f - smoothstep(0.3f, 0.0f, length(input.uv * 2.0f - 1.0f));
        color.rgb = lerp(color.rgb, float3(1.0f, 0.9f, 0.6f), core * 0.5f);
        emissive = max(emissive, core * 2.0f);
    }
    else {
        // Smoke - large soft blob with internal swirl
        shape = SmokeShape(input.uv, color.r * 7.3f, Misc.x * 0.5f);
        softness = 1.0f;
    }
    
    // Age fade
    float fade = 1.0f - smoothstep(0.7f, 1.0f, ageRatio);
    alpha *= fade * shape;
    
    // Fog integration for distant particles
    float fog = HeightFog(input.wpos, CameraPos.xyz, FogParams.y, FogParams.z);
    color.rgb = lerp(color.rgb, FogColor.rgb, fog * 0.5f);
    alpha *= (1.0f - fog * 0.3f);
    
    // HDR output: emissive goes above 1.0
    float3 hdrColor = color.rgb * color.a + float3(emissive, emissive * 0.8f, emissive * 0.4f) * emissive;
    
    return float4(hdrColor, alpha);
}

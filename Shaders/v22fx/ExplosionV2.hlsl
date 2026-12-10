// ---------------------------------------------------------------------------
// ExplosionV2.hlsl - Shockwave ring + fireball + smoke column + heat haze
//   * Three layered billboards: shockwave (ring), fireball (core), smoke (column)
//   * Heat-haze distortion via normal perturbation (approximation)
//   * Flash light contribution via CB (Extra3 = flashPos, radius, intensity, time)
//   * Texture-free procedural, SM 5.0, Y-up LH CW
//   * Entry points: VSMain / PSMain
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

#include "../AG3DCommon.hlsli"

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
    float4 FogParams;
    float4 SkyParams;
    float4 ShadowParams;
    float4 ViewportRect;
};

cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // global color tint
    float4 Extra;         // x=age(0..1), y=maxRadius, z=flashIntensity, w=smokeHeight
    float4 Extra2;        // x=shockwaveWidth, y=fireballSize, z=smokeSpread, w=heatHazeStrength
    float4 Extra3;        // x=flashPosX, y=flashPosY, z=flashPosZ, w=flashDuration
};

// Instance data (6 vertices per layer = 18 verts per explosion)
// POSITION = layer center (world)
// NORMAL   = layer info: x=layer(0=shock,1=fire,2=smoke), y=seed, z=unused, w=unused
// TEXCOORD0= uv corner encoded for full-screen triangle expansion
// COLOR0   = layer color tint

struct VSIn
{
    float3 pos       : POSITION;
    float4 layerInfo : NORMAL;
    float2 uv        : TEXCOORD0;
    float4 col       : COLOR0;
    uint   vID       : SV_VertexID;
};

struct VSOut
{
    float4 sv   : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float2 uv   : TEXCOORD1;
    float4 col  : TEXCOORD2;
    float  layer: TEXCOORD3; // 0=shock, 1=fire, 2=smoke
    float  seed : TEXCOORD4;
};

float Hash11(float p)
{
    p = frac(p * 0.1031f);
    p *= p + 33.33f;
    p *= p + p;
    return frac(p);
}

float3 Hash33(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.yzx + 33.33f);
    p = frac((p.xxy + p.yxx) * p.zyx);
    return p;
}

// Ring shape for shockwave
float ShockwaveRing(float2 uv, float age, float width)
{
    float r = length(uv * 2.0f - 1.0f);
    float ringCenter = age; // expands from 0 to 1
    float d = abs(r - ringCenter);
    return 1.0f - smoothstep(0.0f, width, d);
}

// Fireball noise shape
float FireballShape(float2 uv, float seed, float time)
{
    float2 c = uv * 2.0f - 1.0f;
    float r = length(c);
    float a = atan2(c.y, c.x);
    // Base circle with noise displacement
    float n1 = Fbm2Low(float2(uv.x * 6.0f + time * 2.0f, uv.y * 6.0f - time * 1.5f) + seed * 17.3f);
    float n2 = Fbm2Low(float2(uv.x * 12.0f - time * 3.0f, uv.y * 12.0f + time * 2.0f) + seed * 31.7f);
    float edge = 1.0f - smoothstep(0.8f, 1.0f, r - n1 * 0.15f - n2 * 0.08f);
    // Internal turbulence
    float turb = sin(a * 5.0f + time * 8.0f + seed) * 0.1f * (1.0f - r);
    return edge + turb;
}

// Smoke column shape
float SmokeColumnShape(float2 uv, float seed, float time, float height)
{
    float2 c = uv * 2.0f - 1.0f;
    // Vertical column with billowing
    float n = Fbm2Low(float2(uv.x * 4.0f, uv.y * 8.0f + time * 0.3f) + seed * 11.3f);
    float sideFade = 1.0f - smoothstep(0.7f, 1.0f, abs(c.x) - n * 0.2f);
    float topFade = 1.0f - smoothstep(height * 0.8f, height, c.y + 1.0f);
    return sideFade * topFade;
}

VSOut VSMain(VSIn input)
{
    VSOut output;
    
    float3 worldPos = input.pos;
    float layer = input.layerInfo.x;
    float seed = input.layerInfo.y;
    float2 uv = input.uv;
    float4 color = input.col;
    
    float age = Extra.x;
    float maxRadius = Extra.y;
    float flashIntensity = Extra.z;
    float smokeHeight = Extra.w;
    
    float shockwaveWidth = Extra2.x;
    float fireballSize = Extra2.y;
    float smokeSpread = Extra2.z;
    float heatHazeStrength = Extra2.w;
    
    // Camera-facing billboard
    float3 toCamera = CameraPos.xyz - worldPos;
    float3 viewDir = normalize(toCamera);
    float3 worldUp = float3(0.0f, 1.0f, 0.0f);
    float3 right = normalize(cross(worldUp, viewDir));
    if (length(right) < 0.001f) right = float3(1.0f, 0.0f, 0.0f);
    float3 up = normalize(cross(viewDir, right));
    
    // Decode UV from vertex ID if not provided
    if (uv.x == 0.0f && uv.y == 0.0f) {
        uint corner = input.vID % 6u;
        float2 corners[6] = {
            float2(-1, -1), float2(1, -1), float2(1, 1),
            float2(-1, -1), float2(1, 1), float2(-1, 1)
        };
        uv = corners[corner] * 0.5f + 0.5f;
    }
    
    // Layer-specific size and vertical offset
    float currentSize = maxRadius;
    float3 verticalOffset = 0;
    
    if (layer < 0.5f) {
        // Shockwave: horizontal ring at ground level
        currentSize = maxRadius * age;
        verticalOffset = float3(0, 0.1f, 0); // slightly above ground
    }
    else if (layer < 1.5f) {
        // Fireball: sphere expanding then fading
        currentSize = fireballSize * sin(age * AG_PI) * maxRadius;
        verticalOffset = float3(0, maxRadius * 0.5f * sin(age * AG_PI), 0);
    }
    else {
        // Smoke column: rises and expands
        currentSize = smokeSpread * maxRadius * (0.3f + age * 1.5f);
        verticalOffset = float3(0, smokeHeight * age * maxRadius, 0);
    }
    
    worldPos += verticalOffset;
    
    // Apply billboard offset
    float3 offset = (right * (uv.x - 0.5f) + up * (uv.y - 0.5f)) * currentSize * 2.0f;
    worldPos += offset;
    
    output.wpos = worldPos;
    output.sv = mul(float4(worldPos, 1.0f), ViewProj);
    output.uv = uv;
    output.col = color * Tint;
    output.layer = layer;
    output.seed = seed;
    
    return output;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float age = Extra.x;
    float flashIntensity = Extra.z;
    float heatHazeStrength = Extra2.w;
    float layer = input.layer;
    float seed = input.seed;
    float2 uv = input.uv;
    float4 color = input.col;
    
    float alpha = color.a;
    float3 rgb = color.rgb;
    float emissive = 0.0f;
    
    if (layer < 0.5f) {
        // ============ SHOCKWAVE RING ============
        float ring = ShockwaveRing(uv, age, Extra2.x);
        // Add distortion noise to ring edges
        float n = Fbm2Low(uv * 16.0f + seed * 7.3f);
        ring *= lerp(1.0f, 0.6f, n);
        
        alpha *= ring;
        rgb = lerp(float3(1.0f, 0.8f, 0.4f), float3(0.6f, 0.3f, 0.1f), age) * ring;
        emissive = flashIntensity * ring * (1.0f - age) * 3.0f;
        
        // Heat haze: output normal perturbation in alpha channel for post-process
        // We encode distortion strength in .a for a follow-up distortion pass
        alpha = max(alpha, heatHazeStrength * ring * (1.0f - age) * 0.5f);
    }
    else if (layer < 1.5f) {
        // ============ FIREBALL CORE ============
        float shape = FireballShape(uv, seed, Misc.x);
        
        // Color gradient: white-hot center -> orange -> dark smoke
        float r = length(uv * 2.0f - 1.0f);
        float core = 1.0f - smoothstep(0.0f, 0.3f, r);
        float mid = 1.0f - smoothstep(0.3f, 0.7f, r);
        
        float3 hotColor = float3(1.0f, 0.95f, 0.7f);
        float3 midColor = float3(1.0f, 0.4f, 0.05f);
        float3 coolColor = float3(0.3f, 0.15f, 0.05f);
        
        rgb = lerp(coolColor, lerp(midColor, hotColor, core), mid);
        rgb = lerp(rgb, float3(0.1f, 0.05f, 0.02f), age); // fade to smoke
        
        alpha *= shape * (1.0f - age * 0.5f);
        emissive = (core * 5.0f + mid * 2.0f) * (1.0f - age * 0.3f) * flashIntensity;
    }
    else {
        // ============ SMOKE COLUMN ============
        float shape = SmokeColumnShape(uv, seed, Misc.x, Extra.w);
        
        // Swirling smoke with internal detail
        float n1 = Fbm2Low(uv * 8.0f + float2(Misc.x * 0.5f, -Misc.x * 0.3f) + seed * 13.7f);
        float n2 = Fbm2Low(uv * 16.0f - float2(Misc.x * 0.2f, Misc.x * 0.4f) + seed * 29.3f);
        
        float swirl = sin(atan2(uv.y - 0.5f, uv.x - 0.5f) * 3.0f + Misc.x * 2.0f) * 0.15f;
        shape *= lerp(1.0f, 0.5f, n1 * 0.5f + swirl);
        
        // Smoke color: dark gray to light gray based on age and height
        float heightFactor = uv.y; // 0 at bottom, 1 at top
        float3 bottomSmoke = float3(0.1f, 0.09f, 0.08f);
        float3 topSmoke = float3(0.35f, 0.33f, 0.3f);
        rgb = lerp(bottomSmoke, topSmoke, heightFactor);
        rgb = lerp(rgb, float3(0.05f, 0.04f, 0.03f), age * 0.5f); // darken over time
        
        alpha *= shape * saturate(1.0f - age * 0.7f);
        emissive = 0.0f;
    }
    
    // Fog integration
    float fog = HeightFog(input.wpos, CameraPos.xyz, FogParams.y, FogParams.z);
    rgb = lerp(rgb, FogColor.rgb, fog * 0.6f);
    alpha *= (1.0f - fog * 0.4f);
    
    // HDR output
    float3 hdrColor = rgb * alpha + float3(emissive, emissive * 0.7f, emissive * 0.3f);
    
    return float4(hdrColor, alpha);
}

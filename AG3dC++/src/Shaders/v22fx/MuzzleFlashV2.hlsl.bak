// ---------------------------------------------------------------------------
// MuzzleFlashV2.hlsl - Quick flash quad + glowing tracer line
//   * Flash: single camera-facing quad with procedural star/burst shape
//   * Tracer: camera-facing line ribbon with glow taper
//   * Flash light contribution via CB (Extra3 = flashPos, radius, intensity, time)
//   * Texture-free procedural, SM 5.0, Y-up LH CW
//   * Entry points: VSMain / PSMain (both flash and tracer in one shader,
//                  selected by Extra.x layer flag: 0=flash, 1=tracer)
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
    float4 Tint;          // global color tint (rgb), alpha = global intensity
    float4 Extra;         // x=layer(0=flash,1=tracer), y=age(0..1), z=size, w=duration
    float4 Extra2;        // flash: x=coreSize, y=burstSize, z=spikeCount, w=heatHaze
    //                  tracer: x=length, y=width, z=taper, w=glowIntensity
    float4 Extra3;        // x=flashPosX, y=flashPosY, z=flashPosZ, w=lightRadius
};

// Instance data (6 verts per quad for flash, 6 verts per segment for tracer)
// POSITION  = center (world) for flash, segment start for tracer
// NORMAL    = for tracer: segment direction (xyz), segment index (w)
// TEXCOORD0 = seed (x), variation (y), unused (zw)
// COLOR0    = base color (rgba)

struct VSIn
{
    float3 pos       : POSITION;
    float4 dirIdx    : NORMAL;
    float2 param     : TEXCOORD0;
    float4 col       : COLOR0;
    uint   vID       : SV_VertexID;
};

struct VSOut
{
    float4 sv   : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float2 uv   : TEXCOORD1;
    float4 col  : TEXCOORD2;
    float  layer: TEXCOORD3; // 0=flash, 1=tracer
    float  seed : TEXCOORD4;
    float  age  : TEXCOORD5;
};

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

// Flash: multi-layered star burst
float FlashShape(float2 uv, float seed, float age, float coreSize, float burstSize, float spikeCount)
{
    float2 c = uv * 2.0f - 1.0f;
    float r = length(c);
    float a = atan2(c.y, c.x);
    
    // Core: bright center circle
    float core = 1.0f - smoothstep(0.0f, coreSize * (1.0f + age * 2.0f), r);
    
    // Burst: expanding ring with spikes
    float burstR = burstSize * age;
    float burstWidth = 0.15f * (1.0f - age);
    float burst = 1.0f - smoothstep(burstR - burstWidth, burstR + burstWidth, r);
    
    // Spikes
    float spikes = 0.0f;
    if (spikeCount > 1.0f) {
        float spikePhase = a * spikeCount + seed * 7.3f;
        float spikeMod = cos(spikePhase) * 0.5f + 0.5f;
        spikes = spikeMod * burst * (1.0f - age);
    }
    
    // Noise perturbation
    float n = Fbm2Low(uv * 8.0f + seed * 13.7f + age * 5.0f);
    
    return max(core, burst + spikes) * (1.0f + n * 0.2f);
}

// Tracer: tapered glowing line
float TracerShape(float2 uv, float age, float taper, float glow)
{
    float2 c = uv * 2.0f - 1.0f;
    // Line runs along V (uv.y), width along U (uv.x)
    float halfWidth = 0.5f * (1.0f + c.y * taper); // taper toward end
    float lineVal = 1.0f - smoothstep(-halfWidth, halfWidth, c.x);
    
    // Fade along length
    float lengthFade = 1.0f - smoothstep(0.7f, 1.0f, c.y * 0.5f + 0.5f);
    lengthFade *= 1.0f - age * 0.5f; // global fade
    
    // Glow bloom
    float bloom = exp(-c.x * c.x * 20.0f) * glow * lengthFade;
    
    return lineVal * lengthFade + bloom;
}

VSOut VSMain(VSIn input)
{
    VSOut output;
    
    float layer = Extra.x; // 0=flash, 1=tracer
    float age = Extra.y;
    float size = Extra.z;
    float duration = Extra.w;
    
    float3 worldPos = input.pos;
    float2 uv;
    float seed = input.param.x;
    
    if (layer < 0.5f) {
        // ============ FLASH QUAD ============
        uint corner = input.vID % 6u;
        float2 corners[6] = {
            float2(-1, -1), float2(1, -1), float2(1, 1),
            float2(-1, -1), float2(1, 1), float2(-1, 1)
        };
        uv = corners[corner] * 0.5f + 0.5f;
        
        // Camera-facing
        float3 toCamera = CameraPos.xyz - worldPos;
        float3 viewDir = normalize(toCamera);
        float3 worldUp = float3(0.0f, 1.0f, 0.0f);
        float3 right = normalize(cross(worldUp, viewDir));
        if (length(right) < 0.001f) right = float3(1.0f, 0.0f, 0.0f);
        float3 up = normalize(cross(viewDir, right));
        
        float currentSize = size * Extra2.y * (1.0f + age); // expands
        float3 offset = (right * (uv.x - 0.5f) + up * (uv.y - 0.5f)) * currentSize * 2.0f;
        worldPos += offset;
    }
    else {
        // ============ TRACER RIBBON ============
        // Each segment is a quad aligned to direction
        // dirIdx.xyz = segment direction (normalized)
        // dirIdx.w = segment index (0..N-1)
        float3 dir = normalize(input.dirIdx.xyz);
        float segIndex = input.dirIdx.w;
        float numSegs = max(Extra2.x / Extra2.y, 1.0f);
        
        // UV: U across width, V along length
        uint corner = input.vID % 6u;
        float2 corners[6] = {
            float2(-1, 0), float2(1, 0), float2(1, 1),
            float2(-1, 0), float2(1, 1), float2(-1, 1)
        };
        uv = corners[corner] * 0.5f + 0.5f;
        uv.y = (segIndex + uv.y) / numSegs; // stack segments along V
        
        // Build ribbon basis
        float3 toCamera = CameraPos.xyz - worldPos;
        float3 viewDir = normalize(toCamera);
        float3 right = normalize(cross(viewDir, dir));
        if (length(right) < 0.001f) right = normalize(cross(float3(0,1,0), dir));
        
        float segLength = Extra2.x / numSegs;
        float currentWidth = Extra2.y * (1.0f - uv.y * Extra2.z); // taper
        
        float3 offset = right * (uv.x - 0.5f) * currentWidth * 2.0f + dir * (uv.y - 0.5f) * segLength;
        worldPos += offset + dir * segIndex * segLength;
    }
    
    output.wpos = worldPos;
    output.sv = mul(float4(worldPos, 1.0f), ViewProj);
    output.uv = uv;
    output.col = input.col * Tint;
    output.layer = layer;
    output.seed = seed;
    output.age = age;
    
    return output;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float layer = input.layer;
    float age = input.age;
    float seed = input.seed;
    float2 uv = input.uv;
    float4 color = input.col;
    
    float alpha = color.a * Tint.a;
    float3 rgb = color.rgb;
    float emissive = 0.0f;
    
    if (layer < 0.5f) {
        // ============ FLASH ============
        float shape = FlashShape(uv, seed, age, Extra2.x, Extra2.y, Extra2.z);
        
        // Core color: white-hot -> yellow -> orange
        float core = 1.0f - smoothstep(0.0f, 0.3f, length(uv * 2.0f - 1.0f));
        float3 hotWhite = float3(1.0f, 1.0f, 0.9f);
        float3 yellow = float3(1.0f, 0.85f, 0.3f);
        float3 orange = float3(1.0f, 0.4f, 0.05f);
        float3 darkRed = float3(0.5f, 0.1f, 0.02f);
        
        rgb = lerp(darkRed, lerp(orange, lerp(yellow, hotWhite, core), age), age);
        
        alpha *= shape * (1.0f - age * age); // quadratic fade
        emissive = (core * 20.0f + (1.0f - core) * 5.0f) * shape * (1.0f - age) * Extra2.w;
        
        // Heat haze strength in alpha for post-process distortion
        alpha = max(alpha, Extra2.w * shape * (1.0f - age) * 0.3f);
    }
    else {
        // ============ TRACER ============
        float shape = TracerShape(uv, age, Extra2.z, Extra2.w);
        
        // Tracer color: bright head, fading tail
        float3 tracerHead = float3(1.0f, 0.7f, 0.2f);
        float3 tracerTail = float3(0.6f, 0.2f, 0.05f);
        rgb = lerp(tracerTail, tracerHead, 1.0f - uv.y);
        
        alpha *= shape * (1.0f - age);
        emissive = Extra2.w * shape * (1.0f - uv.y) * (1.0f - age) * 3.0f;
    }
    
    // Distance fade
    float dist = length(input.wpos - CameraPos.xyz);
    float distFade = 1.0f - smoothstep(5.0f, 100.0f, dist);
    alpha *= distFade;
    emissive *= distFade;
    
    // Fog
    float fog = HeightFog(input.wpos, CameraPos.xyz, FogParams.y, FogParams.z);
    rgb = lerp(rgb, FogColor.rgb, fog * 0.4f);
    alpha *= (1.0f - fog * 0.2f);
    
    // HDR output
    float3 hdrColor = rgb * alpha;
    if (emissive > 0.0f) {
        // Flash: white-hot core with color fringe
        hdrColor += float3(emissive, emissive * 0.8f, emissive * 0.4f);
    }
    
    return float4(hdrColor, alpha);
}

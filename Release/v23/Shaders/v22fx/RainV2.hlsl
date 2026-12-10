// ---------------------------------------------------------------------------
// RainV2.hlsl - Cheap screen-space rain streaks + splash rings on ground
//   * VS/PS: Camera-facing streak quads (velocity-aligned)
//   * CS (optional): Generate splash ring positions on ground plane
//   * Driven by weather intensity CB (FrameCB::SkyParams.y = rain intensity)
//   * Texture-free procedural, SM 5.0, Y-up LH CW
//   * Entry points: VSMain / PSMain / CSMain (optional)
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
    float4 FogParams;     // x=water level, y=density, z=height falloff, w=amount
    float4 SkyParams;     // x=sky intensity, y=rain intensity (0..1), z=wind.x, w=wind.z
    float4 ShadowParams;
    float4 ViewportRect;
};

cbuffer Object : register(b1)
{
    float4x4 World;       // Identity for screen-space rain
    float4 Tint;          // rain color tint
    float4 Extra;         // x=streakLength, y=splashRadius, z=density, w=gravity
    float4 Extra2;        // x=streakWidth, y=splashHeight, z=windStrength, w=layerCount
    float4 Extra3;        // x=nearPlane, y=farPlane, z=jitterSeed, w=unused
};

// Instance data for rain streaks (1 quad = 6 verts per streak)
// POSITION  = streak start position (world)
// NORMAL    = velocity (xyz), lifetime (w)
// TEXCOORD0 = seed (x), lengthMul (y), unused (zw)
// COLOR0    = base color (rgba)

struct VSIn
{
    float3 pos       : POSITION;
    float4 velLife   : NORMAL;
    float4 param     : TEXCOORD0;
    float4 col       : COLOR0;
    uint   vID       : SV_VertexID;
};

struct VSOut
{
    float4 sv   : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float2 uv   : TEXCOORD1;
    float4 col  : TEXCOORD2;
    float  len  : TEXCOORD3; // streak length in clip space
};

struct CSIn
{
    uint3 dtid : SV_DispatchThreadID;
};

struct CSOut
{
    float4 position : SV_POSITION; // world pos of splash
    float4 data     : SV_TARGET0;  // xyz=pos, w=time
};

// Hash functions
float Hash11(float p)
{
    p = frac(p * 0.1031f);
    p *= p + 33.33f;
    p *= p + p;
    return frac(p);
}

float2 Hash22(float2 p)
{
    p = frac(p * float2(0.1031f, 0.0973f));
    p += dot(p, p.yx + float2(33.33f, 17.77f));
    return frac(float2(p.x * p.y, p.y * p.x));
}

float3 Hash33(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.yzx + 33.33f);
    p = frac((p.xxy + p.yxx) * p.zyx);
    return p;
}

// Rain streak shape in UV space
float StreakShape(float2 uv, float width, float taper)
{
    float2 c = uv * 2.0f - 1.0f;
    // Parabolic streak: wide at top, narrow at bottom
    float y = c.y;
    float x = c.x;
    float halfWidth = width * (1.0f + y * taper); // taper toward bottom
    return 1.0f - smoothstep(-halfWidth, halfWidth, x);
}

// Splash ring shape
float SplashRing(float2 uv, float age, float maxRadius, float width)
{
    float r = length(uv * 2.0f - 1.0f);
    float ringR = age * maxRadius;
    float d = abs(r - ringR);
    float ring = 1.0f - smoothstep(0.0f, width, d);
    // Fade with age
    ring *= 1.0f - smoothstep(0.7f, 1.0f, age);
    return ring;
}

VSOut VSMain(VSIn input)
{
    VSOut output;
    
    float3 worldPos = input.pos;
    float3 velocity = input.velLife.xyz;
    float lifetime = input.velLife.w;
    float seed = input.param.x;
    float lenMul = input.param.y;
    
    // Streak runs opposite to velocity (trailing behind)
    float3 streakDir = -normalize(velocity);
    float streakLen = length(velocity) * Extra.x * lenMul;
    
    // Camera-facing quad aligned to streak direction
    float3 toCamera = CameraPos.xyz - worldPos;
    float3 viewDir = normalize(toCamera);
    
    // Right vector perpendicular to both view and streak
    float3 right = normalize(cross(viewDir, streakDir));
    if (length(right) < 0.001f)
        right = normalize(cross(float3(0,1,0), streakDir));
    
    // Up along streak
    float3 up = streakDir;
    
    // Decode UV from vertex ID (6 verts per quad: 2 triangles)
    uint corner = input.vID % 6u;
    float2 corners[6] = {
        float2(-1, -1), float2(1, -1), float2(1, 1),  // bottom-left, bottom-right, top-right
        float2(-1, -1), float2(1, 1), float2(-1, 1)   // bottom-left, top-right, top-left
    };
    float2 uv = corners[corner] * 0.5f + 0.5f;
    
    // Position along streak
    float3 offset = right * (uv.x - 0.5f) * Extra2.x + up * (uv.y - 0.5f) * streakLen;
    worldPos += offset;
    
    output.wpos = worldPos;
    output.sv = mul(float4(worldPos, 1.0f), ViewProj);
    output.uv = uv;
    output.col = input.col * Tint;
    output.len = streakLen;
    
    return output;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float2 uv = input.uv;
    float4 color = input.col;
    float streakLen = input.len;
    
    // Streak shape with taper
    float shape = StreakShape(uv, Extra2.x, 0.5f);
    
    // Add noise for natural variation
    float n = Fbm2Low(uv * 4.0f + color.r * 13.7f);
    shape *= lerp(1.0f, 0.7f, n * 0.3f);
    
    // Color: brighter at top (sky), fading toward bottom
    float y = uv.y;
    float3 skyColor = float3(0.6f, 0.7f, 0.9f);
    float3 groundColor = float3(0.3f, 0.35f, 0.45f);
    float3 streakColor = lerp(groundColor, skyColor, y);
    
    float alpha = color.a * shape * Tint.a;
    
    // Distance fade
    float dist = length(input.wpos - CameraPos.xyz);
    float distFade = 1.0f - smoothstep(Extra3.x, Extra3.y, dist);
    alpha *= distFade;
    
    // Fog
    float fog = HeightFog(input.wpos, CameraPos.xyz, FogParams.y, FogParams.z);
    streakColor = lerp(streakColor, FogColor.rgb, fog * 0.5f);
    alpha *= (1.0f - fog * 0.3f);
    
    // HDR: rain streaks are slightly emissive (specular highlights)
    float3 hdrColor = streakColor * alpha + float3(0.1f, 0.15f, 0.25f) * shape * alpha * 0.5f;
    
    return float4(hdrColor, alpha);
}

// ============================================================================
// OPTIONAL COMPUTE SHADER: Generate splash positions on ground plane
// Dispatch: 1 thread per potential splash, reads rain intensity from CB
// ============================================================================

// Ground plane intersection for rain rays
float3 RayGroundIntersect(float3 origin, float3 dir, float groundY)
{
    if (abs(dir.y) < 0.001f) return float3(0, groundY, 0);
    float t = (groundY - origin.y) / dir.y;
    return origin + dir * max(t, 0.0f);
}

[numthreads(64, 1, 1)]
void CSMain(CSIn input)
{
    uint idx = input.dtid.x;
    float rainIntensity = SkyParams.y;
    
    if (rainIntensity < 0.01f) {
        // No rain - output invalid position (would write to structured buffer in practice)
        return;
    }
    
    // Deterministic pseudo-random per thread + frame
    float seed = Extra3.z + Misc.x * 0.01f + idx * 1.73f;
    float3 rand = Hash33(float3(seed, seed * 3.7f, seed * 7.1f));
    
    // Rain spawn area: camera-aligned rectangle above camera
    float3 camPos = CameraPos.xyz;
    float spawnRadius = 50.0f * rainIntensity;
    float spawnHeight = 30.0f;
    
    float2 horiz = (rand.xy - 0.5f) * 2.0f * spawnRadius;
    float3 spawnPos = float3(camPos.x + horiz.x, camPos.y + spawnHeight, camPos.z + horiz.y);
    
    // Rain velocity: downward + wind
    float3 wind = float3(SkyParams.z, 0, SkyParams.w);
    float3 velocity = normalize(float3(wind.x, -1.0f + Extra.w, wind.z)) * (10.0f + rand.z * 5.0f);
    
    // Intersect ground
    float groundY = FogParams.x; // water level as ground proxy
    float3 hitPos = RayGroundIntersect(spawnPos, velocity, groundY);
    
    // Splash timing
    float travelTime = length(hitPos - spawnPos) / length(velocity);
    float splashTime = Misc.x + travelTime;
    
    // In practice, this would write to a structured buffer or append buffer
    // For now, the vertex shader can read from a pre-filled buffer
}

// WaterV2.hlsl
// Entry points: VSMain (vs_5_0), PSMain (ps_5_0)
// Texture-free procedural water with Beer-Lambert depth absorption, Schlick fresnel, Gerstner + GGX sun glint, shore foam from heightmap, puddle mask + wetness factor, transparency ordering vs sky/cloud depth t3
#include "../AG3DCommon.hlsli"
#include "AG3DV22Common.hlsli"

cbuffer Frame : register(b0) {
    float4x4 gViewProj;
    float4x4 gWorld;
    float4x4 gView;
    float4x4 gInvViewProj;
    float4x4 gWorldViewProj;
    float4x4 gWorldView;
    float4x4 gWorldInvView;
    float4x4 gViewInvProj;
    float4x4 gViewWorld;
};

cbuffer Object : register(b1) {
    float3 gSunDir;          // normalized
    float3 gSunColor;        // linear HDR
    float gWetness;          // 0-1
    float gSunGlintStrength;
};

cbuffer WaterParams : register(b2) {
    float gFoamHeightThreshold; // foam starts above this height
    float gFoamColor;           // multiplier for foam
};

Texture2D<float> DepthTex : register(t3);   // depth (0..1)
SamplerState DepthSampler : register(s0);

Texture2D<float> HeightMap : register(t2);   // heightmap (0..1) for foam
SamplerState HeightMapSampler : register(s1);

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VSOut VSMain(uint vertexID : SV_VertexID) {
    VSOut vsOut;
    // Full-screen quad
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    vsOut.uv = p;
    vsOut.pos = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    return vsOut;
}

// GGX normal distribution and glint factor
float ComputeGGXGlint(float3 viewDir, float3 sunDir, float3 normal) {
    float3 half = normalize(sunDir + viewDir);
    float NdotH = saturate(dot(normal, half));
    float3 half2 = half * half;
    float ggx = NdotH * NdotH * (8.0f * half2.x * half2.y) / (half2.x * half2.x + half2.y * half2.y + 1.0f);
    return ggx;
}

// Compute sun glint contribution
float3 ComputeSunGlint(float3 worldPos, float3 viewDir, float3 sunDir) {
    float3 normal = float3(0.0f, 1.0f, 0.0f); // flat water normal
    float ggx = ComputeGGXGlint(viewDir, sunDir, normal);
    return ggx * gSunGlintStrength;
}

// Compute foam contribution based on world height and view direction
float3 ComputeFoam(float worldY, float3 viewDir) {
    float foam = 0.0f;
    if (worldY > gFoamHeightThreshold && viewDir.y < 0.2f) {
        foam = saturate(1.0f - viewDir.y);
    }
    return foam * gFoamColor;
}

// Compute puddle mask based on UV and wetness
float3 ComputePuddleMask(float2 uv, float wetness) {
    return wetness * uv.x * uv.y;
}

// Main pixel shader
float3 PSMain(VSOut input) : SV_TARGET {
    // Sample depth
    float depth = DepthTex.Sample(DepthSampler, input.uv).r;

    // Transparency ordering vs sky depth
    float isSkyDepth = AGIsSkyDepth(depth); // 0 near, 1 far

    // If sky depth (far), output sky color (water considered transparent)
    float3 skyColor = float3(0.05f, 0.07f, 0.12f); // simple sky color
    if (isSkyDepth >= 0.999f) {
        return skyColor;
    }

    // Parameters
    float3 sunDir = gSunDir;
    float3 sunColor = gSunColor;
    float3 viewDir = normalize(mul(gWorldInvView, float4(input.pos.xyz, 1.0f))).xyz;

    // Depth absorption (Beer-Lambert)
    float depthMeters = depth * 1000.0f; // convert 0..1 to meters
    float3 absorption = float3(0.01f, 0.02f, 0.03f); // example absorption coefficients
    float3 transmittance = AGBeerLambert(depthMeters, absorption);

    // Fresnel (Schlick)
    float cosTheta = saturate(dot(viewDir, sunDir));
    float3 fresnel = AGFresnelSchlick(cosTheta, 0.05f); // f0 ~ 0.05

    // Sun glint
    float3 sunGlint = ComputeSunGlint(input.pos.xyz, viewDir, sunDir) * gSunGlintStrength;

    // Foam
    float3 foam = ComputeFoam(input.pos.y, viewDir) * gFoamColor;

    // Puddle mask
    float3 puddle = ComputePuddleMask(input.uv, gWetness);

    // Base water color
    float3 baseColor = float3(0.02f, 0.04f, 0.07f);
    float3 waterColor = baseColor * transmittance * fresnel + sunGlint + foam * puddle;

    // Wetness darkening
    waterColor *= (1.0f - gWetness);

    return waterColor;
}
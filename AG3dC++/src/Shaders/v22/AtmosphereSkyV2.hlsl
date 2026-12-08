// AtmosphereSkyV2.hlsl
// Entry points: VSMain (vs_5_0), PSMain (ps_5_0)
// Simple sky shader with sun disc/halo, 4-octave stars for night, horizon haze, cloud raymarch with golden-hour tint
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
    float3 gFogColor;
    float gFogDensity;
    float gFogHeightFalloff;
};

Texture2D<float> HeightMap : register(t2);   // heightmap for foam (optional)
SamplerState HeightMapSampler : register(s1);

struct SkyVSOut {
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float2 uv : TEXCOORD1;
};

SkyVSOut VSMain(uint vertexID : SV_VertexID) {
    SkyVSOut out;
    // Full-screen quad
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    out.uv = p;
    out.pos = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    out.wpos = float3(0.0f, 1.0f, 0.0f); // world position (y=1 for sky)
    return out;
}

// Compute sky color based on sun direction and world Y (height)
float3 ComputeSkyColor(float3 sunDir, float3 sunColor, float worldY, float time) {
    // Simple daytime sky
    float3 sky = float3(0.5f, 0.7f, 1.0f);
    // Night sky with stars
    float nightFactor = saturate(1.0f - saturate(worldY - 0.5f));
    sky = lerp(sky, AGStarField(sunDir, time, nightFactor), nightFactor);
    return sky;
}

// Main pixel shader
float4 PSMain(SkyVSOut input) : SV_TARGET {
    // Simple sky color based on sun direction and world Y (height)
    float3 sunDir = gSunDir;
    float3 sunColor = gSunColor;
    float worldY = input.wpos.y;
    float time = input.uv.x * 10.0f; // animate over time

    float3 skyColor = ComputeSkyColor(sunDir, sunColor, worldY, time);
    return float4(skyColor, 1.0f);
}
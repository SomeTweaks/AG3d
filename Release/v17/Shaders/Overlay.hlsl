// ---------------------------------------------------------------------------
// Overlay.hlsl - editor grid / selection / brush lines.
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

#include "AG3DCommon.hlsli"

cbuffer Frame : register(b0)
{
    float4x4 ViewProj;
    float4x4 InvViewProj;
    float4x4 LightViewProj;
    float4 CameraPos;
    float4 SunDir;
    float4 SunColor;
    float4 Ambient;
    float4 Misc;
    float4 FogColor;
    float4 FogParams;
    float4 SkyParams;
    float4 ShadowParams;
};

cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;
    float4 Extra;
    float4 Extra2;
};

struct VSIn
{
    float3 pos : POSITION;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 sv  : SV_POSITION;
    float4 col : COLOR0;
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    output.sv = mul(mul(float4(input.pos, 1.0f), World), ViewProj);
    output.col = input.col * Tint;
    return output;
}

float4 PSMain(VSOut input) : SV_TARGET
{
#ifdef OVERLAY_DISPLAY_SPACE
    // The backbuffer already holds display-referred pixels, so the colour
    // is written unchanged. This variant is used for the editor overlay
    // that is drawn on top of the finished image.
    return float4(saturate(input.col.rgb), input.col.a);
#else
    // The scene target is linear HDR, so the authored display-referred
    // colour has to be converted to a linear radiance first. The composite
    // converts it back when it tonemaps the scene.
    float3 rgb = pow(saturate(input.col.rgb), 2.2f);
    return float4(rgb, input.col.a);
#endif
}

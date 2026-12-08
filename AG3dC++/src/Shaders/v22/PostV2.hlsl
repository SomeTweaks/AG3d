// PostV2.hlsl
// Entry points: VSFullscreen (vs_5_0), PSBright (ps_5_0), PSDownsample (ps_5_0), PSUpsample (ps_5_0), PSComposite (ps_5_0), PSFxaa (ps_5_0), PSOAO (ps_5_0)
// Post-processing effects: temporal SSAO/HBAO-lite, ACES tone mapping, soft-knee bloom, CAS sharpen, grain, vignette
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
    float4x4 gMisc; // x=time, y=width, z=height, w=exposure
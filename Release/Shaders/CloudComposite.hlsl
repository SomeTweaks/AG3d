// ---------------------------------------------------------------------------
// CloudComposite.hlsl - resolves the half resolution cloud buffer into the
// scene target.
//
// Why a half resolution buffer
// ----------------------------
// The volumetric cloud raymarch is by far the most expensive shader in the
// frame. Running it at full resolution forces the step count so low that the
// cloud silhouettes show the stepping of the discrete march, and the usual
// remedy - jittering the ray start - trades the stepping for a fine dither
// pattern that is just as objectionable.
//
// Running the march at half resolution changes the trade completely:
//
//   * The pixel count drops by a factor of four, so the step count can be
//     doubled without costing more than the full resolution pass did.
//   * The bilinear upsample averages four neighbouring samples, which turns
//     the remaining jitter noise into a smooth gradient instead of a visible
//     dot pattern.
//
// The resolve still has to hide the cloud behind the terrain, so it compares
// the depth of the cloud with the depth of the scene. The cloud depth is
// written in the same format the hardware depth buffer uses, so the
// comparison is a plain numeric one.
//
// The pass is alpha blended into the scene target, so the output is the
// cloud colour and its coverage.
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
    float4 Misc;          // x=time, y=width, z=height, w=exposure
    float4 FogColor;
    float4 FogParams;
    float4 SkyParams;
    float4 ShadowParams;
    float4 viewportRect;  // x, y, w, h of the 3D viewport in pixels
};

// The post-processing parameters travel as root 32-bit constants at b1. The
// resolve reuses the viewport rectangle and the target size from that block,
// so the two passes agree on where the 3D viewport sits on the screen.
cbuffer Post : register(b1)
{
    float4 postA;
    float4 postB;
    float4 postC;   // xy=viewport min, zw=viewport size (pixels)
    float4 postD;
    float4 postE;   // xy=full target size in pixels
    float4 postF;   // xy=cloud buffer size in pixels
    float4 postG;
    float4 postH;
};

Texture2D CloudColor : register(t0);   // rgb=linear HDR colour, a=coverage
Texture2D CloudDepth : register(t1);   // r=depth of the cloud
Texture2D SceneDepth : register(t2);   // full resolution hardware depth

// The resolve only ever samples inside its own textures, so it uses the
// clamped sampler. A wrapping sampler would pull the opposite side of the
// screen into the border pixels.
SamplerState ClampSampler : register(s2);

struct VSOut
{
    float4 sv : SV_POSITION;
    float2 uv : TEXCOORD0;
};

// Full-screen triangle. Three vertices cover the viewport, so there is no
// diagonal seam and no duplicated edge pixels.
VSOut VSMain(uint vertexId : SV_VertexID)
{
    static const float2 positions[3] = {
        float2(-1.0f, -1.0f),
        float2(-1.0f,  3.0f),
        float2( 3.0f, -1.0f),
    };
    VSOut output;
    const float2 p = positions[vertexId];
    output.sv = float4(p, 0.0f, 1.0f);
    output.uv = float2((p.x + 1.0f) * 0.5f, (1.0f - p.y) * 0.5f);
    return output;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const float2 pixel = input.sv.xy;
    const float2 fullSize = max(postE.xy, float2(1.0f, 1.0f));
    const float2 viewportMin = postC.xy;
    const float2 viewportSize = max(postC.zw, float2(1.0f, 1.0f));
    const float2 uv = (pixel - viewportMin) / viewportSize;

    // Outside the 3D viewport there is no cloud.
    if (uv.x < 0.0f || uv.y < 0.0f || uv.x > 1.0f || uv.y > 1.0f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    // The cloud buffer holds the viewport rectangle at half resolution, so
    // its texture coordinate is the same as the scene coordinate.
    const float2 cloudUV = pixel / fullSize;

    // The half resolution buffer is bilinearly upsampled, which averages the
    // four neighbouring samples. The residual jitter noise of the raymarch
    // is still visible as a fine lattice, so the cloud is read through a
    // small tent filter that spans one texel of the half resolution
    // buffer. Clouds are soft by nature, so the extra blur costs nothing
    // that the eye misses.
    const float2 halfTexel = 1.0f / max(postF.xy, float2(1.0f, 1.0f));
    float4 cloud = CloudColor.SampleLevel(ClampSampler, cloudUV, 0.0f) * 4.0f;
    cloud += CloudColor.SampleLevel(
        ClampSampler, cloudUV + float2(halfTexel.x, 0.0f), 0.0f);
    cloud += CloudColor.SampleLevel(
        ClampSampler, cloudUV - float2(halfTexel.x, 0.0f), 0.0f);
    cloud += CloudColor.SampleLevel(
        ClampSampler, cloudUV + float2(0.0f, halfTexel.y), 0.0f);
    cloud += CloudColor.SampleLevel(
        ClampSampler, cloudUV - float2(0.0f, halfTexel.y), 0.0f);
    cloud *= 0.125f;
    if (cloud.a <= 0.0f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    // The depth buffer uses the standard (not reversed) projection, so a
    // smaller value is closer to the camera. A cloud that sits behind the
    // geometry has to disappear.
    const float cloudDepth = CloudDepth.SampleLevel(ClampSampler, cloudUV, 0.0f).r;
    const float sceneDepth = SceneDepth.SampleLevel(ClampSampler, cloudUV, 0.0f).r;
    if (cloudDepth > sceneDepth)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    return float4(cloud.rgb, saturate(cloud.a));
}

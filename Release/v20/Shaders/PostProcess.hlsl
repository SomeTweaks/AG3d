// ---------------------------------------------------------------------------
// PostProcess.hlsl - HDR post-processing chain.
//
// The scene is rendered into a linear HDR target (R16G16B16A16_FLOAT) and
// this chain turns it into the final display-referred image:
//
//   scene (HDR) -> bright pass -> 4-level bloom pyramid -> composite
//   composite  -> filmic tonemap + vignette + grain -> LDR target
//   LDR target -> FXAA -> backbuffer
//
// Why this matters
// ---------------
// Before this existed every material shader applied its own tonemap and
// wrote straight into the UNORM backbuffer. That made three things
// impossible:
//
//   * Bloom - the sun, the specular highlights and the clouds were already
//     clamped to display range, so there was nothing left to bleed.
//   * Correct gamma - the terrain and the sky applied the 1/2.2 power but
//     the character and road shaders did not, so the props were visibly
//     darker than the landscape they stood on.
//   * Anti-aliasing - with no intermediate target there was nowhere to run
//     an edge filter from.
//
// The chain runs at half resolution for the bloom pyramid (the widest
// bloom kernel is far larger than a pixel, so the extra detail is thrown
// away anyway) and at full resolution for the composite and the edge
// filter.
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

// Post-processing parameters arrive as root 32-bit constants at b1. The
// layout is deliberately the same size as the object constant block so the
// root signature does not need a second constant space.
cbuffer Post : register(b1)
{
    float4 postA;   // x=bloom threshold, y=bloom knee, z=texel x, w=texel y
    float4 postB;   // x=bloom strength, y=vignette, z=grain, w=fxaa enable
    float4 postC;   // xy=viewport min, zw=viewport size (pixels)
    float4 postD;   // x=clear colour r, y=g, z=b, w=unused
    float4 postE;
    float4 postF;
    float4 postG;
    float4 postH;   // x=sharpen amount (0 or unset -> default 0.30 in PSComposite)
};

Texture2D SceneColor   : register(t0);
Texture2D BloomTexture : register(t1);
Texture2D LdrColor     : register(t2);
Texture2D DepthTexture : register(t3);  // Scene depth for SSAO + DoF
// The post chain only ever samples the interior of its source textures, so
// it uses the clamped sampler (s2). A wrapping sampler would pull the
// opposite side of the screen into the border pixels.
SamplerState ClampSampler : register(s2);
SamplerState LinearSampler : register(s1);

struct VSOut
{
    float4 sv : SV_POSITION;
    float2 uv : TEXCOORD0;
};

// Full-screen triangle. Three vertices cover the viewport, so there is no
// diagonal seam and no duplicated edge pixels.
VSOut VSFullscreen(uint vertexId : SV_VertexID)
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

// ---------------------------------------------------------------------------
// Bright pass.
//
// The first bloom level is written at half resolution, so this pass also
// downsamples: four bilinear taps of the full resolution scene are averaged
// and then run through a soft-knee threshold. Without the soft knee the
// bloom pops on and off as a highlight crosses the threshold, which is very
// visible on a moving sun glint.
// ---------------------------------------------------------------------------
float4 PSBright(VSOut input) : SV_TARGET
{
    // The scene lives in the viewport rectangle of the full resolution
    // target, so the source coordinate is rebuilt from the viewport
    // position and size.
    //
    // The pixels outside the viewport rectangle are never written by the
    // scene pass, so every sample is clamped to the rectangle. Without
    // the clamp the edge of the viewport would pull in undefined memory.
    const float2 sceneSize = max(postE.xy, float2(1.0f, 1.0f));
    const float2 viewportMin = postC.xy;
    const float2 viewportSize = max(postC.zw, float2(1.0f, 1.0f));
    const float2 sceneMin = viewportMin / sceneSize;
    const float2 sceneMax = (viewportMin + viewportSize) / sceneSize;
    const float2 sceneUV =
        clamp((viewportMin + input.uv * viewportSize) / sceneSize,
              sceneMin, sceneMax);
    const float2 texel = float2(postA.z, postA.w);
    float3 sum = 0.0f;
    sum += SceneColor.SampleLevel(
        ClampSampler,
        clamp(sceneUV + float2(-1.0f, -1.0f) * texel, sceneMin, sceneMax),
        0.0f).rgb;
    sum += SceneColor.SampleLevel(
        ClampSampler,
        clamp(sceneUV + float2( 1.0f, -1.0f) * texel, sceneMin, sceneMax),
        0.0f).rgb;
    sum += SceneColor.SampleLevel(
        ClampSampler,
        clamp(sceneUV + float2(-1.0f,  1.0f) * texel, sceneMin, sceneMax),
        0.0f).rgb;
    sum += SceneColor.SampleLevel(
        ClampSampler,
        clamp(sceneUV + float2( 1.0f,  1.0f) * texel, sceneMin, sceneMax),
        0.0f).rgb;
    float3 color = sum * 0.25f;

    // The threshold is applied to the exposed signal, so it keeps its meaning
    // when the exposure is changed: 1.0 is the point where the filmic curve
    // starts to clip. Without the exposure the threshold would depend on an
    // unrelated setting, and a bright but perfectly ordinary surface - a
    // white wall in direct sunlight - would bloom like a light source.
    const float threshold = postA.x;
    const float knee = max(postA.y, 1.0e-4f);
    const float exposure = max(Misc.w, 1.0e-4f);
    const float brightness = max(color.r, max(color.g, color.b)) * exposure;
    float soft = clamp(brightness - threshold + knee, 0.0f, 2.0f * knee);
    soft = soft * soft / (4.0f * knee);
    const float contribution =
        max(soft, brightness - threshold) / max(brightness, 1.0e-4f);
    return float4(color * contribution, 1.0f);
}

// ---------------------------------------------------------------------------
// Downsample.
//
// The thirteen-tap filter from the "Next Generation Post Processing" talk
// is used because a plain bilinear downsample of a bright highlight makes
// it flicker: the energy of the highlight changes which texels it lands on
// from frame to frame. The weighted taps keep the total energy stable.
// ---------------------------------------------------------------------------
float4 PSDownsample(VSOut input) : SV_TARGET
{
    const float2 t = float2(postA.z, postA.w);
    const float2 uv = input.uv;

    const float3 a = SceneColor.SampleLevel(ClampSampler, uv + t * float2(-2.0f,  2.0f), 0.0f).rgb;
    const float3 b = SceneColor.SampleLevel(ClampSampler, uv + t * float2( 0.0f,  2.0f), 0.0f).rgb;
    const float3 c = SceneColor.SampleLevel(ClampSampler, uv + t * float2( 2.0f,  2.0f), 0.0f).rgb;
    const float3 d = SceneColor.SampleLevel(ClampSampler, uv + t * float2(-2.0f,  0.0f), 0.0f).rgb;
    const float3 e = SceneColor.SampleLevel(ClampSampler, uv, 0.0f).rgb;
    const float3 f = SceneColor.SampleLevel(ClampSampler, uv + t * float2( 2.0f,  0.0f), 0.0f).rgb;
    const float3 g = SceneColor.SampleLevel(ClampSampler, uv + t * float2(-2.0f, -2.0f), 0.0f).rgb;
    const float3 h = SceneColor.SampleLevel(ClampSampler, uv + t * float2( 0.0f, -2.0f), 0.0f).rgb;
    const float3 i = SceneColor.SampleLevel(ClampSampler, uv + t * float2( 2.0f, -2.0f), 0.0f).rgb;
    const float3 j = SceneColor.SampleLevel(ClampSampler, uv + t * float2(-1.0f,  1.0f), 0.0f).rgb;
    const float3 k = SceneColor.SampleLevel(ClampSampler, uv + t * float2( 1.0f,  1.0f), 0.0f).rgb;
    const float3 l = SceneColor.SampleLevel(ClampSampler, uv + t * float2(-1.0f, -1.0f), 0.0f).rgb;
    const float3 m = SceneColor.SampleLevel(ClampSampler, uv + t * float2( 1.0f, -1.0f), 0.0f).rgb;

    const float3 result = e * 0.125f +
                          (a + c + g + i) * 0.03125f +
                          (b + d + f + h) * 0.0625f +
                          (j + k + l + m) * 0.125f;
    return float4(result, 1.0f);
}

// ---------------------------------------------------------------------------
// Upsample.
//
// A nine-tap tent filter, blended additively onto the next larger level.
// The tent is wider than a box filter, which gives the bloom its soft,
// almost circular falloff instead of the square shape a box filter leaves.
// ---------------------------------------------------------------------------
float4 PSUpsample(VSOut input) : SV_TARGET
{
    const float2 t = float2(postA.z, postA.w);
    const float2 uv = input.uv;

    float3 sum = 0.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2(-1.0f,  1.0f), 0.0f).rgb * 1.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2( 0.0f,  1.0f), 0.0f).rgb * 2.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2( 1.0f,  1.0f), 0.0f).rgb * 1.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2(-1.0f,  0.0f), 0.0f).rgb * 2.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv, 0.0f).rgb * 4.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2( 1.0f,  0.0f), 0.0f).rgb * 2.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2(-1.0f, -1.0f), 0.0f).rgb * 1.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2( 0.0f, -1.0f), 0.0f).rgb * 2.0f;
    sum += SceneColor.SampleLevel(ClampSampler, uv + t * float2( 1.0f, -1.0f), 0.0f).rgb * 1.0f;
    return float4(sum * (1.0f / 16.0f), 1.0f);
}

// ---------------------------------------------------------------------------
// SSAO (Screen Space Ambient Occlusion) helper.
//
// Reconstructs the view-space position from the depth buffer and samples
// the hemisphere around the normal for occlusion. Uses a spiral sample
// pattern with interleaved gradient noise to avoid banding.
// ---------------------------------------------------------------------------
float3 ReconstructViewPos(float2 uv, float depth)
{
    // depth is [0,1] from the D32 depth buffer; convert to NDC.
    //
    // uv here is a FULL-TARGET texture coordinate, but the 3D scene was
    // rasterised into the viewport sub-rectangle (postC) of that target, so
    // the clip-space NDC has to be rebuilt relative to the viewport, not the
    // whole texture. Without the remap every world-space reconstruction
    // (SSAO, DoF) is warped whenever side panels shrink the viewport, and the
    // error slides with the camera.
    const float2 pixel = uv * max(postE.xy, float2(1.0f, 1.0f));
    const float2 vpUV = (pixel - postC.xy) / max(postC.zw, float2(1.0f, 1.0f));
    const float2 ndc = float2(vpUV.x * 2.0f - 1.0f, 1.0f - vpUV.y * 2.0f);
    const float4 clip = float4(ndc, depth, 1.0f);
    const float4 view = mul(clip, InvViewProj);
    return view.xyz / max(view.w, 1e-5f);
}

float3 ReconstructViewNormal(float2 uv, float2 texel, float depth)
{
    const float depthL = DepthTexture.SampleLevel(ClampSampler, uv + float2(-texel.x, 0.0f), 0.0f).r;
    const float depthR = DepthTexture.SampleLevel(ClampSampler, uv + float2( texel.x, 0.0f), 0.0f).r;
    const float depthU = DepthTexture.SampleLevel(ClampSampler, uv + float2(0.0f, -texel.y), 0.0f).r;
    const float depthD = DepthTexture.SampleLevel(ClampSampler, uv + float2(0.0f,  texel.y), 0.0f).r;

    const float3 posL = ReconstructViewPos(uv + float2(-texel.x, 0.0f), depthL);
    const float3 posR = ReconstructViewPos(uv + float2( texel.x, 0.0f), depthR);
    const float3 posU = ReconstructViewPos(uv + float2(0.0f, -texel.y), depthU);
    const float3 posD = ReconstructViewPos(uv + float2(0.0f,  texel.y), depthD);

    const float3 dx = posR - posL;
    const float3 dy = posD - posU;
    float3 normal = normalize(cross(dx, dy));
    if (normal.z < 0.0f) normal = -normal;
    return normal;
}

float ComputeSSAO(float2 uv, float2 texel, float depth)
{
    if (depth >= 0.9999f) return 1.0f;  // Sky - no occlusion

    const float3 viewPos = ReconstructViewPos(uv, depth);
    const float3 viewNormal = ReconstructViewNormal(uv, texel, depth);

    // Sample kernel in tangent space, rotated by interleaved gradient noise
    const float noise = Hash21(uv * float2(Misc.y, Misc.z)) * 6.2831853f;
    const float2 rot = float2(cos(noise), sin(noise));

    const float radius = clamp(0.5f / max(-viewPos.z, 0.1f), 0.05f, 2.0f);
    const float intensity = 1.6f;

    float occlusion = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        // Spiral pattern
        const float angle = (float(i) / 8.0f) * 6.2831853f + noise;
        const float r = (float(i) + 0.5f) / 8.0f;
        float2 offset = float2(cos(angle), sin(angle)) * r * radius * texel * 200.0f;

        const float sampleDepth = DepthTexture.SampleLevel(ClampSampler, uv + offset, 0.0f).r;
        const float3 samplePos = ReconstructViewPos(uv + offset, sampleDepth);

        const float3 diff = samplePos - viewPos;
        const float dist = length(diff);
        const float occ = max(0.0f, dot(viewNormal, diff / max(dist, 1e-4f)) - 0.15f)
                        * saturate(1.0f - dist / radius);
        occlusion += occ;
    }
    occlusion = saturate(occlusion / 8.0f);

    return lerp(1.0f, 1.0f - occlusion * intensity, 0.85f);
}

// ---------------------------------------------------------------------------
// Depth of Field helper - gather bokeh blur based on depth
// ---------------------------------------------------------------------------
float3 ComputeDoF(float2 uv, float2 texel, float3 sharpColor)
{
    const float centerDepth = DepthTexture.SampleLevel(ClampSampler, uv, 0.0f).r;
    if (centerDepth >= 0.9999f) return sharpColor;  // Sky always sharp

    const float3 centerPos = ReconstructViewPos(uv, centerDepth);
    // Focus distance: auto-focus on center of screen
    const float focusDepth = DepthTexture.SampleLevel(ClampSampler, float2(0.5f, 0.5f), 0.0f).r;
    const float3 focusPos = ReconstructViewPos(float2(0.5f, 0.5f), focusDepth);

    const float focusDist = length(focusPos - CameraPos.xyz);
    const float pixelDist = length(centerPos - CameraPos.xyz);

    // Circle of confusion
    const float coc = saturate(abs(pixelDist - focusDist) / max(focusDist, 0.1f) * 3.0f);
    if (coc < 0.02f) return sharpColor;

    // Bokeh gather - 12 taps in a disc pattern
    float3 sum = sharpColor;
    float weight = 1.0f;
    const float radius = coc * 12.0f * texel.x;
    [unroll]
    for (int i = 0; i < 12; ++i)
    {
        const float angle = float(i) / 12.0f * 6.2831853f;
        const float r = sqrt((float(i) + 0.5f) / 12.0f);
        const float2 offset = float2(cos(angle), sin(angle)) * r * radius;
        sum += SceneColor.SampleLevel(ClampSampler, uv + offset, 0.0f).rgb;
        weight += 1.0f;
    }
    return sum / weight;
}

// ---------------------------------------------------------------------------
// Sun radial glow (god rays) - pure radial falloff from the sun's screen
// position. Does NOT use scene luminance for occlusion (that made trees
// block the rays). Only the sun itself creates the radial light.
// ---------------------------------------------------------------------------
float3 ComputeGodRays(float2 uv, float2 texel, float3 sceneColor)
{
    // Project sun direction to screen space. ViewProj yields VIEWPORT-relative
    // NDC, so the sun position has to be lifted into full-target texture
    // space (postC rect inside postE target) before it is compared with the
    // full-target uv of the pixel - mixing the two spaces made the glare
    // slide across the sky as the camera moved.
    const float4 sunClip = mul(float4(SunDir.xyz * 1000.0f + CameraPos.xyz, 1.0f), ViewProj);
    if (sunClip.w <= 0.0f) return 0.0f;
    const float3 sunNdc = sunClip.xyz / sunClip.w;
    const float2 sunUVvp = float2(sunNdc.x * 0.5f + 0.5f, 0.5f - sunNdc.y * 0.5f);
    const float2 sunUV = (postC.xy + sunUVvp * max(postC.zw, float2(1.0f, 1.0f))) /
                         max(postE.xy, float2(1.0f, 1.0f));

    // Five depth taps around the projected sun (centre + four cardinal
    // offsets). A tap is visible only when it sees the far-plane sky. This
    // visibility masks the disc and its corona behind buildings/terrain and
    // softly transitions at silhouettes instead of leaking through them.
    const float2 sunPixel = postC.xy + sunUVvp * max(postC.zw, float2(1.0f, 1.0f));
    const float2 sunTexel = 1.0f / max(postE.xy, float2(1.0f, 1.0f));
    const float2 occlusionOffset = max(sunTexel * 2.0f, texel * 2.0f);
    const float2 depthUV[5] = {
        sunPixel / max(postE.xy, float2(1.0f, 1.0f)),
        (sunPixel + float2(occlusionOffset.x, 0.0f)) / max(postE.xy, float2(1.0f, 1.0f)),
        (sunPixel - float2(occlusionOffset.x, 0.0f)) / max(postE.xy, float2(1.0f, 1.0f)),
        (sunPixel + float2(0.0f, occlusionOffset.y)) / max(postE.xy, float2(1.0f, 1.0f)),
        (sunPixel - float2(0.0f, occlusionOffset.y)) / max(postE.xy, float2(1.0f, 1.0f)),
    };
    float sunVisibility = 0.0f;
    [unroll] for (int tap = 0; tap < 5; ++tap)
    {
        const float depth = DepthTexture.SampleLevel(ClampSampler, depthUV[tap], 0.0f).r;
        sunVisibility += smoothstep(0.99965f, 0.99998f, depth) * 0.2f;
    }
    if (sunVisibility <= 0.001f)
        return 0.0f;

    // Distance from sun in screen space
    const float2 toSun = sunUV - uv;
    const float dist = length(toSun);

    // Restrained local halo; not a full-screen radial flare.
    if (dist > 0.42f) return 0.0f;

    // Pure radial falloff from sun - smooth analytic, no scene occlusion
    // Multiple radial bands for a "sunburst" look
    const float radialFalloff = exp(-dist * 8.0f);
    // Angular streaks for ray look (subtle)
    const float angle = atan2(toSun.y, toSun.x);
    const float streak = 0.85f + 0.15f * sin(angle * 24.0f + dist * 40.0f);

    // Intensity falls off with distance from sun
    const float intensity = radialFalloff * streak;

    // Sun color tinted warm
    const float3 rayColor = SunColor.rgb * float3(1.0f, 0.85f, 0.6f);

    // Add subtle animated shimmer
    const float shimmer = 0.9f + 0.1f * sin(Misc.x * 2.0f + dist * 20.0f);

    return rayColor * intensity * shimmer * sunVisibility * 0.018f;
}

float3 CompositeSunDisc(float2 uv)
{
    const float currentDepth = DepthTexture.SampleLevel(ClampSampler, uv, 0.0f).r;
    const float currentSky = smoothstep(0.99965f, 0.99998f, currentDepth);
    if (currentSky <= 0.001f)
        return 0.0f;
    const float4 sunClip = mul(float4(SunDir.xyz * 1000.0f + CameraPos.xyz, 1.0f), ViewProj);
    if (sunClip.w <= 0.0f)
        return 0.0f;
    const float3 ndc = sunClip.xyz / sunClip.w;
    if (ndc.z < 0.0f || ndc.z > 1.0f)
        return 0.0f;
    const float2 sunUVvp = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    const float2 sunUV = (postC.xy + sunUVvp * max(postC.zw, float2(1.0f, 1.0f))) /
                         max(postE.xy, float2(1.0f, 1.0f));
    const float2 sunPixel = sunUV * max(postE.xy, float2(1.0f, 1.0f));
    const float2 offset = 2.0f / max(postE.xy, float2(1.0f, 1.0f));
    const float2 taps[5] = {
        sunUV,
        sunUV + float2(offset.x, 0.0f),
        sunUV - float2(offset.x, 0.0f),
        sunUV + float2(0.0f, offset.y),
        sunUV - float2(0.0f, offset.y),
    };
    float visibility = 0.0f;
    [unroll] for (int i = 0; i < 5; ++i)
        visibility += smoothstep(0.99965f, 0.99998f,
                                 DepthTexture.SampleLevel(ClampSampler, taps[i], 0.0f).r) * 0.2f;
    const float d = length((uv - sunUV) * postE.xy);
    const float angularRadiusPixels = max(1.5f, 0.00465f * postC.w);
    const float disc = 1.0f - smoothstep(angularRadiusPixels * 0.75f,
                                         angularRadiusPixels * 1.25f, d);
    const float corona = exp(-d / max(angularRadiusPixels * 3.0f, 1.0f)) * 0.055f;
    const float3 warm = lerp(float3(1.0f, 0.36f, 0.12f),
                             SunColor.rgb, saturate(SunDir.y * 2.0f));
    return warm * (disc * 3.5f + corona) * visibility * currentSky;
}

// ---------------------------------------------------------------------------
// Composite.
//
// Combines the scene with the bloom, applies SSAO, DoF, the filmic curve,
// vignette, chromatic aberration, color grading and grain.
// ---------------------------------------------------------------------------
float4 PSComposite(VSOut input) : SV_TARGET
{
    // The scene was rendered into the viewport rectangle of the full
    // resolution target, so the texture coordinate has to be rebuilt from
    // the pixel position.
    const float2 pixel = input.sv.xy;
    const float2 viewportMin = postC.xy;
    const float2 viewportSize = max(postC.zw, float2(1.0f, 1.0f));
    const float2 uv = (pixel - viewportMin) / viewportSize;

    // Outside the 3D viewport the editor draws its own panels, so the
    // background has to match the clear colour of the backbuffer.
    if (uv.x < 0.0f || uv.y < 0.0f || uv.x > 1.0f || uv.y > 1.0f)
        return float4(postD.rgb, 1.0f);

    // Scene UV for chromatic aberration sampling
    const float2 sceneUV = pixel / max(postE.xy, float2(1.0f, 1.0f));
    const float2 texel = 1.0f / max(postE.xy, float2(1.0f, 1.0f));
    const float depth = DepthTexture.SampleLevel(ClampSampler, sceneUV, 0.0f).r;

    // --- SSAO ---
    const float ssao = ComputeSSAO(sceneUV, texel, depth);

    // --- Sample scene with chromatic aberration ---
    const float2 caDir = (uv - 0.5f) * 2.0f;
    const float caAmount = dot(caDir, caDir) * 0.0012f;
    float3 color;
    color.r = SceneColor.SampleLevel(ClampSampler, sceneUV + caDir * caAmount * 1.5f, 0.0f).r;
    color.g = SceneColor.SampleLevel(ClampSampler, sceneUV, 0.0f).g;
    color.b = SceneColor.SampleLevel(ClampSampler, sceneUV - caDir * caAmount * 1.5f, 0.0f).b;

    // --- Apply SSAO (multiplicative, affects ambient/diffuse) ---
    color *= lerp(1.0f, ssao, 0.9f);

    // --- Depth of Field ---
    color = ComputeDoF(sceneUV, texel, color);

    // --- Bloom ---
    const float3 bloom = BloomTexture.SampleLevel(ClampSampler, uv, 0.0f).rgb;
    color += bloom * postB.x * 0.55f;

    // The sky pass runs before opaque geometry, so the depth-tested disc is
    // composited here after depth has been populated. This prevents the sun
    // from shining through any opaque mesh.
    color += CompositeSunDisc(sceneUV);

    // --- God rays (crepuscular) ---
    color += ComputeGodRays(sceneUV, texel, color);

    // --- Vignette (photographic, elliptical) ---
    const float2 centred = (uv - 0.5f) * float2(1.2f, 1.0f);
    const float radiusSquared = dot(centred, centred);
    color *= 1.0f - saturate(radiusSquared * postB.y);

    // --- Cheap 4-tap luma unsharp mask ---
    // Sharpens mullions, balcony edges and skyline silhouettes. Uses the
    // full-res texel and the raw scene colour; postH.x is the amount and
    // falls back to 0.30 when unset, so no C++ change is needed to enable it.
    const float sharpAmount = postH.x > 0.0f ? postH.x : 0.30f;
    {
        const float3 lumaWeights = float3(0.299f, 0.587f, 0.114f);
        const float3 cM = SceneColor.SampleLevel(ClampSampler, sceneUV, 0.0f).rgb;
        const float3 cN = SceneColor.SampleLevel(ClampSampler, sceneUV + float2(0.0f,  texel.y), 0.0f).rgb;
        const float3 cS = SceneColor.SampleLevel(ClampSampler, sceneUV + float2(0.0f, -texel.y), 0.0f).rgb;
        const float3 cE = SceneColor.SampleLevel(ClampSampler, sceneUV + float2( texel.x, 0.0f), 0.0f).rgb;
        const float3 cW = SceneColor.SampleLevel(ClampSampler, sceneUV + float2(-texel.x, 0.0f), 0.0f).rgb;
        const float lumaM = dot(cM, lumaWeights);
        const float lumaAvg = (lumaM + dot(cN, lumaWeights) + dot(cS, lumaWeights) +
                               dot(cE, lumaWeights) + dot(cW, lumaWeights)) * 0.2f;
        color *= 1.0f + clamp((lumaM - lumaAvg) / max(lumaM, 1e-4f), -0.5f, 0.5f) * sharpAmount;
    }

    // --- Tonemap with improved filmic curve ---
    color = Tonemap(color, Misc.w);

    // --- Color grading: lift/gamma/gain in display space ---
    // Subtle S-curve for contrast, warm highlights, cool shadows
    float luma = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    // Contrast S-curve
    color = color * color * (3.0f - 2.0f * color) * 0.3f + color * 0.7f;
    // Warm highlights / cool shadows split-tone
    color += float3(0.015f, 0.008f, -0.005f) * smoothstep(0.5f, 1.0f, luma);
    color += float3(-0.008f, -0.002f, 0.012f) * (1.0f - smoothstep(0.0f, 0.5f, luma));

    // --- Fine grain ---
    if (postB.z > 0.0f)
    {
        const float grain = Hash21(input.uv * float2(Misc.y, Misc.z) +
                                   Misc.x * 37.13f) - 0.5f;
        color += grain * postB.z;
    }

    return float4(saturate(color), 1.0f);
}

// ---------------------------------------------------------------------------
// FXAA.
//
// A condensed version of the FXAA 3.11 console filter: the luma of the
// centre pixel and its four diagonal neighbours decides whether there is an
// edge at all, the gradient picks the edge direction, and two samples along
// that direction are blended. Nine texture fetches per pixel.
// ---------------------------------------------------------------------------
float4 PSFxaa(VSOut input) : SV_TARGET
{
    const float2 texel = float2(postA.z, postA.w);
    const float2 uv = input.uv;

    const float3 rgbM = LdrColor.SampleLevel(ClampSampler, uv, 0.0f).rgb;

    // The edge filter can be switched off from the editor settings.
    if (postB.w < 0.5f)
        return float4(rgbM, 1.0f);

    const float3 rgbNW = LdrColor.SampleLevel(ClampSampler, uv + float2(-1.0f, -1.0f) * texel, 0.0f).rgb;
    const float3 rgbNE = LdrColor.SampleLevel(ClampSampler, uv + float2( 1.0f, -1.0f) * texel, 0.0f).rgb;
    const float3 rgbSW = LdrColor.SampleLevel(ClampSampler, uv + float2(-1.0f,  1.0f) * texel, 0.0f).rgb;
    const float3 rgbSE = LdrColor.SampleLevel(ClampSampler, uv + float2( 1.0f,  1.0f) * texel, 0.0f).rgb;

    const float3 lumaVector = float3(0.299f, 0.587f, 0.114f);
    const float lumaNW = dot(rgbNW, lumaVector);
    const float lumaNE = dot(rgbNE, lumaVector);
    const float lumaSW = dot(rgbSW, lumaVector);
    const float lumaSE = dot(rgbSE, lumaVector);
    const float lumaM  = dot(rgbM,  lumaVector);

    const float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    const float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    const float lumaRange = lumaMax - lumaMin;

    // Flat area: nothing to blend.
    if (lumaRange < max(0.0312, lumaMax * 0.125))
        return float4(rgbM, 1.0f);

    // Steepest diagonal gradient.
    float2 direction;
    direction.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    direction.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    const float reduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.03125,
                             0.0078125);
    const float reciprocalMinimum =
        1.0 / (min(abs(direction.x), abs(direction.y)) + reduce);
    direction = clamp(direction * reciprocalMinimum, -8.0, 8.0) * texel;

    const float3 rgbA = 0.5 *
        (LdrColor.SampleLevel(ClampSampler, uv + direction * (1.0 / 3.0 - 0.5), 0.0f).rgb +
         LdrColor.SampleLevel(ClampSampler, uv + direction * (2.0 / 3.0 - 0.5), 0.0f).rgb);
    const float3 rgbB = rgbA * 0.5 + 0.25 *
        (LdrColor.SampleLevel(ClampSampler, uv + direction * -0.5, 0.0f).rgb +
         LdrColor.SampleLevel(ClampSampler, uv + direction *  0.5, 0.0f).rgb);

    const float lumaB = dot(rgbB, lumaVector);
    if (lumaB < lumaMin || lumaB > lumaMax)
        return float4(rgbA, 1.0f);
    return float4(rgbB, 1.0f);
}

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
    // v22: luminance drives the soft knee so natural white highlights bloom
    // evenly, while a fraction of the peak channel keeps saturated emitters
    // (neon signs, sun glints) blooming on their hue. The exposure includes
    // the tonemap calibration scale so the threshold stays in "where ACES
    // starts to clip" units after the double-gamma removal.
    const float threshold = postA.x;
    const float knee = max(postA.y, 1.0e-4f);
    const float exposure = max(Misc.w, 1.0e-4f) * AG_TONEMAP_EXPOSURE_SCALE;
    const float lum = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    const float peak = max(color.r, max(color.g, color.b));
    const float brightness = max(lum, peak * 0.35f) * exposure;
    float soft = clamp(brightness - threshold + knee, 0.0f, 2.0f * knee);
    soft = soft * soft / (4.0f * knee);
    // Facade guard: the hard (non-knee) part only counts above 1.6x the
    // threshold, so ordinary sunlit surfaces (white concrete at ~2x the
    // threshold) keep most of their energy and stay crisp, while true light
    // sources (sun, emissive windows, 10x+) still bloom fully.
    const float hard = max(brightness - threshold * 1.6f, 0.0f);
    const float contribution =
        max(soft, hard) / max(brightness, 1.0e-4f);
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
// Full-target UV -> viewport-relative NDC. The 3D scene was rasterised into
// the viewport sub-rectangle (postC) of the full target (postE), so the
// clip-space NDC has to be rebuilt relative to the viewport, not the whole
// texture. Without the remap every world-space reconstruction (SSAO, DoF) is
// warped whenever side panels shrink the viewport, and the error slides with
// the camera.
float2 FullUVToNDC(float2 uv)
{
    const float2 pixel = uv * max(postE.xy, float2(1.0f, 1.0f));
    const float2 vpUV = (pixel - postC.xy) / max(postC.zw, float2(1.0f, 1.0f));
    return float2(vpUV.x * 2.0f - 1.0f, 1.0f - vpUV.y * 2.0f);
}

// depth is the raw [0,1] NDC z of the D32 depth buffer (0 near, 1 far).
float3 ReconstructViewPos(float2 uv, float depth)
{
    const float2 ndc = FullUVToNDC(uv);
    const float4 clip = float4(ndc, depth, 1.0f);
    const float4 view = mul(clip, InvViewProj);
    return view.xyz / max(view.w, 1e-5f);
}

// ---------------------------------------------------------------------------
// Depth helpers.
//
// DepthTexture (t3, root parameter 6) is the R32_FLOAT SRV of the D32_FLOAT
// scene depth buffer, so SampleSceneDepth().r is the raw [0,1] NDC z. The sky
// pass writes pos.z = pos.w (depth 1.0 = far plane), so anything above
// ~0.99965 is "sky": no opaque occluder in front of it.
// ---------------------------------------------------------------------------
float SampleSceneDepth(float2 uv)
{
    return DepthTexture.SampleLevel(ClampSampler, uv, 0.0f).r;
}

// 0 for opaque geometry, 1 for far-plane sky, smooth in between.
float DepthSkyFactor(float2 uv)
{
    return smoothstep(0.99965f, 0.99998f, SampleSceneDepth(uv));
}

// Clamps a full-target UV into the 3D viewport rectangle (postC inside postE)
// so filter kernels never pull in the undefined border texels of the scene
// colour / depth targets.
float2 ClampToViewportUV(float2 uv)
{
    const float2 sceneSize = max(postE.xy, float2(1.0f, 1.0f));
    const float2 vpMin = postC.xy / sceneSize;
    const float2 vpMax = (postC.xy + max(postC.zw, float2(1.0f, 1.0f))) / sceneSize;
    return clamp(uv, vpMin, vpMax);
}

// View-space metres covered by one pixel of the current render target at the
// given depth. Derived by stepping one pixel in NDC and unprojecting both
// points, so it is exact for any projection and stays correct when the chain
// runs at half resolution (only texel / postC change, never postE).
float ViewMetersPerPixel(float2 uv, float depth, float3 viewPos)
{
    const float2 vpSize = max(postC.zw, float2(1.0f, 1.0f));
    const float2 ndc = FullUVToNDC(uv);
    const float4 clipX = float4(ndc + float2(2.0f / vpSize.x, 0.0f), depth, 1.0f);
    const float4 viewX = mul(clipX, InvViewProj);
    const float3 posX = viewX.xyz / max(viewX.w, 1e-5f);
    return max(length(posX - viewPos), 1e-4f);
}

float3 ReconstructViewNormal(float2 uv, float2 texel, float depth)
{
    const float depthL = SampleSceneDepth(ClampToViewportUV(uv + float2(-texel.x, 0.0f)));
    const float depthR = SampleSceneDepth(ClampToViewportUV(uv + float2( texel.x, 0.0f)));
    const float depthU = SampleSceneDepth(ClampToViewportUV(uv + float2(0.0f, -texel.y)));
    const float depthD = SampleSceneDepth(ClampToViewportUV(uv + float2(0.0f,  texel.y)));

    const float3 posL = ReconstructViewPos(ClampToViewportUV(uv + float2(-texel.x, 0.0f)), depthL);
    const float3 posR = ReconstructViewPos(ClampToViewportUV(uv + float2( texel.x, 0.0f)), depthR);
    const float3 posU = ReconstructViewPos(ClampToViewportUV(uv + float2(0.0f, -texel.y)), depthU);
    const float3 posD = ReconstructViewPos(ClampToViewportUV(uv + float2(0.0f,  texel.y)), depthD);

    const float3 dx = posR - posL;
    const float3 dy = posD - posU;
    float3 normal = normalize(cross(dx, dy));
    if (normal.z < 0.0f) normal = -normal;
    return normal;
}

// ---------------------------------------------------------------------------
// SSAO (screen space ambient occlusion) - v22 HBAO-lite.
//
// Radius-aware: the world-space kernel radius is projected to a PIXEL radius
// per pixel via ViewMetersPerPixel, so near geometry gets a tight, detailed
// kernel and distant geometry a wide one. All offsets derive from the passed
// texel, so the same code is correct at full or half render resolution.
//
// Horizon-based: 8 directions x 2 steps march along each direction and take
// the MAX horizon angle, which is what gives creases and window reveals
// their depth (plain disc sampling only gives contact shadows).
//
// Bilateral: every tap is weighted by its signed distance from the centre
// tangent plane. A foreground pixel at a depth edge ignores the background
// samples across the edge, so no halo is drawn around foreground silhouettes.
//
// Temporally stable without a history buffer: the kernel is rotated per pixel
// by gradient noise derived from the pixel coordinate (fixed per pixel, so
// it never crawls), and the AO fades out beyond ~140 m where the depth
// buffer is too coarse to resolve the kernel. Fixed loop bounds, no dynamic
// indexing: SM5.0-safe.
// ---------------------------------------------------------------------------
float ComputeSSAO(float2 uv, float2 texel, float depth)
{
    if (depth >= 0.9999f) return 1.0f;  // Sky - no occlusion

    const float3 viewPos = ReconstructViewPos(uv, depth);
    const float3 viewNormal = ReconstructViewNormal(uv, texel, depth);

    // Per-pixel rotation of the kernel (interleaved gradient noise). The
    // pattern is fixed per pixel, so the AO is temporally stable frame to
    // frame without needing a history buffer.
    const float2 pix = uv / max(texel, float2(1e-7f, 1e-7f));
    const float noise = Hash21(pix) * 6.2831853f;

    // World-space radius: large nearby, shrinking with distance.
    const float viewDist = max(-viewPos.z, 0.1f);
    const float worldRadius = clamp(2.2f / (1.0f + viewDist * 0.08f),
                                    0.1f, 1.6f);

    // Project the world radius into pixels of the current render target.
    const float metersPerPixel = ViewMetersPerPixel(uv, depth, viewPos);
    const float maxRadiusPixels = min(40.0f, 0.05f * max(postC.z, postC.w));
    const float radiusPixels = clamp(worldRadius / metersPerPixel,
                                     1.5f, maxRadiusPixels);

    // v22: fade the AO out in the far field. There one depth texel covers
    // many metres, the kernel radius clamps at maxRadiusPixels, and the raw
    // result is noise that crawls as the camera moves; the height fog already
    // carries the depth cue out there.
    const float distanceFade = saturate(1.0f - viewDist / 140.0f);

    const float intensity = 1.55f;
    const float bias = 0.18f;

    // HBAO-lite: 8 directions x 2 steps along each direction. Marching along
    // a direction finds the horizon angle of the tangent plane instead of
    // sampling a fixed disc, which is what gives creases, corners and window
    // reveals their depth instead of the flat "contact-only" look of disc
    // sampling. Fixed loop bounds, no dynamic indexing: SM5.0-safe.
    float occlusion = 0.0f;
    [unroll]
    for (int d = 0; d < 8; ++d)
    {
        const float dirAngle = noise + float(d) * 0.7853981634f;
        const float2 dir = float2(cos(dirAngle), sin(dirAngle));
        float horizonOcc = 0.0f;
        [unroll]
        for (int s = 0; s < 2; ++s)
        {
            const float r = (float(s) + 1.0f) * 0.5f;  // 0.5 and 1.0 of the radius
            const float2 offset = dir * r * radiusPixels * texel;
            const float2 sampleUV = ClampToViewportUV(uv + offset);
            const float sampleDepth = SampleSceneDepth(sampleUV);
            if (sampleDepth >= 0.9999f)
                continue;  // sky sample: no occluder in this direction
            const float3 samplePos = ReconstructViewPos(sampleUV, sampleDepth);

            const float3 diff = samplePos - viewPos;
            const float dist = length(diff);
            // Horizon height above the tangent plane, normalised by distance.
            float occ = saturate(dot(viewNormal, diff / max(dist, 1e-4f)) - bias);
            // Smooth range falloff across the kernel radius.
            occ *= saturate(1.0f - dist / max(worldRadius * 1.5f, 1e-3f));
            // Bilateral plane weight: only geometry at or in front of the
            // centre surface occludes; background across a depth edge fades
            // smoothly, so no halo is drawn around foreground silhouettes.
            const float planeDist = dot(diff, viewNormal);
            occ *= exp(-abs(planeDist) / max(worldRadius * 0.35f, 0.02f));
            horizonOcc = max(horizonOcc, occ);
        }
        occlusion += horizonOcc;
    }
    occlusion = saturate(occlusion / 8.0f);

    const float ao = lerp(1.0f, 1.0f - occlusion * intensity, 0.9f);
    return lerp(1.0f, ao, 0.15f + 0.85f * distanceFade);
}

// ---------------------------------------------------------------------------
// Depth of Field helper - gather bokeh blur based on depth
// ---------------------------------------------------------------------------
float3 ComputeDoF(float2 uv, float2 texel, float3 sharpColor)
{
    const float centerDepth = SampleSceneDepth(uv);
    if (centerDepth >= 0.9999f) return sharpColor;  // Sky always sharp

    const float3 centerPos = ReconstructViewPos(uv, centerDepth);
    // Focus distance: auto-focus on the centre of the 3D VIEWPORT. The
    // viewport rect postC can be offset inside the full target postE, so
    // (0.5, 0.5) in full-target UV is NOT the screen centre in that case.
    const float2 focusUV =
        (postC.xy + 0.5f * max(postC.zw, float2(1.0f, 1.0f))) /
        max(postE.xy, float2(1.0f, 1.0f));
    const float focusDepth = SampleSceneDepth(focusUV);
    const float3 focusPos = ReconstructViewPos(focusUV, focusDepth);

    const float focusDist = length(focusPos - CameraPos.xyz);
    const float pixelDist = length(centerPos - CameraPos.xyz);

    // Circle of confusion
    const float coc = saturate(abs(pixelDist - focusDist) / max(focusDist, 0.1f) * 3.0f);
    if (coc < 0.02f) return sharpColor;

    // Bokeh gather - 12 taps in a disc pattern, clamped to the viewport so the
    // blur never pulls in undefined border texels. Radius is per-axis so the
    // disc stays circular on non-square viewports.
    float3 sum = sharpColor;
    float weight = 1.0f;
    const float2 radius = coc * 12.0f * texel;
    [unroll]
    for (int i = 0; i < 12; ++i)
    {
        const float angle = float(i) / 12.0f * 6.2831853f;
        const float r = sqrt((float(i) + 0.5f) / 12.0f);
        const float2 offset = float2(cos(angle), sin(angle)) * r * radius;
        sum += SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(uv + offset), 0.0f).rgb;
        weight += 1.0f;
    }
    return sum / weight;
}

// ---------------------------------------------------------------------------
// Sun radial glow (god rays) - pure radial falloff from the sun's screen
// position. Does NOT use scene luminance for occlusion (that made trees
// block the rays); occlusion comes from the depth buffer only: five taps at
// the projected sun PLUS a per-pixel current-depth gate with a smooth local
// silhouette, so the halo never leaks over foreground geometry.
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

    // Per-pixel current-depth gate: rays are added only where THIS pixel sees
    // the far-plane sky. Without it the radial halo leaks over buildings and
    // facades anywhere on screen whenever the sun itself is visible.
    const float currentSky = DepthSkyFactor(uv);
    if (currentSky <= 0.001f)
        return 0.0f;

    // Smooth silhouette: average the sky factor over a small cross around the
    // pixel, so a pixel right on an occluder edge gets a partial ray instead
    // of a hard on/off cut.
    const float2 silOff = 2.0f * texel;
    float localSky = currentSky;
    localSky += DepthSkyFactor(uv + float2( silOff.x, 0.0f));
    localSky += DepthSkyFactor(uv + float2(-silOff.x, 0.0f));
    localSky += DepthSkyFactor(uv + float2(0.0f,  silOff.y));
    localSky += DepthSkyFactor(uv + float2(0.0f, -silOff.y));
    localSky *= 0.2f;
    const float pixelGate = currentSky * lerp(0.3f, 1.0f, localSky);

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
        sunVisibility += DepthSkyFactor(depthUV[tap]) * 0.2f;
    }
    if (sunVisibility <= 0.001f)
        return 0.0f;

    // Distance from sun in aspect-correct screen units (1.0 = target height),
    // so the halo radius does not stretch on wide viewports.
    const float2 toSun = (sunUV - uv) * (postE.xy / max(postE.y, 1.0f));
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

    return rayColor * intensity * shimmer * sunVisibility * pixelGate * 0.016f;
}

float3 CompositeSunDisc(float2 uv)
{
    // Per-pixel current-depth gate: the disc is only drawn where this pixel
    // sees the far-plane sky, so opaque geometry always wins.
    const float currentSky = DepthSkyFactor(uv);
    if (currentSky <= 0.001f)
        return 0.0f;
    // Smooth silhouette: average the sky factor over a small cross around the
    // pixel so the disc edge softens over an occluder silhouette instead of
    // cutting hard.
    const float2 texel = 1.0f / max(postE.xy, float2(1.0f, 1.0f));
    const float2 silOff = 2.0f * texel;
    float localSky = currentSky;
    localSky += DepthSkyFactor(uv + float2( silOff.x, 0.0f));
    localSky += DepthSkyFactor(uv + float2(-silOff.x, 0.0f));
    localSky += DepthSkyFactor(uv + float2(0.0f,  silOff.y));
    localSky += DepthSkyFactor(uv + float2(0.0f, -silOff.y));
    localSky *= 0.2f;
    const float pixelGate = currentSky * lerp(0.3f, 1.0f, localSky);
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
        visibility += DepthSkyFactor(taps[i]) * 0.2f;
    const float d = length((uv - sunUV) * postE.xy);
    const float angularRadiusPixels = max(1.5f, 0.00465f * postC.w);
    const float disc = 1.0f - smoothstep(angularRadiusPixels * 0.75f,
                                         angularRadiusPixels * 1.25f, d);
    const float corona = exp(-d / max(angularRadiusPixels * 3.0f, 1.0f)) * 0.055f;
    const float3 warm = lerp(float3(1.0f, 0.36f, 0.12f),
                             SunColor.rgb, saturate(SunDir.y * 2.0f));
    return warm * (disc * 3.5f + corona) * visibility * pixelGate;
}

// ---------------------------------------------------------------------------
// Moon disc + halo for night (NeonNight). At night the editor's "sun"
// direction points below the horizon, so the moon is drawn opposite to it
// with a slightly lifted elevation. Same depth-occlusion path as the sun
// disc: per-pixel sky gate, 5-tap visibility around the projected position,
// so the moon never shines through buildings.
// ---------------------------------------------------------------------------
float3 CompositeMoonDisc(float2 uv)
{
    const float3 sunDir = normalize(SunDir.xyz);
    if (sunDir.y > 0.02f)
        return 0.0f;  // daytime: no moon
    const float3 moonDir = normalize(float3(-sunDir.x, max(-sunDir.y, 0.18f),
                                            -sunDir.z));

    const float currentSky = DepthSkyFactor(uv);
    if (currentSky <= 0.001f)
        return 0.0f;
    const float2 texel = 1.0f / max(postE.xy, float2(1.0f, 1.0f));
    const float2 silOff = 2.0f * texel;
    float localSky = currentSky;
    localSky += DepthSkyFactor(uv + float2( silOff.x, 0.0f));
    localSky += DepthSkyFactor(uv + float2(-silOff.x, 0.0f));
    localSky += DepthSkyFactor(uv + float2(0.0f,  silOff.y));
    localSky += DepthSkyFactor(uv + float2(0.0f, -silOff.y));
    localSky *= 0.2f;
    const float pixelGate = currentSky * lerp(0.3f, 1.0f, localSky);

    const float4 moonClip = mul(float4(moonDir * 1000.0f + CameraPos.xyz, 1.0f),
                                ViewProj);
    if (moonClip.w <= 0.0f)
        return 0.0f;
    const float3 ndc = moonClip.xyz / moonClip.w;
    if (ndc.z < 0.0f || ndc.z > 1.0f)
        return 0.0f;
    const float2 moonUVvp = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    const float2 moonUV = (postC.xy + moonUVvp * max(postC.zw, float2(1.0f, 1.0f))) /
                          max(postE.xy, float2(1.0f, 1.0f));
    const float2 offset = 2.0f / max(postE.xy, float2(1.0f, 1.0f));
    const float2 taps[5] = {
        moonUV,
        moonUV + float2(offset.x, 0.0f),
        moonUV - float2(offset.x, 0.0f),
        moonUV + float2(0.0f, offset.y),
        moonUV - float2(0.0f, offset.y),
    };
    float visibility = 0.0f;
    [unroll] for (int i = 0; i < 5; ++i)
        visibility += DepthSkyFactor(taps[i]) * 0.2f;
    if (visibility <= 0.001f)
        return 0.0f;

    const float d = length((uv - moonUV) * postE.xy);
    // Moon is slightly smaller than the sun disc.
    const float angularRadiusPixels = max(1.2f, 0.0032f * postC.w);
    const float disc = 1.0f - smoothstep(angularRadiusPixels * 0.8f,
                                         angularRadiusPixels * 1.2f, d);
    // Cool halo, much softer than the sun corona.
    const float halo = exp(-d / max(angularRadiusPixels * 4.0f, 1.0f)) * 0.028f;
    const float3 moonColor = float3(0.72f, 0.80f, 1.00f);
    // Subtle maria (lunar surface blotches) so the disc is not a flat dot.
    const float2 muv = (uv - moonUV) * postE.xy / max(angularRadiusPixels, 1.0f);
    const float maria = Fbm2Low(muv * 2.2f + 3.7f);
    const float body = lerp(1.0f, 0.82f + maria * 0.18f, disc);
    return moonColor * body * (disc * 1.6f + halo) * visibility * pixelGate;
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
    const float depth = SampleSceneDepth(sceneUV);

    // --- SSAO ---
    const float ssao = ComputeSSAO(sceneUV, texel, depth);

    // --- Sample scene with chromatic aberration ---
    const float2 caDir = (uv - 0.5f) * 2.0f;
    const float caAmount = dot(caDir, caDir) * 0.0012f;
    float3 color;
    color.r = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + caDir * caAmount * 1.5f), 0.0f).r;
    color.g = SceneColor.SampleLevel(ClampSampler, sceneUV, 0.0f).g;
    color.b = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV - caDir * caAmount * 1.5f), 0.0f).b;

    // --- Apply SSAO (multiplicative, affects ambient/diffuse) ---
    color *= lerp(1.0f, ssao, 0.9f);

    // --- Depth of Field ---
    color = ComputeDoF(sceneUV, texel, color);

    // --- CAS-style sharpening (8-tap luma unsharp with neighbourhood clamp) ---
    // Sharpens mullions, balcony edges and skyline silhouettes. Runs on the
    // raw scene colour BEFORE bloom/glare are added, so the halo edges are
    // not sharpened (facades stay crisp, glare stays soft). The 3x3 luma
    // min/max clamp (AMD CAS idea) guarantees the sharpened pixel can never
    // overshoot its neighbourhood, so it cannot push sunlit white concrete
    // into a clipped halo - the ACES shoulder stays in charge of highlights.
    // postH.x is the amount and falls back to 0.30 when unset, so no C++
    // change is needed to enable it.
    const float sharpAmount = postH.x > 0.0f ? postH.x : 0.30f;
    {
        const float3 lumaWeights = float3(0.299f, 0.587f, 0.114f);
        const float3 cM  = SceneColor.SampleLevel(ClampSampler, sceneUV, 0.0f).rgb;
        const float3 cN  = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2(0.0f,  texel.y)), 0.0f).rgb;
        const float3 cS  = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2(0.0f, -texel.y)), 0.0f).rgb;
        const float3 cE  = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2( texel.x, 0.0f)), 0.0f).rgb;
        const float3 cW  = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2(-texel.x, 0.0f)), 0.0f).rgb;
        const float3 cNE = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2( texel.x,  texel.y)), 0.0f).rgb;
        const float3 cNW = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2(-texel.x,  texel.y)), 0.0f).rgb;
        const float3 cSE = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2( texel.x, -texel.y)), 0.0f).rgb;
        const float3 cSW = SceneColor.SampleLevel(ClampSampler, ClampToViewportUV(sceneUV + float2(-texel.x, -texel.y)), 0.0f).rgb;
        const float lumaM = dot(cM, lumaWeights);
        const float lumaAvg = (lumaM + dot(cN, lumaWeights) + dot(cS, lumaWeights) +
                               dot(cE, lumaWeights) + dot(cW, lumaWeights) +
                               dot(cNE, lumaWeights) + dot(cNW, lumaWeights) +
                               dot(cSE, lumaWeights) + dot(cSW, lumaWeights)) * (1.0f / 9.0f);
        // Only sharpen where the neighbourhood actually has contrast.
        const float lumaMin = min(lumaM, min(min(dot(cN, lumaWeights), dot(cS, lumaWeights)),
                                     min(min(dot(cE, lumaWeights), dot(cW, lumaWeights)),
                                         min(min(dot(cNE, lumaWeights), dot(cNW, lumaWeights)),
                                             min(dot(cSE, lumaWeights), dot(cSW, lumaWeights))))));
        const float lumaMax = max(lumaM, max(max(dot(cN, lumaWeights), dot(cS, lumaWeights)),
                                     max(max(dot(cE, lumaWeights), dot(cW, lumaWeights)),
                                         max(max(dot(cNE, lumaWeights), dot(cNW, lumaWeights)),
                                             max(dot(cSE, lumaWeights), dot(cSW, lumaWeights))))));
        const float edge = saturate((lumaMax - lumaMin) * 6.0f);
        const float detail = clamp((lumaM - lumaAvg) / max(lumaAvg, 1e-4f), -0.5f, 0.5f);
        color *= 1.0f + detail * sharpAmount * edge;
        // CAS clamp: never leave the 3x3 neighbourhood range (per channel).
        color = clamp(color, min(min(min(cM, cN), min(cS, cE)), min(min(cW, cNE), min(cNW, min(cSE, cSW)))),
                           max(max(max(cM, cN), max(cS, cE)), max(max(cW, cNE), max(cNW, max(cSE, cSW)))));
    }

    // --- Bloom ---
    // Sampled in FULL-TARGET uv (sceneUV): the pyramid levels are fractions of
    // the full target and PSBright maps them through postC, so sampling with
    // the viewport-relative uv would read the wrong region whenever the
    // viewport is offset inside the target.
    const float3 bloom = BloomTexture.SampleLevel(ClampSampler, sceneUV, 0.0f).rgb;
    // Facade guard: on already-bright pixels (sunlit white concrete) the bloom
    // is attenuated so edges keep their contrast instead of washing out.
    const float sceneLuma = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    color += bloom * (postB.x * 0.55f) * saturate(1.2f - sceneLuma * 0.18f);

    // The sky pass runs before opaque geometry, so the depth-tested disc is
    // composited here after depth has been populated. This prevents the sun
    // from shining through any opaque mesh. Both glare terms are gated
    // per-pixel by the scene depth inside their helpers.
    const float3 glare = CompositeSunDisc(sceneUV) +
                         CompositeMoonDisc(sceneUV) +
                         ComputeGodRays(sceneUV, texel, color);
    // Soft-cap the glare so the filmic shoulder stays in charge: the sun disc
    // rolls off instead of hard-clipping and surfaces under the halo keep
    // their shading.
    const float glareLuma = dot(glare, float3(0.2126f, 0.7152f, 0.0722f));
    color += glare / (1.0f + glareLuma * 0.12f);

    // --- Vignette (photographic, elliptical, smooth-edged) ---
    const float2 centred = (uv - 0.5f) * float2(1.2f, 1.0f);
    const float radiusSquared = dot(centred, centred);
    color *= 1.0f - smoothstep(0.0f, 1.0f, radiusSquared) * postB.y * 0.9f;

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
    // Animated per-pixel hash (decorrelated per frame, no lattice), masked
    // slightly by luma so deep shadows do not sparkle: reads as film grain,
    // not noise.
    if (postB.z > 0.0f)
    {
        const float grain = HashGrain(input.sv.xy, Misc.x) - 0.5f;
        color += grain * postB.z * lerp(0.55f, 1.0f, luma);
    }

    return float4(saturate(color), 1.0f);
}

// ---------------------------------------------------------------------------
// FXAA.
//
// A condensed FXAA 3.11 console filter, extended but still a SINGLE pass:
//  * the luma of the centre pixel and its eight neighbours decides whether
//    there is an edge at all,
//  * the edge direction comes from the full 8-tap gradient (the four extra
//    axis taps resolve long near-horizontal/vertical edges - mullions,
//    balcony rails - along the correct axis, which the diagonal-only kernel
//    sometimes mis-angles),
//  * two samples along that direction are blended (rgbA/rgbB),
//  * a small sub-pixel term blends towards the neighbourhood average to
//    soften single-pixel stair-steps.
// Thirteen texture fetches per pixel. The filter never runs outside the 3D
// viewport (postC inside postE) so the editor panels stay pixel-crisp, and
// every sample UV is clamped into the viewport rect so the kernel cannot see
// the border texels.
// ---------------------------------------------------------------------------
float4 PSFxaa(VSOut input) : SV_TARGET
{
    const float2 texel = float2(postA.z, postA.w);
    const float2 uv = input.uv;

    const float3 rgbM = LdrColor.SampleLevel(ClampSampler, uv, 0.0f).rgb;

    // The edge filter can be switched off from the editor settings.
    if (postB.w < 0.5f)
        return float4(rgbM, 1.0f);

    // Outside the 3D viewport the editor draws its own panels: pass through.
    const float2 pixel = input.sv.xy;
    const float2 vpUV = (pixel - postC.xy) / max(postC.zw, float2(1.0f, 1.0f));
    if (vpUV.x < 0.0f || vpUV.y < 0.0f || vpUV.x > 1.0f || vpUV.y > 1.0f)
        return float4(rgbM, 1.0f);

    // All kernel samples are clamped into the viewport rect.
    const float2 suv = ClampToViewportUV(uv);

    const float3 rgbNW = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2(-1.0f, -1.0f) * texel), 0.0f).rgb;
    const float3 rgbNE = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2( 1.0f, -1.0f) * texel), 0.0f).rgb;
    const float3 rgbSW = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2(-1.0f,  1.0f) * texel), 0.0f).rgb;
    const float3 rgbSE = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2( 1.0f,  1.0f) * texel), 0.0f).rgb;
    const float3 rgbN  = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2( 0.0f, -1.0f) * texel), 0.0f).rgb;
    const float3 rgbS  = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2( 0.0f,  1.0f) * texel), 0.0f).rgb;
    const float3 rgbE  = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2( 1.0f,  0.0f) * texel), 0.0f).rgb;
    const float3 rgbW  = LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + float2(-1.0f,  0.0f) * texel), 0.0f).rgb;

    const float3 lumaVector = float3(0.299f, 0.587f, 0.114f);
    const float lumaNW = dot(rgbNW, lumaVector);
    const float lumaNE = dot(rgbNE, lumaVector);
    const float lumaSW = dot(rgbSW, lumaVector);
    const float lumaSE = dot(rgbSE, lumaVector);
    const float lumaN  = dot(rgbN,  lumaVector);
    const float lumaS  = dot(rgbS,  lumaVector);
    const float lumaE  = dot(rgbE,  lumaVector);
    const float lumaW  = dot(rgbW,  lumaVector);
    const float lumaM  = dot(rgbM,  lumaVector);

    const float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(min(lumaSW, lumaSE),
                                          min(min(lumaN, lumaS), min(lumaE, lumaW)))));
    const float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(max(lumaSW, lumaSE),
                                          max(max(lumaN, lumaS), max(lumaE, lumaW)))));
    const float lumaRange = lumaMax - lumaMin;

    // Flat area: nothing to blend.
    if (lumaRange < max(0.0312, lumaMax * 0.125))
        return float4(rgbM, 1.0f);

    // Edge direction from the full 8-tap gradient (perpendicular to it), so
    // axis-aligned edges blur along the correct axis.
    const float gradH = (lumaE + 0.5f * (lumaNE + lumaSE)) -
                        (lumaW + 0.5f * (lumaNW + lumaSW));
    const float gradV = (lumaN + 0.5f * (lumaNW + lumaNE)) -
                        (lumaS + 0.5f * (lumaSW + lumaSE));
    float2 direction;
    direction.x = -gradV - ((lumaNW + lumaNE) - (lumaSW + lumaSE)) * 0.5f;
    direction.y = -gradH + ((lumaNW + lumaSW) - (lumaNE + lumaSE)) * 0.5f;

    const float reduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.03125,
                             0.0078125);
    const float reciprocalMinimum =
        1.0 / (min(abs(direction.x), abs(direction.y)) + reduce);
    direction = clamp(direction * reciprocalMinimum, -8.0, 8.0) * texel;

    const float3 rgbA = 0.5 *
        (LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + direction * (1.0 / 3.0 - 0.5)), 0.0f).rgb +
         LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + direction * (2.0 / 3.0 - 0.5)), 0.0f).rgb);
    const float3 rgbB = rgbA * 0.5 + 0.25 *
        (LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + direction * -0.5), 0.0f).rgb +
         LdrColor.SampleLevel(ClampSampler, ClampToViewportUV(suv + direction *  0.5), 0.0f).rgb);

    const float lumaB = dot(rgbB, lumaVector);
    float3 rgbOut = (lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB;

    // Sub-pixel anti-aliasing: on detected edges, blend a little towards the
    // diagonal neighbourhood average to soften single-pixel stair-steps.
    const float lumaAvg = (lumaNW + lumaNE + lumaSW + lumaSE) * 0.25f;
    const float3 rgbAvg = (rgbNW + rgbNE + rgbSW + rgbSE) * 0.25f;
    const float subpix = saturate(abs(lumaM - lumaAvg) / max(lumaRange, 1e-4f)) * 0.35f;
    rgbOut = lerp(rgbOut, rgbAvg, subpix);

    return float4(rgbOut, 1.0f);
}

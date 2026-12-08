// ---------------------------------------------------------------------------
// AG3DV22Common.hlsli - v22-only shared helpers (agent B, src/Shaders/v22).
//
// Everything here is AG_-prefixed so it can never collide with
// AG3DCommon.hlsli (owned by render-tech A) when both are included.
// Each v22 shader includes "../AG3DCommon.hlsli" first, then this file.
// ---------------------------------------------------------------------------
#ifndef AG3D_V22_COMMON_HLSLI
#define AG3D_V22_COMMON_HLSLI

#include "../AG3DCommon.hlsli"

// ---------------------------------------------------------------------------
// Depth sentinels (v21 "t3 depth fix" contract, ENGINE_DOCS.md v21 notes).
//
// The scene depth SRV lives at DIFFERENT registers per pass:
//   * post chain (PostProcess/PostV2): t3  <- the v21-fixed binding
//   * water pass (ProceduralWater/WaterV2): t5 (t3 is the PAINT MAP there!)
//   * cloud resolve: t2
// The sky/cloud raymarch passes run BEFORE opaque depth exists and must NOT
// sample depth at all. The invariant that makes all passes agree: a raw
// [0,1] NDC depth >= AG_V22_DEPTH_SKY means "far plane = sky" (the sky VS
// outputs pos.z = pos.w). Post additionally soft-samples the band
// [0.99965, 0.99998] for silhouette smoothing.
// ---------------------------------------------------------------------------
static const float AG_V22_DEPTH_SKY      = 0.999f;
static const float AG_V22_DEPTH_SKY_LO   = 0.99965f;
static const float AG_V22_DEPTH_SKY_HI   = 0.99998f;

bool AGIsSkyDepth(float d) { return d >= AG_V22_DEPTH_SKY; }

// 0 for opaque geometry, 1 for far-plane sky, smooth in between (post use).
float AGDepthSkyFactor(float d)
{
    return smoothstep(AG_V22_DEPTH_SKY_LO, AG_V22_DEPTH_SKY_HI, d);
}

// ---------------------------------------------------------------------------
// Frame-CB wetness factor.
//
// WeatherSystem.wetness is not wired into FrameCB yet (the editor owns the
// frame upload), so the shader-visible wetness is the live cloud/storm
// coverage control SkyParams.w, exactly like AG3DCommon WeatherWetness01.
//
// EXTENSION POINT for the lead: when a dedicated weather float4 is added to
// the Frame cbuffer (b0), change ONLY this function to read it, e.g.
//     return saturate(Weather.w);
// Every v22 material then gets true wetness-driven puddles for free.
// ---------------------------------------------------------------------------
float AGWetness01(float cloudCoverage)
{
    return WeatherWetness01(cloudCoverage);
}

// Schlick fresnel with the pow(x,5) expanded into multiplies (hot path).
float AGFresnelSchlick(float cosTheta, float f0)
{
    const float x  = saturate(1.0f - cosTheta);
    const float x2 = x * x;
    return f0 + (1.0f - f0) * (x2 * x2 * x);
}

// Beer-Lambert transmittance over a path of length `depth` (metres) with
// per-channel absorption coefficients sigma_a (1/m): T = exp(-sigma_a * d).
float3 AGBeerLambert(float depth, float3 absorption)
{
    return exp(-max(depth, 0.0f) * absorption);
}

// ---------------------------------------------------------------------------
// Hash helpers (names are AG_-prefixed; AG3DCommon already owns Hash21).
// ---------------------------------------------------------------------------
float AGHash13(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.zyx + 31.32f);
    return frac((p.x + p.y) * p.z);
}

float2 AGHash23(float3 p)
{
    p = frac(p * float3(0.1031f, 0.1030f, 0.0973f));
    p += dot(p, p.yzx + 33.33f);
    return frac(float2((p.x + p.y) * p.z, (p.x + p.z) * p.y));
}

// pow(x,5) as multiplies - used on hot paths where dxc would emit a pow.
float AGPow5(float x)
{
    const float x2 = x * x;
    return x2 * x2 * x;
}

// ---------------------------------------------------------------------------
// Hash-based star field for the NeonNight preset. Three cell scales give a
// few bright stars and many dim ones (magnitude follows an h^8 power law),
// plus a faint milky-way band. Twinkle is a slow per-star sine so the field
// animates without flicker; the whole field fades out near the horizon.
// ---------------------------------------------------------------------------
float3 AGStarField(float3 dir, float time, float nightFactor)
{
    float3 stars = float3(0.0f, 0.0f, 0.0f);
    float3 p = dir * 80.0f;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        const float scale = float(1 << i);   // 1, 2, 4
        const float3 hp = floor(p * scale);
        const float3 fp = frac(p * scale);
        const float h = AGHash13(hp);
        const float h2 = h * h;
        const float h4 = h2 * h2;
        const float d = length(fp - 0.5f);
        const float size = smoothstep(0.060f - h * 0.030f, 0.0f,
                                      d * (6.0f + 10.0f * h));
        const float mag = h4 * h4 * 3.0f + h * 0.15f;   // h^8 power law
        const float twinkle = 0.80f + 0.20f * sin(time * (0.6f + h) +
                                                  h * 91.7f);
        const float3 tint = lerp(float3(0.72f, 0.80f, 1.00f),
                                 float3(1.00f, 0.93f, 0.82f), frac(h * 7.13f));
        stars += size * twinkle * mag * tint;
        p += float3(37.2f, 19.7f, 29.3f);
    }
    // Faint galactic band along a tilted great circle.
    const float band = exp(-pow(abs(dot(dir, normalize(float3(0.35f, 0.80f, 0.45f)))), 2.0f) * 6.0f);
    stars += float3(0.55f, 0.65f, 0.90f) *
             (Fbm2Low(dir.xz * 6.0f + dir.y * 3.0f) * 0.35f) * band;
    const float horizonFade = smoothstep(0.0f, 0.12f, dir.y);
    return stars * horizonFade * nightFactor;
}

#endif // AG3D_V22_COMMON_HLSLI

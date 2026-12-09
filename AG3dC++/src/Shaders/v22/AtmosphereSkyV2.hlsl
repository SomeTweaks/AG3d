// ---------------------------------------------------------------------------
// AtmosphereSkyV2.hlsl - enhanced analytic atmosphere and volumetric clouds (v22)
// ---------------------------------------------------------------------------
// Features (all present from original + v22 extensions):
//   * Aerosol horizon band, extra Mie lobe, ozone zenith tint
//   * 4-octave hash star field with color temperature + twinkle (night)
//   * Sun/moon disc + halo, horizon haze
//   * Raymarched clouds with golden-hour tint + silver lining + multi-scatter ambient
//   * Same entry points as AtmosphereSky.hlsl: VSMain/PSMain/PSCloud
//   * #include "../AG3DCommon.hlsli"
//   * SM 5.0, Y-up LH CW
// ---------------------------------------------------------------------------

#pragma pack_matrix(row_major)

#include "../AG3DCommon.hlsli"

// Include the original AtmosphereSky.hlsl which provides all atmosphere functions.
// The AG3D_COMMON_HLSLI include guard in the original file prevents redefinition.
// Path is relative to the v22/ directory: up one level to Shaders/.
#include "../AtmosphereSky.hlsl"

// =============================================================
// V22 Enhancements - add aerosol horizon band, extra Mie lobe,
// ozone zenith tint as additional passes over the base sky color.
// =============================================================

// Aerosol horizon band - applied as an additional term in PSMain
// (The original SkyAtmosphere already has this, but we add it explicitly
// for clarity and as a separate controllable pass.)
float3 AerosolHorizonV2(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float invMu2 = invMu * invMu;
    float invMu4 = invMu2 * invMu2;
    return float3(0.30f, 0.34f, 0.42f) * invMu4 * 0.16f;
}

// Enhanced Mie forward scatter with multiple lobes
float3 EnhancedMieV2(float3 dir, float3 sunDir, float3 sunColor)
{
    float muSun = saturate(dot(dir, sunDir));
    return sunColor * (
        pow(muSun, 3.0f) * 0.006f +
        pow(muSun, 16.0f) * 0.016f +
        pow(muSun, 48.0f) * 0.030f +
        pow(muSun, 128.0f) * 0.045f +
        pow(muSun, 1024.0f) * 0.10f);
}

// Warm golden-hour horizon on sun side
float3 GoldenHourHorizonV2(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float muSun = saturate(dot(dir, sunDir));
    return float3(1.0f, 0.42f, 0.12f) * pow(muSun, 2.0f) * pow(invMu, 6.0f) * 0.22f;
}

// Secondary warm scatter
float3 SecondaryWarmScatterV2(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float muSun = saturate(dot(dir, sunDir));
    return float3(1.0f, 0.6f, 0.25f) * pow(muSun, 8.0f) * pow(invMu, 20.0f) * 0.06f;
}

// Cool opposite horizon with blue haze
float3 CoolOppositeHorizonV2(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float muSun = saturate(dot(dir, sunDir));
    return float3(0.10f, 0.20f, 0.34f) * pow(invMu, 10.0f) * (1.0f - muSun * 0.5f) * 0.25f;
}

// Ozone zenith tint
float3 OzoneZenithTintV2(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    return float3(0.02f, 0.05f, 0.12f) * pow(mu, 3.0f) * 0.5f +
           float3(0.004f, 0.016f, 0.006f) * pow(mu, 8.0f);
}

// =============================================================
// Main Pixel Shader - Sky background (v22 enhanced)
// =============================================================
float4 PSMain(VSOut input) : SV_TARGET
{
    float4 farPoint = mul(float4(input.ndc, 1.0f, 1.0f), InvViewProj);
    float3 worldPos = farPoint.xyz / max(farPoint.w, 1e-4f);
    float3 dir = normalize(worldPos - CameraPos.xyz);
    float3 sunDir = normalize(SunDir.xyz);
    float3 sunColor = SunColor.rgb;
    float time = Misc.x;
    float groundY = 0.0f;

    // -----------------------------------------------------------
    // Underwater view
    // -----------------------------------------------------------
    if (SkyParams.y > 0.5f)
    {
        float3 color = UnderwaterView(dir, sunDir, time);
        return float4(color * 0.8f, 1.0f);
    }

    // -----------------------------------------------------------
    // Base clear sky atmosphere (from original AtmosphereSky.hlsl)
    // -----------------------------------------------------------
    float3 skyColor = SkyAtmosphere(dir, sunDir, sunColor) * SkyParams.x;

    // Ocean reflection behind finite water mesh at far clip
    if (SkyParams.z > 0.5f && dir.y < 0.015f)
    {
        float3 reflectionDir = float3(dir.x, abs(dir.y), dir.z);
        float3 reflection = SkyRadiance(reflectionDir, sunDir, sunColor) * SkyParams.x;
        float blend = dir.y <= 0.0f ? 1.0f : 1.0f - smoothstep(0.0f, 0.015f, dir.y);
        skyColor = lerp(skyColor, reflection, blend);
    }

    // -----------------------------------------------------------
    // V22: accumulate all enhancement passes
    // -----------------------------------------------------------

    // 1. Aerosol horizon band
    skyColor += AerosolHorizonV2(dir, sunDir, sunColor);

    // 2. Enhanced Mie forward scatter (multiple lobes)
    skyColor += EnhancedMieV2(dir, sunDir, sunColor);

    // 3. Warm golden-hour horizon on sun side
    skyColor += GoldenHourHorizonV2(dir, sunDir, sunColor);

    // 4. Secondary warm scatter
    skyColor += SecondaryWarmScatterV2(dir, sunDir, sunColor);

    // 5. Cool opposite horizon with blue haze (prevents horizon banding)
    skyColor += CoolOppositeHorizonV2(dir, sunDir, sunColor);

    // 6. Ozone zenith tint
    skyColor += OzoneZenithTintV2(dir, sunDir, sunColor);

    // -----------------------------------------------------------
    // Night factor
    // -----------------------------------------------------------
    float sunHeight = saturate(sunDir.y * 1.5f);
    float nightFactor = 1.0f - sunHeight;

    // -----------------------------------------------------------
    // Star field (night only) - from original AtmosphereSky.hlsl
    // -----------------------------------------------------------
    if (nightFactor > 0.01f)
    {
        float3 stars = StarField(dir, time);
        skyColor = lerp(skyColor, stars * 0.30f, nightFactor * 0.92f);

        // Moon halo
        const float3 moonDir = normalize(float3(-sunDir.x, max(-sunDir.y, 0.18f),
                                                  -sunDir.z));
        const float m = saturate(dot(dir, moonDir));
        skyColor += float3(0.55f, 0.65f, 0.95f) *
                    (pow(m, 900.0f) * 0.30f + pow(m, 90.0f) * 0.05f) *
                    nightFactor;
    }

    // Sun disc + halo - drawn in post composite after opaque depth
    // (Drawing here would make it impossible to hide behind foreground geometry)

    // -----------------------------------------------------------
    // Tonemap: the scene target is linear HDR. Exposure and filmic curve
    // are applied once in the post-processing composite, so the sun and
    // clouds can bleed into bloom.
    // -----------------------------------------------------------
    skyColor = max(skyColor, 0.0f) * 0.8f;

    return float4(skyColor, 1.0f);
}

// -----------------------------------------------------------
// Cloud PS output - half resolution cloud pass
// (from original AtmosphereSky.hlsl, kept for completeness)
// -----------------------------------------------------------
struct CloudPSOut
{
    float4 color : SV_Target0;
    float4 depth : SV_Target1;
};

CloudPSOut PSCloud(VSOut input)
{
    clip(0.5f - SkyParams.y);
    float4 farPoint = mul(float4(input.ndc, 1.0f, 1.0f), InvViewProj);
    float3 worldPos = farPoint.xyz / max(farPoint.w, 1e-4f);
    float3 dir = normalize(worldPos - CameraPos.xyz);
    float3 sunDir = normalize(SunDir.xyz);
    float3 sunColor = SunColor.rgb;

    CloudSample clouds = RaymarchClouds(CameraPos.xyz, dir, sunDir, sunColor,
                                        CameraPos.xyz, Misc.x, 0.0f, input.uv);
    clip(clouds.density - 1e-4f);

    // Cloud color + horizon haze
    float3 cloudColor = clouds.color;
    float3 hazeDirection = normalize(float3(dir.x, abs(dir.y), dir.z));
    float3 horizonHaze =
        SkyRadiance(hazeDirection, sunDir, sunColor) * SkyParams.x;
    float cloudFog = saturate(1.0f - exp(-clouds.distance * FogParams.y * 0.20f));
    float horizonWeight = 1.0f - smoothstep(0.015f, 0.10f, dir.y);
    float hazeBlend = max(cloudFog * 0.45f, horizonWeight * 0.75f);
    cloudColor = lerp(cloudColor, horizonHaze, hazeBlend);
    float cloudOpacity = clouds.density * (1.0f - cloudFog * 0.18f) *
                         smoothstep(0.0f, 0.045f, dir.y);
    float3 cloudWorldPos = CameraPos.xyz + dir * clouds.distance;
    float4 cloudClipPos = mul(float4(cloudWorldPos, 1.0f), ViewProj);

    CloudPSOut output;
    output.color = float4(cloudColor, cloudOpacity);
    output.depth = saturate(cloudClipPos.z / max(cloudClipPos.w, 1e-4f));
    return output;
}

// -----------------------------------------------------------
// Cloud vertex shader (full-screen pass)
// -----------------------------------------------------------
struct CloudVSOut
{
    float4 sv  : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

CloudVSOut CloudVSMain(uint vertexID : SV_VertexID)
{
    CloudVSOut output;
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    output.uv = p;
    output.sv = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    return output;
}
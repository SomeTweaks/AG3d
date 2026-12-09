// ---------------------------------------------------------------------------
// AtmosphereSkyV2.hlsl - enhanced analytic atmosphere and volumetric clouds
// ---------------------------------------------------------------------------
// Features (v22 additions/extensions):
//   * Aerosol horizon band (bright desaturated ring, "Miami haze")
//   * Extra Mie lobe (dual/triple forward scatter)
//   * Ozone zenith tint (high-altitude blue + faint green)
//   * 4-octave hash star field with color temperature + twinkle (night)
//   * Sun/moon disc + halo
//   * Horizon haze
//   * Raymarched clouds with golden-hour tint + silver lining +
//     multi-scatter ambient
//   * Night signage brightness boost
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
    float4 FogParams;     // y=density, z=height falloff, w=amount
    float4 SkyParams;     // x=intensity, y=underwater, z=cloudCoverage, w=nightFlag
};

// -----------------------------------------------------------
// Star field: 4-octave hash-based with color temp & twinkle
// -----------------------------------------------------------
float3 StarField(float3 dir, float time)
{
    const float horizonFade = smoothstep(0.0f, 0.10f, dir.y);
    if (horizonFade <= 0.001f) return float3(0.0f, 0.0f, 0.0f);
    float3 stars = 0;
    float3 p = dir * 50.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const float scale = float(1 << i); // 1,2,4,8
        float3 hp = floor(p * scale);
        float3 fp = frac(p * scale);
        float h = Hash31(hp);
        const float d = length(fp - 0.5f);
        // Star point size varies with cell hash
        const float size = smoothstep(0.055f - h * 0.025f, 0.0f, d * (5.0f + 9.0f * h));
        // Magnitude: most cells dim, a few bright (h^6 power law)
        const float mag = pow(h, 6.0f) * 2.4f + h * 0.22f;
        // Gentle twinkle per star
        const float twinkle = 0.78f + 0.22f * sin(time * (0.5f + h) + h * 62.83f);
        // Color temperature: blue-white to warm white
        const float3 starTint = lerp(float3(0.75f, 0.82f, 1.0f),
                                     float3(1.0f, 0.95f, 0.85f), h);
        stars += size * twinkle * mag * starTint;
        p += float3(31.7f, 17.3f, 11.1f);
    }
    return stars * horizonFade;
}

// -----------------------------------------------------------
// Sun disc - dramatic radial sun with multi-layer glow
// -----------------------------------------------------------
float3 SunDisk(float3 dir, float3 sunDir, float3 sunColor)
{
    float cosTheta = saturate(dot(dir, sunDir));
    float angularSize = 0.0093f;

    // Sharp sun disk with soft edge
    float disk = smoothstep(cos(angularSize * 1.3f), cos(angularSize * 0.85f), cosTheta);

    // Multi-layer radial glow
    float glow1 = pow(cosTheta, 1200.0f) * 2.8f;    // tight hot core glow
    float glow2 = pow(cosTheta, 300.0f) * 0.95f;    // medium glow
    float glow3 = pow(cosTheta, 64.0f) * 0.22f;     // restrained broad halo
    float glow4 = pow(cosTheta, 16.0f) * 0.055f;    // soft scatter
    float glow5 = pow(cosTheta, 4.0f) * 0.012f;     // atmospheric haze

    // Radial streaks (sunburst rays)
    float angle = atan2(dir.z, dir.x);
    float streak = 0.9f + 0.1f * sin(angle * 36.0f + cosTheta * 100.0f);

    // Golden hour sun temperature transition
    float sunHeight = saturate(sunDir.y * 2.0f);
    float3 sunTemp = lerp(float3(1.0f, 0.38f, 0.12f), sunColor * 1.2f, sunHeight);

    float glare = glow1 + glow2 + glow3 + glow4 + glow5;
    return sunTemp * (disk * 55.0f + glare * streak * 0.45f);
}

// -----------------------------------------------------------
// Aerosol horizon band - bright slightly desaturated ring hugging the horizon
// -----------------------------------------------------------
float3 AerosolHorizon(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float invMu2 = invMu * invMu;
    float invMu4 = invMu2 * invMu2;
    // Bright desaturated ring strongest on sun side
    return float3(0.30f, 0.34f, 0.42f) * invMu4 * 0.16f;
}

// -----------------------------------------------------------
// Enhanced Mie forward scatter with multiple lobes
// -----------------------------------------------------------
float3 EnhancedMie(float3 dir, float3 sunDir, float3 sunColor)
{
    float muSun = saturate(dot(dir, sunDir));
    // Multiple Mie lobes for realistic sun glow
    return sunColor * (
        pow(muSun, 3.0f) * 0.006f +
        pow(muSun, 16.0f) * 0.016f +
        pow(muSun, 48.0f) * 0.030f +
        pow(muSun, 128.0f) * 0.045f +
        pow(muSun, 1024.0f) * 0.10f);
}

// -----------------------------------------------------------
// Warm golden-hour horizon on sun side
// -----------------------------------------------------------
float3 GoldenHourHorizon(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float muSun = saturate(dot(dir, sunDir));
    // Warm golden-hour horizon on sun side
    return float3(1.0f, 0.42f, 0.12f) * pow(muSun, 2.0f) * pow(invMu, 6.0f) * 0.22f;
}

// -----------------------------------------------------------
// Secondary warm scatter
// -----------------------------------------------------------
float3 SecondaryWarmScatter(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float muSun = saturate(dot(dir, sunDir));
    // Secondary warm scatter
    return float3(1.0f, 0.6f, 0.25f) * pow(muSun, 8.0f) * pow(invMu, 20.0f) * 0.06f;
}

// -----------------------------------------------------------
// Cool opposite horizon with blue haze
// -----------------------------------------------------------
float3 CoolOppositeHorizon(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float muSun = saturate(dot(dir, sunDir));
    // Cool opposite horizon with blue haze
    return float3(0.10f, 0.20f, 0.34f) * pow(invMu, 10.0f) * (1.0f - muSun * 0.5f) * 0.25f;
}

// -----------------------------------------------------------
// Ozone zenith tint (high-altitude blue + faint green)
// -----------------------------------------------------------
float3 OzoneZenithTint(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    // High-altitude blue tint + faint green ozone cast at the zenith
    return float3(0.02f, 0.05f, 0.12f) * pow(mu, 3.0f) * 0.5f +
           float3(0.004f, 0.016f, 0.006f) * pow(mu, 8.0f);
}

// -----------------------------------------------------------
// Vertex Shader - Full Screen Triangle with Far-Plane Depth
// -----------------------------------------------------------
struct VSOut
{
    float4 sv  : SV_POSITION;
    float2 ndc : TEXCOORD0;
    float2 uv  : TEXCOORD1;
};

VSOut VSMain(uint vertexID : SV_VertexID)
{
    VSOut output;
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    output.ndc = p * 2.0f - 1.0f;
    output.uv = p;
    // Output pos.z = pos.w so depth = 1.0 (far plane) for proper depth sorting
    output.sv = float4(output.ndc, 1.0f, 1.0f);
    return output;
}

// -----------------------------------------------------------
// Main Pixel Shader - Sky background
// -----------------------------------------------------------
float4 PSMain(VSOut input) : SV_TARGET
{
    float4 farPoint = mul(float4(input.ndc, 1.0f, 1.0f), InvViewProj);
    float3 worldPos = farPoint.xyz / max(farPoint.w, 1e-4f);
    float3 dir = normalize(worldPos - CameraPos.xyz);
    float3 sunDir = normalize(SunDir.xyz);
    float3 sunColor = SunColor.rgb;
    float time = Misc.x;
    float groundY = 0.0f;
    float nightFlag = SkyParams.w; // v22: explicit night flag

    // -----------------------------------------------------------
    // Underwater view
    // -----------------------------------------------------------
    if (SkyParams.y > 0.5f)
    {
        float3 color = UnderwaterView(dir, sunDir, time);
        return float4(color * 0.8f, 1.0f);
    }

    // -----------------------------------------------------------
    // Clear sky atmosphere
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
    // Build up the sky with all v22 enhancements
    // -----------------------------------------------------------

    // 1. Aerosol horizon band
    skyColor += AerosolHorizon(dir, sunDir, sunColor);

    // 2. Enhanced Mie forward scatter (multiple lobes)
    skyColor += EnhancedMie(dir, sunDir, sunColor);

    // 3. Warm golden-hour horizon on sun side
    skyColor += GoldenHourHorizon(dir, sunDir, sunColor);

    // 4. Secondary warm scatter
    skyColor += SecondaryWarmScatter(dir, sunDir, sunColor);

    // 5. Cool opposite horizon with blue haze (prevents horizon banding)
    skyColor += CoolOppositeHorizon(dir, sunDir, sunColor);

    // 6. Ozone zenith tint
    skyColor += OzoneZenithTint(dir, sunDir, sunColor);

    // -----------------------------------------------------------
    // Night factor
    // -----------------------------------------------------------
    float sunHeight = saturate(sunDir.y * 1.5f);
    float nightFactor = 1.0f - sunHeight;
    // Override with explicit night flag from SkyParams.w
    nightFactor = min(nightFactor, 1.0f - saturate(SkyParams.w));

    // -----------------------------------------------------------
    // Star field (night only)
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
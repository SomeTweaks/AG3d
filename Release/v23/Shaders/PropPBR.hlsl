// ---------------------------------------------------------------------------
// PropPBR.hlsl - lightweight PBR shader for static props (crates, rocks,
// pillars, canopies, building pieces).
//
// Why this exists
// ---------------
// The static props used to be drawn with the terrain pipeline. The terrain
// pixel shader is a landscape shader: it evaluates triplanar rock albedo,
// six rock noise layers, a grass carpet detail field, a painted-surface
// blend, a trail mask, an analytic bump field and a volumetric cloud-shadow
// march. A crate does not need any of that, but it paid for all of it - and
// because the props sit right next to the camera they cover a large part of
// the screen, so the cost showed up as a 1.5 ms "models" segment for only
// eleven thousand triangles.
//
// This shader keeps the look of the props (textured albedo, soft sun
// shadows, cloud shadows, hemisphere ambient, height fog, filmic tonemap)
// but drops everything that only makes sense on a landscape.
//
// The register layout has to match the terrain shader exactly: the editor
// uses one root signature for every pipeline, and the object data is passed
// as root 32-bit constants at b1.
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
    float4 FogParams;     // x=water level, y=density, z=height falloff, w=amount
    float4 SkyParams;     // x=intensity, y=underwater
    float4 ShadowParams;  // x=texel size, y=depth bias, z=strength, w=enabled
};

cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // rgb + alpha
    float4 Extra;         // x=uv scale, y=roughness, z=triplanar, w=specular
    float4 Extra2;
    float4 Extra3;
};

Texture2D Albedo    : register(t0);
Texture2D ShadowMap : register(t1);
Texture3D<float4> CloudNoiseTexture : register(t3);
SamplerState LinearSampler          : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 sv   : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 nrm  : TEXCOORD1;
    float2 uv   : TEXCOORD2;
    float4 col  : TEXCOORD3;
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    const float4 worldPosition = mul(float4(input.pos, 1.0f), World);
    output.sv = mul(worldPosition, ViewProj);
    output.wpos = worldPosition.xyz;
    output.nrm = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
    output.uv = input.uv;
    output.col = input.col;
    return output;
}

// ---------------------------------------------------------------------------
// Soft shadow lookup.
//
// Four comparison samples on a rotated Poisson disc. The terrain uses the
// same kernel, so the props and the landscape cast matching shadows.
// ---------------------------------------------------------------------------
float SamplePropShadow(float3 worldPosition, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;

    const float4 shadowPosition =
        mul(float4(worldPosition + normal * 0.03f, 1.0f), LightViewProj);
    const float3 projected = shadowPosition.xyz / max(shadowPosition.w, 1.0e-4f);
    const float2 uv =
        float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
    if (projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    const float2 texel = ShadowParams.xx * 1.5f;
    const float compare = projected.z - ShadowParams.y;

    static const float2 kPoisson[8] = {
        float2(-0.94201624f, -0.39906216f),
        float2( 0.94558609f, -0.76890725f),
        float2(-0.09418410f, -0.92938870f),
        float2( 0.34495938f,  0.29387760f),
        float2(-0.51577581f,  0.81426236f),
        float2( 0.56237328f,  0.51983674f),
        float2(-0.81426236f, -0.51577581f),
        float2( 0.19316842f,  0.97275037f),
    };
    float3 hash = frac(float3(worldPosition.xz, worldPosition.z) *
                       float3(0.1031f, 0.1030f, 0.0973f));
    hash += dot(hash, hash.yzx + 33.33f);
    const float angle = frac((hash.x + hash.y) * hash.z) * 6.2831853f;
    const float2 rotation = float2(cos(angle), sin(angle));

    float visibility = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        const float2 offset = float2(kPoisson[i].x * rotation.x -
                                     kPoisson[i].y * rotation.y,
                                     kPoisson[i].x * rotation.y +
                                     kPoisson[i].y * rotation.x);
        visibility += ShadowMap.SampleCmpLevelZero(
            ShadowSampler, uv + offset * texel, compare);
    }
    return lerp(1.0f, visibility * 0.125f, ShadowParams.z);
}

// ---------------------------------------------------------------------------
// Volumetric cloud shadow.
//
// Two steps instead of the terrain's three. The props are small on screen
// compared to the landscape, so the extra accuracy of the third step is not
// visible, but the cost is the same per pixel.
// ---------------------------------------------------------------------------
float SampleCloudDensity(float3 worldPos, float h)
{
    const float3 noiseScale = float3(0.0012f, 0.0012f, 0.0012f);
    const float3 windOffset = float3(Misc.x * 0.0012f, 0.0f, Misc.x * 0.0007f);
    const float4 noise = CloudNoiseTexture.SampleLevel(
        LinearSampler, frac(worldPos * noiseScale + windOffset), 0.0f);
    const float coverage = lerp(lerp(0.88f, 0.65f, h), lerp(0.45f, 0.42f, h),
                                saturate(SkyParams.w));
    const float macro = saturate(noise.r * 0.75f + noise.g * 0.25f);
    const float shape = smoothstep(coverage, coverage + 0.10f, macro);
    const float heightProfile = smoothstep(0.01f, 0.06f, h) *
                                (1.0f - smoothstep(0.80f, 1.0f, h));
    const float baseDensity = shape * heightProfile;
    const float detail = saturate(noise.g * 0.25f + noise.b * 0.75f);
    return saturate(baseDensity - detail * 0.62f * (1.0f - baseDensity));
}

float SamplePropCloudShadow(float3 worldPos)
{
    const float3 lightDir = normalize(SunDir.xyz);
    if (lightDir.y <= 0.05f)
        return 1.0f;

    const float distanceFade =
        1.0f - smoothstep(120.0f, 320.0f, length(worldPos - CameraPos.xyz));
    if (distanceFade <= 0.001f)
        return 1.0f;

    const float cloudBase = 30.0f;
    const float cloudTop = 300.0f;
    const float cloudThickness = cloudTop - cloudBase;
    const float rayStart = max((cloudBase - worldPos.y) / lightDir.y, 0.0f);
    const float rayEnd = (cloudTop - worldPos.y) / lightDir.y;
    if (rayEnd <= rayStart)
        return 1.0f;

    const int kSteps = 2;
    const float stepLength = (rayEnd - rayStart) / float(kSteps);
    float opticalDepth = 0.0f;
    [unroll]
    for (int i = 0; i < kSteps; ++i)
    {
        const float distanceAlongLight = rayStart + (float(i) + 0.5f) * stepLength;
        const float3 samplePos = worldPos + lightDir * distanceAlongLight;
        const float h = saturate((samplePos.y - cloudBase) / cloudThickness);
        opticalDepth += SampleCloudDensity(samplePos, h) *
                        (stepLength / cloudThickness) * 1.5f;
    }
    return lerp(1.0f, exp(-opticalDepth * distanceFade), 0.96f);
}

// ---------------------------------------------------------------------------
// Triplanar projection.
//
// A model that comes without texture coordinates - which is the normal case
// for the placeholder assets - would otherwise sample the whole surface from
// a single texel and look like a flat silhouette. The triplanar projection
// samples the three coordinate planes and blends them with the normal, so
// any model gets a proper surface no matter how it was authored.
//
// The weights are raised to the fourth power before they are normalised.
// That keeps the blend tight around the axis changes, which stops the
// smeared look a linear blend produces on the rounded shapes.
// ---------------------------------------------------------------------------
float3 TriplanarWeights(float3 normal)
{
    float3 weights = abs(normal);
    weights *= weights;
    weights *= weights;
    return weights / max(weights.x + weights.y + weights.z, 1.0e-4f);
}

float3 TriplanarAlbedo(float3 weights, float3 position, float scale)
{
    const float3 x = Albedo.Sample(LinearSampler, position.zy * scale).rgb;
    const float3 y = Albedo.Sample(LinearSampler, position.xz * scale).rgb;
    const float3 z = Albedo.Sample(LinearSampler, position.xy * scale).rgb;
    return x * weights.x + y * weights.y + z * weights.z;
}

// ---------------------------------------------------------------------------
// Surface detail.
//
// The props get a single-octave analytic bump so that large flat faces are
// not perfectly flat. The old terrain shader used a five-octave finite
// difference field, which cost fifteen noise evaluations per pixel.
//
// The bump is projected the same way as the albedo: every plane contributes
// the part of its gradient that lies in that plane, and the three parts are
// blended with the triplanar weights.
// ---------------------------------------------------------------------------
float3 TriplanarBump(float3 weights, float3 position, float scale, float strength)
{
    const float3 nx = ValueNoiseD(position.zy * scale);
    const float3 ny = ValueNoiseD(position.xz * scale);
    const float3 nz = ValueNoiseD(position.xy * scale);
    const float3 bump =
        weights.x * float3(0.0f, nx.z, nx.y) +
        weights.y * float3(ny.y, 0.0f, ny.z) +
        weights.z * float3(nz.y, nz.z, 0.0f);
    return bump * strength;
}

float3 PropBump(float2 uv, float scale, float strength)
{
    const float3 n = ValueNoiseD(uv * scale);
    return float3(-n.y * 0.075f * strength, 0.0f,
                  -n.z * 0.075f * strength);
}

float3 ApplyPropFog(float3 color, float3 worldPos, float3 normal)
{
    const float fog = HeightFog(worldPos, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    const float3 toPoint = normalize(float3(worldPos.x - CameraPos.x, 0.015f,
                                           worldPos.z - CameraPos.z));
    const float3 sunDir = normalize(SunDir.xyz);
    float3 horizon = FogSkyRadiance(toPoint, sunDir, SunColor.rgb);
    horizon = lerp(horizon, FogColor.rgb,
                   saturate(1.0f - max(normal.y, 0.0f)) * 0.35f);
    return lerp(color, horizon, saturate(fog));
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const float2 uv = input.uv * max(Extra.x, 0.001f);
    // Extra.z blends between the texture coordinates of the mesh and the
    // triplanar projection. A model without texture coordinates uses the
    // projection, a model with them keeps its own mapping.
    const float triplanar = saturate(Extra.z);

    float3 albedo;
    if (triplanar > 0.001f)
    {
        const float3 weights = TriplanarWeights(normalize(input.nrm));
        const float3 projected = TriplanarAlbedo(weights, input.wpos,
                                                 max(Extra.x, 0.001f));
        albedo = lerp(Albedo.Sample(LinearSampler, uv).rgb, projected,
                      triplanar);
    }
    else
    {
        albedo = Albedo.Sample(LinearSampler, uv).rgb;
    }
    albedo *= Tint.rgb * input.col.rgb;
    float roughness = clamp(Extra.y, 0.05f, 1.0f);
    float specScale = clamp(Extra.w, 0.0f, 1.0f);

    float3 N = normalize(input.nrm);

    // Surface detail fades out with distance so that far props do not
    // shimmer.
    const float cameraDistance = length(CameraPos.xyz - input.wpos);
    const float detailFade = 1.0f - smoothstep(12.0f, 40.0f, cameraDistance);
    if (detailFade > 0.001f)
    {
        float3 bump;
        if (triplanar > 0.001f)
        {
            const float3 weights = TriplanarWeights(N);
            bump = TriplanarBump(weights, input.wpos, 9.0f,
                                 0.06f * detailFade * triplanar);
        }
        else
        {
            bump = PropBump(uv, 18.0f, 0.55f * detailFade);
        }
        N = normalize(N + bump);
    }

    // v22: rain wetness (storm cloud coverage is the shader-visible weather
    // proxy). Wet props darken and turn glossy so sun glints streak over them
    // after rain.
    {
        const float wet = WeatherWetness01(SkyParams.w);
        albedo *= lerp(1.0f, 0.70f, wet);
        roughness = lerp(roughness, 0.32f, wet);
        specScale = lerp(specScale, min(specScale + 0.5f, 1.2f), wet);
    }

    const float3 L = normalize(SunDir.xyz);
    const float3 V = normalize(CameraPos.xyz - input.wpos);
    const float3 H = normalize(L + V);
    const float NdotL = saturate(dot(N, L));
    const float NdotV = saturate(dot(N, V));
    const float NdotH = saturate(dot(N, H));

    float shadow = SamplePropShadow(input.wpos, N);
    shadow *= SamplePropCloudShadow(input.wpos);

    // Hemisphere ambient: cool sky above, warm ground bounce below.
    const float3 ambient = HemisphereAmbient(N, Ambient.rgb);

    // GGX + Smith visibility
    const float a = max(roughness * roughness, 0.001f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1e-5f);
    const float k = a * 0.5f;
    const float NdotV_s = saturate(dot(N, V)) + 1e-4f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV_s / (NdotV_s * (1.0f - k) + k));
    const float fresnel = 0.04f + 0.96f * pow(1.0f - NdotV_s, 5.0f);
    const float spec = D * vis * fresnel * NdotL * shadow;

    // Energy-conserving diffuse
    const float fd90 = 0.5f + 2.0f * roughness * NdotH * NdotH;
    const float diffFresnel = (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotL, 5.0f)) *
                              (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotV_s, 5.0f));
    float3 color = albedo * (SunColor.rgb * NdotL * shadow + ambient) * diffFresnel / 3.14159265f;
    color += SunColor.rgb * spec * specScale * 3.0f;
    // Shadows never go fully black: faint skylight leaks into occlusion.
    color += albedo * ambient * (1.0f - shadow) * 0.35f;

    color = ApplyPropFog(color, input.wpos, N);

    if (SkyParams.y > 0.5f)
    {
        const float absorb = 1.0f - exp(-cameraDistance * 0.055f);
        const float3 deepTint = float3(0.010f, 0.095f, 0.130f);
        color = lerp(color * float3(0.72f, 0.98f, 1.05f), deepTint,
                     saturate(absorb) * 0.92f);
    }

    // The scene target is linear HDR; the tonemap happens once, in the
    // post-processing composite.
    const float alpha = saturate(Tint.a * input.col.a);
    return float4(color, alpha);
}

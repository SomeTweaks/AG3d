// ---------------------------------------------------------------------------
// ClothV2.hlsl - AG3D v22 ReHuman cloth (procedural, Shader Model 5.0).
//
// Entry points : VSMain (vs_5_0), PSMain (ps_5_0)
// Variant       : -D REHUMAN_SKINNED=1 blends four bones per vertex.
//
// This is a drop-in replacement for ReHumanCloth.hlsl.  The constant buffer
// layout, the vertex semantics and the texture register usage are identical
// to the legacy shader, so the editor can swap the file name without
// touching the root signature, the input layouts or the object upload.
//
// Constant buffers (identical to ReHumanCloth.hlsl)
//   Frame  (b0) : ViewProj, InvViewProj, LightViewProj, CameraPos, SunDir,
//                  SunColor, Ambient, Misc, FogColor, FogParams, SkyParams,
//                  ShadowParams
//   Object (b1) : World, Tint, Extra, Extra2, Extra3
//   Bones  (b2) : BoneMatrices[64]  (only when REHUMAN_SKINNED is defined)
//
// Object field meaning (matches what EditorApp uploads for the cloth slots)
//   Extra.x  roughness        Extra.y  sheen
//   Extra.z  anisotropy       Extra.w  weave scale
//   Extra2.x wrinkles        Extra2.y dirt
//   Extra2.z wetness          Extra2.w thickness
//   Extra3.x fabric id        Extra3.y fuzz amount
//   Extra3.z translucency    Extra3.w unused
//
// Resources
//   t0 Albedo, t1 ShadowMap, t2 WeaveNormal, t3 DetailMask
//   s0 LinearSampler, s1 ShadowSampler (comparison)
//
// Feature highlights
//   * analytic weave micro normal (warp and weft threads, no texture fetch)
//   * per fibre fuzz that roughens the surface and lifts the sheen
//   * energy conserving Charlie sheen lobe for the fabric rim highlight
//   * wetness: darkening, a smoother surface and a water film highlight
//   * thin fabric translucency through the cloth (wrapped transmission)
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
    float4 FogParams;     // x=water level, y=density, z=height falloff, w=amount
    float4 SkyParams;     // x=intensity, y=underwater, z=water exists, w=cloud coverage
    float4 ShadowParams;  // x=texel size, y=depth bias, z=strength, w=enabled
};

cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;
    float4 Extra;   // x roughness, y sheen, z anisotropy, w weave scale
    float4 Extra2;  // x wrinkles, y dirt, z wetness, w thickness
    float4 Extra3;  // x fabric id, y fuzz, z translucency, w unused
};

#ifdef REHUMAN_SKINNED
cbuffer Bones : register(b2)
{
    float4x4 BoneMatrices[64];
};
#endif

Texture2D Albedo      : register(t0);
Texture2D ShadowMap   : register(t1);
Texture2D WeaveNormal : register(t2);
Texture2D DetailMask  : register(t3);
SamplerState LinearSampler : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
#ifdef REHUMAN_SKINNED
    uint4  blendIndices : BLENDINDICES;
    float4 blendWeights : BLENDWEIGHT;
#endif
};

struct VSOut
{
    float4 position      : SV_POSITION;
    float3 worldPosition : TEXCOORD0;
    float3 normal        : TEXCOORD1;
    float3 tangent       : TEXCOORD2;
    float3 bitangent     : TEXCOORD3;
    float2 uv            : TEXCOORD4;
    float4 color         : TEXCOORD5;
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    float3 position = input.pos;
    float3 normal = input.nrm;
#ifdef REHUMAN_SKINNED
    const float4x4 skin =
        input.blendWeights.x * BoneMatrices[input.blendIndices.x] +
        input.blendWeights.y * BoneMatrices[input.blendIndices.y] +
        input.blendWeights.z * BoneMatrices[input.blendIndices.z] +
        input.blendWeights.w * BoneMatrices[input.blendIndices.w];
    position = mul(float4(position, 1.0f), skin).xyz;
    normal = normalize(mul(float4(normal, 0.0f), skin).xyz);
#endif
    const float4 worldPosition = mul(float4(position, 1.0f), World);
    output.position = mul(worldPosition, ViewProj);
    output.worldPosition = worldPosition.xyz;
    output.normal = normalize(mul(float4(normal, 0.0f), World).xyz);
    output.tangent = normalize(mul(float4(1.0f, 0.0f, 0.0f, 0.0f), World).xyz);
    output.bitangent = normalize(mul(float4(0.0f, 0.0f, 1.0f, 0.0f), World).xyz);
    output.uv = input.uv;
    output.color = input.col;
    return output;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Analytic weave normal.
//
// A plain weave alternates warp and weft threads over and under each other.
// The thread profile is a raised cosine across the thread, and the over and
// under pattern is a checkerboard on the thread index, so the height field is
//
//   h(u,v) = checker * cos(2*pi*u*threads) + (1-checker) * cos(2*pi*v*threads)
//
// Differentiating that gives the slope directly, which is much cheaper than
// sampling a normal map and works without any texture bound.
float3 ClothV2_WeaveNormal(float2 uv, float threads, float depth)
{
    const float2 p = uv * threads;
    const float2 cell = floor(p);
    const float2 f = frac(p);

    // Checkerboard: 0 means the warp thread is on top.
    const float checker = fmod(cell.x + cell.y, 2.0f);
    const float warpOnTop = step(0.5f, checker);

    // Thread profile: a raised cosine across the thread.
    const float2 phase = f * 6.2831853f;
    const float warpProfile = cos(phase.x);
    const float weftProfile = cos(phase.y);

    // Analytic derivative of the profile.
    const float2 slope = warpOnTop * float2(-6.2831853f * sin(phase.x), 0.0f) +
                         (1.0f - warpOnTop) * float2(0.0f, -6.2831853f * sin(phase.y));

    return normalize(float3(-slope.x * depth, -slope.y * depth, 1.0f));
}

// Charlie sheen distribution (Estevez and Kulla, "Production Friendly
// Microfacet Sheen BRDF").  It is the retro-reflective lobe that makes the
// rim of a piece of fabric glow.
float ClothV2_CharlieD(float NdotH, float roughness)
{
    const float invAlpha = 1.0f / max(roughness, 0.07f);
    const float cos2h = NdotH * NdotH;
    const float sin2h = max(1.0f - cos2h, 0.0078125f);
    const float sin4h = sin2h * sin2h;
    return (2.0f + invAlpha) * pow(sin2h, invAlpha * 0.5f) / (2.0f * 3.14159265f);
}

// Neubelt visibility term for the sheen lobe.
float ClothV2_SheenVisibility(float NdotL, float NdotV)
{
    return 1.0f / (4.0f * (NdotL + NdotV - NdotL * NdotV));
}

// sRGB swatch to linear reflectance (the descriptor stores display values).
float3 ClothV2_SrgbToLinear(float3 colour)
{
    const float3 low = colour / 12.92f;
    const float3 high = pow((colour + 0.055f) / 1.055f, 2.4f);
    return lerp(low, high, step(0.04045f, colour));
}

float ClothV2_Shadow(float3 worldPosition, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;

    const float4 shadowPosition =
        mul(float4(worldPosition + normal * 0.02f, 1.0f), LightViewProj);
    const float3 projected = shadowPosition.xyz / max(shadowPosition.w, 1.0e-4f);
    const float2 uv = float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
    if (projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    const float2 texel = ShadowParams.xx * 1.5f;
    const float compare = projected.z - ShadowParams.y;

    static const float2 kPoisson[4] = {
        float2(-0.94201624f, -0.39906216f),
        float2( 0.34495938f,  0.29387760f),
        float2(-0.51577581f,  0.81426236f),
        float2( 0.19316842f,  0.97275037f),
    };

    float3 hash = frac(float3(worldPosition.xz, worldPosition.z) *
                       float3(0.1031f, 0.1030f, 0.0973f));
    hash += dot(hash, hash.yzx + 33.33f);
    const float angle = frac((hash.x + hash.y) * hash.z) * 6.2831853f;
    const float2 rotation = float2(cos(angle), sin(angle));

    float visibility = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const float2 offset = float2(kPoisson[i].x * rotation.x -
                                     kPoisson[i].y * rotation.y,
                                     kPoisson[i].x * rotation.y +
                                     kPoisson[i].y * rotation.x);
        visibility += ShadowMap.SampleCmpLevelZero(
            ShadowSampler, uv + offset * texel, compare);
    }
    return lerp(1.0f, visibility * 0.25f, ShadowParams.z);
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent -
                                     normal * dot(input.tangent, normal));
    const float3 bitangent = cross(normal, tangent);

    // The weave fades with distance, otherwise the thread pattern aliases
    // into a shimmering mess on a garment seen from far away.
    const float cameraDistance = length(CameraPos.xyz - input.worldPosition);
    const float detailFade = 1.0f - smoothstep(1.5f, 6.0f, cameraDistance);

    const float weaveScale = max(Extra.w, 0.01f);
    // The weave also fades when the uv footprint grows past the thread
    // period.  A procedural sine has no mip chain, so without this the
    // threads alias into a crawling moire at grazing angles and when the
    // garment is small on screen.
    const float uvFootprint = max(length(ddx(input.uv)), length(ddy(input.uv)));
    const float weaveFreq = weaveScale * 110.0f;
    const float weaveLod = 1.0f - smoothstep(0.25f, 0.5f, uvFootprint * weaveFreq);

    // ------------------------------------------------------------------------
    // Albedo
    // ------------------------------------------------------------------------
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb;
    albedo *= ClothV2_SrgbToLinear(saturate(input.color.rgb)) * saturate(Tint.rgb);

    // Dye variation: a dyed fabric is never perfectly uniform.
    const float dye = Fbm2Low(input.uv * 8.0f + 3.0f);
    albedo *= lerp(0.86f, 1.14f, dye);

    // ------------------------------------------------------------------------
    // Weave and fuzz
    // ------------------------------------------------------------------------
    // The detail mask modulates how visible the weave is (0 = hidden).
    const float detail = saturate(DetailMask.Sample(LinearSampler, input.uv).r) *
                         detailFade * weaveLod;
    // The weave normal texture is optional; the editor binds white, so its
    // influence is derived from its own contrast rather than assumed.
    const float3 weaveTex = WeaveNormal.Sample(LinearSampler, input.uv * weaveScale * 8.0f).xyz;
    const float weaveTexWeight = saturate(1.0f - length(weaveTex - float3(0.5f, 0.5f, 1.0f)) * 2.0f);

    const float3 analyticWeave = ClothV2_WeaveNormal(input.uv, weaveFreq, 0.55f);
    const float3 mappedWeave = normalize(weaveTex * 2.0f - 1.0f);
    const float3 weaveNormal = normalize(lerp(analyticWeave, mappedWeave, weaveTexWeight * 0.5f));

    // Fibre fuzz: the loose fibres that stick out of the weave.  They tilt
    // the micro normal and add a soft, bright halo at grazing angles.
    const float fuzzAmount = saturate(Extra3.y);
    const float fuzzFreq = weaveScale * 320.0f;
    const float3 fuzzField = Fbm2D4(input.uv * fuzzFreq);
    const float2 fuzzSlope = fuzzField.yz * fuzzFreq;
    const float fuzz = (fuzzField.x - 0.5f) * fuzzAmount;

    const float3 detailNormal =
        tangent * weaveNormal.x + bitangent * weaveNormal.y + normal * weaveNormal.z;
    normal = normalize(normal + (detailNormal - normal) * detail * 0.85f);
    normal = normalize(normal
        - (tangent * fuzzSlope.x + bitangent * fuzzSlope.y) * (0.00004f * fuzzAmount * detail));

    // Wrinkles: large folds that break the surface up.
    const float wrinkleField = Fbm2Low(input.uv * 24.0f + 9.0f);
    const float fold = 1.0f - smoothstep(0.02f, 0.20f, abs(wrinkleField - 0.5f));
    const float foldAmount = saturate(Extra2.x);
    albedo *= 1.0f - fold * foldAmount * 0.35f;
    normal = normalize(normal
        + (tangent * (ValueNoise(input.uv * 24.0f + 9.0f) - 0.5f) * 0.8f +
           bitangent * (ValueNoise(input.uv * 24.0f + 19.0f) - 0.5f) * 0.8f) * foldAmount * 0.35f);

    // Dirt accumulates in the folds.
    const float dirtMask = smoothstep(0.42f, 0.88f, Fbm2Low(input.uv * 14.0f + 31.0f));
    albedo = lerp(albedo, albedo * float3(0.5f, 0.45f, 0.38f),
                  dirtMask * saturate(Extra2.y) * 0.7f);

    // ------------------------------------------------------------------------
    // Wetness
    // ------------------------------------------------------------------------
    // The shader visible weather wetness is the live cloud / storm coverage
    // control in SkyParams.w; the per material value adds to it.
    const float weatherWet = WeatherWetness01(SkyParams.w);
    const float wet = saturate(max(weatherWet, saturate(Extra2.z)));
    albedo *= lerp(1.0f, 0.55f, wet);

    float roughness = clamp(Extra.x, 0.05f, 1.0f);
    // Fuzz roughens the surface; a water film smoothens it again.
    roughness = clamp(roughness + fuzz * 0.25f * detail, 0.05f, 1.0f);
    roughness = lerp(roughness, 0.12f, wet);

    albedo = saturate(albedo);

    // ------------------------------------------------------------------------
    // Lighting
    // ------------------------------------------------------------------------
    const float3 lightDirection = normalize(-SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDirection, halfVector));

    // GGX specular.
    const float a = max(roughness * roughness, 0.0001f);
    const float a2 = a * a;
    const float denom = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * denom * denom, 1.0e-7f);
    const float k = a * 0.5f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));
    const float F = 0.04f + 0.96f * pow(1.0f - VdotH, 5.0f);
    float specular = D * vis * F;

    // Anisotropic highlight along the weave direction.  A fabric is not a
    // mirror, so the lobe is deliberately weak.
    const float anisotropy = saturate(Extra.z);
    const float TdotH = dot(tangent, halfVector);
    const float sinTH = sqrt(max(1.0f - TdotH * TdotH, 0.0f));
    const float aniso = pow(sinTH, lerp(64.0f, 16.0f, anisotropy)) * anisotropy * 0.4f;
    specular += aniso * F;

    // Wet fabric gets a water film: a sharper and stronger highlight.
    specular *= lerp(1.0f, 3.0f, wet);

    // Energy conserving diffuse (Burley / Disney diffuse Fresnel).
    const float fd90 = 0.5f + 2.0f * roughness * NdotH * NdotH;
    const float diffFresnel = (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotL, 5.0f)) *
                              (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotV, 5.0f));
    const float3 diffuseBRDF = albedo / 3.14159265f * diffFresnel;

    // ------------------------------------------------------------------------
    // Charlie sheen
    // ------------------------------------------------------------------------
    // The sheen colour is a desaturated version of the fabric colour, and
    // the sheen strength rises with the fuzz (loose fibres scatter more).
    const float sheenStrength = saturate(Extra.y) * (1.0f + fuzzAmount * 0.8f);
    const float sheenRoughness = lerp(0.10f, 0.35f, saturate(Extra.x));
    const float3 sheenTint = lerp(float3(1.0f, 1.0f, 1.0f), albedo, 0.35f);
    const float sheenD = ClothV2_CharlieD(NdotH, sheenRoughness);
    const float sheenV = ClothV2_SheenVisibility(NdotL, NdotV);
    const float3 sheen = sheenTint * sheenD * sheenV * sheenStrength *
                         (1.0f - saturate(diffFresnel) * 0.5f);
    // The rim glow: strong at grazing angles, which is where a fabric reads
    // as fabric rather than as plastic.
    const float rim = pow(1.0f - NdotV, 4.0f) * sheenStrength;
    const float3 sheenRim = sheenTint * rim * 0.35f;

    // ------------------------------------------------------------------------
    // Translucency
    // ------------------------------------------------------------------------
    // A thin fabric lets light through: the wrap around the silhouette is
    // the giveaway.  The thickness value decides how much gets through.
    const float thickness = saturate(Extra2.w);
    const float translucency = saturate(Extra3.z) * thickness;
    const float back = pow(saturate(dot(viewDirection, -lightDirection)), 3.0f);
    const float wrapTransmission = saturate((dot(normal, -lightDirection) + 0.4f) / 1.4f);
    const float3 transmission = albedo * (back * 0.6f + wrapTransmission * 0.4f) *
                                translucency * 2.0f;

    const float shadow = ClothV2_Shadow(input.worldPosition, normal);

    // Hemisphere ambient with the fold occlusion.
    const float3 ambient = HemisphereAmbient(normal, Ambient.rgb);
    const float foldAO = 1.0f - fold * foldAmount * 0.5f;

    float3 color = diffuseBRDF * SunColor.rgb * NdotL * shadow * foldAO
                 + specular * SunColor.rgb * NdotL * shadow
                 + (sheen + sheenRim) * (Ambient.rgb + SunColor.rgb * 0.5f) * shadow * foldAO
                 + transmission * SunColor.rgb * shadow
                 + albedo * ambient * foldAO;

    // Height fog, same convention as PropPBR.hlsl.
    const float fog = HeightFog(input.worldPosition, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    color = lerp(color, FogColor.rgb, saturate(fog));

    // The scene target is linear HDR, the tonemap happens in the post chain.
    return float4(color, 1.0f);
}

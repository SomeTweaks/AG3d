#pragma pack_matrix(row_major)

// ReHuman cloth shader.
// Fabric BRDF with sheen, anisotropic weave, procedural wrinkles, dirt, wetness
// and a subtle thickness term for the generated clothing shells.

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
    float4 Extra;   // x roughness, y sheen, z anisotropy, w weaveScale
    float4 Extra2;  // x wrinkles, y dirt, z wetness, w thickness
    float4 Extra3;  // x fabric id, y unused, z unused, w unused
};

#ifdef REHUMAN_SKINNED
cbuffer Bones : register(b2)
{
    float4x4 BoneMatrices[64];
};
#endif

Texture2D Albedo : register(t0);
Texture2D ShadowMap : register(t1);
Texture2D WeaveNormal : register(t2);
Texture2D DetailMask : register(t3);
SamplerState LinearSampler : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
#ifdef REHUMAN_SKINNED
    uint4 blendIndices : BLENDINDICES;
    float4 blendWeights : BLENDWEIGHT;
#endif
};

struct VSOut
{
    float4 position : SV_POSITION;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 tangent : TEXCOORD2;
    float3 bitangent : TEXCOORD3;
    float2 uv : TEXCOORD4;
    float4 color : TEXCOORD5;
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

float Hash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float ValueNoise(float2 p)
{
    const float2 cell = floor(p);
    const float2 local = frac(p);
    const float2 smooth = local * local * (3.0f - 2.0f * local);
    const float a = Hash21(cell);
    const float b = Hash21(cell + float2(1.0f, 0.0f));
    const float c = Hash21(cell + float2(0.0f, 1.0f));
    const float d = Hash21(cell + 1.0f);
    return lerp(lerp(a, b, smooth.x), lerp(c, d, smooth.x), smooth.y);
}

float Fbm(float2 p)
{
    float value = 0.0f;
    float amplitude = 0.5f;
    [unroll]
    for (int octave = 0; octave < 4; ++octave)
    {
        value += ValueNoise(p) * amplitude;
        p = p * 2.03f + 17.17f;
        amplitude *= 0.5f;
    }
    return value;
}

float SampleShadow(float3 worldPosition, float3 normal)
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
    float angle = frac((hash.x + hash.y) * hash.z) * 6.2831853f;
    float2 rot = float2(cos(angle), sin(angle));
    float vis = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i) {
        float2 off = float2(kPoisson[i].x * rot.x - kPoisson[i].y * rot.y,
                            kPoisson[i].x * rot.y + kPoisson[i].y * rot.x);
        vis += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + off * texel, compare);
    }
    return lerp(1.0f, vis * 0.125f, ShadowParams.z);
}

float D_GGX(float NdotH, float roughness)
{
    const float a = max(roughness * roughness, 1.0e-4f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    return a2 / max(3.14159265f * d * d, 1.0e-5f);
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection =
        normalize(CameraPos.xyz - input.worldPosition);
    float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent);
    const float3 bitangent = normalize(input.bitangent);

    // ===== WEAVE NORMAL (fabric micro-structure) =====
    const float weaveScale = max(Extra.w, 0.01f);
    const float2 weaveUV = input.uv * weaveScale;
    const float weaveX = sin(weaveUV.x * 280.0f) * 0.5f + 0.5f;
    const float weaveY = sin(weaveUV.y * 280.0f) * 0.5f + 0.5f;
    const float3 weaveNormal =
        WeaveNormal.Sample(LinearSampler, weaveUV * 8.0f).xyz * 2.0f - 1.0f;
    normal = normalize(normal
        + tangent * (weaveNormal.x * 0.28f + (weaveX - 0.5f) * 0.05f)
        + bitangent * (weaveNormal.y * 0.28f + (weaveY - 0.5f) * 0.05f));

    // ===== ALBEDO =====
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    albedo *= input.color.rgb;
    // Fabric color variation (dyed fabric isn't uniform)
    const float dyeVariation = Fbm(input.uv * 8.0f + 3.0f);
    albedo *= lerp(0.85f, 1.15f, dyeVariation);

    // ===== WRINKLES & FOLDS =====
    const float wrinkleField = Fbm(input.uv * 32.0f + 9.0f);
    const float fold = 1.0f - smoothstep(0.02f, 0.20f, abs(wrinkleField - 0.5f));
    // Folds darken (ambient occlusion in creases) + perturb normal
    albedo *= 1.0f - fold * Extra2.x * 0.35f;
    normal = normalize(normal
        + tangent * (wrinkleField - 0.5f) * Extra2.x * 0.45f
        + bitangent * (ValueNoise(input.uv * 22.0f) - 0.5f) * Extra2.x * 0.3f);

    // ===== DIRT & WEAR =====
    const float dirtMask = smoothstep(0.42f, 0.88f, Fbm(input.uv * 14.0f + 31.0f));
    albedo = lerp(albedo, albedo * float3(0.5f, 0.45f, 0.38f), dirtMask * Extra2.y * 0.7f);

    // ===== WETNESS =====
    const float wet = Extra2.z;
    albedo *= lerp(1.0f, 0.55f, wet);
    const float roughness = lerp(clamp(Extra.x, 0.05f, 1.0f), 0.12f, wet * 0.9f);

    // ===== LIGHTING =====
    const float3 lightDirection = normalize(-SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDirection, halfVector));
    const float shadow = SampleShadow(input.worldPosition, normal);

    // ===== GGX SPECULAR (anisotropic along weave) =====
    const float a = max(roughness * roughness, 0.0001f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1.0e-7f);
    const float k = a * 0.5f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));
    const float F = 0.04f + 0.96f * pow(1.0f - VdotH, 5.0f);
    // Anisotropic along tangent
    const float TdotH = dot(tangent, halfVector);
    const float sinTH = sqrt(max(1.0f - TdotH * TdotH, 0.0f));
    const float aniso = pow(sinTH, lerp(64.0f, 16.0f, Extra.z)) * Extra.z * 0.5f;
    const float specular = (D * vis * F * 0.8f + aniso * F) * (1.0f + wet * 2.5f);

    // ===== CHARLIE SHEEN (fabric retro-reflection) =====
    const float sheenWeight = pow(1.0f - NdotV, 5.0f) * Extra.y;
    const float3 sheenTint = lerp(float3(1.0f, 1.0f, 1.0f), albedo, 0.65f);
    const float3 sheenColor = (Ambient.rgb * 1.8f + SunColor.rgb * 0.5f) * sheenTint;

    // ===== ENERGY-CONSERVING DIFFUSE =====
    const float fd90 = 0.5f + 2.0f * roughness * NdotH * NdotH;
    const float diffFresnel = (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotL, 5.0f)) *
                              (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotV, 5.0f));
    const float3 diffuseBRDF = albedo / 3.14159265f * diffFresnel;

    // ===== HEMISPHERE AMBIENT =====
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.62f, 0.74f, 0.96f);
    const float3 groundAmb = Ambient.rgb * float3(0.38f, 0.33f, 0.27f);
    const float3 ambient = lerp(groundAmb, skyAmb, up);

    // ===== FOLD AO (darken creases) =====
    const float foldAO = 1.0f - fold * Extra2.x * 0.5f;

    // ===== FINAL =====
    const float3 sunDiffuse = diffuseBRDF * SunColor.rgb * NdotL * shadow * foldAO;
    const float3 sunSpecular = specular * SunColor.rgb * NdotL * shadow;
    const float3 color = sunDiffuse
                       + sunSpecular
                       + sheenWeight * sheenColor * shadow * foldAO
                       + ambient * albedo * foldAO * 0.9f;

    return float4(color, 1.0f);
}

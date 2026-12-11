#pragma pack_matrix(row_major)

//////////////////////////////////////////////////////////////////////////////////
// ReHuman Cloth Shader - Metahuman/GTA6 Quality
//////////////////////////////////////////////////////////////////////////////////
// Fabric BRDF with:
// - Procedural weave normal (warp/weft threads)
// - Fuzz/fiber normal perturbation (micro-surface)
// - Charlie sheen (retro-reflection) with fabric-specific lobe
// - Anisotropic GGX along weave direction
// - Procedural wrinkles/folds with normal perturbation
// - Dirt, wear, wetness
// - Thickness/transmission for thin fabrics
// - Fabric-type parameters (cotton, denim, wool, leather, silk, technical, knit, linen)
//////////////////////////////////////////////////////////////////////////////////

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
    float4 Tint;                  // xyz = albedo multiplier
    float4 Extra;                 // x = roughness, y = sheen, z = anisotropy, w = weaveScale
    float4 Extra2;                // x = wrinkles, y = dirt, z = wetness, w = thickness
    float4 Extra3;                // x = fabricID, y = weaveAngle, z = fuzzDensity, w = fuzzLength
    float4 Extra4;                // x = warpDensity, y = weftDensity, z = threadThickness, w = fabricRoughnessVariation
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

//////////////////////////////////////////////////////////////////////////////////
// Noise utilities
//////////////////////////////////////////////////////////////////////////////////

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

float Fbm(float2 p, int octaves = 4)
{
    float value = 0.0f;
    float amplitude = 0.5f;
    float frequency = 1.0f;
    for (int i = 0; i < octaves; ++i)
    {
        value += ValueNoise(p * frequency) * amplitude;
        frequency *= 2.03f;
        amplitude *= 0.5f;
        p += 17.17f;
    }
    return value;
}

// Rotated gradient noise for weave direction
float WeaveNoise(float2 uv, float angle, float scale)
{
    const float c = cos(angle);
    const float s = sin(angle);
    const float2 rotated = float2(c * uv.x - s * uv.y, s * uv.x + c * uv.y);
    return ValueNoise(rotated * scale);
}

//////////////////////////////////////////////////////////////////////////////////
// Shadow sampling
//////////////////////////////////////////////////////////////////////////////////

float SampleShadow(float3 worldPosition, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;
    const float4 shadowPosition = mul(float4(worldPosition + normal * 0.03f, 1.0f), LightViewProj);
    const float3 projected = shadowPosition.xyz / max(shadowPosition.w, 1.0e-4f);
    const float2 uv = float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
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
    float3 hash = frac(float3(worldPosition.xz, worldPosition.z) * float3(0.1031f, 0.1030f, 0.0973f));
    hash += dot(hash, hash.yzx + 33.33f);
    float angle = frac((hash.x + hash.y) * hash.z) * 6.2831853f;
    float2 rot = float2(cos(angle), sin(angle));
    float vis = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float2 off = float2(kPoisson[i].x * rot.x - kPoisson[i].y * rot.y,
                            kPoisson[i].x * rot.y + kPoisson[i].y * rot.x);
        vis += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + off * texel, compare);
    }
    return lerp(1.0f, vis * 0.125f, ShadowParams.z);
}

//////////////////////////////////////////////////////////////////////////////////
// BRDF components
//////////////////////////////////////////////////////////////////////////////////

float D_GGX(float NdotH, float roughness)
{
    const float a = max(roughness * roughness, 1.0e-4f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    return a2 / max(3.14159265f * d * d, 1.0e-5f);
}

float V_Smith(float NdotV, float NdotL, float roughness)
{
    const float k = max(roughness * roughness * 0.5f, 1.0e-4f);
    const float gv = NdotV / (NdotV * (1.0f - k) + k);
    const float gl = NdotL / (NdotL * (1.0f - k) + k);
    return gv * gl;
}

// Anisotropic GGX (Heitz 2014)
float D_GGX_Aniso(float3 N, float3 H, float3 T, float3 B, float roughnessU, float roughnessV)
{
    const float NdotH = saturate(dot(N, H));
    const float TdotH = dot(T, H);
    const float BdotH = dot(B, H);
    const float aU = max(roughnessU * roughnessU, 1.0e-4f);
    const float aV = max(roughnessV * roughnessV, 1.0e-4f);
    const float denom = TdotH * TdotH / aU + BdotH * BdotH / aV + NdotH * NdotH;
    return 1.0f / (3.14159265f * aU * aV * denom * denom);
}

float V_Smith_Aniso(float NdotV, float NdotL, float3 V, float3 L, float3 T, float3 B, float roughnessU, float roughnessV)
{
    const float VdotT = dot(V, T);
    const float VdotB = dot(V, B);
    const float LdotT = dot(L, T);
    const float LdotB = dot(L, B);
    const float aU = max(roughnessU * roughnessU, 1.0e-4f);
    const float aV = max(roughnessV * roughnessV, 1.0e-4f);
    const float lambdaV = sqrt(VdotT * VdotT / aU + VdotB * VdotB / aV + NdotV * NdotV) / NdotV - 1.0f;
    const float lambdaL = sqrt(LdotT * LdotT / aU + LdotB * LdotB / aV + NdotL * NdotL) / NdotL - 1.0f;
    return 1.0f / max((1.0f + lambdaV) * (1.0f + lambdaL), 1.0e-5f);
}

// Charlie sheen (Ashikhmin & Premoze 2007 / Estevez & Kulla 2017)
float3 CharlieSheen(float3 V, float3 L, float3 N, float3 T, float roughness, float sheenWeight, float3 albedo)
{
    const float3 H = normalize(V + L);
    const float NdotH = saturate(dot(N, H));
    const float NdotV = saturate(dot(N, V));
    const float NdotL = saturate(dot(N, L));

    // Sheen lobe: retro-reflection around normal, wider at grazing
    const float sheenRoughness = lerp(0.15f, 0.6f, roughness);
    const float a = sheenRoughness * sheenRoughness;
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D_sheen = a2 / max(3.14159265f * d * d, 1.0e-5f);

    // Charlie distribution - peaks at grazing angles
    const float thetaV = acos(NdotV);
    const float thetaL = acos(NdotL);
    const float thetaH = acos(NdotH);
    const float cosThetaD = dot(V, L);
    const float sheenLobe = pow(saturate(1.0f - cosThetaD), 1.0f / max(sheenRoughness, 0.01f));

    const float3 sheenTint = lerp(float3(1.0f, 1.0f, 1.0f), albedo, 0.65f);
    return sheenTint * D_sheen * sheenLobe * sheenWeight;
}

// Fabric parameters by type
struct FabricParams
{
    float baseRoughness;
    float sheenWeight;
    float anisotropy;
    float weaveVisibility;
    float fuzzVisibility;
    float3 specularTint;
};

FabricParams GetFabricParams(uint fabricID)
{
    // FabricType enum: Cotton=0, Denim=1, Wool=2, Leather=3, Silk=4, Technical=5, Knit=6, Linen=7
    FabricParams p;
    switch (fabricID)
    {
        case 0u: // Cotton
            p.baseRoughness = 0.72f; p.sheenWeight = 0.25f; p.anisotropy = 0.15f;
            p.weaveVisibility = 0.6f; p.fuzzVisibility = 0.3f;
            p.specularTint = float3(1.0f, 0.95f, 0.9f);
            break;
        case 1u: // Denim
            p.baseRoughness = 0.68f; p.sheenWeight = 0.18f; p.anisotropy = 0.35f;
            p.weaveVisibility = 0.9f; p.fuzzVisibility = 0.15f;
            p.specularTint = float3(0.9f, 0.9f, 1.0f);
            break;
        case 2u: // Wool
            p.baseRoughness = 0.85f; p.sheenWeight = 0.35f; p.anisotropy = 0.1f;
            p.weaveVisibility = 0.3f; p.fuzzVisibility = 0.7f;
            p.specularTint = float3(1.0f, 0.98f, 0.95f);
            break;
        case 3u: // Leather
            p.baseRoughness = 0.45f; p.sheenWeight = 0.08f; p.anisotropy = 0.05f;
            p.weaveVisibility = 0.1f; p.fuzzVisibility = 0.05f;
            p.specularTint = float3(1.0f, 0.9f, 0.8f);
            break;
        case 4u: // Silk
            p.baseRoughness = 0.25f; p.sheenWeight = 0.45f; p.anisotropy = 0.4f;
            p.weaveVisibility = 0.4f; p.fuzzVisibility = 0.05f;
            p.specularTint = float3(1.0f, 0.9f, 0.7f);
            break;
        case 5u: // Technical
            p.baseRoughness = 0.35f; p.sheenWeight = 0.12f; p.anisotropy = 0.25f;
            p.weaveVisibility = 0.7f; p.fuzzVisibility = 0.1f;
            p.specularTint = float3(0.95f, 0.95f, 1.0f);
            break;
        case 6u: // Knit
            p.baseRoughness = 0.78f; p.sheenWeight = 0.3f; p.anisotropy = 0.2f;
            p.weaveVisibility = 0.5f; p.fuzzVisibility = 0.5f;
            p.specularTint = float3(1.0f, 0.98f, 0.95f);
            break;
        case 7u: // Linen
            p.baseRoughness = 0.75f; p.sheenWeight = 0.22f; p.anisotropy = 0.3f;
            p.weaveVisibility = 0.8f; p.fuzzVisibility = 0.25f;
            p.specularTint = float3(1.0f, 0.95f, 0.9f);
            break;
        default:
            p.baseRoughness = 0.7f; p.sheenWeight = 0.25f; p.anisotropy = 0.15f;
            p.weaveVisibility = 0.6f; p.fuzzVisibility = 0.3f;
            p.specularTint = float3(1.0f, 0.95f, 0.9f);
            break;
    }
    return p;
}

//////////////////////////////////////////////////////////////////////////////////
// Pixel Shader
//////////////////////////////////////////////////////////////////////////////////

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent);
    const float3 bitangent = normalize(input.bitangent);

    // Fabric parameters
    const uint fabricID = asuint(Extra3.x);
    FabricParams fabric = GetFabricParams(fabricID);

    // ===== WEAVE NORMAL (fabric micro-structure: warp/weft threads) =====
    const float weaveScale = max(Extra.w, 0.01f);
    const float weaveAngle = Extra3.y;
    const float2 weaveUV = input.uv * weaveScale;

    // Procedural weave pattern (warp = vertical, weft = horizontal)
    const float warpDensity = Extra4.x;
    const float weftDensity = Extra4.y;
    const float threadThickness = Extra4.z;

    // Warp threads (along V/tangent)
    const float warp = sin(weaveUV.y * 280.0f * warpDensity) * threadThickness;
    // Weft threads (along U/bitangent)
    const float weft = sin(weaveUV.x * 280.0f * weftDensity) * threadThickness;

    // Weave normal map (if provided)
    const float3 weaveNormalMap = WeaveNormal.Sample(LinearSampler, weaveUV * 8.0f).xyz * 2.0f - 1.0f;

    // Combined weave normal perturbation
    const float weaveVis = fabric.weaveVisibility;
    normal = normalize(normal
        + tangent * (weft * 0.18f + weaveNormalMap.x * 0.25f) * weaveVis
        + bitangent * (warp * 0.18f + weaveNormalMap.y * 0.25f) * weaveVis);

    // ===== FUZZ / FIBER NORMAL (surface fibers sticking up) =====
    const float fuzzDensity = Extra3.z;
    const float fuzzLength = Extra3.w;
    if (fuzzDensity > 0.0f)
    {
        const float2 fuzzUV = input.uv * 500.0f + input.worldPosition.xz * 10.0f;
        const float fuzzNoise = ValueNoise(fuzzUV);
        const float3 fuzzNormal = tangent * (fuzzNoise - 0.5f) * fuzzLength * fuzzDensity * fabric.fuzzVisibility
                                + bitangent * (ValueNoise(fuzzUV + 7.3f) - 0.5f) * fuzzLength * fuzzDensity * fabric.fuzzVisibility
                                + normal * ValueNoise(fuzzUV + 13.7f) * 0.1f * fuzzDensity;
        normal = normalize(normal + fuzzNormal);
    }

    // ===== ALBEDO =====
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    albedo *= input.color.rgb;

    // Fabric color variation (dyed fabric isn't uniform)
    const float dyeVariation = Fbm(input.uv * 8.0f + 3.0f, 3);
    albedo *= lerp(0.9f, 1.1f, dyeVariation * 0.15f);

    // Roughness variation across fabric
    const float roughnessVar = Fbm(input.uv * 16.0f + 11.0f, 2) * Extra4.w * 0.2f;

    // ===== WRINKLES & FOLDS =====
    const float wrinkleStrength = Extra2.x;
    const float wrinkleField = Fbm(input.uv * 32.0f + 9.0f, 5);
    const float fold = 1.0f - smoothstep(0.02f, 0.20f, abs(wrinkleField - 0.5f));
    // Folds darken (AO in creases) + perturb normal
    albedo *= 1.0f - fold * wrinkleStrength * 0.35f;
    normal = normalize(normal
        + tangent * (wrinkleField - 0.5f) * wrinkleStrength * 0.45f
        + bitangent * (ValueNoise(input.uv * 22.0f) - 0.5f) * wrinkleStrength * 0.3f);

    // ===== DIRT & WEAR =====
    const float dirtStrength = Extra2.y;
    if (dirtStrength > 0.0f)
    {
        const float dirtMask = smoothstep(0.42f, 0.88f, Fbm(input.uv * 14.0f + 31.0f, 4));
        albedo = lerp(albedo, albedo * float3(0.5f, 0.45f, 0.38f), dirtMask * dirtStrength * 0.7f);
    }

    // ===== WETNESS =====
    const float wet = Extra2.z;
    if (wet > 0.0f)
    {
        albedo *= lerp(1.0f, 0.45f, wet); // Darker when wet
    }

    // Final roughness
    const float baseRoughness = fabric.baseRoughness;
    float roughness = lerp(clamp(Extra.x, 0.05f, 1.0f), 0.1f, wet * 0.9f);
    roughness += roughnessVar;
    roughness = clamp(roughness, 0.05f, 1.0f);

    // Anisotropic roughness (along weave direction)
    const float roughnessU = roughness * (1.0f - fabric.anisotropy * 0.5f); // Along warp
    const float roughnessV = roughness * (1.0f + fabric.anisotropy * 0.5f); // Along weft

    // ===== LIGHTING =====
    const float3 lightDirection = normalize(SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDirection, halfVector));
    const float shadow = SampleShadow(input.worldPosition, normal);

    // ===== ANISOTROPIC GGX SPECULAR =====
    const float aU = max(roughnessU * roughnessU, 0.0001f);
    const float aV = max(roughnessV * roughnessV, 0.0001f);
    const float aU2 = aU * aU;
    const float aV2 = aV * aV;

    const float D = D_GGX_Aniso(normal, halfVector, tangent, bitangent, sqrt(aU), sqrt(aV));
    const float vis = V_Smith_Aniso(NdotV, NdotL, viewDirection, lightDirection, tangent, bitangent, sqrt(aU), sqrt(aV));
    const float F = 0.04f + 0.96f * pow(1.0f - VdotH, 5.0f);
    const float specular = D * vis * F * 0.8f * (1.0f + wet * 2.5f);

    // ===== CHARLIE SHEEN (fabric retro-reflection) =====
    const float sheenWeight = pow(1.0f - NdotV, 5.0f) * fabric.sheenWeight * Extra.y;
    const float3 sheen = CharlieSheen(viewDirection, lightDirection, normal, tangent, roughness, sheenWeight, albedo);

    // ===== ENERGY-CONSERVING DIFFUSE (Disney BRDF) =====
    const float fd90 = 0.5f + 2.0f * roughness * NdotH * NdotH;
    const float diffFresnel = (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotL, 5.0f)) *
                              (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotV, 5.0f));
    const float3 diffuseBRDF = albedo / 3.14159265f * diffFresnel;

    // ===== SUBSURFACE / THICKNESS (thin fabric transmission) =====
    const float thickness = Extra2.w;
    const float back = saturate(dot(viewDirection, -lightDirection));
    const float transmission = pow(back, 3.0f) * thickness * 0.3f;
    const float3 sss = albedo * transmission * float3(1.0f, 0.95f, 0.9f);

    // ===== HEMISPHERE AMBIENT =====
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.62f, 0.74f, 0.96f);
    const float3 groundAmb = Ambient.rgb * float3(0.38f, 0.33f, 0.27f);
    const float3 ambient = lerp(groundAmb, skyAmb, up);

    // ===== FOLD AO (darken creases) =====
    const float foldAO = 1.0f - fold * wrinkleStrength * 0.5f;

    // ===== FINAL COMPOSITION =====
    const float3 sunDiffuse = diffuseBRDF * SunColor.rgb * NdotL * shadow * foldAO;
    const float3 sunSpecular = specular * fabric.specularTint * SunColor.rgb * NdotL * shadow;
    const float3 sunSheen = sheen * SunColor.rgb * shadow * foldAO;
    const float3 sunSSS = sss * SunColor.rgb * shadow;
    const float3 ambientTotal = ambient * albedo * foldAO * 0.9f;

    float3 color = sunDiffuse + sunSpecular + sunSheen + sunSSS + ambientTotal;

    return float4(color, 1.0f);
}
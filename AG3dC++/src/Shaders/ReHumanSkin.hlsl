#pragma pack_matrix(row_major)

//////////////////////////////////////////////////////////////////////////////////
// ReHuman Skin Shader - Metahuman/GTA6 Quality
//////////////////////////////////////////////////////////////////////////////////
// Multi-layer subsurface scattering: epidermis, dermis, subcutaneous
// Procedural micro-detail: pores, fine wrinkles, oil, freckles, moles, vellus hair
// Energy-conserving GGX with skin-specific F0, directional subsurface transmission
// Iris/sclera/cornea handled in ReHumanEye.hlsl; this is body/face skin only.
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
    float4 Tint;                  // xyz = albedo multiplier, w = unused
    float4 Extra;                 // x = roughness, y = subsurface, z = oiliness, w = microNormal
    float4 Extra2;                // x = freckles, y = moles, z = wrinkles, w = poreScale
    float4 Extra3;                // x = subsurfaceRadius, y = tan, z = redness, w = vellusDensity
    float4 Extra4;                // x = epidermisThickness, y = dermisThickness, z = subcutaneousThickness, w = bloodOxygenation
    float4 Extra5;                // x = melanin, y = hemoglobin, z = carotene, w = unused
};

#ifdef REHUMAN_SKINNED
cbuffer Bones : register(b2)
{
    float4x4 BoneMatrices[64];
};
#endif

Texture2D Albedo : register(t0);
Texture2D ShadowMap : register(t1);
Texture2D MicroNormal : register(t2);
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
    float2 uv : TEXCOORD3;
    float4 color : TEXCOORD4;
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    float3 position = input.pos;
    float3 normal = input.nrm;
#ifdef REHUMAN_SKINNED
    float4x4 skin =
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
    output.uv = input.uv;
    output.color = input.col;
    return output;
}

//////////////////////////////////////////////////////////////////////////////////
// Noise utilities (deterministic, seedable via UV)
//////////////////////////////////////////////////////////////////////////////////

float Hash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float Hash31(float3 p)
{
    p = frac(p * float3(123.34f, 456.21f, 789.12f));
    p += dot(p, p.yzx + 45.32f);
    return frac(p.x * p.y * p.z);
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

float ValueNoise3D(float3 p)
{
    const float3 cell = floor(p);
    const float3 local = frac(p);
    const float3 smooth = local * local * (3.0f - 2.0f * local);
    const float a = Hash31(cell);
    const float b = Hash31(cell + float3(1.0f, 0.0f, 0.0f));
    const float c = Hash31(cell + float3(0.0f, 1.0f, 0.0f));
    const float d = Hash31(cell + float3(0.0f, 0.0f, 1.0f));
    const float e = Hash31(cell + float3(1.0f, 1.0f, 0.0f));
    const float f = Hash31(cell + float3(1.0f, 0.0f, 1.0f));
    const float g = Hash31(cell + float3(0.0f, 1.0f, 1.0f));
    const float h = Hash31(cell + 1.0f);
    return lerp(
        lerp(lerp(a, b, smooth.x), lerp(c, d, smooth.x), smooth.y),
        lerp(lerp(e, f, smooth.x), lerp(g, h, smooth.x), smooth.y),
        smooth.z);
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

float Fbm3D(float3 p, int octaves = 4)
{
    float value = 0.0f;
    float amplitude = 0.5f;
    float frequency = 1.0f;
    for (int i = 0; i < octaves; ++i)
    {
        value += ValueNoise3D(p * frequency) * amplitude;
        frequency *= 2.03f;
        amplitude *= 0.5f;
        p += 17.17f;
    }
    return value;
}

//////////////////////////////////////////////////////////////////////////////////
// Shadow sampling (optimized 8-tap rotated Poisson disc)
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
    float2 rotation = float2(cos(angle), sin(angle));

    float visibility = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float2 offset = float2(kPoisson[i].x * rotation.x - kPoisson[i].y * rotation.y,
                               kPoisson[i].x * rotation.y + kPoisson[i].y * rotation.x);
        visibility += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + offset * texel, compare);
    }
    return lerp(1.0f, visibility * 0.125f, ShadowParams.z);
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

float3 FresnelSchlick(float cosTheta, float3 F0)
{
    return F0 + (1.0f - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

// Directional SSS using separable diffusion approximation (d'Eon 2013 / Jensen 2001)
// Three layers: epidermis (thin, high scattering), dermis (blood), subcutaneous (fat)
float3 SubsurfaceMultiLayer(float3 albedo, float3 lightDirection, float3 viewDirection,
                            float3 normal, float3 tangent, float3 bitangent,
                            float epidermisThickness, float dermisThickness,
                            float subcutaneousThickness, float bloodOxygenation,
                            float melanin, float hemoglobin, float carotene)
{
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection));
    const float LdotV = saturate(dot(lightDirection, viewDirection));
    const float halfAngle = acos(saturate(dot(normal, normalize(lightDirection + viewDirection))));

    // Scattering coefficients per layer (mm^-1) - based on Donner & Jensen 2005
    // Epidermis: high melanin absorption, low scattering
    const float3 sigma_a_epidermis = float3(0.02f, 0.15f, 0.35f) * melanin
                                   + float3(0.01f, 0.05f, 0.15f) * hemoglobin
                                   + float3(0.005f, 0.002f, 0.001f) * carotene;
    const float3 sigma_s_epidermis = float3(2.5f, 1.8f, 1.2f);

    // Dermis: blood-dominated absorption
    const float3 sigma_a_dermis = float3(0.005f, 0.08f, 0.2f) * hemoglobin
                                + float3(0.001f, 0.001f, 0.005f) * melanin;
    const float3 sigma_s_dermis = float3(3.0f, 2.5f, 2.0f);

    // Subcutaneous: fat scattering
    const float3 sigma_a_sub = float3(0.002f, 0.002f, 0.002f);
    const float3 sigma_s_sub = float3(4.0f, 3.5f, 3.0f);

    // Effective albedo per layer
    const float3 albedo_epidermis = sigma_s_epidermis / max(sigma_s_epidermis + sigma_a_epidermis, 0.001f);
    const float3 albedo_dermis = sigma_s_dermis / max(sigma_s_dermis + sigma_a_dermis, 0.001f);
    const float3 albedo_sub = sigma_s_sub / max(sigma_s_sub + sigma_a_sub, 0.001f);

    // Mean free path
    const float3 mfp_epidermis = 1.0f / max(sigma_s_epidermis + sigma_a_epidermis, 0.001f);
    const float3 mfp_dermis = 1.0f / max(sigma_s_dermis + sigma_a_dermis, 0.001f);
    const float3 mfp_sub = 1.0f / max(sigma_s_sub + sigma_a_sub, 0.001f);

    // Diffusion approximation (dipole) - simplified for real-time
    // Wrapped diffuse with layer-weighted scattering distances
    const float wrap = saturate((NdotL + 0.5f) / 1.5f);
    const float back = saturate(dot(viewDirection, -lightDirection));

    // Epidermis: tight wrap (shallow)
    const float r_epidermis = length(mfp_epidermis) * epidermisThickness * 0.8f;
    const float sss_epidermis = pow(saturate(back * r_epidermis + wrap * (1.0f - r_epidermis)), 2.0f);

    // Dermis: wider scatter (blood)
    const float r_dermis = length(mfp_dermis) * dermisThickness * 1.2f;
    const float sss_dermis = pow(saturate(back * r_dermis + wrap * (1.0f - r_dermis)), 1.5f);

    // Subcutaneous: widest (fat)
    const float r_sub = length(mfp_sub) * subcutaneousThickness * 2.0f;
    const float sss_sub = pow(saturate(back * r_sub + wrap * (1.0f - r_sub)), 1.0f);

    // Layer tints (blood shows through)
    const float3 epidermisTint = lerp(float3(1.0f, 0.85f, 0.75f), float3(1.0f, 0.6f, 0.45f), bloodOxygenation);
    const float3 dermisTint = lerp(float3(1.0f, 0.4f, 0.3f), float3(1.0f, 0.25f, 0.15f), bloodOxygenation);
    const float3 subTint = float3(1.0f, 0.8f, 0.7f);

    // Combine layers
    float3 sss = albedo * (epidermisTint * sss_epidermis * 0.5f
                         + dermisTint * sss_dermis * 0.7f
                         + subTint * sss_sub * 0.4f);

    return sss;
}

// Specular with skin-appropriate F0 (dielectric ~0.028-0.04)
float3 SkinSpecular(float NdotH, float NdotV, float NdotL, float roughness,
                    float oiliness, float3 specularColor)
{
    const float D = D_GGX(NdotH, roughness);
    const float V = V_Smith(NdotV, NdotL, roughness);
    const float3 F0 = float3(0.028f, 0.028f, 0.028f); // Skin F0
    const float3 F = lerp(F0, float3(1.0f, 1.0f, 1.0f), pow(1.0f - NdotH, 5.0f));
    return D * V * F * lerp(0.4f, 1.8f, oiliness) * specularColor;
}

// Hemisphere ambient with sky/ground split
float3 HemisphereAmbient(float3 normal, float3 albedo, float3 skyColor, float3 groundColor)
{
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 ambientColor = lerp(groundColor, skyColor, up);
    return ambientColor * albedo;
}

//////////////////////////////////////////////////////////////////////////////////
// Pixel Shader
//////////////////////////////////////////////////////////////////////////////////

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent - normal * dot(input.tangent, normal));
    const float3 bitangent = cross(normal, tangent);

    // ===== MICRO SURFACE DETAIL (pores, fine wrinkles, vellus hair) =====
    const float poreScale = max(Extra2.w, 0.01f);
    const float2 uvPore = input.uv * poreScale;

    // Multi-scale procedural detail
    const float poreFine = ValueNoise(uvPore * 1400.0f);
    const float poreMid = ValueNoise(uvPore * 350.0f + 7.3f);
    const float poreCoarse = Fbm(uvPore * 90.0f + 11.0f, 5);

    // Micro-normal map (if provided)
    const float3 microMap = MicroNormal.Sample(LinearSampler, input.uv * poreScale * 8.0f).xyz * 2.0f - 1.0f;
    const float microStrength = Extra.w;

    // Detail mask from texture (0 = smooth like palms, 1 = rough like forehead)
    const float detailMaskVal = DetailMask.Sample(LinearSampler, input.uv).r;
    const float detailMask = lerp(0.2f, 1.0f, detailMaskVal);

    // Vellus hair (peach fuzz) - subtle normal perturbation along tangent
    const float vellus = Extra4.w;
    const float vellusNoise = ValueNoise3D(input.worldPosition * 200.0f + float3(13.0f, 7.0f, 19.0f));
    const float3 vellusNormal = tangent * (vellusNoise - 0.5f) * 0.08f * vellus * detailMask;

    // Combined normal perturbation
    normal = normalize(normal
        + tangent * (microMap.x * 0.45f + (poreFine - 0.5f) * 0.15f) * microStrength * detailMask
        + bitangent * (microMap.y * 0.45f + (poreMid - 0.5f) * 0.12f) * microStrength * detailMask
        + normal * (poreCoarse - 0.5f) * 0.06f * detailMask
        + vellusNormal);

    // ===== ALBEDO =====
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    albedo *= input.color.rgb;

    // Physically-based skin color from melanin/hemoglobin/carotene (Extra5)
    const float melanin = Extra5.x;
    const float hemoglobin = Extra5.y;
    const float carotene = Extra5.z;

    // Base melanin variation (fbm for natural variation)
    const float melaninVar = Fbm(input.uv * 28.0f + 3.7f, 3);
    albedo *= lerp(float3(0.88f, 0.88f, 0.88f), float3(1.12f, 1.12f, 1.12f), melaninVar);

    // Apply melanin/hemoglobin/carotene tinting
    // Melanin: darker, more saturated in red-brown
    albedo = lerp(albedo, albedo * float3(0.85f, 0.65f, 0.55f), melanin * 0.6f);
    // Hemoglobin: redder (blood)
    albedo = lerp(albedo, albedo * float3(1.08f, 0.92f, 0.88f), hemoglobin * 0.8f);
    // Carotene: yellower
    albedo = lerp(albedo, albedo * float3(1.05f, 1.02f, 0.90f), carotene * 0.5f);

    // Freckles
    const float freckleMask = smoothstep(0.68f, 0.88f, Fbm(input.uv * 180.0f + 5.0f, 4));
    albedo = lerp(albedo, albedo * float3(0.68f, 0.42f, 0.28f), freckleMask * Extra2.x * 0.8f);

    // Moles
    const float moleMask = smoothstep(0.94f, 0.995f, Hash21(floor(input.uv * 380.0f)));
    albedo = lerp(albedo, float3(0.12f, 0.07f, 0.045f), moleMask * Extra2.y);

    // Wrinkles (darken creases)
    const float crease = 1.0f - smoothstep(0.015f, 0.14f, abs(poreCoarse - 0.5f));
    albedo *= 1.0f - crease * Extra2.z * 0.28f;

    // Tan and redness (Extra3)
    albedo = lerp(albedo, albedo * float3(1.08f, 0.92f, 0.84f), Extra3.y * 0.7f);
    albedo = lerp(albedo, albedo * float3(1.12f, 0.88f, 0.85f), Extra3.z * 0.6f);

    // Clamp to plausible skin range
    albedo = clamp(albedo, float3(0.035f, 0.025f, 0.020f), float3(0.35f, 0.28f, 0.22f));

    // ===== LIGHTING SETUP =====
    const float3 lightDirection = normalize(SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDirection, halfVector));

    // Roughness from Extra.x (base) modified by oiliness (Extra.z)
    const float roughness = clamp(Extra.x * 0.7f + 0.28f - Extra.z * 0.1f, 0.18f, 0.7f);

    const float shadow = SampleShadow(input.worldPosition, normal);

    // ===== MULTI-LAYER SUBSURFACE SCATTERING =====
    const float sssThickness = Extra.y; // overall subsurface scale
    const float epidermisThickness = max(Extra4.x, 0.001f);
    const float dermisThickness = max(Extra4.y, 0.001f);
    const float subcutaneousThickness = max(Extra4.z, 0.001f);
    const float bloodOxygenation = saturate(Extra4.w);

    const float3 sss = SubsurfaceMultiLayer(
        albedo, lightDirection, viewDirection, normal, tangent, bitangent,
        epidermisThickness * sssThickness,
        dermisThickness * sssThickness,
        subcutaneousThickness * sssThickness,
        bloodOxygenation,
        melanin, hemoglobin, carotene
    );

    // ===== SPECULAR (GGX with skin F0 + oil lobe) =====
    const float a = max(roughness * roughness, 0.0001f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1.0e-7f);
    const float k = a * 0.5f + 0.002f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));
    const float F = 0.028f + 0.972f * pow(1.0f - VdotH, 5.0f);

    // Oil specular lobe (sharp highlights on oily areas)
    const float oiliness = Extra.z;
    const float oilRoughness = lerp(roughness, 0.04f, oiliness * 0.8f);
    const float oilD = D_GGX(NdotH, oilRoughness);
    const float oilVis = V_Smith(NdotV, NdotL, oilRoughness);
    const float oilF = 0.028f + 0.972f * pow(1.0f - VdotH, 5.0f);

    // Primary specular + oil lobe
    const float3 specular = (D * vis * F + oilD * oilVis * oilF * oiliness * 0.5f) * float3(1.0f, 1.0f, 1.0f);

    // ===== AMBIENT =====
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.55f, 0.68f, 0.95f);
    const float3 groundAmb = Ambient.rgb * float3(0.35f, 0.30f, 0.25f);
    const float3 ambientDiffuse = lerp(groundAmb, skyAmb, up) * albedo;
    const float specFresnel = 0.028f + 0.972f * pow(1.0f - NdotV, 5.0f);
    const float3 ambientSpec = lerp(groundAmb, skyAmb, up) * specFresnel * 0.4f;

    // ===== SPECULAR OCCLUSION (cavity map from detail mask) =====
    const float specOcclusion = lerp(0.4f, 1.0f, detailMaskVal);

    // ===== RIM LIGHT (subsurface glow at silhouette) =====
    const float rim = pow(1.0f - NdotV, 4.0f);
    const float3 rimColor = skyAmb * rim * 0.5f;

    // ===== FINAL COMPOSITION =====
    const float3 sunDiffuse = sss * NdotL;
    const float3 sunSpecular = specular * SunColor.rgb * NdotL * specOcclusion;
    float3 color = (sunDiffuse + sunSpecular) * SunColor.rgb * shadow
                       + ambientDiffuse
                       + ambientSpec * shadow
                       + rimColor * shadow;

    // Warm ground bounce
    color += albedo * float3(0.08f, 0.06f, 0.04f) * saturate(-normal.y + 0.5f);

    // Contact shadows / AO approximation in creases
    color *= lerp(0.92f, 1.0f, detailMaskVal);

    return float4(color, 1.0f);
}
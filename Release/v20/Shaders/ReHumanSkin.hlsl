#pragma pack_matrix(row_major)

// ReHuman skin shader.
// Physically based skin with subsurface scattering approximation, micro-pores,
// oil specular, freckles/moles and animated wrinkle detail. Uses the engine's
// shared Frame/Object constant layout so it can be dropped into the existing
// D3D12 pipeline. Skinned vertices are enabled with REHUMAN_SKINNED.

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
    float4 Extra;   // x roughness, y subsurface, z oiliness, w microNormal
    float4 Extra2;  // x freckles, y moles, z wrinkles, w poreScale
    float4 Extra3;  // x subsurfaceRadius, y tan, z redness, w unused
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

    // Performance: a 3x3 box (nine comparison samples) per character pixel
    // is the most expensive part of the skin shader. A four-tap rotated
    // Poisson disc gives the same soft shadow for less than half the
    // texture fetches.
    //
    // The shadow map is 1024x1024, so the texel size has to come from the
    // frame constants - the old hard-coded 1/2048 spread the kernel over
    // twice the correct area.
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
    float2 rotation = float2(cos(angle), sin(angle));

    float visibility = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float2 offset = float2(kPoisson[i].x * rotation.x -
                               kPoisson[i].y * rotation.y,
                               kPoisson[i].x * rotation.y +
                               kPoisson[i].y * rotation.x);
        visibility += ShadowMap.SampleCmpLevelZero(
            ShadowSampler, uv + offset * texel, compare);
    }
    return lerp(1.0f, visibility * 0.125f, ShadowParams.z);
}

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

float3 SubsurfaceApprox(float3 albedo, float3 lightDirection, float3 normal,
                        float3 viewDirection, float thickness)
{
    // Improved wrapped diffuse + translucency for skin.
    // Uses a two-lobe model: tight wrap for diffuse + wide back-scatter for SSS.
    const float wrap = saturate((dot(normal, lightDirection) + 0.5f) / 1.5f);
    // Translucency: light passes through thin skin (ears, nose, fingers)
    const float back = saturate(dot(viewDirection, -lightDirection));
    const float translucency = pow(back, 4.0f) * thickness;
    // Skin scatter tint: red-dominant (blood under skin)
    const float3 scatterTint = float3(1.0f, 0.35f, 0.22f);
    // Diffuse with wrap
    float3 diffuse = albedo * wrap;
    // Add translucent SSS term
    diffuse += scatterTint * translucency * albedo * 0.6f;
    return diffuse;
}

// Specular with skin-appropriate F0 (skin ~0.04 = 4% reflectance)
float3 SkinSpecular(float NdotH, float NdotV, float NdotL, float roughness,
                    float oiliness, float3 specularColor)
{
    const float D = D_GGX(NdotH, roughness);
    const float V = V_Smith(NdotV, NdotL, roughness);
    const float F0 = 0.04f;  // Skin dielectric F0
    const float F = F0 + (1.0f - F0) * pow(1.0f - NdotH, 5.0f);
    return D * V * F * lerp(0.5f, 1.5f, oiliness) * specularColor;
}

// Fresnel Schlick approximation
float3 FresnelSchlick(float cosTheta, float3 F0)
{
    return F0 + (1.0f - F0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

// Hemisphere ambient with sky/ground split
float3 HemisphereAmbient(float3 normal, float3 albedo, float3 skyColor, float3 groundColor)
{
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 ambientColor = lerp(groundColor, skyColor, up);
    return ambientColor * albedo;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection =
        normalize(CameraPos.xyz - input.worldPosition);
    float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent - normal * dot(input.tangent, normal));
    const float3 bitangent = cross(normal, tangent);

    // ===== MICRO SURFACE DETAIL (pores, wrinkles, skin texture) =====
    const float poreScale = max(Extra2.w, 0.01f);
    const float poreFine = ValueNoise(input.uv * 1400.0f * poreScale);
    const float poreMid = ValueNoise(input.uv * 350.0f * poreScale + 7.3f);
    const float poreCoarse = Fbm(input.uv * 90.0f + 11.0f);
    const float3 micro =
        MicroNormal.Sample(LinearSampler, input.uv * poreScale * 8.0f).xyz * 2.0f - 1.0f;
    const float microStrength = Extra.w;
    const float detailMaskVal = DetailMask.Sample(LinearSampler, input.uv).r;
    const float detailMask = lerp(0.3f, 1.0f, detailMaskVal);
    normal = normalize(normal
        + tangent * (micro.x * 0.45f + (poreFine - 0.5f) * 0.15f) * microStrength * detailMask
        + bitangent * (micro.y * 0.45f + (poreMid - 0.5f) * 0.12f) * microStrength * detailMask
        + normal * (poreCoarse - 0.5f) * 0.06f * detailMask);

    // ===== ALBEDO =====
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    albedo *= input.color.rgb;
    albedo = clamp(albedo, float3(0.045f, 0.038f, 0.030f), float3(0.30f, 0.24f, 0.19f));

    // Melanin variation
    const float melanin = Fbm(input.uv * 28.0f + 3.7f);
    albedo *= lerp(0.88f, 1.12f, melanin);

    // Freckles
    const float freckleMask = smoothstep(0.68f, 0.88f, Fbm(input.uv * 180.0f + 5.0f));
    albedo = lerp(albedo, albedo * float3(0.68f, 0.42f, 0.28f), freckleMask * Extra2.x * 0.8f);

    // Moles
    const float moleMask = smoothstep(0.94f, 0.995f, Hash21(floor(input.uv * 380.0f)));
    albedo = lerp(albedo, float3(0.12f, 0.07f, 0.045f), moleMask * Extra2.y);

    // Wrinkles darken creases
    const float crease = 1.0f - smoothstep(0.015f, 0.14f, abs(poreCoarse - 0.5f));
    albedo *= 1.0f - crease * Extra2.z * 0.28f;

    // Tan and redness (hemoglobin)
    albedo = lerp(albedo, albedo * float3(1.08f, 0.92f, 0.84f), Extra3.y * 0.7f);
    albedo = lerp(albedo, albedo * float3(1.12f, 0.88f, 0.85f), Extra3.z * 0.6f);

    // ===== LIGHTING SETUP =====
    const float3 lightDirection = normalize(-SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDirection, halfVector));
    const float roughness = clamp(Extra.x * 0.7f + 0.28f - Extra.z * 0.1f, 0.22f, 0.65f);

    const float shadow = SampleShadow(input.worldPosition, normal);

    // ===== SUBSURFACE SCATTERING =====
    const float sssThickness = Extra.y;
    const float wrap = saturate((dot(normal, lightDirection) + 0.6f) / 1.6f);
    const float back = saturate(dot(viewDirection, -lightDirection));
    const float translucency = pow(back, 3.0f) * sssThickness;
    const float3 scatterProfile = float3(1.0f, 0.48f, 0.30f);
    const float sssRadius = max(Extra3.x, 0.01f);
    const float3 sss = albedo * scatterProfile *
        (wrap * 0.85f + translucency * 0.6f) * sssRadius * 2.0f;

    // ===== SPECULAR (GGX with skin F0) =====
    const float a = max(roughness * roughness, 0.0001f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1.0e-7f);
    const float k = a * 0.5f + 0.002f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));
    const float F = 0.04f + 0.96f * pow(1.0f - VdotH, 5.0f);
    const float oiliness = Extra.z;
    const float oilD = pow(NdotH, lerp(600.0f, 80.0f, oiliness)) * lerp(8.0f, 1.0f, oiliness);
    const float3 specular = (D * vis * F + oilD * F * 0.3f) * (0.5f + oiliness * 1.5f);

    // ===== AMBIENT =====
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.55f, 0.68f, 0.95f);
    const float3 groundAmb = Ambient.rgb * float3(0.35f, 0.30f, 0.25f);
    const float3 ambientDiffuse = lerp(groundAmb, skyAmb, up) * albedo;
    const float specFresnel = 0.04f + 0.96f * pow(1.0f - NdotV, 5.0f);
    const float3 ambientSpec = lerp(groundAmb, skyAmb, up) * specFresnel * 0.5f;

    // ===== SPECULAR OCCLUSION =====
    const float specOcclusion = lerp(0.45f, 1.0f, detailMaskVal);

    // ===== RIM LIGHT =====
    const float rim = pow(1.0f - NdotV, 4.0f);
    const float3 rimColor = skyAmb * rim * 0.6f;

    // ===== FINAL COMPOSITION =====
    const float3 sunDiffuse = sss * NdotL;
    const float3 sunSpecular = specular * SunColor.rgb * NdotL * specOcclusion;
    float3 color = (sunDiffuse + sunSpecular) * SunColor.rgb * shadow
                       + ambientDiffuse
                       + ambientSpec * shadow
                       + rimColor * shadow;

    // Warm ground bounce
    color += albedo * float3(0.08f, 0.06f, 0.04f) * saturate(-normal.y + 0.5f);

    return float4(color, 1.0f);
}

#pragma pack_matrix(row_major)

// ReHuman eye shader.
// Layered cornea/sclera rendering with parallax iris, limbal ring, pupil
// dilation, procedural veins, wet corneal highlight and a cheap caustic term
// that projects light through the iris onto the sclera.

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
    float4 Extra;   // x pupilScale, y limbalRing, z redness, w wetness
    float4 Extra2;  // x caustics, y gloss, z irisDepth, w ior
    float4 Extra3;
};

Texture2D Albedo : register(t0);
Texture2D ShadowMap : register(t1);
Texture2D IrisTexture : register(t2);
Texture2D ScleraTexture : register(t3);
SamplerState LinearSampler : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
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
    const float4 worldPosition = mul(float4(input.pos, 1.0f), World);
    output.position = mul(worldPosition, ViewProj);
    output.worldPosition = worldPosition.xyz;
    output.normal = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
    output.tangent = normalize(mul(float4(1.0f, 0.0f, 0.0f, 0.0f), World).xyz);
    output.bitangent = normalize(mul(float4(0.0f, 1.0f, 0.0f, 0.0f), World).xyz);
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

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection =
        normalize(CameraPos.xyz - input.worldPosition);
    const float3 normal = normalize(input.normal);

    const float2 centred = input.uv * 2.0f - 1.0f;
    const float radial = length(centred);
    const float irisRadius = 0.52f;
    const float pupilRadius = 0.16f * Extra.x;

    // ===== PARALLAX CORNEA (view-dependent iris shift) =====
    const float3 tangent = normalize(input.tangent);
    const float3 bitangent = normalize(input.bitangent);
    const float2 parallax =
        float2(dot(viewDirection, tangent), dot(viewDirection, bitangent)) *
        Extra2.z * 32.0f;

    const float2 irisUV = centred * 0.5f + 0.5f + parallax;

    // ===== DETAILED IRIS =====
    const float3 irisBase = IrisTexture.Sample(LinearSampler, irisUV).rgb * Tint.rgb;
    const float irisRadial = length(centred);
    const float angle = atan2(centred.y, centred.x);
    // Crypts (radial dark spots)
    const float crypts = ValueNoise(float2(angle * 10.0f, irisRadial * 35.0f) + 3.0f);
    // Fibers (fine radial lines)
    const float fibers = ValueNoise(float2(angle * 32.0f, irisRadial * 70.0f) + 7.0f);
    // Collarette (zigzag ring near pupil)
    const float collarette = smoothstep(0.22f, 0.32f, irisRadial) *
                             (1.0f - smoothstep(0.32f, 0.42f, irisRadial));
    // Limbal ring (dark outer edge)
    const float limbalRing = smoothstep(irisRadius * 0.82f, irisRadius, radial) * Extra.y;
    // Wolfflin nodules
    const float nodules = smoothstep(0.75f, 0.95f, ValueNoise(float2(angle * 18.0f, 5.0f)));

    float irisDetail = 0.5f + crypts * 0.22f + fibers * 0.18f + collarette * 0.2f + nodules * 0.1f;
    float3 iris = irisBase * irisDetail;
    iris *= 1.0f - limbalRing * 0.85f;

    // Pupil (pure black with soft edge)
    const float pupil = 1.0f - smoothstep(pupilRadius * 0.8f, pupilRadius * 1.1f, radial);
    iris = lerp(iris, float3(0.002f, 0.002f, 0.002f), pupil);

    // ===== SCLERA (white of eye) =====
    float3 sclera = ScleraTexture.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    sclera = lerp(sclera, float3(0.95f, 0.93f, 0.88f), 0.4f);
    // Blood vessels
    const float veinField = ValueNoise(float2(centred.x * 12.0f - 3.0f, centred.y * 32.0f) + 7.0f);
    const float veins = smoothstep(0.58f, 0.95f, veinField) *
                        smoothstep(0.3f, 0.9f, radial) *
                        (1.0f - smoothstep(irisRadius, irisRadius * 1.2f, radial));
    sclera = lerp(sclera, float3(0.75f, 0.28f, 0.24f), veins * Extra.z * 0.65f);
    // Redness at edges (tired eyes)
    sclera *= 1.0f - smoothstep(0.7f, 1.0f, radial) * Extra.z * 0.3f;
    // Slight yellow tint at corners
    sclera = lerp(sclera, sclera * float3(1.05f, 1.0f, 0.85f),
                  smoothstep(0.5f, 1.0f, abs(centred.x)) * 0.2f);

    // ===== BLEND IRIS + SCLERA =====
    const float irisMask = 1.0f - smoothstep(irisRadius * 0.96f, irisRadius * 1.04f, radial);
    float3 color = lerp(sclera, iris, irisMask);

    // ===== CAUSTIC (light through iris onto sclera) =====
    const float caustic = smoothstep(irisRadius * 0.5f, irisRadius * 1.3f, radial) *
                          (1.0f - smoothstep(irisRadius * 1.3f, irisRadius * 1.8f, radial));
    color += Tint.rgb * caustic * Extra2.x * 0.25f;

    // ===== CORNEA (wet, glossy surface) =====
    const float3 lightDir = normalize(-SunDir.xyz);
    const float3 halfVector = normalize(lightDir + viewDirection);
    const float NdotH = saturate(dot(normal, halfVector));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1e-4f;
    const float NdotL = saturate(dot(normal, lightDir));

    // GGX for sharp corneal highlight
    const float corneaRoughness = lerp(0.03f, 0.12f, 1.0f - Extra2.y);
    const float a = corneaRoughness * corneaRoughness;
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1e-7f);
    const float F = 0.04f + 0.96f * pow(1.0f - saturate(dot(halfVector, viewDirection)), 5.0f);
    const float k = a * 0.5f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));
    const float specular = D * vis * F * NdotL;

    // Sharp wet highlight + broad sheen
    color += SunColor.rgb * specular * Extra.w * 6.0f;
    color += SunColor.rgb * pow(NdotH, 18.0f) * 0.2f * Extra.w;

    // ===== RIM / AMBIENT =====
    const float rim = pow(1.0f - NdotV, 3.0f);
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.7f, 0.8f, 1.0f);
    const float3 groundAmb = Ambient.rgb * float3(0.4f, 0.35f, 0.3f);
    const float3 ambient = lerp(groundAmb, skyAmb, up);
    color += ambient * rim * 0.3f;

    // ===== FINAL LIGHTING =====
    const float3 lit = color * ambient * 1.2f + color * SunColor.rgb * NdotL * 0.5f;
    return float4(lit + color * 0.25f, 1.0f);
}

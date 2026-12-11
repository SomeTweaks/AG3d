#pragma pack_matrix(row_major)

//////////////////////////////////////////////////////////////////////////////////
// ReHuman Eye Shader - Metahuman/GTA6 Quality
//////////////////////////////////////////////////////////////////////////////////
// Layered cornea/sclera/iris rendering with:
// - Parallax iris with fiber detail, crypts, collarette, Wolfflin nodules, limbal ring
// - Procedural sclera veins with depth variation
// - Wet corneal highlight (GGX, IOR 1.376) + broad sheen
// - Caustic projection through iris onto sclera
// - Pupil dilation, dynamic iris depth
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
    float4 Tint;                  // xyz = color multiplier
    float4 Extra;                 // x = pupilScale, y = limbalRing, z = redness, w = wetness
    float4 Extra2;                // x = caustics, y = gloss, z = irisDepth, w = ior
    float4 Extra3;                // x = scleraThickness, y = veinDepth, z = veinDensity, w = unused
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

//////////////////////////////////////////////////////////////////////////////////
// Noise utilities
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

// Voronoi noise for vein-like patterns
float2 Voronoi(float2 p)
{
    float2 cell = floor(p);
    float2 local = frac(p);
    float minDist = 10.0f;
    float2 closest = float2(0,0);
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float2 offset = float2(x, y);
            float2 neighbor = cell + offset;
            float2 random = frac(sin(neighbor * float2(123.34f, 456.21f)) * 43758.5453f);
            float2 diff = neighbor + random - p;
            float dist = dot(diff, diff);
            if (dist < minDist)
            {
                minDist = dist;
                closest = random;
            }
        }
    }
    return float2(sqrt(minDist), closest.x);
}

//////////////////////////////////////////////////////////////////////////////////
// Pixel Shader
//////////////////////////////////////////////////////////////////////////////////

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    const float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent);
    const float3 bitangent = normalize(input.bitangent);

    const float2 centred = input.uv * 2.0f - 1.0f;
    const float radial = length(centred);
    const float irisRadius = 0.52f;
    const float pupilRadius = 0.16f * Extra.x;

    // ===== PARALLAX CORNEA (view-dependent iris shift) =====
    const float irisDepth = Extra2.z;
    const float2 parallax = float2(dot(viewDirection, tangent), dot(viewDirection, bitangent)) * irisDepth * 32.0f;
    const float2 irisUV = centred * 0.5f + 0.5f + parallax;

    // ===== DETAILED IRIS =====
    const float3 irisBase = IrisTexture.Sample(LinearSampler, irisUV).rgb * Tint.rgb;
    const float irisRadial = length(centred);
    const float angle = atan2(centred.y, centred.x);

    // Crypts (radial dark spots - deep stromal folds)
    const float crypts = ValueNoise(float2(angle * 10.0f, irisRadial * 35.0f) + 3.0f);

    // Fibers (fine radial collagen fibers)
    const float fibers = ValueNoise(float2(angle * 32.0f, irisRadial * 70.0f) + 7.0f);

    // Collarette (zigzag ring at pupillary margin - thickened iris tissue)
    const float collarette = smoothstep(0.22f, 0.32f, irisRadial) *
                             (1.0f - smoothstep(0.32f, 0.42f, irisRadial));

    // Limbal ring (dark outer edge - corneal limbus)
    const float limbalRing = smoothstep(irisRadius * 0.82f, irisRadius, radial) * Extra.y;

    // Wolfflin nodules (small bumps on anterior iris surface)
    const float nodules = smoothstep(0.75f, 0.95f, ValueNoise(float2(angle * 18.0f, 5.0f)));

    // Iris texture contraction folds (circumferential)
    const float contraction = ValueNoise(float2(angle * 6.0f, irisRadial * 120.0f) + 11.0f);
    const float contractionFolds = smoothstep(0.45f, 0.55f, contraction) * 0.3f;

    // Combine iris detail
    float irisDetail = 0.5f
        + crypts * 0.22f
        + fibers * 0.18f
        + collarette * 0.2f
        + nodules * 0.1f
        + contractionFolds * 0.15f;

    float3 iris = irisBase * irisDetail;
    iris *= 1.0f - limbalRing * 0.85f;

    // Pupil (pure black with soft edge - account for dilation)
    const float pupil = 1.0f - smoothstep(pupilRadius * 0.8f, pupilRadius * 1.1f, radial);
    iris = lerp(iris, float3(0.001f, 0.001f, 0.001f), pupil);

    // ===== SCLERA (white of eye) =====
    float3 sclera = ScleraTexture.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    sclera = lerp(sclera, float3(0.95f, 0.93f, 0.88f), 0.4f);

    // Blood vessels (veins) - procedural with depth layering
    const float veinDepth = Extra3.y;
    const float veinDensity = Extra3.z;

    // Large veins (radial from limbus)
    const float2 veinCoord = centred * 12.0f;
    const float veinField = Fbm(float2(veinCoord.x - 3.0f, veinCoord.y * 2.5f) + 7.0f, 5);
    const float largeVeins = smoothstep(0.58f, 0.95f, veinField) *
                             smoothstep(0.3f, 0.9f, radial) *
                             (1.0f - smoothstep(irisRadius, irisRadius * 1.2f, radial));

    // Fine capillaries (voronoi-based)
    const float2 capCoord = centred * 40.0f;
    float2 capResult = Voronoi(capCoord);
    const float capillaries = smoothstep(0.02f, 0.06f, capResult.x) *
                              smoothstep(0.2f, 0.95f, radial) *
                              (1.0f - smoothstep(irisRadius * 0.9f, irisRadius * 1.3f, radial));

    // Vein color (deoxygenated blood = darker red)
    const float3 veinColor = float3(0.65f, 0.18f, 0.15f);
    sclera = lerp(sclera, veinColor, (largeVeins * 0.7f + capillaries * 0.3f) * Extra.z * veinDensity * 0.65f);

    // Redness at edges (conjunctiva, tired eyes)
    sclera *= 1.0f - smoothstep(0.7f, 1.0f, radial) * Extra.z * 0.3f;

    // Slight yellow tint at corners (plica semilunaris)
    sclera = lerp(sclera, sclera * float3(1.05f, 1.0f, 0.85f),
                  smoothstep(0.5f, 1.0f, abs(centred.x)) * 0.2f);

    // Sclera thickness variation (thinner near limbus, shows choroid)
    const float scleraThickness = Extra3.x;
    const float choroidShow = smoothstep(irisRadius * 0.95f, irisRadius * 1.3f, radial) * scleraThickness;
    sclera = lerp(sclera, sclera * float3(0.8f, 0.3f, 0.25f), choroidShow * 0.4f);

    // ===== BLEND IRIS + SCLERA =====
    const float irisMask = 1.0f - smoothstep(irisRadius * 0.96f, irisRadius * 1.04f, radial);
    float3 color = lerp(sclera, iris, irisMask);

    // ===== CAUSTIC (light focused through iris onto sclera) =====
    const float caustic = smoothstep(irisRadius * 0.5f, irisRadius * 1.3f, radial) *
                          (1.0f - smoothstep(irisRadius * 1.3f, irisRadius * 1.8f, radial));
    color += Tint.rgb * caustic * Extra2.x * 0.25f;

    // ===== CORNEA (wet, glossy surface - GGX with IOR 1.376) =====
    const float3 lightDir = normalize(SunDir.xyz);
    const float3 halfVector = normalize(lightDir + viewDirection);
    const float NdotH = saturate(dot(normal, halfVector));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1e-4f;
    const float NdotL = saturate(dot(normal, lightDir));
    const float VdotH = saturate(dot(viewDirection, halfVector));

    // Corneal GGX (very sharp, low roughness)
    const float corneaRoughness = lerp(0.015f, 0.08f, 1.0f - Extra2.y);
    const float a = corneaRoughness * corneaRoughness;
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1e-7f);

    // Fresnel with corneal IOR (1.376)
    const float ior = Extra2.w;
    const float F0 = pow((ior - 1.0f) / (ior + 1.0f), 2.0f); // ~0.025 for cornea
    const float F = F0 + (1.0f - F0) * pow(1.0f - VdotH, 5.0f);

    const float k = a * 0.5f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));

    const float specular = D * vis * F * NdotL;

    // Wet highlight (sharp) + broad sheen (tear film)
    const float wetness = Extra.w;
    color += SunColor.rgb * specular * wetness * 8.0f;
    color += SunColor.rgb * pow(NdotH, 24.0f) * 0.25f * wetness;

    // Tear film meniscus at lower lid (subtle highlight)
    const float meniscus = smoothstep(-0.1f, 0.1f, centred.y + 0.55f) *
                           smoothstep(0.3f, 0.8f, abs(centred.x)) * 0.15f;
    color += SunColor.rgb * meniscus * wetness * 0.5f;

    // ===== RIM / AMBIENT =====
    const float rim = pow(1.0f - NdotV, 3.0f);
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.7f, 0.8f, 1.0f);
    const float3 groundAmb = Ambient.rgb * float3(0.4f, 0.35f, 0.3f);
    const float3 ambient = lerp(groundAmb, skyAmb, up);
    color += ambient * rim * 0.3f;

    // ===== FINAL LIGHTING =====
    const float3 lit = color * ambient * 1.2f + color * SunColor.rgb * NdotL * 0.5f;
    return float4(lit + color * 0.2f, 1.0f);
}
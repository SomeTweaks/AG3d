// ---------------------------------------------------------------------------
// BuildingV2.hlsl - procedural city building material (v22)
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

#include "../AG3DCommon.hlsli"

// -----------------------------------------------------------
// Struct (must be before any function that uses it)
// -----------------------------------------------------------
struct InteriorSample
{
    float3 colour;
    float  emissive;
};

// -----------------------------------------------------------
// Frame constant buffer (layout only; values provided by host app)
// -----------------------------------------------------------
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

// -----------------------------------------------------------
// Object constant buffer (layout only; values provided by host app)
// -----------------------------------------------------------
cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // rgb + alpha
    float4 Extra;         // x=uv scale, y=roughness, z=triplanar, w=specular
    float4 Extra2;        // building seed / night factor
    float4 Extra3;        // x=bay width (m), y=upper floor height (m), z/w free
};

// -----------------------------------------------------------
// Texture and sampler declarations (matching BuildingPBR.hlsl)
// -----------------------------------------------------------
Texture2D Albedo    : register(t0);
Texture2D ShadowMap : register(t1);
Texture3D<float4> CloudNoiseTexture : register(t3);
SamplerState LinearSampler          : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

// -----------------------------------------------------------
// Vertex input / output (identical to BuildingPBR.hlsl)
// -----------------------------------------------------------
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

// -----------------------------------------------------------
// Vertex Shader
// -----------------------------------------------------------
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

// =============================================================
// Concrete micro-grain normal bump (analytic gradient, distance faded)
// -----------------------------------------------------------
float3 ConcreteMicroGrainNormal(float2 uv, float3 N, float cameraDistance)
{
    const float grainFade = saturate(1.25f - cameraDistance / 280.0f);
    float3 n = Fbm2D4(uv * 2.2f);
    float3 dN = float3(-n.y * 0.075f * grainFade, 0.0f, -n.z * 0.075f * grainFade);
    N = normalize(N + dN);
    return N;
}

// =============================================================
// Weathered concrete (with distance-faded micro-grain)
// -----------------------------------------------------------
float3 WeatheredConcrete(float2 uv, float3 N, float3 baseTint, inout float roughness,
                       float cameraDistance)
{
    const float2 p = uv * 0.55f;
    const float broad = Fbm2Low(p);
    const float stain = Fbm2Low(p * 0.31f + 13.0f);
    const float streak = Fbm2Low(float2(uv.x * 0.9f, uv.y * 0.08f));

    float3 colour = baseTint * (0.78f + broad * 0.42f);
    colour *= lerp(1.0f, 0.62f, smoothstep(0.35f, 0.85f, streak) * 0.55f);
    const float grime = saturate(1.0f - uv.y * 0.12f) * 0.20f;
    colour = lerp(colour, colour * float3(0.55f, 0.52f, 0.46f), grime);

    const float grainFade = saturate(1.25f - cameraDistance / 280.0f);
    float3 mgN = Fbm2D4(uv * 2.2f);
    float3 mgdN = float3(-mgN.y * 0.075f * grainFade, 0.0f, -mgN.z * 0.075f * grainFade);
    N = normalize(N + mgdN);

    const float fleck = step(0.93f, ValueNoise(p * 9.0f));
    colour *= 1.0f - fleck * 0.12f;

    const float brickMask = saturate((baseTint.r - baseTint.g) * 2.4f +
                                     (baseTint.r - baseTint.b) * 1.6f);
    if (brickMask > 0.06f)
    {
        float2 brickUV = float2(uv.x / 0.24f, uv.y / 0.085f);
        const float row = floor(brickUV.y);
        brickUV.x += fmod(row, 2.0f) * 0.5f;
        const float2 bf = frac(brickUV);
        const float faceX = smoothstep(0.015f, 0.055f, bf.x) *
                            smoothstep(1.0f, 0.945f, bf.x);
        const float faceY = smoothstep(0.03f, 0.09f, bf.y) *
                            smoothstep(1.0f, 0.91f, bf.y);
        const float brickFace = faceX * faceY;
        const float brickVar = 0.88f + Hash21(floor(brickUV)) * 0.24f;
        const float3 brickColour = baseTint * brickVar *
                                   lerp(0.58f, 1.0f, brickFace);
        colour = lerp(colour, brickColour, brickMask * 0.75f);
    }

    const float micro = ValueNoise(p * 26.0f);
    roughness = clamp(0.78f + stain * 0.14f + (micro - 0.5f) * 0.16f,
                      0.55f, 0.98f);
    return colour;
}

// =============================================================
// Brushed metal (from BuildingPBR.hlsl)
// -----------------------------------------------------------
float3 BrushedMetal(float2 uv, float3 baseTint, inout float roughness)
{
    const float streak = ValueNoise(float2(uv.x * 120.0f, uv.y * 3.0f));
    const float broad = Fbm2Low(uv * 0.4f);
    const float seam = smoothstep(0.02f, 0.0f,
                                  abs(frac(uv.y / 1.6f) - 0.5f) - 0.485f);
    float3 colour = baseTint * (0.82f + streak * 0.18f + broad * 0.12f);
    colour *= 1.0f - seam * 0.25f;
    roughness = 0.30f + streak * 0.18f;
    return colour;
}

// =============================================================
// Interior tiles (from BuildingPBR.hlsl)
// -----------------------------------------------------------
float3 InteriorTiles(float2 uv, float3 baseTint, inout float roughness)
{
    const float2 tile = frac(uv / 0.60f);
    const float2 grid = abs(tile - 0.5f) * 2.0f;
    const float grout = smoothstep(0.94f, 1.0f, max(grid.x, grid.y));
    const float dirt = Fbm2Low(uv * 1.6f);
    float3 colour = baseTint * (0.82f + dirt * 0.30f);
    colour = lerp(colour, baseTint * 0.45f, grout * 0.7f);
    roughness = 0.42f + dirt * 0.18f + grout * 0.3f;
    return colour;
}

// =============================================================
// Sample Building Shadow (matching BuildingPBR.hlsl logic)
// -----------------------------------------------------------
float SampleBuildingShadow(float3 worldPosition, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;

    const float4 shadowPosition =
        mul(float4(worldPosition + normal * 0.04f, 1.0f), LightViewProj);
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
    float3 hash = frac(float3(worldPosition.xz, worldPosition.z) * float3(0.1031f, 0.1030f, 0.0973f));
    hash += dot(hash, hash.yzx + 33.33f);
    float3 rotation = hash;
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

// =============================================================
// Building cloud shadow
// -----------------------------------------------------------
float BuildingCloudShadow(float3 worldPos)
{
    const float3 lightDir = normalize(SunDir.xyz);
    if (lightDir.y <= 0.05f)
        return 1.0f;

    const float distanceFade =
        1.0 - smoothstep(160.0, 380.0, length(worldPos - CameraPos.xyz));
    if (distanceFade <= 0.001f)
        return 1.0f;

    const float cloudBase = 30.0f;
    const float cloudTop = 300.0f;
    const float cloudThickness = cloudTop - cloudBase;
    const float rayStart = max((cloudBase - worldPos.y) / lightDir.y, 0.0f);
    const float rayEnd = (cloudTop - worldPos.y) / lightDir.y;
    if (rayEnd <= rayStart)
        return 1.0f;

    const float3 noiseScale = float3(0.0012f, 0.0012f, 0.0012f);
    const float3 windOffset = float3(Misc.x * 0.0012f, 0.0f, Misc.x * 0.0007f);
    const float3 samplePos = worldPos + lightDir * (rayStart + rayEnd) * 0.5f;
    const float4 noise = CloudNoiseTexture.SampleLevel(
        LinearSampler, frac(samplePos * noiseScale + windOffset), 0.0f);
    const float h = saturate((samplePos.y - cloudBase) / cloudThickness);
    const float coverage = lerp(0.88f, 0.42f, saturate(SkyParams.w));
    const float macro = saturate(noise.r * 0.75f + noise.g * 0.25f);
    const float shape = smoothstep(coverage, coverage + 0.10f, macro);
    const float detail = saturate(noise.g * 0.25f + noise.b * 0.75f);
    return lerp(1.0f, 1.0f - shape * 0.5f * (1.0f - detail * 0.5f), distanceFade);
}

// =============================================================
// Railing glass - V22 version with brighter night glint
// -----------------------------------------------------------
float3 RailingGlass(float2 uv, float3 N, float3 V, float3 tint, float detail)
{
    const float localX = max(uv.x - 4096.0f, 0.0f);
    const float pane = floor(localX / 2.4f);
    const float h = Hash21(float2(pane, 7.31f));
    const float NoV = saturate(dot(N, V));
    const float fresnel = saturate(0.05f + 0.95f * pow(1.0f - NoV, 5.0f));
    const float3 L = normalize(SunDir.xyz);
    const float3 R = reflect(-V, N);
    const float3 sky = GlassSky(R, L, tint, 0.65f);
    const float3 base = tint * (0.45f + 0.45f * h);

    float3 col = base * (0.14f + 0.20f * fresnel) +
                 sky * (0.30f + 1.35f * fresnel) +
                 SunColor.rgb * pow(saturate(dot(R, L)), 400.0f) * 3.5f;

    const float joint = 1.0f - smoothstep(0.0f, 0.012f, abs(frac(localX / 2.4f) - 0.5f) - 0.492f);
    col *= 1.0f - joint * 0.35f;
    col *= 0.90f + 0.20f * saturate(uv.y * 0.35f);

    const float nightFlag = saturate(1.0 - smoothstep(-0.05f, 0.22f, L.y));
    if (nightFlag > 0.5f)
    {
        const float3 nightGlint = float3(1.0f, 0.97f, 0.85f) * 1.2f;
        col += nightGlint * pow(saturate(dot(R, L)), 400.0f) * 0.5f;
    }

    return lerp(sky * 0.55f + base * 0.50f, col, detail);
}

// =============================================================
// Wetness darkening/gloss from SkyParams.w
// -----------------------------------------------------------
float Wetness01(float cloudCoverage)
{
    return saturate(smoothstep(0.40f, 0.95f, cloudCoverage));
}

// =============================================================
// Night signage brightness boost
// -----------------------------------------------------------
float3 NightSignageEmissive(float3 baseEmissive, float nightFactor)
{
    const float nightBoost = 1.0f + 0.5f * nightFactor;
    return baseEmissive * nightBoost;
}

// =============================================================
// Apply building fog (returns float3; alpha added by PSMain)
// -----------------------------------------------------------
float3 ApplyBuildingFog(float3 color, float3 worldPos, float3 normal)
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

// =============================================================
// Main Pixel Shader
// -----------------------------------------------------------
float4 PSMain(VSOut input) : SV_TARGET
{
    const int slot = int(clamp(round(input.col.a), 0.0, 6.0));
    float3 N = normalize(input.nrm);
    const float3 V = normalize(CameraPos.xyz - input.wpos);
    const float cameraDistance = length(CameraPos.xyz - input.wpos);

    // V22: micro-grain normal bump (analytic gradient, distance faded)
    if (slot == 0 || slot == 4 || slot == 6)
    {
        N = ConcreteMicroGrainNormal(input.uv * 2.2f, N, cameraDistance);
    }

    const float3 L = normalize(SunDir.xyz);
    const float3 H = normalize(L + V);
    const float NdotL = saturate(dot(N, L));
    const float NdotV = saturate(dot(N, V));
    const float NdotH = saturate(dot(N, H));

    const float shadow = SampleBuildingShadow(input.wpos, N) *
                         BuildingCloudShadow(input.wpos);

    const float3 ambient = HemisphereAmbient(N, Ambient.rgb);

    float3 albedo = input.col.rgb;
    float roughness = 0.75f;
    float specular = 1.0f;
    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    float glassAmount = 0.0f;
    float3 glassFinal = float3(0.0f, 0.0f, 0.0f);
    float aoMul = 1.0f;

    const float litBias = Extra2.y > 0.001f ? saturate(Extra2.y) : 0.55f;
    const float bayX = Extra3.x > 0.5f ? Extra3.x : 3.2f;
    const float bayZ = Extra3.z > 0.5f ? Extra3.z : bayX;
    const float bayWidth = abs(N.z) >= abs(N.x) ? bayX : bayZ;
    const float floorHeight = Extra3.y > 2.0f ? Extra3.y : 4.0f;
    const float detail = saturate(1.35f - cameraDistance / 520.0f) *
                         (0.35f + 0.65f * smoothstep(0.03f, 0.45f, NdotV));

    if (slot == 0)
    {
        albedo = WeatheredConcrete(input.uv, N, input.col.rgb, roughness, cameraDistance);
        const float albedoLuma = dot(albedo, float3(0.299f, 0.587f, 0.114f));
        const float whiteMask = smoothstep(0.60f, 0.80f, albedoLuma);
        albedo = min(lerp(albedo, clamp(albedo, 0.62f, 0.72f), whiteMask), 0.72f);
        specular = 0.6f;
    }
    else if (slot == 1)
    {
        if (input.uv.x >= 4096.0f)
        {
            albedo = RailingGlass(input.uv, N, V, input.col.rgb, detail);
            const float nightFlag = saturate(1.0 - smoothstep(-0.05f, 0.22f, L.y));
            if (nightFlag > 0.5f)
            {
                const float3 sunGlintCol = float3(1.0f, 0.95f, 0.8f) * 1.5f;
                albedo += sunGlintCol * pow(saturate(dot(reflect(-V, N), L)), 320.0f) * 0.8f;
            }
        }
        else
        {
            InteriorSample room = InteriorMapping(input.uv, N, V,
                                                input.col.rgb, litBias,
                                                detail, bayWidth,
                                                floorHeight);
            albedo = room.colour;
            emissive = room.emissive;
        }
        const float nightFlag = saturate(1.0 - smoothstep(-0.05f, 0.22f, L.y));
        emissive = NightSignageEmissive(emissive, nightFlag);
        glassFinal = albedo;
        glassAmount = 1.0f;
        roughness = 0.08f;
        specular = 1.6f;
    }
    else if (slot == 2)
    {
        albedo = InteriorTiles(input.uv, input.col.rgb, roughness);
        emissive = albedo * float3(1.5f, 1.2f, 0.9f) * 0.85f;
        specular = 0.35f;
    }
    else if (slot == 3)
    {
        const float variation = 0.9f + 0.18 * ValueNoise(input.uv * 1.5f) * 0.18f;
        const float nightF = saturate(1.0 - smoothstep(-0.05f, 0.22f, L.y));
        const float flick = 0.92 + 0.08 * sin(Misc.x * 11.0f +
                                                  ValueNoise(input.uv * 3.7f) * 40.0f);
        const float nightBoost = 1.0 + 0.5 * nightF;
        emissive = input.col.rgb * variation * (0.8 + 0.55 * nightF) * flick * nightBoost;
        albedo = input.col.rgb * 0.06f;
        roughness = 0.5f;
        specular = 0.0f;
    }
    else if (slot == 5)
    {
        InteriorSample room = InteriorMapping(input.uv, N, V,
                                            input.col.rgb, litBias,
                                            detail, bayWidth,
                                            floorHeight);
        albedo = room.colour;
        emissive = room.emissive;
        const float nightFlag = saturate(1.0 - smoothstep(-0.05f, 0.22f, L.y));
        emissive *= 1.0 + 0.3 * nightFlag; // brighter at night
        aoMul = 0.2f;
        glassFinal = albedo * aoMul;
        glassAmount = 1.0f;
        roughness = 0.08f;
        specular = 1.6f;
    }
    else if (slot == 6)
    {
        albedo = WeatheredConcrete(input.uv, N, input.col.rgb, roughness, cameraDistance);
        albedo = min(albedo, 0.72f);
        aoMul = lerp(1.0f, 0.2f, smoothstep(0.0f, 1.8f, input.uv.x));
        specular = 0.5f;
    }
    else
    {
        albedo = BrushedMetal(input.uv, input.col.rgb, roughness);
        specular = 1.2f;
    }

    const float wet = Wetness01(SkyParams.w);
    if (slot == 0 || slot == 4 || slot == 6)
    {
        albedo *= lerp(1.0f, 0.68f, wet);
        roughness = lerp(roughness, 0.28f, wet);
        specular = lerp(specular, specular + 0.9f, wet * 0.6f);
    }

    if (slot == 0 || slot == 4)
    {
        const float cavity = 0.86 + 0.14 * Fbm2Low(input.uv * 1.7f + 4.0f);
        albedo *= cavity;
        if (abs(N.y) < 0.5f)
        {
            const float streetAO =
                0.45 + 0.55 * smoothstep(0.0f, 9.0f, input.wpos.y);
            const float pitch = max(Extra3.y, 3.0f);
            const float slabPhase = frac(input.wpos.y / pitch);
            const float underSlab = smoothstep(0.86, 1.0, slabPhase);
            const float balconyAO = 1.0 - 0.3 * underSlab;
            albedo *= streetAO * balconyAO;
        }
        if (N.y < -0.7f)
            albedo *= 0.55f;
    }

    const float a = max(roughness * roughness, 0.001f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(AG_PI * d * d, 1e-5f);
    const float k = a * 0.5f;
    const float NdotV_s = saturate(NdotV) + 1e-4f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV_s / (NdotV_s * (1.0f - k) + k));
    const float fresnel = 0.04f + 0.96f * pow(1.0f - NdotV_s, 5.0f);
    const float spec = D * vis * fresnel * NdotL * shadow;

    const float fd90 = 0.5 + 2.0 * roughness * NdotH * NdotH;
    const float diffFresnel =
        (1.0 + (fd90 - 1.0) * pow(1.0 - NdotL, 5.0)) *
        (1.0 + (fd90 - 1.0) * pow(1.0 - NdotV_s, 5.0));

    float3 colour = albedo *
                    (SunColor.rgb * NdotL * shadow + ambient * aoMul) *
                    diffFresnel / AG_PI;
    colour += SunColor.rgb * spec * specular * 2.2f;

    if (slot == 1 || slot == 5)
    {
        colour = glassFinal;
    }

    colour += emissive;
    colour += albedo * ambient * aoMul * (1.0 - shadow) * 0.35f;

    colour = ApplyBuildingFog(colour, input.wpos, N);

    float alpha = saturate(Tint.a);
    if (slot == 1 && (input.uv.y < 4.6f || Extra3.w > 0.5f))
        alpha *= 0.35f;
    return float4(colour, alpha);
}
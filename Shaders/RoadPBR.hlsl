#pragma pack_matrix(row_major)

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
    float4 Extra;
    float4 Extra2;
    float4 Extra3;
};

Texture2D Albedo : register(t0);
Texture2D ShadowMap : register(t1);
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
    float2 uv : TEXCOORD2;
    float4 color : TEXCOORD3;
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    const float4 worldPosition = mul(float4(input.pos, 1.0f), World);
    output.position = mul(worldPosition, ViewProj);
    output.worldPosition = worldPosition.xyz;
    output.normal = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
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
    float2 cell = floor(p);
    float2 local = frac(p);
    local = local * local * (3.0f - 2.0f * local);
    const float a = Hash21(cell);
    const float b = Hash21(cell + float2(1.0f, 0.0f));
    const float c = Hash21(cell + float2(0.0f, 1.0f));
    const float d = Hash21(cell + 1.0f);
    return lerp(lerp(a, b, local.x), lerp(c, d, local.x), local.y);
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

// Analytic-gradient value noise (same polynomial trick as AG3DCommon, kept
// local because this file defines its own Hash21/ValueNoise): returns
// (value, d/dx, d/dy) in one hash set instead of three evaluations.
float3 ValueNoiseD(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0f - 2.0f * f);
    float2 du = 6.0f * f * (1.0f - f);
    float a = Hash21(i);
    float b = Hash21(i + float2(1.0f, 0.0f));
    float c = Hash21(i + float2(0.0f, 1.0f));
    float d = Hash21(i + 1.0f);
    float k1 = b - a;
    float k2 = c - a;
    float k3 = a - b - c + d;
    float value = a + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
    float2 grad = float2(du.x * (k1 + k3 * u.y), du.y * (k2 + k3 * u.x));
    return float3(value, grad.x, grad.y);
}

float SampleRoadShadow(float3 worldPosition, float3 normal)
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

float4 PSMain(VSOut input) : SV_TARGET
{
    const float material = floor(input.color.a + 0.5f);
    const float2 worldXZ = input.worldPosition.xz;
    const float macro = Fbm(worldXZ * 0.18f);
    const float aggregate = Hash21(floor(worldXZ * 28.0f));
    const float fineAggregate = ValueNoise(worldXZ * 95.0f);
    const float microAggregate = Hash21(floor(worldXZ * 210.0f));
    const float crackNoise =
        abs(ValueNoise(worldXZ * 0.72f + float2(13.7f, -8.2f)) - 0.5f);

    // v22: rain wetness + hoisted puddle mask. The storm cloud coverage in
    // SkyParams.w is the shader-visible weather proxy (WeatherSystem.wetness
    // is not wired into FrameCB). Dry asphalt keeps faint damp patches; rain
    // spreads real mirror puddles over the low spots.
    const bool asphalt = material < 0.5f || material == 8.0f;
    const float wet = saturate(smoothstep(0.40f, 0.95f, SkyParams.w));
    float puddleMask = 0.0f;
    if (asphalt)
    {
        const float puddleMacro = Fbm(worldXZ * 0.19f + 83.0f);
        const float puddleMicro = Fbm(worldXZ * 1.7f + 29.0f);
        puddleMask = smoothstep(0.63f, 0.76f, puddleMacro) *
                     smoothstep(0.34f, 0.68f, puddleMicro) *
                     lerp(0.30f, 1.0f, wet);
    }

    float3 albedo = float3(0.105f, 0.108f, 0.105f);
    float roughness = 0.85f;
    if (material == 1.0f)
    {
        albedo = float3(0.82f, 0.57f, 0.08f);
        roughness = 0.72f;
    }
    else if (material == 2.0f || material == 3.0f)
    {
        albedo = material == 3.0f
            ? float3(0.82f, 0.83f, 0.77f)
            : float3(0.77f, 0.78f, 0.74f);
        roughness = 0.78f;
    }
    else if (material == 4.0f)
    {
        albedo = float3(0.34f, 0.33f, 0.30f);
        roughness = 0.91f;
    }
    else if (material == 5.0f)
    {
        albedo = float3(0.20f, 0.21f, 0.20f);
        roughness = 0.76f;
    }
    else if (material == 6.0f)
    {
        albedo = float3(0.13f, 0.14f, 0.14f);
        roughness = 0.42f;
    }
    else if (material == 7.0f)
    {
        albedo = float3(0.075f, 0.08f, 0.08f);
        roughness = 0.58f;
    }
    else if (material == 8.0f)
    {
        albedo = float3(0.095f, 0.098f, 0.095f);
        roughness = 0.88f;
    }

    if (material < 0.5f || material == 8.0f)
    {
        const float asphaltVariation =
            (macro - 0.5f) * 0.10f + (aggregate - 0.5f) * 0.075f +
            (fineAggregate - 0.5f) * 0.025f +
            (microAggregate - 0.5f) * 0.045f;
        albedo *= 1.0f + asphaltVariation;
        const float crackLine =
            1.0f - smoothstep(0.004f, 0.022f, crackNoise);
        const float crackMask =
            crackLine * (0.25f + ValueNoise(worldXZ * 0.19f + 41.0f) * 0.75f);
        const float repair = crackMask *
            (0.35f + Hash21(floor(worldXZ * 0.31f + 7.0f)) * 0.65f);
        albedo = lerp(albedo, albedo * float3(0.47f, 0.49f, 0.48f),
                      repair * 0.48f);
        const float roadWidth = max(input.color.g, 0.0f);
        if (roadWidth > 0.1f)
        {
            const float lateral = input.color.r;
            const float laneCenter = roadWidth * 0.25f;
            const float wheelOffset = roadWidth * 0.105f;
            const float track0 = exp2(-pow((lateral - laneCenter + wheelOffset) *
                                                13.0f, 2.0f));
            const float track1 = exp2(-pow((lateral - laneCenter - wheelOffset) *
                                                13.0f, 2.0f));
            const float track2 = exp2(-pow((lateral + laneCenter + wheelOffset) *
                                                13.0f, 2.0f));
            const float track3 = exp2(-pow((lateral + laneCenter - wheelOffset) *
                                                13.0f, 2.0f));
            const float tireWear = saturate(
                max(max(track0, track1), max(track2, track3)));
            albedo *= 1.0f - tireWear * 0.19f;
            roughness = lerp(roughness, 0.72f, tireWear * 0.45f);
        }
        // v22: wet asphalt darkens and turns glossy with rain; puddle patches
        // deepen to near-black mirrors (roughness -> ~0.04). The puddle mask
        // itself is hoisted above and already scaled by the rain wetness.
        albedo *= lerp(1.0f, 0.55f, wet);
        roughness = lerp(roughness, 0.30f, wet);
        albedo *= lerp(1.0f, lerp(0.72f, 0.45f, wet), puddleMask);
        roughness = lerp(roughness, 0.04f, puddleMask);
    }
    else if (material == 4.0f)
    {
        const float stone = (aggregate - 0.5f) * 0.12f +
                            (fineAggregate - 0.5f) * 0.04f;
        albedo *= 1.0f + stone;
    }
    else if (material == 6.0f || material == 7.0f)
    {
        const float metalWear = (fineAggregate - 0.5f) * 0.15f;
        albedo *= 1.0f + metalWear;
    }

    float3 normal = normalize(input.normal);
    if (asphalt)
    {
        // v22: asphalt micro-bump from the analytic gradient of the fine
        // aggregate field, faded with distance so the horizon does not
        // shimmer. Puddles are flat mirrors: their normal is pulled to the
        // geometric up by the puddle mask.
        const float camDist = length(CameraPos.xyz - input.worldPosition);
        const float bumpFade = 1.0f - smoothstep(8.0f, 60.0f, camDist);
        if (bumpFade > 0.001f)
        {
            const float3 n = ValueNoiseD(worldXZ * 6.5f);
            normal = normalize(normal + float3(-n.y, 0.0f, -n.z) *
                               0.35f * bumpFade);
        }
        normal = normalize(lerp(normal, float3(0.0f, 1.0f, 0.0f),
                                puddleMask * 0.9f));
    }
    const float3 lightDirection = normalize(SunDir.xyz);
    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float nDotL = saturate(dot(normal, lightDirection));
    const float nDotV = saturate(dot(normal, viewDirection)) + 1e-4f;
    const float nDotH = saturate(dot(normal, halfVector));
    const bool isMetal = (material == 6.0f || material == 7.0f);
    const float f0 = lerp(0.04f, 0.72f, isMetal);
    // GGX + Smith visibility
    const float a = max(roughness * roughness, 0.001f);
    const float a2 = a * a;
    const float d = nDotH * nDotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1e-5f);
    const float k = a * 0.5f;
    const float vis = (nDotL / (nDotL * (1.0f - k) + k)) *
                      (nDotV / (nDotV * (1.0f - k) + k));
    const float fresnel = f0 + (1.0f - f0) * pow(1.0f - nDotV, 5.0f);
    const float specular = D * vis * fresnel * nDotL;
    const float shadow = SampleRoadShadow(input.worldPosition, normal);
    // Energy-conserving diffuse
    const float fd90 = 0.5f + 2.0f * roughness * nDotH * nDotH;
    const float diffFresnel = 1.0f + (fd90 - 1.0f) * pow(1.0f - nDotL, 5.0f);
    const float3 diffuseAlbedo = isMetal ? float3(0.0f, 0.0f, 0.0f) : albedo;
    // Hemisphere ambient: sky blue from +Y, warm ground bounce from -Y
    // (RoadPBR is self-contained, so the term is inlined here).
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.58f, 0.72f, 1.00f) * 2.4f;
    const float3 groundAmb = Ambient.rgb * float3(0.46f, 0.38f, 0.27f) * 2.4f;
    const float3 ambient = lerp(groundAmb, skyAmb, up);
    float3 color = diffuseAlbedo * (ambient + SunColor.rgb * nDotL * shadow * 0.9f) * diffFresnel / 3.14159265f;
    color += (isMetal ? albedo : albedo * 0.04f) * SunColor.rgb * specular * shadow * 4.0f;

    // v22: paint markings (materials 1-3) get a subtle self-glow at dusk/night
    // so lane lines and crosswalks read at distance without any texture.
    const float markingNight = saturate(1.0f - smoothstep(-0.05f, 0.22f, lightDirection.y));
    if (material >= 1.0f && material <= 3.0f)
        color += albedo * (0.22f * markingNight);

    // Wet micro-puddles have a tight analytic sky/sun reflection. The sky
    // lobe is intentionally low-energy and gated by the puddle mask: roads
    // read as dark tropical asphalt, not mirrors, while catching building
    // silhouettes and warm sun glints without an extra environment texture.
    // v22: the whole response scales with rain wetness (dry damp patches only
    // sheen), the sun glint is a tight GGX-like lobe plus a broad sheen, and
    // the term is shadowed so puddles in shade do not glint.
    if (asphalt)
    {
        const float3 reflected = reflect(-viewDirection, normal);
        const float horizon = saturate(reflected.y * 0.5f + 0.5f);
        const float3 skyTint = lerp(float3(0.07f, 0.085f, 0.10f),
                                    float3(0.18f, 0.30f, 0.46f), horizon);
        const float ndh = saturate(dot(reflected, lightDirection));
        const float sunGlint = pow(ndh, 240.0f) * 0.9f + pow(ndh, 24.0f) * 0.05f;
        const float fres = 0.04f + 0.96f * pow(1.0f - nDotV, 5.0f);
        color += puddleMask * (skyTint * (0.10f + 0.12f * horizon) +
                               SunColor.rgb * sunGlint) *
                 (0.10f + 0.90f * fres) * (0.30f + 0.70f * wet) * shadow;
    }

    const float distanceToCamera = length(CameraPos.xyz - input.worldPosition);
    const float fog = saturate(1.0f - exp(-distanceToCamera * FogParams.y));
    color = lerp(color, FogColor.rgb, fog * FogParams.w * 0.35f);
    // The scene target is linear HDR; the tonemap happens once, in the
    // post-processing composite.
    return float4(color, 1.0f);
}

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

Texture2D FoliageAtlas : register(t0);
Texture2D ShadowMap : register(t1);
Texture2D BarkAlbedo : register(t2);
Texture2D BarkNormal : register(t3);
Texture2D BarkRoughness : register(t4);
Texture2D BarkHeight : register(t5);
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
    float4 sv : SV_POSITION;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : TEXCOORD3;
    float4 shadowPosition : TEXCOORD4;
    float leaf : TEXCOORD5;
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    float4 worldPosition = mul(float4(input.pos, 1.0f), World);
    const float leaf = step(0.5f, input.col.a);
    // v22r: wind sway on the canopy. Leaf vertices bend with the wind
    // direction and a per-position phase; the amplitude grows toward the
    // crown tips (input.uv.y) so the tree visibly rustles. Bark stays rigid.
    if (leaf > 0.5f)
    {
        float2 windDir = normalize(SkyParams.zw);
        if (length(SkyParams.zw) < 1e-4f)
            windDir = float2(1.0f, 0.0f);
        float phase = Misc.x * 1.6f +
                      dot(worldPosition.xz, windDir) * 0.35f;
        float sway = sin(phase) + sin(phase * 2.3f + 1.7f) * 0.35f;
        float tip = saturate(input.uv.y);
        float amp = sway * 0.22f * tip * tip;
        worldPosition.xz += windDir * amp;
        worldPosition.y += sin(phase * 1.3f) * 0.06f * tip;
    }
    output.worldPosition = worldPosition.xyz;
    output.normal = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
    output.uv = input.uv;
    output.color = input.col;
    output.leaf = leaf;
    output.shadowPosition = mul(
        float4(worldPosition.xyz + output.normal * 0.035f, 1.0f),
        LightViewProj);
    output.sv = mul(worldPosition, ViewProj);
    return output;
}

float SampleTreeShadow(float4 shadowPosition)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;
    const float3 projected = shadowPosition.xyz /
        max(shadowPosition.w, 1e-4f);
    const float2 uv = float2(
        projected.x * 0.5f + 0.5f,
        0.5f - projected.y * 0.5f);
    if (projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;
    const float2 texel = ShadowParams.xx * 1.5f;
    const float compare = projected.z - ShadowParams.y - 0.0008f;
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
    float3 hash = frac(float3(projected.xy, projected.z) *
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

float3 DecodeBarkNormal(float3 encodedNormal)
{
    const float3 normal = encodedNormal * 2.0f - 1.0f;
    return normalize(float3(normal.x, -normal.y, normal.z));
}

float3 BarkToLinear(float3 color)
{
    return pow(max(color, 0.0f), 2.2f);
}

float4 PSMain(VSOut input) : SV_TARGET
{
    clip(350.0f - length(CameraPos.xyz - input.worldPosition));
    const float4 leafTexel = FoliageAtlas.Sample(LinearSampler, input.uv);
    if (input.leaf > 0.5f)
        clip(leafTexel.a - 0.35f);

    const float3 geometricNormal = normalize(input.normal);
    float3 N = geometricNormal;
    // v22r: leaf micro-normal from one analytic-gradient noise evaluation, so
    // the sun sheen breaks up across individual leaves instead of reading as
    // a smooth blob. Bark keeps its own texture-driven normal below.
    if (input.leaf > 0.5f)
        N = normalize(N + ProceduralBumpD(input.uv * 14.0f, 1.0f, 0.45f));
    const float3 L = normalize(SunDir.xyz);
    const float3 V = normalize(CameraPos.xyz - input.worldPosition);
    const float shadow = SampleTreeShadow(input.shadowPosition);
    const float sunLight = saturate(dot(N, L));
    // v22r: volumetric crown — depth-based AO from the canopy centre outward
    // plus a per-leaf hash so the inner crown is darker and dappled, reading
    // as a solid 3D mass of leaves rather than flat cards. The hash uses the
    // world position so it is stable per leaf cluster.
    float leafHash = Hash21(floor(input.worldPosition.xz * 0.7f) +
                            floor(input.worldPosition.y * 2.3f));
    const float crownDepth = saturate(input.uv.y);  // 0 at crown base, 1 at tip
    const float innerCrownAO = input.leaf > 0.5f
        ? lerp(0.38f, 0.92f, saturate(N.y * 0.5f + 0.5f)) *
          (0.75f + 0.45f * leafHash)
        : 1.0f;

    float3 albedo;
    float roughness;
    if (input.leaf > 0.5f)
    {
        // v22r: richer tropical leaf albedo — deeper green base, warm sunlit
        // tips, and per-leaf hue variation so the canopy does not read as a
        // single flat colour.
        float hueVar = leafHash * 0.22f - 0.11f;
        albedo = leafTexel.rgb *
                 (0.34f + input.color.rgb * 0.58f) *
                 float3(0.78f + hueVar, 0.92f, 0.55f - hueVar) *
                 innerCrownAO;
        // Sunlit tips go brighter and warmer.
        albedo *= lerp(1.0f, float3(1.25f, 1.15f, 0.85f),
                       smoothstep(0.55f, 1.0f, crownDepth));
        roughness = 0.82f;
    }
    else
    {
        const float barkTiling = clamp(Extra.x, 0.1f, 8.0f);
        float3 weights = geometricNormal * geometricNormal;
        weights /= max(weights.x + weights.y + weights.z, 1.0e-4f);

        float2 uvX = input.worldPosition.zy * barkTiling;
        float2 uvY = input.worldPosition.xz * barkTiling;
        float2 uvZ = input.worldPosition.xy * barkTiling;
        const float height =
            BarkHeight.Sample(LinearSampler, uvX).r * weights.x +
            BarkHeight.Sample(LinearSampler, uvY).r * weights.y +
            BarkHeight.Sample(LinearSampler, uvZ).r * weights.z;
        const float parallax = (height - 0.5f) *
            max(Extra.z, 0.0f) * barkTiling;
        uvX += V.zy * parallax;
        uvY += V.xz * parallax;
        uvZ += V.xy * parallax;

        const float3 barkColor = BarkToLinear(
            BarkAlbedo.Sample(LinearSampler, uvX).rgb * weights.x +
            BarkAlbedo.Sample(LinearSampler, uvY).rgb * weights.y +
            BarkAlbedo.Sample(LinearSampler, uvZ).rgb * weights.z);
        const float3 normalX = DecodeBarkNormal(
            BarkNormal.Sample(LinearSampler, uvX).rgb);
        const float3 normalY = DecodeBarkNormal(
            BarkNormal.Sample(LinearSampler, uvY).rgb);
        const float3 normalZ = DecodeBarkNormal(
            BarkNormal.Sample(LinearSampler, uvZ).rgb);
        const float3 sideNormal = normalize(float3(
            (geometricNormal.x < 0.0f ? -1.0f : 1.0f) * normalX.z,
            normalX.y,
            -(geometricNormal.x < 0.0f ? -1.0f : 1.0f) * normalX.x));
        const float3 topNormal = normalize(float3(
            normalY.x,
            (geometricNormal.y < 0.0f ? -1.0f : 1.0f) * normalY.z,
            -(geometricNormal.y < 0.0f ? -1.0f : 1.0f) * normalY.y));
        const float3 frontNormal = normalize(float3(
            (geometricNormal.z < 0.0f ? -1.0f : 1.0f) * normalZ.x,
            normalZ.y,
            (geometricNormal.z < 0.0f ? -1.0f : 1.0f) * normalZ.z));
        const float3 mappedNormal = normalize(
            sideNormal * weights.x + topNormal * weights.y +
            frontNormal * weights.z);
        N = normalize(lerp(geometricNormal, mappedNormal,
                           saturate(Extra.y)));

        const float roughnessMap =
            BarkRoughness.Sample(LinearSampler, uvX).r * weights.x +
            BarkRoughness.Sample(LinearSampler, uvY).r * weights.y +
            BarkRoughness.Sample(LinearSampler, uvZ).r * weights.z;
        const float3 barkTint = clamp(
            input.color.rgb / float3(0.24f, 0.15f, 0.085f), 0.75f, 1.35f);
        const float barkNoise = Fbm2(
            input.worldPosition.zy * float2(3.0f, 13.0f));
        albedo = barkColor * lerp(float3(1.0f, 1.0f, 1.0f), barkTint, 0.18f) *
                 (0.92f + barkNoise * 0.08f);
        roughness = clamp(0.96f + saturate(roughnessMap) * 0.04f,
                          0.96f, 1.0f);
    }

    // v22: rain wetness (storm cloud coverage is the shader-visible weather
    // proxy) - wet leaves and bark darken and turn glossier.
    {
        const float wet = WeatherWetness01(SkyParams.w);
        const float leafWet = wet * (input.leaf > 0.5f ? 1.0f : 0.6f);
        albedo *= lerp(1.0f, 0.66f, leafWet);
        roughness = lerp(roughness, input.leaf > 0.5f ? 0.55f : 0.72f, wet);
    }

    // Hemisphere ambient with sky/ground split
    const float3 sky = HemisphereAmbient(N, Ambient.rgb);
    // Wrapped diffuse for soft leaf shading
    const float wrappedL = saturate((dot(N, L) + 0.4f) / 1.4f);
    const float3 direct = SunColor.rgb * wrappedL * shadow;
    float3 color = albedo * (sky * innerCrownAO * 0.85f +
                             direct * (input.leaf > 0.5f ? 0.75f : 0.95f));
    // GGX specular for leaves (subtle sheen)
    const float3 halfVector = normalize(L + V);
    const float NdotH = saturate(dot(N, halfVector));
    const float a = max(roughness * roughness, 1e-4f); const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * d * d, 1e-5f);
    const float specular = D * saturate(dot(N, L)) * shadow * (input.leaf > 0.5f ? 0.04f : 0.015f);
    color += SunColor.rgb * specular;
    // v22r: strong leaf SSS - light through leaves (warm green-gold).
    // A wrapped diffuse term plus two backlight power lobes, so leaves glow
    // when the sun is behind the canopy (the GTA-style rim). The tight lobe
    // gives the hot rim, the broad lobe fills the leaf body. Modulated by
    // the crown AO so the deep canopy stays darker and the rim pops.
    const float backlight = input.leaf * saturate(dot(-V, L));
    const float translucency = pow(backlight, 2.0f) * 0.65f +
                               pow(backlight, 6.0f) * 0.55f +
                               pow(backlight, 16.0f) * 0.35f;
    const float wrap = saturate((dot(N, L) + 0.55f) / 1.55f);
    color += albedo * SunColor.rgb *
             float3(1.0f, 0.85f, 0.42f) *
             (translucency * 0.55f + wrap * backlight * 0.18f) *
             shadow * (input.leaf > 0.5f ? (0.5f + 0.5f * innerCrownAO) : 1.0f);

    const float distanceToCamera =
        length(CameraPos.xyz - input.worldPosition);
    const float fog = 1.0f - exp(-distanceToCamera * 0.0012f);
    color = lerp(color, FogColor.rgb, saturate(fog * FogParams.w));
    // The scene target is linear HDR; the tonemap happens once, in the
    // post-processing composite.
    return float4(color, 1.0f);
}

struct ShadowOut
{
    float4 sv : SV_POSITION;
    float2 uv : TEXCOORD0;
    float leaf : TEXCOORD1;
    float3 worldPosition : TEXCOORD2;
};

ShadowOut VSShadow(VSIn input)
{
    ShadowOut output;
    float4 worldPosition = mul(float4(input.pos, 1.0f), World);
    const float leaf = step(0.5f, input.col.a);
    // v22r: mirror the VSMain wind sway so the canopy shadow moves with it.
    if (leaf > 0.5f)
    {
        float2 windDir = normalize(SkyParams.zw);
        if (length(SkyParams.zw) < 1e-4f)
            windDir = float2(1.0f, 0.0f);
        float phase = Misc.x * 1.6f +
                      dot(worldPosition.xz, windDir) * 0.35f;
        float sway = sin(phase) + sin(phase * 2.3f + 1.7f) * 0.35f;
        float tip = saturate(input.uv.y);
        worldPosition.xz += windDir * sway * 0.22f * tip * tip;
    }
    const float3 normal = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
    output.sv = mul(worldPosition + float4(normal * 0.035f, 0.0f),
                    LightViewProj);
    output.uv = input.uv;
    output.leaf = leaf;
    output.worldPosition = worldPosition.xyz;
    return output;
}

void PSShadow(ShadowOut input)
{
    if (input.leaf > 0.5f)
    {
        clip(45.0f - length(CameraPos.xyz - input.worldPosition));
        clip(FoliageAtlas.Sample(LinearSampler, input.uv).a - 0.35f);
    }
}

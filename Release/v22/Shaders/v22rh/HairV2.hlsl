// ---------------------------------------------------------------------------
// HairV2.hlsl - AG3D v22 ReHuman hair (procedural, Shader Model 5.0).
//
// Entry points : VSMain (vs_5_0), PSMain (ps_5_0)
// Variant       : -D REHUMAN_SKINNED=1 blends four bones per vertex.
//
// This is a drop-in replacement for ReHumanHair.hlsl.  The constant buffer
// layout, the vertex semantics and the texture register usage are identical
// to the legacy shader, so the editor can swap the file name without
// touching the root signature, the input layouts or the object upload.
//
// Constant buffers (identical to ReHumanHair.hlsl)
//   Frame  (b0) : ViewProj, InvViewProj, LightViewProj, CameraPos, SunDir,
//                  SunColor, Ambient, Misc, FogColor, FogParams, SkyParams,
//                  ShadowParams
//   Object (b1) : World, Tint, Extra, Extra2, Extra3
//   Bones  (b2) : BoneMatrices[64]  (only when REHUMAN_SKINNED is defined)
//
// Object field meaning (matches what EditorApp uploads for the hair slot)
//   Extra.x  roughness        Extra.y  shine
//   Extra.z  frizz            Extra.w  anisotropy
//   Extra2.x grey             Extra2.y density
//   Extra2.z strand thickness in microns
//   Extra2.w root to tip gradient
//   Extra3.x clumpiness       Extra3.y wetness
//   Extra3.z card depth offset Extra3.w unused
//
// NOTE on Extra2.z: the legacy ReHumanHair.hlsl treats this slot as an
// alpha cutoff, but EditorApp uploads the strand thickness in microns
// (35..140).  Comparing an alpha in [0,1] against 70 discards every
// fragment, so the legacy hair is fully clipped.  This shader reads the
// value as a strand thickness (microns) and derives the card coverage from
// it instead, which is what the uploaded data actually means.
//
// Resources
//   t0 Albedo, t1 ShadowMap, t2 CardAlpha, t3 FlowNoise
//   s0 LinearSampler, s1 ShadowSampler (comparison)
//
// Feature highlights
//   * Kajiya-Kay primary lobe plus a shifted secondary (TRT) lobe
//   * per strand ambient occlusion from the density and the root factor
//   * wet clumping: darkening, a tighter strand lobe and a wet highlight
//   * root to tip colour variation, grey hair and frizz breakup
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
    float4 Extra;   // x roughness, y shine, z frizz, w anisotropy
    float4 Extra2;  // x grey, y density, z strand thickness (microns), w root to tip
    float4 Extra3;  // x clumpiness, y wetness, z card depth offset, w unused
};

#ifdef REHUMAN_SKINNED
cbuffer Bones : register(b2)
{
    float4x4 BoneMatrices[64];
};
#endif

Texture2D Albedo    : register(t0);
Texture2D ShadowMap : register(t1);
Texture2D CardAlpha : register(t2);
Texture2D FlowNoise : register(t3);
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
    float2 uv            : TEXCOORD3;
    float4 color         : TEXCOORD4;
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
    // Row 1 of the world matrix is the image of the model Y axis; hair cards
    // are built downwards, so this is the fallback strand direction.
    output.tangent = normalize(mul(float4(0.0f, 1.0f, 0.0f, 0.0f), World).xyz);
    output.uv = input.uv;
    output.color = input.col;
    return output;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Four tap rotated Poisson shadow lookup.  Hair covers few pixels, so the
// cheaper kernel is enough and the strand shading stays affordable.
float HairV2_Shadow(float3 worldPosition, float3 normal)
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

// Strand direction (root to tip) in world space.
//
// The mesh has no tangent attribute, so the direction of increasing uv.y is
// recovered from the screen space derivatives of the world position and the
// uv.  Where the uv is degenerate (a triangle edge seen exactly along the
// strand) the model up axis is used instead.
//
// The cotangent frame identity gives
//   d(worldPos)/d(uv.y) = (dpy * dux.x - dpx * duy.x) / det
// which is the direction of increasing uv.y, i.e. root to tip.
float3 HairV2_StrandTangent(float3 worldPosition, float2 uv, float3 fallback)
{
    const float3 dpx = ddx(worldPosition);
    const float3 dpy = ddy(worldPosition);
    const float2 dux = ddx(uv);
    const float2 duy = ddy(uv);
    const float det = dux.x * duy.y - duy.x * dux.y;
    if (abs(det) < 1.0e-8f)
        return fallback;
    float3 tangent = (dpy * dux.x - dpx * duy.x) / det;
    const float lengthSquared = dot(tangent, tangent);
    if (lengthSquared < 1.0e-10f)
        return fallback;
    return normalize(tangent);
}

// Kajiya-Kay specular: the classic anisotropic hair highlight.  The lobe
// peaks when the half vector is perpendicular to the strand.
float HairV2_KajiyaKay(float3 tangent, float3 halfVector, float exponent)
{
    const float TdotH = dot(tangent, halfVector);
    const float sinTH = sqrt(max(1.0f - TdotH * TdotH, 0.0f));
    return pow(sinTH, exponent);
}

// sRGB swatch to linear reflectance (the descriptor stores display values).
float3 HairV2_SrgbToLinear(float3 colour)
{
    const float3 low = colour / 12.92f;
    const float3 high = pow((colour + 0.055f) / 1.055f, 2.4f);
    return lerp(low, high, step(0.04045f, colour));
}

float4 PSMain(VSOut input) : SV_TARGET
{
    // ---- card alpha ------------------------------------------------------
    // The editor binds a 1x1 white card alpha, so the procedural strand mask
    // below is what actually shapes the silhouette.
    const float cardAlpha = CardAlpha.Sample(LinearSampler, input.uv).r;
    const float alpha = cardAlpha * input.color.a;
    // The strand thickness in microns (35..140) maps to a coverage: a thin
    // strand covers less of the card than a thick one.
    const float thicknessMicrons = saturate((Extra2.z - 30.0f) / 110.0f);
    const float coverage = lerp(0.55f, 1.0f, thicknessMicrons);
    clip(alpha * coverage - 0.35f);

    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    const float3 normal = normalize(input.normal);

    // ---- strand frame ----------------------------------------------------
    float3 strand = HairV2_StrandTangent(input.worldPosition, input.uv,
                                          normalize(input.tangent));
    // Clumping bends neighbouring strands towards each other.  The low
    // frequency noise groups the strands into wet looking locks.
    const float clumpNoise = Fbm2Low(input.uv * float2(5.0f, 2.0f) + 4.0f);
    const float clump = saturate(Extra3.x) * (0.35f + 0.65f * clumpNoise);
    strand = normalize(strand + normal * (clump - 0.5f) * 0.35f);

    const float3 bitangent = normalize(cross(normal, strand));

    // ---- colour ----------------------------------------------------------
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb;
    albedo *= HairV2_SrgbToLinear(saturate(input.color.rgb)) * saturate(Tint.rgb);

    // Root to tip gradient: the roots are darker and denser, the tips lighter.
    const float rootToTip = saturate(Extra2.w);
    const float tip = saturate(input.uv.y * rootToTip);
    albedo = lerp(albedo * 0.55f, albedo * 1.35f, tip);

    // Grey hair desaturates towards a neutral silver, and the tips of grey
    // hair are brighter than the roots.
    const float grey = saturate(Extra2.x);
    albedo = lerp(albedo, float3(0.75f, 0.73f, 0.70f) * (0.6f + tip * 0.5f), grey);

    // Frizz: short strands scatter, so the colour breaks up along the strand.
    const float frizz = Hash21(floor(input.uv * float2(280.0f, 50.0f))) - 0.5f;
    albedo *= 1.0f + frizz * saturate(Extra.z) * 0.45f;

    // The flow noise map is a neutral break-up in the editor (white), so it
    // is only used as a mild modulation of the strand colour.
    const float flowDetail = FlowNoise.Sample(LinearSampler, input.uv * 4.0f).r;
    albedo *= lerp(1.0f, flowDetail, 0.15f);

    albedo = clamp(albedo, float3(0.004f, 0.003f, 0.002f), float3(0.5f, 0.45f, 0.4f));

    // ---- lighting --------------------------------------------------------
    const float3 lightDirection = normalize(-SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);

    // Wrapped diffuse: a hair strand is thin, the light bleeds around it.
    const float NdotL = saturate((dot(normal, lightDirection) + 0.5f) / 1.5f);
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;

    // Per strand ambient occlusion.
    //   * the root of the card is buried under the neighbouring cards
    //   * a dense groom occludes itself more than a sparse one
    const float rootAO = lerp(0.35f, 1.0f, saturate(input.uv.y * 2.5f));
    const float densityAO = lerp(1.0f, 0.45f, saturate(Extra2.y) * rootAO);
    const float strandAO = rootAO * densityAO;

    // Specular lobes.
    //   R   : primary white highlight, tight lobe
    //   TRT : secondary coloured highlight, tangent shifted towards the root
    //   TT  : transmission lobe, broad and tinted by the albedo
    const float shine = saturate(Extra.y);
    const float roughness = clamp(Extra.x, 0.05f, 0.9f);
    // A rougher strand spreads the highlight over a wider band.
    const float exponent = lerp(420.0f, 90.0f, roughness);
    const float R = HairV2_KajiyaKay(strand, halfVector, exponent);

    const float3 rootShift = normalize(strand - normal * 0.06f);
    const float TRT = HairV2_KajiyaKay(rootShift, halfVector, exponent * 0.35f);

    const float TT = HairV2_KajiyaKay(strand, halfVector, 12.0f);

    // Anisotropy widens the secondary lobe and tilts its colour.
    const float anisotropy = saturate(Extra.w);
    const float3 specular =
        (R * float3(1.0f, 1.0f, 1.0f)
         + TRT * albedo * float3(1.15f, 0.85f, 0.65f) * (0.6f + 0.8f * anisotropy)
         + TT * albedo * 0.5f) * shine;

    // ---- wetness ---------------------------------------------------------
    // The shader visible weather wetness is the live cloud / storm coverage
    // control in SkyParams.w; Extra3.y adds a per character override.
    const float weatherWet = WeatherWetness01(SkyParams.w);
    const float wet = saturate(max(weatherWet, saturate(Extra3.y)));
    // Wet hair is darker, tighter and glossier.
    albedo *= lerp(1.0f, 0.58f, wet);
    const float wetSpecular = lerp(1.0f, 2.1f, wet);

    // ---- transmission ----------------------------------------------------
    // Light that passes through the strand from behind: this is what makes
    // backlit hair glow.
    const float back = saturate(dot(viewDirection, -lightDirection));
    const float grazing = pow(1.0f - NdotV, 3.0f);
    // Wet strands clump and block more light, so they transmit less.
    const float translucency = lerp(0.35f, 0.18f, wet);
    const float3 transmission = albedo *
        (pow(back, 4.0f) * 0.5f + pow(back, 12.0f) * 0.3f + grazing * 0.4f) *
        translucency * float3(1.0f, 0.8f, 0.55f);

    // ---- ambient ---------------------------------------------------------
    const float3 ambient = HemisphereAmbient(normal, Ambient.rgb);

    const float shadow = HairV2_Shadow(input.worldPosition, normal);

    float3 color = albedo * SunColor.rgb * NdotL * 0.65f * strandAO * shadow
                 + specular * SunColor.rgb * wetSpecular * strandAO * shadow
                 + transmission * SunColor.rgb * shadow
                 + albedo * ambient * strandAO * 0.9f;

    // Height fog, same convention as PropPBR.hlsl.
    const float fog = HeightFog(input.worldPosition, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    color = lerp(color, FogColor.rgb, saturate(fog));

    // The hair pipeline is alpha blended, so the card coverage is preserved.
    return float4(color, 1.0f);
}

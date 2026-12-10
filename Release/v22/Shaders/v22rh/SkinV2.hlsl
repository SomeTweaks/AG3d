// ---------------------------------------------------------------------------
// SkinV2.hlsl - AG3D v22 ReHuman skin (procedural, Shader Model 5.0).
//
// Entry points : VSMain (vs_5_0), PSMain (ps_5_0)
//             : VSCrowdMain (vs_5_0), PSCrowdMain (ps_5_0)  <- crowd path
// Variant       : -D REHUMAN_SKINNED=1 blends four bones per vertex.
//
// This is a drop-in replacement for ReHumanSkin.hlsl.  The constant buffer
// layout, the vertex semantics and the texture register usage are identical
// to the legacy shader, so the editor can swap the file name without
// touching the root signature, the input layouts or the object upload.
//
// The crowd path is additional, not a replacement: with no crowd define set,
// VSMain/PSMain are byte-for-byte the hero material they were, and
// VSCrowdMain/PSCrowdMain compile to entry points that simply read the Object
// cbuffer the same way VSMain does.  With the defines set they instead read
// per-instance world matrices and bone palettes from texture atlases, which is
// what lets the renderer draw a whole crowd with one
// `DrawIndexedInstanced` per material bucket instead of one draw per submesh
// per character.  See ReHumanCrowd.hlsli for the numbers that motivate it.
//
// Constant buffers (identical to ReHumanSkin.hlsl)
//   Frame  (b0) : ViewProj, InvViewProj, LightViewProj, CameraPos, SunDir,
//                  SunColor, Ambient, Misc, FogColor, FogParams, SkyParams,
//                  ShadowParams
//   Object (b1) : World, Tint, Extra, Extra2, Extra3
//   Bones  (b2) : BoneMatrices[64]  (only when REHUMAN_SKINNED is defined)
//
// Crowd registers, only read when the crowd entry points are used, so nothing
// the hero path binds is taken away:
//   CrowdInstances (t2), CrowdBones (t3), ShadowSamplerCrowd (s2)
//
// Object field meaning (matches what EditorApp uploads for the skin slot)
//   Extra.x  roughness        Extra.y  subsurface amount
//   Extra.z  oiliness         Extra.w  micro normal strength
//   Extra2.x freckles         Extra2.y moles
//   Extra2.z wrinkles         Extra2.w pore scale
//   Extra3.x scatter radius   Extra3.y tan
//   Extra3.z redness          Extra3.w face region weight
//
// Resources
//   t0 Albedo (the editor binds a 1x1 white texture), t1 ShadowMap
//   s0 LinearSampler, s1 ShadowSampler (comparison)
//
// Feature highlights
//   * wavelength dependent subsurface scattering: every channel gets its own
//     mean free path, so thin parts (ear rims, nostrils, fingers) bleed warm
//   * pore micro-noise: the pore field drives the micro normal, the roughness
//     and the specular occlusion
//   * wetness darkening and gloss from the engine weather proxy
//   * face region tint and blush driven by the vertex colour alpha channel
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

#include "../AG3DCommon.hlsli"

// Crowd atlases. Declared before ReHumanCrowd.hlsli because its shadow helper
// needs the comparison sampler. They are declared unconditionally so
// `-E PSCrowdMain` is always a valid compile; only the crowd entry points
// read them.
Texture2D<float4> CrowdInstances : register(t2);
Texture2D<float4> CrowdBones : register(t3);
SamplerComparisonState ShadowSamplerCrowd : register(s2);

#include "v22rh/ReHumanCrowd.hlsli"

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
    float4 Extra;   // x roughness, y subsurface, z oiliness, w micro normal
    float4 Extra2;  // x freckles, y moles, z wrinkles, w pore scale
    float4 Extra3;  // x scatter radius, y tan, z redness, w face region
};

#ifdef REHUMAN_SKINNED
cbuffer Bones : register(b2)
{
    float4x4 BoneMatrices[64];
};
#endif

Texture2D Albedo : register(t0);
Texture2D ShadowMap : register(t1);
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
    // Written by the crowd vertex shader, which carries the tint in the
    // instance atlas rather than the Object cbuffer. White on the hero path so
    // the hero pixel shader can be shared unchanged.
    float3 tint          : TEXCOORD5;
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
    // Row 0 of the world matrix is the image of the model X axis.
    output.tangent = normalize(mul(float4(1.0f, 0.0f, 0.0f, 0.0f), World).xyz);
    output.uv = input.uv;
    output.color = input.col;
    output.tint = float3(1.0f, 1.0f, 1.0f);
    return output;
}

// ---------------------------------------------------------------------------
// VSCrowdMain - crowd vertex shader. One instance per character.
//
// The vertex layout is unchanged from the skinned hero path, so the same
// vertex/index buffers serve both. With REHUMAN_CROWD_LOD set the blend
// collapses to two influences instead of four (ReHumanCrowd.hlsli); without
// it, the arithmetic is exactly VSMain's, only the bone source is an atlas
// instead of the b2 cbuffer.
// ---------------------------------------------------------------------------
VSOut VSCrowdMain(VSIn input, uint instanceId : SV_InstanceID)
{
    VSOut output;
    float3 position = input.pos;
    float3 normal = input.nrm;
#ifdef REHUMAN_SKINNED
    CrowdSkin(CrowdBones, instanceId, input.blendWeights, input.blendIndices,
              position, normal);
#endif
#ifdef REHUMAN_CROWD_INSTANCED
    const float4x4 instance = CrowdInstanceMatrix(CrowdInstances, instanceId);
#else
    const float4x4 instance = World;
#endif
    const float4 worldPosition = mul(float4(position, 1.0f), instance);
    output.position = mul(worldPosition, ViewProj);
    output.worldPosition = worldPosition.xyz;
    output.normal = normalize(mul(float4(normal, 0.0f), instance).xyz);
    // Row 0 of the world matrix is the image of the model X axis.
    output.tangent = normalize(mul(float4(1.0f, 0.0f, 0.0f, 0.0f), instance).xyz);
    output.uv = input.uv;
    // The per-instance tint rides in the atlas, so the vertex colour is free
    // to keep carrying the face-region mask exactly as the hero path does.
    output.color = input.col;
#ifdef REHUMAN_CROWD_INSTANCED
    output.tint = CrowdInstanceTint(CrowdInstances, instanceId);
#else
    output.tint = Tint.rgb;
#endif
    return output;
}

// ---------------------------------------------------------------------------
// PSCrowdMain - crowd pixel shader, the 30 fps light path.
//
// Everything invisible on a character that is a few dozen pixels tall is
// dropped: the pore field and its micro normal, the crease field, the macro
// noise, the freckles, the moles, the oil lobe. What survives is the albedo
// ramp, the melanin mottling that stops a crowd of clones looking identical,
// the wavelength-dependent subsurface bleed that keeps a distant silhouette
// warm, the rim light and the hemisphere ambient.
//
// The two signatures that break compatibility with the hero path are
// deliberate and documented: 2 shadow taps instead of 8 (CrowdShadow in
// ReHumanCrowd.hlsli) and no micro-normal. Everything else - the SSS
// transmittance, the wrapped diffuse, the fog, the wetness response - is the
// same code as PSMain, so a crowd and a hero lit by the same sun agree.


// ---------------------------------------------------------------------------

// sRGB swatch to linear reflectance.
//
// The character descriptor stores skin, hair and garment colours as display
// values (a light skin swatch is around 0.8), while the renderer works in
// linear light.  Converting here keeps the albedo physically meaningful: a
// linear skin reflectance never exceeds the 0.45 ceiling applied below.
float3 SrgbToLinear(float3 colour)
{
    const float3 low = colour / 12.92f;
    const float3 high = pow((colour + 0.055f) / 1.055f, 2.4f);
    return lerp(low, high, step(0.04045f, colour));
}

// Sparse round spots (freckles, moles).  One hash decides if a cell owns a
// spot, two more jitter its position, so the spots never form a grid.
float SkinV2_Spots(float2 uv, float scale, float coverage)
{
    const float2 p = uv * scale;
    const float2 cell = floor(p);
    const float2 local = frac(p) - 0.5f;
    if (Hash21(cell) > coverage)
        return 0.0f;
    const float2 jitter = (float2(Hash21(cell + 17.13f), Hash21(cell + 43.71f)) - 0.5f) * 0.7f;
    const float d = length(local - jitter);
    const float radius = 0.18f + 0.22f * Hash21(cell + 91.7f);
    return 1.0f - smoothstep(radius * 0.4f, radius, d);
}

// Ridged noise: 1 at the crest, 0 in the valleys.  Used for crease lines.
float SkinV2_Ridge(float2 p)
{
    const float n = ValueNoise(p);
    return 1.0f - abs(n * 2.0f - 1.0f);
}

// Wavelength dependent subsurface scattering.
//
// Skin is not a grey translucent gel: haemoglobin eats the short
// wavelengths, so red light travels several millimetres deeper than blue.
// A thin part of the body (ear rim, nostril, finger web) therefore glows
// warm while the blue component is absorbed almost immediately.
//
// The model is a per channel Beer-Lambert slab.  Each channel gets its own
// mean free path, so the transmittance through a thin edge is strongly red
// tinted while a thick cheek stays close to neutral.
float3 SkinV2_Transmittance(float depth, float scatterRadius)
{
    const float3 meanFreePath = float3(1.0f, 0.45f, 0.25f) * max(scatterRadius, 0.05f);
    return exp(-depth / meanFreePath);
}

// Soft shadow lookup: eight comparison taps on a rotated Poisson disc.
// The same kernel is used by Terrain.hlsl and PropPBR.hlsl, so the skin
// shadow matches the landscape shadow it falls on.
float SkinV2_Shadow(float3 worldPosition, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;

    const float4 shadowPosition =
        mul(float4(worldPosition + normal * 0.03f, 1.0f), LightViewProj);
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

    float3 hash = frac(float3(worldPosition.xz, worldPosition.z) *
                       float3(0.1031f, 0.1030f, 0.0973f));
    hash += dot(hash, hash.yzx + 33.33f);
    const float angle = frac((hash.x + hash.y) * hash.z) * 6.2831853f;
    const float2 rotation = float2(cos(angle), sin(angle));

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

// ---------------------------------------------------------------------------
// PSCrowdMain - crowd pixel shader, the 30 fps light path.
//
// Everything invisible on a character that is a few dozen pixels tall is
// dropped: the pore field and its micro normal, the crease field, the macro
// noise, the freckles, the moles, the oil lobe. What survives is the albedo
// ramp, the melanin mottling that stops a crowd of clones looking identical,
// the wavelength-dependent subsurface bleed that keeps a distant silhouette
// warm, the rim light and the hemisphere ambient.
//
// The two signatures that break compatibility with the hero path are
// deliberate and documented: 2 shadow taps instead of 8 (CrowdShadow in
// ReHumanCrowd.hlsli) and no micro-normal. Everything else - the SSS
// transmittance, the wrapped diffuse, the fog, the wetness response - is the
// same code as PSMain, so a crowd and a hero lit by the same sun agree.
// ---------------------------------------------------------------------------
float4 PSCrowdMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent - normal * dot(input.tangent, normal));
    const float3 bitangent = cross(normal, tangent);

    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb;
    albedo *= SrgbToLinear(saturate(input.color.rgb)) * saturate(input.tint);
    // No human skin reflects more than about 45% of the light.
    albedo = min(albedo, float3(0.45f, 0.45f, 0.45f));

    // Melanin variation: low frequency mottling of the base tone. The one
    // cheap detail that still reads at distance, because it is what stops a
    // crowd of identical clones looking identical.
    const float melanin = Fbm2Low(input.uv * 18.0f + 3.7f);
    albedo *= lerp(0.86f, 1.12f, melanin);
    albedo.b *= lerp(1.0f, 0.90f, melanin);

    // Wetness. WeatherSystem.wetness is not on the frame constant buffer, so
    // the shader visible wetness is the live cloud / storm coverage control
    // in SkyParams.w (the same proxy as PropPBR and BuildingPBR).
    const float wet = WeatherWetness01(SkyParams.w);
    albedo *= lerp(1.0f, 0.72f, wet);

    albedo = saturate(albedo);

    const float3 lightDirection = normalize(SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float VdotH = saturate(dot(viewDirection, halfVector));

    // Tissue depth proxy. There is no thickness buffer, so the depth is
    // derived from how grazing the view is: a silhouette is a thin edge and
    // light passes through it, while a surface facing the camera is deep.
    // Identical to the hero path.
    const float grazing = 1.0f - NdotV;
    const float thinness = grazing * grazing;
    const float depth = lerp(0.55f, 0.03f, thinness);
    const float3 transmittance = SkinV2_Transmittance(depth, Extra3.x);

    // Hue preserving version of the transmittance: the per channel ratio
    // turns the scattering warm without changing the overall brightness.
    const float3 scatterTint = clamp(
        transmittance / max(dot(transmittance, float3(0.2126f, 0.7152f, 0.0722f)), 1.0e-4f),
        0.5f, 2.0f);
    const float subsurfaceAmount = saturate(Extra.y);
    const float3 diffusionTint = lerp(float3(1.0f, 1.0f, 1.0f), scatterTint,
                                      subsurfaceAmount * (0.30f + 0.70f * thinness));

    // Wrapped diffuse: light diffuses sideways under the skin, so the
    // terminator is soft instead of hard.
    const float wrapWidth = 0.25f + 0.55f * subsurfaceAmount;
    const float wrap = saturate((dot(normal, lightDirection) + wrapWidth) /
                                (1.0f + wrapWidth));

    // Cavity occlusion. The hero path derives it from the pore and crease
    // masks, which the crowd path does not evaluate; a wetness-scaled constant
    // keeps shadowed skin from going muddy at crowd densities.
    const float ao = lerp(1.0f, 0.85f, wet);

    const float shadow = CrowdShadow(input.worldPosition, normal, ShadowParams,
                                     LightViewProj, ShadowMap);

    // One specular lobe instead of two: skin dielectric with the oil layer
    // folded into the roughness.
    float roughness = clamp(Extra.x, 0.12f, 0.95f);
    roughness = lerp(roughness, roughness * 0.32f + 0.04f, wet);
    roughness = clamp(roughness, 0.08f, 1.0f);
    const float a = max(roughness * roughness, 1.0e-3f);
    const float a2 = a * a;
    const float NdotH = saturate(dot(normal, halfVector));
    const float denom = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * denom * denom, 1.0e-7f);
    const float k = a * 0.5f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));
    const float F = 0.028f + 0.972f * pow(1.0f - VdotH, 5.0f);

    // Ambient: hemisphere sky irradiance, occluded by the cavities.
    const float3 ambient = HemisphereAmbient(normal, Ambient.rgb) * ao;

    // Diffuse: the surface term is the plain albedo, the scattering term
    // carries the wavelength dependent bleed.
    const float3 diffuse = albedo * diffusionTint * (wrap + 0.15f * subsurfaceAmount) *
                           SunColor.rgb * NdotL * shadow;

    // Transmission: light that entered the other side of a thin part and
    // scattered through.  This is the classic glow of a backlit ear.
    const float back = pow(saturate(dot(viewDirection, -lightDirection)), 5.0f);
    const float3 transmission = albedo * back * transmittance * thinness *
                                 SunColor.rgb * subsurfaceAmount * shadow;

    // Fresnel rim: the warm glow around the silhouette of a limb. The per
    // channel transmittance keeps the rim red, which is what holds a distant
    // silhouette apart from the background even at a handful of pixels.
    const float rim = pow(grazing, 4.0f);
    const float3 rimLight = albedo * rim * transmittance * 0.45f * SunColor.rgb * shadow;

    float3 color = diffuse
                 + transmission
                 + rimLight
                 + (D * vis * F) * SunColor.rgb * NdotL * shadow
                 + albedo * ambient;

    // Height fog, same convention as PropPBR.hlsl.
    const float fog = HeightFog(input.worldPosition, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    color = lerp(color, FogColor.rgb, saturate(fog));

    // The scene target is linear HDR, the tonemap happens in the post chain.
    return float4(color, 1.0f);
}

// ---------------------------------------------------------------------------
// PSMain - the hero pixel shader. Untouched by the crowd work: with no crowd
// define set this is byte-for-byte the shader ReHumanSkin.hlsl drop-in users
// already get, pores, creases, oil lobe and 8-tap shadow included.
// ---------------------------------------------------------------------------
float4 PSMain(VSOut input) : SV_TARGET
{

    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    float3 normal = normalize(input.normal);
    const float3 tangent = normalize(input.tangent -
                                    normal * dot(input.tangent, normal));
    const float3 bitangent = cross(normal, tangent);

    // The micro detail fades with distance, otherwise the pore field
    // aliases into a shimmering mess on a character seen from far away.
    const float cameraDistance = length(CameraPos.xyz - input.worldPosition);
    const float detailFade = 1.0f - smoothstep(2.0f, 8.0f, cameraDistance);

    // The pore field is a procedural function with no mip chain, so it also
    // has to fade once the uv footprint grows past the pore period.  Without
    // this the pores crawl at grazing angles and on a small on screen head.
    const float poreScale = max(Extra2.w, 0.05f);
    const float poreFreq = poreScale * 240.0f;
    const float uvFootprint = max(length(ddx(input.uv)), length(ddy(input.uv)));
    const float poreLod = 1.0f - smoothstep(0.25f, 0.5f, uvFootprint * poreFreq);

    // ------------------------------------------------------------------------
    // Micro surface: pores, creases, fine skin structure
    // ------------------------------------------------------------------------
    // Analytic gradient, no finite differences: (value, d/dx, d/dy) of the
    // pore field.  The gradient is scaled by the sampling frequency so it
    // stays a slope in UV space.
    const float3 poreField = Fbm2D4(input.uv * poreFreq);
    const float2 poreSlope = poreField.yz * poreFreq;

    const float macroFreq = poreScale * 26.0f;
    const float3 macroField = Fbm2D4(input.uv * macroFreq);
    const float2 macroSlope = macroField.yz * macroFreq;

    const float microStrength = saturate(Extra.w) * detailFade * poreLod;
    const float poreMask = saturate(poreField.x * 1.4f - 0.2f);

    normal = normalize(normal
        - (tangent * poreSlope.x + bitangent * poreSlope.y) * (0.00006f * microStrength));

    // ------------------------------------------------------------------------
    // Albedo
    // ------------------------------------------------------------------------
    // The editor binds a 1x1 white texture here, so the albedo comes from
    // the per-vertex skin colour and the object tint.
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb;
    albedo *= SrgbToLinear(saturate(input.color.rgb)) * saturate(Tint.rgb);
    // No human skin reflects more than about 45% of the light.
    albedo = min(albedo, float3(0.45f, 0.45f, 0.45f));

    // Melanin variation: low frequency mottling of the base tone.
    const float melanin = Fbm2Low(input.uv * 18.0f + 3.7f);
    albedo *= lerp(0.86f, 1.12f, melanin);
    // More melanin also removes a little blue from the skin.
    albedo.b *= lerp(1.0f, 0.90f, melanin);

    // Freckles and moles.
    const float freckles = SkinV2_Spots(input.uv, poreScale * 190.0f, saturate(Extra2.x) * 0.55f);
    albedo = lerp(albedo, albedo * float3(0.62f, 0.40f, 0.28f), freckles * 0.8f);
    const float moles = SkinV2_Spots(input.uv + 13.0f, poreScale * 95.0f, saturate(Extra2.y) * 0.18f);
    albedo = lerp(albedo, float3(0.10f, 0.06f, 0.04f), moles * 0.9f);

    // Creases and wrinkles darken the valleys of the skin.
    const float crease = SkinV2_Ridge(input.uv * (poreScale * 34.0f) + 11.0f);
    const float creaseMask = smoothstep(0.86f, 0.995f, crease) * saturate(Extra2.z);
    albedo *= 1.0f - creaseMask * 0.35f;
    normal = normalize(normal
        - (tangent * macroSlope.x + bitangent * macroSlope.y) * (0.0006f * creaseMask * microStrength));

    // Tan and redness.
    albedo = lerp(albedo, albedo * float3(1.12f, 0.96f, 0.82f), saturate(Extra3.y));
    albedo = lerp(albedo, albedo * float3(1.16f, 0.90f, 0.88f), saturate(Extra3.z));

    // Face region tint.
    // COLOR0.a carries the face region mask: the character tool writes 1.0
    // for the body and a lower value on the face.  Extra3.w scales how
    // strongly the tint is applied, so the effect is off until both the mask
    // and the weight are authored.
    const float faceRegion = saturate(1.0f - input.color.a) * saturate(Extra3.w);
    const float blush = faceRegion * (0.35f + 0.65f * Fbm2Low(input.uv * 9.0f + 21.0f));
    albedo = lerp(albedo, albedo * float3(1.22f, 0.72f, 0.70f), saturate(blush) * 0.55f);

    // ------------------------------------------------------------------------
    // Wetness
    // ------------------------------------------------------------------------
    // WeatherSystem.wetness is not wired into FrameCB (the editor owns the frame
    // constant upload), so the shader visible wetness is the live cloud /
    // storm coverage control in SkyParams.w (the same proxy as PropPBR and
    // BuildingPBR).
    const float wet = WeatherWetness01(SkyParams.w);
    albedo *= lerp(1.0f, 0.72f, wet);
    // A water film also fills the pores, so the pore contrast collapses.
    const float poreContrast = lerp(1.0f, 0.35f, wet);

    albedo = saturate(albedo);

    // ------------------------------------------------------------------------
    // Lighting
    // ------------------------------------------------------------------------
    const float3 lightDirection = normalize(SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDirection, halfVector));

    // Tissue depth proxy.  There is no thickness buffer, so the depth is
    // derived from how grazing the view is: a silhouette is a thin edge and
    // light passes through it, while a surface facing the camera is deep.
    const float grazing = 1.0f - NdotV;
    const float thinness = grazing * grazing;
    const float depth = lerp(0.55f, 0.03f, thinness);
    const float3 transmittance = SkinV2_Transmittance(depth, Extra3.x);

    // Hue preserving version of the transmittance: the per channel ratio
    // turns the scattering warm without changing the overall brightness.
    const float3 scatterTint = clamp(
        transmittance / max(dot(transmittance, float3(0.2126f, 0.7152f, 0.0722f)), 1.0e-4f),
        0.5f, 2.0f);
    const float subsurfaceAmount = saturate(Extra.y);
    const float3 diffusionTint = lerp(float3(1.0f, 1.0f, 1.0f), scatterTint,
                                      subsurfaceAmount * (0.30f + 0.70f * thinness));

    // Wrapped diffuse: light diffuses sideways under the skin, so the
    // terminator is soft instead of hard.
    const float wrapWidth = 0.25f + 0.55f * subsurfaceAmount;
    const float wrap = saturate((dot(normal, lightDirection) + wrapWidth) /
                                (1.0f + wrapWidth));

    // Cavity occlusion from the pore and crease fields.
    const float ao = saturate(lerp(0.72f, 1.0f, 1.0f - poreMask * 0.5f * poreContrast) *
                              lerp(1.0f, 0.82f, creaseMask));

    const float shadow = SkinV2_Shadow(input.worldPosition, normal);

    // Specular: skin is a dielectric (F0 around 0.028) with an optional oil
    // layer on top (shinier, slightly higher F0).
    float roughness = clamp(Extra.x, 0.12f, 0.95f);
    roughness = clamp(roughness + (poreField.x - 0.5f) * 0.22f * poreContrast, 0.08f, 1.0f);
    roughness = lerp(roughness, roughness * 0.32f + 0.04f, wet);

    const float a = max(roughness * roughness, 1.0e-3f);
    const float a2 = a * a;
    const float denom = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * denom * denom, 1.0e-7f);
    const float k = a * 0.5f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));
    const float F = 0.028f + 0.972f * pow(1.0f - VdotH, 5.0f);
    // Pores kill the specular lobe; that is what makes pores read as pores.
    const float specularOcclusion = lerp(1.0f, 0.55f, poreMask * poreContrast);
    const float3 specular = (D * vis * F) * specularOcclusion;

    // Oil layer: a second, much smoother lobe weighted by oiliness.
    const float oil = saturate(Extra.z) * (1.0f - 0.5f * wet);
    const float oilRough = 0.09f;
    const float oilA = oilRough * oilRough;
    const float oilA2 = oilA * oilA;
    const float oilDenom = NdotH * NdotH * (oilA2 - 1.0f) + 1.0f;
    const float oilD = oilA2 / max(3.14159265f * oilDenom * oilDenom, 1.0e-7f);
    const float oilF = 0.05f + 0.95f * pow(1.0f - VdotH, 5.0f);
    const float3 oilSpecular = (oilD * vis * oilF * oil);

    // Ambient: hemisphere sky irradiance, occluded by the cavities.
    const float3 ambient = HemisphereAmbient(normal, Ambient.rgb) * ao;

    // Diffuse: the surface term is the plain albedo, the scattering term
    // carries the wavelength dependent bleed.
    const float3 diffuse = albedo * diffusionTint * (wrap + 0.15f * subsurfaceAmount) *
                            SunColor.rgb * NdotL * shadow;

    // Transmission: light that entered the other side of a thin part and
    // scattered through.  This is the classic glow of a backlit ear.
    const float back = pow(saturate(dot(viewDirection, -lightDirection)), 5.0f);
    const float3 transmission = albedo * back * transmittance * thinness *
                                 SunColor.rgb * subsurfaceAmount * shadow;

    // Fresnel rim: the warm glow around the silhouette of a limb. The
    // per channel transmittance keeps the rim red.
    const float rim = pow(grazing, 4.0f);
    const float3 rimLight = albedo * rim * transmittance * 0.45f * SunColor.rgb * shadow;

    float3 color = diffuse
                 + transmission
                 + rimLight
                 + specular * SunColor.rgb * NdotL * shadow
                 + oilSpecular * SunColor.rgb * NdotL * shadow
                 + albedo * ambient;

    // Height fog, same convention as PropPBR.hlsl.
    const float fog = HeightFog(input.worldPosition, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    color = lerp(color, FogColor.rgb, saturate(fog));

    // The scene target is linear HDR, the tonemap happens in the post chain.
    return float4(color, 1.0f);
}

// ---------------------------------------------------------------------------
// PSMain - the hero pixel shader. Untouched by the crowd work: with no crowd
// define set this is byte-for-byte the shader ReHumanSkin.hlsl drop-in users
// already get, pores, creases, oil lobe and 8-tap shadow included.
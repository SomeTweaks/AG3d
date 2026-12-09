// ---------------------------------------------------------------------------
// EyeV2.hlsl - AG3D v22 ReHuman eye (procedural, Shader Model 5.0).
//
// Entry points : VSMain (vs_5_0), PSMain (ps_5_0)
// Variant       : -D REHUMAN_SKINNED=1 blends four bones per vertex.
//
// This is a drop-in replacement for ReHumanEye.hlsl.  The constant buffer
// layout, the vertex semantics and the texture register usage are identical
// to the legacy shader, so the editor can swap the file name without
// touching the root signature, the input layouts or the object upload.
//
// Constant buffers (identical to ReHumanEye.hlsl)
//   Frame  (b0) : ViewProj, InvViewProj, LightViewProj, CameraPos, SunDir,
//                  SunColor, Ambient, Misc, FogColor, FogParams, SkyParams,
//                  ShadowParams
//   Object (b1) : World, Tint, Extra, Extra2, Extra3
//   Bones  (b2) : BoneMatrices[64]  (only when REHUMAN_SKINNED is defined)
//
// Object field meaning (matches what EditorApp uploads for the eye slots)
//   Extra.x  pupil scale       Extra.y  limbal ring strength
//   Extra.z  sclera redness    Extra.w  wetness
//   Extra2.x caustics          Extra2.y gloss
//   Extra2.z iris depth        Extra2.w index of refraction
//   Extra3.x sclera vein density, Extra3.y iris fibre contrast,
//   Extra3.z limbal ring width, Extra3.w unused
//
// Resources
//   t0 Albedo, t1 ShadowMap, t2 IrisTexture, t3 ScleraTexture
//   s0 LinearSampler, s1 ShadowSampler (comparison)
//
// Geometry note
//   The ReHuman eye is two submeshes that share one pipeline: a sclera
//   ellipsoid and a flat iris disc in front of it, both centred on the eye
//   axis and both facing +Z in mesh space.  The shader reconstructs the eye
//   polar frame from the mesh space normal (the sclera normal points
//   radially out of the eyeball, so its XY length is the distance from the
//   eye axis) and uses the disc UV (a polar map) for the disc itself.
//
// Feature highlights
//   * fully procedural iris: radial fibres, crypts, collarette, limbal ring
//   * pupil radius driven by the constant buffer
//   * wet cornea with a Fresnel driven clear coat and an IOR derived F0
//   * sclera with subsurface redness and procedural veins
//   * light piped through the iris (caustic) onto the pupil edge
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
    float4 Extra;   // x pupil scale, y limbal ring, z redness, w wetness
    float4 Extra2;  // x caustics, y gloss, z iris depth, w ior
    float4 Extra3;  // x vein density, y iris contrast, z limbal width, w unused
};

#ifdef REHUMAN_SKINNED
cbuffer Bones : register(b2)
{
    float4x4 BoneMatrices[64];
};
#endif

Texture2D Albedo        : register(t0);
Texture2D ShadowMap     : register(t1);
Texture2D IrisTexture   : register(t2);
Texture2D ScleraTexture : register(t3);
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
    float3 meshNormal    : TEXCOORD5;
    float3 meshPosition  : TEXCOORD6;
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
    output.uv = input.uv;
    output.color = input.col;
    // The bind pose normal and position describe the eyeball shape and are
    // not affected by the bone transforms, which is what the eye frame
    // reconstruction below needs.
    output.meshNormal = normalize(input.nrm);
    output.meshPosition = input.pos;
    return output;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Procedural iris.  The pattern is built in polar coordinates around the
// pupil:  fibres are radial, the crypts are darker patches near the pupil
// and the collarette is the wavy ring that separates them.
float3 EyeV2_IrisPattern(float angle, float radius, float contrast, out float cryptMask)
{
    // Radial fibres: high frequency in the angular direction, low frequency
    // in the radial direction, so the fibres fan out from the pupil.
    const float fibreA = ValueNoise(float2(angle * 46.0f, radius * 9.0f));
    const float fibreB = ValueNoise(float2(angle * 118.0f, radius * 22.0f + 3.0f));
    float fibres = fibreA * 0.65f + fibreB * 0.35f;
    fibres = saturate((fibres - 0.5f) * (1.0f + 3.0f * contrast) + 0.5f);

    // Crypts (the dark pits near the pupil) and the collarette.
    const float crypts = smoothstep(0.58f, 0.86f,
                                    ValueNoise(float2(angle * 14.0f, radius * 5.0f + 11.0f)));
    cryptMask = crypts * (1.0f - smoothstep(0.20f, 0.62f, radius));

    // The collarette is a wavy ring at roughly 40% of the iris radius.
    const float collaretteRadius = 0.40f + 0.05f * sin(angle * 9.0f);
    const float collarette = 1.0f - smoothstep(0.0f, 0.06f, abs(radius - collaretteRadius));

    float luminance = 0.55f + fibres * 0.55f;
    luminance *= 1.0f - cryptMask * 0.45f;
    luminance += collarette * 0.12f;
    return float3(luminance, fibres, collarette);
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    const float3 normal = normalize(input.normal);

    // ------------------------------------------------------------------------
    // Eye frame reconstruction
    // ------------------------------------------------------------------------
    // The sclera is a sphere centred on the eye axis, so its mesh space
    // normal is the direction from the eye centre: the XY length is the
    // distance from the axis and the azimuth is the angle around it.
    const float3 meshNormal = normalize(input.meshNormal);
    const float lateral = length(meshNormal.xy);
    const float scleraAzimuth = atan2(meshNormal.y, meshNormal.x);

    // The iris disc is flat: all of its vertices share one mesh space Z, so
    // the derivative of the interpolated mesh Z vanishes.  The sclera is a
    // sphere, so its Z varies.  That separates the two submeshes, which
    // share one pipeline.
    const float2 ddxXY = ddx(input.meshPosition.xy);
    const float2 ddyXY = ddy(input.meshPosition.xy);
    const float meshXYVar = abs(ddxXY.x) + abs(ddxXY.y) + abs(ddyXY.x) + abs(ddyXY.y);
    const float meshZVar = abs(ddx(input.meshPosition.z)) + abs(ddy(input.meshPosition.z));
    const float flatness = 1.0f - smoothstep(0.0f, 0.02f * max(meshXYVar, 1.0e-7f), meshZVar);
    const float isIrisDisc = flatness * step(0.9999f, abs(meshNormal.z));

    // The disc UV is a polar map; the disc is built with its local X and Y
    // axes flipped relative to the UV, so the azimuth is mirrored.
    const float2 uv2 = input.uv * 2.0f - 1.0f;
    const float discRadius = length(uv2);
    const float discAzimuth = atan2(-uv2.y, -uv2.x);

    // The iris disc has a radius of 0.55 eye radii, so the distance from the
    // eye axis normalised by the iris radius is 0 at the pupil and 1 at the
    // limbus for both submeshes.
    const float kIrisRadius = 0.55f;
    const float scleraRadius = lateral / kIrisRadius;
    const float radius = lerp(scleraRadius, discRadius, isIrisDisc);
    const float azimuth = lerp(scleraAzimuth, discAzimuth, isIrisDisc);
    // Only the front hemisphere of the sclera can be seen, so the back half
    // is treated as plain sclera.  The disc is a flat cap, so it is always
    // front facing.
    const float forwardFacing = lerp(step(0.0f, meshNormal.z), 1.0f, isIrisDisc);

    // ------------------------------------------------------------------------
    // Iris colour and pattern
    // ------------------------------------------------------------------------
    // The iris disc carries the descriptor iris colour in its vertex colour,
    // the sclera carries the sclera colour.  The forward cap of the sclera
    // (the part that pokes through the disc) has no iris colour of its own,
    // so it uses a neutral deep iris tone.
    const float3 irisVertexColour = IrisTexture.Sample(LinearSampler, input.uv).rgb;
    const float3 scleraVertexColour = ScleraTexture.Sample(LinearSampler, input.uv).rgb;
    const float3 objectTint = saturate(Tint.rgb);

    const float3 discIris = saturate(input.color.rgb) * objectTint * irisVertexColour;
    const float3 capIris = float3(0.055f, 0.034f, 0.022f);
    const float3 irisBase = lerp(capIris, discIris, isIrisDisc);

    float cryptMask = 0.0f;
    const float3 irisDetail = EyeV2_IrisPattern(azimuth, radius,
                                                saturate(Extra3.y), cryptMask);

    // The iris is darker towards the pupil and towards the limbus, where the
    // fibres bunch up.
    const float radialShade = lerp(0.55f, 1.0f, smoothstep(0.0f, 0.55f, radius));
    const float limbalWidth = lerp(0.06f, 0.22f, saturate(Extra3.z));
    const float limbal = (1.0f - smoothstep(1.0f - limbalWidth, 1.0f, radius)) *
                         saturate(Extra.y);

    float3 iris = irisBase * irisDetail.x * radialShade;
    iris = lerp(iris, iris * 0.35f, limbal);

    // Pupil: a hard black disc whose radius comes from the constant buffer.
    // The pupil radius is expressed as a fraction of the iris radius.
    const float pupilRadius = 0.30f * saturate(Extra.x);
    const float pupil = 1.0f - smoothstep(pupilRadius * 0.85f,
                                          pupilRadius * 1.15f, radius);
    iris = lerp(iris, float3(0.002f, 0.002f, 0.003f), pupil);

    // ------------------------------------------------------------------------
    // Sclera
    // ------------------------------------------------------------------------
    float3 sclera = scleraVertexColour;
    sclera = lerp(sclera, float3(0.92f, 0.90f, 0.87f), 0.55f);
    sclera *= objectTint * 0.5f + 0.5f;

    // Procedural veins: a thin ridged network that gets denser towards the
    // corners of the eye.  The vein field is sampled in the eye polar frame
    // so it wraps the sclera the same way on both submeshes.
    const float veinDensity = saturate(Extra3.x);
    const float2 veinUV = float2(azimuth * 2.4f, radius * 9.0f) + 7.0f;
    const float veinField = 1.0f - abs(ValueNoise(veinUV) * 2.0f - 1.0f);
    const float veinMask = smoothstep(0.86f, 0.995f, veinField) * veinDensity;
    // Redness concentrates towards the outer edge of the eyeball, where the
    // sclera meets the eyelids.
    const float corner = smoothstep(0.55f, 1.0f, lateral);
    sclera = lerp(sclera, float3(0.72f, 0.26f, 0.22f),
                  saturate(veinMask * 0.45f + corner * saturate(Extra.z) * 0.45f));

    // ------------------------------------------------------------------------
    // Combine
    // ------------------------------------------------------------------------
    // The iris covers the whole disc and the forward cap of the sclera.
    const float irisRegion = (1.0f - smoothstep(0.98f, 1.02f, radius)) * forwardFacing;
    float3 color = lerp(sclera, iris, irisRegion);

    // ------------------------------------------------------------------------
    // Lighting
    // ------------------------------------------------------------------------
    const float3 lightDirection = normalize(-SunDir.xyz);
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float NdotL = saturate(dot(normal, lightDirection));
    const float NdotV = saturate(dot(normal, viewDirection)) + 1.0e-4f;
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDirection, halfVector));

    // The cornea is a dielectric sphere; the index of refraction comes from
    // the constant buffer (1.376 for the human cornea).
    const float ior = max(Extra2.w, 1.0f);
    const float f0 = pow((ior - 1.0f) / (ior + 1.0f), 2.0f);
    const float F = f0 + (1.0f - f0) * pow(1.0f - VdotH, 5.0f);

    // The cornea is very smooth, so the specular lobe is tight.  The gloss
    // value drives the roughness and the wetness adds a second clear coat.
    const float roughness = lerp(0.16f, 0.035f, saturate(Extra2.y));
    const float a = max(roughness * roughness, 1.0e-4f);
    const float a2 = a * a;
    const float denom = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(3.14159265f * denom * denom, 1.0e-7f);
    const float k = a * 0.5f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV / (NdotV * (1.0f - k) + k));

    const float wetness = saturate(Extra.w);
    const float specular = D * vis * F * lerp(0.55f, 1.0f, saturate(Extra2.y));

    // Clear coat: the tear film adds a second, mirror smooth reflection.
    const float coatD = 1200.0f;
    const float coat = pow(NdotH, coatD) * wetness * 0.25f;

    // ------------------------------------------------------------------------
    // Ambient and diffuse
    // ------------------------------------------------------------------------
    const float3 ambient = HemisphereAmbient(normal, Ambient.rgb);
    // The sclera is a wet, translucent tissue: the diffuse term is wrapped
    // and tinted by the blood in the sclera.
    const float wrap = saturate((dot(normal, lightDirection) + 0.35f) / 1.35f);
    const float3 diffuseTint = lerp(float3(1.0f, 0.96f, 0.94f),
                                    float3(1.0f, 0.62f, 0.58f),
                                    saturate(Extra.z) * (1.0f - irisRegion));
    const float3 diffuse = color * diffuseTint * wrap * SunColor.rgb * NdotL;

    // ------------------------------------------------------------------------
    // Caustic
    // ------------------------------------------------------------------------
    // Light that entered the pupil is scattered by the iris and leaks around
    // the pupil edge: a warm ring just outside the pupil.
    const float causticRing = (1.0f - smoothstep(pupilRadius * 1.0f, pupilRadius * 1.6f, radius)) *
                              (1.0f - smoothstep(pupilRadius * 1.6f, pupilRadius * 2.6f, radius));
    const float3 caustic = irisBase * causticRing * saturate(Extra2.x) * 0.35f;

    // ------------------------------------------------------------------------
    // Final
    // ------------------------------------------------------------------------
    float3 outColor = diffuse
                    + color * ambient * 0.55f
                    + SunColor.rgb * (specular + coat) * NdotL
                    + caustic * SunColor.rgb * 0.4f;

    // A cool rim from the cornea edge keeps the eyeball from looking flat.
    const float rim = pow(1.0f - NdotV, 3.0f);
    outColor += ambient * rim * 0.20f * wetness;

    // Height fog, same convention as PropPBR.hlsl.
    const float fog = HeightFog(input.worldPosition, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    outColor = lerp(outColor, FogColor.rgb, saturate(fog));

    // The eye pipeline is alpha blended, so the coverage is preserved.
    return float4(outColor, 1.0f);
}

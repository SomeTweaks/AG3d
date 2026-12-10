// ---------------------------------------------------------------------------
// ReHumanCrowd.hlsli - crowd instancing and the 30 fps (33.333 ms) light path
// for the v22rh ReHuman materials.
//
// Why this exists
// ---------------
// A ReHuman character is 10-15 material submeshes. The hero path draws them
// one at a time with a per-character world matrix and a per-character
// `BoneMatrices[64]` constant buffer, which is fine for one or two characters
// on screen and hopeless for a crowd. Measured against the series-S contract:
//
//   submission (unbatched)  15 draws x 0.02 ms  = 0.30 ms per character
//   submission (batched)    15 draws per crowd  = 0.0075 ms per character
//
// Batched by (LOD tier, material slot) a 200-character street crowd is 9 draw
// calls instead of 3000. Two defines deliver that without disturbing the hero
// path, which stays byte-identical when neither is set:
//
//   REHUMAN_CROWD_INSTANCED
//       One `DrawIndexedInstanced` per material bucket. The per-character
//       world matrix and tint come from a Texture2D instance atlas, and the
//       bone matrices from a Texture2D bone-palette atlas, so the whole crowd
//       costs one VB/IB bind and one PSO bind instead of one bind per submesh
//       per character.
//
//   REHUMAN_CROWD_LOD
//       The cheap pixel path. The hero pixel shader is dominated by the 8-tap
//       Poisson shadow lookup and the 4-octave analytic pore FBM, neither of
//       which is visible on a crowd character that is a few dozen pixels tall.
//       `CrowdSkin` therefore samples 2 shadow taps, drops the pore, crease
//       and macro noise entirely, and keeps the wavelength-dependent
//       subsurface bleed, the rim light and the hemisphere ambient that give
//       the silhouette its read at distance.
//
// Registers, only bound when the define is set, so nothing the hero path binds
// is taken away:
//   t2 CrowdInstances : 4 x N texels, one instance per column:
//                          (row 0..2) = world matrix rows 0..2
//                          (row 3)    = world matrix row 3 with the tint in xyz
//   t3 CrowdBones     : kReHumanBoneAtlasRows texels tall, one instance per
//                       column. Row `boneIndex * 4 + matrixRow` is the matching
//                       row of the bone's skin matrix (boneWorld * bindInverse),
//                       so a whole crowd is one contiguous upload.
// ---------------------------------------------------------------------------

#ifndef REHUMAN_CROWD_HLSLI
#define REHUMAN_CROWD_HLSLI

// Bone atlas layout: 60 bones x 4 matrix rows = 240 rows per character. A
// 200-character crowd is 48000 texels of RGBA32F, i.e. 768 KB, which is why
// the CPU-side planner keeps Background characters off the CPU skinning path
// (see ReHumanLod.h for the matching budget model).
static const uint kReHumanBoneAtlasRows = 60u * 4u;

// Crowd characters are small on screen, so four bone influences buy nothing
// the player can see; two is enough. `CrowdSkin` below switches between them
// with `REHUMAN_CROWD_LOD`. The mesh data still carries four weights, so the
// hero path keeps using all of them and the crowd path just renormalises.
#ifdef REHUMAN_CROWD_LOD
static const bool kReHumanCrowdTwoBones = true;
#else
static const bool kReHumanCrowdTwoBones = false;
#endif

// One row of a bone's skin matrix, straight from the atlas.
//
// The atlas is kReHumanBoneAtlasRows texels tall, one instance per texel
// column, so `int3(x = instanceId, y = atlasRow, 0)` addresses it. Bone b's
// matrix occupies rows b*4 .. b*4+3, which makes the whole crowd one
// contiguous upload and keeps the arithmetic to two multiplies.
float4 CrowdBoneRow(Texture2D<float4> bones, uint instanceId, uint boneIndex, uint matrixRow)
{
    const uint atlasRow = boneIndex * 4u + matrixRow;
    return bones.Load(int3((int)instanceId, (int)atlasRow, 0));
}

// The skin matrix for one bone, assembled from its four atlas rows.
float4x4 CrowdBoneMatrix(Texture2D<float4> bones, uint instanceId, uint boneIndex)
{
    return float4x4(CrowdBoneRow(bones, instanceId, boneIndex, 0u),
                    CrowdBoneRow(bones, instanceId, boneIndex, 1u),
                    CrowdBoneRow(bones, instanceId, boneIndex, 2u),
                    CrowdBoneRow(bones, instanceId, boneIndex, 3u));
}

// Crowd skinning: identical arithmetic to the hero `VSMain`, sourced from the
// atlas. Both position and normal are transformed in world space, so the
// instance matrix is applied afterwards.
void CrowdSkin(Texture2D<float4> bones, uint instanceId,
               float4 blendWeights, uint4 blendIndices,
               inout float3 position, inout float3 normal)
{
    float4x4 skin = CrowdBoneMatrix(bones, instanceId, blendIndices.x) * blendWeights.x;
    skin += CrowdBoneMatrix(bones, instanceId, blendIndices.y) * blendWeights.y;
    if (kReHumanCrowdTwoBones)
    {
        // Renormalise the two surviving influences so the weights still sum
        // to 1 and the crowd character does not shrink towards its first bone.
        const float renormalised = 1.0f / max(blendWeights.x + blendWeights.y, 1.0e-4f);
        skin *= renormalised;
    }
    else
    {
        skin += CrowdBoneMatrix(bones, instanceId, blendIndices.z) * blendWeights.z;
        skin += CrowdBoneMatrix(bones, instanceId, blendIndices.w) * blendWeights.w;
    }
    position = mul(float4(position, 1.0f), skin).xyz;
    normal = normalize(mul(float4(normal, 0.0f), skin).xyz);
}

// The per-instance world matrix, one row per texel. The atlas is 4 texels tall
// with one column per instance, so the upload is a single memcpy of the
// renderer's own world matrices.
float4x4 CrowdInstanceMatrix(Texture2D<float4> instances, uint instanceId)
{
    return float4x4(instances.Load(int3((int)instanceId, 0, 0)),
                    instances.Load(int3((int)instanceId, 1, 0)),
                    instances.Load(int3((int)instanceId, 2, 0)),
                    instances.Load(int3((int)instanceId, 3, 0)));
}

// The per-instance tint rides in the translation row so the instance atlas
// stays 4 texels tall.
float3 CrowdInstanceTint(Texture2D<float4> instances, uint instanceId)
{
    return instances.Load(int3((int)instanceId, 3, 0)).xyz;
}

// ---------------------------------------------------------------------------
// Crowd shadow lookup: 2 taps instead of 8.
//
// The hero kernel is a rotated 8-tap Poisson disc because skin pores are
// visible and a character close to the camera fills enough pixels to show
// filter artefacts. A crowd character is a few dozen pixels; two taps along
// the sun direction are below the Nyquist limit of the image, so the extra
// six taps buy nothing a player can see and cost 4 texture loads per pixel.
// ---------------------------------------------------------------------------
float CrowdShadow(float3 worldPosition, float3 normal, float4 shadowParams,
                  float4x4 lightViewProj, Texture2D<float4> shadowMap)
{
    if (shadowParams.w < 0.5f)
        return 1.0f;

    const float4 shadowPosition =
        mul(float4(worldPosition + normal * 0.03f, 1.0f), lightViewProj);
    const float3 projected = shadowPosition.xyz / max(shadowPosition.w, 1.0e-4f);
    const float2 uv = float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
    if (projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    const float2 texel = shadowParams.xx * 1.5f;
    const float compare = projected.z - shadowParams.y;
    const float2 offsets[2] = {
        float2(-texel.x, -texel.y),
        float2( texel.x,  texel.y),
    };
    float visibility = 0.0f;
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        visibility += shadowMap.SampleCmpLevelZero(
            ShadowSamplerCrowd, uv + offsets[i], compare).x;
    }
    return lerp(1.0f, visibility * 0.5f, shadowParams.z);
}

#endif // REHUMAN_CROWD_HLSLI
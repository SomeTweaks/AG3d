#pragma pack_matrix(row_major)

#include <cstddef>

// ClothV2 shader – fabric weave micro‑normal (analytic), per‑fiber fuzz, sheen (Charlie),
// wetness darkening & clumping, translucency for thin fabrics. Uses the same CB layout as ReHumanCloth.
//
// CB layout:
//   Frame (b0): viewProj, invViewProj, lightViewProj, cameraPos, sunDir, sunColor, ambient, misc, fogColor, fogParams, skyParams, shadowParams
//   Object (b1): world, tint, extra (roughness, sheen, anisotropy, weaveScale), extra2 (wrinkles, dirt, wetness, thickness), extra3 (fabric id, unused, unused, unused)
//   Bones (b2): BoneMatrices[64] (if REHUMAN_SKINNED)
// Textures:
//   Albedo (t0)
//   ShadowMap (t1) – optional
//   WeaveNormal (t2) – analytic weave normal map
//   DetailMask (t3) – for detail masking
//   Samplers: LinearSampler (s0), ShadowSampler (s1)
// VSMain: passes through vertices, applying bone matrices if skinned (REHUMAN_SKINNED).
//
// PSMain:
//   – Compute weave normal analytically from UV‑scaled sin functions (weaveScale).
//   – Apply per‑fiber fuzz using noise on strand direction.
//   – Sheen (Charlie) term based on view angle and anisotropy.
//   – Wetness: darkens albedo, reduces roughness, increases specular, adds clumping.
//   – Translucency: back‑lit term for thin fabrics.
//   – Final lighting combines diffuse (Charlie‑conserving), specular, sheen, wetness, and translucency.
//
// Skinned variant: REHUMAN_SKINNED enables bone matrix blending in VSMain.
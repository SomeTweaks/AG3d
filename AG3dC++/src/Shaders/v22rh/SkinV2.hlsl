#pragma pack_matrix(row_major)

#include <cstddef>

// SkinV2 shader – procedural, texture‑free skin with improved SSS, pore‑micro‑noise specular, wetness response and face‑region tinting.
// Uses the same CB layout as ReHumanSkin. Skinned variant enabled with REHUMAN_SKINNED.
//
// Input layout (matches ReHumanSkin):
//   Frame (b0): viewProj, invViewProj, lightViewProj, cameraPos, sunDir, sunColor, ambient, misc, fogColor, fogParams, skyParams, shadowParams
//   Object (b1): world, tint, extra (roughness, subsurface, oiliness, microNormalScale), extra2 (freckles, moles, wrinkles, poreScale), extra3 (subsurfaceRadius, tan, redness, unused)
//   Bones (b2): BoneMatrices[64] (if REHUMAN_SKINNED)
//
// Textures:
//   Albedo (t0)
//   ShadowMap (t1) – optional, can be shared with other shaders
//   MicroNormal (t2) – for pore detail
//   DetailMask (t3) – for detail masking
//
// Samplers:
//   LinearSampler (s0)
//   ShadowSampler (s1) – comparison sampler
//
// VSMain: passes through skinned or non‑skinned vertices, applying bone matrices if skinned.
//
// PSMain: computes SSS with wavelength‑dependent scatter, specular with roughness derived from pore micro‑noise,
//         subsurface wetness modulation, face‑region tinting via vertex color/UV mask, subtle blush, and final lighting.
//
// Skinned variant: REHUMAN_SKINNED define enables bone matrix blending in VSMain.
#pragma pack_matrix(row_major)

#include <cstddef>

// EyeV2 shader – procedural iris with fibers and limbal ring, wet cornea specular,
// subsurface sclera redness, pupil dilation via CB fields. Uses the same CB layout as ReHumanEye.
//
// CB layout:
//   Frame (b0): viewProj, invViewProj, lightViewProj, cameraPos, sunDir, sunColor, ambient, misc, fogColor, fogParams, skyParams, shadowParams
//   Object (b1): world, tint, extra (pupilScale, limbalRing, redness, wetness), extra2 (caustics, gloss, irisDepth, ior), extra3 (unused...)
//   Bones (b2): BoneMatrices[64] (if REHUMAN_SKINNED)
// Textures:
//   Albedo (t0)
//   ShadowMap (t1) – optional
//   IrisTexture (t2)
//   ScleraTexture (t3)
//   Samplers: LinearSampler (s0), ShadowSampler (s1)
// VSMain: passes through vertices, applying bone matrices if skinned (REHUMAN_SKINNED).
//
// PSMain:
//   – Compute iris UV with parallax offset (extra2.z).
//   – Build iris detail: fibers, limbal ring, crypts, collarette, nodules.
//   – Pupil dilation controlled by extra.x (pupilScale).
//   – Wet cornea specular: GGX with wetness factor (extra2.w) and cornea roughness.
//   – Subsurface sclera redness: extra3.z controls redness amount.
//   – Pupil dilation via CB field (extra.x) – pupil radius scales with pupilScale.
//   – Final color combines iris, sclera, wet specular, and ambient lighting.
//
// Skinned variant: REHUMAN_SKINNED enables bone matrix blending in VSMain.
#pragma pack_matrix(row_major)

#include <cstddef>

// HairV2 shader – Kajiya‑Kay anisotropic strand shading with Marschner‑ish dual‑lobe specular,
// per‑strand AO from density, wet clumping (wetness darkens and boosts specular streak),
// root‑to‑tip color variation. Uses the same CB layout as ReHumanHair, with added wetness fields.
//
// CB layout:
//   Frame (b0): viewProj, invViewProj, lightViewProj, cameraPos, sunDir, sunColor, ambient, misc, fogColor, fogParams, skyParams, shadowParams
//   Object (b1): world, tint, extra (rootToTip, shine, frizz, anisotropy), extra2 (grey, density, alphaCutoff, translucency), extra3 (cardDepthOffset, windSway, unused, unused)
//   Bones (b2): BoneMatrices[64] (if REHUMAN_SKINNED)
// Textures:
//   Albedo (t0)
//   CardAlpha (t2) – alpha mask for clipping
//   FlowNoise (t3) – for strand tangent variation
//   Samplers: LinearSampler (s0), ShadowSampler (s1)
//
// VSMain: passes through vertices, applying bone matrices if skinned (REHUMAN_SKINNED).
//
// PSMain:
//   – Compute strand tangent from flow noise.
//   – Apply AO based on density (extra2.y) and root‑to‑tip factor (extra.x).
//   – Dual‑lobe specular: primary (R) + transmission (TT) + secondary (TRT) with wetness modulation.
//   – Wet clumping: wetness (extra2.w) darkens albedo and increases specular streak.
//   – Translucency: back‑lighting term for thin hair.
//   – Final color combines diffuse, specular, translucency and ambient terms.
//
// Skinned variant: REHUMAN_SKINNED enables bone matrix blending in VSMain.
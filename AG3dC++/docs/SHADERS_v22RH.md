# AG3D ReHuman v22 Shader Set (SM 5.0, dxc no -WX, Y-up LH CW)

## Overview

This document describes the v22 ReHuman shader set in `src/Shaders/v22rh/`. The
four shaders are drop-in replacements for the legacy `ReHuman*.hlsl` files:
they keep the same constant buffer layout, the same vertex semantics, the same
texture register usage and the same entry point names, so the editor can swap
the file names without touching the root signature, the input layouts or the
object constant upload.

All four shaders are procedural. Every material feature (pores, wrinkles,
freckles, hair strands, iris fibres, fabric weave) is generated in the shader
from the per-vertex colour, the object constant buffer and the shared
`AG3DCommon.hlsli` noise helpers. The bound textures only act as optional
modulators; with the editor's default bindings (a 1x1 white texture at t0 and
the shadow map at t1) the result is fully procedural.

World space is Y-up, left handed, clockwise front faces, matching the rest of
the engine.

---

## Shader Files

| File | Purpose | Entry Points | Skinned Variant |
|------|---------|--------------|-----------------|
| `SkinV2.hlsl` | Skin with wavelength dependent subsurface scattering, pore micro-noise, wetness and a face region tint | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |
| `HairV2.hlsl` | Kajiya-Kay hair with a secondary TRT lobe, per strand ambient occlusion, wet clumping and root-to-tip variation | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |
| `EyeV2.hlsl` | Procedural iris (fibres, crypts, collarette, limbal ring), wet cornea, sclera veins and redness | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |
| `ClothV2.hlsl` | Fabric with an analytic weave normal, fibre fuzz, Charlie sheen, wetness and thin fabric translucency | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |

---

## Constant Buffer Layout

The layout is byte for byte identical to the legacy `ReHuman*.hlsl` shaders, so
the existing `ObjectCB` upload keeps working unchanged.

### Frame CB (register b0)

```hlsl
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
```

### Object CB (register b1)

```hlsl
cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;
    float4 Extra;
    float4 Extra2;
    float4 Extra3;
};
```

### Bones CB (register b2)

Declared only when `REHUMAN_SKINNED` is defined:

```hlsl
cbuffer Bones : register(b2)
{
    float4x4 BoneMatrices[64];
};
```

---

## Per-Shader Object Fields

The meanings below are the ones the shaders actually implement. They match
what `EditorApp::BuildReHumanGpuMeshes` uploads today, so the set renders
correctly without a CPU-side change. Where a field is used differently from
the legacy shader, the difference is called out in the notes column.

### SkinV2

| Field | Meaning | Notes |
|-------|---------|-------|
| `Extra.x` | roughness | |
| `Extra.y` | subsurface amount | drives the wrap width and the scattering tint |
| `Extra.z` | oiliness | adds a second, very smooth specular lobe |
| `Extra.w` | micro normal strength | scales the pore relief |
| `Extra2.x` | freckles | |
| `Extra2.y` | moles | |
| `Extra2.z` | wrinkles | |
| `Extra2.w` | pore scale | |
| `Extra3.x` | scatter radius | per-channel mean free path scale |
| `Extra3.y` | tan | |
| `Extra3.z` | redness | |
| `Extra3.w` | face region weight | scales the face tint; `0` disables it |

### HairV2

| Field | Meaning | Notes |
|-------|---------|-------|
| `Extra.x` | roughness | legacy used this slot as the root-to-tip factor |
| `Extra.y` | shine | primary R lobe strength |
| `Extra.z` | frizz | colour break-up along the strand |
| `Extra.w` | anisotropy | weights the secondary TRT lobe |
| `Extra2.x` | grey | |
| `Extra2.y` | density | per strand ambient occlusion |
| `Extra2.z` | strand thickness in microns | **legacy used this slot as an alpha cutoff.** The editor uploads 35..140 microns, so the legacy shader compares an alpha in [0,1] against 70 and discards every fragment. This shader reads the value as a thickness and derives the card coverage from it. |
| `Extra2.w` | root-to-tip gradient | |
| `Extra3.x` | clumpiness | groups strands into wet looking locks |
| `Extra3.y` | wetness | added on top of the global weather wetness |
| `Extra3.z` | card depth offset | reserved |
| `Extra3.w` | unused | |

### EyeV2

| Field | Meaning | Notes |
|-------|---------|-------|
| `Extra.x` | pupil scale | pupil radius as a fraction of the iris radius |
| `Extra.y` | limbal ring strength | |
| `Extra.z` | sclera redness | |
| `Extra.w` | wetness | tear film clear coat |
| `Extra2.x` | caustics | light piped through the pupil |
| `Extra2.y` | gloss | cornea roughness |
| `Extra2.z` | iris depth | parallax shift under the cornea |
| `Extra2.w` | index of refraction | cornea Fresnel F0 (1.376 for the human eye) |
| `Extra3.x` | sclera vein density | |
| `Extra3.y` | iris fibre contrast | |
| `Extra3.z` | limbal ring width | |
| `Extra3.w` | unused | |

### ClothV2

| Field | Meaning | Notes |
|-------|---------|-------|
| `Extra.x` | roughness | |
| `Extra.y` | sheen | Charlie sheen strength |
| `Extra.z` | anisotropy | anisotropic highlight along the weave |
| `Extra.w` | weave scale | thread density |
| `Extra2.x` | wrinkles | |
| `Extra2.y` | dirt | |
| `Extra2.z` | wetness | added on top of the global weather wetness |
| `Extra2.w` | thickness | drives the translucency |
| `Extra3.x` | fabric id | reserved for per-fabric tuning |
| `Extra3.y` | fuzz amount | fibre fuzz that roughens the surface and lifts the sheen |
| `Extra3.z` | translucency | thin fabric transmission |
| `Extra3.w` | unused | |

---

## Resource Bindings

| Register | Skin | Hair | Eye | Cloth |
|----------|------|------|-----|-------|
| `t0` | Albedo | Albedo | Albedo | Albedo |
| `t1` | ShadowMap | ShadowMap | ShadowMap | ShadowMap |
| `t2` | - | CardAlpha | IrisTexture | WeaveNormal |
| `t3` | - | FlowNoise | ScleraTexture | DetailMask |
| `s0` | LinearSampler | LinearSampler | LinearSampler | LinearSampler |
| `s1` | ShadowSampler | ShadowSampler | ShadowSampler | ShadowSampler |

The editor currently binds a 1x1 white texture at `t0`, `t2` and `t3` for the
ReHuman draw calls, and the shadow map at `t1`. The shaders treat every bound
texture as an optional modulator, so the white bindings are neutral:

* `t0` multiplies the albedo. White is neutral.
* `t2` in Hair is the card alpha. White means full card coverage.
* `t2` in Cloth is a weave normal map. Its influence is derived from its own
  contrast against flat (0.5, 0.5, 1.0), so a white texture contributes
  nothing and the analytic weave is used instead.
* `t3` in Cloth is a detail mask that scales the weave and fuzz detail.
  White means full detail.

---

## Feature Notes

### SkinV2

* **Wavelength dependent subsurface scattering.** Each colour channel gets
  its own mean free path (red 1.0, green 0.45, blue 0.25, scaled by
  `Extra3.x`) and the surface follows a Beer-Lambert transmittance
  `exp(-depth / meanFreePath)`. A thin silhouette therefore glows warm while a
  surface facing the camera stays close to neutral. The transmittance is also
  used as a hue-preserving tint on the diffuse term and on the Fresnel rim.
* **Pore micro-noise.** The pore field is an analytic-gradient FBM
  (`Fbm2D4`), so the pore relief costs one noise evaluation instead of three
  finite-difference samples. The same field drives the roughness and a
  specular occlusion term, which is what makes pores read as pores.
* **Wetness.** The shader-visible wetness is the live cloud / storm coverage
  control in `SkyParams.w` (the engine does not upload `WeatherSystem.wetness`
  on the frame constant buffer). Wet skin darkens, loses its pore contrast and
  becomes glossy.
* **Face region tint.** `COLOR0.a` carries a face region mask (1.0 = body,
  lower = face) and `Extra3.w` scales how strongly the tint is applied. The
  default upload sets `Extra3.w = 0`, so the tint is off until both the mask
  and the weight are authored.
* **Distance and footprint fades.** The pore detail fades out between 2 m and
  8 m and the weave between 1.5 m and 6 m, so a distant character does not
  shimmer.

### HairV2

* **Kajiya-Kay with a secondary lobe.** The primary R lobe uses a
  roughness-driven exponent, a shifted secondary lobe models the TRT
  reflection and a broad TT lobe handles transmission through the strand.
* **Per strand ambient occlusion.** The card root is buried under the
  neighbouring cards and a dense groom occludes itself more than a sparse
  one, so both the root factor and `Extra2.y` (density) feed the occlusion.
* **Wet clumping.** Wet hair is darker, tighter and glossier. The clump
  amount bends neighbouring strands towards each other using a low frequency
  noise, so the wet look groups into locks rather than a uniform sheen.
* **Root-to-tip variation.** `Extra2.w` scales the root-to-tip colour ramp,
  and the grey and frizz terms are applied on top of it.
* **Strand direction.** The mesh carries no tangent attribute, so the
  root-to-tip direction is reconstructed from the screen-space derivatives of
  the world position and the UV.

### EyeV2

* **Procedural iris.** Radial fibres, darker crypts near the pupil and the
  wavy collarette ring are all generated in the eye's polar frame.
* **Pupil from the constant buffer.** `Extra.x` scales the pupil radius as a
  fraction of the iris radius.
* **Limbus.** A dark ring at the outer edge of the iris, strength from
  `Extra.y` and width from `Extra3.z`.
* **Wet cornea.** The specular lobe is very tight (roughness 0.16 down to
  0.035 from `Extra2.y`), the Fresnel F0 comes from the index of refraction in
  `Extra2.w`, and the wetness adds a second mirror-smooth clear coat.
* **Sclera.** Procedural veins from a ridged noise field, redness from
  `Extra3.z` concentrated at the corners of the eye.
* **Geometry note.** The eye is two submeshes that share one pipeline: a
  sclera ellipsoid and a flat iris disc in front of it, both centred on the
  eye axis and facing +Z in mesh space. The shader reconstructs the eye polar
  frame from the mesh-space normal (the sclera normal points radially out of
  the eyeball, so its XY length is the distance from the eye axis) and uses
  the disc UV, which is a polar map, for the disc itself.

### ClothV2

* **Analytic weave normal.** The warp and weft thread profiles and the
  over/under checkerboard are evaluated analytically, so the weave costs no
  texture fetch and works with the editor's white bindings.
* **Fibre fuzz.** A high frequency analytic-gradient noise tilts the micro
  normal, roughens the surface and lifts the sheen, because loose fibres
  scatter more light than a tight weave.
* **Charlie sheen.** The Estevez and Kulla sheen distribution with the
  Neubelt visibility term provides the retro-reflective rim highlight that
  makes fabric read as fabric rather than as plastic.
* **Wetness.** Wet fabric darkens, smooths out and gains a sharp water film
  highlight.
* **Thin fabric translucency.** A wrapped transmission lobe, weighted by the
  thickness in `Extra2.w` and the translucency in `Extra3.z`, lights the
  fabric from behind.

---

## Swap Checklist

The shaders are drop-in replacements, but the swap is not free: the editor
still references the legacy file names and the legacy hair parameter mapping.

1. **Compile the shaders.** The set compiles cleanly with both dxc
   (`vs_5_0` / `ps_5_0`, with and without `REHUMAN_SKINNED=1`) and with fxc,
   which is what `EditorApp::CreateShaderFromFile` calls at runtime.

   ```bat
   dxc.exe -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo out.cso src\Shaders\v22rh\SkinV2.hlsl
   dxc.exe -nologo -Ges -T ps_5_0 -E PSMain -I src\Shaders -Fo out.cso src\Shaders\v22rh\SkinV2.hlsl
   dxc.exe -nologo -Ges -T ps_5_0 -E PSMain -D REHUMAN_SKINNED=1 -I src\Shaders -Fo out.cso src\Shaders\v22rh\SkinV2.hlsl
   ```

   Note that `src\Shaders\v22rh` is a subdirectory, so the include path for
   the shared header is `../AG3DCommon.hlsli` relative to the shader file.
   The engine resolves includes relative to the shader file, so no extra
   include directory is needed.

2. **Add the file names to `EditorApp.cpp`.** The four `CreateShaderFromFile`
   calls for the ReHuman set point at `ReHumanSkin.hlsl`, `ReHumanHair.hlsl`,
   `ReHumanEye.hlsl` and `ReHumanCloth.hlsl`. Change them to
   `v22rh\SkinV2.hlsl`, `v22rh\HairV2.hlsl`, `v22rh\EyeV2.hlsl` and
   `v22rh\ClothV2.hlsl`. Keep the four skinned variants and the
   `REHUMAN_SKINNED=1` define exactly as they are.

3. **Keep the PSOs.** The pipeline states do not change. The eye and hair
   pipelines are alpha blended, the skin and cloth pipelines are opaque, and
   all of them use the shared `meshLayout` / `skinnedLayout` vertex layouts.
   The v22 shaders consume the same four vertex streams as the legacy set, so
   no input layout change is required.

4. **Keep the descriptor table bindings.** The draw code binds `t0` (white),
   `t1` (shadow map), `t2` (white) and `t3` (white). No binding change is
   required; the shaders treat the white textures as neutral.

5. **Check the hair parameter mapping.** This is the one place where the
   upload semantics differ. `EditorApp::BuildReHumanGpuMeshes` uploads hair
   `Extra = {roughness, shine, frizz, anisotropy}` and
   `Extra2 = {grey, density, strandThicknessMicrons, 0}`. `HairV2.hlsl`
   interprets `Extra.x` as roughness (matching the upload) and `Extra2.z` as
   a strand thickness in microns. If the team prefers the legacy meaning
   (`Extra.x` = root-to-tip factor), swap the two fields in the shader or in
   the upload. Either way, only one of the two readings can be live at a
   time, and the legacy combination clipped every hair fragment because a
   micron count was compared against an alpha in [0,1].

6. **Verify the face region tint.** `Extra3.w` is uploaded as 0 for skin, so
   the face tint is disabled by default. To enable it, upload a non-zero
   weight and author a face region mask into `COLOR0.a`.

7. **Run the shader matrix.** `python tools\v22\shader_matrix.py` discovers
   every entry point in `src\Shaders` recursively. The v22rh set contributes
   eight entry points (four files times two stages), and the file level
   "no entry point" report for `v22rh` disappears.

8. **Re-check the frame constant buffer.** `EditorApp::Impl::FrameCB` has a
   `viewportRect` member after `shadowParams`. The v22 shaders, like the
   legacy ones, stop at `shadowParams`; the constant buffer is larger than
   the shader declares, which is fine and is how the legacy set already works.

---

## Performance

The set targets the 33.3 ms (30 FPS) budget on RDNA 3.5 (3 TFLOPS) and
Xbox Series S (4 TFLOPS), and 60 FPS on Xbox Series X.

* **No new texture fetches.** The legacy shaders sampled five textures per
  pixel; the v22 set samples at most three, and in practice two (the albedo
  and the shadow map) because the editor binds white textures.
* **Analytic gradients instead of finite differences.** `Fbm2D4` from
  `AG3DCommon.hlsli` returns the value and the gradient of a four octave FBM
  in one evaluation. The pore relief and the weave normal each use one
  evaluation instead of the three that a central difference would need.
* **Cheaper shadow kernels.** Skin uses the same eight tap Poisson disc as
  `Terrain.hlsl` and `PropPBR.hlsl`, so the shadows match the landscape they
  fall on. Hair and cloth use a four tap kernel, which is enough for the small
  screen area they cover.
* **Distance and footprint fades.** Skin fades its pore detail between 2 m and
  8 m and cloth fades its weave between 1.5 m and 6 m, which removes the
  shimmer that a high frequency procedural pattern would otherwise cause.
  Both also fade the detail when the screen space UV footprint grows past the
  feature period. A procedural sine has no mip chain, so without that second
  fade the pores and the threads crawl at grazing angles and on a small on
  screen character.
* **Cheap lights.** The set is single directional light plus a hemisphere
  ambient, matching the rest of the engine. The ambient uses the shared
  `HemisphereAmbient` helper, so the sky and ground irradiance match the
  terrain and the props.
* **Linear HDR output.** The shaders return linear HDR and leave the
  tonemap to the post chain, matching `PropPBR.hlsl` and the scene target
  format. The post chain applies the single ACES fit from `AG3DCommon.hlsli`,
  so white surfaces roll off instead of clipping.

Estimated cost, at 1080p with a single character in frame:

| Shader | Dominant cost | Estimate |
|--------|----------------|----------|
| SkinV2 | pore FBM (1x `Fbm2D4`), freckle and mole hashes, 8 tap shadow | ~0.9 ms full screen |
| HairV2 | strand derivative frame, 4 tap shadow, three specular lobes | ~0.6 ms full screen |
| EyeV2 | iris noise, 4 tap shadow (eye is a few pixels) | ~0.05 ms full screen |
| ClothV2 | weave FBM (1x `Fbm2D4`), fuzz FBM, 4 tap shadow, Charlie sheen | ~0.8 ms full screen |

These are worst-case full-screen figures. A character normally covers a small
part of the frame, so the real cost is far lower. The set is well inside the
budget and is FSR 4 / Dynamic Resolution Scaling friendly: nothing depends on
the render resolution, and the distance fades keep the procedural detail
stable when the resolution scale changes.

---

## Files

```
src/Shaders/v22rh/
  SkinV2.hlsl     # skin: SSS, pores, wetness, face region tint
  HairV2.hlsl     # hair: Kajiya-Kay, strand AO, wet clumping
  EyeV2.hlsl      # eye: procedural iris, wet cornea, sclera
  ClothV2.hlsl    # cloth: weave, fuzz, Charlie sheen, translucency
docs/
  SHADERS_v22RH.md # this file
```

---

*End of document*

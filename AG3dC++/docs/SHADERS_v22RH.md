# AG3D ReHuman v2 Shader Set (SM 5.0, dxc no -WX, texture‑free procedural, Y‑up LH CW)

## Overview
This document describes the new ReHuman v2 shader set, which replaces the legacy ReHuman shaders (v22).  
All shaders are texture‑free, procedurally generated, and designed to fit within the 33.3 ms budget on RDNA 3.5 (3 TFLOPS) and Xbox Series S, while achieving 60 FPS on Xbox Series X.  

The shaders follow the same entry‑point conventions and constant‑buffer layout as the original ReHuman shaders, enabling seamless swapping via the `REHUMAN_SKINNED` define.

---

## Shader Files

| Shader | Purpose | Entry Points | Skinned Variant |
|--------|---------|--------------|-----------------|
| **SkinV2.hlsl** | Procedural skin with improved SSS, pore‑micro‑noise specular, wetness response, face‑region tinting, subtle blush. | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |
| **HairV2.hlsl** | Anisotropic Kajiya‑Kay + Marschner‑ish dual‑lobe specular, per‑strand AO, wet clumping, root‑to‑tip color variation. | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |
| **EyeV2.hlsl** | Procedural iris (fibers, limbal ring), wet cornea specular, subsurface sclera redness, pupil dilation via CB. | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |
| **ClothV2.hlsl** | Fabric weave micro‑normal (analytic), per‑fiber fuzz, sheen (Charlie), wetness darkening/clumping, translucency for thin fabrics. | `VSMain`, `PSMain` | `REHUMAN_SKINNED` |

---

## Constant‑Buffer Layout

All shaders share the same high‑level constant‑buffer layout, matching the original ReHuman layout:

| Buffer | Register | Description |
|--------|----------|-------------|
| **Frame** | `b0` | View‑projection matrices, camera position, sun direction/color, ambient, fog, sky, shadow parameters. |
| **Object** | `b1` | World matrix, tint, and a set of per‑object parameters (see per‑shader tables). |
| **Bones** (optional) | `b2` | Bone matrices for skinned vertices (enabled with `REHUMAN_SKINNED`). |

### Per‑Shader Object‑buffer fields

| Shader | `extra` (b1) | `extra2` (b1) | `extra3` (b1) |
|--------|--------------|---------------|---------------|
| **SkinV2** | `x` roughness, `y` subsurface, `z` oiliness, `w` microNormalScale | `x` freckles, `y` moles, `z` wrinkles, `w` poreScale | `x` subsurfaceRadius, `y` tan, `z` redness, `w` unused |
| **HairV2** | `x` rootToTip, `y` shine, `z` frizz, `w` anisotropy | `x` grey, `y` density, `z` alphaCutoff, `w` translucency | `x` cardDepthOffset, `y` windSway, `z` unused, `w` unused |
| **EyeV2** | `x` pupilScale, `y` limbalRing, `z` redness, `w` wetness | `x` caustics, `y` gloss, `z` irisDepth, `w` ior | unused |
| **ClothV2** | `x` roughness, `y` sheen, `z` anisotropy, `w` weaveScale | `x` wrinkles, `y` dirt, `z` wetness, `w` thickness | `x` fabric id, `y` unused, `z` unused, `w` unused |

---

## Feature Highlights

### SkinV2
* **Improved SSS** – wavelength‑dependent scatter profile derived from albedo RGB values; radius controlled by `extra3.x`.
* **Pore‑micro‑noise specular** – roughness is driven by `extra.x` (microNormalScale) and a noise texture (`MicroNormal`), giving a more detailed GGX distribution.
* **Wetness response** – `extra2.w` (wetness) modulates subsurface scattering and specular; wet surfaces have lower roughness and higher F0.
* **Face‑region tinting** – vertex color (`input.col`) or a UV mask (computed from UV distance from a face‑center) multiplies the final color for subtle blush.
* **Subsurface wetness** – inspired by `PhotorealWeathering`, wetness adds a translucent SSS term and reduces diffuse albedo.

### HairV2
* **Anisotropic Kajiya‑Kay + Marschner‑ish dual‑lobe** – primary specular lobe (R) and transmission lobe (TT) with a secondary reflection (TRT) that tints the secondary lobe.
* **Per‑strand AO** – density (`extra2.y`) and root‑to‑tip factor (`extra.x`) are used to compute ambient occlusion that darkens the base color.
* **Wet clumping** – `extra2.w` (wetness) darkens albedo and adds a specular streak term, simulating water‑induced clumping.
* **Root‑to‑tip color** – `extra.x` controls a gradient from darker roots to lighter tips; `extra2.x` (grey) tints the base color.

### EyeV2
* **Procedural iris** – fibers, limbal ring, crypts, collarette, and nodules are generated from UV‑based noise; pupil dilation controlled by `extra.x` (pupilScale).
* **Wet cornea** – GGX specular with a wetness factor (`extra2.w`) and a cornea roughness that scales with grazing angle.
* **Subsurface sclera redness** – `extra3.z` controls the amount of redness added to the sclera based on viewing angle.
* **Pupil dilation** – controlled via the CB field `extra.x` (pupilScale) and optionally via a time‑based factor for dynamic dilation.

### ClothV2
* **Analytic weave normal** – derived from UV‑scaled sinusoidal functions; anisotropic to follow the weave direction.
* **Per‑fiber fuzz** – fine noise applied along the strand direction to simulate fiber fuzz.
* **Sheen (Charlie)** – energy‑conserving sheen term based on view angle and anisotropy (`extra.z`), adding a retro‑reflective highlight.
* **Wetness** – `extra2.z` darkens albedo, reduces roughness, and adds a specular streak term for clumping.
* **Translucency** – thin fabrics get a back‑lit term that brightens edges when viewed at grazing angles.

---

## Performance Considerations

* All shaders are **texture‑free**; procedural noise and analytic functions replace sampled textures, reducing sampler bandwidth.
* **Branching** is minimal; conditional effects are implemented with smoothstep or step functions to stay within the 33.3 ms budget.
* **Constant‑buffer usage** is minimal – only a handful of float4 fields per shader, well within the 16‑byte per‑thread limit.
* **Skinned variant** adds a single additional CB (`Bones`) and a few extra arithmetic operations; performance impact is negligible on modern GPUs.

---

## Integration Checklist

1. **Add the new shader files** to the project under `src/Shaders/v22rh/`.
2. **Add the documentation file** `docs/SHADERS_v22RH.md`.
3. **Update the shader include paths** in the engine to reference the new files.
4. **Enable the `REHUMAN_SKINNED` define** when using skinned meshes; the shaders automatically switch entry points.
5. **Run the DXC validation** (SM 5.0, no `-WX`) to ensure zero errors and two passes.
6. **Run performance profiling** on the target hardware (RDNA 3.5, Xbox Series S) to verify the 33.3 ms budget.

---

## Validation & Testing

* **DXC validation** – run each entry point (`vs_5_0`, `ps_5_0`) with and without `REHUMAN_SKINNED`. Verify zero compilation errors and successful generation of two shader passes.
* **Perf testing** – measure frame time on RDNA 3.5 (3 TFLOPS) and Xbox Series S (4 TFLOPS). Verify that the average frame time stays ≤ 33.3 ms (≈ 30 FPS) on the lower‑tier hardware and ≤ 16.7 ms (≈ 60 FPS) on the high‑tier hardware.
* **Visual regression** – compare the new shaders against the legacy ReHuman set to ensure that skin, hair, eyes, and cloth retain their visual fidelity while gaining procedural flexibility.

---

*End of document*
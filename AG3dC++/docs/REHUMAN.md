# ReHuman

ReHuman is AG3D's parametric digital-human system: a deterministic, renderer-free
module that generates a complete character from a small descriptor — skeleton,
body/face mesh, groom-based hair, layered materials, procedural locomotion and
secondary physics — with an explicit LOD/performance budget aimed at 60 fps.

It lives in `src/Characters/ReHuman/` and is built as the `ReHuman` static
library. Nothing in the module depends on the D3D12 renderer, the editor, or the
legacy engine, so it can be used by gameplay code, tests, servers and tools.

## What is implemented

| Area | Status |
| --- | --- |
| 60-bone humanoid rig (fingers, toes, eyes, lids, jaw) | Implemented |
| Parametric body, head, face, hands, feet | Implemented (procedural) |
| Separate eyes, iris, teeth, tongue, nails | Implemented |
| Optional pelvic anatomy, always covered by clothing | Implemented |
| Clothing shells (top, bottom, shoes, underwear, jacket, accessories) | Implemented |
| Groom hair cards, eyebrows, eyelashes, facial hair | Implemented |
| Skin / eye / hair / cloth material parameters + feature mask | Implemented |
| Walk, jog, sprint, crouch, strafe, turn, jump, fall, land | Implemented (procedural) |
| Two-bone leg IK, arm/finger/jaw/eye/lid animation, blinking | Implemented |
| Hair guide dynamics + secondary motion springs | Implemented |
| 5 LOD tiers and a 60 fps budget evaluator | Implemented |
| `.rehuman` text serialisation and OBJ/MTL export | Implemented |
| Editor **ReHuman** tab that spawns the exported model | Implemented |
| HLSL shaders for skin, eyes, hair and cloth | Implemented (source only) |

## Quick start

```cpp
#include "Characters/ReHuman/ReHumanCharacter.h"

ag3d::rehuman::ReHumanCharacter character;
if (!character.BuildPreset("female", 1234u, ag3d::rehuman::LodLevel::Hero)) {
    // handle failure
}

ag3d::rehuman::ReHumanAnimInput input;
input.forward = 1.0f;       // WASD forward axis
input.right = 0.0f;
input.sprint = false;
input.crouch = false;
input.speed = 4.0f;         // metres/second

const ag3d::rehuman::ReHumanPose pose =
    character.Update(1.0f / 60.0f, input);
```

`ReHumanPose` contains a local-space rotation/translation per bone plus
`rootMotion`, `blink`, `breathing`, `jawOpen`, `hairSway` and `clothFlutter`.
Skinning matrices are built from the rest skeleton and the pose.

## Descriptor

`ReHumanDescriptor` is plain, serialisable data. Every field is sanitised by
`Sanitize()` before generation.

- Identity: `sex`, `ageYears`/`ageBand`, `ancestry`, `build`, `faceShape`.
- Body: height, weight, muscle, fat, shoulder/hip/waist scales, limb lengths,
  bust/glute/belly.
- Face: ~20 normalised `-1..1` controls (jaw, chin, cheekbones, brow, nose, lips,
  eyes, ears, asymmetry).
- Skin: albedo, roughness, oiliness, subsurface colour/strength, pores,
  micro-normal, freckles, moles, wrinkles, tan, redness.
- Eyes: iris colour, pupil scale, limbal ring, sclera redness, wetness,
  caustics, gloss.
- Hair: style, colour, length, density, strand thickness, frizz, shine, grey,
  recession, facial hair, eyebrows.
- Clothing: outfit, colours, fabrics, sleeve/trouser length, fit, wrinkles,
  dirt, wetness, jacket/glasses/hat/watch.
- `anatomy`: `None`, `Basic`, or `Full`. Full anatomical forms are generated
  under the clothing shell and are not exposed by the default outfit.

Presets: `male`, `female`, `athlete_male`, `athlete_female`, `senior_male`,
`senior_female`, `street_female`, `business_male`.

## Rig

`ReHumanSkeleton` builds a 60-bone rest pose:

- Root, hips, three spine bones, neck, head, jaw.
- Two eyes, four eyelids.
- Clavicle/upper arm/lower arm/hand per side.
- Thumb, index, middle, ring and pinky chains (3 bones each) per side.
- Upper leg/lower leg/foot/toe per side.

The rest pose uses identity bone rotations, which keeps procedural animation and
analytic two-bone IK simple and deterministic.

## Mesh and groom

`ReHumanMeshGenerator` produces lofted limbs, an ellipsoid head deformed by the
face controls, separate eye/iris/teeth/tongue/nail submeshes, optional pelvic
anatomy and clothing shells. Vertices carry up to four skin weights, normals,
tangents, UVs and a material colour.

`ReHumanGroom` generates guide strands and ribbon cards for scalp hair,
eyebrows, eyelashes and facial hair. Card/guide counts scale with LOD; the guide
strands are the input to `ReHumanHairDynamics`, so rendering and simulation
agree on the silhouette.

## Animation

`ReHumanAnimator` selects a state from movement input and produces a full pose
each frame:

- Idle, walk, jog, sprint, crouch idle/walk, strafe, turn in place.
- Jump, fall and landing recovery.
- Gait phase drives hip bob, weight shift, spine lean/twist and arm swing.
- Feet are solved with analytic two-bone IK and planted on the ground.
- Head/neck look-at, eye rotation, eyelid blinking, jaw speech and articulated
  fingers.

`BakeClip(state, duration, fps)` produces a deterministic clip for export or for
driving the engine's animation assets.

The animator is intentionally independent of `PlayerController`: feed it the
same WASD/sprint/crouch/jump intent the player controller already produces.

## LOD and 60 fps budget

| Tier | Distance | Hair cards | Hair sim | Cloth sim | Face/IK | Est. ms |
| --- | --- | --- | --- | --- | --- | --- |
| Cinematic | ≤ 6 m | 4200 | yes | yes | yes | 2.40 |
| Hero | ≤ 25 m | 1200 | yes | yes | yes | 0.90 |
| Gameplay | ≤ 60 m | 260 | yes | no | yes | 0.28 |
| Background | ≤ 140 m | 90 | no | no | no | 0.08 |
| Proxy | > 140 m | 0 | no | no | no | 0.02 |

`SelectLod(distance, screenCoverage, cinematicMode)` picks a tier.
`EvaluateBudget(characterCount, desiredLod)` downgrades the tier until the frame
budget is met or the proxy tier is reached. The estimates are CPU-side planning
numbers, not a measured GPU profile; always validate on target hardware.

## Serialisation and export

```cpp
character.Save("hero.rehuman");
character.Load("hero.rehuman");
character.ExportObj("assets/Models/hero.obj");
```

`.rehuman` is a versioned `key=value` text format. `ExportObj` writes OBJ + MTL
and includes per-vertex skin weights as comments. Faces use plain vertex indices
so the engine's simple OBJ importer can load the result.

## Editor

The **ReHuman** tab in the right panel lets you pick a preset, edit identity,
body, face, skin, eyes, hair, clothing and anatomy, choose a LOD, inspect the
generated statistics, save `.rehuman`, and **Create in scene**. Creating exports
the character to `assets/Models/` and spawns it through the normal
`AddModelEntity` path.

## Shaders

`src/Shaders/ReHumanSkin.hlsl`, `ReHumanEye.hlsl`, `ReHumanHair.hlsl` and
`ReHumanCloth.hlsl` implement:

- Skin: wrapped diffuse + forward-scatter SSS approximation, GGX specular,
  micro-pores, freckles/moles, wrinkle darkening, tan/redness.
- Eyes: parallax iris, limbal ring, pupil dilation, procedural veins, corneal
  highlight and a cheap caustic ring.
- Hair: Kajiya-Kay dual-lobe anisotropy, root-to-tip gradient, grey coverage,
  frizz, forward translucency and alpha-tested cards.
- Cloth: weave normals, sheen, anisotropic specular, wrinkle folds, dirt and
  wetness.

They follow the existing `Frame` (b0) / `Object` (b1) constant layout and the
`Albedo`/`ShadowMap`/`LinearSampler`/`ShadowSampler` bindings. Skinned variants
are enabled with `REHUMAN_SKINNED` and a `Bones` buffer at b2. All four compile
with `fxc` for `vs_5_0`/`ps_5_0` in both plain and `REHUMAN_SKINNED` variants;
they are not yet bound to a render pipeline.

## Build and test

```powershell
cmake -S F:\AG3D\AG3dC++ -B F:\AG3D\AG3dC++\build -G "Visual Studio 18 2026"
cmake --build F:\AG3D\AG3dC++\build --config Release --target rehuman_tests
F:\AG3D\AG3dC++\build\Release\rehuman_tests.exe
```

The tests cover descriptor clamping/metrics, the full skeleton, mesh validation
at every LOD, groom validation, animation state transitions and baking,
serialisation round-trips, OBJ/MTL export, LOD budgeting, physics stability and
material feature flags.

## Honest limitations

This is a complete engine-side foundation, not a shipped MetaHuman asset pack.
The procedural mesh is a plausible humanoid with correct proportions, rig,
weights, materials and animation, but it does **not** match the sculpted
detail, pore-level scan data or strand-level hair of Epic's MetaHumans. To reach
that visual bar you still need:

1. **High-resolution sculpts / scan meshes** for the body and face, plus a
   displacement/normal pipeline. The procedural head is an ellipsoid deformed by
   controls, not a multi-million-triangle scan.
2. **Photoreal texture sets** (albedo, normal, roughness, SSS, cavity, flow maps)
   authored in Substance/ZBrush or captured from scans. The shaders expect these
   textures; the module only supplies parameters and procedural fallbacks.
3. **Strand hair** (groom assets) or a strand renderer. ReHuman generates guide
   strands and cards; it does not author a full millions-of-strands groom.
4. **Skinned rendering in the engine.** The HLSL sources and skin-weight data are
   ready, but the current D3D12 editor path renders static meshes. Wiring a
   skinned vertex format, bone palette upload and a skinned PSO is required to
   see the rig animate in-editor.
5. **Measured performance.** The LOD estimates are planning budgets. Profile on
   the target GPU/CPU; 60 fps for a crowd depends on the renderer and the number
   of simulated characters.
6. **Cloth/hair collision fidelity.** Secondary motion uses guide strands and
   sphere colliders, not a full cloth solver or per-strand collision.
7. **Legal/ethical use.** "MetaHuman-class" here means the feature set and
   pipeline shape. Do not ship ripped Epic assets; use licensed scans or your own
   captures.

## File map

```
src/Characters/ReHuman/
  ReHumanTypes.h/.cpp       descriptor, metrics, presets, enum strings
  ReHumanSkeleton.h/.cpp    60-bone rig, bind matrices, bone queries
  ReHumanMesh.h/.cpp        body/face/clothing mesh generation
  ReHumanGroom.h/.cpp       guide strands, hair/eyebrow/lash/facial cards
  ReHumanMaterials.h/.cpp   skin/eye/hair/cloth parameters, feature mask
  ReHumanAnimator.h/.cpp    locomotion states, gait, IK, face, clip baking
  ReHumanPhysics.h/.cpp     hair dynamics and secondary motion springs
  ReHumanLod.h/.cpp         LOD tiers, selection, 60 fps budget
  ReHumanSerializer.h/.cpp  .rehuman save/load, OBJ/MTL export
  ReHumanCharacter.h/.cpp   facade that owns and rebuilds everything
src/Editor/Tools/ReHumanPanel.h/.cpp
src/Shaders/ReHumanSkin.hlsl
src/Shaders/ReHumanEye.hlsl
src/Shaders/ReHumanHair.hlsl
src/Shaders/ReHumanCloth.hlsl
ReHuman_tests.cpp
```

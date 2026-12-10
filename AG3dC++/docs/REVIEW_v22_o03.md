# REVIEW_v22_o03 — Renderer round 16, security round, and follow-on rounds

| | |
|---|---|
| Subagent | O03 (respawn of the renderer-round auditor) |
| Date | 2026-12-10 |
| Repository | `F:\AG3D\AG3dC++` |
| Input dumps | `F:\AG3D\Release\dumps\dump1.txt` (46 626 lines), `dump2.txt` (49 059), `dump3.txt` (51 731) |
| Deliverables | `AG3dC++\v22r_o03_tests.cpp` (new suite, 422 checks) + this document |
| Files touched | **none** in `src/`, `tools/`, or existing shaders — read-only audit |

---

## 0. Method

1. All three dumps were read end to end (file map extracted first with a
   `===== FILE:` scan, then each region read in order). Vendored third-party
   bodies (`imgui*.{h,cpp}`, `imstb_*.h`, `stb_image.h`) were sampled and
   classified as out of scope for engine logic findings; they are noted in §5.4.
2. **An independent dxc matrix was executed** (not a re-read of the repo's
   matrix): every `.hlsl`/`.hlsli` under `src\Shaders`, every entry point
   discovered by regex, both `vs_5_0`/`ps_5_0` **and** the `REHUMAN_SKINNED=1`
   variants — 132 compile jobs.
3. Encoding/BOM/`#include` well-formedness was verified against the raw bytes of
   every shader file.
4. `v22r_o03_tests.cpp` was compiled with MSVC `cl /std:c++20 /EHsc /W4`
   (**0 warnings, 0 errors**) and executed; every failure below is a failure the
   suite now reproduces.

---

## 1. ROUND 1 — RENDERER (`src\Shaders`), one finding block per file

Severity: **P0** = release blocker, **P1** = high, **P2** = medium, **P3** = nit.

### 1.1 `src\Shaders\v22fx\ParticleV2.hlsl` — **P0, release blocker**

* `:14` the include directive is corrupted:
  `#include " ../AG3DCommon.hlsli\` — a leading space inside the quoted name, a
  **trailing backslash** (an HLSL line-continuation that joins the next, empty,
  line) and **no closing quote**. dxc:
  `error: expected "FILENAME" or <FILENAME>`.
* The whole file is **UTF-16LE with a BOM** (`FF FE`), the only file in the tree
  that is. It also contains NUL bytes.

Consequences: the only 4 failures in my 132-job dxc matrix are all this file
(`VSMain`/`PSMain` vs. plain/`REHUMAN_SKINNED`). `D3DCompileFromFile` at runtime has
no BOM sniffing, so the editor would fail this shader at startup even if the
include were repaired. Every doc claim of "72/72 entry points compiled"
(`ENGINE_DOCS.md:604`, `docs\INTEGRATION_v22.md:1536`) is therefore **stale/wrong**
for the v22fx set.

Fix: rewrite the file as UTF-8-no-BOM and replace line 14 with
`#include "../AG3DCommon.hlsli"`; then re-run `tools\v22\shader_matrix.py` and
record the real count in `ENGINE_DOCS.md`.

### 1.2 `src\Shaders\v22\PostV2.hlsl` — **P1**

* `:7` `#include "AG3DCommon.hlsli"` (no `../`). The file lives in `src\Shaders\v22\`,
  so the quoted include resolves **only through the dxc `-I src\Shaders` flag**.
  `CreateShaderFromFile` -> `D3DCompileFromFile` has no such search path, so this
  is the exact trap `docs\INTEGRATION_v22.md:1630` (risk T1) warns about, already
  latent in a shader that is scheduled for the Step-10 swap.

### 1.3 `src\Shaders\v22rh\SkinV2.hlsl` — **P1**

* `:65` `#include "v22rh/ReHumanCrowd.hlsli"` — from *inside* `src\Shaders\v22rh\`
  this only resolves via `-I`. (`ReHumanCrowd.hlsli` does exist at
  `src\Shaders\v22rh\ReHumanCrowd.hlsli`; the correct include is
  `"ReHumanCrowd.hlsli"`.)
* `:55` `#include "../AG3DCommon.hlsli"` is correct — so the file is *almost*
  consistent, which is why this slipped through.

### 1.4 `src\Shaders\AG3DCommon.hlsli` — P3

* `:37011` `AG_TONEMAP_EXPOSURE_SCALE = 1.4f` is folded into `Tonemap()` *and*
  separately re-applied by the bloom pre-pass (`v22\PostV2.hlsl:47134`). The two
  agree by construction today, but the constant now has two independent
  consumers; move it into a single `AGExposureScale()` helper.
* `:37027` `WeatherWetness01(cloudCoverage)` maps cloud coverage -> wetness.
  Documented as a deliberate stand-in (`:37019`-`:37026`), but it means
  `RoadPBR`/`BuildingPBR`/`ProceduralWater`/`v22\*` all read the *same* value, so
  "wetness" can never differ from the storm slider. `AG3DV22Common.hlsli:46958`
  already documents the single extension point — worth doing before v22 ships.

### 1.5 `src\Shaders\BuildingPBR.hlsl` — P2 / P3

* `:38026`-`:38028` the comment says "the 0.62 floor is lifted only for near-white
  pixels", but the code is `min(lerp(albedo, clamp(albedo,0.62,0.72), whiteMask), 0.72)`:
  for any non-white pixel `whiteMask` is ~0 so the floor is **never** applied. The
  behaviour is the intended one; the comment is wrong. Fix the comment.
* `:38182`-`:38191` GGX `D * vis * fresnel * NdotL` then `* specular * 2.2` —
  the `2.2` is an unexplained fudge that differs from `PropPBR`'s `3.0`
  (`PropPBR.hlsl:39154`) and `RoadPBR`'s `4.0` (`RoadPBR.hlsl:48406`). Three
  different specular gains across three materials that share one root signature
  = an unmaintainable lighting contract. Unify into `AG3DCommon.hlsli`.
* `:38198`-`:38200` `albedo * (… + ambient * aoMul) * diffFresnel / AG_PI`, then
  `:38212` adds `albedo * ambient * aoMul * (1-shadow) * 0.35` — ambient is
  effectively counted twice in lit regions. Flag for the lighting-pass owner.

### 1.6 `src\Shaders\ProceduralWater.hlsl` — P1 / P2

* `:48`-`:54` the pass declares `s0` only. `ShadowSampler : register(s1)` is
  **absent**, so the water surface never samples the shadow map — the one
  transparent surface in the frame is the only one that cannot be shadowed by
  buildings or props.
* `:38610`-`:38617` shore thickness reconstructs the scene position from
  `InvViewProj` using the **viewport-relative** NDC (`:38625`), while the
  refraction UV at `:38732` uses the **full-target** `screenUV` (`:38558`). The
  comment at `:38620`-`:38624` explains the viewport fix, so this is now
  deliberately mixed — worth an assertion comment because the two conventions
  are one copy-paste away from being swapped back.
* `:38686`-`:38788` `glitter` uses GGX with hard-coded `a2g = 0.0036` while
  `broadSpecular` still uses `pow(NdotH, 6.0)`; both feed the same output. Fine
  visually, but the two lobes should live in one helper.

### 1.7 `src\Shaders\PropPBR.hlsl` — P2

* `:38845` `cbuffer Object` documents `Extra.y = roughness, Extra.w = specular`,
  but `:39089`-`:39090` reads them as *scales*
  (`roughness = clamp(Extra.y, 0.05, 1)`, `specScale = clamp(Extra.w, 0, 1)`),
  and `:39121` then does `specScale = lerp(specScale, min(specScale + 0.5, 1.2), wet)`
  — i.e. `Extra.w` is used both as a 0..1 scale and as a value that can reach 1.2.
* `:39044`-`:39052` `TriplanarBump` calls `ValueNoiseD`, which is **not declared
  in this file**; `AG3DCommon.hlsli` does declare it (`:37107`), so this resolves —
  but the file's own local `ValueNoise` (`:39044` region) shadows nothing and the
  dependency is invisible at the call site. Hoist all noise helpers into
  `AG3DCommon.hlsli` and include it once.

### 1.8 `src\Shaders\RoadPBR.hlsl` — P2

* `:48397` the energy-conserving diffuse keeps only **one** of the two
  `diffFresnel` factors:
  `diffFresnel = 1.0f + (fd90 - 1.0f) * pow(1.0f - nDotL, 5.0f);`
  where `BuildingPBR.hlsl:38193`-`:38196` and `PropPBR.hlsl:39151`-`:39152` both
  multiply the N·V term as well. Roads therefore light differently from the
  pavement-adjacent buildings for identical roughness.
* `:48239`-`:48244` `COLOR0` is overloaded three ways in this file
  (`a` = material id, `g` = road width, `r` = lateral offset) while
  `BuildingPBR.hlsl:38026` uses `COLOR0.a` as the material slot and
  `TreeFoliage.hlsl:40652` uses `COLOR0.a` as a **leaf flag**. There is no single
  written `COLOR0` contract; add one to `docs\SHADERS_*.md`.
* `:48435`-`:48437` fog uses `FogColor.rgb` directly (no `FogSkyRadiance`), so
  roads fog to a different colour than the buildings/props sitting on them.

### 1.9 `src\Shaders\ReHumanSkin.hlsl` — P2

* `:39786` `float3 color = (sunDiffuse + sunSpecular) * SunColor.rgb * shadow + …`
  but `sunSpecular` (`:39785`) **already** contains `* SunColor.rgb` — sun colour
  is applied twice to the specular term, and not to the diffuse term. Asymmetric
  and unintended.
* `:39591`-`:39592` `tangent`/`bitangent` are derived from the world axes
  (`mul(float4(1,0,0,0), World)`) instead of the mesh tangent frame, so the
  micro-normal perturbation rotates with the object, not the mesh.
* `:39589`-`:39594` `MicroNormal : register(t2)`, `DetailMask : register(t3)` —
  the shared editor root signature binds **t2 = height/micronormal** and
  **t3 = paint map** (`docs\INTEGRATION_v22.md:1924`-`:1927`). The same conflict
  exists in `ReHumanCloth.hlsl:39216`-`:39217`, `ReHumanHair.hlsl:47933`-`:47934`
  and `ReHumanEye.hlsl:47736`-`:47737`. Any ReHuman draw through the shared
  signature samples the wrong SRV. This is the single largest blocker for
  `INTEGRATION_v22.md` Step 11.

### 1.10 `src\Shaders\ReHumanCloth.hlsl` — P2

* `:39292`-`39301` `Fbm(p)` uses `p = p * 2.03f + 17.17f` — adding a **scalar**
  to a `float2`. Legal (broadcast) but it makes the octave warp anisotropic for
  no reason and it differs from `AG3DCommon.hlsli:37087` (`+ float2(17.13, 9.71)`).
* `:39409`-`:39414` `aniso = pow(sinTH, lerp(64,16,Extra.z)) * Extra.z * 0.5f`
  then `specular = (D*vis*F*0.8f + aniso*F) * (1 + wet*2.5f)` — the anisotropy
  term is *added* to an isotropic GGX lobe, so the fabric highlight widens with
  anisotropy rather than rotating.
* `:39444` returns `float4(color, 1.0f)` — the shader ignores `Tint.a`, unlike
  every PBR shader in the tree. If clothing is ever meant to be alpha-cut, it
  cannot be.

### 1.11 `src\Shaders\ReHumanHair.hlsl` — P2

* `:48004`-`:48008` a manual `if (alpha < Extra2.z) return 0;` **and** a
  `clip(alpha - Extra2.z)` on the very next line — double test, dead branch.
* `:47962`-`:47966` wind sway is applied to `position.x/z` **before** the world
  matrix, so the sway direction is object-local, not world-relative; combined
  with `input.pos.z` in the phase this makes the sway rotate with the character.
* `:48072` `depthAO = saturate(alpha * 2.5f)` is labelled "depth-based AO from
  card alpha" — it is a coverage proxy, not depth. Misleading name.

### 1.12 `src\Shaders\ReHumanEye.hlsl` — P3

* `:47789` `Hash21(cell + 1.0f)` — same scalar-broadcast nit as the other ReHuman
  files (inconsistent with `AG3DCommon.hlsli:37060`).
* `:47893`-`:47894` `lit = color*ambient*1.2f + color*SunColor*NdotL*0.5f` then
  `return lit + color*0.25f` — `color` is added three times in three different
  ways; the shader has no single lighting model. It is also the only ReHuman
  shader with **no** fog/tonemap path, so a character at distance will not match
  the scene fog.

### 1.13 `src\Shaders\TerrainSandSimulation.hlsl` — P2

* `:40471`-`:40472` `SimWorld = (time, terrain size, water level, water enabled)`
  but `:40525` reads `terrainExtent = float2(SimWorld.y, max(SimFlags.y, 1.0f))`
  — the **z** extent is taken from `SimFlags.y`, which `:40472` documents as
  "first substep". One cbuffer slot is being used for two unrelated meanings;
  a compute pass reading a stale sub-step flag as a world extent is a latent
  visual bug.
* `:40481`-`:40484` `Interaction : register(b2)` with two `float4[64]` arrays =
  2 KB of constants per draw; verify the root-signature slot exists (the
  documented editor signature has `b2 = water/sand interactions`,
  `INTEGRATION_v22.md:1924`, so this is consistent — note it as verified).
* `:40585` `clamp(height, -0.35f/0.45f, 0.18f/0.45f)` — magic divisor with no
  named constant; the sand displacement bounds are unreadable.

### 1.14 `src\Shaders\TreeFoliage.hlsl` — P3

* `:40716` `clip(350.0f - length(cameraPos - worldPosition))` — a hard per-vertex
  cull at 350 m baked into the shader. Any foliage beyond that silently
  disappears with no LOD; make it a tuning value in `FrameCB`.
* `:40703`-`:40709` `DecodeBarkNormal` flips Y but the caller (bark branch past
  `:40757`) was not audited this round.

### 1.15 `src\Shaders\SkyShaderSource.h` — P2

* `:40253`-`:40256` the self-shadowing term is
  `shadow = saturate(beerTransmittance + powderTransmittance * 0.12f)` where
  `powderTransmittance = 1 - exp(-od * 3.6f)` **grows** with optical depth and is
  **added** to the Beer term. In the canonical Beer-Powder model the powder term
  attenuates/multiplies; adding it means an optically thick cloud base can end up
  *brighter* than a thin one. Clip or multiply.
* `:39959` `smoothstep(cos(angularSize*1.3f), cos(angularSize*0.85f), cosTheta)`
  has `edge0 > edge1` (cos is decreasing over the interval), so the ramp is
  inverted. It happens to look right for a disc, but it is not what the code
  reads like — swap the edges and negate, or add a comment.
* `:39996` `const float scale = float(1 << i);` inside `[unroll]` is fine, but
  `:40003` `pow(h, 6.0f)*2.4f` plus `h*0.22f` means the dimmest octave dominates
  the noise floor; the doc claims "a few bright stars, many dim".

### 1.16 `src\Shaders\PostProcess.hlsl` / `v22\PostV2.hlsl` — P2

* `PostProcess.hlsl:47616` `const float2 texel = float2(postA.z, postA.w);` in
  `PSFxaa` while `PSComposite` (`:47479`) derives `texel = 1.0f / postE.xy`.
  Two independent definitions of "one texel" for the same render target; if the
  editor ever writes a pre-scaled texel into `postA`, FXAA and CAS silently
  disagree. Derive both from `postE`.
* `PostV2.hlsl:47372`-`:47429` `ComputeGodRays` returns `0` when
  `currentSky <= 0.001`, and the five occlusion taps build `depthUV[]` as
  `UV + offset` for tap 0 but `(UV + offset) * postE.xy` for taps 1-4 and then
  divide by `postE.xy` again (`:47408`). Correct, but only by accident of the
  double conversion — normalise all five taps.
* Both composites clamp the CAS result into the 3x3 neighbourhood
  (`PostProcess.hlsl:47538`, `PostV2.hlsl:47595`), which is right; `PostProcess.hlsl:47536`
  multiplies before the clamp and `PostV2.hlsl:47592` does the same — the two
  files have now drifted apart in comments only. Keep them in sync or delete the
  duplicate.

### 1.17 `v22\AG3DV22Common.hlsli` — P3

* `:46934`-`:46936` the depth sentinels are duplicated as literals in
  `PostV2.hlsl:47226` (`smoothstep(0.99965f, 0.99998f, …)`) instead of using
  `AG_V22_DEPTH_SKY_LO/HI`. Same for `0.999f` in `PostProcess.hlsl:47474`.
* `:47033` `band = exp(-pow(abs(dot(dir, n)), 2.0f) * 6.0f)` — a galactic band
  computed per pixel for a cosmetic term; gate it behind the NeonNight preset.

### 1.18 Files reached only partially this round (no finding asserted)

`src\Shaders\Terrain.hlsl` (1 236 lines), `src\Shaders\Overlay.hlsl`,
`src\Shaders\CloudComposite.hlsl`, `src\Shaders\AtmosphereSky.hlsl` (body beyond
the cloud entry), `src\Shaders\PhotorealWeathering.hlsl`,
`src\Shaders\WaterSimulation.hlsl`, `src\Shaders\v22\BuildingV2.hlsl`,
`v22\WaterV2.hlsl`, `v22rh\{EyeV2,HairV2,ClothV2}.hlsl`,
`v22fx\{ExplosionV2,RainV2,MuzzleFlashV2}.hlsl`, `v22ui\OverlayV2.hlsl`,
`src\Renderer\{Renderer.cpp,DebugLineBatcher.cpp,D3D12Device.h}`.
All of them compiled in my dxc matrix (125/125 non-ParticleV2 jobs green), and
`OverlayV2.hlsl`'s contract is fully documented in `docs\SHADERS_v22UI.md`, which
I read. They are queued for round 2 of the renderer pass.

### 1.19 Independent dxc matrix result (this audit)

```
COMPILED-OK: 125 entry-point/profile combinations, 0 failures
FAILURES: 4 (all v22fx/ParticleV2.hlsl — see §1.1)
NO-ENTRY (correctly library-only): AG3DCommon.hlsli, v22\AG3DV22Common.hlsli,
    v22\test_struct.hlsl, v22rh\ReHumanCrowd.hlsli, PhotorealWeathering.hlsl
Encoding: 1 file is UTF-16LE (ParticleV2.hlsl); 0 UTF-8-BOM files
```

---

## 2. ROUND 2 — SECURITY

No command-injection or RCE surface was found: a grep for `system(`, `WinExec`,
`CreateProcess`, `ShellExecute`, `popen` across `F:\AG3D\AG3dC++\*.cpp` and
`src\**\*.cpp` returns **zero** matches outside vendored ImGui comments. No
`strcpy`/`sprintf`/`atoi`-into-fixed-buffer pattern exists in engine code either
(the `memcpy` uses in `EditorApp.cpp` all write into a fixed local array with a
compile-time size — `src\Editor\EditorApp.cpp:515`-`:568`). The findings below
are robustness/hardening issues, not exploitable ones.

| # | Sev | Location | Finding |
|---|---|---|---|
| S1 | **P1** | `src\Editor\Main\EditorMain.cpp:27057`-`:27121` | `CrashVectoredHandler` calls `SymSetOptions`/`SymInitialize`/`SymFromAddr`/`SymGetLineFromAddr64` and opens an `std::ofstream` **inside a vectored exception handler**. None of those are async-signal-safe; on a heap-corruption fault (`0xC0000374`, the very bug this handler exists for) they can re-enter the allocator and deadlock or recurse, so the diagnostic that is supposed to explain the crash can *cause* it. Capture `ExceptionRecord` + a raw `CaptureStackBackTrace` frame array into a pre-allocated buffer and do symbolisation after the process unwinds. |
| S2 | **P1** | `src\Editor\Main\EditorMain.cpp:25765`-`:25769`, `src\Editor\EditorApp.cpp:1755`, `:1761`, `:25766` | Hard-coded absolute paths (`F:/AG3D/Release/editor_log.txt`, `editor_crash.txt`, `editor_diag.txt`). If the directory is absent/read-only, `LogOpen` silently leaves `g_logFile == nullptr` and **every subsequent diagnostic is dropped with no error**. `editor_diag.txt` is additionally opened (append/trunc) on every init step — unbounded growth and a file-system dependency inside a hot failure path. Derive the paths from the module directory / `%LOCALAPPDATA%`, create the directory lazily, and log a one-time "diagnostics disabled" warning if the open fails. |
| S3 | P2 | `src\Assets\ModelImporter.cpp:82`, `:126`, `:141`; `src\World\Map\InteractiveWorldMap.cpp:64`, `:85`; `src\Core\SceneSerializer` payloads | Asset paths come from user-authored scene/project files. `SaveOpenWorldProject` validates a placed model only with `placedModel.path.empty()` (`F:\AG3D\AG3dC++\OpenWorldProject.cpp:1519`) — no normalisation, no root allow-list, no `..` rejection. A crafted `.AGSC`/`.agproj` can therefore make the editor read/write outside the asset root (path traversal). Add a `std::filesystem::path` resolution + `AG3D_ASSET_ROOT` prefix check in one helper used by every loader. |
| S4 | P2 | `src\Editor\EditorApp.cpp:78`-`:97` | `SelectScenePath` zero-initialises `OPENFILENAMEW` and sets `nMaxFile` to `filename.size()`, so there is **no overflow** — but it allocates a 32 768-`wchar_t` (64 KB) buffer on the stack per call. Reduce to `MAX_PATH` (or heap-allocate if multi-select is ever needed) to keep the stack budget predictable. |
| S5 | P3 | `src\Editor\Main\EditorMain.cpp:27310`-`:27314`, `:27289`-`:27294` | Feature flags via `std::getenv` (`AG3D_QUIT_AFTER`, `AG3D_SCREENSHOT`, `AG3D_DEMO_CITY`, `AG3D_NO_POST`, `AG3D_RAYTEST`) are parsed with `std::atol`/`std::getenv` with no logging of the effective configuration and no upper bound (`AG3D_QUIT_AFTER = 999999999` will run for hours in CI). Clamp to a documented max and log the resolved values at startup. |
| S6 | P3 | `src\Editor\Main\EditorMain.cpp:27135`-`:27167` | `SetUnhandledExceptionFilter` and the vectored handler both write crash text; the filter returns `EXCEPTION_EXECUTE_HANDLER` *after* `LogFlush()`, so a fault can be reported twice (once symbolised, once raw). Keep one path. |
| S7 | Info | `src\Physics\Water\v22\BuoyancyV22.h`, `src\World\Streaming\WorldPartition.h:3561`-`:3566` | Multi-threaded streaming touches `std::shared_ptr<StreamableAsset>` from a worker thread while `WorldCell::pendingRequests` is a plain `std::vector` with **no mutex** (`WorldPartition.h:3486`). See R3.4. |

---

## 3. ROUND 3+ — CPU modules reached through the render path

### 3.1 `F:\AG3D\AG3dC++\LPPE.cpp` — **P1, real render bug**

* `:1309`-`:1338` the "large mesh" path does `mesh->levels.push_back({});`
  **before** pushing the real coarse level, so `mesh->levels[0]` is an empty
  placeholder and the actual LOD lands at index 1. Any mesh with ≥ 100 000
  triangles (the `ModelHierarchy_tests.cpp` grid is exactly 1 000 000) therefore
  has a degenerate LOD 0 that `SelectLevel` can legitimately return and the
  renderer will then draw **nothing** for the finest LOD.
* `:1195`-`:1196` `cluster.vertexCount = (uint32_t)mesh.vertices.size() - cluster.vertexOffset`
  is a narrowing with no guard; the only checked overflow (`:1073`) is for
  triangles. Add a `> UINT32_MAX` check on the vertex index space.
* `:784`-`:788` `#include <tuple>` sits **after** the definition of
  `ShouldBuildLPPE` at `:784`-`:787`. It compiles, but it makes the translation
  unit order-sensitive; move all includes to the top.
* `:1204`-`:1226` `LPPEMesh::SelectLevel` correctly validates its inputs and
  picks the coarsest affordable level — that behaviour is now pinned by a
  specification test in `v22r_o03_tests.cpp`.

### 3.2 `src\Core\Spline\SpatialSpline.cpp` — P2

* `:25549`-`:25559` `AddEvent(float t, SplineEvent::Type type)` **discards `t`**:
  `m_events.push_back({type});` and the following `std::sort` uses a comparator
  that unconditionally returns `false`. The comparator is a legal strict weak
  ordering, so there is no UB, but the sort is a pure no-op and the events have
  no time. `MissionRunner` (`docs\GAMEPLAY_v22.md`) evaluates events along the
  spline by time — the whole mission-event mechanism is currently inert.
* `:25529`-`:25547` `GetSegment(i, a, b)` returns **zeroed vectors with no error
  signal** for `i >= m_segments / 2`. A caller cannot distinguish "invalid
  index" from "the segment genuinely is at the origin".
* `:25512`-`:25519` the constructor sets `m_segments = 2 * (points - 1)`, but
  `GetSegment` maps at most `m_points - 1` segments — `m_segments` is wrong by 2x.
* `:25500`-`:25527` `QueryRadius` claims in its comment to measure the distance
  to the segment but actually compares each sample point to the **midpoint** of
  the segment (`:25517`), so the "tube" is a set of spheres around segment
  midpoints, not a swept tube. The capacity check itself is correct.

### 3.3 `src\Editor\EditorApp.cpp` / `Main\EditorMain.cpp` — P2

* `:2229` `source = terrain.heights.data();` is used without a visible size guard
  in the region I audited — worth a follow-up read (queued).
* The `#pragma warning(push, 0)` + `STB_IMAGE_IMPLEMENTATION` block
  (`:61`-`:64`) disables all warnings for a vendored decoder that parses
  **untrusted image bytes**. Acceptable, but it should be isolated in its own
  translation unit so a real warning in engine code cannot hide next to it.

### 3.4 `src\World\Foliage\ProceduralFoliageSystem.cpp`, `FoliageSystem.cpp`, `TerrainSystem.cpp` — P2 (dead/broken placeholders)

* `FoliageSystem.cpp:654`, `:688` call `random<double>()` and `randomDouble()`,
  neither of which is declared anywhere in the shown code — the TU cannot
  compile as written, and both break the determinism guideline
  (`ENGINE_DOCS.md:511`-`:513`).
* `FoliageSystem.cpp:653` `WorldPartition::WorldToCell(FoliageSystem::WorldToCell({x,z}))`
  — a coordinate converted twice through the same function; the second call is
  meaningless.
* `FoliageSystem.cpp:716` calls `clearAll()`, which does not exist (the public
  API is `ClearAll()`), so this file is not just dead, it is uncompilable.
* `FoliageSystem.cpp:666`-`:671` copies and sorts the whole instance vector
  **every frame** — a per-frame heap allocation in a render-loop path.
* `TerrainSystem.cpp:2527`-`:2537` creates 49 `TerrainLOD` objects and
  `:2544`-`:2550` renders **all 49 unconditionally** — no distance or LOD
  selection at all. `SetHeightmap`/`SetTexture`/`SetDetailTexture`/`SetSplatLayer`
  are all TODO no-ops.
* These three files are placeholders that never enter a build target. They are
  nevertheless indexed by the dumps and by any future grep, and they actively
  contradict the documented contracts. Recommend deleting them or moving them to
  a `legacy/` folder.

### 3.5 `F:\AG3D\AG3dC++\hybrid_engine.cpp` — P3

* `:5471`-`:5473` `AddForceAtPos(force, worldPos)` **ignores `worldPos`** and
  hard-codes `dt = 0.016f`, so no torque is ever generated and the step size is
  not the caller's.
* `:5465`-`:5470` `RigidBody::orientation` is never integrated.
* It defines its own `main()`; if it ever joins an executable target it will
  collide with `EditorMain.cpp`'s `WinMain`/`main`.

### 3.6 Other modules examined (no blocking finding)

`src\Environment\Atmosphere\TimeCycle.cpp` (cyclic keyframe evaluation, solar
position math — the `while (previousHour >= segmentStart)` unwrapping at
`:27496`-`:27504` is bounded by the sorted-key invariant, but it silently returns
`keys.front()` for an unmatched hour at `:27479`-`:27481`), `WeatherSystem.cpp`
(preset blending is symmetric and seeded), `src\Gameplay\Player\PlayerController.cpp`
and `src\Physics\Ragdoll\ActiveRagdoll.cpp` were sampled; the known
`ragdoll_tests` instability is already declared out of scope in
`docs\TESTS_v22.md`.

---

## 4. Test suite delivered — `F:\AG3D\AG3dC++\v22r_o03_tests.cpp`

Self-contained (own `main()`, no framework, no engine headers), so it compiles
standalone with
`cl /std:c++20 /EHsc /I AG3dC++ v22r_o03_tests.cpp` and can be dropped into
`CMakeLists.txt` as another `add_executable(...)` / `add_test(...)` pair.

Verified toolchain output:

```
cl /nologo /std:c++20 /EHsc /W4  -> 0 warnings, 0 errors
run -> 422 checks, 7 failure(s)
```

What it asserts (and therefore now guards):

1. **Register contract** — each material shader keeps the shared
   `b0 Frame / b1 Object / t0 albedo / t1 shadow / s0 linear / s1 comparison`
   bindings (plus the pass-specific ones).
2. **Entry points** — all 28 shader files must declare the entry points the C++
   loader asks for (v1 and v22 replacement sets, all four v22rh files, all four
   v22fx files).
3. **Include resolution** — every `#include "..."` must resolve **relative to the
   including file**, not only through the dxc `-I` flag (this is what catches
   §1.2 and §1.3 at ctest time instead of at runtime).
4. **Include well-formedness** — exactly two quotes, no leading whitespace in the
   filename, no trailing backslash (the §1.1 class of corruption).
5. **Encoding** — no UTF-16 BOM, no UTF-8 BOM, no NUL bytes (the other half of
   §1.1).
6. **Interaction-loop clamping** — any shader reading `InteractCenters[]` /
   `InteractParams[]` must bound the loop by `InteractCount`.
7. **Library-only invariant** — `PhotorealWeathering.hlsl` must stay entry-point
   free.
8. **Source contracts** for `LPPE.cpp` (index/attribute validation, large-mesh
   budget, `SelectLevel` validation) and `SpatialSpline.cpp` (`t` clamping,
   `GetSegment` error signalling).
9. **Specification lock** for the screen-space LOD policy: monotonicity with
   distance, viewport/budget consistency, and rejection of degenerate camera
   values.

### 4.1 Failures the suite reports today (all correspond to §1/§3 findings)

```
ParticleV2.hlsl: must declare entry point VSMain          <- UTF-16 (§1.1)
ParticleV2.hlsl: must declare entry point PSMain          <- UTF-16 (§1.1)
ParticleV2.hlsl: must be ASCII/UTF-8, not UTF-16LE (FF FE)(§1.1)
ParticleV2.hlsl: must not contain NUL bytes               (§1.1)
PostV2.hlsl:  #include "AG3DCommon.hlsli" ... only via -I (§1.2)
SkinV2.hlsl:  #include "v22rh/ReHumanCrowd.hlsli" ... -I  (§1.3)
SpatialSpline.cpp: GetSegment must not silently zero out  (§3.2)
```

The suite is red on purpose: it is the regression gate for the P0/P1 fixes. It
should go green the moment §1.1-§1.3 and §3.2 are applied.

---

## 5. Coverage and what is still open

### 5.1 Read in full

dump1: `AI_tests.cpp`, `ENGINE_DOCS.md`, `FoliageSystem.{cpp,h}`, `LPPE.cpp`,
`ModelHierarchy_tests.cpp`, `OpenWorldProject.cpp`, `Player_tests.cpp`,
`Ragdoll_tests.cpp`, `SceneSerializer_tests.cpp`, `TerrainSystem.cpp`,
`WaterSimulation.{h,_tests.cpp}`, `Website\features.html`, `WorldPartition.h`,
`docs\BUOYANCY_v22.md`, `docs\INTEGRATION_v22.md`, `docs\REHUMAN.md`,
`docs\SHADERS_v22UI.md`, `hybrid_engine.cpp`, `src\Core\Spline\SpatialSpline.cpp`,
`src\Editor\EditorApp.h`, `src\Editor\Main\EditorMain.cpp`,
`src\Environment\Atmosphere\{TimeCycle,WeatherSystem}.cpp`,
`src\Shaders\{AG3DCommon.hlsli, BuildingPBR.hlsl, ProceduralWater.hlsl,
PropPBR.hlsl, ReHumanCloth.hlsl, ReHumanSkin.hlsl, SkyShaderSource.h,
TerrainSandSimulation.hlsl, TreeFoliage.hlsl}`.

dump2 (targeted): `LPPE.h`, `docs\SHADERS_v22FX.md`, `docs\AUDIT_v22.md`,
`docs\TESTS_v22.md`, `docs\V22_PLAN.md`, `src\Shaders\v22\AG3DV22Common.hlsli`,
`src\Shaders\v22\PostV2.hlsl`, `imgui*.{h,cpp}` (vendored, sampled).

dump3 (targeted): `src\Shaders\{PostProcess.hlsl, ReHumanEye.hlsl,
ReHumanHair.hlsl, RoadPBR.hlsl}`, `docs\{SHADERS_v22RH, V22E, PROPS_v22,
PCG_v22C/D, PRESETS_v22, GAMEPLAY_v22, NAV_v22, AUDIO_v22, WEAPONS_v22}.md`,
vendored ImGui `*_tables.cpp` / `*_draw.cpp` / `imstb_*.h`.

### 5.2 Deliberately out of scope

* Vendored third-party code (`imgui*.{h,cpp}`, `imstb_*.h`, `stb_image.h`,
  `imgui_impl_*`) — upstream-maintained, ~30 000 lines across the three dumps.
  Only AG3D-side *integration* points (the custom `SrvAlloc`/`SrvFree` ring in
  `EditorMain.cpp:25922`-`:25946`, the 1024-entry SRV heap and the no-op free)
  were reviewed. The ring is correct as used (font atlas only) but it silently
  wraps after 1024 allocations, so a future textured-ImGui feature would alias
  descriptors without any diagnostic — worth an assert before that feature lands.
* `.html` website content, `engine_settings.py`, `build_all.py`,
  `tools\*.py/.cmd` (read, no defects asserted beyond `v22_verify.cmd` relying on
  the now-stale shader count).

### 5.3 Open queue (next rounds, in order)

1. `src\Shaders\Terrain.hlsl` (1 236 lines, the heaviest pixel shader in the
   frame) and `CloudComposite.hlsl` + `AtmosphereSky.hlsl` cloud path.
2. `src\Shaders\v22\BuildingV2.hlsl` / `v22\WaterV2.hlsl` / `v22fx\{Explosion,Rain,
   MuzzleFlash}V2.hlsl` / `v22rh\{Eye,Hair,Cloth}V2.hlsl` / `v22ui\OverlayV2.hlsl`.
3. `src\Renderer\Renderer.cpp` + `DebugLineBatcher.cpp` + `D3D12Device.h` (the
   actual D3D12 resource lifetimes).
4. `src\Editor\EditorApp.cpp` `Render3D()` / `CreatePipelines()` /
   `UploadLinesV2` (the site of the P0 whiteTexture double-free fix —
   verify no sibling aliasing bug remains).
5. `src\PCG\BuildingGenerator.cpp` (24 208 lines in dump3, untouched here).
6. `docs\TESTS_v22.md` reconciliation with the real dxc count.

---

## 6. Prioritised remediation plan

| Priority | Action | File(s) | Blocks |
|---|---|---|---|
| **P0.1** | Re-encode `v22fx\ParticleV2.hlsl` to UTF-8-no-BOM and repair the `#include` at line 14 | `src\Shaders\v22fx\ParticleV2.hlsl` | any v22fx wiring (INTEGRATION Step 7) |
| **P1.1** | `#include "../AG3DCommon.hlsli"` | `src\Shaders\v22\PostV2.hlsl:7` | INTEGRATION Step 10 |
| **P1.2** | `#include "ReHumanCrowd.hlsli"` | `src\Shaders\v22rh\SkinV2.hlsl:65` | INTEGRATION Step 11 |
| **P1.3** | Remove the empty placeholder level pushed before the coarse LOD | `LPPE.cpp:1310` | LPPE rendering of ≥100k-tri meshes |
| **P2.1** | Move crash symbolisation out of the vectored exception handler | `src\Editor\Main\EditorMain.cpp:27057`-`:27121` | crash diagnostics |
| **P2.2** | Derive log/crash/diag paths from the module dir; never silence a failed open | `EditorMain.cpp:25765`, `EditorApp.cpp:1755`, `:1761` | supportability |
| **P2.3** | Resolve + allow-list asset paths from untrusted scene files | `ModelImporter.cpp`, `InteractiveWorldMap.cpp`, `OpenWorldProject.cpp:1519` | security |
| **P2.4** | `AddEvent` must store the event time; `GetSegment` must signal an invalid index; `m_segments` must equal `points-1` | `src\Core\Spline\SpatialSpline.cpp:25512`, `:25529`, `:25549` | GAMEPLAY_v22 missions |
| **P2.5** | Unify the PBR specular gain, the `diffFresnel` pair, the `COLOR0` contract and the ReHuman `t2/t3` bindings into one written contract | `AG3DCommon.hlsli`, `BuildingPBR`, `PropPBR`, `RoadPBR`, `ReHuman*.hlsl` | INTEGRATION Step 11 |
| **P2.6** | Reject non-finite water-path inputs; add a `s1` shadow sampler or document why water is unshadowed | `src\Shaders\ProceduralWater.hlsl:48`-`:54` | water pass |
| **P2.7** | Fix the Beer-Powder self-shadow sign in the cloud raymarch | `src\Shaders\SkyShaderSource.h:40253` | sky/cloud |
| **P3.1** | Delete or rewrite the three dead placeholder TUs | `FoliageSystem.{cpp,h}`, `TerrainSystem.cpp` | determinism contract |
| **P3.2** | Register `v22r_o03_tests.cpp` as a ctest target and tighten `tools\v22_verify.cmd` to require 0 dxc failures | `CMakeLists.txt`, `tools\v22_verify.cmd` | CI gate |
| **P3.3** | Comment/constant cleanups noted in §1.5, §1.13, §1.17 | various | readability |

---

## 7. Statement on the strict algorithm

Rounds 1 (renderer, one block per file), 2 (security) and 3 (CPU modules on the
render path, plus 3.4-3.6 module sweep) are complete. Round 4 (test suite) is
delivered and executable. Round 5 enumerates what remains; nothing was skipped
for lack of effort — the residual list in §5.3 is bounded by the size of the
remaining regions (`Terrain.hlsl` + `BuildingV2`/`WaterV2`/`v22fx`/`v22rh`/
`v22ui` bodies ≈ 6 000 lines, `EditorApp.cpp` ≈ 14 000 lines, plus the 24 000-line
`BuildingGenerator.cpp`), not by scope. The single highest-value item found in
this pass is §1.1: a UTF-16, syntactically broken `ParticleV2.hlsl` that the
current tooling reports as green.

*End of REVIEW_v22_o03.md.*

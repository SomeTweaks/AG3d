# AG3D v22 — Integration Guide (wire-up manual for the lead)

**Status:** ready to execute. Written 2026-12-09 from a read-only audit of the
landed v22 tree (docs + sources + `CMakeLists.txt` + `src/Editor/EditorApp.cpp`).
**This document creates itself only — no source file was modified to produce it.**

**Audience:** the lead (or a human) wiring every landed v22 module into the
editor without breaking the build. Every step below states the exact files to
edit, the exact functions/PSOs to touch, the order of operations, and the
verify command to run before moving on.

---

## 0. Ground rules

1. **One step at a time, verify after every step.** Never batch two modules
   into one commit; the verify commands below exist so a regression is
   attributable to exactly one step.
2. **Order is risk-ranked, safest first** (§2). Steps 1–2 are CMake-only and
   cannot change runtime behaviour. Visual/behavioural steps come later.
3. **Line numbers in this doc were measured against the tree of 2026-12-09**
   and *will drift* — always navigate by the quoted symbol name
   (`CreatePipelines`, `UploadLines`, …), not by line number.
4. **Nothing here rewrites the modules.** If a module fails its own verify,
   stop and hand back to the owning agent (ownership map in
   `docs/V22_PLAN.md` §2); do not patch another agent's sources to make a
   wiring step pass.
5. **Golden hashes are contracts.** `v22f_gameplay_tests` (0x44161338 /
   0x8DBE483D), `v22g_presets_tests` (0x298C7AE3349E4912),
   `v22_feature_tests` (RNG/hash/48-byte `BuildingVertex`/version constants)
   must stay green. A legitimate change regenerates the goldens in the same
   commit with a `ENGINE_DOCS.md` note.

---

## 1. Landing state snapshot (what is already wired vs. what is not)

Verified by reading `AG3dC++/CMakeLists.txt` (2026-12-09, 500 lines) and the
source tree.

### 1.1 Already in CMake (nothing to do)

| CMake target | Sources |
|---|---|
| `PCGv22` (STATIC lib) | `src/PCG/v22/InteriorGenerator.cpp`, `BridgeGenerator.cpp`, `StreetFurniture.cpp` |
| `PCGv22b` (STATIC lib) | `src/PCG/v22b/DistrictTheming.cpp`, `CityStyleProfile.cpp` |
| `AudioV22` (STATIC lib) | `src/Audio/v22/AudioV22.cpp` |
| `GameplayV22` (STATIC lib) | `src/Gameplay/v22/MissionRunner.cpp`, `PickupSpawner.cpp` |
| `NavV22` (STATIC lib) | `src/World/Pathfinding/v22/GridNav.cpp` |
| Test exes (inside `BUILD_TESTING`) | `v22_feature_tests`, `v22pcgd_tests`, `v22d_streaming_tests`, `v22e_bench_tests`, `v22pcg_tests`, `v22c_audio_tests`, `v22f_gameplay_tests`, `v22k_nav_tests` |

### 1.2 NOT in CMake yet (Step 1 closes this)

| Landed sources | Landed test file (repo root) | Missing |
|---|---|---|
| `src/Core/EngineSettings/v22/QualityPresets.{h,cpp}` | `v22g_presets_tests.cpp` (2222 checks) | no library target, no test target |
| `src/Gameplay/Weapons/v22/BallisticsV22.{h,cpp}`, `WeaponTuningV22.{h,cpp}` | `v22h_weapons_tests.cpp` | no library target, no test target |
| `src/Physics/Water/v22/BuoyancyV22.{h,cpp}` | `v22i_buoyancy_tests.cpp` | no library target, no test target |

### 1.3 Editor (`ag3d_editor`) wiring state

`ag3d_editor` links `ag3d_lppe, TerrainSystem, CityRoadGridGenerator,
BuildingGenerator, ProceduralFoliage, ReHuman, SceneSerializer` + system libs.
**It links none of the v22 libraries** — any editor-side call into
`PCGv22/PCGv22b/AudioV22/GameplayV22` will fail to link until Step 1 adds them
(GameplayV22 additionally needs `Spline`).

### 1.4 Runtime shader-folder trap (affects every shader step)

`ShaderDirectory()` (`EditorApp.cpp`, ~1604) resolves in this order:
1. `AG3D_SHADER_DIR` env var,
2. **a `Shaders\` folder next to `ag3d_editor.exe`**,
3. source tree `F:/AG3D/AG3dC++/src/Shaders/`.

The CMake copy steps (`add_custom_command(TARGET ag3d_editor POST_BUILD ...)`
and `add_custom_target(ag3d_copy_shaders ALL ...)`, both near the end of the
`WIN32` block of `CMakeLists.txt`) copy **only the top level**
`src/Shaders/*.hlsl` + `*.hlsli`. The subfolders `v22\`, `v22fx\`, `v22ui\`,
`v22rh\` are **not shipped**. Because lookup (2) wins whenever the folder
exists — and the build always creates it — *any* future
`CreateShaderFromFile("v22fx/ParticleV2.hlsl", ...)` shows the fatal
"SHADER FILE MISSING" modal at startup in a shipped folder while working in
a dev tree whose `Shaders\` folder is absent. **Step 2 must land before any
subfolder shader is loaded at runtime.**

### 1.5 Shader matrix status (measured now)

`python tools\v22\shader_matrix.py` on this tree: **31 shaders,
72 entry points, 72/72 compiled, 0 failures** (SM 5.0, dxc). New since
`docs/V22_PLAN.md` (51): the full-screen V2 replacement set
`v22\AtmosphereSkyV2.hlsl` (VSMain/PSMain/PSCloud), `v22\BuildingV2.hlsl`
(VSMain/PSMain), `v22\PostV2.hlsl` (VSFullscreen + PSBright/PSDownsample/
PSUpsample/PSComposite/PSFxaa), `v22\WaterV2.hlsl` (VSMain/PSMain), and the
real `v22rh\{SkinV2,HairV2,EyeV2,ClothV2}.hlsl` (VSMain/PSMain each — they are
real HLSL now, not the stubs `V22_PLAN.md` R4 warned about). Files without an
entry point (correctly skipped): `PhotorealWeathering.hlsl`,
`v22/test_struct.hlsl`.

---

## 2. Risk-ranked order of operations (execute top to bottom)

| Step | Content | Risk | Why this position |
|---|---|---|---|
| 0 | Baseline verify on untouched tree | — | establishes "was green before me" |
| 1 | CMake completion: 3 missing v22 libs + 3 missing test targets + editor links | **lowest** | build-system only; no source edit; no runtime change |
| 2 | Ship shader subfolders (`v22*`) next to the exe | **low** | CMake copy commands only; required by steps 6, 7, 10, 11 |
| 3 | QualityPresets → settings INI + editor panel | **low** | pure data, no render path touched |
| 4 | PCGv22b district theming → `GenerateBuildings()` style/floor selection | **medium-low** | changes procedural output but is deterministic and gated by a bool |
| 5 | PCGv22 interiors / bridges / street furniture into the city pipeline | **medium** | new geometry in existing draw paths, behind the city tool |
| 6 | v22ui `OverlayV2` additive path (`UploadLinesV2`, legacy kept) | **medium** | new PSOs + CBV, but legacy overlay stays default until a bool flips |
| 7 | v22fx particle/explosion/rain/muzzle-flash draw path | **medium** | new PSOs + new vertex layouts + new draw calls in `Render3D` |
| 8 | GameplayV22 mission runner + pickup spawner tick | **medium** | new sim state per frame; deterministic, no renderer dependency |
| 9 | AudioV22 mixer hookup (deterministic core; optional device out) | **medium** | no existing audio device code to break (`SoundManager` is a stub and unused) |
| 10 | Full-screen V2 shader swaps (`BuildingV2`/`WaterV2`/`PostV2`/`AtmosphereSkyV2`) | **high** | replaces proven visual output; must be reversible by 1-line reverts |
| 11 | v22rh ReHuman swap (`ReHuman*.hlsl` → `v22rh\*V2.hlsl`) | **high** | replaces character shading; do only after 6–10 are stable |
| 12 | Docs/changelog + release gate (`tools\v22_verify.cmd`, `run_all.cmd`) | — | final |

---

## 3. Shared verify vocabulary (used by every step)

Run these from any shell; they never write into `Release\v17`…`v21`.

```bat
:: --- configure + build (Release) ------------------------------------------
cmake -S F:\AG3D\AG3dC++ -B F:\AG3D\AG3dC++\build_v22 -G "Visual Studio 18 2026" -A x64 ^
      -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22 -DBUILD_TESTING=ON
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --parallel

:: --- tests ------------------------------------------------------------------
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release -R v22 --output-on-failure   rem v22 suites only

:: --- dxc matrix (discovers ALL VS*/PS*/CS* recursively; exits non-zero on fail)
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py

:: --- headless editor run (writes F:\AG3D\Release\editor_log.txt) -------------
set AG3D_DEMO_CITY=1
set AG3D_RAYTEST=1
set AG3D_QUIT_AFTER=240
F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"RAYTEST" F:\AG3D\Release\editor_log.txt        rem must show maxErr=0.000px
findstr /c:"ERROR"   F:\AG3D\Release\editor_log.txt        rem must find nothing
findstr /c:"RENDER fps=" F:\AG3D\Release\editor_log.txt    rem must exist; watch per-pass ms

:: --- full release gate -------------------------------------------------------
cmd /c F:\AG3D\AG3dC++\tools\v22_verify.cmd                rem 6-step gate, see §5.12
python F:\AG3D\AG3dC++\tools\v22e\bench.py --exe-dir F:\AG3D\Release\v22 --runs 3
```

Notes:
- The runtime compile path is `D3DCompileFromFile` (**fxc**, SM 5.0) inside
  `EditorApp::Impl::CreateShaderFromFile(file, entry, target, blob,
  defineName=nullptr, defineValue=nullptr)` (~line 2070). dxc is the
  *syntax/semantics gate*; fxc is what actually runs (R8 in `V22_PLAN.md`).
  Keep both green. One define macro max per call — that is how the skinned
  ReHuman variants are built (`"REHUMAN_SKINNED", "1"`).
- The editor shows a **modal MessageBox and aborts startup** on any missing or
  failing shader. After every shader step, grep the log for `HLSL ok:` /
  `SHADER FILE MISSING` / `HLSL compile failed`.
- `AG3D_DEMO_CITY=1` spawns the full procedural city + buildings + camera
  (~line 1821 in `EditorApp.cpp`) — it is the headless exerciser for steps 4,
  5, 7 and the shader swaps.

### 3.1 Editor facts you will touch repeatedly

- All shader loads + PSO creation happen in **`EditorApp::Impl::CreatePipelines()`**
  (~line 2550): first ~30 `CreateShaderFromFile` calls, then the root
  signature, then the PSOs.
- **Root signature** (11 params + 3 static samplers, `D3D12_SHADER_VISIBILITY`
  mix per param): `[0]` CBV b0 `FrameCB`; `[1]` table t0 (albedo/white);
  `[2]` 32 root constants b1 (= `ObjectCB`, 32 floats — uploaded by
  `applyObject(...)`); `[3]` t1 shadow map; `[4]` t2 height/micronormal;
  `[5]` CBV b2 water/sand interactions; `[6]` t3 paint map (PIXEL); `[7]` t4
  terrain paint; `[8]` t5 sand state; `[9]` CBV b3 foliage physics (VERTEX);
  `[10]` t6 water state/cloud noise (PIXEL). Samplers: s0 wrap-linear, s1
  clamp-comparison, s2 clamp-linear (post).
- **PSO helper**: local lambda `createPso(vs, ps, layout, layoutCount,
  alphaBlend, depthWrite, topology, outPso, cullMode=NONE)` — hard-codes
  `RTVFormats[0] = kSceneHdrFormat` (`R16G16B16A16_FLOAT`) and
  `DSVFormat = D32_FLOAT`, `FrontCounterClockwise = FALSE`,
  `DepthClipEnable = TRUE`. Backbuffer PSOs (like `psoLineDisplay`) are built
  by hand with `RTVFormats[0] = gpu.rtvFormat`, `DSVFormat = UNKNOWN`.
- **Vertex layouts**: `meshLayout` = `MeshVertex` 48 B (POSITION/NORMAL/
  TEXCOORD/COLOR); `lineLayout` = `LineVertex` 28 B (POSITION/COLOR0);
  `skinnedLayout` = 80 B (adds BLENDINDICES@48 / BLENDWEIGHT@64) — 6 elements.
- **`CB` structs** (`EditorApp.cpp` ~132–154): `FrameCB` = viewProj,
  invViewProj, lightViewProj, cameraPos, sunDir, sunColor, ambient,
  misc(time,w,h,exposure), fogColor, fogParams, skyParams, shadowParams,
  viewportRect. `ObjectCB` = world, tint, extra, extra2, extra3. Both match
  `docs/SHADERS_v22FX.md` §"Root Signature Binding".
- **Draw order** in `EditorApp::Impl::Render3D()` (~11935): shadow pass
  (`psoShadow`, `psoTreeShadow`) → sky (`psoSky`) → grid lines in HDR
  (`psoLine`) → terrain (`psoLit`) → tree foliage → grass/props → roads
  (`psoRoad`) → props (`psoProp`) → buildings (`psoBuilding`) → building glass
  → water (`psoWater`) → sand particles (`psoParticle`) → clouds
  (`psoCloud`, `psoCloudComposite`) → post chain → **editor overlay on the
  backbuffer (`psoLineDisplay`, ~13745)**. v22fx draws (step 7) slot between
  the water pass and the cloud pass; v22ui draws (step 6) slot next to the
  existing `psoLineDisplay` call.
- **Overlay path**: `overlayLines` is filled per frame with `PushBoxLines` /
  `PushCircleLines` (~13579–13745) and uploaded by
  `Impl::UploadLines(cmd, lines)` (~4758): memcpy into `lineMapped`,
  `IASetPrimitiveTopology(LINELIST)`, `IASetVertexBuffers(0,1,&lineView)`,
  one `DrawInstanced`. There is **no** mode/flags concept today — step 6 adds
  `UploadLinesV2` alongside, never instead.

---

## 4. Step-by-step integration

### Step 0 — Baseline (nothing edited)

Prove the tree is green before you touch it:

```bat
cmake -S F:\AG3D\AG3dC++ -B F:\AG3D\AG3dC++\build_v22 -G "Visual Studio 18 2026" -A x64 ^
      -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22 -DBUILD_TESTING=ON
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --parallel
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py
```

**Expected:** all suites pass (`docs/TESTS_v22.md` records 25/25 including the
fixed `ragdoll_tests`; `v22k_nav_tests` may add one more); matrix 0 failures;
72/72 entry points. Record the numbers — every later step compares against
them. Then `cmd /c tools\v22_verify.cmd` once for the full-gate baseline.

---

### Step 1 — CMake completion (build-system only)

**File to edit:** `F:\AG3D\AG3dC++\CMakeLists.txt` (the only file in this
step).

1. Register the three unregistered modules as static libs, next to the
   existing `NavV22` block (~line 273), following the file's established
   pattern:

```cmake
add_library(SettingsV22 STATIC
    src/Core/EngineSettings/v22/QualityPresets.cpp
)
target_include_directories(SettingsV22 PUBLIC src)

add_library(WeaponsV22 STATIC
    src/Gameplay/Weapons/v22/BallisticsV22.cpp
    src/Gameplay/Weapons/v22/WeaponTuningV22.cpp
)
target_include_directories(WeaponsV22 PUBLIC src)

add_library(BuoyancyV22 STATIC
    src/Physics/Water/v22/BuoyancyV22.cpp
)
target_include_directories(BuoyancyV22 PUBLIC src)
```

2. Add the three test targets inside the existing `if(BUILD_TESTING)` block,
   next to `v22f_gameplay_tests`:

```cmake
    add_executable(v22g_presets_tests v22g_presets_tests.cpp)
    target_include_directories(v22g_presets_tests PRIVATE src)
    target_link_libraries(v22g_presets_tests PRIVATE SettingsV22)
    add_test(NAME v22g_presets_tests COMMAND v22g_presets_tests)

    add_executable(v22h_weapons_tests v22h_weapons_tests.cpp)
    target_include_directories(v22h_weapons_tests PRIVATE src)
    target_link_libraries(v22h_weapons_tests PRIVATE WeaponsV22)
    add_test(NAME v22h_weapons_tests COMMAND v22h_weapons_tests)

    add_executable(v22i_buoyancy_tests v22i_buoyancy_tests.cpp)
    target_include_directories(v22i_buoyancy_tests PRIVATE src)
    target_link_libraries(v22i_buoyancy_tests PRIVATE BuoyancyV22)
    add_test(NAME v22i_buoyancy_tests COMMAND v22i_buoyancy_tests)
```

   (Include-dir style per test file was verified from their `#include`s:
   `v22g` → `"Core/EngineSettings/v22/QualityPresets.h"`, `v22h` →
   `"Gameplay/Weapons/v22/*.h"`, `v22i` → `"Physics/Water/v22/BuoyancyV22.h"`
   — all need `src` on the include path, same as `v22c/v22f/v22k` do today.)

3. Give the editor access to the v22 libraries it will call in later steps —
   add to `target_link_libraries(ag3d_editor PRIVATE ...)`:

```cmake
        PCGv22
        PCGv22b
        AudioV22
        GameplayV22
        Spline
```

   `Spline` is required because `MissionRunner` uses `SpatialSpline`
   (`docs/GAMEPLAY_v22.md` §6). Do **not** add `WeaponsV22`/`BuoyancyV22`
   here yet — nothing in the editor calls them in v22.

**Order of operations:** edit once → reconfigure → full build → full ctest.

**Verify (all must pass before Step 2):**

```bat
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --parallel
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release ^
      -R "v22g_presets_tests|v22h_weapons_tests|v22i_buoyancy_tests" --output-on-failure
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
```

Expected: 2222/2222 (v22g), the v22h/v22i suites green, total suite count
+3 vs. baseline, editor links with the five new libs and still runs headless
(`AG3D_DEMO_CITY=1` run from §3 → `RAYTEST maxErr=0.000px`, no `ERROR`).

---

### Step 2 — Ship the v22 shader subfolders next to the exe

**File to edit:** `F:\AG3D\AG3dC++\CMakeLists.txt` (both shader-copy
commands: the `POST_BUILD` custom command and the `ag3d_copy_shaders`
custom target, end of the `WIN32` block).

Change each flat copy to *also* copy the four v22 subfolders, preserving
directory names (the editor loads them as `"v22fx/ParticleV2.hlsl"` etc., so
the folder structure under `Shaders\` must match the source tree):

```powershell
# inside each existing powershell -noprofile -command "...", after the flat copies:
Copy-Item -Path '${CMAKE_CURRENT_SOURCE_DIR}/src/Shaders/v22'  -Destination '$<TARGET_FILE_DIR:ag3d_editor>/Shaders/v22'  -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item -Path '${CMAKE_CURRENT_SOURCE_DIR}/src/Shaders/v22fx' -Destination '$<TARGET_FILE_DIR:ag3d_editor>/Shaders/v22fx' -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item -Path '${CMAKE_CURRENT_SOURCE_DIR}/src/Shaders/v22ui' -Destination '$<TARGET_FILE_DIR:ag3d_editor>/Shaders/v22ui' -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item -Path '${CMAKE_CURRENT_SOURCE_DIR}/src/Shaders/v22rh' -Destination '$<TARGET_FILE_DIR:ag3d_editor>/Shaders/v22rh' -Recurse -Force -ErrorAction SilentlyContinue
```

**Order of operations:** edit both commands identically → rebuild the editor
(the custom target runs on every build) → inspect the output folder.

**Verify:**

```bat
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
dir F:\AG3D\Release\v22\Shaders\v22fx /b      rem ParticleV2.hlsl, ExplosionV2.hlsl, RainV2.hlsl, MuzzleFlashV2.hlsl
dir F:\AG3D\Release\v22\Shaders\v22ui /b      rem OverlayV2.hlsl
dir F:\AG3D\Release\v22\Shaders\v22rh /b      rem SkinV2/HairV2/EyeV2/ClothV2 .hlsl
dir F:\AG3D\Release\v22\Shaders\v22  /b       rem AG3DV22Common.hlsli + V2 replacement shaders
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=120& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"SHADER FILE MISSING" F:\AG3D\Release\editor_log.txt   rem must find nothing
```

**Risk if skipped:** every subfolder-shader step (6, 7, 10, 11) shows the
fatal "SHADER FILE MISSING" modal in shipped builds only.

---

### Step 3 — QualityPresets into the settings path

**Module:** `ag3d::settings::v22` (`src/Core/EngineSettings/v22/QualityPresets.h`).
API: `GetQualityPreset / TryGetQualityPreset / TryParseQualityTier /
ClampToPhysicalBounds / SerializeQualityPreset / ParseQualityPreset`.
Five tiers: Low / Medium / High / SeriesS / SeriesX; default = Medium; strict
ladder Low<Medium<High<SeriesX, SeriesS exempt (33.3 ms console profile).
INI key mapping table is in `docs/PRESETS_v22.md` §"Key mapping" — three keys
already exist in `default_settings.ini` (`volumetric_steps`, `rt_ao_enabled`,
`bloom_enabled`).

**Files to edit:**
1. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp` — the editor has **no settings
   window today** (verified: no "Settings" ImGui window/menu item anywhere).
   Add one, additively:
   - `DrawMenuBar()` (~9978): add a `if (ImGui::BeginMenu("Settings"))` block
     with `ImGui::MenuItem("Quality Preset...")` opening a modal, mirroring
     how `DrawAboutModal` is triggered.
   - New small `DrawSettingsModal()` next to the other panel functions
     (~1567–1578 declaration list): one `ImGui::Combo` over
     `QualityTierName(Low…SeriesX)`; on selection `TryGetQualityPreset(name,
     out)` and `ImGui::Text` the scalars + `SerializeQualityPreset(p)`.
     Store the chosen `QualityPreset` as a new `Impl` member. Show live
     frame ms (`renderStats.cpuMs/gpuMs` the RENDER log already uses) against
     `preset.frameBudgetMs` so the budget is visible in-editor.
   - Persist: on close, write `SerializeQualityPreset(currentPreset)` to
     `F:\AG3D\AG3dC++\quality_preset.ini` (or append to the existing settings
     save path); on startup `ParseQualityPreset(text, out)` — `false` simply
     means "absent, keep Medium". The parser is forward-compatible: unknown
     keys are ignored.
2. (Optional, engine-side follow-up, not required for v22) map the scalars
   onto `EngineSettings` (`Rendering.vsync_enabled`,
   `PostProcess.bloom_enabled`, `Grass.max_grass_patches`) in
   `hybrid_engine.cpp`, which is the only real `EngineSettings` consumer.

**Do NOT do in this step:** applying `shadowResolution` to
`CreateShadowResources()` (the 4096 is hard-coded, ~2155) — that is a deeper
renderer change; record it as follow-up. Applying nothing at runtime yet is
acceptable: the panel + INI round-trip is the v22 deliverable.

**Verify:**

```bat
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release -R v22g_presets_tests --output-on-failure
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt     rem nothing
findstr /c:"RENDER fps=" F:\AG3D\Release\editor_log.txt
```

Manual UI check (interactive run): switch tier Low→SeriesX→Medium, restart,
confirm the INI round-trips and `preset_name=Medium` reappears.

---

### Step 4 — PCG v22b: district theming into city generation

**Module:** `ag3d::pcg::v22b` (pure data; validated tables;
`DistrictForCityDistrict`, `ThemeForDistrict`, `SelectArchetype`,
`SelectPalette`, height helpers; profiles MiamiVice/GTA6Leonida/NightCity).
The recipe is literally written in `docs/PCG_v22D.md` §"Integration checklist".

**Files to edit:**
1. `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp`:
   - `#include "PCG/v22b/DistrictTheming.h"` (renderer-free header, next to
     the existing `#include "PCG/CityRoadGridGenerator.h"` at ~56).
   - **`GenerateBuildings()`** — this function contains the hand-written
     `switch (lot.district)` that picks `ag3d::DistrictStyle` + floor counts
     per lot (the `kDowntown[6]` block, ~6449–6503). Insert, guarded by a new
     `bool useV22bTheming` member (default `true` once verified, `false` =
     instant rollback), before the switch:
     ```cpp
     const auto& theme = ag3d::pcg::v22b::ThemeForDistrict(
         ag3d::pcg::v22b::DistrictForCityDistrict(lot.district));
     ag3d::DeterministicRng lotRng(ag3d::HashCombine(
         cityGridSettings.seed, static_cast<std::uint32_t>(i)));
     params.style = static_cast<ag3d::DistrictStyle>(
         ag3d::pcg::v22b::SelectArchetype(theme, lotRng));
     params.floors = theme.minFloors + lotRng.NextInt(
         0, theme.maxFloors - theme.minFloors + 1);
     params.litFraction = theme.litFraction;
     if (useV22bTheming) { buildingGenerator.AddBuilding(params); continue; }
     ```
     Keep the legacy `switch` untouched below the guard (that *is* the
     rollback path). `SelectArchetype` returns values that map 1:1 onto the
     14 `DistrictStyle` ids — the `CityLot.buildingStyleHint` serialization
     range (0–13) stays valid (`docs/PCG_v22D.md` §CityRoadGridGenerator).
   - **Street props (optional second commit):** use
     `theme.streetPropDensity` / `theme.palmOakRatio` where the editor emits
     `CityStreetProp`s along sidewalks so palm:oak follows the district
     theme.
2. Startup validation (cheap, once): call
   `ag3d::pcg::v22b::ValidateThemingTables(err)` and
   `ValidateProfiles(err)` next to other early init; log + refuse to enable
   the flag on failure.

**Order of operations:** include → validation calls → gated `GenerateBuildings`
hook → verify → (later, separate commit) street-prop density hook.

**Verify:**

```bat
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release ^
      -R "v22pcgd_tests|city_road_grid_tests|building_generator_tests" --output-on-failure
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& set AG3D_RAYTEST=1& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"RAYTEST" F:\AG3D\Release\editor_log.txt    rem maxErr=0.000px must survive
findstr /c:"RENDER fps=" F:\AG3D\Release\editor_log.txt
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt
```

Determinism check: run the headless command **twice** and diff the two logs —
building generation is seeded from `cityGridSettings.seed`, so outputs must be
identical. Visual check (interactive): Beachfront district shows PastelMiami
palette + palms; NightCity profile yields 12–80 floor towers.

---

### Step 5 — PCG v22: interiors, bridges, street furniture

**Module:** `ag3d::pcg::v22` — `InteriorGenerator` (floor plans + optional
48-byte mesh), `BridgeGenerator` (LOD0/LOD1 overpass meshes), `StreetFurniture`
(transforms only). Conventions match the engine exactly: 48-byte vertices with
`color.a` = material slot id, Y-up LH CW, yaw = forward `(sin yaw, 0, cos yaw)`
(`docs/PCG_v22C.md` §"Shared conventions").

**Files to edit:** `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp` (all three hooks
are additive; the libraries are already linked from Step 1).

1. **Interiors** — where the editor builds building GPU meshes
   (`RebuildBuildingGpuMeshes()`, called at the end of `GenerateBuildings()`):
   for the selected building (or all above a floor-count threshold), generate
   `InteriorParams{ footprintWidth/Depth = building tier extents, floors,
   seed = building seed, kind }` and append `l.mesh` vertices/indices into the
   building's `GpuMesh` source arrays (same 48-byte `MeshVertex`; interior
   coords are building-local with floor 0 at y=0 — slot directly next to
   `GetMesh()` buffers). Gate behind a `bool generateInteriors` member +
   a checkbox in the city tab (`DrawCityRoadTab()`).
2. **Bridges** — in the road-draft commit path (`CommitRoadDraft()` ~6590):
   when a drafted road's start/end heights differ beyond grade, offer
   `BridgeGenerator::Generate({start, end, startYaw/endYaw, deckWidth = road
   width + shoulders, clearance, seed, style})`, take `r.lod[0]` into a new
   `GpuMesh` drawn with the existing `psoRoad`/`psoProp` PSO (same layout +
   material slots). Deck tops equal endpoint heights exactly → no seams.
3. **Street furniture** — where sidewalk props are emitted from
   `cityRoadGrid.roads`: build `LaneSpline{points = road polyline, roadWidth =
   road.width, intersection flags from graph adjacency}` and feed
   `StreetFurnitureGenerator::Generate`; map `StreetProp{position, yaw, type}`
   onto the existing prop-instance path. `StreetProp` is intentionally a
   separate type from `CityStreetProp` — translate, don't cast.

**Order of operations:** interiors first (most isolated) → verify → street
furniture → verify → bridges last (they introduce new world geometry).

**Verify (per sub-step):**

```bat
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release -R v22pcg_tests --output-on-failure
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& set AG3D_RAYTEST=1& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"RENDER fps=" F:\AG3D\Release\editor_log.txt   rem watch models=/draws= deltas
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt
```

Determinism: two headless runs → identical `draws=`/`tris=` in the RENDER
lines. Budget: interiors are per-building; keep them off in the DEMO_CITY path
until the `RENDER models=` delta is measured against the 33.3 ms budget
(`tools\v22e\bench.py --exe-dir F:\AG3D\Release\v22 --runs 3` before/after).

---

### Step 6 — v22ui `OverlayV2` (additive overlay path; legacy untouched)

**Shader:** `src/Shaders/v22ui/OverlayV2.hlsl` (`VSMain`/`PSMain`, 28-byte
`LineVertex`-compatible; b0 `OverlayV2CB` 208 B; optional t0 SceneDepth /
t1 LabelAtlas). The full contract is `docs/SHADERS_v22UI.md` — its
"Replace UploadLines" checklist is the authority; the essence:

**Files to edit:** `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp`.

1. **`CreatePipelines()`**:
   - Load: `ComPtr<ID3DBlob> overlayV2VS, overlayV2PS;` +
     `CreateShaderFromFile("v22ui/OverlayV2.hlsl", "VSMain", "vs_5_0",
     overlayV2VS, nullptr, nullptr)` and the same for
     `"PSMain", "ps_5_0"`.
   - **Dedicated root signature** `overlayV2RootSig` (do NOT reuse the main
     one): 1 CBV at **b0** (`ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT` flag).
     `OverlayV2CB` does not match `FrameCB` at b0 — binding it through the
     shared signature would corrupt every later pass that expects `FrameCB`
     at b0.
   - Two PSOs from one hand-written desc (copy the `psoLineDisplay` block
     ~2993–3025 as the template): `psoOverlayV2Line`
     (`PRIMITIVE_TOPOLOGY_TYPE_LINE`) and `psoOverlayV2Quad`
     (`TRIANGLE`) — a PSO cannot switch topology type at draw time. Both:
     `CullMode=NONE`, `FrontCounterClockwise=FALSE`, `DepthWriteMask=ZERO`,
     alpha blend `SRC_ALPHA/INV_SRC_ALPHA`, `RTVFormats[0]=gpu.rtvFormat`,
     `DSVFormat=UNKNOWN` (backbuffer path, like `psoLineDisplay`), input
     layout = the existing 2-element `lineLayout`.
   - Persistent upload CBV: `CreateUploadResource(..., sizeof(OverlayV2CB)
     rounded to 256, overlayV2CB[frame])` × `kFrameCount`.
2. **New member struct `OverlayV2CB`** + mode/flag constants copied from the
   shader header (`OVERLAY_V2_MODE_SOLID..LINE_AA_QUAD`, `OVERLAY_V2_FLAG_*`).
3. **`UploadLinesV2(cmd, lines, mode, flags, depthTest, topology, pso)`** —
   new function next to `UploadLines` (~4758). Same guard/memcpy/IA pattern,
   plus: fill + upload `OverlayV2CB` (ViewProj transposed row-major, CameraPos,
   Time, RenderMode, Flags, DepthTest, neutral PulseParams=(2,0.25,0,0.35),
   HoverColor=(1,1,1,1.1), ExtraParams=(0,0.5,0,0)),
   `SetGraphicsRootSignature(overlayV2RootSig)` → `SetPipelineState(pso)` →
   `SetGraphicsRootConstantBufferView(0, cbvAddr)` → draw → (no restore
   needed; the next pass sets its own root signature — confirm the very next
   `SetGraphicsRootSignature` call after the overlay block is the ImGui/
   frame-end path).
4. **First consumer (smallest possible):** keep the single
   `UploadLines(cmd, lines)` call at ~13750 exactly as is. Then split ONE
   packet group — the city boundary (~13655–13670: open amber / closed cyan)
   — into `UploadLinesV2(..., OVERLAY_V2_MODE_CITY_BOUNDARY, ...)`.
   Everything else stays legacy. Do **not** convert all of `overlayLines` in
   one commit: `RenderMode`/`Flags` are per draw, so a full conversion is a
   per-mode re-batching project (grid split minor/major, brush circles, road
   draft, node handles — mapping table in `docs/SHADERS_v22UI.md`
   §"Replace / adapt UploadLines").

**Order of operations:** sig+PSOs+CBV (no draw) → verify → `UploadLinesV2` +
city-boundary consumer → verify → (optional later) grid fade / selection
pulse / AA quads.

**Verify:**

```bat
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py     rem v22ui/OverlayV2 VSMain+PSMain green
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& set AG3D_SCREENSHOT=F:\WinTemp\v22_step6.bmp& set AG3D_SCREENSHOT_FRAME=180& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"HLSL ok" F:\AG3D\Release\editor_log.txt | findstr /c:"v22ui"
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt
```

Manual/visual: draw a city boundary → open/closed recolor + (optional) pulse;
disable the flag → pixel-identical to the legacy overlay. Depth path is
explicitly **off** in this step (no `SceneDepth` bind, `DepthTest=0`).

---

### Step 7 — v22fx: particles, explosions, rain, muzzle flash

**Shaders:** `src/Shaders/v22fx/{ParticleV2,ExplosionV2,RainV2,MuzzleFlashV2}.hlsl`
(9 entry points; CB layouts = existing `FrameCB` b0 / `ObjectCB` b1 root
constants — no signature change needed). `docs/SHADERS_v22FX.md` is the
authority (vertex semantics + Extra/Extra2/Extra3 packing per effect).

**Files to edit:** `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp`.

1. **`CreatePipelines()`** — 4 new PSOs via `createPso` (all:
   `alphaBlend=true, depthWrite=false, topology=TRIANGLE`, defaults otherwise;
   each with its own new input layout — these are **not** `MeshVertex`):
   - `psoParticleV2` + `particleV2Layout`: POSITION R32G32B32(0) / NORMAL
     R32G32B32A32(12) / TEXCOORD R32G32B32A32(28) / COLOR R32G32B32A32(44)
     → 60-byte stride, `SV_VertexID` supplies the corner.
   - `psoExplosionV2` + `explosionV2Layout`: POSITION(0) / NORMAL
     float4=layer,seed(12) / TEXCOORD float2(28) / COLOR(36) → 52 B.
   - `psoRainV2`: same 60-byte shape as ParticleV2.
   - `psoMuzzleFlashV2`: same 52-byte shape as ExplosionV2.
   - **Dynamic VBs** (pattern: `CreateSandParticleBuffers()` ~8716 +
     `sandParticleVertexBuffer[kFrameCount]` members): one per effect with
     the sizes from `docs/SHADERS_v22FX.md` (particle 1024×6, explosion
     3×18, rain 5k×6, flash 6+N×6 verts; double-buffer per `kFrameCount`).
2. **Emitters** (new small structs + `std::vector`s near `SandParticle`
   ~312/1246): explosion list (pos, age, params), muzzle-flash list (pos,
   dir, age), rain handled in the VS by `SkyParams.y` (frame CB already
   carries `skyParams`; set `y = rainIntensity` from the weather UI).
3. **`Render3D()` draw block** — insert between the water pass (`psoWater`,
   ~13116) and the cloud pass (~13277), i.e. after opaque + transparent
   scene geometry, before post:
   - explosions: additive layers first (shockwave→fireball), smoke alpha,
     per-draw `applyObject({0,0,0}, tint, extra=Extra, extra2, extra3)` to
     push the per-effect `ObjectCB` root constants;
   - particles: alpha, back-to-front sorted;
   - muzzle flashes: additive flash quads, then alpha tracer segments;
   - rain: alpha streaks (skip the optional `CSMain` splash compute entirely
     in v22 — it needs a compute PSO + UAV; record as follow-up).
   - **Defer** the "push flash point light" / heat-haze post hookups; the
     shaders render correctly without them (light list integration is a
     separate renderer change).
4. **HUD/tuning:** expose counts + `Extra` multipliers in the city tab later;
   for v22 keep constants from the doc's suggested values.

**Order of operations:** PSOs+VBs (no draw) → verify → ParticleV2 draw (the
reusable 60-byte path) → verify → Explosion → MuzzleFlash → Rain.

**Verify (after each shader lands):**

```bat
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py    rem 72/72 must stay green
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"HLSL ok" F:\AG3D\Release\editor_log.txt | findstr /c:"v22fx"
findstr /c:"RENDER fps=" F:\AG3D\Release\editor_log.txt    rem watch parts= / gpu=
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt
```

Budget gate (`docs/SHADERS_v22FX.md` §Performance): particles ≤2 ms,
explosions ≤1 ms (max 3 concurrent), rain ≤2 ms, flashes ≤0.5 ms. Confirm via
`python tools\v22e\bench.py --exe-dir F:\AG3D\Release\v22 --runs 3` and the
`parts=`/`over=` per-pass columns vs. the Step 0 baseline. With zero live
emitters the frame must be unchanged — that is the regression tripwire: if
the empty-emitter frame moves, the draw calls are running unconditionally.

---

### Step 8 — GameplayV22: MissionRunner + PickupSpawner

**Module:** `ag3d::gameplay::v22`. Deterministic, renderer-free, fixed
timestep; `MissionRunner` needs the `Spline` lib (linked in Step 1).
`docs/GAMEPLAY_v22.md` §6 is the wiring checklist; highlights:

**Files to edit:** `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp`.

1. Members: `ag3d::gameplay::v22::MissionRunner missionRunner{...};
   ag3d::gameplay::v22::PickupSpawner pickupSpawner{...};` plus
   `std::vector<MissionEventFired> missionEvents;`.
2. **Single fixed-order update site:** top of `EditorApp::Impl::Draw(float
   deltaSeconds)` (the function declared ~1587, defined via
   `EditorApp::Draw` ~13822), BEFORE any rendering reads state:
   `missionRunner.Step(frameDt); pickupSpawner.Step(frameDt);` then
   `DrainEvents`/`TryCollect` once after both `Step`s (ordering discipline
   from `docs/GAMEPLAY_v22.md` §6.4). Feed the same clamped `dt` the editor
   already uses — both modules clamp internally, but huge `dt` still costs
   `maxSubstepsPerFrame` ticks.
3. **World feed:** after `GenerateCityGrid()` succeeds and after any
   lot/road change, `pickupSpawner.ClearWorld();
   for (lot : cityRoadGrid.lots) AddLot(lot.boundsMinimum/maximum Aabb);
   for (road : cityRoadGrid.roads) AddRoad({a, b, road.width});` then
   `pickupSpawner.Build()` (Add* only record input — Build/Reset places).
4. **Events → editor actions (minimal v22 set):** `SpawnNPC` → log + status
   line; `Explosion` → trigger one v22fx explosion at `e.position` (nice
   cross-module smoke test once Step 7 landed); `CameraFlythrough` →
   set the existing camera lock; `DeliveryPoint` → completion status.
   Keep a `bool gameplayV22Enabled` gate (default false until verified).
5. **Pickup visuals (optional):** draw each available pickup as a
   `PushCircleLines` ring + stem into `overlayLines` (legacy path) — no new
   shader needed.

**Verify:**

```bat
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release -R v22f_gameplay_tests --output-on-failure
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt
```

Determinism: the golden history hash (0x44161338) and placement hash
(0x8DBE483D) are suite-pinned; the editor only needs "two identical runs →
identical RENDER lines". Known dependency quirk: 2-point `SpatialSpline`
definitions are worked around inside `MissionRunner`
(`docs/GAMEPLAY_v22.md` §7) — author missions with ≥3 spline points.

---

### Step 9 — AudioV22 mixer hookup

**Module:** `ag3d::audio::ProceduralAudioEngine` — deterministic,
**device-free** mono core: `Step(float* out, sampleCount=512)` at a fixed
44100 Hz; voices `PlayGunshot / PlayFootstep / PlayBlip / StartEngine /
StartWaterAmbience` + `SetListener/SetVoicePosition/...Occlusion`.
`src/Audio/SoundManager` is an unimplemented miniaudio stub **and is not used
by the editor at all** (verified) — there is nothing to integrate *into*; do
not try to "fix" SoundManager here.

**Files to edit:** `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp`.

1. **Phase A (recommended, zero new deps): deterministic mixer harness.**
   Member `ag3d::audio::ProceduralAudioEngine audioV22;` +
   `std::array<float, 512> audioBlock;`. Drive it from the same fixed-order
   site as Step 8 (after the gameplay Steps): for entity `kind == "Audio"`
   (`AddAudioEntity` ~8692, entities already carry `audioRadius`) call
   `StartWaterAmbience`/`PlayBlip` on demand, `SetListener({cameraPos,...})`
   once per frame, then `audioV22.Step(audioBlock.data())`. Expose a small
   "Audio V22" section in the console panel: `Stats()`, `ActiveVoiceCount()`,
   RMS of the last block (pure ImGui, no device). This proves the mixer runs
   in-frame within budget and is fully deterministic.
2. **Phase B (optional, audible):** add a 512-sample double-buffered
   `waveOut` (winmm) mono stream that pulls `Step()` blocks; requires adding
   `winmm` to `target_link_libraries(ag3d_editor ...)` in
   `CMakeLists.txt`. Ship only after Phase A is green; keep it behind a
   settings bool.

**Verify:**

```bat
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release -R v22c_audio_tests --output-on-failure
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"RENDER cpu=" F:\AG3D\Release\editor_log.txt   rem cpu must stay ~ms-class
```

Two headless runs → identical logs (the core is bit-deterministic; any
divergence means wall-clock input leaked in).

---

### Step 10 — Full-screen V2 shader swaps (reversible, one file each)

**Shaders:** all compile green in today's matrix; each is a drop-in for the
legacy file **it was cloned from** (same entry points, same CB/register
usage — verify per-file with the dxc commands below before touching C++):

| Legacy (loaded in `CreatePipelines`) | V2 replacement | Entry points | Swap call sites |
|---|---|---|---|
| `BuildingPBR.hlsl` | `v22/BuildingV2.hlsl` | VSMain, PSMain | 2 (~2568–2569) + `psoBuilding`/`psoBuildingGlass` reuse them |
| `ProceduralWater.hlsl` | `v22/WaterV2.hlsl` | VSMain, PSMain | 2 (~2578–2579) → `psoWater` |
| `PostProcess.hlsl` | `v22/PostV2.hlsl` | VSFullscreen + 5 PS | 6 (~2613–2618) → post PSOs |
| `AtmosphereSky.hlsl` | `v22/AtmosphereSkyV2.hlsl` | VSMain, PSMain, PSCloud | 3 (~2593–2597) → `psoSky`/cloud |

**File to edit:** `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp` — **one commit
per shader**, each behind a one-line file-name constant so rollback is a
1-line revert:

```cpp
// top of CreatePipelines():
static const char* kBuildingShader = "v22/BuildingV2.hlsl";   // was: "BuildingPBR.hlsl"
...
CreateShaderFromFile(kBuildingShader, "VSMain", "vs_5_0", buildingVS, nullptr, nullptr)
```

No root-signature, layout, or PSO-desc changes: the V2 set keeps the shared
b0/b1 binding contract and the `meshLayout`/post layouts. **Order:**
`BuildingV2` → verify → `WaterV2` → verify → `PostV2` → verify →
`AtmosphereSkyV2` → verify. (Order chosen by blast radius: buildings are the
biggest visual surface but easiest to A/B; sky last because the cloud
raymarch interacts with post.)

**Verify (identical shape after each swap):**

```bat
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& set AG3D_RAYTEST=1& set AG3D_SCREENSHOT=F:\WinTemp\v22_swap_%RANDOM%.bmp& set AG3D_SCREENSHOT_FRAME=180& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"HLSL ok" F:\AG3D\Release\editor_log.txt
findstr /c:"RAYTEST" F:\AG3D\Release\editor_log.txt     rem maxErr=0.000px must hold
findstr /c:"RENDER fps=" F:\AG3D\Release\editor_log.txt  rem compare per-pass ms vs baseline
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt
```

Visual: screenshot before/after each swap; accept only if the pass renders
the same scene structure (tonemap differences are expected for `PostV2` —
compare against the `OVERLAY_DISPLAY_SPACE` convention in the legacy
`Overlay.hlsl`, and keep `psoLineDisplay`'s legacy `Overlay.hlsl` PS in this
step; the overlay swap is Step 6's separate path). Perf gate: 33.3 ms budget
via `tools\v22e\bench.py`.

---

### Step 11 — v22rh ReHuman swap

**Shaders:** `src/Shaders/v22rh/{SkinV2,HairV2,EyeV2,ClothV2}.hlsl` — real
HLSL now (matrix 8/8 entries green; the `V22_PLAN.md` R4 stub warning is
obsolete). Contract verified from the sources: same `Frame` b0 / `Object` b1
/ `Bones` b2 (`#ifdef REHUMAN_SKINNED`) layout as the legacy
`ReHumanSkin/Eye/Hair/Cloth.hlsl`, same vertex semantics → same
`meshLayout`/`skinnedLayout`, same PSO descs. **This is a pure file-name
swap in 8 `CreateShaderFromFile` call sites** (~2623–2630 unskinned,
~2637–2644 skinned, all with the `"REHUMAN_SKINNED", "1"` define already in
place).

**File to edit:** `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp`:

```cpp
// one switch at the top of the ReHuman block:
static const char* kReHumanSkinFile  = "v22rh/SkinV2.hlsl";   // was "ReHumanSkin.hlsl"
static const char* kReHumanEyeFile   = "v22rh/EyeV2.hlsl";    // was "ReHumanEye.hlsl"
static const char* kReHumanHairFile  = "v22rh/HairV2.hlsl";   // was "ReHumanHair.hlsl"
static const char* kReHumanClothFile = "v22rh/ClothV2.hlsl";  // was "ReHumanCloth.hlsl"
```

…then replace the 8 literals with the constants. Rollback = restore the four
constants. Do this **last** among shader steps: it needs Step 2 (subfolder
shipping) and benefits from Step 10's stability.

**Verify:**

```bat
:: dxc with the define — the matrix does NOT compile the skinned variants:
dxc -nologo -Ges -T vs_5_0 -E VSMain -D REHUMAN_SKINNED=1 -I F:\AG3D\AG3dC++\src\Shaders ^
    -Fo F:\WinTemp\v22rh_skin_vs.cso F:\AG3D\AG3dC++\src\Shaders\v22rh\SkinV2.hlsl
dxc -nologo -Ges -T ps_5_0 -E PSMain -D REHUMAN_SKINNED=1 -I F:\AG3D\AG3dC++\src\Shaders ^
    -Fo F:\WinTemp\v22rh_skin_ps.cso F:\AG3D\AG3dC++\src\Shaders\v22rh\SkinV2.hlsl
:: (repeat for EyeV2/HairV2/ClothV2 — 8 commands, all must exit 0)
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release -R rehuman_tests --output-on-failure
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --target ag3d_editor --parallel
set AG3D_DEMO_CITY=1& set AG3D_QUIT_AFTER=240& F:\AG3D\Release\v22\ag3d_editor.exe
findstr /c:"HLSL ok" F:\AG3D\Release\editor_log.txt | findstr /c:"v22rh"
findstr /c:"ERROR" F:\AG3D\Release\editor_log.txt
```

Visual (interactive): spawn a ReHuman from the ReHuman panel
(`src/Editor/Tools/ReHumanPanel.cpp`) and check skin SSS/pore specular, hair
anisotropic sheen, eye iris/cornea, cloth sheen vs. the legacy look
(`docs/SHADERS_v22RH.md` §Feature Highlights). Perf: rehuman pass ms in the
RENDER line must stay within the 33.3 ms budget.

---

### Step 12 — Docs, changelog, release gate

1. `ENGINE_DOCS.md` — add a "Changelog (v22)" bullet per landed step (one
   line each, incl. the swapped shader file names and the new CMake targets
   `SettingsV22`, `WeaponsV22`, `BuoyancyV22`).
2. `docs/TESTS_v22.md` — refresh the ctest table (should be all-green now)
   and note the new suites `v22g/v22h/v22i`.
3. Full release gate (everything at once; also the CI entry point):

```bat
cmd /c F:\AG3D\AG3dC++\tools\v22_verify.cmd
python F:\AG3D\AG3dC++\tools\v22e\bench.py --exe-dir F:\AG3D\Release\v22 --runs 3
cmd /c F:\AG3D\AG3dC++\tools\v22e\run_all.cmd
```

`v22_verify.cmd` performs: mtime snapshot of `Release\v17–v21` → configure +
full build → ctest (tolerates exactly one failing suite; with `ragdoll_tests`
fixed, **0** failures are expected — update the script's tolerance note if
you want a strict gate) → dxc matrix via `tools\v22\shader_matrix.py` →
headless editor from `Release\v22` with `AG3D_DEMO_CITY/AG3D_RAYTEST/
AG3D_SCREENSHOT(=180)/AG3D_QUIT_AFTER=240`, asserting `RAYTEST maxErr=0.000`,
`RENDER fps=`, no `ERROR`, `8. Clean shutdown complete`, no
`editor_crash.txt`, and unchanged v17–v21 mtimes.

---

## 5. Risks, traps, and rollback

| # | Risk | Mitigation |
|---|---|---|
| T1 | **Subfolder shaders missing in shipped builds** (§1.4). Every `v22*` runtime load fails with a modal. | Step 2 before any subfolder load; verify with `findstr "SHADER FILE MISSING"`. |
| T2 | **`OverlayV2` b0 is not `FrameCB`** — binding it through the shared root signature corrupts every later pass. | Dedicated `overlayV2RootSig` (Step 6); never reuse the main signature for that draw. |
| T3 | **`CreateShaderFromFile` supports only ONE define** — the v22rh skinned variants rely on the single `REHUMAN_SKINNED` macro already in the call sites; do not add a second macro (e.g. a version define) without changing the helper. | Keep the swap as pure file-name change (Step 11). |
| T4 | **fxc vs dxc mismatch** — the matrix compiles with dxc (promotes to SM 6.0 internally); runtime is fxc SM 5.0. A shader can pass dxc and still fail fxc. | After each shader step, the headless editor run (which fxc-compiles on startup) is the real gate; keep both green. |
| T5 | **Golden-hash breakage** by refactors near RNG/hash/spline code (steps 4, 5, 8). | Tests pin them; never "fix" a failing golden silently — regenerate + document, or revert. |
| T6 | **Perf regression from always-on draw paths** (v22fx empty emitters, interiors, pickups). | Empty-state frame must equal baseline; gate every feature behind a bool; measure with `tools\v22e\bench.py` per step. |
| T7 | **`ragdoll_tests` tolerance in `v22_verify.cmd`** — the script still allows exactly one failing suite; it is fixed now, so *any* failure the gate sees is real. | After Step 12, tighten expectations to 0 failures. |
| T8 | **Parallel agents are actively editing `CMakeLists.txt`** (it changed during this audit: `NavV22`/`v22k` appeared). Re-read it immediately before each CMake edit and keep Step 1/2 edits minimal and append-only. | — |
| T9 | **`AG3D_OUTPUT_DIR` builds overwrite `Release\v22`** — never point `-DAG3D_OUTPUT_DIR` at `v17`–`v21`; the verify gate checks their mtimes. | Use `F:/AG3D/Release/v22` everywhere (as in §3). |

**Rollback strategy:** Steps 3–11 are all additive-with-a-bool or one-constant
swaps. The rollback for any step is: flip the bool to `false` (or restore the
file-name constant) + revert the step's commit. No step requires undoing
another. Steps 1–2 (CMake) rollback = delete the added blocks; they change no
runtime behaviour.

---

## 6. Module ownership quick reference (for hand-backs)

| Module | Owner workstream | Authority doc |
|---|---|---|
| `v22fx`, `v22ui`, `v22rh`, `v22\*` shaders | render-tech | `SHADERS_v22FX.md`, `SHADERS_v22UI.md`, `SHADERS_v22RH.md` |
| `PCGv22`, `PCGv22b` | pcg-coder | `PCG_v22C.md`, `PCG_v22D.md` |
| `AudioV22` | audio agent | `AUDIO_v22.md` |
| `GameplayV22` | gameplay agent | `GAMEPLAY_v22.md` |
| `QualityPresets` | settings agent | `PRESETS_v22.md` |
| verification tooling | general B | `V22_PLAN.md`, `V22E.md`, `TESTS_v22.md` |
| audit/crash context | explore | `AUDIT_v22.md` |

*End of INTEGRATION_v22.md.*

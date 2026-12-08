# AG3D v22 — Plan, Ownership Map and Integration Checklist

**Status:** draft for the v22 lead (main agent).
**Date:** 2026-12-08.
**Scope of this document:** what landed in the `general B` workstream, who owns
what in the v22 wave, what the lead still has to wire up, and what can go
wrong.

> Nothing in this document edits existing files. It records state and hands the
> lead exact, copy-pasteable instructions.

---

## 1. What landed (general agent B — this workstream)

| File | Kind | Purpose |
|------|------|---------|
| `AG3dC++/v22_feature_tests.cpp` | new test | Self-contained `main()` smoke test of the **stable v22 engine surface**: RNG golden stream, `ApproxEqual`, hash golden values, `BuildingVertex` 48-byte layout, AGSC/AGPAK/AGPROJ on-disk version constants. |
| `AG3dC++/tools/v22/compile_v22_tests.cmd` | new tool | `vcvars64` + `cl /std:c++20` compile **and run** of the above without a full CMake configure. |
| `AG3dC++/tools/v22/shader_matrix.py` | new tool | Enumerates **every** VS\*/PS\*/CS\* entry point under `src\Shaders` (recursive) and dxc-compiles each one into `F:\WinTemp\dxc_matrix`, with a log + JSON summary. |
| `AG3dC++/tools/v22/bench.cmd` | new tool | Perf/stability smoke bench: shader-matrix wall clock, feature-test build+run, 5× repeated-run output stability. |
| `AG3dC++/docs/V22_PLAN.md` | new doc | This file. |

No existing file was modified by agent B. CMake registration, `ENGINE_DOCS.md`
changelog entries and shader swaps are the lead's job (§4).

---

## 2. Agent ownership map (v22 wave)

| Agent | Model / workstream | Owns (write access) | Landed in v22 |
|-------|--------------------|---------------------|---------------|
| **main (lead)** | integration | `CMakeLists.txt`, `ENGINE_DOCS.md`, `Release\v22`, `tools\v22_verify.cmd` | Shutdown double-free fix (audit S1), defensive texture/particle guards, editor per-frame perf pass, `ProjectSerializer` archive **v2** with section table, `tools\v22_verify.cmd` (40-entry dxc gate), ragdoll energy-pump fix. |
| **general A** | tests + docs | `*_tests.cpp` (existing), `ENGINE_DOCS.md` changelog, `docs/TESTS_v22.md` | Extended `SceneSerializer_tests.cpp` with `.agproj` round-trip / legacy-v1 / corruption cases; recorded the v22 ctest baseline (17/18, `ragdoll_tests` failing) in `docs/TESTS_v22.md`. |
| **general B (this)** | verification tooling | new `v22_*_tests.cpp`, new `tools/v22/*`, `docs/V22_PLAN.md` | `v22_feature_tests.cpp` + compile/bench/shader-matrix tooling (§1). |
| **general D** | world/streaming tests | new `v22d_streaming_tests.cpp`, `docs/V22D.md` | Octree 10k-query, `WorldStreamer` tier hysteresis, terrain-partition determinism suite. |
| **pcg-coder** | procedural content | `src/PCG/**` | `src/PCG/v22/` — `InteriorGenerator` (floor plans + door graph), `StreetFurniture` (deterministic props along lane splines), `BridgeGenerator` (overpass meshes). `src/PCG/v22b/` — `DistrictTheming` + `CityStyleProfile` (per-district archetype weights, palettes, Miami/Leonida/NightCity profiles) with `v22pcgd_tests.cpp` (860 checks) and `docs/PCG_v22D.md`. |
| **render-tech** | shaders / renderer | `src/Shaders/**`, `src/Renderer/**` | `src/Shaders/v22fx/` (Particle/Explosion/Rain/MuzzleFlash, 9 entry points), `src/Shaders/v22rh/` (ReHuman V2 set — **headers/stubs only, see R4**), `src/Shaders/v22ui/OverlayV2.hlsl` (2 entry points), `src/Shaders/v22/AG3DV22Common.hlsli` (shared helpers, `AG_`-prefixed so it cannot collide with `AG3DCommon.hlsli`). Docs: `SHADERS_v22FX.md`, `SHADERS_v22RH.md`, `SHADERS_v22UI.md`. |
| **explore** | read-only audit | `docs/AUDIT_v22.md` | Crash root-cause (double-free of `whiteTexture`), contract table, 10 perf hotspots, 5 determinism violations. |

**Collision rule that worked:** agent B's `v22_feature_tests.cpp` includes
`src/PCG/BuildingGenerator.h` **for the `BuildingVertex` layout only**. It
uses no PCG symbol and links no PCG library, so PCG-side churn cannot break it.
See §5 (I1) for the residual risk.

---

## 3. Shader matrix result (agent B, `tools/v22/shader_matrix.py`)

Run on the working tree at 2026-12-08 22:37:35 with
`dxc.exe 1.9 (10.0.26100.0)`, targets `vs_5_0` / `ps_5_0` / `cs_5_0`,
`-Ges`, include root `src\Shaders`.

```
shader dir  : F:\AG3D\AG3dC++\src\Shaders
out dir     : F:\WinTemp\dxc_matrix
shaders     : 26
entry points: 51

compiled 51/51 entry points in 2.4s, 0 failure(s)
```

**All 51 entry points compile.** Per file:

| Shader | Entry points | Result |
|--------|--------------|--------|
| `AtmosphereSky.hlsl` | `VSMain` (vs), `PSMain` (ps), `PSCloud` (ps) | 3/3 ok |
| `BuildingPBR.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `CloudComposite.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `Overlay.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `PostProcess.hlsl` | `VSFullscreen`, `PSBright`, `PSDownsample`, `PSUpsample`, `PSComposite`, `PSFxaa` | 6/6 ok |
| `ProceduralWater.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `PropPBR.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `ReHumanCloth.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `ReHumanEye.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `ReHumanHair.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `ReHumanSkin.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `RoadPBR.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `Terrain.hlsl` | `VSMain`, `VSShadow`, `PSMain` | 3/3 ok |
| `TerrainSandSimulation.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `TreeFoliage.hlsl` | `VSMain`, `VSShadow`, `PSMain`, `PSShadow` | 4/4 ok |
| `WaterSimulation.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `v22fx/ExplosionV2.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `v22fx/MuzzleFlashV2.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `v22fx/ParticleV2.hlsl` | `VSMain`, `PSMain` | 2/2 ok |
| `v22fx/RainV2.hlsl` | `VSMain`, `PSMain`, `CSMain` (cs) | 3/3 ok |
| `v22ui/OverlayV2.hlsl` | `VSMain`, `PSMain` | 2/2 ok |

**Files with no entry point (helper libraries, correctly skipped):**
`PhotorealWeathering.hlsl`, `v22rh/ClothV2.hlsl`, `v22rh/EyeV2.hlsl`,
`v22rh/HairV2.hlsl`, `v22rh/SkinV2.hlsl`.

Artifacts: `F:\WinTemp\dxc_matrix\shader_matrix.log`,
`F:\WinTemp\dxc_matrix\shader_matrix_summary.json`,
plus one `.cso` per entry point.

**Coverage delta vs. the existing gate.** `tools/v22_verify.cmd` hard-codes a
40-entry job list that predates `v22fx/`, `v22ui/` and `v22rh/`. The matrix
finds **51** — 11 more. `v22fx` (9) and `v22ui` (2) are the real additions and
both compile. The script also discovers entry points by **parsing the HLSL
source**, so it does not need to be updated when a new shader lands; the
hard-coded list in `v22_verify.cmd` does (see §4.2, item 3).

**Known non-failure noise:** dxc prints `Promoting older shader model profile
to 6.0 version.` for every `*_5_0` target and `Initializer of external global
will be ignored` for the three `AG3DCommon.hlsli` globals. Both are warnings,
exit code 0.

---

## 4. Integration checklist for the lead

### 4.1 CMake wiring (required — `CMakeLists.txt` is not mine to edit)

Inside the existing `if(BUILD_TESTING)` block in `AG3dC++/CMakeLists.txt`,
add:

```cmake
    # v22 feature surface: RNG/hash/vertex-layout/serializer-version golden tests.
    add_executable(v22_feature_tests v22_feature_tests.cpp)
    target_link_libraries(v22_feature_tests PRIVATE SceneSerializer ProjectSerializer)
    add_test(NAME v22_feature_tests COMMAND v22_feature_tests)
```

This exact snippet was validated in a scratch CMake project that mirrors the
repo's `include_directories()` block (`AG3dC++`, `vendor/tinygltf`,
`vendor/nlohmann`) and the two library targets:

```
1/1 Test #1: v22_feature_tests ................   Passed    0.06 sec
100% tests passed out of 1
```

Also wire the other two new v22 suites (agents D and pcg-coder). Both are
plain `main()` executables and need their sources listed explicitly:

```cmake
    # v22 world streaming / spatial indexing (general D).
    add_executable(v22d_streaming_tests v22d_streaming_tests.cpp)
    target_link_libraries(v22d_streaming_tests PRIVATE WorldStreaming)
    add_test(NAME v22d_streaming_tests COMMAND v22d_streaming_tests)

    # v22 district theming / city style profiles (pcg-coder).
    add_library(PCGV22B STATIC
        src/PCG/v22b/DistrictTheming.cpp
        src/PCG/v22b/CityStyleProfile.cpp
    )
    target_include_directories(PCGV22B PUBLIC src)
    add_executable(v22pcgd_tests v22pcgd_tests.cpp)
    target_link_libraries(v22pcgd_tests PRIVATE PCGV22B)
    add_test(NAME v22pcgd_tests COMMAND v22pcgd_tests)
```

`v22pcgd_tests.cpp` uses `#include "PCG/v22b/DistrictTheming.h"`, so the target
needs `src` on the include path (`target_include_directories(... PUBLIC src)`).

If pcg-coder lands `src/PCG/v22/` (`InteriorGenerator`, `StreetFurniture`,
`BridgeGenerator`), add a `PCGV22` static library and its own test target the
same way — but confirm with pcg-coder first whether a test file exists for it.

### 4.2 Shader swaps

1. **Do not swap `v22rh/*.hlsl` yet.** They are documentation headers, not
   HLSL: each one contains only a comment block plus `#include <cstddef>`.
   `dxc` fails on them with `fatal error: 'cstddef' file not found`. They are
   intentionally excluded from the matrix because they declare no entry point.
   They must be replaced with real HLSL (or renamed to `.h`) before any
   `CreateShaderFromFile("v22rh/SkinV2.hlsl", ...)` call lands — see R4.
2. **v22fx and v22ui compile but are not wired.** `v22fx` (particle, explosion,
   rain, muzzle flash) and `v22ui/OverlayV2.hlsl` need PSO creation, vertex
   buffer setup and draw calls in `EditorApp.cpp`. `docs/SHADERS_v22FX.md` and
   `docs/SHADERS_v22UI.md` contain the full integration checklists. Agent B
   verified only that they **compile**; runtime binding is untested.
3. **Extend the dxc gate in `tools/v22_verify.cmd`.** Its hard-coded job list
   has 40 entries and misses the 11 from `v22fx/` + `v22ui/`. Either paste the
   11 new lines or replace the block with a call to the new discovery tool:
   ```
   python tools\v22\shader_matrix.py --out-dir %DXCOUT%
   ```
   (it exits non-zero on the first failure and writes its own log).
4. **`src/Shaders/v22/AG3DV22Common.hlsli`** is a shared header only — no
   entry points of its own. It is already covered by the recursive scan of
   `shader_matrix.py` for every shader that includes it. Its `AG_`-prefixed
   symbols are deliberately distinct from `AG3DCommon.hlsli` so both can be
   included in one translation unit.

### 4.3 Docs and changelog

- Add to `ENGINE_DOCS.md` §"Changelog (v22)" a `[general B]` bullet:
  - `v22_feature_tests.cpp` pins the deterministic RNG golden stream, hash
    golden values, the 48-byte `BuildingVertex` layout and the AGSC/AGPAK/
    AGPROJ on-disk version constants (AGSC scene v4, AGPAK v1, AGPROJ v2).
  - `tools/v22/shader_matrix.py` discovers and dxc-compiles **all** VS\*/PS\*/
    CS\* entry points in `src\Shaders` (51 at the time of writing, 51/51 pass)
    instead of a hard-coded list; `tools/v22/compile_v22_tests.cmd` builds and
    runs the feature test without CMake; `tools/v22/bench.cmd` times the
    matrix and checks 5× repeated-run output stability.
- Update `docs/TESTS_v22.md` with the post-wiring ctest table (expect 21/21
  or 20/21 with the known `ragdoll_tests` failure).

### 4.4 Release gate

```bash
cmake -S F:\AG3D\AG3dC++ -B F:\AG3D\AG3dC++\build_v22 -G "Visual Studio 18 2026" -A x64 \
      -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22 -DBUILD_TESTING=ON
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --parallel
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
cmd /c F:\AG3D\AG3dC++\tools\v22_verify.cmd
```

`tools\v22_verify.cmd` currently tolerates exactly one failing suite
(`ragdoll_tests`). If any **other** suite fails, the script aborts with
`FAIL`. `v22_feature_tests` must be green before the script can pass.

---

## 5. Verification status (agent B)

| Check | Command | Result |
|-------|---------|--------|
| Feature test compiles (standalone, `cl /std:c++20`) | `cmd /c tools\v22\compile_v22_tests.cmd` | **PASS**, 0 warnings |
| Feature test runs | same script | **PASS** — `All v22 feature tests passed.` |
| CMake wiring of the new test (scratch project, repo include dirs) | `cmake --build build --config Release --target v22_feature_tests` + `ctest` | **PASS** — `1/1 Passed` |
| Shader matrix | `python tools\v22\shader_matrix.py` | **PASS** — 51/51 entry points, 0 failures, 2.4 s |
| Bench | `cmd /c tools\v22\bench.cmd` | **PASS** — 51 entries / 0 failures / 2.5 s wall; 5/5 repeated runs byte-identical |
| Full repo build (agent B's own build dir) | `cmake --build ... --config Release --parallel` | **PASS** — editor + all 18 test targets |
| Full repo ctest baseline | `ctest --test-dir ... -C Release` | **17/18 pass**; only `ragdoll_tests` fails (known, documented in `docs/TESTS_v22.md` as out of scope for v22) |

The baseline ctest run was done on a tree that already contained the v22
source work; `ragdoll_tests` still reports 4 failed checks
(`gravity should lower the centre of mass`, two
`joint distance should stay near its rest length`, `animation blending should
pull bones toward the pose`). This matches the accepted exception already
encoded in `tools\v22_verify.cmd`.

---

## 6. Risks

| # | Risk | Severity | Mitigation / owner |
|---|------|----------|---------------------|
| **R1** | **CMake wiring is not done.** `v22_feature_tests.cpp` exists but is not registered, so `ctest` will not run it. `tools/v22_verify.cmd` will not catch a regression in it. | High | Lead: apply §4.1 verbatim. Verified working in a scratch project. |
| **R2** | **`v22rh/*.hlsl` are not HLSL.** They `#include <cstddef>` and contain no entry points, so `dxc` fails on them. If the lead wires `CreateShaderFromFile("v22rh/SkinV2.hlsl", ...)` the editor shows a modal "HLSL compile failed" box at startup. | High | render-tech: land real HLSL or rename to `.h`. Lead: do not wire v22rh yet (§4.2 item 1). `shader_matrix.py` reports them under "files without an entry point" so they never mask a real failure. |
| **R3** | **`src/PCG/v22/` and `src/PCG/v22b/` are not in CMake.** `v22pcgd_tests.cpp` compiles standalone but is not a target; `src/PCG/v22/` (`InteriorGenerator`, `StreetFurniture`, `BridgeGenerator`) has no library target and no test target at all. | Medium | Lead + pcg-coder: agree the library split, then wire (§4.1). |
| **R4** | **`v22fx` / `v22ui` shaders compile but are unwired.** They are green in the matrix but no PSO or draw call exists, so a visual feature claimed in the changelog would not actually render. | Medium | render-tech + lead: use the checklists in `docs/SHADERS_v22FX.md` / `docs/SHADERS_v22UI.md`. Do not claim them as shipped features until the editor run in `v22_verify.cmd` shows them. |
| **R5** | **`v22_feature_tests.cpp` includes `src/PCG/BuildingGenerator.h`** for the `BuildingVertex` layout only. If pcg-coder changes the vertex layout (the contract says 48 bytes stays), the `static_assert` fires and the suite fails — which is the *intended* behaviour, but it can look like a PCG bug. | Low | The static_assert is the point of the check. If pcg-coder legitimately changes the layout, the v22 contract in `ENGINE_DOCS.md` must change too, and this assert with it. |
| **R6** | **Golden values are frozen.** The RNG and hash goldens were computed from an independent Python model of the documented algorithms. If a future agent "improves" the RNG or the hash mixer, this suite fails. That is intended (determinism is a contract), but it must be a deliberate, documented change — not a silent refactor. | Low | Document any RNG/hash change in `ENGINE_DOCS.md` and regenerate the goldens in the same commit. |
| **R7** | **`ragdoll_tests` still fails** (4 checks). `tools/v22_verify.cmd` tolerates exactly this one suite. If it regresses to failing *more* suites, the verify script aborts. | Medium | Known and accepted for v22 (`docs/TESTS_v22.md`). A proper solver redesign is out of scope. |
| **R8** | **Shader model contract.** Everything compiles as `*_5_0`, but dxc promotes those profiles to 6.0 internally. The engine still uses `D3DCompile` (fxc) with `vs_5_0`/`ps_5_0` targets at runtime, so the dxc matrix is a *syntax/semantics* gate, not a byte-identical preview of what fxc emits. | Low | `tools/validate_shaders.py` still runs fxc over the runtime list; keep both gates. Never raise the profile above 5.0 without updating `ENGINE_DOCS.md` and `Website/index.html` (audit notes the website already mis-claims SM 6.0+). |
| **R9** | **Untracked helper files in the repo root** (`args.rsp`, `dir.txt`, `test_minimal.cpp`, `test_vector3.cpp`) and `tools/v22d/*.bat` scratch scripts. They are build detritus from the agent wave. | Low | Lead: delete before the release commit; they are not referenced by any CMake target. |
| **R10** | **The `v22_feature_tests` binary writes temp files** (`ag3d_v22_feature_scene.*`, `ag3d_v22_feature_project.*`) into `%TEMP%` and removes them at the end of the test. A crash mid-test would leave them behind. | Low | Harmless; they are in the system temp directory and are overwritten on the next run. |
| **R11** | **Two agents write `tools/v22/`.** Agent B owns `compile_v22_tests.cmd`, `shader_matrix.py`, `bench.cmd`. If the lead adds `tools/v22_verify.cmd`-style helpers into the same folder, name them distinctly (`v22_verify.cmd` already lives one level up in `tools/`, so there is no clash today). | Low | Keep new helper names unique inside `tools/v22/`. |
| **R12** | **`src/Shaders/v22/` currently holds only a shared `.hlsli`.** If render-tech lands new `.hlsl` files there later, the recursive matrix picks them up automatically — but `tools/v22_verify.cmd`'s hard-coded list will *not*, so the two gates will disagree until the list is refreshed. | Low | Lead: switch `v22_verify.cmd` to the discovery script (§4.2 item 3). |

---

## 7. Quick reference for the lead

```bash
# 1. build + run the new feature test, no CMake needed
cmd /c F:\AG3D\AG3dC++\tools\v22\compile_v22_tests.cmd

# 2. compile every shader entry point (51 at time of writing)
python F:\AG3D\AG3dC++\tools\v22\shader_matrix.py

# 3. bench + repeated-run stability
cmd /c F:\AG3D\AG3dC++\tools\v22\bench.cmd
```

All three write only to `F:\WinTemp\opencode\v22` and `F:\WinTemp\dxc_matrix`.
They never touch `Release\v17`-`Release\v21`.

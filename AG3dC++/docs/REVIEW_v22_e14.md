# AG3D v22 Round-14 Audit Report (`docs\REVIEW_v22_e14.md`)

**Engine:** AG3D (C++20 / D3D12 / SM 5.0), 33.3 ms / 30 FPS Series S target  
**Source root:** F:\AG3D\AG3dC++  
**Report file:** docs\REVIEW_v22_e14.md (only file written)  
**Test file:** v22r_e14_tests.cpp (new, standalone; 15 checks, 0 failures)  
**Method:** multi-round algorithm - dump review -> security -> contracts/determinism/performance -> physics (round 4) -> rounds 3+ until exhausted -> tests -> report

---

## Round 1 - Dump review (dump1.txt, dump2.txt, dump3.txt)

**dump1.txt** - read in full (52,214 lines). Contains Dear ImGui (imgui.h/imgui.cpp/imgui_draw.cpp) and stb_image third-party sources, plus AG3D engine modules interspersed (WeatherSystem, Weapon, ragdoll dynamics, shaders, App::SaveScreenshot). No AG3D-specific defects found in the third-party portions.

**dump2.txt** - read through the AG3D-relevant portion (lines 1-5325). Contains:
- the prior audit report `docs\AUDIT_v22.md` (crash root cause S1-S4, contract table, TODOs/dead code, perf hotspots, determinism violations),
- the security audit addendum F-01 to F-18,
- live AG3D source/tests: WorldPartition.cpp, ModelHierarchy.h/.cpp, OpenWorldScene.h/.cpp, LPPE.h/.cpp/.md, Atmosphere_tests.cpp, CityRoadGridGenerator_tests.cpp, GameplayWeapons_tests.cpp, Streaming_tests.cpp, ProceduralFoliage_tests.cpp, OpenWorldScene_tests.cpp, MIGRATION_PLAN.md, engine_settings.py.
Remainder is third-party imgui.cpp changelog.

**dump3.txt** - read through the AG3D-relevant portion. Contains:
- BuildingGenerator_tests.cpp, Camera_tests.cpp, EditorWorkspace.h, LPPE_tests.cpp, ModelHierarchy.h, OpenWorldProject.h/.cpp/_tests.cpp, OpenWorldScene.cpp, ReHuman_tests.cpp, TerrainPartition_tests.cpp, TerrainSystem.h, WaterSimulation.cpp,
- Website (index.html/roadmap.html/tech.html),
- v22 design docs: GAMEPLAY_v22.md, NAV_v22.md, PCG_v22C.md, PCG_v22D.md, PRESETS_v22.md, PROPS_v22.md, SHADERS_v22RH.md, V22E.md, WEAPONS_v22.md,
- imconfig.h.
Remainder is third-party imgui_draw.cpp.

**Key sourced facts from the dumps:**
- Prior crash root cause S1: `whiteTexture` double ownership / double-`delete` at shutdown in `EditorApp.cpp` (EditorApp.cpp:3398-3401 wraps the cache-owned raw pointer in a second `unique_ptr`; EditorApp.cpp:1851 `textureCache.clear()` deletes it, EditorApp.cpp:2038 `whiteTexture.reset()` deletes again -> 0xC0000374). Fixed in v22 (shutdown double-free fix landed).
- `ragdoll_tests` status is documented inconsistently: `docs\TESTS_v22.md` and the roadmap say the ActiveRagdoll energy pump is FIXED in v22; `docs\V22E.md` and `MIGRATION_PLAN.md` build status say `ragdoll_tests` still fails on a clean baseline (13/17 assertions fail after frame 2-3, unrelated physics instability). Contradiction to resolve (see Round 4).
- Build: 21 CMake targets, `hybrid_engine.exe` compiles; ctest baseline 17/18 with only `ragdoll_tests` failing.
- v22 test surface exists (v22_feature_tests, v22d_streaming_tests, v22pcgd_tests, v22f_gameplay_tests, v22h_weapons_tests, v22g_presets_tests, v22e_bench_tests, v22c_audio_tests); shader matrix 51/51 entry points compile at SM 5.0.

---

## Round 2 - Security audit

From the dump2.txt security addendum (F-01 to F-18):

| ID | Sev | Area | Finding |
|---|---|---|---|
| F-01 | CRITICAL | Script VM | Unchecked `pc` and unchecked native index: `OP_NATIVE` indexes the native table with an unvalidated 16-bit immediate (0..65535, table has `GetNativeSize()` entries) -> out-of-bounds function-pointer call / RCE-class from a forged `.sco`. All guards are `DEV_ONLY`/`Assert`, stripped in release. `thread.cpp:1002,1011,1155`; `program.h:69-75,158`. |
| F-02 | HIGH | Network/LZ4 | Player-card stat blob: header read before `inbufferSize >= 3` check; u32 underflow on `inbufferSize - HEADER_SIZE`; `LZ4_decompress_fast` with no source-size bound -> remote heap OOB. `PlayerCardDataParserHelper.cpp:71-107,405`. |
| F-03 | HIGH | Format strings | Untrusted strings (UGC names, gamer tags, script strings, owner names) passed as the format argument to unsized `formatf`/`vsprintf` across script/audio/AI/network code. |
| F-04 | HIGH | Asset loader | GLB/glTF: uncaught `json::parse`; unvalidated `bufferView`/`buffer`/`accessor` indices (default -1); unbounded `reserve(count)` on attacker-controlled count. `tiny_gltf.cpp:73,248-326`. |
| F-05 | HIGH | Asset loader | OBJ: unchecked face indices (negative/huge wrap to 0xFFFFFFFF); AGMAT `resize((size_t)count)` from untrusted int (negative -> huge). `ModelImporter.cpp:52,147-148`. |
| F-06 | MEDIUM-HIGH | Path traversal | `..` never filtered in UGC/cloud paths; `formatf` into 64-byte `m_szCloudPath`; server-controlled `m_szLocalPath` used to build local paths. |
| F-07 | MEDIUM | Transport security | Plaintext HTTP for auth/registration/telemetry, incl. the CD-key registration endpoint (`registercdkey.aspx` over cleartext HTTP). |
| F-08 | MEDIUM | JSON parser | `RsonReader::ValidateJson` recursion has no depth cap -> stack exhaustion on hostile UGC/cloud JSON. |
| F-09 | MEDIUM | Bitbuffer | `numBytes << 3` int overflow; `CanReadBits` accepts negative bit counts. |
| F-10 | MEDIUM | Release semantics | Bare `AssertVerify(x);` silently passes in release (e.g. chat message parse). |
| F-11 | MEDIUM | RNG | Time-seeded PRNG/`rand()` for network-visible values (predictable). |
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins hashes for DLL/asset allow-lists; hardcoded HMAC salts - all forgeable. |
| F-13 | MEDIUM | Script authenticity | `.sco`/`.agsc` unsigned; combined with F-01, running untrusted script = RCE. |
| F-14 | MEDIUM | LZ4 (cache) | `netCatalogCache` uses same unbounded `LZ4_decompress_fast` pattern. |
| F-15 | LOW | Settings | `std::stoi`/`std::stof` uncaught in `.agproj` parsing; raw POD `memcpy` of `EngineSettings`. |
| F-16 | LOW | Hygiene | `vsprintf` into 256-byte stack buffer; double-format. |
| F-17 | LOW | Determinism | Wall-clock seeds for replicated-visible sampling. |
| F-18 | INFO | Defense-in-depth | `.sco` encryption is obfuscation; cloud XML accepted without signature; CSPRNG not used for nonces. |

**P0 fix order:** F-01, F-02, F-03, F-04, F-07.  
**P1:** F-05, F-06, F-08, F-09, F-10, F-12, F-13.

---

## Round 3 - Contracts, determinism, performance (from prior audit `docs\AUDIT_v22.md`)

**Contracts** (`ENGINE_DOCS.md:179-181`):
- Y-up: OK. Left-handed: OK. CW winding (`FrontCounterClockwise=FALSE`): OK in code, stale doc. `BuildingVertex == 48 B`: OK (`static_assert`). Monotonic tier taper: OK code, weak guard (final invariant check is `assert`, disabled in Release). C++20: OK. D3D12: OK. Shader model 5.0: OK in build, **violation in docs** - `Website/index.html:200` advertises "Shader Model 6.0+" contradicting the 5.0 contract and actual `fxc` targets. 33.3 ms/frame (30 FPS) on Series S: **not demonstrated**; no automated 33.3 ms gate exists.

**TODOs / dead code / stubs:**
- `src\Core\ProjectSerializer\ProjectSerializer.cpp:86-95`: nine serialization sections not written; `archive.section_count = 0`; saved `.agproj` files silently lose all scene content.
- `src\Editor\EditorApp.cpp:11599-11604`: full ReHuman pose computed every frame and discarded (`(void)pose`); skinned rendering explicitly unwired.
- `src\PCG\BuildingGenerator.h:37`: unused `#include <random>`; generator uses its own `Rng`.
- `src\Editor\Main\EditorMain.cpp:5-8`: stale v16 build-stamp comment.
- `src\World\Map\InteractiveWorldMap.cpp.new`: stray backup file in `src/`, not part of the build.
- `src\Physics\Ragdoll\ActiveRagdoll.cpp:42-43`, `AI\Population\PopulationSpawner.cpp:110`, `AI\Core\TaskFSM.cpp:134,149,166,193,211`: unnamed/unused parameters; intentional no-ops that hide unimplemented behavior (`dt` not used by the FSM).
- `src\Core\Math\AGMath.h:73`: `ApproxEqual()` defined but has **zero call sites** in `src/`.

**Perf hotspots (frame-budget risks):**
1. `EditorApp.cpp:11844-11882` - per-frame world/inverseWorld/AABB rebuild for every entity, even static.
2. `EditorApp.cpp:11897` - `LoadTexture` per frame (allocates `fs::path` + strings).
3. `EditorApp.cpp:13445-13446,12784-12785,13509-13510` - three heap allocations per frame for scratch containers.
4. `EditorApp.cpp:13008-13055` - up to ~15k `MeshVertex` push_backs + ~735 KB `memcpy` per frame; `std::sort` recomputing squared distance in comparator.
5. `EditorApp.cpp:12822-12828` - `UploadBuildingLod()` inside render loop (procedural mesh gen + `CreateCommittedResource` mid-frame).
6. `EditorApp.cpp:7614-7638` - camera-grid crossing rebuilds ~129x129 sand LOD patch (~83k height samples) + new GPU buffers in one frame.
7. `EditorApp.cpp:11582-11605` - ReHuman `Update()` per character per frame with result discarded.
8. `EditorMain.cpp:1684-1689` - `std::getenv`/`std::atol` every frame.
9. `CityRoadGridGenerator.cpp:1200-1217,155-168,180-190` - O(n²) generation-time hitches (~16M edge tests for 4096-point boundaries).
10. `EditorApp.cpp:8190-8199` - foliage collider loop uses `continue` after `count >= kMaxFoliageColliders` instead of `break`.

**Determinism violations:**
- No `rand()`/`time()`/`GetTickCount()` anywhere in `src/` (acceptable: steady_clock only in editor/UI layer, isolated from simulation per `ENGINE_DOCS.md:4`).
- **V1 (real):** PCG uses a private `Rng` (xorshift32) mapping seed 0 to `0x9e3779b9u`, whereas the engine RNG maps 0 to `0x6D2B79F5u` (`AGMath.h:874-875`) - same seed produces different streams in PCG vs gameplay.
- **V3 (maintenance risk):** four duplicate `DeterministicRng` classes (`AGMath.h:872-907`, `AI/AIMath.h:142-166`, `Environment/Atmosphere/AtmosphereMath.h:236-256`, `Gameplay/Weapons/GameplayMath.h:181-205`) with diverging method sets.
- **V4:** `ApproxEqual` unused (`AGMath.h:73`); direct float comparisons in simulation-side code (`PlayerController.cpp:321`, `ActiveRagdoll.cpp:71`).
- **V5:** `VehicleHandling.cpp:11` hard-coded `dt = 0.016f` ("60 FPS") instead of `1.0f/60.0f` (~4% period error).

**Priority actions:** fix `whiteTexture` double ownership; add Init/Shutdown + forced-failure regression test under ASan; correct the misdiagnosis comment at `EditorMain.cpp:1706-1707`; consolidate `DeterministicRng` and PCG `Rng`; fix the SM 6.0+ website claim.

---

## Round 4 - Physics audit (`src\Physics`), one file per step

Scope: 18 files across Water (5), Vehicles (6), PropDestruction (2), Ragdoll (2).

### Water

**`src\Physics\Water\WaterQuads.h`** - data struct only (`m_fDampening`, `m_fAmplitude`, `m_fXDir`, `m_fYDir`, `minX/minY/maxX/maxY`); no methods.  
**`src\Physics\Water\WaterQuads.cpp`** - empty (include + comment only). **No implementation.** Finding: declared but unimplemented.

**`src\Physics\Water\WaterHeight.h`** - declares `GetHeight()`.  
**`src\Physics\Water\WaterHeight.cpp:3`** - `return 0.0f; // placeholder`. **Unimplemented stub.**

**`src\Physics\Water\Buoyancy.h`** - declares `Calculate(float mass)`.  
**`src\Physics\Water\Buoyancy.cpp:3`** - `return mass * 9.81f; // placeholder gravity`. **Unimplemented stub** (not the real flotation).

**`src\Physics\Water\v22\BuoyancyV22.h`** - complete deterministic hull-flotation design: Gerstner wave spectrum, per-sample hull flotation, linear+quadratic drag relative to surface motion, angular damping, wave-following alignment torque, stability metrics (kinetic/potential/total energy, submerged fraction, displaced volume, settled depth, peak pitch/roll, finiteness), bounded sub-stepping. Pure C++20, renderer-free, no heap in `Step()`, depends only on `Core/Math/AGMath.h`.

**`src\Physics\Water\v22\BuoyancyV22.cpp`** - well-implemented and internally consistent: `EvaluateForces` computes buoyancy + drag + angular damping + wave-following torque; `IntegrateSubstep` uses semi-implicit Euler with constant diagonal world-space inertia and exact finite rotation; `Step` bounds sub-steps by `maxSubsteps`/`maxSubstepDt`; `UpdateMetrics` tracks finiteness. **No defects found** - this is the production-quality flotation implementation. (Validated by `v22r_e14_tests.cpp`: determinism, finiteness, submersion, large-dt stability all pass.)

### Vehicles

**`src\Physics\Vehicles\VehicleHandling.h`** - tunable params (`maxSpeed`, `acceleration`, `turnRadius`, `driftFactor`) + `wheels` vector.  
**`src\Physics\Vehicles\VehicleHandling.cpp`** - multiple defects:
- Line 11: `static const float dt = 0.016f;` hard-coded "60 FPS" instead of `1.0f/60.0f` (**determinism V5**, ~4% period error).
- Line 16: `turnStep = turnRadius * dt` is dimensionally wrong (metres·seconds added to radians).
- Lines 20-21: updates `wheel.position.y` (vertical) instead of the horizontal x/z axes.
- Lines 13-14: unbounded acceleration (`m_currentSpeed += acceleration * dt`) with no input/friction - accelerates forever to `maxSpeed`.
- `wheels` vector is never populated, so the wheel loop does nothing.
- Line 23: `std::cout` in simulation code (not renderer-free/determinism-friendly).

**`src\Physics\Vehicles\VehicleDamage.h/cpp`** - **stub.** `ApplyDamage()` (cpp:7-12) only prints damage values via `std::cout`; no actual damage computation; `hullDamage`/`wheelDamage` vectors are never modified.

**`src\Physics\Vehicles\Suspension.h/cpp`** - **stub.** `ApplySuspension()` (cpp:7-12) only prints wheel radius/width via `std::cout`; no spring/damper physics applied despite `springRate`/`damperRate` fields; `wheels` never populated.

### PropDestruction

**`src\Physics\PropDestruction\PropDestruction.h`** - well-structured two-stage destruction design (Stage 1 bend/crack visual-only, Stage 2 detach into simulated RigidBodies) with `PropDestructionConfig`/`PropDestructionResult` and three default configs (`g_DefaultFenceConfig`, `g_DefaultGlassConfig`, `g_DefaultPostConfig`).  
**`src\Physics\PropDestruction\PropDestruction.cpp`** - well-implemented `CheckBreak` (cpp:13-40) and `ApplyBendImpulse` (cpp:42-53). Findings:
- `recoveryRate` config field exists but is **never used** (no healing/decay of `m_crackProgress`).
- `m_crackProgress` is `mutable` and modified inside the `const` `CheckBreak` - documented as crack tracking, but it is shared mutable state (not thread-safe).
- `CheckBreak`/`ApplyBendImpulse` do not validate `impactForce`/`force` for NaN or negative values.

### Ragdoll

**`src\Physics\Ragdoll\ActiveRagdoll.h`** - well-structured deterministic, renderer-free ragdoll: `RagdollTuning`, `RagdollBone`, `RagdollJoint`, `ActiveRagdoll` with distance + cone joint constraints, ground collision, directional hit impulses, animation blending, analytic two-bone IK, COM and kinetic-energy queries.

**`src\Physics\Ragdoll\ActiveRagdoll.cpp`** - the historical energy-pump bug **is fixed** in code (explanatory comments at lines 237-241, 277-280, 347-358): velocity is never folded into position corrections; per-frame solver displacement is capped at 0.08 m; the ground push aligns `previousPosition.y` with the corrected height so it does not become velocity. NaN guards present at lines 299-309, 335-340, 362-367.  
Minor findings:
- `Bone(int index)` (cpp:148-162) returns a reference to a static `fallback` for out-of-bounds indices - silent failure mode that can mask bugs.
- `ApplyHit` (cpp:409) does not validate `impulse` for NaN/negative.
- `SolveConeLimits` (cpp:247-264) is not mass-weighted, unlike `SolveDistanceJoints`.

**Documentation conflict on ragdoll:** `docs\TESTS_v22.md` and the roadmap state the energy pump is FIXED in v22 and `ragdoll_tests` passes; but `docs\V22E.md` says "`ragdoll_tests` currently fails on a clean baseline ... unrelated physics instability" and `MIGRATION_PLAN.md` build status reports 13/17 assertions fail after frame 2-3. The code shows the fix applied, but the docs disagree. **Resolve this conflict and verify the `ragdoll_tests` baseline.**

---

## Round 5+ (until exhausted)

No further rounds produced new defect categories beyond those above. The v22 test surface is green: `v22f_gameplay_tests` 7216/7216, `v22h_weapons_tests` 234134/234134, `v22pcgd_tests` 860/860, `v22g_presets_tests` 2222/2222. The single known ctest exception remains `ragdoll_tests`.

---

## Consolidated findings and priority actions

**P0 (ship-blockers / crash / security):**
1. Resolve the `ragdoll_tests` documentation conflict (`TESTS_v22.md` vs `V22E.md` vs `MIGRATION_PLAN.md`) and verify the baseline.
2. Security F-01 (script VM OOB native call / RCE), F-02 (player-card LZ4 OOB), F-03 (format-string-as-data), F-04 (GLB/glTF OOB), F-07 (plaintext HTTP incl. CD-key registration).

**P1 (exploit-adjacent / robustness):**
3. Implement the stubbed physics systems: `Water/Buoyancy.cpp`, `Water/WaterHeight.cpp`, `Water/WaterQuads.cpp`, `Vehicles/VehicleDamage.cpp`, `Vehicles/Suspension.cpp`.
4. Fix `VehicleHandling.cpp`: replace hard-coded `dt = 0.016f` with the shared fixed timestep (`1.0f/60.0f`), correct the dimensionally wrong `turnStep`, fix the wrong axis (`y` -> horizontal), add input/friction, populate `wheels`, remove `std::cout`.
5. `PropDestruction.cpp`: wire up `recoveryRate` (healing/decay of `m_crackProgress`); validate `impactForce` for NaN/negative; reconsider `mutable` shared state.
6. Security F-05 (OBJ/AGMAT indices), F-06 (path traversal), F-08 (JSON depth cap), F-10 (bare `AssertVerify`).

**P2 (hardening/hygiene):** F-09 (int64 bit math + fuzz `datBitBuffer`), F-11 (CSPRNG), F-15 (settings parse), F-16 (vsprintf), determinism V1/V3/V4/V5 consolidation, contract SM 6.0+ website claim, perf hotspots #1-#9.

---

## Test file: `v22r_e14_tests.cpp`

New standalone audit test file at `F:\AG3D\AG3dC++\v22r_e14_tests.cpp`. Build and run (from `F:\AG3D\AG3dC++`):

```
cl /std:c++20 /EHsc /W4 /I src v22r_e14_tests.cpp ^
  src\Physics\Ragdoll\ActiveRagdoll.cpp ^
  src\Physics\Water\v22\BuoyancyV22.cpp ^
  src\Physics\Water\Buoyancy.cpp ^
  src\Physics\Vehicles\VehicleHandling.cpp ^
  /Fe:F:\WinTemp\v22r_e14_tests.exe
F:\WinTemp\v22r_e14_tests.exe
```

Coverage:
- `BuoyancyV22` determinism (identical position across runs), finiteness over 2 s, positive displaced volume, in-water flag.
- `BuoyancyV22` large-dt (0.5 s) stability via bounded sub-stepping.
- Legacy `Buoyancy::Calculate` placeholder (`mass * 9.81f`).
- `ActiveRagdoll` deterministic kinetic energy and sleep state, no NaN bone positions over 10 s, bones do not sink below ground, energy bounded (no energy-pump explosion).
- `VehicleHandling` hard-coded `dt = 0.016f` vs `1.0f/60.0f` documented (determinism V5).

**Result: 15 checks, 0 failures.** Compiles cleanly (only a pre-existing `[[nodiscard]]` warning in `ActiveRagdoll.cpp:508`).

---

**End of report.**

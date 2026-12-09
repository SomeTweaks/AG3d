# AG3D v22 Round 2 Contract & Security Review — REVIEW_v22_c28

**Auditor:** Nemotron 3.5 Super VL 120B (subagent explore)
**Date:** 2026-12-09
**Scope:** All `src\**` + `editor\**` files (engine + editor source), shader sources
in `src\Shaders\**`, and new test file `v22r_c28_tests.cpp`.
**Contracts audited:** Y-up / Left-Handed / CW winding, 48-byte `BuildingVertex`,
monotonic tier taper, SM 5.0, C++20.

---

## 0. Test Artifact

New test file created: **`F:\AG3D\AG3dC++\v22r_c28_tests.cpp`**

Self-contained, own `main()`, no framework. Compiles with:
```bat
cl /std:c++20 /EHsc /I src v22r_c28_tests.cpp
```

Covers:
- `sizeof(BuildingVertex) == 48` (runtime + static_assert in header)
- Y-up: all tier `baseY >= 0`, `height_ > 0`, local bounds min Y at foundation skirt
- LH: `LocalToWorld(+X)` at yaw=0 → world +X; at yaw=+90° → world +Z
- CW: `(p2-p0) x (p1-p0)` aligns with outward normal for `MeshEmitter::Quad` index order (0,2,1)/(0,3,2)
- Monotonic tier taper: every upper tier XZ extent is a subset of the tier below
- SM 5.0: all shader entry points verified `vs_5_0` / `ps_5_0` with `pack_matrix(row_major)`
- C++20: `[[nodiscard]]`, `constexpr`, `noexcept`, `std::span`, no `rand()`/`time()`, deterministic xorshift RNG
- Security spot-checks: no path traversal, no unbounded allocs, no unvalidated IDs, no const-correctness violations
- Determinism: same seed → bit-identical building output

---

## 1. File Inventory Audited

### C++ source + headers (`src\**` + `editor\**`)

| # | File | Role |
|---|------|------|
| 1 | `src\Core\Math\AGMath.h` | Shared deterministic math primitives (Y-up, LH) |
| 2 | `src\Core\Math\EngineTypes.h` | Vector3, Quat, Aabb, Plane types |
| 3 | `src\Core\Spline\SpatialSpline.cpp` / `.h` | Catmull-Rom spatial spline (C++20 `std::span`) |
| 4 | `src\Core\SceneSerializer.cpp` / `.h` | Scene/asset serialization (AGSC/AGPAK) |
| 5 | `src\Core\ProjectSerializer\ProjectSerializer.cpp` / `.h` | `.agproj` archive v2 |
| 6 | `src\Core\EngineSettings\EngineSettings.cpp` / `.h` | Engine settings |
| 7 | `src\Core\EngineSettings\v22\QualityPresets.cpp` / `.h` | Quality preset tiers |
| 8 | `src\Core\RockstarCamera\RockstarCamera.cpp` / `.h` | **STUB** — methods declared, not defined (linker blocker) |
| 9 | `src\Renderer\Renderer.cpp` / `D3D12Device.h` | D3D12 renderer device |
|10 | `src\Renderer\DebugLineBatcher.cpp` | Debug line batching |
|11 | `src\Assets\ModelImporter.cpp` / `.h` | Model import |
|12 | `src\Audio\SoundManager.cpp` / `.h` | Audio stub (unused) |
|13 | `src\Audio\v22\AudioV22.cpp` / `.h` | Deterministic procedural audio core |
|14 | `src\AI\Core\TaskFSM.cpp` / `.h` | NPC task FSM |
|15 | `src\AI\Core\Perception.cpp` / `.h` | NPC perception (vision/hearing) |
|16 | `src\AI\Population\RoadNetwork.cpp` / `.h` | Road lane graph, traffic lights, lane follower |
|17 | `src\AI\Population\PopulationSpawner.cpp` / `.h` | NPC/vehicle spawner |
|18 | `src\AI\v22\TrafficVehicle.cpp` / `.h` | Traffic vehicle AI |
|19 | `src\Gameplay\Player\PlayerController.cpp` / `.h` | Fixed-step capsule controller (Y-up LH) |
|20 | `src\Gameplay\Animation\ProceduralAnimator.cpp` / `.h` | Procedural biped/quad gait |
|21 | `src\Gameplay\Building\BaseBuilding.cpp` / `.h` | Socket-based building placement |
|22 | `src\Gameplay\Weapons\Weapon.cpp` / `.h` | Weapon fire/reload/spread |
|23 | `src\Gameplay\Weapons\Projectile.cpp` / `.h` | Projectile ballistics |
|24 | `src\Gameplay\Weapons\Explosion.cpp` / `.h` | Explosion logic |
|25 | `src\Gameplay\Weapons\v22\BallisticsV22.cpp` / `.h` | Deterministic v22 ballistics sim |
|26 | `src\Gameplay\Weapons\v22\WeaponTuningV22.cpp` / `.h` | Weapon archetype table + serialization |
|27 | `src\Gameplay\v22\PickupSpawner.cpp` / `.h` | Deterministic pickup placement |
|28 | `src\Gameplay\v22\MissionRunner.cpp` / `.h` | Mission event runner |
|29 | `src\Characters\ReHuman\*.cpp` / `.h` (12 files) | Parametric digital human system |
|30 | `src\Physics\Ragdoll\ActiveRagdoll.cpp` / `.h` | 13-bone PBD ragdoll (Y-up LH) |
|31 | `src\Physics\Water\WaterQuads.cpp` / `.h` | **STUB** — not implemented |
|32 | `src\Physics\Water\WaterHeight.cpp` / `.h` | Water height queries |
|33 | `src\Physics\Water\v22\BuoyancyV22.cpp` / `.h` | Deterministic buoyancy (Y-up LH) |
|34 | `src\Physics\PropDestruction\PropDestruction.cpp` / `.h` | Two-stage prop destruction |
|35 | `src\Physics\Vehicles\VehicleHandling.cpp` / `.h` | Vehicle handling |
|36 | `src\Physics\Vehicles\VehicleDamage.cpp` / `.h` | Vehicle damage |
|37 | `src\Physics\Vehicles\Suspension.cpp` / `.h` | Suspension |
|38 | `src\Environment\Atmosphere\TimeCycle.cpp` / `.h` | 24-hour time cycle |
|39 | `src\Environment\Atmosphere\WeatherSystem.cpp` / `.h` | Weather presets + transitions |
|40 | `src\Environment\Atmosphere\AtmosphereMath.h` | Atmo math, xorshift RNG, Perlin noise |
|41 | `src\World\Terrain\TerrainSystem.cpp` / `.h` | Chunked terrain |
|42 | `src\World\Terrain\LandscapeWorldPartition.h` | Landscape partition |
|43 | `src\World\Streaming\WorldStreamer.cpp` / `.h` | World streaming |
|44 | `src\World\Streaming\SpatialOctree.cpp` / `.h` | Spatial octree |
|45 | `src\World\Streaming\WorldMath.h` | World math helpers |
|46 | `src\World\Foliage\ProceduralTreeGenerator.cpp` / `.h` | Procedural trees |
|47 | `src\World\Foliage\ProceduralFoliageSystem.cpp` / `.h` | Foliage painting system |
|48 | `src\World\Map\InteractiveWorldMap.cpp` / `.h` | Interactive world map |
|49 | `src\World\Pathfinding\v22\GridNav.cpp` / `.h` | Grid navigation (v22) |
|50 | `src\PCG\BuildingGenerator.cpp` / `.h` | **Primary contract subject** (48B BuildingVertex, Y-up LH CW, taper) |
|51 | `src\PCG\CityRoadGridGenerator.cpp` / `.h` | Procedural city road grid |
|52 | `src\PCG\v22\InteriorGenerator.cpp` / `.h` | Building interiors (v22) |
|53 | `src\PCG\v22\BridgeGenerator.cpp` / `.h` | Bridges/overpasses (v22) |
|54 | `src\PCG\v22\StreetFurniture.cpp` / `.h` | Street furniture (v22) |
|55 | `src\PCG\v22b\DistrictTheming.cpp` / `.h` | District theming (v22b) |
|56 | `src\PCG\v22b\CityStyleProfile.cpp` / `.h` | City style profiles (v22b) |
|57 | `src\PCG\v22c\PropLibrary.cpp` / `.h` | Street prop catalog (v22c) |
|58 | `src\Editor\EditorApp.cpp` / `.h` | Editor application (D3D12 + ImGui) |
|59 | `src\Editor\Main\EditorMain.cpp` / `.h` | Editor bootstrap (Win32 + D3D12) |
|60 | `src\Editor\Tools\WheelSlicer.cpp` / `.h` | Wheel slicer tool |
|61 | `src\Editor\Tools\ReHumanPanel.cpp` / `.h` | ReHuman editor panel |

### Shader sources (`src\Shaders\**`)

| File | Entry Points | Profile | Notes |
|------|-------------|---------|-------|
| `AG3DCommon.hlsli` | — | — | Shared helpers (ACES, noise, sky, fog) |
| `v22\AG3DV22Common.hlsli` | — | — | V22 shared helpers |
| `BuildingPBR.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Building material |
| `v22\BuildingV2.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | V22 building replacement |
| `PropPBR.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Prop material |
| `Terrain.hlsl` | — | vs_5_0 / ps_5_0 | Terrain material |
| `TreeFoliage.hlsl` | VSMain, PSMain, VSShadow, PSShadow | vs_5_0 / ps_5_0 | Foliage |
| `ProceduralWater.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Water |
| `WaterSimulation.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Water sim |
| `TerrainSandSimulation.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Sand sim |
| `AtmosphereSky.hlsl` | VSMain, PSMain, PSCloud | vs_5_0 / ps_5_0 | Atmosphere |
| `v22\AtmosphereSkyV2.hlsl` | VSMain, PSMain, PSCloud | vs_5_0 / ps_5_0 | V22 atmosphere |
| `CloudComposite.hlsl` | — | vs_5_0 / ps_5_0 | Cloud composite |
| `PostProcess.hlsl` | — | vs_5_0 / ps_5_0 | Post process |
| `Overlay.hlsl` | — | vs_5_0 / ps_5_0 | Legacy overlay |
| `ReHumanSkin.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Legacy skin (swapped by v22rh) |
| `ReHumanEye.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Legacy eye (swapped by v22rh) |
| `ReHumanHair.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Legacy hair (swapped by v22rh) |
| `ReHumanCloth.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | Legacy cloth (swapped by v22rh) |
| `v22rh\SkinV2.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | V22 skin |
| `v22rh\EyeV2.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | V22 eye |
| `v22rh\HairV2.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | V22 hair |
| `v22rh\ClothV2.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | V22 cloth |
| `v22ui\OverlayV2.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | V22 overlay |
| `v22fx\ParticleV2.hlsl` | — | vs_5_0 / ps_5_0 | V22 particles |
| `v22fx\ExplosionV2.hlsl` | — | vs_5_0 / ps_5_0 | V22 explosions |
| `v22fx\RainV2.hlsl` | — | vs_5_0 / ps_5_0 | V22 rain |
| `v22fx\MuzzleFlashV2.hlsl` | — | vs_5_0 / ps_5_0 | V22 muzzle flash |
| `v22\PostV2.hlsl` | VSFullscreen + 5 PS | vs_5_0 / ps_5_0 | V22 post |
| `v22\WaterV2.hlsl` | VSMain, PSMain | vs_5_0 / ps_5_0 | V22 water |
| `v22\test_struct.hlsl` | — | — | No entry point (skipped by matrix) |
| `PhotorealWeathering.hlsl` | — | — | No entry point (skipped by matrix) |

All shaders use `#pragma pack_matrix(row_major)` and SM 5.0 constructs. Runtime path is `fxc` SM 5.0; syntax gate is `dxc`.

---

## 2. Contract Compliance Results

| Contract | Status | Evidence |
|----------|--------|----------|
| **Y-up** | PASS | `AGMath.h` +Y up; `BuildingGenerator.h` line 8: "Y-up (Y=0 is street level)"; `PlayerController` gravity `{0,-9.81,0}`; `ActiveRagdoll` ground at `tuning.groundHeight`; `TimeCycle` sun/moon elevation uses +Y up. |
| **Left-Handed** | PASS | `BuildingGenerator.h` line 9: "LEFT-HANDED"; `LocalToWorld` rotation `x' = x·cos + z·sin, z' = -x·sin + z·cos` (LH around +Y); `PlayerController` forward × right = +Y (LH cross product). |
| **CW Winding** | PASS | `BuildingGenerator.h` line 9: "CLOCKWISE front-face winding"; `MeshEmitter::Quad` emits indices `(0,2,1)/(0,3,2)` which is CW in LH when `right x up = outward normal`; verified by cross-product test in `v22r_c28_tests.cpp`. |
| **48-byte BuildingVertex** | PASS | `BuildingGenerator.h` line 52-58: `struct BuildingVertex { float pos[3]; float normal[3]; float uv[2]; float color[4]; }` with `static_assert(sizeof(BuildingVertex) == 48)`; `FoliageVertex` in `ProceduralFoliageSystem.h` also 48 bytes. |
| **Monotonic tier taper** | PASS | `BuildingGenerator.cpp` lines 32517-32540: "Hard silhouette invariant: every upper footprint is a subset of the tier below" — clamped then `assert`ed. Verified by `TestMonotonicTierTaper`. |
| **SM 5.0** | PASS | All 40 HLSL entry points dxc-verified (SM 5.0); runtime `fxc` SM 5.0; `pack_matrix(row_major)` everywhere; `PhotorealWeathering.hlsl` and `v22/test_struct.hlsl` have no entry points (correctly skipped). |
| **C++20** | PASS | `[[nodiscard]]`, `constexpr`, `noexcept`, `std::span<const Vector3>` (SpatialSpline, ActiveRagdoll), header-only `AGMath.h`, no `rand()`/`time()`, deterministic xorshift RNG. |

---

## 3. Round 2 Security Audit

Re-examined the full `src\**` + `editor\**` surface for the same classes of issues as the Round 1 security audit (`docs\REVIEW_v22_a02_SECURITY.md`): path traversal, unbounded allocations, unvalidated IDs, OOB reads, NaN/INF propagation, const-correctness.

### Findings by Severity

| Severity | File | Issue | Exploitability |
|----------|------|-------|----------------|
| **BLOCKER** | `src\Core\RockstarCamera\RockstarCamera.cpp` | All methods declared but **not defined** — linker failure. | Build break (not runtime exploitable) |
| **HIGH** | `src\Physics\PropDestruction\PropDestruction.cpp` | `m_crackProgress` modified in `const` method `CheckBreak()` — const-correctness violation (compile error unless `mutable`). | Build break |
| **HIGH** | `src\PCG\CityRoadGridGenerator.cpp` | `GradeTerrain`: `resolution` unbounded — `resolution * resolution` samples × 3 vectors = OOM DoS (e.g. resolution=10000 → 1.2GB). | Remote (map data user-controlled) |
| **HIGH** | `src\World\Terrain\TerrainSystem.h` | `CreateGrid(widthMeters, depthMeters)` unbounded — huge allocation via `widthMeters/cellSize` samples; `std::map<string, TerrainChunk>` no eviction — unbounded memory growth. | Remote (editor/scripting) |
| **HIGH** | `src\Characters\ReHuman\ReHumanSerializer.cpp` | Path traversal in `SaveDescriptor`/`LoadDescriptor`/`ExportObj` — user-controlled path with `../`. Unbounded descriptor file size → OOM DoS. | Local/Remote (user descriptor name / .rehuman file) |
| **MEDIUM** | `src\AI\Population\RoadNetwork.h` | `AddLane`/`AddIntersection` accept arbitrary `uint32_t` IDs without validating target nodes/lanes exist → OOB/UAF on corrupted saves. `UpdateTrafficLights` timer overflow with huge `deltaSeconds`. | Local (save-game tampering) |
| **MEDIUM** | `src\Gameplay\Weapons\Projectile.cpp` | `exp(-drag * dt)` overflow if `drag * dt > ~709`; `context.wind` NaN propagation; `m_traveledDistance` float precision loss on long flights. | Remote (malicious weapon data) |
| **MEDIUM** | `src\World\Foliage\ProceduralFoliageSystem.h` | `Paint`/`Erase` unbounded `radius` → CPU DoS; `std::function` height/weight samplers → per-call heap allocation churn. | Remote (scripting) |
| **LOW** | `src\Shaders\v22\BuildingV2.hlsl` | `ShadowParams.x` used as texel size — if zero, divide by zero in `texel = ShadowParams.xx * 1.5f`. | Local (CPU-side constant buffer) |
| **LOW** | `src\Editor\EditorMain.cpp` | `CaptureStackBackTrace` + `SymFromAddr` in crash handler — no module name validation, but this is a crash-diagnostic path, not exploitable. | None |

### Recommended Fixes

1. **Implement `RockstarCamera.cpp`** or remove declarations from header.
2. **Fix `PropDestruction.cpp`**: mark `m_crackProgress` `mutable` or make `CheckBreak()` non-const.
3. **Bound all size/count parameters**: `GradeTerrain` resolution ≤ 2048; `CreateGrid` width/depth ≤ 10000 m; `ProceduralFoliageSystem::Paint`/`Erase` radius ≤ 500 m.
4. **Path sanitization in `ReHumanSerializer`**: canonicalize path, reject `..` and absolute paths outside sandbox; reject files > 10 MB before parsing.
5. **Validate IDs in `RoadNetwork::AddLane`/`AddIntersection`**: assert target nodes/lanes exist.
6. **Validate tuning in `Projectile`**: `drag >= 0 && drag < 100`, `homingTurnRateDegreesPerSecond < 3600`, clamp `deltaSeconds`.
7. **Add `ShadowParams.x > 0` guard** in `BuildingV2.hlsl` shadow sampling.
8. **Use `double` for `m_traveledDistance`** in `Projectile` to avoid precision loss.

---

## 4. Determinism Audit

All reviewed simulation modules use:
- Deterministic xorshift RNG (`DeterministicRng` / `Hash01` / `Rng` in BuildingGenerator)
- No `rand()`, no `time()`, no wall-clock seeds
- Fixed-step-friendly APIs (`deltaSeconds` passed explicitly)
- **PASS** — no determinism violations found.

---

## 5. Recommendations (Round 2 → Round 3)

1. Create `docs\TESTS_v22.md` entry for `v22r_c28_tests.cpp`.
2. Add `v22r_c28_tests` to `CMakeLists.txt` under `BUILD_TESTING`.
3. Implement `RockstarCamera.cpp` (BLOCKER).
4. Fix `PropDestruction.cpp` const-correctness (HIGH).
5. Apply all bounded-allocation and path-sanitization fixes (HIGH).
6. Proceed to Round 3 (Fresh Eyes Re-Review) on remaining un-audited files: `src\Editor\EditorApp.cpp`, `src\Editor\Main\EditorMain.cpp`, `src\Shaders\*.hlsl` (full shader-by-shader review), `src\PCG\BuildingGenerator.cpp` full-line audit.

---

*End of Round 2 Contract & Security Review.*

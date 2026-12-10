# AG3D v22 Review Round g05 (DETERMINISM, round 6, all of src/)

**Auditor:** GLM 5.3 Flash (subagent explore)
**Date:** 2026-12-10
**Round:** 6 = DETERMINISM pass over the complete `src/` tree (177 files, 64.9k lines)
**Deliverable:** new `v22r_g05_tests.cpp`, registered in `CMakeLists.txt`
**Report:** this file only (`docs/REVIEW_v22_g05.md`)

## Method

1. Read all three dump files (`Release/dumps/dump{1,2,3}.txt`, 147k lines) in
   full. Every `===== FILE:` slice in every dump was verified line-for-line
   against the on-disk file (first line, last line and line count). 237/237
   slices match byte-for-byte apart from trailing blank-line trimming; the
   single exception is `docs/AUDIT_v22.md`, whose dump2 slice is a 402-line
   excerpt of the 1268-line disk file. The dumps are therefore exact mirrors
   of the tree and auditing the tree audits the dumps.
2. DETERMINISM round: every file under `src/` was passed over one file per
   step (full read for all simulation logic; header+key-function reads for
   the 40 shader files). Cross-cutting grep sweeps for `rand/srand/time/
   chrono/QueryPerformanceCounter/unordered_*/thread/std::sort` back every
   verdict below.
3. Wrote a new renderer-free C++20 suite `v22r_g05_tests.cpp` (own `main()`,
   10 test functions, 38 checks). Compile-validated with
   `g++ -std=c++20 -O2` (MinGW-w64 GCC 16.2) and executed:
   **38 checks, 0 failures, RESULT: ALL TESTS PASSED**.
4. Registered target `v22r_g05_tests` in `CMakeLists.txt` (CTest name
   `v22r_g05_tests`), linking `AICore AtmosphereSystem GameplayV22
   WeaponsV22 BuoyancyV22 AudioV22 SettingsV22 PCGv22b Spline TrafficV22`
   plus `src/AI/v22/TrafficVehicle.cpp`; configure verified clean.

## Determinism findings, file by file (round 6)

### src/Core/Math/AGMath.h
Foundation: `Saturate/Lerp/SmoothStep/Wrap/WrapAngle`, vectors, quats, D3D
`[0,1]` projection, slab/sphere/plane ray casts, `Hash32/HashCombine/
HashToFloat01`, `DeterministicRng` (xorshift32, zero-seed remapped).
**Verdict: clean.** `NextInt` uses `%` (modulo bias) but is deterministic.
Covered by the suite (stream identity, hash purity, ray-cast reproducibility).

### src/Core/Math/EngineTypes.h
Trivial PODs. Clean.

### src/AI/AIMath.h, src/Gameplay/Weapons/GameplayMath.h
**Finding (INFO, maintenance):** near-verbatim duplicates of the AGMath
primitive set, each with its own `DeterministicRng`. All three copies are the
same xorshift32 today, so results agree, but three parallel definitions can
drift silently. Consolidation on AGMath.h is recommended (would need include
re-direction, not this round).

### src/AI/Core/Perception.{h,cpp}
Vector-backed memory in insertion order; primary-threat tie-break is an
explicit `id < bestThreatId` total order; fixed decay arithmetic.
**Verdict: clean, bitwise reproducible.** Suite: two 240-step runs identical.

### src/AI/Core/TaskFSM.{h,cpp}
Event flags cleared once per `Update`; timers advanced from the same clamped
delta. **Verdict: clean.** Suite: 600-step scripted trace replays exactly.

### src/AI/Population/PopulationSpawner.{h,cpp}
Single seeded RNG; `TargetCount` uses `lround` (deterministic); `RemoveExcess`
picks by strict `>` over distance with first-insertion tie order; spawn-point
round-robin cursor. **Verdict: clean.** Suite: same seed -> identical
id/position stream; different seed -> different stream.

### src/AI/Population/RoadNetwork.{h,cpp}
Catmull-Rom lanes, coarse+ternary projection, fixed sample counts
(`max(32, seg*16)` / `max(48, seg*24)`), signal phase from `fmod`.
**Verdict: clean.** Suite: evaluate/projection/light-phase/FollowLane
reproducible.

### src/AI/v22/TrafficVehicle.{h,cpp}
Documented determinism contract honoured: ascending vehicle ids, sorted
intersection ids, `stable_sort` with full `splineIndex` tie-break for lane
groups, reservation queue scanned in insertion order with
closest-to-stop-line selection, bounded accumulator ("drop the backlog").
**Verdict: clean.** Suite: 900-step 6-vehicle trace replays bitwise.

### src/Assets/ModelImporter.{h,cpp}
See Round 2: unvalidated OBJ face indices and unbounded `LoadAGMAT` count
(security), plus a save/load format mismatch (Round 3). Determinism itself
not affected (no RNG/time).

### src/Audio/SoundManager.{h,cpp}
miniaudio stub, vector slots, `static SoundSlot emptySlot` returned by
const-ref for out-of-range access. Stub; not in the deterministic sim.
**Verdict: clean as a stub** (no sim dependency).

### src/Audio/v22/AudioV22.{h,cpp}
Sample-indexed core: oscillators, ADSR, biquads (NaN-guarded, coefficient
hysteresis keyed on relative frequency delta), Schroeder reverb with fixed
const tables, occlusion filter, voice pool with deterministic `NextSeed()`
from `HashCombine(tuning.seed, triggerCounter)`. **Verdict: clean.** Suite:
same trigger sequence -> bitwise identical 512x40-sample PCM.

### src/Camera/CameraMath.h, GameplayCamera.{h,cpp}, CameraEffects.{h,cpp}
Seeded Perlin helpers, pure follow/orbit logic, no RNG/time. **Verdict:
clean** (render-side camera only).

### src/Characters/ReHuman/* (10 file pairs)
Sanitised descriptor, fixed 60-bone rig, procedural mesh/groom/animator with
deterministic gait phases, Verlet hair with fixed substeps, LOD budget from
pure tables, `.rehuman` text serialiser. **Finding (LOW,
ReHumanMesh.cpp:200 and :271):** `std::sort` with a strict `>` weight
comparator; among equal (notably zero) weights the surviving bone index is
unstable across libstdc++/MSVC. Weight-0 indices are inert visually, but
cross-toolchain skin-index bytes can differ. A `stable_sort` or an
explicit `(boneIndex)` tie-break makes it toolchain-stable. Everything else
in ReHuman is clean (sweep found no rand/time/chrono/unordered).

### src/Core/EngineSettings/EngineSettings.{h,cpp}, v22/QualityPresets.{h,cpp}
Plain data + strict-ladder presets; serialiser uses round-trip float
formatting, no locale, no RNG. **Verdict: clean.** Suite: SeriesS preset
serialize->parse is bit-exact.

### src/Core/ProjectSerializer/{ProjectSerializer.{h,cpp}}
AGSC/AGPAK v2 with section table, validated ranges (see SceneSerializer).
**Verdict: clean.**

### src/Core/SceneSerializer.{h,cpp}
Archive round-trip, corrupt-range rejection, AGPAK directory overlap
validation via `std::sort(ranges)` (line 945) on exact integers.
**Verdict: clean.**

### src/Core/Spline/SpatialSpline.{h,cpp}
**Finding (LOW defect, SpatialSpline.cpp:149):** `AddEvent` sorts
`m_events` with an always-false comparator and `SplineEvent` has no time
field, so "Sort events by time" is a placeholder that never orders anything.
The comparator is a valid weak ordering (no UB), and insertion order is kept
(deterministic), but event scheduling by time simply does not exist yet.
Suite: Evaluate/Tangent purity verified. Fix: add `float t` to `SplineEvent`,
store it in `AddEvent`, sort by `t` with an index tie-break.

### src/Core/RockstarCamera/{RockstarCamera.{h,cpp}}
2-line .cpp, header-only config. Clean.

### src/Editor/EditorApp.{h,cpp} (13.8k lines)
Renderer/host glue. Determinism-relevant checks: the only thread pool
(EditorApp.cpp:3649) bakes the 128^3 cloud noise into disjoint Z-slices with
pure `perlin/worley` functions of (x,y,z) - output independent of scheduling.
`unordered_map` uses (texture/mesh caches, dedup, includedPaths) are
lookup-only. `chrono` use is log timing only. **Verdict: no determinism
defect found on the sim-adjacent paths.**

### src/Editor/Main/EditorMain.{h,cpp}
`QueryPerformanceCounter`/`chrono` for frame stats only (allowed: rendering
loop). Clean.

### src/Editor/Tools/ReHumanPanel.{h,cpp}, Tools/WheelSlicer.{h,cpp}
Editor UI/tooling; no sim state. Clean.

### src/Environment/Atmosphere/AtmosphereMath.h, TimeCycle.{h,cpp}, WeatherSystem.{h,cpp}
Seeded Perlin, cubic-Hermite keyframes (`SanitizeKeys` sorts by hour with
duplicate merge, deterministic), preset blending, seeded gust noise and
lightning RNG. **Verdict: clean.** Suite: two 900-step weather runs and two
1200-step time-cycle runs are bitwise identical.

### src/Gameplay/Animation/ProceduralAnimator.{h,cpp}
**Finding (HIGH, code defect - dead translation unit):** every function
definition in the .cpp begins inside a line comment
(ProceduralAnimator.cpp:10, 38, 44, 51, 77, 199, 295, 304, e.g.
`// -----...ProceduralAnimator::ProceduralAnimator(bool isBiped)`), so the
file emits no symbols. Nothing in `CMakeLists.txt` compiles it, which is why
the build stays green; any future consumer gets link errors. The logic itself
(no RNG/time) is deterministic. Fix: move the signatures out of the comment
lines (the bodies are intact), then decide whether to compile it or delete it.

### src/Gameplay/Building/BaseBuilding.{h,cpp}
Determinism: no RNG/time; grid snap is pure. See Round 2 for the OOB
serialization corruption and Round 3 for the pack/unpack mismatch.

### src/Gameplay/Player/PlayerController.{h,cpp}
Fixed-step capsule controller: jump buffer, coyote timer, stamina, slope
slide, axis-separated move resolution, step-up. All state is explicit; no
RNG/time. **Verdict: clean** (the suite's 38 checks do not cover it directly;
the existing `player_tests` do).

### src/Gameplay/Weapons/{Explosion,Projectile,Weapon} + GameplayMath
Per-pellet seeds derived from `MixSeed(randomSeed, shotSerial, pellet)`;
`SampleCone` draws in a fixed order; catch-up shots capped at 16; explosion
falloff is pure. **Verdict: clean.**

### src/Gameplay/Weapons/v22/{BallisticsV22,WeaponTuningV22}
Bounded projectile pool, fixed substeps with backlog drop, marched sweep +
12-step bisection, quantized rolling history hash. **Verdict: clean.** Suite:
history hash stable across runs.

### src/Gameplay/v22/{MissionRunner,PickupSpawner}
Stable-sorted schedule, quantized history hash, weighted kind roll in fixed
order, `stable_sort` for multi-collect, integer-tick respawn timers.
**Verdict: clean.** Suite: mission history hash and pickup placement hash are
stable.

### src/PCG/BuildingGenerator.{h,cpp}
**Finding (INFO, BuildingGenerator.h:20):** the header still advertises and
includes `<random>`, but the .cpp uses only its own xorshift `Rng`
(BuildingGenerator.cpp:111). Vestigial include that contradicts the
determinism docs; remove it. Generation order (blocksX/blocksZ loops, one
Rng stream, per-building seeds) is deterministic; debris RNG is keyed on
`damageCounter_`. **Verdict: clean, one vestigial include.**

### src/PCG/CityRoadGridGenerator.{h,cpp}
`Hash01(value, seed)` lattice jitter, sorted crossings (exact floats), explicit
sweep loops, bounded props (4096) and markings (16384).
**Finding (INFO):** `std::sort(crossings...)` has no comparator and no
tie-break; exact float values from polygon clipping order deterministically
today, but a degenerate polygon producing NaN would make the order UB. A
`stable_sort` + index tie-break is a one-line hardening. **Verdict: clean
otherwise.**

### src/PCG/v22/{InteriorGenerator,BridgeGenerator,StreetFurniture}
Per-feature salted `DeterministicRng`, sorted gap/cut arrays, bounded
emission. **Verdict: clean.**

### src/PCG/v22b/{CityStyleProfile,DistrictTheming}
Validated static tables, per-(seed,district) RNG streams, cumulative-weight
archetype draw. **Verdict: clean.** Suite: `ValidateThemingTables` passes,
`SelectArchetype` deterministic.

### src/PCG/v22c/PropLibrary
Per-spline seeded RNG, hash-based side selection, arc-length binary search
(upper-mid variant, no infinite loop). **Verdict: clean.**

### src/Physics/PropDestruction
Mutable crack progress; deterministic. **Verdict: clean** (stub-adjacent).

### src/Physics/Ragdoll/ActiveRagdoll.{h,cpp}
Position-based dynamics with the documented energy-pump fixes (no velocity in
position corrections, per-joint correction cap 0.1, per-frame solver
displacement cap 0.08, three NaN guards), BFS hit propagation over explicit
`m_neighbors`, deterministic sleep. **Finding (LOW,
ActiveRagdoll.cpp:122-130):** the non-const `Bone(int)` returns a reference to
a function-local `static RagdollBone fallback` for out-of-range indices; a
caller that writes through it mutates a global. Returning a discarded-write
safeguard or documenting "read-only out of range" is enough. **Verdict:
deterministic.**

### src/Physics/Vehicles/{Suspension,VehicleDamage,VehicleHandling}
Print/placeholders only. `static const float dt` is const (fine).
**Verdict: stubs, no sim impact.**

### src/Physics/Water/{Buoyancy,WaterHeight,WaterQuads}
2-6 line placeholders. Clean.

### src/Physics/Water/v22/BuoyancyV22.{h,cpp}
Sample-based hull forces, bounded substeps (`maxSubsteps`/`maxSubstepDt`),
semi-implicit Euler, exact finite rotation with quaternion renormalisation,
finiteness metrics. **Verdict: clean.** Suite: 600-step trajectory is bitwise
identical across runs.

### src/Renderer/{D3D12Device.h,DebugLineBatcher.cpp,Renderer.cpp}
Render-side only; not part of the deterministic sim contract. No sim state
mutation. Clean.

### src/Shaders/** (40 files)
GPU-side, time uniform is an explicit constant-buffer input (no internal
clocks). No `rand`-class intrinsics; noise/hash helpers take seeds. Loops are
constant-bounded. **Verdict: no determinism hazard in the shader sources.**
(The single-pass ACES/no-double-gamma, CAS clamp and wetness scaling were
already reviewed in earlier rounds; nothing regressed.)

### src/World/Foliage/{ProceduralTreeGenerator,ProceduralFoliageSystem}
World-lattice anchored hashes (`Hash2D(indexX, indexZ, seed)`), per-instance
`instanceSeed` from quantised world position; unordered_map tiles are
lookup/erase only, never iterated for output order. **Verdict: clean.**

### src/World/Map/InteractiveWorldMap.{h,cpp}
The `std::string` object-byte serialization bug from round f04 is FIXED
(id is length-prefixed, 1 MiB bound; SaveMap writes `idLen` + bytes with an
acknowledging comment). **Residual Round-2 finding below:** `count` and
`labelLen` are still unbounded.

### src/World/Pathfinding/v22/GridNav.{h,cpp}
(Audited in f04; re-checked.) Deterministic A*, insertion-counter tie-break,
`(void)rng` quirk unchanged. **Verdict: deterministic.**

### src/World/Streaming/{SpatialOctree,WorldStreamer,WorldMath}
Sorted/deduplicated octree queries, tier lists as vectors, hysteresis;
unordered maps lookup-only. WorldMath frustum near-plane quirk for D3D
zero-to-one depth unchanged (f04 finding). **Verdict: deterministic.**

### src/World/Terrain/{TerrainSystem,LandscapeWorldPartition}
(Audited in f04; re-checked.) `SampleHeight`-ignores-worldPos,
`GetChunkIdForPosition`/`BuildCoastline` declared-but-undefined defects
unchanged. Determinism itself unaffected (no RNG/time).

## Defects confirmed in this round (DETERMINISM)

1. `ProceduralAnimator.cpp` - all 8 function definitions are swallowed by
   line comments; the translation unit produces no symbols and is compiled by
   no CMake target (silent dead code; link errors for any future consumer).
2. `SpatialSpline::AddEvent` - placeholder always-false sort comparator;
   `SplineEvent` has no time field, so timed event ordering does not exist.
3. `ReHumanMesh.cpp:200/:271` - non-stable weight sort leaves zero-weight
   bone indices toolchain-dependent (visual no-op, byte-level divergence).
4. `BuildingGenerator.h` - vestigial `#include <random>` contradicting the
   engine's "no <random>" determinism rule (unused by the .cpp).
5. `CityRoadGridGenerator.cpp` - `std::sort` on crossings without tie-break
   (UB order if a degenerate polygon ever yields NaN).
6. `ActiveRagdoll::Bone(int)` non-const overload returns a reference to a
   function-local static fallback (global-state mutation hazard).
7. (INFO) Three parallel copies of the math/RNG primitive set
   (AGMath/AIMath/GameplayMath) can drift; consolidation recommended.

## New test file: v22r_g05_tests.cpp

Renderer-free C++20 suite, own `main()`, 10 test functions / 38 checks:
math+RNG purity, Perception, TaskFSM, PopulationSpawner, RoadNetwork
(projection+signals), WeatherSystem+TimeCycle, MissionRunner+PickupSpawner
(pinned hashes), BallisticsV22+BuoyancyV22+TrafficVehicle (bitwise physics
replay), AudioV22 (bitwise PCM), QualityPresets+DistrictTheming+Spline.
- Compile: `g++ -std=c++20 -O2 -I src v22r_g05_tests.cpp src/AI/v22/
  TrafficVehicle.cpp <16 module .cpp files> -o v22r_g05_tests.exe` - clean
  (two pre-existing `-Wattributes` warnings in SpatialSpline.h:52 and
  BuoyancyV22.h:257, `[[nodiscard]] void`).
- Run: **38 checks, 0 failures, RESULT: ALL TESTS PASSED.**
- CMake: target `v22r_g05_tests` registered next to `v22r_f04_tests`
  (configure verified clean with `-DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22`).

## Round 2 security

**New findings (not in the prior g01/a02 lists):**

1. `BaseBuilding::SaveBase` (BaseBuilding.cpp:121, 125, 128) writes
   `packed[4]`, `packed[5]` and 30 name bytes into
   `pieceData[i]`, which is `std::array<std::uint32_t, 4>` (BaseBuilding.h:
   `std::array<std::uint32_t, 4> pieceData[128]`). Every saved piece writes
   12 bytes past its slot; the last piece writes past the end of the whole
   buffer. `LoadBase` mirrors the OOB (`BaseBuilding.cpp:183, 185`).
   Out-of-bounds write/read = memory corruption; the on-disk format also
   cannot round-trip (see Round 3). Fix: widen the per-piece storage to the
   documented 32-byte record (8 words) and bound `nameLen` to that record.
2. `ModelImporter::ParseOBJ` (ModelImporter.cpp, face branch) pushes
   `vi[i] - 1` without validating sign or range: a face index of `0` becomes
   `0xFFFFFFFF`-style wrap and any `vi > vertexCount` passes straight through
   to later OOB reads. Fix: reject `vi <= 0 || vi > verts.size()` (and honour
   negative relative indices) before push_back.
3. `ModelImporter::LoadAGMAT` reads `f >> count` and
   `subMaterials.resize(count)` with no upper bound and no negative check:
   `-1` becomes a ~4-billion-element resize (length_error/bad_alloc, uncaught
   -> crash; large positives -> heap exhaustion DoS). Fix: bound `count`
   (e.g. 0..100000) and reject negatives.
4. `InteractiveWorldMap::LoadMap` - the id corruption from f04 is fixed
   (length-prefixed + 1 MiB cap), but `m_icons.resize(count)`
   (InteractiveWorldMap.cpp:90) and `label.resize(labelLen)` (:93) are still
   unbounded: a hostile file with `count=0xFFFFFFFF` or `labelLen=0xFFFFFFFF`
   forces a multi-GB allocation before the first `f.read` fails. Fix: bound
   `count` (e.g. 1e6) and `labelLen` (e.g. 64 KiB) like the id cap.

**Still open from the prior security audits (verified unchanged this round):**
- `TerrainSystem::CreateGrid` unbounded `widthMeters/depthMeters` (OOM);
  chunk map has no eviction (f04).
- `TerrainSystem::FlattenRoad`/`ApplyBrush` unbounded spline/`brushType`
  validation gaps (f04).
- `ProceduralFoliageSystem::Paint/Erase` unbounded radius (f04).
- `WorldMath::Frustum::FromViewProjection` wrong D3D [0,1] near plane (f04,
  correctness/culling rather than security).
- `EditorApp.cpp` remains the largest attack surface (file dialogs, texture
  uploads, shader file reads); the guards added for the v22 shutdown
  corruption are in place, no new issue surfaced in this pass.

## Round 3+ summary (correctness and exhaustion)

Additional defects found outside the determinism lens:

1. `BaseBuilding::SaveBase`/`LoadBase` pack and unpack disagree
   (BaseBuilding.cpp:113-115 vs 146-149): the loader reads dimensions from
   the *position* words and then forces the position to `{0,0,0}`; every
   loaded piece stacks at the origin and `PlacePiece` then rejects them for
   overlap. Save/load is effectively lossy-broken even aside from the OOB.
2. `ModelImporter::SaveAGMAT` writes header+records but **no count line**,
   while `LoadAGMAT` starts with `f >> count` - a saved file can never be
   read back by its own loader (the first material name is parsed as the
   count). Fix: write the count after the header.
3. `BaseBuilding::PropagateStability` (BaseBuilding.cpp:240) computes
   `&piece - &pieces[0]`; if `piece` is not an element of `pieces` this is
   UB. It also never recurses despite the name (the checked[] walk ends after
   one node).
4. `BaseBuilding::PlacePiece` rebuilds the whole grid hash O(n) per placement
   and keys it by `GridSocketHash(...) % 1024`, overwriting colliding slots
   (the hash is never read back by `PieceAtGrid`, which does a linear scan).
   Dead, collision-prone bookkeeping; either drop it or fix the keying.
5. `FoliageSystem.cpp` / `TerrainSystem.cpp` / `WaterSimulation.*` (repo
   root, not `src/`): legacy stubs with `clearAll()` vs `ClearAll()` name
   mismatch (`FoliageSystem.cpp:716` - compile error if ever built),
   `randomDouble`-based placement and `std::random` includes. Not compiled
   by any CMake target; recommend deletion or quarantine outside the engine
   tree so the "deterministic core" claim stays airtight.

Rounds performed: (1) full dump read + verification, (2) determinism pass
over all of `src/`, (3) security pass, (4) correctness/exhaustion pass.
No further categories are outstanding for this review: shaders were checked
for determinism patterns, renderer code holds no sim state, and the
remaining root-level legacy stubs are outside `src/` and not built. The
determinism round is exhausted with the seven findings above; all are
logged for the owning agents (no product code was modified by this audit).

*End of REVIEW_v22_g05.md.*

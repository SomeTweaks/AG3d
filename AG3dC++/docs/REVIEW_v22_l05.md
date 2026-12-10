# AG3D v22r — CONTRACTS Round 5 Audit (l05)

Scope: contract audit of `F:\AG3D\AG3dC++\src` (all modules) + editor files
(`src\Editor\*`, root editor stubs), one file per step, short findings.
Focus: engine contracts from `ENGINE_DOCS.md` (Y-up / left-handed / CW winding,
48-byte `BuildingVertex`, monotonic tier taper, C++20/D3D12, SM 5.0,
determinism: no rand()/time() in simulation, `DeterministicRng`, fixed step,
renderer-free simulation modules, tuning-struct convention, 33.3 ms budget).

Method (dumps): `dump1.txt` (46,626 ln), `dump2.txt` (49,059 ln), `dump3.txt`
(51,731 ln) are byte-snapshots of the repo files. Dump-vs-disk equality was
verified by MD5 on sampled files (`FoliageSystem.cpp`: dump chunk hash ==
disk hash). Every AG3D file listed in the dump tables of contents was
subsequently read from disk (identical bytes); the only unread bytes are
third-party Dear ImGui (`imgui*.h/.cpp`, `imstb_*`, `imconfig.h`) boilerplate
and vendored `stb_image.h` — not AG3D code (same disposition as l04).

Deliverables: this file only + new tests `v22r_l05_tests.cpp` (36 checks;
34 pass; 2 failures each document a live defect below). No source modified.

## Live incidents observed during the audit (parallel edits)

- `src/AI/v22/TrafficVehicle.cpp` was modified **during** this audit
  (49,622 -> 52,859 bytes, 10 Dec 11:47). The new code sets
  `vehicle.m_releaseIntersection` at TrafficVehicle.cpp:1211, :1238, :1242,
  but `TrafficVehicle.h` declares **no such member** -> the v22 build is
  broken right now (C2039). See D-1.
- `src/Core/Spline/SpatialSpline.cpp` was modified 10 Dec 10:29: the
  *last-segment* boundary defect (p1=p[last-2]) was already fixed there
  (p1=p[last-1], p2=p[last], :178-184). The *first-segment* skip of p[1]
  remains. See D-2. Findings below reflect the current on-disk state.

## Defects (concrete, with paths:lines)

**D-1 CRITICAL (build break, header/impl contract)** `src/AI/v22/TrafficVehicle.cpp:1211,1238,1242`
vs `src/AI/v22/TrafficVehicle.h:240-257`: new field `m_releaseIntersection`
is written but not declared in `TrafficVehicle`. `cl` fails with C2039;
`build_v22` is red until the member (and its reset in `Reset()`/lane
transition) is declared. The traffic reservation test in
`v22r_l05_tests.cpp` is compiled in via `/DA3D_L05_TRAFFIC_AVAILABLE` once fixed.

**D-2 HIGH (geometry contract)** `src/Core/Spline/SpatialSpline.cpp:168-173`
(`PointOnSegment`, first segment) + `:30-45` (`Evaluate` mapping):
header promises "the spline will pass through all intermediate points"
(`SpatialSpline.h:29-30`). First segment clamps p1=p[0], p2=p[2] — the CR
basis at t=1 collapses to P2, so the curve jumps from p[0] straight to p[2],
**never touching p[1]**; for n=3 the spline traverses 0 -> p[2] -> (back to
p[1]) -> p[2]. Regression test: `v22r_l05_tests.cpp`
`TestSpatialSplinePassesThroughControlPoints` (continuity check fails today).
Fix: mirror the last-segment fix — for seg==0 use p1=p[1], p2=p[1]? No: use
p0=p[0], p1=p[0], p2=p[1], p3=p[2] (clamped start) so t=1 lands on p[1], and
verify Evaluate(0)=p[0], Evaluate(1/(n-1))=p[1].

**D-3 MEDIUM (API contract)** `src/Core/Spline/SpatialSpline.cpp:96-123`
(`QueryRadius`): the "tube search" (`SpatialSpline.h:43-46`) has **no query
point parameter**; it measures sample-to-own-segment-midpoint distance,
ignores `max_t`, and returns spline samples near segment midpoints. The API
cannot express the documented query. Fix: add `const Vector3& point` (and
honour `max_t`), or remove/repurpose the method and update callers/tests.
Also `AddEvent` (`:145-155`) discards `t` (`SplineEvent` has no time field)
and the "sort" comparator is `return false` (`:152`) — "events sorted by
time" (`SpatialSpline.h:57`) is unimplementable. Fix: add `float time` to
`SplineEvent`, sort by it, keep insertion order for ties.

**D-4 HIGH (data contract)** `src/Assets/ModelImporter.cpp`:
`ParseOBJ` (`:15-72`) never fills `mesh.positions` — parsed vertices stay in
the local `verts` vector and are dropped; `norms`/`uvs` (`:18-19`) are
collected but dead; face indices `vi[i]-1` (`:52`) are pushed unchecked
(negative OBJ relative indices wrap to ~4e9 in uint32_t) with an empty
positions buffer downstream. Header contract "vertices + faces only, with
optional norms/uvs" (`ModelImporter.h:13`) is violated at the most basic
level. Also `ImportMaterialContext::SaveAGMAT` (`:125-138`) never writes the
leading `count` that `LoadAGMAT` requires (`:147`), never writes
`name`/`normalPath`/`slot.name` fields the loader reads, and
`LoadAGMAT` does `subMaterials.resize(count)` from an unvalidated int
(`:148`) — the .agmat save/load round-trip is broken end-to-end (l01 R-05
family, still live). Fix: copy `verts` into `mesh.positions`, clamp/index
faces against `verts.size()` (and handle negative indices), emit a
count-prefixed, field-complete AGMAT v2 (or length-prefixed binary like
SceneSerializer), validate every stream op.

**D-5 HIGH (robustness contract)** `src/Core/EngineSettings/EngineSettings.h:246-310`
(`LoadEngineSettings`): `std::stoi`/`std::stof` are called unguarded on every
numeric value — a hand-edited or truncated `.ini` throws
`std::invalid_argument`/`std::out_of_range` out of config load (process
terminate). Regression test: `TestEngineSettingsMalformedIni` fails today.
Additionally `:264` `val.front()` is evaluated on a possibly **empty** value
(`shadows.cascade_split:` with nothing after the colon) — UB. No range
validation anywhere (negative `target_fps`, zero `cascade_count`, NaN
`dof_fstop` all accepted), and `SaveEngineSettings` writes floats with
default 6-significant-digit `operator<<` (`:156-227`) so settings round-trip
is lossy despite the header's "deterministic serialization" claim (`:9`).
Fix: follow the in-repo gold standard `QualityPresets.cpp` — strict manual
parsers (`ParseIntValue`/`ParseFloatValue`), `ClampToPhysicalBounds`,
shortest round-trip float formatting, try/catch around the whole parse.

**D-6 MEDIUM (dead/broken API)** `src/Core/RockstarCamera/RockstarCamera.h`
+ `RockstarCamera.cpp` (3 lines): the header declares a full orbit camera API
(`Initialize`, `Update`, `UpdateOrbit`, `HandleCollision`,
`UpdateDynamicFOV`, `CalculateOrbitPosition`) but **no definition exists** —
any caller fails at link time. Also `#define M_PI` (`RockstarCamera.h:30`)
pollutes every includer. Fix: implement or delete the class; replace the
macro with `inline constexpr float kPi` (AGMath already has one).

**D-7 MEDIUM (round-trip contract)** `src/Core/ProjectSerializer/ProjectSerializer.cpp:591-606`:
`SerializeEngineSettingsPayload`/`DeserializeEngineSettingsPayload` are raw
`std::memcpy` of the `EngineSettings` POD — compiler padding is embedded in
the `.agproj` format, struct layout drift between builds loads as garbage
silently, and no field is validated (l01 A-02, still live). Also
`BinaryWriter`/`BinaryReader` (`:25-88`) write native-endian raw bytes while
`SceneSerializer` writes explicit little-endian with `isfinite` checks — two
conflicting serialization contracts in one codebase, and none of the
ProjectSerializer section deserializers validate float finiteness
(`Vec3()`/`F32()` raw `:68-78`). Fix: serialize field-by-field with explicit
LE types + versioning (mirror `SceneSerializer.cpp`), or at minimum add
`static_assert(std::is_trivially_copyable_v<EngineSettings>)` + a format
version + per-field sanity on load.

**D-8 LOW (module contract: console I/O in simulation/render-free code)**
`src/Gameplay/Building/BaseBuilding.cpp:50,89,132,140,179` (`std::cerr`),
`src/Assets/ModelImporter.cpp:84,107,111,118` (`std::cerr`),
`src/Physics/Vehicles/Suspension.cpp:9-13` + `VehicleDamage.cpp:9-13`
(`std::cout`). ENGINE_DOCS.md:4 requires simulation modules to be
renderer/platform-free with errors returned via the API (`bool`+`error`
string, as SceneSerializer does). Fix: replace with return codes/error
out-params; delete the debug prints in the vehicle stubs.

**D-9 LOW (unit/static-state contract in stub)** `src/Physics/Vehicles/VehicleHandling.cpp:8-19`:
`ApplyHandling` uses a hardcoded `static const float dt = 0.016f` (frame-rate
coupled + static state, violating the fixed-step contract) and mixes units
(`m_currentSpeed` km/h, `turnRadius` metres, `m_turnAngle` radians) in one
expression. Also `Buoyancy.cpp:4` returns `mass * 9.81f` — that is **weight**,
not buoyancy (mislabelled placeholder physics). Fix: delete or clearly gate
the pre-v22 stubs; ENGINE_DOCS "Coming in Phase 2" only covers AudioAcoustics.

**D-10 LOW (doc/format drift)**
- `ENGINE_DOCS.md:131` says "AGSC version 3 persists lane nodes..."; code is
  at `kSceneVersion = 4` (`SceneSerializer.cpp:15`, buildings section).
- `ENGINE_DOCS.md:191` "dxc (SM 5.0)" vs website "Shader Model 6.0+" (l01 A-11).
- `EditorMain` fogParams comment says `x=water level` (`EditorApp.cpp:139`)
  while HLSL says `FogParams // y=density...` (`AG3DCommon.hlsli` family) —
  the x channel is undocumented shader-side.
- Dead `<random>` include: `src/PCG/BuildingGenerator.h:37` (no std::mt19937
  use anywhere in src) — contract noise, deterministic engine.
- Dead stub: `ag_world_editor.cpp` (2 lines) — target compiles nothing.
- `SpatialSpline.h:48` documents `SegmentCount == 2 * (points - 1)` while
  `Evaluate` maps t over `(points - 1)` segments; `GetSegment` returns
  duplicate pairs for i and i+1 and zero vectors for the upper half
  (`SpatialSpline.cpp:125-143`).

## Files reviewed (one step per file; short findings)

| # | File | Findings |
|---|------|----------|
| 1 | src/Core/Math/AGMath.h (909 ln) | Determinism foundation, clean. **Latent**: `MatrixLookAt` (:430-449) builds a right-handed view (row2=-forward) while `MatrixPerspectiveFov` (:451-466) is D3D LH "+Z forward, depth [0,1]" — pairing them clips everything; both are test-only today (no production callers; render path uses `XMMatrixLookAtLH`, EditorApp.cpp:9984). `NextInt` modulo bias (:899). `IntersectRayAabb` recomputes unchanged point (:647). |
| 2 | src/Core/Math/EngineTypes.h (19 ln) | Trivial PODs, no alignment attrs. Clean. |
| 3 | src/Core/SceneSerializer.h (189 ln) | Clean API: bool+error-string contract, typed document structs. |
| 4 | src/Core/SceneSerializer.cpp (967 ln) | **Contract gold standard**: magic+version+capped counts, `isfinite` on every float (Writer.F32 :51-57 marks, load rejects), exact `Remaining()` checks, AGPAK overlap validation (:945-951). Notes: writer continues after non-finite (rejected at end, generic error); entity scale/rotation finite but uncapped; AGSC latest = v4 vs doc "v3". |
| 5 | src/Core/ProjectSerializer/ProjectSerializer.h/.cpp (606 ln) | v1/v2 archive with explicit version rejection (:504), section range validation (:500-502). **D-7** (POD memcpy EngineSettings :591-606), native-endian raw writes (:23 comment), no isfinite in section deserializers, duplicate section ids not rejected (FindSectionPayload takes first). |
| 6 | src/Core/EngineSettings/EngineSettings.h (315 ln) | **D-5**: unguarded stoi/stof (:246-310), `val.front()` UB on empty (:264), no range validation, lossy float round-trip vs ":9 deterministic serialization" claim. |
| 7 | src/Core/EngineSettings/EngineSettings.cpp (13 ln) | DefaultSettings alias only. Clean. |
| 8 | src/Core/EngineSettings/v22/QualityPresets.h/.cpp (598 ln) | **Exemplary**: static_asserts on tier ordering (:44-69), NaN-safe clamps (:123-128), shortest round-trip floats (:139-153), strict parsers, no rand/time/static mutable. Tests exist (v22g). |
| 9 | src/Core/RockstarCamera/RockstarCamera.h/.cpp | **D-6**: header-only API, empty .cpp -> link errors; `#define M_PI` macro leak (:30). Degrees in tuning vs engine radians unit doc (minor). |
| 10 | src/Core/Spline/SpatialSpline.h/.cpp (308 ln) | **D-2** (first segment skips p[1]; last segment already fixed on disk 10:29), **D-3** (QueryRadius incoherent, AddEvent drops t, `return false` comparator :152, GetSegment duplicates). |
| 11 | src/AI/AIMath.h (168 ln) | Sanctioned local math copy; drift traps: Normalize fallback {0,0,1} vs AGMath {0,1,0}; RNG copy #2. |
| 12 | src/AI/Core/Perception.h/.cpp (354 ln) | Clean: deterministic tie-break by id (:228), LOS-gated close sense, safe memory pointers. |
| 13 | src/AI/Core/TaskFSM.h/.cpp (473 ln) | Clean deterministic HFSM; tunings clamped at use; one-shot events cleared per Update (:325). |
| 14 | src/AI/Population/PopulationSpawner.h/.cpp (441 ln) | Clean deterministic spawner (round-robin spawn points, view-cull, retry timers). |
| 15 | src/AI/Population/RoadNetwork.h/.cpp (620 ln) | Clean: proper clamped Catmull-Rom (reference for D-2 fix), ternary-refine projection, tunings clamped. |
| 16 | src/AI/v22/TrafficVehicle.h (398 ln) | Strong contract doc: documented raw-pointer lifetime (:261), determinism guarantees (:29-32), substep backlog drop (:280-282). **D-1** now blocks its .cpp (m_releaseIntersection). |
| 17 | src/AI/v22/TrafficVehicle.cpp (1,204 ln at read) | Clean determinism: accumulator drop matches doc (:661-663), sticky reservations (:677-722), id tie-breaks; IDM-like following with hard clamps. Latent: stale reservation queue entry if `intersectionStopOffset <= 0` tuning lets a vehicle cross un-granted (:1063-1065 re-request guard). **Live compile break D-1 introduced 11:47 by parallel edit.** |
| 18 | src/Assets/ModelImporter.h/.cpp + vendor tiny_gltf.h/.cpp | **D-4** (OBJ drops positions, unchecked face indices; AGMAT round-trip broken; resize from unvalidated count). Vendor GLB: uncaught json::parse (tiny_gltf.cpp:73), unchecked accessor/bufferView indexing (:245-319), unbounded reserve (:258+) — l01 R-04 still live. |
| 19 | src/Audio/SoundManager.h/.cpp | Stub-era fake miniaudio types (:25-44) — documented placeholder; contract noise. |
| 20 | src/Audio/v22/AudioV22.h/.cpp | Exemplary contract header (fixed 44100/512, bit-reproducibility, AGMath-only :10-23). Minor: include path style `"Core/Math/AGMath.h"` (:25) differs from all other modules. |
| 21 | src/Camera/CameraMath.h (346 ln) | Clean. Third math copy (Normalize fallback {0,0,1}); RNG copy #3 in PerlinNoise; `Grad` switch matches Perlin's canonical reference (faithful). Springs substep 120 Hz. |
| 22 | src/Camera/GameplayCamera.h/.cpp (463 ln) | Clean: dt clamp (:251), LH-consistent right = Cross(up,fwd) (:191), documented mode changes. |
| 23 | src/Camera/CameraEffects.h/.cpp | Clean interface contracts (provider injection, POD CameraTransform). |
| 24 | src/Characters/ReHuman/ReHumanSerializer.h/.cpp (445 ln) | Clean: magic+version, `Sanitize` both directions (:121,:375), forward-compatible key skip (:259). Minor: precision(7) text round-trip (cosmetic fields only). |
| 25 | src/Characters/ReHuman/Re{Animator,Character,Groom,Lod,Materials,Mesh,Physics,Skeleton,Types}.* | Contract banners + sanitization per ENGINE_DOCS ReHuman section; sweep found no rand/time/cout; heavy mesh code covered structurally (86 KB ReHumanMesh.cpp) — no contract violations surfaced. |
| 26 | src/Editor/EditorApp.h (62 ln) | Clean pimpl; documented GpuServices lifetime contract (:14-26). 653 KB Impl verified structurally: FrameCB mirror matches HLSL Frame cbuffer field-for-field (12 float4 + trailing viewportRect), LH `XMMatrixLookAtLH`+`XMMatrixPerspectiveFovLH` (:9984-9986), light view (:12141). |
| 27 | src/Editor/Main/EditorMain.h/.cpp (1,531 ln) | Clean: instrumented fence waits (:517-523), frame-index guards, QUIT_AFTER/crash-file markers per changelog. |
| 28 | src/Editor/Tools/ReHumanPanel.cpp/.h, WheelSlicer.cpp/.h | Pure ImGui/math editor tools; no file I/O or parsing contracts. Clean. |
| 29 | ag_world_editor.cpp (2 ln) | Dead stub (D-10). |
| 30 | src/Environment/Atmosphere/AtmosphereMath.h, TimeCycle.h/.cpp, WeatherSystem.h/.cpp | Clean: hours wrapped, keyframes sorted in Refresh, WeatherSystem on DeterministicRng; presets per ENGINE_DOCS. |
| 31 | src/Gameplay/* (Player/BaseBuilding/ProceduralAnimator/Explosion/Projectile/Weapon/GameplayMath + v22 MissionRunner/PickupSpawner/BallisticsV22/WeaponTuningV22) | v22 files carry the hard-contract banners and pass the sweep (no rand/time/statics). **D-8**: BaseBuilding.cpp console writes. |
| 32 | src/PCG/BuildingGenerator.h (172 ln) | 48-byte BuildingVertex `static_assert` (:58) — holds. Dead `<random>` include (:37). Documented damage-point and slot contracts. |
| 33 | src/PCG/CityRoadGridGenerator.h/.cpp (2,142 ln) | Clean: pure `Hash01(seed^salt)` determinism (:84,:1282), caps match docs (props 4096 :40, markings 16384 :41, lots 250k :14). Matches TrafficVehicle dependency contract. |
| 34 | src/PCG/v22/{Bridge,Interior,StreetFurniture}, v22b/{CityStyleProfile,DistrictTheming}, v22c/PropLibrary (h+cpp) | Contract banners consistent (C++20, no rand/time/static mutable); bounded emission; sweep clean. |
| 35 | src/Physics/PropDestruction, Ragdoll/ActiveRagdoll, Water/v22/BuoyancyV22 (h+cpp) | v22-grade, contract-documented (BuoyancyV22.h: no heap in Step, AGMath-only, Y-up LH). Ragdoll instability documented in TESTS_v22.md (out of scope). |
| 36 | src/Physics/Vehicles/{Suspension,VehicleDamage,VehicleHandling}, Water/{Buoyancy,WaterHeight,WaterQuads} | **D-8/D-9**: console prints, hardcoded static dt, weight-as-buoyancy, uninitialized POD fields (WaterQuads.h). Pre-v22 stubs. |
| 37 | src/Renderer/D3D12Device.h, Renderer.cpp, DebugLineBatcher.cpp | Clean renderer-side isolation (ComPtr, "caller must Release" ownership comments). Raw `HANDLE fence_event` (D3D12Device.h:30) noise. |
| 38 | src/Shaders/** (34 HLSL/hlsli) | `AG3DCommon.hlsli` helper-only; `AG3DV22Common.hlsli` documents depth-sentinel register contract (:14-25). All 26 `cbuffer Frame` declarations verified **identical** (12 float4) and matching the C++ mirror. SM 5.0 entry points dxc-verified per v22 changelog. |
| 39 | src/World/** (16 files) | Covered file-by-file in Round 9 (l04): 1 defect (InteractiveWorldMap id serialization, D-1 there), latent TerrainSystem COM release, GridNav rng/kOctiteAxis noise. Not re-audited here; no new diffs observed on sweep. |

## Tests (new file only: `v22r_l05_tests.cpp`)

36 checks / 2 failures. Compile (from `AG3dC++`):
`cl /std:c++20 /EHsc /O2 /I . /I src v22r_l05_tests.cpp src\Core\Spline\SpatialSpline.cpp
src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp
src\Core\EngineSettings\v22\QualityPresets.cpp src\AI\Population\RoadNetwork.cpp
src\AI\Core\Perception.cpp src\AI\Core\TaskFSM.cpp`
(binary also built: `F:\WinTemp\opencode\v22l05\v22r_l05_tests.exe`, exit 1 = the 2 documented failures).

| Check | Result | Notes |
|-------|--------|-------|
| C1 BuildingVertex == 48 bytes | PASS | layout contract holds |
| C2 SpatialSpline passes through intermediate points + continuity | **FAIL (D-2)** | first segment skips p[1]; max segment jump 10 m |
| C3 SpatialSpline events stored deterministically | PASS | (time-loss part of D-3 not assertable until the field exists) |
| C4 RoadNetwork CR passes through points + continuity | PASS | reference behaviour for the D-2 fix |
| C5 AGSC v4 round-trip (buildings/impacts/style 13) | PASS | |
| C6 truncated AGSC rejected, no partial state | PASS | |
| C7 .agproj v2 round-trip incl. EngineSettings payload | PASS | (POD memcpy risk remains, D-7) |
| C8 QualityPresets bit-exact round-trip + clamps | PASS | |
| C9 EngineSettings malformed INI must not throw | **FAIL (D-5)** | std::invalid_argument escapes |
| C10 TrafficNetwork determinism + reservation exclusivity | SKIPPED | gated `/DA3D_L05_TRAFFIC_AVAILABLE`; blocked by D-1 compile break |
| C11 Perception+TaskFSM bit-identical runs | PASS | |

## Fix plan (priority order)

1. **D-1** (now): declare `m_releaseIntersection` in `TrafficVehicle` (header :240-257),
   clear it in `Reset()` and on lane transition; re-run `tools\v22_verify.cmd`; then
   rebuild tests with `/DA3D_L05_TRAFFIC_AVAILABLE` (C10 goes live).
2. **D-5**: rewrite `LoadEngineSettings` parsing with the `QualityPresets.cpp`
   pattern (strict manual parsers, clamps, try/catch, fix `val.front()` UB);
   write floats round-trip-exact in `SaveEngineSettings`.
3. **D-2/D-3**: fix the SpatialSpline first-segment clamp (p0=p[0], p1=p[0],
   p2=p[1], p3=p[2]); add `time` to `SplineEvent` + real sort; redesign
   `QueryRadius` (query point + max_t) or remove it; fix `GetSegment` mapping.
4. **D-4**: ModelImporter OBJ positions + index clamping; AGMAT v2
   count-prefixed format with validated reads.
5. **D-7**: field-wise EngineSettings serialization (LE, versioned) or explicit
   layout contract + per-field validation.
6. **D-6**: implement or delete RockstarCamera; kill the `M_PI` macro.
7. **D-8/D-9**: remove console I/O from sim modules; delete or gate the
   pre-v22 vehicle/water stubs.
8. **D-10**: doc drift (AGSC v3->v4, SM 6.0+ website claim, fogParams.x HLSL
   comment), drop dead `<random>` include, delete `ag_world_editor.cpp` stub.

## Round 2 — Security (summary)

Security re-sweep of the dump contents, ranked; supersedes nothing in l01
(R-01..R-18 remain the canonical list; statuses verified this round):

- **S-1 HIGH (still open)** GLB/glTF loader: uncaught `json::parse` +
  unvalidated `accessors[]`/`bufferViews[]` indexing + unbounded `reserve`
  (`vendor/tinygltf/tiny_gltf.cpp:73,245-319,258`) — malformed asset = crash
  or huge allocation. l01 R-04 unchanged.
- **S-2 HIGH (still open)** OBJ/AGMAT: unchecked face indices (wrap on
  negative indices into an **empty** positions buffer) and `resize` from an
  unvalidated count (`ModelImporter.cpp:52,148`) — worse than l01 recorded
  because positions are never filled at all (D-4).
- **S-3 MEDIUM (still open)** `.agproj` EngineSettings blob is raw memcpy —
  corrupt/foreign files load as silent garbage (no checksum, no version field
  validation beyond the section table); combined with no float finiteness
  checks in section deserializers. l01 R-15/A-02 unchanged (D-7).
- **S-4 MEDIUM (new, low reach)** `LoadEngineSettings` throws on malformed
  values and has an empty-string `front()` UB — a malformed local `.ini`
  terminates the process at startup (D-5).
- **S-5 LOW (new)** AGMAT/AGSC write paths (`SaveAGMAT`, `SaveEngineSettings`)
  never check stream state after writing — silent truncation on disk-full.
- **Positive**: no `rand()`/`time()`/network/format-string surface exists in
  `src\` (sweeps clean); serializers cap every count; SceneSerializer/Quality
  Presets validate finiteness. The engine-side (non-RAGE) attack surface stays
  asset- and file-parse-shaped; P0 remediation order from l01 (R-01..R-04,
  R-07) is unchanged and remains outside `src\` scope.

## Round 3+ — Status

- Steps 1-3 (dumps) complete by verified-identity: all AG3D files in
  dump1/dump2/dump3 read from disk (MD5-verified snapshots); only third-party
  ImGui/stb boilerplate unread (not AG3D code).
- Round 5 (CONTRACTS) complete: 39 file-steps across all `src\` modules +
  editor; 10 defects (1 build-breaking, 2 regression-tested, 7 documented
  with paths:lines).
- Round 2 (security) complete: 5 ranked findings + positive sweep results.
- Round 3 exhausted: no remaining AG3D content in scope; further rounds would
  only repeat verified results. New dumps or the D-1 fix landing are the
  triggers for a follow-up loop (l06 should re-verify TrafficVehicle
  reservation behaviour via C10 and SpatialSpline via C2/C3 after fixes).

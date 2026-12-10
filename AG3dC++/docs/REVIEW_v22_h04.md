# REVIEW_v22_h04 — AG3D audit round h04 (dumps 1–3 + live-tree verification)

**Date:** 2026-12-10 · **Round:** h04 (CORE focus) · **Method:** read-only audit.
**Inputs:** `Release\dumps\dump1.txt` (46,626 ln), `dump2.txt` (49,059 ln), `dump3.txt` (51,731 ln) — a full-repo concatenation snapshot — cross-checked against the live tree where marked **[repo-verified]**.
**New test file:** `AG3dC++\v22r_h04_tests.cpp` (only new source artifact of this round).
**No engine source file was modified.**

---

## 0. Coverage statement (honest accounting)

| Corpus | Status |
|---|---|
| dump1 non-vendored (~24k ln: root tests/docs, LPPE.cpp, OpenWorldProject.cpp, WorldPartition.h, hybrid_engine.cpp, SpatialSpline.cpp, EditorMain.cpp, TimeCycle/WeatherSystem, ProceduralAnimator, BaseBuilding.h, PlayerController.cpp, Projectile/Weapon, BallisticsV22.h, WeaponTuningV22.cpp, PickupSpawner.cpp, BuildingGenerator.cpp (4,208 ln), PCG v22b/v22c, PropDestruction, ActiveRagdoll.cpp, BuoyancyV22.h, AG3DCommon.hlsli) | read fully |
| dump1 vendored (`imgui.h/internal/widgets`, `stb_image.h`, ~22k ln) | skipped (upstream code, no audit value) |
| dump1 shaders except AG3DCommon.hlsli (`BuildingPBR…SkinV2`, ~5.6k ln) | not read line-by-line this round; dxc matrix (72/72 per `docs/INTEGRATION_v22.md`) is the compile gate — spot-check recommended in a later round |
| dump2/dump3 `src\Core` (all 11 files: AGMath.h, EngineTypes.h, EngineSettings.h/.cpp, QualityPresets.h/.cpp, ProjectSerializer.h/.cpp, SceneSerializer.h/.cpp, SpatialSpline.h, RockstarCamera.h/.cpp) + SceneSerializer.cpp (965 ln) + EngineSettings.h | read fully |
| dump2/dump3 remainder (EditorApp.cpp ~14k ln, WorldPartition.cpp, ModelHierarchy.cpp, CityRoadGridGenerator.cpp, ReHuman internals, Renderer.cpp, Suspension/Vehicles, MissionRunner, GridNav, audio, imgui core) | headers/structure mapped; full read deferred (context budget) — flagged as follow-up |
| `ProceduralAnimator.cpp` | dump read + live re-read |

**Snapshot caveat [repo-verified]:** the live tree has moved past the dumps in at least one place: `ProceduralAnimator.cpp` already fixes the `fmod(timer * cond ? a : b, …)` precedence bug and the double-timer increment that the dump still contains. Line numbers below cite the **dump snapshot** and are marked where the live file was verified.

---

## 1. Findings register (round 4 — CORE)

### H04-01 · HIGH (correctness) · `src\Core\Spline\SpatialSpline.cpp` — endpoint segments interpolate the wrong control points **[repo-verified]**

* dump1 L25572–25584 (PointOnSegment), L25610–25626 (TangentOnSegment); live file L168–184 / L208–224.
* `seg == 0` builds `p1 = p[0]`, `p2 = p[2]` — it **skips `p[1]`**, so the first segment sweeps from p0 toward p2. The last-segment branch (`seg >= p.size()-2`) sets `p1 = p[n-3]`, `p2 = p[n-2]` — it never reaches `p[n-1]`. `Evaluate(0)`/`Evaluate(1)` do not return the first/last control points; the curve misses both ends of the mission path. `MissionRunner` already needs a "2-point spline workaround" (docs/GAMEPLAY_v22.md §7) — this is the root cause family.
* Related in the same file:
  * `AddEvent(t, type)` **discards `t`** (`SplineEvent` has no time field, dump1 L25549–25558) and then "sorts" with a comparator that is literally `return false; // placeholder` (live L152). Header (SpatialSpline.h L33047–33051) promises "events sorted by time".
  * `m_segments = 2 * (points-1)` (L25419) vs `GetSegment` using `m_segments/2` — vestigial double-count, inconsistent with `Evaluate`'s `(n-1)` mapping.
  * `QueryRadius(radius, out_points, max_t)` (L25500–25527) takes **no query point** — it measures spline samples against their own segment midpoints; the "tube search" is meaningless as written.
* **Fix:** for `seg==0` use `p0=p[0], p1=p[0], p2=p[1], p3=p[2]`; for the last segment use `p1=p[n-2], p2=p[n-1], p3=p[n-1]` (mirror in TangentOnSegment). Give `SplineEvent` a `float t`, store it, sort by it. Either delete `QueryRadius`/`GetSegment` or give them a query point and make `m_segments` consistent. Tests `H04-01a…e` in `v22r_h04_tests.cpp` pin the desired behaviour.

### H04-02 · HIGH (robustness / untrusted input) · `src\Core\EngineSettings\EngineSettings.h` — `LoadEngineSettings` throws on a corrupt settings file **[repo-verified]**

* dump3 L32645–32709; live L246–272.
* Every numeric key goes through `std::stoi(val)` / `std::stof(val)` with no `try`/`catch`. Any of `rendering.target_fps=abc`, an empty value, or an out-of-range literal throws `std::invalid_argument`/`std::out_of_range` and kills the process (nothing up the stack catches).
* Concrete reproducer: `shadows.cascade_split:[]` → after stripping `[`/`]`, the comma loop never runs, then `if (i < 4) … = std::stof(val)` executes `std::stof("")` → throw. Also `shadows.cascade_split:[a,b,c]` (3 values) reaches the same `stof("")` tail.
* Contrast: `QualityPresets.cpp` (same module family) parses strictly with hand-rolled saturating parsers that **return false** — copy that pattern.
* **Fix:** wrap per-key parsing (or use strict `ParseIntValue`-style helpers); on parse failure either skip the key or fail the load returning false. Never throw across a settings loader.

### H04-03 · MEDIUM (build risk) · `src\Gameplay\Animation\ProceduralAnimator.cpp` — function definitions glued onto `//` comment lines **[repo-verified in the live file]**

* The live file (312 ln) contains lines like
  `// ---------------------------------------------------------------------std::array<BoneOffsets, BoneCount()> ProceduralAnimator::Advance(float dt) {`
  — the whole definition sits **inside a line comment** (same pattern for the ctor, `SetBipedParams`, `SetQuadParams`, `AdvanceBiped`, `AdvanceQuadruped`, `SamplePositions`, `SampleRotations`). Either the TU is not linked anywhere (silent dead module) or any caller produces unresolved externals. Looks like a lost-newline corruption, not intent.
* Note: the dump snapshot additionally had the `fmod(m_gait.timer * m_isBiped ? … : …, 1.0f)` precedence bug (gait progress frozen to `fmod(freq,1)` — a constant) plus a double `m_gait.timer += dt` (Advance *and* AdvanceBiped/Quadruped). **The live tree already fixes both** — good; this round only needs the comment-glue repaired.
* Also: `offsets[Head].rotation.w *= -1.0f; // hack: use head quat for tail` — negating `w` alone is not a conjugate/inverse and there is no tail bone; delete or implement properly.
* **Fix:** restore the newlines before each definition (mechanical edit), confirm the TU links, remove the tail hack.

### H04-04 · MEDIUM (data loss / versioning) · `src\Core\ProjectSerializer\ProjectSerializer.cpp`

* `BuildArchive` (dump3 L33493–33495) serializes `EngineSettings` into a **fixed 256-byte stack buffer**. `SerializeEngineSettingsPayload` returns 0 when `sizeof(EngineSettings) > 256` (currently ~fits), and `AppendSection(…, 0)` then writes an **empty EngineSettings section with no error** — a future field addition silently drops all engine settings from every saved project. **Fix:** check the return and fail loudly (or grow the buffer dynamically).
* `Serialize/DeserializeEngineSettingsPayload` (L33516–33531) `memcpy` the raw POD: padding bytes are indeterminate (saved archives are not byte-deterministic), and the payload has **no version tag or sanity check** — a corrupt/older blob loads NaN/garbage floats straight into settings. **Fix:** add a small tagged layout (key/value or field-id table like `WeaponTuningV22.cpp` does) or at minimum validate finiteness after load.

### H04-05 · MEDIUM (sim stability, known-failing suite) · `src\Physics\Ragdoll\ActiveRagdoll.cpp` (dump1 L36059–36648)

Remaining contributors to the documented `ragdoll_tests` explosion (~frame 25):
1. `RagdollBone& Bone(int)` (L36215–36221) returns a **mutable `static` fallback object** shared by every ragdoll instance — writes through `Bone(-1)` silently mutate cross-instance global state and it is not thread-safe. Return by value / assert instead.
2. `SolveDistanceJoints` (L36279–36282): `targetLength = clamp(restLength, restLength/maxStretch, restLength*maxStretch)` is a **no-op** — it clamps the rest length with bounds that always contain it. The intended clamp of the *current distance* never happens; error is always `distance - restLength`.
3. Ground handling: `SolveGround` only corrects when the **stale** solver-time `velocity.y < 0`; after an explosion velocities are large/positive → bones tunnel below ground, `Step()`'s end-of-frame snap (L36433) refuses to pull them up when `|velocity.y| ≥ 0.5`, distance joints then drag the skeleton under the floor → runaway.
4. The per-iteration displacement cap `kMaxSolverDisplacement = 0.08` (L36409) is applied **per iteration**, 12 iterations ⇒ up to ~0.96 m of solver motion per frame; velocity derived afterwards (`(pos-prev)/dt`) can reach ~58 m/s before `maxSpeed` clamps — the clamp only protects the *next* frame. Cap per **frame** (or align `previousPosition` like `SolveGround` already does) to close the energy pump.
* **Fix order:** (1) frame-level displacement cap, (2) ground test that uses position penetration instead of stale velocity, (3) distance clamp fix, (4) remove shared static fallback.

### H04-06 · LOW-MED (dead/demo code with real bugs) · `AG3dC++\hybrid_engine.cpp` (dump1 L5359–5613)

Self-contained "Elite Racing Engine" demo with its **own `main()`**, a mock ImGui, and a *different* `EngineSettings`/`g_Config` than `src\Core\EngineSettings\EngineSettings.h`. Bugs inside: `RigidBody::AddForceAtPos` hardcodes `* 0.016f` and ignores `worldPos`/torque (L5471–5473); `VehicleSystem::UpdatePhysics` ignores its `steering` parameter (L5505); `SetDrivetrain` maps FWD/RWD by wheel index 0/1 vs 2/3 regardless of actual wheel positions (L5491–5497); `AutoLODGenerator::GenerateLOD` and `AssetManager::LoadModel` are stubs. Either delete the file or quarantine it out of the deterministic-core contract — it currently undermines the "hybrid_engine is the only real EngineSettings consumer" statement in ENGINE_DOCS.md.

### H04-07 · LOW · `AG3dC++\WorldPartition.h` (dump1 L3346–3583)

* `CellCoordHash` computes a 64-bit value (`static_cast<uint64_t>(x) << 32`) but returns `size_t` — on 32-bit builds the top half is silently truncated (collision risk); fine on x64, add a `static_assert(sizeof(size_t)==8)` or a 32-bit-safe mix.
* `StreamableAsset::~StreamableAsset` releases D3D12 resources in the destructor — with the streaming worker thread moving `shared_ptr`s, resources can be released on a non-main thread during shutdown; make teardown explicit on the main thread.
* `m_uploadOffset` (256 MB ring) has a mutex but no visible frame-rotation in the header; verify the ring actually wraps (else unbounded offset growth).

### H04-08 · LOW · `AG3dC++\FoliageSystem.cpp` (dump1 L620–727)

* `RenderEditorUI` calls `clearAll();` — the method is `ClearAll()` → compile error if this TU is built.
* Uses `random<double>()`, `randomDouble()` (non-deterministic, contract violation per ENGINE_DOCS "Never call rand()…") and `WorldPartition::WorldToCell(FoliageSystem::WorldToCell({x,z}))` (nonsense nesting; both overloads aren't even compatible).
* `Initialize()` pushes the **same** Grass type 25× (one per cell) and 200 identical-position instances per copy; `RenderInstanced` copies and sorts the whole vector per frame then draws nothing. Recommend: delete or rewrite (module is superseded by `src\World\Foliage\ProceduralFoliageSystem`).

### H04-09 · LOW · `src\Physics\PropDestruction\PropDestruction.cpp` (dump1 L35911–35970)

`CheckBreak` is `const` but mutates `mutable m_crackProgress` — stateful const method, hidden side effect, thread-unsafe by design. Split into `CheckBreak` (pure) + `RegisterNearMiss` (mutating).

### H04-10 · INFO · `src\Core\RockstarCamera\RockstarCamera.{h,cpp}` (dump2 L32705–32800) — stub module

`Initialize/Update/SetTarget/UpdateOrbit/HandleCollision/UpdateDynamicFOV/CalculateOrbitPosition` are declared but **never defined** (`.cpp` is 5 lines with a comment). Any use = link error. Also `#define M_PI` in a header pollutes includers. Either implement or delete from the build.

### H04-11 · INFO (process) · docs/INTEGRATION_v22.md risk T8 confirms `CMakeLists.txt` is being edited by parallel agents mid-audit; re-read before any CMake change.

---

## 2. ROUND 2 — Security pass

| Surface | Verdict | Notes |
|---|---|---|
| `EngineSettings.h` LoadEngineSettings | **FAIL → H04-02** | throws on corrupt file; `stof("")` crash on `cascade_split:[]`; `stof` accepts trailing garbage (`"3.5x"` → 3.5, silent) |
| `ProjectSerializer.cpp` | **PASS with notes** | bounds-checked `BinaryReader::Take`, `kMaxStringLength` (1 MB), section ranges validated against payload (L33425–33427), unknown version rejected (L33428). Notes: raw-POD settings blob accepts NaNs and has no version tag (H04-04); count guards use element-size floors (`size/12`) — acceptable DoS bound |
| `SceneSerializer.cpp` | **PASS** | strong: magic+version, `payloadSize == Remaining()` (L34436), per-count limits, finiteness on every F32 (reader rejects non-finite), `assetArchives` duplicate/overlap detection, 2 GiB cap, "failed load must not mutate output" pattern (verified by `H04-05` tests) |
| `QualityPresets.{h,cpp}` | **PASS** | strict parsers, saturating clamps, shortest round-trip float writer, name sanitization (no `=`, no control chars) |
| `EditorMain.cpp` | **PASS with notes** | log/crash files written to fixed absolute paths `F:\AG3D\Release\*` (info-leak/DoS on shared machines is negligible for an editor; consider relative paths); `SrvAlloc` ring wraps without fence tracking (font-atlas only); vectored handler + dbghelp `SymInitialize` in exception path is best-effort but acceptable; env parsing (`AG3D_*`) via `getenv`+`atol` is safe |
| `OpenWorldProject.cpp` | **PASS** | quoted-field parse, per-section count caps, full numeric validation, trailing-data rejection |
| `LPPE.cpp` | **PASS** | `Quantize` range-checked (`out_of_range`), index bounds validated, `maxUniqueVertices` budget with typed exceptions |
| `WeaponTuningV22.cpp` text loaders | **PASS with note** | `ReadFloat/ReadInt` accept trailing garbage within a line (lenient); headers anchor the format; bounded capacities everywhere |
| `ReHumanPanel.cpp` | **PASS** | `SanitizeFileName` whitelists `[A-Za-z0-9_-]` before path use |
| Network/IPC | n/a | engine has no network surface |

## 3. Rounds 3+ — exhausted-corpus summary (short)

* **AI core** (`Perception`, `TaskFSM`, `RoadNetwork`, `PopulationSpawner`, dump1 tests + dump2 sources mapped): deterministic, seeded, capped; no findings this round.
* **Gameplay** (`PlayerController`, `Projectile`, `Weapon`, `BallisticsV22.h`, `WeaponTuningV22`, `PickupSpawner`): high quality; fixed-timestep, seed-derived, bounded. No findings.
* **PCG** (`BuildingGenerator.cpp` 4,208 ln, `CityStyleProfile`, `DistrictTheming.h`, `PropLibrary.h`): invariants asserted (footprint nesting), deterministic RNG per seed, no unbounded loops (attempt caps). No findings.
* **Environment** (`TimeCycle`, `WeatherSystem`): cyclic Hermite evaluation correct incl. wrap; wetness/puddle saturate. No findings.
* **Streaming** (`SpatialOctree.h` head, `WorldStreamer.cpp` head in dump1; full bodies + `WorldPartition.cpp` deferred — follow-up).
* **Audio/AudioV22, MissionRunner, GridNav, Suspension/Vehicle*, ReHuman internals, Renderer.cpp, EditorApp.cpp (14k ln)**: not read this round (budget) — see §0 follow-up list.

## 4. Test wiring (new file, nothing else touched)

`AG3dC++\v22r_h04_tests.cpp` — self-contained `main()`, repo conventions. CMake (append-only, inside `if(BUILD_TESTING)`):

```cmake
add_executable(v22r_h04_tests v22r_h04_tests.cpp)
target_include_directories(v22r_h04_tests PRIVATE src)
target_link_libraries(v22r_h04_tests PRIVATE Spline SceneSerializer)
add_test(NAME v22r_h04_tests COMMAND v22r_h04_tests)
```

(`ProjectSerializer.cpp` is TU-included, same trick as `SceneSerializer_tests.cpp`.)
Policy: currently-green contracts are **hard failures**; open findings (H04-01, H04-02) are printed as `KNOWN-FAIL` and only count with `AG3D_H04_STRICT=1`. When the fixes land, flip them to hard checks and delete the note. Expected today: `0 hard failures`, 5 known-fails (H04-01a–d, H04-02a/b).

## 5. Fix plan (ordered)

1. **H04-02** (EngineSettings strict parsing) — small, closes a crash-on-load; ~30 min.
2. **H04-03** (ProceduralAnimator newline repair + confirm link) — mechanical; ~20 min.
3. **H04-01** (SpatialSpline endpoints + events + QueryRadius) — ~2 h incl. updating any golden that pins the current (wrong) endpoint behaviour; run `v22f_gameplay_tests` after.
4. **H04-04** (ProjectSerializer buffer check + settings blob versioning) — ~1 h.
5. **H04-05** (ragdoll: frame cap, ground-by-penetration, distance clamp, Bone() fallback) — revisit only if `ragdoll_tests` is still red after 1–4; each step is independently verifiable.
6. Hygiene: H04-06 delete/quarantine `hybrid_engine.cpp`; H04-08 delete/rewrite `FoliageSystem`; H04-10 implement-or-delete RockstarCamera; H04-07/09 one-liners.

*End of REVIEW_v22_h04.md.*
